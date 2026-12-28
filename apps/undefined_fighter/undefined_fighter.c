/*
 * Undefined Fighter - YellowfinOS native prototype.
 *
 * A small, fictional arcade shooter built directly on Yellowfin's framebuffer
 * graphics API. No browser runtime or external libraries are required.
 * Leaderboard networking is intentionally a later milestone.
 */
#include "undefined_fighter.h"
#include "../../gfx/graphics.h"

#define UF_TITLE_H       30
#define UF_TARGET_COUNT  6
#define UF_BULLET_COUNT  10

struct uf_target {
    int x, y;
    int alive;
};

struct uf_bullet {
    int x, y;
    int active;
};

static struct uf_target uf_targets[UF_TARGET_COUNT];
static struct uf_bullet uf_bullets[UF_BULLET_COUNT];
static int uf_ready;
static int uf_score, uf_wave, uf_lives, uf_player_x;
static int uf_direction = 1;
static int uf_arena_w = 700, uf_arena_h = 420;
static int uf_player_y = 370;

static char *uf_number(char *out, unsigned value)
{
    char tmp[12];
    int n = 0;

    do {
        tmp[n++] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value && n < (int)sizeof(tmp));

    while (n)
        *out++ = tmp[--n];
    *out = 0;
    return out;
}

static void uf_spawn_wave(void)
{
    int i;
    int span = uf_arena_w - 100;

    if (span < 240)
        span = 240;

    for (i = 0; i < UF_TARGET_COUNT; i++) {
        uf_targets[i].x = 50 + (i * span) / UF_TARGET_COUNT;
        uf_targets[i].y = 54 + (i % 2) * 28;
        uf_targets[i].alive = 1;
    }

    uf_direction = 1;
}

static void uf_reset(void)
{
    int i;

    uf_score = 0;
    uf_wave = 1;
    uf_lives = 3;
    uf_player_x = uf_arena_w / 2;
    uf_player_y = uf_arena_h - 42;
    uf_direction = 1;

    for (i = 0; i < UF_BULLET_COUNT; i++)
        uf_bullets[i].active = 0;

    uf_spawn_wave();
    uf_ready = 1;
}

void uf_open(void)
{
    if (!uf_ready)
        uf_reset();
}

static int uf_targets_left(void)
{
    int i, n = 0;
    for (i = 0; i < UF_TARGET_COUNT; i++)
        if (uf_targets[i].alive)
            n++;
    return n;
}

static void uf_fire(void)
{
    int i;

    for (i = 0; i < UF_BULLET_COUNT; i++) {
        if (!uf_bullets[i].active) {
            uf_bullets[i].x = uf_player_x;
            uf_bullets[i].y = uf_player_y - 15;
            uf_bullets[i].active = 1;
            return;
        }
    }
}

int uf_key(int key)
{
    int max_x = uf_arena_w - 24;

    if (!uf_ready)
        uf_reset();

    if (key == 'r' || key == 'R') {
        uf_reset();
        return 1;
    }

    if (!uf_lives)
        return 0;

    if (key == 0x82 || key == 'a' || key == 'A') {
        uf_player_x -= 18;
        if (uf_player_x < 20)
            uf_player_x = 20;
        return 1;
    }

    if (key == 0x83 || key == 'd' || key == 'D') {
        uf_player_x += 18;
        if (uf_player_x > max_x)
            uf_player_x = max_x;
        return 1;
    }

    if (key == ' ') {
        uf_fire();
        return 1;
    }

    return 0;
}

int uf_tick(void)
{
    int i, alive;

    if (!uf_ready || !uf_lives)
        return 0;

    for (i = 0; i < UF_BULLET_COUNT; i++) {
        int j;

        if (!uf_bullets[i].active)
            continue;

        uf_bullets[i].y -= 11;
        if (uf_bullets[i].y < 8) {
            uf_bullets[i].active = 0;
            continue;
        }

        for (j = 0; j < UF_TARGET_COUNT; j++) {
            struct uf_target *t = &uf_targets[j];

            if (!t->alive)
                continue;

            if (uf_bullets[i].x >= t->x - 17 &&
                uf_bullets[i].x <= t->x + 17 &&
                uf_bullets[i].y >= t->y - 2 &&
                uf_bullets[i].y <= t->y + 22) {
                t->alive = 0;
                uf_bullets[i].active = 0;
                uf_score += 100;
                break;
            }
        }
    }

    alive = uf_targets_left();
    if (!alive) {
        uf_wave++;
        uf_spawn_wave();
        return 1;
    }

    for (i = 0; i < UF_TARGET_COUNT; i++) {
        struct uf_target *t = &uf_targets[i];

        if (!t->alive)
            continue;

        t->x += uf_direction * (2 + (uf_wave > 5 ? 1 : 0));
        if (t->x > uf_arena_w - 28 || t->x < 28) {
            int j;
            uf_direction = -uf_direction;
            for (j = 0; j < UF_TARGET_COUNT; j++)
                if (uf_targets[j].alive)
                    uf_targets[j].y += 16;
            break;
        }
    }

    for (i = 0; i < UF_TARGET_COUNT; i++) {
        struct uf_target *t = &uf_targets[i];

        if (!t->alive)
            continue;

        if (t->y > uf_player_y - 45) {
            uf_lives--;
            if (uf_lives > 0)
                uf_spawn_wave();
            return 1;
        }
    }

    return 1;
}

