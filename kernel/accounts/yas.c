#include "yas.h"
#include "yas_crypto.h"

#define YAS_DB_PATH       "/System/YAS/accounts.dat"
#define YAS_DB_MAGIC      0x31534159u /* "YAS1" */
#define YAS_DB_VERSION    1u
#define YAS_PASSWORD_MAX  127u

typedef struct {
    u32 magic;
    u16 version;
    u16 record_size;
    u32 count;
    u32 next_uid;
} __attribute__((packed)) yas_db_header_t;

typedef struct {
    u32 uid;
    char username[YAS_USERNAME_MAX];
    char home[YAS_HOME_MAX];
    u8 role;
    u8 enabled;
    u8 salt[YAS_SALT_SIZE];
    u8 password_hash[YAS_HASH_SIZE];
    u8 reserved[2];
} __attribute__((packed)) yas_db_record_t;

typedef struct {
    yas_db_header_t header;
    yas_db_record_t records[YAS_MAX_USERS];
} yas_db_t;

typedef char yas_record_size_check[
    (sizeof(yas_db_record_t) == 140u) ? 1 : -1
];

static yas_db_t db;
static yas_random_fn random_source;
static yas_password_kdf_fn password_kdf;
static u32 current_uid = 0xFFFFFFFFu;
static int initialized;

static void yas_zero(void *ptr, u32 len)
{
    u8 *p = (u8 *)ptr;
    while (len--) *p++ = 0;
}

static void yas_copy(void *dst, const void *src, u32 len)
{
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (len--) *d++ = *s++;
}

static u32 yas_strlen(const char *s, u32 limit)
{
    u32 n = 0;
    if (!s) return limit;
    while (n < limit && s[n]) n++;
    return n;
}

