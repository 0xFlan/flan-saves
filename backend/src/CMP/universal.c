/* The universal save editor: see universal.h. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "miniz_tinfl.h"
#include "universal.h"
#include "uv_hash.h"
#include "uv_es3.h"
#include "uv_lzs.h"
#include "uv_sql.h"
#include "uv_tree.h"
#include "uv_zip.h"
#include "uv_zstd.h"

enum { UF_NONE, UF_GVAS, UF_JSON, UF_XML, UF_KV, UF_MSGPACK, UF_NRBF, UF_SQLITE, UF_BPLIST, UF_GODOT, UF_GM, UF_PB };
enum { UC_GZIP = 1, UC_ZLIB, UC_B64, UC_LZ4, UC_LZS, UC_PREFIX, UC_UECHUNK, UC_XOR, UC_ZSTD, UC_HEX, UC_ES3 };

typedef struct {
    int kind;
    const uint8_t *in;
    size_t in_len;
    size_t hdr;                          /* gzip: header kept as it was */
    int line, crlf, url, trail_nl;       /* base64: line length (0 none), \r\n, url alphabet, newline at the end */
} ulayer;

typedef struct {
    const rd_file *src;
    uint8_t *data;
    size_t len;
    ulayer layers[4];
    int nl;
    uint8_t *owned[4];
    int nowned;
    int fmt;
    utree tree;
    const char *what;                    /* what the file is */
    const char *note;                    /* why it can't be edited here */
    size_t values;                       /* editable values */
    int zip1;                            /* an entry of zip (index + 1) number zip1 - 1 of the scan; 0: a file of its own */
    size_t zent;                         /* its entry in that zip */
} ufile;

/* a zip read: its entries are the scan's files first .. first + count - 1 (src: each entry's file, key "zip/name") */
typedef struct {
    uv_zip z;
    const rd_file *src;
    rd_file *vf;
    size_t first, count;
} uzip;

typedef struct {
    rd_arena a;
    ufile *f;
    size_t nf;
    uzip *zips;
    size_t nz;
    size_t zbytes;                       /* bytes of entries unpacked so far */
} uscan;

#define NODE_LIMIT 400000
/* every way a text value is stored */
#define STR_ENC(e) ((e) == UE_TEXT || (e) == UE_JSTR || (e) == UE_FSTR || (e) == UE_SOFT || (e) == UE_MPACK || (e) == UE_NRSTR || (e) == UE_SQL || (e) == UE_PAD4 || (e) == UE_REBUILD)

/* ---------------------------------------------------------------- small helpers */
static uint32_t crc32_of(const uint8_t *d, size_t n) {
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
static uint32_t adler32_of(const uint8_t *d, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) { a = (a + d[i]) % 65521u; b = (b + a) % 65521u; }
    return (b << 16) | a;
}
static uint32_t seed_of(const char *key) {
    uint32_t h = 2166136261u;
    for (const char *p = key; p && *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h;
}
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* ---------------------------------------------------------------- base64 */
static int b64v(uint8_t c, int url) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == (url ? '-' : '+')) return 62;
    if (c == (url ? '_' : '/')) return 63;
    return -1;
}

/* the whole file as base64 text: decoded, with its style; NULL if it isn't */
static uint8_t *b64_decode(const uint8_t *d, size_t n, size_t *out_n, ulayer *L) {
    if (n < 16) return NULL;
    int url = 0, plus = 0;
    size_t chars = 0, line = 0, cur = 0, pad = 0;
    int crlf = 0, first_line_set = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = d[i];
        if (c == '\r') { crlf = 1; continue; }
        if (c == '\n') { if (!first_line_set && cur) { line = cur; first_line_set = 1; } cur = 0; continue; }
        if (c == '=') { pad++; continue; }
        if (pad) return NULL;                       /* text after the padding */
        if (c == '-' || c == '_') url = 1;
        else if (c == '+' || c == '/') plus = 1;
        else if (b64v(c, 0) < 0) return NULL;
        chars++;
        cur++;
    }
    if (url && plus) return NULL;
    if (chars < 16 || pad > 2 || (chars + pad) % 4 == 1) return NULL;
    uint8_t *o = malloc(chars * 3 / 4 + 4);
    if (!o) return NULL;
    size_t w = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int v = b64v(d[i], url);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; o[w++] = (uint8_t)(acc >> bits); }
    }
    *out_n = w;
    L->line = first_line_set && line < chars ? (int)line : 0;
    L->crlf = crlf;
    L->url = url;
    L->trail_nl = n && d[n - 1] == '\n';
    return o;
}

