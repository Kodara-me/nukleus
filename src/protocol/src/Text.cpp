#include <nukleus/protocol/Text.h>

#include <charconv>

namespace nukleus::text
{
namespace
{
bool isContinuation(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) == 0x80; }

// The size in bytes of the white-space character at the start of value, 0 when it starts with another one.
std::size_t leadingSpace(std::string_view value)
{
    if (value.empty()) return 0;
    const unsigned char first = value.front();
    if (first == ' ' || (first >= '\t' && first <= '\r')) return 1;
    const auto starts = [value](std::string_view prefix) { return value.starts_with(prefix); };
    if (starts("\xC2\x85") || starts("\xC2\xA0")) return 2; // U+0085, U+00A0
    if (starts("\xE1\x9A\x80") || starts("\xE2\x81\x9F") || starts("\xE3\x80\x80")) return 3; // U+1680, U+205F, U+3000
    if (value.size() >= 3 && starts("\xE2\x80")) {
        const unsigned char last = value[2];
        // U+2000-U+200A, U+2028, U+2029 and U+202F
        if ((last >= 0x80 && last <= 0x8A) || last == 0xA8 || last == 0xA9 || last == 0xAF) return 3;
    }
    return 0;
}
} // namespace

std::string trimmed(std::string_view value)
{
    while (const auto size = leadingSpace(value)) value.remove_prefix(size);
    while (!value.empty()) {
        auto start = value.size() - 1;
        while (start > 0 && isContinuation(value[start])) --start;
        const auto last = value.substr(start);
        if (leadingSpace(last) != last.size()) break;
        value.remove_suffix(last.size());
    }
    return std::string(value);
}

bool isBlank(std::string_view value)
{
    while (const auto size = leadingSpace(value)) value.remove_prefix(size);
    return value.empty();
}

std::size_t length(std::string_view value)
{
    std::size_t units = 0;
    for (const char byte : value) {
        if (isContinuation(byte)) continue;
        units += static_cast<unsigned char>(byte) >= 0xF0 ? 2 : 1; // Outside the basic plane: a surrogate pair.
    }
    return units;
}

std::string folded(std::string_view value)
{
    std::string result(value);
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto lead = static_cast<unsigned char>(result[i]);
        if (lead >= 'A' && lead <= 'Z') result[i] = static_cast<char>(lead + ('a' - 'A'));
        if (lead < 0xC3 || lead > 0xD0 || i + 1 >= result.size() || !isContinuation(result[i + 1])) continue;
        // A two-byte character, U+00C0 to U+043F.
        unsigned code = ((lead & 0x1FU) << 6) | (static_cast<unsigned char>(result[i + 1]) & 0x3FU);
        const bool upper = (code >= 0xC0 && code <= 0xDE && code != 0xD7) || (code >= 0x391 && code <= 0x3A9)
            || (code >= 0x410 && code <= 0x42F);
        const bool evenUpper = (code >= 0x100 && code <= 0x137 && code != 0x130) || (code >= 0x14A && code <= 0x177);
        const bool oddUpper = (code >= 0x139 && code <= 0x148) || (code >= 0x179 && code <= 0x17E);
        if (upper) code += 0x20;
        else if (code >= 0x400 && code <= 0x40F) code += 0x50;
        else if ((evenUpper && code % 2 == 0) || (oddUpper && code % 2 == 1)) ++code;
        result[i] = static_cast<char>(0xC0 | (code >> 6));
        result[++i] = static_cast<char>(0x80 | (code & 0x3F));
    }
    return result;
}

bool equalsIgnoringCase(std::string_view left, std::string_view right) { return folded(left) == folded(right); }

bool containsIgnoringCase(std::string_view value, std::string_view part)
{
    return folded(value).find(folded(part)) != std::string::npos;
}

std::string tail(std::string_view value, std::size_t maximum)
{
    if (value.size() <= maximum) return std::string(value);
    value.remove_prefix(value.size() - maximum);
    while (!value.empty() && isContinuation(value.front())) value.remove_prefix(1);
    return std::string(value);
}

std::string join(const std::vector<std::string> &parts, std::string_view separator)
{
    std::string result;
    for (const auto &part : parts) {
        if (&part != &parts.front()) result += separator;
        result += part;
    }
    return result;
}

std::vector<std::string> split(std::string_view value, char separator)
{
    std::vector<std::string> parts;
    for (;;) {
        const auto end = value.find(separator);
        parts.emplace_back(value.substr(0, end));
        if (end == std::string_view::npos) return parts;
        value.remove_prefix(end + 1);
    }
}

std::string number(double value, int precision)
{
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general, precision);
    return {buffer, result.ptr};
}

std::string number(double value, bool fixed)
{
    char buffer[400]; // A fixed double takes up to 309 digits.
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value,
                                      fixed ? std::chars_format::fixed : std::chars_format::general);
    return {buffer, result.ptr};
}
} // namespace nukleus::text
