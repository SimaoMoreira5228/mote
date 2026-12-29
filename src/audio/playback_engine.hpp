#pragma once

#include "audio/decoder.hpp"
#include "audio/pcm_ring.hpp"
#include "core/outcome.hpp"
#include "core/safe.hpp"
#include "core/signal.hpp"

#include <safe/guarded.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <variant>

namespace mote {

class PlaybackEngine;

__unsafe void renderPlaybackAudio(void* owner, void* output, uint32_t frameCount);

enum class PlaybackState {
    Stopped,
    Playing,
    Paused,
};

enum class EngineEventKind {
    TrackFinished,
    StateChanged,
    Error,
};

struct EngineEvent {
    EngineEventKind kind = EngineEventKind::TrackFinished;
    std::string message;
};

struct EngineOptions {
    bool nullDevice = false;
    uint32_t ringFrames = 12000;
    int devicePeriodMs = 20;
};

struct PlayCommand {
    std::string path;
    int64_t positionMs = 0;
};

struct PlayRemoteCommand {
    RemoteAudioSpec stream;
    int64_t positionMs = 0;
};

struct PauseCommand {};

struct ResumeCommand {};

struct StopCommand {};

struct SeekCommand {
    int64_t positionMs = 0;
};

using EngineCommand = std::
    variant<PlayCommand, PlayRemoteCommand, PauseCommand, ResumeCommand, StopCommand, SeekCommand>;

struct PlaybackShared {
    std::deque<EngineCommand> commands;
    std::deque<EngineEvent> events;
    std::function<void()> wakeupCallback;
    bool shutdownRequested = false;
};

class PlaybackEngine {
  public:
    explicit PlaybackEngine(EngineOptions options = {});
    ~PlaybackEngine();

    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    void play(const std::string& path, int64_t startPositionMs);
    void playRemote(const RemoteAudioSpec& stream, int64_t startPositionMs);
    void pause();
    void resume();
    void stop();
    void seek(int64_t positionMs);
    void setVolume(int volumePercent);
    void setMuted(bool muted);
    void setWakeupCallback(std::function<void()> callback);
    void shutdown();

    PlaybackState state() const;
    int64_t positionMs() const;
    int64_t durationMs() const;
    int64_t listenedMs() const;
    int volumePercent() const;
    bool muted() const;
    uint32_t underrunFrames() const;
    std::optional<EngineEvent> pollEvent();

  private:
    friend void renderPlaybackAudio(void* owner, void* output, uint32_t frameCount);

    void workerMain();
    void handleCommand(EngineCommand command);
    void startPlayback(const std::string& path, int64_t startPositionMs, bool newSession);
    void
    startRemotePlayback(const RemoteAudioSpec& stream, int64_t startPositionMs, bool newSession);
    Outcome<void> beginDecodedPlayback(int64_t startPositionMs);
    void pausePlayback();
    void stopPlayback(bool keepPosition);
    void seekPlaying(int64_t positionMs);
    void seekPaused(int64_t positionMs);
    bool playbackStep();
    void finishPlayback();
    void failPlayback(const std::string& message);
    void shutdownDevice();
    Outcome<void> initializeDevice();
    void waitForCommand(int timeoutMs);
    void postCommand(EngineCommand command);
    void pushEvent(EngineEvent event);
    void updatePositionFromConsumed();
    int64_t clampPosition(int64_t positionMs) const;

    EngineOptions options;
    StereoPcmRing ring;
    StereoPcmRing::Consumer consumer;
    std::intptr_t deviceState = 0;

    safe::guarded<PlaybackShared> shared;
    Signal signal;

    std::atomic<PlaybackState> stateValue{PlaybackState::Stopped};
    std::atomic<int64_t> positionValueMs{0};
    std::atomic<int64_t> durationValueMs{0};
    std::atomic<int32_t> gainMilli{1000};
    std::atomic<bool> mutedValue{false};
    std::atomic<uint32_t> underruns{0};
    std::atomic<uint64_t> listeningFrames{0};

    Decoder decoder;
    bool decoderOpen = false;
    std::string activePath;
    std::optional<RemoteAudioSpec> activeRemote;
    int64_t positionBaseMs = 0;
    int64_t durationValue = 0;
    uint64_t consumedBase = 0;
    uint64_t decodedInEpoch = 0;
    bool reachedEnd = false;
    std::array<int16_t, 2048 * 2> decodeBuffer{};
    std::jthread worker;
};

} // namespace mote
