#include "remote/account_service.hpp"

#include "core/clock.hpp"

#include <sqlite3.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mote {

namespace {

bool validPlaylistTitle(const std::string& title) {
    if (title.empty() || title.size() > 200) {
        return false;
    }
    bool hasText = false;
    for (const auto raw : title) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return false;
        }
        if (character != ' ') {
            hasText = true;
        }
    }
    return hasText;
}

Outcome<std::string> operationOutcome(Outcome<void> outcome) {
    if (!outcome.has_value()) {
        return std::unexpected(outcome.error());
    }
    return std::string();
}

}

Outcome<int64_t> RemoteAccountService::insertOperation(
    RemoteAccountDeps deps,
    const std::string& kind,
    const std::string& targetId,
    const std::string& payload
) {
    auto& db = deps.library().database();
    Statement statement(
        db,
        "INSERT INTO remote_pending_ops(account_id, kind, target_id, payload, state, attempts, "
        "created_at) "
        "VALUES (?, ?, ?, ?, 'pending', 0, ?);"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, sessionAccountId)
        .bind(2, kind)
        .bind(3, targetId)
        .bind(4, payload)
        .bind(5, unixMsNow());
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return db.lastInsertRowId();
}

Outcome<std::string> RemoteAccountService::executeOperation(
    RemoteAccountDeps deps,
    int64_t operationId,
    const std::string& kind,
    const std::string& targetId,
    const std::string& payload
) {
    Outcome<std::string> result = failure("unknown remote operation");
    auto auth = activeAuth(deps);
    if (!auth.has_value()) {
        result = std::unexpected(auth.error());
    } else {
        YouTubeMusicClient client(http, config, *auth);
        if (kind == "like") {
            result = operationOutcome(client.setLiked(targetId, payload == "1"));
        } else if (kind == "library") {
            result = operationOutcome(client.setPlaylistSaved(targetId, payload == "1"));
        } else if (kind == "subscription") {
            result = operationOutcome(client.setArtistSubscribed(targetId, payload == "1"));
        } else if (kind == "playlist_create") {
            result = client.createPlaylist(payload);
            if (result.has_value() && result->empty()) {
                result = failure("playlist response missing id");
            }
        } else if (kind == "playlist_add") {
            result = operationOutcome(client.addTrackToPlaylist(targetId, payload));
        } else if (kind == "playlist_remove") {
            result = operationOutcome(client.removeTrackFromPlaylist(targetId, payload));
        } else if (kind == "playlist_delete") {
            result = operationOutcome(client.deletePlaylist(targetId));
        }
    }

    const std::string storedTarget =
        kind == "playlist_create" && result.has_value() ? *result : targetId;
    auto& db = deps.library().database();
    Statement update(
        db,
        "UPDATE remote_pending_ops SET target_id = ?, state = ?, attempts = attempts + 1, "
        "last_error = ? WHERE id = ? AND account_id = ?;"
    );
    if (update.valid()) {
        update.bind(1, storedTarget)
            .bind(2, result.has_value() ? "confirmed" : "failed")
            .bind(
                3,
                result.has_value() ? std::string_view() : std::string_view(result.error().message)
            )
            .bind(4, operationId)
            .bind(5, sessionAccountId);
        update.step();
    }
    return result;
}

Outcome<void>
RemoteAccountService::setLiked(RemoteAccountDeps deps, const std::string& videoId, bool liked) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.likes || videoId.empty()) {
        return failure("invalid like request");
    }
    auto inserted = insertOperation(deps, "like", videoId, liked ? "1" : "0");
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "like", videoId, liked ? "1" : "0");
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<void> RemoteAccountService::setLibraryItemSaved(
    RemoteAccountDeps deps,
    const std::string& playlistId,
    bool saved
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.library || playlistId.empty()) {
        return failure("invalid library request");
    }
    auto inserted = insertOperation(deps, "library", playlistId, saved ? "1" : "0");
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "library", playlistId, saved ? "1" : "0");
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<void> RemoteAccountService::setArtistSubscribed(
    RemoteAccountDeps deps,
    const std::string& channelId,
    bool subscribed
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.subscriptions || channelId.empty()) {
        return failure("invalid subscription request");
    }
    auto inserted = insertOperation(deps, "subscription", channelId, subscribed ? "1" : "0");
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result =
        executeOperation(deps, *inserted, "subscription", channelId, subscribed ? "1" : "0");
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<std::string>
RemoteAccountService::createPlaylist(RemoteAccountDeps deps, const std::string& title) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.playlists || !validPlaylistTitle(title)) {
        return failure("invalid playlist title");
    }
    auto inserted = insertOperation(deps, "playlist_create", {}, title);
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "playlist_create", {}, title);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    if (result->empty()) {
        return failure("playlist response missing id");
    }
    return *result;
}

