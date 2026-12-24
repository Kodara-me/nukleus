#include "LlamaRequests.h"

#include "ImageHeader.h"

#include <nukleus/protocol/Text.h>

#include <cstdint>

namespace nukleus
{
namespace
{
void append(StringList &list, const StringList &values) { list.insert(list.end(), values.begin(), values.end()); }

std::string base64(std::string_view bytes)
{
    static constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto left = bytes.size() - i;
        const auto byte = [&](std::size_t offset) {
            return offset < left ? static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + offset])) : 0U;
        };
        const auto group = (byte(0) << 16) | (byte(1) << 8) | byte(2);
        result += Alphabet[group >> 18];
        result += Alphabet[(group >> 12) & 63];
        result += left > 1 ? Alphabet[(group >> 6) & 63] : '=';
        result += left > 2 ? Alphabet[group & 63] : '=';
    }
    return result;
}

// Sampler order of prompt.enhance; chat adds DRY, min-p and XTC in llama.cpp's default positions.
std::string samplerChain(const Json &options)
{
    return json::has(options, "minP") ? "penalties;dry;top_k;top_p;min_p;xtc;temperature" : "penalties;top_k;top_p;temperature";
}

// llama.cpp penalizes prompt tokens too, which pushes faithful rewrites toward synonyms or another language; such
// jobs turn the penalty off entirely.
bool penalizesRepeats(const Json &options) { return json::toBool(json::member(options, "penalizeRepeats"), true); }

double repeatPenalty(const Json &options)
{
    return penalizesRepeats(options) ? json::toDouble(json::member(options, "repeatPenalty"), 1.1) : 1.0;
}

int repeatLastN(const Json &options) { return penalizesRepeats(options) ? json::toInt(json::member(options, "contextLength")) : 0; }

// Copies an option under llama-server's name for it, when it is set.
void copyOption(Json &body, const char *name, const Json &options, std::string_view key)
{
    if (json::has(options, key)) body[name] = json::member(options, key);
}

std::string significant(const Json &options, std::string_view key, int digits)
{
    return text::number(json::toDouble(json::member(options, key)), digits);
}

std::string integer(const Json &options, std::string_view key) { return std::to_string(json::toInt(json::member(options, key))); }
} // namespace

StringList chatLaunchArguments(const Json &options)
{
    const Json &layers = json::member(options, "gpuLayers");
    const auto cacheType = json::toString(json::member(options, "kvCacheType"));
    // auto fills the GPU and runs the remaining layers on the CPU; otherwise a model that does not fit must fail to
    // load instead of silently spilling onto the CPU.
    StringList arguments{"--n-gpu-layers", layers.is_string() ? json::toString(layers) : std::to_string(json::toInt(layers)),
                         "--fit", json::toString(layers) == "auto" ? "on" : "off"};
    if (json::toString(json::member(options, "kvCacheLocation")) == "ram") arguments.emplace_back("--no-kv-offload");
    append(arguments, {"--cache-type-k", cacheType, "--cache-type-v", cacheType,
                       "--flash-attn", json::toString(json::member(options, "flashAttention"))});
    if (json::has(options, "chatTemplate")) append(arguments, {"--chat-template", json::toString(json::member(options, "chatTemplate"))});
    return arguments;
}

StringList visionArguments(const std::string &projectorPath)
{
    return projectorPath.empty() ? StringList() : StringList{"--mmproj", projectorPath};
}

StringList completionArguments(const std::string &modelPath, const std::string &promptPath, const Json &options)
{
    // Keep a decimal point so a whole penalty still reads as a factor (1.0, not 1).
    auto penalty = text::number(repeatPenalty(options), 15);
    if (penalty.find('.') == std::string::npos) penalty += ".0";
    StringList arguments{"--model", modelPath, "--file", promptPath, "--single-turn", "--conversation", "--jinja",
        "--no-display-prompt", "--simple-io", "--color", "off",
        "--reasoning", json::toString(json::member(options, "reasoning"), "off"), "--no-context-shift",
        "--ctx-size", integer(options, "contextLength"),
        "--n-predict", integer(options, "maxTokens"),
        "--repeat-penalty", penalty,
        "--repeat-last-n", std::to_string(repeatLastN(options)),
        "--temp", significant(options, "temperature", 17),
        "--top-p", significant(options, "topP", 17)};
    // Only text.chat chooses top-k and the sampler order. prompt.enhance leaves them, and min-p, to the GGUF's
    // general.sampling recommendations or llama.cpp's defaults (top-k 40, min-p 0.05).
    if (json::has(options, "topK")) append(arguments, {"--samplers", samplerChain(options), "--top-k", integer(options, "topK")});
    if (json::has(options, "minP")) append(arguments, {"--min-p", significant(options, "minP", 15)});
    if (json::has(options, "seed")) append(arguments, {"--seed", integer(options, "seed")});
    if (json::has(options, "dryMultiplier"))
        append(arguments, {"--dry-multiplier", significant(options, "dryMultiplier", 15),
                           "--dry-base", significant(options, "dryBase", 15),
                           "--dry-allowed-length", significant(options, "dryAllowedLength", 15),
                           "--dry-penalty-last-n", significant(options, "dryPenaltyLastN", 15),
                           "--xtc-probability", significant(options, "xtcProbability", 15),
                           "--xtc-threshold", significant(options, "xtcThreshold", 15)});
    return arguments;
}

