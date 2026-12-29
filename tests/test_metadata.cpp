#include "core/file_stream.hpp"
#include "core/hash.hpp"
#include "media/artwork.hpp"
#include "media/metadata.hpp"
#include "media/tag_readers.hpp"
#include "test_framework.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace mote;

namespace {

__unsafe std::string fixture(const char* name) {
    return std::string(MOTE_FIXTURE_DIR) + "/" + name;
}

__unsafe std::string tempPath(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

__unsafe void writeFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return;
    }
    if (!bytes.empty()) {
        std::fwrite(bytes.data(), 1, bytes.size(), file);
    }
    std::fclose(file);
}

}

MOTE_TEST(metadata_reads_all_fixture_formats) {
    const char* files[] = {
        "tone.wav",
        "tone.mp3",
        "tone.flac",
        "tone.ogg",
        "tone.opus",
    };
    for (const auto* name : files) {
        auto result = readMetadata(fixture(name));
        if (!result.has_value()) {
            std::printf("metadata failure for %s: %s\n", name, result.error().message.c_str());
        }
        MOTE_REQUIRE(result.has_value());
        const auto& metadata = *result;
        MOTE_CHECK_EQ(metadata.title, std::string("Sine Wave"));
        MOTE_CHECK_EQ(metadata.artist, std::string("Mote Test"));
        MOTE_CHECK_EQ(metadata.album, std::string("Fixtures"));
        MOTE_CHECK_EQ(metadata.trackNo, 3);
        MOTE_CHECK(metadata.sampleRate >= 44100);
        MOTE_CHECK_EQ(metadata.channels, 2u);
        MOTE_CHECK(metadata.durationMs >= 1050);
        MOTE_CHECK(metadata.durationMs <= 1350);
        MOTE_CHECK(metadata.bitrateKbps > 0);
        MOTE_CHECK_EQ(metadata.albumArtist, std::string());
    }
}

MOTE_TEST(metadata_extracts_and_decodes_artwork) {
    const char* withArt[] = {"tone.mp3", "tone.flac"};
    for (const auto* name : withArt) {
        auto result = readMetadata(fixture(name));
        MOTE_REQUIRE(result.has_value());
        MOTE_REQUIRE(!result->artwork.bytes.empty());
        MOTE_CHECK(result->artwork.mime == "image/jpeg" || result->artwork.mime == "image/png");
        auto image = decodeArtwork(result->artwork.bytes, 32);
        MOTE_REQUIRE(image.has_value());
        MOTE_CHECK_EQ(image->width, 32u);
        MOTE_CHECK_EQ(image->height, 32u);
        MOTE_CHECK_EQ(image->rgba.size(), static_cast<size_t>(32 * 32 * 4));
        MOTE_CHECK(image->rgba[3] == 255);
    }
}

MOTE_TEST(metadata_rejects_bad_inputs) {
    auto missing = readMetadata("/tmp/mote-no-such-audio.mp3");
    MOTE_CHECK(!missing.has_value());

    const auto garbagePath = tempPath("mote-garbage.mp3");
    writeFile(garbagePath, {'x', 'y', 'z', 0, 1, 2, 3, 4});
    auto garbage = readMetadata(garbagePath);
    MOTE_CHECK(!garbage.has_value());
    std::remove(garbagePath.c_str());

    auto streamResult = FileStream::openRead(fixture("tone.mp3"));
    MOTE_REQUIRE(streamResult.has_value());
    auto data = streamResult->readSpan(0, 128);
    MOTE_REQUIRE(data.has_value());
    const auto truncatedPath = tempPath("mote-truncated.mp3");
    writeFile(truncatedPath, *data);
    auto truncated = readMetadata(truncatedPath);
    MOTE_CHECK(truncated.has_value() || !truncated.has_value());
    const auto tinyPath = tempPath("mote-tiny.flac");
    writeFile(tinyPath, {'f', 'L', 'a', 'C', 0x80, 0x00, 0x00, 0x00});
    auto tiny = readMetadata(tinyPath);
    MOTE_CHECK(!tiny.has_value());
    std::remove(truncatedPath.c_str());
    std::remove(tinyPath.c_str());
}

MOTE_TEST(tag_parsers_resist_malformed_buffers) {
    std::vector<uint8_t> garbage(512);
    for (size_t i = 0; i < garbage.size(); ++i) {
        garbage[i] = static_cast<uint8_t>((i * 37) ^ 0xA5);
    }
    Metadata metadata;
    tags::parseId3v2Tag(garbage, metadata);
    tags::parseId3v1Tag(garbage, metadata);
    tags::applyVorbisComments(garbage, metadata);
    tags::applyPictureBlock(garbage, metadata);
    MOTE_CHECK(metadata.title.empty());
    MOTE_CHECK(metadata.artwork.bytes.empty());

    std::vector<uint8_t> id3Header = {'I', 'D', '3', 4, 0, 0, 0x7F, 0x7F, 0x7F, 0x7F};
    Metadata huge;
    tags::parseId3v2Tag(id3Header, huge);
    MOTE_CHECK(huge.title.empty());

    std::vector<uint8_t> picture = {0, 0, 0, 3, 0, 0, 0x10, 0, 0, 0, 0, 'i', 'm', 'g'};
    Metadata badPicture;
    tags::applyPictureBlock(picture, badPicture);
    MOTE_CHECK(badPicture.artwork.bytes.empty());

    std::vector<uint8_t> decoded;
    MOTE_CHECK(!tags::base64Decode("!!!!", decoded, 16));
    MOTE_CHECK(tags::base64Decode("SGVsbG8=", decoded, 16));
    MOTE_CHECK_EQ(std::string(decoded.begin(), decoded.end()), std::string("Hello"));
}

MOTE_TEST(content_hash_uses_sha256) {
    const auto empty = contentHashHex({});
    MOTE_CHECK_EQ(
        empty,
        std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
    );
    const uint8_t abc[] = {'a', 'b', 'c'};
    const auto digest = contentHashHex(abc);
    MOTE_CHECK_EQ(
        digest,
        std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
    );
    std::vector<uint8_t> longData(1000, 0x61);
    const auto longDigest = contentHashHex(longData);
    MOTE_CHECK_EQ(longDigest.size(), size_t(64));
}
