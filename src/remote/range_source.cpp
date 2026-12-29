#include "remote/range_source.hpp"

#include "core/signal.hpp"
#include "remote/http_client.hpp"

#include <safe/guarded.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mote {

namespace {

constexpr size_t kBufferBytes = 256 * 1024;
constexpr size_t kChunkBytes = 128 * 1024;

struct StreamState {
    HttpByteSourceOptions options;
    uint64_t totalSize = 0;
    std::vector<uint8_t> buffer;
    uint64_t baseOffset = 0;
    size_t begin = 0;
    size_t end = 0;
    uint64_t generation = 1;
    uint64_t activeGeneration = 0;
    bool eof = false;
    bool stopping = false;
    bool fatalConfig = false;
    std::string errorText;
    std::shared_ptr<std::atomic<bool>> cancelRequest = std::make_shared<std::atomic<bool>>(false);
};

}

struct HttpByteSource::Impl {
    explicit Impl(HttpByteSourceOptions sourceOptions) :
        allowLoopback(sourceOptions.allowInsecureLoopback) {
        {
            auto guard = state.lock();
            auto& shared = guard.get();
            shared.options = std::move(sourceOptions);
            shared.totalSize = shared.options.contentLength > 0
                ? static_cast<uint64_t>(shared.options.contentLength)
                : 0;
            shared.buffer.resize(kBufferBytes);
            shared.cancelRequest = std::make_shared<std::atomic<bool>>(false);
            if (shared.options.url.empty() || shared.options.url.size() > 8192 ||
                shared.totalSize == 0 || shared.totalSize > 64ULL * 1024 * 1024) {
                shared.errorText = "invalid audio stream";
                shared.fatalConfig = true;
            }
        }
        // Thread bootstrap is a runtime boundary that cannot capture this in checked code.
        __unsafe { worker = std::jthread(&Impl::run, this); }
    }

