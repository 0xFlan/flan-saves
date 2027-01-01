/* Checksums for the value finder: see uv_hash.h. Compact CRC32, Adler-32, MD5, SHA-1 and SHA-256, and a byte sum. */
#include <stdio.h>
#include <string.h>

#include "uv_hash.h"

/* ---------------------------------------------------------------- CRC32 / Adler-32 */
uint32_t uv_crc32(const uint8_t *d, size_t n) {
    static uint32_t tab[256];
    static int init;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
            tab[i] = c;
        }
        init = 1;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ d[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static uint32_t adler32(const uint8_t *d, size_t n) {
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { a += *d++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

/* ---------------------------------------------------------------- MD5 */
static uint32_t rol(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }

static void md5(const uint8_t *msg, size_t len, uint8_t out[16]) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t h0 = 0x67452301, h1 = 0xefcdab89, h2 = 0x98badcfe, h3 = 0x10325476;
    size_t total = ((len + 8) / 64 + 1) * 64;
    for (size_t off = 0; off < total; off += 64) {
        uint8_t blk[64];
        for (int i = 0; i < 64; i++) {
            size_t p = off + (size_t)i;
            blk[i] = p < len ? msg[p] : p == len ? 0x80 : 0;
        }
        if (off + 64 == total) {
            uint64_t bits = (uint64_t)len * 8;
            for (int i = 0; i < 8; i++) blk[56 + i] = (uint8_t)(bits >> (8 * i));
        }
        uint32_t w[16];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)blk[4 * i] | (uint32_t)blk[4 * i + 1] << 8 | (uint32_t)blk[4 * i + 2] << 16 | (uint32_t)blk[4 * i + 3] << 24;
        uint32_t a = h0, b = h1, c = h2, d = h3;
        for (int i = 0; i < 64; i++) {
            uint32_t f;
            int g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = (7 * i) % 16; }
            uint32_t t = d;
            d = c;
            c = b;
            b = b + rol(a + f + K[i] + w[g], R[i]);
            a = t;
        }
        h0 += a; h1 += b; h2 += c; h3 += d;
    }
    uint32_t h[4] = {h0, h1, h2, h3};
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(h[i] >> (8 * k));
}

/* ---------------------------------------------------------------- SHA-1 / SHA-256 (one pass over the padded message) */
static void sha_blocks(const uint8_t *msg, size_t len, void (*block)(uint32_t *, const uint8_t *), uint32_t *st) {
    size_t total = ((len + 8) / 64 + 1) * 64;
    for (size_t off = 0; off < total; off += 64) {
        uint8_t blk[64];
        if (off + 64 <= len) memcpy(blk, msg + off, 64);
        else {
            for (int i = 0; i < 64; i++) {
                size_t p = off + (size_t)i;
                blk[i] = p < len ? msg[p] : p == len ? 0x80 : 0;
            }
            if (off + 64 == total) {
                uint64_t bits = (uint64_t)len * 8;
                for (int i = 0; i < 8; i++) blk[63 - i] = (uint8_t)(bits >> (8 * i));
            }
        }
        block(st, blk);
    }
}

static void sha1_block(uint32_t *h, const uint8_t *b) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 | (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (bb & c) | (~bb & d); k = 0x5a827999; }
        else if (i < 40) { f = bb ^ c ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (bb & c) | (bb & d) | (c & d); k = 0x8f1bbcdc; }
        else { f = bb ^ c ^ d; k = 0xca62c1d6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(bb, 30); bb = a; a = t;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e;
}

static void sha1(const uint8_t *msg, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    sha_blocks(msg, len, sha1_block, h);
    for (int i = 0; i < 5; i++) for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(h[i] >> (24 - 8 * k));
}

static uint32_t ror(uint32_t x, int c) { return (x >> c) | (x << (32 - c)); }

