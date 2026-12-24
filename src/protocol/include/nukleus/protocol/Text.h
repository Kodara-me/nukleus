#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus::text
{
// Without the Unicode white space at both ends.
std::string trimmed(std::string_view value);
bool isBlank(std::string_view value);
// Length in UTF-16 code units: the protocol's character limits are counted this way.
std::size_t length(std::string_view value);
// Lower case for comparing names: Latin, Greek and Cyrillic letters; other characters are kept.
std::string folded(std::string_view value);
bool equalsIgnoringCase(std::string_view left, std::string_view right);
bool containsIgnoringCase(std::string_view value, std::string_view part);
// The last bytes of value, at most maximum, starting at a whole character.
std::string tail(std::string_view value, std::size_t maximum);
std::string join(const std::vector<std::string> &parts, std::string_view separator);
std::vector<std::string> split(std::string_view value, char separator);
// A decimal number with at most precision significant digits, whatever the locale: "0.8", "1e-07".
std::string number(double value, int precision);
// The shortest text that reads back as the same number, without an exponent when fixed is set.
std::string number(double value, bool fixed = false);
} // namespace nukleus::text
