/* FTFS v3
 *
 * Layout (512-byte blocks, all numbers 32-bit):
 *   block 0                 superblock
 *   1 .. table_blocks       file table, 8 records of 64 bytes per block
 *   next map_blocks         allocation bitmap, 1 bit per block of the
 *                           whole filesystem (metadata blocks are marked used)
 *   first_data ..           file data, one contiguous run per file
 *
 * Sizes come from the device: the table size is min(FTFS_TABLE_CAP,
 * total_blocks / 16), the bitmap is total_blocks / 4096 blocks.
 *
 * RAM use is fixed: the file table (FTFS_TABLE_CAP * 64 bytes) plus a few
 * small buffers. The bitmap is never held whole; one bitmap block at a
 * time is cached, so a huge disk costs no extra RAM.
 */

#include "ftfs.h"
#include "ata.h"

#define BLOCK_SIZE     512u
#define MAGIC          0x53465446u
#define ROOT_ID        0x00FFFFFFu      /* positive as an int, never an error code */
#define NAME_DISK      32u              /* name bytes in a record on disk */
#define NAME_LEN       ((u32)FTFS_NAME_LEN)
#define REC_PER_BLOCK  8u
#define MAP_BITS       4096u            /* bitmap bits per block */
#define MIN_BLOCKS     256u
#define CHUNK_BLOCKS   32u
#define NO_MAP         0xFFFFFFFFu

typedef u32 __attribute__((may_alias)) u32a;

typedef struct {
    u32 magic;
    u16 version;
    u16 block_size;
    u32 total_blocks;
    u32 max_files;
    u32 files_used;
    u32 table_blocks;
    u32 map_blocks;
    u32 first_data;
    u32 free_blocks;
} __attribute__((packed)) ftfs_super;

/* Exactly 64 bytes. */
typedef struct {
    char name[NAME_DISK];   /*  0 */
    u64  modified;          /* 32  Unix seconds */
    u32  size;              /* 40  bytes */
    u32  first_block;       /* 44 */
    u32  block_count;       /* 48 */
    u32  parent_id;         /* 52 */
    u8   used;              /* 56 */
    u8   type;              /* 57 */
    u16  reserved;          /* 58 */
    u32  reserved2;         /* 60 */
} ftfs_record;

typedef char ftfs_record_must_be_64[(sizeof(ftfs_record) == 64) ? 1 : -1];
typedef char ftfs_super_fits_block[(sizeof(ftfs_super) <= 512) ? 1 : -1];
typedef char ftfs_cap_multiple_of_8[(FTFS_TABLE_CAP % 8 == 0) ? 1 : -1];

static ftfs_record table[FTFS_TABLE_CAP] __attribute__((aligned(8)));
static u8 tdirty[FTFS_TABLE_CAP / REC_PER_BLOCK];

static u8 sb_raw[BLOCK_SIZE]    __attribute__((aligned(4)));
static u8 mapbuf[BLOCK_SIZE]    __attribute__((aligned(4)));
static u8 io_buffer[BLOCK_SIZE] __attribute__((aligned(4)));
static u8 chunk[CHUNK_BLOCKS * BLOCK_SIZE] __attribute__((aligned(4)));

#define SUPER ((ftfs_super *)(sb_raw))

static int f_ch = 0;
static int f_sl = 1;
static int f_mounted = 0;
static u32 f_base = 0;
static u32 f_dev = 0;        /* sectors on the device (from IDENTIFY) */

static u32 f_total = 0;      /* blocks in the filesystem */
static u32 f_max = 0;        /* records in the table */
static u32 f_tblocks = 0;
static u32 f_mblocks = 0;
static u32 f_first = 0;      /* first data block */

static u32 map_cached = NO_MAP;
static u32 f_hint = 0;       /* next-fit start for allocation */
static u32 gen = 1;          /* bumped on every table change */

static u64 (*clock_fn)(void) = 0;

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

static u32 blocks_for(u32 bytes)
{
    return bytes / BLOCK_SIZE + ((bytes % BLOCK_SIZE) ? 1u : 0u);
}

static u64 now(void)
{
    return clock_fn ? clock_fn() : 0;
}

void ftfs_set_clock(u64 (*now_seconds)(void))
{
    clock_fn = now_seconds;
}

/* ---------------------------------------------------------
   Disk access, relative to the filesystem base
   --------------------------------------------------------- */

