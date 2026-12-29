/* LZString: see uv_lzs.h. A line-for-line port of lz-string's _compress / _decompress (6 bits per base64 character). */
#include <stdlib.h>
#include <string.h>

#include "uv_lzs.h"

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=";

typedef struct { uint16_t *v; size_t n, cap; } u16v;

static int u16_push(u16v *a, const uint16_t *s, size_t k) {
    if (a->n + k > a->cap) {
        size_t c = a->cap ? a->cap : 1024;
        while (c < a->n + k) c *= 2;
        if (c > (size_t)256 * 1024 * 1024) return -1;
        uint16_t *nv = realloc(a->v, c * sizeof *nv);
        if (!nv) return -1;
        a->v = nv;
        a->cap = c;
    }
    memcpy(a->v + a->n, s, k * sizeof *s);
    a->n += k;
    return 0;
}

/* a[at .. at+k) appended to a itself (indexes, since growing may move it) */
static int u16_push_self(u16v *a, size_t at, size_t k) {
    if (a->n + k > a->cap) {
        size_t c = a->cap ? a->cap : 1024;
        while (c < a->n + k) c *= 2;
        if (c > (size_t)256 * 1024 * 1024) return -1;
        uint16_t *nv = realloc(a->v, c * sizeof *nv);
        if (!nv) return -1;
        a->v = nv;
        a->cap = c;
    }
    memmove(a->v + a->n, a->v + at, k * sizeof *a->v);
    a->n += k;
    return 0;
}

/* UTF-16 units -> UTF-8 */
static uint8_t *utf8_of(const uint16_t *u, size_t n, size_t *out_n) {
    uint8_t *o = malloc(n * 3 + 1);
    if (!o) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00); i++; }
        if (c < 0x80) o[w++] = (uint8_t)c;
        else if (c < 0x800) { o[w++] = (uint8_t)(0xC0 | c >> 6); o[w++] = (uint8_t)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { o[w++] = (uint8_t)(0xE0 | c >> 12); o[w++] = (uint8_t)(0x80 | ((c >> 6) & 0x3F)); o[w++] = (uint8_t)(0x80 | (c & 0x3F)); }
        else { o[w++] = (uint8_t)(0xF0 | c >> 18); o[w++] = (uint8_t)(0x80 | ((c >> 12) & 0x3F)); o[w++] = (uint8_t)(0x80 | ((c >> 6) & 0x3F)); o[w++] = (uint8_t)(0x80 | (c & 0x3F)); }
    }
    o[w] = 0;
    *out_n = w;
    return o;
}

/* UTF-8 -> UTF-16 units */
static uint16_t *utf16_of(const uint8_t *s, size_t n, size_t *out_n) {
    uint16_t *o = malloc((n + 1) * 2 * sizeof *o);
    if (!o) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        uint32_t c = s[i];
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) c &= 0x3Fu >> extra;
        i++;
        for (int x = 0; x < extra && i < n; x++, i++) c = c << 6 | (s[i] & 0x3F);
        if (c >= 0x10000) { c -= 0x10000; o[w++] = (uint16_t)(0xD800 + (c >> 10)); o[w++] = (uint16_t)(0xDC00 + (c & 0x3FF)); }
        else o[w++] = (uint16_t)c;
    }
    *out_n = w;
    return o;
}

/* ---------------------------------------------------------------- decompress */
typedef struct { const uint8_t *in; size_t n; int val, position, index, bad; } bits_t;

static int b64v(uint8_t c) {
    const char *p = c ? strchr(B64, c) : NULL;
    return p && c != '=' ? (int)(p - B64) : (c == '=' ? 0 : -1);
}

static int next_value(bits_t *b, size_t index) {
    if (index >= b->n) return 0;
    int v = b64v(b->in[index]);
    if (v < 0) { b->bad = 1; return 0; }
    return v;
}

static uint32_t read_bits(bits_t *b, int count) {
    uint32_t bits = 0, power = 1;
    for (int i = 0; i < count; i++) {
        int resb = b->val & b->position;
        b->position >>= 1;
        if (b->position == 0) { b->position = 32; b->val = next_value(b, (size_t)b->index++); }
        bits |= (resb > 0 ? 1u : 0u) * power;
        power <<= 1;
    }
    return bits;
}

typedef struct { size_t at, len; } entry_t;

