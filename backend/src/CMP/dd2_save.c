/* Dragon's Dogma 2 save editor: see dd2_save.h.
 *
 * Port of DD2Save.swift, BigUInt256.swift (UInt256, UInt512, Montgomery256, Lime, Murmur3) and SHA3.swift from the
 * 0xFlan's macOS app 0xFlan/ps5-save-editor. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dd2_save.h"
#include "miniz_tinfl.h"

/* ================================================================ 256-bit arithmetic (UInt256, Montgomery256) */
typedef struct { uint64_t a[4]; } u256;

static int u256_lt(const u256 *x, const u256 *y) {
    for (int i = 3; i >= 0; i--) if (x->a[i] != y->a[i]) return x->a[i] < y->a[i];
    return 0;
}
static int u256_ge(const u256 *x, const u256 *y) { return !u256_lt(x, y); }
static int u256_is_zero(const u256 *x) { return !(x->a[0] | x->a[1] | x->a[2] | x->a[3]); }
static int u256_add(u256 *r, const u256 *x, const u256 *y) {
    unsigned __int128 c = 0;
    for (int i = 0; i < 4; i++) { c += (unsigned __int128)x->a[i] + y->a[i]; r->a[i] = (uint64_t)c; c >>= 64; }
    return (int)c;
}
static int u256_sub(u256 *r, const u256 *x, const u256 *y) {
    uint64_t borrow = 0;
    for (int i = 0; i < 4; i++) {
        uint64_t d1 = x->a[i] - y->a[i];
        uint64_t u1 = x->a[i] < y->a[i];
        uint64_t d2 = d1 - borrow;
        uint64_t u2 = d1 < borrow;
        r->a[i] = d2;
        borrow = u1 + u2;
    }
    return borrow != 0;
}
static u256 u256_shl1(const u256 *x, uint64_t bit) {
    u256 r;
    uint64_t carry = bit & 1;
    for (int i = 0; i < 4; i++) { uint64_t next = x->a[i] >> 63; r.a[i] = (x->a[i] << 1) | carry; carry = next; }
    return r;
}
static u256 u256_from_le(const uint8_t *b) {
    u256 r;
    for (int w = 0; w < 4; w++) { uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)b[w * 8 + i] << (8 * i); r.a[w] = v; }
    return r;
}
static u256 u256_from_hex_le(const char *hex) {
    uint8_t b[32] = {0};
    for (int i = 0; i < 32 && hex[2 * i] && hex[2 * i + 1]; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        b[i] = (uint8_t)v;
    }
    return u256_from_le(b);
}

typedef struct { u256 m; uint64_t n0inv; u256 r2, one; } mont_t;

static u256 double_mod(const u256 *v, const u256 *m) {
    u256 s, r;
    int over = u256_add(&s, v, v);
    if (over || u256_ge(&s, m)) { u256_sub(&r, &s, m); return r; }
    return s;
}
static void mont_init(mont_t *mt, const u256 *m) {
    mt->m = *m;
    uint64_t inv = 1;
    for (int i = 0; i < 6; i++) inv = inv * (2 - m->a[0] * inv);
    mt->n0inv = 0 - inv;
    u256 r = {{1, 0, 0, 0}};
    for (int i = 0; i < 512; i++) r = double_mod(&r, m);
    mt->r2 = r;
    u256 one = {{1, 0, 0, 0}};
    for (int i = 0; i < 256; i++) one = double_mod(&one, m);
    mt->one = one;
}
static u256 mont_mul(const mont_t *mt, const u256 *x, const u256 *y) {
    uint64_t t[9] = {0};
    for (int i = 0; i < 4; i++) {
        uint64_t carry = 0;
        for (int j = 0; j < 4; j++) {
            unsigned __int128 p = (unsigned __int128)x->a[i] * y->a[j];
            unsigned __int128 s = (unsigned __int128)t[i + j] + (uint64_t)p + carry;
            t[i + j] = (uint64_t)s;
            carry = (uint64_t)(p >> 64) + (uint64_t)(s >> 64);
        }
        int k = i + 4;
        uint64_t c = carry;
        while (c && k < 9) { unsigned __int128 s = (unsigned __int128)t[k] + c; t[k] = (uint64_t)s; c = (uint64_t)(s >> 64); k++; }
    }
    for (int i = 0; i < 4; i++) {
        uint64_t mm = t[i] * mt->n0inv, carry = 0;
        for (int j = 0; j < 4; j++) {
            unsigned __int128 p = (unsigned __int128)mm * mt->m.a[j];
            unsigned __int128 s = (unsigned __int128)t[i + j] + (uint64_t)p + carry;
            t[i + j] = (uint64_t)s;
            carry = (uint64_t)(p >> 64) + (uint64_t)(s >> 64);
        }
        int k = i + 4;
        uint64_t c = carry;
        while (c && k < 9) { unsigned __int128 s = (unsigned __int128)t[k] + c; t[k] = (uint64_t)s; c = (uint64_t)(s >> 64); k++; }
    }
    u256 r = {{t[4], t[5], t[6], t[7]}};
    uint64_t high = t[8];
    while (high || u256_ge(&r, &mt->m)) {
        u256 nx;
        int borrow = u256_sub(&nx, &r, &mt->m);
        r = nx;
        if (borrow && high) high--;
    }
    return r;
}
static u256 mont_pow(const mont_t *mt, const u256 *base, uint64_t e) {
    u256 result = mt->one, b = mont_mul(mt, base, &mt->r2);
    while (e) {
        if (e & 1) result = mont_mul(mt, &result, &b);
        e >>= 1;
        if (e) b = mont_mul(mt, &b, &b);
    }
    u256 one = {{1, 0, 0, 0}};
    return mont_mul(mt, &result, &one);
}

/* UInt512 from 64 little-endian bytes: its bits, high to low */
typedef struct { uint64_t l[8]; int bits; } u512;
static u512 u512_from_le(const uint8_t *b) {
    u512 r;
    r.bits = 0;
    for (int w = 0; w < 8; w++) {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= (uint64_t)b[w * 8 + i] << (8 * i);
        r.l[w] = v;
        if (v) r.bits = w * 64 + (64 - __builtin_clzll(v));
    }
    return r;
}
static uint64_t u512_bit(const u512 *x, int i) { return (x->l[i / 64] >> (i % 64)) & 1; }
static u256 reduce512(const u512 *v, const u256 *m) {
    u256 rem = {{0, 0, 0, 0}};
    for (int bi = v->bits - 1; bi >= 0; bi--) {
        uint64_t carry = rem.a[3] >> 63;
        rem = u256_shl1(&rem, u512_bit(v, bi));
        if (carry || u256_ge(&rem, m)) { u256 nx; u256_sub(&nx, &rem, m); rem = nx; }
    }
    return rem;
}
static uint64_t divide512(const u512 *v, const u256 *d) {
    uint64_t q = 0;
    u256 rem = {{0, 0, 0, 0}};
    for (int bi = v->bits - 1; bi >= 0; bi--) {
        uint64_t carry = rem.a[3] >> 63;
        rem = u256_shl1(&rem, u512_bit(v, bi));
        if (carry || u256_ge(&rem, d)) {
            u256 nx;
            u256_sub(&nx, &rem, d);
            rem = nx;
            if (bi < 64) q |= (uint64_t)1 << bi;
        }
    }
    return q;
}

/* ================================================================ SHA3-256, AES-128, Murmur3 */
static const uint64_t KECCAK_RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL, 0x000000000000808bULL,
    0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL, 0x0000000000000088ULL,
    0x0000000080008009ULL, 0x000000008000000aULL, 0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};
static const int KECCAK_ROT[25] = {0, 1, 62, 28, 27, 36, 44, 6, 55, 20, 3, 10, 43, 25, 39, 41, 45, 15, 21, 8, 18, 2, 61, 56, 14};
static uint64_t rotl64(uint64_t v, int n) { n %= 64; return n ? (v << n) | (v >> (64 - n)) : v; }
static void keccak(uint64_t s[25]) {
    uint64_t c[5], d[5], b[25];
    for (int round = 0; round < 24; round++) {
        for (int x = 0; x < 5; x++) c[x] = s[x] ^ s[x + 5] ^ s[x + 10] ^ s[x + 15] ^ s[x + 20];
        for (int x = 0; x < 5; x++) d[x] = c[(x + 4) % 5] ^ rotl64(c[(x + 1) % 5], 1);
        for (int y = 0; y < 5; y++) for (int x = 0; x < 5; x++) s[x + 5 * y] ^= d[x];
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 5; x++) b[y + 5 * ((2 * x + 3 * y) % 5)] = rotl64(s[x + 5 * y], KECCAK_ROT[x + 5 * y]);
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 5; x++) s[x + 5 * y] = b[x + 5 * y] ^ ((~b[(x + 1) % 5 + 5 * y]) & b[(x + 2) % 5 + 5 * y]);
        s[0] ^= KECCAK_RC[round];
    }
}
static void sha3_256(const uint8_t *data, size_t n, uint8_t out[32]) {
    uint64_t s[25] = {0};
    const size_t rate = 136;
    size_t full = n / rate * rate;
    for (size_t off = 0; off < full; off += rate) {
        for (size_t lane = 0; lane < rate / 8; lane++) {
            uint64_t w = 0;
            for (int i = 0; i < 8; i++) w |= (uint64_t)data[off + lane * 8 + i] << (8 * i);
            s[lane] ^= w;
        }
        keccak(s);
    }
    uint8_t last[136] = {0};
    memcpy(last, data + full, n - full);
    last[n - full] ^= 0x06;
    last[rate - 1] |= 0x80;
    for (size_t lane = 0; lane < rate / 8; lane++) {
        uint64_t w = 0;
        for (int i = 0; i < 8; i++) w |= (uint64_t)last[lane * 8 + i] << (8 * i);
        s[lane] ^= w;
    }
    keccak(s);
    for (int lane = 0; lane < 4; lane++) for (int i = 0; i < 8; i++) out[lane * 8 + i] = (uint8_t)(s[lane] >> (8 * i));
}

static const uint8_t SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d,
    0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc,
    0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
    0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf, 0xd0, 0xef, 0xaa, 0xfb,
    0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
    0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d,
    0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
    0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6,
    0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9,
    0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};
static uint8_t xt(uint8_t v) { return (uint8_t)((v << 1) ^ ((v & 0x80) ? 0x1b : 0)); }
static void aes128_expand(const uint8_t key[16], uint8_t rk[176]) {
    memcpy(rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 16 == 0) {
            uint8_t f = t[0];
            t[0] = SBOX[t[1]] ^ rcon; t[1] = SBOX[t[2]]; t[2] = SBOX[t[3]]; t[3] = SBOX[f];
            rcon = xt(rcon);
        }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}
