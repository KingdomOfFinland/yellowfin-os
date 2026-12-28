#ifndef YAS_H
#define YAS_H

#include "ftfs.h"

#define YAS_MAX_USERS       32u
#define YAS_USERNAME_MAX    20u
#define YAS_HOME_MAX        64u
#define YAS_SALT_SIZE       16u
#define YAS_HASH_SIZE       32u

#define YAS_UID_ROOT        0u
#define YAS_UID_FIRST       1000u

typedef enum {
    YAS_ROLE_USER = 0,
    YAS_ROLE_ADMIN = 1
} yas_role_t;

typedef enum {
    YAS_OK = 0,
    YAS_ERR_INVALID = -1,
    YAS_ERR_FULL = -2,
    YAS_ERR_EXISTS = -3,
    YAS_ERR_NOT_FOUND = -4,
    YAS_ERR_CRYPTO = -5,
    YAS_ERR_AUTH = -6,
    YAS_ERR_STORAGE = -7,
    YAS_ERR_CORRUPT = -8
} yas_result_t;

/* The platform must provide a cryptographically secure random source and
   a password KDF (for example PBKDF2-HMAC-SHA256 with a strong iteration
   count). YAS deliberately has no insecure fallback. */
typedef int (*yas_random_fn)(u8 *out, u32 len);
typedef int (*yas_password_kdf_fn)(const char *password,
                                   const u8 *salt, u32 salt_len,
                                   u8 *out, u32 out_len);

typedef struct {
    u32 uid;
    char username[YAS_USERNAME_MAX];
    char home[YAS_HOME_MAX];
    yas_role_t role;
    u8 enabled;
} yas_user_t;

void yas_set_crypto(yas_random_fn random_fn,
                    yas_password_kdf_fn kdf_fn);

yas_result_t yas_init(void);
yas_result_t yas_create_user(const char *username,
                             const char *password,
                             yas_role_t role,
                             u32 *uid_out);
yas_result_t yas_delete_user(u32 uid);
yas_result_t yas_find_user(const char *username, yas_user_t *out);
yas_result_t yas_authenticate(const char *username,
                              const char *password,
                              u32 *uid_out);
yas_result_t yas_list_users(yas_user_t *out, u32 capacity, u32 *count_out);

u32 yas_current_uid(void);
int yas_is_admin(void);
/* True when YAS has both crypto callbacks configured. This reports provider
   registration, not an independent hardware/security certification. */
int yas_rng_available(void);
void yas_logout(void);

#endif