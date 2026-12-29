#include "audio/webm_opus.hpp"

#include "core/bytes.hpp"

#include <opus.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mote {

namespace {

constexpr uint64_t kEbmlHeaderId = 0x1A45DFA3;
constexpr uint64_t kSegmentId = 0x18538067;
constexpr uint64_t kInfoId = 0x1549A966;
constexpr uint64_t kTracksId = 0x1654AE6B;
constexpr uint64_t kCuesId = 0x1C53BB6B;
constexpr uint64_t kClusterId = 0x1F43B675;
constexpr uint64_t kTrackEntryId = 0xAE;
constexpr uint64_t kTrackNumberId = 0xD7;
constexpr uint64_t kTrackTypeId = 0x83;
constexpr uint64_t kCodecIdId = 0x86;
constexpr uint64_t kCodecPrivateId = 0x63A2;
constexpr uint64_t kTimecodeScaleId = 0x2AD7B1;
constexpr uint64_t kDurationId = 0x4489;
constexpr uint64_t kCuePointId = 0xBB;
constexpr uint64_t kCueTimeId = 0xB3;
constexpr uint64_t kCueTrackPositionsId = 0xB7;
constexpr uint64_t kCueClusterPositionId = 0xF1;
constexpr uint64_t kClusterTimestampId = 0xE7;
constexpr uint64_t kSimpleBlockId = 0xA3;
constexpr uint64_t kBlockGroupId = 0xA0;
constexpr uint64_t kBlockId = 0xA1;
constexpr size_t kMaxBlockBytes = 64 * 1024;
constexpr int kOpusSampleRate = 48000;
constexpr int kOpusMaxFrameSamples = 5760;
constexpr size_t kMaxSeekPoints = 4096;

bool readVintFromMemory(
    const std::vector<uint8_t>& data,
    size_t& offset,
    uint64_t& value,
    bool keepMarker
) {
    if (offset >= data.size()) {
        return false;
    }
    const uint8_t first = data[offset];
    uint8_t mask = 0x80;
    size_t length = 1;
    while (length <= 8 && (first & mask) == 0) {
        mask >>= 1;
        ++length;
    }
    if (length > 8 || offset + length > data.size()) {
        return false;
    }
    value = keepMarker ? first : static_cast<uint64_t>(first & (mask - 1));
    for (size_t index = 1; index < length; ++index) {
        value = (value << 8) | data[offset + index];
    }
    offset += length;
    return true;
}

}

namespace {

// libopus is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t createOpusDecoderHandle(int sampleRate, int channels, int& error) {
    return reinterpret_cast<std::intptr_t>(opus_decoder_create(sampleRate, channels, &error));
}

__unsafe void destroyOpusDecoderHandle(std::intptr_t handle) {
    if (handle != 0) {
        opus_decoder_destroy(reinterpret_cast<OpusDecoder*>(handle));
    }
}

__unsafe int opusPacketSamples(std::span<const uint8_t> packet) {
    return opus_packet_get_nb_samples(
        packet.data(),
        static_cast<opus_int32>(packet.size()),
        kOpusSampleRate
    );
}

__unsafe int
decodeOpusPacket(std::intptr_t handle, std::span<const uint8_t> packet, std::span<int16_t> output) {
    return opus_decode(
        reinterpret_cast<OpusDecoder*>(handle),
        packet.data(),
        static_cast<opus_int32>(packet.size()),
        output.data(),
        static_cast<int>(output.size() / 2),
        0
    );
}

__unsafe bool resetOpusDecoderHandle(std::intptr_t handle) {
    return opus_decoder_ctl(reinterpret_cast<OpusDecoder*>(handle), OPUS_RESET_STATE) == OPUS_OK;
}

}

struct WebmOpusDecoder::Impl {
    struct ElementHeader {
        uint64_t id = 0;
        uint64_t size = 0;
        bool unknown = false;
        bool eof = false;
    };

