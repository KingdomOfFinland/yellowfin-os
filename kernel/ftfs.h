
#ifndef FTFS_H
#define FTFS_H

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

/* Installed filesystem begins at 1 MiB. */
#define FTFS_INSTALL_BASE 2048u

#define FTFS_VERSION       2
#define FTFS_MAX_FILES     64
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

void ftfs_format(void);
int  ftfs_init(void);

int  ftfs_write(const char *name, const u8 *data, u32 len);
int  ftfs_read(const char *name, u8 *out, u32 max);
int  ftfs_delete(const char *name);
int  ftfs_entry(int index, char *name, u32 *size);

u32  ftfs_free_blocks(void);

int  ftfs_device(int *channel, int *slave, u32 *base);
int  ftfs_format_disk(int channel, int slave, u32 base,
                      void (*cb)(int pct));
int  ftfs_probe(int channel, int slave, u32 base);

/* v2 path operations. Paths are relative to the filesystem root.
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
