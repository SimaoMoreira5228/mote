#include "media/tag_readers.hpp"

#include "core/bytes.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace mote::tags {

namespace {

constexpr uint32_t kMaxTagBytes = 8 * 1024 * 1024;
constexpr size_t kMaxArtworkBytes = 4 * 1024 * 1024;

bool isFrameIdChar(uint8_t value) {
    return (value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9');
}

std::vector<uint8_t> removeUnsynchronisation(std::span<const uint8_t> input) {
    std::vector<uint8_t> output;
    output.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        output.push_back(input[i]);
        if (input[i] == 0xFF && i + 1 < input.size() && input[i + 1] == 0x00) {
            ++i;
        }
    }
    return output;
}

void applyTextFrame(const std::string& id, std::span<const uint8_t> payload, Metadata& metadata) {
    if (payload.empty()) {
        return;
    }

    const uint8_t encoding = payload[0];
    const auto text = decodeId3Text(payload.subspan(1), encoding);
    if (text.empty()) {
        return;
    }

    if (id == "TIT2" || id == "TT2") {
        assignIfEmpty(metadata.title, text);
    } else if (id == "TPE1" || id == "TP1") {
        assignIfEmpty(metadata.artist, text);
    } else if (id == "TALB" || id == "TAL") {
        assignIfEmpty(metadata.album, text);
    } else if (id == "TPE2" || id == "TP2") {
        assignIfEmpty(metadata.albumArtist, text);
    } else if (id == "TCON" || id == "TCO") {
        assignIfEmpty(metadata.genre, text);
    } else if (id == "TRCK" || id == "TRK") {
        if (metadata.trackNo == 0) {
            metadata.trackNo = parseLeadingInt(text);
        }
    } else if (id == "TPOS" || id == "TPA") {
        if (metadata.discNo == 0) {
            metadata.discNo = parseLeadingInt(text);
        }
    } else if (id == "TYER" || id == "TYE" || id == "TDRC" || id == "TDA") {
        if (metadata.year == 0) {
            metadata.year = parseLeadingInt(text);
            if (metadata.year > 9999) {
                metadata.year /= 10000;
            }
        }
    }
}

void applyApicFrame(std::span<const uint8_t> payload, Metadata& metadata, bool version22) {
    if (payload.size() < 4) {
        return;
    }

    const uint8_t encoding = payload[0];
    size_t offset = 1;
    std::string mime;

    if (version22) {
        if (payload.size() < offset + 3) {
            return;
        }
        const std::string format = bytesToText(payload.subspan(offset, 3));
        offset += 3;
        if (format == "JPG") {
            mime = "image/jpeg";
        } else if (format == "PNG") {
            mime = "image/png";
        } else {
            mime = "image/jpeg";
        }
    } else {
        size_t end = offset;
        while (end < payload.size() && payload[end] != 0) {
            ++end;
        }
        if (end >= payload.size() || end - offset > 64) {
            return;
        }
        mime = bytesToText(payload.subspan(offset, end - offset));
        offset = end + 1;
    }

    if (offset >= payload.size()) {
        return;
    }
    const uint8_t pictureType = payload[offset];
    ++offset;

    if (encoding == 1 || encoding == 2) {
        while (offset + 1 < payload.size()) {
            const uint16_t unit = static_cast<uint16_t>(
                payload[offset] | (static_cast<uint16_t>(payload[offset + 1]) << 8)
            );
            offset += 2;
            if (unit == 0) {
                break;
            }
        }
    } else {
        while (offset < payload.size() && payload[offset] != 0) {
            ++offset;
        }
        if (offset < payload.size()) {
            ++offset;
        }
    }

    if (offset >= payload.size()) {
        return;
    }
    const size_t dataSize = payload.size() - offset;
    if (dataSize == 0 || dataSize > kMaxArtworkBytes) {
        return;
    }

    std::string lowerMime = mime;
    for (auto& c : lowerMime) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    if (lowerMime != "image/jpeg" && lowerMime != "image/jpg" && lowerMime != "image/png" &&
        lowerMime != "image/webp") {
        return;
    }

    const bool front = pictureType == 3 || metadata.artwork.bytes.empty();
    if (!metadata.artwork.bytes.empty() && !front) {
        return;
    }

    metadata.artwork.mime = lowerMime == "image/jpg" ? "image/jpeg" : lowerMime;
    assignBytes(metadata.artwork.bytes, payload.subspan(offset));
}

void parseId3v2Body(
    std::span<const uint8_t> body,
    uint8_t version,
    uint8_t flags,
    Metadata& metadata
) {
    if (version < 2 || version > 4) {
        return;
    }

    std::vector<uint8_t> unsynced;
    std::span<const uint8_t> data = body;
    if ((flags & 0x80) != 0) {
        unsynced = removeUnsynchronisation(body);
        data = unsynced;
    }

    size_t offset = 0;
    if ((flags & 0x40) != 0 && data.size() >= 4) {
        if (version == 3) {
            uint32_t size = 0;
            if (!readU32BE(data, 0, size)) {
                return;
            }
            if (size > data.size() - 4) {
                return;
            }
            offset = 4 + size;
        } else if (version == 4) {
            const auto size = decodeSynchsafe(data, 0);
            if (size < 6 || size > data.size()) {
                return;
            }
            offset = size;
        }
    }

    const size_t headerSize = version == 2 ? 6 : 10;
    while (offset + headerSize <= data.size()) {
        if (data[offset] == 0) {
            break;
        }

        std::string id;
        size_t frameSize = 0;
        uint16_t formatFlags = 0;
        if (version == 2) {
            id = bytesToText(data.subspan(offset, 3));
            frameSize = (static_cast<size_t>(data[offset + 3]) << 16) |
                (static_cast<size_t>(data[offset + 4]) << 8) |
                static_cast<size_t>(data[offset + 5]);
            for (size_t i = 0; i < 3; ++i) {
                if (!isFrameIdChar(data[offset + i])) {
                    return;
                }
            }
        } else {
            id = bytesToText(data.subspan(offset, 4));
            for (size_t i = 0; i < 4; ++i) {
                if (!isFrameIdChar(data[offset + i])) {
                    return;
                }
            }
            if (version == 4) {
                frameSize = decodeSynchsafe(data, offset + 4);
            } else {
                uint32_t size = 0;
                if (!readU32BE(data, offset + 4, size)) {
                    return;
                }
                frameSize = size;
            }
            formatFlags = static_cast<uint16_t>((data[offset + 9] & 0xFF));
        }

        offset += headerSize;
        if (frameSize == 0 || frameSize > data.size() - offset) {
            return;
        }

        auto payload = data.subspan(offset, frameSize);
        offset += frameSize;

        if (version == 3) {
            if ((formatFlags & 0xC0) != 0) {
                continue;
            }
            if ((formatFlags & 0x20) != 0) {
                if (payload.empty()) {
                    continue;
                }
                payload = payload.subspan(1);
            }
        } else if (version == 4) {
            if ((formatFlags & 0x0C) != 0) {
                continue;
            }
            if ((formatFlags & 0x40) != 0) {
                if (payload.empty()) {
                    continue;
                }
                payload = payload.subspan(1);
            }
            if ((formatFlags & 0x01) != 0) {
                if (payload.size() < 4) {
                    continue;
                }
                payload = payload.subspan(4);
            }
            if ((formatFlags & 0x02) != 0) {
                const auto cleaned = removeUnsynchronisation(payload);
                if ((id == "APIC" || id == "PIC") && !cleaned.empty()) {
                    applyApicFrame(cleaned, metadata, false);
                } else if (!cleaned.empty()) {
                    applyTextFrame(id, cleaned, metadata);
                }
                continue;
            }
        } else if (version == 2) {
            if ((formatFlags & 0x40) != 0) {
                continue;
            }
        }

        if (id == "APIC" || id == "PIC") {
            applyApicFrame(payload, metadata, version == 2);
        } else if (!id.empty() && id[0] == 'T') {
            applyTextFrame(id, payload, metadata);
        }
    }
}

struct Mp3Frame {
    uint32_t sampleRate = 0;
    uint32_t bitrateKbps = 0;
    uint32_t channels = 0;
    uint32_t samplesPerFrame = 0;
    uint32_t frameLength = 0;
};

bool parseMp3Header(uint32_t header, Mp3Frame& frame) {
    if ((header & 0xFFE00000u) != 0xFFE00000u) {
        return false;
    }

    const uint32_t version = (header >> 19) & 3;
    const uint32_t layer = (header >> 17) & 3;
    const uint32_t bitrateIndex = (header >> 12) & 15;
    const uint32_t sampleIndex = (header >> 10) & 3;
    const uint32_t padding = (header >> 9) & 1;
    const uint32_t channelMode = (header >> 6) & 3;
    if (version == 1 || layer == 0 || bitrateIndex == 0 || bitrateIndex == 15 || sampleIndex == 3) {
        return false;
    }

    static constexpr uint32_t kBitratesV1L1[] = {
        0,
        32,
        64,
        96,
        128,
        160,
        192,
        224,
        256,
        288,
        320,
        352,
        384,
        416,
        448,
    };
    static constexpr uint32_t kBitratesV1L2[] = {
        0,
        32,
        48,
        56,
        64,
        80,
        96,
        112,
        128,
        160,
        192,
        224,
        256,
        320,
        384,
    };
    static constexpr uint32_t kBitratesV1L3[] = {
        0,
        32,
        40,
        48,
        56,
        64,
        80,
        96,
        112,
        128,
        160,
        192,
        224,
        256,
        320,
    };
    static constexpr uint32_t kBitratesV2L1[] = {
        0,
        32,
        48,
        56,
        64,
        80,
        96,
        112,
        128,
        144,
        160,
        176,
        192,
        224,
        256,
    };
    static constexpr uint32_t kBitratesV2L23[] = {
        0,
        8,
        16,
        24,
        32,
        40,
        48,
        56,
        64,
        80,
        96,
        112,
        128,
        144,
        160,
    };
    static constexpr uint32_t kSampleRates[3] = {44100, 48000, 32000};

    uint32_t bitrate = 0;
    if (version == 3) {
        if (layer == 3) {
            bitrate = kBitratesV1L1[bitrateIndex];
        } else if (layer == 2) {
            bitrate = kBitratesV1L2[bitrateIndex];
        } else {
            bitrate = kBitratesV1L3[bitrateIndex];
        }
    } else {
        if (layer == 3) {
            bitrate = kBitratesV2L1[bitrateIndex];
        } else {
            bitrate = kBitratesV2L23[bitrateIndex];
        }
    }

    uint32_t sampleRate = kSampleRates[sampleIndex];
    if (version == 2) {
        sampleRate /= 2;
    } else if (version == 0) {
        sampleRate /= 4;
    }

    uint32_t samplesPerFrame = 0;
    uint32_t frameLength = 0;
    if (layer == 3) {
        samplesPerFrame = 384;
        frameLength = (12 * bitrate * 1000 / sampleRate + padding) * 4;
    } else if (layer == 2) {
        samplesPerFrame = 1152;
        frameLength = 144 * bitrate * 1000 / sampleRate + padding;
    } else {
        if (version == 3) {
            samplesPerFrame = 1152;
            frameLength = 144 * bitrate * 1000 / sampleRate + padding;
        } else {
            samplesPerFrame = 576;
            frameLength = 72 * bitrate * 1000 / sampleRate + padding;
        }
    }

    if (bitrate == 0 || sampleRate == 0 || frameLength == 0) {
        return false;
    }

    frame.sampleRate = sampleRate;
    frame.bitrateKbps = bitrate;
    frame.channels = channelMode == 3 ? 1 : 2;
    frame.samplesPerFrame = samplesPerFrame;
    frame.frameLength = frameLength;
    return true;
}

}

