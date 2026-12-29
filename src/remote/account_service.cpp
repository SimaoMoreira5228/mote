#include "remote/account_service.hpp"

#include "core/bytes.hpp"
#include "core/clock.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>

namespace mote {

namespace {

constexpr const char* kCredentialService = "ytmusic";
constexpr size_t kMaxCacheBodyBytes = 256 * 1024;
constexpr int64_t kMaxCacheBytes = 512 * 1024;
constexpr int64_t kMaxCacheTtlMs = 7LL * 24 * 3600 * 1000;

void wipeSecret(std::string& secret) {
    for (char& character : secret) {
        character = 0;
    }
    secret.clear();
}

bool validIdentifier(const std::string& value) {
    if (value.empty() || value.size() > 128) {
        return false;
    }
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return false;
        }
    }
    return true;
}

bool validToken(const std::string& token) {
    if (token.empty() || token.size() > 16384) {
        return false;
    }
    for (const auto raw : token) {
        if (raw == '\r' || raw == '\n' || raw == 0) {
            return false;
        }
    }
    return true;
}

bool validCookieHeader(const std::string& header) {
    if (header.empty() || header.size() > 16384) {
        return false;
    }
    for (const auto raw : header) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F || raw == '\r' || raw == '\n') {
            return false;
        }
    }
    return true;
}

bool cookieHeaderHas(const std::string& header, std::string_view name) {
    size_t offset = 0;
    const auto nameLength = name.size();
    while (offset < header.size()) {
        const auto end = header.find(';', offset);
        auto entry = header.substr(offset, end == std::string::npos ? end : end - offset);
        while (!entry.empty() && (entry.front() == ' ' || entry.front() == '\t')) {
            entry.erase(0, 1);
        }
        if (entry.size() > nameLength && entry.compare(0, nameLength, name) == 0 &&
            entry[nameLength] == '=') {
            return true;
        }
        if (end == std::string::npos) {
            break;
        }
        offset = end + 1;
    }
    return false;
}

bool validOAuthField(const std::string& value) {
    if (value.empty() || value.size() > 4096) {
        return false;
    }
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return false;
        }
    }
    return true;
}

}

RemoteAccountService::RemoteAccountService(
    Library& targetLibrary,
    HttpClient& httpClient,
    YouTubeMusicConfig clientConfig,
    CredentialStore& credentialStore,
    OAuthConfig clientOAuthConfig
) : http(httpClient), config(std::move(clientConfig)), oauthConfig(std::move(clientOAuthConfig)) {
    (void)credentialStore;
    capabilityFlags.historyReporting = config.allowHistoryReporting;
    auto id = targetLibrary.getSetting("remote_account_id");
    if (id.has_value() && id->has_value()) {
        sessionAccountId = **id;
    }
    auto name = targetLibrary.getSetting("remote_account_name");
    if (name.has_value() && name->has_value()) {
        sessionDisplayName = **name;
    }
}

RemoteAccountService::~RemoteAccountService() {
    wipeSecret(tokenCache);
}

const YouTubeMusicCapabilities& RemoteAccountService::capabilities() const {
    return capabilityFlags;
}

std::optional<RemoteSession> RemoteAccountService::session() const {
    if (sessionAccountId.empty()) {
        return std::nullopt;
    }
    return RemoteSession{sessionAccountId, sessionDisplayName};
}

bool RemoteAccountService::editsEnabled(RemoteAccountDeps deps) const {
    auto setting = deps.library().getSetting("remote_edit_enabled");
    return setting.has_value() && setting->has_value() && **setting == "1";
}

