#include "audio/playback_engine.hpp"
#include "test_framework.hpp"

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

using namespace mote;

namespace {

__unsafe std::string fixturePath(const char* name) {
    std::string base = MOTE_FIXTURE_DIR;
    return base + "/" + name;
}

__unsafe void sleepMs(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

__unsafe bool waitForPlayingPosition(PlaybackEngine& engine, int64_t minimumMs, int timeoutMs) {
    for (int elapsed = 0; elapsed < timeoutMs; elapsed += 10) {
        if (engine.state() == PlaybackState::Playing && engine.positionMs() >= minimumMs) {
            return true;
        }
        sleepMs(10);
    }
    return false;
}

} // namespace

MOTE_TEST(playback_plays_pauses_resumes_and_finishes) {
    EngineOptions options;
    options.nullDevice = true;
    PlaybackEngine engine(options);
    engine.setVolume(100);
    engine.play(fixturePath("tone.wav"), 0);
    MOTE_CHECK(waitForPlayingPosition(engine, 200, 2000));
    MOTE_CHECK(engine.state() == PlaybackState::Playing);
    MOTE_CHECK(engine.durationMs() >= 1150);
    MOTE_CHECK(engine.durationMs() <= 1250);

    engine.pause();
    for (int waited = 0; waited < 100 && engine.state() != PlaybackState::Paused; waited += 5) {
        sleepMs(5);
    }
    MOTE_REQUIRE(engine.state() == PlaybackState::Paused);
    const auto pausedAt = engine.positionMs();
    sleepMs(120);
    const auto pausedLater = engine.positionMs();
    MOTE_CHECK(pausedLater - pausedAt < 80);

    engine.seek(900);
    sleepMs(30);
    MOTE_CHECK(engine.positionMs() >= 890);

    engine.resume();
    MOTE_CHECK(waitForPlayingPosition(engine, 1000, 1500));
    MOTE_CHECK(engine.state() == PlaybackState::Playing);

    bool finished = false;
    for (int waited = 0; waited < 2000; waited += 10) {
        auto event = engine.pollEvent();
        if (event.has_value() && event->kind == EngineEventKind::TrackFinished) {
            finished = true;
            break;
        }
        sleepMs(10);
    }
    MOTE_CHECK(finished);
    MOTE_CHECK(engine.state() == PlaybackState::Stopped);
    MOTE_CHECK(engine.underrunFrames() < 4800);
}

MOTE_TEST(playback_decodes_all_fixture_formats) {
    const char* files[] = {"tone.mp3", "tone.flac", "tone.ogg", "tone.opus"};
    EngineOptions options;
    options.nullDevice = true;
    PlaybackEngine engine(options);
    for (const auto* file : files) {
        engine.play(fixturePath(file), 0);
        MOTE_CHECK(waitForPlayingPosition(engine, 150, 2500));
        MOTE_CHECK(engine.state() == PlaybackState::Playing);
        MOTE_CHECK(engine.durationMs() >= 1000);
        MOTE_CHECK(engine.durationMs() <= 1400);
        engine.stop();
        for (int waited = 0; waited < 100 && engine.state() != PlaybackState::Stopped;
             waited += 5) {
            sleepMs(5);
        }
        MOTE_CHECK(engine.state() == PlaybackState::Stopped);
        while (engine.pollEvent().has_value()) {
        }
    }
}

MOTE_TEST(playback_handles_missing_file_and_short_track_finish) {
    EngineOptions options;
    options.nullDevice = true;
    PlaybackEngine engine(options);
    engine.play("/tmp/mote-does-not-exist.wav", 0);
    bool sawError = false;
    for (int waited = 0; waited < 100; waited += 10) {
        auto event = engine.pollEvent();
        if (event.has_value() && event->kind == EngineEventKind::Error) {
            sawError = true;
            break;
        }
        sleepMs(10);
    }
    MOTE_CHECK(sawError);
    MOTE_CHECK(engine.state() == PlaybackState::Stopped);

    engine.play(fixturePath("tone.wav"), 1100);
    bool finished = false;
    for (int waited = 0; waited < 2000; waited += 10) {
        auto event = engine.pollEvent();
        if (event.has_value() && event->kind == EngineEventKind::TrackFinished) {
            finished = true;
            break;
        }
        sleepMs(10);
    }
    MOTE_CHECK(finished);
}
