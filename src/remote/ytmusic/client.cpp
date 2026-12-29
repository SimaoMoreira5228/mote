#include "remote/ytmusic/mod.hpp"

#include "core/clock.hpp"
#include "remote/ytmusic/response.hpp"

#include <mbedtls/sha1.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

namespace mote {

namespace {

constexpr std::string_view kVisionosUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) "
    "Version/26.0 Safari/605.1.15";

std::string urlEncode(std::string_view value) {
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string output;
    output.reserve(value.size());
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (std::isalnum(character) || character == '-' || character == '_' || character == '.' ||
            character == '~') {
            output.push_back(raw);
        } else {
            output.push_back('%');
            output.push_back(kHex[character >> 4]);
            output.push_back(kHex[character & 0x0F]);
        }
    }
    return output;
}

bool validContinuationToken(std::string_view token) {
    if (token.empty() || token.size() > 4096) {
        return false;
    }
    for (const auto raw : token) {
        const auto character = static_cast<unsigned char>(raw);
        if (std::isalnum(character) || character == '-' || character == '_' || character == '.' ||
            character == '%' || character == '=' || character == '+' || character == '/') {
            continue;
        }
        return false;
    }
    return true;
}

std::string searchFilterParams(RemoteSearchFilter filter) {
    switch (filter) {
    case RemoteSearchFilter::Songs:
        return "EgWKAQIIAWoMEA4QChADEAQQCRAF";
    case RemoteSearchFilter::Albums:
        return "EgWKAQIYAWoMEA4QChADEAQQCRAF";
    case RemoteSearchFilter::Artists:
        return "EgWKAQIgAWoMEA4QChADEAQQCRAF";
    case RemoteSearchFilter::Playlists:
        return "EgWKAQIoAWoMEA4QChADEAQQCRAF";
    }
    return "EgWKAQIIAWoMEA4QChADEAQQCRAF";
}

std::string trimTrailingSlash(std::string value) {
    while (!value.empty() && value.back() == '/') {
        value.pop_back();
    }
    return value;
}

std::string zeroPadded(unsigned value, size_t width) {
    std::string text = std::to_string(value);
    while (text.size() < width) {
        text.insert(0, 1, '0');
    }
    return text;
}

std::string defaultClientVersion() {
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    const std::chrono::year_month_day date{today};
    return "1." + zeroPadded(static_cast<unsigned>(static_cast<int>(date.year())), 4) +
        zeroPadded(static_cast<unsigned>(date.month()), 2) +
        zeroPadded(static_cast<unsigned>(date.day()), 2) + ".01.00";
}

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool sha1Digest(std::string_view input, std::array<unsigned char, 20>& digest) {
    return mbedtls_sha1(
               reinterpret_cast<const unsigned char*>(input.data()),
               input.size(),
               digest.data()
           ) == 0;
}

std::string cookieValue(std::string_view header, std::string_view name) {
    size_t offset = 0;
    while (offset < header.size()) {
        const auto end = header.find(';', offset);
        const auto entry =
            header.substr(offset, end == std::string_view::npos ? end : end - offset);
        const auto equal = entry.find('=');
        if (equal != std::string_view::npos) {
            auto key = entry.substr(0, equal);
            while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) {
                key.remove_prefix(1);
            }
            if (key == name) {
                auto value = entry.substr(equal + 1);
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
                    value.remove_prefix(1);
                }
                return std::string(value);
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        offset = end + 1;
    }
    return {};
}

}

YouTubeMusicClient::YouTubeMusicClient(
    HttpClient& httpClient,
    YouTubeMusicConfig clientConfig,
    YouTubeMusicAuth clientAuth
) : http(httpClient), config(std::move(clientConfig)), auth(std::move(clientAuth)) {
    if (config.clientVersion.empty()) {
        config.clientVersion = defaultClientVersion();
    }
    capabilityFlags.search = true;
    capabilityFlags.browse = true;
    capabilityFlags.likes = true;
    capabilityFlags.playlists = true;
    capabilityFlags.historyReporting = config.allowHistoryReporting;
}

YouTubeMusicClient::YouTubeMusicClient(
    HttpClient& httpClient,
    YouTubeMusicConfig clientConfig,
    std::string bearerToken
) :
    YouTubeMusicClient(
        httpClient,
        std::move(clientConfig),
        YouTubeMusicAuth{std::move(bearerToken), {}}
    ) {
}

const YouTubeMusicCapabilities& YouTubeMusicClient::capabilities() const {
    return capabilityFlags;
}

