#include "app/mod.hpp"

#include "core/clock.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace mote {

#if defined(MOTE_HAVE_CURL)

namespace {

std::string trimmedCopy(const std::string& value) {
    size_t start = 0;
    while (start < value.size() && (value[start] == ' ' || value[start] == '\t')) {
        ++start;
    }
    size_t end = value.size();
    while (end > start && (value[end - 1] == ' ' || value[end - 1] == '\t')) {
        --end;
    }
    return value.substr(start, end - start);
}

}

void App::syncRemoteOperations() {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    worker.post([this]() {
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this, operations = std::move(operations)]() {
            if (!accountSignedIn) {
                return;
            }
            remoteOperations = std::move(operations);
            dirty = true;
        });
    });
}

void App::pushPendingRemoteOperation(std::string kind, std::string targetId, std::string payload) {
    RemoteOperationStatus pending;
    pending.kind = std::move(kind);
    pending.targetId = std::move(targetId);
    pending.payload = std::move(payload);
    pending.state = "pending";
    pending.createdAtMs = unixMsNow();
    std::vector<RemoteOperationStatus> next;
    next.reserve(remoteOperations.size() + 1);
    next.push_back(std::move(pending));
    for (auto& operation : remoteOperations) {
        next.push_back(std::move(operation));
    }
    if (next.size() > 20) {
        next.resize(20);
    }
    remoteOperations = std::move(next);
    dirty = true;
}

bool App::isRemoteAlbumSaved(const std::string& playlistId) const {
    if (playlistId.empty()) {
        return false;
    }
    return std::any_of(
        remoteSavedAlbums.begin(),
        remoteSavedAlbums.end(),
        [&playlistId](const RemoteAlbum& album) { return album.playlistId == playlistId; }
    );
}

bool App::isRemoteArtistSubscribed(const std::string& channelId) const {
    if (channelId.empty()) {
        return false;
    }
    return std::any_of(
        remoteSavedArtists.begin(),
        remoteSavedArtists.end(),
        [&channelId](const RemoteArtist& artist) { return artist.browseId == channelId; }
    );
}

