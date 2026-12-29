#pragma once

#include "library/library.hpp"
#include "ui/renderer.hpp"
#include "ui/theme.hpp"
#include "ui/ui.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

#if defined(MOTE_HAVE_CURL)
class RemoteArtwork;
#endif

class ArtworkCache {
  public:
    explicit ArtworkCache(size_t maxBytes = 1024 * 1024);
    ~ArtworkCache();

    ArtworkCache(const ArtworkCache&) = delete;
    ArtworkCache& operator=(const ArtworkCache&) = delete;

    void release();
    void releaseRemote();
    size_t bytesUsed() const;
    void draw(Ui& ui, Library& library, Rect area, std::string_view hash, uint64_t seed);
    bool hasRemote(std::string_view key) const;
    void markRemoteFailed(std::string_view key);
    void storeRemoteImage(
        Renderer& renderer,
        std::string_view key,
        const std::vector<uint8_t>& rgba,
        uint32_t width,
        uint32_t height
    );
    void drawRemote(Ui& ui, Rect area, std::string_view key, uint64_t seed);

  public:
    struct Entry {
        std::string hash;
        std::intptr_t texture = 0;
        size_t bytes = 0;
        uint64_t lastUsed = 0;
        bool failed = false;
        bool remote = false;
    };

  private:
    std::vector<Entry> entries;
    size_t maxBytes = 0;
    size_t usedBytes = 0;
    uint64_t clock = 0;

    std::intptr_t texture(Renderer& renderer, Library& library, std::string_view hash);
    void evictUntil(size_t incomingBytes);
};

#if defined(MOTE_HAVE_CURL)
void drawArtwork(
    ArtworkCache& cache,
    Ui& ui,
    Library& library,
    RemoteArtwork* remoteArtwork,
    bool remoteArtworkEnabled,
    Rect area,
    std::string_view artworkHash,
    std::string_view remoteUrl,
    uint64_t seed
);
#else
void drawArtwork(
    ArtworkCache& cache,
    Ui& ui,
    Library& library,
    Rect area,
    std::string_view artworkHash,
    uint64_t seed
);
#endif

}
