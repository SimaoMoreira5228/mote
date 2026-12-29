#include "ui/draw.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace mote {

namespace {

constexpr float kPi = 3.14159265358979323846f;

Point mapPoint(Rect area, float x, float y) {
    return Point{area.x + x / 20.0f * area.w, area.y + y / 20.0f * area.h};
}

}

void drawHeart(Renderer& renderer, Point center, float size, bool filled, Color color) {
    const float radius = size * 0.5f;
    std::array<Point, 40> points{};
    for (int i = 0; i < 40; ++i) {
        const float t = static_cast<float>(i) / 40.0f * 2.0f * kPi;
        const float sinT = std::sin(t);
        const float x = 16.0f * sinT * sinT * sinT;
        const float y =
            -(13.0f * std::cos(t) - 5.0f * std::cos(2.0f * t) - 2.0f * std::cos(3.0f * t) -
              std::cos(4.0f * t));
        points[static_cast<size_t>(i)] = Point{
            center.x + x * radius / 16.0f,
            center.y + y * radius / 16.0f + radius * 0.12f,
        };
    }

    if (filled) {
        for (int i = 0; i < 40; ++i) {
            renderer.fillTriangle(
                center,
                points[static_cast<size_t>(i)],
                points[static_cast<size_t>((i + 1) % 40)],
                color
            );
        }
        return;
    }
    for (int i = 0; i < 40; ++i) {
        renderer.drawLine(
            points[static_cast<size_t>(i)],
            points[static_cast<size_t>((i + 1) % 40)],
            color,
            std::max(1.4f, size * 0.09f)
        );
    }
}

void drawDownloadIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.6f, area.w * 0.085f);
    renderer.drawLine(mapPoint(area, 10.0f, 2.5f), mapPoint(area, 10.0f, 12.5f), color, thickness);
    renderer.drawLine(mapPoint(area, 6.0f, 9.0f), mapPoint(area, 10.0f, 13.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 14.0f, 9.0f), mapPoint(area, 10.0f, 13.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 4.0f, 16.0f), mapPoint(area, 16.0f, 16.0f), color, thickness);
}

void drawCheckIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.6f, area.w * 0.09f);
    renderer.drawLine(mapPoint(area, 4.0f, 10.5f), mapPoint(area, 8.5f, 15.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 8.5f, 15.0f), mapPoint(area, 16.5f, 4.5f), color, thickness);
}

void drawShuffleIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.4f, area.w * 0.08f);
    const auto a = mapPoint(area, 2.5f, 6.0f);
    const auto b = mapPoint(area, 5.0f, 6.0f);
    const auto c = mapPoint(area, 10.0f, 14.0f);
    const auto d = mapPoint(area, 15.0f, 14.0f);
    renderer.drawLine(a, b, color, thickness);
    renderer.drawLine(b, c, color, thickness);
    renderer.drawLine(c, d, color, thickness);
    renderer.fillTriangle(
        mapPoint(area, 14.5f, 11.5f),
        mapPoint(area, 18.0f, 14.0f),
        mapPoint(area, 14.5f, 16.5f),
        color
    );

    const auto e = mapPoint(area, 2.5f, 14.0f);
    const auto f = mapPoint(area, 5.0f, 14.0f);
    const auto g = mapPoint(area, 7.5f, 11.0f);
    renderer.drawLine(e, f, color, thickness);
    renderer.drawLine(f, g, color, thickness);

    const auto h = mapPoint(area, 10.0f, 6.0f);
    const auto i = mapPoint(area, 15.0f, 6.0f);
    renderer.drawLine(mapPoint(area, 10.5f, 6.0f), i, color, thickness);
    renderer.drawLine(h, mapPoint(area, 8.0f, 9.5f), color, thickness);
    renderer.fillTriangle(
        mapPoint(area, 14.5f, 3.5f),
        mapPoint(area, 18.0f, 6.0f),
        mapPoint(area, 14.5f, 8.5f),
        color
    );
}

void drawRepeatIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.4f, area.w * 0.08f);
    const float left = 3.5f;
    const float right = 16.5f;
    renderer.drawLine(mapPoint(area, left, 9.0f), mapPoint(area, left, 8.0f), color, thickness);
    renderer.drawLine(mapPoint(area, left, 8.0f), mapPoint(area, right, 8.0f), color, thickness);
    renderer.fillTriangle(
        mapPoint(area, 14.0f, 5.0f),
        mapPoint(area, 17.0f, 8.0f),
        mapPoint(area, 14.0f, 11.0f),
        color
    );
    renderer.drawLine(mapPoint(area, right, 11.0f), mapPoint(area, right, 12.0f), color, thickness);
    renderer.drawLine(mapPoint(area, right, 12.0f), mapPoint(area, left, 12.0f), color, thickness);
    renderer.fillTriangle(
        mapPoint(area, 6.0f, 9.0f),
        mapPoint(area, 3.0f, 12.0f),
        mapPoint(area, 6.0f, 15.0f),
        color
    );
}

