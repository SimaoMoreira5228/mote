#include "app/app.hpp"

#include "core/clock.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace mote {

#if defined(MOTE_HAVE_CURL)

namespace {

// SDL platform boundary for opening the system browser.
__unsafe void openExternalUrl(const std::string& url) {
    (void)SDL_OpenURL(url.c_str());
}

// Volatile byte stores keep the compiler from eliding secret erasure.
__unsafe void wipeString(std::string& value) {
    if (!value.empty()) {
        volatile char* bytes = &value[0];
        for (size_t index = 0; index < value.size(); ++index) {
            bytes[index] = 0;
        }
    }
    value.clear();
}

}

void App::refreshBrowserProfiles() {
    browserProfiles = listBrowserProfiles();
}

__unsafe void App::startBrowserProfileSignIn(const std::string& profileId) {
    if (!remoteAccount || connectingBrowserProfile || signInStarting || signInPolling) {
        return;
    }
    settingsField = SettingsTextField::None;
    signInError.clear();
    connectingBrowserProfile = true;
    worker.post([this, profileId]() {
        auto cookies = importBrowserProfile(profileId);
        bool ok = false;
        std::string accountName;
        std::string error;
        if (cookies.has_value()) {
            auto signedIn = remoteAccount->signInWithCookies(
                RemoteAccountDeps{*library, *remoteCredentials},
                *cookies
            );
            if (signedIn.has_value()) {
                ok = true;
                if (auto session = remoteAccount->session(); session.has_value()) {
                    accountName = session->displayName;
                }
            } else {
                error = signedIn.error().message;
            }
        } else {
            error = cookies.error().message;
        }
        postToMain([this, ok, accountName = std::move(accountName), error = std::move(error)]() {
            handleBrowserProfileSignIn(ok, accountName, error);
        });
    });
    dirty = true;
}

void App::handleBrowserProfileSignIn(
    bool ok,
    const std::string& accountName,
    const std::string& error
) {
    connectingBrowserProfile = false;
    if (ok) {
        accountSignedIn = true;
        accountDisplayName = accountName;
        signInError.clear();
        showStatus(
            "Connected as " +
                (accountDisplayName.empty() ? std::string("YouTube Music") : accountDisplayName),
            5000
        );
        refreshRemoteLibrary();
        if (view == View::Search || view == View::Liked) {
            refreshCurrentView();
        }
    } else {
        signInError = error.empty() ? "browser session import failed" : error;
        showStatus(signInError, 6000);
    }
    dirty = true;
}

__unsafe void App::startOAuthSignIn() {
    if (!remoteAccount || signInStarting || signInPolling || !oauthDeviceCode.empty()) {
        return;
    }
    if (oauthClientId.empty() || oauthClientSecret.empty()) {
        signInError = "Enter the OAuth client ID and client secret first.";
        showStatus(signInError, 4000);
        dirty = true;
        return;
    }

    signInError.clear();
    signInStarting = true;
    storeSetting("oauth_client_id", oauthClientId);
    const auto clientId = oauthClientId;
    const auto clientSecret = oauthClientSecret;
    worker.post([this, clientId, clientSecret]() {
        auto result = remoteAccount->beginOAuth(clientId, clientSecret);
        postToMain([this, result = std::move(result)]() { handleOAuthStart(result); });
    });
    dirty = true;
}

void App::handleOAuthStart(const Outcome<OAuthDeviceCode>& result) {
    signInStarting = false;
    if (!result.has_value()) {
        signInError = result.error().message;
        showStatus(signInError, 5000);
        dirty = true;
        return;
    }
    oauthDeviceCode = result->deviceCode;
    oauthUserCode = result->userCode;
    oauthVerificationUrl = result->verificationUrl;
    oauthPollIntervalMs = std::max(1, result->intervalSeconds) * 1000;
    oauthExpiresAtMs = unixMsNow() + static_cast<int64_t>(result->expiresInSeconds) * 1000;
    oauthNextPollMs = unixMsNow() + oauthPollIntervalMs;
    signInError.clear();
    if (ui.renderer().windowHandle() != 0) {
        const auto verificationUrl = oauthVerificationUrl;
        (void)openExternalUrl(verificationUrl);
    }
    dirty = true;
}

