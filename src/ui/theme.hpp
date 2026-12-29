#pragma once

#include <algorithm>
#include <cstdint>

namespace mote {

struct Color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

constexpr Color rgb(uint32_t value, uint8_t alpha = 255) {
    return Color{
        static_cast<uint8_t>((value >> 16) & 0xFF),
        static_cast<uint8_t>((value >> 8) & 0xFF),
        static_cast<uint8_t>(value & 0xFF),
        alpha,
    };
}

constexpr Color withAlpha(Color color, uint8_t alpha) {
    color.a = alpha;
    return color;
}

inline Color mix(Color first, Color second, float amount) {
    const float clamped = std::clamp(amount, 0.0f, 1.0f);
    const auto blend = [clamped](uint8_t a, uint8_t b) {
        return static_cast<uint8_t>(
            static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * clamped + 0.5f
        );
    };
    return Color{
        blend(first.r, second.r),
        blend(first.g, second.g),
        blend(first.b, second.b),
        blend(first.a, second.a),
    };
}

struct Theme {
    bool dark = false;
    Color bg;
    Color panel;
    Color ink;
    Color mute;
    Color line;
    Color dot;
    Color err;
};

inline Theme makeTheme(bool dark) {
    if (dark) {
        return Theme{
            true,
            rgb(0x171717),
            rgb(0x222221),
            rgb(0xF2F2F0),
            rgb(0xA3A39F),
            rgb(0x30302F),
            rgb(0xFF6338),
            rgb(0xFF8C69),
        };
    }

    return Theme{
        false,
        rgb(0xFBFBFA),
        rgb(0xF0F0EE),
        rgb(0x161616),
        rgb(0x62625F),
        rgb(0xE2E2DF),
        rgb(0xFF4B1F),
        rgb(0xBF2F08),
    };
}

struct Rect {
    float x = 0;
    float y = 0;
    float w = 0;
    float h = 0;

    bool contains(float px, float py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }

    float right() const {
        return x + w;
    }

    float bottom() const {
        return y + h;
    }

    Rect inset(float dx, float dy) const {
        return Rect{x + dx, y + dy, w - dx * 2.0f, h - dy * 2.0f};
    }
};

struct Point {
    float x = 0;
    float y = 0;
};

}
