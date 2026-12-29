#pragma once

#include "ui/renderer.hpp"
#include "ui/text.hpp"
#include "ui/theme.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace mote {

struct UiInput {
    float mouseX = 0.0f;
    float mouseY = 0.0f;
    bool mouseDown = false;
    bool mousePressed = false;
    bool mouseReleased = false;
    float wheelY = 0.0f;
    bool tabPressed = false;
    bool shift = false;
    bool enterPressed = false;
};

class Ui {
  public:
    Ui() = default;

    UiInput input;
    Theme theme = makeTheme(true);
    uint64_t focusId = 0;
    bool focusVisible = false;
    uint64_t activeId = 0;

    Renderer& renderer();
    TextRenderer& textRenderer();

    void beginFrame(const Theme& frameTheme);
    void endFrame();

    bool registerFocusable(uint64_t id);
    bool hasFocus(uint64_t id) const;
    bool buttonBehavior(uint64_t id, Rect rect);
    bool sliderBehavior(uint64_t id, Rect rect, float& value, float minimum, float maximum);
    void drawFocusRing(uint64_t id, Rect rect);

    float measureWidth(std::string_view value, float pixelSize, bool bold = false);
    float lineHeight(float pixelSize) const;
    void drawText(
        float x,
        float y,
        std::string_view value,
        Color color,
        float pixelSize,
        bool bold = false
    );
    void drawEllipsized(
        Rect area,
        std::string_view value,
        Color color,
        float pixelSize,
        bool bold = false
    );
    void drawTextMidY(
        float x,
        float centerY,
        std::string_view value,
        Color color,
        float pixelSize,
        bool bold = false
    );
    void drawTextRight(
        Rect area,
        std::string_view value,
        Color color,
        float pixelSize,
        bool bold = false
    );

  private:
    Renderer rendererValue;
    TextRenderer textValue;
    std::vector<uint64_t> focusOrder;
    std::vector<uint64_t> previousFocusOrder;
    uint64_t pendingFocus = 0;
};

}
