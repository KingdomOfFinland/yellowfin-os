#ifndef YF_CONTROL_HDR
#define YF_CONTROL_HDR

#define CONTROL_W 440
#define CONTROL_H 320

/* control_click() results */
enum { CTL_NONE, CTL_REDRAW, CTL_FISHVER, CTL_WALL = 10, CTL_RES = 20 };

void control_open(void);
void control_draw(int x, int y, int w, int h);   /* client area */
int  control_click(int mx, int my);

#endif