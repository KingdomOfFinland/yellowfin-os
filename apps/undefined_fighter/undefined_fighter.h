#ifndef UNDEFINED_FIGHTER_H
#define UNDEFINED_FIGHTER_H

/* Native Undefined Fighter client for YellowfinOS. */
void uf_open(void);
void uf_draw(int x, int y, int w, int h);
int  uf_key(int key);
int  uf_tick(void);

#endif