Outcome<void> RemoteAccountService::addTrackToPlaylist(
    RemoteAccountDeps deps,
    const std::string& playlistId,
    const std::string& videoId
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.playlists || playlistId.empty() || videoId.empty()) {
        return failure("invalid playlist edit request");
    }
    auto inserted = insertOperation(deps, "playlist_add", playlistId, videoId);
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "playlist_add", playlistId, videoId);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<void> RemoteAccountService::removeTrackFromPlaylist(
    RemoteAccountDeps deps,
    const std::string& playlistId,
    const std::string& videoId
) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.playlists || playlistId.empty() || videoId.empty()) {
        return failure("invalid playlist edit request");
    }
    auto inserted = insertOperation(deps, "playlist_remove", playlistId, videoId);
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "playlist_remove", playlistId, videoId);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<void>
RemoteAccountService::deletePlaylist(RemoteAccountDeps deps, const std::string& playlistId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    if (!capabilityFlags.playlists || playlistId.empty()) {
        return failure("invalid playlist request");
    }
    auto inserted = insertOperation(deps, "playlist_delete", playlistId, {});
    if (!inserted.has_value()) {
        return std::unexpected(inserted.error());
    }
    auto result = executeOperation(deps, *inserted, "playlist_delete", playlistId, {});
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

Outcome<void> RemoteAccountService::retryOperation(RemoteAccountDeps deps, int64_t operationId) {
    if (sessionAccountId.empty()) {
        return failure("not signed in");
    }
    if (!editsEnabled(deps)) {
        return failure("YouTube Music changes are disabled in Settings");
    }
    Statement statement(
        deps.library().database(),
        "SELECT kind, target_id, payload, state FROM remote_pending_ops "
        "WHERE id = ? AND account_id = ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, operationId).bind(2, sessionAccountId);
    if (statement.step() != SQLITE_ROW) {
        return failure("remote operation not found");
    }
    const auto kind = statement.columnText(0);
    const auto targetId = statement.columnText(1);
    const auto payload = statement.columnText(2);
    const auto state = statement.columnText(3);
    if (state == "confirmed") {
        return {};
    }
    auto result = executeOperation(deps, operationId, kind, targetId, payload);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return {};
}

std::optional<RemoteOperationStatus> RemoteAccountService::operationState(
    RemoteAccountDeps deps,
    const std::string& kind,
    const std::string& targetId
) const {
    if (sessionAccountId.empty()) {
        return std::nullopt;
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "SELECT id, payload, state, attempts, last_error, created_at FROM remote_pending_ops "
        "WHERE account_id = ? AND kind = ? AND target_id = ? ORDER BY id DESC LIMIT 1;"
    );
    if (!statement.valid()) {
        return std::nullopt;
    }
    statement.bind(1, sessionAccountId).bind(2, kind).bind(3, targetId);
    if (statement.step() != SQLITE_ROW) {
        return std::nullopt;
    }
    RemoteOperationStatus status;
    status.id = statement.columnInt(0);
    status.kind = kind;
    status.targetId = targetId;
    status.payload = statement.columnText(1);
    status.state = statement.columnText(2);
    status.attempts = static_cast<int>(statement.columnInt(3));
    status.lastError = statement.columnText(4);
    status.createdAtMs = statement.columnInt(5);
    return status;
}

std::vector<RemoteOperationStatus>
RemoteAccountService::operations(RemoteAccountDeps deps, int limit) const {
    std::vector<RemoteOperationStatus> results;
    if (sessionAccountId.empty() || limit <= 0) {
        return results;
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "SELECT id, kind, target_id, payload, state, attempts, last_error, created_at "
        "FROM remote_pending_ops WHERE account_id = ? ORDER BY id DESC LIMIT ?;"
    );
    if (!statement.valid()) {
        return results;
    }
    statement.bind(1, sessionAccountId).bind(2, limit);
    while (statement.step() == SQLITE_ROW) {
        RemoteOperationStatus status;
        status.id = statement.columnInt(0);
        status.kind = statement.columnText(1);
        status.targetId = statement.columnText(2);
        status.payload = statement.columnText(3);
        status.state = statement.columnText(4);
        status.attempts = static_cast<int>(statement.columnInt(5));
        status.lastError = statement.columnText(6);
        status.createdAtMs = statement.columnInt(7);
        results.push_back(std::move(status));
    }
    return results;
}

Outcome<void> RemoteAccountService::discardPendingEdits(RemoteAccountDeps deps) {
    if (sessionAccountId.empty()) {
        return {};
    }
    auto& db = deps.library().database();
    Statement statement(
        db,
        "DELETE FROM remote_pending_ops WHERE account_id = ? AND state != 'confirmed';"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, sessionAccountId);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

}
