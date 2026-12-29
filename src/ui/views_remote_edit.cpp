#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mote {

#if defined(MOTE_HAVE_CURL)

namespace {

constexpr uint32_t kRemoteModalGroup = 146;

std::string operationTitle(const RemoteOperationStatus& operation) {
    if (operation.kind == "like") {
        return operation.payload == "1" ? "Like song" : "Unlike song";
    }
    if (operation.kind == "library") {
        return operation.payload == "1" ? "Save to library" : "Remove from library";
    }
    if (operation.kind == "subscription") {
        return operation.payload == "1" ? "Subscribe to artist" : "Unsubscribe from artist";
    }
    if (operation.kind == "playlist_create") {
        return "Create playlist \"" + operation.payload + "\"";
    }
    if (operation.kind == "playlist_add") {
        return "Add track to playlist";
    }
    if (operation.kind == "playlist_remove") {
        return "Remove track from playlist";
    }
    if (operation.kind == "playlist_delete") {
        return "Delete playlist";
    }
    return operation.kind;
}

std::string operationDetail(const RemoteOperationStatus& operation) {
    if (operation.state == "failed") {
        return operation.lastError.empty() ? "Failed" : operation.lastError;
    }
    if (operation.state == "pending") {
        return "Sending...";
    }
    if (operation.kind == "playlist_create") {
        return "Playlist " + operation.targetId;
    }
    if (operation.kind == "playlist_add" || operation.kind == "playlist_remove") {
        return "Playlist " + operation.targetId + " · track " + operation.payload;
    }
    if (operation.kind == "playlist_delete") {
        return "Playlist " + operation.targetId;
    }
    if (operation.kind == "library") {
        return "Library item " + operation.targetId;
    }
    if (operation.kind == "subscription") {
        return "Artist " + operation.targetId;
    }
    if (operation.kind == "like") {
        return "Track " + operation.targetId;
    }
    return operation.targetId;
}

std::string operationStateLabel(const std::string& state) {
    if (state == "pending") {
        return "Pending";
    }
    if (state == "confirmed") {
        return "Saved";
    }
    if (state == "failed") {
        return "Failed";
    }
    return state;
}

Color operationStateColor(const Theme& theme, const std::string& state) {
    if (state == "failed") {
        return theme.err;
    }
    if (state == "pending") {
        return theme.dot;
    }
    return theme.mute;
}

}

void App::drawRemoteOperationsSection(float left, float& y, float width) {
    y += 6.0f;
    ui.drawText(left, y, "Recent changes", theme.ink, 14.0f, true);
    y += 24.0f;
    if (remoteOperations.empty()) {
        ui.drawText(left, y, "No YouTube Music changes sent yet.", theme.mute, 12.0f);
        y += 22.0f + 10.0f;
        return;
    }
    const auto shown = std::min<size_t>(remoteOperations.size(), 5);
    for (size_t index = 0; index < shown; ++index) {
        const auto& operation = remoteOperations[index];
        const Rect row{left, y, width, 40.0f};
        ui.renderer().fillRoundedRect(row, 6.0f, withAlpha(theme.panel, 170));
        const bool showRetry = operation.state == "failed" && remoteEditEnabled;
        const float stateReserve = 66.0f;
        const float retryReserve = showRetry ? 76.0f : 0.0f;
        const float titleWidth = std::max(40.0f, width - 24.0f - stateReserve - retryReserve);
        ui.drawEllipsized(
            Rect{left + 12.0f, y + 5.0f, titleWidth, 17.0f},
            operationTitle(operation),
            theme.ink,
            13.0f,
            true
        );
        ui.drawTextRight(
            Rect{left, y + 5.0f, width - 12.0f - retryReserve, 17.0f},
            operationStateLabel(operation.state),
            operationStateColor(theme, operation.state),
            11.0f,
            true
        );
        const float detailWidth = std::max(40.0f, width - 24.0f - retryReserve);
        ui.drawEllipsized(
            Rect{left + 12.0f, y + 21.0f, detailWidth, 15.0f},
            operationDetail(operation),
            operation.state == "failed" ? theme.err : theme.mute,
            11.0f
        );
        if (showRetry) {
            const Rect retryRect{row.right() - 68.0f, y + 8.0f, 58.0f, 24.0f};
            const bool hovered = retryRect.contains(ui.input.mouseX, ui.input.mouseY);
            ui.renderer().fillRoundedRect(
                retryRect,
                5.0f,
                hovered ? mix(theme.panel, theme.ink, 0.12f) : withAlpha(theme.panel, 200)
            );
            const uint64_t retryId = widgetId(kRemoteModalGroup, 2, static_cast<uint32_t>(index));
            if (ui.buttonBehavior(retryId, retryRect)) {
                retryRemoteOperation(operation.id);
            }
            ui.drawTextMidY(
                retryRect.x + 10.0f,
                retryRect.y + 12.0f,
                "Retry",
                theme.ink,
                12.0f,
                true
            );
            ui.drawFocusRing(retryId, retryRect);
        }
        y += 44.0f;
    }
    y += 10.0f;
}

