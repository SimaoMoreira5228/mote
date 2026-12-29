#include "app/mod.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mote {

namespace {

constexpr uint32_t kNowQueueRowGroup = 200;
constexpr uint32_t kSettingsSwitchGroup = 210;
constexpr uint32_t kSettingsRefreshButton = 211;
constexpr uint32_t kSettingsSignOutButton = 212;
constexpr uint32_t kSettingsRendererButton = 213;
constexpr uint32_t kSettingsRescanButton = 214;
constexpr uint32_t kSettingsAddFolderButton = 215;
constexpr uint32_t kSettingsRemoveFolderGroup = 217;
constexpr uint32_t kSettingsSignInButton = 218;
constexpr uint32_t kSettingsOpenBrowserButton = 219;
constexpr uint32_t kSettingsCancelSignInButton = 220;
constexpr uint32_t kSettingsOAuthToggleButton = 222;
constexpr uint32_t kSettingsBrowserProfileGroup = 223;
constexpr uint32_t kSettingsOpenMusicBrowserButton = 224;
constexpr uint32_t kSettingsDownloadFolderButton = 225;
constexpr uint32_t kNowLyricsButton = 230;

uint64_t seedFromText(std::string_view text) {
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

std::string rendererLabel(const std::string& preference) {
    if (preference == "software") {
        return "Software";
    }
    if (preference == "opengl") {
        return "OpenGL";
    }
    if (preference == "vulkan") {
        return "Vulkan";
    }
    if (preference == "gpu") {
        return "GPU";
    }
    return "Automatic";
}

std::string nextRendererPreference(const std::string& preference) {
    if (preference == "auto") {
        return "software";
    }
    if (preference == "software") {
        return "opengl";
    }
    if (preference == "opengl") {
        return "vulkan";
    }
    if (preference == "vulkan") {
        return "gpu";
    }
    return "auto";
}

uint64_t seedFromParts(std::string_view first, std::string_view second, std::string_view third) {
    uint64_t hash = 1469598103934665603ULL;
    auto append = [&hash](std::string_view text) {
        for (const auto character : text) {
            hash ^= static_cast<unsigned char>(character);
            hash *= 1099511628211ULL;
        }
    };
    append(first);
    append("|");
    append(second);
    append("|");
    append(third);
    return hash;
}

#if defined(MOTE_HAVE_CURL)
void appendWrappedPiece(
    Ui& ui,
    const std::string& piece,
    float width,
    float fontSize,
    std::vector<std::string>& lines,
    std::string& line
) {
    if (piece.empty()) {
        return;
    }
    if (line.empty()) {
        line = piece;
        return;
    }
    const std::string candidate = line + " " + piece;
    if (ui.measureWidth(candidate, fontSize) <= width) {
        line = candidate;
    } else {
        lines.push_back(line);
        line = piece;
    }
}

void appendWrappedWord(
    Ui& ui,
    const std::string& word,
    float width,
    float fontSize,
    std::vector<std::string>& lines,
    std::string& line
) {
    if (word.empty()) {
        return;
    }
    if (ui.measureWidth(word, fontSize) <= width) {
        appendWrappedPiece(ui, word, width, fontSize, lines, line);
        return;
    }

    std::string piece;
    for (const auto character : word) {
        std::string candidate = piece;
        candidate.push_back(character);
        if (!piece.empty() && ui.measureWidth(candidate, fontSize) > width) {
            appendWrappedPiece(ui, piece, width, fontSize, lines, line);
            piece.assign(1, character);
        } else {
            piece = std::move(candidate);
        }
    }
    appendWrappedPiece(ui, piece, width, fontSize, lines, line);
}

std::vector<std::string>
wrapLyricsText(Ui& ui, std::string_view text, float width, float fontSize) {
    std::vector<std::string> lines;
    const float safeWidth = std::max(60.0f, width);
    size_t offset = 0;
    while (offset <= text.size()) {
        const auto newline = text.find('\n', offset);
        const auto raw = text.substr(
            offset,
            newline == std::string_view::npos ? std::string_view::npos : newline - offset
        );
        std::string line;
        size_t cursor = 0;
        while (cursor < raw.size()) {
            while (cursor < raw.size() && (raw[cursor] == ' ' || raw[cursor] == '\t')) {
                ++cursor;
            }
            const auto start = cursor;
            while (cursor < raw.size() && raw[cursor] != ' ' && raw[cursor] != '\t') {
                ++cursor;
            }
            if (cursor > start) {
                appendWrappedWord(
                    ui,
                    std::string(raw.substr(start, cursor - start)),
                    safeWidth,
                    fontSize,
                    lines,
                    line
                );
            }
        }
        if (!line.empty()) {
            lines.push_back(std::move(line));
        } else if (raw.empty()) {
            lines.emplace_back();
        }
        if (newline == std::string_view::npos) {
            break;
        }
        offset = newline + 1;
    }
    return lines;
}
#endif

bool drawQueueRow(
    Ui& ui,
    const Theme& theme,
    ArtworkCache& artworkCache,
    Library& library,
#if defined(MOTE_HAVE_CURL)
    RemoteArtwork* remoteArtwork,
    bool remoteArtworkEnabled,
#endif
    Rect body,
    int64_t visibleRow,
    float contentScroll,
    uint64_t rowId,
    int64_t durationMs,
    std::string_view title,
    std::string_view artist,
    std::string_view album,
    std::string_view artworkHash,
    std::string_view remoteArtworkUrl
) {
    constexpr float rowHeight = 56.0f;
    const float rowY = body.y + static_cast<float>(visibleRow) * rowHeight - contentScroll;
    const Rect rowRect{body.x, rowY, body.w, rowHeight};
    const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
    if (hovered) {
        ui.renderer().fillRoundedRect(rowRect, 6.0f, theme.panel);
    }
    const float centerY = rowY + rowHeight * 0.5f;
    const Rect art{body.x + 4.0f, centerY - 20.0f, 40.0f, 40.0f};
#if defined(MOTE_HAVE_CURL)
    drawArtwork(
        artworkCache,
        ui,
        library,
        remoteArtwork,
        remoteArtworkEnabled,
        art,
        artworkHash,
        remoteArtworkUrl,
        seedFromParts(title, artist, album)
    );
#else
    drawArtwork(artworkCache, ui, library, art, artworkHash, seedFromParts(title, artist, album));
#endif
    const float textLeft = art.right() + 12.0f;
    const float textWidth = std::max(30.0f, rowRect.right() - textLeft - 60.0f);
    ui.drawEllipsized(Rect{textLeft, centerY - 20.0f, textWidth, 20.0f}, title, theme.ink, 14.0f);
    ui.drawEllipsized(Rect{textLeft, centerY + 1.0f, textWidth, 18.0f}, artist, theme.mute, 13.0f);
    ui.drawTextMidY(rowRect.right() - 54.0f, centerY, formatTime(durationMs), theme.mute, 13.0f);
    const bool clicked = ui.buttonBehavior(rowId, rowRect);
    ui.drawFocusRing(rowId, rowRect);
    return clicked;
}

}

void App::drawNowPlayingView(Rect area) {
#if defined(MOTE_HAVE_CURL)
    if (lyricsOpen && !currentRemoteId.empty() && lyricsVideoId == currentRemoteId) {
        drawLyricsPanel(area);
        return;
    }
#endif
    const bool compact = ui.renderer().width() < 900;
    const float padding = compact ? 20.0f : 28.0f;
    const float left = area.x + padding;
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);
    const float availableWidth = right - left;
    const bool sideBySide = availableWidth >= 760.0f;

