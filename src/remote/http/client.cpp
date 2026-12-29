#include "remote/http/client.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace mote {

namespace {

constexpr size_t kAbsoluteMaxResponseBytes = 8 * 1024 * 1024;

std::string lowercase(std::string value) {
    for (auto& character : value) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return value;
}

bool hasControlCharacters(const std::string& value) {
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return true;
        }
    }
    return false;
}

bool hasHeader(const std::vector<std::string>& headers, std::string_view name) {
    for (const auto& header : headers) {
        const auto colon = header.find(':');
        if (colon == std::string::npos || colon != name.size()) {
            continue;
        }
        bool matches = true;
        for (size_t index = 0; index < name.size(); ++index) {
            if (std::tolower(static_cast<unsigned char>(header[index])) != name[index]) {
                matches = false;
                break;
            }
        }
        if (matches) {
            return true;
        }
    }
    return false;
}

bool validHttpMethod(const std::string& method) {
    if (method.empty() || method.size() > 16) {
        return false;
    }
    for (const auto raw : method) {
        const auto character = static_cast<unsigned char>(raw);
        if (!(character >= 'A' && character <= 'Z') && character != '-') {
            return false;
        }
    }
    return true;
}

struct __unsafe WriteContext {
    std::string* body = nullptr;
    size_t limit = 0;
    bool overflow = false;
};

__unsafe size_t writeCallback(char* data, size_t size, size_t count, void* userData) {
    auto* context = static_cast<WriteContext*>(userData);
    if (size != 0 && count > std::numeric_limits<size_t>::max() / size) {
        context->overflow = true;
        return 0;
    }
    const size_t bytes = size * count;
    if (bytes > context->limit - std::min(context->limit, context->body->size())) {
        context->overflow = true;
        return 0;
    }
    context->body->append(data, bytes);
    return bytes;
}

__unsafe int progressCallback(void* userData, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* cancel = static_cast<const std::atomic<bool>*>(userData);
    if (cancel != nullptr && cancel->load(std::memory_order_acquire)) {
        return 1;
    }
    return 0;
}

// libcurl is an external C library boundary not annotated for Safe C++.
__unsafe Outcome<HttpResponse>
performCurlRequest(const HttpRequest& request, bool allowInsecureLoopback) {
    struct CurlHandleDeleter {
        void operator()(CURL* handle) const {
            if (handle != nullptr) {
                curl_easy_cleanup(handle);
            }
        }
    };

    static const CURLcode globalResult = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (globalResult != CURLE_OK) {
        return failure("failed to initialize http client");
    }

    std::unique_ptr<CURL, CurlHandleDeleter> handle(curl_easy_init());
    if (!handle) {
        return failure("failed to allocate http client handle");
    }

    curl_slist* headerList = nullptr;
    const auto freeHeaders = [&headerList]() {
        if (headerList != nullptr) {
            curl_slist_free_all(headerList);
            headerList = nullptr;
        }
    };

    const auto appendHeader = [&headerList](const std::string& header) {
        curl_slist* updated = curl_slist_append(headerList, header.c_str());
        if (updated == nullptr) {
            return false;
        }
        headerList = updated;
        return true;
    };
    for (const auto& header : request.headers) {
        if (!appendHeader(header)) {
            freeHeaders();
            return failure("failed to allocate http headers");
        }
    }

    const bool customUserAgent = hasHeader(request.headers, "user-agent");
    const bool customAccept = hasHeader(request.headers, "accept");
    const std::string userAgent = "mote/" MOTE_VERSION;
    if ((!customUserAgent && !appendHeader("User-Agent: " + userAgent)) ||
        (!customAccept && !appendHeader("Accept: application/json"))) {
        freeHeaders();
        return failure("failed to allocate http headers");
    }

    std::string body;
    body.reserve(std::min(request.maxResponseBytes, size_t(65536)));
    WriteContext writeContext;
    writeContext.body = &body;
    writeContext.limit = request.maxResponseBytes;

    CURL* curl = handle.get();
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeoutMs));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(request.connectTimeoutMs));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeContext);
    curl_easy_setopt(
        curl,
        CURLOPT_MAXFILESIZE_LARGE,
        static_cast<curl_off_t>(request.maxResponseBytes)
    );
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, allowInsecureLoopback ? "http,https" : "https");
    curl_easy_setopt(
        curl,
        CURLOPT_REDIR_PROTOCOLS_STR,
        allowInsecureLoopback ? "http,https" : "https"
    );
    if (request.followRedirects) {
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    } else {
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    }
    if (request.cancel.has_value()) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progressCallback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, request.cancel.value().get());
    }

    if (request.method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(
            curl,
            CURLOPT_POSTFIELDSIZE_LARGE,
            static_cast<curl_off_t>(request.body.size())
        );
    } else if (request.method == "GET") {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    } else {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        if (!request.body.empty()) {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
            curl_easy_setopt(
                curl,
                CURLOPT_POSTFIELDSIZE_LARGE,
                static_cast<curl_off_t>(request.body.size())
            );
        }
    }

    const CURLcode result = curl_easy_perform(curl);
    freeHeaders();
    if (result != CURLE_OK) {
        if (result == CURLE_ABORTED_BY_CALLBACK) {
            return failure("http request canceled");
        }
        if (writeContext.overflow) {
            return failure("http response exceeds size limit");
        }
        return failure(std::string("http request failed: ") + curl_easy_strerror(result));
    }

    if (request.followRedirects) {
        char* effectiveUrl = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effectiveUrl) == CURLE_OK &&
            effectiveUrl != nullptr &&
            !HttpClient::isAllowedUrl(effectiveUrl, allowInsecureLoopback)) {
            return failure("http redirect target is not allowed");
        }
    }

    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    HttpResponse response;
    response.status = status;
    response.body = std::move(body);
    return response;
}

}

