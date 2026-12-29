#include "app/app.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace mote {

namespace {

constexpr uint32_t kSidebarNavGroup = 1;
constexpr uint32_t kSidebarPlaylistGroup = 2;
constexpr uint32_t kSidebarNewPlaylist = 3;
constexpr uint32_t kSidebarAccount = 4;
constexpr uint32_t kSidebarRemotePlaylistGroup = 5;
constexpr uint32_t kFooterGroup = 20;
constexpr uint32_t kFooterSeek = 0;
constexpr uint32_t kFooterArt = 1;
constexpr uint32_t kFooterLike = 2;
constexpr uint32_t kFooterShuffle = 3;
constexpr uint32_t kFooterPrevious = 4;
constexpr uint32_t kFooterPlay = 5;
constexpr uint32_t kFooterNext = 6;
constexpr uint32_t kFooterRepeat = 7;
constexpr uint32_t kFooterVolume = 8;
constexpr uint32_t kFooterQueue = 9;

uint64_t textSeed(const std::string& text) {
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

std::string_view navigationLabel(View target) {
    switch (target) {
    case View::Search:
        return "Search";
    case View::Songs:
        return "Songs";
    case View::Albums:
        return "Albums";
    case View::Artists:
        return "Artists";
    case View::Liked:
        return "Liked";
    case View::Recent:
        return "Recently played";
    case View::Settings:
        return "Settings";
    default:
        return "";
    }
}

bool navigationItemActive(View current, View target) {
    if (target == current) {
        return true;
    }
    if (target == View::Albums && current == View::AlbumDetail) {
        return true;
    }
    if (target == View::Artists && current == View::ArtistDetail) {
        return true;
    }
    return false;
}

enum class FooterIcon {
    Shuffle,
    Previous,
    Next,
    Repeat,
    Queue,
};

void drawFooterIcon(Ui& ui, FooterIcon icon, float x, float y, Color color) {
    const Rect bounds{x, y, 18.0f, 18.0f};
    switch (icon) {
    case FooterIcon::Shuffle:
        drawShuffleIcon(ui.renderer(), bounds, color);
        break;
    case FooterIcon::Previous:
        drawPreviousIcon(ui.renderer(), bounds, color);
        break;
    case FooterIcon::Next:
        drawNextIcon(ui.renderer(), bounds, color);
        break;
    case FooterIcon::Repeat:
        drawRepeatIcon(ui.renderer(), bounds, color);
        break;
    case FooterIcon::Queue:
        drawQueueIcon(ui.renderer(), bounds, color);
        break;
    }
}

bool footerIconButton(
    Ui& ui,
    const Theme& theme,
    uint64_t id,
    Rect rect,
    FooterIcon icon,
    Color color
) {
    if (rect.contains(ui.input.mouseX, ui.input.mouseY)) {
        ui.renderer().fillRoundedRect(rect, 6.0f, theme.panel);
    }
    const bool clicked = ui.buttonBehavior(id, rect);
    drawFooterIcon(
        ui,
        icon,
        rect.x + (rect.w - 18.0f) * 0.5f,
        rect.y + (rect.h - 18.0f) * 0.5f,
        color
    );
    ui.drawFocusRing(id, rect);
    return clicked;
}

}

void App::drawSidebar(Rect area) {
    static constexpr View kNavItems[] = {
        View::Search,
        View::Songs,
        View::Albums,
        View::Artists,
        View::Liked,
        View::Recent,
        View::Settings,
    };

    const bool compact = area.h < 120.0f;
    if (compact) {
        ui.renderer().setClip(area);
        const bool narrow = area.w < 700.0f;
        const bool veryNarrow = area.w < 400.0f;
        const float fontSize = veryNarrow ? 12.0f : (narrow ? 13.0f : 14.0f);
        const float padding = veryNarrow ? 6.0f : (narrow ? 8.0f : 10.0f);
        const float buttonGap = veryNarrow ? 2.0f : 4.0f;
        const float startX = area.x + (veryNarrow ? 10.0f : (narrow ? 12.0f : 20.0f));
        const float rightMargin = area.right() - (veryNarrow ? 10.0f : (narrow ? 12.0f : 20.0f));
        const float rowHeight = 36.0f;
        const float rowY = area.y + (area.h - rowHeight) * 0.5f;
        float x = startX;
        for (const View item : kNavItems) {
            auto label = navigationLabel(item);
            if (narrow && item == View::Recent) {
                label = "Recent";
            }
            const bool active = navigationItemActive(view, item);
            const float textWidth = ui.measureWidth(label, fontSize, active);
            const float buttonWidth = textWidth + padding * 2.0f;
            if (x + buttonWidth > rightMargin) {
                break;
            }
            const Rect button{x, rowY, buttonWidth, rowHeight};
            const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
            if (hovered) {
                ui.renderer().fillRoundedRect(button, 6.0f, theme.panel);
            }
            const uint64_t id = widgetId(kSidebarNavGroup, static_cast<int64_t>(item));
            if (ui.buttonBehavior(id, button)) {
                setView(item);
            }
            ui.drawTextMidY(
                button.x + padding,
                button.y + button.h * 0.5f,
                label,
                active ? theme.ink : theme.mute,
                fontSize,
                active
            );
            ui.drawFocusRing(id, button);
            x += buttonWidth + buttonGap;
        }
        ui.renderer().clearClip();
        return;
    }

    ui.renderer().setClip(area);
    const float padding = 16.0f;
    const float left = area.x + padding;
    const float width = area.w - padding * 2.0f;

    const float brandX = left + 12.0f;
    const float brandY = area.y + 28.0f;
    ui.renderer().fillCircle(Rect{brandX, brandY + 8.0f, 9.0f, 9.0f}, theme.dot);
    ui.drawText(brandX + 17.0f, brandY, "mote", theme.ink, 18.0f, true);

    float y = brandY + 24.0f + 20.0f;
    for (const View item : kNavItems) {
        const auto label = navigationLabel(item);
        const bool active = navigationItemActive(view, item);
        const Rect button{left, y, width, 36.0f};
        const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(button, 6.0f, theme.panel);
        }
        const uint64_t id = widgetId(kSidebarNavGroup, static_cast<int64_t>(item));
        if (ui.buttonBehavior(id, button)) {
            setView(item);
        }
        ui.drawTextMidY(
            button.x + 12.0f,
            button.y + button.h * 0.5f,
            label,
            active ? theme.ink : theme.mute,
            14.0f,
            active
        );
        ui.drawFocusRing(id, button);
        y += 38.0f;
    }

