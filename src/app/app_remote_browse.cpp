#include "app/app.hpp"

#include "core/clock.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace mote {

#if defined(MOTE_HAVE_CURL)

namespace {

template <typename T, typename Matcher>
void appendUnique(std::vector<T>& destination, std::vector<T> source, Matcher matcher) {
    for (auto& item : source) {
        const auto existing = std::find_if(
            destination.begin(),
            destination.end(),
            [&item, &matcher](const T& current) { return matcher(current, item); }
        );
        if (existing == destination.end()) {
            destination.push_back(std::move(item));
        }
    }
}

}

bool App::isRemoteLiked(const std::string& videoId) const {
    return std::find(remoteLikedIds.begin(), remoteLikedIds.end(), videoId) != remoteLikedIds.end();
}

void App::clearRemoteTracks() {
    remoteTrackRows.clear();
    remoteTrackSummaries.clear();
    viewTotal = 0;
}

void App::applyRemoteTracks(std::vector<RemoteTrack> tracks) {
    remoteTrackRows = std::move(tracks);
    remoteTrackSummaries.clear();
    remoteTrackSummaries.reserve(remoteTrackRows.size());
    int64_t index = 0;
    for (const auto& track : remoteTrackRows) {
        TrackSummary row;
        row.id = -1 - index;
        row.title = track.title;
        row.artist = track.artist;
        row.album = track.album;
        row.durationMs = track.durationMs;
        row.favorite = isRemoteLiked(track.id);
        remoteTrackSummaries.push_back(std::move(row));
        ++index;
    }
    remoteListActive = true;
    viewTotal = static_cast<int64_t>(remoteTrackSummaries.size());
    selectedIndex = 0;
    contentScroll = 0.0f;
    contentScrollTarget = 0.0f;
}

void App::appendRemoteTracks(std::vector<RemoteTrack> tracks) {
    for (auto& track : tracks) {
        const auto index = static_cast<int64_t>(remoteTrackRows.size());
        TrackSummary row;
        row.id = -1 - index;
        row.title = track.title;
        row.artist = track.artist;
        row.album = track.album;
        row.durationMs = track.durationMs;
        row.favorite = isRemoteLiked(track.id);
        remoteTrackRows.push_back(std::move(track));
        remoteTrackSummaries.push_back(std::move(row));
    }
    remoteListActive = true;
    viewTotal = static_cast<int64_t>(remoteTrackSummaries.size());
}

void App::syncRemoteRowLikes() {
    if (remoteTrackRows.size() != remoteTrackSummaries.size()) {
        return;
    }
    for (size_t index = 0; index < remoteTrackRows.size(); ++index) {
        remoteTrackSummaries[index].favorite = isRemoteLiked(remoteTrackRows[index].id);
    }
}

bool App::currentListIsRemote() const {
    if (!accountSignedIn) {
        return false;
    }
    if (view == View::Search) {
        return !searchQuery.empty();
    }
    if (view == View::Liked) {
        return true;
    }
    if (view == View::Albums) {
        return albumSourceRemote;
    }
    if (view == View::Artists) {
        return artistSourceRemote;
    }
    if (view == View::PlaylistDetail || view == View::AlbumDetail || view == View::ArtistDetail) {
        return detailRemoteKind != RemoteDetailKind::None;
    }
    return false;
}

void App::clearRemoteSearchResults() {
    clearRemoteTracks();
    remoteSearchAlbums.clear();
    remoteSearchArtists.clear();
    remoteSearchPlaylists.clear();
    remoteSearchContinuation.clear();
}

void App::setRemoteSearchFilter(RemoteSearchFilter filter) {
    if (remoteSearchFilter == filter) {
        return;
    }
    remoteSearchFilter = filter;
    if (!accountSignedIn || view != View::Search) {
        dirty = true;
        return;
    }
    if (searchQuery.empty()) {
        ++remoteSearchGeneration;
        remoteSearchScheduled = false;
        remoteLoading = false;
        remoteError.clear();
        clearRemoteSearchResults();
        selectedIndex = 0;
        contentScroll = 0.0f;
        contentScrollTarget = 0.0f;
        dirty = true;
        return;
    }
    scheduleRemoteSearch();
}

