#include "app/app.hpp"
#include "library/library.hpp"
#include "media/scanner.hpp"
#include "test_framework.hpp"
#include "ui/renderer.hpp"

#include <SDL3/SDL.h>
#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

using namespace mote;

namespace {

std::string appTempDir() {
    const auto path = std::filesystem::temp_directory_path() / "mote-app-integration";
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path, error);
    return path.string();
}

int64_t scalarQuery(const std::string& dbPath, const std::string& sql) {
    auto opened = Library::open(dbPath);
    if (!opened.has_value()) {
        return -1;
    }
    Statement statement(opened->database(), sql);
    if (!statement.valid() || statement.step() != SQLITE_ROW) {
        return -1;
    }
    return statement.columnInt(0);
}

}

MOTE_TEST(app_scans_plays_and_persists_state) {
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_RENDER_DRIVER", "software", 1);
    const auto dir = appTempDir();
    const auto dbPath = dir + "/library.db";
    const auto fixtures = std::string(MOTE_FIXTURE_DIR);
    {
        auto opened = Library::open(dbPath);
        MOTE_REQUIRE(opened.has_value());
        MOTE_REQUIRE(opened->addScanFolder(fixtures).has_value());
        std::atomic<bool> cancel = false;
        const auto scanned = runLibraryScan(dbPath, cancel, nullptr);
        MOTE_REQUIRE(scanned.error.empty());
        MOTE_CHECK_EQ(scanned.added, int64_t(5));
    }

    {
        AppOptions options;
        options.dataDirectory = dir;
        options.nullAudio = true;
        options.enableMpris = false;
        options.rendererDriver = "software";
        options.exitAfterMs = 650;
        App app(std::move(options));
        auto initialized = app.initialize();
        MOTE_REQUIRE(initialized.has_value());

        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.x = 1202.0f;
        event.motion.y = 46.0f;
        SDL_PushEvent(&event);
        event = SDL_Event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = 1;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = true;
        event.button.x = 1202.0f;
        event.button.y = 46.0f;
        SDL_PushEvent(&event);
        event = SDL_Event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.windowID = 1;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = false;
        event.button.x = 1202.0f;
        event.button.y = 46.0f;
        SDL_PushEvent(&event);

        const int exitCode = app.run();
        MOTE_CHECK_EQ(exitCode, 0);
    }

    MOTE_CHECK_EQ(scalarQuery(dbPath, "SELECT COUNT(*) FROM queue_items;"), int64_t(5));
    MOTE_CHECK_EQ(scalarQuery(dbPath, "SELECT COUNT(*) FROM history;"), int64_t(1));
    const auto listened =
        scalarQuery(dbPath, "SELECT listened_ms FROM history ORDER BY id DESC LIMIT 1;");
    MOTE_CHECK(listened >= 250);
    MOTE_CHECK(listened <= 800);
    const auto savedPosition = scalarQuery(
        dbPath,
        "SELECT CAST(value AS INTEGER) FROM settings WHERE key = 'position_ms';"
    );
    MOTE_CHECK(savedPosition >= 250);
    const auto savedIndex = scalarQuery(
        dbPath,
        "SELECT CAST(value AS INTEGER) FROM settings WHERE key = 'queue_index';"
    );
    MOTE_CHECK_EQ(savedIndex, int64_t(0));

    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

MOTE_TEST(app_scans_added_folder_on_startup) {
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_RENDER_DRIVER", "software", 1);
    const auto dir = appTempDir();
    const auto dbPath = dir + "/library.db";
    const auto fixtures = std::string(MOTE_FIXTURE_DIR);

    AppOptions options;
    options.dataDirectory = dir;
    options.nullAudio = true;
    options.enableMpris = false;
    options.rendererDriver = "software";
    options.exitAfterMs = 120;
    options.addFolders.push_back(fixtures);
    App app(std::move(options));
    auto initialized = app.initialize();
    MOTE_REQUIRE(initialized.has_value());

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    auto tracks = int64_t(0);
    while (std::chrono::steady_clock::now() < deadline) {
        tracks = scalarQuery(dbPath, "SELECT COUNT(*) FROM tracks;");
        if (tracks == 5) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    MOTE_CHECK_EQ(tracks, int64_t(5));

    MOTE_CHECK_EQ(app.run(), 0);

    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

MOTE_TEST(renderer_software_suspends_and_resumes) {
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_RENDER_DRIVER", "software", 1);
    Renderer renderer;
    RendererOptions options;
    options.width = 320;
    options.height = 200;
    options.hidden = true;
    options.requestedDriver = "software";
    auto created = renderer.create(options);
    MOTE_REQUIRE(created.has_value());
    MOTE_REQUIRE(renderer.rendererHandle() != 0);

    renderer.suspend();
    MOTE_CHECK(renderer.rendererHandle() == 0);

    auto resumed = renderer.resume();
    MOTE_REQUIRE(resumed.has_value());
    MOTE_REQUIRE(renderer.rendererHandle() != 0);
    renderer.beginFrame(Color{0, 0, 0, 255});
    renderer.present();
    renderer.destroy();
}

MOTE_TEST(ui_clipped_buttons_ignore_outside_clicks) {
    Ui ui;
    Renderer& renderer = ui.renderer();
    renderer.setClip(Rect{0.0f, 0.0f, 100.0f, 100.0f});
    ui.input.mousePressed = true;
    ui.input.mouseX = 50.0f;
    ui.input.mouseY = 150.0f;
    MOTE_CHECK(!ui.buttonBehavior(1, Rect{0.0f, 120.0f, 200.0f, 100.0f}));
    ui.input.mouseX = 50.0f;
    ui.input.mouseY = 50.0f;
    MOTE_CHECK(ui.buttonBehavior(1, Rect{0.0f, 0.0f, 100.0f, 100.0f}));
    renderer.clearClip();
    ui.input.mouseX = 50.0f;
    ui.input.mouseY = 150.0f;
    MOTE_CHECK(ui.buttonBehavior(1, Rect{0.0f, 120.0f, 200.0f, 100.0f}));
}
