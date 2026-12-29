#include "audio/decoder.hpp"

#include "audio/webm_opus.hpp"
#include "core/bytes.hpp"
#include "core/file_stream.hpp"
#if defined(MOTE_HAVE_CURL)
#include "remote/range_source.hpp"
#endif

#include <miniaudio.h>
#include <opusfile.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace mote {

namespace {

bool detectOpusBytes(std::span<const uint8_t> data) {
    for (size_t index = 0; index + 8 <= data.size(); ++index) {
        if (bytesStartWith(data.subspan(index, 8), "OpusHead")) {
            return true;
        }
    }
    return false;
}

bool detectOpusStream(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return false;
    }
    auto stream = std::move(*streamResult);
    const auto size = std::min<uint64_t>(stream.size(), 64);
    auto data = stream.readSpan(0, static_cast<size_t>(size));
    if (!data.has_value()) {
        return false;
    }
    return detectOpusBytes(*data);
}

// libopusfile is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t openOpusFileHandle(const std::string& path, int& error) {
    return reinterpret_cast<std::intptr_t>(op_open_file(path.c_str(), &error));
}

__unsafe void closeOpusFileHandle(std::intptr_t handle) {
    if (handle != 0) {
        op_free(reinterpret_cast<OggOpusFile*>(handle));
    }
}

__unsafe bool opusFileChannels(std::intptr_t handle, int& channels) {
    const auto* head = op_head(reinterpret_cast<OggOpusFile*>(handle), -1);
    if (head == nullptr) {
        return false;
    }
    channels = head->channel_count;
    return true;
}

__unsafe int64_t opusFilePcmTotal(std::intptr_t handle) {
    return op_pcm_total(reinterpret_cast<OggOpusFile*>(handle), -1);
}

__unsafe bool opusFileSeek(std::intptr_t handle, int64_t target) {
    return op_pcm_seek(reinterpret_cast<OggOpusFile*>(handle), target) == 0;
}

__unsafe int opusFileReadStereo(std::intptr_t handle, std::span<int16_t> output) {
    auto* file = reinterpret_cast<OggOpusFile*>(handle);
    for (;;) {
        const int result = op_read_stereo(file, output.data(), static_cast<int>(output.size()));
        if (result == OP_HOLE) {
            continue;
        }
        return result;
    }
}

// miniaudio is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t createMaDecoder(const std::string& path) {
    auto* decoder = new ma_decoder{};
    ma_decoder_config config =
        ma_decoder_config_init(ma_format_s16, kOutputChannels, kOutputSampleRate);
    if (ma_decoder_init_file(path.c_str(), &config, decoder) != MA_SUCCESS) {
        delete decoder;
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(decoder);
}

__unsafe void destroyMaDecoder(std::intptr_t handle) {
    if (handle != 0) {
        auto* decoder = reinterpret_cast<ma_decoder*>(handle);
        ma_decoder_uninit(decoder);
        delete decoder;
    }
}

__unsafe int maDecoderSampleRate(std::intptr_t handle) {
    return static_cast<int>(reinterpret_cast<ma_decoder*>(handle)->outputSampleRate);
}

__unsafe int maDecoderChannels(std::intptr_t handle) {
    return static_cast<int>(reinterpret_cast<ma_decoder*>(handle)->outputChannels);
}

__unsafe int64_t maDecoderLengthFrames(std::intptr_t handle) {
    ma_uint64 frames = 0;
    if (ma_decoder_get_length_in_pcm_frames(reinterpret_cast<ma_decoder*>(handle), &frames) !=
        MA_SUCCESS) {
        return -1;
    }
    if (frames > static_cast<ma_uint64>(std::numeric_limits<int64_t>::max())) {
        return std::numeric_limits<int64_t>::max();
    }
    return static_cast<int64_t>(frames);
}

