#include "core/file_stream.hpp"

#include "core/path.hpp"

#include <filesystem>
#include <system_error>

namespace mote {

namespace {

bool openBinaryStream(std::ifstream& stream, const std::string& path) {
    // Standard iostreams are not annotated for Safe C++.
    __unsafe { stream.open(pathFromUtf8(path), std::ios::binary); }
    return stream.is_open();
}

}

Outcome<FileStream> FileStream::openRead(const std::string& path) {
    FileStream result;
    if (!openBinaryStream(result.stream, path)) {
        return failure("cannot open file: " + path);
    }

    std::error_code error;
    const auto bytes = std::filesystem::file_size(pathFromUtf8(path), error);
    if (error) {
        return failure("cannot determine file size: " + path);
    }
    result.fileSize = static_cast<uint64_t>(bytes);
    return result;
}

bool FileStream::isOpen() const {
    return stream.is_open() && !stream.bad();
}

uint64_t FileStream::size() const {
    return fileSize;
}

Outcome<void> FileStream::seek(uint64_t offset) {
    if (!isOpen()) {
        return failure("file stream is not open");
    }
    if (offset > fileSize) {
        return failure("seek past end of file");
    }
    stream.clear();
    // Standard iostreams are not annotated for Safe C++.
    __unsafe { stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg); }
    if (!stream.good()) {
        return failure("file seek failed");
    }
    return {};
}

Outcome<size_t> FileStream::read(std::span<uint8_t> destination) {
    if (!isOpen()) {
        return failure("file stream is not open");
    }
    if (destination.empty()) {
        return size_t(0);
    }
    std::streamsize count = 0;
    // Standard iostreams are not annotated for Safe C++.
    __unsafe {
        stream.read(
            reinterpret_cast<char*>(destination.data()),
            static_cast<std::streamsize>(destination.size())
        );
        count = stream.gcount();
    }
    if (stream.bad()) {
        return failure("file read failed");
    }
    return static_cast<size_t>(count);
}

Outcome<std::vector<uint8_t>> FileStream::readSpan(uint64_t offset, size_t bytes) {
    if (offset > fileSize || bytes > fileSize - offset) {
        return failure("read span outside file bounds");
    }

    std::vector<uint8_t> buffer(bytes);
    if (bytes == 0) {
        return buffer;
    }

    auto seekResult = seek(offset);
    if (!seekResult.has_value()) {
        return std::unexpected(seekResult.error());
    }

    auto readResult = read(buffer);
    if (!readResult.has_value()) {
        return std::unexpected(readResult.error());
    }
    if (*readResult != bytes) {
        return failure("short read");
    }
    return buffer;
}

bool FileStream::readExact(std::span<uint8_t> destination) {
    auto result = read(destination);
    return result.has_value() && *result == destination.size();
}

std::string fileNameComponent(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    if (slash == std::string::npos) {
        return path;
    }
    return path.substr(slash + 1);
}

}
