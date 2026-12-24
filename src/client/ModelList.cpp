#include "ModelList.h"

#include <nukleus/protocol/Text.h>

namespace nukleus
{
const Json &modelsOf(const Json &list, std::string_view category)
{
    for (const auto &entry : json::array(json::member(list, "categories")))
        if (json::toString(json::member(entry, "category")) == category) return json::array(json::member(entry, "models"));
    return json::array(json::member(list, ""));
}

std::string modelId(const Json &model) { return json::toString(json::member(model, "id")); }

std::string modelLabel(const Json &model)
{
    const auto name = text::trimmed(json::toString(json::member(model, "displayName")));
    return name.empty() ? json::toString(json::member(model, "fileName")) : name;
}
} // namespace nukleus