    float artSize =
        sideBySide ? std::min(440.0f, availableWidth * 0.42f) : std::min(availableWidth, 300.0f);
    const float maxArtHeight = std::max(80.0f, area.bottom() - top - 128.0f);
    artSize = std::min(artSize, maxArtHeight);
    const Rect artRect{left, top, artSize, artSize};
    nowArtworkRect = artRect;

#if defined(MOTE_HAVE_CURL)
    if (!currentRemoteId.empty()) {
        const Rect lyricsButton{right - 96.0f, top, 96.0f, 36.0f};
        if (lyricsButton.x >= artRect.right() + 12.0f) {
            const bool hovered = lyricsButton.contains(ui.input.mouseX, ui.input.mouseY);
            ui.renderer().fillRoundedRect(
                lyricsButton,
                6.0f,
                hovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel
            );
            const uint64_t lyricsId = widgetId(kNowLyricsButton);
            if (ui.buttonBehavior(lyricsId, lyricsButton)) {
                requestRemoteLyrics();
            }
            ui.drawTextMidY(
                lyricsButton.x + 16.0f,
                lyricsButton.y + lyricsButton.h * 0.5f,
                "Lyrics",
                theme.ink,
                13.0f,
                true
            );
            ui.drawFocusRing(lyricsId, lyricsButton);
        }
    }
#endif

    if (currentItem.has_value()) {
        const auto seed =
            seedFromText(currentItem->title + "|" + currentItem->artist + "|" + currentItem->album);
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
        const float titleY = artRect.bottom() + 20.0f;
        const float titleWidth = sideBySide ? artSize : availableWidth;
        ui.drawEllipsized(
            Rect{left, titleY, titleWidth, 44.0f},
            currentItem->title,
            theme.ink,
            34.0f,
            true
        );
        const std::string subtitle =
            currentItem->artist + (currentItem->album.empty() ? "" : ", " + currentItem->album);
        ui.drawEllipsized(
            Rect{left, titleY + 46.0f, titleWidth, 24.0f},
            subtitle,
            theme.mute,
            16.0f
        );
    } else {
        drawPlaceholderArtwork(ui.renderer(), artRect, 0);
        ui.drawText(left, artRect.bottom() + 20.0f, "Nothing playing", theme.ink, 30.0f, true);
        ui.drawText(
            left,
            artRect.bottom() + 62.0f,
            "Pick a song from your library or YouTube Music.",
            theme.mute,
            15.0f
        );
    }

