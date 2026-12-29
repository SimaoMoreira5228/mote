#include "ui/renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace mote {

namespace {

// SDL is an external C library boundary not annotated for Safe C++.
__unsafe std::string sdlError() {
    const auto* error = SDL_GetError();
    return error != nullptr ? error : "unknown SDL error";
}

__unsafe void sdlSetHintValue(const char* name, const char* value) {
    SDL_SetHint(name, value);
}

__unsafe bool sdlInitialize() {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        return false;
    }
    SDL_SetAppMetadata("Mote", MOTE_VERSION, "org.mote.Mote");
    return true;
}

__unsafe void sdlShutdown() {
    SDL_Quit();
}

__unsafe std::intptr_t
sdlCreateWindowHandle(const std::string& title, int width, int height, bool hidden) {
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
    if (hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }
    return reinterpret_cast<std::intptr_t>(SDL_CreateWindow(title.c_str(), width, height, flags));
}

__unsafe void sdlDestroyWindowHandle(std::intptr_t window) {
    if (window != 0) {
        SDL_DestroyWindow(reinterpret_cast<SDL_Window*>(window));
    }
}

__unsafe SDL_WindowID sdlWindowIdentifier(std::intptr_t window) {
    return window != 0 ? SDL_GetWindowID(reinterpret_cast<SDL_Window*>(window)) : 0;
}

__unsafe std::intptr_t sdlCreateRendererHandle(std::intptr_t window) {
    return reinterpret_cast<std::intptr_t>(
        SDL_CreateRenderer(reinterpret_cast<SDL_Window*>(window), nullptr)
    );
}

__unsafe void sdlDestroyRendererHandle(std::intptr_t renderer) {
    if (renderer != 0) {
        SDL_DestroyRenderer(reinterpret_cast<SDL_Renderer*>(renderer));
    }
}

__unsafe std::string sdlRendererName(std::intptr_t renderer) {
    const auto* name =
        renderer != 0 ? SDL_GetRendererName(reinterpret_cast<SDL_Renderer*>(renderer)) : nullptr;
    return name != nullptr ? name : "";
}

__unsafe void sdlConfigureRenderer(std::intptr_t renderer) {
    if (renderer == 0) {
        return;
    }
    auto* sdl = reinterpret_cast<SDL_Renderer*>(renderer);
    SDL_SetRenderVSync(sdl, 0);
    SDL_SetRenderDrawBlendMode(sdl, SDL_BLENDMODE_BLEND);
}

__unsafe void sdlWindowSize(std::intptr_t window, int& pixelWidth, int& pixelHeight) {
    if (window == 0) {
        return;
    }
    auto* handle = reinterpret_cast<SDL_Window*>(window);
    SDL_GetWindowSizeInPixels(handle, &pixelWidth, &pixelHeight);
    if (pixelWidth <= 0 || pixelHeight <= 0) {
        SDL_GetWindowSize(handle, &pixelWidth, &pixelHeight);
    }
}

__unsafe void sdlSetDrawColorValue(std::intptr_t renderer, Color color) {
    if (renderer != 0) {
        SDL_SetRenderDrawColor(
            reinterpret_cast<SDL_Renderer*>(renderer),
            color.r,
            color.g,
            color.b,
            color.a
        );
    }
}

__unsafe void sdlClear(std::intptr_t renderer) {
    if (renderer != 0) {
        SDL_RenderClear(reinterpret_cast<SDL_Renderer*>(renderer));
    }
}

__unsafe void sdlPresentFrame(std::intptr_t renderer) {
    if (renderer != 0) {
        SDL_RenderPresent(reinterpret_cast<SDL_Renderer*>(renderer));
    }
}

__unsafe bool sdlSaveScreenshot(std::intptr_t renderer, const std::string& path) {
    if (renderer == 0) {
        return false;
    }
    auto* sdl = reinterpret_cast<SDL_Renderer*>(renderer);
    SDL_Surface* surface = SDL_RenderReadPixels(sdl, nullptr);
    if (surface == nullptr) {
        return false;
    }
    SDL_Surface* converted = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(surface);
    if (converted == nullptr) {
        return false;
    }
    const bool saved = SDL_SaveBMP(converted, path.c_str());
    SDL_DestroySurface(converted);
    return saved;
}

