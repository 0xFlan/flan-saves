/* Save files from the PC version of a game, made ready for its PS5 version: see pc_import.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc_import.h"

/* ---------------------------------------------------------------- AES-128 */
static uint8_t SB[256], ISB[256];
static int g_sb_ready;

static uint8_t rotl8(uint8_t x, int s) { return (uint8_t)((x << s) | (x >> (8 - s))); }
static void sb_init(void) {
    if (g_sb_ready) return;
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ (uint8_t)(p << 1) ^ ((p & 0x80) ? 0x1B : 0));
        q ^= (uint8_t)(q << 1);
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;
        SB[p] = (uint8_t)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
    } while (p != 1);
    SB[0] = 0x63;
    for (int i = 0; i < 256; i++) ISB[SB[i]] = (uint8_t)i;
    g_sb_ready = 1;
}
static uint8_t xt(uint8_t v) { return (uint8_t)((v << 1) ^ ((v & 0x80) ? 0x1b : 0)); }
static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; }
    return r;
}
static void expand(const uint8_t key[16], uint8_t rk[176]) {
    sb_init();
    memcpy(rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 16 == 0) {
            uint8_t f = t[0];
            t[0] = SB[t[1]] ^ rcon; t[1] = SB[t[2]]; t[2] = SB[t[3]]; t[3] = SB[f];
            rcon = xt(rcon);
        }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}
void pc_aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    uint8_t rk[176], s[16];
    expand(key, rk);
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = SB[s[i]];
        for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) s[c * 4 + r] = t[((c + r) % 4) * 4 + r];
        if (round != 10)
            for (int c = 0; c < 4; c++) {
                uint8_t *col = s + c * 4, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3], all = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= all ^ xt(a0 ^ a1);
                col[1] ^= all ^ xt(a1 ^ a2);
                col[2] ^= all ^ xt(a2 ^ a3);
                col[3] ^= all ^ xt(a3 ^ a0);
            }
        for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
    }
    memcpy(out, s, 16);
}
static void decrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
    for (int round = 9; round >= 0; round--) {
        /* inverse shift rows, inverse sub bytes */
        for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) t[((c + r) % 4) * 4 + r] = ISB[s[c * 4 + r]];
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[round * 16 + i];
        if (round)
            for (int c = 0; c < 4; c++) {
                uint8_t *col = s + c * 4, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9);
                col[1] = gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13);
                col[2] = gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11);
                col[3] = gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14);
            }
    }
    memcpy(out, s, 16);
}
void pc_aes128_cbc_decrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n) {
    uint8_t rk[176], prev[16], cur[16];
    expand(key, rk);
    memcpy(prev, iv, 16);
    for (size_t off = 0; off + 16 <= n; off += 16) {
        memcpy(cur, in + off, 16);
        decrypt_block(rk, cur, out + off);
        for (int i = 0; i < 16; i++) out[off + i] ^= prev[i];
        memcpy(prev, cur, 16);
    }
}

/* ---------------------------------------------------------------- BND4 */
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

int pc_is_bnd4(const uint8_t *d, size_t n) { return d && n >= 0x40 && !memcmp(d, "BND4", 4); }

void pc_files_free(pc_file *f, int n) {
    for (int i = 0; i < n; i++) { free(f[i].data); f[i].data = NULL; }
}

/* an entry's name at off: UTF-16LE or ASCII, printable, into out */
static int bnd4_name(const uint8_t *d, size_t n, uint32_t off, int wide, char *out, size_t cap) {
    size_t k = 0, step = wide ? 2 : 1;
    for (size_t p = off; p + step <= n && k + 1 < cap; p += step) {
        unsigned c = wide ? (unsigned)(d[p] | (d[p + 1] << 8)) : d[p];
        if (!c) { out[k] = 0; return k > 0; }
        if (c < 0x20 || c > 0x7e) return 0;
        out[k++] = (char)c;
    }
    return 0;
}

int pc_bnd4_unpack(const uint8_t *d, size_t n, pc_file *out, int cap, char *err, size_t err_sz) {
    if (!pc_is_bnd4(d, n)) return fail(err, err_sz, "not a BND4 file");
    uint32_t count = rd32(d + 0x0C);
    uint64_t esz = rd64(d + 0x20);
    if (!count || count > (uint32_t)cap || esz < 0x18 || esz > 0x100 || 0x40 + (uint64_t)count * esz > n)
        return fail(err, err_sz, "the BND4 file's list of entries isn't readable");
    /* where the data offset and the name offset are in an entry: after the size, or after the size and the
     * uncompressed size */
    static const int AT[2][2] = {{0x10, 0x14}, {0x18, 0x1C}};
    for (int lay = 0; lay < 2; lay++) {
        if ((uint64_t)AT[lay][1] + 4 > esz) continue;
        int ok = 1;
        for (uint32_t k = 0; k < count && ok; k++) {
            const uint8_t *e = d + 0x40 + k * esz;
            uint64_t size = rd64(e + 8);
            uint32_t off = rd32(e + AT[lay][0]), name_off = rd32(e + AT[lay][1]);
            char name[64];
            /* names and data come after the list of entries */
            const uint64_t table_end = 0x40 + (uint64_t)count * esz;
            ok = off >= table_end && size <= n && off <= n - size && name_off >= table_end && name_off < n &&
                 (bnd4_name(d, n, name_off, 1, name, sizeof name) || bnd4_name(d, n, name_off, 0, name, sizeof name));
        }
        if (!ok) continue;
        for (uint32_t k = 0; k < count; k++) {
            const uint8_t *e = d + 0x40 + k * esz;
            uint64_t size = rd64(e + 8);
            uint32_t off = rd32(e + AT[lay][0]), name_off = rd32(e + AT[lay][1]);
            if (!bnd4_name(d, n, name_off, 1, out[k].name, sizeof out[k].name))
                bnd4_name(d, n, name_off, 0, out[k].name, sizeof out[k].name);
            out[k].len = (size_t)size;
            out[k].data = malloc(size ? (size_t)size : 1);
            if (!out[k].data) { pc_files_free(out, (int)k); return fail(err, err_sz, "out of memory"); }
            memcpy(out[k].data, d + off, (size_t)size);
        }
        return (int)count;
    }
    return fail(err, err_sz, "the BND4 file's entries aren't readable");
}

