#pragma once

#include "core/outcome.hpp"
#include "core/safe.hpp"
#include "ui/theme.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

class TextRenderer {
  public:
    TextRenderer();
    ~TextRenderer();

    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;
    TextRenderer(TextRenderer&&) = delete;
    TextRenderer& operator=(TextRenderer&&) = delete;

    Outcome<void> create(std::intptr_t renderer, const std::string& fontOverride);
    void destroy();

    void beginFrame();
    float measureWidth(std::string_view text, float pixelSize, bool bold = false);
    float lineHeight(float pixelSize) const;
    float ascent(float pixelSize) const;

    void drawText(
        float x,
        float y,
        std::string_view text,
        Color color,
        float pixelSize,
        bool bold = false
    );
    void drawEllipsized(
        Rect area,
        std::string_view text,
        Color color,
        float pixelSize,
        bool bold = false
    );

  private:
    struct Glyph {
        uint32_t codepoint = 0;
        int pixelSize = 0;
        bool bold = false;
        bool used = false;
        int atlasX = 0;
        int atlasY = 0;
        int width = 0;
        int height = 0;
        int xOffset = 0;
        int yOffset = 0;
        float advance = 0.0f;
    };

    static constexpr int kAtlasSize = 512;
    static constexpr int kBasePixelSize = 22;
    static constexpr int kGlyphTableSize = 1024;

    std::vector<uint8_t> fontData;
    std::intptr_t fontHandle = 0;
    std::intptr_t boldFontHandle = 0;
    std::intptr_t fallbackFontsHandle = 0;
    float baseScale = 0.0f;
    float boldBaseScale = 0.0f;
    float baseAscent = 0.0f;
    float baseDescent = 0.0f;
    float baseLineGap = 0.0f;
    std::intptr_t sdlHandle = 0;
    std::intptr_t atlasTextureHandle = 0;
    std::array<Glyph, kGlyphTableSize> glyphs;
    int shelfX = 1;
    int shelfY = 1;
    int shelfHeight = 0;
    bool atlasFull = false;
    bool fallback = false;

    size_t findGlyph(uint32_t codepoint, int pixelSize, bool bold) const;
    size_t rasterizeGlyph(uint32_t codepoint, int pixelSize, bool bold);
    struct SelectedFace {
        std::intptr_t info = 0;
        float baseScale = 0.0f;
    };
    SelectedFace selectFace(uint32_t codepoint, bool bold);
    void resetAtlas();
    void drawFallback(float x, float y, std::string_view text, Color color, float pixelSize);
    std::string truncateToWidth(std::string_view text, float maxWidth, float pixelSize, bool bold);
};

}
