#include "core/hash.hpp"

#include <mbedtls/sha256.h>

#include <array>
#include <cstdint>

namespace mote {

namespace {

constexpr size_t kDigestBytes = 32;

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool
sha256Digest(std::span<const uint8_t> data, std::array<uint8_t, kDigestBytes>& digest) {
    return mbedtls_sha256(data.data(), data.size(), digest.data(), 0) == 0;
}

}

std::string contentHashHex(std::span<const uint8_t> data) {
    std::array<uint8_t, kDigestBytes> digest{};
    if (!sha256Digest(data, digest)) {
        return {};
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string result;
    result.reserve(kDigestBytes * 2);
    for (const auto byte : digest) {
        result.push_back(kHex[byte >> 4]);
        result.push_back(kHex[byte & 0x0F]);
    }
    return result;
}

}