    const float queueLeft = sideBySide ? left + artSize + 48.0f : left;
    const float queueTop =
        sideBySide ? top : artRect.bottom() + (currentItem.has_value() ? 96.0f : 96.0f);
    const float queueWidth = sideBySide ? right - queueLeft : availableWidth;
    const float queueHeight = area.bottom() - queueTop - 16.0f;
    if (queueHeight <= 40.0f) {
        return;
    }

    ui.drawText(queueLeft, queueTop, "Up next", theme.ink, 18.0f, true);

    const int64_t startIndex = currentItem.has_value() ? queueIndex + 1 : 0;
    const int64_t remaining = startIndex < queueCount ? queueCount - startIndex : 0;
    const Rect body{queueLeft, queueTop + 32.0f, queueWidth, queueHeight - 32.0f};
    if (remaining <= 0) {
        ui.drawText(body.x, body.y + 12.0f, "Nothing up next.", theme.mute, 14.0f);
        return;
    }

    constexpr float rowHeight = 56.0f;
    const float totalHeight = static_cast<float>(remaining) * rowHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    if (!library) {
        return;
    }
    Library& lib = *library;
    ui.renderer().setClip(body);
    const int64_t first = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / rowHeight));
    const int64_t visible = static_cast<int64_t>(std::ceil(body.h / rowHeight));
    const int64_t count = std::min<int64_t>(visible, remaining - first);
    if (count > 0) {
#if defined(MOTE_HAVE_CURL)
        if (remoteQueueActive) {
            for (int64_t offset = 0; offset < count; ++offset) {
                const int64_t ordinal = startIndex + first + offset;
                if (ordinal < 0 || ordinal >= static_cast<int64_t>(remoteQueue.size())) {
                    break;
                }
                const auto& item = remoteQueue[static_cast<size_t>(ordinal)];
                const bool clicked = drawQueueRow(
                    ui,
                    theme,
                    artworkCache,
                    lib,
                    remoteArtwork.get(),
                    remoteArtworkEnabled,
                    body,
                    first + offset,
                    contentScroll,
                    widgetId(kNowQueueRowGroup, ordinal),
                    item.durationMs,
                    item.title,
                    item.artist,
                    item.album,
                    {},
                    item.thumbnailUrl
                );
                if (clicked) {
                    playQueueIndex(ordinal, 0);
                    break;
                }
            }
        } else
#endif
        {
            auto items = lib.listQueue(startIndex + first, static_cast<int>(count));
            if (items.has_value()) {
                for (size_t offset = 0; offset < items->size(); ++offset) {
                    const auto& item = (*items)[offset];
                    const int64_t ordinal = startIndex + first + static_cast<int64_t>(offset);
                    const bool clicked = drawQueueRow(
                        ui,
                        theme,
                        artworkCache,
                        lib,
#if defined(MOTE_HAVE_CURL)
                        remoteArtwork.get(),
                        remoteArtworkEnabled,
#endif
                        body,
                        first + static_cast<int64_t>(offset),
                        contentScroll,
                        widgetId(kNowQueueRowGroup, ordinal),
                        item.durationMs,
                        item.title,
                        item.artist,
                        item.album,
                        item.artworkHash,
                        {}
                    );
                    if (clicked) {
                        playQueueIndex(ordinal, 0);
                        break;
                    }
                }
            }
        }
    }
    ui.renderer().clearClip();
}

