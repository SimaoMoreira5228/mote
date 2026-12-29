#include "app/app.hpp"

#include "app/paths.hpp"
#include "core/clock.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace mote {

void App::savePlaybackState() {
    if (!library) {
        return;
    }
    Library& lib = *library;
#if defined(MOTE_HAVE_CURL)
    if (remoteQueueActive) {
        return;
    }
#endif
    Library::PlaybackState state;
    state.queueIndex = queueIndex;
    state.positionMs = currentPositionMs();
    (void)lib.savePlaybackState(state);
}

void App::restorePlaybackState() {
    if (!library) {
        return;
    }
    Library& lib = *library;
#if defined(MOTE_HAVE_CURL)
    remoteQueueActive = false;
    remoteQueue.clear();
    currentRemoteId.clear();
    currentRemoteLiked = false;
    currentRemoteArtworkUrl.clear();
#endif
    auto count = lib.queueTrackCount();
    queueCount = count.has_value() ? *count : 0;
    auto state = lib.loadPlaybackState();
    if (!state.has_value()) {
        return;
    }
    if (queueCount > 0) {
        queueIndex = std::clamp(state->queueIndex, int64_t(0), queueCount - 1);
        auto item = lib.queueItemAt(queueIndex);
        if (item.has_value() && item->has_value()) {
            currentItem = **item;
            restorePositionMs = state->positionMs;
            if (currentItem->durationMs > 0) {
                restorePositionMs =
                    std::clamp(restorePositionMs, int64_t(0), currentItem->durationMs);
            }
            hasPlaybackPosition = restorePositionMs > 0;
        }
    }

    if (autoplayEnabled && currentItem.has_value()) {
        playQueueIndex(queueIndex, restorePositionMs);
    }
}

void App::finishListeningSession() {
#if defined(MOTE_HAVE_CURL)
    finishRemoteListeningSession();
#endif
    if (!listeningSessionActive) {
        return;
    }
    if (library && listeningSessionId != 0) {
        const auto listened = engine ? engine->listenedMs() : int64_t(0);
        auto& lib = *library;
        (void)lib.updateHistorySession(listeningSessionId, listened);
    }
    listeningSessionActive = false;
    listeningSessionId = 0;
    listeningTrackId = 0;
}

void App::playQueueIndex(int64_t index, int64_t startPositionMs) {
#if defined(MOTE_HAVE_CURL)
    if (remoteQueueActive) {
        playRemoteQueueIndex(index, startPositionMs);
        return;
    }
    if (remoteRadioLoading) {
        ++remoteRadioGeneration;
        remoteRadioLoading = false;
    }
#endif
    if (!library || !engine) {
        return;
    }
    auto count = library->queueTrackCount();
    if (count.has_value()) {
        queueCount = *count;
    }
    if (index < 0 || index >= queueCount) {
        showStatus("Queue item unavailable");
        return;
    }

    if (!library) {
        return;
    }
    auto item = library->queueItemAt(index);
    if (!item.has_value() || !item->has_value()) {
        showStatus("Queue item unavailable");
        return;
    }

    if (!library) {
        return;
    }
    auto track = library->getTrack((*item)->trackId);
    if (!track.has_value()) {
        showStatus("Track unavailable: " + track.error().message);
        return;
    }

    finishListeningSession();
#if defined(MOTE_HAVE_CURL)
    currentRemoteId.clear();
    currentRemoteLiked = false;
    currentRemoteArtworkUrl.clear();
    clearRemoteLyrics();
#endif
    currentItem = **item;
    queueIndex = index;
    restorePositionMs = startPositionMs;
    hasPlaybackPosition = true;
    if (engine) {
        auto& audioEngine = *engine;
        audioEngine.setVolume(volumePercent);
        audioEngine.setMuted(muted);
        audioEngine.play(track->path, startPositionMs);
    }

    if (historyEnabled && !privateSession) {
        const auto startedAtMs = unixMsNow();
        if (library) {
            auto session = library->beginHistorySession(track->id, startedAtMs);
            if (session.has_value()) {
                listeningSessionId = *session;
                listeningSessionActive = true;
                listeningTrackId = track->id;
                listeningStartedAtMs = startedAtMs;
            }
        }
    }

    savePlaybackState();
    updateMprisSnapshot();
    dirty = true;
}

