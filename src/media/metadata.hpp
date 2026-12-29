#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace mote {

struct ArtworkData {
    std::string mime;
    std::vector<uint8_t> bytes;
};

struct Metadata {
    std::string format;
    std::string title;
    std::string artist;
    std::string album;
    std::string albumArtist;
    std::string genre;
    std::string sourceId;
    int trackNo = 0;
    int discNo = 0;
    int year = 0;
    int64_t durationMs = 0;
    uint32_t sampleRate = 0;
    uint32_t channels = 0;
    uint32_t bitrateKbps = 0;
    ArtworkData artwork;
};

Outcome<Metadata> readMetadata(const std::string& path);
bool isSupportedAudioExtension(const std::string& path);

}
