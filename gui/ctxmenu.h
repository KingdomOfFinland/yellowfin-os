#ifndef CTXMENU_H
#define CTXMENU_H

/* Reusable Win7-style right-click menu. One menu is open at a time.
   label == 0 makes a separator line. Item ids must be >= 0. */

#define CTXF_DISABLED 1

/* return values of ctx_click() / ctx_key() when no item was picked */
#define CTX_OUTSIDE (-1)   /* menu was closed without a choice */
#define CTX_STAY    (-2)   /* menu is still open */

extern const char *const ctx_ico_screen[];
extern const char *const ctx_ico_widgets[];
extern const char *const ctx_ico_personalize[];

struct ctx_item {
    const char *label;
    int id;
    int flags;
    const char *const *icon;   /* XPM or NULL */
};

/* items must stay valid while the menu is open (use a static array) */
void ctx_open(int x, int y, const struct ctx_item *items, int n);
void ctx_close(void);
int  ctx_is_open(void);

void ctx_draw(void);                              /* draws into the back buffer */
void ctx_rect(int *x, int *y, int *w, int *h);    /* screen area it covers, shadow included */

int  ctx_hover(int mx, int my);   /* updates the highlight; 1 if it changed */
int  ctx_click(int mx, int my);   /* item id (menu closes), CTX_OUTSIDE (closes) or CTX_STAY */
int  ctx_key(int k);              /* Esc, Enter, 0x80 up, 0x81 down; same return values */

#endif
