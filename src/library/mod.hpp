#pragma once

#include "core/outcome.hpp"
#include "library/database.hpp"
#include "library/models.hpp"
#include "media/metadata.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

class Library {
  public:
    static Outcome<Library> open(const std::string& path);

    Library(Library&& other) noexcept = default;
    Library& operator=(Library&& other) noexcept = delete;
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    Database& database() MOTE_LIFETIMEBOUND;
    const Database& database() const MOTE_LIFETIMEBOUND;

    struct FileStamp {
        bool found = false;
        int64_t fileSize = 0;
        int64_t mtimeNs = 0;
    };

    int beginScanGeneration();
    FileStamp trackFileStamp(std::string_view path);
    Outcome<void> markTrackScanned(std::string_view path, int scanGen);
    Outcome<bool> upsertTrack(const Track& track, const ArtworkData& artwork, int scanGen);
    Outcome<int64_t> pruneUnscanned(int scanGen);

    Outcome<std::vector<TrackSummary>>
    listTracks(const TrackQuery& query, int64_t offset, int limit);
    Outcome<int64_t> countTracks(const TrackQuery& query);
    Outcome<Track> getTrack(TrackId id);
    Outcome<std::vector<AlbumSummary>> listAlbums(int64_t offset, int limit);
    Outcome<int64_t> countAlbums();
    Outcome<std::vector<ArtistSummary>> listArtists(int64_t offset, int limit);
    Outcome<int64_t> countArtists();
    Outcome<std::vector<uint8_t>> getArtwork(std::string_view hash);

    Outcome<void> setFavorite(TrackId trackId, bool favorite);
    Outcome<bool> isFavorite(TrackId trackId);

    Outcome<std::vector<Playlist>> listPlaylists();
    Outcome<PlaylistId> createPlaylist(std::string_view name);
    Outcome<void> deletePlaylist(PlaylistId id);
    Outcome<void> renamePlaylist(PlaylistId id, std::string_view name);
    Outcome<void> addTrackToPlaylist(PlaylistId id, TrackId trackId);
    Outcome<void> removeTrackFromPlaylist(PlaylistId id, TrackId trackId);

    Outcome<int64_t> beginHistorySession(TrackId trackId, int64_t playedAtMs);
    Outcome<void> updateHistorySession(int64_t sessionId, int64_t listenedMs);

    Outcome<std::optional<std::string>> getSetting(std::string_view key);
    Outcome<void> setSetting(std::string_view key, std::string_view value);

    Outcome<std::vector<std::string>> listScanFolders();
    Outcome<void> addScanFolder(std::string_view path);
    Outcome<void> removeScanFolder(std::string_view path);

    Outcome<int64_t> replaceQueue(const TrackQuery& query);
    Outcome<int64_t> queueTrackCount();
    Outcome<std::optional<QueueItem>> queueItemAt(int64_t index);
    Outcome<std::vector<QueueItem>> listQueue(int64_t offset, int limit);
    Outcome<void> clearQueue();
    Outcome<int64_t> shuffleQueue(int64_t currentIndex);

    struct PlaybackState {
        int64_t queueIndex = 0;
        int64_t positionMs = 0;
    };

    Outcome<void> savePlaybackState(const PlaybackState& state);
    Outcome<PlaybackState> loadPlaybackState();

  private:
    explicit Library(Database&& database);

    Outcome<int64_t> ensureArtwork(const ArtworkData& artwork);

    Database db;
};

}
