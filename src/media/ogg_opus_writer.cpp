#include "media/ogg_opus_writer.hpp"

#include "core/bytes.hpp"
#include "core/path.hpp"

#include <opus.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string_view>
#include <utility>

namespace mote {

namespace {

constexpr uint32_t kOggFlagsContinuous = 0x00;
constexpr uint32_t kOggFlagsContinuation = 0x01;
constexpr uint32_t kOggFlagsBeginningOfStream = 0x02;
constexpr uint32_t kOggFlagsEndOfStream = 0x04;
constexpr uint64_t kNoGranule = UINT64_MAX;
constexpr size_t kTargetPagePayload = 4096;
constexpr size_t kMaxSegmentsPerPage = 255;
constexpr size_t kMaxMetadataText = 1024;
constexpr size_t kMaxCoverBytes = 512 * 1024;

void appendU32LE(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
}

void appendU32BE(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(value & 0xFF));
}

std::string sanitizeComment(std::string_view value) {
    std::string out;
    out.reserve(std::min(value.size(), kMaxMetadataText));
    for (const auto raw : value) {
        if (out.size() >= kMaxMetadataText) {
            break;
        }
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            out.push_back(' ');
        } else {
            out.push_back(raw);
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

void appendComment(std::vector<std::string>& comments, const std::string& value) {
    if (!value.empty()) {
        comments.push_back(value);
    }
}

std::string base64Encode(std::span<const uint8_t> data) {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve(((data.size() + 2) / 3) * 4);
    size_t offset = 0;
    while (offset + 3 <= data.size()) {
        const uint32_t value = (static_cast<uint32_t>(data[offset]) << 16) |
            (static_cast<uint32_t>(data[offset + 1]) << 8) | data[offset + 2];
        result.push_back(kAlphabet[(value >> 18) & 63]);
        result.push_back(kAlphabet[(value >> 12) & 63]);
        result.push_back(kAlphabet[(value >> 6) & 63]);
        result.push_back(kAlphabet[value & 63]);
        offset += 3;
    }
    const size_t remaining = data.size() - offset;
    if (remaining == 1) {
        const uint32_t value = static_cast<uint32_t>(data[offset]) << 16;
        result.push_back(kAlphabet[(value >> 18) & 63]);
        result.push_back(kAlphabet[(value >> 12) & 63]);
        result.push_back('=');
        result.push_back('=');
    } else if (remaining == 2) {
        const uint32_t value = (static_cast<uint32_t>(data[offset]) << 16) |
            (static_cast<uint32_t>(data[offset + 1]) << 8);
        result.push_back(kAlphabet[(value >> 18) & 63]);
        result.push_back(kAlphabet[(value >> 12) & 63]);
        result.push_back(kAlphabet[(value >> 6) & 63]);
        result.push_back('=');
    }
    return result;
}

std::vector<uint8_t> pictureBlock(const OggOpusMetadata& metadata) {
    std::vector<uint8_t> block;
    if (metadata.coverArt.empty() || metadata.coverArt.size() > kMaxCoverBytes) {
        return block;
    }
    const std::string mime = sanitizeComment(metadata.coverMime);
    if (mime.empty()) {
        return block;
    }
    appendU32BE(block, 3);
    appendU32BE(block, static_cast<uint32_t>(mime.size()));
    appendText(block, mime);
    appendU32BE(block, 0);
    appendU32BE(block, 0);
    appendU32BE(block, 0);
    appendU32BE(block, 24);
    appendU32BE(block, 0);
    appendU32BE(block, static_cast<uint32_t>(metadata.coverArt.size()));
    appendBytes(block, metadata.coverArt);
    return block;
}

std::vector<uint8_t> buildOpusTags(const OggOpusMetadata& metadata) {
    std::vector<std::string> comments;
    appendComment(comments, "TITLE=" + sanitizeComment(metadata.title));
    appendComment(comments, "ARTIST=" + sanitizeComment(metadata.artist));
    appendComment(comments, "ALBUM=" + sanitizeComment(metadata.album));
    const auto albumArtist = metadata.albumArtist.empty() ? metadata.artist : metadata.albumArtist;
    appendComment(comments, "ALBUMARTIST=" + sanitizeComment(albumArtist));
    appendComment(comments, "YOUTUBE_MUSIC_ID=" + sanitizeComment(metadata.sourceId));
    comments.emplace_back("ENCODER=Mote");
    const auto picture = pictureBlock(metadata);
    if (!picture.empty()) {
        comments.push_back("METADATA_BLOCK_PICTURE=" + base64Encode(picture));
    }

    std::vector<uint8_t> tags;
    appendText(tags, "OpusTags");
    static constexpr std::string_view kVendor = "Mote";
    appendU32LE(tags, static_cast<uint32_t>(kVendor.size()));
    appendText(tags, kVendor);
    appendU32LE(tags, static_cast<uint32_t>(comments.size()));
    for (const auto& comment : comments) {
        appendU32LE(tags, static_cast<uint32_t>(comment.size()));
        appendText(tags, comment);
    }
    return tags;
}

uint32_t oggCrcUpdate(uint32_t crc, std::span<const uint8_t> data) {
    for (const auto byte : data) {
        uint32_t tableIndex = ((crc >> 24) & 0xFF) ^ byte;
        uint32_t value = tableIndex << 24;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value & 0x80000000u) != 0 ? ((value << 1) ^ 0x04C11DB7u) : (value << 1);
        }
        crc = (crc << 8) ^ value;
    }
    return crc;
}

uint32_t hashSerial(std::string_view value) {
    uint32_t hash = 2166136261u;
    for (const auto raw : value) {
        hash ^= static_cast<unsigned char>(raw);
        hash *= 16777619u;
    }
    return hash == 0 ? 1u : hash;
}

}