__unsafe bool maDecoderSeek(std::intptr_t handle, uint64_t frame) {
    return ma_decoder_seek_to_pcm_frame(reinterpret_cast<ma_decoder*>(handle), frame) == MA_SUCCESS;
}

__unsafe int64_t maDecoderRead(std::intptr_t handle, std::span<int16_t> output) {
    ma_uint64 framesRead = 0;
    const auto result = ma_decoder_read_pcm_frames(
        reinterpret_cast<ma_decoder*>(handle),
        output.data(),
        output.size() / 2,
        &framesRead
    );
    if (result != MA_SUCCESS && result != MA_AT_END) {
        return -1;
    }
    return static_cast<int64_t>(framesRead);
}

}

struct Decoder::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    enum class Backend {
        None,
        MiniAudio,
        OpusFile,
        RemoteWebm,
    };

    Backend backend = Backend::None;
    std::intptr_t miniAudio = 0;
    std::intptr_t opus = 0;
    WebmOpusDecoder webm;
    DecoderFormat info;
    int64_t decodedFrames = 0;
    int64_t seekBaseFrames = 0;

    ~Impl() {
        close();
    }

    void close() {
        if (backend == Backend::MiniAudio && miniAudio != 0) {
            destroyMaDecoder(miniAudio);
            miniAudio = 0;
        }

        if (backend == Backend::OpusFile && opus != 0) {
            closeOpusFileHandle(opus);
            opus = 0;
        }

        webm.close();

        backend = Backend::None;
        info = {};
        decodedFrames = 0;
        seekBaseFrames = 0;
    }
};

Decoder::Decoder() : impl(std::make_unique<Impl>()) {
}

Decoder::~Decoder() = default;

Decoder::Decoder(Decoder&& other) noexcept = default;

Decoder& Decoder::operator=(Decoder&& other) noexcept = default;

bool looksLikeOpus(const std::string& path) {
    return detectOpusStream(path);
}

Outcome<void> Decoder::openFile(const std::string& path) {
    close();

    if (detectOpusStream(path)) {
        int error = 0;
        const auto handle = openOpusFileHandle(path, error);
        if (handle == 0) {
            return failure("failed to open opus file: " + path);
        }
        int channels = 0;
        if (!opusFileChannels(handle, channels)) {
            closeOpusFileHandle(handle);
            return failure("missing opus stream header: " + path);
        }

        impl->opus = handle;
        impl->backend = Impl::Backend::OpusFile;
        impl->info.opus = true;
        impl->info.sourceSampleRate = 48000;
        impl->info.sourceChannels = static_cast<uint32_t>(channels);

        const auto total = opusFilePcmTotal(handle);
        if (total >= 0) {
            impl->info.durationMs = total * 1000 / 48000;
        } else {
            impl->info.durationMs = 0;
        }

        impl->decodedFrames = 0;
        impl->seekBaseFrames = 0;
        return {};
    }

    const auto handle = createMaDecoder(path);
    if (handle == 0) {
        return failure("failed to open audio file: " + path);
    }

    impl->miniAudio = handle;
    impl->backend = Impl::Backend::MiniAudio;
    impl->info.sourceSampleRate = static_cast<uint32_t>(maDecoderSampleRate(handle));
    impl->info.sourceChannels = static_cast<uint32_t>(maDecoderChannels(handle));
    impl->info.opus = false;
    impl->info.durationMs = 0;

    const auto lengthFrames = maDecoderLengthFrames(handle);
    if (lengthFrames >= 0) {
        impl->info.durationMs = lengthFrames * 1000 / kOutputSampleRate;
    }

    impl->decodedFrames = 0;
    impl->seekBaseFrames = 0;
    return {};
}