void parseId3v2Tag(std::span<const uint8_t> tag, Metadata& metadata) {
    if (tag.size() < 10 || tag[0] != 'I' || tag[1] != 'D' || tag[2] != '3') {
        return;
    }

    const uint8_t version = tag[3];
    const uint8_t flags = tag[5];
    const uint32_t tagSize = decodeSynchsafe(tag, 6);
    if (tagSize == 0 || tagSize > kMaxTagBytes || 10u + tagSize > tag.size()) {
        return;
    }

    parseId3v2Body(tag.subspan(10, tagSize), version, flags, metadata);
}

std::string id3v1Field(std::span<const uint8_t> tag, size_t offset, size_t length) {
    size_t end = offset + length;
    while (end > offset && (tag[end - 1] == 0 || tag[end - 1] == ' ')) {
        --end;
    }
    return trimMetadataText(latin1ToUtf8(tag.subspan(offset, end - offset)));
}

void parseId3v1Tag(std::span<const uint8_t> tag, Metadata& metadata) {
    if (tag.size() < 128 || tag[0] != 'T' || tag[1] != 'A' || tag[2] != 'G') {
        return;
    }

    assignIfEmpty(metadata.title, id3v1Field(tag, 3, 30));
    assignIfEmpty(metadata.artist, id3v1Field(tag, 33, 30));
    assignIfEmpty(metadata.album, id3v1Field(tag, 63, 30));
    if (metadata.year == 0) {
        metadata.year = parseLeadingInt(id3v1Field(tag, 93, 4));
    }
    if (metadata.trackNo == 0 && tag[125] == 0 && tag[126] != 0) {
        metadata.trackNo = tag[126];
    }
}