static int dread(u32 lba, u32 n, void *buf)
{
    if (lba + n < lba || lba + n > f_total) return -1;
    ata_select2(f_ch, f_sl);
    return ata_read(f_base + lba, n, buf);
}

static int dwrite(u32 lba, u32 n, const void *buf)
{
    if (lba + n < lba || lba + n > f_total) return -1;
    ata_select2(f_ch, f_sl);
    return ata_write(f_base + lba, n, buf);
}

/* ---------------------------------------------------------
   Table and superblock saving
   Only table blocks that changed are written. The superblock goes last.
   --------------------------------------------------------- */

static void rec_touch(u32 i)
{
    tdirty[i / REC_PER_BLOCK] = 1;
    gen++;
}

static int table_flush(void)
{
    u32 tb;

    for (tb = 0; tb < f_tblocks; tb++) {
        if (!tdirty[tb]) continue;

        if (dwrite(1 + tb, 1, (u8 *)table + tb * BLOCK_SIZE))
            return -1;

        tdirty[tb] = 0;
    }

    return 0;
}

static int super_save(void)
{
    return dwrite(0, 1, sb_raw);
}

static int meta_save(void)
{
    if (table_flush()) return -1;
    return super_save();
}

/* ---------------------------------------------------------
   Allocation bitmap, one block cached, write-through
   --------------------------------------------------------- */

static int map_load(u32 mb)
{
    if (map_cached == mb) return 0;

    if (dread(1 + f_tblocks + mb, 1, mapbuf)) {
        map_cached = NO_MAP;
        return -1;
    }

    map_cached = mb;
    return 0;
}

static int map_set_range(u32 start, u32 count, int val)
{
    while (count) {
        u32 mb = start / MAP_BITS;
        u32 bit = start % MAP_BITS;
        u32 n = MAP_BITS - bit;
        u32 k;

        if (n > count) n = count;

        if (map_load(mb)) return -1;

        for (k = 0; k < n; k++) {
            u32 b = bit + k;

            if (val) mapbuf[b >> 3] |= (u8)(1u << (b & 7));
            else     mapbuf[b >> 3] &= (u8)~(1u << (b & 7));
        }

        if (dwrite(1 + f_tblocks + mb, 1, mapbuf)) {
            map_cached = NO_MAP;
            return -1;
        }

        start += n;
        count -= n;
    }

    return 0;
}

/* Looks for `count` free blocks in a row inside [from, to).
   1 = found (start in *out), 0 = not found, -1 = disk error. */
static int map_scan(u32 from, u32 to, u32 count, u32 *out)
{
    u32 b = from, run = 0, rs = 0;

    while (b < to) {
        u32 mb = b / MAP_BITS;
        u32 bit = b % MAP_BITS;
        u32 limit = MAP_BITS - bit;
        u32a *w = (u32a *)mapbuf;

        if (limit > to - b) limit = to - b;

        if (map_load(mb)) return -1;

        while (limit) {
            if ((bit & 31u) == 0 && limit >= 32) {
                u32 v = w[bit >> 5];

                if (v == 0xFFFFFFFFu) {
                    run = 0;
                    bit += 32; b += 32; limit -= 32;
                    continue;
                }

                if (v == 0) {
                    if (!run) rs = b;
                    run += 32;

                    if (run >= count) {
                        *out = rs;
                        return 1;
                    }

                    bit += 32; b += 32; limit -= 32;
                    continue;
                }
            }

            if (mapbuf[bit >> 3] & (1u << (bit & 7))) {
                run = 0;
            } else {
                if (!run) rs = b;
                run++;

                if (run >= count) {
                    *out = rs;
                    return 1;
                }
            }

            bit++; b++; limit--;
        }
    }

    return 0;
}

/* Finds a contiguous run. It does not mark the blocks. */
static int alloc(u32 count, u32 *out)
{
    u32 hint = f_hint, end2;
    int r;

    if (!count) {
        *out = 0;
        return 0;
    }

    if (count > f_total - f_first) return FTFS_ERR_SPACE;
    if (count > SUPER->free_blocks) return FTFS_ERR_SPACE;

    if (hint < f_first || hint >= f_total) hint = f_first;

    r = map_scan(hint, f_total, count, out);
    if (r < 0) return FTFS_ERR_DISK;

    if (r == 0 && hint > f_first) {
        end2 = hint + count - 1;
        if (end2 > f_total || end2 < hint) end2 = f_total;

        r = map_scan(f_first, end2, count, out);
        if (r < 0) return FTFS_ERR_DISK;
    }

    if (r == 0) return FTFS_ERR_SPACE;

    f_hint = *out + count;
    if (f_hint >= f_total) f_hint = f_first;

    return 0;
}

