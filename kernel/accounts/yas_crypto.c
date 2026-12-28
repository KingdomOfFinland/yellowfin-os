
#include "yas_crypto.h"

#include <stddef.h>

#include "../../drivers/tls/mbedtls/include/mbedtls/md.h"
#include "../../drivers/tls/mbedtls/include/mbedtls/platform_util.h"

#define YAS_PBKDF2_ITERATIONS 600000u
#define YAS_PBKDF2_BLOCK_SIZE 32u

static void yas_crypto_wipe(void *ptr, size_t len)
{
    mbedtls_platform_zeroize(ptr, len);
}

int yas_crypto_pbkdf2_sha256(const char *password,
                             const u8 *salt, u32 salt_len,
                             u8 *out, u32 out_len)
{
    const mbedtls_md_info_t *md;
    unsigned char u[YAS_PBKDF2_BLOCK_SIZE];
    unsigned char t[YAS_PBKDF2_BLOCK_SIZE];
    unsigned char next_u[YAS_PBKDF2_BLOCK_SIZE];
    unsigned char block_salt[128];
    size_t password_len = 0;
    u32 block = 1;
    u32 produced = 0;
    u32 i, j;
    int rc = -1;

    if (!password || !salt || !out || !out_len ||
        salt_len > sizeof(block_salt) - 4u)
        return -1;

    while (password_len <= 127u && password[password_len])
        password_len++;

    if (!password_len || password_len > 127u)
        return -1;

    md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md || mbedtls_md_get_size(md) != YAS_PBKDF2_BLOCK_SIZE)
        return -1;

    while (produced < out_len) {
        u32 take;

        for (i = 0; i < salt_len; i++)
            block_salt[i] = salt[i];

        block_salt[salt_len]     = (unsigned char)(block >> 24);
        block_salt[salt_len + 1] = (unsigned char)(block >> 16);
        block_salt[salt_len + 2] = (unsigned char)(block >> 8);
        block_salt[salt_len + 3] = (unsigned char)block;

        if (mbedtls_md_hmac(md, (const unsigned char *)password,
                            password_len, block_salt, salt_len + 4u, u) != 0)
            goto cleanup;

        for (i = 0; i < YAS_PBKDF2_BLOCK_SIZE; i++)
            t[i] = u[i];

        for (j = 1; j < YAS_PBKDF2_ITERATIONS; j++) {
            if (mbedtls_md_hmac(md, (const unsigned char *)password,
                                password_len, u, sizeof(u), next_u) != 0)
                goto cleanup;

            for (i = 0; i < YAS_PBKDF2_BLOCK_SIZE; i++) {
                u[i] = next_u[i];
                t[i] ^= next_u[i];
            }
        }

        take = out_len - produced;
        if (take > YAS_PBKDF2_BLOCK_SIZE)
            take = YAS_PBKDF2_BLOCK_SIZE;

        for (i = 0; i < take; i++)
            out[produced + i] = t[i];

        produced += take;

        if (++block == 0 && produced < out_len)
            goto cleanup;
    }

    rc = 0;

cleanup:
    yas_crypto_wipe(u, sizeof(u));
    yas_crypto_wipe(t, sizeof(t));
    yas_crypto_wipe(next_u, sizeof(next_u));
    yas_crypto_wipe(block_salt, sizeof(block_salt));

    if (rc != 0)
        yas_crypto_wipe(out, out_len);

    return rc;
}
