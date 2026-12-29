#include "remote/ytmusic_response.hpp"

#include "remote/json.hpp"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace mote {

namespace {

constexpr int kMaxJsonDepth = 32;

Outcome<JsonDocument> parseJsonDocument(const HttpResponse& response) {
    auto document = JsonDocument::parse(response.body);
    if (!document.valid()) {
        return failure("service returned invalid json");
    }
    if (!document.root().isObject()) {
        return failure("service returned unexpected json");
    }
    return document;
}

std::string textFromRuns(const JsonValue& textObject) {
    if (!textObject.valid()) {
        return {};
    }
    const auto simple = textObject.member("simpleText").stringValue();
    if (!simple.empty()) {
        return simple;
    }
    const auto runs = textObject.member("runs");
    if (!runs.isArray()) {
        return {};
    }
    std::string output;
    for (size_t index = 0; index < runs.arraySize(); ++index) {
        const auto part = runs.arrayAt(index).member("text").stringValue();
        if (!output.empty() && !part.empty()) {
            output.push_back(' ');
        }
        output += part;
    }
    return output;
}

void collectRunTexts(const JsonValue& runs, std::vector<std::string>& output) {
    if (!runs.isArray()) {
        return;
    }
    for (size_t index = 0; index < runs.arraySize(); ++index) {
        auto part = runs.arrayAt(index).member("text").stringValue();
        if (!part.empty()) {
            output.push_back(std::move(part));
        }
    }
}

std::string columnText(const JsonValue& column) {
    if (!column.isObject()) {
        return {};
    }
    auto renderer = column.member("musicResponsiveListItemFlexColumnRenderer");
    if (!renderer.valid()) {
        renderer = column.member("musicResponsiveListItemFixedColumnRenderer");
    }
    if (!renderer.valid()) {
        return {};
    }
    return textFromRuns(renderer.member("text"));
}

void collectColumnRuns(const JsonValue& column, std::vector<std::string>& output) {
    if (!column.isObject()) {
        return;
    }
    const auto renderer = column.member("musicResponsiveListItemFlexColumnRenderer");
    if (!renderer.valid()) {
        return;
    }
    const auto text = renderer.member("text");
    if (!text.valid()) {
        return;
    }
    const auto simple = text.member("simpleText").stringValue();
    if (!simple.empty()) {
        output.push_back(simple);
        return;
    }
    collectRunTexts(text.member("runs"), output);
}

std::string findStringValue(const JsonValue& value, std::string_view key, int depth) {
    if (!value.valid() || depth > kMaxJsonDepth) {
        return {};
    }
    if (value.isObject()) {
        const auto found = value.member(key);
        if (found.isString()) {
            return found.stringValue();
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            const auto result = findStringValue(child, key, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
        return {};
    }
    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            const auto result = findStringValue(value.arrayAt(index), key, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
    }
    return {};
}

std::string findTextValue(const JsonValue& value, std::string_view key, int depth) {
    if (!value.valid() || depth > kMaxJsonDepth) {
        return {};
    }
    if (value.isObject()) {
        const auto found = value.member(key);
        if (found.valid()) {
            const auto text = found.stringValue();
            if (!text.empty()) {
                return text;
            }
            const auto runsText = textFromRuns(found);
            if (!runsText.empty()) {
                return runsText;
            }
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            const auto result = findTextValue(child, key, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
        return {};
    }
    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            const auto result = findTextValue(value.arrayAt(index), key, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
    }
    return {};
}

int64_t parseClockDuration(std::string_view text) {
    int64_t totalSeconds = 0;
    int parts = 0;
    int64_t current = 0;
    for (const auto raw : text) {
        if (raw >= '0' && raw <= '9') {
            current = current * 10 + (raw - '0');
        } else if (raw == ':') {
            totalSeconds = totalSeconds * 60 + current;
            current = 0;
            ++parts;
        } else if (raw == ' ') {
            continue;
        } else {
            return 0;
        }
    }
    if (parts == 0) {
        return 0;
    }
    totalSeconds = totalSeconds * 60 + current;
    return totalSeconds * 1000;
}

std::string trimSubtitlePart(std::string value) {
    while (!value.empty() &&
           (value.front() == ' ' || value.front() == '\t' || value.front() == '.' ||
            value.front() == '-')) {
        value.erase(0, 1);
    }
    while (!value.empty() &&
           (value.back() == ' ' || value.back() == '\t' || value.back() == '.' ||
            value.back() == '-')) {
        value.pop_back();
    }
    return value;
}

bool isSubtitleSeparator(const std::string& part) {
    const auto trimmed = trimSubtitlePart(part);
    return trimmed == "\xE2\x80\xA2" || trimmed == "\xC2\xB7" || trimmed == "|";
}

struct SubtitleParts {
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
};

SubtitleParts parseSubtitleParts(const std::vector<std::string>& runs) {
    std::vector<std::string> groups;
    std::string current;
    SubtitleParts parts;
    for (const auto& part : runs) {
        const auto duration = parseClockDuration(part);
        if (duration > 0) {
            parts.durationMs = duration;
            continue;
        }
        if (isSubtitleSeparator(part)) {
            const auto cleaned = trimSubtitlePart(current);
            if (!cleaned.empty()) {
                groups.push_back(cleaned);
            }
            current.clear();
            continue;
        }
        current += part;
    }
    const auto tail = trimSubtitlePart(current);
    if (!tail.empty()) {
        groups.push_back(tail);
    }
    if (groups.size() > 0) {
        parts.artist = groups[0];
    }
    if (groups.size() > 1) {
        parts.album = groups[1];
    }
    return parts;
}

std::string parseArtistAndAlbum(
    const JsonValue& renderer,
    std::string& artist,
    std::string& album,
    int64_t& subtitleDurationMs
) {
    const auto columns = renderer.member("flexColumns");
    if (!columns.isArray()) {
        return {};
    }
    const auto titleColumn = columns.arrayAt(0);
    const auto title = columnText(titleColumn);
    if (title.empty()) {
        return title;
    }

    const auto subtitleColumn = columns.arrayAt(1);
    std::vector<std::string> runs;
    collectColumnRuns(subtitleColumn, runs);
    auto parts = parseSubtitleParts(runs);
    artist = std::move(parts.artist);
    album = std::move(parts.album);
    subtitleDurationMs = parts.durationMs;
    return title;
}

bool parseTrackRenderer(const JsonValue& renderer, RemoteTrack& track) {
    if (!renderer.isObject()) {
        return false;
    }

    track.id = findStringValue(renderer.member("playlistItemData"), "videoId", 0);
    if (track.id.empty()) {
        track.id = findStringValue(renderer, "videoId", 0);
    }
    if (track.id.empty()) {
        return false;
    }

    int64_t subtitleDurationMs = 0;
    track.title = parseArtistAndAlbum(renderer, track.artist, track.album, subtitleDurationMs);
    if (track.title.empty()) {
        return false;
    }

    const auto fixedColumns = renderer.member("fixedColumns");
    if (fixedColumns.isArray()) {
        const auto durationText = columnText(fixedColumns.arrayAt(0));
        track.durationMs = parseClockDuration(durationText);
    }
    if (track.durationMs == 0) {
        track.durationMs = subtitleDurationMs;
    }
    if (track.durationMs == 0) {
        const auto durationValue = renderer.member("durationMs");
        if (durationValue.isInt()) {
            track.durationMs = durationValue.intValue();
        }
    }

    const auto thumbnail = renderer.member("thumbnail");
    auto thumbnails = thumbnail.member("thumbnails");
    if (!thumbnails.valid()) {
        const auto thumbnailRenderer = thumbnail.member("musicThumbnailRenderer");
        thumbnails = thumbnailRenderer.member("thumbnail").member("thumbnails");
    }
    if (thumbnails.isArray()) {
        const auto count = thumbnails.arraySize();
        if (count > 0) {
            const auto last = thumbnails.arrayAt(count - 1);
            track.thumbnailUrl = last.member("url").stringValue();
        }
    }

    return true;
}

bool parsePlaylistRenderer(
    const JsonValue& object,
    const JsonValue& twoRow,
    const JsonValue& responsive,
    RemotePlaylist& playlist
) {
    (void)object;
    if (twoRow.valid()) {
        playlist.title = textFromRuns(twoRow.member("title"));
        const auto navigation = twoRow.member("navigationEndpoint");
        const auto browse = navigation.member("browseEndpoint");
        playlist.id = browse.member("browseId").stringValue();
        if (playlist.id.rfind("VL", 0) == 0) {
            playlist.id.erase(0, 2);
        }
        playlist.description = textFromRuns(twoRow.member("subtitle"));
    } else if (responsive.valid()) {
        std::string artist;
        std::string album;
        int64_t ignoredDurationMs = 0;
        playlist.title = parseArtistAndAlbum(responsive, artist, album, ignoredDurationMs);
        playlist.description = artist;
        playlist.id = findStringValue(responsive, "browseId", 0);
        if (playlist.id.rfind("VL", 0) == 0) {
            playlist.id.erase(0, 2);
        }
        const auto subtitle = columnText(responsive.member("flexColumns").arrayAt(1));
        if (!subtitle.empty()) {
            playlist.description = subtitle;
        }
    }
    return !playlist.id.empty() && !playlist.title.empty();
}

bool parseWatchTrackRenderer(const JsonValue& renderer, RemoteTrack& track) {
    if (!renderer.isObject() || renderer.member("unplayableText").valid()) {
        return false;
    }
    track.id = renderer.member("videoId").stringValue();
    if (track.id.empty()) {
        return false;
    }
    track.title = textFromRuns(renderer.member("title"));
    if (track.title.empty()) {
        return false;
    }

    auto byline = renderer.member("longBylineText");
    if (!byline.valid()) {
        byline = renderer.member("shortBylineText");
    }
    std::vector<std::string> runs;
    collectRunTexts(byline.member("runs"), runs);
    auto parts = parseSubtitleParts(runs);
    track.artist = std::move(parts.artist);
    track.album = std::move(parts.album);

    const auto lengthText = renderer.member("lengthText");
    track.durationMs = parseClockDuration(textFromRuns(lengthText));
    if (track.durationMs == 0) {
        track.durationMs = parts.durationMs;
    }

    const auto thumbnail = renderer.member("thumbnail");
    auto thumbnails = thumbnail.member("thumbnails");
    if (!thumbnails.valid()) {
        const auto thumbnailRenderer = thumbnail.member("musicThumbnailRenderer");
        thumbnails = thumbnailRenderer.member("thumbnail").member("thumbnails");
    }
    if (thumbnails.isArray() && thumbnails.arraySize() > 0) {
        const auto url = thumbnails.arrayAt(thumbnails.arraySize() - 1).member("url").stringValue();
        track.thumbnailUrl = url;
    }
    return true;
}

void collectWatchTracks(
    const JsonValue& value,
    std::vector<RemoteTrack>& output,
    std::set<std::string>& seen,
    int limit,
    int depth
) {
    if (!value.valid() || depth > kMaxJsonDepth || static_cast<int>(output.size()) >= limit) {
        return;
    }
    if (value.isObject()) {
        const auto wrapper = value.member("playlistPanelVideoWrapperRenderer");
        if (wrapper.isObject()) {
            collectWatchTracks(wrapper.member("primaryRenderer"), output, seen, limit, depth + 1);
            return;
        }
        const auto renderer = value.member("playlistPanelVideoRenderer");
        if (renderer.valid()) {
            RemoteTrack track;
            if (parseWatchTrackRenderer(renderer, track) && seen.insert(track.id).second) {
                output.push_back(std::move(track));
            }
            return;
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            collectWatchTracks(child, output, seen, limit, depth + 1);
        }
        return;
    }
    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            collectWatchTracks(value.arrayAt(index), output, seen, limit, depth + 1);
        }
    }
}

std::string findLyricsBrowseId(const JsonValue& root) {
    const auto tabs = root.member("contents")
                          .member("singleColumnMusicWatchNextResultsRenderer")
                          .member("tabbedRenderer")
                          .member("watchNextTabbedResultsRenderer")
                          .member("tabs");
    if (!tabs.isArray()) {
        return {};
    }
    for (size_t index = 0; index < tabs.arraySize(); ++index) {
        const auto tab = tabs.arrayAt(index).member("tabRenderer");
        if (!tab.isObject() || tab.member("unselectable").valid()) {
            continue;
        }
        const auto browse = tab.member("endpoint").member("browseEndpoint");
        if (!browse.isObject()) {
            continue;
        }
        const auto config = browse.member("browseEndpointContextSupportedConfigs")
                                .member("browseEndpointContextMusicConfig");
        if (config.member("pageType").stringValue() != "MUSIC_PAGE_TYPE_TRACK_LYRICS") {
            continue;
        }
        const auto id = browse.member("browseId").stringValue();
        if (!id.empty()) {
            return id;
        }
    }
    return {};
}

std::string findLyricsDescription(const JsonValue& value, int depth) {
    if (!value.valid() || depth > kMaxJsonDepth) {
        return {};
    }
    if (value.isObject()) {
        const auto shelf = value.member("musicDescriptionShelfRenderer");
        if (shelf.isObject()) {
            const auto description = shelf.member("description");
            if (description.isObject()) {
                const auto simple = description.member("simpleText").stringValue();
                if (!simple.empty()) {
                    return simple;
                }
                const auto runs = description.member("runs");
                if (runs.isArray()) {
                    std::string text;
                    for (size_t index = 0; index < runs.arraySize(); ++index) {
                        text += runs.arrayAt(index).member("text").stringValue();
                    }
                    if (!text.empty()) {
                        return text;
                    }
                }
            }
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            const auto found = findLyricsDescription(child, depth + 1);
            if (!found.empty()) {
                return found;
            }
        }
        return {};
    }
    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            const auto found = findLyricsDescription(value.arrayAt(index), depth + 1);
            if (!found.empty()) {
                return found;
            }
        }
    }
    return {};
}

void collectTracks(
    const JsonValue& value,
    std::vector<RemoteTrack>& output,
    std::set<std::string>& seen,
    int limit,
    int depth
) {
    if (!value.valid() || depth > kMaxJsonDepth || static_cast<int>(output.size()) >= limit) {
        return;
    }

    if (value.isObject()) {
        const auto renderer = value.member("musicResponsiveListItemRenderer");
        if (renderer.valid()) {
            RemoteTrack track;
            if (parseTrackRenderer(renderer, track) && seen.insert(track.id).second) {
                output.push_back(std::move(track));
                if (static_cast<int>(output.size()) >= limit) {
                    return;
                }
            }
            return;
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            collectTracks(child, output, seen, limit, depth + 1);
        }
        return;
    }

    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            collectTracks(value.arrayAt(index), output, seen, limit, depth + 1);
        }
    }
}

