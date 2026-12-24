#pragma once

#include <nukleus/protocol/Json.h>

#include <string>
#include <string_view>

// Reads the "models.list.result" message.
namespace nukleus
{
// The models of one category; an empty array when there are none.
const Json &modelsOf(const Json &list, std::string_view category);
std::string modelId(const Json &model);
// The name people gave the model, or its file name.
std::string modelLabel(const Json &model);
} // namespace nukleus
