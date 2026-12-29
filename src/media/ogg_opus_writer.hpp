#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace mote {

struct OggOpusMetadata {
    std::string title;
    std::string artist;
    std::string album;
    std::string albumArtist;
    std::string sourceId;
    std::string coverMime;
    std::vector<uint8_t> coverArt;
};

class OggOpusWriter {
  public:
    OggOpusWriter();
    ~OggOpusWriter();

    OggOpusWriter(const OggOpusWriter&) = delete;
    OggOpusWriter& operator=(const OggOpusWriter&) = delete;
    OggOpusWriter(OggOpusWriter&&) = delete;
    OggOpusWriter& operator=(OggOpusWriter&&) = delete;

    Outcome<void> open(
        const std::string& path,
        std::span<const uint8_t> opusHead,
        const OggOpusMetadata& metadata
    );
    Outcome<void> writePacket(std::span<const uint8_t> packet);
    Outcome<void> finish();
    void close();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
