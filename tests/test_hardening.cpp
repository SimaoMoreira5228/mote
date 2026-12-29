#include "audio/decoder.hpp"
#include "core/file_stream.hpp"
#include "media/artwork.hpp"
#include "media/metadata.hpp"
#include "media/tag_readers.hpp"
#include "test_framework.hpp"

#if defined(MOTE_HAVE_CURL)
#include "remote/http_client.hpp"
#include "remote/json.hpp"
#include "remote/ytmusic_response.hpp"
#endif

#if !defined(_WIN32) && defined(MOTE_HAVE_CURL)
#include "local_http_server.hpp"
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using namespace mote;

namespace {

struct DeterministicRng {
    uint64_t state = 0x9E3779B97F4A7C15ULL;

    uint32_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<uint32_t>(state >> 16);
    }

    uint8_t byte() {
        return static_cast<uint8_t>(next() & 0xFF);
    }
};

__unsafe std::string fixturePath(const char* name) {
    return std::string(MOTE_FIXTURE_DIR) + "/" + name;
}

__unsafe std::string temporaryPath(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

__unsafe bool writeBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    bool ok = true;
    if (!bytes.empty()) {
        ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    }
    std::fclose(file);
    return ok;
}

__unsafe std::vector<uint8_t> readFixtureBytes(const char* name) {
    auto streamResult = FileStream::openRead(fixturePath(name));
    if (!streamResult.has_value()) {
        return {};
    }
    auto stream = std::move(*streamResult);
    if (stream.size() > 16 * 1024 * 1024) {
        return {};
    }
    auto data = stream.readSpan(0, static_cast<size_t>(stream.size()));
    if (!data.has_value()) {
        return {};
    }
    return std::move(*data);
}

void copyPrefix(std::vector<uint8_t>& output, const std::vector<uint8_t>& source, size_t length) {
    const auto count = std::min(length, source.size());
    for (size_t index = 0; index < count; ++index) {
        output.push_back(source[index]);
    }
}

std::vector<uint8_t>
mutateBytes(const std::vector<uint8_t>& source, DeterministicRng& rng, uint32_t iteration) {
    std::vector<uint8_t> output;
    const uint32_t mode = iteration % 7;
    if (mode == 0) {
        const size_t limit = std::min<size_t>(source.size(), 256);
        const size_t length = limit == 0 ? 0 : static_cast<size_t>(rng.next()) % (limit + 1);
        copyPrefix(output, source, length);
        return output;
    }
    if (mode == 1) {
        output = source;
        const uint32_t flips = 1 + (rng.next() % 8);
        for (uint32_t flip = 0; flip < flips; ++flip) {
            if (output.empty()) {
                break;
            }
            const auto index = static_cast<size_t>(rng.next()) % output.size();
            output[index] ^= static_cast<uint8_t>(1u << (rng.next() % 8));
        }
        return output;
    }
    if (mode == 2 || mode == 3) {
        output = source;
        if (!output.empty()) {
            const auto start = static_cast<size_t>(rng.next()) % output.size();
            const auto maxLength = std::min<size_t>(64, output.size() - start);
            const auto length = 1 + (rng.next() % maxLength);
            const uint8_t fill = mode == 2 ? 0xFF : 0x00;
            for (size_t index = 0; index < length; ++index) {
                output[start + index] = fill;
            }
        }
        return output;
    }
    if (mode == 4) {
        const auto length = 1 + (rng.next() % 256);
        output.reserve(length);
        for (uint32_t index = 0; index < length; ++index) {
            output.push_back(rng.byte());
        }
        return output;
    }
    if (mode == 5) {
        copyPrefix(output, source, 12);
        const auto length = 1 + (rng.next() % 512);
        output.reserve(output.size() + length);
        for (uint32_t index = 0; index < length; ++index) {
            output.push_back(rng.byte());
        }
        return output;
    }
    output = source;
    if (!output.empty()) {
        const auto start = static_cast<size_t>(rng.next()) % output.size();
        const auto maxLength = std::min<size_t>(8, output.size() - start);
        const auto length = 1 + (rng.next() % maxLength);
        for (size_t index = 0; index < length; ++index) {
            output[start + index] = index % 2 == 0 ? 0x7F : static_cast<uint8_t>(rng.byte());
        }
    }
    return output;
}