static void uf_draw_target(int x, int y, int wave)
{
    uint32_t body = (wave & 1) ? 0xD95D62u : 0x8B70D6u;

    /* intentionally abstract, pixel-art arcade targets */
    gfx_rect(x - 12, y, 24, 15, body);
    gfx_rect(x - 18, y + 5, 6, 6, 0xE9A85Bu);
    gfx_rect(x + 12, y + 5, 6, 6, 0xE9A85Bu);
    gfx_rect(x - 6, y + 4, 4, 4, 0xFFFFFFu);
    gfx_rect(x + 3, y + 4, 4, 4, 0xFFFFFFu);
    gfx_rect(x - 3, y + 11, 6, 2, 0x28344Cu);
}

void uf_draw(int x, int y, int w, int h)
{
    int i;
    int ax = x + 12;
    int ay = y + UF_TITLE_H + 10;
    int aw = w - 24;
    int ah = h - UF_TITLE_H - 42;
    int base_y;
    char num[16];

    if (!uf_ready)
        uf_reset();

    if (aw < 200) aw = 200;
    if (ah < 150) ah = 150;

    uf_arena_w = aw;
    uf_arena_h = ah;
    uf_player_y = ah - 42;
    if (uf_player_x > aw - 24)
        uf_player_x = aw - 24;

    gfx_rect(ax, ay, aw, ah, 0x101A30u);
    gfx_frame(ax, ay, aw, ah, 0x7596C0u);

    /* quiet starfield */
    for (i = 0; i < 28; i++) {
        int sx = ax + 18 + ((i * 97 + 31) % (aw - 36));
        int sy = ay + 18 + ((i * 53 + 17) % (ah - 36));
        gfx_rect(sx, sy, 2, 2, (i & 1) ? 0x526783u : 0x8298B8u);
    }

    gfx_text(ax + 14, ay + 12, "UNDEFINED FIGHTER  /  NATIVE", 0xDCEBFFu);
    gfx_text(ax + 14, ay + 34, "SCORE", 0x91B6E2u);
    uf_number(num, (unsigned)uf_score);
    gfx_text(ax + 62, ay + 34, num, 0xFFFFFFu);

    gfx_text(ax + aw - 170, ay + 12, "WAVE", 0x91B6E2u);
    uf_number(num, (unsigned)uf_wave);
    gfx_text(ax + aw - 126, ay + 12, num, 0xFFFFFFu);
    gfx_text(ax + aw - 78, ay + 12, "LIVES", 0x91B6E2u);
    uf_number(num, (unsigned)uf_lives);
    gfx_text(ax + aw - 30, ay + 12, num, 0xFFFFFFu);

    for (i = 0; i < UF_TARGET_COUNT; i++)
        if (uf_targets[i].alive)
            uf_draw_target(ax + uf_targets[i].x, ay + uf_targets[i].y, uf_wave);

    for (i = 0; i < UF_BULLET_COUNT; i++)
        if (uf_bullets[i].active)
            gfx_rect(ax + uf_bullets[i].x - 2, ay + uf_bullets[i].y,
                     4, 10, 0xFFE08Au);

    base_y = ay + uf_player_y;
    gfx_rect(ax + uf_player_x - 15, base_y - 5, 30, 12, 0x65B7E8u);
    gfx_rect(ax + uf_player_x - 7, base_y - 15, 14, 12, 0xBCEBFFu);
    gfx_rect(ax + uf_player_x - 4, base_y + 7, 8, 5, 0xF2B35Cu);

    if (!uf_lives) {
        gfx_blend_rect(ax + aw / 2 - 130, ay + ah / 2 - 38,
                       260, 76, 0x081020u, 225);
        gfx_frame(ax + aw / 2 - 130, ay + ah / 2 - 38,
                  260, 76, 0xDCEBFFu);
        gfx_text(ax + aw / 2 - 50, ay + ah / 2 - 14,
                 "GAME OVER", 0xFFFFFFu);
        gfx_text(ax + aw / 2 - 91, ay + ah / 2 + 10,
                 "PRESS R TO RESTART", 0xA9D7FFu);
    }

    gfx_text(ax + 12, ay + ah - 20,
             "A/D or LEFT/RIGHT: MOVE     SPACE: FIRE     R: RESTART",
             0xB9CDE5u);
}
