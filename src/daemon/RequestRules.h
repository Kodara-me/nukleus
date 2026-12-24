#pragma once

#include <nukleus/protocol/ModelOptions.h>

#include <optional>
#include <string_view>

// The shape of job requests: known keys, types and ranges. What depends on the installed models is checked by the
// daemon.
namespace nukleus
{
constexpr int MaximumTrainingImages = 64;
constexpr int MaximumTrainingCaptionLength = 1000;
constexpr int MaximumChatImages = 8;
constexpr std::size_t MaximumPromptBytes = 64 * 1024;

bool contains(const StringList &list, std::string_view value);
// True when every member of the object is one of the names.
bool hasOnly(const Json &object, const StringList &names);
// True when the member is absent, or a finite number within [minimum, maximum], whole when integer is set.
bool numberOrAbsent(const Json &object, std::string_view key, double minimum, double maximum, bool integer = false);
bool stringOrAbsent(const Json &object, std::string_view key);
bool booleanOrAbsent(const Json &object, std::string_view key);
// True for a seed option: -1 (random) or a non-negative int.
bool seedOrAbsent(const Json &object);
// True when the text holds sd-cli's LoRA syntax, which only the service may write.
bool mentionsLoraTag(const Json &text);

// Options of image.generate and image.edit.
bool validGenerationOptions(const Json &options);
// The settings of a lora.train request with their defaults applied and a random seed in place of -1, or nothing
// when a key or a value is invalid.
std::optional<Json> trainingSettings(const Json &settings);
// A lora.train output name: 1 to 64 characters of A-Z, a-z, 0-9, _ and -.
bool validOutputName(std::string_view name);
// text.chat messages: an optional leading system message, then user/assistant turns ending with the user.
bool validChatMessages(const Json &messages);
// The parameters of text.chat; sampling values are checked with the model options.
bool validChatOverrides(const Json &overrides);
// The number of steps a comma-separated list of numeric sigmas fixes; nothing for one value or a preset name.
std::optional<int> sigmaSteps(std::string_view sigmas);
} // namespace nukleus
