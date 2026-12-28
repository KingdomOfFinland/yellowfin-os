/* snow.h - falling snow and tiny fish for "A Fishy Christmas".
   Include from deskt.c only. Header-only, so build.bat needs no change.
   Flakes are drawn into the back buffer, flipped, then removed again,
   so the desktop never has to be recomposed just for the snow. */
#ifndef SNOW_H
#define SNOW_H

#include "graphics.h"
#include "timer.h"

#define SNOW_N     70
#define SNOW_STEP  4        /* timer ticks per frame: 25 fps at 100 Hz */
#define SNOW_FISH  8        /* every 8th flake is a fish */
#define SNOW_MAXW  10
#define SNOW_MAXH  5

struct flake {
    int x, y;               /* x in pixels, y in quarter pixels */
    int speed, phase;
    int size, fish;
    int ox, oy, ow, oh;     /* what is on screen now, ow = 0: nothing */
};

static struct flake snow_f[SNOW_N];
static uint32_t snow_under[SNOW_N][SNOW_MAXW * SNOW_MAXH];
static unsigned snow_seed, snow_last;
static int snow_ready, snow_on = 1;

static const char *const snow_fish_px[SNOW_MAXH] = {
    "#...####..",
    "##.######.",
    "#######o##",
    "##.######.",
    "#...####..",
};

static int snow_rand(int n)
{
    snow_seed ^= snow_seed << 13;
    snow_seed ^= snow_seed >> 17;
    snow_seed ^= snow_seed << 5;
    return (int)(snow_seed % (unsigned)n);
}

static void snow_spawn(struct flake *f, int y)
{
    f->x = snow_rand((int)gfx_w());
    f->y = y * 4;
    f->speed = f->fish ? 4 : 3 + snow_rand(8);
    f->size = 2 + snow_rand(3);
    f->phase = snow_rand(64);
}

static void snow_init(void)
{
    snow_seed = timer_ticks() | 1;
    for (int i = 0; i < SNOW_N; i++) {
        snow_f[i].fish = (i % SNOW_FISH) == 0;
        snow_f[i].ow = 0;
        snow_spawn(&snow_f[i], snow_rand((int)gfx_h()));
    }
    snow_ready = 1;
}

static void snow_draw_one(const struct flake *f, int x, int y)
{
    if (f->fish) {
        for (int j = 0; j < SNOW_MAXH; j++)
            for (int i = 0; i < SNOW_MAXW; i++) {
                char c = snow_fish_px[j][i];

                if (c != '.')
                    gfx_rect(x + i, y + j, 1, 1, c == 'o' ? 0x14283E : 0xFFD24A);
            }
    } else if (f->size == 2) {
        gfx_blend_rect(x, y, 2, 2, 0xFFFFFF, 190);
    } else {                                   /* rounded flake: a plus shape */
        gfx_blend_rect(x + 1, y, f->size - 2, f->size, 0xFFFFFF, 220);
        gfx_blend_rect(x, y + 1, 1, f->size - 2, 0xFFFFFF, 220);
        gfx_blend_rect(x + f->size - 1, y + 1, 1, f->size - 2, 0xFFFFFF, 220);
    }
}

/* floor_y: flakes respawn here. hidden: returns 1 where no snow should show */
static void snow_tick(int floor_y, int (*hidden)(int x, int y, int w, int h))
{
    unsigned now = timer_ticks();

    if (!snow_on || now - snow_last < SNOW_STEP)
        return;
    snow_last = now;
    if (!snow_ready)
        snow_init();

    /* move and draw into the back buffer */
    for (int i = 0; i < SNOW_N; i++) {
        struct flake *f = &snow_f[i];
        int w = f->fish ? SNOW_MAXW : f->size;
        int h = f->fish ? SNOW_MAXH : f->size;
        int y;

        f->y += f->speed;
        f->phase = (f->phase + 1) & 63;
        if ((f->phase & 3) == 0)
            f->x += f->phase < 32 ? 1 : -1;    /* gentle sway */
        if (f->y / 4 + h >= floor_y)
            snow_spawn(f, -SNOW_MAXH);
        y = f->y / 4;
        w = f->fish ? SNOW_MAXW : f->size;
        h = f->fish ? SNOW_MAXH : f->size;

        if (hidden(f->x, y, w, h))
            continue;                          /* ow/oh still hold the old spot */
        gfx_getrect(f->x, y, w, h, snow_under[i]);
        snow_draw_one(f, f->x, y);
    }

    /* show: erase the old spot and paint the new one */
    for (int i = 0; i < SNOW_N; i++) {
        struct flake *f = &snow_f[i];
        int w = f->fish ? SNOW_MAXW : f->size;
        int h = f->fish ? SNOW_MAXH : f->size;
        int y = f->y / 4;

        if (f->ow)
            gfx_flip_rect(f->ox, f->oy, f->ow, f->oh);
        if (hidden(f->x, y, w, h)) {
            f->ow = 0;
        } else {
            gfx_flip_rect(f->x, y, w, h);
            f->ox = f->x; f->oy = y; f->ow = w; f->oh = h;
        }
    }

    /* clean the back buffer again, newest first so overlaps come out right */
    for (int i = SNOW_N - 1; i >= 0; i--) {
        struct flake *f = &snow_f[i];

        if (f->ow)
            gfx_putrect(f->ox, f->oy, f->ow, f->oh, snow_under[i]);
    }
}

#endif
