#include "app/app.hpp"

#include "ui/draw.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mote {

#if defined(MOTE_HAVE_CURL)

namespace {

constexpr uint32_t kRemoteSearchFilterGroup = 140;
constexpr uint32_t kRemoteSearchRowGroup = 141;
constexpr uint32_t kRemoteSavedAlbumGroup = 142;
constexpr uint32_t kRemoteSavedArtistGroup = 143;
constexpr uint32_t kRemoteSourceToggleGroup = 144;

uint64_t remoteSeed(std::string_view text) {
    uint64_t hash = 1469598103934665603ULL;
    for (const auto character : text) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1099511628211ULL;
    }
    return hash;
}

}

void App::drawRemoteSearchFilters(float left, float right, float y) {
    struct FilterLabel {
        const char* label;
        RemoteSearchFilter filter;
    };
    static constexpr FilterLabel kFilters[] = {
        {"Songs", RemoteSearchFilter::Songs},
        {"Albums", RemoteSearchFilter::Albums},
        {"Artists", RemoteSearchFilter::Artists},
        {"Playlists", RemoteSearchFilter::Playlists},
    };
    float x = left;
    for (const auto& entry : kFilters) {
        const bool active = remoteSearchFilter == entry.filter;
        const float width = ui.measureWidth(entry.label, 13.0f, true) + 24.0f;
        if (x + width > right) {
            break;
        }
        const Rect button{x, y, width, 30.0f};
        const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
        Color background = hovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel;
        Color foreground = hovered ? theme.ink : theme.mute;
        if (active) {
            background = theme.ink;
            foreground = theme.bg;
        }
        ui.renderer().fillRoundedRect(button, 6.0f, background);
        const uint64_t id = widgetId(kRemoteSearchFilterGroup, static_cast<int64_t>(entry.filter));
        if (ui.buttonBehavior(id, button)) {
            setRemoteSearchFilter(entry.filter);
        }
        ui.drawTextMidY(button.x + 12.0f, button.y + 15.0f, entry.label, foreground, 13.0f, active);
        ui.drawFocusRing(id, button);
        x += width + 8.0f;
    }
}

void App::drawRemoteLoadMoreButton(Rect area, bool loading) {
    constexpr float width = 132.0f;
    const Rect button{area.right() - width, area.y, width, 36.0f};
    const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
    ui.renderer().fillRoundedRect(
        button,
        6.0f,
        loading ? withAlpha(theme.panel, 150)
                : (hovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel)
    );
    const uint64_t id = widgetId(kRemoteSearchFilterGroup, 10);
    if (!loading && ui.buttonBehavior(id, button)) {
        if (view == View::Search) {
            loadMoreRemoteSearch();
        } else if (view == View::Albums) {
            loadMoreRemoteSavedAlbums();
        } else if (view == View::Artists) {
            loadMoreRemoteSavedArtists();
        } else if (view == View::PlaylistDetail && detailRemoteKind == RemoteDetailKind::Playlist) {
            loadMoreRemoteDetail();
        }
    }
    ui.drawTextMidY(
        button.x + 16.0f,
        button.y + 18.0f,
        loading ? "Loading..." : "Load more",
        loading ? theme.mute : theme.ink,
        13.0f,
        true
    );
    ui.drawFocusRing(id, button);
}

