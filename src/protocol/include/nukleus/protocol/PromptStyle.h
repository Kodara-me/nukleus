#pragma once

#include <nukleus/protocol/Json.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
struct PromptStyle
{
    std::string id;
    std::string name;
    std::string positivePrefix;
    std::string negativePrefix;
    bool operator==(const PromptStyle &) const = default;
};

bool validatePromptStyles(const std::vector<PromptStyle> &styles, std::string *error = nullptr);
std::optional<std::vector<PromptStyle>> promptStylesFromJson(const Json &value, std::string *error = nullptr);
Json promptStylesToJson(const std::vector<PromptStyle> &styles);
std::vector<PromptStyle> starterPromptStyles();
std::string composeStyledPrompt(std::string_view prefix, std::string_view prompt);
} // namespace nukleus
