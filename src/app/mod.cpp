#include "app/mod.hpp"

#include "app/paths.hpp"
#include "core/clock.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace mote {

namespace {

std::string settingOrDefault(Library& library, std::string_view key, const std::string& fallback) {
    auto result = library.getSetting(key);
    if (result.has_value() && result->has_value()) {
        return **result;
    }
    return fallback;
}

// C parsing boundary for persisted integer settings.
__unsafe int parseStoredInt(const std::string& text, int fallback) {
    if (text.empty()) {
        return fallback;
    }
    return static_cast<int>(std::strtol(text.c_str(), nullptr, 10));
}

}

App::App(AppOptions appOptions) : options(std::move(appOptions)), artworkCache(1024 * 1024) {
    if (options.dataDirectory.empty()) {
        options.dataDirectory = defaultDataDirectory();
    } else {
        options.dataDirectory = expandUserPath(options.dataDirectory);
    }

    databasePath = options.dataDirectory + "/library.db";
    fontPath = options.fontPath;
    trackPages.setPageSize(100);
    albumPages.setPageSize(60);
    artistPages.setPageSize(100);
}

__unsafe App::~App() {
    if (initialized) {
        finishListeningSession();
        savePlaybackState();
    }

    mpris.stop();
#if defined(MOTE_HAVE_CURL)
    cancelDownloads->store(true, std::memory_order_release);
    if (downloadWorker) {
        downloadWorker->shutdown();
        downloadWorker.reset();
    }
    remoteDownloader.reset();
    remoteArtwork.reset();
#endif
    cancelScan.store(true, std::memory_order_release);
    if (engine) {
        engine->shutdown();
        engine.reset();
    }
    worker.shutdown();

    {
        auto guard = mainQueue.lock();
        guard.get().callbacks.clear();
    }

    artworkCache.release();
    ui.textRenderer().destroy();
    ui.renderer().destroy();
#if defined(MOTE_HAVE_CURL)
    remoteAccount.reset();
    remoteCredentials.reset();
    remoteHttp.reset();
#endif
    library.reset();
    initialized = false;
}

uint64_t App::widgetId(uint32_t group, int64_t index, uint32_t sub) {
    const uint64_t groupPart = static_cast<uint64_t>(group) << 56;
    const uint64_t indexPart = (static_cast<uint64_t>(index) & 0xFFFFFFFFFFULL) << 16;
    return groupPart | indexPart | static_cast<uint64_t>(sub);
}

