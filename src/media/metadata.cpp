#include "media/metadata.hpp"

#include "core/bytes.hpp"
#include "core/file_stream.hpp"
#include "media/tag_readers.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

namespace mote {

namespace {

std::string lowerExtension(const std::string& path) {
    const auto name = fileNameComponent(path);
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) {
        return {};
    }

    std::string extension = name.substr(dot + 1);
    for (auto& character : extension) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return extension;
}

}

Outcome<Metadata> readMetadata(const std::string& path) {
    auto streamResult = FileStream::openRead(path);
    if (!streamResult.has_value()) {
        return std::unexpected(streamResult.error());
    }
    auto stream = std::move(*streamResult);

    std::vector<uint8_t> header(std::min<uint64_t>(stream.size(), 12));
    if (!header.empty()) {
        auto readResult = stream.readSpan(0, header.size());
        if (!readResult.has_value()) {
            return std::unexpected(readResult.error());
        }
        header = std::move(*readResult);
    }
    stream = FileStream();

    const auto headerBytes = std::span<const uint8_t>(header);
    const bool isFlac = bytesStartWith(headerBytes, "fLaC");
    const bool isOgg = bytesStartWith(headerBytes, "OggS");
    const bool isWav = headerBytes.size() >= 12 && bytesStartWith(headerBytes, "RIFF") &&
        bytesEqual(headerBytes.subspan(8, 4), "WAVE");
    const bool isId3 = bytesStartWith(headerBytes, "ID3");
    const bool isMp3Sync = header.size() >= 2 && header[0] == 0xFF && (header[1] & 0xE0) == 0xE0;

    if (isFlac) {
        return tags::parseFlacFile(path);
    }
    if (isOgg) {
        return tags::parseOggFile(path);
    }
    if (isWav) {
        return tags::parseWavFile(path);
    }
    if (isId3 || isMp3Sync) {
        return tags::parseMp3File(path);
    }

    const auto extension = lowerExtension(path);
    if (extension == "flac") {
        return tags::parseFlacFile(path);
    }
    if (extension == "ogg" || extension == "oga" || extension == "opus") {
        return tags::parseOggFile(path);
    }
    if (extension == "wav" || extension == "wave") {
        return tags::parseWavFile(path);
    }
    if (extension == "mp3") {
        return tags::parseMp3File(path);
    }

    return failure("unsupported audio format: " + path);
}

bool isSupportedAudioExtension(const std::string& path) {
    const auto extension = lowerExtension(path);
    return extension == "mp3" || extension == "flac" || extension == "wav" || extension == "wave" ||
        extension == "ogg" || extension == "oga" || extension == "opus";
}

}
