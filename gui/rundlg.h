#ifndef RUNDLG_H
#define RUNDLG_H

/* getk = the desktop's non-blocking key poll */
int  run_dialog(int (*getk)(void), char *out, int cap);   /* 1 = Enter pressed */
void fishver_show(int (*getk)(void));

#endif