    struct SeekPoint {
        int64_t timeMs = 0;
        uint64_t offset = 0;
    };

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    std::unique_ptr<ByteSource> _Nullable source;
    std::vector<uint8_t> codecPrivateBytes;
    std::intptr_t opus = 0;
    uint64_t totalSize = 0;
    uint64_t position = 0;
    uint64_t segmentDataStart = 0;
    uint64_t firstClusterOffset = 0;
    uint64_t currentClusterEnd = 0;
    bool clusterUnknown = false;
    bool inCluster = false;
    int audioTrackNumber = 0;
    int channels = 0;
    int preSkip = 0;
    int preSkipRemaining = 0;
    uint64_t timecodeScale = 1000000;
    double durationTicks = 0.0;
    int64_t durationValueMs = 0;
    int64_t clusterTimestampTicks = 0;
    bool hasClusterTimestamp = false;
    std::vector<SeekPoint> seekPoints;
    std::vector<uint8_t> block;
    std::vector<uint8_t> packet;
    std::vector<std::pair<size_t, size_t>> lacedRanges;
    size_t lacedIndex = 0;
    int64_t lacedTimestampMs = 0;
    std::array<int16_t, kOpusMaxFrameSamples * 2> decoded{};
    std::array<int16_t, kOpusMaxFrameSamples * 2> pending{};
    size_t pendingOffset = 0;
    size_t pendingSamples = 0;
    bool eof = false;
    bool skipActive = false;
    int64_t skipUntilSamples = 0;

    ~Impl() {
        close();
    }

    void close() {
        if (opus != 0) {
            destroyOpusDecoderHandle(opus);
            opus = 0;
        }
        source.reset();
        codecPrivateBytes.clear();
        totalSize = 0;
        position = 0;
        segmentDataStart = 0;
        firstClusterOffset = 0;
        currentClusterEnd = 0;
        clusterUnknown = false;
        inCluster = false;
        audioTrackNumber = 0;
        channels = 0;
        preSkip = 0;
        preSkipRemaining = 0;
        timecodeScale = 1000000;
        durationTicks = 0.0;
        durationValueMs = 0;
        clusterTimestampTicks = 0;
        hasClusterTimestamp = false;
        seekPoints.clear();
        block.clear();
        packet.clear();
        lacedRanges.clear();
        lacedIndex = 0;
        pendingOffset = 0;
        pendingSamples = 0;
        eof = false;
        skipActive = false;
        skipUntilSamples = 0;
    }

    Outcome<size_t> readSome(std::span<uint8_t> output) {
        if (!source) {
            return failure("audio source is not open");
        }
        auto result = source->read(output);
        if (result.has_value()) {
            position += *result;
        }
        return result;
    }

    Outcome<bool> readByte(uint8_t& value) {
        std::array<uint8_t, 1> byte{};
        const auto result = readSome(byte);
        if (!result.has_value()) {
            return std::unexpected(result.error());
        }
        if (*result != 1) {
            return false;
        }
        value = byte[0];
        return true;
    }

    Outcome<void> readExact(std::span<uint8_t> output) {
        size_t offset = 0;
        while (offset < output.size()) {
            const auto result = readSome(output.subspan(offset));
            if (!result.has_value()) {
                return std::unexpected(result.error());
            }
            if (*result == 0) {
                return failure("unexpected end of audio stream");
            }
            offset += *result;
        }
        return {};
    }

    Outcome<void> skipBytes(uint64_t count) {
        std::array<uint8_t, 4096> scratch{};
        while (count > 0) {
            const auto chunk = static_cast<size_t>(std::min<uint64_t>(count, scratch.size()));
            auto result = readSome(std::span<uint8_t>(scratch).first(chunk));
            if (!result.has_value()) {
                return std::unexpected(result.error());
            }
            if (*result == 0) {
                return failure("unexpected end of audio stream");
            }
            count -= *result;
        }
        return {};
    }

    Outcome<uint64_t> readUnsigned(size_t bytes) {
        if (bytes == 0 || bytes > 8) {
            return failure("invalid audio element size");
        }
        uint64_t value = 0;
        for (size_t index = 0; index < bytes; ++index) {
            uint8_t byte = 0;
            auto read = readByte(byte);
            if (!read.has_value()) {
                return std::unexpected(read.error());
            }
            if (!*read) {
                return failure("unexpected end of audio stream");
            }
            value = (value << 8) | byte;
        }
        return value;
    }