__unsafe Outcome<void> App::initialize() {
    auto directoryResult = ensureDirectory(options.dataDirectory);
    if (!directoryResult.has_value()) {
        return directoryResult;
    }

    auto libraryResult = Library::open(databasePath);
    if (!libraryResult.has_value()) {
        return std::unexpected(libraryResult.error());
    }
    library = std::make_unique<Library>(std::move(*libraryResult));
#if defined(MOTE_HAVE_CURL)
    remoteHttp = std::make_unique<HttpClient>(false);
    remoteCredentials = createPlatformCredentialStore();
    if (!remoteCredentials) {
        return failure("failed to create credential store");
    }
    auto& credentialStore = *remoteCredentials;
    auto& httpClient = *remoteHttp;
    Library& openedLibrary = *library;
    YouTubeMusicConfig accountConfig;
    accountConfig.allowHistoryReporting = true;
    remoteAccount = std::make_unique<RemoteAccountService>(
        openedLibrary,
        httpClient,
        accountConfig,
        credentialStore
    );
    if (auto session = remoteAccount->session(); session.has_value()) {
        accountSignedIn = true;
        accountDisplayName = session->displayName;
    }
    refreshBrowserProfiles();
#endif
    if (!library->database().exec("PRAGMA cache_size = -256;").has_value()) {
        return failure("failed to configure library cache");
    }

    loadSettings();
    applyTheme();

    RendererOptions rendererOptions;
    rendererOptions.width = options.compactWindow ? 480 : options.windowWidth;
    rendererOptions.height = options.compactWindow ? 112 : options.windowHeight;
    rendererOptions.requestedDriver =
        options.rendererDriver.empty() ? rendererPreference : options.rendererDriver;
    rendererOptions.hidden = options.hiddenWindow;
    auto rendererResult = ui.renderer().create(rendererOptions);
    if (!rendererResult.has_value()) {
        return rendererResult;
    }

    wakeupEventType = SDL_RegisterEvents(1);
    if (wakeupEventType == 0) {
        return failure("failed to register SDL wakeup event");
    }
#if defined(MOTE_HAVE_CURL)
    remoteArtwork = std::make_unique<RemoteArtwork>(&App::remoteArtworkReady, this);
#endif

    engine = std::make_unique<PlaybackEngine>(EngineOptions{options.nullAudio, 12000, 20});
    engine->setWakeupCallback([this]() { pushWakeupEvent(); });
    engine->setVolume(volumePercent);
    engine->setMuted(muted);

    fontPath = options.fontPath;
    refreshPlaylists();
    refreshScanFolders();
    restorePlaybackState();

    bool addedFolder = false;
    for (auto folder : options.addFolders) {
        folder = expandUserPath(folder);
        if (folder.empty()) {
            continue;
        }
        auto addResult = library->addScanFolder(folder);
        if (addResult.has_value()) {
            addedFolder = true;
        } else {
            showStatus("Cannot add folder: " + addResult.error().message, 5000);
        }
    }
    if (addedFolder) {
        refreshScanFolders();
    }

    refreshCurrentView();
    initialized = true;
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        refreshRemoteLibrary();
        syncRemoteOperations();
    }
#endif

    if (options.enableMpris) {
        auto mprisResult = mpris.start([this](MprisCommand command, int64_t argument) {
            postToMain([this, command, argument]() { handleMprisCommand(command, argument); });
        });
        if (!mprisResult.has_value()) {
            std::fprintf(
                stderr,
                "mote: MPRIS unavailable: %s\n",
                mprisResult.error().message.c_str()
            );
        }
    }
    updateMprisSnapshot();

    if (addedFolder || options.scanOnStart) {
        startScan();
    }

    return {};
}

void App::loadSettings() {
    if (!library) {
        return;
    }
    Library& lib = *library;
    darkTheme = settingOrDefault(lib, "theme", "dark") != "light";
    volumePercent = std::clamp(parseStoredInt(settingOrDefault(lib, "volume", "100"), 100), 0, 100);
    muted = settingOrDefault(lib, "muted", "0") == "1";
    const auto repeatValue = settingOrDefault(lib, "repeat", "off");
    if (repeatValue == "all") {
        repeatMode = RepeatMode::All;
    } else if (repeatValue == "one") {
        repeatMode = RepeatMode::One;
    } else {
        repeatMode = RepeatMode::Off;
    }
    shuffleEnabled = settingOrDefault(lib, "shuffle", "0") == "1";
    privateSession = settingOrDefault(lib, "private_session", "0") == "1";
    downloadFolder = settingOrDefault(lib, "download_folder", "");
    downloadFolderInput = downloadFolder;
    remoteArtworkEnabled = settingOrDefault(lib, "remote_artwork", "1") == "1";
    historyEnabled = settingOrDefault(lib, "history_enabled", "1") == "1";
    remoteHistoryEnabled = settingOrDefault(lib, "remote_history_enabled", "0") == "1";
    remoteEditEnabled = settingOrDefault(lib, "remote_edit_enabled", "0") == "1";
    autoplayEnabled = settingOrDefault(lib, "autoplay", "0") == "1";
    rendererPreference = settingOrDefault(lib, "renderer", "software");
    oauthClientId = settingOrDefault(lib, "oauth_client_id", "");
}

void App::applyTheme() {
    theme = makeTheme(darkTheme);
    ui.theme = theme;
}

