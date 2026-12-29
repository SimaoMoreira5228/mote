#include "app/app.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mote {

namespace {

constexpr uint32_t kTrackRowGroup = 101;
constexpr uint32_t kTrackLikeGroup = 102;
constexpr uint32_t kPlayAllButton = 103;
constexpr uint32_t kAddPlayingButton = 104;
constexpr uint32_t kRemoteDeletePlaylistButton = 105;
constexpr uint32_t kTrackDownloadGroup = 106;
constexpr uint32_t kTrackRadioGroup = 107;
constexpr uint32_t kTrackAddGroup = 108;
constexpr uint32_t kTrackRemoveGroup = 109;
constexpr uint32_t kAlbumCardGroup = 110;
constexpr uint32_t kArtistRowGroup = 111;
constexpr uint32_t kRemoteAlbumToggleButton = 112;
constexpr uint32_t kRemoteArtistToggleButton = 113;

constexpr float kRowHeight = 52.0f;
constexpr float kTableHeaderHeight = 30.0f;

uint64_t seedFromText(const std::string& text) {
    uint64_t hash = 1469598103934665603ULL;
    for (const auto character : text) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string formatTime(int64_t milliseconds) {
    if (milliseconds < 0) {
        milliseconds = 0;
    }
    const int64_t totalSeconds = milliseconds / 1000;
    const int64_t minutes = totalSeconds / 60;
    const int64_t seconds = totalSeconds % 60;
    std::string result = std::to_string(minutes) + ":";
    if (seconds < 10) {
        result += '0';
    }
    result += std::to_string(seconds);
    return result;
}

bool isDetailView(View view) {
    return view == View::AlbumDetail || view == View::ArtistDetail || view == View::PlaylistDetail;
}

}

void App::drawContent(Rect area) {
    ui.renderer().setClip(area);
    if (view == View::Albums) {
        drawAlbumsView(area);
    } else if (view == View::Artists) {
        drawArtistsView(area);
    } else if (view == View::Search) {
        drawSearchView(area);
    } else if (view == View::NowPlaying) {
        drawNowPlayingView(area);
    } else if (view == View::Settings) {
        drawSettingsView(area);
    } else {
        const auto query = queryForCurrentView();
        std::string title = "Songs";
        std::string subtitle;
        switch (view) {
        case View::Liked:
            title = "Liked";
#if defined(MOTE_HAVE_CURL)
            if (accountSignedIn) {
                subtitle = "YouTube Music";
            }
#endif
            break;
        case View::Recent:
            title = "Recently played";
            break;
        case View::AlbumDetail:
            title = detailTitle;
            subtitle = detailSubtitle;
            break;
        case View::ArtistDetail:
            title = detailTitle;
            subtitle = detailSubtitle;
            break;
        case View::PlaylistDetail:
            title = detailTitle;
            subtitle = detailSubtitle;
            break;
        default:
            break;
        }
        bool playlistHeader = view == View::PlaylistDetail;
#if defined(MOTE_HAVE_CURL)
        if (detailRemoteKind != RemoteDetailKind::None) {
            playlistHeader = false;
        }
#endif
        drawTrackView(area, query, title, subtitle, playlistHeader);
    }
    ui.renderer().clearClip();
}

void App::drawTrackView(
    Rect area,
    const TrackQuery& query,
    const std::string& title,
    const std::string& subtitle,
    bool playlistHeader
) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);

    if (selectedIndex >= viewTotal) {
        selectedIndex = std::max<int64_t>(0, viewTotal - 1);
    }

    const Rect playButton{right - 78.0f, top + 4.0f, 78.0f, 36.0f};
    bool remoteMore = false;
    bool remoteDelete = false;
    bool remoteAlbumToggle = false;
    bool remoteAlbumSaved = false;
    bool remoteArtistToggle = false;
    bool remoteArtistSubscribed = false;
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        if (view == View::Search && remoteSearchFilter == RemoteSearchFilter::Songs) {
            remoteMore = !remoteSearchContinuation.empty();
        } else if (view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist) {
            remoteMore = !remoteDetailContinuation.empty();
            remoteDelete = true;
        }
        if (view == View::AlbumDetail && detailRemoteKind == RemoteDetailKind::Album &&
            !detailRemotePlaylistId.empty()) {
            remoteAlbumToggle = true;
            remoteAlbumSaved = isRemoteAlbumSaved(detailRemotePlaylistId);
        }
        if (view == View::ArtistDetail && detailRemoteKind == RemoteDetailKind::Artist &&
            !detailValue.empty()) {
            remoteArtistToggle = true;
            remoteArtistSubscribed = isRemoteArtistSubscribed(detailValue);
        }
    }
