#include "app/mod.hpp"

#include "core/clock.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

namespace mote {

namespace {

constexpr int64_t kWarmupDurationMs = 1500;
constexpr int64_t kLocalDurationMs = 6000;
constexpr int64_t kRemoteDurationMs = 6000;
constexpr int64_t kCooldownDurationMs = 500;
constexpr int64_t kActionIntervalMs = 100;
constexpr int64_t kWindowIntervalMs = 200;

int64_t actionIntervalMs(int64_t soakSeconds) {
    return soakSeconds > 0 ? 150 : kActionIntervalMs;
}

int64_t windowIntervalMs(int64_t soakSeconds) {
    return soakSeconds > 0 ? 1000 : kWindowIntervalMs;
}

int64_t stressStageDurationMs(int stage) {
    switch (stage) {
    case 0:
        return kWarmupDurationMs;
    case 1:
        return kLocalDurationMs;
    case 2:
        return kRemoteDurationMs;
    case 3:
        return kCooldownDurationMs;
    default:
        return 0;
    }
}

}

void App::startStressLocal(int index) {
    const auto fileIndex = static_cast<size_t>(index) % 5;
    std::string file = "tone.wav";
    if (fileIndex == 1) {
        file = "tone.flac";
    } else if (fileIndex == 2) {
        file = "tone.mp3";
    } else if (fileIndex == 3) {
        file = "tone.ogg";
    } else if (fileIndex == 4) {
        file = "tone.opus";
    }
    const std::string path =
        options.stressDirectory.empty() ? file : options.stressDirectory + "/" + file;
    QueueItem item;
    item.position = 0;
    item.trackId = -1;
    item.title = "Local stress " + std::to_string(fileIndex + 1);
    item.artist = "Benchmark";
    item.album = "Local";
    item.durationMs = 1200;
    currentItem = std::move(item);
    queueIndex = 0;
    queueCount = 1;
    remoteQueueActive = false;
    remoteQueue.clear();
    currentRemoteId.clear();
    currentRemoteLiked = false;
    currentRemoteArtworkUrl.clear();
    if (engine) {
        auto& audioEngine = *engine;
        audioEngine.play(path, 0);
    }
    dirty = true;
}

void App::startStressRemote(int64_t startPositionMs) {
    QueueItem item;
    item.position = 0;
    item.trackId = -2;
    item.title = "Remote stress";
    item.artist = "Synthetic stream";
    item.album = "WebM/Opus";
    item.durationMs = options.stressRemoteDurationMs;
    currentItem = std::move(item);
    queueIndex = 0;
    queueCount = 1;
    remoteQueueActive = false;
    remoteQueue.clear();
    currentRemoteId.clear();
    currentRemoteLiked = false;
    currentRemoteArtworkUrl.clear();
    if (engine) {
        auto& audioEngine = *engine;
        RemoteAudioSpec spec;
        spec.url = options.stressRemoteUrl;
        spec.userAgent = "mote-stress-benchmark";
        spec.durationMs = options.stressRemoteDurationMs;
        spec.contentLength = options.stressRemoteBytes;
        spec.allowInsecureLoopback = true;
        audioEngine.playRemote(spec, startPositionMs);
    }
    dirty = true;
}

__unsafe void App::postStressWindowEvent(bool minimize) {
    SDL_Event event{};
    event.type = minimize ? SDL_EVENT_WINDOW_MINIMIZED : SDL_EVENT_WINDOW_RESTORED;
    event.window.windowID = ui.renderer().windowId();
    SDL_PushEvent(&event);
}

void App::finishStressBenchmark() {
    if (stressMinimized) {
        postStressWindowEvent(false);
        stressMinimized = false;
    }
    const auto underruns = engine ? engine->underrunFrames() - stressStartUnderruns : uint32_t(0);
    const auto durationMs = monotonicMs() - stressStartedAtMs;
    std::printf(
        "stress summary minimize_cycles=%d local_seeks=%d local_transitions=%d "
        "remote_seeks=%d remote_transitions=%d underrun_frames=%u duration_ms=%lld "
        "soak_seconds=%lld\n",
        stressMinimizeCycles,
        stressLocalSeeks,
        stressLocalTransitions,
        stressRemoteSeeks,
        stressRemoteTransitions,
        underruns,
        static_cast<long long>(durationMs),
        static_cast<long long>(options.stressSoakSeconds)
    );
    std::fflush(stdout);
    stressStage = 4;
    running = false;
}

void App::serviceStressBenchmark() {
    if (!stressInitialized) {
        if (options.stressDirectory.empty() || options.stressRemoteUrl.empty() ||
            options.stressRemoteBytes <= 0 || options.stressRemoteDurationMs <= 0 ||
            options.stressSoakSeconds < 0 || options.stressSoakSeconds > 24 * 3600) {
            std::fprintf(
                stderr,
                "mote: stress benchmark requires --stress-benchmark DIR, --stress-remote-url URL, "
                "--stress-remote-bytes N, --stress-remote-duration-ms N and an optional bounded "
                "--stress-soak-seconds N\n"
            );
            stressStage = 4;
            running = false;
            return;
        }
        stressInitialized = true;
        stressStartedAtMs = monotonicMs();
        stressSoakDeadlineMs =
            stressStartedAtMs + kWarmupDurationMs + options.stressSoakSeconds * 1000;
        stressStage = 0;
        stressStageStartMs = stressStartedAtMs;
        stressStartUnderruns = engine ? engine->underrunFrames() : uint32_t(0);
        std::printf("stress phase=warmup\n");
        std::fflush(stdout);
        dirty = true;
        return;
    }
    if (stressStage >= 4 || !running) {
        return;
    }

    const auto now = monotonicMs();
    if (stressStage == 0) {
        if (now - stressStageStartMs < kWarmupDurationMs) {
            return;
        }
        stressStage = 1;
        stressStageStartMs = now;
        stressActionIndex = 0;
        stressNextActionMs = now + actionIntervalMs(options.stressSoakSeconds);
        stressNextWindowMs = now + windowIntervalMs(options.stressSoakSeconds);
        startStressLocal(0);
        ++stressLocalTransitions;
        std::printf("stress phase=local\n");
        std::fflush(stdout);
        dirty = true;
        return;
    }

    if (stressStage == 1 || stressStage == 2) {
        if (now >= stressNextWindowMs) {
            if (stressMinimized) {
                postStressWindowEvent(false);
                stressMinimized = false;
            } else {
                postStressWindowEvent(true);
                stressMinimized = true;
                ++stressMinimizeCycles;
            }
            stressNextWindowMs = now + windowIntervalMs(options.stressSoakSeconds);
        }
        if (now >= stressNextActionMs) {
            if (stressStage == 1) {
                if (stressActionIndex % 2 == 0) {
                    startStressLocal(1 + (stressActionIndex / 2) % 4);
                    ++stressLocalTransitions;
                } else if (engine) {
                    const int64_t position = 150 + ((stressActionIndex * 173) % 700);
                    engine->seek(position);
                    ++stressLocalSeeks;
                }
            } else {
                if (stressActionIndex % 2 == 0) {
                    startStressRemote(0);
                    ++stressRemoteTransitions;
                } else if (engine) {
                    const int64_t position = 150 + ((stressActionIndex * 197) % 1400);
                    engine->seek(position);
                    ++stressRemoteSeeks;
                }
            }
            ++stressActionIndex;
            stressNextActionMs = now + actionIntervalMs(options.stressSoakSeconds);
            dirty = true;
        }
        if (now - stressStageStartMs < stressStageDurationMs(stressStage)) {
            return;
        }
        if (stressStage == 1) {
            stressStage = 2;
            stressStageStartMs = now;
            stressActionIndex = 0;
            stressNextActionMs = now + actionIntervalMs(options.stressSoakSeconds);
            stressNextWindowMs = now + windowIntervalMs(options.stressSoakSeconds);
            startStressRemote(0);
            ++stressRemoteTransitions;
            std::printf("stress phase=remote\n");
            std::fflush(stdout);
            dirty = true;
            return;
        }
        if (options.stressSoakSeconds > 0 && now < stressSoakDeadlineMs) {
            stressStage = 1;
            stressStageStartMs = now;
            stressActionIndex = 0;
            stressNextActionMs = now + actionIntervalMs(options.stressSoakSeconds);
            stressNextWindowMs = now + windowIntervalMs(options.stressSoakSeconds);
            startStressLocal(0);
            ++stressLocalTransitions;
            std::printf("stress phase=local\n");
            std::fflush(stdout);
            dirty = true;
            return;
        }
        stressStage = 3;
        stressStageStartMs = now;
        std::printf("stress phase=cooldown\n");
        std::fflush(stdout);
        dirty = true;
        return;
    }

    if (stressStage == 3) {
        if (now - stressStageStartMs >= kCooldownDurationMs) {
            finishStressBenchmark();
        }
        return;
    }
}

int App::stressWaitMs() const {
    if (!options.stressBenchmark || !stressInitialized || stressStage >= 4) {
        return 0;
    }
    const auto now = monotonicMs();
    const auto stageRemaining = stressStageStartMs + stressStageDurationMs(stressStage) - now;
    int64_t wait = std::max<int64_t>(0, stageRemaining);
    if (stressStage == 1 || stressStage == 2) {
        wait = std::min(wait, std::max<int64_t>(0, stressNextActionMs - now));
        wait = std::min(wait, std::max<int64_t>(0, stressNextWindowMs - now));
    }
    return static_cast<int>(std::min<int64_t>(wait, 250));
}

}