Outcome<void> Decoder::openRemote(const RemoteAudioSpec& spec) {
    close();
#if defined(MOTE_HAVE_CURL)
    if (spec.url.empty() || spec.contentLength <= 0 || spec.durationMs < 0) {
        return failure("invalid remote audio stream");
    }
    HttpByteSourceOptions sourceOptions;
    sourceOptions.url = spec.url;
    sourceOptions.userAgent = spec.userAgent;
    sourceOptions.contentLength = spec.contentLength;
    sourceOptions.allowInsecureLoopback = spec.allowInsecureLoopback;
    auto source = std::make_unique<HttpByteSource>(std::move(sourceOptions));
    auto opened = impl->webm.open(std::move(source), spec.durationMs);
    if (!opened.has_value()) {
        return opened;
    }
    impl->backend = Impl::Backend::RemoteWebm;
    impl->info.opus = true;
    impl->info.sourceSampleRate = kOutputSampleRate;
    impl->info.sourceChannels = 2;
    impl->info.durationMs = impl->webm.durationMs();
    impl->decodedFrames = 0;
    impl->seekBaseFrames = 0;
    return {};
#else
    (void)spec;
    return failure("remote audio is not available in this build");
#endif
}

Outcome<void> Decoder::seekMs(int64_t positionMs) {
    if (!isOpen()) {
        return failure("decoder is not open");
    }

    if (positionMs < 0) {
        positionMs = 0;
    }

    if (impl->backend == Impl::Backend::RemoteWebm) {
        auto seekResult = impl->webm.seekMs(positionMs);
        if (!seekResult.has_value()) {
            return seekResult;
        }
        const int64_t targetFrame = positionMs * kOutputSampleRate / 1000;
        impl->seekBaseFrames = targetFrame;
        impl->decodedFrames = targetFrame;
        return {};
    }

    if (impl->backend == Impl::Backend::OpusFile) {
        int64_t target = positionMs * 48000 / 1000;
        const auto total = opusFilePcmTotal(impl->opus);
        if (total >= 0 && target > total) {
            target = total;
        }

        if (!opusFileSeek(impl->opus, target)) {
            return failure("opus seek failed");
        }

        impl->seekBaseFrames = target;
        impl->decodedFrames = target;
        return {};
    }

    const auto targetFrame = static_cast<uint64_t>(positionMs * kOutputSampleRate / 1000);
    if (!maDecoderSeek(impl->miniAudio, targetFrame)) {
        return failure("audio seek failed");
    }

    impl->seekBaseFrames = static_cast<int64_t>(targetFrame);
    impl->decodedFrames = static_cast<int64_t>(targetFrame);
    return {};
}

Outcome<uint32_t> Decoder::decode(std::span<int16_t> output) {
    if (!isOpen()) {
        return failure("decoder is not open");
    }

    if (output.size() < 2) {
        return 0u;
    }

    if (impl->backend == Impl::Backend::RemoteWebm) {
        auto decoded = impl->webm.decode(output);
        if (!decoded.has_value()) {
            return std::unexpected(decoded.error());
        }
        impl->decodedFrames += static_cast<int64_t>(*decoded);
        return *decoded;
    }

    if (impl->backend == Impl::Backend::OpusFile) {
        const auto result = opusFileReadStereo(impl->opus, output);
        if (result < 0) {
            return failure("opus decode failed");
        }
        impl->decodedFrames += result;
        return static_cast<uint32_t>(result);
    }

    const auto framesRead = maDecoderRead(impl->miniAudio, output);
    if (framesRead < 0) {
        return failure("audio decode failed");
    }

    impl->decodedFrames += framesRead;
    return static_cast<uint32_t>(framesRead);
}

void Decoder::close() {
    impl->close();
}

bool Decoder::isOpen() const {
    return impl->backend != Impl::Backend::None;
}

DecoderFormat Decoder::format() const {
    return impl->info;
}

int64_t Decoder::positionMs() const {
    if (!isOpen()) {
        return 0;
    }

    return impl->decodedFrames * 1000 / kOutputSampleRate;
}

uint32_t Decoder::outputSampleRate() const {
    return kOutputSampleRate;
}

}