#endif
    const float controlsLeft = playButton.x - (playlistHeader ? 128.0f : 0.0f) -
        (remoteMore ? 144.0f : 0.0f) - (remoteDelete ? 88.0f : 0.0f) -
        ((remoteAlbumToggle || remoteArtistToggle) ? 122.0f : 0.0f);
    const std::string countText = std::to_string(viewTotal) + (viewTotal == 1 ? " song" : " songs");
    const float countWidth = ui.measureWidth(countText, 14.0f);
    const float measureTitle = ui.measureWidth(title, 32.0f, true);
    const float titleArea = std::max(0.0f, controlsLeft - left - 12.0f);
    const float titleWidth = std::min(measureTitle, std::max(0.0f, titleArea - countWidth - 16.0f));
    ui.drawEllipsized(Rect{left, top, titleWidth, 44.0f}, title, theme.ink, 32.0f, true);
    const float countX = left + titleWidth + 16.0f;
    if (countX + countWidth <= controlsLeft) {
        ui.drawText(countX, top + 17.0f, countText, theme.mute, 14.0f);
    }

    float headerHeight = 44.0f + 16.0f;
    if (!subtitle.empty()) {
        ui.drawEllipsized(
            Rect{left, top + 40.0f, right - left, 20.0f},
            subtitle,
            theme.mute,
            14.0f
        );
        headerHeight += 22.0f;
    }

    const bool playHovered = playButton.contains(ui.input.mouseX, ui.input.mouseY);
    ui.renderer().fillRoundedRect(
        playButton,
        6.0f,
        playHovered ? mix(theme.ink, theme.bg, 0.12f) : theme.ink
    );
    const uint64_t playAllId = widgetId(kPlayAllButton);
    if (ui.buttonBehavior(playAllId, playButton) && viewTotal > 0) {
        playQueryRow(query, 0, viewTotal);
    }
    ui.drawTextMidY(
        playButton.x + 16.0f,
        playButton.y + playButton.h * 0.5f,
        "Play",
        theme.bg,
        14.0f,
        true
    );
    ui.drawFocusRing(playAllId, playButton);

#if defined(MOTE_HAVE_CURL)
    if (remoteAlbumToggle || remoteArtistToggle) {
        const Rect toggleButton{playButton.x - 10.0f - 112.0f, top + 4.0f, 112.0f, 36.0f};
        const bool hovered = toggleButton.contains(ui.input.mouseX, ui.input.mouseY);
        ui.renderer().fillRoundedRect(
            toggleButton,
            6.0f,
            hovered ? mix(theme.panel, theme.ink, 0.1f) : theme.panel
        );
        const uint64_t toggleId =
            widgetId(remoteAlbumToggle ? kRemoteAlbumToggleButton : kRemoteArtistToggleButton);
        if (ui.buttonBehavior(toggleId, toggleButton)) {
            if (remoteAlbumToggle) {
                const auto playlistId = detailRemotePlaylistId;
                setRemoteAlbumSaved(playlistId, !remoteAlbumSaved);
            } else {
                const auto channelId = detailValue;
                setRemoteArtistSubscribed(channelId, !remoteArtistSubscribed);
            }
        }
        std::string_view label;
        if (remoteAlbumToggle) {
            label = remoteAlbumSaved ? "Remove album" : "Save album";
        } else {
            label = remoteArtistSubscribed ? "Unsubscribe" : "Subscribe";
        }
        ui.drawTextMidY(
            toggleButton.x + 14.0f,
            toggleButton.y + toggleButton.h * 0.5f,
            label,
            theme.ink,
            13.0f,
            true
        );
        ui.drawFocusRing(toggleId, toggleButton);
    }
    if (remoteDelete) {
        const Rect deleteButton{playButton.x - 10.0f - 78.0f, top + 4.0f, 78.0f, 36.0f};
        const bool deleteHovered = deleteButton.contains(ui.input.mouseX, ui.input.mouseY);
        ui.renderer().fillRoundedRect(
            deleteButton,
            6.0f,
            deleteHovered ? mix(theme.panel, theme.err, 0.16f) : theme.panel
        );
        const uint64_t deleteId = widgetId(kRemoteDeletePlaylistButton);
        if (ui.buttonBehavior(deleteId, deleteButton)) {
            openDeletePlaylistModal(detailValue, detailTitle);
        }
        ui.drawTextMidY(
            deleteButton.x + 14.0f,
            deleteButton.y + deleteButton.h * 0.5f,
            "Delete",
            theme.err,
            13.0f,
            true
        );
        ui.drawFocusRing(deleteId, deleteButton);
    }