    Outcome<ElementHeader> readElementHeader() {
        uint8_t first = 0;
        auto firstRead = readByte(first);
        if (!firstRead.has_value()) {
            return std::unexpected(firstRead.error());
        }
        if (!*firstRead) {
            ElementHeader end;
            end.eof = true;
            return end;
        }
        uint8_t mask = 0x80;
        size_t idLength = 1;
        while (idLength <= 4 && (first & mask) == 0) {
            mask >>= 1;
            ++idLength;
        }
        if (idLength > 4) {
            return failure("invalid audio element id");
        }
        uint64_t id = first;
        for (size_t index = 1; index < idLength; ++index) {
            uint8_t byte = 0;
            auto read = readByte(byte);
            if (!read.has_value()) {
                return std::unexpected(read.error());
            }
            if (!*read) {
                return failure("unexpected end of audio stream");
            }
            id = (id << 8) | byte;
        }

        uint8_t firstSize = 0;
        auto sizeRead = readByte(firstSize);
        if (!sizeRead.has_value()) {
            return std::unexpected(sizeRead.error());
        }
        if (!*sizeRead) {
            return failure("unexpected end of audio stream");
        }
        uint8_t sizeMask = 0x80;
        size_t sizeLength = 1;
        while (sizeLength <= 8 && (firstSize & sizeMask) == 0) {
            sizeMask >>= 1;
            ++sizeLength;
        }
        if (sizeLength > 8) {
            return failure("invalid audio element size");
        }
        uint64_t size = static_cast<uint64_t>(firstSize & (sizeMask - 1));
        for (size_t index = 1; index < sizeLength; ++index) {
            if (size > (UINT64_MAX >> 8)) {
                return failure("invalid audio element size");
            }
            uint8_t byte = 0;
            auto read = readByte(byte);
            if (!read.has_value()) {
                return std::unexpected(read.error());
            }
            if (!*read) {
                return failure("unexpected end of audio stream");
            }
            size = (size << 8) | byte;
        }
        const bool unknown = size == ((uint64_t(1) << (7 * sizeLength)) - 1);
        ElementHeader header;
        header.id = id;
        header.size = size;
        header.unknown = unknown;
        return header;
    }

    int64_t ticksToMs(int64_t ticks) const {
        const auto scale = static_cast<int64_t>(std::min<uint64_t>(timecodeScale, 1000000000ULL));
        return (ticks * scale) / 1000000LL;
    }

    void enterCluster(const ElementHeader& header) {
        inCluster = true;
        clusterUnknown = header.unknown;
        currentClusterEnd = header.unknown ? 0 : position + header.size;
        clusterTimestampTicks = 0;
        hasClusterTimestamp = false;
    }

