#include "media/tag_readers.hpp"

#include "core/bytes.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace mote::tags {

namespace {

constexpr size_t kMaxArtworkBytes = 4 * 1024 * 1024;
constexpr size_t kMaxTextBytes = 1024;

void appendUtf8(std::string& output, uint32_t codePoint) {
    if (codePoint <= 0x7F) {
        output.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7FF) {
        output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
        output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    } else if (codePoint <= 0xFFFF) {
        output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
        output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
        output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    }
}

std::string asciiLower(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const auto value : text) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(value))));
    }
    return result;
}

void applyArtwork(
    Metadata& metadata,
    const std::string& mime,
    std::span<const uint8_t> bytes,
    bool front
) {
    if (bytes.empty() || bytes.size() > kMaxArtworkBytes) {
        return;
    }

    if (!metadata.artwork.bytes.empty() && !front) {
        return;
    }

    metadata.artwork.mime = mime.empty() ? "image/jpeg" : mime;
    assignBytes(metadata.artwork.bytes, bytes);
}

bool validImageMime(std::string_view mime) {
    if (mime == "image/jpeg" || mime == "image/jpg" || mime == "image/png" ||
        mime == "image/webp") {
        return true;
    }
    const std::string lower = asciiLower(mime);
    return lower == "image/jpeg" || lower == "image/jpg" || lower == "image/png" ||
        lower == "image/webp";
}

void applyPictureBlockInternal(
    std::span<const uint8_t> block,
    Metadata& metadata,
    bool alreadyDecoded
) {
    (void)alreadyDecoded;
    if (block.size() < 32) {
        return;
    }

    uint32_t pictureType = 0;
    uint32_t mimeLength = 0;
    uint32_t descriptionLength = 0;
    uint32_t dataLength = 0;
    size_t offset = 0;
    if (!readU32BE(block, offset, pictureType)) {
        return;
    }
    offset += 4;
    if (!readU32BE(block, offset, mimeLength)) {
        return;
    }
    offset += 4;

    if (mimeLength > 256 || mimeLength > block.size() - offset) {
        return;
    }
    const std::string mime = bytesToText(block.subspan(offset, mimeLength));
    offset += mimeLength;

    if (!readU32BE(block, offset, descriptionLength)) {
        return;
    }
    offset += 4;
    if (descriptionLength > block.size() - offset) {
        return;
    }
    offset += descriptionLength;

    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 0;
    uint32_t colors = 0;
    if (!readU32BE(block, offset, width) || !readU32BE(block, offset + 4, height) ||
        !readU32BE(block, offset + 8, depth) || !readU32BE(block, offset + 12, colors) ||
        !readU32BE(block, offset + 16, dataLength)) {
        return;
    }
    (void)width;
    (void)height;
    (void)depth;
    (void)colors;
    offset += 20;

    if (dataLength > kMaxArtworkBytes || dataLength > block.size() - offset) {
        return;
    }
    if (mime == "-->" || !validImageMime(mime)) {
        return;
    }

    const bool front = pictureType == 3 || metadata.artwork.bytes.empty();
    applyArtwork(metadata, mime, block.subspan(offset, dataLength), front);
}

}

bool readU16BE(std::span<const uint8_t> data, size_t offset, uint16_t& value) {
    if (offset > data.size() || data.size() - offset < 2) {
        return false;
    }
    value = static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1]);
    return true;
}

bool readU16LE(std::span<const uint8_t> data, size_t offset, uint16_t& value) {
    if (offset > data.size() || data.size() - offset < 2) {
        return false;
    }
    value = static_cast<uint16_t>(data[offset] | (static_cast<uint16_t>(data[offset + 1]) << 8));
    return true;
}

bool readU32BE(std::span<const uint8_t> data, size_t offset, uint32_t& value) {
    if (offset > data.size() || data.size() - offset < 4) {
        return false;
    }
    value = (static_cast<uint32_t>(data[offset]) << 24) |
        (static_cast<uint32_t>(data[offset + 1]) << 16) |
        (static_cast<uint32_t>(data[offset + 2]) << 8) | static_cast<uint32_t>(data[offset + 3]);
    return true;
}