void App::storeSetting(const std::string& key, const std::string& value) {
    if (!library) {
        return;
    }
    auto result = library->setSetting(key, value);
    if (!result.has_value()) {
        showStatus("Failed to save setting: " + result.error().message);
    }
}

void App::refreshPlaylists() {
    if (!library) {
        playlists.clear();
        return;
    }
    auto result = library->listPlaylists();
    if (result.has_value()) {
        playlists = std::move(*result);
    }
}

void App::refreshScanFolders() {
    if (!library) {
        scanFolders.clear();
        return;
    }
    auto result = library->listScanFolders();
    if (result.has_value()) {
        scanFolders = std::move(*result);
    }
}

__unsafe void App::postToMain(std::function<void()> callback) {
    {
        auto guard = mainQueue.lock();
        guard.get().callbacks.push_back(std::move(callback));
    }
    pushWakeupEvent();
}

__unsafe void App::pushWakeupEvent() {
    SDL_Event event{};
    event.type = wakeupEventType;
    SDL_PushEvent(&event);
}

void App::drainWorkerCallbacks() {
    for (;;) {
        std::deque<std::function<void()>> pending;
        {
            auto guard = mainQueue.lock();
            auto& queue = guard.get().callbacks;
            if (queue.empty()) {
                return;
            }
            pending.swap(queue);
        }
        for (auto& callback : pending) {
            if (callback) {
                callback();
            }
        }
    }
}

void App::pollEngineEvents() {
    if (!engine) {
        return;
    }
    for (;;) {
        if (!engine) {
            return;
        }
        auto event = engine->pollEvent();
        if (!event.has_value()) {
            return;
        }
        if (event->kind == EngineEventKind::StateChanged) {
            dirty = true;
            updateMprisSnapshot();
            continue;
        }
        if (event->kind == EngineEventKind::TrackFinished) {
            dirty = true;
            onTrackFinished();
            updateMprisSnapshot();
            continue;
        }
        if (event->kind == EngineEventKind::Error) {
            finishListeningSession();
            if (engine) {
                restorePositionMs = engine->positionMs();
            }
            hasPlaybackPosition = true;
            engineError = event->message;
            showStatus("Playback error: " + event->message, 6000);
            dirty = true;
            updateMprisSnapshot();
        }
    }
}

void App::showStatus(std::string message, int64_t durationMs) {
    statusMessage = std::move(message);
    statusUntilMs = unixMsNow() + durationMs;
    dirty = true;
}

void App::updateMprisSnapshot(int64_t positionOverrideMs) {
    MprisSnapshot snapshot;
    snapshot.hasTrack = currentItem.has_value();
    snapshot.playing = engine && engine->state() == PlaybackState::Playing;
    snapshot.paused = engine && engine->state() == PlaybackState::Paused;
    snapshot.stopped = !snapshot.playing && !snapshot.paused;
    if (currentItem.has_value()) {
        snapshot.trackId = std::to_string(currentItem->trackId);
        snapshot.title = currentItem->title;
        snapshot.artist = currentItem->artist;
        snapshot.album = currentItem->album;
        snapshot.durationMs = currentDurationMs();
        snapshot.positionMs = positionOverrideMs >= 0 ? positionOverrideMs : currentPositionMs();
        snapshot.canGoNext = queueIndex + 1 < queueCount || repeatMode == RepeatMode::All;
        snapshot.canGoPrevious =
            queueIndex > 0 || repeatMode == RepeatMode::All || snapshot.positionMs > 0;
    }
    snapshot.volumePercent = volumePercent;
    snapshot.shuffle = shuffleEnabled;
    snapshot.loopMode = repeatMode == RepeatMode::Off ? 0 : (repeatMode == RepeatMode::All ? 1 : 2);
    mpris.update(snapshot);
}