__unsafe void sdlSetClipRect(std::intptr_t renderer, float x, float y, float width, float height) {
    if (renderer == 0) {
        return;
    }
    SDL_Rect clip{
        static_cast<int>(std::floor(x)),
        static_cast<int>(std::floor(y)),
        static_cast<int>(std::ceil(width)),
        static_cast<int>(std::ceil(height)),
    };
    SDL_SetRenderClipRect(reinterpret_cast<SDL_Renderer*>(renderer), &clip);
}

__unsafe void sdlClearClipRect(std::intptr_t renderer) {
    if (renderer != 0) {
        SDL_SetRenderClipRect(reinterpret_cast<SDL_Renderer*>(renderer), nullptr);
    }
}

__unsafe void sdlRenderFillRectangle(
    std::intptr_t renderer,
    float x,
    float y,
    float width,
    float height,
    Color color
) {
    if (renderer == 0) {
        return;
    }
    auto* sdl = reinterpret_cast<SDL_Renderer*>(renderer);
    SDL_SetRenderDrawColor(sdl, color.r, color.g, color.b, color.a);
    const SDL_FRect area{x, y, width, height};
    SDL_RenderFillRect(sdl, &area);
}

__unsafe void sdlRenderTriangle(std::intptr_t renderer, Point a, Point b, Point c, Color color) {
    if (renderer == 0) {
        return;
    }
    const SDL_Vertex vertices[3] = {
        SDL_Vertex{
            SDL_FPoint{a.x, a.y},
            SDL_FColor{color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f},
            SDL_FPoint{0.0f, 0.0f}
        },
        SDL_Vertex{
            SDL_FPoint{b.x, b.y},
            SDL_FColor{color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f},
            SDL_FPoint{0.0f, 0.0f}
        },
        SDL_Vertex{
            SDL_FPoint{c.x, c.y},
            SDL_FColor{color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f},
            SDL_FPoint{0.0f, 0.0f}
        },
    };
    const int indices[3] = {0, 1, 2};
    SDL_RenderGeometry(reinterpret_cast<SDL_Renderer*>(renderer), nullptr, vertices, 3, indices, 3);
}

__unsafe void
sdlRenderLine(std::intptr_t renderer, Point a, Point b, Color color, float thickness) {
    if (renderer == 0) {
        return;
    }
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (length <= 0.001f || thickness <= 0.0f) {
        return;
    }
    const float nx = -dy / length * thickness * 0.5f;
    const float ny = dx / length * thickness * 0.5f;
    const SDL_FColor shaded{
        color.r / 255.0f,
        color.g / 255.0f,
        color.b / 255.0f,
        color.a / 255.0f,
    };
    const SDL_Vertex vertices[4] = {
        SDL_Vertex{SDL_FPoint{a.x + nx, a.y + ny}, shaded, SDL_FPoint{0.0f, 0.0f}},
        SDL_Vertex{SDL_FPoint{a.x - nx, a.y - ny}, shaded, SDL_FPoint{0.0f, 0.0f}},
        SDL_Vertex{SDL_FPoint{b.x + nx, b.y + ny}, shaded, SDL_FPoint{0.0f, 0.0f}},
        SDL_Vertex{SDL_FPoint{b.x - nx, b.y - ny}, shaded, SDL_FPoint{0.0f, 0.0f}},
    };
    const int indices[6] = {0, 1, 2, 1, 3, 2};
    SDL_RenderGeometry(reinterpret_cast<SDL_Renderer*>(renderer), nullptr, vertices, 4, indices, 6);
}

__unsafe std::string sdlReadClipboard() {
    char* raw = SDL_GetClipboardText();
    if (raw == nullptr) {
        return {};
    }
    const auto length = SDL_strnlen(raw, 16384);
    std::string result(raw, length);
    SDL_free(raw);
    return result;
}