void App::scheduleRemoteSearch() {
    if (!accountSignedIn) {
        return;
    }
    ++remoteSearchGeneration;
    remoteSearchScheduled = !searchQuery.empty();
    remoteSearchDueMs = monotonicMs() + 300;
    remoteError.clear();
    clearRemoteSearchResults();
    remoteListActive = remoteSearchFilter == RemoteSearchFilter::Songs;
    remoteLoading = remoteSearchScheduled;
    selectedIndex = 0;
    contentScroll = 0.0f;
    contentScrollTarget = 0.0f;
    activeQuery = queryForCurrentView();
}

__unsafe void App::serviceRemoteSearch() {
    if (!remoteSearchScheduled || !remoteAccount || !accountSignedIn) {
        return;
    }
    if (monotonicMs() < remoteSearchDueMs) {
        return;
    }
    remoteSearchScheduled = false;
    if (searchQuery.empty() || view != View::Search) {
        remoteLoading = false;
        dirty = true;
        return;
    }
    const auto query = searchQuery;
    const auto filter = remoteSearchFilter;
    const auto generation = remoteSearchGeneration;
    remoteLoading = true;
    remoteError.clear();
    worker.post([this, query, filter, generation]() {
        auto result =
            remoteAccount->search(RemoteAccountDeps{*library, *remoteCredentials}, query, filter);
        postToMain([this, query, filter, generation, result = std::move(result)]() {
            if (generation != remoteSearchGeneration || view != View::Search ||
                searchQuery != query || remoteSearchFilter != filter) {
                return;
            }
            remoteLoading = false;
            if (!result.has_value()) {
                clearRemoteSearchResults();
                remoteListActive = false;
                remoteError = result.error().message;
                dirty = true;
                return;
            }
            remoteError.clear();
            remoteSearchContinuation = result->continuation;
            switch (filter) {
            case RemoteSearchFilter::Songs:
                applyRemoteTracks(std::move(result->tracks));
                break;
            case RemoteSearchFilter::Albums:
                clearRemoteTracks();
                remoteListActive = false;
                remoteSearchAlbums = std::move(result->albums);
                break;
            case RemoteSearchFilter::Artists:
                clearRemoteTracks();
                remoteListActive = false;
                remoteSearchArtists = std::move(result->artists);
                break;
            case RemoteSearchFilter::Playlists:
                clearRemoteTracks();
                remoteListActive = false;
                remoteSearchPlaylists = std::move(result->playlists);
                break;
            }
            dirty = true;
        });
    });
    dirty = true;
}

__unsafe void App::loadMoreRemoteSearch() {
    if (!remoteAccount || !accountSignedIn || remoteLoading || remoteSearchScheduled ||
        remoteSearchContinuation.empty() || searchQuery.empty() || view != View::Search) {
        return;
    }
    const auto query = searchQuery;
    const auto filter = remoteSearchFilter;
    const auto token = remoteSearchContinuation;
    const auto generation = remoteSearchGeneration;
    remoteLoading = true;
    dirty = true;
    worker.post([this, query, filter, token, generation]() {
        auto result =
            remoteAccount
                ->search(RemoteAccountDeps{*library, *remoteCredentials}, query, filter, token);
        postToMain([this, query, filter, generation, result = std::move(result)]() {
            if (generation != remoteSearchGeneration || view != View::Search ||
                searchQuery != query || remoteSearchFilter != filter) {
                return;
            }
            remoteLoading = false;
            if (!result.has_value()) {
                showStatus("Load more failed: " + result.error().message, 5000);
                dirty = true;
                return;
            }
            remoteSearchContinuation = result->continuation;
            switch (filter) {
            case RemoteSearchFilter::Songs:
                appendRemoteTracks(std::move(result->tracks));
                break;
            case RemoteSearchFilter::Albums:
                appendUnique(
                    remoteSearchAlbums,
                    std::move(result->albums),
                    [](const RemoteAlbum& left, const RemoteAlbum& right) {
                        return left.browseId == right.browseId;
                    }
                );
                break;
            case RemoteSearchFilter::Artists:
                appendUnique(
                    remoteSearchArtists,
                    std::move(result->artists),
                    [](const RemoteArtist& left, const RemoteArtist& right) {
                        return left.browseId == right.browseId;
                    }
                );
                break;
            case RemoteSearchFilter::Playlists:
                appendUnique(
                    remoteSearchPlaylists,
                    std::move(result->playlists),
                    [](const RemotePlaylist& left, const RemotePlaylist& right) {
                        return left.id == right.id;
                    }
                );
                break;
            }
            dirty = true;
        });
    });
}

