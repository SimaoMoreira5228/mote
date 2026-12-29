#include "library/mod.hpp"
#include "media/scanner.hpp"
#include "support/mod.hpp"

#include <sqlite3.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace mote;

namespace {

__unsafe std::string tempDir(const char* name) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path, error);
    return path.string();
}

__unsafe std::string fixture(const char* name) {
    return std::string(MOTE_FIXTURE_DIR) + "/" + name;
}

__unsafe void copyFixture(const std::string& directory, const char* name) {
    std::error_code error;
    std::filesystem::copy_file(
        fixture(name),
        directory + "/" + name,
        std::filesystem::copy_options::overwrite_existing,
        error
    );
}

}

MOTE_TEST(library_scans_fixtures_and_queries_tracks) {
    const auto directory = tempDir("mote-lib-scan");
    const auto dbPath = directory + "/library.db";
    copyFixture(directory, "tone.wav");
    copyFixture(directory, "tone.mp3");
    copyFixture(directory, "tone.flac");
    copyFixture(directory, "tone.ogg");
    copyFixture(directory, "tone.opus");

    auto libraryResult = Library::open(dbPath);
    MOTE_REQUIRE(libraryResult.has_value());
    auto library = std::move(*libraryResult);
    MOTE_REQUIRE(library.addScanFolder(directory).has_value());

    std::atomic<bool> cancel = false;
    auto result = runLibraryScan(dbPath, cancel, nullptr);
    MOTE_CHECK_EQ(result.error, std::string());
    MOTE_CHECK_EQ(result.scanned, int64_t(5));
    MOTE_CHECK_EQ(result.added, int64_t(5));
    MOTE_CHECK_EQ(result.removed, int64_t(0));
    MOTE_CHECK_EQ(result.errors, int64_t(0));

    auto all = library.listTracks(TrackQuery{}, 0, 10);
    MOTE_REQUIRE(all.has_value());
    MOTE_CHECK_EQ(all->size(), size_t(5));
    MOTE_CHECK_EQ((*all)[0].title, std::string("Sine Wave"));
    MOTE_CHECK_EQ((*all)[0].artist, std::string("Mote Test"));
    auto count = library.countTracks(TrackQuery{});
    MOTE_REQUIRE(count.has_value());
    MOTE_CHECK_EQ(*count, int64_t(5));

    TrackQuery albumQuery;
    albumQuery.kind = TrackListKind::Album;
    albumQuery.value = "Fixtures";
    albumQuery.value2 = "Mote Test";
    auto albumTracks = library.listTracks(albumQuery, 0, 10);
    MOTE_REQUIRE(albumTracks.has_value());
    MOTE_CHECK_EQ(albumTracks->size(), size_t(5));

    TrackQuery search;
    search.kind = TrackListKind::Search;
    search.value = "sine";
    auto searchResult = library.listTracks(search, 0, 10);
    MOTE_REQUIRE(searchResult.has_value());
    MOTE_CHECK_EQ(searchResult->size(), size_t(5));
    search.value = "nothingmatches";
    auto emptySearch = library.listTracks(search, 0, 10);
    MOTE_REQUIRE(emptySearch.has_value());
    MOTE_CHECK(emptySearch->empty());

    auto albums = library.listAlbums(0, 10);
    MOTE_REQUIRE(albums.has_value());
    MOTE_CHECK_EQ(albums->size(), size_t(1));
    MOTE_CHECK_EQ((*albums)[0].name, std::string("Fixtures"));
    MOTE_CHECK_EQ((*albums)[0].trackCount, 5);

    auto artists = library.listArtists(0, 10);
    MOTE_REQUIRE(artists.has_value());
    MOTE_CHECK_EQ(artists->size(), size_t(1));
    MOTE_CHECK_EQ((*artists)[0].name, std::string("Mote Test"));

    auto secondScan = runLibraryScan(dbPath, cancel, nullptr);
    MOTE_CHECK_EQ(secondScan.scanned, int64_t(5));
    MOTE_CHECK_EQ(secondScan.added, int64_t(0));
    MOTE_CHECK_EQ(secondScan.errors, int64_t(0));

    std::filesystem::remove(directory + "/tone.ogg");
    auto thirdScan = runLibraryScan(dbPath, cancel, nullptr);
    MOTE_CHECK_EQ(thirdScan.scanned, int64_t(4));
    MOTE_CHECK_EQ(thirdScan.removed, int64_t(1));
    auto afterDelete = library.countTracks(TrackQuery{});
    MOTE_REQUIRE(afterDelete.has_value());
    MOTE_CHECK_EQ(*afterDelete, int64_t(4));

    std::filesystem::remove_all(directory);
}

