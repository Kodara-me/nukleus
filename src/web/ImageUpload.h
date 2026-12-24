#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nukleus::web
{
constexpr std::size_t MaximumImageBytes = 32 * 1024 * 1024;    // One image.
constexpr std::size_t MaximumJobImageBytes = 96 * 1024 * 1024; // All the images of one job.

struct ImageSize
{
    int width = 0;
    int height = 0;
    friend bool operator==(const ImageSize &, const ImageSize &) = default;
};

struct PreparedImage
{
    std::string data; // The bytes to send to Nukleus.
    ImageSize size;   // The size of the image as sent.
};

// The size an image is scaled down to so that it holds at most pixelBudget pixels: the aspect ratio is kept and
// each side is rounded down to a multiple of 64, at least 64. An image within the budget keeps its size.
ImageSize scaledSize(const ImageSize &size, std::int64_t pixelBudget);

// Decodes the data as PNG or JPEG and, when pixelBudget is positive and the image has more pixels, scales it down
// and encodes it again as PNG; otherwise the data is kept as it is. On failure, returns nothing and the error
// names the image through its label.
std::optional<PreparedImage> prepareImage(std::string_view data, std::string_view label, std::int64_t pixelBudget, std::string *error);
} // namespace nukleus::web
