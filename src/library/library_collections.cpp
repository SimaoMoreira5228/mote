#include "library/library.hpp"

#include "core/clock.hpp"
#include "library/query_sql.hpp"

#include <sqlite3.h>

#include <cstdlib>
#include <string>

namespace mote {

Outcome<std::vector<Playlist>> Library::listPlaylists() {
    Statement statement(
        db,
        "SELECT p.id, p.name, COUNT(pt.track_id) FROM playlists p "
        "LEFT JOIN playlist_tracks pt ON pt.playlist_id = p.id "
        "GROUP BY p.id ORDER BY p.created_at, p.id;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }

    std::vector<Playlist> playlists;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        Playlist playlist;
        playlist.id = statement.columnInt(0);
        playlist.name = statement.columnText(1);
        playlist.trackCount = static_cast<int>(statement.columnInt(2));
        playlists.push_back(std::move(playlist));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return playlists;
}

Outcome<PlaylistId> Library::createPlaylist(std::string_view name) {
    const auto now = unixMsNow();
    Statement statement(
        db,
        "INSERT INTO playlists(name, created_at, updated_at) VALUES (?, ?, ?);"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, name).bind(2, now).bind(3, now);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return db.lastInsertRowId();
}

Outcome<void> Library::deletePlaylist(PlaylistId id) {
    Statement statement(db, "DELETE FROM playlists WHERE id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, id);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<void> Library::renamePlaylist(PlaylistId id, std::string_view name) {
    Statement statement(db, "UPDATE playlists SET name = ?, updated_at = ? WHERE id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, name).bind(2, unixMsNow()).bind(3, id);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<void> Library::addTrackToPlaylist(PlaylistId id, TrackId trackId) {
    {
        Statement existing(
            db,
            "SELECT 1 FROM playlist_tracks WHERE playlist_id = ? AND track_id = ?;"
        );
        if (!existing.valid()) {
            return failure(existing.error());
        }
        existing.bind(1, id).bind(2, trackId);
        if (existing.step() == SQLITE_ROW) {
            return {};
        }
    }

    Statement insert(
        db,
        "INSERT INTO playlist_tracks(playlist_id, position, track_id) "
        "SELECT ?, COALESCE(MAX(position) + 1, 0), ? FROM playlist_tracks WHERE playlist_id = ?;"
    );
    if (!insert.valid()) {
        return failure(insert.error());
    }
    insert.bind(1, id).bind(2, trackId).bind(3, id);
    if (insert.step() != SQLITE_DONE) {
        return failure(insert.error());
    }

    Statement touch(db, "UPDATE playlists SET updated_at = ? WHERE id = ?;");
    if (touch.valid()) {
        touch.bind(1, unixMsNow()).bind(2, id);
        touch.step();
    }
    return {};
}

Outcome<void> Library::removeTrackFromPlaylist(PlaylistId id, TrackId trackId) {
    Statement statement(db, "DELETE FROM playlist_tracks WHERE playlist_id = ? AND track_id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, id).bind(2, trackId);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }

    Statement touch(db, "UPDATE playlists SET updated_at = ? WHERE id = ?;");
    if (touch.valid()) {
        touch.bind(1, unixMsNow()).bind(2, id);
        touch.step();
    }
    return {};
}

Outcome<int64_t> Library::beginHistorySession(TrackId trackId, int64_t playedAtMs) {
    Statement statement(
        db,
        "INSERT INTO history(track_id, played_at, listened_ms) VALUES (?, ?, 0);"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, trackId).bind(2, playedAtMs);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return db.lastInsertRowId();
}

Outcome<void> Library::updateHistorySession(int64_t sessionId, int64_t listenedMs) {
    Statement statement(db, "UPDATE history SET listened_ms = ? WHERE id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, listenedMs).bind(2, sessionId);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<std::optional<std::string>> Library::getSetting(std::string_view key) {
    Statement statement(db, "SELECT value FROM settings WHERE key = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, key);
    const int result = statement.step();
    if (result == SQLITE_ROW) {
        return std::optional<std::string>(statement.columnText(0));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return std::optional<std::string>();
}

Outcome<void> Library::setSetting(std::string_view key, std::string_view value) {
    Statement statement(
        db,
        "INSERT INTO settings(key, value) VALUES (?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, key).bind(2, value);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<std::vector<std::string>> Library::listScanFolders() {
    Statement statement(db, "SELECT path FROM scan_folders ORDER BY path;");
    if (!statement.valid()) {
        return failure(statement.error());
    }

    std::vector<std::string> folders;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        folders.push_back(statement.columnText(0));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return folders;
}

Outcome<void> Library::addScanFolder(std::string_view path) {
    Statement statement(db, "INSERT OR IGNORE INTO scan_folders(path, added_at) VALUES (?, ?);");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, path).bind(2, unixMsNow());
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<void> Library::removeScanFolder(std::string_view path) {
    Statement statement(db, "DELETE FROM scan_folders WHERE path = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, path);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<int64_t> Library::replaceQueue(const TrackQuery& query) {
    auto beginResult = db.begin();
    if (!beginResult.has_value()) {
        return std::unexpected(beginResult.error());
    }

    Statement clear(db, "DELETE FROM queue_items;");
    if (!clear.valid()) {
        (void)db.rollback();
        return failure(clear.error());
    }
    if (clear.step() != SQLITE_DONE) {
        const auto error = clear.error();
        (void)db.rollback();
        return failure(error);
    }

    const auto sql = buildTrackQuerySql(query);
    const auto statementSql = "INSERT INTO queue_items(position, track_id) "
                              "SELECT ROW_NUMBER() OVER (ORDER BY " +
        sql.orderExpression + ") - 1, t.id" + sql.from + " WHERE " + sql.where + ";";
    Statement insert(db, statementSql);
    if (!insert.valid()) {
        const auto error = insert.error();
        (void)db.rollback();
        return failure(error);
    }
    bindQuerySql(insert, sql);
    if (insert.step() != SQLITE_DONE) {
        const auto error = insert.error();
        (void)db.rollback();
        return failure(error);
    }

    const int64_t count = db.changedRows();
    auto commitResult = db.commit();
    if (!commitResult.has_value()) {
        (void)db.rollback();
        return std::unexpected(commitResult.error());
    }
    return count;
}

Outcome<int64_t> Library::queueTrackCount() {
    Statement statement(db, "SELECT COUNT(*) FROM queue_items;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    if (statement.step() != SQLITE_ROW) {
        return failure(statement.error());
    }
    return statement.columnInt(0);
}

Outcome<std::optional<QueueItem>> Library::queueItemAt(int64_t index) {
    Statement statement(
        db,
        "SELECT q.position, q.track_id, t.title, t.artist, t.album, t.duration_ms, "
        "COALESCE(a.hash, '') "
        "FROM queue_items q JOIN tracks t ON t.id = q.track_id "
        "LEFT JOIN artwork a ON a.id = t.artwork_id "
        "ORDER BY q.position LIMIT 1 OFFSET ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, index);
    const int result = statement.step();
    if (result == SQLITE_DONE) {
        return std::optional<QueueItem>();
    }
    if (result != SQLITE_ROW) {
        return failure(statement.error());
    }

    QueueItem item;
    item.position = statement.columnInt(0);
    item.trackId = statement.columnInt(1);
    item.title = statement.columnText(2);
    item.artist = statement.columnText(3);
    item.album = statement.columnText(4);
    item.durationMs = statement.columnInt(5);
    item.artworkHash = statement.columnText(6);
    return std::optional<QueueItem>(std::move(item));
}

Outcome<std::vector<QueueItem>> Library::listQueue(int64_t offset, int limit) {
    Statement statement(
        db,
        "SELECT q.position, q.track_id, t.title, t.artist, t.album, t.duration_ms, "
        "COALESCE(a.hash, '') "
        "FROM queue_items q JOIN tracks t ON t.id = q.track_id "
        "LEFT JOIN artwork a ON a.id = t.artwork_id "
        "ORDER BY q.position LIMIT ? OFFSET ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, limit).bind(2, offset);

    std::vector<QueueItem> items;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        QueueItem item;
        item.position = statement.columnInt(0);
        item.trackId = statement.columnInt(1);
        item.title = statement.columnText(2);
        item.artist = statement.columnText(3);
        item.album = statement.columnText(4);
        item.durationMs = statement.columnInt(5);
        item.artworkHash = statement.columnText(6);
        items.push_back(std::move(item));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return items;
}

Outcome<void> Library::clearQueue() {
    Statement statement(db, "DELETE FROM queue_items;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<int64_t> Library::shuffleQueue(int64_t currentIndex) {
    auto beginResult = db.begin();
    if (!beginResult.has_value()) {
        return std::unexpected(beginResult.error());
    }

    Statement count(db, "SELECT COUNT(*) FROM queue_items;");
    if (!count.valid() || count.step() != SQLITE_ROW) {
        (void)db.rollback();
        return failure("failed to count queue items");
    }
    const int64_t total = count.columnInt(0);
    if (total == 0) {
        (void)db.rollback();
        return int64_t(0);
    }

    int64_t currentPosition = 0;
    {
        const int64_t clamped =
            currentIndex < 0 ? 0 : (currentIndex >= total ? total - 1 : currentIndex);
        Statement current(
            db,
            "SELECT position FROM queue_items ORDER BY position LIMIT 1 OFFSET ?;"
        );
        if (current.valid() && current.bind(1, clamped).step() == SQLITE_ROW) {
            currentPosition = current.columnInt(0);
        }
    }

    Statement createMap(
        db,
        "CREATE TEMP TABLE IF NOT EXISTS queue_shuffle_map("
        "old_pos INTEGER PRIMARY KEY, new_pos INTEGER NOT NULL);"
    );
    if (!createMap.valid() || createMap.step() != SQLITE_DONE) {
        (void)db.rollback();
        return failure("failed to create shuffle map");
    }

    Statement clearMap(db, "DELETE FROM queue_shuffle_map;");
    if (!clearMap.valid() || clearMap.step() != SQLITE_DONE) {
        (void)db.rollback();
        return failure("failed to clear shuffle map");
    }

    Statement fillMap(
        db,
        "INSERT INTO queue_shuffle_map(old_pos, new_pos) "
        "SELECT position, ROW_NUMBER() OVER (ORDER BY random()) - 1 FROM queue_items;"
    );
    if (!fillMap.valid() || fillMap.step() != SQLITE_DONE) {
        (void)db.rollback();
        return failure("failed to shuffle queue");
    }

    int64_t newIndex = 0;
    {
        Statement mapped(db, "SELECT new_pos FROM queue_shuffle_map WHERE old_pos = ?;");
        if (mapped.valid() && mapped.bind(1, currentPosition).step() == SQLITE_ROW) {
            newIndex = mapped.columnInt(0);
        }
    }

    Statement offset(db, "UPDATE queue_items SET position = position + 1000000000;");
    if (!offset.valid() || offset.step() != SQLITE_DONE) {
        (void)db.rollback();
        return failure("failed to offset queue positions");
    }

    Statement reorder(
        db,
        "UPDATE queue_items SET position = "
        "(SELECT new_pos FROM queue_shuffle_map "
        "WHERE old_pos = queue_items.position - 1000000000);"
    );
    if (!reorder.valid() || reorder.step() != SQLITE_DONE) {
        (void)db.rollback();
        return failure("failed to reorder queue");
    }

    Statement dropMap(db, "DROP TABLE queue_shuffle_map;");
    if (dropMap.valid()) {
        dropMap.step();
    }

    auto commitResult = db.commit();
    if (!commitResult.has_value()) {
        (void)db.rollback();
        return std::unexpected(commitResult.error());
    }
    return newIndex;
}

Outcome<void> Library::savePlaybackState(const PlaybackState& state) {
    auto indexResult = setSetting("queue_index", std::to_string(state.queueIndex));
    if (!indexResult.has_value()) {
        return indexResult;
    }
    return setSetting("position_ms", std::to_string(state.positionMs));
}

Outcome<Library::PlaybackState> Library::loadPlaybackState() {
    PlaybackState state;
    auto indexResult = getSetting("queue_index");
    if (!indexResult.has_value()) {
        return std::unexpected(indexResult.error());
    }
    if (indexResult.has_value()) {
        const auto& setting = *indexResult;
        if (setting.has_value()) {
            state.queueIndex = std::strtoll(setting->c_str(), nullptr, 10);
        }
    }
    auto positionResult = getSetting("position_ms");
    if (!positionResult.has_value()) {
        return std::unexpected(positionResult.error());
    }
    if (positionResult.has_value()) {
        const auto& setting = *positionResult;
        if (setting.has_value()) {
            state.positionMs = std::strtoll(setting->c_str(), nullptr, 10);
        }
    }
    if (state.queueIndex < 0) {
        state.queueIndex = 0;
    }
    if (state.positionMs < 0) {
        state.positionMs = 0;
    }
    return state;
}

}