void drawPlayIcon(Renderer& renderer, Rect area, Color color) {
    renderer.fillTriangle(
        Point{area.x + area.w * 0.24f, area.y + area.h * 0.14f},
        Point{area.x + area.w * 0.82f, area.y + area.h * 0.5f},
        Point{area.x + area.w * 0.24f, area.y + area.h * 0.86f},
        color
    );
}

void drawPauseIcon(Renderer& renderer, Rect area, Color color) {
    const float barWidth = area.w * 0.22f;
    const float gap = area.w * 0.14f;
    const float startX = area.x + (area.w - barWidth * 2.0f - gap) * 0.5f;
    renderer.fillRect(Rect{startX, area.y + area.h * 0.16f, barWidth, area.h * 0.68f}, color);
    renderer.fillRect(
        Rect{startX + barWidth + gap, area.y + area.h * 0.16f, barWidth, area.h * 0.68f},
        color
    );
}

void drawPreviousIcon(Renderer& renderer, Rect area, Color color) {
    renderer.fillTriangle(
        Point{area.x + area.w * 0.78f, area.y + area.h * 0.16f},
        Point{area.x + area.w * 0.78f, area.y + area.h * 0.84f},
        Point{area.x + area.w * 0.3f, area.y + area.h * 0.5f},
        color
    );
    renderer.fillRect(
        Rect{area.x + area.w * 0.2f, area.y + area.h * 0.16f, area.w * 0.11f, area.h * 0.68f},
        color
    );
}

void drawNextIcon(Renderer& renderer, Rect area, Color color) {
    renderer.fillTriangle(
        Point{area.x + area.w * 0.22f, area.y + area.h * 0.16f},
        Point{area.x + area.w * 0.22f, area.y + area.h * 0.84f},
        Point{area.x + area.w * 0.7f, area.y + area.h * 0.5f},
        color
    );
    renderer.fillRect(
        Rect{area.x + area.w * 0.69f, area.y + area.h * 0.16f, area.w * 0.11f, area.h * 0.68f},
        color
    );
}

void drawQueueIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.4f, area.w * 0.08f);
    renderer.drawLine(mapPoint(area, 3.0f, 5.0f), mapPoint(area, 17.0f, 5.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 3.0f, 10.0f), mapPoint(area, 11.0f, 10.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 3.0f, 15.0f), mapPoint(area, 11.0f, 15.0f), color, thickness);
    renderer.drawLine(mapPoint(area, 14.0f, 10.5f), mapPoint(area, 14.0f, 15.0f), color, thickness);
    renderer.fillTriangle(
        mapPoint(area, 14.0f, 10.0f),
        mapPoint(area, 18.0f, 12.5f),
        mapPoint(area, 14.0f, 15.0f),
        color
    );
}

void drawAddIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.6f, area.w * 0.1f);
    const float centerX = area.x + area.w * 0.5f;
    const float centerY = area.y + area.h * 0.5f;
    const float half = area.w * 0.32f;
    renderer.fillRoundedRect(
        Rect{centerX - half, centerY - thickness * 0.5f, half * 2.0f, thickness},
        thickness * 0.5f,
        color
    );
    renderer.fillRoundedRect(
        Rect{centerX - thickness * 0.5f, centerY - half, thickness, half * 2.0f},
        thickness * 0.5f,
        color
    );
}

void drawRemoveIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.6f, area.w * 0.1f);
    const float centerX = area.x + area.w * 0.5f;
    const float centerY = area.y + area.h * 0.5f;
    const float half = area.w * 0.32f;
    renderer.fillRoundedRect(
        Rect{centerX - half, centerY - thickness * 0.5f, half * 2.0f, thickness},
        thickness * 0.5f,
        color
    );
}

void drawRadioIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.4f, area.w * 0.08f);
    const Point center{area.x + area.w * 0.5f, area.y + area.h * 0.68f};
    const float dot = std::min(area.w, area.h) * 0.13f;
    renderer.fillCircle(Rect{center.x - dot * 0.5f, center.y - dot * 0.5f, dot, dot}, color);
    const float baseRadius = std::min(area.w, area.h) * 0.24f;
    for (int ring = 1; ring <= 2; ++ring) {
        const float radius = baseRadius * static_cast<float>(ring);
        constexpr int kSegments = 10;
        constexpr float kStartAngle = -2.6f;
        constexpr float kEndAngle = -0.54f;
        Point previous{};
        for (int segment = 0; segment <= kSegments; ++segment) {
            const float t = static_cast<float>(segment) / static_cast<float>(kSegments);
            const float angle = kStartAngle + (kEndAngle - kStartAngle) * t;
            const Point current{
                center.x + std::cos(angle) * radius,
                center.y + std::sin(angle) * radius,
            };
            if (segment > 0) {
                renderer.drawLine(previous, current, color, thickness);
            }
            previous = current;
        }
    }
}

