#include "Multipart.h"

#include "HostRules.h"

#include <nukleus/protocol/Text.h>

namespace nukleus::web
{
namespace
{
constexpr std::size_t MaximumBoundaryLength = 200;
constexpr std::string_view Spaces = " \t\r\n\v\f";

std::string boundaryOf(std::string_view contentType)
{
    const auto lower = lowerAscii(contentType);
    if (!text::trimmed(lower).starts_with("multipart/form-data")) return {};
    const auto start = lower.find("boundary=");
    if (start == std::string::npos) return {};
    const auto value = contentType.substr(start + 9);
    if (value.starts_with('"')) {
        const auto end = value.find('"', 1);
        return end == std::string_view::npos ? std::string() : std::string(value.substr(1, end - 1));
    }
    return std::string(value.substr(0, value.find_first_of("; \t\r\n\v\f")));
}

// The value of name="value" in a header; quotes are required.
std::string parameter(std::string_view header, std::string_view name)
{
    const auto lower = lowerAscii(header);
    const auto wanted = std::string(name) + "=\"";
    for (std::size_t position = 0; position != std::string::npos; position = lower.find(';', position)) {
        if (position > 0) ++position;
        const auto start = lower.find_first_not_of(Spaces, position);
        if (start == std::string::npos) break;
        if (lower.compare(start, wanted.size(), wanted) != 0) { position = start; continue; }
        const auto value = header.substr(start + wanted.size());
        const auto end = value.find('"');
        return end == std::string_view::npos ? std::string() : std::string(value.substr(0, end));
    }
    return {};
}

std::string dispositionOf(std::string_view headers)
{
    std::string disposition;
    for (const auto &line : text::split(headers, '\n')) {
        const auto trimmed = text::trimmed(line);
        if (lowerAscii(trimmed).starts_with("content-disposition:")) disposition = text::trimmed(std::string_view(trimmed).substr(20));
    }
    return disposition;
}
} // namespace

std::string MultipartForm::field(std::string_view name) const
{
    const auto found = fields.find(name);
    return found == fields.end() ? std::string() : found->second;
}

std::optional<MultipartForm> parseMultipart(std::string_view contentType, std::string_view body)
{
    const auto boundary = boundaryOf(contentType);
    if (boundary.empty() || boundary.size() > MaximumBoundaryLength) return std::nullopt;
    const auto delimiter = "--" + boundary;
    if (!body.starts_with(delimiter)) return std::nullopt;
    MultipartForm form;
    std::size_t start = delimiter.size();
    while (body.substr(start, 2) != "--") {
        if (body.substr(start, 2) != "\r\n") return std::nullopt;
        start += 2;
        const auto next = body.find("\r\n" + delimiter, start);
        if (next == std::string_view::npos) return std::nullopt;
        const auto part = body.substr(start, next - start);
        const auto headerEnd = part.find("\r\n\r\n");
        if (headerEnd == std::string_view::npos) return std::nullopt;
        const auto disposition = dispositionOf(part.substr(0, headerEnd));
        const auto name = parameter(disposition, "name");
        if (name.empty()) return std::nullopt;
        std::string data(part.substr(headerEnd + 4));
        if (lowerAscii(disposition).find("filename=") != std::string::npos)
            form.files.push_back({name, parameter(disposition, "filename"), std::move(data)});
        else
            form.fields[name] = std::move(data);
        start = next + 2 + delimiter.size();
    }
    return form;
}
} // namespace nukleus::web
