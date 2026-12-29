#pragma once

#include "core/outcome.hpp"
#include "ui/theme.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mote {

struct RendererOptions {
    int width = 1280;
    int height = 720;
    std::string requestedDriver = "auto";
    bool hidden = false;
};

class Renderer {
  public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    Outcome<void> create(const RendererOptions& options);
    void destroy();
    void suspend();
    Outcome<void> resume();

    std::intptr_t windowHandle() const;
    std::intptr_t rendererHandle() const;
    SDL_WindowID windowId() const;
    int width() const;
    int height() const;
    const std::string& driverName() const;
    const std::string& fallbackNotice() const;

    void restoreAndRaise() const;
    void setTextInput(bool enabled) const;
    std::string clipboardText() const;

    void beginFrame(Color background);
    void present();
    bool saveScreenshot(const std::string& path);
    void setClip(Rect rect);
    void clearClip();
    bool clipContains(float x, float y) const;

    void fillRect(Rect rect, Color color);
    void strokeRect(Rect rect, Color color, float thickness = 1.0f);
    void fillRoundedRect(Rect rect, float radius, Color color);
    void fillCircle(Rect bounds, Color color);
    void fillTriangle(Point a, Point b, Point c, Color color);
    void drawLine(Point a, Point b, Color color, float thickness = 1.0f);

  private:
    std::intptr_t sdlWindow = 0;
    std::intptr_t sdl = 0;
    SDL_WindowID id = 0;
    int pixelWidth = 0;
    int pixelHeight = 0;
    std::vector<float> spanCoverage;
    std::string requestedDriver;
    std::string selectedDriver;
    std::string fallbackMessage;
    bool sdlInitialized = false;
    bool suspended = false;
    bool clipActive = false;
    Rect clipRect;

    Outcome<void> createSdlRenderer();
    void updateSize();
    void drawCoverageRow(int minX, int y, int width, Color color);
    void setDrawColor(Color color);
};

}