int64_t App::currentPositionMs() const {
    if (engine &&
        (engine->state() == PlaybackState::Playing || engine->state() == PlaybackState::Paused)) {
        return engine->positionMs();
    }
    return restorePositionMs;
}

int64_t App::currentDurationMs() const {
    if (engine && engine->state() != PlaybackState::Stopped && engine->durationMs() > 0) {
        return engine->durationMs();
    }
    if (currentItem.has_value()) {
        return currentItem->durationMs;
    }
    return 0;
}

void App::onTrackFinished() {
    finishListeningSession();
    if (queueCount <= 0) {
        restorePositionMs = 0;
        dirty = true;
        return;
    }

    if (repeatMode == RepeatMode::One) {
        playQueueIndex(queueIndex, 0);
        return;
    }

    const int64_t next = queueIndex + 1;
    if (next < queueCount) {
        playQueueIndex(next, 0);
        return;
    }
    if (repeatMode == RepeatMode::All) {
        playQueueIndex(0, 0);
        return;
    }

    restorePositionMs = 0;
    savePlaybackState();
    dirty = true;
}

void App::togglePlayPause() {
    if (!engine) {
        return;
    }
#if defined(MOTE_HAVE_CURL)
    if (remotePlaybackLoading) {
        return;
    }
#endif
    if (!currentItem.has_value()) {
        if (queueCount > 0) {
            playQueueIndex(0, 0);
        } else {
            showStatus("No tracks in queue");
        }
        return;
    }

    const auto state = engine->state();
    if (state == PlaybackState::Playing) {
        engine->pause();
        dirty = true;
        return;
    }
    if (state == PlaybackState::Paused) {
        engine->resume();
        dirty = true;
        return;
    }

    int64_t startPosition = restorePositionMs;
    if (currentItem->durationMs > 0 && startPosition >= currentItem->durationMs - 500) {
        startPosition = 0;
    }
    playQueueIndex(queueIndex, startPosition);
}

void App::nextTrack() {
    if (queueCount <= 0) {
        return;
    }
    if (queueIndex + 1 < queueCount) {
        playQueueIndex(queueIndex + 1, 0);
        return;
    }
    if (repeatMode == RepeatMode::All) {
        playQueueIndex(0, 0);
    }
}

void App::previousTrack() {
    if (queueCount <= 0) {
        return;
    }
    if (currentPositionMs() > 3000) {
        seekToMs(0);
        return;
    }
    if (queueIndex > 0) {
        playQueueIndex(queueIndex - 1, 0);
        return;
    }
    if (repeatMode == RepeatMode::All) {
        playQueueIndex(queueCount - 1, 0);
        return;
    }
    seekToMs(0);
}

void App::seekToMs(int64_t positionMs) {
#if defined(MOTE_HAVE_CURL)
    if (remotePlaybackLoading) {
        return;
    }
#endif
    const auto duration = currentDurationMs();
    int64_t target = std::max<int64_t>(0, positionMs);
    if (duration > 0) {
        target = std::min(target, duration);
    }

    if (engine &&
        (engine->state() == PlaybackState::Playing || engine->state() == PlaybackState::Paused)) {
        engine->seek(target);
    }
    restorePositionMs = target;
    hasPlaybackPosition = true;
    updateMprisSnapshot(target);
    mpris.notifySeeked(target * 1000);
    dirty = true;
}

void App::seekRelative(int64_t deltaMs) {
    seekToMs(currentPositionMs() + deltaMs);
}

void App::setVolumePercent(int percent) {
    volumePercent = std::clamp(percent, 0, 100);
    if (engine) {
        engine->setVolume(volumePercent);
    }
    storeSetting("volume", std::to_string(volumePercent));
    updateMprisSnapshot();
    dirty = true;
}

void App::cycleRepeat() {
    if (repeatMode == RepeatMode::Off) {
        repeatMode = RepeatMode::All;
    } else if (repeatMode == RepeatMode::All) {
        repeatMode = RepeatMode::One;
    } else {
        repeatMode = RepeatMode::Off;
    }
    const std::string value =
        repeatMode == RepeatMode::Off ? "off" : (repeatMode == RepeatMode::All ? "all" : "one");
    storeSetting("repeat", value);
    updateMprisSnapshot();
    dirty = true;
}