    y += 22.0f;
    ui.drawText(left + 12.0f, y, "Playlists", theme.mute, 13.0f);
    const Rect newButton{left + width - 64.0f, y - 5.0f, 64.0f, 26.0f};
    const bool newHovered = newButton.contains(ui.input.mouseX, ui.input.mouseY);
    if (newHovered) {
        ui.renderer().fillRoundedRect(newButton, 6.0f, theme.panel);
    }
    if (ui.buttonBehavior(widgetId(kSidebarNewPlaylist), newButton) && library) {
#if defined(MOTE_HAVE_CURL)
        if (accountSignedIn) {
            openCreatePlaylistModal();
        } else
#endif
        {
            const std::string name = "Playlist " + std::to_string(playlists.size() + 1);
            auto created = library->createPlaylist(name);
            if (created.has_value()) {
                refreshPlaylists();
                openPlaylist(*created);
            } else {
                showStatus("Cannot create playlist: " + created.error().message);
            }
        }
    }
    ui.drawText(newButton.x + 10.0f, newButton.y + 5.0f, "New", theme.mute, 13.0f);
    ui.drawFocusRing(widgetId(kSidebarNewPlaylist), newButton);
    y += 24.0f;

    const float accountHeight = 56.0f;
    const float accountTop = area.bottom() - 16.0f - accountHeight;
    const float listBottom = std::max(y, accountTop - 8.0f);
    ui.renderer().setClip(Rect{area.x, y, area.w, listBottom - y});
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        uint32_t remoteIndex = 0;
        for (const auto& playlist : remotePlaylists) {
            if (y + 36.0f > listBottom) {
                break;
            }
            const Rect button{left, y, width, 36.0f};
            const bool active = view == View::PlaylistDetail &&
                detailRemoteKind == RemoteDetailKind::Playlist && detailValue == playlist.id;
            const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
            if (hovered) {
                ui.renderer().fillRoundedRect(button, 6.0f, theme.panel);
            }
            const uint64_t playlistButtonId =
                widgetId(kSidebarRemotePlaylistGroup, static_cast<int64_t>(remoteIndex));
            const bool activated = ui.buttonBehavior(playlistButtonId, button);
            ui.renderer().fillCircle(
                Rect{button.x + 5.0f, button.y + 16.0f, 5.0f, 5.0f},
                theme.dot
            );
            ui.drawEllipsized(
                Rect{button.x + 18.0f, button.y + 9.0f, button.w - 30.0f, 20.0f},
                playlist.title,
                active ? theme.ink : theme.mute,
                14.0f,
                active
            );
            ui.drawFocusRing(playlistButtonId, button);
            y += 38.0f;
            ++remoteIndex;
            if (activated) {
                std::string playlistId = playlist.id;
                std::string playlistTitle = playlist.title;
                openRemotePlaylist(std::move(playlistId), std::move(playlistTitle));
                break;
            }
        }
    }