Outcome<YouTubeMusicAuth> RemoteAccountService::activeAuth(RemoteAccountDeps deps) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (tokenCache.empty()) {
        auto loaded = deps.credentials().load(kCredentialService, sessionAccountId);
        if (!loaded.has_value()) {
            return std::unexpected(loaded.error());
        }
        if (!loaded->has_value() || (*loaded)->empty()) {
            return failure("account session has no stored credential");
        }
        tokenCache = **loaded;
    }
    if (tokenCache.rfind("cookie:", 0) == 0) {
        YouTubeMusicAuth auth;
        auth.cookieHeader = tokenCache.substr(7);
        if (auth.cookieHeader.empty()) {
            return failure("stored account cookie is empty");
        }
        return auth;
    }
    if (tokenCache.front() != '{') {
        return YouTubeMusicAuth{tokenCache, {}};
    }

    auto parsed = parseOAuthCredential(tokenCache);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    auto credential = std::move(*parsed);
    if (credential.accessToken.empty() || credential.expiresAtMs <= unixMsNow() + 60000) {
        OAuthClient oauth(http, oauthConfig);
        auto refreshed = oauth.refreshAccessToken(
            credential.clientId,
            credential.clientSecret,
            credential.refreshToken
        );
        if (!refreshed.has_value()) {
            return std::unexpected(refreshed.error());
        }
        credential.accessToken = refreshed->accessToken;
        credential.refreshToken = refreshed->refreshToken;
        credential.expiresAtMs = refreshed->expiresAtMs;
        auto serialized = serializeOAuthCredential(credential);
        if (!serialized.has_value()) {
            return std::unexpected(serialized.error());
        }
        auto storedResult =
            deps.credentials().store(kCredentialService, sessionAccountId, *serialized);
        if (!storedResult.has_value()) {
            return std::unexpected(storedResult.error());
        }
        wipeSecret(tokenCache);
        tokenCache = *serialized;
    }
    return YouTubeMusicAuth{credential.accessToken, {}};
}

Outcome<void>
RemoteAccountService::clearAccountData(RemoteAccountDeps deps, const std::string& accountId) {
    auto& db = deps.library().database();
    auto begun = db.begin();
    if (!begun.has_value()) {
        return begun;
    }
    static constexpr std::array<std::string_view, 3> kTables = {
        "remote_cache",
        "remote_pending_ops",
        "remote_history_reports",
    };
    for (const auto table : kTables) {
        const std::string sql = "DELETE FROM " + std::string(table) + " WHERE account_id = ?;";
        Statement statement(db, sql);
        if (!statement.valid()) {
            (void)db.rollback();
            return failure(statement.error());
        }
        statement.bind(1, accountId);
        if (statement.step() != SQLITE_DONE) {
            const auto error = statement.error();
            (void)db.rollback();
            return failure(error);
        }
    }
    auto committed = db.commit();
    if (!committed.has_value()) {
        (void)db.rollback();
        return committed;
    }
    return {};
}

Outcome<void> RemoteAccountService::activateSession(
    RemoteAccountDeps deps,
    const std::string& accountId,
    const std::string& displayName,
    const std::string& storedSecret
) {
    if (!validIdentifier(accountId) || displayName.empty() || displayName.size() > 256 ||
        !validToken(storedSecret)) {
        return failure("invalid account session");
    }

    auto stored = deps.credentials().store(kCredentialService, accountId, storedSecret);
    if (!stored.has_value()) {
        return stored;
    }

    if (!sessionAccountId.empty() && sessionAccountId != accountId) {
        const std::string previousAccount = sessionAccountId;
        auto cleared = clearAccountData(deps, previousAccount);
        if (!cleared.has_value()) {
            (void)deps.credentials().erase(kCredentialService, accountId);
            return cleared;
        }
        auto erased = deps.credentials().erase(kCredentialService, previousAccount);
        if (!erased.has_value()) {
            (void)deps.credentials().erase(kCredentialService, accountId);
            return erased;
        }
    }

    wipeSecret(tokenCache);
    tokenCache = storedSecret;
    visitorData.clear();
    sessionAccountId = accountId;
    sessionDisplayName = displayName;
    auto idSaved = deps.library().setSetting("remote_account_id", accountId);
    if (!idSaved.has_value()) {
        return idSaved;
    }
    auto nameSaved = deps.library().setSetting("remote_account_name", displayName);
    if (!nameSaved.has_value()) {
        return nameSaved;
    }
    return {};
}

Outcome<void> RemoteAccountService::signIn(
    RemoteAccountDeps deps,
    const std::string& accountId,
    const std::string& displayName,
    const std::string& token
) {
    return activateSession(deps, accountId, displayName, token);
}

