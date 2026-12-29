#include "remote/ytmusic_response.hpp"

#include "remote/ytmusic_response_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace mote {

using namespace ytmusic_response_detail;

namespace {

std::string largestThumbnailUrl(const JsonValue& thumbnails) {
    if (!thumbnails.isArray() || thumbnails.arraySize() == 0) {
        return {};
    }
    return thumbnails.arrayAt(thumbnails.arraySize() - 1).member("url").stringValue();
}

std::string rendererThumbnailUrl(const JsonValue& renderer) {
    auto thumbnails = renderer.member("thumbnail").member("thumbnails");
    if (!thumbnails.isArray()) {
        thumbnails = renderer.member("thumbnail")
                         .member("musicThumbnailRenderer")
                         .member("thumbnail")
                         .member("thumbnails");
    }
    if (!thumbnails.isArray()) {
        thumbnails = renderer.member("thumbnailRenderer")
                         .member("musicThumbnailRenderer")
                         .member("thumbnail")
                         .member("thumbnails");
    }
    return largestThumbnailUrl(thumbnails);
}

std::string findStringStartingWith(
    const JsonValue& value,
    std::string_view key,
    std::string_view prefix,
    int depth
) {
    if (!value.valid() || depth > kMaxJsonDepth) {
        return {};
    }
    if (value.isObject()) {
        const auto found = value.member(key);
        if (found.isString()) {
            const auto text = found.stringValue();
            if (text.rfind(prefix, 0) == 0) {
                return text;
            }
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            const auto result = findStringStartingWith(child, key, prefix, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
        return {};
    }
    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            const auto result =
                findStringStartingWith(value.arrayAt(index), key, prefix, depth + 1);
            if (!result.empty()) {
                return result;
            }
        }
    }
    return {};
}

bool looksLikeYear(const std::string& text) {
    if (text.size() != 4) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char character) {
        return character >= '0' && character <= '9';
    });
}

std::vector<std::string> splitSubtitleGroups(const std::vector<std::string>& runs) {
    std::vector<std::string> groups;
    std::string current;
    for (const auto& part : runs) {
        if (parseClockDuration(part) > 0) {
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
    return groups;
}

void stripLeadingTypeRun(const JsonValue& rawRuns, std::vector<std::string>& runs) {
    if (!rawRuns.isArray() || rawRuns.arraySize() < 3 || runs.size() < 2) {
        return;
    }
    if (rawRuns.arrayAt(0).member("navigationEndpoint").valid()) {
        return;
    }
    if (!isSubtitleSeparator(runs[1])) {
        return;
    }
    std::vector<std::string> trimmed;
    trimmed.reserve(runs.size() - 2);
    for (size_t index = 2; index < runs.size(); ++index) {
        trimmed.push_back(std::move(runs[index]));
    }
    runs = std::move(trimmed);
}

bool parseAlbumEntry(const JsonValue& renderer, RemoteAlbum& album) {
    if (!renderer.isObject() || renderer.member("playlistItemData").member("videoId").valid()) {
        return false;
    }
    album.browseId = findStringStartingWith(renderer, "browseId", "MPRE", 0);
    if (album.browseId.empty()) {
        album.browseId = findStringStartingWith(renderer, "browseId", "MPLA", 0);
    }
    if (album.browseId.empty()) {
        return false;
    }

    std::string title;
    std::vector<std::string> runs;
    const auto columns = renderer.member("flexColumns");
    if (columns.isArray()) {
        title = columnText(columns.arrayAt(0));
        if (columns.arraySize() > 1) {
            const auto subtitleColumn = columns.arrayAt(1);
            collectColumnRuns(subtitleColumn, runs);
            const auto text =
                subtitleColumn.member("musicResponsiveListItemFlexColumnRenderer").member("text");
            stripLeadingTypeRun(text.member("runs"), runs);
        }
    } else {
        title = textFromRuns(renderer.member("title"));
        const auto subtitle = renderer.member("subtitle");
        collectRunTexts(subtitle.member("runs"), runs);
        stripLeadingTypeRun(subtitle.member("runs"), runs);
    }
    if (title.empty()) {
        return false;
    }
    album.title = std::move(title);

    for (const auto& group : splitSubtitleGroups(runs)) {
        if (looksLikeYear(group) && album.year.empty()) {
            album.year = group;
        } else if (album.artist.empty()) {
            album.artist = group;
        }
    }
    if (album.year.empty() && columns.isArray() && columns.arraySize() > 2) {
        const auto extra = columnText(columns.arrayAt(2));
        if (looksLikeYear(extra)) {
            album.year = extra;
        }
    }
    album.playlistId = findStringStartingWith(renderer, "playlistId", "OLAK", 0);
    album.thumbnailUrl = rendererThumbnailUrl(renderer);
    return true;
}

bool parseArtistEntry(const JsonValue& renderer, RemoteArtist& artist) {
    if (!renderer.isObject() || renderer.member("playlistItemData").member("videoId").valid()) {
        return false;
    }
    artist.browseId = findStringStartingWith(renderer, "browseId", "UC", 0);
    if (artist.browseId.empty()) {
        artist.browseId = findStringStartingWith(renderer, "browseId", "MPLA", 0);
    }
    if (artist.browseId.empty()) {
        return false;
    }

    const auto columns = renderer.member("flexColumns");
    if (columns.isArray()) {
        artist.name = columnText(columns.arrayAt(0));
        if (columns.arraySize() > 1) {
            artist.subtitle = columnText(columns.arrayAt(1));
        }
    } else {
        artist.name = textFromRuns(renderer.member("title"));
        artist.subtitle = textFromRuns(renderer.member("subtitle"));
    }
    if (artist.name.empty()) {
        return false;
    }
    artist.thumbnailUrl = rendererThumbnailUrl(renderer);
    return true;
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

    if (track.album.empty()) {
        const auto columns = renderer.member("flexColumns");
        if (columns.isArray()) {
            for (size_t index = 2; index < columns.arraySize(); ++index) {
                const auto column = columns.arrayAt(index);
                const auto rendererObject =
                    column.member("musicResponsiveListItemFlexColumnRenderer");
                const auto runs = rendererObject.member("text").member("runs");
                bool albumLink = false;
                if (runs.isArray()) {
                    for (size_t runIndex = 0; runIndex < runs.arraySize(); ++runIndex) {
                        const auto browseId = runs.arrayAt(runIndex)
                                                  .member("navigationEndpoint")
                                                  .member("browseEndpoint")
                                                  .member("browseId")
                                                  .stringValue();
                        if (browseId.rfind("MPRE", 0) == 0) {
                            albumLink = true;
                            break;
                        }
                    }
                }
                if (albumLink) {
                    track.album = columnText(column);
                    break;
                }
            }
        }
    }
    track.thumbnailUrl = rendererThumbnailUrl(renderer);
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
    playlist.thumbnailUrl = rendererThumbnailUrl(twoRow.valid() ? twoRow : responsive);
    return !playlist.id.empty() && !playlist.title.empty();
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

void collectAlbums(
    const JsonValue& value,
    std::vector<RemoteAlbum>& output,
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
        if (twoRow.isObject() || responsive.isObject()) {
            RemoteAlbum album;
            if (parseAlbumEntry(twoRow.isObject() ? twoRow : responsive, album) &&
                seen.insert(album.browseId).second) {
                output.push_back(std::move(album));
            }
            return;
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            collectAlbums(child, output, seen, limit, depth + 1);
        }
        return;
    }

    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            collectAlbums(value.arrayAt(index), output, seen, limit, depth + 1);
        }
    }
}

