#include "gfx.h"

#include "font5x7.h"

namespace gfx {

static void setColor(SDL_Renderer* renderer, Color c)
{
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, 255);
}

void fillRect(SDL_Renderer* renderer, int x, int y, int w, int h, Color c)
{
    if (w <= 0 || h <= 0)
        return;
    setColor(renderer, c);
    SDL_Rect r = { x, y, w, h };
    SDL_RenderFillRect(renderer, &r);
}

void frameRect(SDL_Renderer* renderer, int x, int y, int w, int h, int thickness, Color c)
{
    fillRect(renderer, x, y, w, thickness, c);
    fillRect(renderer, x, y + h - thickness, w, thickness, c);
    fillRect(renderer, x, y, thickness, h, c);
    fillRect(renderer, x + w - thickness, y, thickness, h, c);
}

void drawLine(SDL_Renderer* renderer, int x0, int y0, int x1, int y1, Color c)
{
    setColor(renderer, c);
    SDL_RenderDrawLine(renderer, x0, y0, x1, y1);
}

int textWidth(const char* text, int scale)
{
    int len = 0;
    while (text[len] != '\0')
        len++;
    if (len == 0)
        return 0;
    return len * 6 * scale - scale;
}

void drawText(SDL_Renderer* renderer, const char* text, int x, int y, int scale, Color c)
{
    setColor(renderer, c);
    int cursorX = x;
    for (const char* p = text; *p != '\0'; p++) {
        unsigned char ch = static_cast<unsigned char>(*p);
        if (ch < 0x20 || ch > 0x7E)
            ch = '?';
        const unsigned char* glyph = kFont5x7[ch - 0x20];
        for (int col = 0; col < 5; col++) {
            // Pintamos tramos verticales contiguos para reducir llamadas a SDL.
            int row = 0;
            while (row < 7) {
                if ((glyph[col] >> row) & 1) {
                    int start = row;
                    while (row < 7 && ((glyph[col] >> row) & 1))
                        row++;
                    SDL_Rect r = { cursorX + col * scale, y + start * scale, scale, (row - start) * scale };
                    SDL_RenderFillRect(renderer, &r);
                } else {
                    row++;
                }
            }
        }
        cursorX += 6 * scale;
    }
}

} // namespace gfx
