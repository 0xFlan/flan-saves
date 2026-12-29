/* The universal editor's Protocol Buffers reader (uv_tree.h): the wire format with no schema, as many games and
 * services keep their data. Fields are named by number ("field 3", repeated ones by index).
 *
 * Detection is strict, because any bytes can be parsed some way: the whole file must be fields (wire types 0, 1, 2, 5;
 * numbers 1 .. 2^29-1) that end exactly, at least three of them, not text. A length-delimited field is a nested message
 * only if it parses exactly and does not read as text; else text (UTF-8) or bytes (shown only).
 * Varints (UE_REBUILD) and text are written again with every length around them (uv_pb_rebuild); fixed32 / fixed64
 * are numbers written in place (UE_LE), shown as floats when they plausibly are. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_tree.h"

#define PB_DEPTH 12

typedef struct { utree *t; const uint8_t *d; size_t fields; int build; } pb_t;

static int varint(const uint8_t *d, size_t *p, size_t end, uint64_t *v) {
    uint64_t x = 0;
    for (int i = 0; i < 10; i++) {
        if (*p >= end) return -1;
        uint8_t b = d[(*p)++];
        if (i == 9 && b > 1) return -1;
        x |= (uint64_t)(b & 0x7f) << (7 * i);
        if (!(b & 0x80)) { *v = x; return 0; }
    }
    return -1;
}

/* valid UTF-8 text a person wrote: no control characters but tab / newline / return, not starting with one */
static int is_text(const uint8_t *s, size_t n) {
    if (!n || s[0] < 32) return 0;
    for (size_t i = 0; i < n;) {
        uint8_t c = s[i];
        if (c < 32 && c != '\t' && c != '\n' && c != '\r') return 0;
        if (c == 127) return 0;
        int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || i + 1 + (size_t)k > n) return 0;
        for (int q = 1; q <= k; q++) if ((s[i + (size_t)q] & 0xC0) != 0x80) return 0;
        if (k == 1 && c < 0xC2) return 0;
        i += 1 + (size_t)k;
    }
    return 1;
}

/* is [p, end) a message: exactly fields, none of wire type 3 / 4, numbers in range; *nf: fields counted (nested too) */
static int pb_check(const uint8_t *d, size_t p, size_t end, int depth, size_t *nf, size_t budget) {
    if (depth > PB_DEPTH) return 0;
    size_t cnt = 0;
    while (p < end) {
        uint64_t tag, v;
        if (varint(d, &p, end, &tag) < 0) return 0;
        uint64_t num = tag >> 3;
        int wt = (int)(tag & 7);
        if (num < 1 || num >= (1u << 29)) return 0;
        if (wt == 0) { if (varint(d, &p, end, &v) < 0) return 0; }
        else if (wt == 1) { if (end - p < 8) return 0; p += 8; }
        else if (wt == 5) { if (end - p < 4) return 0; p += 4; }
        else if (wt == 2) {
            if (varint(d, &p, end, &v) < 0 || v > end - p) return 0;
            size_t sub = 0;
            if (!is_text(d + p, (size_t)v) && v && pb_check(d, p, p + (size_t)v, depth + 1, &sub, budget)) *nf += sub;
            p += (size_t)v;
        } else return 0;
        cnt++;
        if (++*nf > budget) return 0;
    }
    return cnt > 0 || depth > 0;
}

static unode *pb_leaf_num(pb_t *g, unode *parent, const char *key, int32_t index, size_t off, int width, int flt, size_t tag_at) {
    unode *n = un_new(g->t, parent, key, index, flt ? UN_FLOAT : UN_INT);
    if (!n) return NULL;
    const uint8_t *q = g->d + off;
    n->enc = UE_LE;
    n->width = (uint8_t)width;
    n->off = off;
    n->end = off + (size_t)width;
    n->size2_at = (int64_t)tag_at;
    if (flt) {
        if (width == 4) { uint32_t b = rd_le32(q); float f; memcpy(&f, &b, 4); n->num = f; }
        else { uint64_t b = rd_le64(q); double x; memcpy(&x, &b, 8); n->num = x; }
    } else {
        uint64_t u = width == 4 ? rd_le32(q) : rd_le64(q);
        n->unum = u;
        n->inum = (long long)u;
        n->num = (double)u;
    }
    return n;
}

