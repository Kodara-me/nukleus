#pragma once

#include <optional>
#include <string_view>

// What the first bytes of an uploaded image say, without decoding it.
namespace nukleus
{
struct ImageSize
{
    int width = 0;
    int height = 0;
    bool operator==(const ImageSize &) const = default;
};

// "image/png" or "image/jpeg", the formats every external tool reads; empty for anything else.
std::string_view imageMimeType(std::string_view bytes);
// The pixel size of a PNG (IHDR) or JPEG (SOF); nothing when the headers cannot be read.
std::optional<ImageSize> imageSize(std::string_view bytes);
} // namespace nukleus