Json chatCompletionBody(const Json &options, const std::vector<std::string> &images)
{
    Json messages = json::array(json::member(options, "messages"));
    if (!images.empty() && !messages.empty()) {
        Json content = Json::array();
        for (const auto &image : images)
            content.push_back({{"type", "image_url"},
                               {"image_url", {{"url", "data:" + std::string(imageMimeType(image)) + ";base64," + base64(image)}}}});
        content.push_back({{"type", "text"}, {"text", json::member(messages.back(), "content")}});
        messages.back()["content"] = std::move(content);
    }
    Json body{{"messages", std::move(messages)}, {"repeat_penalty", repeatPenalty(options)}, {"repeat_last_n", repeatLastN(options)},
              {"samplers", text::split(samplerChain(options), ';')}, {"cache_prompt", true}, {"stream", false}};
    static constexpr std::pair<const char *, std::string_view> Copied[] = {
        {"temperature", "temperature"}, {"top_p", "topP"}, {"top_k", "topK"}, {"min_p", "minP"}, {"seed", "seed"},
        {"max_tokens", "maxTokens"}, {"dry_multiplier", "dryMultiplier"}, {"dry_base", "dryBase"},
        {"dry_allowed_length", "dryAllowedLength"}, {"dry_penalty_last_n", "dryPenaltyLastN"},
        {"xtc_probability", "xtcProbability"}, {"xtc_threshold", "xtcThreshold"}};
    for (const auto &[name, key] : Copied) copyOption(body, name, options, key);
    if (const Json &stops = json::array(json::member(options, "stop")); !stops.empty()) body["stop"] = stops;
    if (const Json &schema = json::member(options, "jsonSchema"); schema.is_object())
        body["response_format"] = {{"type", "json_schema"}, {"json_schema", {{"schema", schema}}}};
    return body;
}

Json enhancementBody(const Json &options, const std::string &message)
{
    Json body{{"messages", Json::array({{{"role", "user"}, {"content", message}}})},
              {"repeat_penalty", repeatPenalty(options)}, {"repeat_last_n", repeatLastN(options)},
              {"cache_prompt", true}, {"stream", false}};
    copyOption(body, "temperature", options, "temperature");
    copyOption(body, "top_p", options, "topP");
    copyOption(body, "max_tokens", options, "maxTokens");
    copyOption(body, "top_k", options, "topK");
    if (json::has(options, "topK")) body["samplers"] = text::split(samplerChain(options), ';');
    copyOption(body, "min_p", options, "minP");
    copyOption(body, "seed", options, "seed");
    return body;
}

std::string withInstructions(const std::string &instructions, const std::string &input)
{
    const auto trimmed = text::trimmed(instructions);
    return trimmed.empty() ? input : trimmed + "\n\n" + input;
}

std::string chatTranscript(const Json &messages)
{
    std::string instructions;
    std::string transcript = "Conversation so far:\n";
    for (const auto &message : json::array(messages)) {
        const auto role = json::toString(json::member(message, "role"));
        const auto content = json::toString(json::member(message, "content"));
        if (role == "system") instructions = content;
        else transcript += (role == "user" ? "User: " : "Assistant: ") + content + '\n';
    }
    transcript += "\nWrite only the assistant's next reply, without a speaker label.";
    return withInstructions(instructions, transcript);
}

StringList parseBuiltInChatTemplates(std::string_view help)
{
    constexpr std::string_view Marker = "list of built-in templates:";
    const auto start = help.find(Marker);
    if (start == std::string_view::npos) return {};
    auto block = help.substr(start + Marker.size());
    block = block.substr(0, block.find("(env:"));
    StringList names;
    constexpr std::string_view Separators = ", \t\r\n\f\v";
    for (auto begin = block.find_first_not_of(Separators); begin != std::string_view::npos;
         begin = block.find_first_not_of(Separators, begin)) {
        const auto end = std::min(block.find_first_of(Separators, begin), block.size());
        names.emplace_back(block.substr(begin, end - begin));
        begin = end;
    }
    return names;
}

std::string cleanChatReply(std::string_view reply, const Json &stops)
{
    constexpr std::string_view Open = "<think>";
    constexpr std::string_view Close = "</think>";
    std::string result;
    for (;;) {
        const auto start = reply.find(Open);
        result += reply.substr(0, start);
        if (start == std::string_view::npos) break;
        const auto end = reply.find(Close, start);
        if (end == std::string_view::npos) break; // Reasoning that never ended.
        reply.remove_prefix(end + Close.size());
    }
    for (const auto &stop : json::array(stops)) result = result.substr(0, result.find(json::toString(stop)));
    return text::trimmed(result);
}
} // namespace nukleus