void collectPlaylists(
    const JsonValue& value,
    std::vector<RemotePlaylist>& output,
    std::set<std::string>& seen,
    int limit,
    int depth
) {
    if (!value.valid() || depth > kMaxJsonDepth || static_cast<int>(output.size()) >= limit) {
        return;
    }

    if (value.isObject()) {
        const auto twoRow = value.member("musicTwoRowItemRenderer");
        const auto responsive = value.member("musicResponsiveListItemRenderer");
        if (twoRow.valid() || responsive.valid()) {
            RemotePlaylist playlist;
            if (parsePlaylistRenderer(value, twoRow, responsive, playlist) &&
                seen.insert(playlist.id).second) {
                output.push_back(std::move(playlist));
                if (static_cast<int>(output.size()) >= limit) {
                    return;
                }
            }
            if (responsive.valid() && !twoRow.valid()) {
                return;
            }
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            collectPlaylists(child, output, seen, limit, depth + 1);
        }
        return;
    }

    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            collectPlaylists(value.arrayAt(index), output, seen, limit, depth + 1);
        }
    }
}

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool fillRandomBytes(std::span<uint8_t> output) {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    static constexpr unsigned char kPersonalization[] = "mote";
    const bool seeded = mbedtls_ctr_drbg_seed(
                            &drbg,
                            mbedtls_entropy_func,
                            &entropy,
                            kPersonalization,
                            sizeof(kPersonalization) - 1
                        ) == 0;
    const bool generated =
        seeded && mbedtls_ctr_drbg_random(&drbg, output.data(), output.size()) == 0;
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return generated;
}