bool readU32LE(std::span<const uint8_t> data, size_t offset, uint32_t& value) {
    if (offset > data.size() || data.size() - offset < 4) {
        return false;
    }
    value = static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) |
        (static_cast<uint32_t>(data[offset + 2]) << 16) |
        (static_cast<uint32_t>(data[offset + 3]) << 24);
    return true;
}

bool readU64LE(std::span<const uint8_t> data, size_t offset, uint64_t& value) {
    if (offset > data.size() || data.size() - offset < 8) {
        return false;
    }
    value = 0;
    for (int i = 7; i >= 0; --i) {
        value = (value << 8) | data[offset + static_cast<size_t>(i)];
    }
    return true;
}

bool readU64BE(std::span<const uint8_t> data, size_t offset, uint64_t& value) {
    if (offset > data.size() || data.size() - offset < 8) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < 8; ++i) {
        value = (value << 8) | data[offset + i];
    }
    return true;
}

uint32_t decodeSynchsafe(std::span<const uint8_t> data, size_t offset) {
    if (offset > data.size() || data.size() - offset < 4) {
        return 0;
    }
    return (static_cast<uint32_t>(data[offset] & 0x7F) << 21) |
        (static_cast<uint32_t>(data[offset + 1] & 0x7F) << 14) |
        (static_cast<uint32_t>(data[offset + 2] & 0x7F) << 7) |
        static_cast<uint32_t>(data[offset + 3] & 0x7F);
}

std::string latin1ToUtf8(std::span<const uint8_t> data) {
    std::string output;
    output.reserve(data.size() + data.size() / 2);
    for (const auto byte : data) {
        if (output.size() >= kMaxTextBytes) {
            break;
        }
        if (byte == 0) {
            break;
        }
        appendUtf8(output, byte);
    }
    return output;
}

std::string utf16ToUtf8(std::span<const uint8_t> data, bool defaultBigEndian) {
    size_t offset = 0;
    bool bigEndian = defaultBigEndian;
    if (data.size() >= 2) {
        if (data[0] == 0xFF && data[1] == 0xFE) {
            bigEndian = false;
            offset = 2;
        } else if (data[0] == 0xFE && data[1] == 0xFF) {
            bigEndian = true;
            offset = 2;
        }
    }

    std::string output;
    while (offset + 1 < data.size() && output.size() < kMaxTextBytes) {
        const uint16_t first = bigEndian
            ? static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1])
            : static_cast<uint16_t>(data[offset] | (static_cast<uint16_t>(data[offset + 1]) << 8));
        offset += 2;
        if (first == 0) {
            break;
        }

        if (first >= 0xD800 && first <= 0xDBFF && offset + 1 < data.size()) {
            const uint16_t second = bigEndian
                ? static_cast<uint16_t>(
                      (static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1]
                  )
                : static_cast<uint16_t>(
                      data[offset] | (static_cast<uint16_t>(data[offset + 1]) << 8)
                  );
            if (second >= 0xDC00 && second <= 0xDFFF) {
                offset += 2;
                const uint32_t codePoint = 0x10000 +
                    ((static_cast<uint32_t>(first - 0xD800) << 10) |
                     static_cast<uint32_t>(second - 0xDC00));
                appendUtf8(output, codePoint);
                continue;
            }
        }

        if (first >= 0xD800 && first <= 0xDFFF) {
            appendUtf8(output, 0xFFFD);
            continue;
        }
        appendUtf8(output, first);
    }
    return output;
}

