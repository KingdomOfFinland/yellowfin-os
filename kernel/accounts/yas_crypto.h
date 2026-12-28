#ifndef YAS_CRYPTO_H
#define YAS_CRYPTO_H

#include "yas.h"

/* PBKDF2-HMAC-SHA256 password KDF.
   Compatible with yas_password_kdf_fn. */
int yas_crypto_pbkdf2_sha256(const char *password,
                             const u8 *salt, u32 salt_len,
                             u8 *out, u32 out_len);

#endif