#include "library/library.hpp"

#include "core/clock.hpp"
#include "core/hash.hpp"
#include "library/query_sql.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cstdlib>
#include <string>

namespace mote {

namespace {

constexpr std::string_view kTrackColumns =
    "SELECT t.id, t.title, t.artist, t.album, t.duration_ms, COALESCE(a.hash, ''), "
    "EXISTS(SELECT 1 FROM favorites f WHERE f.track_id = t.id) ";

TrackSummary readTrackSummary(const Statement& statement) {
    TrackSummary summary;
    summary.id = statement.columnInt(0);
    summary.title = statement.columnText(1);
    summary.artist = statement.columnText(2);
    summary.album = statement.columnText(3);
    summary.durationMs = statement.columnInt(4);
    summary.artworkHash = statement.columnText(5);
    summary.favorite = statement.columnInt(6) != 0;
    return summary;
}

}

Library::Library(Database&& database) : db(std::move(database)) {
}

Outcome<Library> Library::open(const std::string& path) {
    Database database;
    auto result = database.open(path);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }
    return Library(std::move(database));
}

Database& Library::database() {
    return db;
}

const Database& Library::database() const {
    return db;
}

int Library::beginScanGeneration() {
    int current = 0;
    auto currentSetting = getSetting("scan_gen");
    if (currentSetting.has_value() && currentSetting->has_value()) {
        current = std::atoi((*currentSetting)->c_str());
    }
    const int next = current + 1;
    (void)setSetting("scan_gen", std::to_string(next));
    return next;
}

Library::FileStamp Library::trackFileStamp(std::string_view path) {
    FileStamp stamp;
    Statement statement(db, "SELECT file_size, mtime_ns FROM tracks WHERE path = ?;");
    if (!statement.valid()) {
        return stamp;
    }
    statement.bind(1, path);
    if (statement.step() == SQLITE_ROW) {
        stamp.found = true;
        stamp.fileSize = statement.columnInt(0);
        stamp.mtimeNs = statement.columnInt(1);
    }
    return stamp;
}