void collectArtists(
    const JsonValue& value,
    std::vector<RemoteArtist>& output,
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
        if (twoRow.isObject() || responsive.isObject()) {
            RemoteArtist artist;
            if (parseArtistEntry(twoRow.isObject() ? twoRow : responsive, artist) &&
                seen.insert(artist.browseId).second) {
                output.push_back(std::move(artist));
            }
            return;
        }
        JsonMembers members = value.members();
        JsonValue child;
        while (members.next(child)) {
            collectArtists(child, output, seen, limit, depth + 1);
        }
        return;
    }

    if (value.isArray()) {
        for (size_t index = 0; index < value.arraySize(); ++index) {
            collectArtists(value.arrayAt(index), output, seen, limit, depth + 1);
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
}

Outcome<RemoteSearchPage>
parseSearchResponse(const HttpResponse& response, RemoteSearchFilter filter) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemoteSearchPage page;
    std::set<std::string> seen;
    switch (filter) {
    case RemoteSearchFilter::Songs:
        collectTracks(root, page.tracks, seen, 100, 0);
        break;
    case RemoteSearchFilter::Albums:
        collectAlbums(root, page.albums, seen, 100, 0);
        break;
    case RemoteSearchFilter::Artists:
        collectArtists(root, page.artists, seen, 100, 0);
        break;
    case RemoteSearchFilter::Playlists:
        collectPlaylists(root, page.playlists, seen, 100, 0);
        break;
    }
    page.continuation = findStringValue(root, "continuation", 0);
    return page;
}

Outcome<RemoteAlbumList> parseAlbumListResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemoteAlbumList page;
    std::set<std::string> seen;
    collectAlbums(root, page.albums, seen, 100, 0);
    page.continuation = findStringValue(root, "continuation", 0);
    return page;
}

Outcome<RemoteArtistList> parseArtistListResponse(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    RemoteArtistList page;
    std::set<std::string> seen;
    collectArtists(root, page.artists, seen, 100, 0);
    page.continuation = findStringValue(root, "continuation", 0);
    return page;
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
}