__unsafe void App::serviceOAuth() {
    if (!remoteAccount || oauthDeviceCode.empty() || signInPolling) {
        return;
    }
    const auto now = unixMsNow();
    if (now >= oauthExpiresAtMs) {
        oauthDeviceCode.clear();
        oauthUserCode.clear();
        oauthVerificationUrl.clear();
        signInError = "Sign-in expired. Try again.";
        showStatus(signInError, 5000);
        dirty = true;
        return;
    }
    if (now < oauthNextPollMs) {
        return;
    }

    signInPolling = true;
    const auto clientId = oauthClientId;
    const auto clientSecret = oauthClientSecret;
    const auto deviceCode = oauthDeviceCode;
    worker.post([this, clientId, clientSecret, deviceCode]() {
        auto result = remoteAccount->pollOAuth(
            RemoteAccountDeps{*library, *remoteCredentials},
            clientId,
            clientSecret,
            deviceCode
        );
        std::string name;
        if (result.has_value() && result->state == OAuthPollState::Authorized) {
            if (auto session = remoteAccount->session(); session.has_value()) {
                name = session->displayName;
            }
        }
        postToMain([this, result = std::move(result), name = std::move(name)]() {
            handleOAuthPoll(result, name);
        });
    });
}

void App::handleOAuthPoll(const Outcome<OAuthPollResult>& result, const std::string& accountName) {
    signInPolling = false;
    const auto now = unixMsNow();
    if (!result.has_value()) {
        signInError = result.error().message;
        oauthNextPollMs = now + oauthPollIntervalMs;
        dirty = true;
        return;
    }
    if (result->state == OAuthPollState::Authorized) {
        accountSignedIn = true;
        accountDisplayName = accountName;
        oauthDeviceCode.clear();
        oauthUserCode.clear();
        oauthVerificationUrl.clear();
        signInError.clear();
        wipeString(oauthClientSecret);
        settingsField = SettingsTextField::None;
        showStatus(
            "Signed in as " +
                (accountDisplayName.empty() ? std::string("YouTube Music") : accountDisplayName),
            5000
        );
        refreshRemoteLibrary();
        if (view == View::Search || view == View::Liked) {
            refreshCurrentView();
        }
        dirty = true;
        return;
    }
    if (result->state == OAuthPollState::SlowDown) {
        oauthPollIntervalMs = std::min(oauthPollIntervalMs + 5000, 30000);
    }
    signInError.clear();
    oauthNextPollMs = now + oauthPollIntervalMs;
    dirty = true;
}

void App::cancelOAuthSignIn() {
    if (signInPolling || signInStarting) {
        return;
    }
    oauthDeviceCode.clear();
    oauthUserCode.clear();
    oauthVerificationUrl.clear();
    signInError.clear();
    dirty = true;
}

__unsafe void App::refreshRemoteAccount() {
    if (!remoteAccount || accountRefreshing || !accountSignedIn) {
        return;
    }
    accountRefreshing = true;
    worker.post([this]() {
        auto result =
            remoteAccount->refreshAccount(RemoteAccountDeps{*library, *remoteCredentials});
        std::string name = accountDisplayName;
        if (result.has_value()) {
            if (auto session = remoteAccount->session(); session.has_value()) {
                name = session->displayName;
            }
        }
        postToMain([this,
                    ok = result.has_value(),
                    message = result.has_value() ? std::string() : result.error().message,
                    name = std::move(name)]() {
            accountRefreshing = false;
            if (ok) {
                accountDisplayName = name;
                showStatus("Account refreshed", 3000);
                refreshRemoteLibrary();
                if (currentListIsRemote()) {
                    refreshCurrentView();
                }
            } else {
                showStatus("Account refresh failed: " + message, 6000);
            }
            dirty = true;
        });
    });
}