#if defined(MOTE_HAVE_CURL)
void App::drawLyricsPanel(Rect area) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);

    ui.drawText(left, top, "Lyrics", theme.ink, 32.0f, true);
    const Rect closeRect{right - 84.0f, top + 4.0f, 84.0f, 36.0f};
    const bool closeHovered = closeRect.contains(ui.input.mouseX, ui.input.mouseY);
    ui.renderer().fillRoundedRect(
        closeRect,
        6.0f,
        closeHovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel
    );
    const uint64_t closeId = widgetId(kNowLyricsButton, 0, 1);
    if (ui.buttonBehavior(closeId, closeRect)) {
        lyricsOpen = false;
        lyricsScroll = 0.0f;
        dirty = true;
    }
    ui.drawTextMidY(
        closeRect.x + 16.0f,
        closeRect.y + closeRect.h * 0.5f,
        "Close",
        theme.ink,
        13.0f,
        true
    );
    ui.drawFocusRing(closeId, closeRect);

    if (currentItem.has_value()) {
        const std::string subtitle = currentItem->title + " - " + currentItem->artist;
        ui.drawEllipsized(
            Rect{left, top + 42.0f, std::max(0.0f, right - left - 96.0f), 20.0f},
            subtitle,
            theme.mute,
            14.0f
        );
    }

    const Rect body{left, top + 76.0f, right - left, area.bottom() - top - 76.0f - 16.0f};
    if (body.h <= 0.0f) {
        return;
    }
    if (lyricsLoading) {
        ui.drawText(body.x, body.y + 16.0f, "Loading lyrics...", theme.mute, 16.0f);
        return;
    }
    if (!lyricsError.empty()) {
        ui.drawEllipsized(
            Rect{body.x, body.y + 12.0f, body.w, 24.0f},
            lyricsError,
            theme.err,
            15.0f
        );
        return;
    }
    if (lyricsText.empty()) {
        ui.drawText(body.x, body.y + 16.0f, "No lyrics for this track.", theme.mute, 16.0f);
        return;
    }

    const float wrapWidth = std::max(120.0f, body.w);
    if (lyricsWrapWidth != wrapWidth) {
        lyricsLines = wrapLyricsText(ui, lyricsText, wrapWidth, 18.0f);
        lyricsWrapWidth = wrapWidth;
    }
    const float lineHeight = std::max(24.0f, ui.lineHeight(18.0f) + 4.0f);
    const float totalHeight = static_cast<float>(lyricsLines.size()) * lineHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    lyricsScroll = std::clamp(lyricsScroll, 0.0f, maxScroll);
    ui.renderer().setClip(body);
    for (size_t index = 0; index < lyricsLines.size(); ++index) {
        const float y = body.y + static_cast<float>(index) * lineHeight - lyricsScroll;
        if (y + lineHeight < body.y || y > body.bottom()) {
            continue;
        }
        if (!lyricsLines[index].empty()) {
            ui.drawText(body.x, y, lyricsLines[index], theme.ink, 18.0f);
        }
    }
    ui.renderer().clearClip();
}
#endif

void App::drawSettingsView(Rect area) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);
    const float width = std::min(680.0f, right - left);

    ui.renderer().setClip(area);

    float operationsHeight = 0.0f;
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        const size_t shownOperations = std::min<size_t>(remoteOperations.size(), 5);
        operationsHeight = 34.0f +
            (shownOperations > 0 ? static_cast<float>(shownOperations) * 44.0f : 22.0f) + 10.0f;
    }
#endif
    const float contentHeight = 1338.0f + operationsHeight +
        static_cast<float>(scanFolders.size()) * 42.0f +
        static_cast<float>(browserProfiles.size()) * 40.0f;
    const float maxScroll = std::max(0.0f, contentHeight - (area.bottom() - top));
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);
    float y = top - contentScroll;

    ui.drawText(left, y, "Settings", theme.ink, 32.0f, true);
    y += 44.0f + 16.0f;

    const auto drawActionButton = [this](Rect rect, const char* label, bool primary) {
        const bool hovered = rect.contains(ui.input.mouseX, ui.input.mouseY);
        Color background = withAlpha(theme.panel, 180);
        Color foreground = theme.ink;
        if (primary) {
            background = hovered ? mix(theme.ink, theme.bg, 0.12f) : theme.ink;
            foreground = theme.bg;
        } else if (hovered) {
            background = theme.panel;
        }
        ui.renderer().fillRoundedRect(rect, 6.0f, background);
        ui.drawTextMidY(rect.x + 12.0f, rect.y + rect.h * 0.5f, label, foreground, 13.0f, primary);
    };
    const auto drawInputField = [this](
                                    Rect rect,
                                    const std::string& value,
                                    const char* placeholder,
                                    bool secret,
                                    SettingsTextField field
                                ) {
        if (ui.input.mousePressed && rect.contains(ui.input.mouseX, ui.input.mouseY)) {
            settingsField = field;
            ui.focusId = 0;
            ui.focusVisible = false;
        }
        const bool focused = settingsField == field;
        ui.renderer().fillRoundedRect(rect, 6.0f, theme.panel);
        ui.renderer().strokeRect(
            rect,
            focused ? theme.ink : withAlpha(theme.ink, 60),
            focused ? 1.5f : 1.0f
        );
        const std::string shown = secret ? std::string(value.size(), '*') : value;
        if (shown.empty()) {
            ui.drawTextMidY(rect.x + 12.0f, rect.y + rect.h * 0.5f, placeholder, theme.mute, 13.0f);
        } else {
            ui.drawEllipsized(
                Rect{rect.x + 12.0f, rect.y + 8.0f, rect.w - 24.0f, 20.0f},
                shown,
                theme.ink,
                13.0f
            );
        }
        if (focused) {
            const float textWidth = std::min(ui.measureWidth(shown, 13.0f), rect.w - 24.0f);
            const float caretX = rect.x + 12.0f + textWidth + 2.0f;
            ui.renderer().fillRect(Rect{caretX, rect.y + 7.0f, 1.5f, 22.0f}, theme.ink);
        }
    };

    ui.drawText(left, y, "YouTube Music", theme.ink, 15.0f, true);
    y += 26.0f;
