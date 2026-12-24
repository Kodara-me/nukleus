#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus::web
{
struct MultipartFile
{
    std::string name; // The form field.
    std::string fileName;
    std::string data;
};

struct MultipartForm
{
    std::map<std::string, std::string, std::less<>> fields;
    std::vector<MultipartFile> files;

    // Empty when the form has no such field.
    std::string field(std::string_view name) const;
};

// Parses a `multipart/form-data` body. Nothing when the content type has no boundary or the body is malformed.
std::optional<MultipartForm> parseMultipart(std::string_view contentType, std::string_view body);
} // namespace nukleus::web