void checkMetadataBounds(const Metadata& metadata) {
    MOTE_CHECK(metadata.title.size() <= 1024);
    MOTE_CHECK(metadata.artist.size() <= 1024);
    MOTE_CHECK(metadata.album.size() <= 1024);
    MOTE_CHECK(metadata.albumArtist.size() <= 1024);
    MOTE_CHECK(metadata.genre.size() <= 1024);
    MOTE_CHECK(metadata.sourceId.size() <= 1024);
    MOTE_CHECK(metadata.artwork.bytes.size() <= 4 * 1024 * 1024);
    MOTE_CHECK(metadata.artwork.mime.size() <= 256);
}

std::string randomAscii(DeterministicRng& rng, size_t length) {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789= _-+\n\t<>/";
    std::string output;
    output.reserve(length);
    for (size_t index = 0; index < length; ++index) {
        output.push_back(kAlphabet[rng.next() % kAlphabet.size()]);
    }
    return output;
}

}

MOTE_TEST(hardening_malformed_audio_containers) {
    struct FormatCase {
        const char* fixture;
        const char* extension;
    };
    static constexpr FormatCase kFormats[] = {
        {"tone.wav", "wav"},
        {"tone.mp3", "mp3"},
        {"tone.flac", "flac"},
        {"tone.ogg", "ogg"},
        {"tone.opus", "opus"},
    };

    for (size_t formatIndex = 0; formatIndex < std::size(kFormats); ++formatIndex) {
        const auto& format = kFormats[formatIndex];
        const auto original = readFixtureBytes(format.fixture);
        MOTE_REQUIRE(!original.empty());
        DeterministicRng rng;
        rng.state ^= static_cast<uint64_t>(formatIndex + 1) * 0xD1B54A32D192ED03ULL;
        const auto path =
            temporaryPath((std::string("mote-hardening.") + format.extension).c_str());
        for (uint32_t iteration = 0; iteration < 28; ++iteration) {
            const auto mutated = mutateBytes(original, rng, iteration);
            MOTE_REQUIRE(writeBytes(path, mutated));
            auto metadata = readMetadata(path);
            if (metadata.has_value()) {
                checkMetadataBounds(*metadata);
                if (!metadata->artwork.bytes.empty()) {
                    auto image = decodeArtwork(metadata->artwork.bytes, 16);
                    if (image.has_value()) {
                        MOTE_CHECK_EQ(image->width, 16u);
                        MOTE_CHECK_EQ(image->height, 16u);
                        MOTE_CHECK_EQ(image->rgba.size(), size_t(16 * 16 * 4));
                    }
                }
            }

            Decoder decoder;
            auto opened = decoder.openFile(path);
            if (opened.has_value()) {
                MOTE_CHECK(decoder.isOpen());
                const auto info = decoder.format();
                MOTE_CHECK(info.sourceSampleRate > 0);
                MOTE_CHECK(info.sourceChannels > 0);
                MOTE_CHECK(info.sourceChannels <= 64);
                MOTE_CHECK(info.durationMs >= 0);
                std::vector<int16_t> pcm(2048);
                for (int chunk = 0; chunk < 4; ++chunk) {
                    auto decoded = decoder.decode(pcm);
                    if (!decoded.has_value()) {
                        break;
                    }
                    MOTE_CHECK(*decoded <= pcm.size() / 2);
                    if (*decoded == 0) {
                        break;
                    }
                }
                (void)decoder.seekMs(-1000);
                (void)decoder.seekMs(0);
                (void)decoder.seekMs(3600000);
                auto afterSeek = decoder.decode(pcm);
                if (afterSeek.has_value()) {
                    MOTE_CHECK(*afterSeek <= pcm.size() / 2);
                }
                decoder.close();
                MOTE_CHECK(!decoder.isOpen());
            } else {
                MOTE_CHECK(!decoder.isOpen());
            }
        }
        std::remove(path.c_str());
    }

    const auto artwork = readFixtureBytes("cover.png");
    MOTE_REQUIRE(!artwork.empty());
    DeterministicRng artworkRng;
    for (uint32_t iteration = 0; iteration < 24; ++iteration) {
        const auto mutated = mutateBytes(artwork, artworkRng, iteration);
        auto image = decodeArtwork(mutated, 16);
        if (image.has_value()) {
            MOTE_CHECK_EQ(image->width, 16u);
            MOTE_CHECK_EQ(image->height, 16u);
            MOTE_CHECK_EQ(image->rgba.size(), size_t(16 * 16 * 4));
        }
        MOTE_CHECK(!decodeArtwork(mutated, 0).has_value());
    }
}

