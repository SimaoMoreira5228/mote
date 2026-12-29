#include "ui/remote_artwork.hpp"

#include "core/bytes.hpp"
#include "core/signal.hpp"
#include "media/artwork.hpp"
#include "remote/http_client.hpp"

#include <safe/guarded.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mote {

namespace {

constexpr size_t kMaxQueued = 32;
constexpr size_t kMaxRequested = 512;
constexpr size_t kMaxImageBytes = 512 * 1024;
constexpr uint32_t kTargetSize = 128;

struct RequestWork {
    bool stop = false;
    std::string url;
    HttpClient http;
    std::optional<std::shared_ptr<std::atomic<bool>>> cancel;
};

bool containsRequested(const std::vector<std::string>& requested, std::string_view url) {
    for (const auto& entry : requested) {
        if (entry == url) {
            return true;
        }
    }
    return false;
}

void eraseRequested(std::vector<std::string>& requested, std::string_view url) {
    for (size_t index = 0; index < requested.size(); ++index) {
        if (requested[index] == url) {
            requested.erase(requested.begin() + static_cast<std::ptrdiff_t>(index));
            return;
        }
    }
}

struct ArtworkState {
    HttpClient http;
    std::deque<std::string> queue;
    std::vector<std::string> requested;
    std::shared_ptr<std::atomic<bool>> cancelRequest = std::make_shared<std::atomic<bool>>(false);
    bool stopping = false;
    bool started = false;
};

__unsafe void invokeArtworkCallback(
    std::intptr_t callbackAddress,
    std::intptr_t contextAddress,
    std::string url,
    std::vector<uint8_t> rgba
) {
    using Callback = void (*)(void*, std::string, std::vector<uint8_t>);
    auto callback = reinterpret_cast<Callback>(callbackAddress);
    if (callback != nullptr) {
        callback(reinterpret_cast<void*>(contextAddress), std::move(url), std::move(rgba));
    }
}

}

struct RemoteArtwork::Impl {
    __unsafe Impl(Callback callback, void* context, bool allowLoopback) :
        callbackAddress(reinterpret_cast<std::intptr_t>(callback)),
        contextAddress(reinterpret_cast<std::intptr_t>(context)) {
        auto guard = state.lock();
        guard.get().http = HttpClient(allowLoopback);
    }

    ~Impl() {
        requestStop();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void request(std::string_view url) {
        if (url.empty() || url.size() > 4096) {
            return;
        }
        const std::string target(url);
        bool startWorker = false;
        bool queued = false;
        {
            auto guard = state.lock();
            auto& shared = guard.get();
            if (shared.stopping || shared.queue.size() >= kMaxQueued ||
                shared.requested.size() >= kMaxRequested) {
                return;
            }
            if (containsRequested(shared.requested, target)) {
                return;
            }
            shared.requested.push_back(target);
            shared.queue.push_back(target);
            if (!shared.started) {
                shared.started = true;
                startWorker = true;
            }
            queued = true;
        }
        if (startWorker) {
            // Thread bootstrap is a runtime boundary that cannot capture this in checked code.
            __unsafe { worker = std::jthread(&Impl::run, this); }
        }
        if (queued) {
            signal.notify();
        }
    }

    void complete(std::string_view url) {
        auto guard = state.lock();
        auto& shared = guard.get();
        eraseRequested(shared.requested, url);
    }

    void clearPending() {
        auto guard = state.lock();
        auto& shared = guard.get();
        const size_t count = shared.queue.size();
        for (size_t index = 0; index < count; ++index) {
            const std::string target = shared.queue[index];
            eraseRequested(shared.requested, target);
        }
        shared.queue.clear();
    }

  private:
    void requestStop() {
        {
            auto guard = state.lock();
            auto& shared = guard.get();
            shared.stopping = true;
            shared.cancelRequest->store(true, std::memory_order_release);
        }
        signal.notify();
    }

    RequestWork takeWork() {
        for (;;) {
            {
                auto guard = state.lock();
                auto& shared = guard.get();
                if (shared.stopping) {
                    RequestWork result;
                    result.stop = true;
                    return result;
                }
                if (!shared.queue.empty()) {
                    RequestWork result;
                    result.url = std::move(shared.queue.front());
                    shared.queue.pop_front();
                    result.http = shared.http;
                    const std::shared_ptr<std::atomic<bool>> cancel = shared.cancelRequest;
                    result.cancel = cancel;
                    shared.cancelRequest->store(false, std::memory_order_release);
                    return result;
                }
            }
            const auto seen = signal.current();
            {
                auto guard = state.lock();
                const auto& shared = guard.get();
                if (shared.stopping || !shared.queue.empty()) {
                    continue;
                }
            }
            signal.wait(seen);
        }
    }

    void run() {
        for (;;) {
            auto work = takeWork();
            if (work.stop) {
                return;
            }

            HttpRequest request;
            request.method = "GET";
            request.url = work.url;
            request.headers.push_back("Accept: image/webp,image/png,image/jpeg,image/*;q=0.8");
            request.timeoutMs = 10000;
            request.connectTimeoutMs = 5000;
            request.maxResponseBytes = kMaxImageBytes;
            if (work.cancel.has_value()) {
                const auto cancelToken = *work.cancel;
                request.cancel = cancelToken;
            }
            auto response = work.http.send(request);

            std::vector<uint8_t> rgba;
            if (response.has_value() && response->status == 200 && !response->body.empty()) {
                auto encoded = bytesFromText(response->body);
                auto decoded = decodeArtwork(encoded, kTargetSize);
                if (decoded.has_value()) {
                    rgba = std::move(decoded->rgba);
                }
            }

            {
                auto guard = state.lock();
                if (guard.get().stopping) {
                    return;
                }
            }
            invokeArtworkCallback(
                callbackAddress,
                contextAddress,
                std::move(work.url),
                std::move(rgba)
            );
        }
    }

    std::intptr_t callbackAddress = 0;
    std::intptr_t contextAddress = 0;
    safe::guarded<ArtworkState> state;
    Signal signal;
    std::jthread worker;
};

RemoteArtwork::RemoteArtwork(Callback callback, void* context, bool allowInsecureLoopback) :
    impl(std::make_unique<Impl>(callback, context, allowInsecureLoopback)) {
}

RemoteArtwork::~RemoteArtwork() = default;

void RemoteArtwork::request(std::string_view url) {
    impl->request(url);
}

void RemoteArtwork::complete(std::string_view url) {
    impl->complete(url);
}

void RemoteArtwork::clearPending() {
    impl->clearPending();
}

}
