#ifndef MSGBOX_H
#define MSGBOX_H

/* window-manager kind for message boxes (must differ from the WIN_* values in deskt.c) */
#define WIN_MSGBOX 20

/* icon types */
#define MB_ERROR 0
#define MB_INFO  1
#define MB_WARN  2

/* Call once from desktop_run(), after the xpm_load calls and before any image is
   shown: decodes the three PNG icons into private buffers. Safe if files are missing. */
void msgbox_init(void);

/* Opens a message box window. Text may contain '\n' (max 6 lines).
   Only one message box is open at a time; a new call replaces the text.
   Call redraw() afterwards if you are not already inside the desktop loop. */
void msgbox_show(int icon, const char *title, const char *text);

/* x, y, w, h = the whole window rect (title bar included) */
void msgbox_draw(int x, int y, int w, int h);

/* returns 1 when the box should close (OK pressed), 0 otherwise */
int  msgbox_click(int mx, int my, int x, int y, int w, int h);

/* Enter/Esc/Space close the box: returns 1 if the key was used and the box should close */
int  msgbox_key(int k);

#endif