void App::drawRemoteSearchResults(Rect body) {
    if (remoteSearchFilter == RemoteSearchFilter::Songs) {
        drawTrackTable(body, activeQuery, viewTotal, true);
        return;
    }

    const bool hasMore = !remoteSearchContinuation.empty() || (remoteLoading && viewTotal > 0);
    const float footer = hasMore ? 48.0f : 0.0f;
    const Rect listBody{body.x, body.y, body.w, std::max(0.0f, body.h - footer)};

    size_t count = 0;
    if (remoteSearchFilter == RemoteSearchFilter::Albums) {
        count = remoteSearchAlbums.size();
    } else if (remoteSearchFilter == RemoteSearchFilter::Artists) {
        count = remoteSearchArtists.size();
    } else {
        count = remoteSearchPlaylists.size();
    }

    if (count == 0) {
        if (remoteLoading) {
            ui.drawText(
                listBody.x,
                listBody.y + 24.0f,
                "Searching YouTube Music...",
                theme.mute,
                16.0f
            );
        } else if (!remoteError.empty()) {
            ui.drawText(
                listBody.x,
                listBody.y + 24.0f,
                "YouTube Music unavailable.",
                theme.ink,
                18.0f,
                true
            );
            ui.drawEllipsized(
                Rect{listBody.x, listBody.y + 52.0f, listBody.w, 20.0f},
                remoteError,
                theme.err,
                14.0f
            );
        } else if (!searchQuery.empty()) {
            ui.drawText(
                listBody.x,
                listBody.y + 24.0f,
                "No YouTube Music matches.",
                theme.ink,
                18.0f,
                true
            );
        }
        return;
    }

    constexpr float rowHeight = 64.0f;
    const float totalHeight = static_cast<float>(count) * rowHeight;
    const float maxScroll = std::max(0.0f, totalHeight - listBody.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    ui.renderer().setClip(listBody);
    const int64_t first = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / rowHeight));
    const int64_t last = std::min<int64_t>(
        static_cast<int64_t>(count),
        static_cast<int64_t>(std::ceil((contentScroll + listBody.h) / rowHeight))
    );
    for (int64_t index = first; index < last; ++index) {
        std::string title;
        std::string subtitle;
        std::string thumbnailUrl;
        if (remoteSearchFilter == RemoteSearchFilter::Albums) {
            const auto& album = remoteSearchAlbums[static_cast<size_t>(index)];
            title = album.title;
            subtitle = album.artist;
            if (!album.year.empty()) {
                subtitle += (subtitle.empty() ? "" : " · ") + album.year;
            }
            thumbnailUrl = album.thumbnailUrl;
        } else if (remoteSearchFilter == RemoteSearchFilter::Artists) {
            const auto& artist = remoteSearchArtists[static_cast<size_t>(index)];
            title = artist.name;
            subtitle = artist.subtitle;
            thumbnailUrl = artist.thumbnailUrl;
        } else {
            const auto& playlist = remoteSearchPlaylists[static_cast<size_t>(index)];
            title = playlist.title;
            subtitle = playlist.description;
            thumbnailUrl = playlist.thumbnailUrl;
        }

        const float rowY = listBody.y + static_cast<float>(index) * rowHeight - contentScroll;
        const Rect rowRect{listBody.x, rowY, listBody.w, rowHeight};
        const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(rowRect, 6.0f, theme.panel);
        }
        const Rect artRect{listBody.x + 8.0f, rowY + 10.0f, 44.0f, 44.0f};
        if (library) {
            drawArtwork(
                artworkCache,
                ui,
                *library,
                remoteArtwork.get(),
                remoteArtworkEnabled,
                artRect,
                {},
                thumbnailUrl,
                remoteSeed(title + "|" + subtitle)
            );
        }
        const float centerY = rowY + rowHeight * 0.5f;
        ui.drawEllipsized(
            Rect{listBody.x + 64.0f, centerY - 20.0f, listBody.w - 84.0f, 20.0f},
            title,
            theme.ink,
            15.0f,
            true
        );
        ui.drawEllipsized(
            Rect{listBody.x + 64.0f, centerY + 1.0f, listBody.w - 84.0f, 18.0f},
            subtitle,
            theme.mute,
            13.0f
        );
        const uint64_t rowId = widgetId(kRemoteSearchRowGroup, index);
        if (ui.buttonBehavior(rowId, rowRect)) {
            if (remoteSearchFilter == RemoteSearchFilter::Albums) {
                const auto& album = remoteSearchAlbums[static_cast<size_t>(index)];
                auto browseId = album.browseId;
                auto playlistId = album.playlistId;
                auto albumTitle = album.title;
                auto artist = album.artist;
                openRemoteAlbum(
                    std::move(browseId),
                    std::move(playlistId),
                    std::move(albumTitle),
                    std::move(artist)
                );
            } else if (remoteSearchFilter == RemoteSearchFilter::Artists) {
                const auto& artist = remoteSearchArtists[static_cast<size_t>(index)];
                auto browseId = artist.browseId;
                auto name = artist.name;
                openRemoteArtist(std::move(browseId), std::move(name));
            } else if (remoteSearchFilter == RemoteSearchFilter::Playlists) {
                const auto& playlist = remoteSearchPlaylists[static_cast<size_t>(index)];
                auto playlistId = playlist.id;
                auto playlistTitle = playlist.title;
                openRemotePlaylist(std::move(playlistId), std::move(playlistTitle));
            }
        }
        ui.drawFocusRing(rowId, rowRect);
    }
    ui.renderer().clearClip();

    if (hasMore) {
        drawRemoteLoadMoreButton(Rect{body.x, body.bottom() - 40.0f, body.w, 36.0f}, remoteLoading);
    }
}

