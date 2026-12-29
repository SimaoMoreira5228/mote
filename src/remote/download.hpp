#pragma once

#include "core/outcome.hpp"
#include "remote/http/client.hpp"
#include "remote/ytmusic/mod.hpp"

#include <atomic>
#include <memory>
#include <string>

namespace mote {

struct RemoteDownloadResult {
    std::string path;
};

class RemoteDownloader {
  public:
    explicit RemoteDownloader(
        YouTubeMusicConfig config = YouTubeMusicConfig{},
        bool allowInsecureLoopback = false
    );
    ~RemoteDownloader();

    RemoteDownloader(const RemoteDownloader&) = delete;
    RemoteDownloader& operator=(const RemoteDownloader&) = delete;

    Outcome<RemoteDownloadResult> download(
        const RemoteTrack& track,
        const std::string& rootDirectory,
        std::shared_ptr<std::atomic<bool>> cancel = nullptr
    );

  private:
    Outcome<std::vector<uint8_t>> fetchCover(
        const std::string& url,
        std::string& mime,
        const std::shared_ptr<std::atomic<bool>>& cancel
    ) const;

    HttpClient http;
    YouTubeMusicConfig config;
    std::string visitorData;
    bool allowInsecureLoopback = false;
};

}
