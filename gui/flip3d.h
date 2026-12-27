#ifndef FLIP3D_H
#define FLIP3D_H
#include <stdint.h>

#define FLIP_MAX 10         /* windows that can be snapshotted */
#define FLIP_TW  480        /* biggest half-size snapshot */
#define FLIP_TH  300

void flip3d_reset(void);
/* save a half-size copy of the back buffer area (x,y,w,h) as window n */
void flip3d_capture(int n, int slot, int x, int y, int w, int h);
/* draw the stack; 'front' is the capture index shown nearest */
void flip3d_draw(int front, int count);
int  flip3d_slot(int n);
/* Alt+Tab grid with snapshot 'sel' highlighted */
void alttab_draw(int sel, int count, const char *title);

#endif