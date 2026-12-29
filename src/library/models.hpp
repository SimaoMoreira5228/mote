#pragma once

#include <cstdint>
#include <string>

namespace mote {

using TrackId = int64_t;
using PlaylistId = int64_t;

struct TrackSummary {
    TrackId id = 0;
    std::string title;
    std::string artist;
    std::string album;
    std::string artworkHash;
    int64_t durationMs = 0;
    bool favorite = false;
};

struct Track {
    TrackId id = 0;
    std::string path;
    std::string format;
    std::string title;
    std::string artist;
    std::string album;
    std::string albumArtist;
    std::string genre;
    std::string artworkHash;
    int trackNo = 0;
    int discNo = 0;
    int year = 0;
    int64_t durationMs = 0;
    int sampleRate = 0;
    int channels = 0;
    int bitrateKbps = 0;
    int64_t fileSize = 0;
    int64_t mtimeNs = 0;
};

struct AlbumSummary {
    std::string name;
    std::string artist;
    std::string artworkHash;
    int trackCount = 0;
    int64_t durationMs = 0;
};

struct ArtistSummary {
    std::string name;
    int trackCount = 0;
    int albumCount = 0;
};

struct Playlist {
    PlaylistId id = 0;
    std::string name;
    int trackCount = 0;
};

struct HistoryEntry {
    TrackSummary track;
    int64_t playedAtMs = 0;
    int64_t listenedMs = 0;
};

enum class TrackListKind {
    AllTracks,
    Album,
    Artist,
    Playlist,
    Favorites,
    History,
    Search,
};

struct TrackQuery {
    TrackListKind kind = TrackListKind::AllTracks;
    PlaylistId playlistId = 0;
    std::string value;
    std::string value2;
};

struct QueueItem {
    int64_t position = 0;
    TrackId trackId = 0;
    std::string title;
    std::string artist;
    std::string album;
    std::string artworkHash;
    int64_t durationMs = 0;
};

enum class RepeatMode {
    Off,
    All,
    One,
};

}