MOTE_TEST(hardening_malformed_metadata_tags) {
    DeterministicRng rng;
    for (uint32_t iteration = 0; iteration < 192; ++iteration) {
        const auto length = rng.next() % 640;
        std::vector<uint8_t> data(length);
        for (size_t index = 0; index < data.size(); ++index) {
            data[index] = rng.byte();
        }
        if (iteration % 11 == 0 && data.size() >= 10) {
            data[0] = 'I';
            data[1] = 'D';
            data[2] = '3';
            data[3] = static_cast<uint8_t>(2 + iteration % 3);
            data[4] = 0;
            data[5] = static_cast<uint8_t>(rng.next() & 0xFF);
        } else if (iteration % 13 == 0 && data.size() >= 128) {
            data[0] = 'T';
            data[1] = 'A';
            data[2] = 'G';
        }

        Metadata metadata;
        tags::parseId3v2Tag(data, metadata);
        tags::parseId3v1Tag(data, metadata);
        tags::applyVorbisComments(data, metadata);
        tags::applyPictureBlock(data, metadata);
        checkMetadataBounds(metadata);

        const auto text = randomAscii(rng, rng.next() % 96);
        auto metadataForComment = metadata;
        tags::applyVorbisCommentValue("metadata_block_picture", text, metadataForComment);
        tags::applyVorbisCommentValue("title", text, metadataForComment);
        tags::applyVorbisCommentValue("tracknumber", text, metadataForComment);
        checkMetadataBounds(metadataForComment);

        for (uint8_t encoding = 0; encoding < 6; ++encoding) {
            auto decoded = tags::decodeId3Text(data, encoding);
            MOTE_CHECK(decoded.size() <= 1024);
            auto utf16 = tags::utf16ToUtf8(data, encoding % 2 == 0);
            MOTE_CHECK(utf16.size() <= 1024);
        }
        auto sanitized = tags::sanitizeUtf8(data);
        MOTE_CHECK(sanitized.size() <= 1024);
        std::vector<uint8_t> decodedBase64;
        if (tags::base64Decode(text, decodedBase64, 64)) {
            MOTE_CHECK(decodedBase64.size() <= 64);
        }
    }

    {
        std::vector<uint8_t> hugeId3 = {'I', 'D', '3', 4, 0, 0, 0x7F, 0x7F, 0x7F, 0x7F};
        Metadata metadata;
        tags::parseId3v2Tag(hugeId3, metadata);
        MOTE_CHECK(metadata.title.empty());
        MOTE_CHECK(metadata.artwork.bytes.empty());
    }
    {
        std::vector<uint8_t> picture(40, 0);
        picture[0] = 0;
        picture[1] = 0;
        picture[2] = 0;
        picture[3] = 3;
        picture[4] = 0x7F;
        picture[5] = 0xFF;
        picture[6] = 0xFF;
        picture[7] = 0xFF;
        Metadata metadata;
        tags::applyPictureBlock(picture, metadata);
        MOTE_CHECK(metadata.artwork.bytes.empty());
    }
    {
        std::vector<uint8_t> comments = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        Metadata metadata;
        tags::applyVorbisComments(comments, metadata);
        checkMetadataBounds(metadata);
    }
}

