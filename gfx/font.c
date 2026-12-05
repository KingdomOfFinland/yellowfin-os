#include "graphics.h"
#include "font_selawik.h"

/* bytes the font has no glyph for fall back to '?' */
static const struct yf_glyph *glyph(unsigned char c)
{
    const struct yf_glyph *g = &yf_glyphs[c];

    if (!g->adv)
        g = &yf_glyphs['?'];
    return g;
}

int gfx_text_width(const char *s)
{
    int w = 0;

    while (*s)
        w += glyph((unsigned char)*s++)->adv;
    return w;
}

/* y is the top of the line, same as the old BIOS-font gfx_text */
void gfx_text(int x, int y, const char *s, uint32_t fg)
{
    int base = y + YF_FONT_ASCENT;

    for (; *s; s++) {
        const struct yf_glyph *g = glyph((unsigned char)*s);
        const unsigned char *bm = yf_bits + g->off;
        int gx = x + g->xo, gy = base + g->yo;

        for (int row = 0; row < g->h; row++) {
            for (int col = 0; col < g->w; col++) {
                unsigned a = bm[row * g->w + col];

                if (!a)
                    continue;
                if (a >= 250)
                    gfx_rect(gx + col, gy + row, 1, 1, fg);
                else
                    gfx_blend_rect(gx + col, gy + row, 1, 1, fg, a);
            }
        }
        x += g->adv;
    }
}