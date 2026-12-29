/* The universal editor's GameMaker ds_map / ds_list reader (uv_tree.h): what ds_map_write / ds_list_write give, as the
 * hex text a game keeps in an INI value or a file of its own.
 *
 * Layout (as GameMaker writes it): u32 version word (0x191 / 0x193 for maps, 0x1F5 ... for lists), u32 count, then the
 * entries, each value a u32 type + data: 0 a real (f64), 1 a string (u32 length + bytes). A map's entries are key then
 * value. A string that is itself such a hex text (a map in a list kept as text) is read as a tree of its own.
 * Reals and strings are written again with the whole tree (uv_gm_rebuild, UE_REBUILD): a string at any length. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_tree.h"

#define GM_DEPTH 4

typedef struct { utree *t; const uint8_t *d; int build; size_t vals; } gm_t;

static int hexv(uint8_t c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static int gm_value(gm_t *g, unode *parent, const char *key, int32_t index, size_t *p, size_t end, int depth, unode **out);
static int hex_decode(const uint8_t *s, size_t n, uint8_t **bin, size_t *bn, int *upper);

/* the container at [p, end): 1 a list, 2 a map, 0 not one (it must end exactly at end); built into n when g->build */
static int gm_body(gm_t *g, unode *n, size_t p, size_t end, int depth) {
    if (end - p < 8) return 0;
    uint32_t ver = rd_le32(g->d + p), c = rd_le32(g->d + p + 4);
    if (ver < 300 || ver > 800) return 0;
    size_t q0 = p + 8;
    gm_t sk = {g->t, g->d, 0, 0};
    for (int map = 0; map < 2; map++) {
        size_t q = q0;
        if (c > (end - q0) / (map ? 16u : 8u)) continue;
        int ok = 1;
        for (uint32_t i = 0; i < c && ok; i++)
            if ((map && gm_value(&sk, NULL, NULL, -1, &q, end, depth, NULL) < 0) || gm_value(&sk, NULL, NULL, -1, &q, end, depth, NULL) < 0) ok = 0;
        if (!ok || q != end) continue;
        g->vals += c;
        if (!n || !g->build) return map + 1;
        n->kind = map ? UN_OBJ : UN_ARR;
        n->type = map ? "ds_map" : "ds_list";
        q = q0;
        for (uint32_t i = 0; i < c; i++) {
            const char *key = NULL;
            size_t ks = q;
            if (map) {
                size_t kq = q;
                gm_value(&sk, NULL, NULL, -1, &kq, end, depth, NULL);
                if (rd_le32(g->d + q) == 1) {
                    uint32_t l = rd_le32(g->d + q + 4);
                    char *x = rd_alloc(g->t->a, (size_t)l + 1);
                    if (!x) return -1;
                    memcpy(x, g->d + q + 8, l);
                    for (uint32_t k = 0; k < l; k++) if ((uint8_t)x[k] < 32) x[k] = ' ';
                    key = x[0] ? x : "(empty)";
                } else {
                    uint64_t b = rd_le64(g->d + q + 4);
                    double v;
                    memcpy(&v, &b, 8);
                    key = rd_printf(g->t->a, "%.15g", v);
                }
                q = kq;
                int seen = 0;
                size_t kl = strlen(key);
                for (uint32_t k = 0; k < n->nkids; k++) if (n->kids[k]->key && !strncmp(n->kids[k]->key, key, kl) && (!n->kids[k]->key[kl] || n->kids[k]->key[kl] == '#')) seen++;
                if (seen) key = rd_printf(g->t->a, "%s#%d", key, seen + 1);
            }
            unode *v = NULL;
            if (gm_value(g, n, key, map ? -1 : (int32_t)i, &q, end, depth, &v) < 0 || !v) return -1;
            v->size_at = map ? (int64_t)ks : -1;
        }
        return map + 1;
    }
    return 0;
}

