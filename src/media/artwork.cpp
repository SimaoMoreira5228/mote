#include "media/artwork.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include <stb_image.h>

namespace mote {

namespace {

constexpr int kMaxDimension = 4096;
constexpr int kMaxPixels = 16 * 1024 * 1024;

float pixelValue(
    std::span<const uint8_t> source,
    int width,
    int channels,
    int px,
    int py,
    int channel
) {
    const auto offset =
        (static_cast<size_t>(py) * static_cast<size_t>(width) + static_cast<size_t>(px)) *
            static_cast<size_t>(channels) +
        static_cast<size_t>(channel);
    return static_cast<float>(source[offset]);
}

uint8_t sampleChannel(
    std::span<const uint8_t> source,
    int width,
    int height,
    int channels,
    float x,
    float y,
    int channel
) {
    const int x0 = std::clamp(static_cast<int>(x), 0, width - 1);
    const int y0 = std::clamp(static_cast<int>(y), 0, height - 1);
    const int x1 = std::min(x0 + 1, width - 1);
    const int y1 = std::min(y0 + 1, height - 1);
    const float dx = x - static_cast<float>(x0);
    const float dy = y - static_cast<float>(y0);

    const float top = pixelValue(source, width, channels, x0, y0, channel) * (1.0f - dx) +
        pixelValue(source, width, channels, x1, y0, channel) * dx;
    const float bottom = pixelValue(source, width, channels, x0, y1, channel) * (1.0f - dx) +
        pixelValue(source, width, channels, x1, y1, channel) * dx;
    return static_cast<uint8_t>(std::clamp(top * (1.0f - dy) + bottom * dy + 0.5f, 0.0f, 255.0f));
}

// stb_image is an external C library boundary not annotated for Safe C++.
__unsafe bool
readImageInfo(std::span<const uint8_t> encoded, int& width, int& height, int& channels) {
    return stbi_info_from_memory(
               encoded.data(),
               static_cast<int>(encoded.size()),
               &width,
               &height,
               &channels
           ) != 0;
}

__unsafe bool decodeImageRgba(
    std::span<const uint8_t> encoded,
    int& width,
    int& height,
    std::vector<uint8_t>& rgba
) {
    int sourceChannels = 0;
    unsigned char* pixels = stbi_load_from_memory(
        encoded.data(),
        static_cast<int>(encoded.size()),
        &width,
        &height,
        &sourceChannels,
        4
    );
    if (pixels == nullptr) {
        return false;
    }
    if (width <= 0 || height <= 0 || width > kMaxDimension || height > kMaxDimension ||
        static_cast<int64_t>(width) * height > kMaxPixels) {
        stbi_image_free(pixels);
        return false;
    }
    const auto pixelBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * size_t(4);
    rgba.assign(pixels, pixels + pixelBytes);
    stbi_image_free(pixels);
    return true;
}

}

Outcome<DecodedImage> decodeArtwork(std::span<const uint8_t> encoded, uint32_t targetSize) {
    if (encoded.empty() || targetSize == 0 || encoded.size() > 4 * 1024 * 1024) {
        return failure("invalid artwork data");
    }
    if (encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return failure("artwork data too large");
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    if (!readImageInfo(encoded, width, height, channels)) {
        return failure("unsupported artwork image");
    }
    if (width <= 0 || height <= 0 || width > kMaxDimension || height > kMaxDimension ||
        static_cast<int64_t>(width) * height > kMaxPixels) {
        return failure("artwork dimensions exceed limit");
    }

    std::vector<uint8_t> pixels;
    if (!decodeImageRgba(encoded, width, height, pixels)) {
        return failure("failed to decode artwork");
    }

    const float side = static_cast<float>(std::min(width, height));
    const float left = (static_cast<float>(width) - side) * 0.5f;
    const float top = (static_cast<float>(height) - side) * 0.5f;
    const float step = side / static_cast<float>(targetSize);

    DecodedImage image;
    image.width = targetSize;
    image.height = targetSize;
    image.rgba.resize(static_cast<size_t>(targetSize) * targetSize * 4);

    for (uint32_t y = 0; y < targetSize; ++y) {
        for (uint32_t x = 0; x < targetSize; ++x) {
            const float sourceX = left + (static_cast<float>(x) + 0.5f) * step - 0.5f;
            const float sourceY = top + (static_cast<float>(y) + 0.5f) * step - 0.5f;
            const auto pixelOffset = (static_cast<size_t>(y) * targetSize + x) * 4;
            for (int channel = 0; channel < 4; ++channel) {
                const auto channelIndex = static_cast<size_t>(channel);
                image.rgba[pixelOffset + channelIndex] =
                    sampleChannel(pixels, width, height, 4, sourceX, sourceY, channel);
            }
        }
    }

    return image;
}

}