#if defined(MOTE_HAVE_CURL)
    if (!oauthDeviceCode.empty()) {
        ui.drawText(left, y, "Sign in with Google", theme.ink, 14.0f, true);
        ui.drawText(left, y + 24.0f, "Open this page and enter the code:", theme.mute, 13.0f);
        ui.drawEllipsized(
            Rect{left, y + 44.0f, width, 20.0f},
            oauthVerificationUrl,
            theme.ink,
            13.0f
        );
        ui.drawText(left, y + 70.0f, oauthUserCode, theme.ink, 24.0f, true);
        const Rect openRect{left, y + 108.0f, 150.0f, 36.0f};
        const uint64_t openId = widgetId(kSettingsOpenBrowserButton);
        if (ui.buttonBehavior(openId, openRect)) {
            if (ui.renderer().windowHandle() != 0) {
                (void)SDL_OpenURL(oauthVerificationUrl.c_str());
            }
        }
        drawActionButton(openRect, "Open browser", true);
        ui.drawFocusRing(openId, openRect);

        const Rect cancelRect{openRect.right() + 10.0f, y + 108.0f, 100.0f, 36.0f};
        const uint64_t cancelId = widgetId(kSettingsCancelSignInButton);
        if (ui.buttonBehavior(cancelId, cancelRect)) {
            cancelOAuthSignIn();
        }
        drawActionButton(cancelRect, "Cancel", false);
        ui.drawFocusRing(cancelId, cancelRect);

        const std::string status =
            signInError.empty() ? "Waiting for approval..." : "Sign-in error: " + signInError;
        ui.drawEllipsized(
            Rect{left, y + 152.0f, width, 20.0f},
            status,
            signInError.empty() ? theme.mute : theme.err,
            13.0f
        );
        y += 180.0f;
    } else if (accountSignedIn) {
        ui.drawText(left, y, "Connected to YouTube Music", theme.ink, 14.0f, true);
        const std::string accountLine =
            accountDisplayName.empty() ? "Signed in" : "Signed in as " + accountDisplayName;
        ui.drawEllipsized(
            Rect{left, y + 24.0f, width - 190.0f, 20.0f},
            accountLine,
            theme.mute,
            13.0f
        );
        const Rect refreshRect{left + width - 170.0f, y, 80.0f, 36.0f};
        const Rect signOutRect{left + width - 80.0f, y, 80.0f, 36.0f};
        const uint64_t refreshId = widgetId(kSettingsRefreshButton);
        if (ui.buttonBehavior(refreshId, refreshRect)) {
            refreshRemoteAccount();
        }
        drawActionButton(refreshRect, "Refresh", false);
        ui.drawFocusRing(refreshId, refreshRect);

        const uint64_t signOutId = widgetId(kSettingsSignOutButton);
        if (ui.buttonBehavior(signOutId, signOutRect)) {
            signOutRemoteAccount();
        }
        drawActionButton(signOutRect, "Sign out", false);
        ui.drawFocusRing(signOutId, signOutRect);
        y += 58.0f;
    } else {
        ui.drawText(left, y, "Not connected.", theme.ink, 14.0f, true);
        ui.drawEllipsized(
            Rect{left, y + 22.0f, width, 18.0f},
            "Pick a browser profile signed in to YouTube Music, or open the site below to sign in "
            "there.",
            theme.mute,
            13.0f
        );
        y += 46.0f;
        if (connectingBrowserProfile) {
            ui.drawText(left, y, "Reading the browser session...", theme.mute, 13.0f);
            y += 24.0f;
        }
        if (!browserProfiles.empty()) {
            ui.drawText(left, y, "Use a signed-in browser", theme.mute, 12.0f);
            y += 20.0f;
            uint32_t profileIndex = 0;
            for (const auto& profile : browserProfiles) {
                const Rect profileRect{left, y, width, 34.0f};
                const bool hovered = profileRect.contains(ui.input.mouseX, ui.input.mouseY);
                ui.renderer().fillRoundedRect(
                    profileRect,
                    6.0f,
                    hovered ? theme.panel : withAlpha(theme.panel, 180)
                );
                const uint64_t profileId = widgetId(kSettingsBrowserProfileGroup, profileIndex);
                const bool clicked = ui.buttonBehavior(profileId, profileRect);
                std::string label = "Use " + profile.browser;
                if (!profile.name.empty()) {
                    label += " — " + profile.name;
                }
                if (!profile.account.empty()) {
                    label += " (" + profile.account + ")";
                }
                ui.drawEllipsized(
                    Rect{
                        profileRect.x + 12.0f,
                        profileRect.y + 8.0f,
                        profileRect.w - 24.0f,
                        18.0f,
                    },
                    label,
                    theme.ink,
                    13.0f
                );
                ui.drawFocusRing(profileId, profileRect);
                if (clicked) {
                    startBrowserProfileSignIn(profile.id);
                }
                y += 40.0f;
                ++profileIndex;
            }
        } else {
            ui.drawText(left, y, "No browser profiles found on this computer.", theme.mute, 13.0f);
            y += 24.0f;
        }
        if (!signInError.empty()) {
            ui.drawEllipsized(Rect{left, y, width, 20.0f}, signInError, theme.err, 12.0f);
            y += 24.0f;
        }
        const Rect openBrowserRect{left, y, 230.0f, 36.0f};
        const uint64_t openBrowserId = widgetId(kSettingsOpenMusicBrowserButton);
        if (ui.buttonBehavior(openBrowserId, openBrowserRect) &&
            ui.renderer().windowHandle() != 0) {
            (void)SDL_OpenURL("https://music.youtube.com/");
        }
        drawActionButton(openBrowserRect, "Open music.youtube.com", false);
        ui.drawFocusRing(openBrowserId, openBrowserRect);
        y += 46.0f;

        const Rect toggleRect{left, y, 210.0f, 36.0f};
        const uint64_t toggleId = widgetId(kSettingsOAuthToggleButton);
        if (ui.buttonBehavior(toggleId, toggleRect)) {
            showOAuthFields = !showOAuthFields;
            settingsField = SettingsTextField::None;
            dirty = true;
        }
        drawActionButton(
            toggleRect,
            showOAuthFields ? "Hide OAuth options" : "Use OAuth instead",
            false
        );
        ui.drawFocusRing(toggleId, toggleRect);
        y += 46.0f;

        if (showOAuthFields) {
            ui.drawEllipsized(
                Rect{left, y, width, 18.0f},
                "Create a TV and Limited Input OAuth client in Google Cloud Console, then paste "
                "its ID and secret.",
                theme.mute,
                12.0f
            );
            y += 26.0f;
            ui.drawText(left, y, "Client ID", theme.mute, 12.0f);
            const Rect clientIdRect{left, y + 16.0f, width, 36.0f};
            drawInputField(
                clientIdRect,
                oauthClientId,
                "OAuth client ID",
                false,
                SettingsTextField::ClientId
            );
            y += 64.0f;
            ui.drawText(left, y, "Client secret", theme.mute, 12.0f);
            const Rect clientSecretRect{left, y + 16.0f, width, 36.0f};
            drawInputField(
                clientSecretRect,
                oauthClientSecret,
                "OAuth client secret",
                true,
                SettingsTextField::ClientSecret
            );
            y += 64.0f;
            const Rect signInRect{left, y, 170.0f, 36.0f};
            const uint64_t signInId = widgetId(kSettingsSignInButton);
            if (ui.buttonBehavior(signInId, signInRect)) {
                startOAuthSignIn();
            }
            drawActionButton(signInRect, "Sign in with Google", true);
            ui.drawFocusRing(signInId, signInRect);
            if (signInStarting) {
                ui.drawText(left + 182.0f, y + 11.0f, "Starting sign-in...", theme.mute, 13.0f);
            }
            y += 46.0f;
        }
    }
    if (accountSignedIn) {
        drawRemoteOperationsSection(left, y, width);
    }
