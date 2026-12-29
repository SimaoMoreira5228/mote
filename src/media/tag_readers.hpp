#pragma once

#include "core/file_stream.hpp"
#include "core/outcome.hpp"
#include "media/metadata.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace mote::tags {

bool readU16BE(std::span<const uint8_t> data, size_t offset, uint16_t& value);
bool readU16LE(std::span<const uint8_t> data, size_t offset, uint16_t& value);
bool readU32BE(std::span<const uint8_t> data, size_t offset, uint32_t& value);
bool readU32LE(std::span<const uint8_t> data, size_t offset, uint32_t& value);
bool readU64LE(std::span<const uint8_t> data, size_t offset, uint64_t& value);
bool readU64BE(std::span<const uint8_t> data, size_t offset, uint64_t& value);
uint32_t decodeSynchsafe(std::span<const uint8_t> data, size_t offset);

std::string latin1ToUtf8(std::span<const uint8_t> data);
std::string utf16ToUtf8(std::span<const uint8_t> data, bool defaultBigEndian);
std::string decodeId3Text(std::span<const uint8_t> payload, uint8_t encoding);
std::string sanitizeUtf8(std::span<const uint8_t> data);
std::string trimMetadataText(std::string text);

int parseLeadingInt(std::string_view text);
void assignIfEmpty(std::string& target, const std::string& value);

bool base64Decode(std::string_view text, std::vector<uint8_t>& output, size_t maxBytes);
void applyPictureBlock(std::span<const uint8_t> block, Metadata& metadata);
void applyVorbisComments(std::span<const uint8_t> payload, Metadata& metadata);
void applyVorbisCommentValue(std::string_view key, std::string_view value, Metadata& metadata);

void parseId3v2Tag(std::span<const uint8_t> tag, Metadata& metadata);
void parseId3v1Tag(std::span<const uint8_t> tag, Metadata& metadata);

Outcome<Metadata> parseMp3File(const std::string& path);
Outcome<Metadata> parseFlacFile(const std::string& path);
Outcome<Metadata> parseOggFile(const std::string& path);
Outcome<Metadata> parseWavFile(const std::string& path);

}