/* Marks a run used. */
static int claim(u32 start, u32 count)
{
    if (!count) return 0;
    if (map_set_range(start, count, 1)) return -1;

    SUPER->free_blocks -= count;
    return 0;
}

/* Marks a run free again. Call after the record that owned it is saved. */
static int release(u32 start, u32 count)
{
    if (!count) return 0;
    if (map_set_range(start, count, 0)) return -1;

    SUPER->free_blocks += count;
    return super_save();
}

/* ---------------------------------------------------------
   Names and records
   --------------------------------------------------------- */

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

static int record_valid(u32 i)
{
    ftfs_record *r = &table[i];

    if (!r->used) return 1;

    if (r->type != FTFS_TYPE_FILE &&
        r->type != FTFS_TYPE_DIR)
        return 0;

    if (r->parent_id != ROOT_ID) {
        if (r->parent_id >= f_max) return 0;
        if (r->parent_id == i) return 0;
        if (!table[r->parent_id].used) return 0;
        if (table[r->parent_id].type != FTFS_TYPE_DIR) return 0;
    }

    if (!valid_name(r->name)) return 0;

    if (r->type == FTFS_TYPE_DIR) {
        if (r->size || r->block_count) return 0;
    }

    if (r->type == FTFS_TYPE_FILE) {
        if (r->block_count) {
            if (r->first_block < f_first) return 0;
            if (r->first_block >= f_total) return 0;
            if (r->block_count > f_total - r->first_block) return 0;
            if ((u64)r->size > ((u64)r->block_count << 9)) return 0;
            if (r->size <= (r->block_count - 1u) * BLOCK_SIZE) return 0;
        } else if (r->size) {
            return 0;
        }
    }

    return 1;
}

static int find_child(u32 parent, const char *name)
{
    u32 i;

    for (i = 0; i < f_max; i++) {
        if (table[i].used &&
            table[i].parent_id == parent &&
            seq(table[i].name, name))
            return (int)i;
    }

    return -1;
}

static int free_slot(void)
{
    u32 i;

    for (i = 0; i < f_max; i++)
        if (!table[i].used) return (int)i;

    return -1;
}

static int directory_empty(u32 id)
{
    u32 i;

    for (i = 0; i < f_max; i++)
        if (table[i].used && table[i].parent_id == id)
            return 0;

    return 1;
}

static void set_name(ftfs_record *r, const char *leaf)
{
    zero((u8 *)r->name, NAME_DISK);
    copy((u8 *)r->name, (const u8 *)leaf, slen(leaf));
}

/* The index-th used child of a directory, or -1.
   Remembers where it stopped, so listing a directory in order
   (index 0, 1, 2, ...) costs one pass instead of one pass per entry. */
static struct {
    u32 gen, parent, only_files;
    int index, slot;
} nc;

static int nth_child(u32 parent, int only_files, int index)
{
    u32 i = 0;
    int seen = 0;

    if (nc.gen == gen && nc.parent == parent &&
        nc.only_files == (u32)only_files && index > nc.index) {
        i = (u32)nc.slot + 1;
        seen = nc.index + 1;
    }

    for (; i < f_max; i++) {
        if (!table[i].used || table[i].parent_id != parent)
            continue;

        if (only_files && table[i].type != FTFS_TYPE_FILE)
            continue;

        if (seen++ != index) continue;

        nc.gen = gen;
        nc.parent = parent;
        nc.only_files = (u32)only_files;
        nc.index = index;
        nc.slot = (int)i;

        return (int)i;
    }

    return -1;
}

/* ---------------------------------------------------------
   Path resolution
   --------------------------------------------------------- */

/* Resolve a directory path. Returns ROOT_ID for root. */
static int resolve_dir(const char *path)
{
    char part[FTFS_NAME_LEN];
    u32 i = 0, j;
    u32 current = ROOT_ID;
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
                current = table[current].parent_id;
            continue;
        }

        found = find_child(current, part);
        if (found < 0) return FTFS_ERR_NOTFOUND;

        if (table[found].type != FTFS_TYPE_DIR)
            return FTFS_ERR_NOTDIR;

        current = (u32)found;
    }

    return (int)current;
}