#endif

    if (playlistHeader) {
        const Rect addButton{playButton.x - 12.0f - 116.0f, top + 4.0f, 116.0f, 36.0f};
        const bool addHovered = addButton.contains(ui.input.mouseX, ui.input.mouseY);
        if (addHovered) {
            ui.renderer().fillRoundedRect(addButton, 6.0f, theme.panel);
        }
        const uint64_t addPlayingId = widgetId(kAddPlayingButton);
        if (ui.buttonBehavior(addPlayingId, addButton) && currentItem.has_value() && library) {
            auto result = library->addTrackToPlaylist(detailPlaylistId, currentItem->trackId);
            if (result.has_value()) {
                refreshCurrentView();
                showStatus("Added to playlist");
            } else {
                showStatus("Cannot add track: " + result.error().message);
            }
        }
        const bool enabled = currentItem.has_value();
        ui.drawTextMidY(
            addButton.x + 12.0f,
            addButton.y + addButton.h * 0.5f,
            "Add playing",
            enabled ? theme.ink : theme.mute,
            14.0f
        );
        ui.drawFocusRing(addPlayingId, addButton);
    }

#if defined(MOTE_HAVE_CURL)
    if (remoteMore) {
        const float slotRight = remoteDelete ? playButton.x - 98.0f : playButton.x - 12.0f;
        drawRemoteLoadMoreButton(Rect{0.0f, top + 4.0f, slotRight, 36.0f}, remoteLoading);
    }
#endif

    const float tableTop = top + headerHeight;
    const Rect tableRect{left, tableTop, right - left, area.bottom() - tableTop - 16.0f};
    drawTrackTable(tableRect, query, viewTotal, !isDetailView(view));
}

