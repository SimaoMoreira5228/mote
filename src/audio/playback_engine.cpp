#include "audio/playback_engine.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace mote {

namespace {

constexpr uint32_t kDecodeChunkFrames = 2048;

}

struct __unsafe DeviceState {
    ma_context context;
    bool contextInit = false;
    ma_device device;
    bool deviceInit = false;
};

// miniaudio is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t createDeviceState() {
    return reinterpret_cast<std::intptr_t>(new DeviceState{});
}

__unsafe void destroyDeviceState(std::intptr_t handle) {
    auto* state = reinterpret_cast<DeviceState*>(handle);
    if (state == nullptr) {
        return;
    }
    if (state->deviceInit) {
        ma_device_uninit(&state->device);
        state->deviceInit = false;
    }
    if (state->contextInit) {
        ma_context_uninit(&state->context);
        state->contextInit = false;
    }
    delete state;
}

__unsafe bool initializeNativeDevice(
    std::intptr_t handle,
    bool nullDevice,
    int periodMs,
    std::intptr_t ownerAddress
) {
    auto* state = reinterpret_cast<DeviceState*>(handle);
    if (state == nullptr) {
        return false;
    }

    if (nullDevice) {
        auto backend = ma_backend_null;
        if (ma_context_init(&backend, 1, nullptr, &state->context) != MA_SUCCESS) {
            return false;
        }
    } else if (ma_context_init(nullptr, 0, nullptr, &state->context) != MA_SUCCESS) {
        return false;
    }
    state->contextInit = true;

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = static_cast<ma_uint32>(kOutputChannels);
    config.sampleRate = kOutputSampleRate;
    config.periodSizeInMilliseconds = static_cast<ma_uint32>(periodMs);
    config.dataCallback =
        [](ma_device* activeDevice, void* output, const void* input, ma_uint32 frameCount) {
            (void)input;
            renderPlaybackAudio(activeDevice->pUserData, output, frameCount);
        };
    config.pUserData = reinterpret_cast<void*>(ownerAddress);

    if (ma_device_init(&state->context, &config, &state->device) != MA_SUCCESS) {
        ma_context_uninit(&state->context);
        state->contextInit = false;
        return false;
    }
    state->deviceInit = true;
    return true;
}

__unsafe bool startNativeDevice(std::intptr_t handle) {
    auto* state = reinterpret_cast<DeviceState*>(handle);
    return state != nullptr && state->deviceInit && ma_device_start(&state->device) == MA_SUCCESS;
}

__unsafe void renderPlaybackAudio(void* owner, void* output, uint32_t frameCount) {
    if (owner == nullptr || output == nullptr) {
        return;
    }
    auto* engine = static_cast<PlaybackEngine*>(owner);
    const auto gain = engine->gainMilli.load(std::memory_order_relaxed);
    const auto muted = engine->mutedValue.load(std::memory_order_relaxed);
    const auto appliedGain = muted ? 0 : gain;
    auto samples =
        std::span<int16_t>(static_cast<int16_t*>(output), static_cast<size_t>(frameCount) * 2);
    const auto played = engine->consumer.render(engine->ring, samples, appliedGain);
    if (played > 0) {
        engine->listeningFrames.fetch_add(played, std::memory_order_relaxed);
    }
    if (played < frameCount) {
        engine->underruns.fetch_add(1, std::memory_order_relaxed);
    }
}

PlaybackEngine::PlaybackEngine(EngineOptions engineOptions) :
    options(engineOptions), ring(engineOptions.ringFrames) {
    __unsafe { worker = std::jthread(&PlaybackEngine::workerMain, this); }
}

PlaybackEngine::~PlaybackEngine() {
    shutdown();
}

void PlaybackEngine::play(const std::string& path, int64_t startPositionMs) {
    postCommand(PlayCommand{path, startPositionMs});
}

void PlaybackEngine::playRemote(const RemoteAudioSpec& stream, int64_t startPositionMs) {
    postCommand(PlayRemoteCommand{stream, startPositionMs});
}

void PlaybackEngine::pause() {
    postCommand(PauseCommand{});
}

void PlaybackEngine::resume() {
    postCommand(ResumeCommand{});
}

void PlaybackEngine::stop() {
    postCommand(StopCommand{});
}

void PlaybackEngine::seek(int64_t positionMs) {
    postCommand(SeekCommand{positionMs});
}

void PlaybackEngine::setVolume(int volumePercent) {
    const auto clamped = std::clamp(volumePercent, 0, 100);
    gainMilli.store(clamped * 10, std::memory_order_relaxed);
}

void PlaybackEngine::setMuted(bool muted) {
    mutedValue.store(muted, std::memory_order_relaxed);
}

void PlaybackEngine::setWakeupCallback(std::function<void()> callback) {
    auto guard = shared.lock();
    guard.get().wakeupCallback = std::move(callback);
}