#if defined(MOTE_HAVE_CURL)
MOTE_TEST(hardening_malformed_json_and_ytmusic_responses) {
    const char* staticJson[] = {
        "",
        " ",
        "{",
        "[",
        "{\"a\":",
        "null",
        "true",
        "123",
        "\"text\"",
        "{\"a\":1,\"a\":2,\"b\":[1,2,{\"c\":null}]}",
        "{\"bad\":\"\xFF\xFE\"}",
        "{\"a\":1}trailing",
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[",
    };
    for (const auto* text : staticJson) {
        auto document = JsonDocument::parse(text);
        if (document.valid()) {
            const auto root = document.root();
            (void)root.isObject();
            (void)root.isArray();
            (void)root.arraySize();
            (void)root.arrayAt(100000);
            (void)root.member("missing");
            auto members = root.members();
            JsonValue child;
            for (int index = 0; index < 8 && members.next(child); ++index) {
                (void)child.isString();
                (void)child.member("nested");
            }
        }
    }

    std::string deep;
    for (int index = 0; index < 128; ++index) {
        deep += "[";
    }
    for (int index = 0; index < 128; ++index) {
        deep += "]";
    }
    (void)JsonDocument::parse(deep);

    DeterministicRng rng;
    for (uint32_t iteration = 0; iteration < 96; ++iteration) {
        const auto length = rng.next() % 512;
        std::vector<uint8_t> bytes(length);
        for (size_t index = 0; index < bytes.size(); ++index) {
            bytes[index] = rng.byte();
        }
        const std::string text(bytes.begin(), bytes.end());
        auto document = JsonDocument::parse(text);
        if (document.valid()) {
            const auto root = document.root();
            (void)root.members();
            (void)root.arrayAt(0);
        }
    }

    std::vector<std::string> seeds = {
        R"({"contents":{"musicShelfRenderer":{"contents":[]}}})",
        R"({"contents":{"singleColumnMusicWatchNextResultsRenderer":{"tabbedRenderer":{"watchNextTabbedResultsRenderer":{"tabs":[]}}}}})",
        R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[]}})",
        R"({"contents":{"accountSettings":{"accountName":"A","accountId":"B"}}})",
        R"({"responseContext":{"visitorData":"visitor"}})",
        R"({"playlistId":"PL1"})",
        R"({"playbackTracking":{"videostatsPlaybackUrl":{"baseUrl":"https://example.invalid"}}})",
    };
    DeterministicRng responseRng;
    for (size_t seedIndex = 0; seedIndex < seeds.size(); ++seedIndex) {
        const auto original =
            std::vector<uint8_t>(seeds[seedIndex].begin(), seeds[seedIndex].end());
        for (uint32_t iteration = 0; iteration < 16; ++iteration) {
            const auto mutated =
                mutateBytes(original, responseRng, iteration + static_cast<uint32_t>(seedIndex));
            const std::string body(mutated.begin(), mutated.end());
            const HttpResponse response{200, body};

            for (auto filter :
                 {RemoteSearchFilter::Songs,
                  RemoteSearchFilter::Albums,
                  RemoteSearchFilter::Artists,
                  RemoteSearchFilter::Playlists}) {
                auto search = parseSearchResponse(response, filter);
                if (search.has_value()) {
                    MOTE_CHECK(search->tracks.size() <= 100);
                    MOTE_CHECK(search->albums.size() <= 100);
                    MOTE_CHECK(search->artists.size() <= 100);
                    MOTE_CHECK(search->playlists.size() <= 100);
                }
            }
            auto albums = parseAlbumListResponse(response);
            if (albums.has_value()) {
                MOTE_CHECK(albums->albums.size() <= 100);
            }
            auto artists = parseArtistListResponse(response);
            if (artists.has_value()) {
                MOTE_CHECK(artists->artists.size() <= 100);
            }
            auto tracks = parseTracksPage(response, 4);
            if (tracks.has_value()) {
                MOTE_CHECK(tracks->tracks.size() <= 4);
            }
            auto playlists = parsePlaylistsResponse(response);
            if (playlists.has_value()) {
                MOTE_CHECK(playlists->playlists.size() <= 100);
            }
            auto watch = parseWatchPlaylistResponse(response);
            if (watch.has_value()) {
                MOTE_CHECK(watch->tracks.size() <= 50);
            }
            auto lyrics = parseLyricsResponse(response);
            if (lyrics.has_value()) {
                MOTE_CHECK(lyrics->size() <= 256 * 1024);
            }
            (void)parseAccountResponse(response);
            auto visitor = parseVisitorDataResponse(response);
            if (visitor.has_value()) {
                MOTE_CHECK(visitor->size() <= 4096);
            }
            auto player = parsePlayerAudioResponse(response, 1000);
            if (player.has_value()) {
                MOTE_CHECK(player->url.size() <= 8192);
                MOTE_CHECK(player->contentLength <= 64LL * 1024 * 1024);
            }
            (void)parseCreatedPlaylistId(response);
            (void)parsePlaybackTrackingUrl(response);
        }
    }

    std::string bulk = R"({"contents":{"musicShelfRenderer":{"contents":[)";
    for (int index = 0; index < 160; ++index) {
        if (index > 0) {
            bulk += ",";
        }
        bulk += R"({"musicResponsiveListItemRenderer":{"playlistItemData":{"videoId":"v)" +
            std::to_string(index) +
            R"("},"flexColumns":[{"musicResponsiveListItemFlexColumnRenderer":{"text":{"runs":[{"text":"Track"}]}}}]}})";
    }
    bulk += "]}}}";
    const HttpResponse bulkResponse{200, bulk};
    auto limitedTracks = parseTracksPage(bulkResponse, 4);
    MOTE_REQUIRE(limitedTracks.has_value());
    MOTE_CHECK_EQ(limitedTracks->tracks.size(), size_t(4));
    auto limitedSearch = parseSearchResponse(bulkResponse, RemoteSearchFilter::Songs);
    MOTE_REQUIRE(limitedSearch.has_value());
    MOTE_CHECK(limitedSearch->tracks.size() <= 100);

    std::string hugeLyrics =
        R"({"contents":{"sectionListRenderer":{"contents":[{"musicDescriptionShelfRenderer":{"description":{"simpleText":")" +
        std::string(300 * 1024, 'x') + R"("}}}]}}})";
    const HttpResponse hugeLyricsResponse{200, hugeLyrics};
    MOTE_CHECK(!parseLyricsResponse(hugeLyricsResponse).has_value());
}
#endif

