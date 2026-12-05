#ifndef FTFS_H
#define FTFS_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;

/* Installed filesystem begins at 8 MiB.
   The kernel image is written before it, and at about 5000 sectors the
   old 1 MiB (2048) base would overlap it. Everything that needs the
   base (install.c, payload.c, ftfs_init) must use this macro. */
#define FTFS_INSTALL_BASE 16384u

#define FTFS_VERSION       3

/* The file table lives in RAM (64 bytes per entry in .bss).
   Raise this to allow more files: 8192 = 512 KB of RAM,
   16384 = 1 MB. Must be a multiple of 8. The count on a disk is
   chosen at format time as min(this, disk blocks / 16). */
#ifndef FTFS_TABLE_CAP
#define FTFS_TABLE_CAP     8192
#endif
#define FTFS_MAX_FILES     FTFS_TABLE_CAP

/* Longest name the API accepts, including the terminating zero.
   Records on disk have room for 32, so this can go up to 32 once
   every caller's name buffer is at least FTFS_NAME_LEN bytes. */
#define FTFS_NAME_LEN      20
#define FTFS_PATH_LEN      128

#define FTFS_TYPE_FILE     1
#define FTFS_TYPE_DIR      2

/* Error codes */
#define FTFS_OK             0
#define FTFS_ERR_NAME      -1
#define FTFS_ERR_FULL      -2
#define FTFS_ERR_SPACE     -3
#define FTFS_ERR_DISK      -4
#define FTFS_ERR_NOTFOUND  -5
#define FTFS_ERR_EXISTS    -6
#define FTFS_ERR_NOTDIR    -7
#define FTFS_ERR_ISDIR     -8
#define FTFS_ERR_NOTEMPTY  -9
#define FTFS_ERR_PATH      -10
#define FTFS_ERR_RANGE     -11

/* ftfs_init: 0 = no usable disk, 1 = mounted, 2 = blank disk formatted.
   ftfs_format formats the currently selected device at its full size. */
void ftfs_format(void);
int  ftfs_init(void);

/* Optional: register a function that prints one diagnostic line
   (for example into klog). ftfs_init then reports which drives it
   found and why a mount did or did not happen. */
void ftfs_set_log(void (*fn)(const char *msg));

int  ftfs_write(const char *name, const u8 *data, u32 len);
int  ftfs_read(const char *name, u8 *out, u32 max);
int  ftfs_delete(const char *name);
int  ftfs_entry(int index, char *name, u32 *size);

/* Free and total DATA blocks (512 bytes each). Free is kept in the
   superblock, so this is instant even on a huge disk. */
u32  ftfs_free_blocks(void);
u32  ftfs_total_blocks(void);

/* Counts: files_used and the table capacity of the mounted disk. */
int  ftfs_info(u32 *max_files, u32 *files_used);

int  ftfs_device(int *channel, int *slave, u32 *base);

/* Formats the whole device from `base` to its last sector.
   The size comes from ATA IDENTIFY, so no size is passed in. */
int  ftfs_format_disk(int channel, int slave, u32 base,
                      void (*cb)(int pct));
int  ftfs_probe(int channel, int slave, u32 base);

/* Timestamps are seconds since 1970 as u64 (good far past the year
   4000, even on a 32-bit kernel). The kernel supplies the clock:
   call ftfs_set_clock(fn) once, where fn returns the current Unix
   time in seconds. Without it every timestamp is 0. */
void ftfs_set_clock(u64 (*now_seconds)(void));
int  ftfs_mtime(const char *path, u64 *modified);

/* Path operations. Paths are relative to the filesystem root.
   A leading slash is also accepted. */

int ftfs_mkdir(const char *path);
int ftfs_rmdir(const char *path);

int ftfs_read_path(const char *path, u8 *out, u32 max);
int ftfs_write_path(const char *path, const u8 *data, u32 len);
int ftfs_delete_path(const char *path);

int ftfs_rename(const char *old_path, const char *new_path);
int ftfs_move(const char *old_path, const char *new_path);
int ftfs_copy(const char *source, const char *destination);
int ftfs_truncate(const char *path, u32 new_size);

/* Lists entries directly inside a directory.
   dir_path may be "" or "/" for the root.
   is_dir receives 1 for a directory, 0 for a file. */
int ftfs_entry_ex(const char *dir_path, int index,
                  char *name, u32 *size, int *is_dir);

/* Gets information about a path. */
int ftfs_stat(const char *path, u32 *size, int *is_dir);

#endif