Outcome<void> Library::markTrackScanned(std::string_view path, int scanGen) {
    Statement statement(db, "UPDATE tracks SET scan_gen = ? WHERE path = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, scanGen).bind(2, path);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<int64_t> Library::ensureArtwork(const ArtworkData& artwork) {
    if (artwork.bytes.empty()) {
        return int64_t(0);
    }
    if (artwork.bytes.size() > 4 * 1024 * 1024) {
        return failure("artwork exceeds size limit");
    }

    const auto hash = contentHashHex(artwork.bytes);
    {
        Statement lookup(db, "SELECT id FROM artwork WHERE hash = ?;");
        if (!lookup.valid()) {
            return failure(lookup.error());
        }
        lookup.bind(1, hash);
        if (lookup.step() == SQLITE_ROW) {
            return lookup.columnInt(0);
        }
    }

    const auto mime = artwork.mime.empty() ? std::string("image/jpeg") : artwork.mime;
    Statement insert(
        db,
        "INSERT OR IGNORE INTO artwork(hash, mime, bytes, data) VALUES (?, ?, ?, ?);"
    );
    if (!insert.valid()) {
        return failure(insert.error());
    }
    insert.bind(1, hash)
        .bind(2, mime)
        .bind(3, static_cast<int64_t>(artwork.bytes.size()))
        .bindBlob(4, artwork.bytes);
    if (insert.step() != SQLITE_DONE) {
        return failure(insert.error());
    }

    Statement lookup(db, "SELECT id FROM artwork WHERE hash = ?;");
    if (!lookup.valid()) {
        return failure(lookup.error());
    }
    lookup.bind(1, hash);
    if (lookup.step() != SQLITE_ROW) {
        return failure(lookup.error());
    }
    return lookup.columnInt(0);
}

Outcome<bool> Library::upsertTrack(const Track& track, const ArtworkData& artwork, int scanGen) {
    int64_t artworkId = 0;
    auto artworkResult = ensureArtwork(artwork);
    if (!artworkResult.has_value()) {
        return std::unexpected(artworkResult.error());
    }
    artworkId = *artworkResult;

    const auto stamp = trackFileStamp(track.path);

    Statement statement(
        db,
        "INSERT INTO tracks ("
        "path, format, title, artist, album, album_artist, genre, track_no, disc_no, year, "
        "duration_ms, sample_rate, channels, bitrate_kbps, file_size, mtime_ns, artwork_id, "
        "scan_gen, added_at"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(path) DO UPDATE SET "
        "format = excluded.format, title = excluded.title, artist = excluded.artist, "
        "album = excluded.album, album_artist = excluded.album_artist, genre = excluded.genre, "
        "track_no = excluded.track_no, disc_no = excluded.disc_no, year = excluded.year, "
        "duration_ms = excluded.duration_ms, sample_rate = excluded.sample_rate, "
        "channels = excluded.channels, bitrate_kbps = excluded.bitrate_kbps, "
        "file_size = excluded.file_size, mtime_ns = excluded.mtime_ns, "
        "artwork_id = excluded.artwork_id, scan_gen = excluded.scan_gen;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }

    statement.bind(1, track.path)
        .bind(2, track.format)
        .bind(3, track.title)
        .bind(4, track.artist)
        .bind(5, track.album)
        .bind(6, track.albumArtist)
        .bind(7, track.genre)
        .bind(8, track.trackNo)
        .bind(9, track.discNo)
        .bind(10, track.year)
        .bind(11, track.durationMs)
        .bind(12, track.sampleRate)
        .bind(13, track.channels)
        .bind(14, track.bitrateKbps)
        .bind(15, track.fileSize)
        .bind(16, track.mtimeNs);
    if (artworkId != 0) {
        statement.bind(17, artworkId);
    } else {
        statement.bindNull(17);
    }
    statement.bind(18, scanGen).bind(19, unixMsNow());

    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return !stamp.found;
}

Outcome<int64_t> Library::pruneUnscanned(int scanGen) {
    auto beginResult = db.begin();
    if (!beginResult.has_value()) {
        return std::unexpected(beginResult.error());
    }

    Statement removeTracks(db, "DELETE FROM tracks WHERE scan_gen <> ?;");
    if (!removeTracks.valid()) {
        (void)db.rollback();
        return failure(removeTracks.error());
    }
    removeTracks.bind(1, scanGen);
    if (removeTracks.step() != SQLITE_DONE) {
        const auto error = removeTracks.error();
        (void)db.rollback();
        return failure(error);
    }
    const int64_t removed = db.changedRows();

    Statement removeArtwork(
        db,
        "DELETE FROM artwork WHERE id NOT IN "
        "(SELECT artwork_id FROM tracks WHERE artwork_id IS NOT NULL);"
    );
    if (removeArtwork.valid()) {
        removeArtwork.step();
    }

    auto commitResult = db.commit();
    if (!commitResult.has_value()) {
        (void)db.rollback();
        return std::unexpected(commitResult.error());
    }
    return removed;
}

Outcome<std::vector<TrackSummary>>
Library::listTracks(const TrackQuery& query, int64_t offset, int limit) {
    const auto sql = buildTrackQuerySql(query);
    const auto statementSql = std::string(kTrackColumns) + sql.from + " WHERE " + sql.where +
        " ORDER BY " + sql.orderExpression + " LIMIT ? OFFSET ?;";
    Statement statement(db, statementSql);
    if (!statement.valid()) {
        return failure(statement.error());
    }

    bindQuerySql(statement, sql);
    int index = static_cast<int>(sql.bindings.size()) + 1;
    statement.bind(index, limit).bind(index + 1, offset);

    std::vector<TrackSummary> tracks;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        tracks.push_back(readTrackSummary(statement));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return tracks;
}

Outcome<int64_t> Library::countTracks(const TrackQuery& query) {
    const auto sql = buildTrackQuerySql(query);
    const auto statementSql = "SELECT COUNT(*) " + sql.from + " WHERE " + sql.where + ";";
    Statement statement(db, statementSql);
    if (!statement.valid()) {
        return failure(statement.error());
    }
    bindQuerySql(statement, sql);
    if (statement.step() != SQLITE_ROW) {
        return failure(statement.error());
    }
    return statement.columnInt(0);
}

Outcome<Track> Library::getTrack(TrackId id) {
    Statement statement(
        db,
        "SELECT t.id, t.path, t.format, t.title, t.artist, t.album, t.album_artist, t.genre, "
        "COALESCE(a.hash, ''), t.track_no, t.disc_no, t.year, t.duration_ms, t.sample_rate, "
        "t.channels, t.bitrate_kbps, t.file_size, t.mtime_ns "
        "FROM tracks t LEFT JOIN artwork a ON a.id = t.artwork_id WHERE t.id = ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, id);
    if (statement.step() != SQLITE_ROW) {
        return failure("track not found");
    }

    Track track;
    track.id = statement.columnInt(0);
    track.path = statement.columnText(1);
    track.format = statement.columnText(2);
    track.title = statement.columnText(3);
    track.artist = statement.columnText(4);
    track.album = statement.columnText(5);
    track.albumArtist = statement.columnText(6);
    track.genre = statement.columnText(7);
    track.artworkHash = statement.columnText(8);
    track.trackNo = static_cast<int>(statement.columnInt(9));
    track.discNo = static_cast<int>(statement.columnInt(10));
    track.year = static_cast<int>(statement.columnInt(11));
    track.durationMs = statement.columnInt(12);
    track.sampleRate = static_cast<int>(statement.columnInt(13));
    track.channels = static_cast<int>(statement.columnInt(14));
    track.bitrateKbps = static_cast<int>(statement.columnInt(15));
    track.fileSize = statement.columnInt(16);
    track.mtimeNs = statement.columnInt(17);
    return track;
}

Outcome<std::vector<AlbumSummary>> Library::listAlbums(int64_t offset, int limit) {
    Statement statement(
        db,
        "SELECT t.album, t.artist, COUNT(*), COALESCE(SUM(t.duration_ms), 0), "
        "COALESCE(MIN(a.hash), '') "
        "FROM tracks t LEFT JOIN artwork a ON a.id = t.artwork_id "
        "WHERE t.album <> '' "
        "GROUP BY t.album COLLATE NOCASE, t.artist COLLATE NOCASE "
        "ORDER BY t.album COLLATE NOCASE, t.artist COLLATE NOCASE LIMIT ? OFFSET ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, limit).bind(2, offset);

    std::vector<AlbumSummary> albums;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        AlbumSummary album;
        album.name = statement.columnText(0);
        album.artist = statement.columnText(1);
        album.trackCount = static_cast<int>(statement.columnInt(2));
        album.durationMs = statement.columnInt(3);
        album.artworkHash = statement.columnText(4);
        albums.push_back(std::move(album));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return albums;
}

Outcome<int64_t> Library::countAlbums() {
    Statement statement(
        db,
        "SELECT COUNT(*) FROM (SELECT 1 FROM tracks WHERE album <> '' GROUP BY album COLLATE "
        "NOCASE, artist COLLATE NOCASE);"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    if (statement.step() != SQLITE_ROW) {
        return failure(statement.error());
    }
    return statement.columnInt(0);
}

Outcome<std::vector<ArtistSummary>> Library::listArtists(int64_t offset, int limit) {
    Statement statement(
        db,
        "SELECT t.artist, COUNT(*), COUNT(DISTINCT t.album) FROM tracks t "
        "WHERE t.artist <> '' GROUP BY t.artist COLLATE NOCASE "
        "ORDER BY t.artist COLLATE NOCASE LIMIT ? OFFSET ?;"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, limit).bind(2, offset);

    std::vector<ArtistSummary> artists;
    int result = SQLITE_ROW;
    while ((result = statement.step()) == SQLITE_ROW) {
        ArtistSummary artist;
        artist.name = statement.columnText(0);
        artist.trackCount = static_cast<int>(statement.columnInt(1));
        artist.albumCount = static_cast<int>(statement.columnInt(2));
        artists.push_back(std::move(artist));
    }
    if (result != SQLITE_DONE) {
        return failure(statement.error());
    }
    return artists;
}

Outcome<int64_t> Library::countArtists() {
    Statement statement(
        db,
        "SELECT COUNT(*) FROM (SELECT 1 FROM tracks WHERE artist <> '' GROUP BY artist COLLATE "
        "NOCASE);"
    );
    if (!statement.valid()) {
        return failure(statement.error());
    }
    if (statement.step() != SQLITE_ROW) {
        return failure(statement.error());
    }
    return statement.columnInt(0);
}

Outcome<std::vector<uint8_t>> Library::getArtwork(std::string_view hash) {
    if (hash.empty()) {
        return failure("artwork hash is empty");
    }
    Statement statement(db, "SELECT data FROM artwork WHERE hash = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, hash);
    if (statement.step() != SQLITE_ROW) {
        return failure("artwork not found");
    }
    return statement.columnBlob(0);
}

Outcome<void> Library::setFavorite(TrackId trackId, bool favorite) {
    if (favorite) {
        Statement statement(
            db,
            "INSERT OR IGNORE INTO favorites(track_id, added_at) VALUES (?, ?);"
        );
        if (!statement.valid()) {
            return failure(statement.error());
        }
        statement.bind(1, trackId).bind(2, unixMsNow());
        if (statement.step() != SQLITE_DONE) {
            return failure(statement.error());
        }
        return {};
    }

    Statement statement(db, "DELETE FROM favorites WHERE track_id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, trackId);
    if (statement.step() != SQLITE_DONE) {
        return failure(statement.error());
    }
    return {};
}

Outcome<bool> Library::isFavorite(TrackId trackId) {
    Statement statement(db, "SELECT 1 FROM favorites WHERE track_id = ?;");
    if (!statement.valid()) {
        return failure(statement.error());
    }
    statement.bind(1, trackId);
    return statement.step() == SQLITE_ROW;
}

}
