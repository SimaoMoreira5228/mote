#include "ui/ui.hpp"

#include <algorithm>

namespace mote {

Renderer& Ui::renderer() {
    return rendererValue;
}

TextRenderer& Ui::textRenderer() {
    return textValue;
}

void Ui::beginFrame(const Theme& frameTheme) {
    theme = frameTheme;
    textValue.beginFrame();
    focusOrder.clear();

    pendingFocus = 0;
    if (input.tabPressed) {
        input.tabPressed = false;
        focusVisible = true;
        if (!previousFocusOrder.empty()) {
            bool found = false;
            size_t foundIndex = 0;
            for (size_t index = 0; index < previousFocusOrder.size(); ++index) {
                if (previousFocusOrder[index] == focusId) {
                    found = true;
                    foundIndex = index;
                    break;
                }
            }
            if (!found) {
                pendingFocus = input.shift ? previousFocusOrder.back() : previousFocusOrder.front();
            } else if (input.shift) {
                pendingFocus = foundIndex == 0 ? previousFocusOrder.back()
                                               : previousFocusOrder[foundIndex - 1];
            } else {
                pendingFocus = foundIndex + 1 >= previousFocusOrder.size()
                    ? previousFocusOrder.front()
                    : previousFocusOrder[foundIndex + 1];
            }
        }
    }
    if (pendingFocus != 0) {
        focusId = pendingFocus;
    }
}

void Ui::endFrame() {
    previousFocusOrder.swap(focusOrder);
}

bool Ui::registerFocusable(uint64_t id) {
    focusOrder.push_back(id);
    return focusId == id;
}

bool Ui::hasFocus(uint64_t id) const {
    return focusId == id;
}

bool Ui::buttonBehavior(uint64_t id, Rect rect) {
    registerFocusable(id);
    bool activated = false;
    if (input.mousePressed && rendererValue.clipContains(input.mouseX, input.mouseY) &&
        rect.contains(input.mouseX, input.mouseY)) {
        focusId = id;
        focusVisible = false;
        activeId = 0;
        activated = true;
    } else if (focusId == id && input.enterPressed) {
        activated = true;
        focusVisible = true;
    }
    return activated;
}

bool Ui::sliderBehavior(uint64_t id, Rect rect, float& value, float minimum, float maximum) {
    registerFocusable(id);
    if (input.mousePressed && rendererValue.clipContains(input.mouseX, input.mouseY) &&
        rect.contains(input.mouseX, input.mouseY)) {
        activeId = id;
        focusId = id;
        focusVisible = false;
    }
    bool changed = false;
    if (activeId == id && input.mouseDown) {
        const float fraction =
            rect.w > 0.0f ? std::clamp((input.mouseX - rect.x) / rect.w, 0.0f, 1.0f) : 0.0f;
        const float next = minimum + fraction * (maximum - minimum);
        if (next != value) {
            value = next;
            changed = true;
        }
    }
    if (!input.mouseDown && activeId == id) {
        activeId = 0;
    }
    return changed;
}

void Ui::drawFocusRing(uint64_t id, Rect rect) {
    if (!focusVisible || focusId != id) {
        return;
    }
    const Rect expanded{rect.x - 2.0f, rect.y - 2.0f, rect.w + 4.0f, rect.h + 4.0f};
    rendererValue.strokeRect(expanded, theme.ink, 2.0f);
}

float Ui::measureWidth(std::string_view value, float pixelSize, bool bold) {
    return textValue.measureWidth(value, pixelSize, bold);
}

float Ui::lineHeight(float pixelSize) const {
    return textValue.lineHeight(pixelSize);
}

void Ui::drawText(
    float x,
    float y,
    std::string_view value,
    Color color,
    float pixelSize,
    bool bold
) {
    textValue.drawText(x, y, value, color, pixelSize, bold);
}

void Ui::drawEllipsized(
    Rect area,
    std::string_view value,
    Color color,
    float pixelSize,
    bool bold
) {
    textValue.drawEllipsized(area, value, color, pixelSize, bold);
}

void Ui::drawTextMidY(
    float x,
    float centerY,
    std::string_view value,
    Color color,
    float pixelSize,
    bool bold
) {
    const float height = lineHeight(pixelSize);
    drawText(x, centerY - height * 0.5f, value, color, pixelSize, bold);
}

void Ui::drawTextRight(Rect area, std::string_view value, Color color, float pixelSize, bool bold) {
    const float width = measureWidth(value, pixelSize, bold);
    const float height = lineHeight(pixelSize);
    drawText(
        area.right() - width,
        area.y + (area.h - height) * 0.5f,
        value,
        color,
        pixelSize,
        bold
    );
}

}