uint8_t *uv_lzs_decode_b64(const uint8_t *in, size_t n, size_t *out_n) {
    while (n && (in[n - 1] == '\n' || in[n - 1] == '\r')) n--;
    if (n < 4) return NULL;
    for (size_t i = 0; i < n; i++) if (b64v(in[i]) < 0) return NULL;
    bits_t b = {in, n, 0, 32, 1, 0};
    b.val = next_value(&b, 0);
    u16v pool = {0}, out = {0};
    entry_t *dict = NULL;
    size_t dn = 0, dcap = 0;
    uint8_t *res = NULL;
    int enlarge = 4, numbits = 3;
    size_t dict_size = 4;
#define ADD_ENTRY(AT, LEN) do { \
        if (dn == dcap) { size_t c2 = dcap ? dcap * 2 : 4096; entry_t *nd = realloc(dict, c2 * sizeof *nd); if (!nd) goto done; dict = nd; dcap = c2; } \
        dict[dn++] = (entry_t){(AT), (LEN)}; } while (0)
    /* 0, 1, 2 are the codes, not strings */
    ADD_ENTRY(0, 0); ADD_ENTRY(0, 0); ADD_ENTRY(0, 0);
    uint32_t next = read_bits(&b, 2);
    uint16_t c;
    if (next == 2) goto done;
    if (next > 1) goto done;
    c = (uint16_t)read_bits(&b, next == 0 ? 8 : 16);
    if (u16_push(&pool, &c, 1) < 0) goto done;
    ADD_ENTRY(pool.n - 1, 1);                                      /* dictionary[3] */
    size_t w_at = pool.n - 1, w_len = 1;
    if (u16_push(&out, &c, 1) < 0) goto done;
    for (;;) {
        if ((size_t)b.index > n || b.bad) goto done;
        uint32_t code = read_bits(&b, numbits);
        if (code == 0 || code == 1) {
            uint16_t ch = (uint16_t)read_bits(&b, code == 0 ? 8 : 16);
            if (u16_push(&pool, &ch, 1) < 0) goto done;
            ADD_ENTRY(pool.n - 1, 1);
            code = (uint32_t)(dict_size++);
            enlarge--;
        } else if (code == 2) {
            res = utf8_of(out.v, out.n, out_n);
            goto done;
        }
        if (enlarge == 0) { enlarge = 1 << numbits; numbits++; }
        size_t e_at, e_len;
        if (code < dn && code >= 3) { e_at = dict[code].at; e_len = dict[code].len; }
        else if (code == dict_size) {
            /* w + w[0] */
            size_t start = pool.n;
            if (u16_push_self(&pool, w_at, w_len) < 0 || u16_push_self(&pool, w_at, 1) < 0) goto done;
            e_at = start;
            e_len = w_len + 1;
        } else goto done;
        if (u16_push(&out, pool.v + e_at, e_len) < 0) goto done;
        /* dictionary: w + entry[0] */
        size_t start = pool.n;
        uint16_t first = pool.v[e_at];
        if (u16_push_self(&pool, w_at, w_len) < 0 || u16_push(&pool, &first, 1) < 0) goto done;
        ADD_ENTRY(start, w_len + 1);
        dict_size++;
        enlarge--;
        w_at = e_at;
        w_len = e_len;
        if (enlarge == 0) { enlarge = 1 << numbits; numbits++; }
    }
#undef ADD_ENTRY
done:
    free(pool.v);
    free(out.v);
    free(dict);
    return res;
}

/* ---------------------------------------------------------------- compress */
typedef struct { uint8_t *v; size_t n, cap; int val, pos, bad; } out_t;

static void put_char(out_t *o, int v) {
    if (o->n + 4 >= o->cap) {
        size_t c = o->cap ? o->cap * 2 : 4096;
        uint8_t *nv = realloc(o->v, c);
        if (!nv) { o->bad = 1; return; }
        o->v = nv;
        o->cap = c;
    }
    o->v[o->n++] = (uint8_t)B64[v];
}
static void write_bit(out_t *o, int bit) {
    o->val = (o->val << 1) | (bit & 1);
    if (o->pos == 5) { o->pos = 0; put_char(o, o->val); o->val = 0; }
    else o->pos++;
}
static void write_bits(out_t *o, uint32_t value, int count) {
    for (int i = 0; i < count; i++) { write_bit(o, (int)(value & 1)); value >>= 1; }
}

