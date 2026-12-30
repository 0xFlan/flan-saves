/* Easy Save 3 (Unity): a save encrypted with AES-128-CBC, its IV in the first 16 bytes and its key made from a
 * password and that IV (PBKDF2-HMAC-SHA1, 100 rounds). Most games keep the library's own password. */
#ifndef GARLIC_UV_ES3_H
#define GARLIC_UV_ES3_H

#include <stddef.h>
#include <stdint.h>

/* the decrypted bytes (malloc'ed) when one of the known passwords opens d and what's inside reads as a save
 * (JSON, or gzip around it); *pw gets the password's number. NULL otherwise. */
uint8_t *uv_es3_decrypt(const uint8_t *d, size_t n, size_t *out_n, int *pw);
/* plain encrypted again with password pw and the IV iv (16 bytes): IV + ciphertext. 0 ok */
int uv_es3_encrypt(const uint8_t *plain, size_t n, int pw, const uint8_t iv[16], uint8_t **out, size_t *out_n);
const char *uv_es3_password(int pw);

#endif
