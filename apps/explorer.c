/* explorer.c - Fish Explorer v3
   Directory-aware FTFS v3 file manager for YellowfinOS.
   The entry API copies a full on-disk name field, so list buffers are 32 bytes. */

#include "explorer.h"
#include "glass.h"
#include "ftfs.h"

#define ROW_H       22
#define PAD         12
#define TOOL_H      22
#define BTN_W       56
#define BTN_GAP      4
#define SB_W        16
#define NAME_DISK   32
#define MAX_ITEMS   FTFS_TABLE_CAP
#define HIST_MAX    16
#define VIEW_MAX    8192
#define VIEW_LINES  1024
#define MONO_W       8
#define MONO_H      16

enum { MODE_LIST, MODE_VIEW };
enum { PROMPT_NONE, PROMPT_NEW, PROMPT_RENAME, PROMPT_MOVE, PROMPT_COPY };

static int mode, selected = -1, scroll, visible = 1, item_count;
static int pending_delete = -1;
static int prompt_mode, prompt_len;
static char prompt[FTFS_PATH_LEN];
static char status[80];
static char current[FTFS_PATH_LEN];

/* Navigation history. */
static char history[HIST_MAX][FTFS_PATH_LEN];
static int history_count, history_pos;

/* Read-only text viewer. */
static u8 view_buf[VIEW_MAX];
static u16 view_offsets[VIEW_LINES];
static int view_len, view_lines, view_scroll, view_cols, view_truncated;
static char view_name[NAME_DISK];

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
    if (selected < 0 ||
        ftfs_entry_ex(current, selected, name, &size, &is_dir) != 0)
        return 0;
    return path_join(out, current, name);
}

static int get_entry(int index, char *name, u32 *size, int *is_dir)
{
    return ftfs_entry_ex(current, index, name, size, is_dir) == 0;
}

static void refresh_count(void)
{
    char name[NAME_DISK];
    u32 size;
    int is_dir;
    item_count = 0;
    while (item_count < MAX_ITEMS &&
           get_entry(item_count, name, &size, &is_dir))
        item_count++;
    if (selected >= item_count) selected = item_count - 1;
    if (selected < -1) selected = -1;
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
    *lx = x + PAD;
    *toolbar_y = top_y(y);
    *path_y = *toolbar_y + TOOL_H + 5;
    *head_y = *path_y + 27;
    *list_y = *head_y + 21;
    *lw = w - PAD * 2 - SB_W - 4;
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
    str_copy(current, path, FTFS_PATH_LEN);
    selected = -1;
    scroll = 0;
    pending_delete = -1;
    status[0] = 0;
    refresh_count();
    if (remember) history_push(current);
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
        !path_join(path, current, name))
        return;

    if (is_dir) {
        navigate(path, 1);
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
    current[0] = 0;
    history_count = 0;
    history_pos = -1;
    history_push(current);
    status[0] = 0;
    refresh_count();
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

    layout(x, y, w, h, &lx, &by, &py, &hy, &ly, &lw, &lh);
    refresh_count();
    clamp_scroll();

    /* Toolbar. */
    draw_button(lx, by, "Back", history_pos > 0);
    draw_button(lx + 60, by, "Next", history_pos + 1 < history_count);
    draw_button(lx + 120, by, "Up", current[0] != 0);
    draw_button(lx + 180, by, "New", 1);
    draw_button(lx + 240, by, "Rename", selected >= 0);
    draw_button(lx + 300, by, "Move", selected >= 0);
    draw_button(lx + 360, by, "Copy", selected >= 0);
    draw_button(lx + 420, by, "Delete", selected >= 0);
    draw_button(lx + 480, by, "Open", selected >= 0);

    /* Address bar. */
    gfx_rect(lx, py, lw + SB_W + 4, 22, 0xFFFFFF);
    gfx_frame(lx, py, lw + SB_W + 4, 22, 0x9FB6CE);
    str_copy(address, current[0] ? current : "/", sizeof(address));
    gfx_text(lx + 7, py + 3, address, 0x14283E);

    /* Column headings and list background. */
    gfx_text(lx + 28, hy + 2, "Name", 0x2A5A8A);
    gfx_text(lx + lw - 150, hy + 2, "Type", 0x2A5A8A);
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
        gfx_text(lx + lw - 150, ry + 3, is_dir ? "Folder" : "File", 0x536B82);
        if (is_dir) str_copy(line, "--", sizeof(line));
        else {
            e = append_u(line, size);
            e = append(e, " B");
            *e = 0;
        }
        gfx_text(lx + lw - 70, ry + 3, line, 0x14283E);
    }

    if (!item_count)
        gfx_text(lx + 12, ly + 6, "(this folder is empty)", 0x2A5A8A);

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

    if (mode == MODE_VIEW) {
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

    if (button_hit(mx, my, lx, by)) go_back();
    else if (button_hit(mx, my, lx + 60, by)) go_forward();
    else if (button_hit(mx, my, lx + 120, by)) go_up();
    else if (button_hit(mx, my, lx + 180, by))
        prompt_start(PROMPT_NEW, "enter a folder name, then press Enter");
    else if (button_hit(mx, my, lx + 240, by) && selected >= 0)
        prompt_start(PROMPT_RENAME, "enter the new name, then press Enter");
    else if (button_hit(mx, my, lx + 300, by) && selected >= 0)
        prompt_start(PROMPT_MOVE, "enter the destination path, then press Enter");
    else if (button_hit(mx, my, lx + 360, by) && selected >= 0)
        prompt_start(PROMPT_COPY, "enter the destination path, then press Enter");
    else if (button_hit(mx, my, lx + 420, by) && selected >= 0)
        delete_selected();
    else if (button_hit(mx, my, lx + 480, by) && selected >= 0)
        open_selected();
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
        if (k >= 32 && k <= 126 && prompt_len < FTFS_PATH_LEN - 1) {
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
        go_up();
        return 1;
    }
    if (k == '\n') {
        if (selected >= 0) open_selected();
        return 1;
    }
    if (k == 27) {
        if (current[0]) go_up();
        return 1;
    }
    return 0;
}
