#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

class RemoteArtwork {
  public:
    using Callback = void (*)(void* context, std::string url, std::vector<uint8_t> rgba);

    __unsafe explicit RemoteArtwork(
        Callback callback,
        void* context,
        bool allowInsecureLoopback = false
    );
    ~RemoteArtwork();

    RemoteArtwork(const RemoteArtwork&) = delete;
    RemoteArtwork& operator=(const RemoteArtwork&) = delete;

    void request(std::string_view url);
    void complete(std::string_view url);
    void clearPending();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
