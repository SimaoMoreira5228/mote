#pragma once

#include "core/outcome.hpp"

#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace mote {

class FileStream {
  public:
    FileStream() = default;
    ~FileStream() = default;

    FileStream(FileStream&& other) noexcept = default;
    FileStream& operator=(FileStream&& other) noexcept = default;
    FileStream(const FileStream&) = delete;
    FileStream& operator=(const FileStream&) = delete;

    static Outcome<FileStream> openRead(const std::string& path);

    bool isOpen() const;
    uint64_t size() const;
    Outcome<void> seek(uint64_t offset);
    Outcome<size_t> read(std::span<uint8_t> destination);
    Outcome<std::vector<uint8_t>> readSpan(uint64_t offset, size_t bytes);
    bool readExact(std::span<uint8_t> destination);

  private:
    std::ifstream stream;
    uint64_t fileSize = 0;
};

std::string fileNameComponent(const std::string& path);

}
