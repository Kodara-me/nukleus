#include "ImageHeader.h"

#include <cstdint>

namespace nukleus
{
namespace
{
// The big-endian number at an offset; missing bytes read as zero.
std::uint32_t bigEndian(std::string_view bytes, std::size_t offset, int size)
{
    std::uint32_t value = 0;
    for (int i = 0; i < size; ++i, ++offset)
        value = (value << 8) | (offset < bytes.size() ? static_cast<unsigned char>(bytes[offset]) : 0U);
    return value;
}

std::optional<ImageSize> validSize(std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0 || width > 65535 || height > 65535) return std::nullopt;
    return ImageSize{static_cast<int>(width), static_cast<int>(height)};
}

std::optional<ImageSize> jpegSize(std::string_view bytes)
{
    std::size_t position = 2;
    while (position + 4 <= bytes.size()) {
        if (bigEndian(bytes, position, 1) != 0xFF) return std::nullopt;
        const auto marker = bigEndian(bytes, position + 1, 1);
        if (marker == 0xFF) { ++position; continue; }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) { position += 2; continue; }
        if (marker == 0xD9 || marker == 0xDA) return std::nullopt;
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            if (position + 9 > bytes.size()) return std::nullopt;
            return validSize(bigEndian(bytes, position + 7, 2), bigEndian(bytes, position + 5, 2));
        }
        position += 2 + bigEndian(bytes, position + 2, 2);
    }
    return std::nullopt;
}
} // namespace

std::string_view imageMimeType(std::string_view bytes)
{
    if (bytes.starts_with("\x89PNG\r\n\x1a\n")) return "image/png";
    if (bytes.starts_with("\xff\xd8\xff")) return "image/jpeg";
    return {};
}

std::optional<ImageSize> imageSize(std::string_view bytes)
{
    const auto type = imageMimeType(bytes);
    if (type == "image/jpeg") return jpegSize(bytes);
    if (type != "image/png" || bytes.size() < 24 || bytes.substr(12, 4) != "IHDR") return std::nullopt;
    return validSize(bigEndian(bytes, 16, 4), bigEndian(bytes, 20, 4));
}
} // namespace nukleus