static void aes128_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = SBOX[s[i]];
        /* shift rows (column-major state) */
        for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) s[c * 4 + r] = t[((c + r) % 4) * 4 + r];
        if (round != 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = s + c * 4, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3], all = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= all ^ xt(a0 ^ a1);
                col[1] ^= all ^ xt(a1 ^ a2);
                col[2] ^= all ^ xt(a2 ^ a3);
                col[3] ^= all ^ xt(a3 ^ a0);
            }
        }
        for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
    }
    memcpy(out, s, 16);
}
static void aes_ofb(const uint8_t *in, uint8_t *out, size_t n, const uint8_t key[16], const uint8_t iv[16]) {
    uint8_t rk[176], fb[16], st[16];
    aes128_expand(key, rk);
    memcpy(fb, iv, 16);
    for (size_t off = 0; off < n; off += 16) {
        aes128_block(rk, fb, st);
        size_t c = n - off < 16 ? n - off : 16;
        for (size_t i = 0; i < c; i++) out[off + i] = in[off + i] ^ st[i];
        memcpy(fb, st, 16);
    }
}

static uint32_t murmur3(const uint8_t *b, size_t n, uint32_t seed) {
    const uint32_t c1 = 0xcc9e2d51u, c2 = 0x1b873593u;
    uint32_t h = seed;
    size_t blocks = n / 4;
    for (size_t i = 0; i < blocks; i++) {
        uint32_t k = (uint32_t)b[i * 4] | ((uint32_t)b[i * 4 + 1] << 8) | ((uint32_t)b[i * 4 + 2] << 16) | ((uint32_t)b[i * 4 + 3] << 24);
        k *= c1; k = (k << 15) | (k >> 17); k *= c2;
        h ^= k; h = (h << 13) | (h >> 19); h = h * 5 + 0xe6546b64u;
    }
    size_t tail = blocks * 4, tc = n - tail;
    if (tc) {
        uint32_t k = 0;
        for (size_t i = 0; i < tc; i++) k |= (uint32_t)b[tail + i] << (8 * i);
        k *= c1; k = (k << 15) | (k >> 17); k *= c2;
        h ^= k;
    }
    h ^= (uint32_t)n;
    h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
    return h;
}

/* ================================================================ Lime */
#define LIME_BLOCK 0x1220
#define LIME_DATA 4096
#define LIME_BANK 512
#define LIME_FOOTER 0x8c
#define LIME_HEADER 16
#define LIME_SAVE_KEY 11957868291195786822ULL

typedef struct { uint8_t key[16], iv[16]; } lime_key;
typedef struct { uint8_t *plain; size_t plain_len; lime_key *keys; size_t n_keys; uint8_t flag; } lime_dec;

static int lime_decrypt(const uint8_t *d, size_t n, lime_dec *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (n < LIME_HEADER + LIME_FOOTER) return rd_fail(err, err_sz, "Lime save is too short.");
    if (memcmp(d, "DSSS", 4)) return rd_fail(err, err_sz, "Lime header is missing.");
    if (rd_le32(d + 4) != 2) return rd_fail(err, err_sz, "Unsupported Lime version %u.", rd_le32(d + 4));
    uint32_t flags = rd_le32(d + 8);
    if (flags != 0x10 && flags != 0x18) return rd_fail(err, err_sz, "Unsupported Lime flags 0x%x.", flags);
    size_t end = n - LIME_FOOTER;
    if (end < LIME_HEADER) return rd_fail(err, err_sz, "Lime payload is empty.");
    size_t segs = (end - LIME_HEADER) / LIME_BLOCK;
    if (!segs || (end - LIME_HEADER) % LIME_BLOCK) return rd_fail(err, err_sz, "Lime payload is not aligned.");
    uint64_t plen = rd_le64(d + n - 12);
    if (plen > (uint64_t)segs * LIME_DATA) return rd_fail(err, err_sz, "Lime length field is larger than the payload.");
    u256 P = u256_from_hex_le("f33b6fb972a0b72515e45c391829e182ad8a9bdc0a64d3444d79c810ab863717");
    mont_t mt;
    mont_init(&mt, &P);
    uint64_t u = ~(uint64_t)LIME_SAVE_KEY;
    out->keys = calloc(segs, sizeof(lime_key));
    out->plain = malloc(segs * LIME_DATA + 1);
    if (!out->keys || !out->plain) { free(out->keys); free(out->plain); return rd_fail(err, err_sz, "out_of_memory"); }
    for (size_t i = 0; i < segs; i++) {
        size_t off = LIME_HEADER + i * LIME_BLOCK;
        uint8_t kiv[32];
        for (int p = 0; p < 4; p++) {
            u512 x0 = u512_from_le(d + off + p * 128), ct = u512_from_le(d + off + p * 128 + 64);
            u256 red = reduce512(&x0, &P);
            u256 x = mont_pow(&mt, &red, u);
            if (u256_is_zero(&x)) { free(out->keys); free(out->plain); return rd_fail(err, err_sz, "Lime key unwrap produced zero."); }
            uint64_t k = divide512(&ct, &x);
            for (int q = 0; q < 8; q++) kiv[p * 8 + q] = (uint8_t)(k >> (8 * q));
        }
        memcpy(out->keys[i].key, kiv, 16);
        memcpy(out->keys[i].iv, kiv + 16, 16);
        uint8_t *blk = out->plain + i * LIME_DATA, dig[32];
        aes_ofb(d + off + LIME_BANK, blk, LIME_DATA, out->keys[i].key, out->keys[i].iv);
        sha3_256(blk, LIME_DATA, dig);
        if (memcmp(dig, d + off + LIME_BANK + LIME_DATA, 32)) {
            free(out->keys); free(out->plain);
            return rd_fail(err, err_sz, "Lime checksum failed at block %zu.", i);
        }
    }
    out->n_keys = segs;
    out->plain_len = (size_t)plen;
    out->flag = (uint8_t)(flags & 0xff);
    return 0;
}

static int lime_encrypt(const uint8_t *plain, size_t pn, const uint8_t *orig, size_t on, const lime_key *keys, size_t nk,
                        uint8_t **out, size_t *out_len, char *err, size_t err_sz) {
    if (on < LIME_HEADER + LIME_FOOTER || !nk) return rd_fail(err, err_sz, "Lime source file is invalid.");
    size_t old_segs = (on - LIME_FOOTER - LIME_HEADER) / LIME_BLOCK;
    if (!old_segs) return rd_fail(err, err_sz, "Lime source has no blocks.");
    size_t segs = (pn + LIME_DATA - 1) / LIME_DATA;
    if (segs < 1) segs = 1;
    size_t total = LIME_HEADER + segs * LIME_BLOCK + LIME_FOOTER;
    uint8_t *o = malloc(total);
    if (!o) return rd_fail(err, err_sz, "out_of_memory");
    memcpy(o, orig, LIME_HEADER);
    uint8_t blk[LIME_DATA];
    for (size_t i = 0; i < segs; i++) {
        size_t src = i < old_segs - 1 ? i : old_segs - 1;
        const lime_key *k = &keys[i < nk - 1 ? i : nk - 1];
        size_t s = i * LIME_DATA, e = s + LIME_DATA < pn ? s + LIME_DATA : pn;
        memset(blk, 0, sizeof blk);
        if (s < e) memcpy(blk, plain + s, e - s);
        uint8_t *dst = o + LIME_HEADER + i * LIME_BLOCK;
        memcpy(dst, orig + LIME_HEADER + src * LIME_BLOCK, LIME_BANK);
        aes_ofb(blk, dst + LIME_BANK, LIME_DATA, k->key, k->iv);
        sha3_256(blk, LIME_DATA, dst + LIME_BANK + LIME_DATA);
    }
    uint8_t *foot = o + total - LIME_FOOTER;
    memcpy(foot, orig + on - LIME_FOOTER, LIME_FOOTER);
    rd_put64(foot + 0x80, (uint64_t)pn);
    rd_put32(o + total - 4, murmur3(o, total - 4, 0xffffffffu));
    *out = o;
    *out_len = total;
    return 0;
}

/* ================================================================ raw deflate (fixed Huffman, greedy LZ77)
 * The Swift app uses Apple's Compression (COMPRESSION_ZLIB, raw deflate). Any valid deflate stream inflates the same,
 * so this encoder's bytes differ from Apple's while the payload is identical. */