void App::handleMprisCommand(MprisCommand command, int64_t argument) {
    if (!engine) {
        return;
    }
    switch (command) {
    case MprisCommand::Play:
        if (engine && engine->state() != PlaybackState::Playing) {
            togglePlayPause();
        }
        break;
    case MprisCommand::Pause:
        if (engine && engine->state() == PlaybackState::Playing) {
            togglePlayPause();
        }
        break;
    case MprisCommand::PlayPause:
        togglePlayPause();
        break;
    case MprisCommand::Stop:
        finishListeningSession();
        if (engine) {
            engine->stop();
        }
        restorePositionMs = 0;
        savePlaybackState();
        dirty = true;
        break;
    case MprisCommand::Next:
        nextTrack();
        break;
    case MprisCommand::Previous:
        previousTrack();
        break;
    case MprisCommand::SeekRelativeMs:
        seekRelative(argument);
        break;
    case MprisCommand::SeekToMs:
        seekToMs(argument);
        break;
    case MprisCommand::SetVolumePercent:
        setVolumePercent(static_cast<int>(argument));
        break;
    case MprisCommand::SetShuffle:
        if (shuffleEnabled != (argument != 0)) {
            toggleShuffle();
        }
        break;
    case MprisCommand::SetLoopMode: {
        if (argument == 0) {
            repeatMode = RepeatMode::Off;
        } else if (argument == 1) {
            repeatMode = RepeatMode::All;
        } else {
            repeatMode = RepeatMode::One;
        }
        const std::string value =
            repeatMode == RepeatMode::Off ? "off" : (repeatMode == RepeatMode::All ? "all" : "one");
        storeSetting("repeat", value);
        break;
    }
    case MprisCommand::Raise:
        if (ui.renderer().windowHandle() != 0) {
            ui.renderer().restoreAndRaise();
            dirty = true;
        }
        break;
    case MprisCommand::Quit:
        running = false;
        break;
    }
    updateMprisSnapshot();
}

bool App::isTrackListView() const {
    return view == View::Songs || view == View::Liked || view == View::Recent ||
        view == View::AlbumDetail || view == View::ArtistDetail || view == View::PlaylistDetail ||
        view == View::Search;
}

TrackQuery App::queryForCurrentView() const {
    TrackQuery query;
    switch (view) {
    case View::Songs:
        query.kind = TrackListKind::AllTracks;
        break;
    case View::Liked:
        query.kind = TrackListKind::Favorites;
        break;
    case View::Recent:
        query.kind = TrackListKind::History;
        break;
    case View::AlbumDetail:
        query.kind = TrackListKind::Album;
        query.value = detailValue;
        query.value2 = detailValue2;
        break;
    case View::ArtistDetail:
        query.kind = TrackListKind::Artist;
        query.value = detailValue;
        break;
    case View::PlaylistDetail:
        query.kind = TrackListKind::Playlist;
        query.playlistId = detailPlaylistId;
        break;
    case View::Search:
        query.kind = TrackListKind::Search;
        query.value = searchQuery;
        break;
    default:
        query.kind = TrackListKind::AllTracks;
        break;
    }
    return query;
}

int64_t App::currentViewTotal() const {
    if (isTrackListView()) {
        return viewTotal;
    }
    if (view == View::Albums) {
#if defined(MOTE_HAVE_CURL)
        if (accountSignedIn && albumSourceRemote) {
            return static_cast<int64_t>(remoteSavedAlbums.size());
        }
#endif
        return albumTotal;
    }
    if (view == View::Artists) {
#if defined(MOTE_HAVE_CURL)
        if (accountSignedIn && artistSourceRemote) {
            return static_cast<int64_t>(remoteSavedArtists.size());
        }
#endif
        return artistTotal;
    }
    if (view == View::NowPlaying) {
        return queueCount;
    }
    return 0;
}

void App::resetPageCaches() {
    trackPages.reset();
    albumPages.reset();
    artistPages.reset();
}

