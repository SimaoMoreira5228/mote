#include "core/path.hpp"

namespace mote {

std::filesystem::path pathFromUtf8(std::string_view text) {
    std::u8string utf8;
    utf8.reserve(text.size());
    for (const char value : text) {
        utf8.push_back(static_cast<char8_t>(value));
    }
    return std::filesystem::path(utf8);
}

std::string utf8FromPath(const std::filesystem::path& path) {
    const auto text = path.u8string();
    std::string result;
    result.reserve(text.size());
    for (const char8_t value : text) {
        result.push_back(static_cast<char>(value));
    }
    return result;
}

std::string genericUtf8FromPath(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    std::string result;
    result.reserve(text.size());
    for (const char8_t value : text) {
        result.push_back(static_cast<char>(value));
    }
    return result;
}

}