__unsafe void App::signOutRemoteAccount() {
    if (!remoteAccount || accountRefreshing || !accountSignedIn) {
        return;
    }
    accountRefreshing = true;
    worker.post([this]() {
        auto result = remoteAccount->signOut(RemoteAccountDeps{*library, *remoteCredentials});
        postToMain([this,
                    ok = result.has_value(),
                    message = result.has_value() ? std::string() : result.error().message]() {
            accountRefreshing = false;
            if (ok) {
                const bool wasRemotePlaylist = view == View::PlaylistDetail && detailRemotePlaylist;
                const bool refreshCurrent = view == View::Search || view == View::Liked;
                accountSignedIn = false;
                accountDisplayName.clear();
                clearRemoteAccountState();
                if (wasRemotePlaylist) {
                    detailValue.clear();
                    setView(View::Songs);
                } else if (refreshCurrent) {
                    refreshCurrentView();
                }
                showStatus("Signed out", 3000);
            } else {
                showStatus("Sign-out failed: " + message, 6000);
            }
            dirty = true;
        });
    });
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
    if (view == View::PlaylistDetail) {
        return detailRemotePlaylist;
    }
    return false;
}

void App::scheduleRemoteSearch() {
    if (!accountSignedIn) {
        return;
    }
    ++remoteSearchGeneration;
    remoteSearchScheduled = !searchQuery.empty();
    remoteSearchDueMs = monotonicMs() + 300;
    remoteError.clear();
    remoteListActive = true;
    clearRemoteTracks();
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
    const auto generation = remoteSearchGeneration;
    remoteLoading = true;
    remoteError.clear();
    worker.post([this, query, generation]() {
        auto result =
            remoteAccount->searchTracks(RemoteAccountDeps{*library, *remoteCredentials}, query, 30);
        postToMain([this, generation, query, result = std::move(result)]() {
            if (generation != remoteSearchGeneration || view != View::Search ||
                searchQuery != query) {
                return;
            }
            remoteLoading = false;
            if (result.has_value()) {
                applyRemoteTracks(*result);
                remoteError.clear();
            } else {
                clearRemoteTracks();
                remoteError = result.error().message;
            }
            dirty = true;
        });
    });
    dirty = true;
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

__unsafe void App::refreshRemotePlaylistTracks() {
    if (!remoteAccount || !accountSignedIn || !detailRemotePlaylist) {
        return;
    }
    const auto playlistId = detailValue;
    const auto generation = ++remoteViewGeneration;
    remoteLoading = true;
    remoteError.clear();
    clearRemoteTracks();
    remoteListActive = true;
    worker.post([this, playlistId, generation]() {
        auto result = remoteAccount->playlistTracks(
            RemoteAccountDeps{*library, *remoteCredentials},
            playlistId,
            200
        );
        postToMain([this, playlistId, generation, result = std::move(result)]() {
            if (generation != remoteViewGeneration || view != View::PlaylistDetail ||
                !detailRemotePlaylist || detailValue != playlistId || !accountSignedIn) {
                return;
            }
            remoteLoading = false;
            if (result.has_value()) {
                applyRemoteTracks(result->tracks);
                remoteError.clear();
            } else {
                clearRemoteTracks();
                remoteError = result.error().message;
            }
            dirty = true;
        });
    });
}

void App::clearRemoteAccountState() {
    ++remoteSearchGeneration;
    ++remoteLikedGeneration;
    ++remotePlaylistGeneration;
    ++remoteViewGeneration;
    ++remotePlaybackGeneration;
    ++remoteRadioGeneration;
    remoteRadioLoading = false;
    remoteListeningActive = false;
    remoteListeningPrivate = false;
    remoteListeningStartedAtMs = 0;
    remoteListeningDurationMs = 0;
    clearRemoteLyrics();
    remoteSearchScheduled = false;
    remoteLoading = false;
    remoteError.clear();
    remoteListActive = false;
    detailRemotePlaylist = false;
    clearRemoteTracks();
    remoteLikedTracks.clear();
    remoteLikedIds.clear();
    remotePlaylists.clear();
    remotePlaybackLoading = false;
    artworkCache.releaseRemote();
    if (remoteArtwork) {
        remoteArtwork->clearPending();
    }
    if (remoteQueueActive) {
        if (engine) {
            engine->stop();
        }
        remoteQueueActive = false;
        remoteQueue.clear();
        currentItem.reset();
        queueCount = 0;
        queueIndex = 0;
        restorePositionMs = 0;
        hasPlaybackPosition = false;
        currentRemoteId.clear();
        currentRemoteLiked = false;
        currentRemoteArtworkUrl.clear();
        updateMprisSnapshot();
    }
}

__unsafe void App::toggleRemoteLike(const std::string& videoId, bool liked) {
    if (!remoteAccount || !accountSignedIn || videoId.empty()) {
        return;
    }
    if (!remoteEditEnabled) {
        showStatus("Turn on Allow changes to YouTube Music in Settings first", 4000);
        return;
    }
    const auto id = videoId;
    showStatus(liked ? "Liking song..." : "Removing like...", 1500);
    worker.post([this, id, liked]() {
        auto result =
            remoteAccount->setLiked(RemoteAccountDeps{*library, *remoteCredentials}, id, liked);
        postToMain([this, id, liked, result = std::move(result)]() {
            if (!accountSignedIn) {
                return;
            }
            if (!result.has_value()) {
                showStatus("Like update failed: " + result.error().message, 5000);
                return;
            }
            auto found = std::find(remoteLikedIds.begin(), remoteLikedIds.end(), id);
            if (liked) {
                if (found == remoteLikedIds.end()) {
                    remoteLikedIds.push_back(id);
                }
            } else if (found != remoteLikedIds.end()) {
                remoteLikedIds.erase(found);
            }
            if (view == View::Liked && !liked) {
                remoteLikedTracks.erase(
                    std::remove_if(
                        remoteLikedTracks.begin(),
                        remoteLikedTracks.end(),
                        [&id](const RemoteTrack& track) { return track.id == id; }
                    ),
                    remoteLikedTracks.end()
                );
                applyRemoteTracks(remoteLikedTracks);
            } else {
                syncRemoteRowLikes();
                if (liked) {
                    const auto row = std::find_if(
                        remoteTrackRows.begin(),
                        remoteTrackRows.end(),
                        [&id](const RemoteTrack& track) { return track.id == id; }
                    );
                    const auto existing = std::find_if(
                        remoteLikedTracks.begin(),
                        remoteLikedTracks.end(),
                        [&id](const RemoteTrack& track) { return track.id == id; }
                    );
                    if (row != remoteTrackRows.end() && existing == remoteLikedTracks.end()) {
                        remoteLikedTracks.push_back(*row);
                    }
                }
            }
            if (currentRemoteId == id) {
                currentRemoteLiked = liked;
            }
            showStatus(liked ? "Added to liked songs" : "Removed from liked songs", 2500);
            dirty = true;
        });
    });
}

void App::openRemotePlaylist(std::string playlistId, std::string playlistTitle) {
    detailRemotePlaylist = true;
    detailValue = std::move(playlistId);
    detailTitle = std::move(playlistTitle);
    detailSubtitle = "YouTube Music playlist";
    if (view == View::PlaylistDetail) {
        refreshCurrentView();
    } else {
        setView(View::PlaylistDetail);
    }
}

void App::playRemoteQueryRow(int64_t index) {
    if (index < 0 || index >= static_cast<int64_t>(remoteTrackRows.size())) {
        return;
    }
    if (remoteRadioLoading) {
        ++remoteRadioGeneration;
        remoteRadioLoading = false;
    }
    remoteQueue = remoteTrackRows;
    queueCount = static_cast<int64_t>(remoteQueue.size());
    remoteQueueActive = true;
    playRemoteQueueIndex(index, 0);
}

__unsafe void App::startRemoteRadio(const std::string& videoId) {
    if (videoId.empty() || !remoteAccount || !accountSignedIn || remoteRadioLoading) {
        return;
    }
    const auto generation = ++remoteRadioGeneration;
    remoteRadioLoading = true;
    showStatus("Starting radio...", 2000);
    dirty = true;
    const auto seedId = videoId;
    worker.post([this, seedId, generation]() {
        auto result = remoteAccount->watchPlaylist(
            RemoteAccountDeps{*library, *remoteCredentials},
            seedId,
            true
        );
        postToMain([this, generation, seedId, result = std::move(result)]() {
            if (generation != remoteRadioGeneration) {
                return;
            }
            remoteRadioLoading = false;
            if (!result.has_value()) {
                showStatus("Radio failed: " + result.error().message, 5000);
                dirty = true;
                return;
            }
            if (result->tracks.empty()) {
                showStatus("No radio tracks available", 3000);
                dirty = true;
                return;
            }
            remoteQueue = std::move(result->tracks);
            remoteQueueActive = true;
            queueCount = static_cast<int64_t>(remoteQueue.size());
            int64_t startIndex = 0;
            for (size_t index = 0; index < remoteQueue.size(); ++index) {
                if (remoteQueue[index].id == seedId) {
                    startIndex = static_cast<int64_t>(index);
                    break;
                }
            }
            playRemoteQueueIndex(startIndex, 0);
            dirty = true;
        });
    });
}

__unsafe void App::playRemoteQueueIndex(int64_t index, int64_t startPositionMs) {
    if (!remoteQueueActive || !remoteAccount || !accountSignedIn || index < 0 ||
        index >= static_cast<int64_t>(remoteQueue.size())) {
        showStatus("Not signed in to YouTube Music", 4000);
        return;
    }
    if (remoteRadioLoading) {
        ++remoteRadioGeneration;
        remoteRadioLoading = false;
    }
    finishListeningSession();
    const auto& track = remoteQueue[static_cast<size_t>(index)];
    queueIndex = index;
    restorePositionMs = std::max<int64_t>(0, startPositionMs);
    hasPlaybackPosition = restorePositionMs > 0;
    QueueItem item;
    item.position = index;
    item.trackId = -1 - index;
    item.title = track.title;
    item.artist = track.artist;
    item.album = track.album;
    item.durationMs = track.durationMs;
    currentItem = std::move(item);
    currentRemoteId = track.id;
    currentRemoteLiked = isRemoteLiked(currentRemoteId);
    currentRemoteArtworkUrl = track.thumbnailUrl;
    clearRemoteLyrics();
    remoteListeningActive = true;
    remoteListeningPrivate = privateSession;
    remoteListeningStartedAtMs = unixMsNow();
    remoteListeningDurationMs = track.durationMs;
    remotePlaybackLoading = true;
    const auto generation = ++remotePlaybackGeneration;
    if (engine) {
        engine->stop();
    }
    updateMprisSnapshot();
    dirty = true;
    const auto videoId = track.id;
    worker.post([this, generation, videoId]() {
        auto result = remoteAccount->resolveAudioStream(videoId);
        postToMain([this, generation, result = std::move(result)]() {
            handleRemoteStreamResolved(generation, result);
        });
    });
}

__unsafe void App::finishRemoteListeningSession() {
    if (!remoteListeningActive) {
        return;
    }
    remoteListeningActive = false;
    const auto remoteId = currentRemoteId;
    const auto startedAtMs = remoteListeningStartedAtMs;
    const auto engineDurationMs = engine ? engine->durationMs() : int64_t(0);
    const auto durationMs =
        remoteListeningDurationMs > 0 ? remoteListeningDurationMs : engineDurationMs;
    const auto privateListening = remoteListeningPrivate;
    remoteListeningStartedAtMs = 0;
    remoteListeningDurationMs = 0;
    remoteListeningPrivate = false;
    if (remoteId.empty() || privateListening || privateSession || !remoteHistoryEnabled ||
        !remoteAccount || !accountSignedIn) {
        return;
    }
    const auto listenedMs = engine ? engine->listenedMs() : int64_t(0);
    if (listenedMs <= 0) {
        return;
    }
    worker.post([this, remoteId, startedAtMs, durationMs, listenedMs]() {
        auto report = remoteAccount->recordListening(
            RemoteAccountDeps{*library, *remoteCredentials},
            remoteId,
            startedAtMs,
            durationMs,
            listenedMs,
            false
        );
        if (report.has_value()) {
            (void)remoteAccount->submitHistoryReport(
                RemoteAccountDeps{*library, *remoteCredentials},
                *report
            );
        }
    });
}

void App::clearRemoteLyrics() {
    ++lyricsGeneration;
    lyricsText.clear();
    lyricsVideoId.clear();
    lyricsError.clear();
    lyricsLines.clear();
    lyricsWrapWidth = -1.0f;
    lyricsScroll = 0.0f;
    lyricsOpen = false;
    lyricsLoading = false;
}

__unsafe void App::requestRemoteLyrics() {
    if (currentRemoteId.empty() || !remoteAccount || !accountSignedIn) {
        showStatus("Play a YouTube Music track first", 3000);
        return;
    }
    lyricsOpen = true;
    lyricsScroll = 0.0f;
    if (lyricsVideoId == currentRemoteId && !lyricsText.empty() && !lyricsLoading) {
        dirty = true;
        return;
    }
    lyricsVideoId = currentRemoteId;
    lyricsText.clear();
    lyricsError.clear();
    lyricsLines.clear();
    lyricsWrapWidth = -1.0f;
    lyricsLoading = true;
    dirty = true;
    const auto videoId = currentRemoteId;
    const auto generation = ++lyricsGeneration;
    worker.post([this, videoId, generation]() {
        auto result =
            remoteAccount->lyricsForVideo(RemoteAccountDeps{*library, *remoteCredentials}, videoId);
        postToMain([this, videoId, generation, result = std::move(result)]() {
            if (generation != lyricsGeneration) {
                return;
            }
            handleRemoteLyrics(videoId, std::move(result));
        });
    });
}

void App::handleRemoteLyrics(std::string videoId, Outcome<std::string> result) {
    if (videoId != lyricsVideoId) {
        return;
    }
    lyricsLoading = false;
    if (result.has_value()) {
        lyricsText = std::move(*result);
        lyricsError.clear();
        lyricsLines.clear();
        lyricsWrapWidth = -1.0f;
    } else {
        lyricsText.clear();
        lyricsError = result.error().message;
    }
    dirty = true;
}

void App::handleRemoteStreamResolved(int64_t generation, const Outcome<RemoteAudioStream>& result) {
    if (generation != remotePlaybackGeneration || !remoteQueueActive) {
        return;
    }
    remotePlaybackLoading = false;
    if (!result.has_value()) {
        remoteListeningActive = false;
        remoteListeningPrivate = false;
        remoteListeningStartedAtMs = 0;
        remoteListeningDurationMs = 0;
        showStatus("Cannot play: " + result.error().message, 6000);
        dirty = true;
        return;
    }
    if (!engine) {
        return;
    }
    auto& audioEngine = *engine;
    RemoteAudioSpec spec;
    spec.url = result->url;
    spec.userAgent = result->userAgent;
    spec.durationMs = result->durationMs;
    spec.contentLength = result->contentLength;
    spec.allowInsecureLoopback = false;
    audioEngine.setVolume(volumePercent);
    audioEngine.setMuted(muted);
    audioEngine.playRemote(spec, restorePositionMs);
    dirty = true;
}

#endif

std::string App::remoteAccountLabel() const {
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        return accountDisplayName.empty() ? "Signed in" : accountDisplayName;
    }
#endif
    return "Not connected";
}

}
