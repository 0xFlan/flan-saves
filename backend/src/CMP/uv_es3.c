/* Easy Save 3: AES-128-CBC with PKCS#7 padding, key = PBKDF2-HMAC-SHA1(password, IV, 100, 16). */
#include "uv_es3.h"
#include "uv_hash.h"

#include <stdlib.h>
#include <string.h>

static const char *const PASSWORDS[] = {"password"};
#define NPW ((int)(sizeof PASSWORDS / sizeof PASSWORDS[0]))

const char *uv_es3_password(int pw) { return pw >= 0 && pw < NPW ? PASSWORDS[pw] : ""; }

/* ---------------------------------------------------------------- AES-128 */
static uint8_t SB[256], ISB[256];
static int sb_ready;

static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint8_t mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; }
    return r;
}

static void sbox_init(void) {
    if (sb_ready) return;
    /* the S-box from the field's inverses and the affine map */
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));      /* p * 3 */
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;                                     /* q / 3 */
        uint8_t x = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4));
        SB[p] = x ^ 0x63;
    } while (p != 1);
    SB[0] = 0x63;
    for (int i = 0; i < 256; i++) ISB[SB[i]] = (uint8_t)i;
    sb_ready = 1;
}

static void expand(const uint8_t key[16], uint8_t rk[176]) {
    memcpy(rk, key, 16);
    uint8_t rc = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 16 == 0) {
            uint8_t f = t[0];
            t[0] = SB[t[1]] ^ rc; t[1] = SB[t[2]]; t[2] = SB[t[3]]; t[3] = SB[f];
            rc = xt(rc);
        }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}

static void enc_block(uint8_t s[16], const uint8_t rk[176]) {
    for (int i = 0; i < 16; i++) s[i] ^= rk[i];
    for (int r = 1; r <= 10; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = SB[s[(i + 4 * (i % 4)) % 16]];      /* sub bytes + shift rows */
        if (r < 10)
            for (int c = 0; c < 4; c++) {
                uint8_t a = t[4 * c], b = t[4 * c + 1], d = t[4 * c + 2], e = t[4 * c + 3];
                t[4 * c] = xt(a) ^ xt(b) ^ b ^ d ^ e;
                t[4 * c + 1] = a ^ xt(b) ^ xt(d) ^ d ^ e;
                t[4 * c + 2] = a ^ b ^ xt(d) ^ xt(e) ^ e;
                t[4 * c + 3] = xt(a) ^ a ^ b ^ d ^ xt(e);
            }
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
    }
}

static void dec_block(uint8_t s[16], const uint8_t rk[176]) {
    for (int i = 0; i < 16; i++) s[i] ^= rk[160 + i];
    for (int r = 9; r >= 0; r--) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = ISB[s[i]];      /* inverse shift rows + sub bytes */
        for (int i = 0; i < 16; i++) t[i] ^= rk[16 * r + i];
        if (r > 0)
            for (int c = 0; c < 4; c++) {
                uint8_t a = t[4 * c], b = t[4 * c + 1], d = t[4 * c + 2], e = t[4 * c + 3];
                t[4 * c] = mul(a, 14) ^ mul(b, 11) ^ mul(d, 13) ^ mul(e, 9);
                t[4 * c + 1] = mul(a, 9) ^ mul(b, 14) ^ mul(d, 11) ^ mul(e, 13);
                t[4 * c + 2] = mul(a, 13) ^ mul(b, 9) ^ mul(d, 14) ^ mul(e, 11);
                t[4 * c + 3] = mul(a, 11) ^ mul(b, 13) ^ mul(d, 9) ^ mul(e, 14);
            }
        memcpy(s, t, 16);
    }
}