void App::drawRemoteModal() {
    if (remoteModal == RemoteModalKind::None) {
        return;
    }
    const float windowWidth = static_cast<float>(ui.renderer().width());
    const float windowHeight = static_cast<float>(ui.renderer().height());
    ui.renderer().clearClip();
    ui.renderer().fillRect(Rect{0.0f, 0.0f, windowWidth, windowHeight}, withAlpha(theme.bg, 210));

    const float panelWidth = std::max(300.0f, std::min(440.0f, windowWidth - 32.0f));
    float panelHeight = 236.0f;
    if (remoteModal == RemoteModalKind::AddToPlaylist) {
        panelHeight = std::min(360.0f, windowHeight - 48.0f);
    } else if (remoteModal == RemoteModalKind::DeletePlaylist) {
        panelHeight = 204.0f;
    }
    const Rect panel{
        (windowWidth - panelWidth) * 0.5f,
        (windowHeight - panelHeight) * 0.5f,
        panelWidth,
        panelHeight
    };
    ui.renderer().fillRoundedRect(panel, 10.0f, mix(theme.panel, theme.bg, 0.16f));
    ui.renderer().strokeRect(panel, withAlpha(theme.ink, 40), 1.0f);

    const auto drawButton =
        [this](Rect rect, const char* label, bool primary, bool danger, bool enabled, uint64_t id) {
            const bool hovered = enabled && rect.contains(ui.input.mouseX, ui.input.mouseY);
            Color background = withAlpha(theme.panel, 200);
            Color foreground = enabled ? theme.ink : theme.mute;
            if (danger && enabled) {
                background = hovered ? mix(theme.err, theme.bg, 0.14f) : theme.err;
                foreground = theme.bg;
            } else if (primary && enabled) {
                background = hovered ? mix(theme.ink, theme.bg, 0.14f) : theme.ink;
                foreground = theme.bg;
            } else if (hovered) {
                background = mix(theme.panel, theme.ink, 0.12f);
            }
            ui.renderer().fillRoundedRect(rect, 6.0f, background);
            const bool clicked = enabled && ui.buttonBehavior(id, rect);
            ui.drawTextMidY(
                rect.x + 12.0f,
                rect.y + rect.h * 0.5f,
                label,
                foreground,
                13.0f,
                primary || danger
            );
            if (enabled) {
                ui.drawFocusRing(id, rect);
            }
            return clicked;
        };

    const float titleY = panel.y + 18.0f;
    if (remoteModal == RemoteModalKind::CreatePlaylist) {
        ui.drawText(panel.x + 20.0f, titleY, "New playlist", theme.ink, 20.0f, true);
        ui.drawText(
            panel.x + 20.0f,
            titleY + 28.0f,
            "Create it on this PC or in YouTube Music.",
            theme.mute,
            13.0f
        );
        const Rect field{panel.x + 20.0f, panel.y + 88.0f, panel.w - 40.0f, 40.0f};
        ui.renderer().fillRoundedRect(field, 6.0f, theme.bg);
        ui.renderer().strokeRect(field, withAlpha(theme.ink, remoteModalBusy ? 60 : 120), 1.0f);
        if (remotePlaylistTitleInput.empty()) {
            ui.drawTextMidY(
                field.x + 12.0f,
                field.y + field.h * 0.5f,
                "Playlist name",
                theme.mute,
                14.0f
            );
        } else {
            ui.drawEllipsized(
                Rect{field.x + 12.0f, field.y + 10.0f, field.w - 24.0f, 20.0f},
                remotePlaylistTitleInput,
                remoteModalBusy ? theme.mute : theme.ink,
                14.0f
            );
        }
        if (!remoteModalBusy) {
            const float textWidth =
                std::min(ui.measureWidth(remotePlaylistTitleInput, 14.0f), field.w - 24.0f);
            ui.renderer().fillRect(
                Rect{field.x + 12.0f + textWidth + 2.0f, field.y + 10.0f, 1.5f, 20.0f},
                theme.ink
            );
        }
        if (!remoteModalError.empty()) {
            ui.drawEllipsized(
                Rect{panel.x + 20.0f, panel.y + 138.0f, panel.w - 40.0f, 18.0f},
                remoteModalError,
                theme.err,
                12.0f
            );
        } else if (!remoteEditEnabled) {
            ui.drawText(
                panel.x + 20.0f,
                panel.y + 138.0f,
                "Turn on Allow changes to YouTube Music to create it there.",
                theme.mute,
                12.0f
            );
        }

        const float buttonY = panel.bottom() - 52.0f;
        const float cancelWidth = 78.0f;
        const float localWidth = 84.0f;
        const float remoteWidth = 126.0f;
        const float cancelX = panel.right() - 20.0f - cancelWidth;
        const float remoteX = cancelX - 8.0f - remoteWidth;
        const float localX = remoteX - 8.0f - localWidth;
        const bool busy = remoteModalBusy;
        if (drawButton(
                Rect{cancelX, buttonY, cancelWidth, 34.0f},
                "Cancel",
                false,
                false,
                !busy,
                widgetId(kRemoteModalGroup, 0, 0)
            )) {
            closeRemoteModal();
            return;
        }
        if (drawButton(
                Rect{localX, buttonY, localWidth, 34.0f},
                "This PC",
                false,
                false,
                !busy,
                widgetId(kRemoteModalGroup, 0, 1)
            )) {
            createLocalPlaylistFromModal();
            return;
        }
        if (drawButton(
                Rect{remoteX, buttonY, remoteWidth, 34.0f},
                "YouTube Music",
                true,
                false,
                !busy,
                widgetId(kRemoteModalGroup, 0, 2)
            )) {
            submitCreateRemotePlaylist();
        }
        return;
    }

    if (remoteModal == RemoteModalKind::AddToPlaylist) {
        ui.drawText(panel.x + 20.0f, titleY, "Add to playlist", theme.ink, 20.0f, true);
        ui.drawEllipsized(
            Rect{panel.x + 20.0f, titleY + 28.0f, panel.w - 40.0f, 18.0f},
            remoteModalTrackTitle,
            theme.mute,
            13.0f
        );
        const Rect listArea{
            panel.x + 20.0f,
            panel.y + 76.0f,
            panel.w - 40.0f,
            std::max(46.0f, panel.h - 136.0f)
        };
        if (remotePlaylists.empty()) {
            ui.drawText(
                listArea.x,
                listArea.y + 8.0f,
                "No YouTube Music playlists yet.",
                theme.ink,
                14.0f,
                true
            );
            ui.drawText(
                listArea.x,
                listArea.y + 30.0f,
                "Create one with New first.",
                theme.mute,
                12.0f
            );
        } else {
            constexpr float rowHeight = 44.0f;
            const float totalHeight = static_cast<float>(remotePlaylists.size()) * rowHeight;
            const float maxScroll = std::max(0.0f, totalHeight - listArea.h);
            remoteModalScroll = std::clamp(remoteModalScroll, 0.0f, maxScroll);
            ui.renderer().setClip(listArea);
            const int64_t first =
                std::max<int64_t>(0, static_cast<int64_t>(remoteModalScroll / rowHeight));
            const int64_t last = std::min<int64_t>(
                static_cast<int64_t>(remotePlaylists.size()),
                static_cast<int64_t>(std::ceil((remoteModalScroll + listArea.h) / rowHeight))
            );
            for (int64_t index = first; index < last; ++index) {
                const auto& playlist = remotePlaylists[static_cast<size_t>(index)];
                const float rowY =
                    listArea.y + static_cast<float>(index) * rowHeight - remoteModalScroll;
                const Rect rowRect{listArea.x, rowY, listArea.w, rowHeight - 2.0f};
                const bool hovered =
                    !remoteModalBusy && rowRect.contains(ui.input.mouseX, ui.input.mouseY);
                ui.renderer().fillRoundedRect(
                    rowRect,
                    6.0f,
                    hovered ? mix(theme.panel, theme.ink, 0.1f) : withAlpha(theme.panel, 190)
                );
                ui.drawEllipsized(
                    Rect{rowRect.x + 12.0f, rowRect.y + 12.0f, rowRect.w - 24.0f, 18.0f},
                    playlist.title,
                    remoteModalBusy ? theme.mute : theme.ink,
                    14.0f,
                    true
                );
                const uint64_t rowId = widgetId(kRemoteModalGroup, 1, static_cast<uint32_t>(index));
                if (!remoteModalBusy && ui.buttonBehavior(rowId, rowRect)) {
                    addRemoteTrackToPlaylist(remoteModalTrackId, playlist.id, playlist.title);
                    return;
                }
                if (!remoteModalBusy) {
                    ui.drawFocusRing(rowId, rowRect);
                }
            }
            ui.renderer().clearClip();
        }

        const float buttonY = panel.bottom() - 52.0f;
        const Rect cancelRect{panel.right() - 20.0f - 78.0f, buttonY, 78.0f, 34.0f};
        if (drawButton(
                cancelRect,
                "Cancel",
                false,
                false,
                !remoteModalBusy,
                widgetId(kRemoteModalGroup, 0, 0)
            )) {
            closeRemoteModal();
            return;
        }
        if (!remoteModalError.empty()) {
            ui.drawEllipsized(
                Rect{panel.x + 20.0f, buttonY + 8.0f, cancelRect.x - panel.x - 32.0f, 18.0f},
                remoteModalError,
                theme.err,
                12.0f
            );
        } else if (remoteModalBusy) {
            ui.drawText(panel.x + 20.0f, buttonY + 10.0f, "Sending...", theme.mute, 12.0f);
        }
        return;
    }

    ui.drawText(panel.x + 20.0f, titleY, "Delete playlist?", theme.ink, 20.0f, true);
    ui.drawEllipsized(
        Rect{panel.x + 20.0f, panel.y + 52.0f, panel.w - 40.0f, 22.0f},
        remoteModalPlaylistTitle,
        theme.ink,
        15.0f,
        true
    );
    ui.drawText(
        panel.x + 20.0f,
        panel.y + 84.0f,
        "It will be removed from your YouTube Music account.",
        theme.mute,
        13.0f
    );
    if (!remoteModalError.empty()) {
        ui.drawEllipsized(
            Rect{panel.x + 20.0f, panel.y + 114.0f, panel.w - 40.0f, 18.0f},
            remoteModalError,
            theme.err,
            12.0f
        );
    }
    const float buttonY = panel.bottom() - 52.0f;
    const float deleteWidth = 82.0f;
    const float cancelWidth = 78.0f;
    const float deleteX = panel.right() - 20.0f - deleteWidth;
    const float cancelX = deleteX - 8.0f - cancelWidth;
    if (drawButton(
            Rect{cancelX, buttonY, cancelWidth, 34.0f},
            "Cancel",
            false,
            false,
            !remoteModalBusy,
            widgetId(kRemoteModalGroup, 0, 0)
        )) {
        closeRemoteModal();
        return;
    }
    if (drawButton(
            Rect{deleteX, buttonY, deleteWidth, 34.0f},
            remoteModalBusy ? "Deleting..." : "Delete",
            false,
            true,
            !remoteModalBusy,
            widgetId(kRemoteModalGroup, 0, 3)
        )) {
        submitDeleteRemotePlaylist();
    }
}

#endif

}