void App::drawRemoteSavedAlbums(Rect area) {
    const bool hasMore = !remoteSavedAlbumContinuation.empty() || remoteAlbumsLoading;
    const float footer = hasMore ? 48.0f : 0.0f;
    const Rect body{area.x, area.y, area.w, std::max(0.0f, area.h - footer)};
    if (remoteSavedAlbums.empty()) {
        if (remoteAlbumsLoading) {
            ui.drawText(body.x, body.y + 24.0f, "Loading saved albums...", theme.mute, 16.0f);
        } else if (!remoteAlbumsError.empty()) {
            ui.drawText(
                body.x,
                body.y + 24.0f,
                "Could not load saved albums.",
                theme.ink,
                18.0f,
                true
            );
            ui.drawEllipsized(
                Rect{body.x, body.y + 52.0f, body.w, 20.0f},
                remoteAlbumsError,
                theme.err,
                14.0f
            );
        } else {
            ui.drawText(body.x, body.y + 24.0f, "No saved albums yet.", theme.ink, 18.0f, true);
        }
        return;
    }

    constexpr float minCardWidth = 156.0f;
    constexpr float gap = 20.0f;
    const int columns = std::max(2, static_cast<int>((body.w + gap) / (minCardWidth + gap)));
    const float cardWidth =
        (body.w - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    const float cardHeight = cardWidth + 50.0f;
    const int64_t count = static_cast<int64_t>(remoteSavedAlbums.size());
    const int64_t rowCount = (count + columns - 1) / columns;
    const float totalHeight = static_cast<float>(rowCount) * cardHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    ui.renderer().setClip(body);
    const int64_t firstRow = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / cardHeight));
    const int64_t lastRow = std::min<int64_t>(
        rowCount,
        static_cast<int64_t>(std::ceil((contentScroll + body.h) / cardHeight))
    );
    for (int64_t rowIndex = firstRow; rowIndex < lastRow; ++rowIndex) {
        for (int column = 0; column < columns; ++column) {
            const int64_t index = rowIndex * columns + column;
            if (index >= count) {
                break;
            }
            const auto& album = remoteSavedAlbums[static_cast<size_t>(index)];
            const float x = body.x + static_cast<float>(column) * (cardWidth + gap);
            const float y = body.y + static_cast<float>(rowIndex) * cardHeight - contentScroll;
            const Rect cardRect{x, y, cardWidth, cardHeight};
            const bool hovered = cardRect.contains(ui.input.mouseX, ui.input.mouseY);
            const Rect artRect{x, y, cardWidth, cardWidth};
            if (library) {
                drawArtwork(
                    artworkCache,
                    ui,
                    *library,
                    remoteArtwork.get(),
                    remoteArtworkEnabled,
                    artRect,
                    {},
                    album.thumbnailUrl,
                    remoteSeed(album.title + "|" + album.artist)
                );
            }
            if (hovered) {
                ui.renderer().strokeRect(artRect, withAlpha(theme.ink, 70), 1.0f);
            }
            const float centerY = y + cardWidth + 16.0f;
            ui.drawEllipsized(
                Rect{x, centerY - 10.0f, cardWidth, 20.0f},
                album.title,
                theme.ink,
                14.0f,
                true
            );
            ui.drawEllipsized(
                Rect{x, y + cardWidth + 31.0f, cardWidth, 18.0f},
                album.artist,
                theme.mute,
                13.0f
            );
            const uint64_t cardId = widgetId(kRemoteSavedAlbumGroup, index);
            if (ui.buttonBehavior(cardId, cardRect)) {
                auto browseId = album.browseId;
                auto playlistId = album.playlistId;
                auto title = album.title;
                auto artist = album.artist;
                openRemoteAlbum(
                    std::move(browseId),
                    std::move(playlistId),
                    std::move(title),
                    std::move(artist)
                );
            }
            ui.drawFocusRing(cardId, artRect);
        }
    }
    ui.renderer().clearClip();

    if (hasMore) {
        drawRemoteLoadMoreButton(
            Rect{area.x, area.bottom() - 40.0f, area.w, 36.0f},
            remoteAlbumsLoading
        );
    }
}

