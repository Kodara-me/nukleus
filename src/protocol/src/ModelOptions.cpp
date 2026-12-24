#include <nukleus/protocol/ModelOptions.h>

#include <algorithm>
#include <optional>

namespace nukleus
{
namespace
{
using Kind = AnimationOptionKind;

bool contains(const StringList &list, std::string_view value) { return std::ranges::find(list, value) != list.end(); }

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlphanumeric(char c) { return isDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

bool consistsOf(std::string_view value, std::string_view punctuation)
{
    return std::ranges::all_of(value, [punctuation](char c) { return isAlphanumeric(c) || punctuation.find(c) != std::string_view::npos; });
}

template<typename Check>
bool everyItem(std::string_view list, char separator, Check check)
{
    for (;;) {
        const auto end = list.find(separator);
        if (!check(list.substr(0, end))) return false;
        if (end == std::string_view::npos) return true;
        list.remove_prefix(end + 1);
    }
}

// Digits with an optional decimal part.
bool isDecimal(std::string_view value)
{
    const auto point = value.find('.');
    const auto whole = value.substr(0, point);
    const auto digits = [](std::string_view part) { return !part.empty() && std::ranges::all_of(part, isDigit); };
    return digits(whole) && (point == std::string_view::npos || digits(value.substr(point + 1)));
}

bool isKeyValue(std::string_view value)
{
    const auto equals = value.find('=');
    return equals != std::string_view::npos && equals > 0 && consistsOf(value.substr(0, equals), "_.+-")
        && consistsOf(value.substr(equals + 1), "_.:&+-");
}

bool isTileSize(std::string_view value)
{
    const auto cross = value.find('x');
    return isDecimal(value.substr(0, cross)) && (cross == std::string_view::npos || isDecimal(value.substr(cross + 1)));
}

bool isSigma(std::string_view value)
{
    if (value.starts_with('-')) value.remove_prefix(1);
    return isDecimal(value);
}

// Free-form values never name a file or a network endpoint: no slash, space or quote can appear.
// Returns the text to check further, or nothing. One final line break is accepted, as it always was.
std::optional<std::string_view> safeText(const Json &value)
{
    if (!value.is_string()) return std::nullopt;
    std::string_view text = value.get_ref<const std::string &>();
    if (text.size() > 256) return std::nullopt;
    if (text.ends_with('\n')) text.remove_suffix(1);
    if (text.empty() || !consistsOf(text, "_.,=:&+-")) return std::nullopt;
    return text;
}

bool validAnimationValue(const AnimationOption &option, const Json &value, const HelpChoices *helpChoices)
{
    const auto listed = [&] {
        if (!helpChoices) return true;
        const auto names = helpChoices->find(option.choicesFlag);
        return names != helpChoices->end() && contains(names->second, value.get_ref<const std::string &>());
    };
    const auto inRange = [&option](const Json &item, bool integer) {
        return json::isNumberIn(item, option.minimum, option.maximum, integer);
    };
    const auto text = safeText(value);
    switch (option.kind) {
    case Kind::Integer:
        return inRange(value, true) && (option.multipleOf <= 0 || json::toInt(value) % option.multipleOf == 0)
            // --high-noise-steps takes -1 (automatic split) or a positive count.
            && !(option.key == "highNoiseSteps" && json::toInt(value) == 0);
    case Kind::Number: return inRange(value, false);
    case Kind::Flag:
    case Kind::Boolean: return value.is_boolean();
    case Kind::Choice:
    case Kind::Container: return value.is_string() && contains(option.choices, value.get_ref<const std::string &>());
    case Kind::SdCliChoice: return text && listed();
    case Kind::Text: return text.has_value();
    case Kind::KeyValueList: return text && everyItem(*text, ',', isKeyValue);
    case Kind::BinaryMask:
        return text && everyItem(*text, ',', [](std::string_view item) { return item == "0" || item == "1"; });
    case Kind::TileSize: return text && isTileSize(*text);
    case Kind::NumberOrText: return inRange(value, false) || text;
    case Kind::IntegerList:
        return value.is_array() && !value.empty() && value.size() <= 64
            && std::ranges::all_of(value, [&](const Json &item) { return inRange(item, true); });
    case Kind::Sigmas:
        return text && (everyItem(*text, ',', isSigma) || (consistsOf(*text, "_.+-") && listed()));
    case Kind::LoraWeights:
        if (!value.is_object()) return false;
        for (const auto &[key, weight] : value.items())
            if ((key != "lowNoise" && key != "highNoise") || !inRange(weight, false)) return false;
        return true;
    }
    return false;
}

AnimationOption option(std::string key, std::string group, std::string flag, Kind kind,
                       double minimum = 0, double maximum = 0, StringList choices = {})
{
    return {std::move(key), std::move(group), std::move(flag), kind, minimum, maximum, 0, std::move(choices)};
}

AnimationOption helpChoice(std::string key, std::string group, std::string flag, std::string choicesFlag,
                           Kind kind = Kind::SdCliChoice)
{
    auto value = option(std::move(key), std::move(group), std::move(flag), kind);
    value.choicesFlag = std::move(choicesFlag);
    return value;
}

AnimationOption dimension(std::string key, std::string flag)
{
    auto value = option(std::move(key), "Video", std::move(flag), Kind::Integer, 64, 4096);
    value.multipleOf = 16;
    return value;
}

bool validImageOptions(const Json &options)
{
    const auto &width = json::member(options, "width");
    const auto validFlag = [&options](std::string_view key) { return !json::has(options, key) || json::member(options, key).is_boolean(); };
    const auto validId = [&options](std::string_view key) { return !json::has(options, key) || json::member(options, key).is_string(); };
    const auto choice = [&options](std::string_view key, const StringList &choices) {
        return json::member(options, key).is_string() && contains(choices, json::toString(json::member(options, key)));
    };
    const auto &clipSkip = json::member(options, "clipSkip");
    return validFlag("canEdit") && validFlag("canGenerate")
        && (json::toBool(json::member(options, "canEdit"), true) || json::toBool(json::member(options, "canGenerate"), true))
        && validId("vaeModelId") && validId("textEncoderModelId")
        && (!json::has(options, "promptFormat") || choice("promptFormat", modelPromptFormats()))
        && json::isNumberIn(width, 256, 2048, true) && json::toInt(width) % 256 == 0
        && json::isNumberIn(json::member(options, "height"), json::toInt(width), json::toInt(width), true)
        && json::isNumberIn(json::member(options, "steps"), 1, 200, true)
        && json::isNumberIn(json::member(options, "cfgScale"), 0, 100)
        && (!json::has(options, "clipSkip") || (json::isNumberIn(clipSkip, -1, 12, true) && json::toInt(clipSkip) != 0))
        && choice("sampler", modelSamplers()) && choice("scheduler", modelSchedulers());
}

bool validLlmOptions(const Json &options)
{
    const auto validFlag = [&options](std::string_view key) { return !json::has(options, key) || json::member(options, key).is_boolean(); };
    const auto &topP = json::member(options, "topP");
    const auto &contextLength = json::member(options, "contextLength");
    return validFlag("canBeTextEncoder") && std::ranges::all_of(exclusiveLlmRoles(), validFlag)
        && json::isNumberIn(json::member(options, "temperature"), 0, 2)
        && json::isNumberIn(topP, 0, 1) && json::toDouble(topP) != 0
        && json::isNumberIn(contextLength, 256, 131072, true)
        && json::isNumberIn(json::member(options, "maxTokens"), 1, json::toDouble(contextLength), true);
}

bool validAnimationDefaults(const Json &options)
{
    // Any subset of image.animate's parameters may be a model default (sd-cli names are checked by the service).
    auto parameters = options;
    for (const auto *key : {"vaeModelId", "textEncoderModelId"}) {
        if (json::toString(json::member(options, key)).empty()) return false;
        parameters.erase(key);
    }
    return validateAnimationParameters(parameters);
}
} // namespace

const StringList &modelSamplers()
{
    static const StringList names{"", "euler", "euler_a", "heun", "dpm2", "dpm++2m", "lcm"};
    return names;
}

const StringList &modelSchedulers()
{
    static const StringList names{"", "discrete", "karras", "exponential", "ays", "sgm_uniform", "simple"};
    return names;
}

const StringList &modelPromptFormats()
{
    static const StringList names{"natural", "phrases", "tags"};
    return names;
}

const StringList &exclusiveLlmRoles()
{
    static const StringList names{"defaultPromptEnhancer", "defaultPromptTranslator", "defaultImageDescriber"};
    return names;
}

Json defaultModelOptions(std::string_view category)
{
    if (category == "image-generation")
        return {{"width", 1024}, {"height", 1024}, {"steps", 28}, {"cfgScale", 7}, {"sampler", ""}, {"scheduler", ""},
                {"canEdit", true}, {"canGenerate", true}, {"vaeModelId", ""}, {"textEncoderModelId", ""},
                {"promptFormat", "phrases"}};
    if (category == "llm-chat")
        return {{"temperature", 0.8}, {"topP", 0.95}, {"contextLength", 4096}, {"maxTokens", 1024},
                {"canBeTextEncoder", false}, {"defaultPromptEnhancer", false}, {"defaultPromptTranslator", false},
                {"defaultImageDescriber", false}};
    if (category == "companion") return {{"subtype", "vae"}};
    // Both IDs are required: an animation model names its installed VAE and T5-XXL text-encoder companions.
    if (category == "animation") return {{"vaeModelId", ""}, {"textEncoderModelId", ""}};
    return Json::object();
}

bool validateModelOptions(std::string_view category, const Json &options, std::string *error)
{
    const auto fail = [error] {
        if (error) *error = "Invalid recommended options for this model category";
        return false;
    };
    if (!options.is_object()) return fail();
    if (category == "upscaler") return options.empty() || fail();
    const auto defaults = defaultModelOptions(category);
    if (defaults.empty()) return fail();
    static const StringList optional{"canEdit", "canGenerate", "vaeModelId", "textEncoderModelId", "promptFormat"};
    const bool image = category == "image-generation";
    const bool llm = category == "llm-chat";
    const bool animation = category == "animation";
    for (const auto &[key, value] : defaults.items()) {
        const bool required = !(image && contains(optional, key))
            && !(llm && (key == "canBeTextEncoder" || contains(exclusiveLlmRoles(), key)));
        if (required && !options.contains(key)) return fail();
    }
    if (!animation)
        for (const auto &[key, value] : options.items())
            if (!defaults.contains(key) && !(image && key == "clipSkip")) return fail();
    static const StringList subtypes{"vae", "mmproj", "t5xxl", "controlnet", "lora"};
    const bool valid = image ? validImageOptions(options)
        : llm ? validLlmOptions(options)
        : animation ? validAnimationDefaults(options)
        : contains(subtypes, json::toString(json::member(options, "subtype")));
    return valid || fail();
}

const std::vector<AnimationOption> &animationOptions()
{
    static const std::vector<AnimationOption> options{
        dimension("width", "-W"),
        dimension("height", "-H"),
        option("videoFrames", "Video", "--video-frames", Kind::Integer, 1, 1024),
        option("fps", "Video", "--fps", Kind::Integer, 1, 120),
        option("container", "Video", {}, Kind::Container, 0, 0, {"webm", "webp", "avi", "mp4"}),
        option("compressionQuality", "Video", "--compression-quality", Kind::Integer, 0, 100),
        option("pingPong", "Video", {}, Kind::Boolean),
        option("steps", "Sampling", "--steps", Kind::Integer, 1, 200),
        option("highNoiseSteps", "Sampling", "--high-noise-steps", Kind::Integer, -1, 200),
        option("cfgScale", "Sampling", "--cfg-scale", Kind::Number, 0, 100),
        option("highNoiseCfgScale", "Sampling", "--high-noise-cfg-scale", Kind::Number, 0, 100),
        option("imgCfgScale", "Sampling", "--img-cfg-scale", Kind::Number, 0, 100),
        option("highNoiseImgCfgScale", "Sampling", "--high-noise-img-cfg-scale", Kind::Number, 0, 100),
        option("guidance", "Sampling", "--guidance", Kind::Number, 0, 100),
        option("highNoiseGuidance", "Sampling", "--high-noise-guidance", Kind::Number, 0, 100),
        helpChoice("sampler", "Sampling", "--sampling-method", "--sampling-method"),
        helpChoice("highNoiseSampler", "Sampling", "--high-noise-sampling-method", "--high-noise-sampling-method"),
        helpChoice("scheduler", "Sampling", "--scheduler", "--scheduler"),
        helpChoice("sigmas", "Sampling", "--sigmas", "--sigmas", Kind::Sigmas),
        option("eta", "Sampling", "--eta", Kind::Number, 0, 10),
        option("highNoiseEta", "Sampling", "--high-noise-eta", Kind::Number, 0, 10),
        option("flowShift", "Sampling", "--flow-shift", Kind::Number, 0, 100),
        option("moeBoundary", "Sampling", "--moe-boundary", Kind::Number, 0, 1),
        option("strength", "Sampling", "--strength", Kind::Number, 0, 1),
        option("slgScale", "Sampling", "--slg-scale", Kind::Number, 0, 100),
        option("highNoiseSlgScale", "Sampling", "--high-noise-slg-scale", Kind::Number, 0, 100),
        option("skipLayers", "Sampling", "--skip-layers", Kind::IntegerList, 0, 255),
        option("highNoiseSkipLayers", "Sampling", "--high-noise-skip-layers", Kind::IntegerList, 0, 255),
        option("skipLayerStart", "Sampling", "--skip-layer-start", Kind::Number, 0, 1),
        option("skipLayerEnd", "Sampling", "--skip-layer-end", Kind::Number, 0, 1),
        option("highNoiseSkipLayerStart", "Sampling", "--high-noise-skip-layer-start", Kind::Number, 0, 1),
        option("highNoiseSkipLayerEnd", "Sampling", "--high-noise-skip-layer-end", Kind::Number, 0, 1),
        option("extraSampleArgs", "Sampling", "--extra-sample-args", Kind::KeyValueList),
        option("rng", "Sampling", "--rng", Kind::Choice, 0, 0, {"std_default", "cuda", "cpu"}),
        option("samplerRng", "Sampling", "--sampler-rng", Kind::Choice, 0, 0, {"std_default", "cuda", "cpu"}),
        helpChoice("prediction", "Sampling", "--prediction", "--prediction"),
        option("loraWeights", "LoRA", {}, Kind::LoraWeights, -10, 10),
        option("loraApplyMode", "LoRA", "--lora-apply-mode", Kind::Choice, 0, 0, {"auto", "immediately", "at_runtime"}),
        option("cacheMode", "Cache", "--cache-mode", Kind::Choice, 0, 0,
               {"easycache", "ucache", "dbcache", "taylorseer", "cache-dit", "spectrum"}),
        option("cacheOption", "Cache", "--cache-option", Kind::KeyValueList),
        option("scmMask", "Cache", "--scm-mask", Kind::BinaryMask),
        option("scmPolicy", "Cache", "--scm-policy", Kind::Choice, 0, 0, {"dynamic", "static"}),
        option("offloadToCpu", "Memory", "--offload-to-cpu", Kind::Flag),
        option("mmap", "Memory", "--mmap", Kind::Flag),
        option("eagerLoad", "Memory", "--eager-load", Kind::Flag),
        option("disablePrefetch", "Memory", "--disable-prefetch", Kind::Flag),
        option("disableSegmentedCompute", "Memory", "--disable-segmented-compute", Kind::Flag),
        option("flashAttention", "Memory", "--flash-attn", Kind::Text),
        option("convDirect", "Memory", "--conv-direct", Kind::Text),
        option("autoFit", "Memory", "--auto-fit", Kind::Choice, 0, 0, {"on", "off"}),
        option("batchedCfg", "Memory", "--batched-cfg", Kind::Choice, 0, 0, {"on", "off"}),
        option("maxVram", "Memory", "--max-vram", Kind::NumberOrText, -1024, 1024),
        option("backend", "Memory", "--backend", Kind::Text),
        option("paramsBackend", "Memory", "--params-backend", Kind::Text),
        option("splitMode", "Memory", "--split-mode", Kind::Text),
        option("threads", "Memory", "-t", Kind::Integer, -1, 1024),
        option("conditioningCacheSize", "Memory", "--conditioning-cache-size", Kind::Integer, 0, 64),
        helpChoice("weightType", "Memory", "--type", "--type"),
        option("vaeFormat", "Memory", "--vae-format", Kind::Choice, 0, 0, {"auto", "flux", "sd3", "flux2", "wan"}),
        option("linearScale", "Memory", "--linear-scale", Kind::Number, 0, 100),
        option("attnScale", "Memory", "--attn-scale", Kind::Number, 0, 100),
        option("vaeTiling", "VAE tiling", "--vae-tiling", Kind::Flag),
        option("temporalTiling", "VAE tiling", "--temporal-tiling", Kind::Flag),
        option("vaeTileSize", "VAE tiling", "--vae-tile-size", Kind::TileSize),
        option("vaeRelativeTileSize", "VAE tiling", "--vae-relative-tile-size", Kind::TileSize),
        option("vaeTileOverlap", "VAE tiling", "--vae-tile-overlap", Kind::Number, 0, 1),
        option("extraTilingArgs", "VAE tiling", "--extra-tiling-args", Kind::KeyValueList),
    };
    return options;
}

const StringList &animationRequestOptions()
{
    static const StringList names{"modelId", "prompt", "negativePrompt", "seed", "hasEndImage", "parameters"};
    return names;
}

StringList animationHelpChoiceFlags()
{
    StringList flags;
    for (const auto &option : animationOptions())
        if (!option.choicesFlag.empty()) flags.push_back(option.choicesFlag);
    return flags;
}

bool validateAnimationParameters(const Json &parameters, std::string *error, const HelpChoices *helpChoices)
{
    for (const auto &[key, value] : parameters.items()) {
        const auto option = std::ranges::find(animationOptions(), key, &AnimationOption::key);
        if (option == animationOptions().end()) {
            if (error) *error = "Unknown animation option: " + key;
            return false;
        }
        if (!validAnimationValue(*option, value, helpChoices)) {
            if (error) *error = "Invalid value for animation option " + key;
            return false;
        }
    }
    return true;
}
} // namespace nukleus