/* one typed value; skipping (parent NULL, build 0) only measures it */
static int gm_value(gm_t *g, unode *parent, const char *key, int32_t index, size_t *p, size_t end, int depth, unode **out) {
    if (*p + 4 > end) return -1;
    uint32_t ty = rd_le32(g->d + *p);
    if (out) *out = NULL;
    if (ty == 0) {
        if (end - *p < 12) return -1;
        *p += 4;
        if (g->build) {
            unode *n = un_new(g->t, parent, key, index, UN_FLOAT);
            if (!n) return -1;
            uint64_t b = rd_le64(g->d + *p);
            memcpy(&n->num, &b, 8);
            if (n->num - n->num != 0) n->num = 0;           /* nan / inf: shown as 0 */
            n->enc = UE_REBUILD;
            n->width = 8;
            n->is_signed = 1;
            n->off = *p;
            n->end = *p + 8;
            if (out) *out = n;
        }
        *p += 8;
        return 0;
    }
    if (ty != 1 || end - *p < 8) return -1;
    uint32_t l = rd_le32(g->d + *p + 4);
    if (l > end - *p - 8) return -1;
    size_t soff = *p + 4, send = *p + 8 + l;
    *p = send;
    if (!g->build) return 0;
    unode *n = un_new(g->t, parent, key, index, UN_STR);
    if (!n) return -1;
    n->off = soff;
    n->end = send;
    n->enc = UE_REBUILD;
    char *x = rd_alloc(g->t->a, (size_t)l + 1);
    if (!x) return -1;
    memcpy(x, g->d + soff + 4, l);
    for (uint32_t k = 0; k < l; k++) if (!x[k]) x[k] = ' ';
    n->str = x;
    /* a hex text of a container: read as a tree of its own (offsets into its own bytes), written again as text */
    if (depth < GM_DEPTH && l >= 24 && !(l & 1)) {
        uint8_t *bin = NULL;
        size_t bn = 0;
        int up = 0;
        if (hex_decode((const uint8_t *)x, l, &bin, &bn, &up) == 0) {
            uint8_t *keep = rd_memdup(g->t->a, bin, bn);
            free(bin);
            if (!keep) return -1;
            gm_t sub = {g->t, keep, 1, 0};
            unode *host = n;
            int r = gm_body(&sub, host, 0, bn, depth + 1);
            if (r < 0) return -1;
            if (r > 0) {
                n->enc = UE_NONE;
                n->str = NULL;
                n->bit = (uint8_t)(up ? 1 : 0);
                n->type = r == 2 ? "ds_map (hex text)" : "ds_list (hex text)";
            }
        }
    }
    if (out) *out = n;
    return 0;
}

/* hex text to bytes (n >= 12 bytes; one case only: it is written back the same) */
static int hex_decode(const uint8_t *s, size_t n, uint8_t **bin, size_t *bn, int *upper) {
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    if (n < 24 || (n & 1) || n > 64u * 1024 * 1024) return -1;
    int up = 0, lo = 0;
    for (size_t i = 0; i < n; i++) {
        if (hexv(s[i]) < 0) return -1;
        if (s[i] >= 'A' && s[i] <= 'F') up = 1;
        if (s[i] >= 'a' && s[i] <= 'f') lo = 1;
    }
    if (up && lo) return -1;
    uint8_t *b = malloc(n / 2 + 1);
    if (!b) return -1;
    for (size_t i = 0; i < n / 2; i++) b[i] = (uint8_t)(hexv(s[2 * i]) << 4 | hexv(s[2 * i + 1]));
    *bin = b;
    *bn = n / 2;
    *upper = up;
    return 0;
}

int uv_gm_unhex(const uint8_t *s, size_t n, uint8_t **bin, size_t *bn, int *upper) {
    uint8_t *b = NULL;
    size_t m = 0;
    int up = 0;
    if (hex_decode(s, n, &b, &m, &up) < 0) return -1;
    rd_arena a;                                    /* it must read as a ds container, exactly */
    rd_arena_init(&a);
    utree t;
    memset(&t, 0, sizeof t);
    t.a = &a;
    t.limit = 100000;
    int ok = uv_read_gmds(&t, b, m) == 0;
    rd_arena_free(&a);
    if (!ok) { free(b); return -1; }
    *bin = b;
    *bn = m;
    *upper = up;
    return 0;
}

int uv_gm_hex(gj_buf *o, const uint8_t *bin, size_t n, int upper) {
    const char *H = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { gj_buf_putc(o, H[bin[i] >> 4]); gj_buf_putc(o, H[bin[i] & 15]); }
    return 0;
}

int uv_read_gmds(utree *t, const uint8_t *d, size_t n) {
    if (n < 16 || n > 64u * 1024 * 1024) return -1;
    gm_t g = {t, d, 1, 0};
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) return -1;
    root->off = 0;
    root->end = n;
    int r = gm_body(&g, root, 0, n, 0);
    if (r <= 0 || !root->nkids) return -1;
    t->root = root;
    t->engine = "GameMaker";
    return 0;
}

/* the hex values of a settings / JSON tree: each a ds container is read under its value (type "gmhex": the token holds the
 * hex text, in its quotes unless decimals is 0; bit: written in capitals) */