__unsafe void App::refreshRemoteLiked() {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    const auto generation = ++remoteLikedGeneration;
    if (view == View::Liked) {
        remoteLoading = true;
        remoteError.clear();
    }
    worker.post([this, generation]() {
        auto result =
            remoteAccount->likedTracks(RemoteAccountDeps{*library, *remoteCredentials}, 100);
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remoteLikedGeneration || !accountSignedIn) {
                return;
            }
            if (result.has_value()) {
                remoteLikedTracks = result->tracks;
                remoteLikedIds.clear();
                remoteLikedIds.reserve(remoteLikedTracks.size());
                for (const auto& track : remoteLikedTracks) {
                    remoteLikedIds.push_back(track.id);
                }
                if (view == View::Liked) {
                    applyRemoteTracks(remoteLikedTracks);
                    remoteLoading = false;
                    remoteError.clear();
                } else {
                    syncRemoteRowLikes();
                    if (!currentRemoteId.empty()) {
                        currentRemoteLiked = isRemoteLiked(currentRemoteId);
                    }
                }
            } else if (view == View::Liked) {
                remoteLoading = false;
                remoteError = result.error().message;
            }
            dirty = true;
        });
    });
}

__unsafe void App::refreshRemotePlaylists() {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    const auto generation = ++remotePlaylistGeneration;
    worker.post([this, generation]() {
        auto result = remoteAccount->playlists(RemoteAccountDeps{*library, *remoteCredentials});
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remotePlaylistGeneration || !accountSignedIn) {
                return;
            }
            if (result.has_value()) {
                remotePlaylists = result->playlists;
            }
            dirty = true;
        });
    });
}

void App::refreshRemoteLibrary() {
    refreshRemoteLiked();
    refreshRemotePlaylists();
}

__unsafe void App::refreshRemoteSavedAlbums() {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    const auto generation = ++remoteAlbumGeneration;
    remoteAlbumsLoading = true;
    remoteAlbumsError.clear();
    worker.post([this, generation]() {
        auto result = remoteAccount->libraryAlbums(RemoteAccountDeps{*library, *remoteCredentials});
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remoteAlbumGeneration || !accountSignedIn) {
                return;
            }
            remoteAlbumsLoading = false;
            if (result.has_value()) {
                remoteSavedAlbums = std::move(result->albums);
                remoteSavedAlbumContinuation = result->continuation;
                remoteAlbumsError.clear();
            } else {
                remoteSavedAlbums.clear();
                remoteSavedAlbumContinuation.clear();
                remoteAlbumsError = result.error().message;
            }
            dirty = true;
        });
    });
    dirty = true;
}

