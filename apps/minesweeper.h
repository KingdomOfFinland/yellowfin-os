#ifndef YF_MINESWEEPER_H
#define YF_MINESWEEPER_H

#include "glass.h"

#define MINESWEEPER_W 650
#define MINESWEEPER_H (GLASS_TITLE_H + 390)

void minesweeper_reset(void);
void minesweeper_draw(int x, int y);
int minesweeper_click(int mx, int my, int x, int y, int button);
int minesweeper_key(int key);

#endif