HttpClient::HttpClient(bool allowLoopbackHttp) : allowInsecureLoopback(allowLoopbackHttp) {
}

bool HttpClient::isAllowedUrl(const std::string& url, bool allowLoopbackHttp) {
    if (url.empty() || url.size() > 8192 || hasControlCharacters(url) ||
        url.find(' ') != std::string::npos) {
        return false;
    }

    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) {
        return false;
    }
    const auto scheme = lowercase(url.substr(0, schemeEnd));
    const auto authorityStart = schemeEnd + 3;
    const auto authorityEnd = url.find_first_of("/?#", authorityStart);
    const auto authority = url.substr(
        authorityStart,
        authorityEnd == std::string::npos ? std::string::npos : authorityEnd - authorityStart
    );
    if (authority.empty() || authority.find('@') != std::string::npos) {
        return false;
    }

    if (scheme == "https") {
        return true;
    }
    if (scheme != "http" || !allowLoopbackHttp) {
        return false;
    }

    if (authority.front() == '[') {
        const auto closing = authority.find(']');
        if (closing == std::string::npos) {
            return false;
        }
        return authority.substr(1, closing - 1) == "::1";
    }

    const auto colon = authority.find(':');
    const auto host = authority.substr(0, colon);
    return host == "127.0.0.1" || host == "localhost";
}

Outcome<HttpResponse> HttpClient::send(const HttpRequest& request) const {
    if (!validHttpMethod(request.method)) {
        return failure("invalid http method");
    }
    if (!isAllowedUrl(request.url, allowInsecureLoopback)) {
        return failure("refusing disallowed http url");
    }
    if (request.timeoutMs <= 0 || request.connectTimeoutMs <= 0 || request.maxResponseBytes == 0 ||
        request.maxResponseBytes > kAbsoluteMaxResponseBytes) {
        return failure("invalid http request limits");
    }
    if (request.body.size() > kAbsoluteMaxResponseBytes) {
        return failure("http request body too large");
    }
    if (request.headers.size() > 64) {
        return failure("too many http headers");
    }
    for (const auto& header : request.headers) {
        if (header.size() > 8192 || hasControlCharacters(header) ||
            header.find(':') == std::string::npos) {
            return failure("invalid http header");
        }
    }
    return performCurlRequest(request, allowInsecureLoopback);
}

}
