#include "remote/download.hpp"

#include "audio/webm_opus.hpp"
#include "core/bytes.hpp"
#include "core/path.hpp"
#include "media/metadata.hpp"
#include "media/ogg_opus_writer.hpp"
#include "remote/range_source.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace mote {

namespace {

constexpr size_t kMaxComponentBytes = 120;
constexpr size_t kMaxCoverBytes = 512 * 1024;

bool canceled(const std::shared_ptr<std::atomic<bool>>& cancel) {
    return cancel && cancel->load(std::memory_order_acquire);
}

std::string sanitizeComponent(std::string_view input, std::string_view fallback) {
    std::string output;
    output.reserve(input.size());
    for (const auto raw : input) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F || character == '/' || character == '\\' ||
            character == ':' || character == '*' || character == '?' || character == '"' ||
            character == '<' || character == '>' || character == '|') {
            output.push_back('_');
        } else {
            output.push_back(raw);
        }
    }
    if (output.size() > kMaxComponentBytes) {
        output.resize(kMaxComponentBytes);
        while (!output.empty() && (static_cast<unsigned char>(output.back()) & 0xC0) == 0x80) {
            output.pop_back();
        }
    }
    while (!output.empty() && (output.front() == ' ' || output.front() == '.')) {
        output.erase(0, 1);
    }
    while (!output.empty() && (output.back() == ' ' || output.back() == '.')) {
        output.pop_back();
    }
    if (output.empty() || output == "." || output == "..") {
        return std::string(fallback);
    }
    return output;
}

std::string imageMimeFromBytes(const std::vector<uint8_t>& bytes) {
    const auto data = std::span<const uint8_t>(bytes);
    if (data.size() >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        return "image/jpeg";
    }
    if (bytesStartWith(data, "\x89PNG\r\n\x1a\n")) {
        return "image/png";
    }
    return {};
}

std::filesystem::path targetPathFor(const std::filesystem::path& root, const RemoteTrack& track) {
    const auto artist = sanitizeComponent(track.artist, "Unknown Artist");
    const auto album = sanitizeComponent(track.album, "Singles");
    const auto title = sanitizeComponent(track.title, track.id.empty() ? "Untitled" : track.id);
    const auto id = sanitizeComponent(track.id, "track");
    auto directory = root / pathFromUtf8(artist) / pathFromUtf8(album);
    auto candidate = directory / pathFromUtf8(title + ".opus");
    std::error_code error;
    if (std::filesystem::exists(candidate, error) && !error) {
        auto existing = readMetadata(utf8FromPath(candidate));
        if (!existing.has_value() || existing->sourceId != track.id) {
            candidate = directory / pathFromUtf8(title + " [" + id + "].opus");
        }
    }
    return candidate;
}

void cleanupDownload(
    OggOpusWriter& writer,
    WebmOpusDecoder& demuxer,
    const std::filesystem::path& temp
) {
    writer.close();
    demuxer.close();
    std::error_code removeError;
    std::filesystem::remove(temp, removeError);
}

}

RemoteDownloader::RemoteDownloader(YouTubeMusicConfig clientConfig, bool allowLoopback) :
    http(allowLoopback), config(std::move(clientConfig)), allowInsecureLoopback(allowLoopback) {
}

RemoteDownloader::~RemoteDownloader() = default;

Outcome<std::vector<uint8_t>> RemoteDownloader::fetchCover(
    const std::string& url,
    std::string& mime,
    const std::shared_ptr<std::atomic<bool>>& cancel
) const {
    mime.clear();
    if (url.empty()) {
        return std::vector<uint8_t>();
    }
    HttpRequest request;
    request.method = "GET";
    request.url = url;
    request.headers.push_back("Accept: image/jpeg,image/png");
    request.timeoutMs = 10000;
    request.connectTimeoutMs = 5000;
    request.maxResponseBytes = kMaxCoverBytes;
    request.followRedirects = true;
    if (cancel) {
        request.cancel = cancel;
    }
    auto response = http.send(request);
    if (!response.has_value()) {
        if (canceled(cancel)) {
            return failure("download canceled");
        }
        return std::vector<uint8_t>();
    }
    if (response->status != 200 || response->body.empty()) {
        return std::vector<uint8_t>();
    }
    auto bytes = bytesFromText(response->body);
    mime = imageMimeFromBytes(bytes);
    if (mime.empty()) {
        bytes.clear();
    }
    return bytes;
}