    Outcome<void> parseInfo(uint64_t size) {
        const uint64_t end = position + size;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio metadata");
            }
            if (element.size > end - position) {
                return failure("invalid audio metadata element");
            }
            if (element.id == kTimecodeScaleId) {
                auto scale = readUnsigned(static_cast<size_t>(element.size));
                if (!scale.has_value()) {
                    return std::unexpected(scale.error());
                }
                if (*scale == 0 || *scale > 1000000000ULL) {
                    return failure("unsupported audio timecode scale");
                }
                timecodeScale = *scale;
            } else if (element.id == kDurationId) {
                if (element.size == 4) {
                    std::array<uint8_t, 4> bytes{};
                    auto read = readExact(bytes);
                    if (!read.has_value()) {
                        return read;
                    }
                    const uint32_t bits = (static_cast<uint32_t>(bytes[0]) << 24) |
                        (static_cast<uint32_t>(bytes[1]) << 16) |
                        (static_cast<uint32_t>(bytes[2]) << 8) | bytes[3];
                    durationTicks = static_cast<double>(std::bit_cast<float>(bits));
                } else if (element.size == 8) {
                    std::array<uint8_t, 8> bytes{};
                    auto read = readExact(bytes);
                    if (!read.has_value()) {
                        return read;
                    }
                    uint64_t bits = 0;
                    for (const auto byte : bytes) {
                        bits = (bits << 8) | byte;
                    }
                    durationTicks = std::bit_cast<double>(bits);
                } else {
                    auto skipped = skipBytes(element.size);
                    if (!skipped.has_value()) {
                        return skipped;
                    }
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (position != end) {
            return failure("invalid audio metadata length");
        }
        return {};
    }

    Outcome<void> parseTrackEntry(uint64_t size) {
        const uint64_t end = position + size;
        int trackNumber = 0;
        int trackType = 0;
        std::string codecId;
        std::vector<uint8_t> codecPrivate;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio track metadata");
            }
            if (element.size > end - position) {
                return failure("invalid audio track metadata element");
            }
            if (element.id == kTrackNumberId) {
                auto value = readUnsigned(static_cast<size_t>(element.size));
                if (!value.has_value()) {
                    return std::unexpected(value.error());
                }
                trackNumber = static_cast<int>(std::min<uint64_t>(*value, 255));
            } else if (element.id == kTrackTypeId) {
                auto value = readUnsigned(static_cast<size_t>(element.size));
                if (!value.has_value()) {
                    return std::unexpected(value.error());
                }
                trackType = static_cast<int>(std::min<uint64_t>(*value, 255));
            } else if (element.id == kCodecIdId) {
                if (element.size > 64) {
                    return failure("invalid audio codec id");
                }
                std::vector<uint8_t> codecBytes(static_cast<size_t>(element.size));
                if (!codecBytes.empty()) {
                    auto read = readExact(codecBytes);
                    if (!read.has_value()) {
                        return read;
                    }
                }
                codecId = bytesToText(codecBytes);
            } else if (element.id == kCodecPrivateId) {
                if (element.size > 4096) {
                    return failure("invalid audio codec data");
                }
                codecPrivate.resize(static_cast<size_t>(element.size));
                if (!codecPrivate.empty()) {
                    auto read = readExact(codecPrivate);
                    if (!read.has_value()) {
                        return read;
                    }
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (position != end) {
            return failure("invalid audio track metadata length");
        }
        if (trackNumber <= 0 || trackType != 2 || codecId != "A_OPUS") {
            return {};
        }
        if (codecPrivate.size() < 19 || !bytesStartWith(codecPrivate, "OpusHead") ||
            (codecPrivate[8] & 0xF0) != 0 || codecPrivate[18] != 0) {
            return failure("unsupported opus audio header");
        }
        const int trackChannels = codecPrivate[9];
        if (trackChannels != 1 && trackChannels != 2) {
            return failure("unsupported opus channel count");
        }
        const int trackPreSkip =
            static_cast<int>(codecPrivate[10]) | (static_cast<int>(codecPrivate[11]) << 8);
        audioTrackNumber = trackNumber;
        channels = trackChannels;
        preSkip = trackPreSkip;
        codecPrivateBytes = std::move(codecPrivate);
        return {};
    }

    Outcome<void> parseTracks(uint64_t size) {
        const uint64_t end = position + size;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio tracks");
            }
            if (element.size > end - position) {
                return failure("invalid audio tracks element");
            }
            if (element.id == kTrackEntryId) {
                auto parsed = parseTrackEntry(element.size);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (position != end) {
            return failure("invalid audio tracks length");
        }
        return {};
    }

    Outcome<void> parseCueTrackPositions(uint64_t size, uint64_t& clusterPosition) {
        const uint64_t end = position + size;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio cue");
            }
            if (element.size > end - position) {
                return failure("invalid audio cue element");
            }
            if (element.id == kCueClusterPositionId) {
                auto value = readUnsigned(static_cast<size_t>(element.size));
                if (!value.has_value()) {
                    return std::unexpected(value.error());
                }
                clusterPosition = *value;
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        return {};
    }

    Outcome<void> parseCuePoint(uint64_t size) {
        const uint64_t end = position + size;
        int64_t cueTicks = 0;
        uint64_t clusterPosition = 0;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio cue point");
            }
            if (element.size > end - position) {
                return failure("invalid audio cue point element");
            }
            if (element.id == kCueTimeId) {
                auto value = readUnsigned(static_cast<size_t>(element.size));
                if (!value.has_value()) {
                    return std::unexpected(value.error());
                }
                cueTicks = static_cast<int64_t>(std::min<uint64_t>(*value, UINT64_MAX / 2));
            } else if (element.id == kCueTrackPositionsId) {
                auto parsed = parseCueTrackPositions(element.size, clusterPosition);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (clusterPosition > 0 && seekPoints.size() < kMaxSeekPoints) {
            const auto offset = segmentDataStart + clusterPosition;
            if (offset < totalSize) {
                seekPoints.push_back(SeekPoint{ticksToMs(cueTicks), offset});
            }
        }
        return {};
    }

    Outcome<void> parseCues(uint64_t size) {
        const uint64_t end = position + size;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid audio cues");
            }
            if (element.size > end - position) {
                return failure("invalid audio cues element");
            }
            if (element.id == kCuePointId) {
                auto parsed = parseCuePoint(element.size);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (position != end) {
            return failure("invalid audio cues length");
        }
        return {};
    }

    Outcome<void> open(std::unique_ptr<ByteSource> newSource, int64_t fallbackDurationMs) {
        close();
        source = std::move(newSource);
        if (!source) {
            return failure("audio stream is unavailable");
        }
        totalSize = source->size();
        if (totalSize == 0) {
            return failure("audio stream has no data");
        }
        auto resetResult = source->reset(0);
        if (!resetResult.has_value()) {
            return resetResult;
        }

        auto ebml = readElementHeader();
        if (!ebml.has_value()) {
            return std::unexpected(ebml.error());
        }
        const auto ebmlElement = *ebml;
        if (ebmlElement.eof || ebmlElement.unknown || ebmlElement.id != kEbmlHeaderId) {
            return failure("audio stream is not webm");
        }
        auto skipped = skipBytes(ebmlElement.size);
        if (!skipped.has_value()) {
            return skipped;
        }
        auto segment = readElementHeader();
        if (!segment.has_value()) {
            return std::unexpected(segment.error());
        }
        const auto segmentElement = *segment;
        if (segmentElement.eof || segmentElement.id != kSegmentId) {
            return failure("audio stream missing webm segment");
        }
        segmentDataStart = position;

        for (;;) {
            const uint64_t headerStart = position;
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof) {
                return failure("audio stream has no audio cluster");
            }
            if (element.id == kClusterId) {
                firstClusterOffset = headerStart;
                enterCluster(element);
                break;
            }
            if (element.unknown) {
                return failure("invalid webm metadata element");
            }
            if (element.id == kInfoId) {
                auto parsed = parseInfo(element.size);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else if (element.id == kTracksId) {
                auto parsed = parseTracks(element.size);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else if (element.id == kCuesId) {
                auto parsed = parseCues(element.size);
                if (!parsed.has_value()) {
                    return parsed;
                }
            } else {
                auto skippedElement = skipBytes(element.size);
                if (!skippedElement.has_value()) {
                    return skippedElement;
                }
            }
        }

        if (audioTrackNumber <= 0 || channels <= 0) {
            return failure("audio stream has no opus track");
        }
        if (durationTicks > 0.0 && std::isfinite(durationTicks)) {
            durationValueMs = static_cast<int64_t>(
                std::llround(durationTicks * static_cast<double>(timecodeScale) / 1000000.0)
            );
        }
        if (durationValueMs <= 0) {
            durationValueMs = std::max<int64_t>(0, fallbackDurationMs);
        }
        if (seekPoints.empty()) {
            seekPoints.push_back(SeekPoint{0, firstClusterOffset});
        } else {
            std::sort(
                seekPoints.begin(),
                seekPoints.end(),
                [](const SeekPoint& left, const SeekPoint& right) {
                    return left.timeMs < right.timeMs;
                }
            );
            if (seekPoints.front().timeMs > 0) {
                seekPoints.insert(seekPoints.begin(), SeekPoint{0, firstClusterOffset});
            }
        }

        int opusError = 0;
        opus = createOpusDecoderHandle(kOpusSampleRate, channels, opusError);
        if (opus == 0 || opusError != OPUS_OK) {
            return failure("failed to initialize opus decoder");
        }
        preSkipRemaining = preSkip;
        pendingOffset = 0;
        pendingSamples = 0;
        eof = false;
        skipActive = false;
        skipUntilSamples = 0;
        return {};
    }

    Outcome<bool> parseBlockElement(uint64_t size) {
        if (size < 4 || size > kMaxBlockBytes) {
            auto skipped = skipBytes(size);
            if (!skipped.has_value()) {
                return std::unexpected(skipped.error());
            }
            return false;
        }
        std::vector<uint8_t> localBlock;
        localBlock.swap(block);
        localBlock.resize(static_cast<size_t>(size));
        auto read = readExact(localBlock);
        block.swap(localBlock);
        if (!read.has_value()) {
            return std::unexpected(read.error());
        }
        size_t offset = 0;
        uint64_t trackNumber = 0;
        if (!readVintFromMemory(block, offset, trackNumber, false) || offset + 3 > block.size()) {
            return failure("invalid webm audio block");
        }
        const int16_t relative =
            static_cast<int16_t>((static_cast<uint16_t>(block[offset]) << 8) | block[offset + 1]);
        offset += 2;
        const uint8_t flags = block[offset++];
        if (trackNumber != static_cast<uint64_t>(audioTrackNumber)) {
            return false;
        }
        const int64_t ticks = clusterTimestampTicks + relative;
        const int64_t timestamp = ticksToMs(ticks);
        lacedTimestampMs = timestamp;
        lacedRanges.clear();
        lacedIndex = 0;
        const size_t remaining = block.size() - offset;
        if (remaining == 0) {
            return failure("invalid webm audio block payload");
        }
        const int lacing = (flags >> 1) & 3;
        if (lacing == 0) {
            lacedRanges.emplace_back(offset, remaining);
            return true;
        }
        if (remaining < 2) {
            return failure("invalid webm audio lacing");
        }
        const int frameCount = static_cast<int>(block[offset++]) + 1;
        if (frameCount <= 0 || frameCount > 255) {
            return failure("invalid webm audio lacing count");
        }
        const size_t payloadStart = offset;
        const size_t payloadLength = block.size() - payloadStart;
        if (lacing == 1) {
            size_t total = 0;
            for (int index = 0; index < frameCount - 1; ++index) {
                size_t frameSize = 0;
                for (;;) {
                    if (offset >= block.size()) {
                        return failure("invalid webm xiph lacing");
                    }
                    const uint8_t part = block[offset++];
                    frameSize += part;
                    if (part != 255) {
                        break;
                    }
                }
                if (frameSize > payloadLength - total) {
                    return failure("invalid webm xiph lacing size");
                }
                lacedRanges.emplace_back(payloadStart + total, frameSize);
                total += frameSize;
            }
            lacedRanges.emplace_back(payloadStart + total, payloadLength - total);
        } else if (lacing == 2) {
            if (payloadLength % static_cast<size_t>(frameCount) != 0) {
                return failure("invalid webm fixed lacing");
            }
            const size_t frameSize = payloadLength / static_cast<size_t>(frameCount);
            for (int index = 0; index < frameCount; ++index) {
                lacedRanges.emplace_back(
                    payloadStart + static_cast<size_t>(index) * frameSize,
                    frameSize
                );
            }
        } else {
            size_t total = 0;
            for (int index = 0; index < frameCount - 1; ++index) {
                uint64_t frameSize = 0;
                if (!readVintFromMemory(block, offset, frameSize, false) ||
                    frameSize > payloadLength - total) {
                    return failure("invalid webm ebml lacing");
                }
                lacedRanges.emplace_back(payloadStart + total, static_cast<size_t>(frameSize));
                total += static_cast<size_t>(frameSize);
            }
            lacedRanges.emplace_back(payloadStart + total, payloadLength - total);
        }
        return true;
    }

    Outcome<void> parseBlockGroup(uint64_t size) {
        const uint64_t end = position + size;
        while (position < end) {
            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof || element.unknown) {
                return failure("invalid webm block group");
            }
            if (element.size > end - position) {
                return failure("invalid webm block group element");
            }
            if (element.id == kBlockId) {
                auto parsed = parseBlockElement(element.size);
                if (!parsed.has_value()) {
                    return std::unexpected(parsed.error());
                }
            } else {
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return skipped;
                }
            }
        }
        if (position != end) {
            return failure("invalid webm block group length");
        }
        return {};
    }

    Outcome<bool> nextPacket(int64_t& timestampMs) {
        for (;;) {
            if (lacedIndex < lacedRanges.size()) {
                const auto range = lacedRanges[lacedIndex++];
                packet.clear();
                packet.reserve(range.second);
                for (size_t index = 0; index < range.second; ++index) {
                    packet.push_back(block[range.first + index]);
                }
                timestampMs = lacedTimestampMs;
                return true;
            }
            if (inCluster) {
                if (!clusterUnknown && position >= currentClusterEnd) {
                    inCluster = false;
                    continue;
                }
                auto header = readElementHeader();
                if (!header.has_value()) {
                    return std::unexpected(header.error());
                }
                const auto element = *header;
                if (element.eof) {
                    if (clusterUnknown) {
                        eof = true;
                        return false;
                    }
                    return failure("truncated webm cluster");
                }
                if (element.id == kClusterId) {
                    enterCluster(element);
                    continue;
                }
                if (element.unknown) {
                    return failure("invalid webm cluster element");
                }
                if (!clusterUnknown && element.size > currentClusterEnd - position) {
                    return failure("webm element exceeds cluster");
                }
                if (element.id == kClusterTimestampId) {
                    auto value = readUnsigned(static_cast<size_t>(element.size));
                    if (!value.has_value()) {
                        return std::unexpected(value.error());
                    }
                    clusterTimestampTicks = static_cast<int64_t>(
                        std::min<uint64_t>(*value, static_cast<uint64_t>(INT64_MAX / 2))
                    );
                    hasClusterTimestamp = true;
                    continue;
                }
                if (element.id == kSimpleBlockId) {
                    auto parsed = parseBlockElement(element.size);
                    if (!parsed.has_value()) {
                        return std::unexpected(parsed.error());
                    }
                    continue;
                }
                if (element.id == kBlockGroupId) {
                    auto parsed = parseBlockGroup(element.size);
                    if (!parsed.has_value()) {
                        return std::unexpected(parsed.error());
                    }
                    continue;
                }
                auto skipped = skipBytes(element.size);
                if (!skipped.has_value()) {
                    return std::unexpected(skipped.error());
                }
                continue;
            }

            auto header = readElementHeader();
            if (!header.has_value()) {
                return std::unexpected(header.error());
            }
            const auto element = *header;
            if (element.eof) {
                return false;
            }
            if (element.id == kClusterId) {
                enterCluster(element);
                continue;
            }
            if (element.unknown) {
                return failure("invalid webm element size");
            }
            auto skipped = skipBytes(element.size);
            if (!skipped.has_value()) {
                return std::unexpected(skipped.error());
            }
        }
    }

    Outcome<bool> readPacket(std::vector<uint8_t>& outputPacket, int64_t& timestampMs) {
        auto next = nextPacket(timestampMs);
        if (!next.has_value()) {
            return std::unexpected(next.error());
        }
        if (*next) {
            outputPacket = packet;
        }
        return *next;
    }

    Outcome<uint32_t> decode(std::span<int16_t> output) {
        if (opus == 0) {
            return failure("audio stream is not open");
        }
        if (output.size() < 2) {
            return 0u;
        }
        const auto maxFrames = static_cast<uint32_t>(output.size() / 2);
        uint32_t produced = 0;
        while (produced < maxFrames) {
            if (pendingOffset < pendingSamples) {
                const size_t availableFrames = (pendingSamples - pendingOffset) / 2;
                const auto take =
                    static_cast<size_t>(std::min<uint64_t>(availableFrames, maxFrames - produced));
                const auto destinationStart = static_cast<size_t>(produced) * 2;
                const auto sampleCount = take * 2;
                for (size_t index = 0; index < sampleCount; ++index) {
                    output[destinationStart + index] = pending[pendingOffset + index];
                }
                pendingOffset += take * 2;
                produced += static_cast<uint32_t>(take);
                if (pendingOffset >= pendingSamples) {
                    pendingOffset = 0;
                    pendingSamples = 0;
                }
                continue;
            }
            if (eof) {
                break;
            }
            int64_t timestampMs = 0;
            auto next = nextPacket(timestampMs);
            if (!next.has_value()) {
                return std::unexpected(next.error());
            }
            if (!*next) {
                eof = true;
                break;
            }
            const int samplesPerChannel = opusPacketSamples(packet);
            if (samplesPerChannel < 0) {
                return failure("invalid opus packet");
            }
            const int64_t packetStartSamples = timestampMs * 48;
            int skipPrefixSamples = 0;
            if (skipActive) {
                if (packetStartSamples + samplesPerChannel <= skipUntilSamples) {
                    continue;
                }
                if (skipUntilSamples > packetStartSamples) {
                    skipPrefixSamples = static_cast<int>(
                        std::min<int64_t>(skipUntilSamples - packetStartSamples, samplesPerChannel)
                    );
                }
                skipActive = false;
            }
            const int decodedFrames = decodeOpusPacket(opus, packet, decoded);
            if (decodedFrames < 0) {
                return failure("opus decode failed");
            }
            int dropFrames = 0;
            if (preSkipRemaining > 0) {
                const int drop = std::min(preSkipRemaining, decodedFrames);
                preSkipRemaining -= drop;
                dropFrames += drop;
            }
            if (skipPrefixSamples > 0) {
                const int remainingFrames = std::max(0, decodedFrames - dropFrames);
                dropFrames += std::min(skipPrefixSamples, remainingFrames);
            }
            const int usable = decodedFrames - dropFrames;
            if (usable <= 0) {
                continue;
            }
            if (channels == 2) {
                const auto sourceStart = static_cast<size_t>(dropFrames) * 2;
                const auto sampleCount = static_cast<size_t>(usable) * 2;
                for (size_t index = 0; index < sampleCount; ++index) {
                    pending[index] = decoded[sourceStart + index];
                }
                pendingSamples = static_cast<size_t>(usable) * 2;
            } else {
                for (int index = 0; index < usable; ++index) {
                    const int16_t sample = decoded[static_cast<size_t>(dropFrames + index)];
                    pending[static_cast<size_t>(index) * 2] = sample;
                    pending[static_cast<size_t>(index) * 2 + 1] = sample;
                }
                pendingSamples = static_cast<size_t>(usable) * 2;
            }
            pendingOffset = 0;
        }
        return produced;
    }

    Outcome<void> seekMs(int64_t positionMs) {
        if (opus == 0 || seekPoints.empty()) {
            return failure("audio stream cannot seek");
        }
        if (!source) {
            return failure("audio stream cannot seek");
        }
        auto& byteSource = *source;
        int64_t target = std::max<int64_t>(0, positionMs);
        if (durationValueMs > 0 && target > durationValueMs) {
            target = durationValueMs;
        }
        uint64_t offset = seekPoints.front().offset;
        for (const auto& point : seekPoints) {
            if (point.timeMs > target) {
                break;
            }
            offset = point.offset;
        }
        auto reset = byteSource.reset(offset);
        if (!reset.has_value()) {
            return reset;
        }
        position = offset;
        inCluster = false;
        clusterUnknown = false;
        clusterTimestampTicks = 0;
        hasClusterTimestamp = false;
        currentClusterEnd = 0;
        lacedRanges.clear();
        lacedIndex = 0;
        pendingOffset = 0;
        pendingSamples = 0;
        eof = false;
        if (!resetOpusDecoderHandle(opus)) {
            return failure("failed to reset opus decoder");
        }
        if (target > 0) {
            skipActive = true;
            skipUntilSamples = target * 48;
            preSkipRemaining = 0;
        } else {
            skipActive = false;
            skipUntilSamples = 0;
            preSkipRemaining = preSkip;
        }
        return {};
    }
};

WebmOpusDecoder::WebmOpusDecoder() : impl(std::make_unique<Impl>()) {
}

WebmOpusDecoder::~WebmOpusDecoder() = default;

Outcome<void>
WebmOpusDecoder::open(std::unique_ptr<ByteSource> source, int64_t fallbackDurationMs) {
    return impl->open(std::move(source), fallbackDurationMs);
}

Outcome<void> WebmOpusDecoder::seekMs(int64_t positionMs) {
    return impl->seekMs(positionMs);
}

Outcome<uint32_t> WebmOpusDecoder::decode(std::span<int16_t> output) {
    return impl->decode(output);
}

Outcome<bool> WebmOpusDecoder::readPacket(std::vector<uint8_t>& packet, int64_t& timestampMs) {
    return impl->readPacket(packet, timestampMs);
}

const std::vector<uint8_t>& WebmOpusDecoder::opusHead() const {
    return impl->codecPrivateBytes;
}

void WebmOpusDecoder::close() {
    impl->close();
}

bool WebmOpusDecoder::isOpen() const {
    return impl->opus != 0;
}

int64_t WebmOpusDecoder::durationMs() const {
    return impl->durationValueMs;
}

}