void App::refreshCurrentView() {
    if (!library) {
        return;
    }

    queryInitialized = true;
    selectedIndex = 0;
    contentScroll = 0.0f;
    contentScrollTarget = 0.0f;
    resetPageCaches();

#if defined(MOTE_HAVE_CURL)
    if (view == View::Settings && accountSignedIn) {
        syncRemoteOperations();
    }
    if (accountSignedIn && view == View::Search) {
        remoteListActive = true;
        activeQuery = queryForCurrentView();
        if (searchQuery.empty()) {
            ++remoteSearchGeneration;
            remoteSearchScheduled = false;
            remoteLoading = false;
            remoteError.clear();
            clearRemoteSearchResults();
        } else {
            scheduleRemoteSearch();
        }
        refreshPlaylists();
        refreshScanFolders();
        dirty = true;
        return;
    }
    if (accountSignedIn && view == View::Liked) {
        remoteListActive = true;
        activeQuery = queryForCurrentView();
        remoteError.clear();
        applyRemoteTracks(remoteLikedTracks);
        refreshRemoteLiked();
        refreshPlaylists();
        refreshScanFolders();
        dirty = true;
        return;
    }
    if (accountSignedIn && detailRemoteKind != RemoteDetailKind::None &&
        (view == View::PlaylistDetail || view == View::AlbumDetail || view == View::ArtistDetail)) {
        remoteListActive = true;
        activeQuery = queryForCurrentView();
        refreshRemoteDetail();
        if (detailRemoteKind == RemoteDetailKind::Album) {
            refreshRemoteSavedAlbums();
        } else if (detailRemoteKind == RemoteDetailKind::Artist) {
            refreshRemoteSavedArtists();
        }
        refreshPlaylists();
        refreshScanFolders();
        dirty = true;
        return;
    }
    if (accountSignedIn && view == View::Albums && albumSourceRemote) {
        remoteListActive = false;
        clearRemoteTracks();
        refreshRemoteSavedAlbums();
        refreshPlaylists();
        refreshScanFolders();
        dirty = true;
        return;
    }
    if (accountSignedIn && view == View::Artists && artistSourceRemote) {
        remoteListActive = false;
        clearRemoteTracks();
        refreshRemoteSavedArtists();
        refreshPlaylists();
        refreshScanFolders();
        dirty = true;
        return;
    }
    remoteListActive = false;
    if (view != View::PlaylistDetail && view != View::AlbumDetail && view != View::ArtistDetail) {
        detailRemoteKind = RemoteDetailKind::None;
    }
    clearRemoteTracks();
#endif

    if (isTrackListView()) {
        activeQuery = queryForCurrentView();
        if (!library) {
            return;
        }
        auto count = library->countTracks(activeQuery);
        viewTotal = count.has_value() ? *count : 0;
    } else if (view == View::Albums) {
        if (!library) {
            return;
        }
        auto count = library->countAlbums();
        albumTotal = count.has_value() ? *count : 0;
    } else if (view == View::Artists) {
        if (!library) {
            return;
        }
        auto count = library->countArtists();
        artistTotal = count.has_value() ? *count : 0;
    }

    refreshPlaylists();
    refreshScanFolders();
    dirty = true;
}

void App::setView(View newView) {
    if (view == newView) {
        if (newView == View::Search) {
            searchFocused = true;
        }
        dirty = true;
        return;
    }

    view = newView;
    searchFocused = newView == View::Search;
    settingsField = SettingsTextField::None;
    refreshCurrentView();
}

void App::openAlbum(const std::string& album, const std::string& artist) {
    detailRemoteKind = RemoteDetailKind::None;
    detailRemotePlaylistId.clear();
    detailValue = album;
    detailValue2 = artist;
    detailTitle = album;
    detailSubtitle = artist;
    if (view == View::AlbumDetail) {
        refreshCurrentView();
    } else {
        setView(View::AlbumDetail);
    }
}