std::string YouTubeMusicClient::visionosBaseUrl() const {
    if (!config.streamBaseUrl.empty()) {
        return trimTrailingSlash(config.streamBaseUrl);
    }
    if (config.baseUrl == "https://music.youtube.com" ||
        config.baseUrl == "https://music.youtube.com/") {
        return "https://www.youtube.com";
    }
    return trimTrailingSlash(config.baseUrl);
}

Outcome<std::string> YouTubeMusicClient::serializeVisionosBody(
    const BodyBuilder& builder,
    const std::string& visitorData
) const {
    JsonWriter writer;
    const auto root = writer.newObject();
    const auto context = writer.newObject();
    const auto client = writer.newObject();
    (void)writer.addString(client, "clientName", "VISIONOS");
    (void)writer.addString(client, "clientVersion", "1.02");
    (void)writer.addString(client, "hl", config.language);
    (void)writer.addString(client, "gl", config.country);
    (void)writer.addString(client, "osName", "visionOS");
    (void)writer.addString(client, "osVersion", "26.5.23O471");
    (void)writer.addString(client, "deviceMake", "Apple");
    (void)writer.addString(client, "deviceModel", "RealityDevice17,1");
    if (!visitorData.empty()) {
        (void)writer.addString(client, "visitorData", visitorData);
    }
    (void)writer.addNode(context, "client", client);
    (void)writer.addNode(root, "context", context);

    if (builder) {
        builder(writer, root);
    }
    writer.setRoot(root);
    return writer.finish();
}

Outcome<HttpResponse> YouTubeMusicClient::postVisionos(
    const std::string& endpoint,
    const std::string& visitorData,
    const BodyBuilder& builder
) const {
    auto bodyResult = serializeVisionosBody(builder, visitorData);
    if (!bodyResult.has_value()) {
        return std::unexpected(bodyResult.error());
    }

    HttpRequest request;
    request.method = "POST";
    request.url = visionosBaseUrl() + "/youtubei/v1/" + endpoint + "?prettyPrint=false";
    request.headers.push_back("Content-Type: application/json");
    request.headers.push_back("User-Agent: " + std::string(kVisionosUserAgent));
    request.headers.push_back("X-Goog-Api-Format-Version: 1");
    request.headers.push_back("X-YouTube-Client-Name: 101");
    request.headers.push_back("X-YouTube-Client-Version: 1.02");
    if (!visitorData.empty()) {
        request.headers.push_back("X-Goog-Visitor-Id: " + visitorData);
    }
    request.body = std::move(*bodyResult);
    request.maxResponseBytes = 4 * 1024 * 1024;

    auto response = http.send(request);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    if (response->status < 200 || response->status >= 300) {
        return failure("service returned HTTP " + std::to_string(response->status));
    }
    return response;
}

Outcome<std::string> YouTubeMusicClient::serializeBody(const BodyBuilder& builder) const {
    JsonWriter writer;
    const auto root = writer.newObject();
    const auto context = writer.newObject();
    const auto client = writer.newObject();
    (void)writer.addString(client, "clientName", "WEB_REMIX");
    (void)writer.addString(client, "clientVersion", config.clientVersion);
    (void)writer.addString(client, "hl", config.language);
    (void)writer.addString(client, "gl", config.country);
    (void)writer.addNode(context, "client", client);
    (void)writer.addNode(root, "context", context);

    if (builder) {
        builder(writer, root);
    }
    writer.setRoot(root);
    return writer.finish();
}

void YouTubeMusicClient::applyAuthHeaders(HttpRequest& request) const {
    if (!auth.cookieHeader.empty()) {
        request.headers.push_back("Cookie: SOCS=CAI; " + auth.cookieHeader);
        auto sapisid = cookieValue(auth.cookieHeader, "__Secure-3PAPISID");
        if (sapisid.empty()) {
            sapisid = cookieValue(auth.cookieHeader, "SAPISID");
        }
        if (!sapisid.empty()) {
            const auto timestamp = std::to_string(unixMsNow() / 1000);
            const std::string input = timestamp + " " + sapisid + " https://music.youtube.com";
            std::array<unsigned char, 20> digest{};
            if (sha1Digest(input, digest)) {
                static constexpr std::string_view kHex = "0123456789abcdef";
                std::string hash;
                hash.reserve(40);
                for (const auto byte : digest) {
                    hash.push_back(kHex[byte >> 4]);
                    hash.push_back(kHex[byte & 0x0F]);
                }
                request.headers.push_back("Authorization: SAPISIDHASH " + timestamp + "_" + hash);
            }
        }
        return;
    }
    if (!auth.bearerToken.empty()) {
        request.headers.push_back("Authorization: Bearer " + auth.bearerToken);
    }
}