void App::drawTrackTable(Rect body, const TrackQuery& query, int64_t total, bool showAlbumColumn) {
    const float headerHeight = kTableHeaderHeight;
    const Rect
        rowsRect{body.x, body.y + headerHeight, body.w, std::max(0.0f, body.h - headerHeight)};
    trackListBodyRect = rowsRect;

    const float timeWidth = 64.0f;
    const float likeWidth = 44.0f;
#if defined(MOTE_HAVE_CURL)
    const bool remoteColumns = remoteListActive;
    const bool remotePlaylistDetail =
        view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist;
#else
    const bool remoteColumns = false;
    const bool remotePlaylistDetail = false;
#endif
    const float downloadWidth = remoteColumns ? 38.0f : 0.0f;
    const float radioWidth = remoteColumns ? 38.0f : 0.0f;
    const float addWidth = remoteColumns ? 38.0f : 0.0f;
    const float removeWidth = remotePlaylistDetail ? 38.0f : 0.0f;
    const bool albumVisible = showAlbumColumn && body.w >= 780.0f;
    const float albumWidth = albumVisible ? body.w * 0.23f : 0.0f;
    const float titleWidth = body.w - albumWidth - likeWidth - downloadWidth - radioWidth -
        addWidth - removeWidth - timeWidth;
    const float titleTextLeft = body.x + 80.0f;

    ui.drawText(body.x + 24.0f, body.y + 5.0f, "Title", theme.mute, 13.0f);
    if (albumVisible) {
        ui.drawText(body.x + titleWidth + 12.0f, body.y + 5.0f, "Album", theme.mute, 13.0f);
    }
    ui.drawText(
        body.x + titleWidth + albumWidth + downloadWidth + radioWidth + addWidth + removeWidth +
            likeWidth + 8.0f,
        body.y + 5.0f,
        "Time",
        theme.mute,
        13.0f
    );

    if (total <= 0) {
#if defined(MOTE_HAVE_CURL)
        if (remoteListActive) {
            if (remoteLoading) {
                ui.drawText(
                    body.x + 24.0f,
                    rowsRect.y + 40.0f,
                    "Loading from YouTube Music...",
                    theme.mute,
                    16.0f
                );
                return;
            }
            if (!remoteError.empty()) {
                ui.drawText(
                    body.x + 24.0f,
                    rowsRect.y + 40.0f,
                    "YouTube Music unavailable.",
                    theme.ink,
                    18.0f,
                    true
                );
                ui.drawEllipsized(
                    Rect{body.x + 24.0f, rowsRect.y + 68.0f, body.w - 48.0f, 20.0f},
                    remoteError,
                    theme.err,
                    14.0f
                );
                return;
            }
            const char* title = "Nothing here yet.";
            const char* hint = "";
            if (query.kind == TrackListKind::Search) {
                title = "No YouTube Music matches.";
                hint = "Try a different song, album or artist.";
            } else if (query.kind == TrackListKind::Favorites) {
                title = "No liked songs yet.";
                hint = "Songs you like will appear here.";
            } else if (query.kind == TrackListKind::Playlist) {
                title = "This playlist is empty.";
                hint = "Add songs to it in YouTube Music.";
            }
            ui.drawText(body.x + 24.0f, rowsRect.y + 40.0f, title, theme.ink, 18.0f, true);
            if (hint[0] != '\0') {
                ui.drawText(body.x + 24.0f, rowsRect.y + 68.0f, hint, theme.mute, 14.0f);
            }
            return;
        }
#endif
        const std::string title =
            query.kind == TrackListKind::Search ? "No matches here." : "Nothing here yet.";
        ui.drawText(body.x + 24.0f, rowsRect.y + 40.0f, title, theme.ink, 18.0f, true);
        std::string hint;
        if (query.kind == TrackListKind::Search) {
            hint = "Try a different song, album or artist.";
        } else if (query.kind == TrackListKind::Favorites) {
            hint = "Songs you like will appear here.";
        } else if (query.kind == TrackListKind::History) {
            hint = "Tracks you play will appear here.";
        } else if (query.kind == TrackListKind::AllTracks) {
            hint = "Add a music folder in Settings to build your library.";
        }
        if (!hint.empty()) {
            ui.drawText(body.x + 24.0f, rowsRect.y + 68.0f, hint, theme.mute, 14.0f);
        }
        return;
    }

    const float totalHeight = static_cast<float>(total) * kRowHeight;
    const float maxScroll = std::max(0.0f, totalHeight - rowsRect.h);
    if (contentScroll > maxScroll) {
        contentScroll = maxScroll;
    }
    if (contentScroll < 0.0f) {
        contentScroll = 0.0f;
    }

    ui.renderer().setClip(rowsRect);
    const int64_t first = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / kRowHeight));
    const int64_t last = std::min<int64_t>(
        total,
        static_cast<int64_t>(std::ceil((contentScroll + rowsRect.h) / kRowHeight))
    );

    for (int64_t index = first; index < last; ++index) {
        const TrackSummary* row = trackRowAt(index);
        if (row == nullptr) {
            continue;
        }

        const float rowY = rowsRect.y + static_cast<float>(index) * kRowHeight - contentScroll;
        const Rect rowRect{body.x, rowY, body.w, kRowHeight};
        const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
        const bool selected = index == selectedIndex;
        if (hovered || selected) {
            ui.renderer().fillRoundedRect(rowRect, 6.0f, theme.panel);
        }

        bool isCurrent = false;
#if defined(MOTE_HAVE_CURL)
        const bool remoteRow =
            remoteListActive && index >= 0 && index < static_cast<int64_t>(remoteTrackRows.size());
        if (remoteRow) {
            isCurrent = currentItem.has_value() && !currentRemoteId.empty() &&
                remoteTrackRows[static_cast<size_t>(index)].id == currentRemoteId;
        } else
#endif
        {
            isCurrent = currentItem.has_value() && currentItem->trackId == row->id;
        }
        const Rect heartRect{rowRect.right() - timeWidth - likeWidth, rowY, likeWidth, kRowHeight};
        bool heartClicked = false;
        const uint64_t likeId = widgetId(kTrackLikeGroup, row->id);
        if (ui.buttonBehavior(likeId, heartRect)) {
            heartClicked = true;
#if defined(MOTE_HAVE_CURL)
            if (remoteRow) {
                toggleRemoteLike(remoteTrackRows[static_cast<size_t>(index)].id, !row->favorite);
            } else
#endif
            {
                toggleFavorite(row->id, !row->favorite);
            }
        }
        if (heartRect.contains(ui.input.mouseX, ui.input.mouseY)) {
            ui.renderer().fillRoundedRect(heartRect, 6.0f, theme.panel);
        }
        drawHeart(
            ui.renderer(),
            Point{heartRect.x + heartRect.w * 0.5f, heartRect.y + heartRect.h * 0.5f},
            18.0f,
            row->favorite,
            row->favorite ? theme.ink : theme.mute
        );
        ui.drawFocusRing(likeId, heartRect);

        bool downloadClicked = false;
        bool overDownload = false;
        bool radioClicked = false;
        bool overRadio = false;
        bool addClicked = false;
        bool overAdd = false;
        bool removeClicked = false;
        bool overRemove = false;
#if defined(MOTE_HAVE_CURL)
        if (remoteRow) {
            const auto& remoteTrack = remoteTrackRows[static_cast<size_t>(index)];
            const Rect downloadRect{heartRect.x - downloadWidth, rowY, downloadWidth, kRowHeight};
            overDownload = downloadRect.contains(ui.input.mouseX, ui.input.mouseY);
            if (overDownload) {
                ui.renderer().fillRoundedRect(downloadRect, 6.0f, theme.panel);
            }
            const uint64_t downloadId = widgetId(kTrackDownloadGroup, row->id);
            if (ui.buttonBehavior(downloadId, downloadRect)) {
                downloadClicked = true;
                startRemoteDownload(remoteTrack);
            }
            const auto* entry = downloadEntryFor(remoteTrack.id);
            const bool done = entry != nullptr && entry->status == DownloadStatus::Done;
            const bool active = entry != nullptr &&
                (entry->status == DownloadStatus::Queued ||
                 entry->status == DownloadStatus::Downloading);
            const bool failed = entry != nullptr && entry->status == DownloadStatus::Failed;
            const Color iconColor = failed
                ? theme.err
                : (active ? theme.dot
                          : (done ? theme.ink : (overDownload ? theme.ink : theme.mute)));
            const Rect iconRect{downloadRect.x + 11.0f, downloadRect.y + 18.0f, 16.0f, 16.0f};
            if (done) {
                drawCheckIcon(ui.renderer(), iconRect, iconColor);
            } else {
                drawDownloadIcon(ui.renderer(), iconRect, iconColor);
            }
            ui.drawFocusRing(downloadId, downloadRect);

            const Rect radioRect{downloadRect.x - radioWidth, rowY, radioWidth, kRowHeight};
            overRadio = radioRect.contains(ui.input.mouseX, ui.input.mouseY);
            if (overRadio) {
                ui.renderer().fillRoundedRect(radioRect, 6.0f, theme.panel);
            }
            const uint64_t radioId = widgetId(kTrackRadioGroup, row->id);
            if (ui.buttonBehavior(radioId, radioRect)) {
                radioClicked = true;
                startRemoteRadio(remoteTrack.id);
            }
            const Color radioColor = overRadio ? theme.ink : theme.mute;
            drawRadioIcon(
                ui.renderer(),
                Rect{radioRect.x + 11.0f, radioRect.y + 18.0f, 16.0f, 16.0f},
                radioColor
            );
            ui.drawFocusRing(radioId, radioRect);

            const Rect addRect{radioRect.x - addWidth, rowY, addWidth, kRowHeight};
            overAdd = addRect.contains(ui.input.mouseX, ui.input.mouseY);
            if (overAdd) {
                ui.renderer().fillRoundedRect(addRect, 6.0f, theme.panel);
            }
            const uint64_t addId = widgetId(kTrackAddGroup, row->id);
            if (ui.buttonBehavior(addId, addRect)) {
                addClicked = true;
                openAddToPlaylistModal(remoteTrack.id, remoteTrack.title);
            }
            const Color addColor = overAdd ? theme.ink : theme.mute;
            drawAddIcon(
                ui.renderer(),
                Rect{addRect.x + 11.0f, addRect.y + 18.0f, 16.0f, 16.0f},
                addColor
            );
            ui.drawFocusRing(addId, addRect);

            if (remotePlaylistDetail) {
                const Rect removeRect{addRect.x - removeWidth, rowY, removeWidth, kRowHeight};
                overRemove = removeRect.contains(ui.input.mouseX, ui.input.mouseY);
                if (overRemove) {
                    ui.renderer().fillRoundedRect(removeRect, 6.0f, theme.panel);
                }
                const uint64_t removeId = widgetId(kTrackRemoveGroup, row->id);
                if (ui.buttonBehavior(removeId, removeRect)) {
                    removeClicked = true;
                    removeRemoteTrackFromPlaylist(detailValue, remoteTrack.id, remoteTrack.title);
                }
                const Color removeColor = overRemove ? theme.err : theme.mute;
                drawRemoveIcon(
                    ui.renderer(),
                    Rect{removeRect.x + 11.0f, removeRect.y + 18.0f, 16.0f, 16.0f},
                    removeColor
                );
                ui.drawFocusRing(removeId, removeRect);
            }
        }
#endif

        const uint64_t rowId = widgetId(kTrackRowGroup, index);
        if (!heartClicked && !downloadClicked && !overDownload && !radioClicked && !overRadio &&
            !addClicked && !overAdd && !removeClicked && !overRemove &&
            !heartRect.contains(ui.input.mouseX, ui.input.mouseY) &&
            ui.buttonBehavior(rowId, rowRect)) {
            playQueryRow(query, index, total);
        }

        const float centerY = rowY + kRowHeight * 0.5f;
        if (isCurrent) {
            ui.renderer().fillCircle(
                Rect{rowRect.x + 16.0f, centerY - 4.0f, 8.0f, 8.0f},
                theme.dot
            );
        }
        const Rect artRect{rowRect.x + 30.0f, centerY - 20.0f, 40.0f, 40.0f};
        const auto artworkSeed = seedFromText(row->title + row->album);
        if (library) {
#if defined(MOTE_HAVE_CURL)
            if (remoteRow && index >= 0 && index < static_cast<int64_t>(remoteTrackRows.size())) {
                drawArtwork(
                    artworkCache,
                    ui,
                    *library,
                    remoteArtwork.get(),
                    remoteArtworkEnabled,
                    artRect,
                    {},
                    remoteTrackRows[static_cast<size_t>(index)].thumbnailUrl,
                    artworkSeed
                );
            } else
#endif
            {
#if defined(MOTE_HAVE_CURL)
                drawArtwork(
                    artworkCache,
                    ui,
                    *library,
                    remoteArtwork.get(),
                    remoteArtworkEnabled,
                    artRect,
                    row->artworkHash,
                    {},
                    artworkSeed
                );
#else
                drawArtwork(artworkCache, ui, *library, artRect, row->artworkHash, artworkSeed);
#endif
            }
        }
        const float textRight = body.x + titleWidth - 8.0f;
        ui.drawEllipsized(
            Rect{titleTextLeft, centerY - 20.0f, std::max(20.0f, textRight - titleTextLeft), 20.0f},
            row->title,
            theme.ink,
            14.0f,
            isCurrent || selected
        );
        ui.drawEllipsized(
            Rect{titleTextLeft, centerY + 1.0f, std::max(20.0f, textRight - titleTextLeft), 18.0f},
            row->artist,
            theme.mute,
            13.0f
        );
        if (albumVisible) {
            ui.drawEllipsized(
                Rect{body.x + titleWidth + 12.0f, centerY - 9.0f, albumWidth - 24.0f, 20.0f},
                row->album,
                theme.mute,
                14.0f
            );
        }
        const std::string timeText = formatTime(row->durationMs);
        ui.drawTextMidY(heartRect.x + likeWidth + 12.0f, centerY, timeText, theme.mute, 13.0f);
    }
    ui.renderer().clearClip();

    if (maxScroll > 0.0f && rowsRect.h > 0.0f) {
        const float trackX = body.right() - 4.0f;
        const float thumbHeight = std::max(24.0f, rowsRect.h * (rowsRect.h / totalHeight));
        const float thumbY = rowsRect.y + (contentScroll / maxScroll) * (rowsRect.h - thumbHeight);
        ui.renderer().fillRect(
            Rect{trackX, rowsRect.y, 3.0f, rowsRect.h},
            withAlpha(theme.line, 160)
        );
        ui.renderer().fillRoundedRect(Rect{trackX, thumbY, 3.0f, thumbHeight}, 1.5f, theme.mute);
    }
}

