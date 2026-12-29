#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

inline bool bytesEqual(std::span<const uint8_t> data, std::string_view text) {
    if (data.size() != text.size()) {
        return false;
    }
    for (size_t index = 0; index < data.size(); ++index) {
        if (data[index] != static_cast<uint8_t>(text[index])) {
            return false;
        }
    }
    return true;
}

inline bool bytesStartWith(std::span<const uint8_t> data, std::string_view prefix) {
    if (data.size() < prefix.size()) {
        return false;
    }
    return bytesEqual(data.first(prefix.size()), prefix);
}

inline std::string bytesToText(std::span<const uint8_t> data) {
    std::string text;
    text.reserve(data.size());
    for (const auto byte : data) {
        text.push_back(static_cast<char>(byte));
    }
    return text;
}

inline void assignBytes(std::vector<uint8_t>& output, std::span<const uint8_t> data) {
    output.clear();
    output.reserve(data.size());
    for (const auto byte : data) {
        output.push_back(byte);
    }
}

inline void appendBytes(std::vector<uint8_t>& output, std::span<const uint8_t> data) {
    output.reserve(output.size() + data.size());
    for (const auto byte : data) {
        output.push_back(byte);
    }
}

inline std::span<const uint8_t> bytesView(const std::string& text) {
    __unsafe {
        return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    }
}

inline std::vector<uint8_t> bytesFromText(std::string_view text) {
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size());
    for (const char value : text) {
        bytes.push_back(static_cast<uint8_t>(value));
    }
    return bytes;
}

inline void appendText(std::vector<uint8_t>& output, std::string_view text) {
    output.reserve(output.size() + text.size());
    for (const char byte : text) {
        output.push_back(static_cast<uint8_t>(byte));
    }
}

}
