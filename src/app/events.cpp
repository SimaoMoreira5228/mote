#include "app/mod.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mote {

namespace {

void trimUtf8Tail(std::string& text) {
    while (!text.empty() && (static_cast<uint8_t>(text.back()) & 0xC0) == 0x80) {
        text.pop_back();
    }
    if (!text.empty()) {
        text.pop_back();
    }
}

void trimIncompleteUtf8Tail(std::string& text) {
    if (text.empty()) {
        return;
    }
    size_t start = text.size();
    size_t continuation = 0;
    while (start > 0 && continuation < 3 &&
           (static_cast<uint8_t>(text[start - 1]) & 0xC0) == 0x80) {
        --start;
        ++continuation;
    }
    if (start == 0) {
        return;
    }
    const auto lead = static_cast<uint8_t>(text[start - 1]);
    size_t expected = 1;
    if ((lead & 0xE0) == 0xC0) {
        expected = 2;
    } else if ((lead & 0xF0) == 0xE0) {
        expected = 3;
    } else if ((lead & 0xF8) == 0xF0) {
        expected = 4;
    }
    if (expected > 1 && expected > continuation + 1) {
        text.resize(start - 1);
    }
}

void appendLimitedUtf8(std::string& target, const std::string& addition, size_t limit) {
    for (const auto character : addition) {
        if (target.size() >= limit) {
            break;
        }
        target.push_back(character);
    }
    while (target.size() > limit) {
        trimUtf8Tail(target);
    }
    trimIncompleteUtf8Tail(target);
}

void appendPastedText(std::string& target, const std::string& addition, size_t limit) {
    for (const auto character : addition) {
        if (target.size() >= limit) {
            break;
        }
        const auto value = static_cast<uint8_t>(character);
        if (value < 0x20 || value == 0x7F) {
            if (character == '\n' || character == '\r' || character == '\t') {
                target.push_back(' ');
            }
            continue;
        }
        target.push_back(character);
    }
    while (target.size() > limit) {
        trimUtf8Tail(target);
    }
    trimIncompleteUtf8Tail(target);
}

}

void App::handleTextInput(const std::string& inputText) {
    if (inputText.empty()) {
        return;
    }
#if defined(MOTE_HAVE_CURL)
    if (remoteModal == RemoteModalKind::CreatePlaylist) {
        if (!remoteModalBusy) {
            appendLimitedUtf8(remotePlaylistTitleInput, inputText, 200);
            remoteModalError.clear();
            dirty = true;
        }
        return;
    }
    if (remoteModal != RemoteModalKind::None) {
        return;
    }
#endif
    if (settingsField == SettingsTextField::Folder) {
        appendLimitedUtf8(folderInput, inputText, 512);
        dirty = true;
        return;
    }
    if (settingsField == SettingsTextField::DownloadFolder) {
        appendLimitedUtf8(downloadFolderInput, inputText, 512);
        dirty = true;
        return;
    }
#if defined(MOTE_HAVE_CURL)
    if (settingsField == SettingsTextField::ClientId) {
        appendLimitedUtf8(oauthClientId, inputText, 256);
        dirty = true;
        return;
    }
    if (settingsField == SettingsTextField::ClientSecret) {
        appendLimitedUtf8(oauthClientSecret, inputText, 256);
        dirty = true;
        return;
    }
#endif
    if (view == View::Search && searchFocused) {
        appendLimitedUtf8(searchQuery, inputText, 128);
        rebuildSearchQuery();
    }
}

void App::updateTextInputState() {
    bool wantTextInput = !minimized && (searchFocused || settingsField != SettingsTextField::None);
#if defined(MOTE_HAVE_CURL)
    if (remoteModal == RemoteModalKind::CreatePlaylist) {
        wantTextInput = !minimized;
    }
#endif
    if (wantTextInput == textInputActive) {
        return;
    }
    ui.renderer().setTextInput(wantTextInput);
    textInputActive = wantTextInput;
}