void App::drawAlbumsView(Rect area) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);

    bool remoteSource = false;
    int64_t shownTotal = albumTotal;
#if defined(MOTE_HAVE_CURL)
    remoteSource = accountSignedIn && albumSourceRemote;
    if (remoteSource) {
        shownTotal = static_cast<int64_t>(remoteSavedAlbums.size());
    }
#endif
    ui.drawText(left, top, "Albums", theme.ink, 32.0f, true);
    const float titleWidth = ui.measureWidth("Albums", 32.0f, true);
    const std::string countText =
        std::to_string(shownTotal) + (shownTotal == 1 ? " album" : " albums");
    ui.drawText(left + titleWidth + 16.0f, top + 17.0f, countText, theme.mute, 14.0f);
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        drawRemoteSourceToggle(area, albumSourceRemote, true);
    }
#endif

    const Rect body{left, top + 60.0f, right - left, area.bottom() - (top + 60.0f) - 16.0f};
#if defined(MOTE_HAVE_CURL)
    if (remoteSource) {
        drawRemoteSavedAlbums(body);
        return;
    }
#endif
    if (albumTotal <= 0) {
        ui.drawText(body.x, body.y + 24.0f, "No albums yet.", theme.ink, 18.0f, true);
        ui.drawText(
            body.x,
            body.y + 52.0f,
            "Add a music folder in Settings to build your library.",
            theme.mute,
            14.0f
        );
        return;
    }

    constexpr float minCardWidth = 156.0f;
    constexpr float gap = 20.0f;
    const int columns = std::max(2, static_cast<int>((body.w + gap) / (minCardWidth + gap)));
    const float cardWidth =
        (body.w - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    const float cardHeight = cardWidth + 50.0f;
    const int64_t rowCount = (albumTotal + columns - 1) / columns;
    const float totalHeight = static_cast<float>(rowCount) * cardHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    ui.renderer().setClip(body);
    const int64_t firstRow = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / cardHeight));
    const int64_t lastRow = std::min<int64_t>(
        rowCount,
        static_cast<int64_t>(std::ceil((contentScroll + body.h) / cardHeight))
    );
    const std::string currentAlbum = currentItem.has_value() ? currentItem->album : std::string();

    for (int64_t rowIndex = firstRow; rowIndex < lastRow; ++rowIndex) {
        for (int column = 0; column < columns; ++column) {
            const int64_t index = rowIndex * columns + column;
            if (index >= albumTotal) {
                break;
            }
            const AlbumSummary* album = albumRowAt(index);
            if (album == nullptr) {
                continue;
            }
            const float x = body.x + static_cast<float>(column) * (cardWidth + gap);
            const float y = body.y + static_cast<float>(rowIndex) * cardHeight - contentScroll;
            const Rect cardRect{x, y, cardWidth, cardHeight};
            const bool hovered = cardRect.contains(ui.input.mouseX, ui.input.mouseY);

            const Rect artRect{x, y, cardWidth, cardWidth};
            artworkCache.draw(
                ui,
                *library,
                artRect,
                album->artworkHash,
                seedFromText(album->name + "|" + album->artist)
            );
            if (hovered) {
                ui.renderer().strokeRect(artRect, withAlpha(theme.ink, 70), 1.0f);
            }

            const bool active = !currentAlbum.empty() && album->name == currentAlbum;
            float nameX = x;
            const float centerY = y + cardWidth + 16.0f;
            if (active) {
                ui.renderer().fillCircle(Rect{x + 1.0f, centerY - 4.0f, 8.0f, 8.0f}, theme.dot);
                nameX = x + 15.0f;
            }
            ui.drawEllipsized(
                Rect{nameX, centerY - 10.0f, cardWidth - (nameX - x), 20.0f},
                album->name,
                theme.ink,
                14.0f,
                true
            );
            ui.drawEllipsized(
                Rect{x, y + cardWidth + 31.0f, cardWidth, 18.0f},
                album->artist,
                theme.mute,
                13.0f
            );

            const uint64_t cardId = widgetId(kAlbumCardGroup, index);
            if (ui.buttonBehavior(cardId, cardRect)) {
                openAlbum(album->name, album->artist);
            }
            ui.drawFocusRing(cardId, artRect);
        }
    }
    ui.renderer().clearClip();
}