#else
    ui.drawText(
        left,
        y,
        "Not connected. Remote account support is not enabled in this build.",
        theme.mute,
        13.0f
    );
    y += 34.0f;
#endif
    y += 10.0f;
    ui.drawText(left, y, "Downloads", theme.ink, 15.0f, true);
    y += 24.0f;
    ui.drawEllipsized(
        Rect{left, y, width, 18.0f},
        "Saves as Artist/Album/Title.opus with tags and cover art; added to your library.",
        theme.mute,
        12.0f
    );
    y += 24.0f;
    const Rect downloadFolderRect{left, y, width - 94.0f, 36.0f};
    drawInputField(
        downloadFolderRect,
        downloadFolderInput,
        "Download folder path",
        false,
        SettingsTextField::DownloadFolder
    );
    const Rect downloadSetRect{downloadFolderRect.right() + 10.0f, y, 84.0f, 36.0f};
    const uint64_t downloadSetId = widgetId(kSettingsDownloadFolderButton);
    if (ui.buttonBehavior(downloadSetId, downloadSetRect)) {
        applyDownloadFolder();
    }
    drawActionButton(downloadSetRect, "Set", false);
    ui.drawFocusRing(downloadSetId, downloadSetRect);
    y += 50.0f;

    ui.renderer().fillRect(Rect{left, y, width, 1.0f}, theme.line);
    y += 12.0f;

    struct SwitchRow {
        const char* label;
        const char* help;
        bool* value;
        const char* settingKey;
        int action;
    };
    SwitchRow switches[] = {
        {"Allow changes to YouTube Music",
         "Likes and playlist edits are sent to your account. Off keeps it read-only.",
         &remoteEditEnabled,
         "remote_edit_enabled",
         0},
        {"Add listening to YouTube Music history",
         "Only songs you actually hear. This shares them with the service.",
         &remoteHistoryEnabled,
         "remote_history_enabled",
         0},
        {"Private session",
         "Nothing is added to any history until you turn this off.",
         &privateSession,
         "private_session",
         0},
        {"Keep history on this computer",
         "Used for Recently played. Never uploaded.",
         &historyEnabled,
         "history_enabled",
         0},
        {"Start playing on launch",
         "Off: Mote opens paused where you left it.",
         &autoplayEnabled,
         "autoplay",
         0},
        {"Load YouTube Music artwork",
         "Uses a bounded thumbnail cache (1 MiB). Off uses generated placeholder art.",
         &remoteArtworkEnabled,
         "remote_artwork",
         0},
        {"Dark theme", "On by default. Turn off for a light interface.", &darkTheme, "theme", 1},
    };

    uint32_t switchIndex = 0;
    for (auto& row : switches) {
        const Rect rowRect{left, y, width, 64.0f};
        const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(rowRect, 6.0f, withAlpha(theme.panel, 150));
        }
        const uint64_t switchId = widgetId(kSettingsSwitchGroup, switchIndex);
        if (ui.buttonBehavior(switchId, rowRect)) {
            *row.value = !*row.value;
            if (row.action == 1) {
                storeSetting(row.settingKey, darkTheme ? "dark" : "light");
                applyTheme();
            } else {
                storeSetting(row.settingKey, *row.value ? "1" : "0");
            }
            if (row.value == &privateSession && privateSession) {
                showStatus("Private session: local and account history are paused");
            }
            if (row.value == &remoteArtworkEnabled && !remoteArtworkEnabled) {
                artworkCache.releaseRemote();
#if defined(MOTE_HAVE_CURL)
                if (remoteArtwork) {
                    remoteArtwork->clearPending();
                }
#endif
            }
#if defined(MOTE_HAVE_CURL)
            if ((row.value == &privateSession && privateSession) ||
                (row.value == &remoteHistoryEnabled && !remoteHistoryEnabled)) {
                finishRemoteListeningSession();
            }
            if (row.value == &remoteEditEnabled && !remoteEditEnabled && library && remoteAccount &&
                remoteCredentials) {
                (void)remoteAccount->discardPendingEdits(
                    RemoteAccountDeps{*library, *remoteCredentials}
                );
                syncRemoteOperations();
            }
            if (row.value == &remoteHistoryEnabled && !remoteHistoryEnabled && library &&
                remoteAccount && remoteCredentials) {
                (void)remoteAccount->discardPendingHistory(
                    RemoteAccountDeps{*library, *remoteCredentials}
                );
            }
#endif
            dirty = true;
        }
        ui.drawText(left + 4.0f, y + 12.0f, row.label, theme.ink, 14.0f, true);
        ui.drawEllipsized(
            Rect{left + 4.0f, y + 34.0f, width - 70.0f, 18.0f},
            row.help,
            theme.mute,
            13.0f
        );

        const Rect switchRect{left + width - 44.0f, y + 20.0f, 40.0f, 24.0f};
        ui.renderer().fillRoundedRect(switchRect, 12.0f, *row.value ? theme.ink : theme.mute);
        const float knobX = *row.value ? switchRect.right() - 21.0f : switchRect.x + 3.0f;
        ui.renderer().fillCircle(Rect{knobX, switchRect.y + 3.0f, 18.0f, 18.0f}, theme.bg);
        ui.drawFocusRing(switchId, switchRect);

        y += 64.0f;
        ui.renderer().fillRect(Rect{left, y, width, 1.0f}, theme.line);
        ++switchIndex;
    }

    y += 8.0f;
    {
        ui.drawText(left + 4.0f, y + 12.0f, "Renderer", theme.ink, 14.0f, true);
        const std::string help = "Applies after restart. Current: " + ui.renderer().driverName();
        ui.drawEllipsized(
            Rect{left + 4.0f, y + 34.0f, width - 150.0f, 18.0f},
            help,
            theme.mute,
            13.0f
        );
        const Rect selectRect{left + width - 126.0f, y + 16.0f, 122.0f, 36.0f};
        const uint64_t rendererButtonId = widgetId(kSettingsRendererButton);
        if (ui.buttonBehavior(rendererButtonId, selectRect)) {
            rendererPreference = nextRendererPreference(rendererPreference);
            storeSetting("renderer", rendererPreference);
            dirty = true;
        }
        const bool hovered = selectRect.contains(ui.input.mouseX, ui.input.mouseY);
        ui.renderer().fillRoundedRect(
            selectRect,
            6.0f,
            hovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel
        );
        ui.drawTextMidY(
            selectRect.x + 12.0f,
            selectRect.y + selectRect.h * 0.5f,
            rendererLabel(rendererPreference),
            theme.ink,
            13.0f
        );
        ui.drawFocusRing(rendererButtonId, selectRect);
        y += 64.0f;
        ui.renderer().fillRect(Rect{left, y, width, 1.0f}, theme.line);
    }

    y += 22.0f;
    ui.drawText(left, y, "Music folders", theme.ink, 16.0f, true);
    y += 28.0f;
    if (scanFolders.empty()) {
        ui.drawText(left, y, "No folders added yet.", theme.mute, 13.0f);
        y += 24.0f;
    }
    uint32_t folderIndex = 0;
    for (const auto& folder : scanFolders) {
        ui.drawEllipsized(Rect{left, y + 8.0f, width - 90.0f, 22.0f}, folder, theme.ink, 13.0f);
        const Rect removeRect{left + width - 76.0f, y + 2.0f, 76.0f, 32.0f};
        const bool hovered = removeRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(removeRect, 6.0f, theme.panel);
        }
        const uint64_t removeId = widgetId(kSettingsRemoveFolderGroup, folderIndex);
        if (ui.buttonBehavior(removeId, removeRect)) {
            auto result = library->removeScanFolder(folder);
            if (result.has_value()) {
                refreshScanFolders();
                showStatus("Folder removed");
            }
        }
        ui.drawTextMidY(
            removeRect.x + 10.0f,
            removeRect.y + removeRect.h * 0.5f,
            "Remove",
            theme.mute,
            13.0f
        );
        ui.drawFocusRing(removeId, removeRect);
        y += 42.0f;
        ++folderIndex;
    }

    y += 8.0f;
    const Rect addFolderRect{left, y, 132.0f, 36.0f};
    const bool addHovered = addFolderRect.contains(ui.input.mouseX, ui.input.mouseY);
    ui.renderer().fillRoundedRect(
        addFolderRect,
        6.0f,
        addHovered ? theme.panel : withAlpha(theme.panel, 190)
    );
    const uint64_t addFolderId = widgetId(kSettingsAddFolderButton);
    if (ui.buttonBehavior(addFolderId, addFolderRect)) {
        settingsField = SettingsTextField::Folder;
        folderInput.clear();
        dirty = true;
    }
    ui.drawTextMidY(
        addFolderRect.x + 12.0f,
        addFolderRect.y + addFolderRect.h * 0.5f,
        "Add folder...",
        theme.ink,
        13.0f
    );
    ui.drawFocusRing(addFolderId, addFolderRect);

    const Rect rescanRect{addFolderRect.right() + 10.0f, y, 132.0f, 36.0f};
    const bool rescanHovered = rescanRect.contains(ui.input.mouseX, ui.input.mouseY);
    if (rescanHovered) {
        ui.renderer().fillRoundedRect(rescanRect, 6.0f, theme.panel);
    }
    const uint64_t rescanId = widgetId(kSettingsRescanButton);
    if (ui.buttonBehavior(rescanId, rescanRect) && !scanning) {
        startScan();
    }
    ui.drawTextMidY(
        rescanRect.x + 12.0f,
        rescanRect.y + rescanRect.h * 0.5f,
        scanning ? "Scanning..." : "Rescan library",
        theme.ink,
        13.0f
    );
    ui.drawFocusRing(rescanId, rescanRect);
    y += 46.0f;

    const Rect inputRect{left, y, width, 36.0f};
    const bool inputHovered = inputRect.contains(ui.input.mouseX, ui.input.mouseY);
    ui.renderer().fillRoundedRect(inputRect, 6.0f, theme.panel);
    if (ui.input.mousePressed && inputRect.contains(ui.input.mouseX, ui.input.mouseY)) {
        settingsField = SettingsTextField::Folder;
        ui.focusId = 0;
        ui.focusVisible = false;
    } else if (inputHovered) {
        ui.renderer().strokeRect(inputRect, withAlpha(theme.ink, 60), 1.0f);
    }
    const bool folderFocused = settingsField == SettingsTextField::Folder;
    if (folderFocused) {
        ui.renderer().strokeRect(inputRect, theme.ink, 1.5f);
    }
    if (folderInput.empty()) {
        ui.drawTextMidY(
            inputRect.x + 12.0f,
            inputRect.y + inputRect.h * 0.5f,
            "Path to music folder (press Enter)",
            theme.mute,
            13.0f
        );
    } else {
        ui.drawEllipsized(
            Rect{inputRect.x + 12.0f, inputRect.y + 8.0f, inputRect.w - 24.0f, 20.0f},
            folderInput,
            theme.ink,
            13.0f
        );
    }
    if (folderFocused) {
        const float textWidth = std::min(ui.measureWidth(folderInput, 13.0f), inputRect.w - 24.0f);
        const float caretX = inputRect.x + 12.0f + textWidth + 2.0f;
        ui.renderer().fillRect(Rect{caretX, inputRect.y + 7.0f, 1.5f, 22.0f}, theme.ink);
    }
    y += 46.0f;

    if (scanning) {
        ui.drawEllipsized(
            Rect{left, y, width, 20.0f},
            "Scanning " + std::to_string(scanProgress.scanned) + " files... " +
                scanProgress.currentPath,
            theme.mute,
            13.0f
        );
        y += 24.0f;
    } else if (!scanSummary.empty()) {
        ui.drawEllipsized(
            Rect{left, y, width, 20.0f},
            "Last scan: " + scanSummary,
            theme.mute,
            13.0f
        );
    }

    ui.renderer().clearClip();
}

}
