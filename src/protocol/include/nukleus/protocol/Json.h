#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace nukleus
{
// Objects keep their keys sorted, so a document is always written the same way.
using Json = nlohmann::json;

// Protocol v3 reads a member of the wrong type as absent. These helpers keep that rule in one
// place: none of them throws, whatever the value holds.
namespace json
{
constexpr int MaximumDepth = 1024;

// The member named key, or a null value when object is not an object or has no such member.
const Json &member(const Json &object, std::string_view key);
bool has(const Json &object, std::string_view key);

// The value itself when it is an object, or an empty object.
const Json &object(const Json &value);
// The value itself when it is an array, or an empty array.
const Json &array(const Json &value);

std::string toString(const Json &value, std::string_view fallback = {});
bool toBool(const Json &value, bool fallback = false);
double toDouble(const Json &value, double fallback = 0);
// The fallback also stands for a number that is not whole or does not fit an int.
int toInt(const Json &value, int fallback = 0);

// A finite number within [minimum, maximum], whole when integer is set.
bool isNumberIn(const Json &value, double minimum, double maximum, bool integer = false);

// Nothing when the text is not one valid UTF-8 JSON document of at most MaximumDepth levels.
std::optional<Json> parse(std::string_view text);
// Compact, with whole numbers written without a decimal part.
std::string dump(const Json &value);
// Indented, for the files a person may read.
std::string dumpIndented(const Json &value);
} // namespace json
} // namespace nukleus