void App::openArtist(const std::string& artist) {
    detailRemoteKind = RemoteDetailKind::None;
    detailRemotePlaylistId.clear();
    detailValue = artist;
    detailValue2.clear();
    detailTitle = artist;
    detailSubtitle = "Artist";
    if (view == View::ArtistDetail) {
        refreshCurrentView();
    } else {
        setView(View::ArtistDetail);
    }
}

void App::openPlaylist(PlaylistId id) {
    detailRemoteKind = RemoteDetailKind::None;
    detailRemotePlaylistId.clear();
    detailPlaylistId = id;
    detailValue.clear();
    detailValue2.clear();
    detailSubtitle = "Playlist";
    for (const auto& playlist : playlists) {
        if (playlist.id == id) {
            detailTitle = playlist.name;
            break;
        }
    }
    if (view == View::PlaylistDetail) {
        refreshCurrentView();
    } else {
        setView(View::PlaylistDetail);
    }
}

__unsafe const TrackSummary* App::trackRowAt(int64_t index) MOTE_LIFETIMEBOUND {
#if defined(MOTE_HAVE_CURL)
    if (remoteListActive) {
        if (index < 0 || index >= static_cast<int64_t>(remoteTrackSummaries.size())) {
            return nullptr;
        }
        return &remoteTrackSummaries[static_cast<size_t>(index)];
    }
#endif
    return trackPages.at(index, viewTotal, [this](int64_t offset, int limit) {
        return library->listTracks(activeQuery, offset, limit);
    });
}

__unsafe const AlbumSummary* App::albumRowAt(int64_t index) MOTE_LIFETIMEBOUND {
    return albumPages.at(index, albumTotal, [this](int64_t offset, int limit) {
        return library->listAlbums(offset, limit);
    });
}

__unsafe const ArtistSummary* App::artistRowAt(int64_t index) MOTE_LIFETIMEBOUND {
    return artistPages.at(index, artistTotal, [this](int64_t offset, int limit) {
        return library->listArtists(offset, limit);
    });
}

void App::rebuildSearchQuery() {
    if (view != View::Search) {
        return;
    }
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        activeQuery = queryForCurrentView();
        scheduleRemoteSearch();
        dirty = true;
        return;
    }
#endif
    activeQuery = queryForCurrentView();
    resetPageCaches();
    if (!library) {
        return;
    }
    auto count = library->countTracks(activeQuery);
    viewTotal = count.has_value() ? *count : 0;
    selectedIndex = 0;
    contentScroll = 0.0f;
    contentScrollTarget = 0.0f;
    dirty = true;
}

void App::toggleFavorite(TrackId id, bool favorite) {
    if (!library) {
        return;
    }
    auto result = library->setFavorite(id, favorite);
    if (!result.has_value()) {
        showStatus("Failed to update favorite: " + result.error().message);
        return;
    }
    trackPages.mutateRows([id, favorite](TrackSummary& row) {
        if (row.id == id) {
            row.favorite = favorite;
        }
    });
    if (view == View::Liked) {
        refreshCurrentView();
    }
    dirty = true;
}

#if defined(MOTE_HAVE_CURL)
__unsafe void App::remoteArtworkReady(void* context, std::string url, std::vector<uint8_t> rgba) {
    auto* app = static_cast<App*>(context);
    app->postToMain([app, url, rgba]() {
        if (app->remoteArtwork && app->remoteArtworkEnabled && !app->minimized &&
            app->ui.renderer().rendererHandle() != 0) {
            if (rgba.empty()) {
                app->artworkCache.markRemoteFailed(url);
            } else {
                app->artworkCache.storeRemoteImage(app->ui.renderer(), url, rgba, 128, 128);
            }
        }
        if (app->remoteArtwork) {
            app->remoteArtwork->complete(url);
        }
        app->dirty = true;
    });
}
#endif

