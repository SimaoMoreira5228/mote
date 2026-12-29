#include "app/paths.hpp"

#include "core/environment.hpp"
#include "core/path.hpp"

#include <filesystem>
#include <system_error>

namespace mote {

std::string defaultDataDirectory() {
    if (const auto xdgData = environmentValue("XDG_DATA_HOME");
        xdgData.has_value() && !xdgData->empty()) {
        return *xdgData + "/mote";
    }
#ifdef _WIN32
    if (const auto appData = environmentValue("APPDATA");
        appData.has_value() && !appData->empty()) {
        return *appData + "\\mote";
    }
#endif
    if (const auto home = environmentValue("HOME"); home.has_value() && !home->empty()) {
        return *home + "/.local/share/mote";
    }
    return "mote-data";
}

Outcome<void> ensureDirectory(const std::string& path) {
    std::error_code error;
    std::filesystem::create_directories(pathFromUtf8(path), error);
    if (error) {
        return failure("cannot create directory " + path + ": " + error.message());
    }
    return {};
}

std::string expandUserPath(const std::string& path) {
    if (path.empty() || path[0] != '~') {
        return path;
    }
    const auto home = environmentValue("HOME");
    if (!home.has_value()) {
        return path;
    }
    if (path.size() == 1) {
        return *home;
    }
    if (path[1] == '/') {
        return *home + path.substr(1);
    }
    return path;
}

}
