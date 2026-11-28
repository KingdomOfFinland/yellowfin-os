
#include "ftfs.h"
#include "ata.h"

#define BLOCK_SIZE   512u
#define TOTAL_BLOCKS 65536u
#define MAX_FILES    64u
#define NAME_LEN     20u
#define TABLE_BLOCKS 4u
#define MAP_BLOCKS   128u
#define FIRST_DATA   133u
#define MAGIC        0x53465446u
#define ROOT_ID      0xFFFFu

typedef struct {
    u32 magic;
    u16 version;
    u16 block_size;
    u32 total_blocks;
    u32 max_files;
    u32 files_used;
} __attribute__((packed)) ftfs_super;

/* Exactly 32 bytes. The old v1 padding becomes type + parent_id. */
typedef struct {
    char name[NAME_LEN];
    u32 size;
    u16 first_block;
    u16 block_count;
    u8 used;
    u8 type;
    u16 parent_id;
} __attribute__((packed)) ftfs_record;

static u8 disk[FIRST_DATA * BLOCK_SIZE] __attribute__((aligned(4)));
static u8 io_buffer[BLOCK_SIZE] __attribute__((aligned(4)));

#define SUPER ((ftfs_super *)(disk))
#define TABLE ((ftfs_record *)(disk + BLOCK_SIZE))
#define MAP   (disk + (1u + TABLE_BLOCKS) * BLOCK_SIZE)

static int f_ch = 0;
static int f_sl = 1;
static int f_mounted = 0;
static u32 f_base = 0;

/* ---------------------------------------------------------
   Basic helpers
   --------------------------------------------------------- */

static u32 slen(const char *s)
{
    u32 n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static int seq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void copy(u8 *dst, const u8 *src, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) dst[i] = src[i];
}

static void zero(u8 *p, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) p[i] = 0;
}

static int dread(u32 lba, u32 n, void *buf)
{
    if (!f_mounted && lba >= TOTAL_BLOCKS) return -1;
    ata_select2(f_ch, f_sl);
    return ata_read(f_base + lba, n, buf);
}

static int dwrite(u32 lba, u32 n, const void *buf)
{
    if (lba + n > TOTAL_BLOCKS) return -1;
    ata_select2(f_ch, f_sl);
    return ata_write(f_base + lba, n, buf);
}

/* Save table and map first. Save the superblock last. */
static int meta_save(void)
{
    if (dwrite(1, FIRST_DATA - 1, disk + BLOCK_SIZE))
        return -1;

    if (dwrite(0, 1, disk))
        return -1;

    return 0;
}

static int save_table(void)
{
    return dwrite(1, TABLE_BLOCKS, disk + BLOCK_SIZE);
}

static int save_map(void)
{
    return dwrite(1 + TABLE_BLOCKS, MAP_BLOCKS, MAP);
}

static int valid_name(const char *name)
{
    u32 n, i;

    if (!name) return 0;

    n = slen(name);
    if (!n || n >= NAME_LEN) return 0;

    if (seq(name, ".") || seq(name, "..")) return 0;

    for (i = 0; i < n; i++) {
        if (name[i] == '/') return 0;
        if ((u8)name[i] < 32) return 0;
    }

    return 1;
}

static int valid_path(const char *path)
{
    u32 n = slen(path);
    return path && n < FTFS_PATH_LEN;
}

/* ---------------------------------------------------------
   Metadata and entries
   --------------------------------------------------------- */

static int record_valid(int i)
{
    ftfs_record *r = &TABLE[i];

    if (!r->used) return 1;

    if (r->type != FTFS_TYPE_FILE &&
        r->type != FTFS_TYPE_DIR)
        return 0;

    if (r->parent_id != ROOT_ID) {
        if (r->parent_id >= MAX_FILES) return 0;
        if (!TABLE[r->parent_id].used) return 0;
        if (TABLE[r->parent_id].type != FTFS_TYPE_DIR) return 0;
    }

    if (!valid_name(r->name)) return 0;

    if (r->type == FTFS_TYPE_DIR) {
        if (r->size || r->block_count) return 0;
    }

    if (r->type == FTFS_TYPE_FILE) {
        if (r->block_count &&
            ((u32)r->first_block < FIRST_DATA ||
             (u32)r->first_block + r->block_count > TOTAL_BLOCKS))
            return 0;
    }

    return 1;
}

