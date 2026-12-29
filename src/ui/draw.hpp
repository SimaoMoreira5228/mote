#pragma once

#include "ui/renderer.hpp"
#include "ui/theme.hpp"

#include <cstdint>

namespace mote {

void drawHeart(Renderer& renderer, Point center, float size, bool filled, Color color);
void drawDownloadIcon(Renderer& renderer, Rect area, Color color);
void drawAddIcon(Renderer& renderer, Rect area, Color color);
void drawRemoveIcon(Renderer& renderer, Rect area, Color color);
void drawCheckIcon(Renderer& renderer, Rect area, Color color);
void drawShuffleIcon(Renderer& renderer, Rect area, Color color);
void drawRepeatIcon(Renderer& renderer, Rect area, Color color);
void drawPlayIcon(Renderer& renderer, Rect area, Color color);
void drawPauseIcon(Renderer& renderer, Rect area, Color color);
void drawPreviousIcon(Renderer& renderer, Rect area, Color color);
void drawNextIcon(Renderer& renderer, Rect area, Color color);
void drawQueueIcon(Renderer& renderer, Rect area, Color color);
void drawRadioIcon(Renderer& renderer, Rect area, Color color);
void drawSearchIcon(Renderer& renderer, Rect area, Color color);
void drawPlaceholderArtwork(Renderer& renderer, Rect area, uint64_t seed);

}
