#include "app/mod.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

namespace {

constexpr uint32_t kNowQueueRowGroup = 200;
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
}