#endif
    for (const auto& playlist : playlists) {
        if (y + 36.0f > listBottom) {
            break;
        }
        const Rect button{left, y, width, 36.0f};
        const bool active = view == View::PlaylistDetail && detailPlaylistId == playlist.id;
        const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(button, 6.0f, theme.panel);
        }
        const uint64_t playlistButtonId = widgetId(kSidebarPlaylistGroup, playlist.id);
        const bool activated = ui.buttonBehavior(playlistButtonId, button);
        ui.drawEllipsized(
            Rect{button.x + 12.0f, button.y + 9.0f, button.w - 24.0f, 20.0f},
            playlist.name,
            active ? theme.ink : theme.mute,
            14.0f,
            active
        );
        ui.drawFocusRing(playlistButtonId, button);
        y += 38.0f;
        if (activated) {
            const auto playlistId = playlist.id;
            openPlaylist(playlistId);
            break;
        }
    }
    ui.renderer().clearClip();

    const Rect account{left, accountTop, width, accountHeight};
    const bool accountHovered = account.contains(ui.input.mouseX, ui.input.mouseY);
    if (accountHovered) {
        ui.renderer().fillRoundedRect(account, 6.0f, theme.panel);
    }
    if (ui.buttonBehavior(widgetId(kSidebarAccount), account)) {
        setView(View::Settings);
    }
    ui.drawText(account.x + 12.0f, account.y + 9.0f, "YouTube Music", theme.ink, 13.0f, true);
    std::string secondary = remoteAccountLabel();
    if (scanning) {
        secondary = "Scanning " + std::to_string(scanProgress.scanned) + " files";
    }
    ui.drawEllipsized(
        Rect{account.x + 12.0f, account.y + 29.0f, account.w - 24.0f, 18.0f},
        secondary,
        theme.mute,
        13.0f
    );
    ui.drawFocusRing(widgetId(kSidebarAccount), account);
    ui.renderer().clearClip();
}