static int b64_encode(const uint8_t *d, size_t n, const ulayer *L, int padded, uint8_t **out, size_t *out_n) {
    static const char std[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char urls[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char *al = L->url ? urls : std;
    size_t chars = (n + 2) / 3 * 4;
    size_t lines = L->line ? chars / (size_t)L->line + 2 : 2;
    uint8_t *o = malloc(chars + lines * 2 + 4);
    if (!o) return -1;
    size_t w = 0, col = 0;
    char quad[4];
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        quad[0] = al[(v >> 18) & 63];
        quad[1] = al[(v >> 12) & 63];
        quad[2] = i + 1 < n ? al[(v >> 6) & 63] : '=';
        quad[3] = i + 2 < n ? al[v & 63] : '=';
        for (int k = 0; k < 4; k++) {
            if (quad[k] == '=' && !padded) continue;
            if (L->line && col == (size_t)L->line) { if (L->crlf) o[w++] = '\r'; o[w++] = '\n'; col = 0; }
            o[w++] = (uint8_t)quad[k];
            col++;
        }
    }
    if (L->trail_nl) { if (L->crlf) o[w++] = '\r'; o[w++] = '\n'; }
    *out = o;
    *out_n = w;
    return 0;
}

/* ---------------------------------------------------------------- the files */
static int printable(const uint8_t *t, size_t n) {
    size_t bad = 0, m = n < 65536 ? n : 65536;
    for (size_t i = 0; i < m; i++) if (t[i] < 9 || (t[i] > 13 && t[i] < 32)) bad++;
    return m && bad * 100 < m;
}

static int meaningful(const uint8_t *d, size_t n) {
    if (n >= 4 && !memcmp(d, "GVAS", 4)) return 1;
    if (n > 18 && d[0] == 0x1f && d[1] == 0x8b) return 1;
    if (n > 6 && d[0] == 0x78 && ((d[0] << 8) | d[1]) % 31 == 0) return 1;
    if (printable(d, n) && (uv_looks_json(d, n) || uv_looks_xml(d, n) || uv_kv_count(d, n) >= 2)) return 1;
    /* a binary format that reads whole (Godot Variants, GameMaker ds data, protobuf) */
    rd_arena a;
    rd_arena_init(&a);
    utree t;
    memset(&t, 0, sizeof t);
    t.a = &a;
    t.limit = 100000;
    int ok = uv_read_godotvar(&t, d, n) == 0 || (memset(&t, 0, sizeof t), t.a = &a, t.limit = 100000, uv_read_gmds(&t, d, n) == 0) ||
             (memset(&t, 0, sizeof t), t.a = &a, t.limit = 100000, uv_read_pb(&t, d, n) == 0);
    rd_arena_free(&a);
    return ok;
}

/* ---------------------------------------------------------------- LZ4 frames */
static uint32_t rotl32(uint32_t x, int r) { return x << r | x >> (32 - r); }
static uint32_t xxh32(const uint8_t *p, size_t n, uint32_t seed) {
    const uint32_t P1 = 2654435761u, P2 = 2246822519u, P3 = 3266489917u, P4 = 668265263u, P5 = 374761393u;
    size_t i = 0;
    uint32_t h;
    if (n >= 16) {
        uint32_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        for (; i + 16 <= n; i += 16) {
            v1 = rotl32(v1 + rd_le32(p + i) * P2, 13) * P1;
            v2 = rotl32(v2 + rd_le32(p + i + 4) * P2, 13) * P1;
            v3 = rotl32(v3 + rd_le32(p + i + 8) * P2, 13) * P1;
            v4 = rotl32(v4 + rd_le32(p + i + 12) * P2, 13) * P1;
        }
        h = rotl32(v1, 1) + rotl32(v2, 7) + rotl32(v3, 12) + rotl32(v4, 18);
    } else h = seed + P5;
    h += (uint32_t)n;
    for (; i + 4 <= n; i += 4) h = rotl32(h + rd_le32(p + i) * P3, 17) * P4;
    for (; i < n; i++) h = rotl32(h + p[i] * P5, 11) * P1;
    h ^= h >> 15; h *= P2; h ^= h >> 13; h *= P3; h ^= h >> 16;
    return h;
}

/* one LZ4 block into out (cap); bytes written or -1 */
static long lz4_block(const uint8_t *s, size_t n, uint8_t *out, size_t cap, size_t base) {
    size_t i = 0, o = base;
    while (i < n) {
        uint8_t tok = s[i++];
        size_t lit = tok >> 4;
        if (lit == 15) { uint8_t b; do { if (i >= n) return -1; b = s[i++]; lit += b; } while (b == 255); }
        if (i + lit > n || o + lit > cap) return -1;
        memcpy(out + o, s + i, lit);
        i += lit;
        o += lit;
        if (i >= n) break;                                   /* the last sequence has no match */
        if (i + 2 > n) return -1;
        size_t off = (size_t)(s[i] | s[i + 1] << 8);
        i += 2;
        size_t ml = (size_t)(tok & 15) + 4;
        if ((tok & 15) == 15) { uint8_t b; do { if (i >= n) return -1; b = s[i++]; ml += b; } while (b == 255); }
        if (!off || off > o || o + ml > cap) return -1;
        for (size_t k = 0; k < ml; k++, o++) out[o] = out[o - off];
    }
    return (long)(o - base);
}

static uint8_t *lz4_frame_decode(const uint8_t *d, size_t n, size_t *out_n, ulayer *L) {
    uint8_t flg = d[4], bd = d[5];
    if ((flg >> 6) != 1 || (bd & 0x8F)) return NULL;
    size_t p = 6;
    if (flg & 8) p += 8;                                     /* content size */
    if (flg & 1) p += 4;                                     /* dictionary id: not supported */
    if (flg & 1) return NULL;
    if (p + 1 > n || (uint8_t)(xxh32(d + 4, p - 4, 0) >> 8) != d[p]) return NULL;
    p++;
    size_t bmax = (size_t)1 << (8 + 2 * ((bd >> 4) & 7));
    size_t cap = 1 << 20, o = 0;
    uint8_t *out = malloc(cap);
    while (out) {
        if (p + 4 > n) { free(out); return NULL; }
        uint32_t bs = rd_le32(d + p);
        p += 4;
        if (!bs) break;
        size_t sz = bs & 0x7FFFFFFFu;
        if (p + sz > n || sz > bmax) { free(out); return NULL; }
        if (o + bmax > cap) {
            if (cap > 64u * 1024 * 1024) { free(out); return NULL; }
            uint8_t *nb = realloc(out, cap * 2);
            if (!nb) { free(out); return NULL; }
            out = nb;
            cap *= 2;
        }
        if (bs & 0x80000000u) { memcpy(out + o, d + p, sz); o += sz; }
        else { long k = lz4_block(d + p, sz, out, cap, o); if (k < 0) { free(out); return NULL; } o += (size_t)k; }
        p += sz;
        if (flg & 0x10) p += 4;                              /* block checksum */
    }
    if (!out) return NULL;
    if (flg & 4) { if (p + 4 > n || rd_le32(d + p) != xxh32(out, o, 0)) { free(out); return NULL; } p += 4; }
    if (p != n) { free(out); return NULL; }                  /* more after the frame: not a plain LZ4 file */
    L->hdr = (size_t)flg | (size_t)bd << 8;
    *out_n = o;
    return out;
}

/* the frame again with stored (uncompressed) blocks, its descriptor and checksums as the original had them */
static int lz4_frame_encode(const uint8_t *c, size_t n, const ulayer *L, uint8_t **out, size_t *out_n) {
    uint8_t flg = (uint8_t)L->hdr, bd = (uint8_t)(L->hdr >> 8);
    size_t bmax = (size_t)1 << (8 + 2 * ((bd >> 4) & 7));
    size_t nb = n / bmax + 1;
    uint8_t *o = malloc(32 + n + nb * 8);
    if (!o) return -1;
    size_t p = 0;
    rd_put32(o, 0x184D2204u);
    o[4] = flg;
    o[5] = bd;
    p = 6;
    if (flg & 8) { rd_put64(o + p, (uint64_t)n); p += 8; }
    o[p] = (uint8_t)(xxh32(o + 4, p - 4, 0) >> 8);
    p++;
    for (size_t i = 0; i < n; i += bmax) {
        size_t k = n - i < bmax ? n - i : bmax;
        rd_put32(o + p, (uint32_t)k | 0x80000000u);
        p += 4;
        memcpy(o + p, c + i, k);
        p += k;
        if (flg & 0x10) { rd_put32(o + p, xxh32(c + i, k, 0)); p += 4; }
    }
    rd_put32(o + p, 0);
    p += 4;
    if (flg & 4) { rd_put32(o + p, xxh32(c, n, 0)); p += 4; }
    *out = o;
    *out_n = p;
    return 0;
}

/* ---------------------------------------------------------------- headers, Unreal chunks, XOR */
/* a format this editor reads starts at d (not a JSON / text guess: a signature) */
static int known_magic(const uint8_t *d, size_t n) {
    static const uint8_t NRBF[] = {0x00, 0x01, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    if (n >= 4 && !memcmp(d, "GVAS", 4)) return 1;
    if (n >= 16 && !memcmp(d, "SQLite format 3", 16)) return 1;
    if (n >= 8 && !memcmp(d, "bplist00", 8)) return 1;
    if (n >= sizeof NRBF && !memcmp(d, NRBF, sizeof NRBF)) return 1;
    if (n >= 4 && d[0] == 0x04 && d[1] == 0x22 && d[2] == 0x4D && d[3] == 0x18) return 1;
    if (n >= 3 && d[0] == 0x1f && d[1] == 0x8b && d[2] == 8) return 1;
    if (n >= 8 && rd_le32(d) == 0x9E2A83C1u && rd_le32(d + 4) == 0) return 1;
    if (n >= 8 && rd_le32(d) == 0xFD2FB528u) return 1;
    return 0;
}

/* zlib into a buffer of a fixed size (deflate expands at most about 1,032 times; never more than 64 MB): a stream that
 * would need more is not a save. *got: the bytes out. NULL when it doesn't inflate. */
static uint8_t *zlib_inflate(const uint8_t *d, size_t n, size_t *got) {
    size_t cap = n > 65536 ? 64u * 1024 * 1024 : n * 1040 + 4096;
    if (cap > 64u * 1024 * 1024) cap = 64u * 1024 * 1024;
    uint8_t *o = malloc(cap);
    if (!o) return NULL;
    size_t k = tinfl_decompress_mem_to_mem(o, cap, d, n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (k == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || !k) { free(o); return NULL; }
    uint8_t *small = realloc(o, k);
    *got = k;
    return small ? small : o;
}

/* a zlib stream that runs to the end of the data, with its Adler-32 right */
static int zlib_to_end(const uint8_t *d, size_t n) {
    if (n < 8 || d[0] != 0x78 || ((d[0] << 8) | d[1]) % 31) return 0;
    size_t got = 0;
    uint8_t *o = zlib_inflate(d, n, &got);
    int ok = o && got && got <= 64u * 1024 * 1024 && ((uint32_t)d[n - 4] << 24 | (uint32_t)d[n - 3] << 16 | (uint32_t)d[n - 2] << 8 | d[n - 1]) == adler32_of(o, got);
    free(o);
    return ok;
}

/* zlib of c (header 78 9C, raw deflate, Adler-32) */
static int zlib_pack(const uint8_t *c, size_t n, uint8_t **out, size_t *out_n) {
    uint8_t *z = NULL;
    size_t zn = 0;
    if (rd_deflate_raw(c, n, &z, &zn) < 0) return -1;
    uint8_t *o = malloc(zn + 6);
    if (!o) { free(z); return -1; }
    o[0] = 0x78;
    o[1] = 0x9C;
    memcpy(o + 2, z, zn);
    uint32_t ad = adler32_of(c, n);
    o[2 + zn] = (uint8_t)(ad >> 24); o[3 + zn] = (uint8_t)(ad >> 16); o[4 + zn] = (uint8_t)(ad >> 8); o[5 + zn] = (uint8_t)ad;
    free(z);
    *out = o;
    *out_n = zn + 6;
    return 0;
}

/* Unreal's compressed archive (FArchive::SerializeCompressed): units of {tag 0x9E2A83C1, chunk size, summary
 * (compressed, uncompressed), each chunk's (compressed, uncompressed)} then the zlib chunks; 64-bit fields. */
static uint8_t *ue_chunks_decode(const uint8_t *d, size_t n, size_t *out_n, ulayer *L) {
    size_t p = 0, o = 0, cap = 0;
    uint8_t *out = NULL;
    uint64_t chunk = 0;
    while (p < n) {
        if (p + 32 > n || rd_le64(d + p) != 0x9E2A83C1u) goto bad;
        uint64_t cs = rd_le64(d + p + 8), tot_u = rd_le64(d + p + 24);
        if (!cs || cs > 64u * 1024 * 1024 || tot_u > 256u * 1024 * 1024 || (chunk && cs != chunk)) goto bad;
        chunk = cs;
        uint64_t nch = (tot_u + cs - 1) / cs;
        size_t q = p + 32;
        if (q + nch * 16 > n) goto bad;
        size_t data = q + (size_t)nch * 16;
        for (uint64_t i = 0; i < nch; i++) {
            uint64_t c = rd_le64(d + q + i * 16), u = rd_le64(d + q + i * 16 + 8);
            if (data + c > n || u > cs) goto bad;
            if (o + u > cap) {
                size_t nc = cap ? cap : 1 << 20;
                while (nc < o + u) nc *= 2;
                uint8_t *nb = realloc(out, nc);
                if (!nb) goto bad;
                out = nb;
                cap = nc;
            }
            size_t got = tinfl_decompress_mem_to_mem(out + o, (size_t)u, d + data, (size_t)c, TINFL_FLAG_PARSE_ZLIB_HEADER);
            if (got != u) goto bad;
            o += got;
            data += (size_t)c;
        }
        p = data;
    }
    if (!o) goto bad;
    L->hdr = (size_t)chunk;
    *out_n = o;
    return out;
bad:
    free(out);
    return NULL;
}

static int ue_chunks_encode(const uint8_t *c, size_t n, const ulayer *L, uint8_t **out, size_t *out_n) {
    size_t cs = L->hdr ? L->hdr : 131072, nch = (n + cs - 1) / cs;
    uint8_t **z = calloc(nch + 1, sizeof *z);
    size_t *zn = calloc(nch + 1, sizeof *zn), total = 0;
    int rc = z && zn ? 0 : -1;
    for (size_t i = 0; !rc && i < nch; i++) {
        size_t k = n - i * cs < cs ? n - i * cs : cs;
        if (zlib_pack(c + i * cs, k, &z[i], &zn[i]) < 0) rc = -1;
        else total += zn[i];
    }
    uint8_t *o = rc ? NULL : malloc(32 + nch * 16 + total);
    if (!o) rc = -1;
    if (!rc) {
        rd_put64(o, 0x9E2A83C1u);
        rd_put64(o + 8, cs);
        rd_put64(o + 16, total);
        rd_put64(o + 24, n);
        size_t p = 32;
        for (size_t i = 0; i < nch; i++) { size_t k = n - i * cs < cs ? n - i * cs : cs; rd_put64(o + p, zn[i]); rd_put64(o + p + 8, k); p += 16; }
        for (size_t i = 0; i < nch; i++) { memcpy(o + p, z[i], zn[i]); p += zn[i]; }
        *out = o;
        *out_n = p;
    }
    for (size_t i = 0; z && i < nch; i++) free(z[i]);
    free(z);
    free(zn);
    return rc;
}

/* text hidden by XOR with one byte: the next key from "from" that makes its start look like a JSON or XML document (a small
 * key leaves the bytes looking like text, so that can't be ruled out first) */
static int xor_key(const uint8_t *d, size_t n, int from) {
    if (n < 16) return -1;
    for (int k = from; k < 256; k++) {
        uint8_t c0 = d[0] ^ (uint8_t)k;
        if (c0 != '{' && c0 != '[' && c0 != '<') continue;
        size_t m = n < 512 ? n : 512;
        uint8_t buf[512];
        for (size_t i = 0; i < m; i++) buf[i] = d[i] ^ (uint8_t)k;
        if (!printable(buf, m)) continue;
        return k;
    }
    return -1;
}

/* d XOR'd with key xk, only when that really reads as JSON or XML (zeros turned into text look like it); else NULL */
static uint8_t *xor_apply(const uint8_t *d, size_t n, int xk) {
    uint8_t *o = malloc(n);
    if (!o) return NULL;
    for (size_t i = 0; i < n; i++) o[i] = d[i] ^ (uint8_t)xk;
    rd_arena ta;
    rd_arena_init(&ta);
    utree tt;
    memset(&tt, 0, sizeof tt);
    tt.a = &ta;
    tt.limit = NODE_LIMIT;
    int reads = (uv_looks_json(o, n) && uv_read_json(&tt, o, n) == 0) || (uv_looks_xml(o, n) && uv_read_xml(&tt, o, n) == 0);
    rd_arena_free(&ta);
    if (!reads) { free(o); return NULL; }
    return o;
}

/* the first key that makes d JSON or XML: that key, with the text in *o (malloc'ed); -1 if none does */
static int xor_find(const uint8_t *d, size_t n, uint8_t **o) {
    for (int xk = xor_key(d, n, 1); xk > 0; xk = xor_key(d, n, xk + 1))
        if ((*o = xor_apply(d, n, xk)) != NULL) return xk;
    return -1;
}

/* the file starts like a long run of hex digits (cheap test before decoding) */
static int hex_head(const uint8_t *d, size_t n) {
    for (size_t i = 0; i < 24 && i < n; i++) if (!((d[i] >= '0' && d[i] <= '9') || (d[i] >= 'a' && d[i] <= 'f') || (d[i] >= 'A' && d[i] <= 'F'))) return 0;
    size_t e = n;
    if (d[e - 1] == '\n') e -= e > 1 && d[e - 2] == '\r' ? 2 : 1;       /* at most one line ending, after the digits */
    return e && ((d[e - 1] >= '0' && d[e - 1] <= '9') || (d[e - 1] >= 'a' && d[e - 1] <= 'f') || (d[e - 1] >= 'A' && d[e - 1] <= 'F'));
}

static void unwrap(ufile *u) {
    const uint8_t *d = u->src->data;
    size_t n = u->src->len;
    for (int depth = 0; depth < 3; depth++) {
        ulayer L;
        memset(&L, 0, sizeof L);
        L.in = d;
        L.in_len = n;
        uint8_t *o = NULL;
        size_t on = 0;
        int es3pw = 0;
        if (n > 18 && d[0] == 0x1f && d[1] == 0x8b && d[2] == 8) {
            size_t p = 10;
            uint8_t fl = d[3];
            if (fl & 4) { if (p + 2 > n) break; p += 2 + (size_t)(d[p] | d[p + 1] << 8); }
            if (fl & 8) { while (p < n && d[p]) p++; p++; }
            if (fl & 16) { while (p < n && d[p]) p++; p++; }
            if (fl & 2) p += 2;
            uint32_t isize = rd_le32(d + n - 4);
            if (p >= n - 8 || isize > 64u * 1024 * 1024) break;
            o = malloc((size_t)isize + 1);
            size_t got = o ? tinfl_decompress_mem_to_mem(o, isize, d + p, n - 8 - p, 0) : TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
            if (got != isize || crc32_of(o, got) != rd_le32(d + n - 8)) { free(o); break; }
            on = got;
            L.kind = UC_GZIP;
            L.hdr = p;
        } else if (n > 6 && d[0] == 0x78 && ((d[0] << 8) | d[1]) % 31 == 0) {
            size_t got = 0;
            o = zlib_inflate(d, n, &got);
            if (!o || !got || got > 64u * 1024 * 1024) { free(o); break; }
            uint32_t ad = n >= 4 ? (uint32_t)d[n - 4] << 24 | (uint32_t)d[n - 3] << 16 | (uint32_t)d[n - 2] << 8 | d[n - 1] : 0;
            if (ad != adler32_of(o, got)) { free(o); break; }        /* trailing data: not a plain zlib file */
            on = got;
            L.kind = UC_ZLIB;
        } else if (n >= 40 && rd_le64(d) == 0x9E2A83C1u) {
            o = ue_chunks_decode(d, n, &on, &L);
            if (!o) break;
            L.kind = UC_UECHUNK;
        } else if (n > 11 && d[0] == 0x04 && d[1] == 0x22 && d[2] == 0x4D && d[3] == 0x18) {
            o = lz4_frame_decode(d, n, &on, &L);
            if (!o) break;
            L.kind = UC_LZ4;
        } else if (n > 8 && (rd_le32(d) == 0xFD2FB528u || (rd_le32(d) & 0xFFFFFFF0u) == 0x184D2A50u)) {
            int ck = 0;
            o = uv_zstd_decode(d, n, &on, &ck);
            if (!o) break;
            L.kind = UC_ZSTD;
            L.hdr = (size_t)ck;
        } else if (n >= 24 && hex_head(d, n) && uv_gm_unhex(d, n, &o, &on, &L.line) == 0) {
            /* GameMaker's ds_map_write / ds_list_write as hex text (kept in its case, and its line ending) */
            L.kind = UC_HEX;
            L.trail_nl = d[n - 1] == '\n';
            L.crlf = L.trail_nl && n > 1 && d[n - 2] == '\r';
        } else if (printable(d, n) && !uv_looks_json(d, n) && !uv_looks_xml(d, n) &&
                   (o = uv_lzs_decode_b64(d, n, &on)) != NULL && on && uv_looks_json(o, on)) {
            /* LZString (RPG Maker MV's .rpgsave, many JavaScript game ports) */
            L.kind = UC_LZS;
        } else if (printable(d, n) && !uv_looks_json(d, n) && !uv_looks_xml(d, n)) {
            free(o);
            o = b64_decode(d, n, &on, &L);
            if (o && !meaningful(o, on)) { free(o); o = NULL; }
            if (!o) {
                /* not base64: a text a small XOR key left looking like text */
                int xk = xor_find(d, n, &o);
                if (xk < 0) break;
                on = n;
                L.kind = UC_XOR;
                L.hdr = (size_t)xk;
            } else L.kind = UC_B64;
        } else if (n >= 32 && n % 16 == 0 && !known_magic(d, n) && !printable(d, n) && (o = uv_es3_decrypt(d, n, &on, &es3pw)) != NULL) {
            /* Easy Save 3 (Unity) encrypted with the library's own password; the IV (its first 16 bytes) is kept */
            L.kind = UC_ES3;
            L.hdr = (size_t)es3pw;
        } else {
            /* a game's own header in front of a format this editor reads (kept, its length field updated) */
            size_t k = 0;
            if (!known_magic(d, n) && !uv_looks_json(d, n) && !uv_looks_xml(d, n))
                for (size_t at = 1; at < 1024 && at + 16 < n && !k; at++)
                    if (known_magic(d + at, n - at) || (d[at] == 0x78 && zlib_to_end(d + at, n - at))) k = at;
            int xk = k ? -1 : xor_find(d, n, &o);
            if (k) {
                o = malloc(n - k);
                if (!o) break;
                memcpy(o, d + k, n - k);
                on = n - k;
                L.kind = UC_PREFIX;
                L.hdr = k;
            } else if (xk > 0) {
                on = n;
                L.kind = UC_XOR;
                L.hdr = (size_t)xk;
            } else break;
        }
        u->layers[u->nl++] = L;
        u->owned[u->nowned++] = o;
        d = o;
        n = on;
    }
    u->data = (uint8_t *)d;
    u->len = n;
}

static const char *layers_text(rd_arena *a, const ufile *u) {
    if (!u->nl) return "";
    const char *s = "";
    for (int i = 0; i < u->nl; i++) {
        const char *k = u->layers[i].kind == UC_GZIP ? "gzip" : u->layers[i].kind == UC_ZLIB ? "zlib" : u->layers[i].kind == UC_LZ4 ? "LZ4" : u->layers[i].kind == UC_LZS ? "LZString" : u->layers[i].kind == UC_PREFIX ? "a header" :
                        u->layers[i].kind == UC_UECHUNK ? "Unreal compression" : u->layers[i].kind == UC_ZSTD ? "Zstandard" : u->layers[i].kind == UC_HEX ? "hex text" : u->layers[i].kind == UC_XOR ? "XOR" :
                        u->layers[i].kind == UC_ES3 ? "Easy Save encryption" : "base64";
        s = rd_printf(a, "%s%s%s", s, *s ? " + " : "", k);
    }
    return rd_printf(a, " (in %s)", s);
}

/* what a file nothing here reads is, for About This Save */
static void identify(rd_arena *a, ufile *u) {
    const uint8_t *d = u->data;
    size_t n = u->len;
    static const uint8_t NRBF[] = {0x00, 0x01, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    if (!n) { u->what = "Empty file"; return; }
    if (n >= 4 && !memcmp(d, "PK\x03\x04", 4)) { u->what = "Zip archive"; u->note = "The files in this zip couldn't be read (empty, damaged, ZIP64 or inside another zip)."; return; }
    if (n >= 16 && !memcmp(d, "SQLite format 3", 15)) { u->what = "SQLite database"; u->note = "Its tables couldn't be read (damaged, encrypted, or saved mid-write). Find a Value can still search it."; return; }
    if (n >= 8 && !memcmp(d, "bplist00", 8)) { u->what = "Binary property list"; u->note = "It couldn't be read (damaged or cut short). Find a Value can still search it."; return; }
    if (n >= sizeof NRBF && !memcmp(d, NRBF, sizeof NRBF)) { u->what = ".NET BinaryFormatter data (Unity)"; u->note = "Use Find a Value for its numbers."; return; }
    if (n >= 4 && !memcmp(d, "GDEC", 4)) { u->what = "Godot encrypted file"; u->note = "It's encrypted with the game's own key (a Godot export password), which this editor doesn't have, so it can't be read or changed."; return; }
    if (n >= 4 && d[0] == 0x28 && d[1] == 0xB5 && d[2] == 0x2F && d[3] == 0xFD) { u->what = "Zstandard-compressed data"; u->note = "It couldn't be unpacked (damaged, too big, or made with a dictionary)."; return; }
    if (n >= 4 && d[0] == 0x04 && d[1] == 0x22 && d[2] == 0x4D && d[3] == 0x18) { u->what = "LZ4-compressed data"; u->note = "It couldn't be unpacked (damaged, cut short, or too big)."; return; }
    if (n == 131072 && d[0] == 'M' && d[1] == 'C') {
        /* a PlayStation memory card image: its saves' product codes */
        const char *list = "";
        int count = 0;
        for (int i = 1; i < 16; i++) {
            const uint8_t *e = d + 0x80 * i;
            if ((e[0] & 0xF0) != 0x50 || e[0] == 0x52 || e[0] == 0x53) continue;   /* first block of a save */
            char code[24] = {0};
            memcpy(code, e + 0x0A, 20);
            for (int k = 0; k < 20; k++) if ((unsigned char)code[k] < 32 || (unsigned char)code[k] > 126) code[k] = 0;
            if (!code[0]) continue;
            if (count < 6) list = rd_printf(a, "%s%s%.12s", list, *list ? ", " : "", code + 2);
            count++;
        }
        u->what = rd_printf(a, "PlayStation memory card, %d save%s%s%s", count, count == 1 ? "" : "s", count ? ": " : "", list);
        u->note = "Memory card saves are listed, not edited.";
        return;
    }
    if (n >= 28 && !memcmp(d, "Sony PS2 Memory Card Format ", 28)) { u->what = "PlayStation 2 memory card"; u->note = "Memory card saves are listed, not edited."; return; }
    /* how random the bytes look: packed or encrypted data is close to 8 bits per byte */
    size_t hist[256] = {0}, m = n < 262144 ? n : 262144, zeros = 0;
    for (size_t i = 0; i < m; i++) { hist[d[i]]++; zeros += !d[i]; }
    double ent = 0;
    for (int i = 0; i < 256; i++) if (hist[i]) { double p = (double)hist[i] / (double)m; ent -= p * log2(p); }
    if (zeros == m) { u->what = "Empty (all zero)"; return; }
    uv_csum cs;
    char nm[48];
    int has_cs = uv_checksum_find(d, n, &cs);
    if (ent > 7.6 && m > 512) {
        u->what = has_cs ? rd_printf(a, "Encrypted or packed data with a %s", uv_checksum_name(&cs, nm, sizeof nm)) : "Encrypted or packed data";
        u->note = "The game keeps this file scrambled; Find a Value can't see inside it either.";
        return;
    }
    if (has_cs) {
        u->what = rd_printf(a, "Binary data with a %s", uv_checksum_name(&cs, nm, sizeof nm));
        u->note = "Find a Value searches it for a number you see in the game, and makes the checksum again after a change.";
        return;
    }
    u->what = "Binary data";
    u->note = "A layout only this game knows. Find a Value searches it for a number you see in the game.";
}

static size_t count_values(const unode *n, int depth) {
    if (depth > 200) return 0;
    size_t c = 0;
    if ((n->kind == UN_INT || n->kind == UN_FLOAT || n->kind == UN_BOOL || n->kind == UN_STR) && n->enc != UE_NONE && !n->readonly) c = 1;
    for (uint32_t i = 0; i < n->nkids; i++) c += count_values(n->kids[i], depth + 1);
    return c;
}

/* A writable Unreal string that holds a whole settings file (INI / key = value) or JSON: read as its own tree under
 * the string's node (an object of type "nested"), its values offered like any other and written back through the
 * string (uv_apply). The nested values' places are in the string's text (n->str). */
static void nest_texts(utree *t, unode *n, int depth) {
    if (depth > 48) return;
    for (uint32_t i = 0; i < n->nkids; i++) {
        unode *c = n->kids[i];
        if (c->kind == UN_OBJ || c->kind == UN_ARR) { nest_texts(t, c, depth + 1); continue; }
        if (c->kind != UN_STR || c->enc != UE_FSTR || c->readonly || !c->str) continue;
        size_t l = strlen(c->str);
        if (l < 24 || l > 256 * 1024) continue;
        const uint8_t *d = (const uint8_t *)c->str;
        int ascii = 1;
        for (size_t q = 0; q < l && ascii; q++) ascii = d[q] < 0x80;
        if (!ascii) continue;
        utree t2;
        memset(&t2, 0, sizeof t2);
        t2.a = t->a;
        t2.limit = t->limit > t->count ? t->limit - t->count : 0;
        int ok = 0;
        if (uv_looks_json(d, l) && (d[0] == '{' || d[0] == '[')) ok = uv_read_json(&t2, d, l) == 0;
        if (!ok && uv_kv_count(d, l) >= 3) {             /* "[Section]" starts an INI file as well as a JSON array */
            memset(&t2, 0, sizeof t2);
            t2.a = t->a;
            t2.limit = t->limit > t->count ? t->limit - t->count : 0;
            ok = uv_read_kv(&t2, d, l) == 0;
        }
        if (!ok || !t2.root || !t2.root->nkids) continue;
        c->kind = UN_OBJ;
        c->type = "nested";
        c->kids = t2.root->kids;
        c->nkids = t2.root->nkids;
        c->kcap = t2.root->kcap;
        for (uint32_t k = 0; k < c->nkids; k++) c->kids[k]->parent = c;
        t->count += t2.count;
    }
}

static void read_file(uscan *s, ufile *u) {
    unwrap(u);
    utree *t = &u->tree;
    const uint8_t *d = u->data;
    size_t n = u->len;
    int tried = 0;
#define RESET() do { t->root = NULL; t->count = 0; t->truncated = 0; t->engine = NULL; t->detail = NULL; } while (0)
    memset(t, 0, sizeof *t);
    t->a = &s->a;
    t->limit = NODE_LIMIT;
    if (n >= 4 && !memcmp(d, "GVAS", 4)) {
        tried = 1;
        if (uv_read_gvas(t, d, n) == 0) {
            u->fmt = UF_GVAS;
            u->what = t->engine ? rd_printf(&s->a, "Unreal save (%s)", t->engine) : "Unreal save";
            if (t->root) nest_texts(t, t->root, 0);
        }
        else { RESET(); u->what = "Unreal save"; u->note = "Its layout couldn't be read; Find a Value can search it."; }
    }
    if (!u->fmt && !tried && uv_looks_json(d, n)) {
        if (uv_read_json(t, d, n) == 0) { u->fmt = UF_JSON; u->what = "JSON"; }
        else if (printable(d, n) && uv_kv_count(d, n) >= 2) RESET();          /* an INI file that starts with "[Section]" */
        else { RESET(); u->what = "JSON"; u->note = "It couldn't be read: damaged, or nested deeper than this editor goes."; tried = 1; }
    }
    if (!u->fmt && !tried && uv_looks_xml(d, n)) {
        if (uv_read_xml(t, d, n) == 0) {
            u->fmt = UF_XML;
            u->what = t->root->nkids && t->root->kids[0]->type && !strcmp(t->root->kids[0]->type, "plist") ? "Property list (XML)" : "XML";
        } else RESET();
    }
    if (!u->fmt && !tried && printable(d, n) && uv_kv_count(d, n) >= 2) {
        if (uv_read_kv(t, d, n) == 0) { u->fmt = UF_KV; u->what = "Settings text (key = value)"; }
        else RESET();
    }
    if (!u->fmt && !tried && n >= 40 && !memcmp(d, "bplist00", 8)) {
        tried = 1;
        if (uv_read_bplist(t, d, n) == 0) { u->fmt = UF_BPLIST; u->what = "Property list (binary)"; }
        else { RESET(); u->what = "Binary property list"; u->note = "Its layout couldn't be read; Find a Value can search it."; }
    }
    if (!u->fmt && !tried && n >= 512 && !memcmp(d, "SQLite format 3", 16)) {
        tried = 1;
        if (uv_read_sqlite(t, d, n) == 0) { u->fmt = UF_SQLITE; u->what = "SQLite database"; }
        else { RESET(); u->what = "SQLite database"; u->note = "It couldn't be opened; Find a Value can search it."; }
    }
    if (!u->fmt && !tried && n > 18 && !memcmp(d, "\x00\x01\x00\x00\x00\xff\xff\xff\xff\x01\x00\x00\x00\x00\x00\x00\x00", 17)) {
        tried = 1;
        if (uv_read_nrbf(t, d, n) == 0) { u->fmt = UF_NRBF; u->what = t->detail ? rd_printf(&s->a, "Unity save (.NET BinaryFormatter, %s)", t->detail) : "Unity save (.NET BinaryFormatter)"; }
        else { RESET(); u->what = ".NET BinaryFormatter data (Unity)"; u->note = "Its layout couldn't be read; Find a Value can search it."; }
    }
    if (!u->fmt && !tried && n >= 12 && !printable(d, n)) {
        if (uv_read_godotvar(t, d, n) == 0) { u->fmt = UF_GODOT; u->what = rd_printf(&s->a, "Godot save (Variant data, %s)", t->engine); }
        else {
            RESET();
            if (uv_read_gmds(t, d, n) == 0) { u->fmt = UF_GM; u->what = "GameMaker data (ds_map / ds_list)"; }
            else RESET();
        }
    }
    if (!u->fmt && !tried && uv_looks_msgpack(d, n)) {
        if (uv_read_msgpack(t, d, n) == 0) { u->fmt = UF_MSGPACK; u->what = "MessagePack"; }
        else RESET();
    }
    /* last: any bytes can be parsed as protobuf some way, so only what nothing else reads */
    if (!u->fmt && !tried && n >= 8 && !u->what) {
        RESET();
        if (uv_read_pb(t, d, n) == 0) { u->fmt = UF_PB; u->what = "Protocol Buffers data (no schema: fields by number)"; }
        else RESET();
    }
    if (!u->fmt && !u->what) identify(&s->a, u);
    if ((u->fmt == UF_KV || u->fmt == UF_JSON) && t->root) uv_gm_nest(t, t->root, 0);
    if (u->fmt && t->root) {
        un_hash_all(t->root, seed_of(u->src->key));
        u->values = count_values(t->root, 0);
        if (u->nl) u->what = rd_printf(&s->a, "%s%s", u->what, layers_text(&s->a, u));
    }
#undef RESET
}

static ufile *scan_push(uscan *s, size_t *cap) {
    if (s->nf == *cap) {
        ufile *nf = realloc(s->f, *cap * 2 * sizeof *nf);
        if (!nf) return NULL;
        s->f = nf;
        *cap *= 2;
    }
    ufile *u = &s->f[s->nf++];
    memset(u, 0, sizeof *u);
    return u;
}

/* A zip as one file per entry (key "archive.zip/inner/name"): each is read like a file of its own. Entries that can't be
 * read here (encrypted, another method, damaged) are listed and stay as they are. 1 expanded, 0 not a zip this reads,
 * -1 out of memory. */
static int zip_expand(uscan *s, size_t *cap, const rd_file *src) {
    uv_zip z;
    if (uv_zip_open(&z, src->data, src->len) < 0) return 0;
    size_t cnt = 0;
    for (size_t i = 0; i < z.ne; i++) cnt += !z.e[i].dir;
    uzip *nz = cnt ? realloc(s->zips, (s->nz + 1) * sizeof *nz) : NULL;
    rd_file *vf = nz ? calloc(cnt, sizeof *vf) : NULL;
    if (!vf) { uv_zip_close(&z); return nz ? -1 : 0; }
    s->zips = nz;
    size_t zi = s->nz++;
    s->zips[zi].z = z;
    s->zips[zi].src = src;
    s->zips[zi].vf = vf;
    s->zips[zi].first = s->nf;
    s->zips[zi].count = 0;
    size_t k = 0;
    for (size_t i = 0; i < z.ne; i++) {
        const uv_zip_ent *e = &s->zips[zi].z.e[i];
        if (e->dir) continue;
        char *nm = rd_alloc(&s->a, e->name_len + 1);
        if (nm) for (size_t q = 0; q < e->name_len; q++) nm[q] = (unsigned char)e->name[q] < 32 || e->name[q] == 127 ? '_' : (char)e->name[q];
        vf[k].key = rd_printf(&s->a, "%s/%s", src->key, nm ? nm : "?");
        ufile *u = scan_push(s, cap);
        if (!u) return -1;
        u->src = &vf[k];
        u->zip1 = (int)zi + 1;
        u->zent = i;
        size_t got = 0;
        uint8_t *data = e->plain && s->zbytes + e->usize <= 256u * 1024 * 1024 ? uv_zip_extract(&s->zips[zi].z, i, &got) : NULL;
        s->zips[zi].count = ++k;
        if (data) {
            vf[k - 1].data = data;
            vf[k - 1].len = got;
            s->zbytes += got;
            read_file(s, u);
        } else {
            vf[k - 1].len = e->usize;
            u->what = e->flags & 1 ? "Encrypted zip entry" : e->plain ? "Zip entry that couldn't be unpacked" : "Zip entry with a compression this editor doesn't read";
            u->note = "It stays in the zip as it is.";
        }
    }
    return 1;
}

static void scan_free(uscan *s);

static int scan(const rd_file *files, size_t n, uscan *s) {
    memset(s, 0, sizeof *s);
    rd_arena_init(&s->a);
    size_t cap = n + 8;
    s->f = calloc(cap, sizeof *s->f);
    if (!s->f) { rd_arena_free(&s->a); return -1; }
    for (size_t i = 0; i < n; i++) {
        int zr = uv_zip_sig(files[i].data, files[i].len) ? zip_expand(s, &cap, &files[i]) : 0;
        if (zr < 0) { scan_free(s); return -1; }
        if (zr) continue;
        ufile *u = scan_push(s, &cap);
        if (!u) { scan_free(s); return -1; }
        u->src = &files[i];
        read_file(s, u);
    }
    return 0;
}

static void scan_free(uscan *s) {
    for (size_t i = 0; i < s->nf; i++) for (int k = 0; k < s->f[i].nowned; k++) free(s->f[i].owned[k]);
    for (size_t i = 0; i < s->nz; i++) {
        for (size_t k = 0; k < s->zips[i].count; k++) free(s->zips[i].vf[k].data);
        free(s->zips[i].vf);
        uv_zip_close(&s->zips[i].z);
    }
    free(s->zips);
    free(s->f);
    rd_arena_free(&s->a);
}

/* ---------------------------------------------------------------- names */
/* "bIsUnlocked_12_8A0F...": "Is Unlocked"; "m_maxHealth": "Max Health"; "ITEM_HEALTH_POTION": "Item Health Potion" */
static void humanize(const char *in, char *out, size_t cap) {
    char tmp[200];
    snprintf(tmp, sizeof tmp, "%s", in ? in : "");
    size_t l = strlen(tmp);
    /* an Unreal blueprint member's _<n>_<32 hex> suffix */
    if (l > 34) {
        char *h = tmp + l - 32;
        int hex = h[-1] == '_';
        for (int i = 0; i < 32 && hex; i++) hex = (h[i] >= '0' && h[i] <= '9') || (h[i] >= 'A' && h[i] <= 'F') || (h[i] >= 'a' && h[i] <= 'f');
        if (hex) {
            h[-1] = 0;
            char *q = strrchr(tmp, '_');
            if (q) {
                int digits = q[1] != 0;
                for (char *z = q + 1; *z && digits; z++) digits = *z >= '0' && *z <= '9';
                if (digits) *q = 0;
            }
        }
    }
    char *hash = strchr(tmp, '#');
    if (hash && hash != tmp) *hash = 0;     /* a repeated key's "#2" */
    const char *p = tmp;
    if (p[0] == 'b' && p[1] >= 'A' && p[1] <= 'Z') p++;
    if (p[0] == 'm' && p[1] == '_') p += 2;
    if (p[0] == '_') p++;
    int all_caps = 1, any_alpha = 0;
    for (const char *q = p; *q; q++) { if (*q >= 'a' && *q <= 'z') all_caps = 0; if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z')) any_alpha = 1; }
    all_caps = all_caps && any_alpha;
    size_t k = 0;
    int word_start = 1, keep_caps = 0;
    char prev = 0;
    for (; *p && k + 2 < cap; p++) {
        char c = *p;
        if (c == '_' || c == '-' || c == '.' || c == ' ' || c == '/' || c == ':') {
            if (k && out[k - 1] != ' ') out[k++] = ' ';
            word_start = 1;
            prev = ' ';
            continue;
        }
        if (word_start && all_caps) {
            /* this word, to the next separator */
            size_t wl = 0;
            int wdig = 0;
            while (p[wl] && p[wl] != '_' && p[wl] != '-' && p[wl] != '.' && p[wl] != ' ' && p[wl] != '/' && p[wl] != ':') { wdig |= p[wl] >= '0' && p[wl] <= '9'; wl++; }
            static const char *const COMMON[] = {"THE", "AND", "FOR", "OF", "TO", "IN", "ON", "AT", "BY", "OR", "A", "AN", "IS", "IT", "MY", "NO",
                                                 "UP", "OFF", "OUT", "ALL", "NEW", "OLD", "BIG", "TOP", "RED", "ONE", "TWO", "SET", "MAX", "MIN"};
            int common = 0;
            for (size_t q = 0; q < sizeof COMMON / sizeof COMMON[0] && !common; q++) common = strlen(COMMON[q]) == wl && !strncmp(p, COMMON[q], wl);
            keep_caps = !common && wl >= 2 && (wl <= 3 || (wdig && wl <= 5));
        }
        if (all_caps && c >= 'A' && c <= 'Z' && !word_start && !keep_caps) c = (char)(c + 32);
        int up = c >= 'A' && c <= 'Z', lo = c >= 'a' && c <= 'z', dig = c >= '0' && c <= '9';
        int prev_lo = prev >= 'a' && prev <= 'z', prev_dig = prev >= '0' && prev <= '9';
        int prev_alpha = (prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z');
        int next_lo = p[1] >= 'a' && p[1] <= 'z', prev_up = prev >= 'A' && prev <= 'Z';
        int prev_kept = keep_caps || (!all_caps && prev_up);    /* "G17", "MK18": the letters keep their number */
        if (all_caps && !keep_caps && k && out[k - 1] != ' ' && dig && prev_alpha) { out[k++] = ' '; word_start = 1; }
        else if (!all_caps && k && out[k - 1] != ' ' && ((up && (prev_lo || prev_dig)) || (up && prev_up && next_lo) || (dig && prev_alpha && !prev_kept) || ((up || lo) && prev_dig && !prev_kept))) {
            out[k++] = ' ';
            word_start = 1;
        }
        if (word_start && lo) c = (char)(c - 32);
        out[k++] = c;
        word_start = 0;
        prev = all_caps && !keep_caps ? (char)lower(*p) : *p;
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
    if (!k) snprintf(out, cap, "%s", in ? in : "");
    static const char *const AC[] = {"Xp", "Hp", "Mp", "Sp", "Ap", "Id", "Ui", "Npc", "Dlc", "Ai", "Fov", "Hud", "Ng", "Dps", "Ui"};
    static const char *const UP[] = {"XP", "HP", "MP", "SP", "AP", "ID", "UI", "NPC", "DLC", "AI", "FOV", "HUD", "NG", "DPS", "UI"};
    for (size_t a = 0; a < sizeof AC / sizeof AC[0]; a++) {
        size_t al = strlen(AC[a]);
        for (char *q = out; (q = strstr(q, AC[a])) != NULL; q += al) {
            int left = q == out || q[-1] == ' ', right = q[al] == 0 || q[al] == ' ' || (q[al] >= '0' && q[al] <= '9');
            if (left && right) memcpy(q, UP[a], al);
        }
    }
}

/* an asset path or enum value as a name: "/Game/Items/BP_Medkit.BP_Medkit_C" -> "Medkit", "EItem::Medkit" -> "Medkit" */
static void clean_name(const char *v, char *out, size_t cap) {
    char tmp[200];
    snprintf(tmp, sizeof tmp, "%s", v ? v : "");
    char *s = tmp;
    char *c = strstr(s, "::");
    if (c) s = c + 2;
    char *slash = strrchr(s, '/');
    if (slash && slash[1]) s = slash + 1;
    char *dot = strrchr(s, '.');
    if (dot && dot[1] && strchr(s, '_')) s = dot + 1;           /* Package.Asset_C -> Asset_C */
    else if (dot && dot[1] && !strchr(dot + 1, ' ')) s = dot + 1;
    size_t l = strlen(s);
    if (l > 2 && s[l - 2] == '_' && (s[l - 1] == 'C' || s[l - 1] == 'c')) s[l - 2] = 0;
    static const char *const PRE[] = {"BP_", "BPI_", "DA_", "PDA_", "DT_", "WBP_", "ABP_", "SM_", "SK_", "T_", "E_", "ID_", "Item_", "ITEM_", "item_",
                                      "CSK_", "CSM_", "CBP_", "CV_", "CC_", "CS_", "CT_", "CE_"};
    for (size_t i = 0; i < sizeof PRE / sizeof PRE[0]; i++) {
        size_t pl = strlen(PRE[i]);
        if (!strncmp(s, PRE[i], pl) && s[pl]) {
            int digits = 1;
            for (const char *q = s + pl; *q && digits; q++) digits = *q >= '0' && *q <= '9';
            if (!digits) s += pl;            /* "item_12" stays "Item 12" */
            break;
        }
    }
    humanize(s, out, cap);
}

static int ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) if (lower(*a++) != lower(*b++)) return 0;
    return !*a && !*b;
}

/* ---------------------------------------------------------------- game asset references */
/* "/Game/Items/Weapons/BP_Rifle.BP_Rifle_C": a folder, a name, the name's kind ("BP_"), and how it is written */
enum { AF_PKG, AF_SAME, AF_CLASS };
typedef struct {
    char dir[192];      /* "/Game/Items/Weapons/" */
    char name[96];      /* "BP_Rifle" */
    char prefix[24];    /* "BP_", "" when the name has none */
    char kind[48];      /* what it is, for looking beyond its folder: "BP_Optic_", "Scope_", "Optic" ("" none) */
    char word[32];      /* the kind as a word, for its empty slot ("Scope" -> "Null_Scope_Attachment") */
    int nothing;        /* an empty-slot placeholder ("Null_Scope_Attachment", "None") */
    int fmt;            /* AF_PKG "/Game/X/N", AF_SAME "/Game/X/N.N", AF_CLASS "/Game/X/N.N_C" */
} aref;

/* the engine's own name prefixes: they say "a blueprint", not what the thing is */
static int type_prefix(const char *p) {
    static const char *const T[] = {"BP_", "BPC_", "BPI_", "B_", "DA_", "PDA_", "DT_", "CBP_", "GA_", "GE_", "ID_", "SO_", "Item_", "Data_", "Def_"};
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) if (ieq(p, T[i])) return 1;
    return 0;
}
/* an empty slot's name starts with one of these */
static int nothing_word(const char *n) {
    static const char *const W[] = {"null", "none", "empty", "no", "nothing", "blank", "default"};
    for (size_t i = 0; i < sizeof W / sizeof W[0]; i++) {
        size_t l = strlen(W[i]);
        int eq = 1;
        for (size_t k = 0; k < l && eq; k++) eq = lower(n[k]) == W[i][k];
        if (eq && (n[l] == 0 || n[l] == '_' || (l > 2 && n[l] >= 'A' && n[l] <= 'Z'))) return (int)l;
    }
    return 0;
}

static int asset_ref(const char *v, aref *r) {
    size_t l = v ? strlen(v) : 0;
    if (l < 5 || l > 190 || v[0] != '/') return 0;
    for (const char *p = v; *p; p++) if ((unsigned char)*p <= ' ' || *p == '"' || *p == '\\' || *p == ':' || *p == '\'' || *p == '|') return 0;
    static const char *const ROOTS[] = {"/Script/", "/Engine/", "/Temp/", "/Memory/", "/Config/"};
    for (size_t i = 0; i < sizeof ROOTS / sizeof ROOTS[0]; i++) if (!strncmp(v, ROOTS[i], strlen(ROOTS[i]))) return 0;
    const char *slash = strrchr(v, '/');
    const char *second = strchr(v + 1, '/');
    if (!second || second == v + 1 || slash < second) return 0;        /* "/Root/Name" at least */
    const char *dot = strchr(slash, '.');
    size_t nl = dot ? (size_t)(dot - slash - 1) : strlen(slash + 1);
    if (!nl || nl >= sizeof r->name || (dot && strchr(dot + 1, '.'))) return 0;
    size_t dl = (size_t)(slash - v) + 1;
    if (dl >= sizeof r->dir) return 0;
    memcpy(r->name, slash + 1, nl);
    r->name[nl] = 0;
    memcpy(r->dir, v, dl);
    r->dir[dl] = 0;
    if (!dot) r->fmt = AF_PKG;
    else if (!strcmp(dot + 1, r->name)) r->fmt = AF_SAME;
    else if (!strncmp(dot + 1, r->name, nl) && !strcmp(dot + 1 + nl, "_C")) r->fmt = AF_CLASS;
    else return 0;
    r->prefix[0] = r->kind[0] = r->word[0] = 0;
    const char *us = strchr(r->name, '_');
    if (us && us > r->name && (size_t)(us - r->name) < sizeof r->prefix - 1 && us[1]) {
        memcpy(r->prefix, r->name, (size_t)(us - r->name) + 1);
        r->prefix[us - r->name + 1] = 0;
    }
    /* its kind: the first word, or the first two after an engine prefix ("BP_Optic_"), or a camel-case first word */
    const char *ks = r->name;
    if (r->prefix[0] && type_prefix(r->prefix)) ks = r->name + strlen(r->prefix);
    const char *ke = strchr(ks, '_');
    if (ke && ke > ks && ke[1]) snprintf(r->kind, sizeof r->kind, "%.*s", (int)(ke - r->name) + 1, r->name);
    else if (!r->prefix[0]) {
        const char *q = r->name + 1;
        while (*q >= 'a' && *q <= 'z') q++;
        if (q - r->name >= 3 && ((*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9'))) snprintf(r->kind, sizeof r->kind, "%.*s", (int)(q - r->name), r->name);
    }
    if (r->kind[0]) {
        size_t kl = strlen(r->kind);
        const char *w = r->kind + (r->prefix[0] && type_prefix(r->prefix) ? strlen(r->prefix) : 0);
        snprintf(r->word, sizeof r->word, "%.*s", (int)(kl - (size_t)(w - r->kind) - (r->kind[kl - 1] == '_')), w);
    }
    r->nothing = nothing_word(ks) > 0;
    return 1;
}

static int ci_starts(const char *s, const char *p) {
    for (; *p; s++, p++) if (lower(*s) != lower(*p)) return 0;
    return 1;
}

/* a package path ("/Game/X/N") written the way r is */
static int asset_text(const char *pkg, int fmt, char *out, size_t cap) {
    const char *nm = strrchr(pkg, '/');
    nm = nm ? nm + 1 : pkg;
    int k = fmt == AF_PKG ? snprintf(out, cap, "%s", pkg) : snprintf(out, cap, "%s.%s%s", pkg, nm, fmt == AF_CLASS ? "_C" : "");
    return k > 0 && (size_t)k < cap;
}

/* the first index of v (sorted) at or after key */
static size_t lower_bound(const char *const *v, size_t n, const char *key) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (strcmp(v[mid], key) < 0) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* the package paths of v in base or up to depth folders below it whose name starts with prefix, added to out */
static size_t near_assets(const char *const *v, size_t nv, const char *base, int depth, const char *prefix, const char **out,
                          size_t n, size_t cap) {
    size_t bl = strlen(base);
    for (size_t i = lower_bound(v, nv, base); i < nv && n < cap && !strncmp(v[i], base, bl); i++) {
        const char *rest = v[i] + bl;
        int d = 0;
        for (const char *p = rest; *p; p++) d += *p == '/';
        if (d > depth) continue;
        const char *nm = strrchr(v[i], '/') + 1;
        if (!*nm || (prefix[0] && !ci_starts(nm, prefix))) continue;
        int have = 0;
        for (size_t k = 0; k < n && !have; k++) have = !strcmp(out[k], v[i]);
        if (!have) out[n++] = v[i];
    }
    return n;
}

static int cmp_cstr(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

/* the folder above "/Game/A/B/" ("/Game/A/"); 0 at a root's first level, which would take in too much */
static int parent_dir(char *dir) {
    size_t l = strlen(dir);
    if (l < 2) return 0;
    size_t k = l - 1;
    while (k > 0 && dir[k - 1] != '/') k--;
    int slashes = 0;
    for (size_t i = 0; i < k; i++) slashes += dir[i] == '/';
    if (slashes < 3) return 0;
    dir[k] = 0;
    return 1;
}

#define UV_LISTS 40
#define UV_LIST_MAX 300
#define UV_LIST_OPTIONS 3000

typedef struct {
    char dir[192], prefix[24], kind[48];
    int fmt;
    int list;           /* index in lists, -1: no choice */
} achoice;

typedef struct {
    const char *const *cat;     /* the game's assets (sorted package paths) */
    size_t ncat;
    const char **own;           /* the save's own references, as package paths (sorted) */
    size_t nown;
    achoice memo[256];
    size_t nmemo;
    char ids[UV_LISTS][16];
    int nlists, noptions;
    gj_buf *out;                /* "id":[...] entries */
} alists;

/* the list of choices for a reference like r: its folder's assets of the same kind (or its folder's neighbours',
 * when that is too few), from the game's files and from the save itself; -1 when there is nothing else to pick */
static int asset_list(alists *L, const aref *r) {
    if (r->nothing) return -1;          /* an empty slot: what goes in it isn't known from its name */
    for (size_t i = 0; i < L->nmemo; i++)
        if (L->memo[i].fmt == r->fmt && !strcmp(L->memo[i].dir, r->dir) && !strcmp(L->memo[i].prefix, r->prefix) &&
            !strcmp(L->memo[i].kind, r->kind)) return L->memo[i].list;
    int list = -1;
    const char **opt = malloc(UV_LIST_MAX * sizeof *opt);
    const char **try = malloc(UV_LIST_MAX * sizeof *try);
    char base[192], best_base[192];
    snprintf(base, sizeof base, "%s", r->dir);
    snprintf(best_base, sizeof best_base, "%s", r->dir);
    int depth = 0, best_depth = 0;
    size_t n = 0;
    /* its folder: things of its kind ("BP_Optic_"), else named like it ("BP_"); then the folders beside it (and one
     * more up), only things of its kind */
    int specific = r->prefix[0] && type_prefix(r->prefix) && r->kind[0];
    for (int level = specific ? -1 : 0; opt && try && level < 3; level++) {
        const char *pre = level == 0 ? r->prefix : r->kind;
        if (level > 0 && (!pre[0] || type_prefix(pre))) break;
        if (level == 0 && n >= 3) break;
        size_t k = near_assets(L->cat, L->ncat, base, depth, pre, try, 0, UV_LIST_MAX);
        k = near_assets((const char *const *)L->own, L->nown, base, depth, pre, try, k, UV_LIST_MAX);
        /* never the other empty slots */
        size_t w = 0;
        for (size_t i = 0; i < k; i++) if (!nothing_word(strrchr(try[i], '/') + 1)) try[w++] = try[i];
        k = w;
        if (k > n) { memcpy(opt, try, k * sizeof *opt); n = k; snprintf(best_base, sizeof best_base, "%s", base); best_depth = depth; }
        if (level < 0) continue;                 /* the same folder again, named like it */
        if (n >= 3 || level == 2 || !parent_dir(base)) break;
        depth++;
    }
    snprintf(base, sizeof base, "%s", best_base);
    depth = best_depth;
    /* its empty slot in its folder ("Null_Scope_Attachment" for a "Scope_..."), offered as None */
    const char *none = NULL;
    if (opt && n >= 1 && r->word[0]) {
        size_t wl = strlen(r->word);
        for (int src = 0; src < 2 && !none; src++) {
            const char *const *v = src ? (const char *const *)L->own : L->cat;
            size_t nv = src ? L->nown : L->ncat, dl = strlen(r->dir);
            for (size_t i = lower_bound(v, nv, r->dir); i < nv && !none && !strncmp(v[i], r->dir, dl); i++) {
                const char *nm = v[i] + dl;
                if (strchr(nm, '/')) continue;
                int nw = nothing_word(nm);
                if (!nw) continue;
                const char *rest = nm + nw + (nm[nw] == '_');
                if (ci_starts(rest, r->word) && (rest[wl] == 0 || rest[wl] == '_' || (rest[wl] >= 'A' && rest[wl] <= 'Z'))) none = v[i];
            }
        }
        if (none && n < UV_LIST_MAX) opt[n++] = none;
    }
    free(try);
    if (opt && n >= 2 && L->nlists < UV_LISTS && L->noptions + (int)n <= UV_LIST_OPTIONS) {
        qsort(opt, n, sizeof *opt, cmp_cstr);
        /* the folders, as tabs when there are a few */
        const char *dirs[17];
        size_t nd = 0;
        for (size_t i = 0; i < n && nd <= 16; i++) {
            size_t dl = (size_t)(strrchr(opt[i], '/') - opt[i]);
            int have = 0;
            for (size_t k = 0; k < nd && !have; k++) have = !strncmp(dirs[k], opt[i], dl + 1) && (size_t)(strrchr(dirs[k], '/') - dirs[k]) == dl;
            if (!have) dirs[nd++] = opt[i];
        }
        int tabs = nd >= 2 && nd <= 16;
        char key[260];
        snprintf(key, sizeof key, "%s|%d|%s|%d", base, depth, r->prefix, r->fmt);
        list = L->nlists++;
        snprintf(L->ids[list], sizeof L->ids[list], "uvc.%08x", seed_of(key));
        gj_buf_printf(L->out, "%s\"%s\":[", L->out->len ? "," : "", L->ids[list]);
        typedef struct { char val[200], lab[96], fold[64]; } aopt;
        aopt *o = calloc(n, sizeof *o);
        for (size_t i = 0; o && i < n; i++) {
            if (!asset_text(opt[i], r->fmt, o[i].val, sizeof o[i].val)) continue;
            clean_name(o[i].val, o[i].lab, sizeof o[i].lab);
            if (opt[i] == none) snprintf(o[i].lab, sizeof o[i].lab, "None");
            const char *e2 = strrchr(opt[i], '/');
            const char *b2 = e2;
            while (b2 > opt[i] && b2[-1] != '/') b2--;
            char fold[96];
            snprintf(fold, sizeof fold, "%.*s", (int)(e2 - b2), b2);
            humanize(fold, o[i].fold, sizeof o[i].fold);
        }
        /* a word every name starts with ("Outfit Arctic", "Outfit Desert"): the field says it, the choices don't */
        if (o && n >= 2) {
            size_t f0 = 0;
            while (f0 < n && (!o[f0].val[0] || opt[f0] == none)) f0++;
            const char *sp = f0 < n ? strchr(o[f0].lab, ' ') : NULL;
            size_t wl = sp ? (size_t)(sp - o[f0].lab) + 1 : 0;
            int all = wl > 0;
            for (size_t i = 0; i < n && all; i++) if (o[i].val[0] && opt[i] != none) all = !strncmp(o[i].lab, o[f0].lab, wl) && o[i].lab[wl];
            for (size_t i = 0; i < n && all; i++) if (o[i].val[0] && opt[i] != none) memmove(o[i].lab, o[i].lab + wl, strlen(o[i].lab + wl) + 1);
        }
        int first = 1;
        for (size_t i = 0; o && i < n; i++) {
            if (!o[i].val[0]) continue;
            char lab[96], grp[24] = "";
            snprintf(lab, sizeof lab, "%s", o[i].lab[0] ? o[i].lab : o[i].val);
            if (tabs) snprintf(grp, sizeof grp, "%s", o[i].fold);
            else {
                /* the same name in another folder: the folder after it */
                for (size_t k = 0; k < n; k++) {
                    if (k == i || strcmp(o[k].lab, o[i].lab)) continue;
                    size_t ll = strlen(lab);
                    snprintf(lab + ll, sizeof lab - ll, " (%s)", o[i].fold);
                    break;
                }
            }
            if (strlen(lab) > 47) { size_t c = 44; while (c > 0 && ((unsigned char)lab[c] & 0xC0) == 0x80) c--; memcpy(lab + c, "...", 4); }
            gj_buf_printf(L->out, "%s{\"value\":\"", first ? "" : ",");
            first = 0;
            gj_buf_esc(L->out, o[i].val);
            gj_buf_puts(L->out, "\",\"label\":\"");
            gj_buf_esc(L->out, lab);
            if (grp[0]) { gj_buf_puts(L->out, "\",\"group\":\""); gj_buf_esc(L->out, grp); }
            gj_buf_puts(L->out, "\"}");
            L->noptions++;
        }
        free(o);
        gj_buf_puts(L->out, "]");
    }
    free(opt);
    if (L->nmemo < sizeof L->memo / sizeof L->memo[0]) {
        achoice *m = &L->memo[L->nmemo++];
        snprintf(m->dir, sizeof m->dir, "%s", r->dir);
        snprintf(m->prefix, sizeof m->prefix, "%s", r->prefix);
        snprintf(m->kind, sizeof m->kind, "%s", r->kind);
        m->fmt = r->fmt;
        m->list = list;
    }
    return list;
}

/* every game reference in the tree, as a package path, into own (arena strings) */
static void collect_refs(rd_arena *a, const unode *n, const char ***own, size_t *nown, size_t *cap, int depth) {
    if (depth > 64 || *nown >= 20000) return;
    aref r;
    if (n->kind == UN_STR && n->str && asset_ref(n->str, &r)) {
        if (*nown == *cap) {
            size_t c2 = *cap ? *cap * 2 : 256;
            const char **nv = realloc(*own, c2 * sizeof *nv);
            if (!nv) return;
            *own = nv;
            *cap = c2;
        }
        const char *pk = rd_printf(a, "%s%s", r.dir, r.name);
        if (pk) (*own)[(*nown)++] = pk;
    }
    for (uint32_t i = 0; i < n->nkids; i++) collect_refs(a, n->kids[i], own, nown, cap, depth + 1);
}

/* the key without Unreal's suffix, lower case, letters and digits only */
static void key_word(const char *key, char *out, size_t cap) {
    char h[128];
    humanize(key, h, sizeof h);
    size_t k = 0;
    for (const char *p = h; *p && k + 1 < cap; p++) if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) out[k++] = (char)lower(*p);
    out[k] = 0;
}

static int name_like(const char *key) {
    static const char *const N[] = {"name", "displayname", "itemname", "itemid", "item", "id", "type", "key", "title", "class", "classname",
                                    "tag", "asset", "ref", "definition", "def", "template", "archetype", "rowname", "character", "weapon",
                                    "perk", "skill", "quest", "mission", "level", "map", "itemtype", "weaponid", "characterid", "uid",
                                    "identifier", "label", "nickname", "skin", "outfit", "costume", "vehicle", "object", "data",
                                    "firstname", "lastname", "fullname", "playername", "charactername", "callsign", "codename",
                                    "itemclass", "itemdef", "itemdefinition", "weaponclass", "assetname", "assetpath", "displaytext"};
    char w[64];
    key_word(key, w, sizeof w);
    for (size_t i = 0; i < sizeof N / sizeof N[0]; i++) if (!strcmp(w, N[i])) return (int)(sizeof N / sizeof N[0] - i) + 10;
    size_t l = strlen(w);
    if (l > 4 && !strcmp(w + l - 4, "name")) return 8;          /* CharName, UnitName */
    if (l > 2 && !strcmp(w + l - 2, "id")) return 2;
    return 0;
}

/* a container element's own name: its name-like text child, or (in a map) its key */
static int elem_name(const unode *e, char *out, size_t cap) {
    if (!e) return 0;
    if (e->parent && e->parent->type && !strcmp(e->parent->type, "MapProperty") && e->key) { clean_name(e->key, out, cap); return 1; }
    const unode *best = NULL;
    int bs = 0;
    for (uint32_t i = 0; i < e->nkids; i++) {
        const unode *c = e->kids[i];
        if (c->kind != UN_STR || !c->str || !c->str[0] || strlen(c->str) > 120 || !c->key) continue;
        int s = name_like(c->key);
        if (s > bs) { bs = s; best = c; }
    }
    if (!best) {
        /* one level down (an object saved inside its element) */
        for (uint32_t i = 0; i < e->nkids && !best; i++) {
            const unode *k1 = e->kids[i];
            if (k1->kind != UN_OBJ) continue;
            for (uint32_t j = 0; j < k1->nkids; j++) {
                const unode *c = k1->kids[j];
                if (c->kind != UN_STR || !c->str || !c->str[0] || strlen(c->str) > 120 || !c->key) continue;
                int sc = name_like(c->key);
                if (sc > bs) { bs = sc; best = c; }
            }
        }
        /* a first and a last name */
        if (best) {
            const unode *par = best->parent, *fn = NULL, *ln = NULL;
            for (uint32_t j = 0; j < par->nkids; j++) {
                if (ieq(par->kids[j]->key, "FirstName") && par->kids[j]->str) fn = par->kids[j];
                if (ieq(par->kids[j]->key, "LastName") && par->kids[j]->str) ln = par->kids[j];
            }
            if (fn && ln && fn->str[0] && ln->str[0]) { snprintf(out, cap, "%s %s", fn->str, ln->str); return 1; }
        }
    }
    if (!best) {
        /* a map entry {Key, Value} */
        for (uint32_t i = 0; i < e->nkids; i++) {
            const unode *c = e->kids[i];
            if (c->key && !strcmp(c->key, "Key")) {
                if (c->kind == UN_STR && c->str) { clean_name(c->str, out, cap); return 1; }
                if (c->kind == UN_INT) { snprintf(out, cap, "%lld", c->inum); return 1; }
            }
        }
        return 0;
    }
    clean_name(best->str, out, cap);
    return out[0] != 0;
}

/* a node's label in the browser */
static void node_label(const unode *n, char *out, size_t cap) {
    if (n->key) {
        if (n->parent && n->parent->type && !strcmp(n->parent->type, "MapProperty")) clean_name(n->key, out, cap);
        else humanize(n->key, out, cap);
        if (n->index >= 0) { size_t l = strlen(out); snprintf(out + l, cap - l, " %d", n->index + 1); }
        return;
    }
    char nm[96];
    if ((n->kind == UN_OBJ) && elem_name(n, nm, sizeof nm)) { snprintf(out, cap, "%d \xc2\xb7 %s", n->index + 1, nm); return; }
    snprintf(out, cap, "%d", n->index + 1);
}

static int generic_key(const char *key) {
    static const char *const G[] = {"value", "val", "v", "data", "amount", "count", "quantity", "qty", "num", "number", "stack",
                                    "stackcount", "stacksize", "current", "cur", "level", "lvl", "x"};
    char w[64];
    key_word(key, w, sizeof w);
    for (size_t i = 0; i < sizeof G / sizeof G[0]; i++) if (!strcmp(w, G[i])) return i < 2 ? 2 : 1;   /* 2: the parent names it */
    return 0;
}

/* ---------------------------------------------------------------- what a value is */
enum { C_SUGG, C_MONEY, C_CHAR, C_INV, C_PROG, C_STATS, C_WORLD, C_SET, C_OTHER, C_ADV, C_N };
static const char *const CAT_NAME[C_N] = {"Suggested", "Money", "Character", "Inventory", "Progress", "Stats", "World", "Settings", "Other", "Advanced"};

typedef struct { const char *w; unsigned char cat, score, exact; } kw_t;
static const kw_t KW[] = {
    {"money", C_MONEY, 10, 0}, {"gold", C_MONEY, 10, 0}, {"cash", C_MONEY, 10, 0}, {"coin", C_MONEY, 9, 0}, {"credit", C_MONEY, 9, 0},
    {"currency", C_MONEY, 9, 0}, {"currencies", C_MONEY, 9, 0}, {"dollar", C_MONEY, 9, 0}, {"funds", C_MONEY, 9, 0}, {"bank", C_MONEY, 6, 0},
    {"wallet", C_MONEY, 8, 0}, {"gem", C_MONEY, 8, 0}, {"diamond", C_MONEY, 7, 0}, {"souls", C_MONEY, 8, 0}, {"bucks", C_MONEY, 8, 0},
    {"silver", C_MONEY, 6, 0}, {"copper", C_MONEY, 5, 0}, {"premium", C_MONEY, 6, 0}, {"crown", C_MONEY, 6, 0}, {"zenny", C_MONEY, 9, 0},
    {"gil", C_MONEY, 9, 1}, {"rupee", C_MONEY, 9, 0}, {"bells", C_MONEY, 8, 1}, {"caps", C_MONEY, 6, 1}, {"token", C_MONEY, 6, 0},
    {"ticket", C_MONEY, 5, 0}, {"balance", C_MONEY, 6, 0}, {"scrap", C_MONEY, 6, 0}, {"crystal", C_MONEY, 6, 0}, {"shard", C_MONEY, 5, 0},
    {"experience", C_CHAR, 8, 0}, {"xp", C_CHAR, 8, 1}, {"exp", C_CHAR, 7, 1}, {"level", C_CHAR, 7, 0}, {"lvl", C_CHAR, 7, 0},
    {"skillpoint", C_CHAR, 9, 0}, {"perkpoint", C_CHAR, 9, 0}, {"attributepoint", C_CHAR, 9, 0}, {"skill", C_CHAR, 5, 0},
    {"perk", C_CHAR, 5, 0}, {"talent", C_CHAR, 5, 0}, {"ability", C_CHAR, 5, 1}, {"abilities", C_CHAR, 5, 1}, {"health", C_CHAR, 6, 0}, {"hp", C_CHAR, 6, 1},
    {"maxhp", C_CHAR, 6, 0}, {"stamina", C_CHAR, 5, 0}, {"mana", C_CHAR, 5, 0}, {"mp", C_CHAR, 5, 1}, {"sp", C_CHAR, 4, 1},
    {"energy", C_CHAR, 4, 0}, {"strength", C_CHAR, 5, 0}, {"str", C_CHAR, 4, 1}, {"dexterity", C_CHAR, 5, 0}, {"dex", C_CHAR, 4, 1},
    {"agility", C_CHAR, 5, 0}, {"intelligence", C_CHAR, 5, 0}, {"wisdom", C_CHAR, 5, 0}, {"vitality", C_CHAR, 5, 0},
    {"endurance", C_CHAR, 5, 0}, {"luck", C_CHAR, 5, 0}, {"charisma", C_CHAR, 5, 0}, {"attack", C_CHAR, 4, 0}, {"defense", C_CHAR, 4, 0},
    {"defence", C_CHAR, 4, 0}, {"armor", C_CHAR, 4, 0}, {"armour", C_CHAR, 4, 0}, {"attribute", C_CHAR, 4, 0}, {"rank", C_CHAR, 5, 0},
    {"prestige", C_CHAR, 6, 0}, {"karma", C_CHAR, 5, 0}, {"reputation", C_CHAR, 5, 0}, {"hunger", C_CHAR, 4, 0}, {"thirst", C_CHAR, 4, 0},
    {"sanity", C_CHAR, 4, 0}, {"oxygen", C_CHAR, 3, 0}, {"character", C_CHAR, 3, 0}, {"player", C_CHAR, 2, 0}, {"hero", C_CHAR, 2, 0},
    {"lives", C_CHAR, 6, 0}, {"outfit", C_CHAR, 3, 0}, {"wardrobe", C_CHAR, 3, 0}, {"costume", C_CHAR, 3, 0}, {"cosmetic", C_CHAR, 3, 0},
    {"appearance", C_CHAR, 3, 0}, {"hairstyle", C_CHAR, 3, 0}, {"voice", C_CHAR, 2, 0}, {"companion", C_CHAR, 2, 0}, {"pet", C_CHAR, 2, 1},
    {"inventory", C_INV, 5, 0}, {"item", C_INV, 4, 0}, {"bag", C_INV, 4, 0}, {"backpack", C_INV, 4, 0}, {"stash", C_INV, 4, 0},
    {"storage", C_INV, 3, 0}, {"chest", C_INV, 3, 0}, {"ammo", C_INV, 6, 0}, {"ammunition", C_INV, 6, 0}, {"magazine", C_INV, 4, 0},
    {"weapon", C_INV, 4, 0}, {"gear", C_INV, 3, 0}, {"equipment", C_INV, 3, 0}, {"equip", C_INV, 3, 0}, {"consumable", C_INV, 5, 0},
    {"material", C_INV, 5, 0}, {"resource", C_INV, 5, 0}, {"crafting", C_INV, 4, 0}, {"ingredient", C_INV, 4, 0}, {"loot", C_INV, 4, 0},
    {"potion", C_INV, 5, 0}, {"booster", C_INV, 4, 0}, {"loadout", C_INV, 4, 0}, {"sidearm", C_INV, 4, 0}, {"vehicle", C_INV, 2, 0}, {"attachment", C_INV, 3, 0}, {"quantity", C_INV, 3, 0}, {"qty", C_INV, 3, 0}, {"stack", C_INV, 3, 0}, {"wood", C_INV, 4, 0},
    {"stone", C_INV, 4, 0}, {"iron", C_INV, 4, 1}, {"ore", C_INV, 4, 1}, {"food", C_INV, 3, 0}, {"herb", C_INV, 3, 0},
    {"quest", C_PROG, 3, 0}, {"mission", C_PROG, 3, 0}, {"objective", C_PROG, 3, 0}, {"chapter", C_PROG, 3, 0}, {"story", C_PROG, 3, 0},
    {"progress", C_PROG, 3, 0}, {"complete", C_PROG, 3, 0}, {"unlock", C_PROG, 3, 0}, {"achievement", C_PROG, 3, 0},
    {"trophy", C_PROG, 3, 0}, {"trophies", C_PROG, 3, 0}, {"discover", C_PROG, 3, 0}, {"found", C_PROG, 2, 0}, {"collect", C_PROG, 3, 0},
    {"checkpoint", C_PROG, 2, 0}, {"tutorial", C_PROG, 2, 0}, {"seen", C_PROG, 2, 0}, {"visited", C_PROG, 2, 0}, {"cleared", C_PROG, 2, 0},
    {"defeated", C_PROG, 2, 0}, {"boss", C_PROG, 2, 0}, {"flag", C_PROG, 2, 0}, {"milestone", C_PROG, 2, 0}, {"task", C_PROG, 2, 0},
    {"challenge", C_PROG, 2, 0}, {"stage", C_PROG, 2, 0}, {"episode", C_PROG, 2, 0}, {"ending", C_PROG, 2, 0}, {"journal", C_PROG, 2, 0},
    {"codex", C_PROG, 2, 0}, {"bestiary", C_PROG, 2, 0}, {"owned", C_PROG, 2, 0}, {"purchased", C_PROG, 2, 0}, {"learned", C_PROG, 2, 0},
    {"kill", C_STATS, 3, 0}, {"death", C_STATS, 3, 0}, {"playtime", C_STATS, 4, 0}, {"timeplayed", C_STATS, 4, 0}, {"totaltime", C_STATS, 3, 0},
    {"distance", C_STATS, 3, 0}, {"total", C_STATS, 2, 0}, {"times", C_STATS, 2, 0}, {"statistic", C_STATS, 3, 0}, {"record", C_STATS, 2, 0},
    {"best", C_STATS, 2, 0}, {"highscore", C_STATS, 4, 0}, {"score", C_STATS, 4, 0}, {"shots", C_STATS, 2, 0}, {"hits", C_STATS, 2, 0},
    {"wins", C_STATS, 2, 0}, {"losses", C_STATS, 2, 0}, {"played", C_STATS, 2, 0}, {"headshot", C_STATS, 2, 0}, {"accuracy", C_STATS, 2, 0},
    {"stars", C_STATS, 4, 0}, {"stats", C_STATS, 3, 0}, {"levelstat", C_STATS, 9, 0}, {"rating", C_STATS, 3, 0}, {"counter", C_STATS, 2, 0}, {"arrest", C_STATS, 2, 0}, {"rescue", C_STATS, 2, 0},
    {"time", C_WORLD, 2, 0}, {"day", C_WORLD, 2, 0}, {"hour", C_WORLD, 2, 0}, {"minute", C_WORLD, 1, 0}, {"weather", C_WORLD, 2, 0},
    {"season", C_WORLD, 2, 0}, {"world", C_WORLD, 2, 0}, {"location", C_WORLD, 2, 0}, {"position", C_WORLD, 2, 0}, {"pos", C_WORLD, 1, 1},
    {"rotation", C_WORLD, 1, 0}, {"map", C_WORLD, 1, 1}, {"zone", C_WORLD, 1, 0}, {"region", C_WORLD, 1, 0}, {"npc", C_WORLD, 2, 0},
    {"faction", C_WORLD, 2, 0}, {"relationship", C_WORLD, 2, 0}, {"affinity", C_WORLD, 2, 0}, {"friendship", C_WORLD, 2, 0},
    {"transform", C_WORLD, 1, 0}, {"translation", C_WORLD, 1, 0},
    {"volume", C_SET, 4, 0}, {"sensitivity", C_SET, 4, 0}, {"brightness", C_SET, 4, 0}, {"gamma", C_SET, 4, 0}, {"contrast", C_SET, 3, 0},
    {"subtitle", C_SET, 4, 0}, {"language", C_SET, 4, 0}, {"invert", C_SET, 4, 0}, {"vibration", C_SET, 4, 0}, {"rumble", C_SET, 4, 0},
    {"fov", C_SET, 4, 1}, {"fieldofview", C_SET, 4, 0}, {"audio", C_SET, 3, 0}, {"sound", C_SET, 3, 0}, {"music", C_SET, 3, 0},
    {"sfx", C_SET, 3, 0}, {"graphics", C_SET, 3, 0}, {"resolution", C_SET, 3, 0}, {"vsync", C_SET, 3, 0},
    {"framerate", C_SET, 3, 0}, {"motionblur", C_SET, 3, 0}, {"aimassist", C_SET, 3, 0}, {"hud", C_SET, 3, 1}, {"crosshair", C_SET, 3, 0},
    {"colorblind", C_SET, 3, 0}, {"accessibility", C_SET, 3, 0}, {"difficulty", C_SET, 3, 0}, {"control", C_SET, 2, 0},
    {"keybind", C_SET, 3, 0}, {"deadzone", C_SET, 3, 0}, {"setting", C_SET, 3, 0}, {"option", C_SET, 3, 0}, {"config", C_SET, 3, 0},
    {"preference", C_SET, 3, 0}, {"camera", C_SET, 2, 0},
};
static const char *const ADV_EXACT[] = {"version", "ver", "guid", "uuid", "hash", "crc", "checksum", "seed", "timestamp", "ticks", "epoch",
                                        "magic", "revision", "build", "id", "uid", "uniqueid", "sessionid", "saveid", "slotid", "offset",
                                        "pointer", "handle", "format", "savegameversion", "saveversion", "gameversion", "buildversion",
                                        "datatype", "netid", "date", "datetime", "created", "modified", "lastsaved", "savedate", "savetime",
                                        "index", "idx", "serial", "serialnumber", "key"};

static int is_adv(const char *key) {
    char w[64];
    key_word(key, w, sizeof w);
    for (size_t i = 0; i < sizeof ADV_EXACT / sizeof ADV_EXACT[0]; i++) if (!strcmp(w, ADV_EXACT[i])) return 1;
    size_t l = strlen(w);
    if (l > 4 && (!strcmp(w + l - 4, "guid") || !strcmp(w + l - 4, "hash"))) return 1;
    if (l > 7 && !strcmp(w + l - 7, "version")) return 1;
    if (l > 5 && !strcmp(w + l - 5, "ticks")) return 1;
    if (l > 9 && !strcmp(w + l - 9, "timestamp")) return 1;
    if (l > 2 && !strcmp(w + l - 2, "id") && l < 16 && !strstr(w, "paid") && !strstr(w, "void") && !strstr(w, "squid")) return 1;
    return 0;
}

/* keyword matches of one name into per-category weights */
static void kw_match(const char *key, int weight, int *cat_w, int *score) {
    char w[96];
    key_word(key, w, sizeof w);
    if (!w[0]) return;
    char words[200];
    humanize(key, words, sizeof words);
    for (char *p = words; *p; p++) *p = (char)lower(*p);
    for (size_t i = 0; i < sizeof KW / sizeof KW[0]; i++) {
        int hit;
        if (KW[i].exact) {
            /* a whole word */
            size_t kl = strlen(KW[i].w);
            hit = 0;
            for (char *q = words; (q = strstr(q, KW[i].w)) != NULL; q += kl)
                if ((q == words || q[-1] == ' ') && (q[kl] == 0 || q[kl] == ' ' || (q[kl] >= '0' && q[kl] <= '9'))) { hit = 1; break; }
        } else {
            /* a word that starts with it ("Coins"), or a long keyword inside a word ("goldamount") */
            size_t kl = strlen(KW[i].w);
            hit = 0;
            for (char *q = words; *q && !hit; ) {
                char *e = q;
                while (*e && *e != ' ') e++;
                size_t wl = (size_t)(e - q);
                if (wl >= kl && !strncmp(q, KW[i].w, kl)) hit = 1;
                else if (kl >= 5 && wl > kl) {
                    for (char *z = q; z + kl <= e && !hit; z++) hit = !strncmp(z, KW[i].w, kl);
                }
                q = *e ? e + 1 : e;
            }
        }
        if (!hit) continue;
        cat_w[KW[i].cat] += weight * KW[i].score;
        if (score && KW[i].score * weight > *score) *score = KW[i].score * weight;
    }
}

/* ---------------------------------------------------------------- the friendly view */
typedef struct {
    unode *n;
    int file;
    char label[64];
    char desc[128];
    int cat, score, intbool, order;
    int asset;          /* a game reference: offered as a choice of the game's assets (list), or not at all */
    char list[16];
} ucand;

/* Tag-like texts ("Progression.State.Completed", "Plotline.Main.ch_000_prologue.cp070"): each text under the same key
 * with the same prefix (up to its last dot) is one group; a text whose group holds two or more different values is a
 * choice of them. The values come from the save itself, so a choice is always something the game wrote. */
#define UV_TAG_GROUPS 128
#define UV_TAG_VALUES 32
typedef struct {
    uint32_t key_h;
    char prefix[128];
    const char *vals[UV_TAG_VALUES];
    int nv, used, prog, over;   /* over: more values than fit, so the choices would miss some: not offered */
    char id[16];
} utag;
typedef struct { utag g[UV_TAG_GROUPS]; int n; } utags;

/* "A.B.C": two or more parts of letters, digits and _; the length of the prefix (to the last dot) */
static int tag_text(const char *s, size_t *plen) {
    size_t l = s ? strlen(s) : 0, parts = 1, last = 0;
    if (l < 3 || l > 200 || s[0] == '.' || s[l - 1] == '.') return 0;
    for (size_t i = 0; i < l; i++) {
        char c = s[i];
        if (c == '.') { if (s[i + 1] == '.') return 0; parts++; last = i; continue; }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return 0;
    }
    if (parts < 2) return 0;
    if (plen) *plen = last;
    return 1;
}
/* a text that names something for the game, not for a person: a tag, an ALL_CAPS_ID, "None" */
static int ident_text(const char *s) {
    if (!s || !s[0]) return 0;
    if (!strcmp(s, "None") || tag_text(s, NULL)) return 1;
    int under = 0;
    for (const char *c = s; *c; c++) {
        if (*c == '_') under = 1;
        else if (!((*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9'))) return 0;
    }
    return under;
}
/* inside the key of a map entry: changing it would make another entry, or a second one of the same */
static int in_map_key(const unode *n) {
    for (int up = 0; n && up < 4; up++, n = n->parent)
        if (n->key && !strcmp(n->key, "Key") && n->parent && n->parent->parent && n->parent->parent->type &&
            !strcmp(n->parent->parent->type, "MapProperty")) return 1;
    return 0;
}
/* inside one of a list's items (a map's entries don't count): a list of tags, or a list of rules that hold tags */
static int in_list(const unode *n) {
    for (int up = 0; n && up < 64; up++, n = n->parent)
        if (n->index >= 0 && !(n->parent && n->parent->type && !strcmp(n->parent->type, "MapProperty"))) return 1;
    return 0;
}
/* the name half of a {Name, Value} pair (a setting saved by its name): the game looks the setting up by it */
static int setting_key(const unode *n) {
    if (!n->str || strchr(n->str, ' ') || !n->parent) return 0;
    for (uint32_t i = 0; i < n->parent->nkids; i++) {
        const unode *k = n->parent->kids[i];
        const char *kk = k->key ? k->key : "";
        if (kk[0] == 'b' && kk[1] >= 'A' && kk[1] <= 'Z') kk++;     /* bValue: a true/false one */
        if (k != n && (ieq(kk, "Value") || ieq(kk, "Val"))) return 1;
    }
    return 0;
}
static uint32_t tag_key_hash(const unode *n) {
    uint32_t h = 2166136261u;
    for (const char *c = n->key ? n->key : ""; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    return h;
}
static utag *tag_group(utags *T, const unode *n, int add) {
    size_t pl = 0;
    if (!T || n->kind != UN_STR || !n->str || !tag_text(n->str, &pl) || pl >= sizeof T->g[0].prefix) return NULL;
    uint32_t kh = tag_key_hash(n);
    for (int i = 0; i < T->n; i++)
        if (T->g[i].key_h == kh && strlen(T->g[i].prefix) == pl && !strncmp(T->g[i].prefix, n->str, pl)) return &T->g[i];
    if (!add || T->n >= UV_TAG_GROUPS) return NULL;
    utag *g = &T->g[T->n++];
    memset(g, 0, sizeof *g);
    g->key_h = kh;
    memcpy(g->prefix, n->str, pl);
    g->prefix[pl] = 0;
    return g;
}
static void collect_tags(utags *T, const unode *n, int depth) {
    if (depth > 64) return;
    for (uint32_t i = 0; i < n->nkids; i++) {
        const unode *c = n->kids[i];
        if (c->kind == UN_OBJ || c->kind == UN_ARR) { collect_tags(T, c, depth + 1); continue; }
        utag *g = tag_group(T, c, 1);
        if (!g) continue;
        int have = 0;
        for (int k = 0; k < g->nv && !have; k++) have = !strcmp(g->vals[k], c->str);
        if (!have && g->nv < UV_TAG_VALUES) g->vals[g->nv++] = c->str;
        else if (!have) g->over = 1;
    }
}
/* the choices of a group: "Completed", "Unlocked" (the part after the prefix, read as words) */
static void tag_list_json(gj_buf *o, utag *g) {
    gj_buf_printf(o, "%s\"%s\":[", o->len ? "," : "", g->id);
    size_t pl = strlen(g->prefix);
    const char *v[UV_TAG_VALUES];
    for (int i = 0; i < g->nv; i++) v[i] = g->vals[i];
    for (int i = 1; i < g->nv; i++)
        for (int j = i; j > 0 && strcmp(v[j], v[j - 1]) < 0; j--) { const char *t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
    for (int i = 0; i < g->nv; i++) {
        char lab[96];
        humanize(v[i] + pl + 1, lab, sizeof lab);
        gj_buf_printf(o, "%s{\"value\":\"", i ? "," : "");
        gj_buf_esc(o, v[i]);
        gj_buf_puts(o, "\",\"label\":\"");
        gj_buf_esc(o, lab[0] ? lab : v[i] + pl + 1);
        gj_buf_puts(o, "\"}");
    }
    gj_buf_puts(o, "]");
}

typedef struct {
    ucand *v;
    size_t n, cap;
    int order;
    int assets;         /* game references become choices */
    utags *tags;        /* tag-like texts become choices of the save's own tags */
} ucands;

static int flag_like(const char *key) {
    char w[64];
    key_word(key, w, sizeof w);
    static const char *const P[] = {"is", "has", "can", "should", "was", "did", "enable", "unlock", "complet", "own", "purchas",
                                    "discover", "found", "seen", "visit", "learn", "collect", "active", "show", "use"};
    if (key && key[0] == 'b' && key[1] >= 'A' && key[1] <= 'Z') return 1;
    if (strstr(w, "times") || strstr(w, "count") || strstr(w, "num") || strstr(w, "total") || strstr(w, "amount")) return 0;
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) if (!strncmp(w, P[i], strlen(P[i]))) return 1;
    return strstr(w, "unlocked") || strstr(w, "completed") || strstr(w, "enabled") || strstr(w, "owned");
}

/* the path a person reads: "Inventory › 3 › Count" */
static void path_text(const unode *n, char *out, size_t cap) {
    const unode *chain[24];
    int k = 0;
    for (const unode *p = n; p && p->parent && k < 24; p = p->parent) chain[k++] = p;
    out[0] = 0;
    size_t w = 0;
    for (int i = k - 1; i >= 0 && w + 8 < cap; i--) {
        if (chain[i]->type && (!strcmp(chain[i]->type, "plist") || !strcmp(chain[i]->type, "dict")) && chain[i]->kind == UN_OBJ && i > 0) continue;
        char l[80];
        node_label(chain[i], l, sizeof l);
        w += (size_t)snprintf(out + w, cap - w, "%s%s", w ? " \xe2\x80\xba " : "", l);
        if (w >= cap) w = cap - 1;
    }
}

static int is_element(const unode *e) {
    return (e->index >= 0 && (!e->key || e->kind == UN_OBJ)) || (e->parent && e->parent->type && !strcmp(e->parent->type, "MapProperty"));
}

static void label_of(const unode *n, char *out, size_t cap) {
    char base[96];
    /* a tag's name ({TagName} in a GameplayTag struct): named by what holds it, the map entry's key or the struct */
    if (n->key && ieq(n->key, "TagName") && n->parent && n->parent->key) {
        const unode *p = n->parent;
        if ((ieq(p->key, "Value") && p->parent && is_element(p->parent) && elem_name(p->parent, out, cap)) ||
            (!is_element(p) && !ieq(p->key, "Value") && !ieq(p->key, "Key") && (node_label(p, out, cap), out[0]))) {
            size_t l = strlen(out);
            if (l > 60) { size_t c = 57; while (c > 0 && ((unsigned char)out[c] & 0xC0) == 0x80) c--; memcpy(out + c, "...", 4); }
            return;
        }
    }
    const unode *named = n;
    int g = n->key ? generic_key(n->key) : 0;
    if (!n->key || g == 2) {
        /* an array element or a "value": named by what holds it */
        named = n->parent;
        while (named && !named->key && named->parent && named->parent->parent && named->index < 0) named = named->parent;
    }
    if (named && named != n && is_element(named) && elem_name(named, base, sizeof base)) { /* the element's own name */ }
    else if (named && named->key) node_label(named, base, sizeof base);
    else if (named) snprintf(base, sizeof base, "%d", named->index + 1);
    else snprintf(base, sizeof base, "Value");
    if (!n->key && named == n->parent && n->index >= 0) {
        size_t l = strlen(base);
        snprintf(base + l, sizeof base - l, " %d", n->index + 1);
    }
    /* the element it belongs to (an inventory entry, a character) */
    char ctx[96] = "";
    const unode *e = n->parent;
    for (int up = 0; e && up < 3; up++, e = e->parent) {
        if (e == named) continue;
        if (!is_element(e)) continue;
        if (!elem_name(e, ctx, sizeof ctx)) {
            const unode *arr = e->parent;
            char al[80] = "";
            if (arr && arr->key) humanize(arr->key, al, sizeof al);
            if (e->index >= 0) snprintf(ctx, sizeof ctx, "%s%s%d", al, al[0] ? " " : "", e->index + 1);
        }
        break;
    }
    if (ctx[0] && strcmp(ctx, base)) {
        if (g && n->key && generic_key(n->key) >= 1 && strcmp(base, "Value")) snprintf(out, cap, "%s \xc2\xb7 %s", ctx, base);
        else snprintf(out, cap, "%s \xc2\xb7 %s", ctx, base);
        if (g >= 1 && n->key && (ieq(n->key, "count") || ieq(n->key, "amount") || ieq(n->key, "quantity") || ieq(n->key, "qty") || ieq(n->key, "num") || ieq(n->key, "value")))
            snprintf(out, cap, "%s", ctx);
    } else {
        snprintf(out, cap, "%s", base);
    }
    /* cut long labels at a character boundary */
    size_t l = strlen(out);
    if (l > 60) {
        size_t c = 57;
        while (c > 0 && ((unsigned char)out[c] & 0xC0) == 0x80) c--;
        memcpy(out + c, "...", 4);
    }
}

static void classify(const unode *n, const char *file_key, int *cat, int *score, int asset) {
    int w[C_N] = {0};
    int sc = 0;
    if (n->key) kw_match(n->key, 3, w, &sc);
    char en[96];
    int depth = 0;
    for (const unode *p = n->parent; p && depth < 4; p = p->parent, depth++) {
        if (p->key) kw_match(p->key, depth < 1 ? 2 : 1, w, NULL);
        if (!p->key && p->index >= 0 && elem_name(p, en, sizeof en)) kw_match(en, 1, w, NULL);
    }
    if (file_key) kw_match(file_key, 1, w, NULL);
    int best = C_OTHER, bw = 0;
    static const int ORDER[] = {C_MONEY, C_CHAR, C_INV, C_PROG, C_STATS, C_SET, C_WORLD};
    for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) if (w[ORDER[i]] > bw) { bw = w[ORDER[i]]; best = ORDER[i]; }
    if (n->key && is_adv(n->key)) { best = C_ADV; sc = 0; }
    if (n->kind == UN_INT && ((n->is_signed == 0 && n->unum > 100000000000ULL) || n->inum > 100000000000LL || n->inum < -100000000000LL)) { best = C_ADV; sc = 0; }    /* ticks, ids */
    if (n->kind == UN_INT && n->inum > 1000000000LL && n->inum < 2200000000LL && n->key && strstr(n->key, "ime")) { best = C_ADV; sc = 0; }
    if (best == C_OTHER && n->kind == UN_BOOL) best = C_PROG;
    if (n->kind == UN_STR) { if (!asset || best == C_ADV) best = asset ? C_OTHER : C_CHAR; sc = 0; }
    /* a value deep in the tree, or far down a list, matters less */
    int d = 0;
    for (const unode *p = n->parent; p; p = p->parent) d++;
    if (d > 6) sc -= 2;
    for (const unode *p = n; p; p = p->parent) if (p->index > 12) { sc -= 2; break; }
    *cat = best;
    *score = sc < 0 ? 0 : sc;
}

static void add_cands(ucands *cs, unode *n, int file, const char *fkey, int depth) {
    if (depth > 64 || cs->n > 60000) return;
    for (uint32_t i = 0; i < n->nkids; i++) {
        unode *c = n->kids[i];
        /* long lists: the first ones in the friendly view, every one in Save Data */
        if (c->index >= 64 || (c->index >= 32 && c->kind != UN_OBJ && !c->key)) continue;
        if (c->kind == UN_OBJ || c->kind == UN_ARR) { add_cands(cs, c, file, fkey, depth + 1); continue; }
        int editable = (c->kind == UN_INT || c->kind == UN_FLOAT || c->kind == UN_BOOL) && c->enc != UE_NONE && !c->readonly;
        /* a name someone may want to change (the hero, a squad member, the save): a text field */
        if (!editable && c->kind == UN_STR && !c->readonly && STR_ENC(c->enc) && c->enc != UE_SOFT && c->key &&
            c->str && strlen(c->str) <= 64 && !strchr(c->str, '/') && !strstr(c->str, "::") && !ident_text(c->str) && !in_map_key(c) && !setting_key(c)) {
            char kw[64];
            key_word(c->key, kw, sizeof kw);
            size_t kl = strlen(kw);
            static const char *const NAMES[] = {"name", "firstname", "lastname", "nickname", "playername", "charactername", "heroname",
                                                "savename", "callsign", "petname", "displayname", "fullname", "username", "surname"};
            for (size_t q = 0; q < sizeof NAMES / sizeof NAMES[0] && !editable; q++) editable = !strcmp(kw, NAMES[q]);
            if (!editable && kl > 4 && !strcmp(kw + kl - 4, "name") && !strstr(kw, "file") && !strstr(kw, "class") && !strstr(kw, "map") &&
                !strstr(kw, "level") && !strstr(kw, "asset") && !strstr(kw, "row")) {
                /* the name of a thing the game owns (an achievement, an item, a quest), not one a person gave */
                static const char *const OWNED[] = {"achiev", "trophy", "item", "quest", "mission", "stat", "skill", "perk", "weapon",
                                                    "setting", "option", "key", "event", "anim", "sound", "tag", "type", "scene", "zone",
                                                    "socket", "bone", "actor", "package", "object", "slot", "component", "widget",
                                                    "montage", "section", "state", "node", "mesh", "material", "texture", "bp", "blueprint",
                                                    "variable", "property", "struct", "enum", "font", "locale", "culture", "platform"};
                editable = 1;
                for (size_t q = 0; q < sizeof OWNED / sizeof OWNED[0] && editable; q++) editable = !strstr(kw, OWNED[q]);
            }
        }
        int asset = 0;
        aref ar;
        if (!editable && cs->assets && c->kind == UN_STR && !c->readonly && c->str &&
            STR_ENC(c->enc) && asset_ref(c->str, &ar))
            editable = asset = 1;
        utag *tg = NULL;
        /* a tag held by itself (a struct's field, a map entry's value), not one of a list of tags (a tag container) */
        if (!editable && cs->tags && c->kind == UN_STR && !c->readonly && STR_ENC(c->enc) && c->enc != UE_SOFT && !in_map_key(c) &&
            !in_list(c) &&
            (tg = tag_group(cs->tags, c, 0)) != NULL && tg->nv >= 2 && !tg->over)
            editable = 1;
        else tg = NULL;
        if (!editable) continue;
        if (cs->n == cs->cap) {
            size_t cap = cs->cap ? cs->cap * 2 : 512;
            ucand *nv = realloc(cs->v, cap * sizeof *nv);
            if (!nv) return;
            cs->v = nv;
            cs->cap = cap;
        }
        ucand *u = &cs->v[cs->n++];
        memset(u, 0, sizeof *u);
        u->n = c;
        u->file = file;
        u->order = cs->order++;
        u->asset = asset;
        label_of(c, u->label, sizeof u->label);
        classify(c, fkey, &u->cat, &u->score, asset);
        if (tg) {
            snprintf(u->list, sizeof u->list, "%s", tg->id);
            tg->used = 1;
            u->cat = tg->prog ? C_PROG : C_OTHER;
        }
        u->intbool = c->kind == UN_INT && (c->inum == 0 || c->inum == 1) && c->key && flag_like(c->key) && c->width != 8;
        char pt[200];
        path_text(c, pt, sizeof pt);
        const char *bn = strrchr(fkey, '/');
        snprintf(u->desc, sizeof u->desc, "%s (%s).", pt, bn ? bn + 1 : fkey);
        if (strlen(u->desc) > 120) {
            size_t c2 = 117;
            while (c2 > 0 && ((unsigned char)u->desc[c2] & 0xC0) == 0x80) c2--;
            memcpy(u->desc + c2, "...", 4);
        }
    }
}

static void num_text(gj_buf *o, const unode *n) {
    if (n->kind == UN_FLOAT) {
        double v = n->num;
        if (!isfinite(v)) v = 0;
        gj_buf_printf(o, "%.6g", v);
    } else if (n->kind == UN_INT && !n->is_signed && (n->enc == UE_LE || n->enc == UE_BE)) gj_buf_printf(o, "%llu", n->unum);
    else if (n->kind == UN_INT && !n->is_signed && n->unum) gj_buf_printf(o, "%llu", n->unum);
    else gj_buf_printf(o, "%lld", n->inum);
}

static void int_range(const unode *n, double *lo, double *hi) {
    *lo = 0;
    if (n->enc == UE_LE || n->enc == UE_BE) {
        switch (n->width) {
        case 1: *hi = n->is_signed ? 127 : 255; break;
        case 2: *hi = n->is_signed ? 32767 : 65535; break;
        case 4: *hi = n->is_signed ? 2147483647.0 : 4294967295.0; break;
        default: *hi = 999999999999.0; break;
        }
    } else {
        *hi = fabs(n->num) > 2147483647.0 ? 999999999999.0 : 2147483647.0;
    }
}

static void field_json(gj_buf *o, const ucand *c, uint32_t file_hash_seed) {
    (void)file_hash_seed;
    const unode *n = c->n;
    gj_buf_printf(o, "{\"id\":\"u.%d.%08x\",\"label\":\"", c->file, n->hash);
    gj_buf_esc(o, c->label);
    gj_buf_puts(o, "\",");
    if (n->kind == UN_STR && c->list[0]) {
        gj_buf_puts(o, "\"type\":\"enum\",\"value\":\"");
        gj_buf_esc(o, n->str ? n->str : "");
        gj_buf_puts(o, "\",\"list\":\"");
        gj_buf_esc(o, c->list);
        gj_buf_puts(o, "\"");
    } else if (n->kind == UN_STR) {
        gj_buf_puts(o, "\"type\":\"string\",\"value\":\"");
        gj_buf_esc(o, n->str ? n->str : "");
        gj_buf_puts(o, "\",\"maxLength\":64");
    } else if (n->kind == UN_BOOL || c->intbool) {
        gj_buf_printf(o, "\"type\":\"bool\",\"value\":%s", n->num != 0 ? "true" : "false");
    } else if (n->kind == UN_FLOAT) {
        double hi = fabs(n->num) <= 1.0 && n->key && (strstr(n->key, "olume") || strstr(n->key, "ensitiv") || strstr(n->key, "ercent") || strstr(n->key, "atio")) ? 1.0 : 1000000000.0;
        gj_buf_puts(o, "\"type\":\"float\",\"value\":");
        num_text(o, n);
        gj_buf_printf(o, ",\"min\":0,\"max\":%.0f,\"step\":0.01", hi);
    } else {
        double lo, hi;
        int_range(n, &lo, &hi);
        gj_buf_puts(o, "\"type\":\"int\",\"value\":");
        num_text(o, n);
        gj_buf_printf(o, ",\"min\":%.0f,\"max\":%.0f,\"step\":1", lo, hi);
    }
    gj_buf_puts(o, ",\"desc\":\"");
    gj_buf_esc(o, c->desc);
    gj_buf_printf(o, "\",\"experimental\":true,\"readonly\":false}");
}

static int cand_cmp_score(const void *a, const void *b) {
    const ucand *x = a, *y = b;
    if (x->score != y->score) return y->score - x->score;
    return x->order - y->order;
}
static int cand_cmp_order(const void *a, const void *b) {
    const ucand *x = *(const ucand *const *)a, *y = *(const ucand *const *)b;
    return x->order - y->order;
}

#define UV_MAX_FIELDS 1100
#define UV_GROUP_FIELDS 300
#define UV_MAX_GROUPS 20
#define UV_SUGGESTED 40

static void info_row(gj_buf *o, int *first, const char *id, const char *label, const char *value) {
    gj_buf_printf(o, "%s{\"id\":\"about.%s\",\"label\":\"", *first ? "" : ",", id);
    gj_buf_esc(o, label);
    gj_buf_puts(o, "\",\"type\":\"info\",\"value\":\"");
    char v[128];
    snprintf(v, sizeof v, "%s", value ? value : "");
    if (strlen(v) == sizeof v - 1) { size_t c = sizeof v - 4; while (c > 0 && ((unsigned char)v[c] & 0xC0) == 0x80) c--; memcpy(v + c, "...", 4); }
    gj_buf_esc(o, v);
    gj_buf_puts(o, "\",\"desc\":\"\",\"experimental\":false,\"readonly\":true}");
    *first = 0;
}

static void commas(char *out, size_t cap, size_t v) {
    char d[32];
    snprintf(d, sizeof d, "%zu", v);
    size_t n = strlen(d), w = 0;
    for (size_t i = 0; i < n && w + 2 < cap; i++) { if (i && (n - i) % 3 == 0) out[w++] = ','; out[w++] = d[i]; }
    out[w] = 0;
}

int uv_inspect(const rd_file *files, size_t n, const uv_meta *meta, gj_buf *groups, gj_buf *about, int *n_fields,
               char *err, size_t err_sz) {
    return uv_inspect_lists(files, n, meta, groups, about, NULL, n_fields, err, err_sz);
}

int uv_inspect_lists(const rd_file *files, size_t n, const uv_meta *meta, gj_buf *groups, gj_buf *about, gj_buf *lists,
                     int *n_fields, char *err, size_t err_sz) {
    uscan s;
    *n_fields = 0;
    if (scan(files, n, &s) < 0) return rd_fail(err, err_sz, "out_of_memory");
    ucands cs = {0};
    cs.assets = lists != NULL;
    utags *tags = lists ? calloc(1, sizeof *tags) : NULL;
    if (tags) {
        for (size_t i = 0; i < s.nf; i++) if (s.f[i].fmt && s.f[i].tree.root) collect_tags(tags, s.f[i].tree.root, 0);
        for (int i = 0; i < tags->n; i++) {
            utag *g = &tags->g[i];
            char k[180];
            snprintf(k, sizeof k, "%08x|%s", g->key_h, g->prefix);
            snprintf(g->id, sizeof g->id, "uvt.%08x", seed_of(k));
            g->prog = strstr(g->prefix, "State") || strstr(g->prefix, "Progress") || strstr(g->prefix, "Status") || strstr(g->prefix, "Plotline");
            for (int q = 0; q < g->nv && !g->prog; q++) {
                const char *leaf = g->vals[q] + strlen(g->prefix) + 1;
                g->prog = !strcmp(leaf, "Completed") || !strcmp(leaf, "Unlocked") || !strcmp(leaf, "Locked") || !strcmp(leaf, "Finished");
            }
        }
        cs.tags = tags;
    }
    size_t total_values = 0;
    for (size_t i = 0; i < s.nf; i++) {
        if (s.f[i].fmt && s.f[i].tree.root) add_cands(&cs, s.f[i].tree.root, (int)i, s.f[i].src->key, 0);
        total_values += s.f[i].values;
    }
    /* game references: a choice of the game's assets of the same kind, or left to Save Data when there is none */
    int nrefs = 0, nchoices = 0;
    if (lists) {
        alists *L = calloc(1, sizeof *L);
        size_t ocap = 0;
        if (L) {
            L->cat = meta ? meta->assets : NULL;
            L->ncat = meta && meta->assets ? meta->nassets : 0;
            L->out = lists;
            for (size_t i = 0; i < s.nf; i++) if (s.f[i].tree.root) collect_refs(&s.a, s.f[i].tree.root, &L->own, &L->nown, &ocap, 0);
            if (L->nown) {
                qsort(L->own, L->nown, sizeof *L->own, cmp_cstr);
                size_t w = 1;
                for (size_t i = 1; i < L->nown; i++) if (strcmp(L->own[i], L->own[w - 1])) L->own[w++] = L->own[i];
                L->nown = w;
            }
            nrefs = (int)L->nown;
        }
        for (size_t i = 0; i < cs.n; i++) {
            if (!cs.v[i].asset) continue;
            aref r;
            int li = L && asset_ref(cs.v[i].n->str, &r) ? asset_list(L, &r) : -1;
            if (li < 0) { cs.v[i].cat = -1; continue; }          /* nothing else to pick: not offered */
            snprintf(cs.v[i].list, sizeof cs.v[i].list, "%s", L->ids[li]);
            nchoices++;
        }
        if (L) free(L->own);
        free(L);
    }
    if (tags) {
        for (int i = 0; i < tags->n; i++) if (tags->g[i].used) tag_list_json(lists, &tags->g[i]);
        cs.tags = NULL;
        free(tags);
        tags = NULL;
    }
    /* Suggested: the best-scored numbers */
    char *placed = calloc(cs.n + 1, 1);
    ucand **sorted = malloc((cs.n + 1) * sizeof *sorted);
    if (!placed || !sorted) { free(placed); free(sorted); free(cs.v); scan_free(&s); return rd_fail(err, err_sz, "out_of_memory"); }
    {
        ucand *tmp = malloc((cs.n + 1) * sizeof *tmp);
        if (tmp) {
            memcpy(tmp, cs.v, cs.n * sizeof *tmp);
            qsort(tmp, cs.n, sizeof *tmp, cand_cmp_score);
            int ns = 0;
            for (size_t i = 0; i < cs.n && ns < UV_SUGGESTED; i++) {
                if (tmp[i].score < 12 || tmp[i].cat == C_ADV || tmp[i].cat == C_SET || tmp[i].n->kind == UN_BOOL || tmp[i].intbool) continue;
                /* tmp keeps the order index: find the original */
                for (size_t k = 0; k < cs.n; k++) if (cs.v[k].order == tmp[i].order) { cs.v[k].cat = C_SUGG; break; }
                ns++;
            }
            free(tmp);
        }
    }
    int ng = 0, nf = 0;
    for (int cat = C_SUGG; cat < C_N && ng < UV_MAX_GROUPS && nf < UV_MAX_FIELDS; cat++) {
        size_t k = 0;
        for (size_t i = 0; i < cs.n; i++) if (cs.v[i].cat == cat) sorted[k++] = &cs.v[i];
        if (!k) continue;
        if (cat != C_SUGG) qsort(sorted, k, sizeof *sorted, cand_cmp_order);
        else {
            /* suggested in score order */
            for (size_t a = 1; a < k; a++)
                for (size_t b = a; b > 0 && (sorted[b]->score > sorted[b - 1]->score); b--) { ucand *t = sorted[b]; sorted[b] = sorted[b - 1]; sorted[b - 1] = t; }
        }
        /* labels made unique in the group: the parent's name in front */
        char *dupf = calloc(k + 1, 1);
        for (size_t a = 0; a < k && dupf && k <= 3000; a++)
            for (size_t b = 0; b < k && !dupf[a]; b++) dupf[a] = a != b && !strcmp(sorted[a]->label, sorted[b]->label);
        for (size_t a = 0; a < k; a++) {
            if (!dupf || !dupf[a]) continue;
            const unode *p = sorted[a]->n->parent;
            char pl[64] = "";
            while (p && p->parent && (!p->key || (p->type && (!strcmp(p->type, "dict") || !strcmp(p->type, "plist"))))) p = p->parent;
            if (p && p->key) humanize(p->key, pl, sizeof pl);
            if (pl[0] && !strstr(sorted[a]->label, pl)) {
                char l2[64];
                snprintf(l2, sizeof l2, "%s \xc2\xb7 %s", pl, sorted[a]->label);
                snprintf(sorted[a]->label, sizeof sorted[a]->label, "%s", l2);
            }
        }
        if (dupf) memset(dupf, 0, k + 1);
        for (size_t a = 0; a < k && dupf && k <= 3000; a++)
            for (size_t b = 0; b < k && !dupf[a]; b++) dupf[a] = a != b && !strcmp(sorted[a]->label, sorted[b]->label) && sorted[a]->file != sorted[b]->file;
        for (size_t a = 0; a < k; a++) {
            if (!dupf || !dupf[a]) continue;
            char fb[48];
            const char *bn = strrchr(s.f[sorted[a]->file].src->key, '/');
            snprintf(fb, sizeof fb, "%s", bn ? bn + 1 : s.f[sorted[a]->file].src->key);
            char *dot = strrchr(fb, '.');
            if (dot && dot != fb) *dot = 0;
            char l2[64];
            snprintf(l2, sizeof l2, "%s (%s)", sorted[a]->label, fb);
            snprintf(sorted[a]->label, sizeof sorted[a]->label, "%s", l2);
        }
        free(dupf);
        size_t at = 0;
        int part = 1;
        while (at < k && ng < UV_MAX_GROUPS && nf < UV_MAX_FIELDS) {
            size_t take = k - at;
            if (take > UV_GROUP_FIELDS) take = UV_GROUP_FIELDS;
            if ((size_t)(UV_MAX_FIELDS - nf) < take) take = (size_t)(UV_MAX_FIELDS - nf);
            if (part > 1 || k > UV_GROUP_FIELDS) gj_buf_printf(groups, "%s{\"name\":\"%s %d\",\"fields\":[", ng ? "," : "", CAT_NAME[cat], part);
            else gj_buf_printf(groups, "%s{\"name\":\"%s\",\"fields\":[", ng ? "," : "", CAT_NAME[cat]);
            for (size_t i = 0; i < take; i++) {
                if (i) gj_buf_putc(groups, ',');
                field_json(groups, sorted[at + i], 0);
                placed[sorted[at + i] - cs.v] = 1;
            }
            gj_buf_puts(groups, "]}");
            nf += (int)take;
            ng++;
            at += take;
            part++;
        }
    }
    /* About This Save */
    int first = 1;
    gj_buf_puts(about, "{\"name\":\"About This Save\",\"fields\":[");
    if (meta) {
        if (meta->game && meta->game[0]) info_row(about, &first, "game", "Game", meta->game);
        if (meta->title_id) info_row(about, &first, "title", "Title ID", meta->title_id);
        if (meta->platform) info_row(about, &first, "platform", "Platform", meta->platform);
        if (meta->save_title && meta->save_title[0]) info_row(about, &first, "savetitle", "Save Title", meta->save_title);
        if (meta->save_detail && meta->save_detail[0]) info_row(about, &first, "savedetail", "Details", meta->save_detail);
        if (meta->save_name) info_row(about, &first, "save", "Save Folder", meta->save_name);
    }
    char engine[96];
    if (uv_engine_name(files, n, engine, sizeof engine)) info_row(about, &first, "engine", "Engine", engine);
    if (meta && meta->catalog_note && meta->catalog_note[0]) info_row(about, &first, "catalog", "Game's Item List", meta->catalog_note);
    if (nrefs) {
        char rv[24];
        commas(rv, sizeof rv, (size_t)nrefs);
        info_row(about, &first, "refs", "Game Items Named", rd_printf(&s.a, "%s in this save; %d offered as choices", rv, nchoices));
    }
    char tv[32], sv[32];
    commas(tv, sizeof tv, total_values);
    commas(sv, sizeof sv, (size_t)nf);
    info_row(about, &first, "values", "Values Found", total_values ? rd_printf(&s.a, "%s (%s in the groups; every one in Save Data)", tv, sv) : "None this editor can read");
    for (size_t i = 0; i < s.nf && i < 24; i++) {
        const ufile *u = &s.f[i];
        char kb[32];
        commas(kb, sizeof kb, (u->src->len + 1023) / 1024);
        const char *v = u->fmt ? rd_printf(&s.a, "%s, %s values, %s KB", u->what, (commas(tv, sizeof tv, u->values), tv), kb)
                               : rd_printf(&s.a, "%s, %s KB%s%s", u->what ? u->what : "Unknown", kb, u->note ? ". " : "", u->note ? u->note : "");
        info_row(about, &first, rd_printf(&s.a, "file%zu", i), u->src->key, v);
    }
    if (s.nf > 24) info_row(about, &first, "more", "More Files", rd_printf(&s.a, "%zu more", s.nf - 24));
    gj_buf_puts(about, "]}");
    *n_fields = nf;
    free(placed);
    free(sorted);
    free(cs.v);
    scan_free(&s);
    return 0;
}

const char *uv_engine_name(const rd_file *files, size_t n, char *buf, size_t cap) {
    buf[0] = 0;
    for (size_t i = 0; i < n && !buf[0]; i++) {
        const uint8_t *d = files[i].data;
        size_t l = files[i].len;
        if (l > 32 && !memcmp(d, "GVAS", 4)) {
            rd_arena a;
            rd_arena_init(&a);
            utree t;
            memset(&t, 0, sizeof t);
            t.a = &a;
            t.limit = 64;                              /* the header is all that's needed */
            uv_read_gvas(&t, d, l);
            if (t.engine) snprintf(buf, cap, "%s", t.engine);
            rd_arena_free(&a);
        }
        const char *k = files[i].key;
        size_t kl = strlen(k);
        if (!buf[0] && kl > 4 && !strcmp(k + kl - 4, ".es3")) snprintf(buf, cap, "Unity (Easy Save 3)");
        if (!buf[0] && (strstr(k, "rpgsave") || strstr(k, ".rvdata"))) snprintf(buf, cap, "RPG Maker");
        if (!buf[0] && strstr(k, "PlayerPrefs")) snprintf(buf, cap, "Unity");
    }
    return buf[0] ? buf : NULL;
}

/* ---------------------------------------------------------------- the Save Data browser */
static int parse_path(rd_arena *a, const char *pj, const char ***keys, int32_t **idx, int *depth) {
    *depth = 0;
    *keys = NULL;
    *idx = NULL;
    if (!pj || !*pj) return 0;
    const uint8_t *t = (const uint8_t *)pj;
    size_t n = strlen(pj);
    gj_span v;
    if (gj_value(t, n, 0, &v) < 0 || t[v.s] != '[') return -1;
    size_t k = 0;
    gj_array_len(t, n, v.s, &k);
    if (k > 64) return -1;
    *keys = rd_alloc(a, (k + 1) * sizeof **keys);
    *idx = rd_alloc(a, (k + 1) * sizeof **idx);
    if (!*keys || !*idx) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span e;
        if (gj_array_n(t, n, v.s, i, &e) != 0) return -1;
        if (t[e.s] == '"') { (*keys)[i] = rd_json_str(a, t, e); (*idx)[i] = -1; }
        else { char b[24]; size_t l = e.e - e.s < 23 ? e.e - e.s : 23; memcpy(b, t + e.s, l); b[l] = 0; (*keys)[i] = NULL; (*idx)[i] = (int32_t)strtol(b, NULL, 10); }
    }
    *depth = (int)k;
    return 0;
}

/* a child's step: its key, its index, or "key[index]" (Unreal's static arrays) */
static void step_json(gj_buf *o, const unode *c) {
    if (c->key && c->index < 0) { gj_buf_putc(o, '"'); gj_buf_esc(o, c->key); gj_buf_putc(o, '"'); }
    else if (c->key) { gj_buf_putc(o, '"'); gj_buf_esc(o, c->key); gj_buf_printf(o, "[%d]\"", c->index); }
    else gj_buf_printf(o, "%d", c->index);
}

static unode *find_step(unode *n, const char *key, int32_t index) {
    for (uint32_t i = 0; i < n->nkids; i++) {
        unode *c = n->kids[i];
        if (key) {
            if (c->key && c->index < 0 && !strcmp(c->key, key)) return c;
            if (c->key && c->index >= 0) {
                size_t kl = strlen(c->key);
                if (!strncmp(key, c->key, kl) && key[kl] == '[' && atoi(key + kl + 1) == c->index) return c;
            }
        } else if (!c->key && c->index == index) return c;
    }
    return NULL;
}

static const char *ro_reason(const unode *c, int fmt) {
    if (c->kind == UN_OPAQUE) return "Data this editor doesn't read.";
    if (c->readonly) return c->kind == UN_STR ? "This text is kept as it is." : "Shown only.";
    if (c->kind == UN_NULL) return "Empty.";
    (void)fmt;
    if (c->enc == UE_NONE && c->kind != UN_OBJ && c->kind != UN_ARR) return "Shown only.";
    return "";
}

int uv_browse(const rd_file *files, size_t n, const char *section, const char *path_json, size_t offset, gj_buf *out,
              char *err, size_t err_sz) {
    uscan s;
    if (scan(files, n, &s) < 0) return rd_fail(err, err_sz, "out_of_memory");
    int rc = 0;
    if (!section || !*section) {
        gj_buf_puts(out, "{\"sections\":[");
        for (size_t i = 0; i < s.nf; i++) {
            gj_buf_printf(out, "%s{\"hash\":\"%zu\",\"name\":\"", i ? "," : "", i);
            gj_buf_esc(out, s.f[i].src->key);
            gj_buf_printf(out, "\",\"bytes\":%zu,\"readOnly\":\"", s.f[i].src->len);
            if (!s.f[i].fmt) gj_buf_esc(out, s.f[i].note ? s.f[i].note : "This file's layout isn't one this editor reads.");
            gj_buf_puts(out, "\"}");
        }
        gj_buf_puts(out, "]}");
        scan_free(&s);
        return 0;
    }
    char *e;
    long fi = strtol(section, &e, 10);
    if (*e || fi < 0 || (size_t)fi >= s.nf || !s.f[fi].fmt || !s.f[fi].tree.root) { scan_free(&s); return rd_fail(err, err_sz, "not_found: no such file"); }
    const char **keys;
    int32_t *idx;
    int depth;
    if (parse_path(&s.a, path_json, &keys, &idx, &depth) < 0) { scan_free(&s); return rd_fail(err, err_sz, "bad_request: path"); }
    unode *node = s.f[fi].tree.root;
    for (int i = 0; i < depth && node; i++) node = find_step(node, keys[i], idx[i]);
    if (!node) { scan_free(&s); return rd_fail(err, err_sz, "stale_value: that part of the save changed"); }
    gj_buf_printf(out, "{\"section\":\"%ld\",\"total\":%u,\"offset\":%zu,\"readOnly\":\"\",\"items\":[", fi, node->nkids, offset);
    size_t limit = 200;
    for (size_t i = offset; i < node->nkids && i < offset + limit; i++) {
        unode *c = node->kids[i];
        if (i > offset) gj_buf_putc(out, ',');
        gj_buf_puts(out, "{\"key\":");
        step_json(out, c);
        char l[96];
        node_label(c, l, sizeof l);
        gj_buf_puts(out, ",\"label\":\"");
        gj_buf_esc(out, l);
        static const char *const K[] = {"object", "array", "int", "float", "bool", "text", "null", "text"};
        gj_buf_printf(out, "\",\"kind\":\"%s\"", K[c->kind]);
        if (c->kind == UN_OBJ || c->kind == UN_ARR) gj_buf_printf(out, ",\"count\":%u", c->nkids);
        else {
            gj_buf_puts(out, ",\"raw\":\"");
            gj_buf tb;
            gj_buf_init(&tb);
            if (c->kind == UN_BOOL) gj_buf_puts(&tb, c->num != 0 ? "true" : "false");
            else if (c->kind == UN_INT || c->kind == UN_FLOAT) num_text(&tb, c);
            else if (c->kind == UN_STR || c->kind == UN_OPAQUE) {
                const char *sv = c->str ? c->str : "";
                char cut[68];
                snprintf(cut, sizeof cut, "%s", sv);
                if (strlen(sv) > 64) { size_t q = 61; while (q > 0 && ((unsigned char)cut[q] & 0xC0) == 0x80) q--; memcpy(cut + q, "...", 4); }
                gj_buf_puts(&tb, cut);
            } else gj_buf_puts(&tb, "null");
            gj_buf_esc(out, tb.data ? tb.data : "");
            gj_buf_free(&tb);
            gj_buf_puts(out, "\"");
            if (c->kind == UN_INT) {
                double lo, hi;
                int_range(c, &lo, &hi);
                gj_buf_printf(out, ",\"min\":%.0f,\"max\":%.0f", lo, hi);
            }
        }
        gj_buf_puts(out, ",\"readOnly\":\"");
        gj_buf_esc(out, ro_reason(c, s.f[fi].fmt));
        gj_buf_printf(out, "\",\"id\":\"u.%ld.%08x\"}", fi, c->hash);
    }
    gj_buf_puts(out, "]}");
    scan_free(&s);
    return rc;
}

/* ---------------------------------------------------------------- searching the Save Data */
#define UV_FIND_MAX 100
static int has_text_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    size_t nl = strlen(needle);
    for (const char *h = hay; *h; h++) {
        size_t k = 0;
        while (k < nl && h[k] && lower((unsigned char)h[k]) == lower((unsigned char)needle[k])) k++;
        if (k == nl) return 1;
    }
    return 0;
}
typedef struct { gj_buf *out; const char *text; size_t fi; const char *file; int n, more; size_t seen; } ufind;
static void find_walk(ufind *F, const unode *n, int depth) {
    if (depth > 64 || F->more) return;
    for (uint32_t i = 0; i < n->nkids && !F->more; i++) {
        const unode *c = n->kids[i];
        if (++F->seen > 2000000) { F->more = 1; return; }
        char l[96];
        node_label(c, l, sizeof l);
        int hit = has_text_ci(l, F->text) || has_text_ci(c->key, F->text);
        gj_buf vb;
        gj_buf_init(&vb);
        if (c->kind == UN_BOOL) gj_buf_puts(&vb, c->num != 0 ? "true" : "false");
        else if (c->kind == UN_INT || c->kind == UN_FLOAT) num_text(&vb, c);
        else if ((c->kind == UN_STR || c->kind == UN_OPAQUE) && c->str) {
            char cut[68];
            snprintf(cut, sizeof cut, "%s", c->str);
            if (strlen(c->str) > 64) { size_t q = 61; while (q > 0 && ((unsigned char)cut[q] & 0xC0) == 0x80) q--; memcpy(cut + q, "...", 4); }
            gj_buf_puts(&vb, cut);
            if (!hit) hit = has_text_ci(c->str, F->text);
        }
        if (!hit && vb.data && c->kind != UN_STR && c->kind != UN_OPAQUE) hit = has_text_ci(vb.data, F->text);
        if (hit) {
            if (F->n >= UV_FIND_MAX) { F->more = 1; gj_buf_free(&vb); return; }
            /* the parent's steps from the file's top, and where it is in words (the two levels above) */
            const unode *chain[66];
            int nc = 0;
            for (const unode *p = n; p && p->parent && nc < 66; p = p->parent) chain[nc++] = p;
            gj_buf_printf(F->out, "%s{\"section\":\"%zu\",\"file\":\"", F->n ? "," : "", F->fi);
            gj_buf_esc(F->out, F->file);
            gj_buf_puts(F->out, "\",\"path\":[");
            for (int k = nc - 1; k >= 0; k--) { if (k != nc - 1) gj_buf_putc(F->out, ','); step_json(F->out, chain[k]); }
            gj_buf_printf(F->out, "],\"index\":%u,\"label\":\"", i);
            gj_buf_esc(F->out, l);
            char w[200] = "";
            for (int k = nc < 2 ? nc - 1 : 1; k >= 0; k--) {
                char pl[96];
                node_label(chain[k], pl, sizeof pl);
                size_t wl = strlen(w);
                snprintf(w + wl, sizeof w - wl, "%s%s", wl ? " \xE2\x80\xBA " : "", pl);
            }
            gj_buf_puts(F->out, "\",\"where\":\"");
            gj_buf_esc(F->out, w);
            static const char *const K[] = {"object", "array", "int", "float", "bool", "text", "null", "text"};
            gj_buf_printf(F->out, "\",\"kind\":\"%s\"", K[c->kind]);
            if (c->kind == UN_OBJ || c->kind == UN_ARR) gj_buf_printf(F->out, ",\"count\":%u", c->nkids);
            else { gj_buf_puts(F->out, ",\"raw\":\""); gj_buf_esc(F->out, vb.data ? vb.data : ""); gj_buf_putc(F->out, '"'); }
            gj_buf_putc(F->out, '}');
            F->n++;
        }
        gj_buf_free(&vb);
        if (c->kind == UN_OBJ || c->kind == UN_ARR) find_walk(F, c, depth + 1);
    }
}

int uv_find(const rd_file *files, size_t n, const char *text, gj_buf *out, char *err, size_t err_sz) {
    if (!text || !text[0] || strlen(text) > 64) return rd_fail(err, err_sz, "bad_request: search text");
    uscan s;
    if (scan(files, n, &s) < 0) return rd_fail(err, err_sz, "out_of_memory");
    ufind F = {out, text, 0, "", 0, 0, 0};
    gj_buf_puts(out, "{\"found\":[");
    for (size_t i = 0; i < s.nf && !F.more; i++) {
        if (!s.f[i].fmt || !s.f[i].tree.root) continue;
        F.fi = i;
        F.file = s.f[i].src->key;
        find_walk(&F, s.f[i].tree.root, 0);
    }
    gj_buf_printf(out, "],\"more\":%s}", F.more ? "true" : "false");
    scan_free(&s);
    return 0;
}

/* ---------------------------------------------------------------- applying */
typedef struct { int file; uint32_t hash; unode *n; const char *label; } ufound;

static void find_hashes(unode *n, const uint32_t *want, size_t nw, unode **found, int depth) {
    if (depth > 200) return;
    for (size_t i = 0; i < nw; i++) if (!found[i] && want[i] == n->hash && n->parent) found[i] = n;
    for (uint32_t i = 0; i < n->nkids; i++) find_hashes(n->kids[i], want, nw, found, depth + 1);
}

/* the new token for a text value, in the style of the old one */
static int text_token(gj_buf *o, const unode *n, const uint8_t *content, int is_bool, double nv, int nb, const char *ns) {
    if (n->kind == UN_BOOL) {
        static const char *const T[] = {"true", "True", "TRUE"}, *const F[] = {"false", "False", "FALSE"};
        int st = n->bool_style < 3 ? n->bool_style : 0;
        return gj_buf_puts(o, nb ? T[st] : F[st]);
    }
    if (n->kind == UN_INT) {
        if (is_bool) return gj_buf_puts(o, nb ? "1" : "0");
        return gj_buf_printf(o, "%lld", (long long)llround(nv));
    }
    if (n->kind == UN_FLOAT) {
        if (n->expf) return gj_buf_printf(o, "%.17g", nv);
        char b[64];
        int dec = n->decimals ? n->decimals : 1;
        snprintf(b, sizeof b, "%.*f", dec, nv);
        /* a Godot value keeps all the digits it is given (0.75 stays 0.75 where 0.5 was written with one) */
        while (n->bit && dec < 9 && fabs(strtod(b, NULL) - nv) > 1e-9 * (fabs(nv) + 1)) snprintf(b, sizeof b, "%.*f", ++dec, nv);
        int had_f = n->end > n->off && (content[n->end - 1] == 'f' || content[n->end - 1] == 'F');
        gj_buf_puts(o, b);
        if (had_f) gj_buf_putc(o, (char)content[n->end - 1]);
        return 0;
    }
    if (n->kind == UN_STR && ns) {
        if (n->enc == UE_JSTR) { gj_buf_putc(o, '"'); gj_buf_esc(o, ns); return gj_buf_putc(o, '"'); }
        if (n->quoted && n->bit) {                       /* a Godot string: escaped as Godot writes it */
            gj_buf_putc(o, (char)n->quoted);
            for (const char *p = ns; *p; p++) {
                if (*p == (char)n->quoted || *p == '\\') { gj_buf_putc(o, '\\'); gj_buf_putc(o, *p); }
                else if (*p == '\n') gj_buf_puts(o, "\\n");
                else if (*p == '\t') gj_buf_puts(o, "\\t");
                else if (*p == '\r') gj_buf_puts(o, "\\r");
                else gj_buf_putc(o, *p);
            }
            return gj_buf_putc(o, (char)n->quoted);
        }
        if (n->quoted) {
            gj_buf_putc(o, (char)n->quoted);
            for (const char *p = ns; *p; p++) { if (*p == (char)n->quoted || *p == '\\') gj_buf_putc(o, '\\'); gj_buf_putc(o, *p); }
            return gj_buf_putc(o, (char)n->quoted);
        }
        /* plain text (key=value, xml): escaped for xml, one line */
        for (const char *p = ns; *p; p++) {
            if (*p == '\n' || *p == '\r') continue;
            if (*p == '&') gj_buf_puts(o, "&amp;");
            else if (*p == '<') gj_buf_puts(o, "&lt;");
            else if (*p == '>') gj_buf_puts(o, "&gt;");
            else if (*p == '"') gj_buf_puts(o, "&quot;");
            else gj_buf_putc(o, *p);
        }
        return 0;
    }
    return -1;
}

static int rewrap(const ufile *u, const uint8_t *content, size_t clen, uint8_t **out, size_t *out_len) {
    uint8_t *cur = malloc(clen + 1);
    if (!cur) return -1;
    memcpy(cur, content, clen);
    size_t cl = clen;
    for (int i = u->nl - 1; i >= 0; i--) {
        const ulayer *L = &u->layers[i];
        uint8_t *next = NULL;
        size_t nl = 0;
        if (L->kind == UC_GZIP || L->kind == UC_ZLIB) {
            uint8_t *z = NULL;
            size_t zn = 0;
            if (rd_deflate_raw(cur, cl, &z, &zn) < 0) { free(cur); return -1; }
            if (L->kind == UC_GZIP) {
                next = malloc(L->hdr + zn + 8);
                if (next) {
                    memcpy(next, L->in, L->hdr);
                    memcpy(next + L->hdr, z, zn);
                    rd_put32(next + L->hdr + zn, crc32_of(cur, cl));
                    rd_put32(next + L->hdr + zn + 4, (uint32_t)cl);
                    nl = L->hdr + zn + 8;
                }
            } else {
                next = malloc(zn + 6);
                if (next) {
                    next[0] = L->in[0];
                    next[1] = L->in[1];
                    memcpy(next + 2, z, zn);
                    uint32_t ad = adler32_of(cur, cl);
                    next[2 + zn] = (uint8_t)(ad >> 24); next[3 + zn] = (uint8_t)(ad >> 16); next[4 + zn] = (uint8_t)(ad >> 8); next[5 + zn] = (uint8_t)ad;
                    nl = zn + 6;
                }
            }
            free(z);
        } else if (L->kind == UC_PREFIX) {
            /* the header as it was, with any 32-bit field that held the payload's length holding the new one */
            next = malloc(L->hdr + cl);
            if (next) {
                memcpy(next, L->in, L->hdr);
                memcpy(next + L->hdr, cur, cl);
                nl = L->hdr + cl;
                uint32_t was = (uint32_t)(L->in_len - L->hdr);
                for (size_t q = 0; q + 4 <= L->hdr && was != (uint32_t)cl; q++) {
                    if (rd_le32(next + q) == was) { rd_put32(next + q, (uint32_t)cl); q += 3; }
                    else if (((uint32_t)next[q] << 24 | (uint32_t)next[q + 1] << 16 | (uint32_t)next[q + 2] << 8 | next[q + 3]) == was) {
                        next[q] = (uint8_t)(cl >> 24); next[q + 1] = (uint8_t)(cl >> 16); next[q + 2] = (uint8_t)(cl >> 8); next[q + 3] = (uint8_t)cl;
                        q += 3;
                    }
                }
            }
        } else if (L->kind == UC_UECHUNK) {
            if (ue_chunks_encode(cur, cl, L, &next, &nl) < 0) next = NULL;
        } else if (L->kind == UC_XOR) {
            next = malloc(cl ? cl : 1);
            if (next) { for (size_t q = 0; q < cl; q++) next[q] = cur[q] ^ (uint8_t)L->hdr; nl = cl; }
        } else if (L->kind == UC_LZS) {
            if (uv_lzs_encode_b64(cur, cl, &next, &nl) < 0) next = NULL;
        } else if (L->kind == UC_LZ4) {
            if (lz4_frame_encode(cur, cl, L, &next, &nl) < 0) next = NULL;
        } else if (L->kind == UC_ZSTD) {
            if (uv_zstd_encode(cur, cl, (int)L->hdr, &next, &nl) < 0) next = NULL;
        } else if (L->kind == UC_HEX) {
            gj_buf hb;
            gj_buf_init(&hb);
            uv_gm_hex(&hb, cur, cl, L->line);
            if (L->trail_nl) { if (L->crlf) gj_buf_putc(&hb, '\r'); gj_buf_putc(&hb, '\n'); }
            next = malloc(hb.len + 1);
            if (next) { memcpy(next, hb.data, hb.len); nl = hb.len; }
            gj_buf_free(&hb);
        } else if (L->kind == UC_ES3) {
            if (L->in_len < 16 || uv_es3_encrypt(cur, cl, (int)L->hdr, L->in, &next, &nl) < 0) next = NULL;
        } else if (L->kind == UC_B64) {
            /* no padding only when the game left it off: its text came out short of a multiple of 4 characters */
            size_t chars = 0;
            for (size_t q = 0; q < L->in_len; q++) {
                uint8_t c = L->in[q];
                chars += (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '-' || c == '_' || c == '=';
            }
            int padded = memchr(L->in, '=', L->in_len) != NULL || chars % 4 == 0;
            if (b64_encode(cur, cl, L, padded, &next, &nl) < 0) next = NULL;
        }
        free(cur);
        if (!next) return -1;
        cur = next;
        cl = nl;
    }
    *out = cur;
    *out_len = cl;
    return 0;
}

/* compare the re-read file with the original: same structure; only the edited values may differ, and they must hold
 * what was asked for */
typedef struct { uint32_t hash; int kind; double num; const char *str; } want_t;

static int same_tree(const unode *a, const unode *b, const want_t *w, size_t nw, int depth, const char **why) {
    if (depth > 200) return 0;
    if (a->kind != b->kind || a->hash != b->hash || a->nkids != b->nkids) { *why = "the save's layout changed"; return 0; }
    const want_t *ed = NULL;
    for (size_t i = 0; i < nw; i++) if (w[i].hash == a->hash) ed = &w[i];
    if (ed) {
        if (b->kind == UN_STR) { if (!b->str || !ed->str || strcmp(b->str, ed->str)) { *why = "a changed text didn't read back"; return 0; } }
        else if (fabs(b->num - ed->num) > 1e-6 * (fabs(ed->num) + 1) && !(b->kind == UN_FLOAT && fabs(b->num - ed->num) <= 1e-4 * (fabs(ed->num) + 1))) {
            *why = "a changed value didn't read back";
            return 0;
        }
    } else if (a->kind == UN_INT || a->kind == UN_FLOAT || a->kind == UN_BOOL) {
        if (a->num != b->num && !(isnan(a->num) && isnan(b->num))) { *why = "another value changed"; return 0; }
    } else if (a->kind == UN_STR && (a->str || b->str) && (!a->str || !b->str || strcmp(a->str, b->str))) {
        *why = "another text changed";
        return 0;
    }
    for (uint32_t i = 0; i < a->nkids; i++) if (!same_tree(a->kids[i], b->kids[i], w, nw, depth + 1, why)) return 0;
    return 1;
}

/* text as an Unreal FString: length (+1 for the 0), ASCII bytes or UTF-16 units, then the 0 */
static int fstr_put(gj_buf *fb, const char *ns, size_t sl) {
    int ascii = 1;
    for (size_t q = 0; q < sl; q++) ascii &= (unsigned char)ns[q] < 0x80;
    uint8_t l4[4];
    if (!sl) { rd_put32(l4, 0); gj_buf_put(fb, l4, 4); return 0; }
    if (ascii) { rd_put32(l4, (uint32_t)(sl + 1)); gj_buf_put(fb, l4, 4); gj_buf_put(fb, ns, sl); gj_buf_putc(fb, 0); return 0; }
    uint16_t *u16 = malloc((sl + 2) * 2 * sizeof *u16);
    if (!u16) return -1;
    size_t nu = 0;
    for (size_t q = 0; q < sl;) {
        uint32_t cp = (unsigned char)ns[q];
        int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
        if (extra) cp &= 0x3F >> extra;
        q++;
        for (int x = 0; x < extra && q < sl; x++, q++) cp = cp << 6 | ((unsigned char)ns[q] & 0x3F);
        if (cp >= 0x10000) { cp -= 0x10000; u16[nu++] = (uint16_t)(0xD800 + (cp >> 10)); u16[nu++] = (uint16_t)(0xDC00 + (cp & 0x3FF)); }
        else u16[nu++] = (uint16_t)cp;
    }
    rd_put32(l4, (uint32_t)(-(int32_t)(nu + 1)));
    gj_buf_put(fb, l4, 4);
    for (size_t q = 0; q < nu; q++) { uint8_t b2[2] = {(uint8_t)u16[q], (uint8_t)(u16[q] >> 8)}; gj_buf_put(fb, b2, 2); }
    uint8_t z2[2] = {0, 0};
    gj_buf_put(fb, z2, 2);
    free(u16);
    return 0;
}

/* every Unreal size that holds the node (its property, an array of structs' tag, a byte array's count) by delta */
static int fix_sizes(const unode *nd, uint8_t *w, size_t len, long long delta) {
    for (const unode *a = nd; a; a = a->parent) {
        const int64_t at3[3] = {a->size_at, a->size2_at, a->count_at};
        for (int q = 0; q < 3; q++) {
            if (at3[q] < 0) continue;
            if ((size_t)at3[q] + 4 > len) return -1;
            long long v = (int32_t)rd_le32(w + at3[q]) + delta;
            if (v < 0 || v > 0x7fffffffLL) return -1;
            rd_put32(w + at3[q], (uint32_t)v);
        }
    }
    return 0;
}

int uv_apply(const rd_file *files, size_t n, const char *body, size_t len, rd_file **outs, size_t *n_out, gj_buf *changed,
             int *n_edits, char *err, size_t err_sz) {
    *outs = NULL;
    *n_out = 0;
    *n_edits = 0;
    const uint8_t *t = (const uint8_t *)body;
    gj_span root, edits;
    if (gj_value(t, len, 0, &root) < 0 || gj_member(t, len, root.s, "edits", &edits) != 0 || t[edits.s] != '[')
        return rd_fail(err, err_sz, "bad_request");
    size_t k = 0;
    gj_array_len(t, len, edits.s, &k);
    uscan s;
    if (scan(files, n, &s) < 0) return rd_fail(err, err_sz, "out_of_memory");
    typedef struct { int file; uint32_t hash; gj_span old, val; int has_old; unode *n; } ed_t;
    ed_t *ed = calloc(k + 1, sizeof *ed);
    int rc = 0;
    size_t ne = 0;
    for (size_t i = 0; i < k && ed; i++) {
        gj_span el, idv, ov, vv;
        char id[48] = {0};
        if (gj_array_n(t, len, edits.s, i, &el) != 0 || gj_member(t, len, el.s, "id", &idv) != 0 || gj_member(t, len, el.s, "value", &vv) != 0) continue;
        gj_tok_str(t, idv, id, sizeof id);
        if (strncmp(id, "u.", 2)) continue;
        int fi;
        unsigned h;
        if (sscanf(id, "u.%d.%x", &fi, &h) != 2 || fi < 0 || (size_t)fi >= s.nf) { rc = rd_fail(err, err_sz, "stale_value: the save changed since it was read"); break; }
        ed[ne].file = fi;
        ed[ne].hash = h;
        ed[ne].val = vv;
        ed[ne].has_old = gj_member(t, len, el.s, "old", &ov) == 0;
        ed[ne].old = ov;
        ne++;
    }
    *n_edits = (int)ne;
    if (!ed) rc = rd_fail(err, err_sz, "out_of_memory");
    /* find the values */
    for (size_t f = 0; f < s.nf && !rc; f++) {
        size_t nw = 0;
        for (size_t i = 0; i < ne; i++) nw += ed[i].file == (int)f;
        if (!nw) continue;
        if (!s.f[f].tree.root) { rc = rd_fail(err, err_sz, "stale_value: %s can't be read any more", s.f[f].src->key); break; }
        uint32_t *want = malloc(nw * sizeof *want);
        unode **found = calloc(nw, sizeof *found);
        size_t q = 0;
        for (size_t i = 0; i < ne; i++) if (ed[i].file == (int)f) want[q++] = ed[i].hash;
        if (want && found) find_hashes(s.f[f].tree.root, want, nw, found, 0);
        q = 0;
        for (size_t i = 0; i < ne && want && found; i++) if (ed[i].file == (int)f) ed[i].n = found[q++];
        free(want);
        free(found);
    }
    for (size_t i = 0; i < ne && !rc; i++) if (!ed[i].n) rc = rd_fail(err, err_sz, "stale_value: the save changed since it was read");
    /* per file: binary edits in a copy, text edits as replacements */
    uint8_t **work = calloc(s.nf + 1, sizeof *work);
    gj_edits *ted = calloc(s.nf + 1, sizeof *ted);
    want_t **wants = calloc(s.nf + 1, sizeof *wants);
    size_t *nwants = calloc(s.nf + 1, sizeof *nwants);
    if (!work || !ted || !wants || !nwants) rc = rc ? rc : rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; i < s.nf && ted; i++) gj_edits_init(&ted[i]);
    uv_sql_edit **sqled = calloc(s.nf + 1, sizeof *sqled);
    size_t *nsqled = calloc(s.nf + 1, sizeof *nsqled);
    if (!sqled || !nsqled) rc = rc ? rc : rd_fail(err, err_sz, "out_of_memory");
    struct { unode *host; int file; gj_edits e; } nest[16];
    typedef struct { unode *host; int file; uv_redit *e; size_t n, cap; } rbl_t;     /* UE_REBUILD edits: a file's, or a hex value's */
    rbl_t *rbl = calloc(ne + 1, sizeof *rbl);
    size_t nrbl = 0;
    if (!rbl) rc = rc ? rc : rd_fail(err, err_sz, "out_of_memory");
    size_t nnest = 0;
    int first = 1;
    for (size_t i = 0; i < ne && !rc; i++) {
        unode *nd = ed[i].n;
        ufile *u = &s.f[ed[i].file];
        char lab[64];
        label_of(nd, lab, sizeof lab);
        int editable = (nd->kind == UN_INT || nd->kind == UN_FLOAT || nd->kind == UN_BOOL ||
                        (nd->kind == UN_STR && STR_ENC(nd->enc))) &&
                       nd->enc != UE_NONE && !nd->readonly;
        if (!editable) { rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab); break; }
        /* the new value */
        gj_span vv = ed[i].val;
        double nv = 0;
        int nb = 0, isb = gj_tok_raw_eq(t, vv, "true") || gj_tok_raw_eq(t, vv, "false");
        char *ns = NULL;
        if (isb) { nb = gj_tok_raw_eq(t, vv, "true"); nv = nb; }
        else if (t[vv.s] == '"') {
            ns = rd_json_str(&s.a, t, vv);
            if (!ns) { rc = rd_fail(err, err_sz, "bad_value"); break; }
            if (nd->kind != UN_STR) { char *e2; nv = strtod(ns, &e2); if (*e2 || e2 == ns) { rc = rd_fail(err, err_sz, "bad_value: %s needs a number", lab); break; } nb = nv != 0; }
        } else { char b[64]; size_t l = vv.e - vv.s < 63 ? vv.e - vv.s : 63; memcpy(b, body + vv.s, l); b[l] = 0; char *e2; nv = strtod(b, &e2); if (e2 == b) { rc = rd_fail(err, err_sz, "bad_value"); break; } nb = nv != 0; }
        if (nd->kind != UN_STR && !isfinite(nv)) { rc = rd_fail(err, err_sz, "bad_value"); break; }
        if (nd->kind == UN_STR && !ns) { rc = rd_fail(err, err_sz, "bad_value: %s needs text", lab); break; }
        /* the old value must still be there */
        if (ed[i].has_old) {
            gj_span ov = ed[i].old;
            int stale = 0;
            if (nd->kind == UN_STR) { char *os = rd_json_str(&s.a, t, ov); stale = !os || !nd->str || strcmp(os, nd->str); }
            else {
                double old;
                if (gj_tok_raw_eq(t, ov, "true") || gj_tok_raw_eq(t, ov, "false")) old = gj_tok_raw_eq(t, ov, "true");
                else if (t[ov.s] == '"') { char *os = rd_json_str(&s.a, t, ov); old = os ? strtod(os, NULL) : NAN; }
                else { char b[64]; size_t l = ov.e - ov.s < 63 ? ov.e - ov.s : 63; memcpy(b, body + ov.s, l); b[l] = 0; old = strtod(b, NULL); }
                stale = !(fabs(old - nd->num) <= 1e-6 * (fabs(nd->num) + 1) || (nd->kind == UN_FLOAT && fabs(old - nd->num) <= 1e-3 * (fabs(nd->num) + 1)));
            }
            if (stale) { rc = rd_fail(err, err_sz, "stale_value: %s changed since it was read", lab); break; }
        }
        int fidx = ed[i].file;
        if (!work[fidx]) {
            work[fidx] = malloc(u->len + 1);
            if (!work[fidx]) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
            memcpy(work[fidx], u->data, u->len);
        }
        uint8_t *w = work[fidx];
        double stored = nv;
        int is_intbool = nd->kind == UN_INT && isb;
        switch (nd->enc) {
        case UE_LE:
        case UE_BE:
            if (nd->kind == UN_FLOAT) {
                if (nd->width == 4) { float x = (float)nv; uint32_t b; memcpy(&b, &x, 4); rd_put32(w + nd->off, b); stored = x; }
                else { uint64_t b; memcpy(&b, &nv, 8); rd_put64(w + nd->off, b); }
            } else {
                long long x = is_intbool ? nb : (long long)llround(nv);
                double lo = nd->is_signed ? -(double)(1ULL << (nd->width * 8 - 1)) : 0;
                double hi = nd->width >= 8 ? 9.2e18 : nd->is_signed ? (double)((1ULL << (nd->width * 8 - 1)) - 1) : (double)((1ULL << (nd->width * 8)) - 1);
                if ((double)x < lo || (double)x > hi) { rc = rd_fail(err, err_sz, "out_of_range: %s must be %.0f to %.0f", lab, lo, hi); break; }
                for (int b = 0; b < nd->width; b++) w[nd->off + (size_t)b] = (uint8_t)((unsigned long long)x >> (8 * b));
                stored = (double)x;
            }
            if (nd->enc == UE_BE)                              /* written little-endian, then turned around */
                for (int b = 0; b < nd->width / 2; b++) { uint8_t tmp = w[nd->off + (size_t)b]; w[nd->off + (size_t)b] = w[nd->off + (size_t)(nd->width - 1 - b)]; w[nd->off + (size_t)(nd->width - 1 - b)] = tmp; }
            break;
        case UE_BOOLBYTE: w[nd->off] = (uint8_t)(nb ? 1 : 0); stored = nb; break;
        case UE_BITFLAG: if (nb) w[nd->off] |= nd->bit; else w[nd->off] &= (uint8_t)~nd->bit; stored = nb; break;
        case UE_TEXT:
        case UE_JSTR: {
            gj_buf tok;
            gj_buf_init(&tok);
            /* inside a nested document: an edit of its text, written through its string below */
            unode *host = NULL;
            for (unode *p2 = nd->parent; p2 && !host; p2 = p2->parent) if (p2->type && !strcmp(p2->type, "nested")) host = p2;
            gj_edits *into = &ted[fidx];
            const uint8_t *content = u->data;
            if (host) {
                size_t h = 0;
                while (h < nnest && nest[h].host != host) h++;
                if (h == nnest && nnest < 16) { nest[nnest].host = host; nest[nnest].file = fidx; gj_edits_init(&nest[nnest].e); nnest++; }
                if (h == 16) { gj_buf_free(&tok); rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab); break; }
                into = &nest[h].e;
                content = (const uint8_t *)host->str;
            }
            if (text_token(&tok, nd, content, is_intbool, nv, nb, ns) < 0 || gj_edits_add(into, nd->off, nd->end, tok.data, tok.len) < 0) {
                gj_buf_free(&tok);
                rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab);
                break;
            }
            /* what it reads back as */
            if (nd->kind == UN_INT) stored = is_intbool ? nb : (double)llround(nv);
            else if (nd->kind == UN_FLOAT && !nd->expf) { stored = strtod(tok.data, NULL); }
            else if (nd->kind == UN_BOOL) stored = nb;
            gj_buf_free(&tok);
            break;
        }
        case UE_PAD4: {
            /* a Godot string: u32 length, the text, zeros to 4 bytes; the store_var frame's length around it follows */
            size_t sl = ns ? strlen(ns) : 0;
            if (!ns || sl > 1000000) { rc = rd_fail(err, err_sz, "bad_value: %s needs text (not too long)", lab); break; }
            gj_buf fb;
            gj_buf_init(&fb);
            uint8_t l4[4] = {0};
            rd_put32(l4, (uint32_t)sl);
            gj_buf_put(&fb, l4, 4);
            gj_buf_put(&fb, ns, sl);
            for (size_t z = (4 - (sl & 3)) & 3; z; z--) gj_buf_putc(&fb, 0);
            long long delta = (long long)fb.len - (long long)(nd->end - nd->off);
            if (fix_sizes(nd, w, u->len, delta) < 0) rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab);
            if (!rc && gj_edits_add(&ted[fidx], nd->off, nd->end, fb.data, fb.len) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
            gj_buf_free(&fb);
            break;
        }
        case UE_REBUILD: {
            /* protobuf / GameMaker values: collected, the file (or the hex text) is written again below */
            if (nd->kind == UN_INT && fabs(nv) > 9.2e18) { rc = rd_fail(err, err_sz, "out_of_range: %s can't hold that", lab); break; }
            if (nd->kind == UN_STR && (!ns || strlen(ns) > 1000000)) { rc = rd_fail(err, err_sz, "bad_value: %s needs text (not too long)", lab); break; }
            unode *host = NULL;
            for (unode *p2 = nd->parent; p2 && !host; p2 = p2->parent) if (p2->type && !strcmp(p2->type, "gmhex")) host = p2;
            size_t h = 0;
            while (h < nrbl && !(rbl[h].host == host && rbl[h].file == fidx)) h++;
            if (h == nrbl) { rbl[nrbl].host = host; rbl[nrbl].file = fidx; nrbl++; }
            if (rbl[h].n == rbl[h].cap) {
                size_t nc = rbl[h].cap ? rbl[h].cap * 2 : 8;
                uv_redit *ne2 = realloc(rbl[h].e, nc * sizeof *ne2);
                if (!ne2) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
                rbl[h].e = ne2;
                rbl[h].cap = nc;
            }
            rbl[h].e[rbl[h].n++] = (uv_redit){nd, is_intbool ? nb : nv, ns};
            if (nd->kind == UN_INT) stored = is_intbool ? nb : nearbyint(nv);
            break;
        }
        case UE_SQL: {
            /* a cell: an UPDATE of its row, made below on a copy of the database */
            unode *row = nd->parent, *tb = row ? row->parent : NULL;
            if (!row || !tb || !tb->key || !nd->key) { rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab); break; }
            uv_sql_edit *ne2 = realloc(sqled[fidx], (nsqled[fidx] + 1) * sizeof *ne2);
            if (!ne2) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
            sqled[fidx] = ne2;
            uv_sql_edit *se = &ne2[nsqled[fidx]++];
            memset(se, 0, sizeof *se);
            se->table = tb->key;
            se->column = nd->key;
            se->rowid = row->inum;
            se->kind = nd->kind == UN_STR ? UN_STR : nd->kind == UN_FLOAT ? UN_FLOAT : UN_INT;
            se->str = ns;
            se->num = nv;
            se->inum = is_intbool ? nb : (long long)llround(nv);
            if (nd->kind == UN_INT) stored = (double)se->inum;
            break;
        }
        case UE_MPACK:
        case UE_NRSTR: {
            /* nothing around it counts bytes: the value written again where it is */
            gj_buf tok;
            gj_buf_init(&tok);
            if (uv_bin_encode(&tok, nd, is_intbool, nv, nb, ns) < 0 || gj_edits_add(&ted[fidx], nd->off, nd->end, tok.data, tok.len) < 0) {
                gj_buf_free(&tok);
                rc = rd_fail(err, err_sz, "out_of_range: %s can't hold that", lab);
                break;
            }
            gj_buf_free(&tok);
            if (nd->kind == UN_INT) stored = is_intbool ? nb : nearbyint(nv);
            else if (nd->kind == UN_FLOAT && nd->width == 4) stored = (float)nv;
            else if (nd->kind == UN_BOOL) stored = nb;
            break;
        }
        case UE_FSTR:
        case UE_SOFT: {
            /* an Unreal FString (or a soft path's strings): the new text, then every size around it grows or shrinks
             * by the difference */
            if (!ns) { rc = rd_fail(err, err_sz, "bad_value: %s needs text", lab); break; }
            size_t sl = strlen(ns);
            if (sl > 1000) { rc = rd_fail(err, err_sz, "bad_value: %s is too long", lab); break; }
            gj_buf fb;
            gj_buf_init(&fb);
            int ok = 1;
            if (nd->enc == UE_FSTR) ok = fstr_put(&fb, ns, sl) == 0;
            else {
                if (ns[0] != '/' || strchr(ns, ':') || (size_t)nd->decimals > nd->end - nd->off) { gj_buf_free(&fb); rc = rd_fail(err, err_sz, "bad_value: %s needs a game path", lab); break; }
                if (nd->width == 3) {
                    /* UE5: the package and the asset as two strings */
                    const char *slash = strrchr(ns, '/');
                    const char *dot = slash ? strchr(slash, '.') : NULL;
                    size_t pl = dot ? (size_t)(dot - ns) : sl;
                    ok = fstr_put(&fb, ns, pl) == 0 && fstr_put(&fb, dot ? dot + 1 : "", dot ? strlen(dot + 1) : 0) == 0;
                } else ok = fstr_put(&fb, ns, sl) == 0;
                if (ok) gj_buf_put(&fb, u->data + nd->end - nd->decimals, nd->decimals);   /* the sub path as it was */
            }
            if (!ok) { gj_buf_free(&fb); rc = rd_fail(err, err_sz, "out_of_memory"); break; }
            long long delta = (long long)fb.len - (long long)(nd->end - nd->off);
            if (fix_sizes(nd, w, u->len, delta) < 0) rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab);
            if (!rc && gj_edits_add(&ted[fidx], nd->off, nd->end, fb.data, fb.len) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
            gj_buf_free(&fb);
            break;
        }
        default: rc = rd_fail(err, err_sz, "read_only: %s can't be changed", lab);
        }
        if (rc) break;
        /* remember what the re-read must show */
        want_t *wv = realloc(wants[fidx], (nwants[fidx] + 1) * sizeof *wv);
        if (!wv) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
        wants[fidx] = wv;
        wv[nwants[fidx]++] = (want_t){nd->hash, nd->kind, stored, ns};
        if (!first) gj_buf_putc(changed, ',');
        first = 0;
        gj_buf_puts(changed, "\"");
        gj_buf_esc(changed, lab);
        if (nd->kind == UN_BOOL || is_intbool) gj_buf_printf(changed, ": %s -> %s\"", nd->num != 0 ? "On" : "Off", nb ? "On" : "Off");
        else if (nd->kind == UN_STR) {
            /* a state picked from a tag's choices reads as its choice: "Cp 070 -> Completed" */
            size_t pl = 0;
            char word[128];
            const char *say = ns;
            if (tag_text(ns, &pl) && nd->str && strlen(nd->str) > pl && !strncmp(ns, nd->str, pl) && nd->str[pl] == '.') {
                humanize(ns + pl + 1, word, sizeof word);
                if (word[0]) say = word;
            }
            gj_buf_puts(changed, " -> ");
            gj_buf_esc(changed, say);
            gj_buf_puts(changed, "\"");
        }
        else if (nd->kind == UN_FLOAT) gj_buf_printf(changed, " %.6g -> %.6g\"", nd->num, stored);
        else gj_buf_printf(changed, " %.0f -> %.0f\"", nd->num, stored);
    }
    /* nested documents: their text with its edits, written back as the string that holds it */
    for (size_t h = 0; h < nnest; h++) {
        if (!rc) {
            unode *host = nest[h].host;
            int fidx = nest[h].file;
            uint8_t *nt = NULL;
            size_t nl = 0;
            if (gj_edits_apply(&nest[h].e, (const uint8_t *)host->str, strlen(host->str), &nt, &nl) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
            gj_buf fb;
            gj_buf_init(&fb);
            if (!rc && (nl > 256 * 1024 || fstr_put(&fb, (const char *)nt, nl) < 0)) rc = rd_fail(err, err_sz, "bad_value: the settings text is too long");
            long long delta = (long long)fb.len - (long long)(host->end - host->off);
            if (!rc && fix_sizes(host, work[fidx], s.f[fidx].len, delta) < 0) rc = rd_fail(err, err_sz, "read_only: these settings can't be changed");
            if (!rc && gj_edits_add(&ted[fidx], host->off, host->end, fb.data, fb.len) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
            gj_buf_free(&fb);
            free(nt);
        }
        gj_edits_free(&nest[h].e);
    }
    /* hex values (GameMaker ds data in a settings / JSON text): written again, as hex, in the token that holds them */
    for (size_t h = 0; h < nrbl && !rc; h++) {
        unode *host = rbl[h].host;
        if (!host) continue;
        ufile *u = &s.f[rbl[h].file];
        size_t q = host->decimals ? 1 : 0;
        uint8_t *bin = NULL;
        size_t bn = 0;
        int up = 0;
        gj_buf nb2, hx;
        gj_buf_init(&nb2);
        gj_buf_init(&hx);
        if (uv_gm_unhex(u->data + host->off + q, host->end - host->off - 2 * q, &bin, &bn, &up) < 0 || uv_gm_rebuild(host, bin, bn, rbl[h].e, rbl[h].n, &nb2) < 0)
            rc = rd_fail(err, err_sz, "out_of_range: the value can't hold that");
        else {
            if (q) gj_buf_putc(&hx, (char)u->data[host->off]);
            uv_gm_hex(&hx, (const uint8_t *)nb2.data, nb2.len, host->bit & 1);
            if (q) gj_buf_putc(&hx, (char)u->data[host->off]);
            if (gj_edits_add(&ted[rbl[h].file], host->off, host->end, hx.data, hx.len) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
        }
        free(bin);
        gj_buf_free(&nb2);
        gj_buf_free(&hx);
    }
    rd_file *o = calloc(s.nf + 1, sizeof *o);
    uint8_t **zfin = calloc(s.nf + 1, sizeof *zfin);        /* changed zip entries' files, until their zip is made again */
    size_t *zlen = calloc(s.nf + 1, sizeof *zlen);
    size_t no = 0;
    if (!zfin || !zlen) rc = rc ? rc : rd_fail(err, err_sz, "out_of_memory");
    for (size_t fi = 0; fi < s.nf && !rc && o; fi++) {
        if (!work[fi]) continue;
        ufile *u = &s.f[fi];
        uint8_t *content = work[fi];
        size_t clen = u->len;
        if (nsqled[fi]) {
            /* a database: the edits as UPDATEs, the whole file written again */
            uint8_t *t2 = NULL;
            size_t n2 = 0;
            char e2[160];
            if (uv_sql_apply(u->data, u->len, sqled[fi], nsqled[fi], &t2, &n2, e2, sizeof e2) < 0) { rc = rd_fail(err, err_sz, "read_only: %s", e2); break; }
            free(content);
            work[fi] = content = t2;
            clen = n2;
        }
        for (size_t h = 0; h < nrbl && !rc; h++) {
            if (rbl[h].host || rbl[h].file != (int)fi) continue;
            /* protobuf / GameMaker: the file written again from its tree (numbers in place are already in content) */
            gj_buf nb2;
            gj_buf_init(&nb2);
            int r = u->fmt == UF_PB ? uv_pb_rebuild(u->tree.root, content, clen, rbl[h].e, rbl[h].n, &nb2) : u->fmt == UF_GM ? uv_gm_rebuild(u->tree.root, content, clen, rbl[h].e, rbl[h].n, &nb2) : -1;
            if (r < 0 || !nb2.data) { gj_buf_free(&nb2); rc = rd_fail(err, err_sz, "out_of_range: the value can't hold that"); break; }
            uint8_t *t2 = malloc(nb2.len + 1);
            if (!t2) { gj_buf_free(&nb2); rc = rd_fail(err, err_sz, "out_of_memory"); break; }
            memcpy(t2, nb2.data, nb2.len);
            clen = nb2.len;
            gj_buf_free(&nb2);
            free(content);
            work[fi] = content = t2;
        }
        if (rc) break;
        if (ted[fi].n) {
            uint8_t *t2 = NULL;
            size_t n2 = 0;
            if (gj_edits_apply(&ted[fi], content, u->len, &t2, &n2) < 0) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
            free(content);
            work[fi] = content = t2;
            clen = n2;
        }
        uint8_t *final = NULL;
        size_t flen = 0;
        if (rewrap(u, content, clen, &final, &flen) < 0) { rc = rd_fail(err, err_sz, "out_of_memory"); break; }
        if (u->zip1) { zfin[fi] = final; zlen[fi] = flen; continue; }        /* checked with its zip below */
        /* read it again: only the edited values may differ */
        rd_file nf = {u->src->key, final, flen};
        uscan s2;
        if (scan(&nf, 1, &s2) < 0) { free(final); rc = rd_fail(err, err_sz, "out_of_memory"); break; }
        const char *why = "the new file couldn't be read";
        int ok = s2.f[0].fmt == u->fmt && s2.f[0].tree.root && same_tree(u->tree.root, s2.f[0].tree.root, wants[fi], nwants[fi], 0, &why);
        scan_free(&s2);
        if (!ok) { free(final); rc = rd_fail(err, err_sz, "verify_failed: %s: %s, nothing was written", u->src->key, why); break; }
        o[no].key = strdup(u->src->key);
        o[no].data = final;
        o[no].len = flen;
        no++;
    }
    /* zips with changed entries: made again with the new files, read again, every entry compared */
    for (size_t zi = 0; zi < s.nz && !rc && o; zi++) {
        uzip *zp = &s.zips[zi];
        const uint8_t **nd = calloc(zp->z.ne, sizeof *nd);
        size_t *nl = calloc(zp->z.ne, sizeof *nl);
        int any = 0;
        for (size_t k = 0; nd && nl && k < zp->count; k++) {
            size_t fi = zp->first + k;
            if (!zfin[fi]) continue;
            nd[s.f[fi].zent] = zfin[fi];
            nl[s.f[fi].zent] = zlen[fi];
            any = 1;
        }
        uint8_t *zb = NULL;
        size_t zn = 0;
        if (!nd || !nl) rc = rd_fail(err, err_sz, "out_of_memory");
        else if (any && uv_zip_rebuild(&zp->z, nd, nl, &zb, &zn) < 0) rc = rd_fail(err, err_sz, "read_only: %s can't be packed again", zp->src->key);
        else if (any) {
            rd_file nf = {zp->src->key, zb, zn};
            uscan s2;
            const char *why = "the new zip couldn't be read";
            int ok = 0;
            if (scan(&nf, 1, &s2) < 0) { free(zb); rc = rd_fail(err, err_sz, "out_of_memory"); }
            else {
                ok = s2.nz == 1 && s2.zips[0].count == zp->count;
                for (size_t k = 0; ok && k < zp->count; k++) {
                    const ufile *a = &s.f[zp->first + k], *b = &s2.f[k];
                    ok = b->fmt == a->fmt && b->zent == a->zent;
                    if (ok && a->fmt) ok = b->tree.root && same_tree(a->tree.root, b->tree.root, wants[zp->first + k], nwants[zp->first + k], 0, &why);
                    else if (ok) ok = a->src->len == b->src->len && (!a->src->data || (b->src->data && !memcmp(a->src->data, b->src->data, a->src->len)));
                }
                scan_free(&s2);
                if (!ok) { free(zb); rc = rd_fail(err, err_sz, "verify_failed: %s: %s, nothing was written", zp->src->key, why); }
                else { o[no].key = strdup(zp->src->key); o[no].data = zb; o[no].len = zn; no++; }
            }
        }
        free(nd);
        free(nl);
    }
    for (size_t i = 0; zfin && i < s.nf; i++) free(zfin[i]);
    free(zfin);
    free(zlen);
    for (size_t i = 0; rbl && i < nrbl; i++) free(rbl[i].e);
    free(rbl);
    for (size_t i = 0; sqled && i < s.nf; i++) free(sqled[i]);
    free(sqled);
    free(nsqled);
    for (size_t i = 0; i < s.nf; i++) {
        if (work) free(work[i]);
        if (ted) gj_edits_free(&ted[i]);
        if (wants) free(wants[i]);
    }
    free(work);
    free(ted);
    free(wants);
    free(nwants);
    free(ed);
    scan_free(&s);
    if (rc || !o) { if (o) rd_files_free(o, no); else free(o); return rc ? rc : -1; }
    *outs = o;
    *n_out = no;
    return 0;
}

/* ---------------------------------------------------------------- detail groups (games with their own editor) */
typedef struct { const char *key; const char *vals[64]; int n, seen; } kvals;

static void collect_kvals(const unode *n, kvals *kv, size_t *nkv, size_t cap, int depth) {
    if (depth > 64) return;
    if (n->kind == UN_STR && n->key && n->str && n->str[0] && strlen(n->str) <= 200) {
        size_t i = 0;
        while (i < *nkv && strcmp(kv[i].key, n->key)) i++;
        if (i == *nkv && *nkv < cap) { kv[i].key = n->key; kv[i].n = 0; kv[i].seen = 0; (*nkv)++; }
        if (i < *nkv) {
            kv[i].seen++;
            int have = 0;
            for (int k = 0; k < kv[i].n && !have; k++) have = !strcmp(kv[i].vals[k], n->str);
            if (!have && kv[i].n < 64) kv[i].vals[kv[i].n++] = n->str;
        }
    }
    for (uint32_t i = 0; i < n->nkids; i++) collect_kvals(n->kids[i], kv, nkv, cap, depth + 1);
}

static int skipped(const char *key, const char *const *skip, size_t nskip) {
    if (!key) return 0;
    for (size_t i = 0; i < nskip; i++) if (!strcmp(key, skip[i])) return 1;
    return 0;
}

static void detail_leaves(const unode *n, int file, const char *const *skip, size_t nskip, const kvals *kv, size_t nkv,
                          const uv_keylist *kl, size_t nkl, gj_buf *o, int *nf, int depth) {
    if (depth > 6 || *nf >= 290) return;
    for (uint32_t i = 0; i < n->nkids && *nf < 290; i++) {
        const unode *c = n->kids[i];
        if (depth == 0 && skipped(c->key, skip, nskip)) continue;      /* only the element's own keys */
        if (c->kind == UN_OBJ || c->kind == UN_ARR) { detail_leaves(c, file, skip, nskip, kv, nkv, kl, nkl, o, nf, depth + 1); continue; }
        int num = (c->kind == UN_INT || c->kind == UN_FLOAT || c->kind == UN_BOOL) && c->enc != UE_NONE && !c->readonly;
        int txt = c->kind == UN_STR && !c->readonly && STR_ENC(c->enc);
        if (!num && !txt) continue;
        ucand u;
        memset(&u, 0, sizeof u);
        u.n = (unode *)c;
        u.file = file;
        label_of(c, u.label, sizeof u.label);
        char pt[200];
        path_text(c, pt, sizeof pt);
        snprintf(u.desc, sizeof u.desc, "%s.", pt);
        if (strlen(u.desc) > 120) { size_t q = 117; while (q > 0 && ((unsigned char)u.desc[q] & 0xC0) == 0x80) q--; memcpy(u.desc + q, "...", 4); }
        const kvals *k = NULL;
        for (size_t q = 0; q < nkv && c->key; q++) if (!strcmp(kv[q].key, c->key)) k = &kv[q];
        /* one value per element (serial numbers, ids): not a choice; a single enum value: left to Save Data */
        int ident = k && k->n >= 3 && k->n == k->seen;
        const char *list = NULL;
        for (size_t q = 0; q < nkl && txt && c->key; q++) if (!strcmp(kl[q].key, c->key)) list = kl[q].list_id;
        if (!num && !list && !(k && k->n >= 2 && !ident) && c->str && strstr(c->str, "::")) continue;
        if (*nf) gj_buf_putc(o, ',');
        if (num) { field_json(o, &u, 0); (*nf)++; continue; }
        gj_buf_printf(o, "{\"id\":\"u.%d.%08x\",\"label\":\"", file, c->hash);
        gj_buf_esc(o, u.label);
        if (list) {
            /* the game's own list (a catalog), shared by every field that takes it */
            gj_buf_puts(o, "\",\"type\":\"enum\",\"value\":\"");
            gj_buf_esc(o, c->str ? c->str : "");
            gj_buf_puts(o, "\",\"list\":\"");
            gj_buf_esc(o, list);
            gj_buf_puts(o, "\"");
        } else if (k && k->n >= 2 && !ident) {
            gj_buf_puts(o, "\",\"type\":\"enum\",\"value\":\"");
            gj_buf_esc(o, c->str ? c->str : "");
            gj_buf_puts(o, "\",\"options\":[");
            for (int q = 0; q < k->n; q++) {
                char lab[64];
                clean_name(k->vals[q], lab, sizeof lab);
                gj_buf_printf(o, "%s{\"value\":\"", q ? "," : "");
                gj_buf_esc(o, k->vals[q]);
                gj_buf_puts(o, "\",\"label\":\"");
                gj_buf_esc(o, lab[0] ? lab : k->vals[q]);
                gj_buf_puts(o, "\"}");
            }
            gj_buf_puts(o, "]");
        } else {
            gj_buf_puts(o, "\",\"type\":\"string\",\"value\":\"");
            gj_buf_esc(o, c->str ? c->str : "");
            gj_buf_puts(o, "\",\"maxLength\":64");
        }
        gj_buf_puts(o, ",\"desc\":\"");
        gj_buf_esc(o, u.desc);
        gj_buf_puts(o, "\",\"experimental\":true,\"readonly\":false}");
        (*nf)++;
    }
}

void uv_clean_name(const char *v, char *out, size_t cap) { clean_name(v, out, cap); }

int uv_detail_group(const rd_file *files, size_t n, const char *name, const char *const *roots, size_t nroots,
                    const char *const *skip, size_t nskip, const uv_keylist *lists, size_t nlists, gj_buf *out, int *n_fields,
                    char *err, size_t err_sz) {
    uscan s;
    *n_fields = 0;
    if (scan(files, n, &s) < 0) return rd_fail(err, err_sz, "out_of_memory");
    size_t cap = 512, nkv = 0;
    kvals *kv = calloc(cap, sizeof *kv);
    if (!kv) { scan_free(&s); return rd_fail(err, err_sz, "out_of_memory"); }
    for (size_t f = 0; f < s.nf; f++) if (s.f[f].tree.root) collect_kvals(s.f[f].tree.root, kv, &nkv, cap, 0);
    gj_buf fields;
    gj_buf_init(&fields);
    int nf = 0;
    for (size_t f = 0; f < s.nf; f++) {
        if (!s.f[f].tree.root) continue;
        for (size_t r = 0; r < nroots; r++) {
            /* the root: keys separated by "/" */
            const unode *node = s.f[f].tree.root;
            char path[256];
            snprintf(path, sizeof path, "%s", roots[r]);
            for (char *tok = strtok(path, "/"); tok && node; tok = strtok(NULL, "/")) {
                const unode *next = NULL;
                for (uint32_t i = 0; i < node->nkids && !next; i++) if (node->kids[i]->key && !strcmp(node->kids[i]->key, tok)) next = node->kids[i];
                node = next;
            }
            if (!node) continue;
            for (uint32_t e = 0; e < node->nkids; e++) detail_leaves(node->kids[e], (int)f, skip, nskip, kv, nkv, lists, nlists, &fields, &nf, 0);
        }
    }
    if (nf) {
        gj_buf_puts(out, "{\"name\":\"");
        gj_buf_esc(out, name);
        gj_buf_puts(out, "\",\"fields\":[");
        gj_buf_put(out, fields.data, fields.len);
        gj_buf_puts(out, "]}");
    }
    *n_fields = nf;
    gj_buf_free(&fields);
    free(kv);
    scan_free(&s);
    return 0;
}

/* ---------------------------------------------------------------- the value finder's view of a file */
/* The value finder searches a file's bytes. A file kept compressed or encoded (gzip, zlib, LZ4, base64, XOR...) is
 * searched as its unpacked bytes and packed again after a change. Zip containers are searched as they are. Base64 and
 * hex text are taken here even when what they hold isn't a format this editor reads. */

/* the whole file as hex digits of one case (a line ending after them allowed): 0 and the bytes, else -1 */
static int fv_hex(const uint8_t *d, size_t n, uint8_t **o, size_t *on, ulayer *L) {
    size_t e = n;
    if (e && d[e - 1] == '\n') e -= e > 1 && d[e - 2] == '\r' ? 2 : 1;
    if (e < 32 || e % 2) return -1;
    int up = 0, low = 0;
    for (size_t i = 0; i < e; i++) {
        uint8_t c = d[i];
        if (c >= 'a' && c <= 'f') low = 1;
        else if (c >= 'A' && c <= 'F') up = 1;
        else if (c < '0' || c > '9') return -1;
    }
    if (up && low) return -1;
    uint8_t *b = malloc(e / 2);
    if (!b) return -1;
    for (size_t i = 0; i < e / 2; i++) {
        uint8_t h = d[2 * i], l = d[2 * i + 1];
        h = h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10;
        l = l <= '9' ? l - '0' : (l | 0x20) - 'a' + 10;
        b[i] = (uint8_t)(h << 4 | l);
    }
    L->kind = UC_HEX;
    L->line = up;
    L->trail_nl = e < n;
    L->crlf = n - e == 2;
    *o = b;
    *on = e / 2;
    return 0;
}

/* the file as the finder sees it: 1 with *u its packed view (scan's, or one made in lone), 0 searched as it is */
static int fv_open(const rd_file *f, uscan *s, ufile *lone, const ufile **u) {
    *u = NULL;
    memset(lone, 0, sizeof *lone);
    if (scan(f, 1, s) < 0) return -1;
    if (s->nf != 1 || s->f[0].zip1) return 0;
    if (s->f[0].nl > 0) { if (!s->f[0].data || !s->f[0].len) return 0; *u = &s->f[0]; return 1; }
    if (s->f[0].tree.root || !f->data || !printable(f->data, f->len)) return 0;
    ulayer L;
    memset(&L, 0, sizeof L);
    L.in = f->data;
    L.in_len = f->len;
    uint8_t *o = NULL;
    size_t on = 0;
    if (fv_hex(f->data, f->len, &o, &on, &L) < 0) {
        memset(&L, 0, sizeof L);
        L.in = f->data;
        L.in_len = f->len;
        o = f->len >= 32 ? b64_decode(f->data, f->len, &on, &L) : NULL;
        if (!o || !on) { free(o); return 0; }
        L.kind = UC_B64;
    }
    lone->src = f;
    lone->layers[0] = L;
    lone->nl = 1;
    lone->owned[0] = o;
    lone->nowned = 1;
    lone->data = o;
    lone->len = on;
    *u = lone;
    return 1;
}

static void fv_close(uscan *s, ufile *lone) {
    scan_free(s);
    for (int k = 0; k < lone->nowned; k++) free(lone->owned[k]);
}

int uv_unwrap_file(const rd_file *f, uint8_t **plain, size_t *plen) {
    *plain = NULL;
    *plen = 0;
    uscan s;
    ufile lone;
    const ufile *u;
    int rc = fv_open(f, &s, &lone, &u);
    const int opened = rc >= 0;
    if (rc == 1) {
        uint8_t *d = malloc(u->len);
        if (!d) rc = -1;
        else { memcpy(d, u->data, u->len); *plain = d; *plen = u->len; }
    }
    if (opened) fv_close(&s, &lone);
    return rc;
}

int uv_rewrap_file(const rd_file *f, const uint8_t *plain, size_t plen, uint8_t **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    uscan s;
    ufile lone;
    const ufile *u;
    int open = fv_open(f, &s, &lone, &u);
    if (open < 0) return -1;
    int rc = -1;
    uint8_t *packed = NULL;
    size_t pl = 0;
    if (open == 1 && rewrap(u, plain, plen, &packed, &pl) == 0 && packed) {
        /* read it again: the same layers must give back exactly these bytes */
        rd_file chk = {f->key, packed, pl};
        uscan s2;
        ufile lone2;
        const ufile *u2;
        int o2 = fv_open(&chk, &s2, &lone2, &u2);
        if (o2 == 1 && u2->nl == u->nl && u2->len == plen && !memcmp(u2->data, plain, plen)) {
            rc = 0;
            for (int k = 0; k < u->nl; k++) if (u2->layers[k].kind != u->layers[k].kind) rc = -1;
        }
        if (o2 >= 0) fv_close(&s2, &lone2);
    }
    fv_close(&s, &lone);
    if (rc) { free(packed); return -1; }
    *out = packed;
    *out_len = pl;
    return 0;
}