void uv_gm_nest(utree *t, unode *n, int depth) {
    if (depth > 48) return;
    for (uint32_t i = 0; i < n->nkids; i++) {
        unode *c = n->kids[i];
        if (c->kind == UN_OBJ || c->kind == UN_ARR) { uv_gm_nest(t, c, depth + 1); continue; }
        if (c->kind != UN_STR || c->readonly || !c->str || (c->enc != UE_TEXT && c->enc != UE_JSTR)) continue;
        size_t l = strlen(c->str);
        uint8_t *bin = NULL;
        size_t bn = 0;
        int up = 0;
        if (l < 24 || (l & 1) || hex_decode((const uint8_t *)c->str, l, &bin, &bn, &up) < 0) continue;
        uint8_t *keep = rd_memdup(t->a, bin, bn);
        free(bin);
        if (!keep) return;
        gm_t g = {t, keep, 1, 0};
        int quoted = c->quoted || c->enc == UE_JSTR;
        if (gm_body(&g, c, 0, bn, 0) > 0) {
            c->enc = UE_NONE;
            c->str = NULL;
            c->type = "gmhex";
            c->bit = (uint8_t)(up ? 1 : 0);
            c->decimals = (uint8_t)quoted;
        }
    }
}

/* ---------------------------------------------------------------- written again */
static void mark_dirty(const uv_redit *e, size_t ne) {
    for (size_t i = 0; i < ne; i++) for (unode *a = e[i].n; a; a = a->parent) a->bit |= 0x80;
}
static const uv_redit *find_edit(const uv_redit *e, size_t ne, const unode *n) {
    for (size_t i = 0; i < ne; i++) if (e[i].n == n) return &e[i];
    return NULL;
}
static void put32(gj_buf *o, uint32_t v) { uint8_t b[4]; rd_put32(b, v); gj_buf_put(o, b, 4); }

static int emit(unode *c, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *o, int depth);

/* a container's bytes: its header, then each entry, the changed ones written again */
static int emit_body(unode *c, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *o, int depth) {
    if (depth > GM_DEPTH + 2) return -1;
    gj_buf_put(o, src, 8);
    for (uint32_t i = 0; i < c->nkids; i++) {
        unode *k = c->kids[i];
        if (k->size_at >= 0) gj_buf_put(o, src + k->size_at, k->off - 4 - (size_t)k->size_at);   /* a map's key as it was */
        if (emit(k, src, len, e, ne, o, depth) < 0) return -1;
    }
    return 0;
}

static int emit(unode *k, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *o, int depth) {
    if (!(k->bit & 0x80)) { gj_buf_put(o, src + k->off - 4, k->end - k->off + 4); return 0; }      /* untouched: as it was */
    if (k->kind == UN_OBJ || k->kind == UN_ARR) {
        /* a hex text of a container: its bytes, as hex */
        gj_buf in;
        gj_buf_init(&in);
        uint8_t *bin = NULL;
        size_t bn = 0;
        int up = 0;
        if (uv_gm_unhex(src + k->off + 4, k->end - k->off - 4, &bin, &bn, &up) < 0) { gj_buf_free(&in); return -1; }
        /* the tree's offsets are into bin: emit from it */
        int r = emit_body(k, bin, bn, e, ne, &in, depth + 1);
        free(bin);
        if (r < 0) { gj_buf_free(&in); return -1; }
        gj_buf hx;
        gj_buf_init(&hx);
        uv_gm_hex(&hx, (const uint8_t *)in.data, in.len, k->bit & 1);
        put32(o, 1);
        put32(o, (uint32_t)hx.len);
        gj_buf_put(o, hx.data, hx.len);
        gj_buf_free(&hx);
        gj_buf_free(&in);
        return 0;
    }
    const uv_redit *ed = find_edit(e, ne, k);
    if (!ed) { gj_buf_put(o, src + k->off - 4, k->end - k->off + 4); return 0; }
    if (k->kind == UN_FLOAT) {
        double v = ed->num;
        if (v - v != 0) return -1;
        uint8_t b[8];
        uint64_t x;
        memcpy(&x, &v, 8);
        rd_put64(b, x);
        put32(o, 0);
        gj_buf_put(o, b, 8);
        return 0;
    }
    if (k->kind != UN_STR || !ed->str) return -1;
    size_t l = strlen(ed->str);
    if (l > 1000000) return -1;
    put32(o, 1);
    put32(o, (uint32_t)l);
    gj_buf_put(o, ed->str, l);
    return 0;
}

int uv_gm_rebuild(unode *root, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *out) {
    mark_dirty(e, ne);
    return emit_body(root, src, len, e, ne, out, 0);
}