#if !defined(_WIN32) && defined(MOTE_HAVE_CURL)
MOTE_TEST(hardening_malformed_webm_remote_stream) {
    using mote::test::LocalHttpServer;
    const auto original = readFixtureBytes("tone.webm");
    MOTE_REQUIRE(!original.empty());

    std::vector<uint8_t> currentAudio = original;
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&currentAudio](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target != "/audio.webm") {
            response.status = 404;
            return response;
        }
        const auto range = request.headers.find("range");
        if (range == request.headers.end() || range->second.rfind("bytes=", 0) != 0) {
            response.status = 200;
            response.contentType = "audio/webm";
            response.body.assign(currentAudio.begin(), currentAudio.end());
            return response;
        }
        const auto value = std::string_view(range->second).substr(6);
        const auto dash = value.find('-');
        if (dash == std::string_view::npos) {
            response.status = 416;
            return response;
        }
        auto parseNumber = [](std::string_view text, size_t& number) {
            if (text.empty()) {
                return false;
            }
            number = 0;
            for (const auto character : text) {
                if (character < '0' || character > '9') {
                    return false;
                }
                const size_t digit = static_cast<size_t>(character - '0');
                if (number > (std::numeric_limits<size_t>::max() - digit) / 10) {
                    return false;
                }
                number = number * 10 + digit;
            }
            return true;
        };
        size_t start = 0;
        size_t end = 0;
        if (!parseNumber(value.substr(0, dash), start) ||
            !parseNumber(value.substr(dash + 1), end) || start >= currentAudio.size() ||
            end < start) {
            response.status = 416;
            return response;
        }
        const size_t last = std::min(end, currentAudio.size() - 1);
        response.status = 206;
        response.contentType = "audio/webm";
        response.headers.push_back(
            "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(last) + "/" +
            std::to_string(currentAudio.size())
        );
        response.body.assign(
            currentAudio.begin() + static_cast<std::ptrdiff_t>(start),
            currentAudio.begin() + static_cast<std::ptrdiff_t>(last + 1)
        );
        return response;
    }));

    DeterministicRng rng;
    Decoder decoder;
    for (uint32_t iteration = 0; iteration < 24; ++iteration) {
        currentAudio = mutateBytes(original, rng, iteration);
        RemoteAudioSpec spec;
        spec.url = server.baseUrl() + "/audio.webm";
        spec.userAgent = "mote-hardening-webm";
        spec.durationMs = 2000;
        spec.contentLength = static_cast<int64_t>(currentAudio.size());
        spec.allowInsecureLoopback = true;
        auto opened = decoder.openRemote(spec);
        if (opened.has_value()) {
            MOTE_CHECK(decoder.isOpen());
            MOTE_CHECK(decoder.format().durationMs >= 0);
            std::vector<int16_t> pcm(2048);
            for (int chunk = 0; chunk < 3; ++chunk) {
                auto decoded = decoder.decode(pcm);
                if (!decoded.has_value()) {
                    break;
                }
                MOTE_CHECK(*decoded <= pcm.size() / 2);
                if (*decoded == 0) {
                    break;
                }
            }
            (void)decoder.seekMs(500);
            decoder.close();
            MOTE_CHECK(!decoder.isOpen());
        } else {
            MOTE_CHECK(!decoder.isOpen());
        }
    }
    server.stop();
}