MOTE_TEST(library_playlists_favorites_history_settings) {
    const auto directory = tempDir("mote-lib-collections");
    const auto dbPath = directory + "/library.db";
    copyFixture(directory, "tone.flac");
    copyFixture(directory, "tone.mp3");

    auto libraryResult = Library::open(dbPath);
    MOTE_REQUIRE(libraryResult.has_value());
    auto library = std::move(*libraryResult);
    MOTE_REQUIRE(library.addScanFolder(directory).has_value());
    std::atomic<bool> cancel = false;
    auto scan = runLibraryScan(dbPath, cancel, nullptr);
    MOTE_REQUIRE(scan.error.empty());
    MOTE_CHECK_EQ(scan.added, int64_t(2));

    auto tracks = library.listTracks(TrackQuery{}, 0, 10);
    MOTE_REQUIRE(tracks.has_value());
    MOTE_REQUIRE(tracks->size() == 2);
    const auto firstTrack = (*tracks)[0].id;
    const auto secondTrack = (*tracks)[1].id;

    auto playlistId = library.createPlaylist("Late drive");
    MOTE_REQUIRE(playlistId.has_value());
    MOTE_REQUIRE(library.addTrackToPlaylist(*playlistId, firstTrack).has_value());
    MOTE_REQUIRE(library.addTrackToPlaylist(*playlistId, secondTrack).has_value());
    MOTE_REQUIRE(library.addTrackToPlaylist(*playlistId, secondTrack).has_value());
    auto playlists = library.listPlaylists();
    MOTE_REQUIRE(playlists.has_value());
    MOTE_REQUIRE(playlists->size() == 1);
    MOTE_CHECK_EQ((*playlists)[0].name, std::string("Late drive"));
    MOTE_CHECK_EQ((*playlists)[0].trackCount, 2);

    TrackQuery playlistQuery;
    playlistQuery.kind = TrackListKind::Playlist;
    playlistQuery.playlistId = *playlistId;
    auto playlistTracks = library.listTracks(playlistQuery, 0, 10);
    MOTE_REQUIRE(playlistTracks.has_value());
    MOTE_CHECK_EQ(playlistTracks->size(), size_t(2));

    MOTE_REQUIRE(library.removeTrackFromPlaylist(*playlistId, firstTrack).has_value());
    auto afterRemove = library.listTracks(playlistQuery, 0, 10);
    MOTE_REQUIRE(afterRemove.has_value());
    MOTE_CHECK_EQ(afterRemove->size(), size_t(1));

    MOTE_REQUIRE(library.setFavorite(firstTrack, true).has_value());
    auto favorite = library.isFavorite(firstTrack);
    MOTE_REQUIRE(favorite.has_value());
    MOTE_CHECK(*favorite);
    TrackQuery favoritesQuery;
    favoritesQuery.kind = TrackListKind::Favorites;
    auto favorites = library.listTracks(favoritesQuery, 0, 10);
    MOTE_REQUIRE(favorites.has_value());
    MOTE_CHECK_EQ(favorites->size(), size_t(1));
    MOTE_REQUIRE(library.setFavorite(firstTrack, false).has_value());

    auto session = library.beginHistorySession(firstTrack, 1000);
    MOTE_REQUIRE(session.has_value());
    MOTE_REQUIRE(library.updateHistorySession(*session, 2500).has_value());
    TrackQuery historyQuery;
    historyQuery.kind = TrackListKind::History;
    auto history = library.listTracks(historyQuery, 0, 10);
    MOTE_REQUIRE(history.has_value());
    MOTE_CHECK_EQ(history->size(), size_t(1));
    MOTE_CHECK_EQ((*history)[0].id, firstTrack);

    MOTE_REQUIRE(library.setSetting("theme", "dark").has_value());
    auto theme = library.getSetting("theme");
    MOTE_REQUIRE(theme.has_value());
    MOTE_CHECK(theme->has_value());
    MOTE_CHECK_EQ(theme->value(), std::string("dark"));
    auto missing = library.getSetting("no-such-key");
    MOTE_REQUIRE(missing.has_value());
    MOTE_CHECK(!missing->has_value());

    std::filesystem::remove_all(directory);
}