/* ---------------------------------------------------------------- Armored Core VI */
static const uint8_t AC6_KEYS[2][16] = {
    {0xB1, 0x56, 0x87, 0x9F, 0x13, 0x48, 0x97, 0x98, 0x70, 0x05, 0xC4, 0x87, 0x00, 0xAE, 0xF3, 0x65},
    {0xFD, 0x46, 0x4D, 0x69, 0x5E, 0x69, 0xA3, 0x9A, 0x10, 0xE3, 0x19, 0xA7, 0xAC, 0xE8, 0xB7, 0xFA},
};
static const char BEGIN[] = "---- begin ----";

typedef struct { int skip, key, pre; } ac6_layout;   /* bytes before the IV, key (-1: not encrypted), length bytes */

/* the entry's file with layout L: malloc'ed into *out, NULL when it doesn't fit */
static uint8_t *ac6_open(const uint8_t *e, size_t n, ac6_layout L, size_t *out_len) {
    *out_len = 0;
    if (n < (size_t)L.skip + (L.key >= 0 ? 32 : 16)) return NULL;
    size_t pn;
    uint8_t *pt;
    if (L.key < 0) {
        pn = n - (size_t)L.skip;
        pt = malloc(pn);
        if (!pt) return NULL;
        memcpy(pt, e + L.skip, pn);
    } else {
        const uint8_t *iv = e + L.skip, *ct = iv + 16;
        pn = (n - (size_t)L.skip - 16) & ~(size_t)15;
        pt = malloc(pn ? pn : 1);
        if (!pt) return NULL;
        pc_aes128_cbc_decrypt(AC6_KEYS[L.key], iv, ct, pt, pn);
    }
    size_t start = (size_t)L.pre, len = pn > start ? pn - start : 0;
    if (L.pre == 4 && pn >= 4) {
        uint32_t want = rd32(pt);
        if (want && want <= pn - 4) len = want;
    }
    if (!len) { free(pt); return NULL; }
    if (start) memmove(pt, pt + start, len);
    *out_len = len;
    return pt;
}

int pc_ac6_unpack(const uint8_t *d, size_t n, pc_file *out, int cap, char *err, size_t err_sz) {
    pc_file ent[24];
    memset(ent, 0, sizeof ent);
    int ne = pc_bnd4_unpack(d, n, ent, 24, err, err_sz);
    if (ne < 0) return -1;
    int first = -1;
    for (int k = 0; k < ne && first < 0; k++) if (!strcmp(ent[k].name, "USER_DATA000")) first = k;
    if (first < 0) { pc_files_free(ent, ne); return fail(err, err_sz, "the file has no USER_DATA000"); }
    ac6_layout found = {0, 0, 0};
    int have = 0;
    for (int skip = 0; skip <= 16 && !have; skip += 16)
        for (int key = -1; key < 2 && !have; key++)
            for (int pre = 0; pre <= 4 && !have; pre += 4) {
                ac6_layout L = {skip, key, pre};
                size_t len;
                uint8_t *f = ac6_open(ent[first].data, ent[first].len, L, &len);
                if (f && len >= sizeof BEGIN - 1 && !memcmp(f, BEGIN, sizeof BEGIN - 1)) { found = L; have = 1; }
                free(f);
            }
    if (!have) { pc_files_free(ent, ne); return fail(err, err_sz, "it doesn't open as an Armored Core VI PC save"); }
    int no = 0;
    for (int slot = 0; slot <= 9 && no < cap; slot++) {
        char want[16];
        snprintf(want, sizeof want, "USER_DATA%03d", slot);
        for (int k = 0; k < ne; k++) {
            if (strcmp(ent[k].name, want)) continue;
            size_t len;
            uint8_t *f = ac6_open(ent[k].data, ent[k].len, found, &len);
            if (!f) break;
            snprintf(out[no].name, sizeof out[no].name, "userdata%04d", slot);
            out[no].data = f;
            out[no].len = len;
            no++;
            break;
        }
    }
    pc_files_free(ent, ne);
    if (!no) return fail(err, err_sz, "no files could be read from it");
    return no;
}
