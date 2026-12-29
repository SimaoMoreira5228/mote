#include "media/tag_readers.hpp"

#include "core/bytes.hpp"

#include <algorithm>
#include <vector>

namespace mote::tags {

namespace {

constexpr uint32_t kMaxListBytes = 1024 * 1024;
constexpr uint32_t kMaxId3ChunkBytes = 8 * 1024 * 1024;

void parseInfoList(std::span<const uint8_t> list, Metadata& metadata) {
    if (list.size() < 4 || !bytesEqual(list.first(4), "INFO")) {
        return;
    }

    size_t offset = 4;
    while (offset + 8 <= list.size()) {
        const std::string id = bytesToText(list.subspan(offset, 4));
        uint32_t size = 0;
        readU32LE(list, offset + 4, size);
        offset += 8;
        if (size > list.size() - offset) {
            break;
        }

        const auto value = trimMetadataText(latin1ToUtf8(list.subspan(offset, size)));
        if (!value.empty()) {
            if (id == "INAM") {
                assignIfEmpty(metadata.title, value);
            } else if (id == "IART") {
                assignIfEmpty(metadata.artist, value);
            } else if (id == "IPRD") {
                assignIfEmpty(metadata.album, value);
            } else if (id == "IGNR") {
                assignIfEmpty(metadata.genre, value);
            } else if (id == "ICRD") {
                if (metadata.year == 0) {
                    metadata.year = parseLeadingInt(value);
                }
            } else if (id == "ITRK" || id == "IPRT") {
                if (metadata.trackNo == 0) {
                    metadata.trackNo = parseLeadingInt(value);
                }
            }
        }

        offset += size;
        if ((size & 1) != 0 && offset < list.size()) {
            ++offset;
        }
    }
}

}

Outcome<Metadata> parseWavFile(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return std::unexpected(streamResult.error());
    }
    auto stream = std::move(*streamResult);
    if (stream.size() < 12) {
        return failure("not a wav file: " + path);
    }

    auto riffResult = stream.readSpan(0, 12);
    if (!riffResult.has_value()) {
        return std::unexpected(riffResult.error());
    }
    const auto& riff = *riffResult;
    const auto riffBytes = std::span<const uint8_t>(riff);
    if (!bytesStartWith(riffBytes, "RIFF") || !bytesEqual(riffBytes.subspan(8, 4), "WAVE")) {
        return failure("not a wav file: " + path);
    }

    Metadata metadata;
    metadata.format = "wav";
    bool haveFormat = false;
    bool haveData = false;
    uint32_t byteRate = 0;
    uint64_t dataSize = 0;
    uint64_t offset = 12;
    for (int chunkIndex = 0; chunkIndex < 1024 && offset + 8 <= stream.size(); ++chunkIndex) {
        auto headerResult = stream.readSpan(offset, 8);
        if (!headerResult.has_value()) {
            break;
        }
        const auto& header = *headerResult;
        const std::string id = bytesToText(std::span<const uint8_t>(header).first(4));
        uint32_t size = 0;
        readU32LE(header, 4, size);
        const uint64_t dataOffset = offset + 8;
        if (size > stream.size() - dataOffset && id != "data") {
            break;
        }

        if (id == "fmt " && size >= 16) {
            const auto readSize = std::min<uint32_t>(size, 40);
            auto fmtResult = stream.readSpan(dataOffset, readSize);
            if (!fmtResult.has_value()) {
                return failure("failed to read wav format chunk: " + path);
            }
            const auto& fmt = *fmtResult;
            uint16_t channels = 0;
            uint16_t blockAlign = 0;
            uint32_t sampleRate = 0;
            readU16LE(fmt, 2, channels);
            readU32LE(fmt, 4, sampleRate);
            readU32LE(fmt, 8, byteRate);
            readU16LE(fmt, 12, blockAlign);
            metadata.channels = channels;
            metadata.sampleRate = sampleRate;
            haveFormat = channels > 0 && sampleRate > 0;
            (void)blockAlign;
        } else if (id == "data") {
            dataSize = std::min<uint64_t>(size, stream.size() - dataOffset);
            haveData = true;
        } else if (id == "LIST" && size <= kMaxListBytes) {
            auto listResult = stream.readSpan(dataOffset, size);
            if (listResult.has_value()) {
                parseInfoList(*listResult, metadata);
            }
        } else if (id == "id3 " && size <= kMaxId3ChunkBytes) {
            auto tagResult = stream.readSpan(dataOffset, size);
            if (tagResult.has_value()) {
                parseId3v2Tag(*tagResult, metadata);
            }
        }

        offset = dataOffset + size;
        if ((size & 1) != 0) {
            ++offset;
        }
    }

    if (!haveFormat || !haveData) {
        return failure("incomplete wav file: " + path);
    }

    if (byteRate > 0) {
        metadata.durationMs = static_cast<int64_t>(dataSize * 1000 / byteRate);
        metadata.bitrateKbps = byteRate * 8 / 1000;
    }

    return metadata;
}

}
