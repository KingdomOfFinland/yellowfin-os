/* setup.c - graphical YellowFin OS Setup (a wiman window).

   Uses install_probe() / install_run() unchanged. install_run() blocks, so the progress
   callback repaints the window itself and flips the back buffer; the wizard cannot be
   dragged or closed while it is writing, which is what you want during an install. */

#include "setup.h"
#include "install.h"
#include "payload.h"
#include "graphics.h"

#ifndef KEY_UP
#define KEY_UP   0x80
#define KEY_DOWN 0x81
#endif

/* ------------------------------------------------------------------------------------
   ADAPTER: the only code that touches graphics.h. If your signatures differ (argument
   order, colour format), fix these four functions and nothing else needs to change.
   Assumed: colours are 0x00RRGGBB, gfx_rect(x,y,w,h,colour), gfx_text(x,y,str,colour),
   gfx_text_width(str), gfx_flip().
   ------------------------------------------------------------------------------------ */
static void su_fill(int x, int y, int w, int h, uint32_t c) { gfx_rect(x, y, w, h, c); }
static void su_text(int x, int y, const char *s, uint32_t c) { gfx_text(x, y, s, c); }
static int  su_textw(const char *s) { return gfx_text_width(s); }
static void su_flip(void) { gfx_flip(); }

#define C_BG     0x00F0F0F0
#define C_WHITE  0x00FFFFFF
#define C_TEXT   0x00202020
#define C_DIS    0x00909090
#define C_HEAD   0x00003399
#define C_WARN   0x00B02020
#define C_GOOD   0x00208020
#define C_LINE   0x00A0A0A0
#define C_BTN    0x00E1E1E1
#define C_BTNB   0x00707070
#define C_SEL    0x003399FF
#define C_BAR_BG 0x00D0D0D0
#define C_BAR    0x0030B040

enum { S_UNAVAIL, S_WELCOME, S_DISK, S_CONFIRM, S_INSTALL, S_DONE, S_ERROR };
enum { B_BACK, B_NEXT, B_CANCEL };

#define NSTEPS 5
static const char *const steps[NSTEPS] = {
    "Checking disk",
    "Copying Corn Kernel",
    "Formatting FTFS filesystem",
    "Copying Shark Loader",
    "Verifying installation"
};

static int state;
static int sel, ndisk, last_err;
static struct inst_disk disks[INST_MAX_DISKS];

static int cur_step = -1, cur_pct, drawn_pct = -100, drawn_step = -2;

/* client rectangle of the last setup_draw() */
static int cx, cy, cw, ch;

/* ---------- small helpers ---------- */
static void ctext(int x, int w, int y, const char *s, uint32_t c)
{
    su_text(x + (w - su_textw(s)) / 2, y, s, c);
}

static int put_uint(char *out, uint32_t v)
{
    char t[11];
    int n = 0, i = 0;

    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[i++] = t[--n];
    out[i] = 0;
    return i;
}

static void fmt_mb(char *out, uint32_t mb)
{
    int n = put_uint(out, mb);
    out[n++] = ' '; out[n++] = 'M'; out[n++] = 'B'; out[n] = 0;
}

/* "Primary master - 1234 MB" (out: at least 48 bytes) */
static void disk_line(char *out, const struct inst_disk *d)
{
    int n = 0;
    const char *s = d->name;

    while (*s) out[n++] = *s++;
    out[n++] = ' '; out[n++] = '-'; out[n++] = ' ';
    fmt_mb(out + n, d->sectors / 2048);
}

static void bar(int x, int y, int w, int pct)
{
    int f;

    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    f = (w - 2) * pct / 100;
    su_fill(x, y, w, 16, C_LINE);
    su_fill(x + 1, y + 1, w - 2, 14, C_BAR_BG);
    if (f > 0) su_fill(x + 1, y + 1, f, 14, C_BAR);
}

/* ---------- buttons ---------- */
static const char *btn_label(int b)
{
    switch (state) {
    case S_WELCOME: return b == B_NEXT ? "Next >" : b == B_CANCEL ? "Cancel" : 0;
    case S_DISK:    return b == B_BACK ? "< Back" : b == B_NEXT ? "Next >" : "Cancel";
    case S_CONFIRM: return b == B_BACK ? "< Back" : b == B_NEXT ? "Install" : "Cancel";
    case S_DONE:
    case S_ERROR:
    case S_UNAVAIL: return b == B_NEXT ? "Close" : 0;
    default:        return 0;               /* S_INSTALL: no buttons */
    }
}

static int btn_enabled(int b)
{
    if (!btn_label(b)) return 0;
    if (state == S_DISK && b == B_NEXT)
        return ndisk > 0 && disks[sel].usable;
    return 1;
}

static void btn_rect(int b, int *x, int *y, int *w, int *h)
{
    *w = 96; *h = 28;
    *y = cy + ch - 44;
    *x = cx + cw - 16 - *w - (2 - b) * (*w + 8);   /* back, next, cancel from the right */
}