int64_t parseInt64Member(const JsonValue& object, std::string_view key) {
    const auto value = object.member(key);
    if (!value.valid()) {
        return 0;
    }
    if (value.isInt()) {
        const auto number = value.intValue();
        return number > 0 ? number : 0;
    }
    if (value.isString()) {
        const auto text = value.stringValue();
        if (text.empty()) {
            return 0;
        }
        const auto parsed = std::strtoll(text.c_str(), nullptr, 10);
        return parsed > 0 ? parsed : 0;
    }
    return 0;
}

}

Outcome<std::vector<RemoteTrack>>
parseSearchTracksResponse(const HttpResponse& response, int limit) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    std::vector<RemoteTrack> tracks;
    std::set<std::string> seen;
    collectTracks(docResult->root(), tracks, seen, limit, 0);
    return tracks;
}

Outcome<RemotePage> parseTracksPage(const HttpResponse& response, int limit) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemotePage page;
    std::set<std::string> seen;
    collectTracks(root, page.tracks, seen, limit, 0);
    page.continuation = findStringValue(root, "continuation", 0);
    return page;
}

Outcome<RemotePlaylistPage> parsePlaylistsResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemotePlaylistPage page;
    std::set<std::string> seen;
    collectPlaylists(root, page.playlists, seen, 100, 0);
    page.continuation = findStringValue(root, "continuation", 0);
    return page;
}

