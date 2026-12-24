#include "RequestRules.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <limits>
#include <random>

namespace nukleus
{
namespace
{
constexpr int MaximumEditImages = 8;
constexpr std::size_t MaximumGenerationLoras = 8;
constexpr std::size_t MaximumChatMessages = 1024;
constexpr std::size_t MaximumChatBytes = 1024 * 1024;
constexpr std::size_t MaximumChatStops = 4;
constexpr std::size_t MaximumChatStopBytes = 256;
constexpr std::size_t MaximumChatSchemaBytes = 64 * 1024;
constexpr double MaximumSeed = std::numeric_limits<int>::max();

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool filledString(const Json &value) { return value.is_string() && !text::isBlank(json::toString(value)); }

bool choiceOrAbsent(const Json &object, std::string_view key, const StringList &choices)
{
    const Json &value = json::member(object, key);
    return !json::has(object, key) || (value.is_string() && contains(choices, json::toString(value)));
}

bool validLoras(const Json &loras)
{
    if (!loras.is_array() || loras.empty() || loras.size() > MaximumGenerationLoras) return false;
    StringList seen;
    for (const auto &lora : loras) {
        const auto id = json::toString(json::member(lora, "modelId"));
        if (!lora.is_object() || !hasOnly(lora, {"modelId", "weight"}) || text::isBlank(id) || contains(seen, id)
            || !numberOrAbsent(lora, "weight", -10, 10)) return false;
        seen.push_back(id);
    }
    return true;
}

bool validStops(const Json &stops)
{
    return stops.is_array() && stops.size() <= MaximumChatStops && std::ranges::all_of(stops, [](const Json &stop) {
        const auto value = json::toString(stop);
        return !value.empty() && value.size() <= MaximumChatStopBytes;
    });
}

bool isDecimal(std::string_view value)
{
    if (value.starts_with('-')) value.remove_prefix(1);
    const auto parts = text::split(value, '.');
    return parts.size() <= 2
        && std::ranges::all_of(parts, [](const std::string &part) { return !part.empty() && std::ranges::all_of(part, isDigit); });
}
} // namespace

bool contains(const StringList &list, std::string_view value) { return std::ranges::find(list, value) != list.end(); }

bool hasOnly(const Json &object, const StringList &names)
{
    for (const auto &[key, value] : json::object(object).items())
        if (!contains(names, key)) return false;
    return true;
}

bool numberOrAbsent(const Json &object, std::string_view key, double minimum, double maximum, bool integer)
{
    return !json::has(object, key) || json::isNumberIn(json::member(object, key), minimum, maximum, integer);
}

bool stringOrAbsent(const Json &object, std::string_view key)
{
    return !json::has(object, key) || json::member(object, key).is_string();
}

bool booleanOrAbsent(const Json &object, std::string_view key)
{
    return !json::has(object, key) || json::member(object, key).is_boolean();
}

bool seedOrAbsent(const Json &object) { return numberOrAbsent(object, "seed", -1, MaximumSeed, true); }

bool mentionsLoraTag(const Json &text) { return text::containsIgnoringCase(json::toString(text), "<lora:"); }

bool validGenerationOptions(const Json &options)
{
    static const StringList allowed{"modelId", "prompt", "negativePrompt", "width", "height", "steps", "cfgScale", "clipSkip",
        "seed", "sampler", "scheduler", "hasInput", "hasMask", "inputCount", "baseImageStrength", "styleId", "presetId",
        "qualityId", "controlNetModelId", "controlStrength", "loras"};
    // LoRA tags are the service's to write, from the loras option: a client tag could name any companion file.
    return hasOnly(options, allowed)
        && !mentionsLoraTag(json::member(options, "prompt")) && !mentionsLoraTag(json::member(options, "negativePrompt"))
        && (!json::has(options, "loras") || validLoras(json::member(options, "loras")))
        && filledString(json::member(options, "prompt"))
        && stringOrAbsent(options, "negativePrompt")
        && numberOrAbsent(options, "inputCount", 1, MaximumEditImages, true)
        && numberOrAbsent(options, "width", 64, 4096, true)
        && numberOrAbsent(options, "height", 64, 4096, true)
        && numberOrAbsent(options, "steps", 1, 200, true)
        && numberOrAbsent(options, "cfgScale", 0, 100)
        && seedOrAbsent(options)
        && numberOrAbsent(options, "baseImageStrength", 0, 1)
        && numberOrAbsent(options, "clipSkip", -1, 12, true) && json::toInt(json::member(options, "clipSkip"), -1) != 0
        && choiceOrAbsent(options, "sampler", modelSamplers())
        && choiceOrAbsent(options, "scheduler", modelSchedulers())
        && booleanOrAbsent(options, "hasInput")
        && booleanOrAbsent(options, "hasMask")
        && (!json::has(options, "controlNetModelId") || filledString(json::member(options, "controlNetModelId")))
        && numberOrAbsent(options, "controlStrength", 0, 2);
}

std::optional<Json> trainingSettings(const Json &settings)
{
    if (!hasOnly(settings, {"networkDim", "networkAlpha", "maxTrainSteps", "learningRate", "resolution", "seed", "trainTextEncoder"})
        || !numberOrAbsent(settings, "networkDim", 1, 128, true)
        || !numberOrAbsent(settings, "networkAlpha", 0, 128)
        || !numberOrAbsent(settings, "maxTrainSteps", 1, 20000, true)
        || !numberOrAbsent(settings, "learningRate", 0, 0.01)
        || !numberOrAbsent(settings, "resolution", 512, 2048, true)
        || !seedOrAbsent(settings) || !booleanOrAbsent(settings, "trainTextEncoder")) return std::nullopt;
    const int dimension = json::toInt(json::member(settings, "networkDim"), 16);
    const double alpha = json::toDouble(json::member(settings, "networkAlpha"), dimension / 2.0);
    const double learningRate = json::toDouble(json::member(settings, "learningRate"), 0.0001);
    const int resolution = json::toInt(json::member(settings, "resolution"), 1024);
    if (alpha <= 0 || learningRate <= 0 || resolution % 64 != 0) return std::nullopt;
    int seed = json::toInt(json::member(settings, "seed"), -1);
    if (seed == -1) {
        std::random_device random;
        seed = std::uniform_int_distribution(0, std::numeric_limits<int>::max() - 1)(random);
    }
    return Json{{"networkDim", dimension}, {"networkAlpha", alpha},
                {"maxTrainSteps", json::toInt(json::member(settings, "maxTrainSteps"), 1500)},
                {"learningRate", learningRate}, {"resolution", resolution}, {"seed", seed},
                {"trainTextEncoder", json::toBool(json::member(settings, "trainTextEncoder"))}};
}

bool validOutputName(std::string_view name)
{
    return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
        return isDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-';
    });
}