static int find_child(u16 parent, const char *name)
{
    int i;

    for (i = 0; i < (int)MAX_FILES; i++) {
        if (TABLE[i].used &&
            TABLE[i].parent_id == parent &&
            seq(TABLE[i].name, name))
            return i;
    }

    return -1;
}

static int free_slot(void)
{
    int i;

    for (i = 0; i < (int)MAX_FILES; i++)
        if (!TABLE[i].used) return i;

    return -1;
}

static int directory_empty(int id)
{
    int i;

    for (i = 0; i < (int)MAX_FILES; i++)
        if (TABLE[i].used && TABLE[i].parent_id == (u16)id)
            return 0;

    return 1;
}

static void free_record_blocks(ftfs_record *r)
{
    u32 b;

    for (b = 0; b < r->block_count; b++)
        MAP[(u32)r->first_block + b] = 0;
}

static int alloc(u32 count)
{
    u32 start, run;

    if (!count) return (int)FIRST_DATA;
    if (count > 65535u) return -1;

    for (start = FIRST_DATA;
         start + count <= TOTAL_BLOCKS;
         start++) {

        for (run = 0; run < count && !MAP[start + run]; run++) { }

        if (run == count) return (int)start;
    }

    return -1;
}

/* ---------------------------------------------------------
   Path resolution
   --------------------------------------------------------- */

/* Resolve a directory path. Returns ROOT_ID for root. */
static int resolve_dir(const char *path)
{
    char part[NAME_LEN];
    u32 i = 0, j;
    u16 current = ROOT_ID;
    int found;

    if (!valid_path(path)) return FTFS_ERR_PATH;

    while (path[i] == '/') i++;

    while (path[i]) {
        j = 0;

        while (path[i] && path[i] != '/') {
            if (j >= NAME_LEN - 1) return FTFS_ERR_NAME;
            part[j++] = path[i++];
        }

        part[j] = 0;

        while (path[i] == '/') i++;

        if (!j || seq(part, ".")) continue;

        if (seq(part, "..")) {
            if (current != ROOT_ID)
                current = TABLE[current].parent_id;
            continue;
        }

        found = find_child(current, part);
        if (found < 0) return FTFS_ERR_NOTFOUND;

        if (TABLE[found].type != FTFS_TYPE_DIR)
            return FTFS_ERR_NOTDIR;

        current = (u16)found;
    }

    return (int)current;
}

/* Split a path into its parent directory and final name. */
static int split_path(const char *path, u16 *parent, char *leaf)
{
    char dirs[FTFS_PATH_LEN];
    u32 n, i, last = 0;
    int p;

    if (!valid_path(path)) return FTFS_ERR_PATH;

    n = slen(path);
    if (!n) return FTFS_ERR_PATH;

    while (n && path[n - 1] == '/') n--;
    if (!n) return FTFS_ERR_PATH;

    for (i = 0; i < n; i++)
        if (path[i] == '/') last = i + 1;

    if (n - last >= NAME_LEN) return FTFS_ERR_NAME;

    for (i = 0; i < n - last; i++)
        leaf[i] = path[last + i];

    leaf[n - last] = 0;

    if (!valid_name(leaf)) return FTFS_ERR_NAME;

    if (!last) {
        *parent = ROOT_ID;
        return 0;
    }

    for (i = 0; i < last - 1; i++)
        dirs[i] = path[i];

    dirs[last - 1] = 0;

    p = resolve_dir(dirs);
    if (p < 0) return p;

    *parent = (u16)p;
    return 0;
}

static int find_path(const char *path)
{
    char leaf[NAME_LEN];
    u16 parent;
    int r;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    r = find_child(parent, leaf);
    if (r < 0) return FTFS_ERR_NOTFOUND;

    return r;
}

/* ---------------------------------------------------------
   Formatting and migration
   --------------------------------------------------------- */

static void init_metadata(void)
{
    u32 i;

    zero(disk, sizeof(disk));

    SUPER->magic = MAGIC;
    SUPER->version = FTFS_VERSION;
    SUPER->block_size = BLOCK_SIZE;
    SUPER->total_blocks = TOTAL_BLOCKS;
    SUPER->max_files = MAX_FILES;
    SUPER->files_used = 0;

    for (i = 0; i < FIRST_DATA; i++)
        MAP[i] = 1;
}