Outcome<RemoteWatchPlaylist> parseWatchPlaylistResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemoteWatchPlaylist playlist;
    std::set<std::string> seen;
    collectWatchTracks(root, playlist.tracks, seen, 50, 0);
    playlist.lyricsBrowseId = findLyricsBrowseId(root);
    if (playlist.tracks.empty()) {
        return failure("watch playlist returned no tracks");
    }
    return playlist;
}

Outcome<std::string> parseLyricsResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    auto lyrics = findLyricsDescription(docResult->root(), 0);
    if (lyrics.empty()) {
        return failure("lyrics unavailable for this track");
    }
    if (lyrics.size() > 256 * 1024) {
        return failure("lyrics response is too large");
    }
    return lyrics;
}

Outcome<RemoteAccount> parseAccountResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemoteAccount account;
    account.name = findTextValue(root, "accountName", 0);
    if (account.name.empty()) {
        account.name = findTextValue(root, "displayName", 0);
    }
    account.id = findTextValue(root, "accountId", 0);
    if (account.id.empty()) {
        account.id = findTextValue(root, "channelId", 0);
    }
    if (account.id.empty()) {
        account.id = findTextValue(root, "channelHandle", 0);
    }
    if (account.id.empty() || account.name.empty()) {
        return failure("account response missing identity");
    }
    return account;
}

