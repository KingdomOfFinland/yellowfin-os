#include "flip3d.h"
#include "graphics.h"

#define COL_MAX 1200

static uint32_t thumb[FLIP_MAX][FLIP_TW * FLIP_TH];
static int tw[FLIP_MAX], th[FLIP_MAX], slots[FLIP_MAX];
static uint32_t row[FLIP_TW * 2], col[COL_MAX], fit[FLIP_TW * FLIP_TH];

void flip3d_reset(void)
{
    for (int i = 0; i < FLIP_MAX; i++)
        tw[i] = th[i] = 0;
}

void flip3d_capture(int n, int slot, int x, int y, int w, int h)
{
    if (w > FLIP_TW * 2) w = FLIP_TW * 2;
    if (h > FLIP_TH * 2) h = FLIP_TH * 2;
    slots[n] = slot;
    tw[n] = w / 2;
    th[n] = h / 2;

    for (int j = 0; j < th[n]; j++) {
        gfx_getrect(x, y + j * 2, w, 1, row);
        for (int i = 0; i < tw[n]; i++)
            thumb[n][j * tw[n] + i] = row[i * 2];
    }
}

int flip3d_slot(int n) { return slots[n]; }

/* one tilted window: column strips, left edge farther away than the right */
static void draw_tilted(int n, int x, int cy, int dw, int hl, int hr)
{
    int sw = tw[n], sh = th[n];

    if (sw <= 0 || sh <= 0 || dw <= 0)
        return;

    for (int i = 0; i < dw; i++) {
        int h = hl + (hr - hl) * i / dw;
        /* perspective-correct source column */
        int u = (int)((uint32_t)(i * hr) * (uint32_t)sw /
                      (uint32_t)((dw - i) * hl + i * hr));

        if (h > COL_MAX) h = COL_MAX;
        if (h <= 0) continue;
        if (u >= sw) u = sw - 1;

        for (int j = 0; j < h; j++)
            col[j] = thumb[n][(j * sh / h) * sw + u];

        gfx_putrect(x + i, cy - h / 2, 1, h, col);
    }
}

void flip3d_draw(int front, int count)
{
    int W = (int)gfx_w(), H = (int)gfx_h();

    for (int d = count - 1; d >= 0; d--) {        /* back to front */
        int n = (front + d) % count;
        int scale = 100 - d * 9;                  /* percent */
        int dw, hr, x, cy;

        if (tw[n] <= 0 || th[n] <= 0)
            continue;

        /* front window is about 45% of the screen wide, keeping its shape */
        dw = W * 45 / 100;
        hr = dw * th[n] / tw[n];
        if (hr > H * 60 / 100) {
            hr = H * 60 / 100;
            dw = hr * tw[n] / th[n];
        }
        dw = dw * scale / 100;
        hr = hr * scale / 100;

        x  = W * 42 / 100 - d * (W * 7 / 100);
        cy = H * 58 / 100 - d * (H * 7 / 100);

        draw_tilted(n, x, cy, dw, hr * 78 / 100, hr);
    }
}

#define CELL_W 160
#define CELL_H 110
#define PER_ROW 5

/* snapshot n, shrunk to fit inside a box and centred in it */
static void draw_thumb(int n, int bx, int by, int bw, int bh)
{
    int sw = tw[n], sh = th[n], w = bw, h;

    if (sw <= 0 || sh <= 0)
        return;
    h = w * sh / sw;
    if (h > bh) { h = bh; w = h * sw / sh; }

    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            fit[j * w + i] = thumb[n][(j * sh / h) * sw + i * sw / w];

    gfx_putrect(bx + (bw - w) / 2, by + (bh - h) / 2, w, h, fit);
}

void alttab_draw(int sel, int count, const char *title)
{
    int cols = count < PER_ROW ? count : PER_ROW;
    int rows = (count + PER_ROW - 1) / PER_ROW;
    int pw = cols * CELL_W + 24, ph = rows * CELL_H + 52;
    int px, py;

    if (pw < 360) pw = 360;                       /* room for the title */
    px = ((int)gfx_w() - pw) / 2;
    py = ((int)gfx_h() - ph) / 2;

    gfx_blend_rect(px, py, pw, ph, 0x1A3A60, 200);
    gfx_frame(px, py, pw, ph, 0xC8E0F8);
    gfx_text(px + (pw - gfx_text_width(title)) / 2, py + 12, title, 0xFFFFFF);

    for (int i = 0; i < count; i++) {
        int x = px + (pw - cols * CELL_W) / 2 + (i % PER_ROW) * CELL_W;
        int y = py + 40 + (i / PER_ROW) * CELL_H;

        if (i == sel) {
            gfx_blend_rect(x + 4, y + 4, CELL_W - 8, CELL_H - 8, 0xA0C8F0, 140);
            gfx_frame(x + 4, y + 4, CELL_W - 8, CELL_H - 8, 0xFFFFFF);
        }
        draw_thumb(i, x + 12, y + 12, CELL_W - 24, CELL_H - 24);
    }
}