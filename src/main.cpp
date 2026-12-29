#include "app/mod.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

__unsafe void printUsage() {
    std::printf(
        "Usage: mote [options]\n"
        "\n"
        "Options:\n"
        "  --data-dir PATH      Store the library database in PATH\n"
        "  --renderer NAME      auto, software, opengl, vulkan or gpu\n"
        "  --font PATH          Use a specific TrueType font file\n"
        "  --add-folder PATH    Add a music folder and scan it\n"
        "  --scan               Scan configured music folders on launch\n"
        "  --audio BACKEND      default or null\n"
        "  --hidden             Start with a hidden window\n"
        "  --compact            Start with the compact window size\n"
        "  --window-size WxH    Start with a specific window size\n"
        "  --no-mpris           Disable MPRIS media controls\n"
        "  --exit-after-ms N    Exit automatically after N milliseconds\n"
        "  --screenshot PATH    Save a BMP screenshot and exit\n"
        "  --screenshot-delay-ms N  Wait N milliseconds before the screenshot\n"
        "  --stress-benchmark DIR  Run controlled local/remote stress benchmark\n"
        "  --stress-remote-url URL  Synthetic remote stream URL for benchmark\n"
        "  --stress-remote-bytes N  Synthetic remote stream byte length\n"
        "  --stress-remote-duration-ms N  Synthetic remote stream duration\n"
        "  --stress-soak-seconds N  Repeat stress workload for N seconds\n"
        "  --version            Print the version and exit\n"
        "  --help               Show this help\n"
    );
}

bool parseWindowSize(const std::string& text, int& width, int& height) {
    const auto separator = text.find('x');
    if (separator == std::string::npos || separator == 0 || separator + 1 >= text.size()) {
        return false;
    }
    const auto parseDimension = [](const std::string& part, int& value) {
        if (part.empty()) {
            return false;
        }
        int parsed = 0;
        for (const char character : part) {
            if (character < '0' || character > '9') {
                return false;
            }
            parsed = parsed * 10 + (character - '0');
            if (parsed > 7680) {
                return false;
            }
        }
        if (parsed < 320) {
            return false;
        }
        value = parsed;
        return true;
    };
    return parseDimension(text.substr(0, separator), width) &&
        parseDimension(text.substr(separator + 1), height);
}

__unsafe bool takeValue(int argc, char** argv, int& index, const char* option, std::string& value) {
    const auto length = std::strlen(option);
    if (std::strncmp(argv[index], option, length) != 0) {
        return false;
    }
    const char* argument = argv[index];
    if (argument[length] == '=') {
        value = argument + length + 1;
        return true;
    }
    if (argument[length] != '\0') {
        return false;
    }
    if (index + 1 >= argc) {
        std::fprintf(stderr, "mote: option %s requires a value\n", option);
        return false;
    }
    value = argv[++index];
    return true;
}

}

__unsafe int main(int argc, char** argv) {
    mote::AppOptions options;

    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--help" || argument == "-h") {
            printUsage();
            return 0;
        }
        if (argument == "--version") {
            std::printf("mote %s\n", MOTE_VERSION);
            return 0;
        }
        if (argument == "--hidden") {
            options.hiddenWindow = true;
            continue;
        }
        if (argument == "--compact") {
            options.compactWindow = true;
            continue;
        }
        if (argument == "--scan") {
            options.scanOnStart = true;
            continue;
        }
        if (argument == "--no-mpris") {
            options.enableMpris = false;
            continue;
        }

        std::string value;
        if (takeValue(argc, argv, index, "--data-dir", value)) {
            options.dataDirectory = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--renderer", value)) {
            options.rendererDriver = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--window-size", value)) {
            if (!parseWindowSize(value, options.windowWidth, options.windowHeight)) {
                std::fprintf(stderr, "mote: invalid window size '%s'\n", value.c_str());
                return 2;
            }
            continue;
        }
        if (takeValue(argc, argv, index, "--font", value)) {
            options.fontPath = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--add-folder", value)) {
            options.addFolders.push_back(value);
            continue;
        }
        if (takeValue(argc, argv, index, "--exit-after-ms", value)) {
            options.exitAfterMs = std::atoi(value.c_str());
            continue;
        }
        if (takeValue(argc, argv, index, "--screenshot", value)) {
            options.screenshotPath = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--screenshot-delay-ms", value)) {
            options.screenshotDelayMs = std::atoi(value.c_str());
            continue;
        }
        if (takeValue(argc, argv, index, "--stress-benchmark", value)) {
            options.stressBenchmark = true;
            options.stressDirectory = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--stress-remote-url", value)) {
            options.stressRemoteUrl = value;
            continue;
        }
        if (takeValue(argc, argv, index, "--stress-remote-bytes", value)) {
            options.stressRemoteBytes = std::atoll(value.c_str());
            continue;
        }
        if (takeValue(argc, argv, index, "--stress-remote-duration-ms", value)) {
            options.stressRemoteDurationMs = std::atoll(value.c_str());
            continue;
        }
        if (takeValue(argc, argv, index, "--stress-soak-seconds", value)) {
            options.stressSoakSeconds = std::atoll(value.c_str());
            continue;
        }
        if (takeValue(argc, argv, index, "--audio", value)) {
            if (value == "null") {
                options.nullAudio = true;
            } else if (value != "default") {
                std::fprintf(stderr, "mote: unknown audio backend '%s'\n", value.c_str());
                return 2;
            }
            continue;
        }

        std::fprintf(stderr, "mote: unknown option '%s'\n", argument.c_str());
        printUsage();
        return 2;
    }

    mote::App app(std::move(options));
    auto initialized = app.initialize();
    if (!initialized.has_value()) {
        std::fprintf(stderr, "mote: %s\n", initialized.error().message.c_str());
        return 1;
    }
    return app.run();
}
