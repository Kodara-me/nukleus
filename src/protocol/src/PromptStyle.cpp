#include <nukleus/protocol/PromptStyle.h>
#include <nukleus/protocol/Text.h>

#include <set>

namespace nukleus
{
bool validatePromptStyles(const std::vector<PromptStyle> &styles, std::string *error)
{
    std::set<std::string_view> ids;
    for (const auto &style : styles) {
        if (text::isBlank(style.id) || text::isBlank(style.name)
            || (text::isBlank(style.positivePrefix) && text::isBlank(style.negativePrefix))
            || !ids.insert(style.id).second) {
            if (error) *error = "Styles require unique nonblank IDs, names and at least one prefix";
            return false;
        }
    }
    return true;
}

std::optional<std::vector<PromptStyle>> promptStylesFromJson(const Json &value, std::string *error)
{
    const auto invalid = [error]() -> std::optional<std::vector<PromptStyle>> {
        if (error) *error = "Styles must be an array of objects with string fields";
        return std::nullopt;
    };
    if (!value.is_array()) return invalid();
    std::vector<PromptStyle> styles;
    for (const auto &item : value) {
        for (const auto *key : {"id", "name", "positivePrefix", "negativePrefix"})
            if (!json::member(item, key).is_string()) return invalid();
        styles.push_back({item["id"], item["name"], item["positivePrefix"], item["negativePrefix"]});
    }
    if (!validatePromptStyles(styles, error)) return std::nullopt;
    return styles;
}

Json promptStylesToJson(const std::vector<PromptStyle> &styles)
{
    Json array = Json::array();
    for (const auto &style : styles)
        array.push_back({{"id", style.id}, {"name", style.name},
            {"positivePrefix", style.positivePrefix}, {"negativePrefix", style.negativePrefix}});
    return array;
}

std::vector<PromptStyle> starterPromptStyles()
{
    return {{"photographic", "Photographic", "photorealistic, natural lighting, fine detail", "illustration, painting, cartoon"},
        {"cinematic", "Cinematic", "cinematic lighting, dramatic composition, film still", ""},
        {"illustration", "Illustration", "digital illustration, expressive colors, detailed artwork", "photograph, photorealistic"}};
}

std::string composeStyledPrompt(std::string_view prefix, std::string_view prompt)
{
    const auto first = text::trimmed(prefix);
    const auto second = text::trimmed(prompt);
    return first.empty() || second.empty() ? first + second : first + ", " + second;
}
} // namespace nukleus
