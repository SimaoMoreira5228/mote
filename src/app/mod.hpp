#pragma once

#include "app/page_cache.hpp"
#include "app/worker.hpp"
#include "audio/playback_engine.hpp"
#include "core/safe.hpp"
#include "library/mod.hpp"
#include "media/scanner.hpp"
#include "platform/mpris.hpp"
#include "ui/artwork/cache.hpp"
#include "ui/renderer.hpp"
#include "ui/text.hpp"
#include "ui/theme.hpp"
#include "ui/ui.hpp"

#if defined(MOTE_HAVE_CURL)
#include "remote/account/mod.hpp"
#include "remote/browser_signin.hpp"
#include "remote/credentials.hpp"
#include "remote/download.hpp"
#include "remote/http/client.hpp"
#include "remote/oauth.hpp"
#include "ui/artwork/remote.hpp"
#endif

#include <SDL3/SDL.h>

#include <safe/guarded.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

struct AppOptions {
    std::string dataDirectory;
    std::string rendererDriver;
    std::string fontPath;
    std::vector<std::string> addFolders;
    bool nullAudio = false;
    bool hiddenWindow = false;
    bool scanOnStart = false;
    bool compactWindow = false;
    int windowWidth = 1280;
    int windowHeight = 720;
    int exitAfterMs = 0;
    std::string screenshotPath;
    int screenshotDelayMs = 0;
    bool enableMpris = true;
    bool stressBenchmark = false;
    std::string stressDirectory;
    std::string stressRemoteUrl;
    int64_t stressRemoteBytes = 0;
    int64_t stressRemoteDurationMs = 2000;
    int64_t stressSoakSeconds = 0;
};

enum class SettingsTextField {
    None,
    Folder,
    DownloadFolder,
    ClientId,
    ClientSecret,
};

enum class DownloadStatus {
    Queued,
    Downloading,
    Done,
    Failed,
};

struct DownloadEntry {
    std::string videoId;
    std::string title;
    DownloadStatus status = DownloadStatus::Queued;
    std::string path;
    std::string error;
};

enum class View {
    Search,
    Songs,
    Albums,
    Artists,
    AlbumDetail,
    ArtistDetail,
    PlaylistDetail,
    Liked,
    Recent,
    NowPlaying,
    Settings,
};

enum class RemoteDetailKind {
    None,
    Playlist,
    Album,
    Artist,
};

enum class RemoteModalKind {
    None,
    CreatePlaylist,
    AddToPlaylist,
    DeletePlaylist,
};

struct App {
  public:
    explicit App(AppOptions options);
    __unsafe ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    __unsafe Outcome<void> initialize();
    __unsafe int run();