/* ---------------------------------------------------------------- PBKDF2-HMAC-SHA1, 16 bytes */
static void hmac_sha1(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[20]) {
    uint8_t k[64] = {0}, buf[64 + 64];
    if (kl > 64) { uv_sha1(key, kl, k); kl = 20; } else memcpy(k, key, kl);
    uint8_t *in = malloc(64 + ml);
    if (!in) { memset(out, 0, 20); return; }
    for (int i = 0; i < 64; i++) in[i] = k[i] ^ 0x36;
    memcpy(in + 64, msg, ml);
    uint8_t ih[20];
    uv_sha1(in, 64 + ml, ih);
    free(in);
    for (int i = 0; i < 64; i++) buf[i] = k[i] ^ 0x5c;
    memcpy(buf + 64, ih, 20);
    uv_sha1(buf, 84, out);
}

static void es3_key(const char *pw, const uint8_t iv[16], uint8_t key[16]) {
    uint8_t salt[20], u[20], t[20];
    memcpy(salt, iv, 16);
    salt[16] = 0; salt[17] = 0; salt[18] = 0; salt[19] = 1;
    hmac_sha1((const uint8_t *)pw, strlen(pw), salt, 20, u);
    memcpy(t, u, 20);
    for (int i = 1; i < 100; i++) {
        hmac_sha1((const uint8_t *)pw, strlen(pw), u, 20, u);
        for (int k = 0; k < 20; k++) t[k] ^= u[k];
    }
    memcpy(key, t, 16);
}

/* ---------------------------------------------------------------- the file */
static int looks_save(const uint8_t *p, size_t n) {
    if (n >= 2 && p[0] == 0x1f && p[1] == 0x8b) return 1;
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) i++;
    if (i + 3 <= n && p[i] == 0xEF && p[i + 1] == 0xBB && p[i + 2] == 0xBF) i += 3;
    return i < n && (p[i] == '{' || p[i] == '[');
}

uint8_t *uv_es3_decrypt(const uint8_t *d, size_t n, size_t *out_n, int *pw) {
    if (n < 32 || n % 16 || n > 256u * 1024 * 1024) return NULL;
    sbox_init();
    for (int w = 0; w < NPW; w++) {
        uint8_t key[16], rk[176], blk[16];
        es3_key(PASSWORDS[w], d, key);
        expand(key, rk);
        memcpy(blk, d + 16, 16);
        dec_block(blk, rk);
        for (int i = 0; i < 16; i++) blk[i] ^= d[i];
        if (!looks_save(blk, 16)) continue;
        size_t m = n - 16;
        uint8_t *o = malloc(m);
        if (!o) return NULL;
        const uint8_t *prev = d;
        for (size_t at = 0; at < m; at += 16) {
            memcpy(o + at, d + 16 + at, 16);
            dec_block(o + at, rk);
            for (int i = 0; i < 16; i++) o[at + i] ^= prev[i];
            prev = d + 16 + at;
        }
        uint8_t pad = o[m - 1];
        int ok = pad >= 1 && pad <= 16 && pad <= m;
        for (int i = 1; ok && i <= pad; i++) ok = o[m - i] == pad;
        if (!ok) { free(o); continue; }
        *out_n = m - pad;
        *pw = w;
        return o;
    }
    return NULL;
}

int uv_es3_encrypt(const uint8_t *plain, size_t n, int pw, const uint8_t iv[16], uint8_t **out, size_t *out_n) {
    if (pw < 0 || pw >= NPW) return -1;
    sbox_init();
    uint8_t key[16], rk[176];
    es3_key(PASSWORDS[pw], iv, key);
    expand(key, rk);
    const size_t padn = 16 - n % 16, m = n + padn;
    uint8_t *o = malloc(16 + m);
    if (!o) return -1;
    memcpy(o, iv, 16);
    memcpy(o + 16, plain, n);
    memset(o + 16 + n, (int)padn, padn);
    for (size_t at = 16; at < 16 + m; at += 16) {
        for (int i = 0; i < 16; i++) o[at + i] ^= o[at - 16 + i];
        enc_block(o + at, rk);
    }
    *out = o;
    *out_n = 16 + m;
    return 0;
}
