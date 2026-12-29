#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace mote {

constexpr uint32_t kOutputSampleRate = 48000;
constexpr uint32_t kOutputChannels = 2;

struct DecoderFormat {
    uint32_t sourceSampleRate = 0;
    uint32_t sourceChannels = 0;
    int64_t durationMs = 0;
    bool opus = false;
};

struct RemoteAudioSpec {
    std::string url;
    std::string userAgent;
    int64_t durationMs = 0;
    int64_t contentLength = 0;
    bool allowInsecureLoopback = false;
};

class Decoder {
  public:
    Decoder();
    ~Decoder();

    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    Decoder(Decoder&& other) noexcept;
    Decoder& operator=(Decoder&& other) noexcept;

    Outcome<void> openFile(const std::string& path);
    Outcome<void> openRemote(const RemoteAudioSpec& spec);
    Outcome<void> seekMs(int64_t positionMs);
    Outcome<uint32_t> decode(std::span<int16_t> output);
    void close();

    bool isOpen() const;
    DecoderFormat format() const;
    int64_t positionMs() const;
    uint32_t outputSampleRate() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

bool looksLikeOpus(const std::string& path);

}