static void sha256_block(uint32_t *h, const uint8_t *b) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 | (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25), ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22), mj = (a & bb) ^ (a & c) ^ (bb & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256(const uint8_t *msg, size_t len, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    sha_blocks(msg, len, sha256_block, h);
    for (int i = 0; i < 8; i++) for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(h[i] >> (24 - 8 * k));
}

/* ---------------------------------------------------------------- finding and fixing */
static void put32(uint8_t *p, uint32_t v, int be) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(be ? v >> (24 - 8 * i) : v >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the checksum c describes, over d as it is now */
static void compute(const uint8_t *d, size_t n, const uv_csum *c, uint8_t out[32]) {
    const uint8_t *s = d + c->start;
    size_t len = c->end - c->start;
    if (c->kind == UVH_CRC32 && c->zeroed) {
        /* the whole file with its own four bytes read as zero */
        static uint32_t tab[256];
        static int init;
        if (!init) {
            for (uint32_t i = 0; i < 256; i++) { uint32_t q = i; for (int k = 0; k < 8; k++) q = (q >> 1) ^ (0xedb88320u & (0u - (q & 1))); tab[i] = q; }
            init = 1;
        }
        uint32_t r = 0xffffffffu;
        for (size_t i = 0; i < n; i++) {
            uint8_t b = i >= c->pos && i < c->pos + 4 ? 0 : d[i];
            r = tab[(r ^ b) & 0xff] ^ (r >> 8);
        }
        put32(out, r ^ 0xffffffffu, c->big_endian);
        return;
    }
    switch (c->kind) {
    case UVH_CRC32: put32(out, uv_crc32(s, len), c->big_endian); break;
    case UVH_ADLER32: put32(out, adler32(s, len), c->big_endian); break;
    case UVH_MD5: md5(s, len, out); break;
    case UVH_SHA1: sha1(s, len, out); break;
    case UVH_SHA256: sha256(s, len, out); break;
    case UVH_BYTESUM: {
        uint32_t sum = get32(d) + get32(d + 8);     /* the version and the used length, from the header */
        for (size_t i = 0; i < len; i++) sum += s[i];
        put32(out, sum, 0);
        break;
    }
    default: break;
    }
}

int uv_checksum_find(const uint8_t *d, size_t n, uv_csum *out) {
    memset(out, 0, sizeof *out);
    if (n < 16) return 0;
    static const struct { int kind; size_t size; } K[] = {{UVH_CRC32, 4}, {UVH_ADLER32, 4}, {UVH_MD5, 16}, {UVH_SHA1, 20}, {UVH_SHA256, 32}};
    static const size_t HEAD[] = {0, 4, 8};
    for (size_t k = 0; k < sizeof K / sizeof K[0]; k++) {
        if (K[k].kind >= UVH_MD5 && n > 8u * 1024 * 1024) continue;    /* the slow ones on smaller files only */
        if (n <= K[k].size + 8) continue;
        for (int be = 0; be < (K[k].size == 4 ? 2 : 1); be++) {
            uv_csum c;
            uint8_t want[32];
            /* at the end, over everything before it */
            memset(&c, 0, sizeof c);
            c.kind = K[k].kind; c.size = K[k].size; c.big_endian = be;
            c.pos = n - K[k].size; c.start = 0; c.end = c.pos;
            compute(d, n, &c, want);
            if (!memcmp(want, d + c.pos, c.size)) { *out = c; return 1; }
            /* at the start (or after a small header), over everything after it */
            for (size_t h = 0; h < sizeof HEAD / sizeof HEAD[0]; h++) {
                if (HEAD[h] + K[k].size >= n) continue;
                c.pos = HEAD[h]; c.start = HEAD[h] + K[k].size; c.end = n;
                compute(d, n, &c, want);
                if (!memcmp(want, d + c.pos, c.size)) { *out = c; return 1; }
            }
            /* CRC32 over the whole file with its own bytes zeroed */
            if (K[k].kind == UVH_CRC32) {
                static const size_t AT[] = {0, 4, 8};
                for (size_t a = 0; a < 3; a++) {
                    c.pos = AT[a]; c.zeroed = 1; c.start = 0; c.end = n;
                    compute(d, n, &c, want);
                    if (!memcmp(want, d + c.pos, 4)) { *out = c; return 1; }
                }
                c.pos = n - 4; c.zeroed = 1;
                compute(d, n, &c, want);
                if (!memcmp(want, d + c.pos, 4)) { *out = c; return 1; }
                c.zeroed = 0;
            }
        }
    }
    /* a byte sum in a 16-byte header that says how much of the file is used. A small sum is left out: the four numbers a
     * small file begins with can add up like that by chance */
    uint32_t used = get32(d + 8);
    if (used > 16 && used <= n && get32(d + 12) >= 0x10000) {
        uv_csum c = {.kind = UVH_BYTESUM, .pos = 12, .size = 4, .start = 16, .end = used};
        uint8_t want[32];
        compute(d, n, &c, want);
        if (!memcmp(want, d + c.pos, c.size)) { *out = c; return 1; }
    }
    return 0;
}

void uv_checksum_fix(uint8_t *d, size_t n, const uv_csum *c) {
    if (!c->kind || c->pos + c->size > n) return;
    uint8_t v[32];
    compute(d, n, c, v);
    memcpy(d + c->pos, v, c->size);
}

const char *uv_checksum_name(const uv_csum *c, char *buf, size_t cap) {
    static const char *const N[] = {"", "CRC32", "Adler-32", "MD5", "SHA-1", "SHA-256", "byte sum"};
    const char *where = c->pos == 0 ? "at the start" : c->start == 0 && c->end == c->pos ? "at the end" : "after the header";
    snprintf(buf, cap, "%s %s", N[c->kind], where);
    return buf;
}

void uv_sha1(const uint8_t *d, size_t n, uint8_t out[20]) { sha1(d, n, out); }
