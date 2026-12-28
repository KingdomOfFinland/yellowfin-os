/* explorer.c - Fish Explorer v3
   Directory-aware FTFS v3 file manager for YellowFinOS.
   The entry API copies a full on-disk name field, so list buffers are 32 bytes. */

#include "explorer.h"
#include "glass.h"
#include "ftfs.h"
#include "img.h"
#include "cp437.h"

#define ROW_H       22
#define PAD         12
#define TOOL_H      22
#define BTN_W       52
#define BTN_GAP      4
#define NAV_W       154
#define NAV_GAP      10
#define NAV_ROW_H    22
#define SB_W        16
#define NAME_DISK   32
#define MAX_ITEMS   FTFS_TABLE_CAP
#define HIST_MAX    16
#define VIEW_MAX    8192
#define VIEW_LINES  1024
#define MONO_W       8
#define MONO_H      16

enum { MODE_LIST, MODE_VIEW, MODE_IMAGE };
enum { PROMPT_NONE, PROMPT_NEW, PROMPT_RENAME, PROMPT_MOVE, PROMPT_COPY };

static int mode, selected = -1, scroll, visible = 1, item_count;
static int pending_delete = -1;
static int prompt_mode, prompt_len;
static char prompt[FTFS_PATH_LEN];
static char status[80];
static char current[FTFS_PATH_LEN];

/* Library views: virtual folders filled by searching the whole disk. */
enum { LIB_NONE, LIB_ALL, LIB_PICS, LIB_DOCS };
#define LIB_MAX 192
static int lib_kind, lib_count;
static char lib_path[LIB_MAX][FTFS_PATH_LEN];

/* Navigation pane state. */
#define EXP_MAX 12
static char exp_list[EXP_MAX][FTFS_PATH_LEN];
static int exp_n, exp_next;
static unsigned char sec_open[4];
static int nav_scroll;

/* Navigation history. */
static char history[HIST_MAX][FTFS_PATH_LEN];
static int history_count, history_pos;

/* Read-only text viewer. */
static u8 view_buf[VIEW_MAX];
static u16 view_offsets[VIEW_LINES];
static int view_len, view_lines, view_scroll, view_cols, view_truncated;
static char view_name[NAME_DISK];
static gfx_image view_img;

static int is_image_name(const char *n)
{
    int len = 0;
    const char *e;

    while (n[len]) len++;
    if (len < 5) return 0;
    e = n + len - 4;
    if (e[0] != '.') return 0;
    return ((e[1] | 32) == 'p' && (e[2] | 32) == 'n' && (e[3] | 32) == 'g') ||
           ((e[1] | 32) == 'b' && (e[2] | 32) == 'm' && (e[3] | 32) == 'p') ||
           ((e[1] | 32) == 'j' && (e[2] | 32) == 'p' && (e[3] | 32) == 'g');
}

/* ---- small helpers ---- */

static int inside(int px, int py, int x, int y, int w, int h)
{
    return px >= x && py >= y && px < x + w && py < y + h;
}

static char *append(char *d, const char *s)
{
    while (*s) *d++ = *s++;
    return d;
}

static char *append_u(char *d, u32 n)
{
    char t[11];
    int i = 0;
    if (!n) *d++ = '0';
    while (n) { t[i++] = (char)('0' + n % 10); n /= 10; }
    while (i) *d++ = t[--i];
    return d;
}