Outcome<RemoteDownloadResult> RemoteDownloader::download(
    const RemoteTrack& track,
    const std::string& rootDirectory,
    std::shared_ptr<std::atomic<bool>> cancel
) {
    if (track.id.empty() || rootDirectory.empty()) {
        return failure("invalid download request");
    }
    if (canceled(cancel)) {
        return failure("download canceled");
    }

    YouTubeMusicClient client(http, config, YouTubeMusicAuth{});
    if (visitorData.empty()) {
        auto visitor = client.visitorId();
        if (!visitor.has_value()) {
            return std::unexpected(visitor.error());
        }
        visitorData = std::move(*visitor);
    }
    auto stream = client.resolveAudioStream(track.id, visitorData);
    if (!stream.has_value()) {
        return std::unexpected(stream.error());
    }
    if (canceled(cancel)) {
        return failure("download canceled");
    }

    std::string coverMime;
    const std::string thumbnailUrl = track.thumbnailUrl;
    auto cover = fetchCover(thumbnailUrl, coverMime, cancel);
    if (!cover.has_value()) {
        return std::unexpected(cover.error());
    }
    if (canceled(cancel)) {
        return failure("download canceled");
    }

    const auto root = pathFromUtf8(rootDirectory);
    const auto target = targetPathFor(root, track);
    const auto temp = pathFromUtf8(utf8FromPath(target) + ".part");
    std::error_code error;
    std::filesystem::create_directories(target.parent_path(), error);
    if (error) {
        return failure("cannot create download folder: " + error.message());
    }
    std::filesystem::remove(temp, error);
    error = std::error_code();

    auto source = std::make_unique<HttpByteSource>(HttpByteSourceOptions{
        stream->url,
        stream->userAgent,
        stream->contentLength,
        allowInsecureLoopback,
    });
    WebmOpusDecoder demuxer;
    auto opened = demuxer.open(std::move(source), stream->durationMs);
    if (!opened.has_value()) {
        return std::unexpected(opened.error());
    }

    OggOpusMetadata metadata;
    metadata.title = track.title;
    metadata.artist = track.artist;
    metadata.album = track.album;
    metadata.albumArtist = track.artist;
    metadata.sourceId = track.id;
    metadata.coverMime = coverMime;
    metadata.coverArt = std::move(*cover);

    OggOpusWriter writer;
    const auto tempText = utf8FromPath(temp);
    auto writeOpened = writer.open(tempText, demuxer.opusHead(), metadata);
    if (!writeOpened.has_value()) {
        demuxer.close();
        return std::unexpected(writeOpened.error());
    }

    std::vector<uint8_t> packet;
    for (;;) {
        if (canceled(cancel)) {
            cleanupDownload(writer, demuxer, temp);
            return failure("download canceled");
        }
        int64_t timestampMs = 0;
        auto next = demuxer.readPacket(packet, timestampMs);
        (void)timestampMs;
        if (!next.has_value()) {
            cleanupDownload(writer, demuxer, temp);
            return std::unexpected(next.error());
        }
        if (!*next) {
            break;
        }
        auto written = writer.writePacket(packet);
        if (!written.has_value()) {
            cleanupDownload(writer, demuxer, temp);
            return std::unexpected(written.error());
        }
    }
    auto finished = writer.finish();
    if (!finished.has_value()) {
        cleanupDownload(writer, demuxer, temp);
        return std::unexpected(finished.error());
    }
    demuxer.close();

    std::filesystem::rename(temp, target, error);
    if (error) {
        std::error_code retryError;
        std::filesystem::remove(target, retryError);
        retryError = std::error_code();
        std::filesystem::rename(temp, target, retryError);
        error = retryError;
    }
    if (error) {
        std::error_code removeError;
        std::filesystem::remove(temp, removeError);
        return failure("cannot save download: " + error.message());
    }
    return RemoteDownloadResult{utf8FromPath(target)};
}

}
