#pragma once

#include <string_view>

namespace nukleus::web
{
struct StaticFile
{
    std::string_view content;
    std::string_view mimeType;
};

// A file of the interface, built into the program. Null when there is none at this path.
const StaticFile *staticFile(std::string_view path);
} // namespace nukleus::web