static int plausible_float(const uint8_t *q, int w) {
    if (w == 4) { uint32_t b = rd_le32(q), ex = (b >> 23) & 0xff; return ex >= 103 && ex <= 166; }
    uint64_t b = rd_le64(q);
    uint32_t ex = (uint32_t)((b >> 52) & 0x7ff);
    return ex >= 983 && ex <= 1063;
}

typedef struct { uint64_t num; int wt; size_t tag_at, off, end, len_at; } pf_t;

static int pb_msg(pb_t *g, unode *n, size_t p, size_t end, int depth) {
    /* the fields first (the numbers repeated decide the names), then the nodes */
    size_t cap = 16, cnt = 0;
    pf_t *f = malloc(cap * sizeof *f);
    if (!f) return -1;
    int rc = 0;
    while (p < end && rc == 0) {
        pf_t x;
        uint64_t tag, v;
        x.tag_at = p;
        if (varint(g->d, &p, end, &tag) < 0) { rc = -1; break; }
        x.num = tag >> 3;
        x.wt = (int)(tag & 7);
        x.len_at = 0;
        if (x.wt == 0) { x.off = p; if (varint(g->d, &p, end, &v) < 0) { rc = -1; break; } x.end = p; }
        else if (x.wt == 1) { x.off = p; p += 8; x.end = p; }
        else if (x.wt == 5) { x.off = p; p += 4; x.end = p; }
        else { x.len_at = p; if (varint(g->d, &p, end, &v) < 0) { rc = -1; break; } x.off = p; p += (size_t)v; x.end = p; }
        if (cnt == cap) { pf_t *nf = realloc(f, cap * 2 * sizeof *f); if (!nf) { rc = -1; break; } f = nf; cap *= 2; }
        f[cnt++] = x;
    }
    for (size_t i = 0; i < cnt && rc == 0; i++) {
        size_t same = 0, nth = 0;
        for (size_t k = 0; k < cnt; k++) if (f[k].num == f[i].num) { same++; if (k < i) nth++; }
        const char *key = rd_printf(g->t->a, "field %llu", (unsigned long long)f[i].num);
        int32_t ix = same > 1 ? (int32_t)nth : -1;
        unode *c = NULL;
        if (f[i].wt == 0) {
            c = un_new(g->t, n, key, ix, UN_INT);
            if (!c) { rc = -1; break; }
            uint64_t v = 0;
            size_t q = f[i].off;
            varint(g->d, &q, f[i].end, &v);
            c->enc = UE_REBUILD;
            c->is_signed = 1;
            c->width = 8;
            c->inum = (long long)v;
            c->num = (double)(int64_t)v;
            c->off = f[i].off;
            c->end = f[i].end;
            c->size2_at = (int64_t)f[i].tag_at;
            c->type = "varint";
        } else if (f[i].wt == 1 || f[i].wt == 5) {
            int w = f[i].wt == 1 ? 8 : 4;
            c = pb_leaf_num(g, n, key, ix, f[i].off, w, plausible_float(g->d + f[i].off, w), f[i].tag_at);
            if (!c) { rc = -1; break; }
            c->type = f[i].wt == 1 ? (c->kind == UN_FLOAT ? "double" : "fixed64") : (c->kind == UN_FLOAT ? "float" : "fixed32");
        } else {
            const uint8_t *s = g->d + f[i].off;
            size_t l = f[i].end - f[i].off;
            size_t sub = 0;
            if (l && !is_text(s, l) && pb_check(g->d, f[i].off, f[i].end, depth + 1, &sub, 1u << 20)) {
                c = un_new(g->t, n, key, ix, UN_OBJ);
                if (!c) { rc = -1; break; }
                c->type = "message";
                if (pb_msg(g, c, f[i].off, f[i].end, depth + 1) < 0) { rc = -1; break; }
            } else if (!l || is_text(s, l)) {
                c = un_new(g->t, n, key, ix, UN_STR);
                if (!c) { rc = -1; break; }
                char *x = rd_alloc(g->t->a, l + 1);
                if (!x) { rc = -1; break; }
                memcpy(x, s, l);
                c->str = x;
                c->enc = UE_REBUILD;
                c->type = "string";
            } else {
                c = un_new(g->t, n, key, ix, UN_OPAQUE);
                if (!c) { rc = -1; break; }
                c->str = rd_printf(g->t->a, "bytes, %zu", l);
            }
            c->size_at = (int64_t)f[i].len_at;
            c->size2_at = (int64_t)f[i].tag_at;
            c->off = f[i].off;
            c->end = f[i].end;
        }
    }
    free(f);
    return rc;
}