__unsafe void sdlSetWindowInput(std::intptr_t window, bool enabled) {
    if (window == 0) {
        return;
    }
    auto* handle = reinterpret_cast<SDL_Window*>(window);
    if (enabled) {
        SDL_StartTextInput(handle);
    } else {
        SDL_StopTextInput(handle);
    }
}

__unsafe void sdlRestoreAndRaise(std::intptr_t window) {
    if (window == 0) {
        return;
    }
    auto* handle = reinterpret_cast<SDL_Window*>(window);
    SDL_RestoreWindow(handle);
    SDL_RaiseWindow(handle);
}

}

Renderer::~Renderer() {
    destroy();
}

Outcome<void> Renderer::create(const RendererOptions& options) {
    destroy();

    requestedDriver =
        options.requestedDriver.empty() ? std::string("software") : options.requestedDriver;
    sdlSetHintValue(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
    if (!sdlInitialize()) {
        return failure("SDL video initialization failed: " + sdlError());
    }
    sdlInitialized = true;

    sdlWindow = sdlCreateWindowHandle("Mote", options.width, options.height, options.hidden);
    if (sdlWindow == 0) {
        const auto message = std::string("failed to create window: ") + sdlError();
        destroy();
        return failure(message);
    }

    id = sdlWindowIdentifier(sdlWindow);
    auto rendererResult = createSdlRenderer();
    if (!rendererResult.has_value()) {
        destroy();
        return rendererResult;
    }
    return {};
}

Outcome<void> Renderer::createSdlRenderer() {
    if (requestedDriver != "auto") {
        sdlSetHintValue(SDL_HINT_RENDER_DRIVER, requestedDriver.c_str());
    } else {
        sdlSetHintValue(SDL_HINT_RENDER_DRIVER, "");
    }

    sdl = sdlCreateRendererHandle(sdlWindow);
    if (sdl == 0 && requestedDriver != "auto") {
        const auto firstAttemptError = sdlError();
        sdlSetHintValue(SDL_HINT_RENDER_DRIVER, "software");
        sdl = sdlCreateRendererHandle(sdlWindow);
        if (sdl != 0) {
            fallbackMessage = "renderer '" + requestedDriver + "' unavailable (" +
                firstAttemptError + "); using " + sdlRendererName(sdl);
            std::fprintf(stderr, "mote: %s\n", fallbackMessage.c_str());
        }
    }

    if (sdl == 0) {
        return failure("failed to create renderer: " + sdlError());
    }

    selectedDriver = sdlRendererName(sdl);
    sdlConfigureRenderer(sdl);
    updateSize();
    return {};
}

void Renderer::suspend() {
    if (sdl == 0 || suspended || selectedDriver != "software") {
        return;
    }
    sdlDestroyRendererHandle(sdl);
    sdl = 0;
    suspended = true;
}

Outcome<void> Renderer::resume() {
    if (!suspended) {
        return {};
    }
    auto result = createSdlRenderer();
    if (!result.has_value()) {
        return result;
    }
    suspended = false;
    return {};
}

void Renderer::destroy() {
    sdlDestroyRendererHandle(sdl);
    sdl = 0;
    sdlDestroyWindowHandle(sdlWindow);
    sdlWindow = 0;
    if (sdlInitialized) {
        sdlShutdown();
        sdlInitialized = false;
    }
    requestedDriver.clear();
    selectedDriver.clear();
    fallbackMessage.clear();
    suspended = false;
    pixelWidth = 0;
    pixelHeight = 0;
}

std::intptr_t Renderer::windowHandle() const {
    return sdlWindow;
}

std::intptr_t Renderer::rendererHandle() const {
    return sdl;
}

SDL_WindowID Renderer::windowId() const {
    return id;
}

int Renderer::width() const {
    return pixelWidth;
}

int Renderer::height() const {
    return pixelHeight;
}

const std::string& Renderer::driverName() const {
    return selectedDriver;
}

const std::string& Renderer::fallbackNotice() const {
    return fallbackMessage;
}

void Renderer::restoreAndRaise() const {
    sdlRestoreAndRaise(sdlWindow);
}

void Renderer::setTextInput(bool enabled) const {
    sdlSetWindowInput(sdlWindow, enabled);
}

std::string Renderer::clipboardText() const {
    if (!sdlInitialized) {
        return {};
    }
    return sdlReadClipboard();
}

void Renderer::updateSize() {
    if (sdlWindow == 0) {
        return;
    }
    int width = 0;
    int height = 0;
    sdlWindowSize(sdlWindow, width, height);
    pixelWidth = width;
    pixelHeight = height;
}

void Renderer::setDrawColor(Color color) {
    sdlSetDrawColorValue(sdl, color);
}

void Renderer::beginFrame(Color background) {
    updateSize();
    setDrawColor(background);
    sdlClear(sdl);
}

void Renderer::present() {
    sdlPresentFrame(sdl);
}

bool Renderer::saveScreenshot(const std::string& path) {
    return sdlSaveScreenshot(sdl, path);
}

void Renderer::setClip(Rect rect) {
    clipActive = true;
    clipRect = rect;
    sdlSetClipRect(sdl, rect.x, rect.y, rect.w, rect.h);
}

void Renderer::clearClip() {
    clipActive = false;
    sdlClearClipRect(sdl);
}

bool Renderer::clipContains(float x, float y) const {
    return !clipActive || clipRect.contains(x, y);
}

void Renderer::fillRect(Rect rect, Color color) {
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    sdlRenderFillRectangle(sdl, rect.x, rect.y, rect.w, rect.h, color);
}

void Renderer::strokeRect(Rect rect, Color color, float thickness) {
    fillRect(Rect{rect.x, rect.y, rect.w, thickness}, color);
    fillRect(Rect{rect.x, rect.bottom() - thickness, rect.w, thickness}, color);
    fillRect(Rect{rect.x, rect.y, thickness, rect.h}, color);
    fillRect(Rect{rect.right() - thickness, rect.y, thickness, rect.h}, color);
}

void Renderer::drawCoverageRow(int minX, int y, int width, Color color) {
    int x = 0;
    while (x < width) {
        const float coverage = spanCoverage[static_cast<size_t>(x)];
        if (coverage >= 0.999f) {
            const int start = x;
            while (x < width && spanCoverage[static_cast<size_t>(x)] >= 0.999f) {
                ++x;
            }
            sdlRenderFillRectangle(
                sdl,
                static_cast<float>(minX + start),
                static_cast<float>(y),
                static_cast<float>(x - start),
                1.0f,
                color
            );
            continue;
        }
        if (coverage > 0.001f) {
            const auto alpha = static_cast<uint8_t>(std::clamp(
                static_cast<int>(std::lround(static_cast<float>(color.a) * coverage)),
                0,
                255
            ));
            if (alpha > 0) {
                sdlRenderFillRectangle(
                    sdl,
                    static_cast<float>(minX + x),
                    static_cast<float>(y),
                    1.0f,
                    1.0f,
                    withAlpha(color, alpha)
                );
            }
        }
        ++x;
    }
}

void Renderer::fillRoundedRect(Rect rect, float radius, Color color) {
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    const float r = std::min({radius, rect.w * 0.5f, rect.h * 0.5f});
    const float x0 = rect.x;
    const float y0 = rect.y;
    const float x1 = rect.right();
    const float y1 = rect.bottom();
    const int minX = static_cast<int>(std::floor(x0));
    const int maxX = static_cast<int>(std::ceil(x1));
    const int minY = static_cast<int>(std::floor(y0));
    const int maxY = static_cast<int>(std::ceil(y1));
    const int width = maxX - minX;
    if (width <= 0) {
        return;
    }
    spanCoverage.resize(static_cast<size_t>(width));
    for (int y = minY; y < maxY; ++y) {
        std::fill(spanCoverage.begin(), spanCoverage.end(), 0.0f);
        for (int sample = 0; sample < 4; ++sample) {
            const float sy = static_cast<float>(y) + (static_cast<float>(sample) + 0.5f) * 0.25f;
            if (sy < y0 || sy > y1) {
                continue;
            }
            float inset = 0.0f;
            if (r > 0.0f && sy < y0 + r) {
                const float dy = y0 + r - sy;
                inset = r - std::sqrt(std::max(0.0f, r * r - dy * dy));
            } else if (r > 0.0f && sy > y1 - r) {
                const float dy = sy - (y1 - r);
                inset = r - std::sqrt(std::max(0.0f, r * r - dy * dy));
            }
            const float left = std::max(x0 + inset, static_cast<float>(minX));
            const float right = std::min(x1 - inset, static_cast<float>(maxX));
            if (right <= left) {
                continue;
            }
            const int first = std::clamp(static_cast<int>(std::floor(left)), minX, maxX - 1);
            const int last = std::clamp(static_cast<int>(std::ceil(right)) - 1, minX, maxX - 1);
            if (first == last) {
                spanCoverage[static_cast<size_t>(first - minX)] += (right - left) * 0.25f;
                continue;
            }
            spanCoverage[static_cast<size_t>(first - minX)] +=
                (static_cast<float>(first + 1) - left) * 0.25f;
            for (int x = first + 1; x < last; ++x) {
                spanCoverage[static_cast<size_t>(x - minX)] += 0.25f;
            }
            spanCoverage[static_cast<size_t>(last - minX)] +=
                (right - static_cast<float>(last)) * 0.25f;
        }
        drawCoverageRow(minX, y, width, color);
    }
}

void Renderer::fillCircle(Rect bounds, Color color) {
    const float radius = std::min(bounds.w, bounds.h) * 0.5f;
    if (radius <= 0.0f) {
        return;
    }
    const float cx = bounds.x + bounds.w * 0.5f;
    const float cy = bounds.y + bounds.h * 0.5f;
    const int minX = static_cast<int>(std::floor(cx - radius));
    const int maxX = static_cast<int>(std::ceil(cx + radius));
    const int minY = static_cast<int>(std::floor(cy - radius));
    const int maxY = static_cast<int>(std::ceil(cy + radius));
    const int width = maxX - minX;
    if (width <= 0) {
        return;
    }
    spanCoverage.resize(static_cast<size_t>(width));
    for (int y = minY; y < maxY; ++y) {
        std::fill(spanCoverage.begin(), spanCoverage.end(), 0.0f);
        for (int sample = 0; sample < 4; ++sample) {
            const float sy = static_cast<float>(y) + (static_cast<float>(sample) + 0.5f) * 0.25f;
            const float dy = sy - cy;
            const float inside = radius * radius - dy * dy;
            if (inside <= 0.0f) {
                continue;
            }
            const float half = std::sqrt(inside);
            const float left = std::max(cx - half, static_cast<float>(minX));
            const float right = std::min(cx + half, static_cast<float>(maxX));
            if (right <= left) {
                continue;
            }
            const int first = std::clamp(static_cast<int>(std::floor(left)), minX, maxX - 1);
            const int last = std::clamp(static_cast<int>(std::ceil(right)) - 1, minX, maxX - 1);
            if (first == last) {
                spanCoverage[static_cast<size_t>(first - minX)] += (right - left) * 0.25f;
                continue;
            }
            spanCoverage[static_cast<size_t>(first - minX)] +=
                (static_cast<float>(first + 1) - left) * 0.25f;
            for (int x = first + 1; x < last; ++x) {
                spanCoverage[static_cast<size_t>(x - minX)] += 0.25f;
            }
            spanCoverage[static_cast<size_t>(last - minX)] +=
                (right - static_cast<float>(last)) * 0.25f;
        }
        drawCoverageRow(minX, y, width, color);
    }
}

void Renderer::fillTriangle(Point a, Point b, Point c, Color color) {
    sdlRenderTriangle(sdl, a, b, c, color);
}

void Renderer::drawLine(Point a, Point b, Color color, float thickness) {
    sdlRenderLine(sdl, a, b, color, thickness);
}

}
