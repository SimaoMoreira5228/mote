#pragma once

#include "audio/byte_source.hpp"
#include "core/outcome.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace mote {

class WebmOpusDecoder {
  public:
    WebmOpusDecoder();
    ~WebmOpusDecoder();

    WebmOpusDecoder(const WebmOpusDecoder&) = delete;
    WebmOpusDecoder& operator=(const WebmOpusDecoder&) = delete;

    Outcome<void> open(std::unique_ptr<ByteSource> source, int64_t fallbackDurationMs = 0);
    Outcome<void> seekMs(int64_t positionMs);
    Outcome<uint32_t> decode(std::span<int16_t> output);
    Outcome<bool> readPacket(std::vector<uint8_t>& packet, int64_t& timestampMs);
    const std::vector<uint8_t>& opusHead() const MOTE_LIFETIMEBOUND;
    void close();

    bool isOpen() const;
    int64_t durationMs() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