  private:
    __unsafe void processEvent(const SDL_Event* event);
    __unsafe void handleKeyDown(const SDL_Event* event);
    void handleTextInput(const std::string& text);
    void updateTextInputState();
#if defined(MOTE_HAVE_CURL)
    void refreshBrowserProfiles();
    __unsafe void startBrowserProfileSignIn(const std::string& profileId);
    void
    handleBrowserProfileSignIn(bool ok, const std::string& accountName, const std::string& error);
    __unsafe void startOAuthSignIn();
    __unsafe void serviceOAuth();
    void cancelOAuthSignIn();
    __unsafe void refreshRemoteAccount();
    __unsafe void signOutRemoteAccount();
    void handleOAuthStart(const Outcome<OAuthDeviceCode>& result);
    void handleOAuthPoll(const Outcome<OAuthPollResult>& result, const std::string& accountName);
    void clearRemoteSearchResults();
    void setRemoteSearchFilter(RemoteSearchFilter filter);
    void scheduleRemoteSearch();
    __unsafe void serviceRemoteSearch();
    __unsafe void loadMoreRemoteSearch();
    __unsafe void refreshRemoteLiked();
    __unsafe void refreshRemotePlaylists();
    void refreshRemoteLibrary();
    __unsafe void refreshRemoteSavedAlbums();
    __unsafe void loadMoreRemoteSavedAlbums();
    __unsafe void refreshRemoteSavedArtists();
    __unsafe void loadMoreRemoteSavedArtists();
    void setAlbumSourceRemote(bool remote);
    void setArtistSourceRemote(bool remote);
    __unsafe static void
    remoteArtworkReady(void* context, std::string url, std::vector<uint8_t> rgba);
    __unsafe void refreshRemoteDetail();
    __unsafe void loadMoreRemoteDetail();
    void clearRemoteAccountState();
    void applyRemoteTracks(std::vector<RemoteTrack> tracks);
    void appendRemoteTracks(std::vector<RemoteTrack> tracks);
    void clearRemoteTracks();
    void syncRemoteRowLikes();
    bool isRemoteLiked(const std::string& videoId) const;
    __unsafe void toggleRemoteLike(const std::string& videoId, bool liked);
    __unsafe void setRemoteAlbumSaved(const std::string& playlistId, bool saved);
    __unsafe void setRemoteArtistSubscribed(const std::string& channelId, bool subscribed);
    bool isRemoteAlbumSaved(const std::string& playlistId) const;
    bool isRemoteArtistSubscribed(const std::string& channelId) const;
    void openRemotePlaylist(std::string playlistId, std::string playlistTitle);
    void openRemoteAlbum(
        std::string browseId,
        std::string playlistId,
        std::string title,
        std::string artist
    );
    void openRemoteArtist(std::string browseId, std::string name);
    __unsafe void syncRemoteOperations();
    void pushPendingRemoteOperation(std::string kind, std::string targetId, std::string payload);
    void openCreatePlaylistModal();
    void openAddToPlaylistModal(std::string trackId, std::string trackTitle);
    void openDeletePlaylistModal(std::string playlistId, std::string playlistTitle);
    void closeRemoteModal();
    void submitRemoteModal();
    __unsafe void createLocalPlaylistFromModal();
    __unsafe void submitCreateRemotePlaylist();
    __unsafe void submitDeleteRemotePlaylist();
    __unsafe void addRemoteTrackToPlaylist(
        const std::string& trackId,
        const std::string& playlistId,
        const std::string& playlistTitle
    );
    __unsafe void removeRemoteTrackFromPlaylist(
        const std::string& playlistId,
        const std::string& videoId,
        const std::string& trackTitle
    );
    __unsafe void retryRemoteOperation(int64_t operationId);
    __unsafe void drawRemoteModal();
    __unsafe void drawRemoteOperationsSection(float left, float& y, float width);
    void playRemoteQueryRow(int64_t index);
    __unsafe void startRemoteRadio(const std::string& videoId);
    __unsafe void playRemoteQueueIndex(int64_t index, int64_t startPositionMs);
    void handleRemoteStreamResolved(int64_t generation, const Outcome<RemoteAudioStream>& result);
    __unsafe void finishRemoteListeningSession();
    __unsafe void requestRemoteLyrics();
    void handleRemoteLyrics(std::string videoId, Outcome<std::string> result);
    void clearRemoteLyrics();
    void drawLyricsPanel(Rect area);
    bool currentListIsRemote() const;
    __unsafe void startRemoteDownload(const RemoteTrack& track);
    void updateDownloadStatus(
        const std::string& videoId,
        DownloadStatus status,
        std::string_view title = {},
        std::string_view path = {},
        std::string_view error = {}
    );
    __unsafe const DownloadEntry*
    downloadEntryFor(const std::string& videoId) const MOTE_LIFETIMEBOUND;
#endif
    void applyDownloadFolder();
    std::string remoteAccountLabel() const;
    void handleMouseWheel(float wheelY);
    void drainWorkerCallbacks();
    void pollEngineEvents();
    __unsafe void postToMain(std::function<void()> callback);
    __unsafe void pushWakeupEvent();