Outcome<void>
RemoteAccountService::signInWithCookies(RemoteAccountDeps deps, const std::string& cookieHeader) {
    if (!validCookieHeader(cookieHeader) || !cookieHeaderHas(cookieHeader, "SID") ||
        (!cookieHeaderHas(cookieHeader, "SAPISID") &&
         !cookieHeaderHas(cookieHeader, "__Secure-3PAPISID"))) {
        return failure("browser sign-in did not produce a complete YouTube session");
    }
    YouTubeMusicClient client(http, config, YouTubeMusicAuth{{}, cookieHeader});
    auto account = client.account();
    if (!account.has_value()) {
        return std::unexpected(account.error());
    }
    return activateSession(deps, account->id, account->name, "cookie:" + cookieHeader);
}

Outcome<OAuthDeviceCode>
RemoteAccountService::beginOAuth(const std::string& clientId, const std::string& clientSecret) {
    if (!validOAuthField(clientId) || !validOAuthField(clientSecret)) {
        return failure("enter a Google OAuth client ID and client secret");
    }
    OAuthClient oauth(http, oauthConfig);
    return oauth.requestDeviceCode(clientId);
}

Outcome<OAuthPollResult> RemoteAccountService::pollOAuth(
    RemoteAccountDeps deps,
    const std::string& clientId,
    const std::string& clientSecret,
    const std::string& deviceCode
) {
    if (!validOAuthField(clientId) || !validOAuthField(clientSecret) || deviceCode.empty()) {
        return failure("invalid sign-in state");
    }
    OAuthClient oauth(http, oauthConfig);
    auto result = oauth.pollToken(clientId, clientSecret, deviceCode);
    if (!result.has_value() || result->state != OAuthPollState::Authorized) {
        return result;
    }

    YouTubeMusicClient client(http, config, YouTubeMusicAuth{result->token.accessToken, {}});
    auto account = client.account();
    if (!account.has_value()) {
        return std::unexpected(account.error());
    }

    OAuthCredential credential;
    credential.clientId = clientId;
    credential.clientSecret = clientSecret;
    credential.refreshToken = result->token.refreshToken;
    credential.accessToken = result->token.accessToken;
    credential.expiresAtMs = result->token.expiresAtMs;
    auto serialized = serializeOAuthCredential(credential);
    if (!serialized.has_value()) {
        return std::unexpected(serialized.error());
    }
    auto activated = activateSession(deps, account->id, account->name, *serialized);
    if (!activated.has_value()) {
        return std::unexpected(activated.error());
    }
    return result;
}

Outcome<void> RemoteAccountService::refreshAccount(RemoteAccountDeps deps) {
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    auto account = client.account();
    if (!account.has_value()) {
        return std::unexpected(account.error());
    }
    if (sessionAccountId != account->id) {
        const auto previousAccount = sessionAccountId;
        auto stored = deps.credentials().load(kCredentialService, previousAccount);
        if (!stored.has_value() || !stored->has_value()) {
            return failure("account session credential is missing");
        }
        const auto storedSecret = **stored;
        auto moved = activateSession(deps, account->id, account->name, storedSecret);
        if (!moved.has_value()) {
            return moved;
        }
        (void)deps.credentials().erase(kCredentialService, previousAccount);
        return {};
    }
    sessionDisplayName = account->name;
    (void)deps.library().setSetting("remote_account_name", sessionDisplayName);
    return {};
}

Outcome<void> RemoteAccountService::signOut(RemoteAccountDeps deps) {
    if (sessionAccountId.empty()) {
        return {};
    }
    const auto account = sessionAccountId;
    auto cleared = clearAccountData(deps, account);
    if (!cleared.has_value()) {
        return cleared;
    }
    auto erased = deps.credentials().erase(kCredentialService, account);
    wipeSecret(tokenCache);
    visitorData.clear();
    sessionAccountId.clear();
    sessionDisplayName.clear();
    (void)deps.library().setSetting("remote_account_id", "");
    (void)deps.library().setSetting("remote_account_name", "");
    if (!erased.has_value()) {
        return erased;
    }
    return {};
}

Outcome<RemoteAccount> RemoteAccountService::fetchAccount(RemoteAccountDeps deps) {
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.account();
}

