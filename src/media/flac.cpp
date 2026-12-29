#include "media/tag_readers.hpp"

#include "core/bytes.hpp"

#include <array>

namespace mote::tags {

namespace {

constexpr uint32_t kMaxMetadataBlockBytes = 8 * 1024 * 1024;

}

Outcome<Metadata> parseFlacFile(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return std::unexpected(streamResult.error());
    }
    auto stream = std::move(*streamResult);

    std::array<uint8_t, 4> magic = {};
    if (stream.size() < 4 || !stream.seek(0).has_value() || !stream.readExact(magic) ||
        !bytesEqual(std::span<const uint8_t>(magic), "fLaC")) {
        return failure("not a flac file: " + path);
    }

    Metadata metadata;
    metadata.format = "flac";
    bool haveStreamInfo = false;
    uint32_t sampleRate = 0;
    uint64_t totalSamples = 0;

    uint64_t offset = 4;
    for (int blockIndex = 0; blockIndex < 1024 && offset + 4 <= stream.size(); ++blockIndex) {
        auto headerResult = stream.readSpan(offset, 4);
        if (!headerResult.has_value()) {
            break;
        }
        const auto& header = *headerResult;
        const bool last = (header[0] & 0x80) != 0;
        const uint8_t type = header[0] & 0x7F;
        const uint32_t length = (static_cast<uint32_t>(header[1]) << 16) |
            (static_cast<uint32_t>(header[2]) << 8) | static_cast<uint32_t>(header[3]);
        offset += 4;
        if (length > kMaxMetadataBlockBytes || offset > stream.size() ||
            length > stream.size() - offset) {
            break;
        }

        if (type == 0 && length >= 34) {
            auto blockResult = stream.readSpan(offset, 34);
            if (!blockResult.has_value()) {
                return failure("failed to read flac stream info");
            }
            const auto& block = *blockResult;
            sampleRate = (static_cast<uint32_t>(block[10]) << 12) |
                (static_cast<uint32_t>(block[11]) << 4) | (block[12] >> 4);
            const uint32_t channels = static_cast<uint32_t>((block[12] >> 1) & 0x07) + 1;
            totalSamples = (static_cast<uint64_t>(block[13] & 0x0F) << 32) |
                (static_cast<uint64_t>(block[14]) << 24) |
                (static_cast<uint64_t>(block[15]) << 16) | (static_cast<uint64_t>(block[16]) << 8) |
                static_cast<uint64_t>(block[17]);
            metadata.sampleRate = sampleRate;
            metadata.channels = channels;
            haveStreamInfo = sampleRate > 0;
        } else if (type == 4) {
            auto blockResult = stream.readSpan(offset, length);
            if (blockResult.has_value()) {
                applyVorbisComments(*blockResult, metadata);
            }
        } else if (type == 6) {
            auto blockResult = stream.readSpan(offset, length);
            if (blockResult.has_value()) {
                applyPictureBlock(*blockResult, metadata);
            }
        }

        offset += length;
        if (last) {
            break;
        }
    }

    if (!haveStreamInfo) {
        return failure("missing flac stream info: " + path);
    }

    if (totalSamples > 0 && sampleRate > 0) {
        metadata.durationMs = static_cast<int64_t>(totalSamples * 1000 / sampleRate);
    }
    if (metadata.durationMs > 0) {
        metadata.bitrateKbps =
            static_cast<uint32_t>(stream.size() * 8 / static_cast<uint64_t>(metadata.durationMs));
    }

    return metadata;
}

}