/* Split a path into its parent directory and final name. */
static int split_path(const char *path, u32 *parent, char *leaf)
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

    *parent = (u32)p;
    return 0;
}

static int find_path(const char *path)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent;
    int r;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    r = find_child(parent, leaf);
    if (r < 0) return FTFS_ERR_NOTFOUND;

    return r;
}

/* ---------------------------------------------------------
   Layout and formatting
   --------------------------------------------------------- */

static int layout(u32 total, u32 *max_files, u32 *tb, u32 *mb, u32 *first)
{
    u32 mf;

    if (total < MIN_BLOCKS) return -1;

    mf = total / 16u;
    if (mf > FTFS_TABLE_CAP) mf = FTFS_TABLE_CAP;
    if (mf < 64u) mf = 64u;
    mf &= ~7u;

    *max_files = mf;
    *tb = mf / REC_PER_BLOCK;
    *mb = (total + MAP_BITS - 1u) / MAP_BITS;
    *first = 1u + *tb + *mb;

    if (*first + 8u > total) return -1;

    return 0;
}

/* Writes an empty filesystem. Touches no global state.
   The superblock is written last, so a half-formatted disk is not mistaken
   for a good one. */
static int format_dev(int ch, int sl, u32 base, u32 total,
                      void (*cb)(int pct))
{
    u8 sec[BLOCK_SIZE] __attribute__((aligned(4)));
    u32 mf, tb, mb, first, b, i, k, step = 0;

    if (layout(total, &mf, &tb, &mb, &first)) return FTFS_ERR_SPACE;

    for (b = 1; b <= first; b++) {
        u32 blk = (b == first) ? 0 : b;

        zero(sec, BLOCK_SIZE);

        if (blk == 0) {
            ftfs_super *sb = (ftfs_super *)sec;

            sb->magic = MAGIC;
            sb->version = FTFS_VERSION;
            sb->block_size = BLOCK_SIZE;
            sb->total_blocks = total;
            sb->max_files = mf;
            sb->files_used = 0;
            sb->table_blocks = tb;
            sb->map_blocks = mb;
            sb->first_data = first;
            sb->free_blocks = total - first;
        } else if (blk > tb) {
            u32 first_bit = (blk - 1u - tb) * MAP_BITS;

            if (first_bit + MAP_BITS <= first) {
                for (i = 0; i < BLOCK_SIZE; i++) sec[i] = 0xFF;
            } else if (first_bit >= first &&
                       first_bit + MAP_BITS <= total) {
                /* all free: already zero */
            } else {
                for (i = 0; i < BLOCK_SIZE; i++) {
                    u8 v = 0;

                    for (k = 0; k < 8; k++) {
                        u32 n = first_bit + i * 8u + k;

                        if (n < first || n >= total)
                            v |= (u8)(1u << k);
                    }

                    sec[i] = v;
                }
            }
        }

        ata_select2(ch, sl);

        if (ata_write(base + blk, 1, sec))
            return FTFS_ERR_DISK;

        if (cb && (((++step) % 8) == 0 || b == first))
            cb((int)(step * 100u / first));
    }

    return 0;
}

static int mount_at(int ch, int sl, u32 base, u32 dev)
{
    u32 i, used = 0, total;

    f_ch = ch;
    f_sl = sl;
    f_base = base;
    f_dev = dev;
    f_mounted = 0;
    f_total = 0;
    map_cached = NO_MAP;

    ata_select2(ch, sl);

    if (ata_read(base, 1, sb_raw)) return 0;

    if (SUPER->magic != MAGIC ||
        SUPER->version != FTFS_VERSION ||
        SUPER->block_size != BLOCK_SIZE)
        return 0;

    total = SUPER->total_blocks;

    if (total < MIN_BLOCKS) return 0;
    if (dev && (base >= dev || total > dev - base)) return 0;

    if (SUPER->max_files < 8 ||
        SUPER->max_files > FTFS_TABLE_CAP ||
        (SUPER->max_files & 7u))
        return 0;

    if (SUPER->table_blocks != SUPER->max_files / REC_PER_BLOCK) return 0;
    if (SUPER->map_blocks != (total + MAP_BITS - 1u) / MAP_BITS) return 0;
    if (SUPER->first_data != 1u + SUPER->table_blocks + SUPER->map_blocks) return 0;
    if (SUPER->first_data >= total) return 0;
    if (SUPER->free_blocks > total - SUPER->first_data) return 0;
    if (SUPER->files_used > SUPER->max_files) return 0;

    f_total = total;
    f_max = SUPER->max_files;
    f_tblocks = SUPER->table_blocks;
    f_mblocks = SUPER->map_blocks;
    f_first = SUPER->first_data;

    zero((u8 *)table, f_max * (u32)sizeof(ftfs_record));
    zero(tdirty, sizeof(tdirty));

    if (dread(1, f_tblocks, table)) {
        f_total = 0;
        return 0;
    }

    for (i = 0; i < f_max; i++) {
        if (!record_valid(i)) {
            f_total = 0;
            return 0;
        }

        if (table[i].used) used++;
    }

    if (used != SUPER->files_used) {
        f_total = 0;
        return 0;
    }

    f_hint = f_first;
    gen++;
    nc.gen = 0;

    f_mounted = 1;
    return 1;
}