void App::drawInterface() {
    if (minimized || ui.renderer().rendererHandle() == 0) {
        return;
    }
    ensureTextReady();
    theme = makeTheme(darkTheme);
    ui.beginFrame(theme);
    ui.renderer().beginFrame(theme.bg);

    const float width = static_cast<float>(ui.renderer().width());
    const float height = static_cast<float>(ui.renderer().height());
    const float footerHeight = 84.0f;
    const bool compactLayout = width < 900.0f;
    const float navHeight = compactLayout ? 52.0f : 0.0f;
    const bool miniPlayer = height - navHeight - footerHeight < 140.0f;

    if (miniPlayer) {
        contentAreaRect = Rect{0.0f, 0.0f, width, height};
        drawCompactPlayer(contentAreaRect);
        ui.renderer().clearClip();
        ui.endFrame();
        ui.renderer().present();
        return;
    }

    const float sidebarWidth = compactLayout ? 0.0f : 216.0f;

#if defined(MOTE_HAVE_CURL)
    const bool modalOpen = remoteModal != RemoteModalKind::None;
    const bool savedMousePressed = ui.input.mousePressed;
    const bool savedEnterPressed = ui.input.enterPressed;
    const bool savedTabPressed = ui.input.tabPressed;
    if (modalOpen) {
        ui.input.mousePressed = false;
        ui.input.enterPressed = false;
        ui.input.tabPressed = false;
    }
#endif

    const Rect sidebarRect{
        0.0f,
        0.0f,
        sidebarWidth > 0.0f ? sidebarWidth : width,
        compactLayout ? navHeight : height - footerHeight
    };
    const Rect contentRect{
        sidebarWidth,
        navHeight,
        width - sidebarWidth,
        height - navHeight - footerHeight
    };
    const Rect footerRect{0.0f, height - footerHeight, width, footerHeight};

    contentAreaRect = contentRect;
    drawSidebar(sidebarRect);
    drawContent(contentRect);
    drawFooter(footerRect);
#if defined(MOTE_HAVE_CURL)
    if (modalOpen) {
        ui.input.mousePressed = savedMousePressed;
        ui.input.enterPressed = savedEnterPressed;
        ui.input.tabPressed = savedTabPressed;
        drawRemoteModal();
    }
#endif
    drawStatusToast();
    ui.renderer().clearClip();
    ui.endFrame();
    ui.renderer().present();
}

void App::drawStatusToast() {
    if (statusMessage.empty() || unixMsNow() >= statusUntilMs) {
        return;
    }
    const float width = static_cast<float>(ui.renderer().width());
    const float textWidth = std::min(ui.measureWidth(statusMessage, 13.0f), width - 80.0f);
    const Rect toast{
        std::max(20.0f, (width - textWidth - 32.0f) * 0.5f),
        static_cast<float>(ui.renderer().height()) - 84.0f - 42.0f,
        textWidth + 32.0f,
        30.0f
    };
    ui.renderer().fillRoundedRect(toast, 6.0f, theme.ink);
    ui.drawText(toast.x + 16.0f, toast.y + 7.0f, statusMessage, theme.bg, 13.0f);
}