static void draw_button(int b)
{
    const char *l = btn_label(b);
    int x, y, w, h;

    if (!l) return;
    btn_rect(b, &x, &y, &w, &h);
    su_fill(x, y, w, h, (b == B_NEXT && btn_enabled(b)) ? C_SEL : C_BTNB);
    su_fill(x + 1, y + 1, w - 2, h - 2, C_BTN);
    ctext(x, w, y + 6, l, btn_enabled(b) ? C_TEXT : C_DIS);
}

/* ---------- pages ---------- */
static void header(const char *title, const char *sub)
{
    su_fill(cx, cy, cw, 56, C_WHITE);
    su_fill(cx, cy + 56, cw, 1, C_LINE);
    su_text(cx + 20, cy + 8, title, C_HEAD);
    su_text(cx + 20, cy + 30, sub, C_TEXT);
}

static void page_unavail(void)
{
    header("Setup is not available", "Setup needs the YellowFin boot image.");
    ctext(cx, cw, cy + 100, "Boot from the ISO or yellowfin.img,", C_TEXT);
    ctext(cx, cw, cy + 124, "not with QEMU's -kernel option.", C_TEXT);
}

static void page_welcome(void)
{
    header("Welcome to YellowFin OS Setup", "This wizard installs YellowFin OS on a disk.");
    ctext(cx, cw, cy + 100, "><(((('>", C_HEAD);
    ctext(cx, cw, cy + 140, "Setup will copy the Corn Kernel and the Shark Loader", C_TEXT);
    ctext(cx, cw, cy + 162, "to a disk and create an FTFS filesystem on it.", C_TEXT);
    ctext(cx, cw, cy + 210, "Click Next to continue.", C_TEXT);
}

static void page_disk(void)
{
    int i;

    header("Where do you want to install Yellowfin OS?", "Choose a disk. Setup will erase it.");

    if (ndisk == 0)
        su_text(cx + 24, cy + 80, "No ATA disks found.", C_WARN);

    for (i = 0; i < ndisk; i++) {
        int y = cy + 76 + i * 28, x = cx + 24, w = cw - 48;
        char sz[16];
        uint32_t fg = disks[i].usable ? C_TEXT : C_DIS;

        if (i == sel) { su_fill(x, y, w, 26, C_SEL); fg = C_WHITE; }
        else          { su_fill(x, y, w, 26, C_WHITE); su_fill(x, y + 25, w, 1, C_BG); }

        fmt_mb(sz, disks[i].sectors / 2048);
        su_text(x + 10, y + 5, disks[i].name, fg);
        su_text(x + 190, y + 5, sz, fg);
        if (disks[i].note)
            su_text(x + 290, y + 5, disks[i].note, fg);
    }
    su_text(cx + 24, cy + ch - 84, "UP / DOWN choose, ENTER = Next", C_DIS);
}

static void page_confirm(void)
{
    char line[48];

    header("Ready to install", "Review your choice, then click Install.");
    disk_line(line, &disks[sel]);

    ctext(cx, cw, cy + 90, "WARNING", C_WARN);
    ctext(cx, cw, cy + 120, "All data on this disk will be erased:", C_WARN);
    ctext(cx, cw, cy + 156, line, C_HEAD);
    ctext(cx, cw, cy + 210, "Click Install to begin.", C_TEXT);
}

static void page_install(void)
{
    int i, total = (cur_step < 0 ? 0 : cur_step * 100 + cur_pct) / NSTEPS;
    char pc[8];

    header("Installing YellowFin OS", "Please wait. Do not turn off the computer.");

    for (i = 0; i < NSTEPS; i++) {
        int y = cy + 72 + i * 22;
        su_text(cx + 40, y, steps[i], i == cur_step ? C_TEXT : C_DIS);
        if (i == cur_step)  su_text(cx + 24, y, ">", C_HEAD);
        if (i < cur_step)   su_text(cx + cw - 70, y, "OK", C_GOOD);
    }

    su_text(cx + 24, cy + 196, "Current step", C_HEAD);
    bar(cx + 24, cy + 218, cw - 110, cur_pct);
    put_uint(pc, (uint32_t)cur_pct); pc[(cur_pct > 99) ? 3 : (cur_pct > 9) ? 2 : 1] = '%';
    pc[(cur_pct > 99) ? 4 : (cur_pct > 9) ? 3 : 2] = 0;
    su_text(cx + cw - 76, cy + 217, pc, C_TEXT);

    su_text(cx + 24, cy + 250, "Total", C_HEAD);
    bar(cx + 24, cy + 272, cw - 110, total);
    put_uint(pc, (uint32_t)total); pc[(total > 99) ? 3 : (total > 9) ? 2 : 1] = '%';
    pc[(total > 99) ? 4 : (total > 9) ? 3 : 2] = 0;
    su_text(cx + cw - 76, cy + 271, pc, C_TEXT);
}

