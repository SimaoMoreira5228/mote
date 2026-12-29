#include "app/app.hpp"

#include "app/paths.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace mote {

void App::applyDownloadFolder() {
    auto input = downloadFolderInput;
    while (!input.empty() && (input.front() == ' ' || input.front() == '\t')) {
        input.erase(0, 1);
    }
    while (!input.empty() && (input.back() == ' ' || input.back() == '\t')) {
        input.pop_back();
    }
    auto path = expandUserPath(input);
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    if (path.empty()) {
        showStatus("Enter a download folder path", 4000);
        dirty = true;
        return;
    }
    std::error_code error;
    const auto directory = pathFromUtf8(path);
    std::filesystem::create_directories(directory, error);
    if (error || !std::filesystem::is_directory(directory, error)) {
        showStatus(
            "Cannot use download folder: " +
                (error ? error.message() : std::string("not a directory")),
            5000
        );
        dirty = true;
        return;
    }
    downloadFolder = path;
    downloadFolderInput = path;
    storeSetting("download_folder", path);
    if (library) {
        auto added = library->addScanFolder(path);
        if (!added.has_value()) {
            showStatus("Cannot add download folder to library: " + added.error().message, 5000);
        } else {
            refreshScanFolders();
        }
    }
    settingsField = SettingsTextField::None;
    showStatus("Download folder set", 3000);
    if (!scanning) {
        startScan();
    }
    dirty = true;
}

#if defined(MOTE_HAVE_CURL)

const DownloadEntry* App::downloadEntryFor(const std::string& videoId) const MOTE_LIFETIMEBOUND {
    for (const auto& entry : downloadEntries) {
        if (entry.videoId == videoId) {
            return &entry;
        }
    }
    return nullptr;
}

void App::updateDownloadStatus(
    const std::string& videoId,
    DownloadStatus status,
    std::string_view title,
    std::string_view path,
    std::string_view error
) {
    size_t entryIndex = downloadEntries.size();
    for (size_t index = 0; index < downloadEntries.size(); ++index) {
        if (downloadEntries[index].videoId == videoId) {
            entryIndex = index;
            break;
        }
    }
    if (entryIndex == downloadEntries.size()) {
        DownloadEntry created;
        created.videoId = videoId;
        created.title = std::string(title);
        downloadEntries.push_back(std::move(created));
        entryIndex = downloadEntries.size() - 1;
    }
    auto& entry = downloadEntries[entryIndex];
    if (!title.empty()) {
        entry.title = std::string(title);
    }
    entry.status = status;
    if (status == DownloadStatus::Done) {
        entry.path = std::string(path);
        entry.error.clear();
    } else if (status == DownloadStatus::Failed) {
        entry.error = std::string(error);
    } else {
        entry.path.clear();
        entry.error.clear();
    }
}

__unsafe void App::startRemoteDownload(const RemoteTrack& track) {
    if (track.id.empty()) {
        return;
    }
    if (downloadFolder.empty()) {
        showStatus("Set a download folder in Settings first.", 5000);
        dirty = true;
        return;
    }
    if (const auto* existing = downloadEntryFor(track.id); existing != nullptr) {
        if (existing->status == DownloadStatus::Queued ||
            existing->status == DownloadStatus::Downloading) {
            showStatus("Download already in progress", 3000);
            dirty = true;
            return;
        }
        if (existing->status == DownloadStatus::Done && !existing->path.empty()) {
            std::error_code error;
            if (std::filesystem::is_regular_file(pathFromUtf8(existing->path), error) && !error) {
                showStatus("Already downloaded: " + track.title, 3000);
                dirty = true;
                return;
            }
        }
    }
    if (library) {
        auto stored = library->getSetting("download_path:" + track.id);
        if (stored.has_value() && stored->has_value() && !(**stored).empty()) {
            std::error_code error;
            if (std::filesystem::is_regular_file(pathFromUtf8(**stored), error) && !error) {
                updateDownloadStatus(track.id, DownloadStatus::Done, track.title, **stored, {});
                showStatus("Already downloaded: " + track.title, 3000);
                dirty = true;
                return;
            }
        }
    }

    if (!remoteDownloader) {
        remoteDownloader = std::make_unique<RemoteDownloader>(YouTubeMusicConfig{});
    }
    if (!downloadWorker) {
        downloadWorker = std::make_unique<BackgroundWorker>();
    }
    cancelDownloads->store(false, std::memory_order_release);
    updateDownloadStatus(track.id, DownloadStatus::Queued, track.title, {}, {});
    ++downloadsInFlight;
    showStatus("Queued download: " + track.title, 2500);
    dirty = true;

    const auto root = downloadFolder;
    downloadWorker->post([this, track, root]() {
        const auto videoId = track.id;
        postToMain([this, videoId]() {
            updateDownloadStatus(videoId, DownloadStatus::Downloading);
            dirty = true;
        });
        auto result = remoteDownloader->download(track, root, cancelDownloads);
        if (result.has_value()) {
            const auto path = result->path;
            const auto title = track.title;
            postToMain([this, videoId, title, path]() {
                updateDownloadStatus(videoId, DownloadStatus::Done, title, path, {});
                if (library) {
                    (void)library->setSetting("download_path:" + videoId, path);
                }
                showStatus("Downloaded: " + title, 4000);
                if (downloadsInFlight > 0) {
                    --downloadsInFlight;
                }
                if (downloadsInFlight == 0) {
                    if (!scanning) {
                        startScan();
                    } else {
                        pendingDownloadScan = true;
                    }
                }
                dirty = true;
            });
        } else {
            const auto message = result.error().message;
            const auto title = track.title;
            postToMain([this, videoId, title, message]() {
                updateDownloadStatus(videoId, DownloadStatus::Failed, title, {}, message);
                showStatus("Download failed: " + message, 6000);
                if (downloadsInFlight > 0) {
                    --downloadsInFlight;
                }
                dirty = true;
            });
        }
    });
}

#endif

}