/* Formats the device that is currently selected, full size, then mounts it. */
static int format_current(void)
{
    u32 total;

    if (f_dev <= f_base) return -1;

    total = f_dev - f_base;

    if (format_dev(f_ch, f_sl, f_base, total, 0)) return -1;

    return mount_at(f_ch, f_sl, f_base, f_dev) ? 0 : -1;
}

void ftfs_format(void)
{
    format_current();
}

/* Optional boot diagnostics. The kernel registers a function that
   prints one line (for example into klog); without it ftfs_init is
   silent, as before. */
static void (*f_log)(const char *msg);

void ftfs_set_log(void (*fn)(const char *msg))
{
    f_log = fn;
}

/* Logs `text`, followed by the decimal number n when have_num is set. */
static void log_msg(const char *text, int have_num, u32 n)
{
    char buf[96];
    char tmp[11];
    u32 i = 0, d = 0;

    if (!f_log) return;

    while (text[i] && i < 80) {
        buf[i] = text[i];
        i++;
    }

    if (have_num) {
        if (n == 0) tmp[d++] = '0';

        while (n && d < 10) {
            tmp[d++] = (char)('0' + n % 10u);
            n /= 10u;
        }

        while (d) buf[i++] = tmp[--d];
    }

    buf[i] = 0;
    f_log(buf);
}

int ftfs_init_disk(void)
{
    u8 sec[BLOCK_SIZE] __attribute__((aligned(4)));
    u32 i, nz = 0;

    f_mounted = 0;

    /* 1. Installed disk: primary master, filesystem at the install base. */
    ata_select2(0, 0);

    if (ata_init() == 0) {
        log_msg("ftfs: primary master found, sectors ", 1, ata_sector_count());

        if (mount_at(0, 0, FTFS_INSTALL_BASE, ata_sector_count())) {
            log_msg("ftfs: mounted installed disk on primary master", 0, 0);
            return 1;
        }

        log_msg("ftfs: no FTFS on primary master at sector ", 1, FTFS_INSTALL_BASE);
    } else {
        log_msg("ftfs: no primary master (ata_init failed)", 0, 0);
    }

    /* 2. Data disk: primary slave, filesystem at sector 0. */
    ata_select2(0, 1);

    if (ata_init() != 0) {
        log_msg("ftfs: no primary slave (ata_init failed)", 0, 0);
        return 0;
    }

    log_msg("ftfs: primary slave found, sectors ", 1, ata_sector_count());

    if (mount_at(0, 1, 0, ata_sector_count())) {
        log_msg("ftfs: mounted data disk on primary slave", 0, 0);
        return 1;
    }

    /* mount_at left the device fields pointing at the second drive. */
    f_total = 0;

    ata_select2(0, 1);
    if (ata_read(0, 1, sec)) {
        log_msg("ftfs: cannot read sector 0 of primary slave", 0, 0);
        return 0;
    }

    for (i = 0; i < BLOCK_SIZE; i++)
        nz |= sec[i];

    /* Never automatically format a nonblank unknown disk. */
    if (nz) {
        log_msg("ftfs: primary slave is not blank and not FTFS, not formatting", 0, 0);
        return 0;
    }

    if (format_current()) {
        log_msg("ftfs: formatting the blank primary slave failed", 0, 0);
        return 0;
    }

    log_msg("ftfs: formatted blank primary slave", 0, 0);
    return 2;
}

