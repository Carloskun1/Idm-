#pragma once

#include <SDL2/SDL.h>
#include <cstdint>

namespace gfx {

struct Color {
    uint8_t r, g, b;
};

constexpr Color rgb(uint32_t hex)
{
    return { static_cast<uint8_t>((hex >> 16) & 0xFF),
             static_cast<uint8_t>((hex >> 8) & 0xFF),
             static_cast<uint8_t>(hex & 0xFF) };
}

void fillRect(SDL_Renderer* renderer, int x, int y, int w, int h, Color c);
void frameRect(SDL_Renderer* renderer, int x, int y, int w, int h, int thickness, Color c);
void drawLine(SDL_Renderer* renderer, int x0, int y0, int x1, int y1, Color c);
void drawText(SDL_Renderer* renderer, const char* text, int x, int y, int scale, Color c);
int textWidth(const char* text, int scale);

} // namespace gfx