void App::handleMouseWheel(float wheelY) {
    if (minimized || wheelY == 0.0f) {
        return;
    }
#if defined(MOTE_HAVE_CURL)
    if (remoteModal == RemoteModalKind::AddToPlaylist) {
        remoteModalScroll = std::max(0.0f, remoteModalScroll - wheelY * 48.0f);
        dirty = true;
        return;
    }
    if (remoteModal != RemoteModalKind::None) {
        return;
    }
    if (lyricsOpen) {
        lyricsScroll = std::max(0.0f, lyricsScroll - wheelY * 48.0f);
        dirty = true;
        return;
    }
#endif
    contentScroll -= wheelY * 48.0f;
    if (contentScroll < 0.0f) {
        contentScroll = 0.0f;
    }
    dirty = true;
}

__unsafe void App::handleKeyDown(const SDL_Event* eventPtr) {
    const SDL_Event& event = *eventPtr;
    const auto key = event.key.key;
    const auto modifiers = event.key.mod;
    ui.input.shift = (modifiers & SDL_KMOD_SHIFT) != 0;
    const bool pasteShortcut = (modifiers & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0 && key == SDLK_V;
    const auto pasteInto = [this](std::string& target, size_t limit) {
        appendPastedText(target, ui.renderer().clipboardText(), limit);
        dirty = true;
    };

#if defined(MOTE_HAVE_CURL)
    if (remoteModal != RemoteModalKind::None) {
        if (key == SDLK_ESCAPE) {
            if (!remoteModalBusy) {
                closeRemoteModal();
            }
            return;
        }
        if (remoteModal == RemoteModalKind::CreatePlaylist) {
            if (pasteShortcut && !remoteModalBusy) {
                pasteInto(remotePlaylistTitleInput, 200);
                remoteModalError.clear();
                return;
            }
            if ((key == SDLK_RETURN || key == SDLK_KP_ENTER) && !remoteModalBusy) {
                submitRemoteModal();
                return;
            }
            if (key == SDLK_BACKSPACE && !remoteModalBusy) {
                trimUtf8Tail(remotePlaylistTitleInput);
                remoteModalError.clear();
                dirty = true;
                return;
            }
        }
        if (remoteModal == RemoteModalKind::DeletePlaylist &&
            (key == SDLK_RETURN || key == SDLK_KP_ENTER) && !remoteModalBusy) {
            submitRemoteModal();
            return;
        }
        return;
    }
    if (lyricsOpen && key == SDLK_ESCAPE) {
        lyricsOpen = false;
        lyricsScroll = 0.0f;
        dirty = true;
        return;
    }
#endif

    if (settingsField != SettingsTextField::None) {
        if (pasteShortcut) {
            if (settingsField == SettingsTextField::Folder) {
                pasteInto(folderInput, 512);
            } else if (settingsField == SettingsTextField::DownloadFolder) {
                pasteInto(downloadFolderInput, 512);
            }
#if defined(MOTE_HAVE_CURL)
            else if (settingsField == SettingsTextField::ClientId) {
                pasteInto(oauthClientId, 256);
            } else if (settingsField == SettingsTextField::ClientSecret) {
                pasteInto(oauthClientSecret, 256);
            }
#endif
            return;
        }
        if (key == SDLK_ESCAPE) {
            const auto previous = settingsField;
            settingsField = SettingsTextField::None;
            if (previous == SettingsTextField::Folder) {
                folderInput.clear();
            } else if (previous == SettingsTextField::DownloadFolder) {
                downloadFolderInput = downloadFolder;
            }
            dirty = true;
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (settingsField == SettingsTextField::Folder) {
                const auto path = folderInput;
                settingsField = SettingsTextField::None;
                folderInput.clear();
                addFolderAndScan(path);
            } else if (settingsField == SettingsTextField::DownloadFolder) {
                applyDownloadFolder();
            } else if (settingsField == SettingsTextField::ClientId) {
                settingsField = SettingsTextField::ClientSecret;
                dirty = true;
            } else {
                settingsField = SettingsTextField::None;
                dirty = true;
#if defined(MOTE_HAVE_CURL)
                if (view == View::Settings) {
                    startOAuthSignIn();
                }
#endif
            }
        } else if (key == SDLK_BACKSPACE) {
            if (settingsField == SettingsTextField::Folder) {
                trimUtf8Tail(folderInput);
            } else if (settingsField == SettingsTextField::DownloadFolder) {
                trimUtf8Tail(downloadFolderInput);
            }
#if defined(MOTE_HAVE_CURL)
            else if (settingsField == SettingsTextField::ClientId) {
                trimUtf8Tail(oauthClientId);
            } else if (settingsField == SettingsTextField::ClientSecret) {
                trimUtf8Tail(oauthClientSecret);
            }
#endif
            dirty = true;
        }
        return;
    }

    if ((modifiers & SDL_KMOD_CTRL) != 0 && key == SDLK_F) {
        setView(View::Search);
        searchFocused = true;
        ui.focusId = 0;
        ui.focusVisible = false;
        dirty = true;
        return;
    }

    if (key == SDLK_ESCAPE) {
        if (view == View::Search && searchFocused) {
            searchFocused = false;
        } else if (view == View::AlbumDetail) {
            setView(View::Albums);
        } else if (view == View::ArtistDetail) {
            setView(View::Artists);
        } else if (view == View::PlaylistDetail) {
            setView(View::Songs);
        } else if (view == View::NowPlaying || view == View::Settings) {
            setView(View::Songs);
        } else {
            ui.focusId = 0;
            ui.focusVisible = false;
        }
        dirty = true;
        return;
    }

    if (key == SDLK_TAB) {
        ui.input.tabPressed = true;
        dirty = true;
        return;
    }

    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
        ui.input.enterPressed = true;
        if (ui.focusId == 0 && isTrackListView() && viewTotal > 0 && selectedIndex >= 0 &&
            selectedIndex < viewTotal) {
            const auto query = activeQuery;
            playQueryRow(query, selectedIndex, viewTotal);
        }
        dirty = true;
        return;
    }

    if (view == View::Search && searchFocused) {
        if (pasteShortcut) {
            pasteInto(searchQuery, 128);
            rebuildSearchQuery();
            return;
        }
        if (key == SDLK_BACKSPACE) {
            trimUtf8Tail(searchQuery);
            rebuildSearchQuery();
        } else if (key == SDLK_UP && isTrackListView() && viewTotal > 0) {
            selectedIndex = std::max<int64_t>(0, selectedIndex - 1);
            ui.focusId = 0;
            ui.focusVisible = false;
            ensureSelectionVisible();
            dirty = true;
        } else if (key == SDLK_DOWN && isTrackListView() && viewTotal > 0) {
            selectedIndex = std::min<int64_t>(viewTotal - 1, selectedIndex + 1);
            ui.focusId = 0;
            ui.focusVisible = false;
            ensureSelectionVisible();
            dirty = true;
        }
        return;
    }

    if (key == SDLK_SPACE) {
        togglePlayPause();
        return;
    }
    if (key == SDLK_LEFT) {
        seekRelative(-5000);
        return;
    }
    if (key == SDLK_RIGHT) {
        seekRelative(5000);
        return;
    }

    if (key == SDLK_UP || key == SDLK_DOWN || key == SDLK_HOME || key == SDLK_END) {
        if (isTrackListView() && viewTotal > 0) {
            if (key == SDLK_UP) {
                selectedIndex = std::max<int64_t>(0, selectedIndex - 1);
            } else if (key == SDLK_DOWN) {
                selectedIndex = std::min<int64_t>(viewTotal - 1, selectedIndex + 1);
            } else if (key == SDLK_HOME) {
                selectedIndex = 0;
            } else {
                selectedIndex = viewTotal - 1;
            }
            ui.focusId = 0;
            ui.focusVisible = false;
            ensureSelectionVisible();
            dirty = true;
        }
        return;
    }

    if (key == SDLK_PAGEUP || key == SDLK_PAGEDOWN) {
        if (isTrackListView() && viewTotal > 0) {
            const float page = trackListBodyRect.h > 0.0f ? trackListBodyRect.h : 480.0f;
            const int64_t rowsPerPage = std::max<int64_t>(1, static_cast<int64_t>(page / 52.0f));
            if (key == SDLK_PAGEUP) {
                selectedIndex = std::max<int64_t>(0, selectedIndex - rowsPerPage);
                contentScroll = std::max(0.0f, contentScroll - page);
            } else {
                selectedIndex = std::min<int64_t>(viewTotal - 1, selectedIndex + rowsPerPage);
                contentScroll += page;
            }
            ensureSelectionVisible();
            dirty = true;
        }
        return;
    }

    if (key == SDLK_M) {
        muted = !muted;
        if (engine) {
            engine->setMuted(muted);
        }
        storeSetting("muted", muted ? "1" : "0");
        dirty = true;
        return;
    }
    if (key == SDLK_S) {
        toggleShuffle();
        return;
    }
    if (key == SDLK_R) {
        cycleRepeat();
        return;
    }
    if (key == SDLK_EQUALS || key == SDLK_KP_PLUS) {
        setVolumePercent(volumePercent + 5);
        return;
    }
    if (key == SDLK_MINUS || key == SDLK_KP_MINUS) {
        setVolumePercent(volumePercent - 5);
        return;
    }
    if (key == SDLK_L && currentItem.has_value() && library) {
#if defined(MOTE_HAVE_CURL)
        if (!currentRemoteId.empty()) {
            toggleRemoteLike(currentRemoteId, !currentRemoteLiked);
            return;
        }
#endif
        auto favorite = library->isFavorite(currentItem->trackId);
        if (favorite.has_value()) {
            toggleFavorite(currentItem->trackId, !*favorite);
        }
    }
}