int ftfs_init(void)
{
    int r = ftfs_init_disk();
    if (r) return r;

    if (ftfs_format_disk(2, 0, 0, 0) || !mount_at(2, 0, 0, ata_sector_count()))
        return 0;

    log_msg("ftfs: using RAM disk, files are lost at power off", 0, 0);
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
    ftfs_super *sb = (ftfs_super *)sec;

    ata_select2(ch, sl);

    if (ata_read(base, 1, sec)) return 0;

    return sb->magic == MAGIC && sb->version == FTFS_VERSION;
}

int ftfs_format_disk(int ch, int sl, u32 base,
                     void (*cb)(int pct))
{
    u32 dev;

    ata_select2(ch, sl);

    if (ata_init() != 0) return FTFS_ERR_DISK;

    dev = ata_sector_count();
    if (dev <= base) return FTFS_ERR_DISK;

    return format_dev(ch, sl, base, dev - base, cb);
}

/* ---------------------------------------------------------
   Directory operations
   --------------------------------------------------------- */

int ftfs_mkdir(const char *path)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent;
    int slot, r;

    if (!f_mounted) return FTFS_ERR_DISK;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    if (find_child(parent, leaf) >= 0)
        return FTFS_ERR_EXISTS;

    slot = free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    zero((u8 *)&table[slot], sizeof(ftfs_record));

    set_name(&table[slot], leaf);

    table[slot].used = 1;
    table[slot].type = FTFS_TYPE_DIR;
    table[slot].parent_id = parent;
    table[slot].modified = now();

    rec_touch((u32)slot);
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

    if (table[i].type != FTFS_TYPE_DIR)
        return FTFS_ERR_NOTDIR;

    if (!directory_empty((u32)i))
        return FTFS_ERR_NOTEMPTY;

    zero((u8 *)&table[i], sizeof(ftfs_record));
    rec_touch((u32)i);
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

    if (table[i].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    n = table[i].size < max ? table[i].size : max;
    first = table[i].first_block;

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

/* Writes the new data first, then replaces the record, then frees the old
   blocks. A crash can leak blocks but never lose the old copy early. */
int ftfs_write_path(const char *path, const u8 *data, u32 len)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent, blocks, full, rem, start = 0;
    u32 old_first = 0, old_count = 0;
    int r, slot, old;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (len && !data) return FTFS_ERR_PATH;

    r = split_path(path, &parent, leaf);
    if (r < 0) return r;

    old = find_child(parent, leaf);

    if (old >= 0 && table[old].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    slot = old >= 0 ? old : free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    blocks = blocks_for(len);

    r = alloc(blocks, &start);
    if (r) return r;

    full = len / BLOCK_SIZE;
    rem = len % BLOCK_SIZE;

    if (full && dwrite(start, full, data))
        return FTFS_ERR_DISK;

    if (rem) {
        copy(io_buffer, data + full * BLOCK_SIZE, rem);
        zero(io_buffer + rem, BLOCK_SIZE - rem);

        if (dwrite(start + full, 1, io_buffer))
            return FTFS_ERR_DISK;
    }

    if (claim(start, blocks)) return FTFS_ERR_DISK;

    if (old >= 0) {
        old_first = table[old].first_block;
        old_count = table[old].block_count;
    }

    zero((u8 *)&table[slot], sizeof(ftfs_record));

    set_name(&table[slot], leaf);

    table[slot].size = len;
    table[slot].first_block = blocks ? start : 0;
    table[slot].block_count = blocks;
    table[slot].used = 1;
    table[slot].type = FTFS_TYPE_FILE;
    table[slot].parent_id = parent;
    table[slot].modified = now();

    rec_touch((u32)slot);

    if (old < 0)
        SUPER->files_used++;

    if (meta_save()) return FTFS_ERR_DISK;

    if (release(old_first, old_count)) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_write(const char *name, const u8 *data, u32 len)
{
    return ftfs_write_path(name, data, len);
}

int ftfs_delete_path(const char *path)
{
    int i;
    u32 first, count;

    if (!f_mounted) return FTFS_ERR_DISK;

    i = find_path(path);
    if (i < 0) return i;

    if (table[i].type == FTFS_TYPE_DIR)
        return FTFS_ERR_ISDIR;

    first = table[i].first_block;
    count = table[i].block_count;

    zero((u8 *)&table[i], sizeof(ftfs_record));
    rec_touch((u32)i);

    SUPER->files_used--;

    if (meta_save()) return FTFS_ERR_DISK;

    if (release(first, count)) return FTFS_ERR_DISK;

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
    int parent, i;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (!name || !size || !is_dir || index < 0)
        return FTFS_ERR_PATH;

    parent = resolve_dir(dir_path);
    if (parent < 0) return parent;

    i = nth_child((u32)parent, 0, index);
    if (i < 0) return FTFS_ERR_NOTFOUND;

    copy((u8 *)name, (const u8 *)table[i].name, NAME_LEN);
    *size = table[i].size;
    *is_dir = table[i].type == FTFS_TYPE_DIR;

    return 0;
}

/* Backwards-compatible root file listing. */
int ftfs_entry(int index, char *name, u32 *size)
{
    int i;

    if (!f_mounted || !name || !size || index < 0)
        return -1;

    i = nth_child(ROOT_ID, 1, index);
    if (i < 0) return -1;

    copy((u8 *)name, (const u8 *)table[i].name, NAME_LEN);
    *size = table[i].size;

    return 0;
}

int ftfs_stat(const char *path, u32 *size, int *is_dir)
{
    int i;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (!size || !is_dir) return FTFS_ERR_PATH;

    i = find_path(path);
    if (i < 0) return i;

    *size = table[i].size;
    *is_dir = table[i].type == FTFS_TYPE_DIR;

    return 0;
}

int ftfs_mtime(const char *path, u64 *modified)
{
    int i;

    if (!f_mounted) return FTFS_ERR_DISK;
    if (!modified) return FTFS_ERR_PATH;

    i = find_path(path);
    if (i < 0) return i;

    *modified = table[i].modified;

    return 0;
}

u32 ftfs_free_blocks(void)
{
    if (!f_mounted) return 0;
    return SUPER->free_blocks;
}

u32 ftfs_total_blocks(void)
{
    if (!f_mounted) return 0;
    return f_total - f_first;
}

int ftfs_info(u32 *max_files, u32 *files_used)
{
    if (!f_mounted) return 0;

    if (max_files) *max_files = f_max;
    if (files_used) *files_used = SUPER->files_used;

    return 1;
}

/* ---------------------------------------------------------
   Rename and move
   --------------------------------------------------------- */

static int is_descendant(u32 possible_child, u32 ancestor)
{
    u32 p = possible_child, limit = 0;

    while (p != ROOT_ID && limit++ < f_max) {
        if (p == ancestor) return 1;
        p = table[p].parent_id;
    }

    return 0;
}

int ftfs_rename(const char *old_path, const char *new_path)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent;
    int old, r, collision;

    if (!f_mounted) return FTFS_ERR_DISK;

    old = find_path(old_path);
    if (old < 0) return old;

    r = split_path(new_path, &parent, leaf);
    if (r < 0) return r;

    if (parent != table[old].parent_id)
        return FTFS_ERR_PATH;

    collision = find_child(parent, leaf);

    if (collision >= 0 && collision != old)
        return FTFS_ERR_EXISTS;

    set_name(&table[old], leaf);
    rec_touch((u32)old);

    if (table_flush()) return FTFS_ERR_DISK;

    return 0;
}

int ftfs_move(const char *old_path, const char *new_path)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent;
    int old, r, collision;

    if (!f_mounted) return FTFS_ERR_DISK;

    old = find_path(old_path);
    if (old < 0) return old;

    r = split_path(new_path, &parent, leaf);
    if (r < 0) return r;

    collision = find_child(parent, leaf);

    if (collision >= 0 && collision != old)
        return FTFS_ERR_EXISTS;

    if (table[old].type == FTFS_TYPE_DIR &&
        parent != ROOT_ID &&
        is_descendant(parent, (u32)old))
        return FTFS_ERR_PATH;

    set_name(&table[old], leaf);
    table[old].parent_id = parent;
    rec_touch((u32)old);

    if (table_flush()) return FTFS_ERR_DISK;

    return 0;
}