__unsafe void App::loadMoreRemoteSavedAlbums() {
    if (!remoteAccount || !accountSignedIn || remoteAlbumsLoading ||
        remoteSavedAlbumContinuation.empty()) {
        return;
    }
    const auto token = remoteSavedAlbumContinuation;
    const auto generation = ++remoteAlbumGeneration;
    remoteAlbumsLoading = true;
    worker.post([this, token, generation]() {
        auto result =
            remoteAccount->libraryAlbums(RemoteAccountDeps{*library, *remoteCredentials}, token);
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remoteAlbumGeneration || !accountSignedIn) {
                return;
            }
            remoteAlbumsLoading = false;
            if (!result.has_value()) {
                showStatus("Load more failed: " + result.error().message, 5000);
                dirty = true;
                return;
            }
            remoteSavedAlbumContinuation = result->continuation;
            appendUnique(
                remoteSavedAlbums,
                std::move(result->albums),
                [](const RemoteAlbum& left, const RemoteAlbum& right) {
                    return left.browseId == right.browseId;
                }
            );
            dirty = true;
        });
    });
    dirty = true;
}

__unsafe void App::refreshRemoteSavedArtists() {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    const auto generation = ++remoteArtistGeneration;
    remoteArtistsLoading = true;
    remoteArtistsError.clear();
    worker.post([this, generation]() {
        auto result =
            remoteAccount->libraryArtists(RemoteAccountDeps{*library, *remoteCredentials});
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remoteArtistGeneration || !accountSignedIn) {
                return;
            }
            remoteArtistsLoading = false;
            if (result.has_value()) {
                remoteSavedArtists = std::move(result->artists);
                remoteSavedArtistContinuation = result->continuation;
                remoteArtistsError.clear();
            } else {
                remoteSavedArtists.clear();
                remoteSavedArtistContinuation.clear();
                remoteArtistsError = result.error().message;
            }
            dirty = true;
        });
    });
    dirty = true;
}

__unsafe void App::loadMoreRemoteSavedArtists() {
    if (!remoteAccount || !accountSignedIn || remoteArtistsLoading ||
        remoteSavedArtistContinuation.empty()) {
        return;
    }
    const auto token = remoteSavedArtistContinuation;
    const auto generation = ++remoteArtistGeneration;
    remoteArtistsLoading = true;
    worker.post([this, token, generation]() {
        auto result =
            remoteAccount->libraryArtists(RemoteAccountDeps{*library, *remoteCredentials}, token);
        postToMain([this, generation, result = std::move(result)]() {
            if (generation != remoteArtistGeneration || !accountSignedIn) {
                return;
            }
            remoteArtistsLoading = false;
            if (!result.has_value()) {
                showStatus("Load more failed: " + result.error().message, 5000);
                dirty = true;
                return;
            }
            remoteSavedArtistContinuation = result->continuation;
            appendUnique(
                remoteSavedArtists,
                std::move(result->artists),
                [](const RemoteArtist& left, const RemoteArtist& right) {
                    return left.browseId == right.browseId;
                }
            );
            dirty = true;
        });
    });
    dirty = true;
}

void App::setAlbumSourceRemote(bool remote) {
    if (albumSourceRemote == remote) {
        return;
    }
    albumSourceRemote = remote;
    if (view == View::Albums) {
        refreshCurrentView();
    } else {
        dirty = true;
    }
}

void App::setArtistSourceRemote(bool remote) {
    if (artistSourceRemote == remote) {
        return;
    }
    artistSourceRemote = remote;
    if (view == View::Artists) {
        refreshCurrentView();
    } else {
        dirty = true;
    }
}

