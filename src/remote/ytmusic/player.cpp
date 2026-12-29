#include "remote/ytmusic/response.hpp"

#include "remote/ytmusic/response_internal.hpp"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace mote {

using namespace ytmusic_response_detail;

namespace {

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool fillRandomBytes(std::span<uint8_t> output) {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    static constexpr unsigned char kPersonalization[] = "mote";
    const bool seeded = mbedtls_ctr_drbg_seed(
                            &drbg,
                            mbedtls_entropy_func,
                            &entropy,
                            kPersonalization,
                            sizeof(kPersonalization) - 1
                        ) == 0;
    const bool generated =
        seeded && mbedtls_ctr_drbg_random(&drbg, output.data(), output.size()) == 0;
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return generated;
}

int64_t parseInt64Member(const JsonValue& object, std::string_view key) {
    const auto value = object.member(key);
    if (!value.valid()) {
        return 0;
    }
    if (value.isInt()) {
        const auto number = value.intValue();
        return number > 0 ? number : 0;
    }
    if (value.isString()) {
        const auto text = value.stringValue();
        if (text.empty()) {
            return 0;
        }
        const auto parsed = std::strtoll(text.c_str(), nullptr, 10);
        return parsed > 0 ? parsed : 0;
    }
    return 0;
}
}

Outcome<RemoteAudioStream>
parsePlayerAudioResponse(const HttpResponse& response, int64_t fallbackDurationMs) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto root = docResult->root();
    const auto playability = root.member("playabilityStatus");
    if (playability.isObject()) {
        const auto status = playability.member("status").stringValue();
        if (!status.empty() && status != "OK") {
            const auto reasonValue = playability.member("reason");
            auto reason = reasonValue.stringValue();
            if (reason.empty()) {
                reason = textFromRuns(reasonValue);
            }
            std::string message = "playback unavailable (" + status + ")";
            if (!reason.empty()) {
                message += ": " + reason;
            }
            return failure(message);
        }
    }

    const auto streaming = root.member("streamingData");
    const auto formats = streaming.member("adaptiveFormats");
    if (!formats.isArray()) {
        return failure("playback response has no audio formats");
    }
    JsonValue chosen;
    int64_t chosenBitrate = -1;
    for (size_t index = 0; index < formats.arraySize(); ++index) {
        const auto format = formats.arrayAt(index);
        if (!format.isObject()) {
            continue;
        }
        const auto mime = format.member("mimeType").stringValue();
        const auto url = format.member("url").stringValue();
        if (mime.rfind("audio/webm", 0) != 0 || mime.find("opus") == std::string::npos ||
            url.empty() || url.size() > 8192) {
            continue;
        }
        bool validUrl = true;
        for (const auto raw : url) {
            const auto character = static_cast<unsigned char>(raw);
            if (character < 0x20 || character == 0x7F || character == ' ') {
                validUrl = false;
                break;
            }
        }
        if (!validUrl) {
            continue;
        }
        const auto average = parseInt64Member(format, "averageBitrate");
        const auto bitrate = average > 0 ? average : parseInt64Member(format, "bitrate");
        const bool newUnderCap = bitrate > 0 && bitrate <= 160000;
        const bool currentUnderCap = chosenBitrate > 0 && chosenBitrate <= 160000;
        bool better = !chosen.valid();
        if (!better && newUnderCap != currentUnderCap) {
            better = newUnderCap;
        } else if (!better && newUnderCap) {
            better = bitrate > chosenBitrate;
        } else if (!better) {
            better = bitrate > 0 && (chosenBitrate <= 0 || bitrate < chosenBitrate);
        }
        if (better) {
            chosen = format;
            chosenBitrate = bitrate;
        }
    }
    if (!chosen.valid()) {
        return failure("playback response has no playable audio stream");
    }

    RemoteAudioStream stream;
    stream.url = chosen.member("url").stringValue();
    stream.mimeType = chosen.member("mimeType").stringValue();
    stream.itag = static_cast<int>(parseInt64Member(chosen, "itag"));
    stream.contentLength = parseInt64Member(chosen, "contentLength");
    if (stream.contentLength <= 0 || stream.contentLength > 64LL * 1024 * 1024) {
        return failure("playback stream has invalid length");
    }
    stream.durationMs = parseInt64Member(chosen, "approxDurationMs");
    if (stream.durationMs <= 0) {
        const auto details = root.member("videoDetails");
        const auto seconds = parseInt64Member(details, "lengthSeconds");
        stream.durationMs = seconds > 0 ? seconds * 1000 : fallbackDurationMs;
    }
    return stream;
}

Outcome<std::string> parseCreatedPlaylistId(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto id = findStringValue(docResult->root(), "playlistId", 0);
    if (id.empty()) {
        return failure("playlist response missing id");
    }
    return id;
}

Outcome<std::string> parsePlaybackTrackingUrl(const HttpResponse& response) {
    auto docResult = parseJsonDocument(response);
    if (!docResult.has_value()) {
        return std::unexpected(docResult.error());
    }
    const auto tracking = docResult->root().member("playbackTracking");
    const auto playback = tracking.member("videostatsPlaybackUrl");
    const auto trackingUrl = playback.member("baseUrl").stringValue();
    if (trackingUrl.empty()) {
        return failure("player response missing playback tracking url");
    }
    return trackingUrl;
}

Outcome<std::string> generateClientPlaybackNonce() {
    static constexpr std::string_view kCpnAlphabet =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    std::array<uint8_t, 16> randomBytes{};
    if (!fillRandomBytes(randomBytes)) {
        return failure("random source initialization failed");
    }
    std::string nonce;
    nonce.reserve(16);
    for (const auto byte : randomBytes) {
        nonce.push_back(kCpnAlphabet[byte & 63]);
    }
    return nonce;
}
}