void App::drawFooter(Rect area) {
    const auto duration = currentDurationMs();
    const auto position = currentPositionMs();
    const float fraction = duration > 0
        ? std::clamp(static_cast<float>(position) / static_cast<float>(duration), 0.0f, 1.0f)
        : 0.0f;

    const Rect seekHit{area.x, area.y - 10.0f, area.w, 24.0f};
    float seekValue = pointerDraggingSeek ? pendingSeekValue : fraction * 1000.0f;
    if (ui.sliderBehavior(widgetId(kFooterGroup, kFooterSeek), seekHit, seekValue, 0.0f, 1000.0f) &&
        duration > 0) {
        pointerDraggingSeek = true;
        pendingSeekValue = seekValue;
        seekToMs(
            static_cast<int64_t>(
                static_cast<double>(seekValue) / 1000.0 * static_cast<double>(duration)
            )
        );
    }
    if (!ui.input.mouseDown && pointerDraggingSeek) {
        pointerDraggingSeek = false;
    }
    const float shownFraction = pointerDraggingSeek ? pendingSeekValue / 1000.0f : fraction;
    ui.renderer().fillRect(Rect{area.x, area.y, area.w, 2.0f}, theme.line);
    ui.renderer().fillRect(
        Rect{area.x, area.y, area.w * std::clamp(shownFraction, 0.0f, 1.0f), 2.0f},
        theme.ink
    );
    const float knobX = area.x + area.w * std::clamp(shownFraction, 0.0f, 1.0f);
    ui.renderer().fillCircle(Rect{knobX - 7.0f, area.y - 6.0f, 14.0f, 14.0f}, theme.dot);

    const float centerY = area.y + area.h * 0.5f + 1.0f;
    const float compactPadding = area.w < 700.0f ? 12.0f : 24.0f;
    const bool showQueue = area.w >= 430.0f;
    const bool showVolume = area.w >= 900.0f;
    const bool showTime = area.w > 560.0f;
    const bool showLike = area.w > 620.0f;
    const bool showShuffle = area.w > 560.0f;
    const bool showRepeat = area.w > 560.0f;
    const float controlGap = 4.0f;
    const float controlsWidth = (showShuffle ? 44.0f + controlGap : 0.0f) + 44.0f + controlGap +
        48.0f + controlGap + 44.0f + (showRepeat ? controlGap + 44.0f : 0.0f);
    const float controlsStart = area.x + (area.w - controlsWidth) * 0.5f;
    const float controlTop = centerY - 22.0f;
    const float playTop = centerY - 24.0f;
    float controlCursor = controlsStart;
    Rect shuffleRect;
    if (showShuffle) {
        shuffleRect = Rect{controlCursor, controlTop, 44.0f, 44.0f};
        controlCursor += 44.0f + controlGap;
    }
    const Rect prevRect{controlCursor, controlTop, 44.0f, 44.0f};
    controlCursor += 44.0f + controlGap;
    const Rect playRect{controlCursor, playTop, 48.0f, 48.0f};
    controlCursor += 48.0f + controlGap;
    const Rect nextRect{controlCursor, controlTop, 44.0f, 44.0f};
    controlCursor += 44.0f;
    Rect repeatRect;
    if (showRepeat) {
        controlCursor += controlGap;
        repeatRect = Rect{controlCursor, controlTop, 44.0f, 44.0f};
        controlCursor += 44.0f;
    }
    const float controlsEnd = controlCursor;

    const float artX = area.x + compactPadding;
    const float artSize = area.w < 560.0f ? 44.0f : 52.0f;
    const Rect artRect{artX, centerY - artSize * 0.5f, artSize, artSize};
    const uint64_t artButtonId = widgetId(kFooterGroup, kFooterArt);
    if (ui.buttonBehavior(artButtonId, artRect)) {
        setView(view == View::NowPlaying ? View::Songs : View::NowPlaying);
    }
    if (currentItem.has_value()) {
        const auto seed =
            textSeed(currentItem->title + "|" + currentItem->artist + "|" + currentItem->album);
        if (library) {
#if defined(MOTE_HAVE_CURL)
            drawArtwork(
                artworkCache,
                ui,
                *library,
                remoteArtwork.get(),
                remoteArtworkEnabled,
                artRect,
                currentItem->artworkHash,
                currentRemoteArtworkUrl,
                seed
            );
#else
            drawArtwork(artworkCache, ui, *library, artRect, currentItem->artworkHash, seed);
#endif
        }
    } else {
        drawPlaceholderArtwork(ui.renderer(), artRect, 0);
    }
    ui.drawFocusRing(artButtonId, artRect);

    const float likeWidth = 44.0f;
    const float leftTextX = artRect.right() + 12.0f;
    const float leftLimit = controlsStart - 12.0f;
    const float likeX = showLike ? std::max(leftTextX, leftLimit - likeWidth) : leftLimit;
    const float titleWidth =
        std::max(0.0f, showLike ? likeX - leftTextX - 6.0f : leftLimit - leftTextX);
    if (currentItem.has_value()) {
        ui.drawEllipsized(
            Rect{leftTextX, centerY - 20.0f, titleWidth, 20.0f},
            currentItem->title,
            theme.ink,
            14.0f,
            true
        );
        ui.drawEllipsized(
            Rect{leftTextX, centerY + 1.0f, titleWidth, 18.0f},
            currentItem->artist,
            theme.mute,
            13.0f
        );
    } else {
        ui.drawEllipsized(
            Rect{leftTextX, centerY - 9.0f, titleWidth, 18.0f},
            "Nothing playing",
            theme.mute,
            14.0f
        );
    }

    if (showLike) {
        const Rect likeRect{likeX, centerY - 22.0f, likeWidth, likeWidth};
        const bool hoveredLike = likeRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hoveredLike) {
            ui.renderer().fillRoundedRect(likeRect, 6.0f, theme.panel);
        }
        const uint64_t likeButtonId = widgetId(kFooterGroup, kFooterLike);
        bool favorite = false;
        if (currentItem.has_value()) {
#if defined(MOTE_HAVE_CURL)
            if (!currentRemoteId.empty()) {
                favorite = currentRemoteLiked;
            } else
#endif
            {
                if (library) {
                    favorite = library->isFavorite(currentItem->trackId).value_or(false);
                }
            }
        }
        if (ui.buttonBehavior(likeButtonId, likeRect) && currentItem.has_value()) {
#if defined(MOTE_HAVE_CURL)
            if (!currentRemoteId.empty()) {
                const std::string remoteId = currentRemoteId;
                toggleRemoteLike(remoteId, !currentRemoteLiked);
            } else
#endif
            {
                toggleFavorite(currentItem->trackId, !favorite);
            }
        }
        drawHeart(
            ui.renderer(),
            Point{likeRect.x + likeRect.w * 0.5f, likeRect.y + likeRect.h * 0.5f},
            18.0f,
            favorite,
            favorite ? theme.ink : theme.mute
        );
        ui.drawFocusRing(widgetId(kFooterGroup, kFooterLike), likeRect);
    }

    if (showShuffle &&
        footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterShuffle),
            shuffleRect,
            FooterIcon::Shuffle,
            shuffleEnabled ? theme.ink : theme.mute
        )) {
        toggleShuffle();
    }
    if (footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterPrevious),
            prevRect,
            FooterIcon::Previous,
            theme.ink
        )) {
        previousTrack();
    }

    {
        const bool hovered = playRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillCircle(
                Rect{playRect.x - 2.0f, playRect.y - 2.0f, 52.0f, 52.0f},
                withAlpha(theme.ink, 36)
            );
        }
        const uint64_t playButtonId = widgetId(kFooterGroup, kFooterPlay);
        const bool clicked = ui.buttonBehavior(playButtonId, playRect);
        ui.renderer().fillCircle(playRect, theme.ink);
        const bool playing = engine && engine->state() == PlaybackState::Playing;
        const Rect iconRect{playRect.x + 14.0f, playRect.y + 14.0f, 20.0f, 20.0f};
        if (playing) {
            drawPauseIcon(ui.renderer(), iconRect, theme.bg);
        } else {
            drawPlayIcon(ui.renderer(), iconRect, theme.bg);
        }
        ui.drawFocusRing(playButtonId, playRect);
        if (clicked) {
            togglePlayPause();
        }
    }

    if (footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterNext),
            nextRect,
            FooterIcon::Next,
            theme.ink
        )) {
        nextTrack();
    }
    if (showRepeat &&
        footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterRepeat),
            repeatRect,
            FooterIcon::Repeat,
            repeatMode == RepeatMode::Off ? theme.mute : theme.ink
        )) {
        cycleRepeat();
    }
    if (showRepeat && repeatMode == RepeatMode::One) {
        ui.drawText(repeatRect.x + 27.0f, repeatRect.y + 5.0f, "1", theme.ink, 10.0f, true);
    }

    float right = area.right() - compactPadding;
    if (showQueue) {
        const Rect queueRect{right - 44.0f, controlTop, 44.0f, 44.0f};
        right = queueRect.x - 12.0f;
        if (footerIconButton(
                ui,
                theme,
                widgetId(kFooterGroup, kFooterQueue),
                queueRect,
                FooterIcon::Queue,
                theme.ink
            )) {
            setView(view == View::NowPlaying ? View::Songs : View::NowPlaying);
        }
    }
    if (showVolume) {
        const float volumeWidth = 84.0f;
        const Rect volumeRect{right - volumeWidth, centerY - 12.0f, volumeWidth, 24.0f};
        right = volumeRect.x - 16.0f;
        float volumeValue = static_cast<float>(volumePercent);
        if (ui.sliderBehavior(
                widgetId(kFooterGroup, kFooterVolume),
                volumeRect,
                volumeValue,
                0.0f,
                100.0f
            )) {
            setVolumePercent(static_cast<int>(std::round(volumeValue)));
        }
        ui.renderer().fillRect(Rect{volumeRect.x, centerY - 1.0f, volumeRect.w, 2.0f}, theme.line);
        const float volumeFraction = static_cast<float>(volumePercent) / 100.0f;
        ui.renderer().fillRect(
            Rect{volumeRect.x, centerY - 1.0f, volumeRect.w * volumeFraction, 2.0f},
            muted ? theme.mute : theme.ink
        );
        const float volumeKnobX = volumeRect.x + volumeRect.w * volumeFraction;
        ui.renderer().fillCircle(
            Rect{volumeKnobX - 5.0f, centerY - 5.0f, 10.0f, 10.0f},
            muted ? theme.mute : theme.ink
        );
    }

    if (showTime) {
        const std::string timeText = formatTime(position) + " / " + formatTime(duration);
        const float timeWidth = ui.measureWidth(timeText, 13.0f);
        if (right - timeWidth > controlsEnd + 10.0f) {
            ui.drawTextMidY(right - timeWidth, centerY, timeText, theme.mute, 13.0f);
        }
    }
}