Outcome<HttpResponse> YouTubeMusicClient::post(
    const std::string& endpoint,
    const BodyBuilder& builder,
    std::string_view continuation
) const {
    if (!continuation.empty() && !validContinuationToken(continuation)) {
        return failure("invalid continuation token");
    }
    auto bodyResult = serializeBody(builder);
    if (!bodyResult.has_value()) {
        return std::unexpected(bodyResult.error());
    }

    std::string url = trimTrailingSlash(config.baseUrl) + "/youtubei/v1/" + endpoint +
        "?alt=json&prettyPrint=false";
    if (!config.apiKey.empty()) {
        url += "&key=" + urlEncode(config.apiKey);
    }
    if (!continuation.empty()) {
        url += "&ctoken=";
        url.append(continuation);
        url += "&continuation=";
        url.append(continuation);
    }

    HttpRequest request;
    request.method = "POST";
    request.url = std::move(url);
    request.headers.push_back("Content-Type: application/json");
    request.headers.push_back("Origin: https://music.youtube.com");
    request.headers.push_back("X-Origin: https://music.youtube.com");
    request.headers.push_back("Referer: https://music.youtube.com/");
    if (!config.apiKey.empty()) {
        request.headers.push_back("X-Goog-Api-Key: " + config.apiKey);
    }
    if (auth.cookieHeader.empty()) {
        request.headers.push_back("Cookie: SOCS=CAI");
    }
    applyAuthHeaders(request);
    request.body = std::move(*bodyResult);
    request.maxResponseBytes = 4 * 1024 * 1024;

    auto response = http.send(request);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    if (response->status < 200 || response->status >= 300) {
        return failure("service returned HTTP " + std::to_string(response->status));
    }
    return response;
}

Outcome<RemoteSearchPage> YouTubeMusicClient::search(
    const std::string& query,
    RemoteSearchFilter filter,
    std::string_view continuation
) {
    if (!capabilityFlags.search || query.empty()) {
        return failure("invalid search request");
    }

    const auto params = searchFilterParams(filter);
    auto response = post(
        "search",
        [query, params](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "query", query);
            (void)writer.addString(root, "params", params);
        },
        continuation
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    return parseSearchResponse(*response, filter);
}

Outcome<RemoteAlbumList> YouTubeMusicClient::libraryAlbums(std::string_view continuation) {
    if (!capabilityFlags.browse) {
        return failure("browse capability unavailable");
    }
    auto response = post(
        "browse",
        [](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "browseId", "FEmusic_liked_albums");
        },
        continuation
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseAlbumListResponse(*response);
}

Outcome<RemoteArtistList> YouTubeMusicClient::libraryArtists(std::string_view continuation) {
    if (!capabilityFlags.browse) {
        return failure("browse capability unavailable");
    }
    auto response = post(
        "browse",
        [](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "browseId", "FEmusic_library_corpus_artists");
        },
        continuation
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseArtistListResponse(*response);
}