Outcome<Metadata> parseMp3File(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return std::unexpected(streamResult.error());
    }
    auto stream = std::move(*streamResult);
    Metadata metadata;
    metadata.format = "mp3";

    uint64_t audioStart = 0;
    {
        std::array<uint8_t, 10> header = {};
        if (stream.size() >= header.size() && stream.seek(0).has_value() &&
            stream.readExact(header) && header[0] == 'I' && header[1] == 'D' && header[2] == '3') {
            const uint32_t tagSize = decodeSynchsafe(header, 6);
            if (tagSize > 0 && tagSize <= kMaxTagBytes && 10u + tagSize <= stream.size()) {
                auto tagResult = stream.readSpan(0, 10 + tagSize);
                if (tagResult.has_value()) {
                    parseId3v2Tag(*tagResult, metadata);
                }
                audioStart = 10 + tagSize;
                if ((header[5] & 0x10) != 0 && audioStart + 10 <= stream.size()) {
                    audioStart += 10;
                }
            }
        }
    }

    if (stream.size() >= 128) {
        auto tailResult = stream.readSpan(stream.size() - 128, 128);
        if (tailResult.has_value()) {
            parseId3v1Tag(*tailResult, metadata);
        }
    }

    const size_t scanSize = static_cast<size_t>(
        std::min<uint64_t>(65536, stream.size() > audioStart ? stream.size() - audioStart : 0)
    );
    Mp3Frame frame;
    uint64_t frameOffset = 0;
    bool foundFrame = false;
    if (scanSize >= 4) {
        auto scanResult = stream.readSpan(audioStart, scanSize);
        if (scanResult.has_value()) {
            const auto& scan = *scanResult;
            for (size_t i = 0; i + 4 <= scan.size(); ++i) {
                if (scan[i] != 0xFF || (scan[i + 1] & 0xE0) != 0xE0) {
                    continue;
                }
                const uint32_t header = (static_cast<uint32_t>(scan[i]) << 24) |
                    (static_cast<uint32_t>(scan[i + 1]) << 16) |
                    (static_cast<uint32_t>(scan[i + 2]) << 8) | static_cast<uint32_t>(scan[i + 3]);
                if (parseMp3Header(header, frame)) {
                    frameOffset = audioStart + i;
                    foundFrame = true;
                    break;
                }
            }
        }
    }

    if (!foundFrame) {
        return failure("no mpeg audio frame found: " + path);
    }

    metadata.sampleRate = frame.sampleRate;
    metadata.channels = frame.channels;
    metadata.bitrateKbps = frame.bitrateKbps;

    bool durationResolved = false;
    const uint32_t sideInfo = (frame.sampleRate >= 32000) ? (frame.channels == 1 ? 17 : 32)
                                                          : (frame.channels == 1 ? 9 : 17);
    const uint64_t xingOffset = frameOffset + 4 + sideInfo;
    if (xingOffset + 12 <= stream.size()) {
        auto xingResult = stream.readSpan(xingOffset, 12);
        if (xingResult.has_value() && xingResult->size() >= 12) {
            const auto& xing = *xingResult;
            const bool isXing = bytesStartWith(xing, "Xing");
            const bool isInfo = bytesStartWith(xing, "Info");
            if (isXing || isInfo) {
                uint32_t flags = 0;
                uint32_t frames = 0;
                readU32BE(xing, 4, flags);
                readU32BE(xing, 8, frames);
                if ((flags & 1) != 0 && frames > 0 && frame.sampleRate > 0) {
                    metadata.durationMs = static_cast<int64_t>(frames) * frame.samplesPerFrame *
                        1000 / static_cast<int64_t>(frame.sampleRate);
                    durationResolved = metadata.durationMs > 0;
                }
            }
        }
    }

    if (!durationResolved) {
        uint64_t end = stream.size();
        if (end >= 128) {
            auto last = stream.readSpan(end - 128, 3);
            if (last.has_value() && (*last)[0] == 'T' && (*last)[1] == 'A' && (*last)[2] == 'G') {
                end -= 128;
            }
        }
        const uint64_t audioBytes = end > frameOffset ? end - frameOffset : 0;
        if (frame.bitrateKbps > 0) {
            metadata.durationMs = static_cast<int64_t>(audioBytes * 8 / frame.bitrateKbps);
        }
    }

    return metadata;
}

}