void App::drawCompactPlayer(Rect area) {
    const float artSize = std::min(112.0f, std::min(area.h, area.w));
    if (artSize <= 0.0f) {
        return;
    }
    const float stripTop = area.y + (area.h - artSize) * 0.5f;
    const Rect artRect{area.x, stripTop, artSize, artSize};
    if (currentItem.has_value()) {
        const auto seed =
            textSeed(currentItem->title + "|" + currentItem->artist + "|" + currentItem->album);
        if (library) {
#if defined(MOTE_HAVE_CURL)
            drawArtwork(
                artworkCache,
                ui,
                *library,
                remoteArtwork.get(),
                remoteArtworkEnabled,
                artRect,
                currentItem->artworkHash,
                currentRemoteArtworkUrl,
                seed
            );
#else
            drawArtwork(artworkCache, ui, *library, artRect, currentItem->artworkHash, seed);
#endif
        } else {
            drawPlaceholderArtwork(ui.renderer(), artRect, seed);
        }
    } else {
        drawPlaceholderArtwork(ui.renderer(), artRect, 0);
    }

    const float contentLeft = artRect.right() + 16.0f;
    const float contentRight = area.right() - 16.0f;
    const float contentWidth = contentRight - contentLeft;
    if (contentWidth <= 0.0f) {
        return;
    }

    const float centerY = stripTop + artSize * 0.5f;
    const float blockTop = centerY - 38.0f;
    const float buttonSize = 44.0f;
    const float buttonGap = 2.0f;
    const float controlsWidth = buttonSize * 3.0f + buttonGap * 2.0f;
    const float controlsLeft = contentRight - controlsWidth;
    const float textWidth = std::max(0.0f, controlsLeft - contentLeft - buttonGap);
    const Rect prevRect{controlsLeft, blockTop, buttonSize, buttonSize};
    const Rect playRect{prevRect.right() + buttonGap, blockTop, buttonSize, buttonSize};
    const Rect nextRect{playRect.right() + buttonGap, blockTop, buttonSize, buttonSize};

    if (textWidth > 0.0f) {
        if (currentItem.has_value()) {
            ui.drawEllipsized(
                Rect{contentLeft, blockTop, textWidth, 22.0f},
                currentItem->title,
                theme.ink,
                16.0f,
                true
            );
            ui.drawEllipsized(
                Rect{contentLeft, blockTop + 22.0f, textWidth, 20.0f},
                currentItem->artist,
                theme.mute,
                14.0f
            );
        } else {
            ui.drawEllipsized(
                Rect{contentLeft, blockTop + 10.0f, textWidth, 22.0f},
                "Nothing playing",
                theme.mute,
                16.0f,
                true
            );
        }
    }

    if (footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterPrevious),
            prevRect,
            FooterIcon::Previous,
            theme.ink
        )) {
        previousTrack();
    }

    ui.renderer().fillCircle(playRect, theme.ink);
    const uint64_t playButtonId = widgetId(kFooterGroup, kFooterPlay);
    const bool playHovered = playRect.contains(ui.input.mouseX, ui.input.mouseY);
    if (playHovered) {
        ui.renderer().fillCircle(
            Rect{playRect.x - 2.0f, playRect.y - 2.0f, playRect.w + 4.0f, playRect.h + 4.0f},
            withAlpha(theme.ink, 36)
        );
        ui.renderer().fillCircle(playRect, theme.ink);
    }
    const bool playClicked = ui.buttonBehavior(playButtonId, playRect);
    const bool playing = engine && engine->state() == PlaybackState::Playing;
    const Rect playIconRect{playRect.x + 13.0f, playRect.y + 13.0f, 18.0f, 18.0f};
    if (playing) {
        drawPauseIcon(ui.renderer(), playIconRect, theme.bg);
    } else {
        drawPlayIcon(ui.renderer(), playIconRect, theme.bg);
    }
    ui.drawFocusRing(playButtonId, playRect);
    if (playClicked) {
        togglePlayPause();
    }

    if (footerIconButton(
            ui,
            theme,
            widgetId(kFooterGroup, kFooterNext),
            nextRect,
            FooterIcon::Next,
            theme.ink
        )) {
        nextTrack();
    }

    const auto duration = currentDurationMs();
    const auto position = currentPositionMs();
    const float fraction = duration > 0
        ? std::clamp(static_cast<float>(position) / static_cast<float>(duration), 0.0f, 1.0f)
        : 0.0f;
    const float rowY = blockTop + 44.0f + 8.0f;
    const float rowCenterY = rowY + 12.0f;
    const std::string positionText = formatTime(position);
    const std::string totalText = formatTime(duration);
    const float positionWidth = ui.measureWidth(positionText, 13.0f);
    const float totalWidth = ui.measureWidth(totalText, 13.0f);
    ui.drawTextMidY(contentLeft, rowCenterY, positionText, theme.mute, 13.0f);
    ui.drawTextMidY(contentRight - totalWidth, rowCenterY, totalText, theme.mute, 13.0f);

    const float sliderLeft = contentLeft + positionWidth + 14.0f;
    const float sliderRight = contentRight - totalWidth - 14.0f;
    const float sliderWidth = std::max(0.0f, sliderRight - sliderLeft);
    if (sliderWidth <= 0.0f) {
        return;
    }
    const Rect seekRect{sliderLeft, rowY, sliderWidth, 24.0f};
    float seekValue = pointerDraggingSeek ? pendingSeekValue : fraction * 1000.0f;
    if (ui.sliderBehavior(
            widgetId(kFooterGroup, kFooterSeek),
            seekRect,
            seekValue,
            0.0f,
            1000.0f
        ) &&
        duration > 0) {
        pointerDraggingSeek = true;
        pendingSeekValue = seekValue;
        seekToMs(
            static_cast<int64_t>(
                static_cast<double>(seekValue) / 1000.0 * static_cast<double>(duration)
            )
        );
    }
    if (!ui.input.mouseDown && pointerDraggingSeek) {
        pointerDraggingSeek = false;
    }
    const float shownFraction = pointerDraggingSeek ? pendingSeekValue / 1000.0f : fraction;
    const float clampedFraction = std::clamp(shownFraction, 0.0f, 1.0f);
    ui.renderer().fillRect(Rect{sliderLeft, rowCenterY - 1.0f, sliderWidth, 2.0f}, theme.line);
    ui.renderer().fillRect(
        Rect{sliderLeft, rowCenterY - 1.0f, sliderWidth * clampedFraction, 2.0f},
        theme.ink
    );
    const float knobX = sliderLeft + sliderWidth * clampedFraction;
    ui.renderer().fillCircle(Rect{knobX - 6.0f, rowCenterY - 6.0f, 12.0f, 12.0f}, theme.dot);
}

}