void PlaybackEngine::shutdown() {
    if (!worker.joinable()) {
        return;
    }

    auto changed = false;
    {
        auto guard = shared.lock();
        auto& state = guard.get();
        if (!state.shutdownRequested) {
            state.shutdownRequested = true;
            state.commands.clear();
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    signal.notify();
    worker.join();
}

PlaybackState PlaybackEngine::state() const {
    return stateValue.load(std::memory_order_acquire);
}

int64_t PlaybackEngine::positionMs() const {
    return positionValueMs.load(std::memory_order_acquire);
}

int64_t PlaybackEngine::durationMs() const {
    return durationValueMs.load(std::memory_order_acquire);
}

int64_t PlaybackEngine::listenedMs() const {
    return static_cast<int64_t>(
        listeningFrames.load(std::memory_order_acquire) * 1000 / kOutputSampleRate
    );
}

int PlaybackEngine::volumePercent() const {
    return gainMilli.load(std::memory_order_relaxed) / 10;
}

bool PlaybackEngine::muted() const {
    return mutedValue.load(std::memory_order_relaxed);
}

uint32_t PlaybackEngine::underrunFrames() const {
    return underruns.load(std::memory_order_relaxed);
}

std::optional<EngineEvent> PlaybackEngine::pollEvent() {
    auto guard = shared.lock();
    auto& state = guard.get();
    if (state.events.empty()) {
        return std::nullopt;
    }

    auto event = std::move(state.events.front());
    state.events.pop_front();
    return event;
}

void PlaybackEngine::postCommand(EngineCommand command) {
    bool posted = false;
    {
        auto guard = shared.lock();
        auto& state = guard.get();
        if (!state.shutdownRequested) {
            state.commands.push_back(std::move(command));
            posted = true;
        }
    }
    if (posted) {
        signal.notify();
    }
}

void PlaybackEngine::pushEvent(EngineEvent event) {
    std::function<void()> callback;
    {
        auto guard = shared.lock();
        auto& state = guard.get();
        if (state.events.size() >= 32) {
            state.events.pop_front();
        }
        state.events.push_back(std::move(event));
        callback = state.wakeupCallback;
    }
    if (callback) {
        callback();
    }
}

void PlaybackEngine::workerMain() {
    for (;;) {
        std::optional<EngineCommand> command;
        bool stopping = false;
        {
            auto guard = shared.lock();
            auto& state = guard.get();
            if (state.shutdownRequested) {
                stopping = true;
            } else if (!state.commands.empty()) {
                command = std::move(state.commands.front());
                state.commands.pop_front();
            }
        }
        if (stopping) {
            break;
        }
        if (command.has_value()) {
            handleCommand(std::move(*command));
            continue;
        }

        const auto currentState = stateValue.load(std::memory_order_acquire);
        if (currentState == PlaybackState::Playing) {
            if (!playbackStep()) {
                waitForCommand(10);
            }
            continue;
        }

        waitForCommand(-1);
    }

    shutdownDevice();
    decoder.close();
    decoderOpen = false;
    stateValue.store(PlaybackState::Stopped, std::memory_order_release);
}

void PlaybackEngine::waitForCommand(int timeoutMs) {
    if (timeoutMs >= 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
        return;
    }
    for (;;) {
        const auto seen = signal.current();
        {
            auto guard = shared.lock();
            const auto& state = guard.get();
            if (state.shutdownRequested || !state.commands.empty()) {
                return;
            }
        }
        signal.wait(seen);
    }
}

void PlaybackEngine::handleCommand(EngineCommand command) {
    if (std::holds_alternative<PlayCommand>(command)) {
        const auto& playCommand = std::get<PlayCommand>(command);
        startPlayback(playCommand.path, playCommand.positionMs, true);
        return;
    }

    if (std::holds_alternative<PlayRemoteCommand>(command)) {
        const auto& playCommand = std::get<PlayRemoteCommand>(command);
        startRemotePlayback(playCommand.stream, playCommand.positionMs, true);
        return;
    }

    if (std::holds_alternative<PauseCommand>(command)) {
        if (stateValue.load(std::memory_order_acquire) == PlaybackState::Playing) {
            pausePlayback();
        }
        return;
    }

    if (std::holds_alternative<ResumeCommand>(command)) {
        if (stateValue.load(std::memory_order_acquire) == PlaybackState::Paused) {
            const auto position = positionValueMs.load(std::memory_order_acquire);
            if (activeRemote.has_value()) {
                const auto stream = *activeRemote;
                startRemotePlayback(stream, position, false);
            } else {
                const auto path = activePath;
                startPlayback(path, position, false);
            }
        }
        return;
    }

    if (std::holds_alternative<StopCommand>(command)) {
        stopPlayback(true);
        return;
    }

    if (std::holds_alternative<SeekCommand>(command)) {
        const auto target = std::get<SeekCommand>(command).positionMs;
        const auto currentState = stateValue.load(std::memory_order_acquire);
        if (currentState == PlaybackState::Playing) {
            seekPlaying(target);
        } else if (currentState == PlaybackState::Paused) {
            seekPaused(target);
        }
    }
}

Outcome<void> PlaybackEngine::initializeDevice() {
    shutdownDevice();
    deviceState = createDeviceState();
    if (deviceState == 0) {
        return failure("failed to allocate audio device state");
    }

    std::intptr_t ownerAddress = 0;
    __unsafe { ownerAddress = reinterpret_cast<std::intptr_t>(this); }
    if (!initializeNativeDevice(
            deviceState,
            options.nullDevice,
            options.devicePeriodMs,
            ownerAddress
        )) {
        shutdownDevice();
        return failure("failed to initialize audio device");
    }
    return {};
}

void PlaybackEngine::shutdownDevice() {
    if (deviceState == 0) {
        return;
    }
    destroyDeviceState(deviceState);
    deviceState = 0;
}

void PlaybackEngine::startPlayback(
    const std::string& path,
    int64_t startPositionMs,
    bool newSession
) {
    shutdownDevice();
    decoder.close();
    decoderOpen = false;
    ring.discardPending();
    if (newSession) {
        listeningFrames.store(0, std::memory_order_release);
    }

    auto result = decoder.openFile(path);
    if (!result.has_value()) {
        failPlayback(result.error().message);
        return;
    }
    decoderOpen = true;
    activePath = path;
    activeRemote.reset();
    auto begun = beginDecodedPlayback(startPositionMs);
    if (!begun.has_value()) {
        failPlayback(begun.error().message);
    }
}

void PlaybackEngine::startRemotePlayback(
    const RemoteAudioSpec& stream,
    int64_t startPositionMs,
    bool newSession
) {
    shutdownDevice();
    decoder.close();
    decoderOpen = false;
    ring.discardPending();
    if (newSession) {
        listeningFrames.store(0, std::memory_order_release);
    }

    activePath.clear();
    activeRemote = stream;
    auto result = decoder.openRemote(stream);
    if (!result.has_value()) {
        failPlayback(result.error().message);
        return;
    }
    decoderOpen = true;
    auto begun = beginDecodedPlayback(startPositionMs);
    if (!begun.has_value()) {
        failPlayback(begun.error().message);
    }
}

Outcome<void> PlaybackEngine::beginDecodedPlayback(int64_t startPositionMs) {
    durationValue = decoder.format().durationMs;
    durationValueMs.store(durationValue, std::memory_order_release);

    if (startPositionMs > 0) {
        const auto clamped = clampPosition(startPositionMs);
        auto seekResult = decoder.seekMs(clamped);
        if (!seekResult.has_value()) {
            decoder.close();
            decoderOpen = false;
            return seekResult;
        }
        startPositionMs = clamped;
    }

    positionBaseMs = startPositionMs;
    positionValueMs.store(positionBaseMs, std::memory_order_release);
    consumedBase = ring.consumed();
    decodedInEpoch = 0;
    reachedEnd = false;

    auto deviceResult = initializeDevice();
    if (!deviceResult.has_value()) {
        decoder.close();
        decoderOpen = false;
        return deviceResult;
    }

    while (ring.freeFrames() >= 512) {
        const auto requested =
            ring.freeFrames() < kDecodeChunkFrames ? ring.freeFrames() : kDecodeChunkFrames;
        auto decoded = decoder.decode(
            std::span<int16_t>(decodeBuffer).first(static_cast<size_t>(requested) * 2)
        );
        if (!decoded.has_value()) {
            return failure(decoded.error().message);
        }

        if (*decoded == 0) {
            reachedEnd = true;
            break;
        }

        const auto written = ring.write(
            std::span<const int16_t>(decodeBuffer).first(static_cast<size_t>(*decoded) * 2)
        );
        decodedInEpoch += written;
        if (written < *decoded) {
            break;
        }
    }

    if (!startNativeDevice(deviceState)) {
        return failure("failed to start audio playback");
    }

    stateValue.store(PlaybackState::Playing, std::memory_order_release);
    pushEvent(EngineEvent{EngineEventKind::StateChanged, {}});
    return {};
}

void PlaybackEngine::pausePlayback() {
    updatePositionFromConsumed();
    shutdownDevice();
    ring.discardPending();
    decoder.close();
    decoderOpen = false;
    reachedEnd = false;
    stateValue.store(PlaybackState::Paused, std::memory_order_release);
    pushEvent(EngineEvent{EngineEventKind::StateChanged, {}});
}

void PlaybackEngine::stopPlayback(bool keepPosition) {
    const auto currentState = stateValue.load(std::memory_order_acquire);
    if (currentState == PlaybackState::Playing) {
        updatePositionFromConsumed();
    }

    shutdownDevice();
    ring.discardPending();
    decoder.close();
    decoderOpen = false;
    reachedEnd = false;
    stateValue.store(PlaybackState::Stopped, std::memory_order_release);

    if (!keepPosition) {
        positionBaseMs = 0;
        positionValueMs.store(0, std::memory_order_release);
    }
    pushEvent(EngineEvent{EngineEventKind::StateChanged, {}});
}

void PlaybackEngine::seekPlaying(int64_t positionMs) {
    const auto target = clampPosition(positionMs);
    if (!decoderOpen) {
        return;
    }

    const auto epoch = ring.beginEpoch();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (!ring.epochAcknowledged(epoch)) {
        if (std::chrono::steady_clock::now() > deadline) {
            failPlayback("audio device did not respond to seek");
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto result = decoder.seekMs(target);
    if (!result.has_value()) {
        failPlayback(result.error().message);
        return;
    }

    positionBaseMs = target;
    positionValueMs.store(target, std::memory_order_release);
    consumedBase = ring.consumed();
    decodedInEpoch = 0;
    reachedEnd = false;
}

void PlaybackEngine::seekPaused(int64_t positionMs) {
    positionBaseMs = clampPosition(positionMs);
    positionValueMs.store(positionBaseMs, std::memory_order_release);
}

bool PlaybackEngine::playbackStep() {
    if (!decoderOpen) {
        return false;
    }

    const auto free = ring.freeFrames();
    if (free < 256) {
        if (reachedEnd) {
            updatePositionFromConsumed();
            const auto consumedInEpoch = ring.consumed() - consumedBase;
            if (consumedInEpoch >= decodedInEpoch) {
                finishPlayback();
            }
        }
        return false;
    }

    if (reachedEnd) {
        updatePositionFromConsumed();
        const auto consumedInEpoch = ring.consumed() - consumedBase;
        if (consumedInEpoch >= decodedInEpoch) {
            finishPlayback();
            return false;
        }
        return false;
    }

    const auto requested = free < kDecodeChunkFrames ? free : kDecodeChunkFrames;
    auto decoded =
        decoder.decode(std::span<int16_t>(decodeBuffer).first(static_cast<size_t>(requested) * 2));
    if (!decoded.has_value()) {
        failPlayback(decoded.error().message);
        return false;
    }

    if (*decoded == 0) {
        reachedEnd = true;
        updatePositionFromConsumed();
        return false;
    }

    const auto written =
        ring.write(std::span<const int16_t>(decodeBuffer).first(static_cast<size_t>(*decoded) * 2));
    decodedInEpoch += written;
    updatePositionFromConsumed();
    return written > 0;
}

void PlaybackEngine::finishPlayback() {
    positionBaseMs =
        positionBaseMs + static_cast<int64_t>(decodedInEpoch) * 1000 / kOutputSampleRate;
    if (durationValue > 0 && positionBaseMs > durationValue) {
        positionBaseMs = durationValue;
    }
    positionValueMs.store(positionBaseMs, std::memory_order_release);

    shutdownDevice();
    ring.discardPending();
    decoder.close();
    decoderOpen = false;
    reachedEnd = false;
    stateValue.store(PlaybackState::Stopped, std::memory_order_release);
    pushEvent(EngineEvent{EngineEventKind::TrackFinished, {}});
}

void PlaybackEngine::failPlayback(const std::string& message) {
    const auto currentState = stateValue.load(std::memory_order_acquire);
    if (currentState == PlaybackState::Playing) {
        updatePositionFromConsumed();
    }

    shutdownDevice();
    ring.discardPending();
    decoder.close();
    decoderOpen = false;
    reachedEnd = false;
    stateValue.store(PlaybackState::Stopped, std::memory_order_release);
    pushEvent(EngineEvent{EngineEventKind::Error, message});
}

void PlaybackEngine::updatePositionFromConsumed() {
    if (stateValue.load(std::memory_order_acquire) == PlaybackState::Stopped) {
        return;
    }

    const auto consumed = ring.consumed();
    const auto deltaFrames = consumed > consumedBase ? consumed - consumedBase : 0;
    auto position = positionBaseMs + static_cast<int64_t>(deltaFrames) * 1000 / kOutputSampleRate;
    if (durationValue > 0 && position > durationValue) {
        position = durationValue;
    }
    positionValueMs.store(position, std::memory_order_release);
}

int64_t PlaybackEngine::clampPosition(int64_t positionMs) const {
    if (positionMs < 0) {
        return 0;
    }

    if (durationValue > 0 && positionMs > durationValue) {
        return durationValue;
    }

    return positionMs;
}

}
