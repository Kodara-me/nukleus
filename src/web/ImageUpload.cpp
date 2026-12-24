#include "ImageUpload.h"

#include <png.h>

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <vector>

#include <jpeglib.h>

namespace nukleus::web
{
namespace
{
// Refuses a small file that would unfold into gigabytes.
constexpr std::uint64_t MaximumDecodedBytes = 256ULL * 1024 * 1024;

struct Bitmap
{
    ImageSize size;
    int channels = 3; // Red, green, blue and, with 4, alpha.
    std::vector<std::uint8_t> pixels;
};

bool fits(std::uint64_t width, std::uint64_t height)
{
    return width > 0 && height > 0 && width <= 65535 && height <= 65535 && width * height * 4 <= MaximumDecodedBytes;
}

std::optional<Bitmap> decodePng(std::string_view data)
{
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, data.data(), data.size())) return std::nullopt;
    Bitmap bitmap;
    bitmap.channels = image.format & PNG_FORMAT_FLAG_ALPHA ? 4 : 3;
    bitmap.size = {static_cast<int>(image.width), static_cast<int>(image.height)};
    if (!fits(image.width, image.height)) {
        png_image_free(&image);
        return std::nullopt;
    }
    image.format = bitmap.channels == 4 ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;
    image.flags |= PNG_IMAGE_FLAG_16BIT_sRGB; // Otherwise 16-bit values without a gamma are taken as linear light.
    bitmap.pixels.resize(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, bitmap.pixels.data(), 0, nullptr)) return std::nullopt;
    return bitmap;
}

struct JpegFailure
{
    jpeg_error_mgr manager; // First: libjpeg only knows this part.
    std::jmp_buf jump;
};

// Fills the bitmap. No object with a destructor may live here: libjpeg leaves by longjmp.
bool decodeJpeg(jpeg_decompress_struct &decoder, JpegFailure &failure, std::string_view data, Bitmap &bitmap)
{
    if (setjmp(failure.jump)) return false;
    jpeg_create_decompress(&decoder);
    jpeg_mem_src(&decoder, reinterpret_cast<const unsigned char *>(data.data()), static_cast<unsigned long>(data.size()));
    jpeg_read_header(&decoder, TRUE);
    const bool fourInks = decoder.jpeg_color_space == JCS_CMYK || decoder.jpeg_color_space == JCS_YCCK;
    decoder.out_color_space = fourInks ? JCS_CMYK : JCS_RGB;
    if (!fits(decoder.image_width, decoder.image_height)) return false;
    jpeg_start_decompress(&decoder);
    bitmap.size = {static_cast<int>(decoder.output_width), static_cast<int>(decoder.output_height)};
    bitmap.channels = fourInks ? 4 : 3;
    const auto stride = std::size_t(decoder.output_width) * static_cast<std::size_t>(bitmap.channels);
    bitmap.pixels.resize(stride * decoder.output_height);
    while (decoder.output_scanline < decoder.output_height) {
        JSAMPROW row = bitmap.pixels.data() + stride * decoder.output_scanline;
        jpeg_read_scanlines(&decoder, &row, 1);
    }
    jpeg_finish_decompress(&decoder);
    if (!fourInks) return true;
    // The programs that write such files store the inks inverted.
    std::uint8_t *out = bitmap.pixels.data();
    for (const std::uint8_t *in = out, *end = in + bitmap.pixels.size(); in != end; in += 4)
        for (int channel = 0; channel < 3; ++channel) *out++ = static_cast<std::uint8_t>(in[channel] * in[3] / 255);
    bitmap.channels = 3;
    bitmap.pixels.resize(bitmap.pixels.size() / 4 * 3);
    return true;
}

std::optional<Bitmap> decodeJpeg(std::string_view data)
{
    Bitmap bitmap;
    jpeg_decompress_struct decoder{};
    JpegFailure failure{};
    decoder.err = jpeg_std_error(&failure.manager);
    failure.manager.error_exit = [](j_common_ptr common) { std::longjmp(reinterpret_cast<JpegFailure *>(common->err)->jump, 1); };
    failure.manager.output_message = [](j_common_ptr) {};
    const bool decoded = decodeJpeg(decoder, failure, data, bitmap);
    jpeg_destroy_decompress(&decoder);
    if (!decoded) return std::nullopt;
    return bitmap;
}

// How much of each source sample a target sample covers.
struct Share
{
    int first = 0;
    std::vector<float> weights;
};

std::vector<Share> shares(int source, int target)
{
    std::vector<Share> result(static_cast<std::size_t>(target));
    const double step = double(source) / target;
    for (int i = 0; i < target; ++i) {
        const double start = i * step;
        const double end = std::min((i + 1) * step, double(source));
        auto &share = result[static_cast<std::size_t>(i)];
        share.first = std::min(static_cast<int>(start), source - 1);
        for (int sample = share.first; sample < source && (sample < end || share.weights.empty()); ++sample)
            share.weights.push_back(static_cast<float>((std::min(end, sample + 1.0) - std::max(start, double(sample))) / step));
    }
    return result;
}

