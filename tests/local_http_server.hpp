#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mote::test {

struct LocalHttpRequest {
    std::string method;
    std::string target;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct LocalHttpResponse {
    int status = 200;
    std::string contentType = "application/json";
    std::string body;
    int delayMs = 0;
    std::vector<std::string> headers;
};

class __unsafe LocalHttpServer {
  public:
    using Request = LocalHttpRequest;
    using Response = LocalHttpResponse;
    using Handler = std::function<LocalHttpResponse(const LocalHttpRequest&)>;

    __unsafe LocalHttpServer() = default;

    __unsafe ~LocalHttpServer() {
        stop();
    }

    __unsafe LocalHttpServer(const LocalHttpServer&) = delete;
    __unsafe LocalHttpServer& operator=(const LocalHttpServer&) = delete;

    __unsafe bool start(Handler requestHandler) {
        handler = std::move(requestHandler);
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd < 0) {
            return false;
        }

        int enabled = 1;
        ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
            ::close(listenFd);
            listenFd = -1;
            return false;
        }
        if (::listen(listenFd, 16) != 0) {
            ::close(listenFd);
            listenFd = -1;
            return false;
        }

        socklen_t length = sizeof(address);
        if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            ::close(listenFd);
            listenFd = -1;
            return false;
        }
        portNumber = ntohs(address.sin_port);
        running.store(true);
        thread = std::thread(&LocalHttpServer::run, this);
        return true;
    }

    __unsafe void stop() {
        if (running.exchange(false)) {
            if (listenFd >= 0) {
                ::shutdown(listenFd, SHUT_RDWR);
            }
            if (thread.joinable()) {
                thread.join();
            }
        }
        if (listenFd >= 0) {
            ::close(listenFd);
            listenFd = -1;
        }
    }

    __unsafe int port() const {
        return portNumber;
    }

    __unsafe std::string baseUrl() const {
        return "http://127.0.0.1:" + std::to_string(portNumber);
    }

    __unsafe std::vector<Request> requests() const {
        std::lock_guard lock(requestMutex);
        return recordedRequests;
    }

  private:
    __unsafe static std::string lowercase(std::string value) {
        for (auto& character : value) {
            character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        }
        return value;
    }

    __unsafe static bool receiveAll(int fd, std::string& buffer, size_t wanted) {
        while (buffer.size() < wanted) {
            char chunk[4096];
            const auto got = ::recv(fd, chunk, sizeof(chunk), 0);
            if (got <= 0) {
                return false;
            }
            buffer.append(chunk, static_cast<size_t>(got));
        }
        return true;
    }

    __unsafe void handleClient(int clientFd) {
        timeval timeout{};
        timeout.tv_sec = 3;
        ::setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ::setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        std::string buffer;
        char chunk[4096];
        size_t headerEnd = std::string::npos;
        while ((headerEnd = buffer.find("\r\n\r\n")) == std::string::npos &&
               buffer.size() < 65536) {
            const auto got = ::recv(clientFd, chunk, sizeof(chunk), 0);
            if (got <= 0) {
                return;
            }
            buffer.append(chunk, static_cast<size_t>(got));
        }
        if (headerEnd == std::string::npos) {
            return;
        }

        Request request;
        const std::string headerBlock = buffer.substr(0, headerEnd);
        const auto firstLineEnd = headerBlock.find("\r\n");
        const std::string requestLine = headerBlock.substr(0, firstLineEnd);
        const auto firstSpace = requestLine.find(' ');
        const auto secondSpace = requestLine.find(' ', firstSpace + 1);
        if (firstSpace == std::string::npos || secondSpace == std::string::npos) {
            return;
        }
        request.method = requestLine.substr(0, firstSpace);
        request.target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);

        size_t lineStart =
            firstLineEnd == std::string::npos ? headerBlock.size() : firstLineEnd + 2;
        while (lineStart < headerBlock.size()) {
            const auto lineEnd = headerBlock.find("\r\n", lineStart);
            const auto line = headerBlock.substr(
                lineStart,
                (lineEnd == std::string::npos ? headerBlock.size() : lineEnd) - lineStart
            );
            const auto colon = line.find(':');
            if (colon != std::string::npos) {
                auto key = lowercase(line.substr(0, colon));
                auto value = line.substr(colon + 1);
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
                    value.erase(value.begin());
                }
                request.headers[key] = value;
            }
            if (lineEnd == std::string::npos) {
                break;
            }
            lineStart = lineEnd + 2;
        }

        size_t contentLength = 0;
        if (const auto found = request.headers.find("content-length");
            found != request.headers.end()) {
            contentLength = static_cast<size_t>(std::strtoull(found->second.c_str(), nullptr, 10));
        }
        const std::string bodyStart = buffer.substr(headerEnd + 4);
        request.body = bodyStart;
        if (request.body.size() < contentLength) {
            if (!receiveAll(clientFd, request.body, contentLength)) {
                return;
            }
        }
        if (request.body.size() > contentLength) {
            request.body.resize(contentLength);
        }

        {
            std::lock_guard lock(requestMutex);
            recordedRequests.push_back(request);
        }

        Response response;
        if (handler) {
            response = handler(request);
        }
        if (response.delayMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(response.delayMs));
        }

        std::string reply = "HTTP/1.1 " + std::to_string(response.status) + " OK\r\n";
        for (const auto& header : response.headers) {
            reply += header + "\r\n";
        }
        reply += "Content-Type: " + response.contentType + "\r\n";
        reply += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
        reply += "Connection: close\r\n\r\n";
        reply += response.body;

        size_t sent = 0;
        while (sent < reply.size()) {
            const auto result =
                ::send(clientFd, reply.data() + sent, reply.size() - sent, MSG_NOSIGNAL);
            if (result <= 0) {
                break;
            }
            sent += static_cast<size_t>(result);
        }
    }

    __unsafe void run() {
        while (running.load()) {
            pollfd descriptor{};
            descriptor.fd = listenFd;
            descriptor.events = POLLIN;
            const auto ready = ::poll(&descriptor, 1, 50);
            if (ready <= 0) {
                continue;
            }
            const int clientFd = ::accept(listenFd, nullptr, nullptr);
            if (clientFd < 0) {
                continue;
            }
            handleClient(clientFd);
            ::close(clientFd);
        }
    }

    Handler handler;
    int listenFd = -1;
    int portNumber = 0;
    std::atomic<bool> running{false};
    std::thread thread;
    mutable std::mutex requestMutex;
    std::vector<Request> recordedRequests;
};

}