    void drawInterface();
    void drawCompactPlayer(Rect area);
    void drawSidebar(Rect area);
    void drawFooter(Rect area);
    void drawContent(Rect area);
    void drawTrackView(
        Rect area,
        const TrackQuery& query,
        const std::string& title,
        const std::string& subtitle,
        bool playlistHeader
    );
    __unsafe void drawAlbumsView(Rect area);
    __unsafe void drawArtistsView(Rect area);
    void drawSearchView(Rect area);
    void drawNowPlayingView(Rect area);
    __unsafe void drawSettingsView(Rect area);
    __unsafe void
    drawTrackTable(Rect body, const TrackQuery& query, int64_t total, bool showAlbumColumn);
    __unsafe void drawRemoteSearchFilters(float left, float right, float y);
    __unsafe void drawRemoteSearchResults(Rect body);
    __unsafe void drawRemoteSavedAlbums(Rect area);
    __unsafe void drawRemoteSavedArtists(Rect area);
    __unsafe void drawRemoteSourceToggle(Rect area, bool remote, bool albums);
    __unsafe void drawRemoteLoadMoreButton(Rect body, bool loading);
    void drawStatusToast();

    static uint64_t widgetId(uint32_t group, int64_t index = 0, uint32_t sub = 0);

    TrackQuery queryForCurrentView() const;
    void setView(View newView);
    void openAlbum(const std::string& album, const std::string& artist);
    void openArtist(const std::string& artist);
    void openPlaylist(PlaylistId id);
    void refreshCurrentView();
    void refreshPlaylists();
    void refreshScanFolders();
    void resetPageCaches();
    bool isTrackListView() const;
    int64_t currentPositionMs() const;
    int64_t currentDurationMs() const;
    void ensureSelectionVisible();
    void rebuildSearchQuery();
    __unsafe const TrackSummary* trackRowAt(int64_t index) MOTE_LIFETIMEBOUND;
    __unsafe const AlbumSummary* albumRowAt(int64_t index) MOTE_LIFETIMEBOUND;
    __unsafe const ArtistSummary* artistRowAt(int64_t index) MOTE_LIFETIMEBOUND;
    int64_t currentViewTotal() const;

    void toggleFavorite(TrackId id, bool favorite);
    void playQueryRow(const TrackQuery& query, int64_t rowIndex, int64_t total);
    void playQueueIndex(int64_t index, int64_t startPositionMs);
    void togglePlayPause();
    void nextTrack();
    void previousTrack();
    void seekToMs(int64_t ms);
    void seekRelative(int64_t deltaMs);
    void setVolumePercent(int percent);
    void cycleRepeat();
    void toggleShuffle();
    void onTrackFinished();
    void finishListeningSession();
    void savePlaybackState();
    void restorePlaybackState();
    void showStatus(std::string message, int64_t durationMs = 3000);
    void updateMprisSnapshot(int64_t positionOverrideMs = -1);
    void handleMprisCommand(MprisCommand command, int64_t argument);

    __unsafe void startScan();
    void serviceStressBenchmark();
    int stressWaitMs() const;
    void startStressLocal(int index);
    void startStressRemote(int64_t startPositionMs);
    __unsafe void postStressWindowEvent(bool minimize);
    void finishStressBenchmark();
    void addFolderAndScan(const std::string& path);
    void loadSettings();
    void applyTheme();
    void storeSetting(const std::string& key, const std::string& value);
    void releaseVisualResources();
    void ensureTextReady();

    AppOptions options;
    std::string databasePath;
    std::unique_ptr<Library> _Nullable library;
#if defined(MOTE_HAVE_CURL)
    std::unique_ptr<HttpClient> _Nullable remoteHttp;
    std::unique_ptr<CredentialStore> _Nullable remoteCredentials;
    std::unique_ptr<RemoteAccountService> _Nullable remoteAccount;
#endif
    std::unique_ptr<PlaybackEngine> _Nullable engine;
    BackgroundWorker worker;
    MprisService mpris;

