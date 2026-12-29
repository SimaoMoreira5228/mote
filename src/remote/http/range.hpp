#pragma once

#include "audio/byte_source.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace mote {

struct HttpByteSourceOptions {
    std::string url;
    std::string userAgent;
    int64_t contentLength = 0;
    bool allowInsecureLoopback = false;
};

class HttpByteSource final : public ByteSource {
  public:
    explicit HttpByteSource(HttpByteSourceOptions options);
    ~HttpByteSource() override;

    HttpByteSource(const HttpByteSource&) = delete;
    HttpByteSource& operator=(const HttpByteSource&) = delete;

    Outcome<void> reset(uint64_t offset) override;
    Outcome<size_t> read(std::span<uint8_t> output) override;
    uint64_t size() const override;

  private:
    struct Impl;
    uint64_t streamSize = 0;
    std::unique_ptr<Impl> impl;
};

}
