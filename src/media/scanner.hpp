#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace mote {

struct ScanProgress {
    int64_t scanned = 0;
    int64_t added = 0;
    int64_t updated = 0;
    int64_t errors = 0;
    std::string currentPath;
};

struct ScanResult {
    int64_t scanned = 0;
    int64_t added = 0;
    int64_t updated = 0;
    int64_t removed = 0;
    int64_t errors = 0;
    bool canceled = false;
    std::string error;
};

using ScanProgressCallback = std::function<void(const ScanProgress&)>;

ScanResult runLibraryScan(
    const std::string& databasePath,
    const std::atomic<bool>& cancelFlag,
    ScanProgressCallback onProgress = ScanProgressCallback{}
);

}
