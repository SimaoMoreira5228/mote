#pragma once

#include "core/outcome.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mote {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::string> headers;
    std::string body;
    int timeoutMs = 15000;
    int connectTimeoutMs = 5000;
    size_t maxResponseBytes = 2 * 1024 * 1024;
    bool followRedirects = false;
    std::optional<std::shared_ptr<std::atomic<bool>>> cancel;
};

struct HttpResponse {
    long status = 0;
    std::string body;
};

class HttpClient {
  public:
    explicit HttpClient(bool allowInsecureLoopback = false);
    HttpClient(const HttpClient&) = default;
    HttpClient& operator=(const HttpClient&) = default;

    Outcome<HttpResponse> send(const HttpRequest& request) const;

    static bool isAllowedUrl(const std::string& url, bool allowInsecureLoopback);

  private:
    bool allowInsecureLoopback = false;
};

}
