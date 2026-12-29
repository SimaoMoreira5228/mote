#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace mote {

enum class MprisCommand {
    Play,
    Pause,
    PlayPause,
    Stop,
    Next,
    Previous,
    SeekRelativeMs,
    SeekToMs,
    SetVolumePercent,
    SetShuffle,
    SetLoopMode,
    Raise,
    Quit,
};

struct MprisSnapshot {
    bool hasTrack = false;
    bool playing = false;
    bool paused = true;
    bool stopped = true;
    std::string trackId;
    std::string title;
    std::string artist;
    std::string album;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    bool canGoNext = false;
    bool canGoPrevious = false;
    int volumePercent = 100;
    bool shuffle = false;
    int loopMode = 0;
    int64_t capturedAtMs = 0;
};

class MprisService {
  public:
    using CommandCallback = std::function<void(MprisCommand, int64_t)>;

    __unsafe MprisService();
    __unsafe ~MprisService();

    __unsafe MprisService(const MprisService&) = delete;
    __unsafe MprisService& operator=(const MprisService&) = delete;

    __unsafe Outcome<void> start(CommandCallback callback);
    __unsafe void stop();
    __unsafe void update(const MprisSnapshot& snapshot);
    __unsafe void notifySeeked(int64_t positionUs);
    __unsafe bool isRunning() const;

  private:
    struct Impl;
    std::intptr_t impl = 0;
};

}