__unsafe void App::processEvent(const SDL_Event* eventPtr) {
    const SDL_Event& event = *eventPtr;
    switch (event.type) {
    case SDL_EVENT_QUIT:
        running = false;
        break;
    case SDL_EVENT_KEY_DOWN:
        handleKeyDown(&event);
        break;
    case SDL_EVENT_TEXT_INPUT:
        handleTextInput(event.text.text);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        ui.input.mouseX = event.motion.x;
        ui.input.mouseY = event.motion.y;
        if (!minimized) {
            dirty = true;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) {
            ui.input.mouseX = event.button.x;
            ui.input.mouseY = event.button.y;
            ui.input.mouseDown = true;
            ui.input.mousePressed = true;
            dirty = true;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.button == SDL_BUTTON_LEFT) {
            ui.input.mouseDown = false;
            ui.input.mouseReleased = true;
            dirty = true;
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        handleMouseWheel(event.wheel.y);
        break;
    default:
        break;
    }

    if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
        if (event.window.windowID != ui.renderer().windowId()) {
            return;
        }
        switch (event.type) {
        case SDL_EVENT_WINDOW_MINIMIZED:
            minimized = true;
            dirty = false;
            releaseVisualResources();
            ui.renderer().suspend();
            break;
        case SDL_EVENT_WINDOW_RESTORED: {
            minimized = false;
            dirty = true;
            auto resumed = ui.renderer().resume();
            if (!resumed.has_value()) {
                std::fprintf(stderr, "mote: %s\n", resumed.error().message.c_str());
            }
            break;
        }
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            running = false;
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if (!minimized) {
                dirty = true;
            }
            break;
        default:
            break;
        }
    }
}

void App::releaseVisualResources() {
    artworkCache.release();
    ui.textRenderer().destroy();
    textReady = false;
}

void App::ensureTextReady() {
    if (textReady) {
        return;
    }
    const auto rendererHandle = ui.renderer().rendererHandle();
    auto result = ui.textRenderer().create(rendererHandle, fontPath);
    if (!result.has_value()) {
        std::fprintf(stderr, "mote: text renderer fallback: %s\n", result.error().message.c_str());
    }
    textReady = true;
}

}