void drawSearchIcon(Renderer& renderer, Rect area, Color color) {
    const float thickness = std::max(1.4f, area.w * 0.08f);
    const Point center{area.x + area.w * 0.43f, area.y + area.h * 0.43f};
    const float radius = std::min(area.w, area.h) * 0.29f;
    Point previous{center.x + radius, center.y};
    for (int i = 1; i <= 24; ++i) {
        const float angle = static_cast<float>(i) / 24.0f * 2.0f * kPi;
        const Point next{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
        renderer.drawLine(previous, next, color, thickness);
        previous = next;
    }
    renderer.drawLine(
        Point{center.x + radius * 0.72f, center.y + radius * 0.72f},
        Point{area.x + area.w * 0.86f, area.y + area.h * 0.86f},
        color,
        thickness
    );
}

void drawPlaceholderArtwork(Renderer& renderer, Rect area, uint64_t seed) {
    struct Palette {
        uint32_t background = 0;
        uint32_t primary = 0;
        uint32_t secondary = 0;
    };
    static constexpr Palette kPalettes[] = {
        {0x1D3B5C, 0xF0A35C, 0x12283F},
        {0xD9D3E8, 0x4B3F72, 0xE06A8B},
        {0xCFE0C3, 0x5D8A4C, 0x2F5233},
        {0xC8452D, 0x7D2417, 0xF1D9C9},
        {0x15162B, 0x2F4A9E, 0xFFD76B},
        {0xF3B9B4, 0xE8776F, 0x7B2F4B},
        {0xE8EFE9, 0x2C7A86, 0x123F4D},
        {0xE9B93C, 0x2A2A28, 0xF7F4E6},
        {0xEFEFEC, 0x2747C7, 0xE5412D},
        {0x6FB7D6, 0xF6F2E7, 0x1C3B4A},
    };
    uint64_t hash = 1469598103934665603ULL;
    for (int shift = 0; shift < 64; shift += 8) {
        hash ^= (seed >> shift) & 0xFFu;
        hash *= 1099511628211ULL;
    }
    const auto& palette = kPalettes[hash % (sizeof(kPalettes) / sizeof(kPalettes[0]))];
    const Color background = rgb(palette.background);
    const Color primary = rgb(palette.primary);
    const Color secondary = rgb(palette.secondary);

    renderer.fillRoundedRect(area, std::min(4.0f, area.w * 0.06f), background);
    const auto pattern = static_cast<int>((hash >> 16) % 5);
    if (pattern == 0) {
        renderer.fillCircle(
            Rect{area.x + area.w * 0.2f, area.y + area.h * 0.2f, area.w * 0.6f, area.h * 0.6f},
            primary
        );
        renderer.fillRect(Rect{area.x, area.y + area.h * 0.68f, area.w, area.h * 0.32f}, secondary);
    } else if (pattern == 1) {
        const float r = area.w * 0.38f;
        renderer.fillCircle(Rect{area.x + area.w * 0.08f, area.y + area.h * 0.14f, r, r}, primary);
        renderer.fillCircle(
            Rect{area.x + area.w * 0.46f, area.y + area.h * 0.46f, r, r},
            withAlpha(secondary, 255)
        );
        renderer.fillCircle(
            Rect{area.x + area.w * 0.62f, area.y + area.h * 0.58f, r * 0.35f, r * 0.35f},
            background
        );
    } else if (pattern == 2) {
        renderer.fillTriangle(
            Point{area.x, area.y + area.h * 0.7f},
            Point{area.x + area.w * 0.55f, area.y + area.h * 0.25f},
            Point{area.x + area.w, area.y + area.h},
            primary
        );
        renderer.fillRect(Rect{area.x, area.y + area.h * 0.72f, area.w, area.h * 0.28f}, secondary);
    } else if (pattern == 3) {
        renderer.fillRect(
            Rect{area.x + area.w * 0.16f, area.y + area.h * 0.25f, area.w * 0.2f, area.h * 0.75f},
            primary
        );
        renderer.fillRect(
            Rect{area.x + area.w * 0.62f, area.y + area.h * 0.16f, area.w * 0.2f, area.h * 0.84f},
            primary
        );
        renderer.fillRect(
            Rect{area.x + area.w * 0.4f, area.y + area.h * 0.08f, area.w * 0.16f, area.h * 0.92f},
            secondary
        );
    } else {
        renderer.fillTriangle(
            Point{area.x + area.w * 0.5f, area.y + area.h * 0.14f},
            Point{area.x + area.w * 0.8f, area.y + area.h * 0.46f},
            Point{area.x + area.w * 0.5f, area.y + area.h * 0.78f},
            primary
        );
        renderer.fillTriangle(
            Point{area.x + area.w * 0.5f, area.y + area.h * 0.14f},
            Point{area.x + area.w * 0.8f, area.y + area.h * 0.46f},
            Point{area.x + area.w * 0.5f, area.y + area.h * 0.46f},
            secondary
        );
    }
}

}