static void str_copy(char *d, const char *s, int cap)
{
    int i = 0;
    if (!cap) return;
    while (s && s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static int str_len(const char *s)
{
    int n = 0;
    while (s && s[n]) n++;
    return n;
}

static void set_status(const char *s)
{
    str_copy(status, s, sizeof(status));
}

static int path_join(char *out, const char *dir, const char *leaf)
{
    int n = 0, i = 0;
    while (dir && dir[n]) {
        if (n >= FTFS_PATH_LEN - 1) return 0;
        out[n] = dir[n]; n++;
    }
    if (n && out[n - 1] != '/') {
        if (n >= FTFS_PATH_LEN - 1) return 0;
        out[n++] = '/';
    }
    while (leaf && leaf[i]) {
        if (n >= FTFS_PATH_LEN - 1) return 0;
        out[n++] = leaf[i++];
    }
    out[n] = 0;
    return 1;
}

static int selected_path(char *out)
{
    char name[NAME_DISK];
    u32 size;
    int is_dir;
    if (lib_kind) {
        if (selected < 0 || selected >= lib_count) return 0;
        str_copy(out, lib_path[selected], FTFS_PATH_LEN);
        return 1;
    }
    if (selected < 0 ||
        ftfs_entry_ex(current, selected, name, &size, &is_dir) != 0)
        return 0;
    return path_join(out, current, name);
}

static int get_entry(int index, char *name, u32 *size, int *is_dir)
{
    if (lib_kind) {
        const char *p, *q, *leaf;

        if (index < 0 || index >= lib_count) return 0;
        p = lib_path[index];
        leaf = p;
        for (q = p; *q; q++)
            if (*q == '/') leaf = q + 1;
        str_copy(name, leaf, NAME_DISK);
        if (ftfs_stat(p, size, is_dir) != FTFS_OK) { *size = 0; *is_dir = 0; }
        return 1;
    }
    return ftfs_entry_ex(current, index, name, size, is_dir) == 0;
}

static void refresh_count(void)
{
    char name[NAME_DISK];
    u32 size;
    int is_dir;
    if (lib_kind) {
        item_count = lib_count;
    } else {
        item_count = 0;
        while (item_count < MAX_ITEMS &&
               get_entry(item_count, name, &size, &is_dir))
            item_count++;
    }
    if (selected >= item_count) selected = item_count - 1;
    if (selected < -1) selected = -1;
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static const char *leaf_of(const char *p)
{
    const char *q, *leaf = p;
    for (q = p; *q; q++)
        if (*q == '/') leaf = q + 1;
    return leaf;
}

/* ---- tree expansion state ---- */

static int exp_find(const char *p)
{
    int i;
    for (i = 0; i < exp_n; i++)
        if (str_eq(exp_list[i], p)) return i;
    return -1;
}

static int is_exp(const char *p) { return exp_find(p) >= 0; }

static void exp_set(const char *p)
{
    int idx;
    if (exp_find(p) >= 0) return;
    if (exp_n < EXP_MAX) idx = exp_n++;
    else { idx = exp_next; exp_next = (exp_next + 1) % EXP_MAX; }
    str_copy(exp_list[idx], p, FTFS_PATH_LEN);
}

static void exp_toggle(const char *p)
{
    int i = exp_find(p);
    if (i < 0) { exp_set(p); return; }
    str_copy(exp_list[i], exp_list[exp_n - 1], FTFS_PATH_LEN);
    exp_n--;
    if (exp_next >= exp_n) exp_next = 0;
}

/* open every folder above this path so it is visible in the tree */
static void nav_reveal(const char *path)
{
    char p[FTFS_PATH_LEN];
    int i = 0;

    exp_set("");
    while (path[i]) {
        if (path[i] == '/' && i > 0) {
            str_copy(p, path, i + 1);
            exp_set(p);
        }
        i++;
    }
}

static void nav_init(void)
{
    exp_n = 0;
    exp_next = 0;
    exp_set("");
    sec_open[0] = 1;
    sec_open[1] = 1;
    sec_open[2] = 1;
    sec_open[3] = 0;
    nav_scroll = 0;
    lib_kind = 0;
    lib_count = 0;
}

/* ---- library views ---- */

static int lib_ext_is(const char *n, const char *e)
{
    int len = str_len(n), el = str_len(e), i;
    if (len <= el + 1 || n[len - el - 1] != '.') return 0;
    for (i = 0; i < el; i++)
        if ((n[len - el + i] | 32) != e[i]) return 0;
    return 1;
}

static int lib_match(int kind, const char *n)
{
    if (kind == LIB_ALL) return 1;
    if (kind == LIB_PICS) return lib_ext_is(n, "png") || lib_ext_is(n, "bmp") || lib_ext_is(n, "jpg");
    return lib_ext_is(n, "txt") || lib_ext_is(n, "md") ||
           lib_ext_is(n, "log") || lib_ext_is(n, "cfg");
}

static void lib_walk(const char *dir, int depth, int kind)
{
    char name[NAME_DISK], path[FTFS_PATH_LEN];
    u32 size;
    int is_dir, i;

    for (i = 0; i < MAX_ITEMS && lib_count < LIB_MAX; i++) {
        if (ftfs_entry_ex(dir, i, name, &size, &is_dir) != 0) break;
        if (!path_join(path, dir, name)) continue;
        if (is_dir) {
            if (depth < 6) lib_walk(path, depth + 1, kind);
        } else if (lib_match(kind, name)) {
            str_copy(lib_path[lib_count++], path, FTFS_PATH_LEN);
        }
    }
}

static void lib_build(int kind)
{
    lib_count = 0;
    lib_walk("", 0, kind);
}

/* folder that holds library entry idx, shortened to fit a column */
static void lib_parent(int idx, char *out, int cap)
{
    const char *p = lib_path[idx];
    int n = str_len(p);

    while (n > 0 && p[n - 1] != '/') n--;
    if (n <= 1) { str_copy(out, "/", cap); return; }
    str_copy(out, p, n < cap ? n : cap);
}

static void clamp_scroll(void)
{
    int max = item_count - visible;
    if (max < 0) max = 0;
    if (scroll > max) scroll = max;
    if (scroll < 0) scroll = 0;
}

static void ensure_visible(void)
{
    if (selected < 0) return;
    if (selected < scroll) scroll = selected;
    if (selected >= scroll + visible) scroll = selected - visible + 1;
    clamp_scroll();
}

static int top_y(int y) { return y + GLASS_TITLE_H + 6; }

static void layout(int x, int y, int w, int h,
                   int *lx, int *toolbar_y, int *path_y,
                   int *head_y, int *list_y, int *lw, int *lh)
{
    *lx = x + PAD + NAV_W + NAV_GAP;
    *toolbar_y = top_y(y);
    *path_y = *toolbar_y + TOOL_H + 5;
    *head_y = *path_y + 27;
    *list_y = *head_y + 21;
    *lw = w - PAD * 2 - NAV_W - NAV_GAP - SB_W - 4;
    *lh = y + h - 38 - *list_y;
    if (*lh < ROW_H) *lh = ROW_H;
    visible = *lh / ROW_H;
    if (visible < 1) visible = 1;
}

static void draw_button(int x, int y, const char *label, int enabled)
{
    gfx_vgradient(x, y, BTN_W, TOOL_H,
                  enabled ? 0xF9FCFF : 0xE6EBF1,
                  enabled ? 0xC8D9EB : 0xDCE3EA);
    gfx_frame(x, y, BTN_W, TOOL_H, 0x9FB6CE);
    gfx_text(x + (BTN_W - gfx_text_width(label)) / 2, y + 3,
             label, enabled ? 0x14283E : 0x8FA3B8);
}

static int button_hit(int mx, int my, int x, int y)
{
    return inside(mx, my, x, y, BTN_W, TOOL_H);
}

/* ---- navigation ---- */

static void history_push(const char *path)
{
    int i;
    if (history_count && history_pos >= 0 &&
        history_pos < history_count &&
        !__builtin_strcmp(history[history_pos], path))
        return;

    if (history_pos + 1 < history_count)
        history_count = history_pos + 1;

    if (history_count == HIST_MAX) {
        for (i = 1; i < HIST_MAX; i++)
            str_copy(history[i - 1], history[i], FTFS_PATH_LEN);
        history_count--;
    }

    str_copy(history[history_count], path, FTFS_PATH_LEN);
    history_pos = history_count++;
}

static void navigate(const char *path, int remember)
{
    lib_kind = 0;
    nav_reveal(path);
    str_copy(current, path, FTFS_PATH_LEN);
    selected = -1;
    scroll = 0;
    pending_delete = -1;
    status[0] = 0;
    refresh_count();
    if (remember) history_push(current);
}

static void lib_open(int kind)
{
    current[0] = 0;
    lib_kind = kind;
    lib_build(kind);
    selected = -1;
    scroll = 0;
    pending_delete = -1;
    status[0] = 0;
    if (lib_count >= LIB_MAX) set_status("showing the first 192 matching files");
    refresh_count();
}

static void go_up(void)
{
    char p[FTFS_PATH_LEN];
    int n = str_len(current);
    if (!n) return;
    str_copy(p, current, sizeof(p));
    while (n > 0 && p[n - 1] != '/') n--;
    if (n > 0) n--;
    p[n] = 0;
    navigate(p, 1);
}

static void go_back(void)
{
    if (history_pos <= 0) return;
    history_pos--;
    navigate(history[history_pos], 0);
}

static void go_forward(void)
{
    if (history_pos + 1 >= history_count) return;
    history_pos++;
    navigate(history[history_pos], 0);
}

/* ---- file and folder icons ---- */

static void draw_file_icon(int x, int y)
{
    gfx_rect(x, y, 12, 15, 0xFFFFFF);
    gfx_frame(x, y, 12, 15, 0x5A7FA8);
    gfx_rect(x + 3, y + 4, 6, 1, 0x9FB6CE);
    gfx_rect(x + 3, y + 7, 6, 1, 0x9FB6CE);
    gfx_rect(x + 3, y + 10, 6, 1, 0x9FB6CE);
}

static void draw_folder_icon(int x, int y)
{
    gfx_rect(x + 1, y + 2, 7, 3, 0xE8BD62);
    gfx_rect(x, y + 5, 15, 10, 0xF4D27E);
    gfx_frame(x, y + 5, 15, 10, 0xB58A3A);
}

/* ---- viewer ---- */

static void rebuild_view_lines(int cols)
{
    int pos = 0;
    view_lines = 0;
    if (cols < 8) cols = 8;
    while (pos < view_len && view_lines < VIEW_LINES) {
        int col = 0;
        view_offsets[view_lines++] = (u16)pos;
        while (pos < view_len && col < cols && view_buf[pos] != '\n') {
            pos++; col++;
        }
        if (pos < view_len && view_buf[pos] == '\n') pos++;
    }
    view_cols = cols;
}

static void open_selected(void)
{
    char name[NAME_DISK], path[FTFS_PATH_LEN];
    u32 size;
    int is_dir, n, i;

    if (selected < 0 ||
        !get_entry(selected, name, &size, &is_dir) ||
        !selected_path(path))
        return;

    if (is_dir) {
        navigate(path, 1);
        return;
    }
	
    if (is_image_name(name)) {
        if (img_load(path, &view_img)) {
            str_copy(view_name, name, sizeof(view_name));
            mode = MODE_IMAGE;
        } else {
            set_status(img_error());
        }
        return;
    }

    n = ftfs_read_path(path, view_buf, VIEW_MAX);
    if (n < 0) {
        set_status("could not read the selected file");
        return;
    }

    str_copy(view_name, name, sizeof(view_name));
    for (i = 0; i < n; i++) {
        u8 c = view_buf[i];
        if (c == '\t' || c == '\r') view_buf[i] = ' ';
        else if (c < 32 && c != '\n') view_buf[i] = '.';
        else if (c > 126) view_buf[i] = '.';
    }
    view_len = n;
    view_truncated = size > VIEW_MAX;
    view_scroll = 0;
    view_cols = 0;
    view_lines = 0;
    mode = MODE_VIEW;
}

static void draw_view(int x, int y, int w, int h)
{
    int lx = x + PAD, ty = top_y(y), ly = ty + TOOL_H + 8;
    int lw = w - PAD * 2, lh = h - (ly - y) - 38;
    int cols = (lw - 12) / MONO_W, i, max_scroll;
    char line[180], *e;

    if (cols > 160) cols = 160;
    if (cols != view_cols) rebuild_view_lines(cols);
    if (view_lines < 1 && view_len == 0) view_lines = 0;

    draw_button(lx, ty, "Back", 1);
    gfx_text(lx + BTN_W + 12, ty + 3, view_name, 0x14283E);
    gfx_rect(lx, ly, lw, lh, 0xFFFFFF);
    gfx_frame(lx, ly, lw, lh, 0x9FB6CE);

    {
        int vis = (lh - 8) / MONO_H;
        if (vis < 1) vis = 1;
        max_scroll = view_lines - vis;
        if (max_scroll < 0) max_scroll = 0;
        if (view_scroll > max_scroll) view_scroll = max_scroll;
        if (view_scroll < 0) view_scroll = 0;
        if (!view_len) gfx_text(lx + 8, ly + 6, "(empty file)", 0x2A5A8A);

        for (i = 0; i < vis && view_scroll + i < view_lines; i++) {
            int p = view_offsets[view_scroll + i], n = 0;
            while (p + n < view_len && n < cols && view_buf[p + n] != '\n') {
                line[n] = (char)view_buf[p + n]; n++;
            }
            line[n] = 0;
            gfx_text_mono(lx + 5, ly + 4 + i * MONO_H, line, 0x14283E);
        }

        e = append_u(line, (u32)(view_lines ? view_scroll + 1 : 0));
        e = append(e, " - ");
        e = append_u(e, (u32)(view_scroll + vis < view_lines ?
                              view_scroll + vis : view_lines));
        e = append(e, " of ");
        e = append_u(e, (u32)view_lines);
        e = append(e, " lines");
        if (view_truncated) e = append(e, " (preview limited to 8 KB)");
        *e = 0;
        gfx_text(lx, y + h - 28, line, 0x2A5A8A);
    }
}

static void draw_image(int x, int y, int w, int h)
{
    int lx = x + PAD, ty = top_y(y), ly = ty + TOOL_H + 8;
    int lw = w - PAD * 2, lh = h - (ly - y) - 38;
    int dw = view_img.w, dh = view_img.h, aw = lw - 8, ah = lh - 8;
    int i, j;
    char line[40], *e;

    draw_button(lx, ty, "Back", 1);
    gfx_text(lx + BTN_W + 12, ty + 3, view_name, 0x14283E);

    for (j = 0; j < lh; j += 16)                 /* checkerboard under transparency */
        for (i = 0; i < lw; i += 16)
            gfx_rect(lx + i, ly + j, lw - i < 16 ? lw - i : 16,
                     lh - j < 16 ? lh - j : 16,
                     (((i >> 4) + (j >> 4)) & 1) ? 0xDDDDDD : 0xFFFFFF);
    gfx_frame(lx, ly, lw, lh, 0x9FB6CE);

    if (dw > 0 && dh > 0) {
        if (dw > aw || dh > ah) {                /* shrink to fit, keep aspect */
            if (dw * ah > dh * aw) { dh = dh * aw / dw; dw = aw; }
            else                   { dw = dw * ah / dh; dh = ah; }
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
        }
        if (dw == view_img.w && dh == view_img.h)
            gfx_blit(&view_img, lx + (lw - dw) / 2, ly + (lh - dh) / 2);
        else
            gfx_blit_scaled(&view_img, lx + (lw - dw) / 2, ly + (lh - dh) / 2, dw, dh);
    }

    e = append_u(line, (u32)view_img.w);
    e = append(e, " x ");
    e = append_u(e, (u32)view_img.h);
    e = append(e, " pixels");
    *e = 0;
    gfx_text(lx, y + h - 28, line, 0x2A5A8A);
}

/* ---- prompts and file operations ---- */

static void prompt_start(int kind, const char *message)
{
    prompt_mode = kind;
    prompt_len = 0;
    prompt[0] = 0;
    set_status(message);
}

static void prompt_cancel(void)
{
    prompt_mode = PROMPT_NONE;
    prompt_len = 0;
    prompt[0] = 0;
    status[0] = 0;
}

static void prompt_finish(void)
{
    char old_path[FTFS_PATH_LEN], new_path[FTFS_PATH_LEN];
    char name[NAME_DISK];
    u32 size;
    int is_dir, r = FTFS_ERR_PATH;

    if (!prompt_len) { prompt_cancel(); return; }

    if (prompt_mode == PROMPT_NEW) {
        if (path_join(new_path, current, prompt))
            r = ftfs_mkdir(new_path);
    } else if (prompt_mode == PROMPT_RENAME) {
        if (selected_path(old_path) && path_join(new_path, current, prompt))
            r = ftfs_rename(old_path, new_path);
    } else if (prompt_mode == PROMPT_MOVE || prompt_mode == PROMPT_COPY) {
        if (selected_path(old_path)) {
            if (prompt_mode == PROMPT_MOVE)
                r = ftfs_move(old_path, prompt);
            else
                r = ftfs_copy(old_path, prompt);
        }
    }

    prompt_cancel();
    if (r == 0) set_status("operation completed");
    else if (r == FTFS_ERR_EXISTS) set_status("an item with that name already exists");
    else if (r == FTFS_ERR_NOTEMPTY) set_status("folder is not empty");
    else if (r == FTFS_ERR_SPACE) set_status("not enough disk space");
    else if (r == FTFS_ERR_FULL) set_status("FTFS directory table is full");
    else set_status("operation failed - check the path and item type");

    (void)name; (void)size; (void)is_dir;
    refresh_count();
}

static void delete_selected(void)
{
    char path[FTFS_PATH_LEN], name[NAME_DISK];
    u32 size;
    int is_dir, r;

    if (!selected_path(path) ||
        !get_entry(selected, name, &size, &is_dir))
        return;

    if (pending_delete != selected) {
        pending_delete = selected;
        set_status("click Delete again to confirm");
        return;
    }

    pending_delete = -1;
    r = is_dir ? ftfs_rmdir(path) : ftfs_delete_path(path);
    if (r == 0 && lib_kind) lib_build(lib_kind);
    if (r == 0) set_status("item deleted");
    else if (r == FTFS_ERR_NOTEMPTY) set_status("folder is not empty");
    else set_status("could not delete item");
    selected = -1;
    refresh_count();
}

/* ---- lifecycle ---- */

void explorer_reset(void)
{
    mode = MODE_LIST;
    selected = -1;
    scroll = 0;
    item_count = 0;
    pending_delete = -1;
    prompt_cancel();
    nav_init();
    current[0] = 0;
    history_count = 0;
    history_pos = -1;
    history_push(current);
    status[0] = 0;
    refresh_count();
}

/* ---- Windows 7-style navigation pane ---- */

enum { NK_HEAD, NK_ITEM };
enum { NA_SEC, NA_PATH, NA_TREE, NA_LIB, NA_NET };
enum { IC_NONE, IC_STAR, IC_LIBS, IC_COMP, IC_NET, IC_FOLDER, IC_PIC, IC_DOC, IC_ALL, IC_DISK };

#define NAV_MAX      96
#define NAV_PADTOP    6
#define NAV_INDENT   14
#define NAV_BTN      12

struct nav_row {
    unsigned char kind, act, depth, icon, arrow, enabled;   /* arrow: 0 none, 1 closed, 2 open */
    int arg;
    char label[NAME_DISK];
    char path[FTFS_PATH_LEN];
};

static struct nav_row nrow[NAV_MAX];
static int nrows;

static void nav_add(int kind, int act, int depth, int icon, int arrow,
                    int enabled, int arg, const char *label, const char *path)
{
    struct nav_row *r;

    if (nrows >= NAV_MAX) return;
    r = &nrow[nrows++];
    r->kind = (unsigned char)kind;
    r->act = (unsigned char)act;
    r->depth = (unsigned char)depth;
    r->icon = (unsigned char)icon;
    r->arrow = (unsigned char)arrow;
    r->enabled = (unsigned char)enabled;
    r->arg = arg;
    str_copy(r->label, label, sizeof(r->label));
    str_copy(r->path, path ? path : "", sizeof(r->path));
}

static int has_subdir(const char *dir)
{
    char name[NAME_DISK];
    u32 size;
    int is_dir, i;

    for (i = 0; i < MAX_ITEMS; i++) {
        if (ftfs_entry_ex(dir, i, name, &size, &is_dir) != 0) break;
        if (is_dir) return 1;
    }
    return 0;
}

static void nav_tree(const char *dir, int depth)
{
    char name[NAME_DISK], path[FTFS_PATH_LEN];
    u32 size;
    int is_dir, i;

    for (i = 0; i < MAX_ITEMS && nrows < NAV_MAX; i++) {
        int open, sub;

        if (ftfs_entry_ex(dir, i, name, &size, &is_dir) != 0) break;
        if (!is_dir || !path_join(path, dir, name)) continue;
        open = is_exp(path);
        sub = depth < 5 && has_subdir(path);
        nav_add(NK_ITEM, NA_TREE, depth, IC_FOLDER, sub ? (open ? 2 : 1) : 0,
                1, 0, name, path);
        if (sub && open) nav_tree(path, depth + 1);
    }
}

/* the last few folders you visited, like Windows 7's Recent Places */
static void nav_recent(void)
{
    char picked[3][FTFS_PATH_LEN];
    int n = 0, i, k;

    for (i = history_count - 1; i >= 0 && n < 3; i--) {
        const char *p = history[i];
        u32 size;
        int is_dir;

        if (!p[0]) continue;
        for (k = 0; k < n; k++)
            if (str_eq(picked[k], p)) break;
        if (k < n) continue;
        if (ftfs_stat(p, &size, &is_dir) != FTFS_OK || !is_dir) continue;
        str_copy(picked[n++], p, FTFS_PATH_LEN);
    }
    for (k = 0; k < n; k++)
        nav_add(NK_ITEM, NA_PATH, 0, IC_FOLDER, 0, 1, 0, leaf_of(picked[k]), picked[k]);
}

static void nav_build(void)
{
    nrows = 0;

    nav_add(NK_HEAD, NA_SEC, 0, IC_STAR, sec_open[0] ? 2 : 1, 1, 0, "Favorites", "");
    if (sec_open[0]) {
        nav_add(NK_ITEM, NA_PATH, 0, IC_COMP, 0, 1, 0, "Computer", "");
        nav_recent();
    }

    nav_add(NK_HEAD, NA_SEC, 0, IC_LIBS, sec_open[1] ? 2 : 1, 1, 1, "Libraries", "");
    if (sec_open[1]) {
        nav_add(NK_ITEM, NA_LIB, 0, IC_PIC, 0, 1, LIB_PICS, "Pictures", "");
        nav_add(NK_ITEM, NA_LIB, 0, IC_DOC, 0, 1, LIB_DOCS, "Documents", "");
        nav_add(NK_ITEM, NA_LIB, 0, IC_ALL, 0, 1, LIB_ALL, "All Files", "");
    }

    nav_add(NK_HEAD, NA_SEC, 0, IC_COMP, sec_open[2] ? 2 : 1, 1, 2, "Computer", "");
    if (sec_open[2]) {
        int sub = has_subdir(""), open = is_exp("");

        nav_add(NK_ITEM, NA_TREE, 0, IC_DISK, sub ? (open ? 2 : 1) : 0, 1, 0,
                "YellowFin Disk", "");
        if (sub && open) nav_tree("", 1);
    }

    nav_add(NK_HEAD, NA_SEC, 0, IC_NET, sec_open[3] ? 2 : 1, 1, 3, "Network", "");
    if (sec_open[3])
        nav_add(NK_ITEM, NA_NET, 0, IC_NET, 0, 0, 0, "Not connected", "");
}

/* ---- icons, drawn in code (16 x 16 cell) ---- */

static void draw_bitmap(int x, int y, const char *const *rows, int n,
                        unsigned fill, unsigned edge)
{
    int j, i;

    for (j = 0; j < n; j++)
        for (i = 0; rows[j][i]; i++) {
            if (rows[j][i] == 'X') gfx_rect(x + i, y + j, 1, 1, fill);
            else if (rows[j][i] == 'o') gfx_rect(x + i, y + j, 1, 1, edge);
        }
}

static const char *const bm_star[] = {
    ".....o.....",
    ".....o.....",
    "....oXo....",
    "ooooXXXoooo",
    ".oXXXXXXXo.",
    "..oXXXXXo..",
    "..oXXXXXo..",
    ".oXXoooXXo.",
    ".oXo...oXo.",
    ".oo.....oo."
};

static void nav_icon(int icon, int x, int y)
{
    switch (icon) {
    case IC_STAR:
        draw_bitmap(x + 2, y + 2, bm_star, 10, 0xF6C443, 0xB97A12);
        break;
    case IC_LIBS:
        gfx_rect(x + 1, y + 3, 4, 11, 0x6FA0D8);
        gfx_frame(x + 1, y + 3, 4, 11, 0x3F6FA6);
        gfx_rect(x + 6, y + 2, 4, 12, 0x8CC06A);
        gfx_frame(x + 6, y + 2, 4, 12, 0x4F8A35);
        gfx_rect(x + 11, y + 4, 4, 10, 0xE3A44C);
        gfx_frame(x + 11, y + 4, 4, 10, 0xA8721E);
        break;
    case IC_COMP:
        gfx_rect(x + 1, y + 2, 14, 9, 0x5E7FA6);
        gfx_rect(x + 2, y + 3, 12, 7, 0x9ED0F5);
        gfx_rect(x + 6, y + 11, 4, 2, 0x5E7FA6);
        gfx_rect(x + 4, y + 13, 8, 1, 0x5E7FA6);
        break;
    case IC_DISK:
        gfx_rect(x + 1, y + 5, 14, 7, 0xC9D4DF);
        gfx_frame(x + 1, y + 5, 14, 7, 0x6C7F92);
        gfx_rect(x + 3, y + 9, 6, 1, 0x6C7F92);
        gfx_rect(x + 11, y + 8, 2, 2, 0x3CB043);
        break;
    case IC_NET:
        gfx_rect(x + 4, y + 1, 8, 14, 0x4C8FD6);
        gfx_rect(x + 2, y + 3, 12, 10, 0x4C8FD6);
        gfx_rect(x + 1, y + 5, 14, 6, 0x4C8FD6);
        gfx_rect(x + 3, y + 7, 10, 2, 0xBFE0FA);
        gfx_rect(x + 7, y + 2, 2, 12, 0xBFE0FA);
        break;
    case IC_FOLDER:
        draw_folder_icon(x + 1, y + 1);
        break;
    case IC_PIC:
        gfx_rect(x + 1, y + 2, 14, 12, 0xFFFFFF);
        gfx_rect(x + 2, y + 3, 12, 7, 0x8CC8F0);
        gfx_rect(x + 2, y + 10, 12, 3, 0x58A55C);
        gfx_rect(x + 10, y + 4, 3, 3, 0xF6D24A);
        gfx_frame(x + 1, y + 2, 14, 12, 0x5A7FA8);
        break;
    case IC_DOC:
        draw_file_icon(x + 2, y + 1);
        break;
    case IC_ALL:
        draw_file_icon(x + 1, y + 2);
        draw_file_icon(x + 4, y);
        break;
    default:
        break;
    }
}

/* disclosure triangle: closed points right, open is a lower-right wedge */
static void nav_arrow(int x, int y, int open)
{
    int i;

    if (open) {
        for (i = 0; i < 5; i++)
            gfx_rect(x + 4 - i, y + i, i + 1, 1, 0x2D4764);
    } else {
        for (i = 0; i < 4; i++)
            gfx_rect(x + i, y + i, 1, 7 - 2 * i, 0x8798AB);
    }
}

/* ---- geometry shared by drawing and clicking ---- */

static void nav_geom(int x, int y, int h, int *top, int *bottom, int *vis)
{
    *top = top_y(y) + 1;
    *bottom = y + h - 38;
    *vis = (*bottom - *top - NAV_PADTOP * 2) / NAV_ROW_H;
    if (*vis < 1) *vis = 1;
    (void)x;
}

static void nav_clamp(int vis)
{
    int max = nrows - vis;

    if (max < 0) max = 0;
    if (nav_scroll > max) nav_scroll = max;
    if (nav_scroll < 0) nav_scroll = 0;
}

static int nav_indent(const struct nav_row *r)
{
    return r->depth * NAV_INDENT + (r->kind == NK_ITEM ? 8 : 0);
}

static int nav_active(const struct nav_row *r)
{
    if (r->act == NA_LIB) return lib_kind == r->arg;
    if (r->act == NA_PATH || r->act == NA_TREE)
        return !lib_kind && str_eq(r->path, current);
    return 0;
}

/* shorten a label with ".." so it fits in maxw pixels */
static void fit_text(char *out, const char *s, int maxw)
{
    int n = str_len(s);

    str_copy(out, s, NAME_DISK);
    if (gfx_text_width(out) <= maxw) return;
    while (n > 3 && gfx_text_width(out) > maxw) {
        n--;
        out[n] = 0;
    }
    if (n > 3) { out[n - 2] = '.'; out[n - 1] = '.'; }
}

static void draw_nav_pane(int x, int y, int h)
{
    int top, bottom, vis, i, hl = 0, over;

    nav_geom(x, y, h, &top, &bottom, &vis);
    nav_build();
    nav_clamp(vis);
    over = nrows > vis;

    gfx_vgradient(x, top, NAV_W, bottom - top, 0xF7FAFD, 0xEAF1F8);
    gfx_frame(x, top, NAV_W, bottom - top, 0xB4C7D9);

    for (i = nav_scroll; i < nrows && i < nav_scroll + vis; i++) {
        const struct nav_row *r = &nrow[i];
        int ry = top + NAV_PADTOP + (i - nav_scroll) * NAV_ROW_H;
        int ind = nav_indent(r);
        int ax = x + 7 + ind, ix = x + 17 + ind, tx = x + 37 + ind;
        int maxw = x + NAV_W - 6 - tx - (over ? NAV_BTN + 2 : 0);
        char buf[NAME_DISK];

        if (r->kind == NK_HEAD && i > nav_scroll)
            gfx_rect(x + 9, ry - 1, NAV_W - 18, 1, 0xD1DCE7);

        if (!hl && nav_active(r)) {
            glass_highlight(x + 2, ry, NAV_W - 4, NAV_ROW_H);
            hl = 1;
        }
        if (r->arrow)
            nav_arrow(ax, ry + 7, r->arrow == 2);
        nav_icon(r->icon, ix, ry + 3);

        fit_text(buf, r->label, maxw);
        gfx_text(tx, ry + 3, buf,
                 !r->enabled ? 0x91A0AE : r->kind == NK_HEAD ? 0x1F4E7A : 0x20384F);
    }

    if (over) {                                     /* scroll arrows */
        int bx = x + NAV_W - NAV_BTN - 3, k;

        for (k = 0; k < 2; k++) {
            int by = k ? bottom - NAV_BTN - 3 : top + 3;
            int can = k ? nav_scroll + vis < nrows : nav_scroll > 0;

            gfx_rect(bx, by, NAV_BTN, NAV_BTN, can ? 0xDCE9F6 : 0xEEF3F8);
            gfx_frame(bx, by, NAV_BTN, NAV_BTN, can ? 0x8FB0D0 : 0xC8D4E0);
            if (k) {
                gfx_rect(bx + 3, by + 4, 6, 1, can ? 0x2D4764 : 0xA9B6C4);
                gfx_rect(bx + 4, by + 5, 4, 1, can ? 0x2D4764 : 0xA9B6C4);
                gfx_rect(bx + 5, by + 6, 2, 1, can ? 0x2D4764 : 0xA9B6C4);
            } else {
                gfx_rect(bx + 5, by + 4, 2, 1, can ? 0x2D4764 : 0xA9B6C4);
                gfx_rect(bx + 4, by + 5, 4, 1, can ? 0x2D4764 : 0xA9B6C4);
                gfx_rect(bx + 3, by + 6, 6, 1, can ? 0x2D4764 : 0xA9B6C4);
            }
        }
    }
}

static int nav_click(int mx, int my, int x, int y, int h)
{
    int top, bottom, vis, idx, over;
    const struct nav_row *r;

    nav_geom(x, y, h, &top, &bottom, &vis);
    if (!inside(mx, my, x, top, NAV_W, bottom - top))
        return 0;

    nav_build();
    nav_clamp(vis);
    over = nrows > vis;

    if (over && mx >= x + NAV_W - NAV_BTN - 3) {
        if (inside(mx, my, x + NAV_W - NAV_BTN - 3, top + 3, NAV_BTN, NAV_BTN))
            nav_scroll -= 3;
        else if (inside(mx, my, x + NAV_W - NAV_BTN - 3, bottom - NAV_BTN - 3,
                        NAV_BTN, NAV_BTN))
            nav_scroll += 3;
        nav_clamp(vis);
        return 1;
    }

    idx = (my - top - NAV_PADTOP) / NAV_ROW_H + nav_scroll;
    if (my < top + NAV_PADTOP || idx < 0 || idx >= nrows || idx >= nav_scroll + vis)
        return 1;

    r = &nrow[idx];
    pending_delete = -1;

    if (r->act == NA_SEC) {
        sec_open[r->arg] ^= 1;
    } else if (r->act == NA_PATH) {
        navigate(r->path, 1);
    } else if (r->act == NA_TREE) {
        int ax = x + 7 + nav_indent(r);

        if (r->arrow && mx >= ax - 3 && mx < ax + 10) {
            exp_toggle(r->path);
        } else {
            navigate(r->path, 1);
            if (r->arrow == 1) exp_set(r->path);
        }
    } else if (r->act == NA_LIB) {
        lib_open(r->arg);
    } else if (r->act == NA_NET) {
        set_status("network browsing is not available yet");
    }
    return 1;
}

/* ---- drawing ---- */

void explorer_draw(int x, int y, int w, int h)
{
    int lx, by, py, hy, ly, lw, lh, sbx, i;
    char name[NAME_DISK], line[40], address[FTFS_PATH_LEN + 2], *e;
    u32 size;

    if (mode == MODE_VIEW) {
        draw_view(x, y, w, h);
        return;
    }
	
	    if (mode == MODE_IMAGE) {
        draw_image(x, y, w, h);
        return;
    }

    layout(x, y, w, h, &lx, &by, &py, &hy, &ly, &lw, &lh);
    refresh_count();
    clamp_scroll();

    /* Left navigation pane. */
    draw_nav_pane(x + PAD, y, h);

    /* Toolbar. */
    draw_button(lx, by, "Back", history_pos > 0);
    draw_button(lx + 56, by, "Next", history_pos + 1 < history_count);
    draw_button(lx + 112, by, "Up", current[0] != 0);
    draw_button(lx + 168, by, "New", !lib_kind);
    draw_button(lx + 224, by, "Rename", selected >= 0 && !lib_kind);
    draw_button(lx + 280, by, "Move", selected >= 0 && !lib_kind);
    draw_button(lx + 336, by, "Copy", selected >= 0 && !lib_kind);
    draw_button(lx + 392, by, "Delete", selected >= 0);

    /* Address bar. */
    gfx_rect(lx, py, lw + SB_W + 4, 22, 0xFFFFFF);
    gfx_frame(lx, py, lw + SB_W + 4, 22, 0x9FB6CE);
    if (lib_kind)
        str_copy(address, lib_kind == LIB_PICS ? "Libraries > Pictures" :
                          lib_kind == LIB_DOCS ? "Libraries > Documents" :
                                                 "Libraries > All Files", sizeof(address));
    else
        str_copy(address, current[0] ? current : "/", sizeof(address));
    gfx_text(lx + 7, py + 3, address, 0x14283E);

    /* Column headings and list background. */
    gfx_text(lx + 28, hy + 2, "Name", 0x2A5A8A);
    gfx_text(lx + lw - 150, hy + 2, lib_kind ? "Folder" : "Type", 0x2A5A8A);
    gfx_text(lx + lw - 70, hy + 2, "Size", 0x2A5A8A);
    gfx_rect(lx, ly, lw, visible * ROW_H, 0xF4F8FC);
    gfx_frame(lx, ly, lw, visible * ROW_H, 0x9FB6CE);

    for (i = 0; i < visible; i++) {
        int idx = scroll + i, ry = ly + i * ROW_H, is_dir;
        if (idx >= item_count ||
            !get_entry(idx, name, &size, &is_dir))
            break;

        if (idx == selected)
            glass_highlight(lx + 1, ry, lw - 2, ROW_H);

        if (is_dir) draw_folder_icon(lx + 7, ry + 3);
        else draw_file_icon(lx + 8, ry + 3);

        gfx_text(lx + 28, ry + 3, name, 0x14283E);
        if (lib_kind) {
            char par[14];
            lib_parent(idx, par, sizeof(par));
            gfx_text(lx + lw - 150, ry + 3, par, 0x536B82);
        } else {
            gfx_text(lx + lw - 150, ry + 3, is_dir ? "Folder" : "File", 0x536B82);
        }
        if (is_dir) str_copy(line, "--", sizeof(line));
        else {
            e = append_u(line, size);
            e = append(e, " B");
            *e = 0;
        }
        gfx_text(lx + lw - 70, ry + 3, line, 0x14283E);
    }

    if (!item_count)
        gfx_text(lx + 12, ly + 6, lib_kind ? "(no matching files found)" :
                                  "(this folder is empty)", 0x2A5A8A);

    /* Scrollbar. */
    sbx = lx + lw + 4;
    gfx_rect(sbx, ly, SB_W, visible * ROW_H, 0xDCE6F2);
    gfx_frame(sbx, ly, SB_W, visible * ROW_H, 0x9FB6CE);
    gfx_rect(sbx, ly, SB_W, SB_W, 0xBCD0E8);
    gfx_frame(sbx, ly, SB_W, SB_W, 0x9FB6CE);
    gfx_rect(sbx, ly + visible * ROW_H - SB_W, SB_W, SB_W, 0xBCD0E8);
    gfx_frame(sbx, ly + visible * ROW_H - SB_W, SB_W, SB_W, 0x9FB6CE);

    if (item_count > visible) {
        int inner = visible * ROW_H - 2 * SB_W;
        int thumb = inner * visible / item_count;
        int ty;
        if (thumb < 16) thumb = 16;
        ty = ly + SB_W + (inner - thumb) * scroll / (item_count - visible);
        gfx_rect(sbx + 2, ty, SB_W - 4, thumb, 0xA0C8F0);
        gfx_frame(sbx + 2, ty, SB_W - 4, thumb, 0xFFFFFF);
    }

    /* Footer and inline prompt. */
    if (prompt_mode != PROMPT_NONE) {
        gfx_text(lx, y + h - 50, status, 0x536B82);
        gfx_rect(lx, y + h - 32, lw, 22, 0xFFFFFF);
        gfx_frame(lx, y + h - 32, lw, 22, 0x6B9BC8);
        gfx_text(lx + 6, y + h - 29, prompt, 0x14283E);
        gfx_text(lx + lw - 92, y + h - 29, "Enter=OK Esc=Cancel", 0x536B82);
    } else {
        if (status[0]) gfx_text(lx, y + h - 28, status, 0x14283E);
        else {
            e = append_u(line, (u32)item_count);
            e = append(e, item_count == 1 ? " item" : " items");
            *e = 0;
            gfx_text(lx, y + h - 28, line, 0x14283E);
        }
        e = append_u(line, ftfs_free_blocks() / 2);
        e = append(e, " KB free");
        *e = 0;
        gfx_text(x + w - PAD - gfx_text_width(line), y + h - 28,
                 line, 0x2A5A8A);
    }
}

/* ---- mouse input ---- */

int explorer_click(int mx, int my, int x, int y, int w, int h)
{
    int lx, by, py, hy, ly, lw, lh, sbx, track_h;

    if (mode == MODE_VIEW || mode == MODE_IMAGE) {
        if (button_hit(mx, my, x + PAD, top_y(y))) {
            mode = MODE_LIST;
            status[0] = 0;
        }
        return 1;
    }

    if (prompt_mode != PROMPT_NONE) return 1;

    layout(x, y, w, h, &lx, &by, &py, &hy, &ly, &lw, &lh);
    track_h = visible * ROW_H;
    sbx = lx + lw + 4;

    if (nav_click(mx, my, x + PAD, y, h)) return 1;

    if (button_hit(mx, my, lx, by)) go_back();
    else if (button_hit(mx, my, lx + 56, by)) go_forward();
    else if (button_hit(mx, my, lx + 112, by)) go_up();
    else if (button_hit(mx, my, lx + 168, by) && !lib_kind)
        prompt_start(PROMPT_NEW, "enter a folder name, then press Enter");
    else if (button_hit(mx, my, lx + 224, by) && selected >= 0 && !lib_kind)
        prompt_start(PROMPT_RENAME, "enter the new name, then press Enter");
    else if (button_hit(mx, my, lx + 280, by) && selected >= 0 && !lib_kind)
        prompt_start(PROMPT_MOVE, "enter the destination path, then press Enter");
    else if (button_hit(mx, my, lx + 336, by) && selected >= 0 && !lib_kind)
        prompt_start(PROMPT_COPY, "enter the destination path, then press Enter");
    else if (button_hit(mx, my, lx + 392, by) && selected >= 0)
        delete_selected();
    else if (inside(mx, my, lx, ly, lw, track_h)) {
        int idx = scroll + (my - ly) / ROW_H;
        if (idx < item_count) {
            if (idx == selected) open_selected();
            else { selected = idx; pending_delete = -1; status[0] = 0; }
        } else selected = -1;
    } else if (inside(mx, my, sbx, ly, SB_W, track_h)) {
        if (my < ly + SB_W) scroll--;
        else if (my >= ly + track_h - SB_W) scroll++;
        else if (item_count > visible) {
            int inner = track_h - 2 * SB_W;
            int thumb = inner * visible / item_count;
            int ty;
            if (thumb < 16) thumb = 16;
            ty = ly + SB_W + (inner - thumb) * scroll / (item_count - visible);
            if (my < ty) scroll -= visible;
            else if (my >= ty + thumb) scroll += visible;
        }
        clamp_scroll();
    } else {
        status[0] = 0;
        pending_delete = -1;
    }
    return 1;
}

/* ---- keyboard input ---- */

int explorer_key(int k)
{
    if (prompt_mode != PROMPT_NONE) {
        if (k == 27) { prompt_cancel(); return 1; }
        if (k == '\n') { prompt_finish(); return 1; }
        if (k == 8 || k == 127) {
            if (prompt_len) prompt[--prompt_len] = 0;
            return 1;
        }
        if (yf_typed(k) && prompt_len < FTFS_PATH_LEN - 1) {
            prompt[prompt_len++] = (char)k;
            prompt[prompt_len] = 0;
            return 1;
        }
        return 0;
    }

    if (mode == MODE_VIEW) {
        if (k == 0x80) { view_scroll--; return 1; }
        if (k == 0x81) { view_scroll++; return 1; }
        if (k == 27 || k == 8 || k == 127) {
            mode = MODE_LIST;
            return 1;
        }
        return 0;
    }
	
	    if (mode == MODE_IMAGE) {
        if (k == 27 || k == 8 || k == 127) {
            mode = MODE_LIST;
            return 1;
        }
        return 0;
    }

    if (k == 0x80) {
        if (selected > 0) selected--;
        else if (selected < 0 && item_count) selected = item_count - 1;
        pending_delete = -1;
        ensure_visible();
        return 1;
    }
    if (k == 0x81) {
        if (selected < item_count - 1) selected++;
        pending_delete = -1;
        ensure_visible();
        return 1;
    }
    if (k == 0x82 || k == 8 || k == 127) {
        if (lib_kind) navigate("", 1);
        else go_up();
        return 1;
    }
    if (k == '\n') {
        if (selected >= 0) open_selected();
        return 1;
    }
    if (k == 27) {
        if (lib_kind) navigate("", 1);
        else if (current[0]) go_up();
        return 1;
    }
    return 0;
}