    Ui ui;
    ArtworkCache artworkCache;
    Theme theme;
    bool textReady = false;
    uint32_t wakeupEventType = 0;
    std::string fontPath;

    struct MainQueue {
        std::deque<std::function<void()>> callbacks;
    };
    safe::guarded<MainQueue> mainQueue;

    bool running = true;
    bool initialized = false;
    bool minimized = false;
    bool dirty = true;
    int64_t nextProgressDrawMs = 0;
#if defined(MOTE_HAVE_CURL)
    bool accountSignedIn = false;
    bool accountRefreshing = false;
    std::string accountDisplayName;
    std::unique_ptr<RemoteArtwork> _Nullable remoteArtwork;
    std::string currentRemoteArtworkUrl;
    std::vector<DownloadEntry> downloadEntries;
    std::unique_ptr<RemoteDownloader> _Nullable remoteDownloader;
    std::unique_ptr<BackgroundWorker> _Nullable downloadWorker;
    std::shared_ptr<std::atomic<bool>> cancelDownloads = std::make_shared<std::atomic<bool>>(false);
    int64_t downloadsInFlight = 0;
    bool connectingBrowserProfile = false;
    bool showOAuthFields = false;
    std::vector<BrowserProfile> browserProfiles;
    bool signInStarting = false;
    bool signInPolling = false;
    std::vector<RemoteTrack> remoteTrackRows;
    std::vector<TrackSummary> remoteTrackSummaries;
    std::vector<RemoteTrack> remoteLikedTracks;
    std::vector<std::string> remoteLikedIds;
    std::vector<RemotePlaylist> remotePlaylists;
    bool remoteListActive = false;
    bool remoteLoading = false;
    std::string remoteError;
    bool remoteSearchScheduled = false;
    int64_t remoteSearchDueMs = 0;
    uint64_t remoteSearchGeneration = 0;
    uint64_t remoteLikedGeneration = 0;
    uint64_t remotePlaylistGeneration = 0;
    uint64_t remoteViewGeneration = 0;
    std::vector<RemoteTrack> remoteQueue;
    bool remoteQueueActive = false;
    bool remoteRadioLoading = false;
    uint64_t remoteRadioGeneration = 0;
    bool remotePlaybackLoading = false;
    int64_t remotePlaybackGeneration = 0;
    std::string currentRemoteId;
    bool currentRemoteLiked = false;
    RemoteModalKind remoteModal = RemoteModalKind::None;
    std::string remotePlaylistTitleInput;
    std::string remoteModalTrackId;
    std::string remoteModalTrackTitle;
    std::string remoteModalPlaylistId;
    std::string remoteModalPlaylistTitle;
    std::string remoteModalError;
    bool remoteModalBusy = false;
    float remoteModalScroll = 0.0f;
    std::vector<RemoteOperationStatus> remoteOperations;
    RemoteDetailKind detailRemoteKind = RemoteDetailKind::None;
    std::string detailRemotePlaylistId;
    std::string remoteDetailContinuation;
    RemoteSearchFilter remoteSearchFilter = RemoteSearchFilter::Songs;
    std::vector<RemoteAlbum> remoteSearchAlbums;
    std::vector<RemoteArtist> remoteSearchArtists;
    std::vector<RemotePlaylist> remoteSearchPlaylists;
    std::string remoteSearchContinuation;
    std::vector<RemoteAlbum> remoteSavedAlbums;
    std::string remoteSavedAlbumContinuation;
    std::string remoteAlbumsError;
    bool remoteAlbumsLoading = false;
    uint64_t remoteAlbumGeneration = 0;
    bool albumSourceRemote = false;
    std::vector<RemoteArtist> remoteSavedArtists;
    std::string remoteSavedArtistContinuation;
    std::string remoteArtistsError;
    bool remoteArtistsLoading = false;
    uint64_t remoteArtistGeneration = 0;
    bool artistSourceRemote = false;
    bool remoteListeningActive = false;
    bool remoteListeningPrivate = false;
    int64_t remoteListeningStartedAtMs = 0;
    int64_t remoteListeningDurationMs = 0;
    std::string lyricsText;
    std::string lyricsVideoId;
    std::string lyricsError;
    std::vector<std::string> lyricsLines;
    float lyricsWrapWidth = -1.0f;
    float lyricsScroll = 0.0f;
    bool lyricsOpen = false;
    bool lyricsLoading = false;
    uint64_t lyricsGeneration = 0;
    std::string oauthDeviceCode;
    std::string oauthUserCode;
    std::string oauthVerificationUrl;
    int64_t oauthExpiresAtMs = 0;
    int64_t oauthNextPollMs = 0;
    int oauthPollIntervalMs = 5000;
    std::string signInError;
#endif
    int64_t windowRestoreMarkMs = 0;