void ftfs_format(void)
{
    init_metadata();
    meta_save();
}

/* v1 records already have zeroed padding.
   Convert them into root-level files.
   Write the table first and the v2 superblock last.
   If migration fails, v1 can still be mounted and retried. */
static int migrate_v1(void)
{
    int i;

    for (i = 0; i < (int)MAX_FILES; i++) {
        if (!TABLE[i].used) continue;

        TABLE[i].type = FTFS_TYPE_FILE;
        TABLE[i].parent_id = ROOT_ID;
    }

    if (save_table()) return -1;

    SUPER->version = FTFS_VERSION;

    if (dwrite(0, 1, disk)) return -1;

    return 0;
}

static int mount_at(int ch, int sl, u32 base)
{
    f_ch = ch;
    f_sl = sl;
    f_base = base;
    f_mounted = 0;

    if (dread(0, FIRST_DATA, disk)) return 0;

    if (SUPER->magic != MAGIC ||
        SUPER->block_size != BLOCK_SIZE ||
        SUPER->total_blocks != TOTAL_BLOCKS ||
        SUPER->max_files != MAX_FILES)
        return 0;

    if (SUPER->version != 1 &&
        SUPER->version != FTFS_VERSION)
        return 0;

    /* Validate before migration. */
    if (SUPER->version == 1) {
        int i;

        for (i = 0; i < (int)MAX_FILES; i++) {
            if (TABLE[i].used &&
                !valid_name(TABLE[i].name))
                return 0;
        }

        if (migrate_v1()) return 0;

        /* The version was changed on disk; update RAM too. */
        SUPER->version = FTFS_VERSION;
    }

    if (SUPER->files_used > MAX_FILES) return 0;

    {
        int i;
        u32 used = 0;

        for (i = 0; i < (int)MAX_FILES; i++) {
            if (!record_valid(i)) return 0;
            if (TABLE[i].used) used++;
        }

        if (used != SUPER->files_used) return 0;
    }

    f_mounted = 1;
    return 1;
}

int ftfs_init(void)
{
    u8 sec[BLOCK_SIZE] __attribute__((aligned(4)));
    u32 i, nz = 0;

    f_mounted = 0;

    ata_select2(0, 0);

    if (ata_init() == 0 &&
        mount_at(0, 0, FTFS_INSTALL_BASE))
        return 1;

    ata_select2(0, 1);

    if (ata_init() != 0) return 0;

    if (mount_at(0, 1, 0)) return 1;

    f_ch = 0;
    f_sl = 1;
    f_base = 0;

    if (dread(0, 1, sec)) return 0;

    for (i = 0; i < BLOCK_SIZE; i++)
        nz |= sec[i];

    /* Never automatically format a nonblank unknown disk. */
    if (nz) return 0;

    ftfs_format();
    f_mounted = 1;

    return 2;
}

int ftfs_device(int *channel, int *slave, u32 *base)
{
    if (!f_mounted) return 0;

    *channel = f_ch;
    *slave = f_sl;
    *base = f_base;

    return 1;
}

int ftfs_probe(int ch, int sl, u32 base)
{
    u8 sec[BLOCK_SIZE] __attribute__((aligned(4)));

    ata_select2(ch, sl);

    if (ata_read(base, 1, sec)) return 0;

    return ((ftfs_super *)sec)->magic == MAGIC;
}

int ftfs_format_disk(int ch, int sl, u32 base,
                     void (*cb)(int pct))
{
    u8 sec[BLOCK_SIZE] __attribute__((aligned(4)));
    u32 b, i;

    for (b = 0; b < FIRST_DATA; b++) {
        zero(sec, BLOCK_SIZE);

        if (b == 0) {
            ftfs_super *sb = (ftfs_super *)sec;

            sb->magic = MAGIC;
            sb->version = FTFS_VERSION;
            sb->block_size = BLOCK_SIZE;
            sb->total_blocks = TOTAL_BLOCKS;
            sb->max_files = MAX_FILES;
            sb->files_used = 0;
        } else if (b >= 1 + TABLE_BLOCKS) {
            u32 m = b - (1 + TABLE_BLOCKS);

            for (i = 0; i < BLOCK_SIZE; i++)
                sec[i] =
                    (m * BLOCK_SIZE + i < FIRST_DATA) ? 1 : 0;
        }

        ata_select2(ch, sl);

        if (ata_write(base + b, 1, sec))
            return FTFS_ERR_DISK;

        if (cb && ((b % 8) == 7 || b == FIRST_DATA - 1))
            cb((int)((b + 1) * 100 / FIRST_DATA));
    }

    return 0;
}