/* ---------------------------------------------------------
   Copy
   --------------------------------------------------------- */

int ftfs_copy(const char *source, const char *destination)
{
    char leaf[FTFS_NAME_LEN];
    u32 parent, b, blocks, n, start = 0;
    int src, slot, r;

    if (!f_mounted) return FTFS_ERR_DISK;

    src = find_path(source);
    if (src < 0) return src;

    if (table[src].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    r = split_path(destination, &parent, leaf);
    if (r < 0) return r;

    if (find_child(parent, leaf) >= 0)
        return FTFS_ERR_EXISTS;

    slot = free_slot();
    if (slot < 0) return FTFS_ERR_FULL;

    blocks = table[src].block_count;

    r = alloc(blocks, &start);
    if (r) return r;

    for (b = 0; b < blocks; b += n) {
        n = blocks - b;
        if (n > CHUNK_BLOCKS) n = CHUNK_BLOCKS;

        if (dread(table[src].first_block + b, n, chunk))
            return FTFS_ERR_DISK;

        if (dwrite(start + b, n, chunk))
            return FTFS_ERR_DISK;
    }

    if (claim(start, blocks)) return FTFS_ERR_DISK;

    zero((u8 *)&table[slot], sizeof(ftfs_record));

    set_name(&table[slot], leaf);

    table[slot].size = table[src].size;
    table[slot].first_block = blocks ? start : 0;
    table[slot].block_count = blocks;
    table[slot].used = 1;
    table[slot].type = FTFS_TYPE_FILE;
    table[slot].parent_id = parent;
    table[slot].modified = now();

    rec_touch((u32)slot);
    SUPER->files_used++;

    if (meta_save()) return FTFS_ERR_DISK;

    return 0;
}

/* ---------------------------------------------------------
   Truncate
   --------------------------------------------------------- */

/* Shrinking happens in place: the tail blocks are freed and the unused part
   of the last block is zeroed. Growing rebuilds the file in a new run, with
   zeros in the new bytes. */
int ftfs_truncate(const char *path, u32 new_size)
{
    int i, r;
    u32 old_blocks, new_blocks, old_size, old_first, b, n, start = 0;

    if (!f_mounted) return FTFS_ERR_DISK;

    i = find_path(path);
    if (i < 0) return i;

    if (table[i].type != FTFS_TYPE_FILE)
        return FTFS_ERR_ISDIR;

    old_size = table[i].size;
    if (new_size == old_size) return 0;

    old_blocks = table[i].block_count;
    old_first = table[i].first_block;
    new_blocks = blocks_for(new_size);

    if (new_blocks <= old_blocks) {
        u32 tail_first = old_first + new_blocks;
        u32 tail_count = old_blocks - new_blocks;
        u32 keep = new_size % BLOCK_SIZE;

        if (new_size < old_size && new_blocks && keep) {
            if (dread(old_first + new_blocks - 1, 1, io_buffer))
                return FTFS_ERR_DISK;

            zero(io_buffer + keep, BLOCK_SIZE - keep);

            if (dwrite(old_first + new_blocks - 1, 1, io_buffer))
                return FTFS_ERR_DISK;
        }

        table[i].size = new_size;
        table[i].block_count = new_blocks;
        if (!new_blocks) table[i].first_block = 0;
        table[i].modified = now();

        rec_touch((u32)i);

        if (meta_save()) return FTFS_ERR_DISK;

        if (release(tail_first, tail_count)) return FTFS_ERR_DISK;

        return 0;
    }

    r = alloc(new_blocks, &start);
    if (r) return r;

    for (b = 0; b < old_blocks; b += n) {
        n = old_blocks - b;
        if (n > CHUNK_BLOCKS) n = CHUNK_BLOCKS;

        if (dread(old_first + b, n, chunk))
            return FTFS_ERR_DISK;

        if (dwrite(start + b, n, chunk))
            return FTFS_ERR_DISK;
    }

    zero(chunk, sizeof(chunk));

    for (b = old_blocks; b < new_blocks; b += n) {
        n = new_blocks - b;
        if (n > CHUNK_BLOCKS) n = CHUNK_BLOCKS;

        if (dwrite(start + b, n, chunk))
            return FTFS_ERR_DISK;
    }

    if (claim(start, new_blocks)) return FTFS_ERR_DISK;

    table[i].size = new_size;
    table[i].first_block = start;
    table[i].block_count = new_blocks;
    table[i].modified = now();

    rec_touch((u32)i);

    if (meta_save()) return FTFS_ERR_DISK;

    if (release(old_first, old_blocks)) return FTFS_ERR_DISK;

    return 0;
}
/* fish technology file system, not ntfs, FTFS.*/