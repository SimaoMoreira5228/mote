#include "remote/ytmusic/response.hpp"

#include "remote/ytmusic/response_internal.hpp"

#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace mote {
namespace ytmusic_response_detail {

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
        output += runs.arrayAt(index).member("text").stringValue();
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
}

using namespace ytmusic_response_detail;

namespace {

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
}