__unsafe void App::refreshRemoteDetail() {
    if (!remoteAccount || !accountSignedIn || detailRemoteKind == RemoteDetailKind::None) {
        return;
    }
    const auto kind = detailRemoteKind;
    const auto target = detailValue;
    const auto generation = ++remoteViewGeneration;
    remoteLoading = true;
    remoteError.clear();
    remoteDetailContinuation.clear();
    clearRemoteTracks();
    remoteListActive = true;
    worker.post([this, kind, target, generation]() {
        Outcome<RemotePage> result = failure("invalid detail request");
        const auto deps = RemoteAccountDeps{*library, *remoteCredentials};
        switch (kind) {
        case RemoteDetailKind::Playlist:
            result = remoteAccount->playlistTracks(deps, target, 200);
            break;
        case RemoteDetailKind::Album:
            result = remoteAccount->albumTracks(deps, target);
            break;
        case RemoteDetailKind::Artist:
            result = remoteAccount->artistTracks(deps, target);
            break;
        case RemoteDetailKind::None:
            break;
        }
        postToMain([this, kind, target, generation, result = std::move(result)]() {
            if (generation != remoteViewGeneration || detailRemoteKind != kind ||
                detailValue != target || !accountSignedIn) {
                return;
            }
            remoteLoading = false;
            if (!result.has_value()) {
                clearRemoteTracks();
                remoteDetailContinuation.clear();
                remoteError = result.error().message;
                dirty = true;
                return;
            }
            auto tracks = std::move(result->tracks);
            if (kind == RemoteDetailKind::Album) {
                for (auto& track : tracks) {
                    if (track.album.empty()) {
                        track.album = detailTitle;
                    }
                }
            }
            if (kind == RemoteDetailKind::Artist) {
                for (auto& track : tracks) {
                    if (track.artist.empty()) {
                        track.artist = detailTitle;
                    }
                }
            }
            applyRemoteTracks(std::move(tracks));
            remoteDetailContinuation =
                kind == RemoteDetailKind::Playlist ? result->continuation : std::string();
            remoteError.clear();
            dirty = true;
        });
    });
    dirty = true;
}

__unsafe void App::loadMoreRemoteDetail() {
    if (!remoteAccount || !accountSignedIn || remoteLoading ||
        detailRemoteKind != RemoteDetailKind::Playlist || remoteDetailContinuation.empty()) {
        return;
    }
    const auto kind = detailRemoteKind;
    const auto playlistId = detailValue;
    const auto token = remoteDetailContinuation;
    const auto generation = ++remoteViewGeneration;
    remoteLoading = true;
    worker.post([this, kind, playlistId, token, generation]() {
        auto result = remoteAccount->playlistTracks(
            RemoteAccountDeps{*library, *remoteCredentials},
            playlistId,
            200,
            token
        );
        postToMain([this, kind, playlistId, generation, result = std::move(result)]() {
            if (generation != remoteViewGeneration || detailRemoteKind != kind ||
                detailValue != playlistId || !accountSignedIn) {
                return;
            }
            remoteLoading = false;
            if (!result.has_value()) {
                showStatus("Load more failed: " + result.error().message, 5000);
                dirty = true;
                return;
            }
            appendRemoteTracks(std::move(result->tracks));
            remoteDetailContinuation = result->continuation;
            dirty = true;
        });
    });
    dirty = true;
}

void App::openRemotePlaylist(std::string playlistId, std::string playlistTitle) {
    detailRemoteKind = RemoteDetailKind::Playlist;
    detailRemotePlaylistId.clear();
    detailValue = std::move(playlistId);
    detailTitle = std::move(playlistTitle);
    detailSubtitle = "YouTube Music playlist";
    if (view == View::PlaylistDetail) {
        refreshCurrentView();
    } else {
        setView(View::PlaylistDetail);
    }
}

void App::openRemoteAlbum(
    std::string browseId,
    std::string playlistId,
    std::string title,
    std::string artist
) {
    detailRemoteKind = RemoteDetailKind::Album;
    detailRemotePlaylistId = std::move(playlistId);
    detailValue = std::move(browseId);
    detailTitle = std::move(title);
    detailSubtitle = artist.empty() ? "YouTube Music album" : "YouTube Music album · " + artist;
    if (view == View::AlbumDetail) {
        refreshCurrentView();
    } else {
        setView(View::AlbumDetail);
    }
}

void App::openRemoteArtist(std::string browseId, std::string name) {
    detailRemoteKind = RemoteDetailKind::Artist;
    detailRemotePlaylistId.clear();
    detailValue = std::move(browseId);
    detailTitle = std::move(name);
    detailSubtitle = "YouTube Music artist";
    if (view == View::ArtistDetail) {
        refreshCurrentView();
    } else {
        setView(View::ArtistDetail);
    }
}

#endif

}