/* the dictionary: (prefix code, next unit) -> code; codes of single units by unit */
typedef struct { uint32_t prefix; uint16_t ch; uint32_t code; } slot_t;
typedef struct { slot_t *s; size_t cap, n; } table_t;

static size_t th(uint32_t p, uint16_t c, size_t cap) { return (size_t)((p * 2654435761u) ^ (c * 40503u)) & (cap - 1); }
static int t_find(const table_t *t, uint32_t p, uint16_t c, uint32_t *code) {
    for (size_t i = th(p, c, t->cap);; i = (i + 1) & (t->cap - 1)) {
        if (!t->s[i].code) return 0;
        if (t->s[i].prefix == p && t->s[i].ch == c) { *code = t->s[i].code; return 1; }
    }
}
static int t_put(table_t *t, uint32_t p, uint16_t c, uint32_t code) {
    if ((t->n + 1) * 2 > t->cap) {
        size_t nc = t->cap * 2;
        slot_t *ns = calloc(nc, sizeof *ns);
        if (!ns) return -1;
        for (size_t i = 0; i < t->cap; i++) if (t->s[i].code) {
            size_t k = th(t->s[i].prefix, t->s[i].ch, nc);
            while (ns[k].code) k = (k + 1) & (nc - 1);
            ns[k] = t->s[i];
        }
        free(t->s);
        t->s = ns;
        t->cap = nc;
    }
    size_t i = th(p, c, t->cap);
    while (t->s[i].code) i = (i + 1) & (t->cap - 1);
    t->s[i] = (slot_t){p, c, code};
    t->n++;
    return 0;
}

int uv_lzs_encode_b64(const uint8_t *text, size_t n8, uint8_t **out, size_t *out_n) {
    size_t n;
    uint16_t *u = utf16_of(text, n8, &n);
    if (!u) return -1;
    out_t o = {0};
    table_t t = {calloc(4096, sizeof(slot_t)), 4096, 0};
    /* single units: their code, and whether it still has to be sent (dictionaryToCreate) */
    uint32_t *single = calloc(65536, sizeof *single);
    uint8_t *to_create = calloc(65536, 1);
    int rc = -1;
    if (!t.s || !single || !to_create) goto fail;
    uint32_t dict_size = 3, enlarge = 2;
    int numbits = 2;
    /* w: a code (0 = empty); w_single: w is one unit not yet sent */
    uint32_t w = 0;
    int w_unit = -1;
#define EMIT_W() do { \
        if (w_unit >= 0 && to_create[w_unit]) { \
            if (w_unit < 256) { write_bits(&o, 0, numbits); write_bits(&o, (uint32_t)w_unit, 8); } \
            else { write_bits(&o, 1, numbits); write_bits(&o, (uint32_t)w_unit, 16); } \
            enlarge--; \
            if (enlarge == 0) { enlarge = 1u << numbits; numbits++; } \
            to_create[w_unit] = 0; \
        } else write_bits(&o, w, numbits); \
        enlarge--; \
        if (enlarge == 0) { enlarge = 1u << numbits; numbits++; } } while (0)
    for (size_t i = 0; i < n; i++) {
        uint16_t c = u[i];
        if (!single[c]) { single[c] = dict_size++; to_create[c] = 1; }
        uint32_t wc;
        if (!w) { w = single[c]; w_unit = c; continue; }
        if (t_find(&t, w, c, &wc)) { w = wc; w_unit = -1; continue; }
        EMIT_W();
        if (t_put(&t, w, c, dict_size++) < 0) goto fail;
        w = single[c];
        w_unit = c;
    }
    if (w) EMIT_W();
#undef EMIT_W
    write_bits(&o, 2, numbits);
    for (;;) {                                                    /* flush the last character */
        o.val <<= 1;
        if (o.pos == 5) { put_char(&o, o.val); break; }
        o.pos++;
    }
    if (o.bad) goto fail;
    while (o.n % 4) put_char(&o, 64);                             /* '=' padding */
    if (o.bad) goto fail;
    *out = o.v;
    *out_n = o.n;
    o.v = NULL;
    rc = 0;
fail:
    free(o.v);
    free(t.s);
    free(single);
    free(to_create);
    free(u);
    return rc;
}
