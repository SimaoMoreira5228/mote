#include "ui/artwork/cache.hpp"

#include "media/artwork.hpp"
#if defined(MOTE_HAVE_CURL)
#include "ui/artwork/remote.hpp"
#endif
#include "ui/draw.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>

namespace mote {

namespace {

constexpr uint32_t kThumbnailSize = 128;

// SDL is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t
createTextureHandle(std::intptr_t renderer, uint32_t width, uint32_t height) {
    if (renderer == 0) {
        return 0;
    }
    auto* texture = SDL_CreateTexture(
        reinterpret_cast<SDL_Renderer*>(renderer),
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STATIC,
        static_cast<int>(width),
        static_cast<int>(height)
    );
    return reinterpret_cast<std::intptr_t>(texture);
}

__unsafe void destroyTextureHandle(std::intptr_t texture) {
    if (texture != 0) {
        SDL_DestroyTexture(reinterpret_cast<SDL_Texture*>(texture));
    }
}

__unsafe bool updateTextureBytes(
    std::intptr_t texture,
    std::intptr_t renderer,
    const std::vector<uint8_t>& rgba,
    uint32_t width
) {
    if (texture == 0 || renderer == 0) {
        return false;
    }
    if (!SDL_UpdateTexture(
            reinterpret_cast<SDL_Texture*>(texture),
            nullptr,
            rgba.data(),
            static_cast<int>(width * 4)
        )) {
        return false;
    }
    SDL_SetTextureBlendMode(reinterpret_cast<SDL_Texture*>(texture), SDL_BLENDMODE_BLEND);
    return true;
}

__unsafe void drawTextureHandle(std::intptr_t renderer, std::intptr_t texture, Rect area) {
    if (renderer == 0 || texture == 0) {
        return;
    }
    const SDL_FRect destination{area.x, area.y, area.w, area.h};
    SDL_RenderTexture(
        reinterpret_cast<SDL_Renderer*>(renderer),
        reinterpret_cast<SDL_Texture*>(texture),
        nullptr,
        &destination
    );
}

}

ArtworkCache::ArtworkCache(size_t maxByteBudget) : maxBytes(maxByteBudget) {
}

ArtworkCache::~ArtworkCache() {
    release();
}

void destroyEntry(ArtworkCache::Entry& entry, size_t& usedBytes) {
    if (entry.texture != 0) {
        destroyTextureHandle(entry.texture);
        entry.texture = 0;
    }
    usedBytes -= std::min(usedBytes, entry.bytes);
    entry.bytes = 0;
}

void ArtworkCache::evictUntil(size_t incomingBytes) {
    while (usedBytes + incomingBytes > maxBytes) {
        size_t candidate = entries.size();
        for (size_t index = 0; index < entries.size(); ++index) {
            if (entries[index].texture == 0) {
                continue;
            }
            if (candidate == entries.size() ||
                entries[index].lastUsed < entries[candidate].lastUsed) {
                candidate = index;
            }
        }
        if (candidate == entries.size()) {
            break;
        }
        destroyEntry(entries[candidate], usedBytes);
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(candidate));
    }

    while (entries.size() >= 64) {
        size_t victim = 0;
        for (size_t index = 0; index < entries.size(); ++index) {
            if (entries[index].failed || entries[index].texture == 0) {
                victim = index;
                break;
            }
            if (entries[index].lastUsed < entries[victim].lastUsed) {
                victim = index;
            }
        }
        destroyEntry(entries[victim], usedBytes);
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(victim));
    }
}

std::intptr_t ArtworkCache::texture(Renderer& renderer, Library& library, std::string_view hash) {
    if (hash.empty()) {
        return 0;
    }

    const uint64_t now = ++clock;
    for (auto& entry : entries) {
        if (entry.hash == hash) {
            entry.lastUsed = now;
            return entry.texture;
        }
    }

    evictUntil(static_cast<size_t>(kThumbnailSize) * kThumbnailSize * 4);

    Entry entry;
    entry.hash = std::string(hash);
    entry.lastUsed = now;

    auto blobResult = library.getArtwork(hash);
    if (!blobResult.has_value()) {
        entry.failed = true;
        entries.push_back(std::move(entry));
        return 0;
    }

    auto imageResult = decodeArtwork(*blobResult, kThumbnailSize);
    if (!imageResult.has_value()) {
        entry.failed = true;
        entries.push_back(std::move(entry));
        return 0;
    }

    const auto textureHandle =
        createTextureHandle(renderer.rendererHandle(), kThumbnailSize, kThumbnailSize);
    if (textureHandle == 0) {
        entry.failed = true;
        entries.push_back(std::move(entry));
        return 0;
    }

    const auto& image = *imageResult;
    if (!updateTextureBytes(textureHandle, renderer.rendererHandle(), image.rgba, image.width)) {
        destroyTextureHandle(textureHandle);
        entry.failed = true;
        entries.push_back(std::move(entry));
        return 0;
    }

    entry.texture = textureHandle;
    entry.bytes = image.rgba.size();
    usedBytes += entry.bytes;
    const auto result = entry.texture;
    entries.push_back(std::move(entry));
    return result;
}