void App::drawArtistsView(Rect area) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);

    bool remoteSource = false;
    int64_t shownTotal = artistTotal;
#if defined(MOTE_HAVE_CURL)
    remoteSource = accountSignedIn && artistSourceRemote;
    if (remoteSource) {
        shownTotal = static_cast<int64_t>(remoteSavedArtists.size());
    }
#endif
    ui.drawText(left, top, "Artists", theme.ink, 32.0f, true);
    const float titleWidth = ui.measureWidth("Artists", 32.0f, true);
    const std::string countText =
        std::to_string(shownTotal) + (shownTotal == 1 ? " artist" : " artists");
    ui.drawText(left + titleWidth + 16.0f, top + 17.0f, countText, theme.mute, 14.0f);
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        drawRemoteSourceToggle(area, artistSourceRemote, false);
    }
#endif

    const Rect body{left, top + 60.0f, right - left, area.bottom() - (top + 60.0f) - 16.0f};
#if defined(MOTE_HAVE_CURL)
    if (remoteSource) {
        drawRemoteSavedArtists(body);
        return;
    }
#endif
    if (artistTotal <= 0) {
        ui.drawText(body.x, body.y + 24.0f, "No artists yet.", theme.ink, 18.0f, true);
        return;
    }

    constexpr float rowHeight = 56.0f;
    const float totalHeight = static_cast<float>(artistTotal) * rowHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    ui.renderer().setClip(body);
    const int64_t first = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / rowHeight));
    const int64_t last = std::min<int64_t>(
        artistTotal,
        static_cast<int64_t>(std::ceil((contentScroll + body.h) / rowHeight))
    );
    for (int64_t index = first; index < last; ++index) {
        const ArtistSummary* artist = artistRowAt(index);
        if (artist == nullptr) {
            continue;
        }
        const float rowY = body.y + static_cast<float>(index) * rowHeight - contentScroll;
        const Rect rowRect{body.x, rowY, body.w, rowHeight};
        const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(rowRect, 6.0f, theme.panel);
        }
        const Rect artRect{body.x + 8.0f, rowY + 8.0f, 40.0f, 40.0f};
        drawPlaceholderArtwork(ui.renderer(), artRect, seedFromText(artist->name));
        const float centerY = rowY + rowHeight * 0.5f;
        ui.drawEllipsized(
            Rect{body.x + 64.0f, centerY - 20.0f, body.w - 120.0f, 20.0f},
            artist->name,
            theme.ink,
            15.0f,
            true
        );
        const std::string detail = std::to_string(artist->albumCount) +
            (artist->albumCount == 1 ? " album · " : " albums · ") +
            std::to_string(artist->trackCount) + (artist->trackCount == 1 ? " song" : " songs");
        ui.drawText(body.x + 64.0f, centerY + 1.0f, detail, theme.mute, 13.0f);
        const uint64_t artistRowId = widgetId(kArtistRowGroup, index);
        if (ui.buttonBehavior(artistRowId, rowRect)) {
            openArtist(artist->name);
        }
        ui.drawFocusRing(artistRowId, rowRect);
    }
    ui.renderer().clearClip();
}

}