/* ---------------------------------------------------------
   Directory operations
   --------------------------------------------------------- */

int ftfs_mkdir(const char *path)
{
    char leaf[NAME_LEN];
    u16 parent;
    int slot, r;

    if (!f_mounted) return FTFS_ERR_DISK;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    if (find_child(parent, leaf) >= 0)
        return FTFS_ERR_EXISTS;

    slot = free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    zero((u8 *)&TABLE[slot], sizeof(ftfs_record));

    copy((u8 *)TABLE[slot].name, (const u8 *)leaf, slen(leaf) + 1);

    TABLE[slot].used = 1;
    TABLE[slot].type = FTFS_TYPE_DIR;
    TABLE[slot].parent_id = parent;

    SUPER->files_used++;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_rmdir(const char *path)
{
    int i;

    if (!f_mounted) return FTFS_ERR_DISK;

    i = find_path(path);
    if (i < 0) return i;

    if (TABLE[i].type != FTFS_TYPE_DIR)
        return FTFS_ERR_NOTDIR;

    if (!directory_empty(i))
        return FTFS_ERR_NOTEMPTY;

    zero((u8 *)&TABLE[i], sizeof(ftfs_record));
    SUPER->files_used--;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

/* ---------------------------------------------------------
   File reading and writing
   --------------------------------------------------------- */

int ftfs_read_path(const char *path, u8 *out, u32 max)
{
    int i;
    u32 n, full, rem, first;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (!out) return FTFS_ERR_PATH;

    i = find_path(path);
    if (i < 0) return i;

    if (TABLE[i].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    n = TABLE[i].size < max ? TABLE[i].size : max;
    first = TABLE[i].first_block;

    full = n / BLOCK_SIZE;
    rem = n % BLOCK_SIZE;

    if (full && dread(first, full, out))
        return FTFS_ERR_DISK;

    if (rem) {
        if (dread(first + full, 1, io_buffer))
            return FTFS_ERR_DISK;

        copy(out + full * BLOCK_SIZE, io_buffer, rem);
    }

    return (int)n;
}

int ftfs_read(const char *name, u8 *out, u32 max)
{
    return ftfs_read_path(name, out, max);
}

/* Writes new data before replacing the old record.
   The old file remains allocated until the new data is ready. */
int ftfs_write_path(const char *path, const u8 *data, u32 len)
{
    char leaf[NAME_LEN];
    u16 parent;
    u32 blocks, b, full, rem;
    int r, slot, start, old = -1;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (len && !data) return FTFS_ERR_PATH;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    old = find_child(parent, leaf);

    if (old >= 0 && TABLE[old].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    slot = old >= 0 ? old : free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    blocks = (len + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (blocks > 65535u) return FTFS_ERR_RANGE;

    start = alloc(blocks);
    if (start < 0) return FTFS_ERR_SPACE;

    full = len / BLOCK_SIZE;
    rem = len % BLOCK_SIZE;

    if (full && dwrite((u32)start, full, data))
        return FTFS_ERR_DISK;

    if (rem) {
        copy(io_buffer, data + full * BLOCK_SIZE, rem);
        zero(io_buffer + rem, BLOCK_SIZE - rem);

        if (dwrite((u32)start + full, 1, io_buffer))
            return FTFS_ERR_DISK;
    }

    /* Remember old blocks until the replacement data is written. */
    if (old >= 0)
        free_record_blocks(&TABLE[old]);

    zero((u8 *)&TABLE[slot], sizeof(ftfs_record));

    copy((u8 *)TABLE[slot].name, (const u8 *)leaf, slen(leaf) + 1);

    TABLE[slot].size = len;
    TABLE[slot].first_block = blocks ? (u16)start : 0;
    TABLE[slot].block_count = (u16)blocks;
    TABLE[slot].used = 1;
    TABLE[slot].type = FTFS_TYPE_FILE;
    TABLE[slot].parent_id = parent;

    for (b = 0; b < blocks; b++)
        MAP[(u32)start + b] = 1;

    if (old < 0)
        SUPER->files_used++;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_write(const char *name, const u8 *data, u32 len)
{
    return ftfs_write_path(name, data, len);
}

int ftfs_delete_path(const char *path)
{
    int i;

    if (!f_mounted) return FTFS_ERR_DISK;

    i = find_path(path);
    if (i < 0) return i;

    if (TABLE[i].type == FTFS_TYPE_DIR)
        return FTFS_ERR_ISDIR;

    free_record_blocks(&TABLE[i]);
    zero((u8 *)&TABLE[i], sizeof(ftfs_record));

    SUPER->files_used--;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_delete(const char *name)
{
    return ftfs_delete_path(name);
}

/* ---------------------------------------------------------
   Listing and stat
   --------------------------------------------------------- */

int ftfs_entry_ex(const char *dir_path, int index,
                  char *name, u32 *size, int *is_dir)
{
    int parent, i, seen = 0;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (!name || !size || !is_dir || index < 0)
        return FTFS_ERR_PATH;

    parent = resolve_dir(dir_path);
    if (parent < 0) return parent;

    for (i = 0; i < (int)MAX_FILES; i++) {
        if (!TABLE[i].used ||
            TABLE[i].parent_id != (u16)parent)
            continue;

        if (seen++ != index) continue;

        copy((u8 *)name, (const u8 *)TABLE[i].name, NAME_LEN);
        *size = TABLE[i].size;
        *is_dir = TABLE[i].type == FTFS_TYPE_DIR;

        return 0;
    }

    return FTFS_ERR_NOTFOUND;
}

/* Backwards-compatible root file listing. */
int ftfs_entry(int index, char *name, u32 *size)
{
    int i, seen = 0;

    if (!f_mounted || !name || !size || index < 0)
        return -1;

    for (i = 0; i < (int)MAX_FILES; i++) {
        if (!TABLE[i].used ||
            TABLE[i].parent_id != ROOT_ID ||
            TABLE[i].type != FTFS_TYPE_FILE)
            continue;

        if (seen++ != index) continue;

        copy((u8 *)name, (const u8 *)TABLE[i].name, NAME_LEN);
        *size = TABLE[i].size;

        return 0;
    }

    return -1;
}

int ftfs_stat(const char *path, u32 *size, int *is_dir)
{
    int i;

    if (!size || !is_dir) return FTFS_ERR_PATH;

    i = find_path(path);
    if (i < 0) return i;

    *size = TABLE[i].size;
    *is_dir = TABLE[i].type == FTFS_TYPE_DIR;

    return 0;
}

u32 ftfs_free_blocks(void)
{
    u32 b, n = 0;

    if (!f_mounted) return 0;

    for (b = FIRST_DATA; b < TOTAL_BLOCKS; b++)
        if (!MAP[b]) n++;

    return n;
}

/* ---------------------------------------------------------
   Rename and move
   --------------------------------------------------------- */

static int is_descendant(int possible_child, int ancestor)
{
    int p, limit = 0;

    p = possible_child;

    while (p != (int)ROOT_ID && limit++ < (int)MAX_FILES) {
        if (p == ancestor) return 1;
        p = TABLE[p].parent_id;
    }

    return 0;
}

int ftfs_rename(const char *old_path, const char *new_path)
{
    char leaf[NAME_LEN];
    u16 parent;
    int old, r, collision;

    if (!f_mounted) return FTFS_ERR_DISK;

    old = find_path(old_path);
    if (old < 0) return old;

    r = split_path(new_path, &parent, leaf);
    if (r < 0) return r;

    if (parent != TABLE[old].parent_id)
        return FTFS_ERR_PATH;

    collision = find_child(parent, leaf);

    if (collision >= 0 && collision != old)
        return FTFS_ERR_EXISTS;

    zero((u8 *)TABLE[old].name, NAME_LEN);
    copy((u8 *)TABLE[old].name, (const u8 *)leaf, slen(leaf) + 1);

    if (save_table()) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_move(const char *old_path, const char *new_path)
{
    char leaf[NAME_LEN];
    u16 parent;
    int old, r, collision;

    if (!f_mounted) return FTFS_ERR_DISK;

    old = find_path(old_path);
    if (old < 0) return old;

    r = split_path(new_path, &parent, leaf);
    if (r < 0) return r;

    collision = find_child(parent, leaf);

    if (collision >= 0 && collision != old)
        return FTFS_ERR_EXISTS;

    if (TABLE[old].type == FTFS_TYPE_DIR &&
        parent != ROOT_ID &&
        is_descendant(parent, old))
        return FTFS_ERR_PATH;

    zero((u8 *)TABLE[old].name, NAME_LEN);
    copy((u8 *)TABLE[old].name, (const u8 *)leaf, slen(leaf) + 1);

    TABLE[old].parent_id = parent;

    if (save_table()) return FTFS_ERR_DISK;

    return 0;
}

/* ---------------------------------------------------------
   Copy
   --------------------------------------------------------- */

int ftfs_copy(const char *source, const char *destination)
{
    char leaf[NAME_LEN];
    u16 parent;
    u32 b, blocks;
    int src, slot, start, r;

    if (!f_mounted) return FTFS_ERR_DISK;

    src = find_path(source);
    if (src < 0) return src;

    if (TABLE[src].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    r = split_path(destination, &parent, leaf);
    if (r < 0) return r;

    if (find_child(parent, leaf) >= 0)
        return FTFS_ERR_EXISTS;

    slot = free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    blocks = TABLE[src].block_count;

    start = alloc(blocks);
    if (start < 0) return FTFS_ERR_SPACE;

    for (b = 0; b < blocks; b++) {
        if (dread((u32)TABLE[src].first_block + b, 1, io_buffer))
            return FTFS_ERR_DISK;

        if (dwrite((u32)start + b, 1, io_buffer))
            return FTFS_ERR_DISK;
    }

    zero((u8 *)&TABLE[slot], sizeof(ftfs_record));

    copy((u8 *)TABLE[slot].name, (const u8 *)leaf, slen(leaf) + 1);

    TABLE[slot].size = TABLE[src].size;
    TABLE[slot].first_block = blocks ? (u16)start : 0;
    TABLE[slot].block_count = (u16)blocks;
    TABLE[slot].used = 1;
    TABLE[slot].type = FTFS_TYPE_FILE;
    TABLE[slot].parent_id = parent;

    for (b = 0; b < blocks; b++)
        MAP[(u32)start + b] = 1;

    SUPER->files_used++;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

/* ---------------------------------------------------------
   Truncate
   --------------------------------------------------------- */

/* Rebuilds the file into a new allocation.
   This supports both shrinking and growing. */
int ftfs_truncate(const char *path, u32 new_size)
{
    int i, start;
    u32 old_blocks, new_blocks, b;
    u32 old_size, copy_bytes;

    if (!f_mounted) return FTFS_ERR_DISK;

    i = find_path(path);
    if (i < 0) return i;

    if (TABLE[i].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    new_blocks = (new_size + BLOCK_SIZE - 1) / BLOCK_SIZE;

    if (new_blocks > 65535u)
        return FTFS_ERR_RANGE;

    old_blocks = TABLE[i].block_count;
    old_size = TABLE[i].size;

    if (new_size == old_size) return 0;

    start = alloc(new_blocks);
    if (start < 0) return FTFS_ERR_SPACE;

    copy_bytes = old_size < new_size ? old_size : new_size;

    for (b = 0; b < new_blocks; b++) {
        u32 block_start = b * BLOCK_SIZE;
        u32 remaining = 0;

        zero(io_buffer, BLOCK_SIZE);

        if (block_start < copy_bytes) {
            remaining = copy_bytes - block_start;
            if (remaining > BLOCK_SIZE)
                remaining = BLOCK_SIZE;

            if (b < old_blocks) {
                if (dread((u32)TABLE[i].first_block + b,
                          1, io_buffer))
                    return FTFS_ERR_DISK;
            }
        }

        /* Ensure newly extended bytes are zero. */
        if (block_start + BLOCK_SIZE > old_size &&
            block_start < new_size) {
            u32 zero_from = old_size > block_start
                ? old_size - block_start : 0;

            zero(io_buffer + zero_from, BLOCK_SIZE - zero_from);
        }

        if (dwrite((u32)start + b, 1, io_buffer))
            return FTFS_ERR_DISK;
    }

    free_record_blocks(&TABLE[i]);

    TABLE[i].size = new_size;
    TABLE[i].first_block = new_blocks ? (u16)start : 0;
    TABLE[i].block_count = (u16)new_blocks;

    for (b = 0; b < new_blocks; b++)
        MAP[(u32)start + b] = 1;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}