__unsafe void App::setRemoteAlbumSaved(const std::string& playlistId, bool saved) {
    if (!remoteAccount || !accountSignedIn || playlistId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    const auto target = playlistId;
    const bool saving = saved;
    showStatus(saving ? "Saving album to library..." : "Removing album from library...", 1500);
    pushPendingRemoteOperation("library", target, saving ? "1" : "0");
    worker.post([this, target, saving]() {
        auto result = remoteAccount->setLibraryItemSaved(
            RemoteAccountDeps{*library, *remoteCredentials},
            target,
            saving
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain(
            [this, saving, result = std::move(result), operations = std::move(operations)]() {
                if (!accountSignedIn) {
                    return;
                }
                remoteOperations = std::move(operations);
                if (!result.has_value()) {
                    showStatus("Library update failed: " + result.error().message, 6000);
                    dirty = true;
                    return;
                }
                if (view == View::Albums && albumSourceRemote) {
                    refreshCurrentView();
                } else {
                    refreshRemoteSavedAlbums();
                }
                showStatus(saving ? "Saved album to library" : "Removed album from library", 3000);
                dirty = true;
            }
        );
    });
}

__unsafe void App::setRemoteArtistSubscribed(const std::string& channelId, bool subscribed) {
    if (!remoteAccount || !accountSignedIn || channelId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    const auto target = channelId;
    const bool subscribing = subscribed;
    showStatus(subscribing ? "Subscribing to artist..." : "Unsubscribing from artist...", 1500);
    pushPendingRemoteOperation("subscription", target, subscribing ? "1" : "0");
    worker.post([this, target, subscribing]() {
        auto result = remoteAccount->setArtistSubscribed(
            RemoteAccountDeps{*library, *remoteCredentials},
            target,
            subscribing
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain(
            [this, subscribing, result = std::move(result), operations = std::move(operations)]() {
                if (!accountSignedIn) {
                    return;
                }
                remoteOperations = std::move(operations);
                if (!result.has_value()) {
                    showStatus("Subscription update failed: " + result.error().message, 6000);
                    dirty = true;
                    return;
                }
                if (view == View::Artists && artistSourceRemote) {
                    refreshCurrentView();
                } else {
                    refreshRemoteSavedArtists();
                }
                showStatus(subscribing ? "Subscribed to artist" : "Unsubscribed from artist", 3000);
                dirty = true;
            }
        );
    });
}

void App::openCreatePlaylistModal() {
    remoteModal = RemoteModalKind::CreatePlaylist;
    remotePlaylistTitleInput.clear();
    remoteModalTrackId.clear();
    remoteModalTrackTitle.clear();
    remoteModalPlaylistId.clear();
    remoteModalPlaylistTitle.clear();
    remoteModalError.clear();
    remoteModalBusy = false;
    remoteModalScroll = 0.0f;
    settingsField = SettingsTextField::None;
    searchFocused = false;
    dirty = true;
}

void App::openAddToPlaylistModal(std::string trackId, std::string trackTitle) {
    if (!accountSignedIn || trackId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    remoteModal = RemoteModalKind::AddToPlaylist;
    remoteModalTrackId = std::move(trackId);
    remoteModalTrackTitle = std::move(trackTitle);
    remoteModalError.clear();
    remoteModalBusy = false;
    remoteModalScroll = 0.0f;
    settingsField = SettingsTextField::None;
    searchFocused = false;
    refreshRemotePlaylists();
    dirty = true;
}

void App::openDeletePlaylistModal(std::string playlistId, std::string playlistTitle) {
    if (!accountSignedIn || playlistId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    remoteModal = RemoteModalKind::DeletePlaylist;
    remoteModalPlaylistId = std::move(playlistId);
    remoteModalPlaylistTitle = std::move(playlistTitle);
    remoteModalError.clear();
    remoteModalBusy = false;
    remoteModalScroll = 0.0f;
    settingsField = SettingsTextField::None;
    searchFocused = false;
    dirty = true;
}

void App::closeRemoteModal() {
    remoteModal = RemoteModalKind::None;
    remotePlaylistTitleInput.clear();
    remoteModalTrackId.clear();
    remoteModalTrackTitle.clear();
    remoteModalPlaylistId.clear();
    remoteModalPlaylistTitle.clear();
    remoteModalError.clear();
    remoteModalBusy = false;
    remoteModalScroll = 0.0f;
    dirty = true;
}

void App::submitRemoteModal() {
    if (remoteModalBusy) {
        return;
    }
    if (remoteModal == RemoteModalKind::CreatePlaylist) {
        if (trimmedCopy(remotePlaylistTitleInput).empty()) {
            remoteModalError = "Enter a playlist name.";
            dirty = true;
            return;
        }
        if (remoteEditEnabled) {
            submitCreateRemotePlaylist();
        } else {
            createLocalPlaylistFromModal();
        }
        return;
    }
    if (remoteModal == RemoteModalKind::DeletePlaylist) {
        submitDeleteRemotePlaylist();
    }
}

__unsafe void App::createLocalPlaylistFromModal() {
    if (!library) {
        return;
    }
    auto name = trimmedCopy(remotePlaylistTitleInput);
    if (name.empty()) {
        name = "Playlist " + std::to_string(playlists.size() + 1);
    }
    auto created = library->createPlaylist(name);
    if (!created.has_value()) {
        remoteModalError = created.error().message;
        dirty = true;
        return;
    }
    const auto playlistId = *created;
    closeRemoteModal();
    refreshPlaylists();
    openPlaylist(playlistId);
    showStatus("Created playlist", 3000);
}

__unsafe void App::submitCreateRemotePlaylist() {
    if (!remoteAccount || !accountSignedIn || remoteModalBusy) {
        return;
    }
    if (!remoteEditEnabled) {
        remoteModalError = "Turn on Allow changes to YouTube Music in Settings first.";
        dirty = true;
        return;
    }
    const auto title = trimmedCopy(remotePlaylistTitleInput);
    if (title.empty()) {
        remoteModalError = "Enter a playlist name.";
        dirty = true;
        return;
    }
    remoteModalBusy = true;
    remoteModalError.clear();
    pushPendingRemoteOperation("playlist_create", {}, title);
    worker.post([this, title]() {
        auto result =
            remoteAccount->createPlaylist(RemoteAccountDeps{*library, *remoteCredentials}, title);
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this, title, result = std::move(result), operations = std::move(operations)]() {
            remoteModalBusy = false;
            remoteOperations = std::move(operations);
            if (!result.has_value()) {
                closeRemoteModal();
                showStatus("Create playlist failed: " + result.error().message, 6000);
                dirty = true;
                return;
            }
            const auto playlistId = *result;
            closeRemoteModal();
            refreshRemotePlaylists();
            openRemotePlaylist(playlistId, title);
            showStatus("Created YouTube Music playlist", 3000);
            dirty = true;
        });
    });
}

__unsafe void App::submitDeleteRemotePlaylist() {
    if (!remoteAccount || !accountSignedIn || remoteModalBusy || remoteModalPlaylistId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        remoteModalError = "Turn on Allow changes to YouTube Music in Settings first.";
        dirty = true;
        return;
    }
    const auto playlistId = remoteModalPlaylistId;
    const auto playlistTitle = remoteModalPlaylistTitle;
    remoteModalBusy = true;
    remoteModalError.clear();
    pushPendingRemoteOperation("playlist_delete", playlistId, {});
    worker.post([this, playlistId, playlistTitle]() {
        auto result = remoteAccount->deletePlaylist(
            RemoteAccountDeps{*library, *remoteCredentials},
            playlistId
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this,
                    playlistId,
                    playlistTitle,
                    result = std::move(result),
                    operations = std::move(operations)]() {
            remoteModalBusy = false;
            remoteOperations = std::move(operations);
            if (!result.has_value()) {
                closeRemoteModal();
                showStatus("Delete playlist failed: " + result.error().message, 6000);
                dirty = true;
                return;
            }
            closeRemoteModal();
            refreshRemotePlaylists();
            if (view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist &&
                detailValue == playlistId) {
                setView(View::Songs);
            }
            showStatus("Deleted playlist \"" + playlistTitle + "\"", 3000);
            dirty = true;
        });
    });
}

__unsafe void App::addRemoteTrackToPlaylist(
    const std::string& trackId,
    const std::string& playlistId,
    const std::string& playlistTitle
) {
    if (!remoteAccount || !accountSignedIn || remoteModalBusy || trackId.empty() ||
        playlistId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        remoteModalError = "Turn on Allow changes to YouTube Music in Settings first.";
        dirty = true;
        return;
    }
    remoteModalBusy = true;
    remoteModalError.clear();
    dirty = true;
    const auto remoteTrackId = trackId;
    const auto remotePlaylistId = playlistId;
    const auto remotePlaylistTitle = playlistTitle;
    pushPendingRemoteOperation("playlist_add", remotePlaylistId, remoteTrackId);
    worker.post([this, remoteTrackId, remotePlaylistId, remotePlaylistTitle]() {
        auto result = remoteAccount->addTrackToPlaylist(
            RemoteAccountDeps{*library, *remoteCredentials},
            remotePlaylistId,
            remoteTrackId
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this,
                    remotePlaylistId,
                    remotePlaylistTitle,
                    result = std::move(result),
                    operations = std::move(operations)]() {
            remoteModalBusy = false;
            remoteOperations = std::move(operations);
            if (!result.has_value()) {
                closeRemoteModal();
                showStatus("Add to playlist failed: " + result.error().message, 6000);
                dirty = true;
                return;
            }
            closeRemoteModal();
            refreshRemotePlaylists();
            if (view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist &&
                detailValue == remotePlaylistId) {
                refreshCurrentView();
            }
            showStatus("Added to \"" + remotePlaylistTitle + "\"", 3000);
            dirty = true;
        });
    });
}

__unsafe void App::removeRemoteTrackFromPlaylist(
    const std::string& playlistId,
    const std::string& videoId,
    const std::string& trackTitle
) {
    if (!remoteAccount || !accountSignedIn || playlistId.empty() || videoId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    const auto remotePlaylistId = playlistId;
    const auto remoteVideoId = videoId;
    const auto title = trackTitle;
    showStatus("Removing from playlist...", 1500);
    pushPendingRemoteOperation("playlist_remove", remotePlaylistId, remoteVideoId);
    worker.post([this, remotePlaylistId, remoteVideoId, title]() {
        auto result = remoteAccount->removeTrackFromPlaylist(
            RemoteAccountDeps{*library, *remoteCredentials},
            remotePlaylistId,
            remoteVideoId
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this,
                    remotePlaylistId,
                    title,
                    result = std::move(result),
                    operations = std::move(operations)]() {
            remoteOperations = std::move(operations);
            if (!result.has_value()) {
                showStatus("Remove from playlist failed: " + result.error().message, 6000);
                dirty = true;
                return;
            }
            refreshRemotePlaylists();
            if (view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist &&
                detailValue == remotePlaylistId) {
                refreshCurrentView();
            }
            showStatus("Removed \"" + title + "\" from playlist", 3000);
            dirty = true;
        });
    });
}

__unsafe void App::retryRemoteOperation(int64_t operationId) {
    if (!remoteAccount || !accountSignedIn) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    showStatus("Retrying YouTube Music change...", 1500);
    for (auto& operation : remoteOperations) {
        if (operation.id == operationId) {
            operation.state = "pending";
            operation.lastError.clear();
            break;
        }
    }
    dirty = true;
    worker.post([this, operationId]() {
        auto result = remoteAccount->retryOperation(
            RemoteAccountDeps{*library, *remoteCredentials},
            operationId
        );
        auto operations =
            remoteAccount->operations(RemoteAccountDeps{*library, *remoteCredentials}, 20);
        postToMain([this, result = std::move(result), operations = std::move(operations)]() {
            remoteOperations = std::move(operations);
            if (!result.has_value()) {
                showStatus("Retry failed: " + result.error().message, 6000);
                dirty = true;
                return;
            }
            refreshRemoteLibrary();
            if (currentListIsRemote() || (view == View::Albums && albumSourceRemote) ||
                (view == View::Artists && artistSourceRemote)) {
                refreshCurrentView();
            }
            showStatus("YouTube Music change saved", 3000);
            dirty = true;
        });
    });
}

#endif

}