std::string sanitizeUtf8(std::span<const uint8_t> data) {
    std::string output;
    output.reserve(data.size());
    size_t offset = 0;
    while (offset < data.size() && output.size() < kMaxTextBytes) {
        const uint8_t first = data[offset];
        if (first == 0) {
            break;
        }
        if (first < 0x80) {
            if (first >= 0x20 || first == 0x09) {
                output.push_back(static_cast<char>(first));
            }
            ++offset;
            continue;
        }

        size_t sequenceLength = 0;
        uint32_t codePoint = 0;
        if ((first & 0xE0) == 0xC0) {
            sequenceLength = 2;
            codePoint = first & 0x1F;
        } else if ((first & 0xF0) == 0xE0) {
            sequenceLength = 3;
            codePoint = first & 0x0F;
        } else if ((first & 0xF8) == 0xF0) {
            sequenceLength = 4;
            codePoint = first & 0x07;
        } else {
            ++offset;
            continue;
        }

        if (offset + sequenceLength > data.size()) {
            break;
        }
        bool valid = true;
        for (size_t i = 1; i < sequenceLength; ++i) {
            const uint8_t next = data[offset + i];
            if ((next & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if (!valid) {
            ++offset;
            continue;
        }

        const bool overlong = (sequenceLength == 2 && codePoint < 0x80) ||
            (sequenceLength == 3 && codePoint < 0x800) ||
            (sequenceLength == 4 && codePoint < 0x10000);
        if (overlong || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
            ++offset;
            continue;
        }

        appendUtf8(output, codePoint);
        offset += sequenceLength;
    }
    return trimMetadataText(std::move(output));
}

std::string decodeId3Text(std::span<const uint8_t> payload, uint8_t encoding) {
    if (encoding == 1) {
        return trimMetadataText(utf16ToUtf8(payload, false));
    }
    if (encoding == 2) {
        return trimMetadataText(utf16ToUtf8(payload, true));
    }
    if (encoding == 3) {
        return sanitizeUtf8(payload);
    }
    return trimMetadataText(latin1ToUtf8(payload));
}

std::string trimMetadataText(std::string text) {
    while (
        !text.empty() &&
        (text.back() == '\0' || text.back() == ' ' || text.back() == '\r' || text.back() == '\n')) {
        text.pop_back();
    }
    size_t start = 0;
    while (
        start < text.size() &&
        (text[start] == ' ' || text[start] == '\r' || text[start] == '\n' || text[start] == '\t')) {
        ++start;
    }
    if (start > 0) {
        text.erase(0, start);
    }
    if (text.size() > kMaxTextBytes) {
        text.resize(kMaxTextBytes);
    }
    return text;
}

int parseLeadingInt(std::string_view text) {
    size_t offset = 0;
    while (offset < text.size() && (text[offset] == ' ' || text[offset] == '\t')) {
        ++offset;
    }
    int value = 0;
    bool any = false;
    while (offset < text.size() && text[offset] >= '0' && text[offset] <= '9') {
        any = true;
        value = value * 10 + (text[offset] - '0');
        if (value > 100000) {
            return 100000;
        }
        ++offset;
    }
    return any ? value : 0;
}

void assignIfEmpty(std::string& target, const std::string& value) {
    if (target.empty() && !value.empty()) {
        target = value;
    }
}

namespace {

bool base64DecodeBytes(
    std::span<const uint8_t> text,
    std::vector<uint8_t>& output,
    size_t maxBytes
) {
    constexpr int8_t kInvalid = -1;
    constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::array<int8_t, 256> table{};
    table.fill(kInvalid);
    for (size_t i = 0; i < kAlphabet.size(); ++i) {
        table[static_cast<uint8_t>(kAlphabet[i])] = static_cast<int8_t>(i);
    }

    output.clear();
    uint32_t accumulator = 0;
    int bits = 0;
    for (const auto byte : text) {
        if (byte == '=' || byte == ' ' || byte == '\n' || byte == '\r' || byte == '\t') {
            if (byte == '=') {
                break;
            }
            continue;
        }
        const int8_t value = table[byte];
        if (value < 0) {
            return false;
        }
        accumulator = (accumulator << 6) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (output.size() >= maxBytes) {
                return false;
            }
            output.push_back(static_cast<uint8_t>((accumulator >> bits) & 0xFF));
        }
    }
    return true;
}

}

bool base64Decode(std::string_view text, std::vector<uint8_t>& output, size_t maxBytes) {
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size());
    for (const char value : text) {
        bytes.push_back(static_cast<uint8_t>(value));
    }
    return base64DecodeBytes(bytes, output, maxBytes);
}

void applyPictureBlock(std::span<const uint8_t> block, Metadata& metadata) {
    applyPictureBlockInternal(block, metadata, true);
}

void applyVorbisCommentValue(std::string_view key, std::string_view value, Metadata& metadata) {
    const std::string lower = asciiLower(key);
    const std::string text = trimMetadataText(std::string(value));
    if (text.empty()) {
        return;
    }

    if (lower == "title") {
        assignIfEmpty(metadata.title, text);
    } else if (lower == "artist") {
        assignIfEmpty(metadata.artist, text);
    } else if (lower == "album") {
        assignIfEmpty(metadata.album, text);
    } else if (lower == "albumartist" || lower == "album artist") {
        assignIfEmpty(metadata.albumArtist, text);
    } else if (lower == "youtube_music_id") {
        assignIfEmpty(metadata.sourceId, text);
    } else if (lower == "genre") {
        assignIfEmpty(metadata.genre, text);
    } else if (lower == "tracknumber") {
        if (metadata.trackNo == 0) {
            metadata.trackNo = parseLeadingInt(text);
        }
    } else if (lower == "discnumber") {
        if (metadata.discNo == 0) {
            metadata.discNo = parseLeadingInt(text);
        }
    } else if (lower == "date" || lower == "year") {
        if (metadata.year == 0) {
            metadata.year = parseLeadingInt(text);
            if (metadata.year > 9999) {
                metadata.year = metadata.year / 10000;
            }
        }
    } else if (lower == "metadata_block_picture" && metadata.artwork.bytes.empty()) {
        std::vector<uint8_t> decoded;
        if (base64Decode(text, decoded, kMaxArtworkBytes + 64)) {
            applyPictureBlockInternal(decoded, metadata, false);
        }
    } else if (lower == "coverart" && metadata.artwork.bytes.empty()) {
        std::vector<uint8_t> decoded;
        if (base64Decode(text, decoded, kMaxArtworkBytes + 64)) {
            metadata.artwork.mime = "image/jpeg";
            metadata.artwork.bytes = std::move(decoded);
        }
    }
}

void applyVorbisComments(std::span<const uint8_t> payload, Metadata& metadata) {
    size_t offset = 0;
    uint32_t vendorLength = 0;
    if (!readU32LE(payload, offset, vendorLength)) {
        return;
    }
    offset += 4;
    if (vendorLength > payload.size() - offset) {
        return;
    }
    offset += vendorLength;

    uint32_t count = 0;
    if (!readU32LE(payload, offset, count)) {
        return;
    }
    offset += 4;
    if (count > 4096) {
        count = 4096;
    }

    for (uint32_t i = 0; i < count; ++i) {
        uint32_t length = 0;
        if (!readU32LE(payload, offset, length)) {
            return;
        }
        offset += 4;
        if (length > payload.size() - offset) {
            return;
        }
        const auto entry = payload.subspan(offset, length);
        offset += length;

        size_t equals = entry.size();
        for (size_t index = 0; index < entry.size(); ++index) {
            if (entry[index] == '=') {
                equals = index;
                break;
            }
        }
        if (equals == entry.size()) {
            continue;
        }
        const std::string key = bytesToText(entry.first(equals));
        const auto value = entry.subspan(equals + 1);
        const std::string lower = asciiLower(key);
        if (lower == "metadata_block_picture" && metadata.artwork.bytes.empty()) {
            std::vector<uint8_t> decoded;
            if (base64DecodeBytes(value, decoded, kMaxArtworkBytes + 64)) {
                applyPictureBlockInternal(decoded, metadata, false);
            }
        } else if (lower == "coverart" && metadata.artwork.bytes.empty()) {
            std::vector<uint8_t> decoded;
            if (base64DecodeBytes(value, decoded, kMaxArtworkBytes + 64)) {
                metadata.artwork.mime = "image/jpeg";
                metadata.artwork.bytes = std::move(decoded);
            }
        } else {
            applyVorbisCommentValue(key, bytesToText(value), metadata);
        }
    }
}

}