MOTE_TEST(library_queue_shuffle_and_playback_state) {
    const auto directory = tempDir("mote-lib-queue");
    const auto dbPath = directory + "/library.db";
    copyFixture(directory, "tone.flac");
    copyFixture(directory, "tone.mp3");
    copyFixture(directory, "tone.wav");

    auto libraryResult = Library::open(dbPath);
    MOTE_REQUIRE(libraryResult.has_value());
    auto library = std::move(*libraryResult);
    MOTE_REQUIRE(library.addScanFolder(directory).has_value());
    std::atomic<bool> cancel = false;
    auto scan = runLibraryScan(dbPath, cancel, nullptr);
    MOTE_REQUIRE(scan.error.empty());

    TrackQuery query;
    query.kind = TrackListKind::AllTracks;
    auto queued = library.replaceQueue(query);
    MOTE_REQUIRE(queued.has_value());
    MOTE_CHECK_EQ(*queued, int64_t(3));
    auto queueCount = library.queueTrackCount();
    MOTE_REQUIRE(queueCount.has_value());
    MOTE_CHECK_EQ(*queueCount, int64_t(3));

    auto first = library.queueItemAt(0);
    auto last = library.queueItemAt(2);
    MOTE_REQUIRE(first.has_value() && first->has_value());
    MOTE_REQUIRE(last.has_value() && last->has_value());
    const auto firstId = (*first)->trackId;
    const auto lastId = (*last)->trackId;
    MOTE_CHECK(firstId != lastId);

    auto newIndex = library.shuffleQueue(0);
    MOTE_REQUIRE(newIndex.has_value());
    MOTE_CHECK(*newIndex >= 0 && *newIndex < 3);
    auto shuffledCurrent = library.queueItemAt(*newIndex);
    MOTE_REQUIRE(shuffledCurrent.has_value() && shuffledCurrent->has_value());
    MOTE_CHECK_EQ((*shuffledCurrent)->trackId, firstId);

    auto items = library.listQueue(0, 10);
    MOTE_REQUIRE(items.has_value());
    MOTE_CHECK_EQ(items->size(), size_t(3));
    for (int64_t i = 0; i < 3; ++i) {
        MOTE_CHECK_EQ((*items)[static_cast<size_t>(i)].position, i);
    }

    Library::PlaybackState state;
    state.queueIndex = 2;
    state.positionMs = 1234;
    MOTE_REQUIRE(library.savePlaybackState(state).has_value());
    auto loaded = library.loadPlaybackState();
    MOTE_REQUIRE(loaded.has_value());
    MOTE_CHECK_EQ(loaded->queueIndex, int64_t(2));
    MOTE_CHECK_EQ(loaded->positionMs, int64_t(1234));

    std::filesystem::remove_all(directory);
}

MOTE_TEST(library_serializes_concurrent_access) {
    const auto directory = tempDir("mote-lib-concurrent");
    const auto dbPath = directory + "/library.db";
    auto opened = Library::open(dbPath);
    MOTE_REQUIRE(opened.has_value());
    auto library = std::move(*opened);

    std::atomic<bool> failed = false;
    std::vector<std::thread> workers;
    for (int worker = 0; worker < 4; ++worker) {
        workers.emplace_back([&library, &failed, worker]() {
            for (int iteration = 0; iteration < 40; ++iteration) {
                const auto key =
                    "concurrent_key_" + std::to_string(worker) + "_" + std::to_string(iteration);
                const auto value =
                    "value_" + std::to_string(worker) + "_" + std::to_string(iteration);
                if (!library.setSetting(key, value).has_value()) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
                auto stored = library.getSetting(key);
                if (!stored.has_value() || !stored->has_value() || **stored != value) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
                auto tracks = library.listTracks(TrackQuery{}, 0, 10);
                if (!tracks.has_value()) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
                auto count = library.countTracks(TrackQuery{});
                if (!count.has_value()) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    MOTE_CHECK(!failed.load(std::memory_order_relaxed));

    auto finalValue = library.getSetting("concurrent_key_3_39");
    MOTE_REQUIRE(finalValue.has_value());
    MOTE_REQUIRE(finalValue->has_value());
    MOTE_CHECK_EQ(**finalValue, std::string("value_3_39"));
    std::filesystem::remove_all(directory);
}

MOTE_TEST(library_rejects_newer_schema_version) {
    const auto directory = tempDir("mote-lib-schema");
    const auto dbPath = directory + "/library.db";

    {
        sqlite3* raw = nullptr;
        MOTE_REQUIRE(sqlite3_open(dbPath.c_str(), &raw) == SQLITE_OK);
        MOTE_CHECK_EQ(
            sqlite3_exec(raw, "PRAGMA user_version = 999;", nullptr, nullptr, nullptr),
            SQLITE_OK
        );
        sqlite3_close(raw);
    }

    auto opened = Library::open(dbPath);
    MOTE_REQUIRE(!opened.has_value());
    MOTE_CHECK(opened.error().message.find("newer") != std::string::npos);

    sqlite3* raw = nullptr;
    MOTE_REQUIRE(sqlite3_open(dbPath.c_str(), &raw) == SQLITE_OK);
    sqlite3_stmt* statement = nullptr;
    MOTE_REQUIRE(
        sqlite3_prepare_v2(raw, "PRAGMA user_version;", -1, &statement, nullptr) == SQLITE_OK
    );
    MOTE_REQUIRE(sqlite3_step(statement) == SQLITE_ROW);
    MOTE_CHECK_EQ(sqlite3_column_int(statement, 0), 999);
    sqlite3_finalize(statement);
    sqlite3_close(raw);

    std::filesystem::remove_all(directory);
}