bool validChatMessages(const Json &messages)
{
    if (!messages.is_array() || messages.empty() || messages.size() > MaximumChatMessages
        || json::dump(messages).size() > MaximumChatBytes) return false;
    bool first = true;
    for (const auto &message : messages) {
        const Json &content = json::member(message, "content");
        const auto role = json::toString(json::member(message, "role"));
        if (!message.is_object() || message.size() != 2 || !content.is_string()) return false;
        if (role != "user" && role != "assistant" && (role != "system" || !first)) return false;
        if (role != "assistant" && !filledString(content)) return false;
        first = false;
    }
    return json::toString(json::member(messages.back(), "role")) == "user";
}

bool validChatOverrides(const Json &overrides)
{
    static const StringList allowed{"temperature", "topP", "contextLength", "maxTokens", "penalizeRepeats", "stop", "topK",
        "minP", "repeatPenalty", "seed", "engine", "gpuLayers", "kvCacheLocation", "kvCacheType", "flashAttention", "jsonSchema",
        "reasoning", "dryMultiplier", "dryBase", "dryAllowedLength", "dryPenaltyLastN", "xtcProbability", "xtcThreshold",
        "chatTemplate"};
    if (!hasOnly(overrides, allowed)) return false;
    if (json::has(overrides, "stop") && !validStops(json::member(overrides, "stop"))) return false;
    // A constrained reply is one JSON document; cutting it at a stop string would break it.
    if (const Json &schema = json::member(overrides, "jsonSchema"); json::has(overrides, "jsonSchema")
        && (!schema.is_object() || json::has(overrides, "stop") || json::dump(schema).size() > MaximumChatSchemaBytes)) return false;
    const auto layers = json::toString(json::member(overrides, "gpuLayers"));
    return booleanOrAbsent(overrides, "penalizeRepeats")
        && numberOrAbsent(overrides, "topK", 0, 1000, true)
        && numberOrAbsent(overrides, "minP", 0, 1)
        && numberOrAbsent(overrides, "repeatPenalty", 1, 2)
        && seedOrAbsent(overrides)
        && choiceOrAbsent(overrides, "flashAttention", {"auto", "on", "off"})
        && choiceOrAbsent(overrides, "reasoning", {"off", "on"})
        && numberOrAbsent(overrides, "dryMultiplier", 0, 10)
        && numberOrAbsent(overrides, "dryBase", 1, 10)
        && numberOrAbsent(overrides, "dryAllowedLength", 0, 100, true)
        && numberOrAbsent(overrides, "dryPenaltyLastN", -1, 131072, true)
        && numberOrAbsent(overrides, "xtcProbability", 0, 1)
        && numberOrAbsent(overrides, "xtcThreshold", 0, 1)
        // The name is checked against llama.cpp's built-in list once the engine is known.
        && stringOrAbsent(overrides, "chatTemplate")
        && choiceOrAbsent(overrides, "engine", {"server", "completion"})
        && (layers == "all" || layers == "auto" || numberOrAbsent(overrides, "gpuLayers", 0, 999, true))
        && choiceOrAbsent(overrides, "kvCacheLocation", {"gpu", "ram"})
        && choiceOrAbsent(overrides, "kvCacheType", {"f16", "q8_0", "q4_0"});
}

std::optional<int> sigmaSteps(std::string_view sigmas)
{
    const auto values = text::split(sigmas, ',');
    if (values.size() < 2 || !std::ranges::all_of(values, isDecimal)) return std::nullopt;
    return static_cast<int>(values.size()) - 1;
}
} // namespace nukleus
