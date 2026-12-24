#include "Url.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <charconv>

namespace nukleus
{
namespace
{
int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool isEscape(std::string_view text, std::size_t index)
{
    return index + 2 < text.size() && text[index] == '%' && hexValue(text[index + 1]) >= 0 && hexValue(text[index + 2]) >= 0;
}

std::string decoded(std::string_view text)
{
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!isEscape(text, i)) { result += text[i]; continue; }
        result += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
        i += 2;
    }
    return result;
}

// Keeps the escapes the text already has.
std::string encodedPart(std::string_view text)
{
    static constexpr char Digits[] = "0123456789ABCDEF";
    static constexpr std::string_view Allowed = "-._~!$&'()*+,;=:@/?";
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool alphanumeric = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (alphanumeric || Allowed.find(c) != std::string_view::npos || isEscape(text, i)) { result += c; continue; }
        const auto byte = static_cast<unsigned char>(c);
        result += {'%', Digits[byte >> 4], Digits[byte & 0xF]};
    }
    return result;
}
} // namespace

std::optional<Url> Url::parse(std::string_view input)
{
    const auto trimmed = text::trimmed(input);
    std::string_view rest = trimmed;
    const auto colon = rest.find(':');
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;
    Url url;
    url.scheme = text::folded(rest.substr(0, colon));
    if (url.scheme.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789+-.") != std::string::npos) return std::nullopt;
    rest.remove_prefix(colon + 1);
    if (const auto hash = rest.find('#'); hash != std::string_view::npos) {
        url.fragment = rest.substr(hash + 1);
        rest = rest.substr(0, hash);
    }
    if (const auto mark = rest.find('?'); mark != std::string_view::npos) {
        url.query = rest.substr(mark + 1);
        rest = rest.substr(0, mark);
    }
    if (!rest.starts_with("//")) { url.path = rest; return url; }
    rest.remove_prefix(2);
    const auto slash = rest.find('/');
    auto authority = rest.substr(0, slash);
    if (slash != std::string_view::npos) url.path = rest.substr(slash);
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        url.userInfo = authority.substr(0, at);
        authority.remove_prefix(at + 1);
    }
    const auto bracket = authority.rfind(']');
    const auto portMark = authority.rfind(':');
    if (portMark != std::string_view::npos && (bracket == std::string_view::npos || portMark > bracket)) {
        const auto digits = authority.substr(portMark + 1);
        if (!digits.empty()) {
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), url.port);
            if (error != std::errc() || end != digits.data() + digits.size() || url.port < 0 || url.port > 65535) return std::nullopt;
        }
        authority = authority.substr(0, portMark);
    }
    if (authority.starts_with('[') && authority.ends_with(']')) authority = authority.substr(1, authority.size() - 2);
    url.host = text::folded(authority);
    if (url.host.find_first_of(" \"<>\\^`{|}%[]") != std::string::npos) return std::nullopt;
    return url;
}

std::vector<std::string> Url::pathSegments() const
{
    auto segments = text::split(decoded(path), '/');
    std::erase(segments, std::string());
    return segments;
}

std::string Url::fileName() const
{
    const auto segments = pathSegments();
    return segments.empty() ? std::string() : segments.back();
}

files::Path Url::localPath() const
{
    auto name = decoded(path);
#ifdef _WIN32
    // "/C:/models/a.gguf"
    if (name.size() > 2 && name.front() == '/' && name[2] == ':') name.erase(0, 1);
#endif
    return files::fromUtf8(name);
}

std::string Url::encoded() const
{
    std::string result = scheme + "://" + (host.find(':') == std::string::npos ? host : "[" + host + "]");
    if (port >= 0) result += ":" + std::to_string(port);
    result += path.empty() ? "/" : encodedPart(path);
    if (query) result += "?" + encodedPart(*query);
    return result;
}
} // namespace nukleus