typedef struct { uint8_t *p; size_t n, cap; uint32_t bitbuf; int bits; } bw_t;
static int bw_put(bw_t *w, uint32_t v, int n) {   /* LSB first */
    w->bitbuf |= v << w->bits;
    w->bits += n;
    while (w->bits >= 8) {
        if (w->n == w->cap) {
            size_t cap = w->cap ? w->cap * 2 : 65536;
            uint8_t *q = realloc(w->p, cap);
            if (!q) return -1;
            w->p = q;
            w->cap = cap;
        }
        w->p[w->n++] = (uint8_t)w->bitbuf;
        w->bitbuf >>= 8;
        w->bits -= 8;
    }
    return 0;
}
static uint32_t rev(uint32_t v, int n) { uint32_t r = 0; for (int i = 0; i < n; i++) { r = (r << 1) | (v & 1); v >>= 1; } return r; }
static int put_lit(bw_t *w, int sym) {   /* fixed Huffman literal/length code */
    if (sym < 144) return bw_put(w, rev(0x30 + sym, 8), 8);
    if (sym < 256) return bw_put(w, rev(0x190 + sym - 144, 9), 9);
    if (sym < 280) return bw_put(w, rev(sym - 256, 7), 7);
    return bw_put(w, rev(0xc0 + sym - 280, 8), 8);
}
static const uint16_t LBASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEXT[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DBASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DEXT[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

int rd_deflate_raw(const uint8_t *in, size_t n, uint8_t **out, size_t *out_len) {
    bw_t w = {0};
    enum { HBITS = 15, WIN = 32768, MAXCHAIN = 64 };
    int32_t *head = malloc(sizeof(int32_t) << HBITS), *prev = malloc(sizeof(int32_t) * (n ? n : 1));
    if (!head || !prev) { free(head); free(prev); return -1; }
    for (size_t i = 0; i < ((size_t)1 << HBITS); i++) head[i] = -1;
    int rc = bw_put(&w, 1, 1) | bw_put(&w, 1, 2);   /* one final block, fixed Huffman */
    size_t i = 0;
    while (!rc && i < n) {
        int best = 0;
        size_t bdist = 0;
        if (i + 3 <= n) {
            uint32_t h = ((uint32_t)in[i] << 10 ^ (uint32_t)in[i + 1] << 5 ^ in[i + 2]) & ((1u << HBITS) - 1);
            int32_t c = head[h];
            int chain = 0;
            while (c >= 0 && i - (size_t)c <= WIN && chain++ < MAXCHAIN) {
                size_t l = 0, maxl = n - i < 258 ? n - i : 258;
                while (l < maxl && in[c + l] == in[i + l]) l++;
                if ((int)l > best) { best = (int)l; bdist = i - (size_t)c; if (l == maxl) break; }
                c = prev[c];
            }
            prev[i] = head[h];
            head[h] = (int32_t)i;
        }
        if (best >= 3) {
            int li = 28;
            while (LBASE[li] > best) li--;
            rc |= put_lit(&w, 257 + li);
            if (LEXT[li]) rc |= bw_put(&w, (uint32_t)(best - LBASE[li]), LEXT[li]);
            int di = 29;
            while (DBASE[di] > bdist) di--;
            rc |= bw_put(&w, rev((uint32_t)di, 5), 5);
            if (DEXT[di]) rc |= bw_put(&w, (uint32_t)(bdist - DBASE[di]), DEXT[di]);
            for (size_t k = 1; k < (size_t)best && i + k + 3 <= n; k++) {   /* index the bytes the match covers */
                size_t p = i + k;
                uint32_t h = ((uint32_t)in[p] << 10 ^ (uint32_t)in[p + 1] << 5 ^ in[p + 2]) & ((1u << HBITS) - 1);
                prev[p] = head[h];
                head[h] = (int32_t)p;
            }
            i += (size_t)best;
        } else {
            rc |= put_lit(&w, in[i]);
            i++;
        }
    }
    rc |= put_lit(&w, 256);
    if (!rc && w.bits) rc = bw_put(&w, 0, 8 - w.bits);
    free(head);
    free(prev);
    if (rc) { free(w.p); return -1; }
    *out = w.p;
    *out_len = w.n;
    return 0;
}

/* ================================================================ the RE Engine value tree (REEParser) */
enum { LV_INT, LV_FLOAT, LV_BOOL, LV_STRING };
typedef struct {
    const char *path;
    size_t offset, size;
    int type, vk;
    long long i;
    double f;
    int b;
    const char *s;
} ree_leaf;

typedef struct {
    rd_arena *a;
    const uint8_t *b;
    size_t n, pos;
    const char *path[256];
    int depth;
    ree_leaf *leaves;
    size_t nl, cap;
    rd_map by_path;
    char *err;
    size_t err_sz;
} ree_t;

static const char *const INTERESTING[] = {
    "GameSaveDataList", "MoneySave", "_Gold", "_Rim", "ItemStorageSaves", "_ItemId", "_Num", "_StorageId", "_IsEquipped",
    "DBSaveData", "Records", "Contexts", "Name", "_Name", "NickName", "_NickName", "UniqueID", "CurrentJob", "CulmativeExp",
    "ConsumableExp", "_Level", "_Exp", "_IncreaseParams", "_HitPoint", "_Stamina", "_Attack", "_Defence", "_MagicAttack",
    "_MagicDefence", "_Weight", "_Blow", "HitPoints", "ReducedMaxHp", "OriginalMaxHp", "_Job", "_JobRank", "EquipedSkills",
    "Skills", "EquipedAbilities", "Abilities", "EnableNormalSkills", "EnabledCustomSkills", "EnableAbilities", "NormalSkillID",
    "CustomSkillID", "AbilityID", "IsEnable", "IsViewedNew"};
#define N_INTERESTING (sizeof INTERESTING / sizeof INTERESTING[0])
static uint32_t name_hash[N_INTERESTING];
static int names_ready;

static const char *ree_name(ree_t *r, uint32_t h) {
    if (!names_ready) {
        for (size_t i = 0; i < N_INTERESTING; i++) name_hash[i] = murmur3((const uint8_t *)INTERESTING[i], strlen(INTERESTING[i]), 0xffffffffu);
        names_ready = 1;
    }
    for (size_t i = 0; i < N_INTERESTING; i++) if (name_hash[i] == h) return INTERESTING[i];
    return rd_printf(r->a, "#%08x", h);
}

static int ree_err(ree_t *r, const char *msg) { return rd_fail(r->err, r->err_sz, "%s", msg); }
static int ree_u32(ree_t *r, uint32_t *v) {
    if (r->pos + 4 > r->n) return ree_err(r, "RE Engine file ended early.");
    *v = rd_le32(r->b + r->pos);
    r->pos += 4;
    return 0;
}
static void ree_align(ree_t *r, size_t al) { if (al > 1) r->pos = (r->pos + al - 1) & ~(al - 1); }
static void ree_align_value(ree_t *r, size_t size) {
    if (size <= 1) return;
    size_t at = r->pos + 16;
    r->pos = ((at + size - 1) & ~(size - 1)) - 16;
}

static int in_list(const char *s, const char *const *l, size_t n) {
    for (size_t i = 0; i < n; i++) if (!strcmp(s, l[i])) return 1;
    return 0;
}
static int path_has(ree_t *r, const char *s) {
    for (int i = 0; i < r->depth; i++) if (!strcmp(r->path[i], s)) return 1;
    return 0;
}
static int interesting(ree_t *r) {
    int n = r->depth;
    if (n < 4 || strcmp(r->path[0], "GameSaveDataList")) return 0;
    const char *last = r->path[n - 1];
    if (path_has(r, "MoneySave")) return !strcmp(last, "_Gold") || !strcmp(last, "_Rim");
    if (path_has(r, "ItemStorageSaves")) {
        static const char *const k[] = {"_ItemId", "_Num", "_StorageId", "_IsEquipped"};
        return in_list(last, k, 4);
    }
    int ri = -1;
    for (int i = 0; i < n; i++) if (!strcmp(r->path[i], "Records")) { ri = i; break; }
    if (ri < 1 || strcmp(r->path[ri - 1], "DBSaveData") || n < ri + 5 || strcmp(r->path[ri + 2], "Contexts")) return 0;
    static const char *const lastk[] = {"Name", "_Name", "NickName", "_NickName", "UniqueID", "CurrentJob", "ConsumableExp",
                                        "_Level", "_Exp", "ReducedMaxHp", "OriginalMaxHp", "_Job", "_JobRank"};
    if (in_list(last, lastk, 13)) return 1;
    if (!strcmp(last, "IsEnable")) {
        if (n >= 3) {
            const char *p = r->path[n - 3];
            if (!strcmp(p, "EnableNormalSkills") || !strcmp(p, "EnabledCustomSkills") || !strcmp(p, "EnableAbilities")) return 1;
        }
        return 0;
    }
    if (n >= 2) {
        const char *p = r->path[n - 2];
        if (!strcmp(p, "CulmativeExp") || !strcmp(p, "HitPoints")) return 1;
        if (!strcmp(p, "Skills") && path_has(r, "EquipedSkills")) return 1;
        if (!strcmp(p, "Abilities") && path_has(r, "EquipedAbilities")) return 1;
        if (!strcmp(p, "_IncreaseParams")) {
            static const char *const st[] = {"_HitPoint", "_Stamina", "_Attack", "_Defence", "_MagicAttack", "_MagicDefence", "_Weight", "_Blow"};
            return in_list(last, st, 8);
        }
    }
    return 0;
}

static int ree_store(ree_t *r, const ree_leaf *l) {
    size_t len = 0;
    for (int i = 0; i < r->depth; i++) len += strlen(r->path[i]) + 1;
    char *p = rd_alloc(r->a, len + 1);
    if (!p) return ree_err(r, "out_of_memory");
    char *at = p;
    for (int i = 0; i < r->depth; i++) {
        if (i) *at++ = '/';
        size_t k = strlen(r->path[i]);
        memcpy(at, r->path[i], k);
        at += k;
    }
    *at = 0;
    size_t idx;
    if (rd_map_get(&r->by_path, p, &idx)) {           /* the same path again: the last one wins, as in the Swift map */
        r->leaves[idx] = *l;
        r->leaves[idx].path = p;
        return 0;
    }
    if (r->nl == r->cap) {
        size_t cap = r->cap ? r->cap * 2 : 1024;
        ree_leaf *nv = rd_alloc(r->a, cap * sizeof *nv);
        if (!nv) return ree_err(r, "out_of_memory");
        if (r->nl) memcpy(nv, r->leaves, r->nl * sizeof *nv);
        r->leaves = nv;
        r->cap = cap;
    }
    r->leaves[r->nl] = *l;
    r->leaves[r->nl].path = p;
    if (rd_map_put(r->a, &r->by_path, p, r->nl) < 0) return ree_err(r, "out_of_memory");
    r->nl++;
    return 0;
}

static int ree_class(ree_t *r);
static int ree_value(ree_t *r, int32_t type);

static int ree_number(ree_t *r, int32_t type, size_t size) {
    ree_align_value(r, size);
    size_t off = r->pos;
    if (!size || off + size > r->n) return ree_err(r, "RE Engine number extends past the end of the file.");
    r->pos += size;
    ree_leaf l = {0};
    l.offset = off;
    l.type = type;
    l.size = size;
    uint64_t raw = 0;
    if (size <= 8) for (size_t i = 0; i < size; i++) raw |= (uint64_t)r->b[off + i] << (8 * i);
    switch (type) {
    case 2: l.vk = LV_BOOL; l.b = r->b[off] != 0; break;
    case 11:
        if (size != 4) return ree_err(r, "RE Engine float has an unexpected size.");
        { uint32_t bits = (uint32_t)raw; float fv; memcpy(&fv, &bits, 4); l.vk = LV_FLOAT; l.f = (double)fv; }
        break;
    case 12:
        if (size != 8) return ree_err(r, "RE Engine double has an unexpected size.");
        { double dv; memcpy(&dv, &raw, 8); l.vk = LV_FLOAT; l.f = dv; }
        break;
    case 4: case 6: case 8: case 10:
        l.vk = LV_INT;
        l.i = size > 8 ? 0 : (long long)raw;
        break;
    default:   /* 1, 3, 5, 7, 9 and the rest: signed */
        l.vk = LV_INT;
        if (size > 8) l.i = 0;
        else {
            if (size < 8 && (raw >> (size * 8 - 1)) & 1) raw |= ~(((uint64_t)1 << (size * 8)) - 1);
            l.i = (long long)raw;
        }
    }
    if (interesting(r)) return ree_store(r, &l);
    return 0;
}

/* UTF-16LE -> UTF-8, "" when it isn't valid UTF-16 (Swift's String(data:encoding:) gives nil) */
static char *utf16_to_utf8(rd_arena *a, const uint8_t *s, size_t units) {
    char *o = rd_alloc(a, units * 3 + 1);
    if (!o) return NULL;
    size_t k = 0;
    for (size_t i = 0; i < units; i++) {
        uint32_t c = (uint32_t)s[2 * i] | ((uint32_t)s[2 * i + 1] << 8);
        if (c >= 0xd800 && c <= 0xdbff) {
            if (i + 1 >= units) { o[0] = 0; return o; }
            uint32_t c2 = (uint32_t)s[2 * i + 2] | ((uint32_t)s[2 * i + 3] << 8);
            if (c2 < 0xdc00 || c2 > 0xdfff) { o[0] = 0; return o; }
            c = 0x10000 + ((c - 0xd800) << 10) + (c2 - 0xdc00);
            i++;
        } else if (c >= 0xdc00 && c <= 0xdfff) {
            o[0] = 0;
            return o;
        }
        if (c < 0x80) o[k++] = (char)c;
        else if (c < 0x800) { o[k++] = (char)(0xc0 | (c >> 6)); o[k++] = (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { o[k++] = (char)(0xe0 | (c >> 12)); o[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); o[k++] = (char)(0x80 | (c & 0x3f)); }
        else {
            o[k++] = (char)(0xf0 | (c >> 18)); o[k++] = (char)(0x80 | ((c >> 12) & 0x3f));
            o[k++] = (char)(0x80 | ((c >> 6) & 0x3f)); o[k++] = (char)(0x80 | (c & 0x3f));
        }
    }
    o[k] = 0;
    while (k && o[k - 1] == 0) o[--k] = 0;
    return o;
}

static int ree_string(ree_t *r) {
    ree_align(r, 4);
    uint32_t len;
    if (ree_u32(r, &len) < 0) return -1;
    if ((size_t)len > (r->n - r->pos) / 2) return ree_err(r, "RE Engine string extends past the end of the file.");
    size_t off = r->pos;
    r->pos += (size_t)len * 2;
    if (!interesting(r)) return 0;
    ree_leaf l = {0};
    l.offset = off;
    l.type = 15;
    l.size = (size_t)len * 2;
    l.vk = LV_STRING;
    l.s = utf16_to_utf8(r->a, r->b + off, len);
    if (!l.s) return ree_err(r, "out_of_memory");
    return ree_store(r, &l);
}

static int ree_sized(ree_t *r, int32_t type, size_t size);

static int ree_array(ree_t *r) {
    ree_align(r, 4);
    uint32_t member, size, length, isc;
    if (ree_u32(r, &member) < 0 || ree_u32(r, &size) < 0 || ree_u32(r, &length) < 0 || ree_u32(r, &isc) < 0) return -1;
    int is_class = (int32_t)isc == 1;
    if ((size_t)length > r->n) return ree_err(r, "RE Engine array is too long.");
    if (is_class && r->pos + 4 <= r->n && r->b[r->pos] == 0xee && r->b[r->pos + 1] == 0xff && r->b[r->pos + 2] == 0xee &&
        r->b[r->pos + 3] == 0xff) {
        size_t skip = 4 + 4 * (size_t)length;
        if (r->pos + skip > r->n) return ree_err(r, "RE Engine array hash table extends past the end of the file.");
        r->pos += skip;
    }
    if (!is_class && size == 1 && ((int32_t)member == 3 || (int32_t)member == 4) && length > 4096) {
        if (r->pos + length > r->n) return ree_err(r, "RE Engine byte array extends past the end of the file.");
        r->pos += length;
        ree_align(r, 4);
        return 0;
    }
    if (r->depth >= 255) return ree_err(r, "RE Engine tree is too deep.");
    for (uint32_t i = 0; i < length; i++) {
        r->path[r->depth++] = rd_printf(r->a, "%u", i);
        int rc = is_class ? ree_class(r) : (int32_t)member == 15 ? ree_string(r) : ree_sized(r, (int32_t)member, size);
        r->depth--;
        if (rc < 0) return -1;
    }
    ree_align(r, 4);
    return 0;
}

static int ree_sized(ree_t *r, int32_t type, size_t size) {
    if (type == 16) {
        ree_align_value(r, size);
        if (r->pos + size > r->n) return ree_err(r, "RE Engine struct extends past the end of the file.");
        r->pos += size;
        return 0;
    }
    if (type == -1) return ree_array(r);
    return ree_number(r, type, size);
}

static int ree_value(ree_t *r, int32_t type) {
    if (type == -1) return ree_array(r);
    if (type == 17) return ree_class(r);
    if (type == 15) return ree_string(r);
    if (type >= 1 && type <= 16) {
        ree_align(r, 4);
        uint32_t size;
        if (ree_u32(r, &size) < 0) return -1;
        return ree_sized(r, type, size);
    }
    return rd_fail(r->err, r->err_sz, "RE Engine value has an unknown type %d.", type);
}

static int ree_class(ree_t *r) {
    uint32_t count, dummy;
    if (ree_u32(r, &count) < 0 || ree_u32(r, &dummy) < 0) return -1;
    if ((int32_t)count < 0 || count >= 1000000) return ree_err(r, "RE Engine class has an invalid field count.");
    if (r->depth >= 255) return ree_err(r, "RE Engine tree is too deep.");
    for (uint32_t i = 0; i < count; i++) {
        uint32_t h, t;
        if (ree_u32(r, &h) < 0 || ree_u32(r, &t) < 0) return -1;
        r->path[r->depth++] = ree_name(r, h);
        int rc = ree_value(r, (int32_t)t);
        r->depth--;
        if (rc < 0) return -1;
        ree_align(r, 4);
    }
    return 0;
}

static int ree_parse(ree_t *r) {
    while (r->pos + 8 <= r->n) {
        uint32_t dummy;
        if (ree_u32(r, &dummy) < 0 || ree_class(r) < 0) return -1;
    }
    return 0;
}

/* ================================================================ the document */
typedef enum { TG_INT32, TG_INT16, TG_FLOAT, TG_JOBEXP, TG_SKILL, TG_ABILITY, TG_ACTION_NORMAL, TG_ACTION_CUSTOM, TG_ACTION_ABIL, TG_NONE } tg_kind;
typedef struct { tg_kind k; const char *paths[2]; int npaths; int who; int slot; } dd2_target;

typedef struct {
    int present;
    const char *prefix, *name, *current_job_path, *job_exp_base, *consumable_exp_path, *level_path, *exp_path, *stats_base,
        *hp_path, *reduced_path, *original_path, *skills_root, *abilities_root;
    int current_job, normal, custom, abil;
} dd2_char;

typedef struct {
    rd_arena *a;
    const rd_file *file;
    lime_dec lime;
    uint8_t *raw;
    size_t raw_len;
    int deflated;
    ree_t ree;
    const char **keys;       /* every leaf path, sorted */
    size_t nkeys;
    gf_list fields;
    dd2_target *targets;     /* one per field */
    size_t tcap;
    dd2_char ch[2];          /* 0 the Arisen, 1 the main pawn */
    gf_option *skill_list, *aug_list;   /* Flan Saves: every weapon skill / augment, by vocation */
    size_t nskill_list, naug_list;
} dd2_doc;

static const ree_leaf *leaf(const dd2_doc *d, const char *path) {
    size_t i;
    if (!path || !rd_map_get(&d->ree.by_path, path, &i)) return NULL;
    return &d->ree.leaves[i];
}
static long long swift_round(double v) { return (long long)(v < 0 ? -floor(-v + 0.5) : floor(v + 0.5)); }
static int int_value(const dd2_doc *d, const char *path, long long *out) {
    const ree_leaf *l = leaf(d, path);
    if (!l) return 0;
    switch (l->vk) {
    case LV_INT: *out = l->i; return 1;
    case LV_FLOAT: *out = swift_round(l->f); return 1;
    case LV_BOOL: *out = l->b ? 1 : 0; return 1;
    default: return 0;
    }
}
static int float_value(const dd2_doc *d, const char *path, double *out) {
    const ree_leaf *l = leaf(d, path);
    if (!l) return 0;
    if (l->vk == LV_FLOAT) { *out = l->f; return 1; }
    if (l->vk == LV_INT) { *out = (double)l->i; return 1; }
    return 0;
}
static const char *string_value(const dd2_doc *d, const char *path) {
    const ree_leaf *l = leaf(d, path);
    return l && l->vk == LV_STRING ? l->s : NULL;
}

static int cmp_str(const void *x, const void *y) { return strcmp(*(const char *const *)x, *(const char *const *)y); }
static int has_prefix(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static int has_suffix(const char *s, const char *x) { size_t a = strlen(s), b = strlen(x); return a >= b && !strcmp(s + a - b, x); }
/* the last and second-to-last components of a path (split by '/', no empty parts) */
static const char *last_part(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static int second_last_is(const char *p, const char *name) {
    const char *s = strrchr(p, '/');
    if (!s) return 0;
    const char *e = s, *b = s;
    while (b > p && b[-1] != '/') b--;
    return (size_t)(e - b) == strlen(name) && !strncmp(b, name, strlen(name));
}
static int swift_int(const char *s, long long *v) { return rd_parse_int(s, v) == 0; }
static char *cat(rd_arena *a, const char *x, const char *y) { return rd_printf(a, "%s%s", x, y); }
static char *drop_suffix(rd_arena *a, const char *s, const char *x) { return rd_strndup(a, s, strlen(s) - strlen(x)); }

static gf_field *add_f(dd2_doc *d, const char *id, const char *section, const char *label, const char *detail, dd2_target t) {
    gf_field *f = gf_add(d->a, &d->fields, id, section, label, detail);
    if (!f) return NULL;
    if (d->fields.cap > d->tcap) {                   /* the targets grow with the field list */
        dd2_target *nt = rd_alloc(d->a, d->fields.cap * sizeof *nt);
        if (!nt) return NULL;
        if (d->targets && d->fields.n > 1) memcpy(nt, d->targets, (d->fields.n - 1) * sizeof *nt);
        d->targets = nt;
        d->tcap = d->fields.cap;
    }
    d->targets[d->fields.n - 1] = t;
    return f;
}
static void set_intf(gf_field *f, long long lo, long long hi, long long v) {
    if (f) { f->kind = GF_INTEGER; f->min = lo; f->max = hi; f->vkind = GV_INTEGER; f->ival = v; }
}
static dd2_target tg1(tg_kind k, const char *p) { dd2_target t = {k, {p, NULL}, 1, 0, 0}; return t; }

/* makeCharacter */
static int make_char(dd2_doc *d, int who, const char *prefix, const char *name, dd2_char *c) {
    rd_arena *a = d->a;
    memset(c, 0, sizeof *c);
    const char *ctx = cat(a, prefix, "/Contexts/");
    size_t np = 0;
    const char **paths = rd_alloc(a, (d->nkeys + 1) * sizeof *paths);
    for (size_t i = 0; i < d->nkeys; i++) if (has_prefix(d->keys[i], ctx)) paths[np++] = d->keys[i];
    long long v;
    const char *cj = NULL;
    for (size_t i = 0; i < np && !cj; i++) if (has_suffix(paths[i], "/CurrentJob") && int_value(d, paths[i], &v)) cj = paths[i];
    if (!cj) return 0;
    long long job;
    int_value(d, cj, &job);
    const char *jbase = drop_suffix(a, cj, "/CurrentJob");
    char jobtxt[32];
    snprintf(jobtxt, sizeof jobtxt, "%lld", job);
    const char *sjp = cat(a, jbase, "/CulmativeExp/");
    const char *jexp = NULL;
    for (size_t i = 0; i < np && !jexp; i++) {
        long long x;
        if (has_prefix(paths[i], sjp) && swift_int(last_part(paths[i]), &x) && x == job) jexp = paths[i];
    }
    for (size_t i = 0; i < np && !jexp; i++) {
        long long x;
        if (second_last_is(paths[i], "CulmativeExp") && swift_int(last_part(paths[i]), &x) && x == job) jexp = paths[i];
    }
    if (!jexp) return 0;
    char slash_job[40];
    snprintf(slash_job, sizeof slash_job, "/%lld", job);
    c->job_exp_base = drop_suffix(a, jexp, slash_job);
    const char *lvl = NULL, *lvl_first = NULL;
    for (size_t i = 0; i < np; i++) {
        if (!has_suffix(paths[i], "/_Level")) continue;
        if (!lvl_first) lvl_first = paths[i];
        const char *base = drop_suffix(a, paths[i], "/_Level");
        if (!lvl && leaf(d, cat(a, base, "/_Exp"))) lvl = paths[i];
    }
    if (!lvl) lvl = lvl_first;
    if (!lvl) return 0;
    c->level_path = lvl;
    c->exp_path = cat(a, drop_suffix(a, lvl, "/_Level"), "/_Exp");
    const char *ce = cat(a, jbase, "/ConsumableExp");
    c->consumable_exp_path = "";
    for (size_t i = 0; i < np; i++) if (!strcmp(paths[i], ce)) { c->consumable_exp_path = paths[i]; break; }
    if (!*c->consumable_exp_path)
        for (size_t i = 0; i < np; i++) if (has_suffix(paths[i], "/ConsumableExp")) { c->consumable_exp_path = paths[i]; break; }
    const char *shp = NULL;
    for (size_t i = 0; i < np && !shp; i++) if (has_suffix(paths[i], "/_IncreaseParams/_HitPoint")) shp = paths[i];
    if (!shp) return 0;
    c->stats_base = drop_suffix(a, shp, "/_HitPoint");
    c->hp_path = "";
    for (size_t i = 0; i < np; i++) if (second_last_is(paths[i], "HitPoints") && !strcmp(last_part(paths[i]), "0")) { c->hp_path = paths[i]; break; }
    c->reduced_path = c->original_path = "";
    for (size_t i = 0; i < np; i++) if (has_suffix(paths[i], "/ReducedMaxHp")) { c->reduced_path = paths[i]; break; }
    for (size_t i = 0; i < np; i++) if (has_suffix(paths[i], "/OriginalMaxHp")) { c->original_path = paths[i]; break; }
    const char *ss = NULL, *as = NULL;
    for (size_t i = 0; i < np && !ss; i++) if (second_last_is(paths[i], "Skills") && strstr(paths[i], "/EquipedSkills/")) ss = paths[i];
    if (!ss) return 0;
    c->skills_root = cat(a, rd_strndup(a, ss, (size_t)(strstr(ss, "/EquipedSkills/") - ss)), "/EquipedSkills");
    for (size_t i = 0; i < np && !as; i++) if (second_last_is(paths[i], "Abilities") && strstr(paths[i], "/EquipedAbilities/")) as = paths[i];
    if (!as) return 0;
    c->abilities_root = cat(a, rd_strndup(a, as, (size_t)(strstr(as, "/EquipedAbilities/") - as)), "/EquipedAbilities");
    for (size_t i = 0; i < np; i++) {
        if (!has_suffix(paths[i], "/IsEnable")) continue;
        if (strstr(paths[i], "/EnableNormalSkills/")) c->normal = 1;
        if (strstr(paths[i], "/EnabledCustomSkills/")) c->custom = 1;
        if (strstr(paths[i], "/EnableAbilities/")) c->abil = 1;
    }
    c->present = 1;
    c->prefix = cat(a, prefix, "/");
    c->name = name;
    c->current_job = (int)job;
    c->current_job_path = cj;
    (void)who;
    return 1;
}

typedef struct { int index; const char *prefix, *name; const char **unames; size_t nun; int is_char; } rinfo;

/* the sorted integer tails of paths under prefix (slotIndices) */
static int slot_indices(const dd2_doc *d, const char *prefix, int *out, int cap) {
    int n = 0;
    size_t pl = strlen(prefix);
    for (size_t i = 0; i < d->nkeys; i++) {
        if (strncmp(d->keys[i], prefix, pl)) continue;
        long long s;
        if (!swift_int(d->keys[i] + pl, &s) || s < 0 || s >= 1000) continue;
        int dup = 0;
        for (int k = 0; k < n; k++) dup |= out[k] == (int)s;
        if (!dup && n < cap) out[n++] = (int)s;
    }
    for (int x = 1; x < n; x++) for (int y = x; y > 0 && out[y - 1] > out[y]; y--) { int t = out[y]; out[y] = out[y - 1]; out[y - 1] = t; }
    return n;
}

static int build_fields(dd2_doc *d) {
    rd_arena *a = d->a;
    long long v;
    /* money */
    const char **mp = rd_alloc(a, (d->nkeys + 1) * sizeof *mp);
    size_t nmp = 0;
    for (size_t i = 0; i < d->nkeys; i++) {
        const char *s = strstr(d->keys[i], "/MoneySave/");
        if (!s) continue;
        const char *pre = rd_strndup(a, d->keys[i], (size_t)(s - d->keys[i]) + strlen("/MoneySave"));
        int dup = 0;
        for (size_t k = 0; k < nmp; k++) dup |= !strcmp(mp[k], pre);
        if (!dup) mp[nmp++] = pre;
    }
    qsort(mp, nmp, sizeof *mp, cmp_str);
    for (size_t k = 0; k < nmp; k++) {
        const char *g = cat(a, mp[k], "/_Gold"), *r = cat(a, mp[k], "/_Rim");
        if (!leaf(d, g) && !leaf(d, r)) continue;
        if (int_value(d, g, &v)) set_intf(add_f(d, "dd2.money.gold", "Money", "Gold", NULL, tg1(TG_INT32, g)), 0, 999999999, v);
        if (int_value(d, r, &v)) set_intf(add_f(d, "dd2.money.rim", "Money", "Rift Crystals", NULL, tg1(TG_INT32, r)), 0, 999999999, v);
        break;
    }
    /* records: the prefix with the most indices */
    const char **rp = rd_alloc(a, (d->nkeys + 1) * sizeof *rp);
    size_t nrp = 0;
    for (size_t i = 0; i < d->nkeys; i++) {
        const char *s = strstr(d->keys[i], "/DBSaveData/Records/");
        if (!s) continue;
        long long idx;
        const char *rest = s + strlen("/DBSaveData/Records/");
        const char *sl = strchr(rest, '/');
        char *first = rd_strndup(a, rest, sl ? (size_t)(sl - rest) : strlen(rest));
        if (!swift_int(first, &idx)) continue;
        const char *pre = rd_strndup(a, d->keys[i], (size_t)(s - d->keys[i]) + strlen("/DBSaveData/Records"));
        int dup = 0;
        for (size_t k = 0; k < nrp; k++) dup |= !strcmp(rp[k], pre);
        if (!dup) rp[nrp++] = pre;
    }
    qsort(rp, nrp, sizeof *rp, cmp_str);
    const char *rpre = NULL;
    size_t best = 0;
    for (size_t k = 0; k < nrp; k++) {
        /* how many indices the prefix has */
        int *seen = rd_alloc(a, (d->nkeys + 1) * sizeof(int));
        size_t ns = 0, pl = strlen(rp[k]);
        for (size_t i = 0; i < d->nkeys; i++) {
            if (strncmp(d->keys[i], rp[k], pl) || d->keys[i][pl] != '/') continue;
            /* the same /DBSaveData/Records/ occurrence: the first one in the path */
            const char *s = strstr(d->keys[i], "/DBSaveData/Records/");
            if (!s || (size_t)(s - d->keys[i]) + strlen("/DBSaveData/Records") != pl) continue;
            const char *rest = d->keys[i] + pl + 1, *sl = strchr(rest, '/');
            long long idx;
            if (!swift_int(rd_strndup(a, rest, sl ? (size_t)(sl - rest) : strlen(rest)), &idx)) continue;
            int dup = 0;
            for (size_t q = 0; q < ns; q++) dup |= seen[q] == (int)idx;
            if (!dup) seen[ns++] = (int)idx;
        }
        if (!rpre || ns > best) { rpre = rp[k]; best = ns; }
    }
    rinfo *infos = NULL;
    size_t ninfo = 0;
    if (rpre) {
        size_t pl = strlen(rpre);
        int *idxs = rd_alloc(a, (d->nkeys + 1) * sizeof(int));
        size_t ni = 0;
        for (size_t i = 0; i < d->nkeys; i++) {
            if (strncmp(d->keys[i], rpre, pl) || d->keys[i][pl] != '/') continue;
            const char *s = strstr(d->keys[i], "/DBSaveData/Records/");
            if (!s || (size_t)(s - d->keys[i]) + strlen("/DBSaveData/Records") != pl) continue;
            const char *rest = d->keys[i] + pl + 1, *sl = strchr(rest, '/');
            long long idx;
            if (!swift_int(rd_strndup(a, rest, sl ? (size_t)(sl - rest) : strlen(rest)), &idx)) continue;
            int dup = 0;
            for (size_t q = 0; q < ni; q++) dup |= idxs[q] == (int)idx;
            if (!dup) idxs[ni++] = (int)idx;
        }
        for (size_t x = 1; x < ni; x++) for (size_t y = x; y > 0 && idxs[y - 1] > idxs[y]; y--) { int t = idxs[y]; idxs[y] = idxs[y - 1]; idxs[y - 1] = t; }
        infos = rd_alloc(a, (ni + 1) * sizeof *infos);
        for (size_t q = 0; q < ni; q++) {
            rinfo *ri = &infos[ninfo++];
            memset(ri, 0, sizeof *ri);
            ri->index = idxs[q];
            ri->prefix = rd_printf(a, "%s/%d", rpre, idxs[q]);
            const char *ctx = cat(a, ri->prefix, "/Contexts/");
            ri->unames = rd_alloc(a, (d->nkeys + 1) * sizeof *ri->unames);
            int job = 0, exp = 0, sk = 0, ab = 0;
            for (size_t i = 0; i < d->nkeys; i++) {
                const char *p = d->keys[i];
                if (!has_prefix(p, ctx)) continue;
                const char *lp = last_part(p);
                const char *sv = string_value(d, p);
                if (!ri->name && !strcmp(lp, "Name") && sv && *sv) ri->name = sv;
                if (!strcmp(lp, "_Name") && sv) ri->unames[ri->nun++] = sv;
                if (has_suffix(p, "/CurrentJob") && int_value(d, p, &v)) job = 1;
                if (second_last_is(p, "CulmativeExp")) exp = 1;
                if (strstr(p, "/EquipedSkills/") && strstr(p, "/Skills/")) sk = 1;
                if (strstr(p, "/EquipedAbilities/") && strstr(p, "/Abilities/")) ab = 1;
            }
            ri->is_char = job && exp && (sk || ab);
        }
    }
    /* the Arisen: a named character record whose name a pawn record reuses, else the first named, else the first */
    rinfo *ar = NULL;
    for (size_t i = 0; i < ninfo && !ar; i++) {
        rinfo *x = &infos[i];
        if (!x->is_char || !x->name || !*x->name) continue;
        for (size_t j = 0; j < ninfo && !ar; j++) {
            if (!infos[j].is_char || infos[j].index == x->index) continue;
            for (size_t u = 0; u < infos[j].nun; u++) if (!strcmp(infos[j].unames[u], x->name)) { ar = x; break; }
        }
    }
    for (size_t i = 0; i < ninfo && !ar; i++) if (infos[i].is_char && infos[i].name && *infos[i].name) ar = &infos[i];
    for (size_t i = 0; i < ninfo && !ar; i++) if (infos[i].is_char) ar = &infos[i];
    rinfo *pw = NULL;
    int best_score = 0;
    for (size_t i = 0; i < ninfo; i++) {
        rinfo *x = &infos[i];
        if (!x->is_char || (ar && x->index == ar->index)) continue;
        int score = 0;
        const char *an = ar ? ar->name : NULL;
        if (an && *an) {
            if (x->nun && !strcmp(x->unames[0], an)) score += 100;
            for (size_t u = 0; u < x->nun; u++) if (!strcmp(x->unames[u], an)) { score += 20; break; }
        }
        for (size_t u = 0; u < x->nun; u++) if (!strcmp(x->unames[u], "CAPCOM")) { score -= 50; break; }
        const char *first_usable = NULL;
        for (size_t u = 0; u < x->nun; u++) if (*x->unames[u] && strcmp(x->unames[u], "CAPCOM")) { first_usable = x->unames[u]; break; }
        if (first_usable) score += 10;
        if (first_usable && (!an || strcmp(first_usable, an))) score += 5;
        if (score <= 0) continue;
        if (score > best_score || (score == best_score && (!pw || x->index < pw->index))) { best_score = score; pw = x; }
    }
    if (ar) make_char(d, 0, ar->prefix, ar->name ? ar->name : "Arisen", &d->ch[0]);
    if (pw) {
        const char *an = ar && ar->name ? ar->name : "";
        const char *pn = "Main pawn";
        for (size_t u = 0; u < pw->nun; u++) {
            const char *val = pw->unames[u];
            if (*val && strcmp(val, an) && strcmp(val, "CAPCOM")) { pn = val; break; }
        }
        if (!strcmp(pn, "Main pawn"))
            for (size_t u = pw->nun; u-- > 0;) {
                const char *val = pw->unames[u];
                if (*val && strcmp(val, "CAPCOM")) { pn = val; break; }
            }
        make_char(d, 1, pw->prefix, pn, &d->ch[1]);
    }
    static const char *const STAT_KEY[8] = {"_HitPoint", "_Stamina", "_Attack", "_Defence", "_MagicAttack", "_MagicDefence", "_Weight", "_Blow"};
    static const char *const STAT_LABEL[8] = {"Health", "Stamina", "Attack", "Defence", "Magic Attack", "Magic Defence", "Weight", "Knockdown Power"};
    for (int who = 0; who < 2; who++) {
        dd2_char *c = &d->ch[who];
        if (!c->present) continue;
        const char *section = who ? "Companion (main pawn)" : "Arisen";
        const char *ip = who ? "dd2.pawn" : "dd2.arisen";
        dd2_target none = {TG_NONE, {NULL, NULL}, 0, who, 0};
        gf_field *f = add_f(d, rd_printf(a, "%s.name", ip), section, "Name", NULL, none);
        if (f) { f->kind = GF_READONLY; f->vkind = GV_TEXT; f->sval = c->name; }
        if (int_value(d, c->level_path, &v))
            set_intf(add_f(d, rd_printf(a, "%s.level", ip), section, "Level", NULL, tg1(TG_INT32, c->level_path)), 1, 999, v);
        if (int_value(d, c->exp_path, &v))
            set_intf(add_f(d, rd_printf(a, "%s.exp", ip), section, "Experience", NULL, tg1(TG_INT32, c->exp_path)), 0, 99999999, v);
        if (int_value(d, c->current_job_path, &v))
            set_intf(add_f(d, rd_printf(a, "%s.job", ip), section, "Vocation",
                           "0\xe2\x80\x93" "10. Vocation EXP, skills and abilities below follow this value.", tg1(TG_INT32, c->current_job_path)), 0, 10, v);
        if (int_value(d, rd_printf(a, "%s/%d", c->job_exp_base, c->current_job), &v)) {
            dd2_target t = {TG_JOBEXP, {NULL, NULL}, 0, who, 0};
            set_intf(add_f(d, rd_printf(a, "%s.jobExp", ip), section, "Vocation EXP", NULL, t), 0, 99999999, v);
        }
        if (int_value(d, c->consumable_exp_path, &v))
            set_intf(add_f(d, rd_printf(a, "%s.discipline", ip), section, "Discipline", "Used for vocation augments.",
                           tg1(TG_INT32, c->consumable_exp_path)), 0, 9999999, v);
        double hp;
        if (float_value(d, c->hp_path, &hp))
            set_intf(add_f(d, rd_printf(a, "%s.currentHP", ip), section, "Current HP", NULL, tg1(TG_FLOAT, c->hp_path)), 0, 99999, swift_round(hp));
        if (float_value(d, c->reduced_path, &hp)) {
            dd2_target t = {TG_FLOAT, {c->reduced_path, c->original_path}, 2, who, 0};
            set_intf(add_f(d, rd_printf(a, "%s.maxHP", ip), section, "Max HP", "Updates both displayed and stored maximum HP.", t), 1, 99999, swift_round(hp));
        }
        for (int s = 0; s < 8; s++) {
            const char *p = rd_printf(a, "%s/%s", c->stats_base, STAT_KEY[s]);
            if (int_value(d, p, &v))
                set_intf(add_f(d, rd_printf(a, "%s.stat.%s", ip, STAT_KEY[s]), rd_printf(a, "%s stats", section), STAT_LABEL[s], NULL,
                               tg1(TG_INT32, p)), 0, 9999999, v);
        }
        int slots[1000];
        const char *spre = rd_printf(a, "%s/%d/Skills/", c->skills_root, c->current_job);
        int ns = slot_indices(d, spre, slots, 1000);
        for (int k = 0; k < ns; k++) {
            if (!int_value(d, rd_printf(a, "%s%d", spre, slots[k]), &v)) continue;
            dd2_target t = {TG_SKILL, {NULL, NULL}, 0, who, slots[k]};
            set_intf(add_f(d, rd_printf(a, "%s.skill.%d", ip, slots[k]), rd_printf(a, "%s skills", section),
                           rd_printf(a, "Skill slot %d", slots[k] + 1), "Skill ID", t), 0, 999, v);
        }
        const char *apre = rd_printf(a, "%s/%d/Abilities/", c->abilities_root, c->current_job);
        ns = slot_indices(d, apre, slots, 1000);
        for (int k = 0; k < ns; k++) {
            if (!int_value(d, rd_printf(a, "%s%d", apre, slots[k]), &v)) continue;
            dd2_target t = {TG_ABILITY, {NULL, NULL}, 0, who, slots[k]};
            set_intf(add_f(d, rd_printf(a, "%s.ability.%d", ip, slots[k]), rd_printf(a, "%s skills", section),
                           rd_printf(a, "Ability slot %d", slots[k] + 1), "Ability ID", t), 0, 999, v);
        }
        const char *us = rd_printf(a, "%s unlocks", section);
        if (c->normal) {
            dd2_target t = {TG_ACTION_NORMAL, {NULL, NULL}, 0, who, 0};
            f = add_f(d, rd_printf(a, "%s.unlockNormal", ip), us, "Unlock all normal skills", "Enables every normal skill entry.", t);
            if (f) { f->kind = GF_ACTION; f->vkind = GV_ACTION; }
        }
        if (c->custom) {
            dd2_target t = {TG_ACTION_CUSTOM, {NULL, NULL}, 0, who, 0};
            f = add_f(d, rd_printf(a, "%s.unlockCustom", ip), us, "Unlock all custom skills", "Enables every custom skill entry.", t);
            if (f) { f->kind = GF_ACTION; f->vkind = GV_ACTION; }
        }
        if (c->abil) {
            dd2_target t = {TG_ACTION_ABIL, {NULL, NULL}, 0, who, 0};
            f = add_f(d, rd_printf(a, "%s.unlockAbilities", ip), us, "Unlock all abilities", "Enables every ability entry.", t);
            if (f) { f->kind = GF_ACTION; f->vkind = GV_ACTION; }
        }
    }
    /* inventory stacks with a count */
    typedef struct { const char *cont; int index; long long item, count, storage; } stack_t;
    stack_t *st = rd_alloc(a, (d->nkeys + 1) * sizeof *st);
    size_t nst = 0;
    for (size_t i = 0; i < d->nkeys; i++) {
        const char *p = d->keys[i];
        /* parts split keeping empty parts */
        size_t np = 1;
        for (const char *q = p; *q; q++) np += *q == '/';
        const char **parts = rd_alloc(a, np * sizeof *parts);
        size_t k = 0;
        const char *s0 = p;
        for (const char *q = p;; q++) if (*q == '/' || !*q) { parts[k++] = rd_strndup(a, s0, (size_t)(q - s0)); if (!*q) break; s0 = q + 1; }
        if (strcmp(parts[np - 1], "_Num")) continue;
        size_t sp = np;
        for (size_t q = 0; q < np; q++) if (!strcmp(parts[q], "ItemStorageSaves")) { sp = q; break; }
        if (sp == np || np != sp + 3) continue;
        long long index;
        if (!swift_int(parts[sp + 1], &index)) continue;
        long long count;
        if (!int_value(d, p, &count) || count <= 0) continue;
        gj_buf cb;
        gj_buf_init(&cb);
        for (size_t q = 0; q <= sp; q++) { if (q) gj_buf_putc(&cb, '/'); gj_buf_puts(&cb, parts[q]); }
        const char *cont = rd_strndup(a, cb.data ? cb.data : "", cb.len);
        gj_buf_free(&cb);
        long long item = 0, stor = 0;
        if (!int_value(d, rd_printf(a, "%s/%lld/_ItemId", cont, index), &item)) item = 0;
        if (!int_value(d, rd_printf(a, "%s/%lld/_StorageId", cont, index), &stor)) stor = 0;
        st[nst++] = (stack_t){cont, (int)index, item, count, stor};
    }
    for (size_t x = 1; x < nst; x++)
        for (size_t y = x; y > 0; y--) {
            int c0 = strcmp(st[y - 1].cont, st[y].cont);
            if (c0 < 0 || (c0 == 0 && st[y - 1].index <= st[y].index)) break;
            stack_t t = st[y]; st[y] = st[y - 1]; st[y - 1] = t;
        }
    size_t nc = 0;
    for (size_t x = 0; x < nst; x++) {
        int dup = 0;
        for (size_t y = 0; y < x; y++) dup |= !strcmp(st[y].cont, st[x].cont);
        nc += !dup;
    }
    for (size_t x = 0; x < nst; x++) {
        const char *ck = "";
        if (nc > 1) {
            /* "." + the container's parts after the first, joined with "_" (empty parts dropped) */
            gj_buf kb;
            gj_buf_init(&kb);
            gj_buf_putc(&kb, '.');
            const char *p = st[x].cont, *s0 = p;
            int part = 0, wrote = 0;
            for (const char *q = p;; q++) {
                if (*q == '/' || !*q) {
                    if (q > s0) {
                        if (part > 0) { if (wrote) gj_buf_putc(&kb, '_'); gj_buf_put(&kb, s0, (size_t)(q - s0)); wrote = 1; }
                        part++;
                    }
                    if (!*q) break;
                    s0 = q + 1;
                }
            }
            ck = rd_strndup(a, kb.data, kb.len);
            gj_buf_free(&kb);
        }
        const char *id = rd_printf(a, "dd2.item%s.%d.count", ck, st[x].index);
        set_intf(add_f(d, id, "Inventory", rd_printf(a, "Item #%lld", st[x].item),
                       rd_printf(a, "Stack %d \xc2\xb7 storage %lld", st[x].index, st[x].storage),
                       tg1(TG_INT16, rd_printf(a, "%s/%d/_Num", st[x].cont, st[x].index))), 0, 9999, st[x].count);
    }
    return 0;
}

static int dd2_load(rd_arena *a, const rd_file *file, dd2_doc *d, char *err, size_t err_sz) {
    memset(d, 0, sizeof *d);
    d->a = a;
    d->file = file;
    if (lime_decrypt(file->data, file->len, &d->lime, err, err_sz) < 0) return -1;
    if (d->lime.flag == 0x18) {
        const uint8_t *w = d->lime.plain;
        size_t wn = d->lime.plain_len;
        if (wn < 24) return rd_fail(err, err_sz, "Dragon's Dogma compressed payload is too short.");
        uint64_t hs = rd_le64(w);
        uint32_t ver = rd_le32(w + 8), cs = rd_le32(w + 12);
        uint64_t ds = rd_le64(w + 16);
        if (ver != 1 || hs != (uint64_t)cs + 0x10) return rd_fail(err, err_sz, "Dragon's Dogma compressed payload has an unexpected header.");
        if (wn < 24 + (size_t)cs) return rd_fail(err, err_sz, "Dragon's Dogma compressed payload is short.");
        size_t limit = ds < 64u * 1024 * 1024 ? (size_t)ds : 64u * 1024 * 1024;
        d->raw = rd_alloc(a, limit + 1);
        if (!d->raw) return rd_fail(err, err_sz, "out_of_memory");
        size_t got = tinfl_decompress_mem_to_mem(d->raw, limit, w + 24, cs, 0);
        if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != ds) return rd_fail(err, err_sz, "Dragon's Dogma payload size does not match its header.");
        d->raw_len = got;
        d->deflated = 1;
    } else {
        d->raw = rd_memdup(a, d->lime.plain, d->lime.plain_len);
        d->raw_len = d->lime.plain_len;
    }
    d->ree.a = a;
    d->ree.b = d->raw;
    d->ree.n = d->raw_len;
    d->ree.err = err;
    d->ree.err_sz = err_sz;
    if (ree_parse(&d->ree) < 0) return -1;
    d->keys = rd_alloc(a, (d->ree.nl + 1) * sizeof *d->keys);
    for (size_t i = 0; i < d->ree.nl; i++) d->keys[i] = d->ree.leaves[i].path;
    d->nkeys = d->ree.nl;
    qsort(d->keys, d->nkeys, sizeof *d->keys, cmp_str);
    return build_fields(d);
}

static void dd2_free(dd2_doc *d) {
    free(d->lime.plain);
    free(d->lime.keys);
}

static const char *const NOTE_FIELDS = "Changes are written to the decrypted workspace file. Encrypt and verify the save before export.";
static const char *const NOTE_NONE = "This save file has no verified editable fields.";

int dd2_payload(const uint8_t *data, size_t len, uint8_t **out, size_t *out_len, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    rd_file f = {"x", (uint8_t *)data, len};
    dd2_doc d;
    int rc = -1;
    memset(&d, 0, sizeof d);
    lime_dec ld;
    if (lime_decrypt(data, len, &ld, err, err_sz) == 0) {
        free(ld.plain);
        free(ld.keys);
        memset(&d, 0, sizeof d);
        d.a = &a;
        d.file = &f;
        if (lime_decrypt(data, len, &d.lime, err, err_sz) == 0) {
            if (d.lime.flag == 0x18) {
                const uint8_t *w = d.lime.plain;
                uint32_t cs = rd_le32(w + 12);
                uint64_t ds = rd_le64(w + 16);
                *out = malloc((size_t)ds + 1);
                size_t got = *out ? tinfl_decompress_mem_to_mem(*out, (size_t)ds, w + 24, cs, 0) : TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
                if (got == (size_t)ds) { *out_len = got; rc = 0; } else { free(*out); *out = NULL; rd_fail(err, err_sz, "inflate failed"); }
            } else {
                *out = malloc(d.lime.plain_len + 1);
                memcpy(*out, d.lime.plain, d.lime.plain_len);
                *out_len = d.lime.plain_len;
                rc = 0;
            }
        }
        dd2_free(&d);
    }
    rd_arena_free(&a);
    return rc;
}

int dd2_fields_json(const rd_file *file, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    dd2_doc d;
    int rc = dd2_load(&a, file, &d, err, err_sz);
    if (rc == 0) {
        gj_buf_puts(out, "{\"fields\":");
        gf_write_json(out, &d.fields);
        gj_buf_printf(out, ",\"notes\":[\"%s\"]}", d.fields.n ? NOTE_FIELDS : NOTE_NONE);
    }
    dd2_free(&d);
    rd_arena_free(&a);
    return rc;
}

/* applying: the edits (unique ids, the last value of each) */
static int dd2_apply_doc(dd2_doc *d, const rd_edits *edits_in, rd_file *out, int *changed_out, char *err, size_t err_sz) {
    rd_arena *a = d->a;
    *changed_out = 0;
    if (!edits_in->n) return 0;
    /* unique ids, last value wins (the Swift app's [String: String]) */
    rd_edit *ed = rd_alloc(a, edits_in->n * sizeof *ed);
    size_t ne = 0;
    for (size_t i = 0; i < edits_in->n; i++) {
        size_t k = 0;
        while (k < ne && strcmp(ed[k].id, edits_in->v[i].id)) k++;
        ed[k] = edits_in->v[i];
        if (k == ne) ne++;
    }
    uint8_t *bytes = rd_memdup(a, d->raw, d->raw_len);
    int changed = 0;
    int new_job[2] = {d->ch[0].current_job, d->ch[1].current_job};
#define NOFIELD() rd_fail(err, err_sz, "The save no longer contains the expected field.")
    for (size_t i = 0; i < ne; i++) {
        int who = has_prefix(ed[i].id, "dd2.arisen.") ? 0 : has_prefix(ed[i].id, "dd2.pawn.") ? 1 : -1;
        if (who < 0 || !d->ch[who].present || !has_suffix(ed[i].id, ".job")) continue;
        long long v;
        if (!swift_int(ed[i].text, &v)) return rd_fail(err, err_sz, "Enter a whole number for vocation.");
        new_job[who] = (int)v;
    }
    /* the unlock actions */
    for (size_t i = 0; i < ne; i++) {
        const gf_field *f = gf_find(&d->fields, ed[i].id);
        if (!f) continue;
        const dd2_target *t = &d->targets[f - d->fields.v];
        const char *table = t->k == TG_ACTION_NORMAL ? "EnableNormalSkills" : t->k == TG_ACTION_CUSTOM ? "EnabledCustomSkills" :
                            t->k == TG_ACTION_ABIL ? "EnableAbilities" : NULL;
        if (!table || !d->ch[t->who].present) continue;
        const char *mid = rd_printf(a, "/%s/", table);
        for (size_t k = 0; k < d->ree.nl; k++) {
            const ree_leaf *l = &d->ree.leaves[k];
            if (!has_prefix(l->path, d->ch[t->who].prefix) || !strstr(l->path, mid) || !has_suffix(l->path, "/IsEnable")) continue;
            bytes[l->offset] = 1;
            changed = 1;
        }
    }
    for (size_t i = 0; i < ne; i++) {
        const gf_field *f = gf_find(&d->fields, ed[i].id);
        if (!f) continue;
        const dd2_target *t = &d->targets[f - d->fields.v];
        if (t->k == TG_ACTION_NORMAL || t->k == TG_ACTION_CUSTOM || t->k == TG_ACTION_ABIL || t->k == TG_NONE) continue;
        long long v;
        if (f->kind == GF_INTEGER && (!swift_int(ed[i].text, &v) || v < f->min || v > f->max))
            return rd_fail(err, err_sz, "%s must be between %lld and %lld.", f->label, f->min, f->max);
        const dd2_char *c = &d->ch[t->who];
        const char *path = NULL;
        switch (t->k) {
        case TG_INT32:
        case TG_INT16: {
            if (!swift_int(ed[i].text, &v)) return rd_fail(err, err_sz, "Enter a whole number.");
            int size = t->k == TG_INT32 ? 4 : 2;
            for (int p = 0; p < t->npaths; p++) {
                const ree_leaf *l = leaf(d, t->paths[p]);
                if (!l) return NOFIELD();
                for (size_t b = 0; b < (size_t)size && b < l->size; b++) bytes[l->offset + b] = (uint8_t)((uint64_t)v >> (8 * b));
            }
            changed = 1;
            break;
        }
        case TG_FLOAT: {
            double dv;
            if (rd_parse_double(ed[i].text, &dv) < 0) return rd_fail(err, err_sz, "Enter a number.");
            float fv = (float)dv;
            uint32_t bits;
            memcpy(&bits, &fv, 4);
            for (int p = 0; p < t->npaths; p++) {
                const ree_leaf *l = leaf(d, t->paths[p]);
                if (!l) return NOFIELD();
                for (size_t b = 0; b < 4 && b < l->size; b++) bytes[l->offset + b] = (uint8_t)(bits >> (8 * b));
            }
            changed = 1;
            break;
        }
        case TG_JOBEXP:
        case TG_SKILL:
        case TG_ABILITY: {
            if (!c->present) continue;
            if (!swift_int(ed[i].text, &v)) return rd_fail(err, err_sz, "Enter a whole number.");
            int job = new_job[t->who];
            path = t->k == TG_JOBEXP ? rd_printf(a, "%s/%d", c->job_exp_base, job)
                 : t->k == TG_SKILL  ? rd_printf(a, "%s/%d/Skills/%d", c->skills_root, job, t->slot)
                                     : rd_printf(a, "%s/%d/Abilities/%d", c->abilities_root, job, t->slot);
            const ree_leaf *l = leaf(d, path);
            if (!l) return NOFIELD();
            for (size_t b = 0; b < 4 && b < l->size; b++) bytes[l->offset + b] = (uint8_t)((uint64_t)v >> (8 * b));
            changed = 1;
            break;
        }
        default:
            break;
        }
    }
    if (!changed) return 0;
    uint8_t *plain = NULL;
    size_t pn = 0;
    if (d->deflated) {
        uint8_t *z = NULL;
        size_t zn = 0;
        if (rd_deflate_raw(bytes, d->raw_len, &z, &zn) < 0) return rd_fail(err, err_sz, "out_of_memory");
        plain = malloc(zn + 24);
        if (!plain) { free(z); return rd_fail(err, err_sz, "out_of_memory"); }
        rd_put64(plain, (uint64_t)zn + 0x10);
        rd_put32(plain + 8, 1);
        rd_put32(plain + 12, (uint32_t)zn);
        rd_put64(plain + 16, (uint64_t)d->raw_len);
        memcpy(plain + 24, z, zn);
        pn = zn + 24;
        free(z);
    } else {
        plain = malloc(d->raw_len + 1);
        memcpy(plain, bytes, d->raw_len);
        pn = d->raw_len;
    }
    uint8_t *enc = NULL;
    size_t en = 0;
    int rc = lime_encrypt(plain, pn, d->file->data, d->file->len, d->lime.keys, d->lime.n_keys, &enc, &en, err, err_sz);
    free(plain);
    if (rc < 0) return -1;
    out->key = strdup(d->file->key);
    out->data = enc;
    out->len = en;
    *changed_out = 1;
    return 0;
#undef NOFIELD
}

int dd2_apply(const rd_file *file, const rd_edits *edits, rd_file *out, int *changed, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    dd2_doc d;
    memset(out, 0, sizeof *out);
    int rc = dd2_load(&a, file, &d, err, err_sz);
    if (rc == 0) rc = dd2_apply_doc(&d, edits, out, changed, err, err_sz);
    dd2_free(&d);
    rd_arena_free(&a);
    return rc;
}

/* ---------------------------------------------------------------- Flan Saves */
/* ---------------------------------------------------------------- names (Flan Saves only) */
#include "dd2_names.inc"

#define NSKILLS (sizeof DD2_SKILLS / sizeof DD2_SKILLS[0])
#define NAUGS (sizeof DD2_AUGMENTS / sizeof DD2_AUGMENTS[0])
#define NITEMS (sizeof DD2_ITEMS / sizeof DD2_ITEMS[0])

static const char *dd2_item_name(long long id) {
    size_t lo = 0, hi = NITEMS;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (DD2_ITEMS[mid].id == id) return DD2_ITEMS[mid].name;
        if (DD2_ITEMS[mid].id < id) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

/* the shared lists: every weapon skill and every augment, by vocation (the picker's tabs) */
static void build_lists(dd2_doc *d) {
    rd_arena *a = d->a;
    gf_option *sl = rd_alloc(a, (NSKILLS + 1) * sizeof *sl), *al = rd_alloc(a, (NAUGS + 1) * sizeof *al);
    size_t ns = 0, na = 0;
    if (!sl || !al) return;
    sl[ns++] = (gf_option){"0", "None", "None"};
    for (int j = 1; j <= DD2_JOB_COUNT; j++)
        for (size_t k = 0; k < NSKILLS; k++)
            if (DD2_SKILLS[k].job == j) sl[ns++] = (gf_option){rd_printf(a, "%d", DD2_SKILLS[k].id), DD2_SKILLS[k].name, DD2_JOB_NAMES[j]};
    al[na++] = (gf_option){"0", "None", "None"};
    for (size_t k = 0; k < NAUGS; k++)
        al[na++] = (gf_option){rd_printf(a, "%d", DD2_AUGMENTS[k].id), DD2_AUGMENTS[k].name, DD2_JOB_NAMES[DD2_AUGMENTS[k].job]};
    d->skill_list = sl; d->nskill_list = ns;
    d->aug_list = al; d->naug_list = na;
}

/* an int field becomes a choice of opts; a current value that isn't one of them is kept as its own option */
static void to_choice(rd_arena *a, gf_field *f, gf_option *opts, size_t n, const char *list, const char *unknown_fmt) {
    const char *cur = rd_printf(a, "%lld", f->ival);
    int have = 0;
    for (size_t k = 0; k < n && !have; k++) have = !strcmp(opts[k].value, cur);
    if (!have) {
        gf_option *o2 = rd_alloc(a, (n + 1) * sizeof *o2);
        if (!o2) return;
        memcpy(o2, opts, n * sizeof *o2);
        const char *lab = NULL;
        if (!strcmp(unknown_fmt, "Skill %lld"))          /* another vocation's skill: its name and vocation */
            for (size_t k = 0; k < NSKILLS && !lab; k++)
                if (DD2_SKILLS[k].id == f->ival) lab = rd_printf(a, "%s (%s)", DD2_SKILLS[k].name, DD2_JOB_NAMES[DD2_SKILLS[k].job]);
        o2[n] = (gf_option){cur, lab ? lab : rd_printf(a, unknown_fmt, f->ival), "Other"};
        opts = o2;
        n++;
        list = NULL;                       /* this field's own options */
    }
    f->kind = GF_CHOICE;
    f->vkind = GV_CHOICE;
    f->sval = cur;
    f->opts = opts;
    f->n_opts = n;
    f->list = list;
}

static void dd2_decorate(dd2_doc *d) {
    rd_arena *a = d->a;
    build_lists(d);
    for (size_t i = 0; i < d->fields.n; i++) {
        gf_field *f = &d->fields.v[i];
        const dd2_target *t = &d->targets[i];
        if (!strcmp(f->section, "Money")) f->unit = "money";
        if (t->k == TG_INT16) f->unit = "count";
        if (t->k == TG_SKILL || t->k == TG_ABILITY || t->k == TG_ACTION_NORMAL || t->k == TG_ACTION_CUSTOM || t->k == TG_ACTION_ABIL)
            f->experimental = 1;
        if (f->kind != GF_INTEGER) continue;
        if (has_suffix(f->id, ".job")) {
            gf_option *o = rd_alloc(a, DD2_JOB_COUNT * sizeof *o);
            if (!o) continue;
            for (int j = 1; j <= DD2_JOB_COUNT; j++) o[j - 1] = (gf_option){rd_printf(a, "%d", j), DD2_JOB_NAMES[j], NULL};
            to_choice(a, f, o, DD2_JOB_COUNT, NULL, "Vocation %lld");
            f->desc = "Vocation EXP, skills and augments below follow the vocation.";
        } else if (t->k == TG_SKILL && d->skill_list) {
            int job = d->ch[t->who].current_job;
            if (job >= 1 && job < DD2_JOB_COUNT) {
                /* a vocation's own weapon skills */
                gf_option *o = rd_alloc(a, (NSKILLS + 1) * sizeof *o);
                size_t n = 0;
                if (!o) continue;
                o[n++] = (gf_option){"0", "None", NULL};
                for (size_t k = 0; k < NSKILLS; k++)
                    if (DD2_SKILLS[k].job == job) o[n++] = (gf_option){rd_printf(a, "%d", DD2_SKILLS[k].id), DD2_SKILLS[k].name, NULL};
                to_choice(a, f, o, n, NULL, "Skill %lld");
            } else {
                to_choice(a, f, d->skill_list, d->nskill_list, "dd2.skills", "Skill %lld");   /* Warfarer: any */
            }
            f->label = rd_printf(a, "Weapon Skill %d", t->slot + 1);
            f->desc = "Shown with the name it has before it is upgraded.";
        } else if (t->k == TG_ABILITY && d->aug_list) {
            to_choice(a, f, d->aug_list, d->naug_list, "dd2.augments", "Augment %lld");
            f->label = rd_printf(a, "Augment %d", t->slot + 1);
            f->desc = "Any vocation's augment can be set; the game normally offers those learned.";
        } else if (has_prefix(f->id, "dd2.item") && has_prefix(f->label, "Item #")) {
            long long item = 0;
            swift_int(f->label + 6, &item);
            const char *nm = dd2_item_name(item);
            f->label = nm ? nm : rd_printf(a, "Unknown item %lld", item);
            f->desc = rd_printf(a, "%s \xc2\xb7 item %lld", f->detail ? f->detail : "", item);
        }
    }
    for (size_t i = 0; i < d->fields.n; i++) {     /* the skills group's name */
        gf_field *f = &d->fields.v[i];
        if (rd_has_suffix(f->section, " skills")) f->group = rd_printf(a, "%.*s Skills & Augments", (int)(strlen(f->section) - 7), f->section);
        if (rd_has_suffix(f->section, " stats")) f->group = rd_printf(a, "%.*s Stats", (int)(strlen(f->section) - 6), f->section);
        if (rd_has_suffix(f->section, " unlocks")) f->group = rd_printf(a, "%.*s Unlocks", (int)(strlen(f->section) - 8), f->section);
    }
}

/* choice fields only take one of their options */
static int dd2_check_choices(const dd2_doc *d, const rd_edits *e, char *err, size_t err_sz) {
    for (size_t i = 0; i < e->n; i++) {
        const gf_field *f = gf_find(&d->fields, e->v[i].id);
        if (!f || f->kind != GF_CHOICE) continue;
        int ok = 0;
        for (size_t k = 0; k < f->n_opts && !ok; k++) ok = !strcmp(f->opts[k].value, e->v[i].text);
        if (!ok) return rd_fail(err, err_sz, "bad_value: %s can't be set to %s", f->label, e->v[i].text);
    }
    return 0;
}

int dd2_inspect_json(const rd_file *file, const char *file_label, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    dd2_doc d;
    int rc = dd2_load(&a, file, &d, err, err_sz);
    if (rc == 0) {
        dd2_decorate(&d);
        const char *notes[1] = {d.fields.n ? NOTE_FIELDS : NOTE_NONE};
        gf_listdef lists[2] = {{"dd2.skills", d.skill_list, d.nskill_list}, {"dd2.augments", d.aug_list, d.naug_list}};
        if (rd_generic_inspect_lists(out, "dd2", "Dragon's Dogma 2", file_label, &d.fields, notes, 1, NULL, lists, 2) < 0)
            rc = rd_fail(err, err_sz, "out_of_memory");
    }
    dd2_free(&d);
    rd_arena_free(&a);
    return rc;
}

int dd2_apply_json(const rd_file *file, const char *body, size_t body_len, rd_file *out, gj_buf *json, char *err,
                   size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    dd2_doc d, d2;
    rd_edits edits;
    int changed = 0;
    memset(out, 0, sizeof *out);
    memset(&d2, 0, sizeof d2);
    int rc = dd2_load(&a, file, &d, err, err_sz);
    if (!rc) { dd2_decorate(&d); rc = rd_generic_edits(&a, body, body_len, &d.fields, &edits, err, err_sz); }
    if (!rc) rc = dd2_check_choices(&d, &edits, err, err_sz);
    if (!rc) rc = dd2_apply_doc(&d, &edits, out, &changed, err, err_sz);
    if (!rc && !changed) rc = rd_fail(err, err_sz, "no_change: nothing to write");
    if (!rc) {
        char e2[256];
        if (dd2_load(&a, out, &d2, e2, sizeof e2) < 0) rc = rd_fail(err, err_sz, "verify_failed: %s", e2);
    }
    if (!rc) {
        gj_buf ch;
        gj_buf_init(&ch);
        rc = rd_generic_verify(&d.fields, &d2.fields, &edits, &ch, err, err_sz);
        if (!rc) {
            gj_buf_puts(json, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
            if (ch.len) gj_buf_put(json, ch.data, ch.len);
            gj_buf_printf(json, "],\"files\":[{\"key\":\"");
            gj_buf_esc(json, out->key);
            gj_buf_printf(json, "\",\"bytes\":%zu}]}", out->len);
        }
        gj_buf_free(&ch);
    }
    if (rc) { free((void *)out->key); free(out->data); memset(out, 0, sizeof *out); }
    dd2_free(&d);
    dd2_free(&d2);
    rd_arena_free(&a);
    return rc;
}

/* tests: every leaf path whose path holds filter, with its integer value when it has one */
int dd2_dump_keys(const rd_file *file, const char *filter, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    dd2_doc d;
    int rc = dd2_load(&a, file, &d, err, err_sz);
    for (size_t i = 0; rc == 0 && i < d.nkeys; i++) {
        if (filter && !strstr(d.keys[i], filter)) continue;
        long long v;
        if (int_value(&d, d.keys[i], &v)) gj_buf_printf(out, "%s = %lld\n", d.keys[i], v);
        else gj_buf_printf(out, "%s\n", d.keys[i]);
    }
    dd2_free(&d);
    rd_arena_free(&a);
    return rc;
}
