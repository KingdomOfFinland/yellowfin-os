/*
 * Yellowfin OS Minesweeper.
 * Game state and client rendering only; desktop/window management stays in deskt.c.
 */
#include "minesweeper.h"
#include "timer.h"

#define MS_MAX_W 30
#define MS_MAX_H 16
#define MS_CELL  20
#define MS_X     18
#define MS_Y     (GLASS_TITLE_H + 82)

typedef struct {
    unsigned char mine, open, flag, count;
} ms_cell;

static ms_cell board[MS_MAX_H][MS_MAX_W];
static int board_w = 9, board_h = 9, mine_total = 10;
static int first_click, game_over, won, flags, opened;
static int selected_c = -1, selected_r = -1;
static unsigned start_tick, end_tick, seed, reset_id;
static int face_x, face_y;

static unsigned ms_rand(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int inside_board(int c, int r)
{
    return c >= 0 && c < board_w && r >= 0 && r < board_h;
}

static void set_level(int level)
{
    if (level == 1) { board_w = 9; board_h = 9; mine_total = 10; }
    else if (level == 2) { board_w = 16; board_h = 16; mine_total = 40; }
    else { board_w = 30; board_h = 16; mine_total = 99; }
}

static void ms_new_game(void)
{
    int r, c;
    for (r = 0; r < MS_MAX_H; r++)
        for (c = 0; c < MS_MAX_W; c++)
            board[r][c] = (ms_cell){0,0,0,0};

    first_click = 1;
    game_over = won = flags = opened = 0;
    selected_c = selected_r = -1;
    start_tick = end_tick = timer_seconds();
    seed = timer_ticks() ^ (unsigned)(++reset_id * 0x9E3779B9u);
    if (!seed) seed = 0xA341316Cu;
}

void minesweeper_reset(void)
{
    set_level(1);
    ms_new_game();
}

static void place_mines(int safe_c, int safe_r)
{
    int placed = 0, r, c, dr, dc, n;
    while (placed < mine_total) {
        unsigned v = ms_rand();
        c = (int)(v % (unsigned)board_w);
        r = (int)((v >> 8) % (unsigned)board_h);
        if (board[r][c].mine || (c == safe_c && r == safe_r))
            continue;
        board[r][c].mine = 1;
        placed++;
    }

    for (r = 0; r < board_h; r++) {
        for (c = 0; c < board_w; c++) {
            if (board[r][c].mine) continue;
            n = 0;
            for (dr = -1; dr <= 1; dr++)
                for (dc = -1; dc <= 1; dc++)
                    if ((dr || dc) && inside_board(c + dc, r + dr) &&
                        board[r + dr][c + dc].mine) n++;
            board[r][c].count = (unsigned char)n;
        }
    }
    first_click = 0;
}

static void reveal(int c, int r)
{
    int dc, dr, nc, nr;
    ms_cell *p;
    if (!inside_board(c, r)) return;
    p = &board[r][c];
    if (p->open || p->flag) return;
    p->open = 1;
    opened++;
    if (p->mine) {
        game_over = 1;
        end_tick = timer_seconds();
        return;
    }
    if (p->count) return;
    for (dr = -1; dr <= 1; dr++)
        for (dc = -1; dc <= 1; dc++) {
            nc = c + dc; nr = r + dr;
            if ((dc || dr) && inside_board(nc, nr) &&
                !board[nr][nc].open && !board[nr][nc].mine)
                reveal(nc, nr);
        }
}

static void check_win(void)
{
    if (!game_over && opened == board_w * board_h - mine_total) {
        won = game_over = 1;
        end_tick = timer_seconds();
    }
}

static void toggle_flag(int c, int r)
{
    ms_cell *p;
    if (!inside_board(c, r) || game_over) return;
    p = &board[r][c];
    if (p->open) return;
    if (p->flag) { p->flag = 0; flags--; }
    else if (flags < mine_total) { p->flag = 1; flags++; }
}

static int elapsed_seconds(void)
{
    unsigned seconds = game_over ? end_tick : timer_seconds();
    return (int)(seconds - start_tick);
}

static void text_center(int x, int y, int w, const char *s, unsigned color)
{
    gfx_text(x + (w - gfx_text_width(s)) / 2, y, s, color);
}

static void draw_cell(int x, int y, int c, int r)
{
    ms_cell *p = &board[r][c];
    int xx = x + MS_X + c * MS_CELL;
    int yy = y + MS_Y + r * MS_CELL;
    static const unsigned colors[9] = {
        0x000000, 0x2457C5, 0x25843A, 0xC52D2D, 0x563A9C,
        0x8B4513, 0x168B91, 0x202020, 0x777777
    };

    if (p->open) {
        gfx_rect(xx, yy, MS_CELL - 1, MS_CELL - 1, 0xD5DCE5);
        gfx_frame(xx, yy, MS_CELL - 1, MS_CELL - 1, 0xAAB5C2);
        if (p->mine) {
            gfx_rect(xx + 6, yy + 6, 8, 8, 0x202020);
            gfx_rect(xx + 9, yy + 3, 2, 14, 0x202020);
            gfx_rect(xx + 3, yy + 9, 14, 2, 0x202020);
        } else if (p->count) {
            char n[2] = { (char)('0' + p->count), 0 };
            text_center(xx, yy + 2, MS_CELL - 1, n, colors[p->count]);
        }
    } else {
        gfx_rect(xx, yy, MS_CELL - 1, MS_CELL - 1, 0xB9C9D9);
        gfx_rect(xx + 1, yy + 1, MS_CELL - 3, 2, 0xFFFFFF);
        gfx_rect(xx + 1, yy + 1, 2, MS_CELL - 3, 0xFFFFFF);
        gfx_rect(xx + 1, yy + MS_CELL - 3, MS_CELL - 3, 2, 0x71849A);
        gfx_rect(xx + MS_CELL - 3, yy + 1, 2, MS_CELL - 3, 0x71849A);
        if (p->flag) {
            gfx_rect(xx + 9, yy + 4, 2, 12, 0x26384A);
            gfx_rect(xx + 5, yy + 4, 8, 6, 0xD93434);
            gfx_rect(xx + 6, yy + 15, 8, 2, 0x26384A);
        }
    }
}

void minesweeper_draw(int x, int y)
{
    char info[48];
    int c, r, bx = x + MS_X, by = y + MS_Y;
    int seconds = elapsed_seconds();

    gfx_text(x + 18, y + GLASS_TITLE_H + 12,
             "MINESWEEPER", 0x183A5B);
    gfx_text(x + 18, y + GLASS_TITLE_H + 34,
             "Right-click / F: flag   R: restart   1/2/3: difficulty", 0x48627C);

    /* level selector */
    gfx_blend_rect(x + 18, y + GLASS_TITLE_H + 55, 66, 22, board_w == 9 ? 0xA9D3F5 : 0xDCE8F2, 220);
    gfx_blend_rect(x + 90, y + GLASS_TITLE_H + 55, 66, 22, board_w == 16 ? 0xA9D3F5 : 0xDCE8F2, 220);
    gfx_blend_rect(x + 162, y + GLASS_TITLE_H + 55, 66, 22, board_w == 30 ? 0xA9D3F5 : 0xDCE8F2, 220);
    gfx_frame(x + 18, y + GLASS_TITLE_H + 55, 66, 22, 0xFFFFFF);
    gfx_frame(x + 90, y + GLASS_TITLE_H + 55, 66, 22, 0xFFFFFF);
    gfx_frame(x + 162, y + GLASS_TITLE_H + 55, 66, 22, 0xFFFFFF);
    gfx_text(x + 35, y + GLASS_TITLE_H + 58, "easy", 0x183A5B);
    gfx_text(x + 103, y + GLASS_TITLE_H + 58, "medium", 0x183A5B);
    gfx_text(x + 181, y + GLASS_TITLE_H + 58, "expert", 0x183A5B);

    {
        int left = mine_total - flags;
        int n = 0;
        info[n++] = 'M'; info[n++] = 'i'; info[n++] = 'n'; info[n++] = 'e'; info[n++] = 's'; info[n++] = ':';
        info[n++] = ' ';
        if (left < 0) { info[n++] = '-'; left = -left; }
        if (left >= 100) info[n++] = (char)('0' + left / 100);
        if (left >= 10) info[n++] = (char)('0' + (left / 10) % 10);
        info[n++] = (char)('0' + left % 10);
        info[n++] = ' '; info[n++] = ' '; info[n++] = 'T'; info[n++] = 'i'; info[n++] = 'm'; info[n++] = 'e'; info[n++] = ':';
        info[n++] = ' ';
        if (seconds >= 100) info[n++] = (char)('0' + seconds / 100);
        if (seconds >= 10) info[n++] = (char)('0' + (seconds / 10) % 10);
        info[n++] = (char)('0' + seconds % 10);
        info[n] = 0;
    }
    gfx_text(bx, by - 18, info, 0x183A5B);

    for (r = 0; r < board_h; r++)
        for (c = 0; c < board_w; c++)
            draw_cell(x, y, c, r);

    if (game_over)
        text_center(x, by + board_h * MS_CELL + 8, board_w * MS_CELL,
                    won ? "you win! press r to play again" : "boom! press r to retry",
                    won ? 0x187A35 : 0xB02020);
}

int minesweeper_click(int mx, int my, int x, int y, int button)
{
    int c, r, rx = mx - x, ry = my - y;
    if (ry >= GLASS_TITLE_H + 55 && ry < GLASS_TITLE_H + 77) {
        if (rx >= 18 && rx < 84) set_level(1);
        else if (rx >= 90 && rx < 156) set_level(2);
        else if (rx >= 162 && rx < 228) set_level(3);
        else return 0;
        ms_new_game();
        return 1;
    }

    if (mx < x + MS_X || my < y + MS_Y) return 0;
    c = (mx - x - MS_X) / MS_CELL;
    r = (my - y - MS_Y) / MS_CELL;
    if (!inside_board(c, r)) return 0;
    selected_c = c;
    selected_r = r;
    if (button == 2) {
        toggle_flag(c, r);
        return 1;
    }
    if (game_over || board[r][c].flag || board[r][c].open) return 0;
    if (first_click) {
        place_mines(c, r);
        start_tick = timer_seconds();
    }
    reveal(c, r);
    check_win();
    return 1;
}

int minesweeper_key(int key)
{
    if ((key == 'f' || key == 'F') && selected_c >= 0 && selected_r >= 0) {
        toggle_flag(selected_c, selected_r);
        return 1;
    }
    if (key == 'r' || key == 'R') { ms_new_game(); return 1; }
    if (key == '1' || key == '2' || key == '3') {
        set_level(key - '0');
        ms_new_game();
        return 1;
    }
    return 0;
}