Outcome<RemoteSearchPage> RemoteAccountService::search(
    RemoteAccountDeps deps,
    const std::string& query,
    RemoteSearchFilter filter,
    std::string_view continuation
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (query.empty()) {
        return failure("invalid search request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.search(query, filter, continuation);
}

Outcome<RemoteAlbumList>
RemoteAccountService::libraryAlbums(RemoteAccountDeps deps, std::string_view continuation) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.libraryAlbums(continuation);
}

Outcome<RemoteArtistList>
RemoteAccountService::libraryArtists(RemoteAccountDeps deps, std::string_view continuation) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.libraryArtists(continuation);
}

Outcome<RemotePage> RemoteAccountService::likedTracks(RemoteAccountDeps deps, int limit) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.likedTracks(limit);
}

Outcome<RemotePlaylistPage> RemoteAccountService::playlists(RemoteAccountDeps deps) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.playlists();
}

Outcome<RemotePage> RemoteAccountService::playlistTracks(
    RemoteAccountDeps deps,
    const std::string& playlistId,
    int limit,
    std::string_view continuation
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (limit <= 0 || playlistId.empty()) {
        return failure("invalid playlist request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    auto page = client.playlistTracks(playlistId, continuation);
    if (!page.has_value()) {
        return std::unexpected(page.error());
    }
    if (static_cast<int>(page->tracks.size()) > limit) {
        page->tracks.resize(static_cast<size_t>(limit));
    }
    return page;
}

Outcome<RemotePage>
RemoteAccountService::albumTracks(RemoteAccountDeps deps, const std::string& browseId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (browseId.empty()) {
        return failure("invalid album request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    auto page = client.albumTracks(browseId);
    if (!page.has_value()) {
        return std::unexpected(page.error());
    }
    if (page->tracks.size() > 200) {
        page->tracks.resize(200);
    }
    return page;
}

Outcome<RemotePage>
RemoteAccountService::artistTracks(RemoteAccountDeps deps, const std::string& channelId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (channelId.empty()) {
        return failure("invalid artist request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.artistTracks(channelId);
}

Outcome<RemoteWatchPlaylist> RemoteAccountService::watchPlaylist(
    RemoteAccountDeps deps,
    const std::string& videoId,
    bool radio
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (videoId.empty()) {
        return failure("invalid watch playlist request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.watchPlaylist(videoId, radio);
}

Outcome<std::string>
RemoteAccountService::lyricsForVideo(RemoteAccountDeps deps, const std::string& videoId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (videoId.empty()) {
        return failure("invalid lyrics request");
    }
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        return std::unexpected(auth.error());
    }
    YouTubeMusicClient client(http, config, *auth);
    return client.lyricsForVideo(videoId);
}

Outcome<RemoteAudioStream> RemoteAccountService::resolveAudioStream(const std::string& videoId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (videoId.empty()) {
        return failure("invalid stream request");
    }
    YouTubeMusicClient client(http, config, YouTubeMusicAuth{});
    if (visitorData.empty()) {
        auto fetched = client.visitorId();
        if (!fetched.has_value()) {
            return std::unexpected(fetched.error());
        }
        visitorData = std::move(*fetched);
    }
    return client.resolveAudioStream(videoId, visitorData);
}

Outcome<void> RemoteAccountService::putCache(
    RemoteAccountDeps deps,
    const std::string& kind,
    const std::string& key,
    const std::string& body,
    int64_t ttlMs
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (kind.empty() || kind.size() > 64 || key.empty() || key.size() > 512 || body.empty() ||
        body.size() > kMaxCacheBodyBytes || ttlMs <= 0 || ttlMs > kMaxCacheTtlMs) {
        return failure("invalid cache entry");
    }

    auto& db = deps.library().database();
    auto begun = db.begin();
    if (!begun.has_value()) {
        return begun;
    }
    const auto now = unixMsNow();
    {
        Statement cleanup(db, "DELETE FROM remote_cache WHERE account_id = ? AND expires_at <= ?;");
        if (!cleanup.valid()) {
            (void)db.rollback();
            return failure(cleanup.error());
        }
        cleanup.bind(1, sessionAccountId).bind(2, now);
        if (cleanup.step() != SQLITE_DONE) {
            (void)db.rollback();
            return failure(cleanup.error());
        }
    }
    {
        Statement upsert(
            db,
            "INSERT INTO remote_cache(cache_key, account_id, kind, fetched_at, expires_at, body, "
            "bytes) "
            "VALUES (?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(account_id, kind, cache_key) DO UPDATE SET "
            "fetched_at = excluded.fetched_at, expires_at = excluded.expires_at, "
            "body = excluded.body, bytes = excluded.bytes;"
        );
        if (!upsert.valid()) {
            (void)db.rollback();
            return failure(upsert.error());
        }
        upsert.bind(1, key)
            .bind(2, sessionAccountId)
            .bind(3, kind)
            .bind(4, now)
            .bind(5, now + ttlMs)
            .bindBlob(6, bytesView(body))
            .bind(7, static_cast<int64_t>(body.size()));
        if (upsert.step() != SQLITE_DONE) {
            (void)db.rollback();
            return failure(upsert.error());
        }
    }

    for (int guard = 0; guard < 10000; ++guard) {
        int64_t total = 0;
        {
            Statement sum(
                db,
                "SELECT COALESCE(SUM(bytes), 0) FROM remote_cache WHERE account_id = ?;"
            );
            if (!sum.valid() || sum.bind(1, sessionAccountId).step() != SQLITE_ROW) {
                (void)db.rollback();
                return failure("failed to measure remote cache");
            }
            total = sum.columnInt(0);
        }
        if (total <= kMaxCacheBytes) {
            break;
        }
        std::string oldestKind;
        std::string oldestKey;
        {
            Statement oldest(
                db,
                "SELECT kind, cache_key FROM remote_cache WHERE account_id = ? "
                "ORDER BY fetched_at ASC, cache_key ASC LIMIT 1;"
            );
            if (!oldest.valid() || oldest.bind(1, sessionAccountId).step() != SQLITE_ROW) {
                (void)db.rollback();
                return failure("failed to evict remote cache");
            }
            oldestKind = oldest.columnText(0);
            oldestKey = oldest.columnText(1);
        }
        Statement remove(
            db,
            "DELETE FROM remote_cache WHERE account_id = ? AND kind = ? AND cache_key = ?;"
        );
        if (!remove.valid()) {
            (void)db.rollback();
            return failure(remove.error());
        }
        remove.bind(1, sessionAccountId).bind(2, oldestKind).bind(3, oldestKey);
        if (remove.step() != SQLITE_DONE) {
            (void)db.rollback();
            return failure(remove.error());
        }
    }

    auto committed = db.commit();
    if (!committed.has_value()) {
        (void)db.rollback();
        return committed;
    }
    return {};
}

Outcome<std::optional<std::string>> RemoteAccountService::getCache(
    RemoteAccountDeps deps,
    const std::string& kind,
    const std::string& key,
    int64_t maxAgeMs
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "SELECT fetched_at, expires_at, body FROM remote_cache "
        "WHERE account_id = ? AND kind = ? AND cache_key = ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, sessionAccountId).bind(2, kind).bind(3, key);
    const int result = statement.step();
    if (result == SQLITE_DONE) {
        return std::optional<std::string>();
    }
    if (result != SQLITE_ROW) {
        return failure(statement.error());
    }

    const auto fetchedAt = statement.columnInt(0);
    const auto expiresAt = statement.columnInt(1);
    const auto bodyBlob = statement.columnBlob(2);
    const auto now = unixMsNow();
    const bool stale = expiresAt <= now || (maxAgeMs > 0 && fetchedAt < now - maxAgeMs);
    if (stale) {
        Statement remove(
            db,
            "DELETE FROM remote_cache WHERE account_id = ? AND kind = ? AND cache_key = ?;"
        );
        if (remove.valid()) {
            remove.bind(1, sessionAccountId).bind(2, kind).bind(3, key);
            remove.step();
        }
        return std::optional<std::string>();
    }
    return std::optional<std::string>(bytesToText(bodyBlob));
}

Outcome<int64_t> RemoteAccountService::cacheBytes(RemoteAccountDeps deps) const {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "SELECT COALESCE(SUM(bytes), 0) FROM remote_cache WHERE account_id = ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, sessionAccountId);
    if (statement.step() != SQLITE_ROW) {
        return failure(statement.error());
    }
    return statement.columnInt(0);
}

}
