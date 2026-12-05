#ifndef SETUP_H
#define SETUP_H

#include <stdint.h>

/* Graphical YellowFin OS Setup, drawn inside a wiman window.
   Suggested window size: SETUP_W x SETUP_H (client area is below the glass title bar). */
#define SETUP_WIN_W 580
#define SETUP_WIN_H 420

/* return values of setup_key() / setup_click() */
#define SETUP_NONE   0   /* nothing happened                         */
#define SETUP_REDRAW 1   /* state changed, redraw the window         */
#define SETUP_CLOSE  2   /* user finished or cancelled: close window */

/* Reset to the first page. Call when the window is opened. */
void setup_open(void);

/* Draw into the client area whose top-left is (x,y), size w x h. */
void setup_draw(int x, int y, int w, int h);

int  setup_key(uint8_t k);
int  setup_click(int mx, int my);

#endif
