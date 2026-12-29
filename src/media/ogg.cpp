#include "media/tag_readers.hpp"

#include "core/bytes.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace mote::tags {

namespace {

constexpr size_t kMaxPacketBytes = 2 * 1024 * 1024;

struct OggPage {
    std::vector<uint8_t> lacing;
    std::vector<uint8_t> payload;
    uint64_t granule = 0;
    uint32_t serial = 0;
    uint8_t headerType = 0;
    uint64_t nextOffset = 0;
};

bool readPage(FileStream& stream, uint64_t offset, OggPage& page) {
    if (offset + 27 > stream.size()) {
        return false;
    }

    auto headerResult = stream.readSpan(offset, 27);
    if (!headerResult.has_value()) {
        return false;
    }
    const auto& header = *headerResult;
    if (!bytesStartWith(header, "OggS") || header[4] != 0) {
        return false;
    }

    page.headerType = header[5];
    readU64LE(header, 6, page.granule);
    readU32LE(header, 14, page.serial);
    const uint8_t segments = header[26];
    if (offset + 27 + segments > stream.size()) {
        return false;
    }

    auto lacingResult = stream.readSpan(offset + 27, segments);
    if (!lacingResult.has_value()) {
        return false;
    }
    page.lacing = std::move(*lacingResult);

    size_t payloadSize = 0;
    for (const auto length : page.lacing) {
        payloadSize += length;
    }
    if (payloadSize > kMaxPacketBytes || offset + 27 + segments + payloadSize > stream.size()) {
        return false;
    }

    auto payloadResult = stream.readSpan(offset + 27 + segments, payloadSize);
    if (!payloadResult.has_value()) {
        return false;
    }
    page.payload = std::move(*payloadResult);
    page.nextOffset = offset + 27 + segments + payloadSize;
    return true;
}

struct OggPackets {
    std::vector<uint8_t> first;
    std::vector<uint8_t> second;
    bool haveFirst = false;
    bool haveSecond = false;
    uint32_t serial = 0;
};

void collectPackets(FileStream& stream, OggPackets& packets) {
    std::vector<uint8_t> current;
    OggPage page;
    uint64_t offset = 0;
    for (int pageIndex = 0; pageIndex < 64 && offset < stream.size(); ++pageIndex) {
        if (!readPage(stream, offset, page)) {
            break;
        }
        if (pageIndex == 0) {
            packets.serial = page.serial;
        }
        offset = page.nextOffset;

        if (page.serial != packets.serial) {
            continue;
        }

        size_t payloadPos = 0;
        for (const uint8_t length : page.lacing) {
            if (payloadPos + length > page.payload.size()) {
                return;
            }
            if (current.size() + length > kMaxPacketBytes) {
                return;
            }
            for (size_t index = 0; index < length; ++index) {
                current.push_back(page.payload[payloadPos + index]);
            }
            if (length == 255) {
            } else {
                if (!packets.haveFirst) {
                    packets.first = std::move(current);
                    packets.haveFirst = true;
                    current.clear();
                } else if (!packets.haveSecond) {
                    packets.second = std::move(current);
                    packets.haveSecond = true;
                    return;
                }
            }
            payloadPos += length;
        }
    }
}

void parseOpusHead(std::span<const uint8_t> packet, Metadata& metadata, uint64_t& preSkip) {
    if (packet.size() < 19) {
        return;
    }
    metadata.format = "opus";
    metadata.channels = packet[9];
    preSkip = static_cast<uint64_t>(packet[10]) | (static_cast<uint64_t>(packet[11]) << 8);
    metadata.sampleRate = 48000;
}

bool parseVorbisIdent(std::span<const uint8_t> packet, Metadata& metadata) {
    if (packet.size() < 16) {
        return false;
    }
    metadata.format = "ogg";
    metadata.channels = packet[11];
    uint32_t rate = 0;
    readU32LE(packet, 12, rate);
    metadata.sampleRate = rate;
    return rate > 0;
}

}

Outcome<Metadata> parseOggFile(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return std::unexpected(streamResult.error());
    }
    auto stream = std::move(*streamResult);
    if (stream.size() < 27) {
        return failure("not an ogg file: " + path);
    }

    OggPackets packets;
    collectPackets(stream, packets);
    if (!packets.haveFirst || !packets.haveSecond) {
        return failure("truncated ogg headers: " + path);
    }

    Metadata metadata;
    uint64_t preSkip = 0;
    if (bytesStartWith(packets.first, "OpusHead")) {
        parseOpusHead(packets.first, metadata, preSkip);
        if (bytesStartWith(packets.second, "OpusTags")) {
            applyVorbisComments(std::span<const uint8_t>(packets.second).subspan(8), metadata);
        }
    } else if (
        packets.first.size() >= 7 && packets.first[0] == 1 &&
        bytesEqual(std::span<const uint8_t>(packets.first).subspan(1, 6), "vorbis")
    ) {
        if (!parseVorbisIdent(packets.first, metadata)) {
            return failure("invalid vorbis header: " + path);
        }
        if (packets.second.size() >= 7 && packets.second[0] == 3 &&
            bytesEqual(std::span<const uint8_t>(packets.second).subspan(1, 6), "vorbis")) {
            applyVorbisComments(std::span<const uint8_t>(packets.second).subspan(7), metadata);
        }
    } else {
        return failure("unsupported ogg codec: " + path);
    }

    const uint64_t tailSize = std::min<uint64_t>(65536, stream.size());
    const uint64_t tailOffset = stream.size() - tailSize;
    auto tailResult = stream.readSpan(tailOffset, static_cast<size_t>(tailSize));
    if (!tailResult.has_value()) {
        return failure("failed to read ogg tail: " + path);
    }
    const auto& tail = *tailResult;
    const auto tailBytes = std::span<const uint8_t>(tail);
    uint64_t lastGranule = 0;
    bool foundGranule = false;
    if (tail.size() >= 27) {
        for (size_t i = tail.size() - 27 + 1; i-- > 0;) {
            if (!bytesStartWith(tailBytes.subspan(i), "OggS") || tail[i + 4] != 0) {
                continue;
            }
            uint32_t serial = 0;
            readU32LE(tail, i + 14, serial);
            if (serial != packets.serial) {
                continue;
            }
            uint64_t granule = 0;
            readU64LE(tail, i + 6, granule);
            if (granule != UINT64_MAX) {
                lastGranule = granule;
                foundGranule = true;
                break;
            }
        }
    }

    if (foundGranule) {
        if (metadata.format == "opus") {
            const uint64_t samples = lastGranule > preSkip ? lastGranule - preSkip : 0;
            metadata.durationMs = static_cast<int64_t>(samples * 1000 / 48000);
        } else if (metadata.sampleRate > 0) {
            metadata.durationMs = static_cast<int64_t>(lastGranule * 1000 / metadata.sampleRate);
        }
    }

    if (metadata.durationMs > 0) {
        metadata.bitrateKbps =
            static_cast<uint32_t>(stream.size() * 8 / static_cast<uint64_t>(metadata.durationMs));
    }

    return metadata;
}

}