namespace {

// Standard iostream output and libopus are external boundaries not annotated for Safe C++.
__unsafe void writeStreamBytes(std::ofstream& stream, std::span<const uint8_t> bytes) {
    stream.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size())
    );
}

__unsafe bool openOutputStream(std::ofstream& stream, const std::string& path) {
    stream.open(pathFromUtf8(path), std::ios::binary | std::ios::trunc | std::ios::out);
    return stream.is_open();
}

__unsafe int opusPacketSamples(std::span<const uint8_t> packet) {
    return opus_packet_get_nb_samples(packet.data(), static_cast<opus_int32>(packet.size()), 48000);
}

}

namespace {

void writePageToStream(
    std::ofstream& stream,
    uint32_t serial,
    uint32_t& sequence,
    uint8_t headerFlags,
    uint64_t granule,
    std::span<const uint8_t> lacing,
    std::span<const uint8_t> payload
) {
    if (lacing.size() > kMaxSegmentsPerPage) {
        return;
    }
    std::vector<uint8_t> page;
    page.reserve(27 + lacing.size() + payload.size());
    appendText(page, "OggS");
    page.push_back(0);
    page.push_back(headerFlags);
    for (int shift = 0; shift < 64; shift += 8) {
        page.push_back(static_cast<uint8_t>((granule >> shift) & 0xFF));
    }
    appendU32LE(page, serial);
    appendU32LE(page, sequence++);
    appendU32LE(page, 0);
    page.push_back(static_cast<uint8_t>(lacing.size()));
    appendBytes(page, lacing);
    appendBytes(page, payload);
    const auto crc = oggCrcUpdate(0, page);
    page[22] = static_cast<uint8_t>(crc & 0xFF);
    page[23] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    page[24] = static_cast<uint8_t>((crc >> 16) & 0xFF);
    page[25] = static_cast<uint8_t>((crc >> 24) & 0xFF);
    writeStreamBytes(stream, page);
}

}

struct OggOpusWriter::Impl {
    std::ofstream stream;
    uint32_t serial = 1;
    uint32_t sequence = 0;
    uint64_t preSkip = 0;
    uint64_t cumulativeSamples = 0;
    std::vector<uint8_t> pageLacing;
    std::vector<uint8_t> pagePayload;
    uint64_t pageGranule = 0;
    bool opened = false;
    bool finished = false;

    ~Impl() {
        close();
    }

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    Outcome<void> writePacketAcrossPages(
        std::span<const uint8_t> packet,
        uint8_t firstFlags,
        uint64_t finalGranule
    ) {
        std::vector<uint8_t> lacing;
        size_t size = packet.size();
        while (size >= 255) {
            lacing.push_back(255);
            size -= 255;
        }
        lacing.push_back(static_cast<uint8_t>(size));
        size_t packetOffset = 0;
        size_t lacingOffset = 0;
        bool first = true;
        while (lacingOffset < lacing.size()) {
            const auto segmentCount = std::min(kMaxSegmentsPerPage, lacing.size() - lacingOffset);
            size_t payloadBytes = 0;
            for (size_t index = 0; index < segmentCount; ++index) {
                payloadBytes += lacing[lacingOffset + index];
            }
            const bool last = lacingOffset + segmentCount == lacing.size();
            const uint8_t flags = first
                ? firstFlags
                : static_cast<uint8_t>(kOggFlagsContinuation | (firstFlags & kOggFlagsEndOfStream));
            writePageToStream(
                stream,
                serial,
                sequence,
                flags,
                last ? finalGranule : kNoGranule,
                std::span<const uint8_t>(lacing).subspan(lacingOffset, segmentCount),
                packet.subspan(packetOffset, payloadBytes)
            );
            if (!stream.good()) {
                return failure("failed to write ogg file");
            }
            packetOffset += payloadBytes;
            lacingOffset += segmentCount;
            first = false;
        }
        return {};
    }