void App::drawRemoteSavedArtists(Rect area) {
    const bool hasMore = !remoteSavedArtistContinuation.empty() || remoteArtistsLoading;
    const float footer = hasMore ? 48.0f : 0.0f;
    const Rect body{area.x, area.y, area.w, std::max(0.0f, area.h - footer)};
    if (remoteSavedArtists.empty()) {
        if (remoteArtistsLoading) {
            ui.drawText(body.x, body.y + 24.0f, "Loading saved artists...", theme.mute, 16.0f);
        } else if (!remoteArtistsError.empty()) {
            ui.drawText(
                body.x,
                body.y + 24.0f,
                "Could not load saved artists.",
                theme.ink,
                18.0f,
                true
            );
            ui.drawEllipsized(
                Rect{body.x, body.y + 52.0f, body.w, 20.0f},
                remoteArtistsError,
                theme.err,
                14.0f
            );
        } else {
            ui.drawText(body.x, body.y + 24.0f, "No saved artists yet.", theme.ink, 18.0f, true);
        }
        return;
    }

    constexpr float rowHeight = 64.0f;
    const float totalHeight = static_cast<float>(remoteSavedArtists.size()) * rowHeight;
    const float maxScroll = std::max(0.0f, totalHeight - body.h);
    contentScroll = std::clamp(contentScroll, 0.0f, maxScroll);

    ui.renderer().setClip(body);
    const int64_t first = std::max<int64_t>(0, static_cast<int64_t>(contentScroll / rowHeight));
    const int64_t last = std::min<int64_t>(
        static_cast<int64_t>(remoteSavedArtists.size()),
        static_cast<int64_t>(std::ceil((contentScroll + body.h) / rowHeight))
    );
    for (int64_t index = first; index < last; ++index) {
        const auto& artist = remoteSavedArtists[static_cast<size_t>(index)];
        const float rowY = body.y + static_cast<float>(index) * rowHeight - contentScroll;
        const Rect rowRect{body.x, rowY, body.w, rowHeight};
        const bool hovered = rowRect.contains(ui.input.mouseX, ui.input.mouseY);
        if (hovered) {
            ui.renderer().fillRoundedRect(rowRect, 6.0f, theme.panel);
        }
        const Rect artRect{body.x + 8.0f, rowY + 10.0f, 44.0f, 44.0f};
        if (library) {
            drawArtwork(
                artworkCache,
                ui,
                *library,
                remoteArtwork.get(),
                remoteArtworkEnabled,
                artRect,
                {},
                artist.thumbnailUrl,
                remoteSeed(artist.name)
            );
        }
        const float centerY = rowY + rowHeight * 0.5f;
        ui.drawEllipsized(
            Rect{body.x + 64.0f, centerY - 20.0f, body.w - 84.0f, 20.0f},
            artist.name,
            theme.ink,
            15.0f,
            true
        );
        ui.drawEllipsized(
            Rect{body.x + 64.0f, centerY + 1.0f, body.w - 84.0f, 18.0f},
            artist.subtitle,
            theme.mute,
            13.0f
        );
        const uint64_t rowId = widgetId(kRemoteSavedArtistGroup, index);
        if (ui.buttonBehavior(rowId, rowRect)) {
            auto browseId = artist.browseId;
            auto name = artist.name;
            openRemoteArtist(std::move(browseId), std::move(name));
        }
        ui.drawFocusRing(rowId, rowRect);
    }
    ui.renderer().clearClip();

    if (hasMore) {
        drawRemoteLoadMoreButton(
            Rect{area.x, area.bottom() - 40.0f, area.w, 36.0f},
            remoteArtistsLoading
        );
    }
}

void App::drawRemoteSourceToggle(Rect area, bool remote, bool albums) {
    const bool compact = ui.renderer().width() < 900;
    const float right = area.right() - (compact ? 20.0f : 40.0f);
    const float top = area.y + (compact ? 16.0f : 24.0f);
    struct SourceTab {
        const char* label;
        bool remote;
        float width;
    };
    static constexpr SourceTab kTabs[] = {
        {"This PC", false, 86.0f},
        {"YouTube Music", true, 126.0f},
    };
    float x = right - 86.0f - 4.0f - 126.0f;
    for (const auto& tab : kTabs) {
        const Rect button{x, top + 4.0f, tab.width, 34.0f};
        const bool active = remote == tab.remote;
        const bool hovered = button.contains(ui.input.mouseX, ui.input.mouseY);
        const Color background =
            active ? theme.ink : (hovered ? mix(theme.panel, theme.ink, 0.08f) : theme.panel);
        ui.renderer().fillRoundedRect(button, 6.0f, background);
        const uint64_t id = widgetId(kRemoteSourceToggleGroup, albums ? 0 : 1, tab.remote ? 1 : 0);
        if (ui.buttonBehavior(id, button)) {
            if (albums) {
                setAlbumSourceRemote(tab.remote);
            } else {
                setArtistSourceRemote(tab.remote);
            }
        }
        ui.drawTextMidY(
            button.x + 12.0f,
            button.y + 17.0f,
            tab.label,
            active ? theme.bg : (hovered ? theme.ink : theme.mute),
            13.0f,
            active
        );
        ui.drawFocusRing(id, button);
        x += tab.width + 4.0f;
    }
}

#endif

}