MOTE_TEST(hardening_bounded_network_inputs) {
    using mote::test::LocalHttpServer;
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target == "/small") {
            response.body = std::string(1024, 'a');
        } else if (request.target == "/large") {
            response.body = std::string(256 * 1024, 'b');
        } else {
            response.status = 404;
            response.body = "{}";
        }
        return response;
    }));

    HttpClient client(true);
    HttpRequest small;
    small.url = server.baseUrl() + "/small";
    small.maxResponseBytes = 1024;
    auto smallResponse = client.send(small);
    MOTE_REQUIRE(smallResponse.has_value());
    MOTE_CHECK_EQ(smallResponse->body.size(), size_t(1024));

    HttpRequest large;
    large.url = server.baseUrl() + "/large";
    large.maxResponseBytes = 1024;
    auto largeResponse = client.send(large);
    MOTE_CHECK(!largeResponse.has_value());

    const auto requestsBeforeRejects = server.requests().size();
    HttpRequest badTimeouts;
    badTimeouts.url = server.baseUrl() + "/small";
    badTimeouts.timeoutMs = 0;
    MOTE_CHECK(!client.send(badTimeouts).has_value());
    HttpRequest badLimit;
    badLimit.url = server.baseUrl() + "/small";
    badLimit.maxResponseBytes = 0;
    MOTE_CHECK(!client.send(badLimit).has_value());
    HttpRequest hugeLimit;
    hugeLimit.url = server.baseUrl() + "/small";
    hugeLimit.maxResponseBytes = 8 * 1024 * 1024 + 1;
    MOTE_CHECK(!client.send(hugeLimit).has_value());

    HttpRequest hugeUrl;
    hugeUrl.url = "https://example.invalid/" + std::string(9000, 'a');
    MOTE_CHECK(!client.send(hugeUrl).has_value());

    HttpRequest badHeader;
    badHeader.url = server.baseUrl() + "/small";
    badHeader.headers.push_back("X-Test: " + std::string(9000, 'a'));
    MOTE_CHECK(!client.send(badHeader).has_value());

    HttpRequest manyHeaders;
    manyHeaders.url = server.baseUrl() + "/small";
    for (int index = 0; index < 70; ++index) {
        manyHeaders.headers.push_back("X-T" + std::to_string(index) + ": v");
    }
    MOTE_CHECK(!client.send(manyHeaders).has_value());
    MOTE_CHECK_EQ(server.requests().size(), requestsBeforeRejects);

    DeterministicRng rng;
    for (uint32_t iteration = 0; iteration < 512; ++iteration) {
        const auto length = rng.next() % 96;
        std::string url;
        if (iteration % 4 == 0) {
            url = "https://";
        } else if (iteration % 4 == 1) {
            url = "http://127.0.0.1:";
        } else if (iteration % 4 == 2) {
            url = "ftp://";
        }
        for (uint32_t index = 0; index < length; ++index) {
            url.push_back(static_cast<char>(rng.next() & 0x7F));
        }
        const bool allowed = HttpClient::isAllowedUrl(url, iteration % 2 == 0);
        if (allowed) {
            MOTE_CHECK(url.rfind("https://", 0) == 0 || url.rfind("http://127.0.0.1", 0) == 0);
        }
    }

    server.stop();
}
#endif