static int yas_streq(const char *a, const char *b)
{
    u32 i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

static int username_valid(const char *name)
{
    u32 i, n = yas_strlen(name, YAS_USERNAME_MAX);
    if (!n || n >= YAS_USERNAME_MAX) return 0;

    for (i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') ||
              c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int password_valid(const char *password)
{
    u32 n = yas_strlen(password, YAS_PASSWORD_MAX + 1u);
    return n >= 8u && n <= YAS_PASSWORD_MAX;
}

static int record_valid(const yas_db_record_t *r)
{
    if (!r->enabled) return 1;
    if (!username_valid(r->username)) return 0;
    if (r->role > YAS_ROLE_ADMIN) return 0;
    if (!r->home[0] || yas_strlen(r->home, YAS_HOME_MAX) >= YAS_HOME_MAX)
        return 0;
    return 1;
}

static int find_slot_by_name(const char *name)
{
    u32 i;
    for (i = 0; i < YAS_MAX_USERS; i++) {
        if (db.records[i].enabled &&
            yas_streq(db.records[i].username, name))
            return (int)i;
    }
    return -1;
}

static int find_slot_by_uid(u32 uid)
{
    u32 i;
    for (i = 0; i < YAS_MAX_USERS; i++) {
        if (db.records[i].enabled && db.records[i].uid == uid)
            return (int)i;
    }
    return -1;
}

static u32 active_count(void)
{
    u32 i, count = 0;
    for (i = 0; i < YAS_MAX_USERS; i++)
        if (db.records[i].enabled) count++;
    return count;
}

static int current_is_admin(void)
{
    int slot = find_slot_by_uid(current_uid);
    return slot >= 0 && db.records[slot].role == YAS_ROLE_ADMIN;
}

static yas_result_t ensure_directories(void)
{
    int r;
    r = ftfs_mkdir("/System");
    if (r < 0 && r != FTFS_ERR_EXISTS) return YAS_ERR_STORAGE;
    r = ftfs_mkdir("/System/YAS");
    if (r < 0 && r != FTFS_ERR_EXISTS) return YAS_ERR_STORAGE;
    r = ftfs_mkdir("/Users");
    if (r < 0 && r != FTFS_ERR_EXISTS) return YAS_ERR_STORAGE;
    return YAS_OK;
}

static yas_result_t save_database(void)
{
    int r;
    db.header.magic = YAS_DB_MAGIC;
    db.header.version = YAS_DB_VERSION;
    db.header.record_size = (u16)sizeof(yas_db_record_t);
    db.header.count = active_count();
    if (!db.header.next_uid) db.header.next_uid = YAS_UID_FIRST;

    r = ftfs_write_path(YAS_DB_PATH, (const u8 *)&db, (u32)sizeof(db));
    return r == FTFS_OK ? YAS_OK : YAS_ERR_STORAGE;
}

static void copy_public_user(yas_user_t *out, const yas_db_record_t *in)
{
    yas_zero(out, (u32)sizeof(*out));
    out->uid = in->uid;
    yas_copy(out->username, in->username, YAS_USERNAME_MAX);
    yas_copy(out->home, in->home, YAS_HOME_MAX);
    out->role = (yas_role_t)in->role;
    out->enabled = in->enabled;
}

void yas_set_crypto(yas_random_fn random_fn, yas_password_kdf_fn kdf_fn)
{
    random_source = random_fn;
    password_kdf = kdf_fn ? kdf_fn : yas_crypto_pbkdf2_sha256;
}

yas_result_t yas_init(void)
{
    int r;
    u32 i;

    initialized = 0;
    current_uid = 0xFFFFFFFFu;

    if (ensure_directories() != YAS_OK) return YAS_ERR_STORAGE;

    yas_zero(&db, (u32)sizeof(db));
    r = ftfs_read_path(YAS_DB_PATH, (u8 *)&db, (u32)sizeof(db));

    if (r == FTFS_ERR_NOTFOUND) {
        db.header.magic = YAS_DB_MAGIC;
        db.header.version = YAS_DB_VERSION;
        db.header.record_size = (u16)sizeof(yas_db_record_t);
        db.header.next_uid = YAS_UID_FIRST;
        if (save_database() != YAS_OK) return YAS_ERR_STORAGE;
        initialized = 1;
        return YAS_OK;
    }

    if (r != (int)sizeof(db)) return YAS_ERR_CORRUPT;
    if (db.header.magic != YAS_DB_MAGIC ||
        db.header.version != YAS_DB_VERSION ||
        db.header.record_size != sizeof(yas_db_record_t) ||
        db.header.count > YAS_MAX_USERS ||
        db.header.next_uid < YAS_UID_FIRST)
        return YAS_ERR_CORRUPT;

    for (i = 0; i < YAS_MAX_USERS; i++) {
        if (!record_valid(&db.records[i])) return YAS_ERR_CORRUPT;
    }

    if (active_count() != db.header.count) return YAS_ERR_CORRUPT;
    initialized = 1;
    return YAS_OK;
}

yas_result_t yas_create_user(const char *username,
                             const char *password,
                             yas_role_t role,
                             u32 *uid_out)
{
    u32 i, uid;
    yas_db_record_t *r = 0;
    char home[YAS_HOME_MAX];

    if (!initialized || !username_valid(username) ||
        !password_valid(password) ||
        (role != YAS_ROLE_USER && role != YAS_ROLE_ADMIN))
        return YAS_ERR_INVALID;

    if (find_slot_by_name(username) >= 0) return YAS_ERR_EXISTS;
    if (active_count() >= YAS_MAX_USERS) return YAS_ERR_FULL;

    /* The first account may bootstrap the machine administrator. After
       that, only an authenticated administrator may create accounts. */
    if (!active_count() && role != YAS_ROLE_ADMIN) return YAS_ERR_INVALID;
    if (active_count() && !current_is_admin()) return YAS_ERR_AUTH;

    if (!random_source || !password_kdf) return YAS_ERR_CRYPTO;

    for (i = 0; i < YAS_MAX_USERS; i++) {
        if (!db.records[i].enabled) {
            r = &db.records[i];
            break;
        }
    }
    if (!r) return YAS_ERR_FULL;

    uid = db.header.next_uid;
    if (uid < YAS_UID_FIRST || uid == 0xFFFFFFFFu)
        return YAS_ERR_FULL;

    yas_zero(r, (u32)sizeof(*r));
    r->uid = uid;
    yas_copy(r->username, username, yas_strlen(username, YAS_USERNAME_MAX));
    r->role = (u8)role;
    r->enabled = 1;

    /* Construct the home path without snprintf/libc. */
    yas_zero(home, (u32)sizeof(home));
    yas_copy(home, "/Users/", 7);
    yas_copy(home + 7, username, yas_strlen(username, YAS_USERNAME_MAX));
    home[7 + yas_strlen(username, YAS_USERNAME_MAX)] = 0;
    yas_copy(r->home, home, (u32)sizeof(home));

    if (random_source(r->salt, YAS_SALT_SIZE) != 0 ||
        password_kdf(password, r->salt, YAS_SALT_SIZE,
                     r->password_hash, YAS_HASH_SIZE) != 0) {
        yas_zero(r, (u32)sizeof(*r));
        return YAS_ERR_CRYPTO;
    }

    if (ftfs_mkdir(r->home) < 0) {
        yas_zero(r, (u32)sizeof(*r));
        return YAS_ERR_STORAGE;
    }

    db.header.next_uid++;
    if (save_database() != YAS_OK) {
        yas_zero(r, (u32)sizeof(*r));
        db.header.next_uid--;
        return YAS_ERR_STORAGE;
    }

    if (uid_out) *uid_out = uid;
    return YAS_OK;
}

yas_result_t yas_delete_user(u32 uid)
{
    int slot;
    char home[YAS_HOME_MAX];

    if (!initialized || !current_is_admin()) return YAS_ERR_AUTH;
    if (uid == YAS_UID_ROOT || uid == current_uid) return YAS_ERR_INVALID;

    slot = find_slot_by_uid(uid);
    if (slot < 0) return YAS_ERR_NOT_FOUND;

    yas_copy(home, db.records[slot].home, YAS_HOME_MAX);
    yas_zero(&db.records[slot], (u32)sizeof(db.records[slot]));

    if (save_database() != YAS_OK) return YAS_ERR_STORAGE;

    /* Home removal is intentionally not recursive. Files must be handled
       by a separate account-removal workflow before the directory is gone. */
    (void)ftfs_rmdir(home);
    return YAS_OK;
}

yas_result_t yas_find_user(const char *username, yas_user_t *out)
{
    int slot;
    if (!initialized || !username || !out) return YAS_ERR_INVALID;
    slot = find_slot_by_name(username);
    if (slot < 0) return YAS_ERR_NOT_FOUND;
    copy_public_user(out, &db.records[slot]);
    return YAS_OK;
}

yas_result_t yas_authenticate(const char *username,
                              const char *password,
                              u32 *uid_out)
{
    int slot;
    u8 candidate[YAS_HASH_SIZE];

    if (!initialized || !username || !password) return YAS_ERR_INVALID;
    if (!password_kdf) return YAS_ERR_CRYPTO;

    slot = find_slot_by_name(username);
    if (slot < 0) return YAS_ERR_AUTH;

    if (password_kdf(password, db.records[slot].salt, YAS_SALT_SIZE,
                     candidate, YAS_HASH_SIZE) != 0) {
        yas_zero(candidate, YAS_HASH_SIZE);
        return YAS_ERR_CRYPTO;
    }

    {
        u32 i;
        u8 diff = 0;
        for (i = 0; i < YAS_HASH_SIZE; i++)
            diff |= (u8)(candidate[i] ^ db.records[slot].password_hash[i]);
        yas_zero(candidate, YAS_HASH_SIZE);
        if (diff) return YAS_ERR_AUTH;
    }

    current_uid = db.records[slot].uid;
    if (uid_out) *uid_out = current_uid;
    return YAS_OK;
}

yas_result_t yas_list_users(yas_user_t *out, u32 capacity, u32 *count_out)
{
    u32 i, count = 0;
    if (!initialized || (!out && capacity)) return YAS_ERR_INVALID;

    for (i = 0; i < YAS_MAX_USERS; i++) {
        if (!db.records[i].enabled) continue;
        if (count < capacity) copy_public_user(&out[count], &db.records[i]);
        count++;
    }

    if (count_out) *count_out = count;
    return count > capacity ? YAS_ERR_FULL : YAS_OK;
}

u32 yas_current_uid(void)
{
    return current_uid;
}

int yas_is_admin(void)
{
    return current_is_admin();
}

int yas_rng_available(void)
{
    return random_source != 0 && password_kdf != 0;
}


void yas_logout(void)
{
    current_uid = 0xFFFFFFFFu;
}