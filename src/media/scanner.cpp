#include "media/scanner.hpp"

#include "core/clock.hpp"
#include "core/path.hpp"
#include "library/library.hpp"
#include "media/metadata.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace mote {

namespace {

constexpr int kCommitEveryFiles = 128;
constexpr auto kProgressInterval = std::chrono::milliseconds(120);

std::string fileStem(const std::filesystem::path& path) {
    auto result = utf8FromPath(path.stem());
    if (result.empty()) {
        return "Untitled";
    }
    return result;
}

int64_t fileMtimeNs(const std::filesystem::path& path) {
    std::error_code error;
    const auto time = std::filesystem::last_write_time(path, error);
    if (error) {
        return 0;
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
}

bool canceled(const std::atomic<bool>& cancelFlag) {
    return cancelFlag.load(std::memory_order_acquire);
}

struct ScanState {
    ScanResult result;
    ScanProgress progress;
    std::chrono::steady_clock::time_point lastProgress = std::chrono::steady_clock::now();
    int pendingFiles = 0;
    bool inTransaction = false;
};

void emitProgress(ScanState& state, const ScanProgressCallback& onProgress, bool force) {
    if (!onProgress) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - state.lastProgress < kProgressInterval) {
        return;
    }
    state.lastProgress = now;
    state.progress.scanned = state.result.scanned;
    state.progress.added = state.result.added;
    state.progress.updated = state.result.updated;
    state.progress.errors = state.result.errors;
    onProgress(state.progress);
}

bool commit(Library& library, ScanState& state) {
    if (!state.inTransaction) {
        return true;
    }
    auto commitResult = library.database().commit();
    state.inTransaction = false;
    state.pendingFiles = 0;
    if (!commitResult.has_value()) {
        state.result.error = commitResult.error().message;
        return false;
    }
    return true;
}

bool begin(Library& library, ScanState& state) {
    if (state.inTransaction) {
        return true;
    }
    auto beginResult = library.database().begin();
    if (!beginResult.has_value()) {
        state.result.error = beginResult.error().message;
        return false;
    }
    state.inTransaction = true;
    state.pendingFiles = 0;
    return true;
}

void processFile(
    Library& library,
    const std::filesystem::path& path,
    int generation,
    ScanState& state
) {
    const auto pathText = genericUtf8FromPath(path);
    state.progress.currentPath = pathText;

    std::error_code error;
    const auto byteSize = std::filesystem::file_size(path, error);
    if (error) {
        ++state.result.errors;
        return;
    }
    const auto mtime = fileMtimeNs(path);
    const auto existing = library.trackFileStamp(pathText);
    if (existing.found && existing.fileSize == static_cast<int64_t>(byteSize) &&
        existing.mtimeNs == mtime) {
        if (library.markTrackScanned(pathText, generation).has_value()) {
            ++state.result.scanned;
            ++state.pendingFiles;
        } else {
            ++state.result.errors;
        }
        if (state.pendingFiles >= kCommitEveryFiles) {
            if (!commit(library, state) || !begin(library, state)) {
                return;
            }
        }
        return;
    }

    auto metadataResult = readMetadata(pathText);
    if (!metadataResult.has_value()) {
        ++state.result.errors;
        return;
    }
    auto& metadata = *metadataResult;

    Track track;
    track.path = pathText;
    track.format = metadata.format;
    track.title = metadata.title.empty() ? fileStem(path) : metadata.title;
    track.artist = metadata.artist.empty() ? "Unknown artist" : metadata.artist;
    track.album = metadata.album.empty() ? "Unknown album" : metadata.album;
    track.albumArtist = metadata.albumArtist;
    track.genre = metadata.genre;
    track.trackNo = metadata.trackNo;
    track.discNo = metadata.discNo;
    track.year = metadata.year;
    track.durationMs = metadata.durationMs;
    track.sampleRate = static_cast<int>(metadata.sampleRate);
    track.channels = static_cast<int>(metadata.channels);
    track.bitrateKbps = static_cast<int>(metadata.bitrateKbps);
    track.fileSize = static_cast<int64_t>(byteSize);
    track.mtimeNs = mtime;

    auto upsertResult = library.upsertTrack(track, metadata.artwork, generation);
    if (!upsertResult.has_value()) {
        ++state.result.errors;
        return;
    }
    if (*upsertResult) {
        ++state.result.added;
    } else {
        ++state.result.updated;
    }
    ++state.result.scanned;
    ++state.pendingFiles;
    if (state.pendingFiles >= kCommitEveryFiles) {
        if (!commit(library, state) || !begin(library, state)) {
            return;
        }
    }
}

void scanRoot(
    Library& library,
    const std::filesystem::path& root,
    int generation,
    ScanState& state,
    const std::atomic<bool>& cancelFlag,
    const ScanProgressCallback& onProgress
) {
    std::error_code error;
    if (!std::filesystem::exists(root, error) || error) {
        ++state.result.errors;
        return;
    }
    if (!std::filesystem::is_directory(root, error) || error) {
        ++state.result.errors;
        return;
    }

    std::filesystem::recursive_directory_iterator iterator(
        root,
        std::filesystem::directory_options::skip_permission_denied,
        error
    );
    if (error) {
        ++state.result.errors;
        return;
    }
    for (const auto& entry : iterator) {
        if (canceled(cancelFlag)) {
            state.result.canceled = true;
            return;
        }
        std::error_code entryError;
        if (entry.is_regular_file(entryError) && !entryError) {
            const auto path = entry.path();
            if (isSupportedAudioExtension(genericUtf8FromPath(path))) {
                if (!state.inTransaction && !begin(library, state)) {
                    return;
                }
                processFile(library, path, generation, state);
                emitProgress(state, onProgress, false);
                if (!state.result.error.empty()) {
                    return;
                }
            }
        } else if (entryError) {
            ++state.result.errors;
        }
        emitProgress(state, onProgress, false);
    }
}

}

ScanResult runLibraryScan(
    const std::string& databasePath,
    const std::atomic<bool>& cancelFlag,
    ScanProgressCallback onProgress
) {
    ScanResult emptyResult;
    auto libraryResult = Library::open(databasePath);
    if (!libraryResult.has_value()) {
        emptyResult.error = libraryResult.error().message;
        return emptyResult;
    }
    auto library = std::move(*libraryResult);

    auto foldersResult = library.listScanFolders();
    if (!foldersResult.has_value()) {
        emptyResult.error = foldersResult.error().message;
        return emptyResult;
    }
    if (foldersResult->empty()) {
        return emptyResult;
    }

    const int generation = library.beginScanGeneration();
    ScanState state;
    if (!begin(library, state)) {
        return state.result;
    }

    for (const auto& folder : *foldersResult) {
        if (canceled(cancelFlag)) {
            state.result.canceled = true;
            break;
        }
        scanRoot(library, pathFromUtf8(folder), generation, state, cancelFlag, onProgress);
        if (!state.result.error.empty() || state.result.canceled) {
            break;
        }
    }

    if (state.result.error.empty() && !state.result.canceled) {
        if (!commit(library, state)) {
            return state.result;
        }
        auto pruneResult = library.pruneUnscanned(generation);
        if (!pruneResult.has_value()) {
            state.result.error = pruneResult.error().message;
        } else {
            state.result.removed = *pruneResult;
        }
    } else if (state.inTransaction) {
        commit(library, state);
    }

    emitProgress(state, onProgress, true);
    return state.result;
}

}