int uv_read_pb(utree *t, const uint8_t *d, size_t n) {
    if (n < 8 || n > 32u * 1024 * 1024) return -1;
    /* text is not protobuf, however it happens to parse */
    size_t m = n < 65536 ? n : 65536, ctl = 0;
    for (size_t i = 0; i < m; i++) ctl += d[i] < 32 && d[i] != '\t' && d[i] != '\n' && d[i] != '\r';
    if (!ctl) return -1;
    size_t nf = 0;
    if (!pb_check(d, 0, n, 0, &nf, 1u << 20) || nf < 3) return -1;
    pb_t g = {t, d, 0, 1};
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) return -1;
    root->type = "message";
    root->off = 0;
    root->end = n;
    if (pb_msg(&g, root, 0, n, 0) < 0 || !root->nkids) return -1;
    /* at least two different field numbers at the top: one repeated byte pattern is not a message */
    int distinct = 0;
    for (uint32_t i = 0; i < root->nkids && distinct < 2; i++)
        if (!i || strcmp(root->kids[i]->key, root->kids[0]->key)) distinct++;
    if (distinct < 2) return -1;
    t->root = root;
    t->engine = "Protocol Buffers";
    return 0;
}

/* ---------------------------------------------------------------- written again */
static const uv_redit *find_edit(const uv_redit *e, size_t ne, const unode *n) {
    for (size_t i = 0; i < ne; i++) if (e[i].n == n) return &e[i];
    return NULL;
}
static void put_varint(gj_buf *o, uint64_t v) {
    uint8_t b[10];
    int k = 0;
    do { b[k] = (uint8_t)(v & 0x7f); v >>= 7; if (v) b[k] |= 0x80; k++; } while (v);
    gj_buf_put(o, b, (size_t)k);
}

static int emit_msg(const unode *m, const uint8_t *src, const uv_redit *e, size_t ne, gj_buf *o, int depth) {
    if (depth > PB_DEPTH + 2) return -1;
    for (uint32_t i = 0; i < m->nkids; i++) {
        unode *c = m->kids[i];
        size_t tag_at = (size_t)c->size2_at, tag_end = c->size_at >= 0 ? (size_t)c->size_at : c->off;
        if (!(c->bit & 0x80)) { gj_buf_put(o, src + tag_at, c->end - tag_at); continue; }       /* untouched */
        gj_buf_put(o, src + tag_at, tag_end - tag_at);
        if (c->kind == UN_OBJ) {
            gj_buf sub;
            gj_buf_init(&sub);
            int r = emit_msg(c, src, e, ne, &sub, depth + 1);
            if (r == 0) { put_varint(o, sub.len); gj_buf_put(o, sub.data, sub.len); }
            gj_buf_free(&sub);
            if (r < 0) return -1;
            continue;
        }
        const uv_redit *ed = find_edit(e, ne, c);
        if (!ed) { gj_buf_put(o, src + tag_end, c->end - tag_end); continue; }
        if (c->kind == UN_INT) {
            double r = nearbyint(ed->num);
            if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0)) return -1;
            put_varint(o, (uint64_t)(int64_t)r);
        } else if (c->kind == UN_STR && ed->str) {
            size_t l = strlen(ed->str);
            if (l > 16u * 1024 * 1024) return -1;
            put_varint(o, l);
            gj_buf_put(o, ed->str, l);
        } else return -1;
    }
    return 0;
}

int uv_pb_rebuild(unode *root, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *out) {
    (void)len;
    for (size_t i = 0; i < ne; i++) for (unode *a = e[i].n; a; a = a->parent) a->bit |= 0x80;
    return emit_msg(root, src, e, ne, out, 0);
}
