#pragma once

#include "core/outcome.hpp"
#include "remote/http_client.hpp"
#include "remote/json.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

struct RemoteTrack {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    std::string thumbnailUrl;
};

struct RemotePlaylist {
    std::string id;
    std::string title;
    std::string description;
    std::string thumbnailUrl;
    int trackCount = 0;
};

struct RemoteAlbum {
    std::string browseId;
    std::string playlistId;
    std::string title;
    std::string artist;
    std::string year;
    std::string thumbnailUrl;
};

struct RemoteArtist {
    std::string browseId;
    std::string name;
    std::string subtitle;
    std::string thumbnailUrl;
};

enum class RemoteSearchFilter {
    Songs,
    Albums,
    Artists,
    Playlists,
};

struct RemotePage {
    std::vector<RemoteTrack> tracks;
    std::string continuation;
};

struct RemotePlaylistPage {
    std::vector<RemotePlaylist> playlists;
    std::string continuation;
};

struct RemoteAlbumList {
    std::vector<RemoteAlbum> albums;
    std::string continuation;
};

struct RemoteArtistList {
    std::vector<RemoteArtist> artists;
    std::string continuation;
};

struct RemoteSearchPage {
    std::vector<RemoteTrack> tracks;
    std::vector<RemoteAlbum> albums;
    std::vector<RemoteArtist> artists;
    std::vector<RemotePlaylist> playlists;
    std::string continuation;
};

struct RemoteAccount {
    std::string id;
    std::string name;
};

struct RemoteAudioStream {
    std::string url;
    std::string userAgent;
    std::string mimeType;
    int64_t durationMs = 0;
    int64_t contentLength = 0;
    int itag = 0;
};

struct RemoteWatchPlaylist {
    std::vector<RemoteTrack> tracks;
    std::string lyricsBrowseId;
};

struct YouTubeMusicCapabilities {
    bool search = true;
    bool browse = true;
    bool likes = true;
    bool playlists = true;
    bool library = true;
    bool subscriptions = true;
    bool historyReporting = false;
};

struct YouTubeMusicAuth {
    std::string bearerToken;
    std::string cookieHeader;
};

struct YouTubeMusicConfig {
    std::string baseUrl = "https://music.youtube.com";
    std::string apiKey = "AIzaSyC9XL3ZjWddXya6X74dJoCTL-WEYFDNX30";
    std::string clientVersion;
    std::string streamBaseUrl;
    std::string language = "en";
    std::string country = "US";
    bool allowHistoryReporting = false;
};

class YouTubeMusicClient {
  public:
    YouTubeMusicClient(
        HttpClient& http,
        YouTubeMusicConfig config,
        YouTubeMusicAuth auth = YouTubeMusicAuth{}
    );
    YouTubeMusicClient(HttpClient& http, YouTubeMusicConfig config, std::string bearerToken);

    const YouTubeMusicCapabilities& capabilities() const;

    Outcome<RemoteSearchPage>
    search(const std::string& query, RemoteSearchFilter filter, std::string_view continuation = {});
    Outcome<RemoteAlbumList> libraryAlbums(std::string_view continuation = {});
    Outcome<RemoteArtistList> libraryArtists(std::string_view continuation = {});
    Outcome<RemotePage> likedTracks(int limit = 100);
    Outcome<RemotePlaylistPage> playlists();
    Outcome<RemotePage>
    playlistTracks(const std::string& playlistId, std::string_view continuation = {});
    Outcome<RemotePage> albumTracks(const std::string& browseId);
    Outcome<RemotePage> artistTracks(const std::string& channelId);
    Outcome<RemoteWatchPlaylist> watchPlaylist(const std::string& videoId, bool radio = false);
    Outcome<std::string> lyrics(const std::string& browseId);
    Outcome<std::string> lyricsForVideo(const std::string& videoId);
    Outcome<RemoteAccount> account();
    Outcome<std::string> visitorId();
    Outcome<RemoteAudioStream>
    resolveAudioStream(const std::string& videoId, const std::string& visitorData);

    Outcome<void> setLiked(const std::string& videoId, bool liked);
    Outcome<void> setPlaylistSaved(const std::string& playlistId, bool saved);
    Outcome<void> setArtistSubscribed(const std::string& channelId, bool subscribed);
    Outcome<std::string> createPlaylist(const std::string& title);
    Outcome<void> deletePlaylist(const std::string& playlistId);
    Outcome<void> addTrackToPlaylist(const std::string& playlistId, const std::string& videoId);
    Outcome<void>
    removeTrackFromPlaylist(const std::string& playlistId, const std::string& videoId);
    Outcome<void> reportListening(const std::string& remoteId, int64_t listenedMs);

  private:
    using BodyBuilder = std::function<void(JsonWriter& writer, JsonNode root)>;

    Outcome<HttpResponse> post(
        const std::string& endpoint,
        const BodyBuilder& builder,
        std::string_view continuation = {}
    ) const;
    Outcome<HttpResponse> postVisionos(
        const std::string& endpoint,
        const std::string& visitorData,
        const BodyBuilder& builder
    ) const;
    Outcome<std::string> serializeBody(const BodyBuilder& builder) const;
    Outcome<std::string>
    serializeVisionosBody(const BodyBuilder& builder, const std::string& visitorData) const;
    std::string visionosBaseUrl() const;
    void applyAuthHeaders(HttpRequest& request) const;

    HttpClient http;
    YouTubeMusicConfig config;
    YouTubeMusicAuth auth;
    YouTubeMusicCapabilities capabilityFlags;
};

}