Outcome<RemotePage> YouTubeMusicClient::likedTracks(int limit) {
    if (!capabilityFlags.browse || limit <= 0) {
        return failure("invalid browse request");
    }

    auto response = post("browse", [](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "browseId", "FEmusic_liked_videos");
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    return parseTracksPage(*response, limit);
}

Outcome<RemotePlaylistPage> YouTubeMusicClient::playlists() {
    if (!capabilityFlags.browse) {
        return failure("browse capability unavailable");
    }

    auto response = post("browse", [](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "browseId", "FEmusic_liked_playlists");
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    return parsePlaylistsResponse(*response);
}

Outcome<RemotePage>
YouTubeMusicClient::playlistTracks(const std::string& playlistId, std::string_view continuation) {
    if (!capabilityFlags.browse || playlistId.empty()) {
        return failure("invalid playlist request");
    }
    const std::string browseId = playlistId.rfind("VL", 0) == 0 ? playlistId : "VL" + playlistId;
    auto response = post(
        "browse",
        [browseId](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "browseId", browseId);
        },
        continuation
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    return parseTracksPage(*response, 200);
}

Outcome<RemotePage> YouTubeMusicClient::albumTracks(const std::string& browseId) {
    if (!capabilityFlags.browse || browseId.empty()) {
        return failure("invalid album request");
    }
    auto response = post("browse", [browseId](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "browseId", browseId);
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseTracksPage(*response, 200);
}

Outcome<RemotePage> YouTubeMusicClient::artistTracks(const std::string& channelId) {
    if (!capabilityFlags.browse || channelId.empty()) {
        return failure("invalid artist request");
    }
    auto response = post("browse", [channelId](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "browseId", channelId);
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseTracksPage(*response, 100);
}

Outcome<RemoteWatchPlaylist>
YouTubeMusicClient::watchPlaylist(const std::string& videoId, bool radio) {
    if (!capabilityFlags.browse || videoId.empty()) {
        return failure("invalid watch playlist request");
    }
    const auto watchPlaylistId = "RDAMVM" + videoId;
    auto response =
        post("next", [videoId, watchPlaylistId, radio](JsonWriter& writer, JsonNode root) {
            (void)writer.addBool(root, "enablePersistentPlaylistPanel", true);
            (void)writer.addBool(root, "isAudioOnly", true);
            (void)writer.addString(root, "tunerSettingValue", "AUTOMIX_SETTING_NORMAL");
            (void)writer.addString(root, "videoId", videoId);
            (void)writer.addString(root, "playlistId", watchPlaylistId);
            if (radio) {
                (void)writer.addString(root, "params", "wAEB");
            } else {
                const auto supported = writer.newObject();
                const auto musicConfig = writer.newObject();
                (void)writer.addBool(musicConfig, "hasPersistentPlaylistPanel", true);
                (void)writer.addString(musicConfig, "musicVideoType", "MUSIC_VIDEO_TYPE_ATV");
                (void)writer.addNode(supported, "watchEndpointMusicConfig", musicConfig);
                (void)writer.addNode(root, "watchEndpointMusicSupportedConfigs", supported);
            }
        });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseWatchPlaylistResponse(*response);
}

Outcome<std::string> YouTubeMusicClient::lyrics(const std::string& browseId) {
    if (!capabilityFlags.browse || browseId.empty()) {
        return failure("invalid lyrics request");
    }
    auto response = post("browse", [browseId](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "browseId", browseId);
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseLyricsResponse(*response);
}

Outcome<std::string> YouTubeMusicClient::lyricsForVideo(const std::string& videoId) {
    auto watch = watchPlaylist(videoId, false);
    if (!watch.has_value()) {
        return std::unexpected(watch.error());
    }
    if (watch->lyricsBrowseId.empty()) {
        return failure("lyrics unavailable for this track");
    }
    return lyrics(watch->lyricsBrowseId);
}

Outcome<RemoteAccount> YouTubeMusicClient::account() {
    auto response = post("account/account_menu", {});
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    return parseAccountResponse(*response);
}

Outcome<std::string> YouTubeMusicClient::visitorId() {
    auto response = postVisionos("visitor_id", {}, {});
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseVisitorDataResponse(*response);
}

Outcome<RemoteAudioStream>
YouTubeMusicClient::resolveAudioStream(const std::string& videoId, const std::string& visitorData) {
    if (videoId.empty() || visitorData.empty()) {
        return failure("invalid stream request");
    }
    auto response =
        postVisionos("player", visitorData, [videoId](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "videoId", videoId);
            (void)writer.addBool(root, "contentCheckOk", true);
            (void)writer.addBool(root, "racyCheckOk", true);
        });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    auto stream = parsePlayerAudioResponse(*response, 0);
    if (!stream.has_value()) {
        return std::unexpected(stream.error());
    }
    stream->userAgent = std::string(kVisionosUserAgent);
    return stream;
}

Outcome<void> YouTubeMusicClient::setLiked(const std::string& videoId, bool liked) {
    if (!capabilityFlags.likes || videoId.empty()) {
        return failure("invalid like request");
    }
    auto response =
        post(liked ? "like/like" : "like/removelike", [videoId](JsonWriter& writer, JsonNode root) {
            const auto target = writer.newObject();
            (void)writer.addString(target, "videoId", videoId);
            (void)writer.addNode(root, "target", target);
        });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<void> YouTubeMusicClient::setPlaylistSaved(const std::string& playlistId, bool saved) {
    if (!capabilityFlags.library || playlistId.empty()) {
        return failure("invalid library request");
    }
    auto response = post(
        saved ? "like/like" : "like/removelike",
        [playlistId](JsonWriter& writer, JsonNode root) {
            const auto target = writer.newObject();
            (void)writer.addString(target, "playlistId", playlistId);
            (void)writer.addNode(root, "target", target);
        }
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<void>
YouTubeMusicClient::setArtistSubscribed(const std::string& channelId, bool subscribed) {
    if (!capabilityFlags.subscriptions || channelId.empty()) {
        return failure("invalid subscription request");
    }
    auto response = post(
        subscribed ? "subscription/subscribe" : "subscription/unsubscribe",
        [channelId](JsonWriter& writer, JsonNode root) {
            const auto channels = writer.newArray();
            (void)writer.addStringItem(channels, channelId);
            (void)writer.addNode(root, "channelIds", channels);
        }
    );
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<std::string> YouTubeMusicClient::createPlaylist(const std::string& title) {
    if (!capabilityFlags.playlists || title.empty()) {
        return failure("invalid playlist request");
    }
    auto response = post("playlist/create", [title](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "title", title);
        (void)writer.addString(root, "privacyStatus", "PRIVATE");
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return parseCreatedPlaylistId(*response);
}

Outcome<void> YouTubeMusicClient::deletePlaylist(const std::string& playlistId) {
    if (!capabilityFlags.playlists || playlistId.empty()) {
        return failure("invalid playlist request");
    }
    auto response = post("playlist/delete", [playlistId](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "playlistId", playlistId);
    });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<void>
YouTubeMusicClient::addTrackToPlaylist(const std::string& playlistId, const std::string& videoId) {
    if (!capabilityFlags.playlists || playlistId.empty() || videoId.empty()) {
        return failure("invalid playlist edit request");
    }
    auto response =
        post("browse/edit_playlist", [playlistId, videoId](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "playlistId", playlistId);
            const auto actions = writer.newArray();
            const auto action = writer.newObject();
            (void)writer.addString(action, "action", "ACTION_ADD_VIDEO");
            (void)writer.addString(action, "addedVideoId", videoId);
            (void)writer.addArrayItem(actions, action);
            (void)writer.addNode(root, "actions", actions);
        });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<void> YouTubeMusicClient::removeTrackFromPlaylist(
    const std::string& playlistId,
    const std::string& videoId
) {
    if (!capabilityFlags.playlists || playlistId.empty() || videoId.empty()) {
        return failure("invalid playlist edit request");
    }
    auto response =
        post("browse/edit_playlist", [playlistId, videoId](JsonWriter& writer, JsonNode root) {
            (void)writer.addString(root, "playlistId", playlistId);
            const auto actions = writer.newArray();
            const auto action = writer.newObject();
            (void)writer.addString(action, "action", "ACTION_REMOVE_VIDEO_BY_VIDEO_ID");
            (void)writer.addString(action, "removedVideoId", videoId);
            (void)writer.addArrayItem(actions, action);
            (void)writer.addNode(root, "actions", actions);
        });
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    return {};
}

Outcome<void> YouTubeMusicClient::reportListening(const std::string& remoteId, int64_t listenedMs) {
    if (!capabilityFlags.historyReporting) {
        return failure("history reporting is not enabled");
    }
    if (remoteId.empty() || listenedMs <= 0) {
        return failure("invalid listening report");
    }

    auto playerResponse = post("player", [remoteId](JsonWriter& writer, JsonNode root) {
        (void)writer.addString(root, "videoId", remoteId);
        const auto playbackContext = writer.newObject();
        const auto contentContext = writer.newObject();
        (void)writer.addInt(contentContext, "signatureTimestamp", 0);
        (void)writer.addNode(playbackContext, "contentPlaybackContext", contentContext);
        (void)writer.addNode(root, "playbackContext", playbackContext);
    });
    if (!playerResponse.has_value()) {
        return std::unexpected(playerResponse.error());
    }

    auto trackingUrl = parsePlaybackTrackingUrl(*playerResponse);
    if (!trackingUrl.has_value()) {
        return std::unexpected(trackingUrl.error());
    }
    auto nonce = generateClientPlaybackNonce();
    if (!nonce.has_value()) {
        return std::unexpected(nonce.error());
    }

    std::string url = *trackingUrl;
    url += url.find('?') == std::string::npos ? '?' : '&';
    url += "ver=2&c=WEB_REMIX&cpn=" + *nonce;

    HttpRequest request;
    request.method = "GET";
    request.url = std::move(url);
    request.maxResponseBytes = 64 * 1024;
    applyAuthHeaders(request);
    auto response = http.send(request);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    if (response->status < 200 || response->status >= 300) {
        return failure("service returned HTTP " + std::to_string(response->status));
    }
    return {};
}

}
