/* gui/widget.h - Yellowfin desktop widgets (Win7-gadget style)
 *
 * Widgets live on the desktop between the icons and the windows.
 * A widget TYPE describes how to draw/click one kind of widget (clock,
 * RSS feeds, ...). A widget is one placed instance of a type.
 * Colors passed to the helpers are 0xRRGGBB (same as gfx_text).
 */
#ifndef WIDGET_H
#define WIDGET_H

#define WIDGET_MAX        8      /* widgets on the desktop at once */
#define WIDGET_TYPES_MAX  8      /* registered widget types */

struct widget;

typedef struct widget_type {
    const char *name;                 /* shown in the Widgets menu */
    int w, h;                         /* size in pixels */
    void (*init)(struct widget *w);   /* optional: called when added */
    void (*draw)(struct widget *w, int x, int y);   /* x,y = top-left on screen */
    int  (*click)(struct widget *w, int lx, int ly);/* local coords; return 1 if handled,
                                                       0 = let the framework start a drag */
    int  (*tick)(struct widget *w);   /* optional: every desktop loop; return 1 = redraw needed */
    void (*destroy)(struct widget *w);/* optional: called when closed */
} widget_type_t;

typedef struct widget {
    int used;
    const widget_type_t *type;
    int x, y;                         /* top-left on screen */
    int hover;                        /* mouse is over it */
    int user[8];                      /* scratch ints for the widget type */
    void *data;                       /* scratch pointer for the widget type */
} widget_t;

/* ---- framework ---- */
void      widget_init(void);                       /* call once at desktop start */
int       widget_register(const widget_type_t *t); /* returns type index or -1 */
int       widget_type_count(void);
const widget_type_t *widget_type_get(int index);   /* for the ctxmenu Widgets list */

widget_t *widget_add(int type_index, int x, int y);/* NULL if full / bad type */
void      widget_remove(widget_t *w);
widget_t *widget_at(int mx, int my);               /* topmost widget under point */

int       widget_tick(void);                       /* 1 if anything needs a redraw */
void      widget_draw_all(void);                   /* after icons, before windows */

/* Mouse hooks. button: 1 = left, 2 = right. down: 1 = pressed, 0 = released.
 * widget_mouse_move returns 1 if something changed (hover or drag moved).
 * widget_mouse_button returns 1 if a widget took the event.
 * Pass mx = my = -1 to say "the pointer is over something else". */
int       widget_mouse_move(int mx, int my);
int       widget_mouse_button(int mx, int my, int button, int down);
int       widget_dragging(void);
void      widget_dirty_rect(int *x, int *y, int *w, int *h);  /* area to redraw after a drag step */

/* ---- helpers for widget types ---- */
void      widget_draw_panel(int x, int y, int w, int h);  /* dark glass rounded panel */
void      widget_text_ellipsis(int x, int y, int maxw, const char *s, unsigned int rgb);

/* Built-in test widget, registered by widget_init(). */
extern const widget_type_t widget_type_test;
extern const widget_type_t widget_type_rss;

#endif