bool ArtworkCache::hasRemote(std::string_view key) const {
    if (key.empty()) {
        return true;
    }
    for (const auto& entry : entries) {
        if (entry.hash == key) {
            return true;
        }
    }
    return false;
}

void ArtworkCache::markRemoteFailed(std::string_view key) {
    if (key.empty()) {
        return;
    }
    for (const auto& entry : entries) {
        if (entry.hash == key) {
            return;
        }
    }
    if (entries.size() >= 64) {
        evictUntil(0);
    }
    Entry entry;
    entry.hash = std::string(key);
    entry.failed = true;
    entry.remote = true;
    entry.lastUsed = ++clock;
    entries.push_back(std::move(entry));
}

void ArtworkCache::storeRemoteImage(
    Renderer& renderer,
    std::string_view key,
    const std::vector<uint8_t>& rgba,
    uint32_t width,
    uint32_t height
) {
    if (key.empty() || width == 0 || height == 0 ||
        rgba.size() != static_cast<size_t>(width) * height * 4) {
        markRemoteFailed(key);
        return;
    }
    for (const auto& entry : entries) {
        if (entry.hash == key) {
            return;
        }
    }
    const auto incomingBytes = rgba.size();
    evictUntil(incomingBytes);

    Entry entry;
    entry.hash = std::string(key);
    entry.lastUsed = ++clock;
    entry.remote = true;
    const auto textureHandle = createTextureHandle(renderer.rendererHandle(), width, height);
    if (textureHandle == 0 ||
        !updateTextureBytes(textureHandle, renderer.rendererHandle(), rgba, width)) {
        if (textureHandle != 0) {
            destroyTextureHandle(textureHandle);
        }
        entry.failed = true;
        entries.push_back(std::move(entry));
        return;
    }
    entry.texture = textureHandle;
    entry.bytes = incomingBytes;
    usedBytes += incomingBytes;
    entries.push_back(std::move(entry));
}

void ArtworkCache::drawRemote(Ui& ui, Rect area, std::string_view key, uint64_t seed) {
    for (auto& entry : entries) {
        if (entry.hash == key && entry.texture != 0) {
            entry.lastUsed = ++clock;
            drawTextureHandle(ui.renderer().rendererHandle(), entry.texture, area);
            return;
        }
    }
    drawPlaceholderArtwork(ui.renderer(), area, seed);
}

void ArtworkCache::release() {
    for (auto& entry : entries) {
        destroyEntry(entry, usedBytes);
    }
    entries.clear();
    usedBytes = 0;
}

void ArtworkCache::releaseRemote() {
    size_t index = 0;
    while (index < entries.size()) {
        if (!entries[index].remote) {
            ++index;
            continue;
        }
        destroyEntry(entries[index], usedBytes);
        entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

size_t ArtworkCache::bytesUsed() const {
    return usedBytes;
}

void ArtworkCache::draw(Ui& ui, Library& library, Rect area, std::string_view hash, uint64_t seed) {
    if (hash.empty()) {
        drawPlaceholderArtwork(ui.renderer(), area, seed);
        return;
    }
    const auto art = texture(ui.renderer(), library, hash);
    if (art == 0) {
        drawPlaceholderArtwork(ui.renderer(), area, seed);
        return;
    }
    drawTextureHandle(ui.renderer().rendererHandle(), art, area);
}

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
) {
    if (!remoteUrl.empty()) {
        if (remoteArtworkEnabled) {
            if (remoteArtwork != nullptr && !cache.hasRemote(remoteUrl)) {
                remoteArtwork->request(remoteUrl);
            }
            cache.drawRemote(ui, area, remoteUrl, seed);
        } else {
            cache.draw(ui, library, area, {}, seed);
        }
        return;
    }
    cache.draw(ui, library, area, artworkHash, seed);
}
#else
void drawArtwork(
    ArtworkCache& cache,
    Ui& ui,
    Library& library,
    Rect area,
    std::string_view artworkHash,
    uint64_t seed
) {
    cache.draw(ui, library, area, artworkHash, seed);
}
#endif

}