    View view = View::Songs;
    std::string searchQuery;
    bool searchFocused = false;
    SettingsTextField settingsField = SettingsTextField::None;
    bool textInputActive = false;
    std::string folderInput;
    std::string downloadFolder;
    std::string downloadFolderInput;
    std::string oauthClientId;
    std::string oauthClientSecret;
    std::string detailValue;
    std::string detailValue2;
    std::string detailTitle;
    std::string detailSubtitle;
    PlaylistId detailPlaylistId = 0;
    float contentScroll = 0.0f;
    float contentScrollTarget = 0.0f;
    int64_t selectedIndex = 0;
    int64_t viewTotal = 0;
    TrackQuery activeQuery;
    bool queryInitialized = false;
    Rect contentAreaRect;
    Rect searchFieldRect;
    Rect nowArtworkRect;
    Rect trackListBodyRect;

    PageCache<TrackSummary> trackPages;
    PageCache<AlbumSummary> albumPages;
    PageCache<ArtistSummary> artistPages;
    std::vector<Playlist> playlists;
    std::vector<std::string> scanFolders;
    int64_t albumTotal = 0;
    int64_t artistTotal = 0;
    int64_t playlistTrackTotal = 0;

    std::optional<QueueItem> currentItem;
    int64_t queueIndex = 0;
    int64_t queueCount = 0;
    int64_t restorePositionMs = 0;
    bool hasPlaybackPosition = false;
    bool pointerDraggingSeek = false;
    float pendingSeekValue = 0.0f;

    int64_t listeningSessionId = 0;
    bool listeningSessionActive = false;
    int64_t listeningTrackId = 0;
    int64_t listeningStartedAtMs = 0;

    bool darkTheme = false;
    int volumePercent = 100;
    bool muted = false;
    RepeatMode repeatMode = RepeatMode::Off;
    bool shuffleEnabled = false;
    bool privateSession = false;
    bool remoteArtworkEnabled = true;
    bool historyEnabled = true;
    bool remoteHistoryEnabled = false;
    bool remoteEditEnabled = false;
    bool autoplayEnabled = false;
    std::string rendererPreference = "auto";
    bool suppressProgressDraw = false;

    bool stressInitialized = false;
    int64_t stressStartedAtMs = 0;
    int64_t stressSoakDeadlineMs = 0;
    int stressStage = 0;
    int64_t stressStageStartMs = 0;
    int64_t stressNextActionMs = 0;
    int64_t stressNextWindowMs = 0;
    int stressActionIndex = 0;
    int stressMinimizeCycles = 0;
    int stressLocalSeeks = 0;
    int stressLocalTransitions = 0;
    int stressRemoteSeeks = 0;
    int stressRemoteTransitions = 0;
    uint32_t stressStartUnderruns = 0;
    bool stressMinimized = false;

    bool scanning = false;
    bool pendingDownloadScan = false;
    std::atomic<bool> cancelScan{false};
    ScanProgress scanProgress;
    std::string statusMessage;
    int64_t statusUntilMs = 0;
    std::string scanSummary;

    std::string engineError;
    int64_t runStartMs = 0;
    bool screenshotTaken = false;
};

}
