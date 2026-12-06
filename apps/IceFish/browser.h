#ifndef BROWSER_H
#define BROWSER_H

/* YellowFinOS text-first web browser. */
void browser_reset(void);
void browser_open(void);
void browser_draw(int x, int y, int w, int h);
int browser_click(int mx, int my, int x, int y, int w, int h);
int browser_key(int k);

#endif