Outcome<std::string> parseVisitorDataResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    const auto context = root.member("responseContext");
    const auto visitorData = context.member("visitorData").stringValue();
    if (visitorData.empty()) {
        return failure("service response missing visitor data");
    }
    if (visitorData.size() > 4096) {
        return failure("service returned invalid visitor data");
    }
    for (const auto raw : visitorData) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return failure("service returned invalid visitor data");
        }
    }
    return visitorData;
}

Outcome<RemoteAudioStream>
parsePlayerAudioResponse(const HttpResponse& response, int64_t fallbackDurationMs) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    const auto playability = root.member("playabilityStatus");
    if (playability.isObject()) {
        const auto status = playability.member("status").stringValue();
        if (!status.empty() && status != "OK") {
            const auto reasonValue = playability.member("reason");
            auto reason = reasonValue.stringValue();
            if (reason.empty()) {
                reason = textFromRuns(reasonValue);
            }
            std::string message = "playback unavailable (" + status + ")";
            if (!reason.empty()) {
                message += ": " + reason;
            }
            return failure(message);
        }
    }

    const auto streaming = root.member("streamingData");
    const auto formats = streaming.member("adaptiveFormats");
    if (!formats.isArray()) {
        return failure("playback response has no audio formats");
    }
    JsonValue chosen;
    int64_t chosenBitrate = -1;
    for (size_t index = 0; index < formats.arraySize(); ++index) {
        const auto format = formats.arrayAt(index);
        if (!format.isObject()) {
            continue;
        }
        const auto mime = format.member("mimeType").stringValue();
        const auto url = format.member("url").stringValue();
        if (mime.rfind("audio/webm", 0) != 0 || mime.find("opus") == std::string::npos ||
            url.empty() || url.size() > 8192) {
            continue;
        }
        bool validUrl = true;
        for (const auto raw : url) {
            const auto character = static_cast<unsigned char>(raw);
            if (character < 0x20 || character == 0x7F || character == ' ') {
                validUrl = false;
                break;
            }
        }
        if (!validUrl) {
            continue;
        }
        const auto average = parseInt64Member(format, "averageBitrate");
        const auto bitrate = average > 0 ? average : parseInt64Member(format, "bitrate");
        const bool newUnderCap = bitrate > 0 && bitrate <= 160000;
        const bool currentUnderCap = chosenBitrate > 0 && chosenBitrate <= 160000;
        bool better = !chosen.valid();
        if (!better && newUnderCap != currentUnderCap) {
            better = newUnderCap;
        } else if (!better && newUnderCap) {
            better = bitrate > chosenBitrate;
        } else if (!better) {
            better = bitrate > 0 && (chosenBitrate <= 0 || bitrate < chosenBitrate);
        }
        if (better) {
            chosen = format;
            chosenBitrate = bitrate;
        }
    }
    if (!chosen.valid()) {
        return failure("playback response has no playable audio stream");
    }

    RemoteAudioStream stream;
    stream.url = chosen.member("url").stringValue();
    stream.mimeType = chosen.member("mimeType").stringValue();
    stream.itag = static_cast<int>(parseInt64Member(chosen, "itag"));
    stream.contentLength = parseInt64Member(chosen, "contentLength");
    if (stream.contentLength <= 0 || stream.contentLength > 64LL * 1024 * 1024) {
        return failure("playback stream has invalid length");
    }
    stream.durationMs = parseInt64Member(chosen, "approxDurationMs");
    if (stream.durationMs <= 0) {
        const auto details = root.member("videoDetails");
        const auto seconds = parseInt64Member(details, "lengthSeconds");
        stream.durationMs = seconds > 0 ? seconds * 1000 : fallbackDurationMs;
    }
    return stream;
}

Outcome<std::string> parseCreatedPlaylistId(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto id = findStringValue(docResult->root(), "playlistId", 0);
    if (id.empty()) {
        return failure("playlist response missing id");
    }
    return id;
}

Outcome<std::string> parsePlaybackTrackingUrl(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto tracking = docResult->root().member("playbackTracking");
    const auto playback = tracking.member("videostatsPlaybackUrl");
    const auto trackingUrl = playback.member("baseUrl").stringValue();
    if (trackingUrl.empty()) {
        return failure("player response missing playback tracking url");
    }
    return trackingUrl;
}

Outcome<std::string> generateClientPlaybackNonce() {
    static constexpr std::string_view kCpnAlphabet =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    std::array<uint8_t, 16> randomBytes{};
    if (!fillRandomBytes(randomBytes)) {
        return failure("random source initialization failed");
    }
    std::string nonce;
    nonce.reserve(16);
    for (const auto byte : randomBytes) {
        nonce.push_back(kCpnAlphabet[byte & 63]);
    }
    return nonce;
}

}