    Outcome<void> flushPage(bool endOfStream) {
        if (pageLacing.empty()) {
            if (!endOfStream) {
                return {};
            }
            const std::array<uint8_t, 0> empty{};
            writePageToStream(
                stream,
                serial,
                sequence,
                kOggFlagsEndOfStream,
                preSkip + cumulativeSamples,
                empty,
                empty
            );
            if (!stream.good()) {
                return failure("failed to write ogg file");
            }
            pageGranule = preSkip + cumulativeSamples;
            return {};
        }
        writePageToStream(
            stream,
            serial,
            sequence,
            endOfStream ? kOggFlagsEndOfStream : kOggFlagsContinuous,
            pageGranule,
            std::span<const uint8_t>(pageLacing),
            std::span<const uint8_t>(pagePayload)
        );
        if (!stream.good()) {
            return failure("failed to write ogg file");
        }
        pageLacing.clear();
        pagePayload.clear();
        return {};
    }

    Outcome<void> open(
        const std::string& path,
        std::span<const uint8_t> opusHead,
        const OggOpusMetadata& metadata
    ) {
        close();
        if (opusHead.size() < 19 || !bytesStartWith(opusHead, "OpusHead")) {
            return failure("invalid opus stream header");
        }
        if (path.empty()) {
            return failure("invalid ogg output path");
        }
        if (!openOutputStream(stream, path)) {
            return failure("failed to open ogg output file");
        }
        opened = true;
        finished = false;
        sequence = 0;
        preSkip = static_cast<uint64_t>(opusHead[10]) | (static_cast<uint64_t>(opusHead[11]) << 8);
        cumulativeSamples = 0;
        pageLacing.clear();
        pagePayload.clear();
        pageGranule = 0;
        serial = hashSerial(metadata.sourceId.empty() ? metadata.title : metadata.sourceId);

        auto headResult = writePacketAcrossPages(opusHead, kOggFlagsBeginningOfStream, 0);
        if (!headResult.has_value()) {
            close();
            return headResult;
        }
        const auto tags = buildOpusTags(metadata);
        auto tagsResult = writePacketAcrossPages(tags, kOggFlagsContinuous, 0);
        if (!tagsResult.has_value()) {
            close();
            return tagsResult;
        }
        return {};
    }

    Outcome<void> writePacket(std::span<const uint8_t> packet) {
        if (!opened || finished) {
            return failure("ogg writer is not open");
        }
        if (packet.empty() || packet.size() > 8 * 1024 * 1024) {
            return failure("invalid opus audio packet");
        }
        const int samples = opusPacketSamples(packet);
        if (samples <= 0) {
            return failure("invalid opus audio packet duration");
        }

        size_t lacingCount = packet.size() / 255 + 1;
        if (lacingCount > kMaxSegmentsPerPage) {
            auto flushed = flushPage(false);
            if (!flushed.has_value()) {
                return flushed;
            }
            const auto newGranule = preSkip + cumulativeSamples + static_cast<uint64_t>(samples);
            auto result = writePacketAcrossPages(packet, kOggFlagsContinuous, newGranule);
            if (!result.has_value()) {
                return result;
            }
            cumulativeSamples += static_cast<uint64_t>(samples);
            pageGranule = newGranule;
            return {};
        }
        if (!pageLacing.empty() &&
            (pageLacing.size() + lacingCount > kMaxSegmentsPerPage ||
             pagePayload.size() + packet.size() > kTargetPagePayload)) {
            auto flushed = flushPage(false);
            if (!flushed.has_value()) {
                return flushed;
            }
        }
        size_t remaining = packet.size();
        while (remaining >= 255) {
            pageLacing.push_back(255);
            remaining -= 255;
        }
        pageLacing.push_back(static_cast<uint8_t>(remaining));
        appendBytes(pagePayload, packet);
        cumulativeSamples += static_cast<uint64_t>(samples);
        pageGranule = preSkip + cumulativeSamples;
        return {};
    }

    Outcome<void> finish() {
        if (!opened || finished) {
            return failure("ogg writer is not open");
        }
        auto result = flushPage(true);
        if (!result.has_value()) {
            return result;
        }
        stream.flush();
        if (!stream.good()) {
            return failure("failed to finish ogg file");
        }
        finished = true;
        opened = false;
        stream.close();
        return {};
    }

    void close() {
        if (stream.is_open()) {
            stream.close();
        }
        opened = false;
        finished = false;
        pageLacing.clear();
        pagePayload.clear();
    }
};

OggOpusWriter::OggOpusWriter() : impl(std::make_unique<Impl>()) {
}

OggOpusWriter::~OggOpusWriter() = default;

Outcome<void> OggOpusWriter::open(
    const std::string& path,
    std::span<const uint8_t> opusHead,
    const OggOpusMetadata& metadata
) {
    return impl->open(path, opusHead, metadata);
}

Outcome<void> OggOpusWriter::writePacket(std::span<const uint8_t> packet) {
    return impl->writePacket(packet);
}

Outcome<void> OggOpusWriter::finish() {
    return impl->finish();
}

void OggOpusWriter::close() {
    impl->close();
}

}