void App::toggleShuffle() {
    shuffleEnabled = !shuffleEnabled;
    storeSetting("shuffle", shuffleEnabled ? "1" : "0");
#if defined(MOTE_HAVE_CURL)
    if (shuffleEnabled && remoteQueueActive && !remoteQueue.empty()) {
        uint64_t state = static_cast<uint64_t>(monotonicMs()) ^ 0x9E3779B97F4A7C15ULL;
        for (size_t size = remoteQueue.size(); size > 1; --size) {
            state = state * 6364136223846793005ULL + 1442695040888963407ULL;
            const size_t target = static_cast<size_t>((state >> 33) % size);
            std::swap(remoteQueue[size - 1], remoteQueue[target]);
        }
        for (size_t index = 0; index < remoteQueue.size(); ++index) {
            if (remoteQueue[index].id == currentRemoteId) {
                queueIndex = static_cast<int64_t>(index);
                break;
            }
        }
        if (currentItem.has_value()) {
            currentItem->position = queueIndex;
        }
    } else
#endif
        if (shuffleEnabled && library && queueCount > 0) {
        auto newIndex = library->shuffleQueue(queueIndex);
        if (newIndex.has_value()) {
            queueIndex = *newIndex;
        }
    }
    updateMprisSnapshot();
    dirty = true;
}

void App::playQueryRow(const TrackQuery& query, int64_t rowIndex, int64_t total) {
#if defined(MOTE_HAVE_CURL)
    if (remoteListActive) {
        playRemoteQueryRow(rowIndex);
        return;
    }
#endif
    if (!library || total <= 0 || rowIndex < 0 || rowIndex >= total) {
        return;
    }
    auto count = library->replaceQueue(query);
    if (!count.has_value()) {
        showStatus("Cannot build queue: " + count.error().message);
        return;
    }
    queueCount = *count;
#if defined(MOTE_HAVE_CURL)
    remoteQueueActive = false;
    remoteQueue.clear();
#endif
    playQueueIndex(rowIndex, 0);
}

void App::ensureSelectionVisible() {
    if (!isTrackListView() || viewTotal <= 0) {
        return;
    }
    constexpr float kRowHeight = 52.0f;
    const float bodyHeight = trackListBodyRect.h > 0.0f ? trackListBodyRect.h : 480.0f;
    const float top = static_cast<float>(selectedIndex) * kRowHeight;
    const float bottom = top + kRowHeight;
    if (top < contentScroll) {
        contentScroll = top;
    } else if (bottom > contentScroll + bodyHeight) {
        contentScroll = bottom - bodyHeight;
    }
    if (contentScroll < 0.0f) {
        contentScroll = 0.0f;
    }
}

__unsafe void App::startScan() {
    if (scanning || !library) {
        return;
    }
    auto folders = library->listScanFolders();
    if (!folders.has_value() || folders->empty()) {
        showStatus("Add a music folder in Settings");
        return;
    }

    cancelScan.store(false, std::memory_order_release);
    scanning = true;
    scanProgress = {};
    scanSummary.clear();
    dirty = true;

    worker.post([this]() {
        const auto result =
            runLibraryScan(databasePath, cancelScan, [this](const ScanProgress& progress) {
                postToMain([this, progress]() {
                    scanProgress = progress;
                    dirty = true;
                });
            });
        postToMain([this, result]() {
            scanning = false;
            if (!result.error.empty()) {
                scanSummary = result.error;
                showStatus("Scan failed: " + result.error, 6000);
            } else if (result.canceled) {
                showStatus("Scan canceled");
            } else {
                scanSummary = std::to_string(result.added) + " added, " +
                    std::to_string(result.updated) + " updated, " + std::to_string(result.removed) +
                    " removed, " + std::to_string(result.errors) + " errors";
                showStatus("Library scan complete: " + scanSummary, 5000);
            }
            refreshCurrentView();
            if (pendingDownloadScan) {
                pendingDownloadScan = false;
                startScan();
            }
        });
    });
}

void App::addFolderAndScan(const std::string& rawPath) {
    if (!library) {
        return;
    }
    auto path = expandUserPath(rawPath);
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    if (path.empty()) {
        return;
    }
    std::error_code error;
    const auto filesystemPath = pathFromUtf8(path);
    if (!std::filesystem::is_directory(filesystemPath, error) || error) {
        showStatus("Folder does not exist: " + path, 4000);
        return;
    }
    if (!library) {
        return;
    }
    auto result = library->addScanFolder(path);
    if (!result.has_value()) {
        showStatus("Cannot add folder: " + result.error().message, 4000);
        return;
    }
    refreshScanFolders();
    startScan();
}

}