// Averages the pixels each new pixel covers. Colors count in proportion to their opacity.
Bitmap scaled(const Bitmap &source, const ImageSize &target)
{
    const auto channels = static_cast<std::size_t>(source.channels);
    const auto sourceWidth = static_cast<std::size_t>(source.size.width);
    const auto width = static_cast<std::size_t>(target.width);
    const auto columns = shares(source.size.width, target.width);
    const auto rows = shares(source.size.height, target.height);
    const auto narrowed = [&](int row) {
        std::vector<float> line(width * channels, 0.0F);
        const std::uint8_t *pixels = source.pixels.data() + static_cast<std::size_t>(row) * sourceWidth * channels;
        for (std::size_t x = 0; x < width; ++x) {
            const std::uint8_t *pixel = pixels + static_cast<std::size_t>(columns[x].first) * channels;
            for (const float weight : columns[x].weights) {
                const float opacity = channels == 4 ? weight * static_cast<float>(pixel[3]) / 255.0F : weight;
                for (std::size_t channel = 0; channel < 3; ++channel) line[x * channels + channel] += opacity * static_cast<float>(pixel[channel]);
                if (channels == 4) line[x * channels + 3] += weight * static_cast<float>(pixel[3]);
                pixel += channels;
            }
        }
        return line;
    };
    Bitmap result{target, source.channels, std::vector<std::uint8_t>(width * static_cast<std::size_t>(target.height) * channels)};
    const auto rounded = [](float value) { return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L)); };
    std::vector<float> line;
    int lineRow = -1; // Neighboring rows share a source row.
    for (std::size_t y = 0; y < rows.size(); ++y) {
        std::vector<float> sum(width * channels, 0.0F);
        for (std::size_t i = 0; i < rows[y].weights.size(); ++i) {
            const int row = rows[y].first + static_cast<int>(i);
            if (row != lineRow) line = narrowed(row);
            lineRow = row;
            for (std::size_t value = 0; value < sum.size(); ++value) sum[value] += rows[y].weights[i] * line[value];
        }
        std::uint8_t *out = result.pixels.data() + y * width * channels;
        for (std::size_t x = 0; x < width; ++x) {
            const float *pixel = sum.data() + x * channels;
            const float opacity = channels == 4 ? pixel[3] / 255.0F : 1.0F;
            for (std::size_t channel = 0; channel < 3; ++channel) *out++ = opacity > 0 ? rounded(pixel[channel] / opacity) : 0;
            if (channels == 4) *out++ = rounded(pixel[3]);
        }
    }
    return result;
}

std::optional<std::string> encodePng(const Bitmap &bitmap)
{
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(bitmap.size.width);
    image.height = static_cast<png_uint_32>(bitmap.size.height);
    image.format = bitmap.channels == 4 ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;
    png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
    std::string encoded(size, '\0');
    if (!png_image_write_to_memory(&image, encoded.data(), &size, 0, bitmap.pixels.data(), 0, nullptr)) return std::nullopt;
    encoded.resize(size);
    encoded.shrink_to_fit();
    return encoded;
}
} // namespace

ImageSize scaledSize(const ImageSize &size, std::int64_t pixelBudget)
{
    const auto pixels = std::int64_t(size.width) * size.height;
    if (pixelBudget <= 0 || pixels <= pixelBudget) return size;
    const double factor = std::sqrt(double(pixelBudget) / double(pixels));
    const auto side = [factor](int length) { return std::max(64, static_cast<int>(std::floor(length * factor / 64.0)) * 64); };
    return {side(size.width), side(size.height)};
}

std::optional<PreparedImage> prepareImage(std::string_view data, std::string_view label, std::int64_t pixelBudget, std::string *error)
{
    const auto refuse = [&](std::string_view reason) {
        *error = "The image \"" + std::string(label) + "\" " + std::string(reason);
        return std::nullopt;
    };
    const bool png = data.starts_with("\x89PNG\r\n\x1a\n");
    if (!png && !data.starts_with("\xff\xd8\xff")) return refuse("is not a PNG or JPEG image.");
    const auto bitmap = png ? decodePng(data) : decodeJpeg(data);
    if (!bitmap) return refuse("cannot be decoded as PNG or JPEG.");
    const auto target = scaledSize(bitmap->size, pixelBudget);
    if (target == bitmap->size) return PreparedImage{std::string(data), bitmap->size};
    auto encoded = encodePng(scaled(*bitmap, target));
    if (!encoded) return refuse("cannot be scaled down.");
    return PreparedImage{std::move(*encoded), target};
}
} // namespace nukleus::web
