#pragma once

#include "core/outcome.hpp"
#include "library/library.hpp"
#include "remote/credentials.hpp"
#include "remote/http_client.hpp"
#include "remote/oauth.hpp"
#include "remote/ytmusic.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

struct RemoteSession {
    std::string accountId;
    std::string displayName;
};

struct RemoteOperationStatus {
    int64_t id = 0;
    std::string kind;
    std::string targetId;
    std::string payload;
    std::string state;
    int attempts = 0;
    int64_t createdAtMs = 0;
    std::string lastError;
};

struct RemoteHistoryReport {
    int64_t id = 0;
    std::string remoteId;
    int64_t startedAtMs = 0;
    int64_t listenedMs = 0;
    bool eligible = false;
    std::string state;
};

struct RemoteAccountDeps {
    Library& libraryRef;
    CredentialStore& credentialsRef;

    Library& library() {
        return libraryRef;
    }
    CredentialStore& credentials() {
        return credentialsRef;
    }
};

class RemoteAccountService {
  public:
    RemoteAccountService(
        Library& library,
        HttpClient& http,
        YouTubeMusicConfig config,
        CredentialStore& credentialStore,
        OAuthConfig oauthConfig = OAuthConfig{}
    );
    ~RemoteAccountService();

    RemoteAccountService(const RemoteAccountService&) = delete;
    RemoteAccountService& operator=(const RemoteAccountService&) = delete;

    Outcome<void> signIn(
        RemoteAccountDeps deps,
        const std::string& accountId,
        const std::string& displayName,
        const std::string& token
    );
    Outcome<OAuthDeviceCode>
    beginOAuth(const std::string& clientId, const std::string& clientSecret);
    Outcome<OAuthPollResult> pollOAuth(
        RemoteAccountDeps deps,
        const std::string& clientId,
        const std::string& clientSecret,
        const std::string& deviceCode
    );
    Outcome<void> refreshAccount(RemoteAccountDeps deps);
    Outcome<void> signInWithCookies(RemoteAccountDeps deps, const std::string& cookieHeader);
    Outcome<void> signOut(RemoteAccountDeps deps);
    std::optional<RemoteSession> session() const;
    const YouTubeMusicCapabilities& capabilities() const;

    Outcome<RemoteAccount> fetchAccount(RemoteAccountDeps deps);
    Outcome<RemoteSearchPage> search(
        RemoteAccountDeps deps,
        const std::string& query,
        RemoteSearchFilter filter,
        std::string_view continuation = {}
    );
    Outcome<RemoteAlbumList>
    libraryAlbums(RemoteAccountDeps deps, std::string_view continuation = {});
    Outcome<RemoteArtistList>
    libraryArtists(RemoteAccountDeps deps, std::string_view continuation = {});
    Outcome<RemotePage> likedTracks(RemoteAccountDeps deps, int limit = 100);
    Outcome<RemotePlaylistPage> playlists(RemoteAccountDeps deps);
    Outcome<RemotePage> playlistTracks(
        RemoteAccountDeps deps,
        const std::string& playlistId,
        int limit = 200,
        std::string_view continuation = {}
    );
    Outcome<RemotePage> albumTracks(RemoteAccountDeps deps, const std::string& browseId);
    Outcome<RemotePage> artistTracks(RemoteAccountDeps deps, const std::string& channelId);
    Outcome<RemoteWatchPlaylist>
    watchPlaylist(RemoteAccountDeps deps, const std::string& videoId, bool radio = false);
    Outcome<std::string> lyricsForVideo(RemoteAccountDeps deps, const std::string& videoId);
    Outcome<RemoteAudioStream> resolveAudioStream(const std::string& videoId);

    Outcome<void> putCache(
        RemoteAccountDeps deps,
        const std::string& kind,
        const std::string& key,
        const std::string& body,
        int64_t ttlMs
    );
    Outcome<std::optional<std::string>> getCache(
        RemoteAccountDeps deps,
        const std::string& kind,
        const std::string& key,
        int64_t maxAgeMs
    );
    Outcome<int64_t> cacheBytes(RemoteAccountDeps deps) const;

    Outcome<void> setLiked(RemoteAccountDeps deps, const std::string& videoId, bool liked);
    Outcome<void>
    setLibraryItemSaved(RemoteAccountDeps deps, const std::string& playlistId, bool saved);
    Outcome<void>
    setArtistSubscribed(RemoteAccountDeps deps, const std::string& channelId, bool subscribed);
    Outcome<std::string> createPlaylist(RemoteAccountDeps deps, const std::string& title);
    Outcome<void> addTrackToPlaylist(
        RemoteAccountDeps deps,
        const std::string& playlistId,
        const std::string& videoId
    );
    Outcome<void> removeTrackFromPlaylist(
        RemoteAccountDeps deps,
        const std::string& playlistId,
        const std::string& videoId
    );
    Outcome<void> deletePlaylist(RemoteAccountDeps deps, const std::string& playlistId);
    Outcome<void> retryOperation(RemoteAccountDeps deps, int64_t operationId);
    std::optional<RemoteOperationStatus> operationState(
        RemoteAccountDeps deps,
        const std::string& kind,
        const std::string& targetId
    ) const;
    std::vector<RemoteOperationStatus> operations(RemoteAccountDeps deps, int limit = 20) const;

    static bool historyEligible(int64_t listenedMs, int64_t durationMs);
    Outcome<int64_t> recordListening(
        RemoteAccountDeps deps,
        const std::string& remoteId,
        int64_t startedAtMs,
        int64_t durationMs,
        int64_t listenedMs,
        bool privateSession
    );
    Outcome<void> submitHistoryReport(RemoteAccountDeps deps, int64_t reportId);
    Outcome<void> retryHistoryReport(RemoteAccountDeps deps, int64_t reportId);
    std::vector<RemoteHistoryReport> historyReports(RemoteAccountDeps deps) const;
    Outcome<void> discardPendingHistory(RemoteAccountDeps deps);
    Outcome<void> discardPendingEdits(RemoteAccountDeps deps);

  private:
    bool editsEnabled(RemoteAccountDeps deps) const;
    Outcome<YouTubeMusicAuth> activeAuth(RemoteAccountDeps deps);
    Outcome<void> activateSession(
        RemoteAccountDeps deps,
        const std::string& accountId,
        const std::string& displayName,
        const std::string& storedSecret
    );
    Outcome<void> clearAccountData(RemoteAccountDeps deps, const std::string& accountId);
    Outcome<int64_t> insertOperation(
        RemoteAccountDeps deps,
        const std::string& kind,
        const std::string& targetId,
        const std::string& payload
    );
    Outcome<std::string> executeOperation(
        RemoteAccountDeps deps,
        int64_t operationId,
        const std::string& kind,
        const std::string& targetId,
        const std::string& payload
    );

    HttpClient http;
    YouTubeMusicConfig config;
    OAuthConfig oauthConfig;
    YouTubeMusicCapabilities capabilityFlags;
    std::string sessionAccountId;
    std::string sessionDisplayName;
    std::string tokenCache;
    std::string visitorData;
};

}