static void page_done(void)
{
    char line[48];

    header("Setup complete", "YellowFin OS was installed.");
    disk_line(line, &disks[sel]);

    ctext(cx, cw, cy + 90, "><(((('>", C_HEAD);
    ctext(cx, cw, cy + 130, "YellowFin OS was installed on:", C_TEXT);
    ctext(cx, cw, cy + 154, line, C_HEAD);
    ctext(cx, cw, cy + 200, "Restart and boot from that disk", C_TEXT);
    ctext(cx, cw, cy + 222, "to start your new YellowFin OS.", C_TEXT);
}

static void page_error(void)
{
    header("Setup failed", "Installation did not finish.");
    ctext(cx, cw, cy + 100, install_error(last_err), C_WARN);
    ctext(cx, cw, cy + 150, "The disk was not made bootable.", C_TEXT);
}

/* ---------- public API ---------- */
void setup_open(void)
{
    state = payload_ok() ? S_WELCOME : S_UNAVAIL;
    sel = 0;
    ndisk = 0;
    last_err = 0;
    cur_step = -1;
    cur_pct = 0;
}

void setup_draw(int x, int y, int w, int h)
{
    int b;

    cx = x; cy = y; cw = w; ch = h;

    su_fill(cx, cy, cw, ch, C_BG);

    switch (state) {
    case S_UNAVAIL: page_unavail(); break;
    case S_WELCOME: page_welcome(); break;
    case S_DISK:    page_disk();    break;
    case S_CONFIRM: page_confirm(); break;
    case S_INSTALL: page_install(); break;
    case S_DONE:    page_done();    break;
    case S_ERROR:   page_error();   break;
    }

    if (state != S_INSTALL) {
        su_fill(cx, cy + ch - 52, cw, 1, C_LINE);
        for (b = 0; b < 3; b++) draw_button(b);
    }
}

/* called by install_run() as it works; repaints the window and flips */
static void ui_progress(int step, int pct)
{
    if (step == drawn_step && pct < 100 && pct - drawn_pct < 2 && pct >= drawn_pct)
        return;                         /* throttle: 720p flips are not free */

    cur_step = step;
    cur_pct = pct;
    drawn_step = step;
    drawn_pct = pct;

    setup_draw(cx, cy, cw, ch);
    su_flip();
}

static int start_install(void)
{
    int err;

    state = S_INSTALL;
    cur_step = -1;
    cur_pct = 0;
    drawn_step = -2;
    drawn_pct = -100;
    ui_progress(0, 0);

    err = install_run(&disks[sel], ui_progress);

    if (err == INST_OK) {
        state = S_DONE;
    } else {
        state = S_ERROR;
        last_err = err;
    }
    return SETUP_REDRAW;
}

static int act(int b)
{
    if (!btn_enabled(b)) return SETUP_NONE;

    switch (state) {
    case S_UNAVAIL:
    case S_DONE:
    case S_ERROR:
        return SETUP_CLOSE;

    case S_WELCOME:
        if (b == B_CANCEL) return SETUP_CLOSE;
        ndisk = install_probe(disks, INST_MAX_DISKS);
        sel = 0;
        {
            int i;
            for (i = 0; i < ndisk; i++)
                if (disks[i].usable) { sel = i; break; }
        }
        state = S_DISK;
        return SETUP_REDRAW;

    case S_DISK:
        if (b == B_CANCEL) return SETUP_CLOSE;
        state = (b == B_BACK) ? S_WELCOME : S_CONFIRM;
        return SETUP_REDRAW;

    case S_CONFIRM:
        if (b == B_CANCEL) return SETUP_CLOSE;
        if (b == B_BACK) { state = S_DISK; return SETUP_REDRAW; }
        return start_install();
    }
    return SETUP_NONE;
}

int setup_key(uint8_t k)
{
    if (state == S_INSTALL) return SETUP_NONE;

    if (state == S_DISK) {
        if (k == KEY_UP && sel > 0)            { sel--; return SETUP_REDRAW; }
        if (k == KEY_DOWN && sel < ndisk - 1)  { sel++; return SETUP_REDRAW; }
    }

    if (k == '\n') return act(B_NEXT);
    if (k == 27) {
        if (state == S_DONE || state == S_ERROR || state == S_UNAVAIL)
            return SETUP_CLOSE;
        return act(B_CANCEL);
    }
    return SETUP_NONE;
}

int setup_click(int mx, int my)
{
    int b, i;

    if (state == S_INSTALL) return SETUP_NONE;

    for (b = 0; b < 3; b++) {
        int x, y, w, h;
        if (!btn_label(b)) continue;
        btn_rect(b, &x, &y, &w, &h);
        if (mx >= x && mx < x + w && my >= y && my < y + h)
            return act(b);
    }

    if (state == S_DISK) {
        for (i = 0; i < ndisk; i++) {
            int y = cy + 76 + i * 28;
            if (mx >= cx + 24 && mx < cx + cw - 24 && my >= y && my < y + 26) {
                if (sel != i) { sel = i; return SETUP_REDRAW; }
                return SETUP_NONE;
            }
        }
    }
    return SETUP_NONE;
}