    ~Impl() {
        requestStop();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    Outcome<void> resetStream(uint64_t offset) {
        {
            auto guard = state.lock();
            auto& shared = guard.get();
            if (offset > shared.totalSize) {
                return failure("audio stream seek out of range");
            }
            ++shared.generation;
            shared.baseOffset = offset;
            shared.begin = 0;
            shared.end = 0;
            shared.eof = offset >= shared.totalSize;
            shared.errorText.clear();
            shared.cancelRequest->store(true, std::memory_order_release);
        }
        signal.notify();
        return {};
    }

    Outcome<size_t> readStream(std::span<uint8_t> output) {
        if (output.empty()) {
            return size_t(0);
        }
        for (;;) {
            bool consumed = false;
            size_t count = 0;
            {
                auto guard = state.lock();
                auto& shared = guard.get();
                if (!shared.errorText.empty()) {
                    return failure(shared.errorText);
                }
                if (shared.begin < shared.end) {
                    const auto available = shared.end - shared.begin;
                    count = std::min(output.size(), available);
                    for (size_t index = 0; index < count; ++index) {
                        output[index] = shared.buffer[shared.begin + index];
                    }
                    shared.begin += count;
                    if (shared.begin == shared.end) {
                        shared.baseOffset += shared.end;
                        shared.begin = 0;
                        shared.end = 0;
                    }
                    consumed = true;
                } else if (shared.eof || shared.stopping) {
                    return size_t(0);
                }
            }
            if (consumed) {
                signal.notify();
                return count;
            }

            const auto seen = signal.current();
            {
                auto guard = state.lock();
                const auto& shared = guard.get();
                if (shared.begin < shared.end || !shared.errorText.empty() || shared.eof ||
                    shared.stopping) {
                    continue;
                }
            }
            signal.wait(seen);
        }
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

    void run() {
        const HttpClient client(allowLoopback);
        for (;;) {
            HttpRequest request;
            uint64_t requestGeneration = 0;
            bool hasRequest = false;
            for (;;) {
                bool notifyData = false;
                {
                    auto guard = state.lock();
                    auto& shared = guard.get();
                    if (shared.stopping) {
                        return;
                    }
                    if (shared.fatalConfig) {
                        // Wait for shutdown.
                    } else if (shared.activeGeneration != shared.generation) {
                        shared.activeGeneration = shared.generation;
                        shared.eof = false;
                        shared.errorText.clear();
                    } else if (shared.errorText.empty() && !shared.eof) {
                        if (shared.begin != 0) {
                            const auto remaining = shared.end - shared.begin;
                            for (size_t index = 0; index < remaining; ++index) {
                                shared.buffer[index] = shared.buffer[shared.begin + index];
                            }
                            shared.baseOffset += shared.begin;
                            shared.begin = 0;
                            shared.end = remaining;
                        }
                        const auto nextOffset = shared.baseOffset + shared.end;
                        if (nextOffset >= shared.totalSize) {
                            shared.eof = true;
                            notifyData = true;
                        } else {
                            const auto remaining = shared.totalSize - nextOffset;
                            const auto wanted =
                                static_cast<size_t>(std::min<uint64_t>(remaining, kChunkBytes));
                            if (shared.buffer.size() - shared.end >= wanted) {
                                request.method = "GET";
                                request.url = shared.options.url;
                                if (!shared.options.userAgent.empty()) {
                                    request.headers.push_back(
                                        "User-Agent: " + shared.options.userAgent
                                    );
                                }
                                request.headers.push_back("Accept: */*");
                                request.headers.push_back(
                                    "Range: bytes=" + std::to_string(nextOffset) + "-" +
                                    std::to_string(nextOffset + static_cast<uint64_t>(wanted) - 1)
                                );
                                request.timeoutMs = 20000;
                                request.connectTimeoutMs = 4000;
                                request.followRedirects = true;
                                request.maxResponseBytes = wanted;
                                const std::shared_ptr<std::atomic<bool>> cancelToken =
                                    shared.cancelRequest;
                                request.cancel = cancelToken;
                                shared.cancelRequest->store(false, std::memory_order_release);
                                requestGeneration = shared.activeGeneration;
                                hasRequest = true;
                            }
                        }
                    }
                }
                if (notifyData) {
                    signal.notify();
                }
                if (hasRequest) {
                    break;
                }

                const auto seen = signal.current();
                bool retry = false;
                {
                    auto guard = state.lock();
                    const auto& shared = guard.get();
                    if (shared.stopping) {
                        return;
                    }
                    if (!shared.fatalConfig) {
                        if (shared.activeGeneration != shared.generation) {
                            retry = true;
                        } else if (shared.errorText.empty() && !shared.eof) {
                            if (shared.begin != 0) {
                                retry = true;
                            } else {
                                const auto nextOffset = shared.baseOffset + shared.end;
                                if (nextOffset >= shared.totalSize) {
                                    retry = true;
                                } else {
                                    const auto remaining = shared.totalSize - nextOffset;
                                    const auto wanted = static_cast<size_t>(
                                        std::min<uint64_t>(remaining, kChunkBytes)
                                    );
                                    retry = shared.buffer.size() - shared.end >= wanted;
                                }
                            }
                        }
                    }
                }
                if (retry) {
                    continue;
                }
                signal.wait(seen);
            }

            auto response = client.send(request);
            bool notifyData = false;
            {
                auto guard = state.lock();
                auto& shared = guard.get();
                if (shared.stopping) {
                    return;
                }
                if (shared.generation == requestGeneration) {
                    if (!response.has_value()) {
                        shared.errorText = response.error().message;
                        notifyData = true;
                    } else if (
                        response->status != 206 &&
                        !(response->status == 200 && shared.baseOffset + shared.end == 0)
                    ) {
                        shared.errorText =
                            "audio stream returned HTTP " + std::to_string(response->status);
                        notifyData = true;
                    } else if (response->body.size() > shared.buffer.size() - shared.end) {
                        shared.errorText = "audio stream chunk exceeds buffer";
                        notifyData = true;
                    } else if (response->body.empty()) {
                        shared.eof = true;
                        notifyData = true;
                    } else {
                        for (size_t index = 0; index < response->body.size(); ++index) {
                            shared.buffer[shared.end + index] =
                                static_cast<uint8_t>(response->body[index]);
                        }
                        shared.end += response->body.size();
                        if (shared.baseOffset + shared.end >= shared.totalSize) {
                            shared.eof = true;
                        }
                        notifyData = true;
                    }
                }
            }
            if (notifyData) {
                signal.notify();
            }
        }
    }

    safe::guarded<StreamState> state;
    Signal signal;
    bool allowLoopback = false;
    std::jthread worker;
};

HttpByteSource::HttpByteSource(HttpByteSourceOptions options) :
    streamSize(options.contentLength > 0 ? static_cast<uint64_t>(options.contentLength) : 0),
    impl(std::make_unique<Impl>(std::move(options))) {
}

HttpByteSource::~HttpByteSource() = default;

Outcome<void> HttpByteSource::reset(uint64_t offset) {
    return impl->resetStream(offset);
}

Outcome<size_t> HttpByteSource::read(std::span<uint8_t> output) {
    return impl->readStream(output);
}

uint64_t HttpByteSource::size() const {
    return streamSize;
}

}
