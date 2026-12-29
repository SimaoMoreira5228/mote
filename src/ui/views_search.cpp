#include "app/app.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace mote {

void App::drawSearchView(Rect area) {
    const bool compact = ui.renderer().width() < 900;
    const float left = area.x + (compact ? 20.0f : 24.0f);
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);

    const float iconSize = 24.0f;
    const Rect iconRect{left, top + 14.0f, iconSize, iconSize};
    drawSearchIcon(ui.renderer(), iconRect, theme.ink);

    const Rect fieldRect{left + iconSize + 14.0f, top, right - left - iconSize - 14.0f, 56.0f};
    searchFieldRect = fieldRect;
    if (ui.input.mousePressed && searchFieldRect.contains(ui.input.mouseX, ui.input.mouseY)) {
        searchFocused = true;
        ui.focusId = 0;
        ui.focusVisible = false;
    }
    const float textX = fieldRect.x;
    const float textCenterY = fieldRect.y + fieldRect.h * 0.5f;
    if (searchQuery.empty()) {
#if defined(MOTE_HAVE_CURL)
        const std::string_view placeholder =
            accountSignedIn ? "Search YouTube Music" : "Song, album or artist";
#else
        const std::string_view placeholder = "Song, album or artist";
#endif
        ui.drawTextMidY(textX, textCenterY, placeholder, theme.mute, 30.0f, true);
    } else {
        const float maxWidth = fieldRect.w - 12.0f;
        std::string display = searchQuery;
        if (ui.measureWidth(display, 30.0f, true) > maxWidth) {
            while (!display.empty() && ui.measureWidth(display, 30.0f, true) > maxWidth) {
                display.pop_back();
            }
        }
        ui.drawTextMidY(textX, textCenterY, display, theme.ink, 30.0f, true);
    }
    if (searchFocused) {
        const float width = ui.measureWidth(searchQuery, 30.0f, true);
        const float caretX = std::min(textX + width + 2.0f, fieldRect.right() - 4.0f);
        const float lineHeight = ui.lineHeight(30.0f);
        ui.renderer().fillRect(
            Rect{caretX, textCenterY - lineHeight * 0.5f, 2.0f, lineHeight},
            theme.ink
        );
    }
    ui.renderer().fillRect(
        Rect{left, top + 66.0f, right - left, searchFocused ? 2.0f : 1.0f},
        searchFocused ? theme.ink : theme.line
    );

    float tableTop = top + 66.0f + 24.0f;
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        drawRemoteSearchFilters(left, right, top + 76.0f);
        tableTop = top + 76.0f + 30.0f + 16.0f;
    }
#endif
    if (searchQuery.empty()) {
#if defined(MOTE_HAVE_CURL)
        const std::string_view hint = accountSignedIn
            ? "Search songs, albums, artists and playlists on YouTube Music."
            : "Search your library by song, album or artist.";
#else
        const std::string_view hint = "Search your library by song, album or artist.";
#endif
        ui.drawText(left, tableTop + 10.0f, hint, theme.mute, 14.0f);
        return;
    }

    const Rect tableRect{left, tableTop, right - left, area.bottom() - tableTop - 16.0f};
#if defined(MOTE_HAVE_CURL)
    if (accountSignedIn) {
        drawRemoteSearchResults(tableRect);
        return;
    }
#endif
    const TrackQuery query = activeQuery;
    drawTrackTable(tableRect, query, viewTotal, true);
}

}
