#include "rundlg.h"
#include "graphics.h"
#include "mouse.h"

static void box(int x, int y, int w, int h, const char *title)
{
    gfx_blend_rect(x, y, w, h, 0x1A3A60, 215);
    gfx_frame(x, y, w, h, 0xC8E0F8);
    gfx_text(x + 12, y + 8, title, 0xFFFFFF);
    gfx_rect(x + 6, y + 28, w - 12, h - 34, 0xF0F0F0);
}

/* wait for a key, keeping the mouse cursor alive */
static int wait_key(int (*getk)(void))
{
    for (;;) {
        int k = getk();

        if (k > 0)
            return k;
        if (mouse_poll())
            mouse_cursor_update();
    }
}

static void show(void)
{
    gfx_flip();
    mouse_cursor_show();
}

int run_dialog(int (*getk)(void), char *out, int cap)
{
    int len = 0;
    int w = 400, h = 150, x = 16, y = (int)gfx_h() - h - 56;   /* bottom left */

    out[0] = 0;
    for (;;) {
        mouse_cursor_hide();
        box(x, y, w, h, "Run");
        gfx_text(x + 20, y + 42, "Type the name of a program,", 0x202020);
        gfx_text(x + 20, y + 60, "and Yellowfin will open it for you.", 0x202020);
        gfx_text(x + 20, y + 90, "Open:", 0x202020);
        gfx_rect(x + 70, y + 86, w - 90, 24, 0xFFFFFF);
        gfx_frame(x + 70, y + 86, w - 90, 24, 0x3A70B0);
        gfx_text(x + 76, y + 90, out, 0x000000);
        gfx_rect(x + 77 + gfx_text_width(out), y + 90, 1, 16, 0x000000);
        gfx_text(x + 20, y + 122, "Enter = OK     Esc = Cancel", 0x606060);
        show();

        int k = wait_key(getk);

        if (k == 27)
            return 0;
        if (k == '\n' || k == '\r')
            return len > 0;
        if (k == '\b' && len > 0)
            out[--len] = 0;
        else if (k >= 32 && k < 127 && len < cap - 1 && len < 30) {
            out[len++] = (char)k;
            out[len] = 0;
        }
    }
}

void fishver_show(int (*getk)(void))
{
    int w = 380, h = 190;
    int x = ((int)gfx_w() - w) / 2, y = ((int)gfx_h() - h) / 2;
    int k;

    mouse_cursor_hide();
    box(x, y, w, h, "About Yellowfin");
    gfx_text(x + 24, y + 46, "Yellowfin OS", 0x1A3A60);
    gfx_text(x + 24, y + 70, "Version 0.4 \"A Fishy Christmas\"", 0x202020);
    gfx_text(x + 24, y + 94, "Corn Kernel, i686", 0x202020);
    gfx_text(x + 24, y + 118, "A little different. A little fishy.", 0x202020);
    gfx_text(x + 24, y + 156, "Press Enter or Esc to close", 0x606060);
    show();

    do k = wait_key(getk);
    while (k != 27 && k != '\n' && k != '\r');
}