__unsafe int App::run() {
    if (!initialized) {
        return 1;
    }

    int64_t nextProgressDraw = 0;
    runStartMs = monotonicMs();
    const int64_t exitAtMs =
        options.exitAfterMs > 0 ? runStartMs + static_cast<int64_t>(options.exitAfterMs) : 0;
    while (running) {
        updateTextInputState();
        if (options.stressBenchmark) {
            serviceStressBenchmark();
            if (!running) {
                break;
            }
        }
#if defined(MOTE_HAVE_CURL)
        serviceOAuth();
        if (remoteSearchScheduled && monotonicMs() >= remoteSearchDueMs) {
            serviceRemoteSearch();
        }
#endif
        const auto now = monotonicMs();
        if (exitAtMs > 0 && now >= exitAtMs) {
            running = false;
            break;
        }
        const bool playing = engine && engine->state() == PlaybackState::Playing;
        int timeoutMs = -1;
        if (!minimized && (dirty || (playing && now >= nextProgressDraw))) {
            timeoutMs = 0;
        } else if (!minimized && playing) {
            timeoutMs = static_cast<int>(std::clamp<int64_t>(nextProgressDraw - now, 1, 250));
        }
        if (exitAtMs > 0) {
            const auto remaining = static_cast<int>(std::clamp<int64_t>(exitAtMs - now, 1, 1000));
            timeoutMs = timeoutMs < 0 ? remaining : std::min(timeoutMs, remaining);
        }
        const int64_t screenshotAtMs = runStartMs + options.screenshotDelayMs;
        const bool screenshotPending = !options.screenshotPath.empty() && !screenshotTaken;
        if (screenshotPending) {
            if (now >= screenshotAtMs) {
                timeoutMs = 0;
            } else {
                const auto remaining =
                    static_cast<int>(std::clamp<int64_t>(screenshotAtMs - now, 1, 1000));
                timeoutMs = timeoutMs < 0 ? remaining : std::min(timeoutMs, remaining);
            }
        }
#if defined(MOTE_HAVE_CURL)
        if (!oauthDeviceCode.empty() && !signInPolling) {
            if (now >= oauthNextPollMs) {
                timeoutMs = 0;
            } else {
                const auto remaining =
                    static_cast<int>(std::clamp<int64_t>(oauthNextPollMs - now, 1, 1000));
                timeoutMs = timeoutMs < 0 ? remaining : std::min(timeoutMs, remaining);
            }
        }
        if (remoteSearchScheduled) {
            if (now >= remoteSearchDueMs) {
                timeoutMs = 0;
            } else {
                const auto remaining =
                    static_cast<int>(std::clamp<int64_t>(remoteSearchDueMs - now, 1, 1000));
                timeoutMs = timeoutMs < 0 ? remaining : std::min(timeoutMs, remaining);
            }
        }
#endif
        if (options.stressBenchmark) {
            const int stressTimeout = stressWaitMs();
            timeoutMs = timeoutMs < 0 ? stressTimeout : std::min(timeoutMs, stressTimeout);
        }

        SDL_Event event{};
        const bool hasEvent =
            timeoutMs == 0 ? SDL_PollEvent(&event) : SDL_WaitEventTimeout(&event, timeoutMs);
        if (hasEvent) {
            processEvent(&event);
            while (running && SDL_PollEvent(&event)) {
                processEvent(&event);
            }
        }

        drainWorkerCallbacks();
        pollEngineEvents();

        const auto drawNow = monotonicMs();
        const bool playingNow = engine && engine->state() == PlaybackState::Playing;
        const bool screenshotDue = screenshotPending && drawNow >= screenshotAtMs;
        const bool needDraw =
            !minimized && (dirty || screenshotDue || (playingNow && drawNow >= nextProgressDraw));
        if (needDraw) {
            dirty = false;
            drawInterface();
            if (engine && engine->state() == PlaybackState::Playing) {
                nextProgressDraw = drawNow + 250;
            }
            if (!options.screenshotPath.empty() && !screenshotTaken &&
                drawNow >= runStartMs + options.screenshotDelayMs) {
                screenshotTaken = ui.renderer().saveScreenshot(options.screenshotPath);
                if (options.exitAfterMs <= 0) {
                    running = false;
                }
            }
        }

        ui.input.mousePressed = false;
        ui.input.mouseReleased = false;
        ui.input.enterPressed = false;
        ui.input.wheelY = 0.0f;
        ui.input.tabPressed = false;
    }

    finishListeningSession();
    restorePositionMs = currentPositionMs();
    savePlaybackState();
    mpris.stop();
#if defined(MOTE_HAVE_CURL)
    cancelDownloads->store(true, std::memory_order_release);
    if (downloadWorker) {
        downloadWorker->shutdown();
        downloadWorker.reset();
    }
    remoteDownloader.reset();
    remoteArtwork.reset();
#endif
    cancelScan.store(true, std::memory_order_release);
    if (engine) {
        engine->shutdown();
    }
    worker.shutdown();
    return 0;
}

}
