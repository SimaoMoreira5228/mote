#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace mote {

struct DecodedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

Outcome<DecodedImage> decodeArtwork(std::span<const uint8_t> encoded, uint32_t targetSize);

}
