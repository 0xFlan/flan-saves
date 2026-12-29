/* Completion port: shared internals. Port of Save Garage featurelib.py, savedit.py (stats rows, _apply_stats),
 * checklist.py (overall figure), challenges.py (_records, _scores), activities2.mirror_trackers, discovery.py,
 * weaponunlocks._lists, money.py (_inventory, _parent_index, _add_row) and tasks.percent_for
 * (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see
 * GTA6-NOTICE.txt). */
#include "gta6_cmp.h"
#include "gta6_completion_data.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================ errors, logs, text */
int cmp_fail(char *err, size_t err_sz, const char *code) {
    if (err && err_sz) snprintf(err, err_sz, "%s", code);
    return -1;
}

int cmp_failf(char *err, size_t err_sz, const char *fmt, ...) {
    if (err && err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

void cmp_log(gj_buf *log, const char *fmt, ...) {
    if (!log) return;
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    gj_buf_puts(log, b);
    gj_buf_putc(log, '\n');
}

static int ct_reserve(ctext *t, size_t need) {
    if (need <= t->cap) return 0;
    size_t c = t->cap ? t->cap : 256;
    while (c < need) c *= 2;
    uint8_t *p = realloc(t->p, c);
    if (!p) return -1;
    t->p = p;
    t->cap = c;
    return 0;
}

int ct_set(ctext *t, const uint8_t *src, size_t n) {
    t->n = 0;
    if (ct_reserve(t, n + 1) < 0) return -1;
    if (n) memcpy(t->p, src, n);
    t->n = n;
    return 0;
}

void ct_free(ctext *t) {
    free(t->p);
    memset(t, 0, sizeof *t);
}

int ct_splice(ctext *t, size_t s, size_t e, const void *rep, size_t len) {
    if (s > e || e > t->n) return -1;
    size_t nn = t->n - (e - s) + len;
    if (ct_reserve(t, nn + 1) < 0) return -1;
    memmove(t->p + s + len, t->p + e, t->n - e);
    if (len) memcpy(t->p + s, rep, len);
    t->n = nn;
    return 0;
}

int ct_put(ctext *t, const void *s, size_t n) {
    if (ct_reserve(t, t->n + n + 1) < 0) return -1;
    memcpy(t->p + t->n, s, n);
    t->n += n;
    return 0;
}

int ct_puts(ctext *t, const char *s) { return ct_put(t, s, strlen(s)); }

int ct_printf(ctext *t, const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= sizeof b) return -1;
    return ct_put(t, b, (size_t)k);
}

const char *cmp_key(char buf[16], uint32_t h) {
    snprintf(buf, 16, "$0x%08x", h);
    return buf;
}

/* ================================================================ strict compact scanner */
static int sj_string_end(const uint8_t *t, size_t n, size_t i, size_t *end) {
    size_t p = i + 1;
    while (p < n) {
        uint8_t c = t[p++];
        if (c == '"') { *end = p; return 0; }
        if (c == '\\') {
            if (p >= n) return -1;
            p++;
        }
    }
    return -1;
}

int sj_value_end(const uint8_t *t, size_t n, size_t i, size_t *end) {
    if (i >= n) return -1;
    uint8_t c = t[i];
    if (c == '"') return sj_string_end(t, n, i, end);
    if (c == '{' || c == '[') {
        int depth = 0;
        size_t p = i;
        while (p < n) {
            c = t[p];
            if (c == '"') {
                if (sj_string_end(t, n, p, &p) < 0) return -1;
                continue;
            }
            if (c == '{' || c == '[') depth++;
            else if (c == '}' || c == ']') {
                if (--depth == 0) { *end = p + 1; return 0; }
            }
            p++;
        }
        return -1;
    }
    size_t p = i;
    while (p < n && t[p] != ',' && t[p] != '}' && t[p] != ']') p++;
    if (p == i || p >= n) return -1;
    *end = p;
    return 0;
}

int sj_obj(sj_it *it, const uint8_t *t, size_t n, size_t obj) {
    it->t = t;
    it->n = n;
    it->p = obj + 1;
    it->state = 0;
    if (obj >= n || t[obj] != '{') return -1;
    return 0;
}

int sj_obj_next(sj_it *it, sj_mem *m) {
    const uint8_t *t = it->t;
    size_t n = it->n, p = it->p;
    if (it->state == 2) return 0;
    if (it->state == 0) {
        it->state = 1;
        if (p < n && t[p] == '}') { it->state = 2; return 0; }
    }
    if (p >= n || t[p] != '"') return -1;
    size_t ke;
    if (sj_string_end(t, n, p, &ke) < 0) return -1;
    if (ke >= n || t[ke] != ':') return -1;
    size_t vs = ke + 1, ve;
    if (sj_value_end(t, n, vs, &ve) < 0) return -1;
    m->ks = p + 1;
    m->ke = ke - 1;
    m->vs = vs;
    m->ve = ve;
    if (ve >= n) return -1;
    if (t[ve] == ',') it->p = ve + 1;
    else if (t[ve] == '}') it->state = 2;
    else return -1;
    return 1;
}

int sj_arr(sj_it *it, const uint8_t *t, size_t n, size_t arr) {
    it->t = t;
    it->n = n;
    it->p = arr + 1;
    it->state = 0;
    if (arr >= n || t[arr] != '[') return -1;
    return 0;
}

int sj_arr_next(sj_it *it, gj_span *v) {
    const uint8_t *t = it->t;
    size_t n = it->n, p = it->p;
    if (it->state == 2) return 0;
    if (it->state == 0) {
        it->state = 1;
        if (p < n && t[p] == ']') { it->state = 2; return 0; }
    }
    size_t ve;
    if (sj_value_end(t, n, p, &ve) < 0 || ve >= n) return -1;
    v->s = p;
    v->e = ve;
    if (t[ve] == ',') it->p = ve + 1;
    else if (t[ve] == ']') it->state = 2;
    else return -1;
    return 1;
}

int sj_key_is(const uint8_t *t, const sj_mem *m, const char *key) {
    size_t k = strlen(key);
    return m->ke - m->ks == k && memcmp(t + m->ks, key, k) == 0;
}

int sj_member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *v) {
    sj_it it;
    sj_mem m;
    if (sj_obj(&it, t, n, obj) < 0) return -1;
    int r, found = 0;
    while ((r = sj_obj_next(&it, &m)) == 1) {
        if (sj_key_is(t, &m, key)) {        /* featurelib.member: the first match */
            v->s = m.vs;
            v->e = m.ve;
            found = 1;
            break;
        }
    }
    if (r < 0) return -1;
    return found ? 0 : -1;
}

int sj_walk(const uint8_t *t, size_t n, gj_span *v, ...) {
    va_list ap;
    va_start(ap, v);
    gj_span cur = {0, n};
    const char *k;
    while ((k = va_arg(ap, const char *)) != NULL) {
        if (sj_member(t, n, cur.s, k, &cur) < 0) { va_end(ap); return -1; }
    }
    va_end(ap);
    *v = cur;
    return 0;
}

int sj_elements(const uint8_t *t, size_t n, size_t arr, gj_span **out, size_t *cnt) {
    sj_it it;
    gj_span v;
    size_t c = 0, cap = 0;
    gj_span *a = NULL;
    *out = NULL;
    *cnt = 0;
    if (sj_arr(&it, t, n, arr) < 0) return -1;
    int r;
    while ((r = sj_arr_next(&it, &v)) == 1) {
        if (c == cap) {
            cap = cap ? cap * 2 : 16;
            gj_span *p = realloc(a, cap * sizeof *p);
            if (!p) { free(a); return -1; }
            a = p;
        }
        a[c++] = v;
    }
    if (r < 0) { free(a); return -1; }
    *out = a;
    *cnt = c;
    return 0;
}

int sj_typed(const uint8_t *t, size_t n, size_t obj, int *has_data, gj_span *inner, gj_span **toks, size_t *ntok) {
    sj_it it;
    sj_mem m;
    *has_data = 0;
    if (toks) *toks = NULL;
    if (ntok) *ntok = 0;
    if (sj_obj(&it, t, n, obj) < 0) return -1;
    int r;
    while ((r = sj_obj_next(&it, &m)) == 1) {
        if (!sj_key_is(t, &m, "$data")) continue;
        if (t[m.vs] != '[') return -1;
        *has_data = 1;
        inner->s = m.vs + 1;
        inner->e = m.ve - 1;
        if (toks) {
            size_t c = 0, cap = 0;
            gj_span *a = NULL;
            if (inner->e > inner->s) {
                size_t p = inner->s;
                for (;;) {
                    size_t q = p;
                    while (q < inner->e && t[q] != ',') q++;
                    if (c == cap) {
                        cap = cap ? cap * 2 : 64;
                        gj_span *np = realloc(a, cap * sizeof *np);
                        if (!np) { free(a); return -1; }
                        a = np;
                    }
                    a[c].s = p;
                    a[c].e = q;
                    c++;
                    if (q >= inner->e) break;
                    p = q + 1;
                }
            }
            *toks = a;
            *ntok = c;
        }
        return 0;
    }
    return r < 0 ? -1 : 0;
}

static int hexval_of(const uint8_t *s, size_t n, uint64_t *out) {
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i + 1 < n && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) i += 2;
    if (i >= n) return -1;
    uint64_t v = 0;
    for (; i < n; i++) {
        uint8_t c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c == '_') continue;
        else return -1;
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

int sj_hexval(const uint8_t *t, size_t n, size_t obj, uint32_t *out) {
    sj_it it;
    sj_mem m;
    if (sj_obj(&it, t, n, obj) < 0) return -1;
    int r;
    while ((r = sj_obj_next(&it, &m)) == 1) {
        if (sj_key_is(t, &m, "$data")) {
            if (m.ve - m.vs < 2 || t[m.vs] != '"') return -1;
            uint64_t v;
            if (hexval_of(t + m.vs + 1, m.ve - m.vs - 2, &v) < 0) return -1;
            *out = (uint32_t)v;
            return 0;
        }
    }
    return -1;
}

int sj_tok_ll(const uint8_t *t, gj_span s, long long *v) {
    if (s.e <= s.s || s.e - s.s > 24) return -1;
    char b[32];
    memcpy(b, t + s.s, s.e - s.s);
    b[s.e - s.s] = 0;
    char *e = NULL;
    long long x = strtoll(b, &e, 10);
    if (e == b || *e) return -1;
    *v = x;
    return 0;
}

int sj_tok_eq(const uint8_t *t, gj_span s, const char *lit) {
    size_t k = strlen(lit);
    return s.e - s.s == k && memcmp(t + s.s, lit, k) == 0;
}

/* ================================================================ csave (fl.Save) */
int cs_open(csave *s, gjsav_t *j, char *err, size_t err_sz) {
    memset(s, 0, sizeof *s);
    s->j = j;
    s->n = j->n;
    s->txt = calloc(j->n ? j->n : 1, sizeof *s->txt);
    s->len = calloc(j->n ? j->n : 1, sizeof *s->len);
    if (!s->txt || !s->len) { cs_close(s); return cmp_fail(err, err_sz, "out of memory"); }
    gjsav_begin_feature(j);
    return 0;
}

void cs_close(csave *s) {
    if (s->txt) for (uint32_t i = 0; i < s->n; i++) free(s->txt[i]);
    free(s->txt);
    free(s->len);
    memset(s, 0, sizeof *s);
}

int cs_has(const csave *s, uint32_t hash) { return gjsav_find(s->j, hash) >= 0; }

int cs_text_i(const csave *s, uint32_t idx, const uint8_t **t, size_t *n) {
    if (idx >= s->n) return -1;
    if (s->txt[idx]) { *t = s->txt[idx]; *n = s->len[idx]; }
    else { *t = s->j->buf + s->j->off[idx]; *n = s->j->sz[idx]; }
    return 0;
}

int cs_text(const csave *s, uint32_t hash, const uint8_t **t, size_t *n, char *err, size_t err_sz) {
    int i = gjsav_find(s->j, hash);
    if (i < 0) return cmp_fail(err, err_sz, "layout_changed");
    return cs_text_i(s, (uint32_t)i, t, n);
}

int cs_set_i(csave *s, uint32_t idx, const uint8_t *t, size_t n, char *err, size_t err_sz) {
    if (idx >= s->n) return cmp_fail(err, err_sz, "layout_changed");
    uint8_t *c = malloc(n ? n : 1);
    if (!c) return cmp_fail(err, err_sz, "out of memory");
    memcpy(c, t, n);
    free(s->txt[idx]);
    s->txt[idx] = c;
    s->len[idx] = n;
    return 0;
}

int cs_set(csave *s, uint32_t hash, const uint8_t *t, size_t n, char *err, size_t err_sz) {
    int i = gjsav_find(s->j, hash);
    if (i < 0) return cmp_fail(err, err_sz, "layout_changed");
    return cs_set_i(s, (uint32_t)i, t, n, err, err_sz);
}

int cs_changed(const csave *s) {
    for (uint32_t i = 0; i < s->n; i++) if (s->txt[i]) return 1;
    return 0;
}

int cs_build(csave *s, char *err, size_t err_sz) {
    int any = 0;
    for (uint32_t i = 0; i < s->n; i++) {
        if (!s->txt[i]) continue;
        any = 1;
        uint8_t *t = s->txt[i];
        size_t n = s->len[i];
        s->txt[i] = NULL;
        int r = gjsav_replace(s->j, i, t, n, err, err_sz);
        free(t);
        if (r < 0) return -1;
    }
    if (!any && s->j->n) {                     /* money._rebuild runs even when no text changed */
        size_t n = s->j->sz[0];
        uint8_t *t = malloc(n ? n : 1);
        if (!t) return cmp_fail(err, err_sz, "out of memory");
        memcpy(t, s->j->buf + s->j->off[0], n);
        int r = gjsav_replace(s->j, 0, t, n, err, err_sz);
        free(t);
        if (r < 0) return -1;
    }
    return 0;
}

/* ================================================================ values */
cval cv_bool(int b) { cval v = {CV_BOOL, b ? 1 : 0, b ? 1.0 : 0.0}; return v; }
cval cv_int(long long i) { cval v = {CV_INT, i, (double)i}; return v; }
cval cv_float(double f) { cval v = {CV_FLOAT, (long long)f, f}; return v; }

double cv_num(cval v) {
    if (v.k == CV_FLOAT) return v.f;
    return (double)v.i;
}

int cv_truthy(cval v) {
    if (v.k == CV_NONE) return 0;
    if (v.k == CV_FLOAT) return v.f != 0.0;
    return v.i != 0;
}

int cv_eq_typed(cval a, cval b) {
    if (a.k != b.k) return 0;
    if (a.k == CV_FLOAT) return a.f == b.f;
    return a.i == b.i;
}

int cv_cmp(cval a, cval b) {
    if (a.k == CV_FLOAT || b.k == CV_FLOAT) {
        double x = cv_num(a), y = cv_num(b);
        return x < y ? -1 : x > y ? 1 : 0;
    }
    return a.i < b.i ? -1 : a.i > b.i ? 1 : 0;
}

float cmp_f32(double x) { return (float)x; }

double cmp_pct32(long long count, long long total) {
    if (!total) return 0.0;
    long long c = count < total ? count : total;
    double a = (double)(float)((double)c / (double)total);
    return (double)(float)(a * 100.0);
}

double cmp_tasks_percent(long long n) {
    double a = (double)(float)((double)n / 100.0);
    double b = (double)(float)(a * (double)(float)0.99);
    double c = (double)(float)(b * 100.0);
    return c < 100.0 ? c : 100.0;
}

/* ================================================================ stats */
static const struct { const char *key; int type; } GROUPS[] = {
    {"$0x085ee24c", ST_INT32}, {"$0x0d49085d", ST_FLOAT}, {"$0x77096582", ST_BOOL}, {"$0x21b27639", ST_BOOL},
    {"$0x456ae73c", ST_U8}, {"$0xa17a2c2b", ST_INT16}, {"$0x40ee3695", ST_U32}, {"$0x97232209", ST_INT64},
    {"$0x35e4daa8", ST_INT64},
};
#define NGROUPS 9
#define MONEY_GROUP 7
#define K_BASE "$0x92f37a48"
#define K_QUAL "$0x4d20ff5b"
#define K_OWNER "$0x46be9d78"
#define K_VAL "$0x450ce2f0"
#define T_BASE "$0x50983a95"
#define T_QUAL "$0x592f1d24"
#define T_OWNER "$0xe93457ea"
#define LIFETIME_EARNED 0xd5188146u

typedef struct { int present; size_t count; long long *base, *qual, *owner; cval *val; } sgrp;
typedef struct { int g; size_t r; cval newv; } schg;
typedef struct { uint32_t b, q, o; int g; size_t r; int used; } sslot;

struct cstats {
    const uint8_t *t;
    size_t n;
    sgrp g[NGROUPS];
    uint32_t *A, *Q, *O;
    size_t nA, nQ, nO;
    sslot *map;
    size_t mapcap;
    schg *ch;
    size_t nch, capch;
    /* row index for readers */
    size_t nrows;
};

static size_t shash(uint32_t b, uint32_t q, uint32_t o, size_t cap) {
    uint64_t h = (uint64_t)b * 0x9E3779B97F4A7C15ull ^ (uint64_t)q * 0xC2B2AE3D27D4EB4Full ^ (uint64_t)o * 0x165667B19E3779F9ull;
    h ^= h >> 29;
    return (size_t)(h & (cap - 1));
}

static int parse_cval(const uint8_t *t, gj_span s, cval *v) {
    if (sj_tok_eq(t, s, "true")) { *v = cv_bool(1); return 0; }
    if (sj_tok_eq(t, s, "false")) { *v = cv_bool(0); return 0; }
    if (s.e <= s.s || s.e - s.s > 40) return -1;
    char b[48];
    memcpy(b, t + s.s, s.e - s.s);
    b[s.e - s.s] = 0;
    int isf = 0;
    for (char *p = b; *p; p++) if (*p == '.' || *p == 'e' || *p == 'E') isf = 1;
    char *e = NULL;
    if (isf) {
        double d = strtod(b, &e);
        if (e == b || *e) return -1;
        *v = cv_float(d);
    } else {
        long long x = strtoll(b, &e, 10);
        if (e == b || *e) {
            unsigned long long ux = strtoull(b, &e, 10);       /* beyond int64: keep the bits */
            if (e == b || *e) return -1;
            x = (long long)ux;
        }
        *v = cv_int(x);
    }
    return 0;
}

static int load_ll(const uint8_t *t, size_t n, size_t obj, long long **out, size_t *cnt) {
    gj_span c;
    *out = NULL;
    *cnt = 0;
    int r = gj_data_span(t, n, obj, &c);
    if (r < 0) return -1;
    if (r == 1) return 0;
    size_t pos = c.s, cap = 0, k = 0;
    gj_span tok;
    long long *a = NULL;
    while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
        long long v;
        if (gj_i64(t, tok, &v) < 0) { free(a); return -1; }
        if (k == cap) {
            cap = cap ? cap * 2 : 64;
            long long *p = realloc(a, cap * sizeof *p);
            if (!p) { free(a); return -1; }
            a = p;
        }
        a[k++] = v;
    }
    if (r < 0) { free(a); return -1; }
    *out = a;
    *cnt = k;
    return 0;
}

static int load_table(const uint8_t *t, size_t n, size_t payload, const char *key, uint32_t **out, size_t *cnt) {
    gj_span v;
    *out = NULL;
    *cnt = 0;
    int r = gj_member(t, n, payload, key, &v);
    if (r == 1) return 0;
    if (r < 0) return -1;
    long long *tmp = NULL;
    size_t c = 0;
    if (load_ll(t, n, v.s, &tmp, &c) < 0) return -1;
    uint32_t *a = malloc((c ? c : 1) * sizeof *a);
    if (!a) { free(tmp); return -1; }
    for (size_t i = 0; i < c; i++) a[i] = (uint32_t)tmp[i];
    free(tmp);
    *out = a;
    *cnt = c;
    return 0;
}

void cst_free(cstats *s) {
    if (!s) return;
    for (int i = 0; i < NGROUPS; i++) {
        free(s->g[i].base); free(s->g[i].qual); free(s->g[i].owner); free(s->g[i].val);
    }
    free(s->A); free(s->Q); free(s->O); free(s->map); free(s->ch);
    free(s);
}

static void map_put(cstats *s, uint32_t b, uint32_t q, uint32_t o, int g, size_t r) {
    size_t i = shash(b, q, o, s->mapcap);
    while (s->map[i].used && !(s->map[i].b == b && s->map[i].q == q && s->map[i].o == o)) i = (i + 1) & (s->mapcap - 1);
    s->map[i].b = b; s->map[i].q = q; s->map[i].o = o; s->map[i].g = g; s->map[i].r = r; s->map[i].used = 1;
}

int cst_load(cstats **out, const uint8_t *t, size_t n, char *err, size_t err_sz) {
    *out = NULL;
    cstats *s = calloc(1, sizeof *s);
    if (!s) return cmp_fail(err, err_sz, "out of memory");
    s->t = t;
    s->n = n;
    gj_span payload;
    if (g6_payload_span(t, n, 0x0635cbd9u, &payload) < 0 || t[payload.s] != '{') {
        cst_free(s);
        return cmp_fail(err, err_sz, "layout_changed");
    }
    if (load_table(t, n, payload.s, T_BASE, &s->A, &s->nA) < 0 || load_table(t, n, payload.s, T_QUAL, &s->Q, &s->nQ) < 0 ||
        load_table(t, n, payload.s, T_OWNER, &s->O, &s->nO) < 0) {
        cst_free(s);
        return cmp_fail(err, err_sz, "layout_changed");
    }
    size_t total = 0;
    for (int gi = 0; gi < NGROUPS; gi++) {
        gj_span gv, bv, qv, ov, vv;
        int r = gj_member(t, n, payload.s, GROUPS[gi].key, &gv);
        if (r == 1) continue;
        if (r < 0 || t[gv.s] != '{') { cst_free(s); return cmp_fail(err, err_sz, "layout_changed"); }
        sgrp *g = &s->g[gi];
        /* a missing column is an empty one (_arr(None)) */
        size_t nb = 0, nq = 0, no = 0;
        if (gj_member(t, n, gv.s, K_BASE, &bv) == 0 && load_ll(t, n, bv.s, &g->base, &nb) < 0) goto bad;
        if (gj_member(t, n, gv.s, K_QUAL, &qv) == 0 && load_ll(t, n, qv.s, &g->qual, &nq) < 0) goto bad;
        if (gj_member(t, n, gv.s, K_OWNER, &ov) == 0 && load_ll(t, n, ov.s, &g->owner, &no) < 0) goto bad;
        size_t nv = 0, cap = 0;
        if (gj_member(t, n, gv.s, K_VAL, &vv) == 0) {
            gj_span c, tok;
            int rr = gj_data_span(t, n, vv.s, &c);
            if (rr < 0) goto bad;
            if (rr == 0) {
                size_t pos = c.s;
                while ((rr = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
                    if (nv == cap) {
                        cap = cap ? cap * 2 : 64;
                        cval *p = realloc(g->val, cap * sizeof *p);
                        if (!p) goto bad;
                        g->val = p;
                    }
                    if (parse_cval(t, tok, &g->val[nv]) < 0) goto bad;
                    nv++;
                }
                if (rr < 0) goto bad;
            }
        }
        if (nb != nq || nb != no || nb != nv) { cst_free(s); return cmp_fail(err, err_sz, "layout_changed"); }
        g->present = 1;
        g->count = nv;
        total += nv;
        continue;
    bad:
        cst_free(s);
        return cmp_fail(err, err_sz, "layout_changed");
    }
    s->nrows = total;
    s->mapcap = 16;
    while (s->mapcap < total * 2 + 16) s->mapcap *= 2;
    s->map = calloc(s->mapcap, sizeof *s->map);
    if (!s->map) { cst_free(s); return cmp_fail(err, err_sz, "out of memory"); }
    for (int gi = 0; gi < NGROUPS; gi++) {
        sgrp *g = &s->g[gi];
        if (!g->present) continue;
        for (size_t r = 0; r < g->count; r++) {
            long long bi = g->base[r], qi = g->qual[r], oi = g->owner[r];
            if (bi < 0 || (size_t)bi >= s->nA || qi < 0 || (size_t)qi >= s->nQ || oi < 0 || (size_t)oi >= s->nO) {
                cst_free(s);
                return cmp_fail(err, err_sz, "bad_request");     /* Python IndexError in Stats() */
            }
            map_put(s, s->A[bi], s->Q[qi], s->O[oi], gi, r);
        }
    }
    *out = s;
    return 0;
}

int cst_row(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner, int *g, size_t *r, int *type) {
    size_t i = shash(base, qual, owner, s->mapcap);
    while (s->map[i].used) {
        if (s->map[i].b == base && s->map[i].q == qual && s->map[i].o == owner) {
            if (g) *g = s->map[i].g;
            if (r) *r = s->map[i].r;
            if (type) *type = GROUPS[s->map[i].g].type;
            return 1;
        }
        i = (i + 1) & (s->mapcap - 1);
    }
    return 0;
}

static schg *find_change(const cstats *s, int g, size_t r) {
    for (size_t i = 0; i < s->nch; i++) if (s->ch[i].g == g && s->ch[i].r == r) return &s->ch[i];
    return NULL;
}

cval cst_value(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner) {
    int g;
    size_t r;
    cval none = {CV_NONE, 0, 0};
    if (!cst_row(s, base, qual, owner, &g, &r, NULL)) return none;
    schg *c = find_change(s, g, r);
    return c ? c->newv : s->g[g].val[r];
}

cval cst_value_or(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner, cval dflt) {
    cval v = cst_value(s, base, qual, owner);
    return v.k == CV_NONE ? dflt : v;
}

static int same(int type, cval a, cval b) {
    if (type == ST_BOOL) return (cv_truthy(a) != 0) == (cv_truthy(b) != 0);
    if (type == ST_FLOAT) {
        double x = cv_num(a), y = cv_num(b), lim = fabs(y) * 1e-6;
        if (lim < 1e-6) lim = 1e-6;
        return fabs(x - y) <= lim;
    }
    long long x = a.k == CV_FLOAT ? (long long)a.f : a.i, y = b.k == CV_FLOAT ? (long long)b.f : b.i;
    return x == y;
}

int cst_set(cstats *s, uint32_t base, uint32_t qual, uint32_t owner, cval v) {
    int g;
    size_t r;
    if (!cst_row(s, base, qual, owner, &g, &r, NULL)) return 0;
    int type = GROUPS[g].type;
    if (type == ST_FLOAT) v = cv_float((double)(float)cv_num(v));
    schg *c = find_change(s, g, r);
    if (same(type, s->g[g].val[r], v)) {
        if (c) { *c = s->ch[--s->nch]; }
        return 1;
    }
    if (c) { c->newv = v; return 1; }
    if (s->nch == s->capch) {
        size_t cap = s->capch ? s->capch * 2 : 32;
        schg *p = realloc(s->ch, cap * sizeof *p);
        if (!p) return -1;
        s->ch = p;
        s->capch = cap;
    }
    s->ch[s->nch].g = g;
    s->ch[s->nch].r = r;
    s->ch[s->nch].newv = v;
    s->nch++;
    return 1;
}

int cst_nchanges(const cstats *s) { return (int)s->nch; }

size_t cst_rows(const cstats *s) { return s->nrows; }

int cst_row_at(const cstats *s, size_t i, uint32_t *base, uint32_t *qual, uint32_t *owner, cval *v) {
    for (int gi = 0; gi < NGROUPS; gi++) {
        const sgrp *g = &s->g[gi];
        if (!g->present) continue;
        if (i < g->count) {
            *base = s->A[g->base[i]];
            *qual = s->Q[g->qual[i]];
            *owner = s->O[g->owner[i]];
            schg *c = find_change(s, gi, i);
            *v = c ? c->newv : g->val[i];
            return 0;
        }
        i -= g->count;
    }
    return -1;
}

/* savedit.coerce */
static int coerce(int type, cval v, cval *out, char *err, size_t err_sz) {
    if (type == ST_BOOL) {
        if (v.k == CV_BOOL) { *out = v; return 0; }
        if ((v.k == CV_INT && (v.i == 0 || v.i == 1)) || (v.k == CV_FLOAT && (v.f == 0.0 || v.f == 1.0))) {
            *out = cv_bool(cv_truthy(v));
            return 0;
        }
        return cmp_fail(err, err_sz, "bad_value");
    }
    if (v.k == CV_BOOL || v.k == CV_NONE) return cmp_fail(err, err_sz, "bad_value");
    if (type == ST_FLOAT) {
        double f = cv_num(v);
        if (!isfinite(f) || f < 0.0 || f > 1e12) return cmp_fail(err, err_sz, "out_of_range");
        *out = cv_float(f);
        return 0;
    }
    long long i;
    if (v.k == CV_FLOAT) {
        if (v.f != floor(v.f)) return cmp_fail(err, err_sz, "bad_value");
        i = (long long)v.f;
    } else i = v.i;
    long long hi = 2147483647LL;
    if (type == ST_U32) hi = 4294967295LL;
    else if (type == ST_INT64) hi = 9223372036854775807LL;
    else if (type == ST_INT16) hi = 32767;
    else if (type == ST_U8) hi = 127;
    if (i < 0 || i > hi) return cmp_fail(err, err_sz, "out_of_range");
    *out = cv_int(i);
    return 0;
}

static int fmt_val(int type, cval v, char out[64]) {
    if (type == ST_BOOL) return snprintf(out, 64, "%s", cv_truthy(v) ? "true" : "false");
    if (type == ST_FLOAT) return snprintf(out, 64, "%.6f", cv_num(v));
    return snprintf(out, 64, "%lld", v.k == CV_FLOAT ? (long long)v.f : v.i);
}

static const uint8_t *memfind(const uint8_t *h, size_t hn, const char *needle, size_t from) {
    size_t k = strlen(needle);
    if (k == 0 || hn < k) return NULL;
    for (size_t i = from; i + k <= hn; i++)
        if (h[i] == (uint8_t)needle[0] && memcmp(h + i, needle, k) == 0) return h + i;
    return NULL;
}

typedef struct { int g; size_t r; cval nv; int expl; } sfinal;

static sfinal *ffind(sfinal *f, size_t n, int g, size_t r) {
    for (size_t i = 0; i < n; i++) if (f[i].g == g && f[i].r == r) return &f[i];
    return NULL;
}

static int is_earn_source(uint32_t h) {
    return h == g6_joaat("tasks") || h == g6_joaat("robberies") || h == g6_joaat("safe") || h == g6_joaat("till") ||
           h == g6_joaat("pickups");
}

/* money.money_bases + stash_base: the base indexes the money editor keeps in step */
static int is_money_base(const cstats *s, long long bi) {
    static const char *names[] = {"moneyownednowpocket", "moneyownednowbank", "moneyownednow", "moneyownednowsavings",
                                  "moneyownednowstash"};
    static const long long usual[] = {265, 262, 274, 275, 266};
    for (int k = 0; k < 5; k++) {
        uint32_t h = g6_joaat(names[k]);
        long long at = -1;
        for (size_t i = 0; i < s->nA; i++) if (s->A[i] == h) { at = (long long)i; break; }
        if (at < 0 && usual[k] >= (long long)s->nA) at = usual[k];
        if (at >= 0 && at == bi) return 1;
    }
    return 0;
}

int cst_apply(cstats *s, uint8_t **out, size_t *out_n, char *err, size_t err_sz) {
    *out = NULL;
    *out_n = 0;
    if (!s->nch) return 0;
    size_t nf = 0, capf = s->nch * 2 + 16;
    sfinal *f = calloc(capf, sizeof *f);
    if (!f) return cmp_fail(err, err_sz, "out of memory");
    for (size_t i = 0; i < s->nch; i++) {
        int g = s->ch[i].g;
        size_t r = s->ch[i].r;
        int type = GROUPS[g].type;
        if (g == MONEY_GROUP && is_money_base(s, s->g[g].base[r])) { free(f); return cmp_fail(err, err_sz, "protected_stat"); }
        cval nv;
        if (coerce(type, s->ch[i].newv, &nv, err, err_sz) < 0) { free(f); return -1; }
        if (same(type, nv, s->g[g].val[r])) continue;
        f[nf].g = g; f[nf].r = r; f[nf].nv = nv; f[nf].expl = s->g[g].owner[r] == 0;
        nf++;
    }
    /* the game-wide total (owner 0) kept equal to Lucia + Jason where it was equal before */
    size_t n0 = nf;
    for (size_t k = 0; k < n0; k++) {
        int g = f[k].g;
        size_t r = f[k].r;
        int type = GROUPS[g].type;
        sgrp *G = &s->g[g];
        if (type == ST_BOOL || (G->owner[r] != 1 && G->owner[r] != 2)) continue;
        long long rr[3] = {-1, -1, -1};
        for (size_t x = 0; x < G->count; x++) {            /* `where`: the last row of each key wins */
            if (G->base[x] != G->base[r] || G->qual[x] != G->qual[r]) continue;
            if (G->owner[x] >= 0 && G->owner[x] <= 2) rr[G->owner[x]] = (long long)x;
        }
        if (rr[0] < 0 || rr[1] < 0 || rr[2] < 0) continue;
        sfinal *e0 = ffind(f, nf, g, (size_t)rr[0]);
        if (e0 && e0->expl) continue;
        cval v0 = G->val[rr[0]], v1 = G->val[rr[1]], v2 = G->val[rr[2]];
        cval sum12;
        if (type == ST_FLOAT || v1.k == CV_FLOAT || v2.k == CV_FLOAT) sum12 = cv_float(cv_num(v1) + cv_num(v2));
        else sum12 = cv_int(v1.i + v2.i);
        if (!same(type, v0, sum12)) continue;
        sfinal *e1 = ffind(f, nf, g, (size_t)rr[1]), *e2 = ffind(f, nf, g, (size_t)rr[2]);
        cval a = e1 ? e1->nv : v1, b = e2 ? e2->nv : v2, tot;
        cval sum = (type == ST_FLOAT || a.k == CV_FLOAT || b.k == CV_FLOAT) ? cv_float(cv_num(a) + cv_num(b))
                                                                           : cv_int(a.i + b.i);
        if (coerce(type, sum, &tot, err, err_sz) < 0) { free(f); return -1; }
        if (!same(type, tot, v0)) {
            if (e0) e0->nv = tot;
            else {
                if (nf == capf) {
                    capf *= 2;
                    sfinal *p = realloc(f, capf * sizeof *p);
                    if (!p) { free(f); return cmp_fail(err, err_sz, "out of memory"); }
                    f = p;
                }
                f[nf].g = g; f[nf].r = (size_t)rr[0]; f[nf].nv = tot; f[nf].expl = 0;
                nf++;
            }
        }
    }
    /* money-earned totals follow the earned sources edited */
    double delta[3] = {0, 0, 0};
    int any_delta = 0;
    for (size_t k = 0; k < nf; k++) {
        sgrp *G = &s->g[f[k].g];
        size_t r = f[k].r;
        long long o = G->owner[r];
        if (s->A[G->base[r]] == LIFETIME_EARNED && G->qual[r] && is_earn_source(s->Q[G->qual[r]]) && (o == 1 || o == 2)) {
            delta[o] += cv_num(f[k].nv) - cv_num(G->val[r]);
            any_delta = 1;
        }
    }
    if (any_delta && (delta[1] != 0 || delta[2] != 0)) {
        for (int gi = 0; gi < NGROUPS; gi++) {
            sgrp *G = &s->g[gi];
            if (!G->present) continue;
            for (size_t r = 0; r < G->count; r++) {
                if (s->A[G->base[r]] != LIFETIME_EARNED || G->qual[r] != 0 || ffind(f, nf, gi, r)) continue;
                long long o = G->owner[r];
                double add = o == 0 ? delta[1] + delta[2] : (o == 1 || o == 2) ? delta[o] : 0;
                if (add == 0) continue;
                double nvd = cv_num(G->val[r]) + add;
                if (nvd < 0) nvd = 0;
                cval nv, raw = GROUPS[gi].type == ST_FLOAT ? cv_float(nvd) : cv_int((long long)nvd);
                if (coerce(GROUPS[gi].type, raw, &nv, err, err_sz) < 0) { free(f); return -1; }
                if (nf == capf) {
                    capf *= 2;
                    sfinal *p = realloc(f, capf * sizeof *p);
                    if (!p) { free(f); return cmp_fail(err, err_sz, "out of memory"); }
                    f = p;
                }
                f[nf].g = gi; f[nf].r = r; f[nf].nv = nv; f[nf].expl = 0;
                nf++;
            }
        }
    }
    if (!nf) { free(f); return 0; }
    /* write each group's value tokens (savedit._val_span) */
    ctext t = {0};
    if (ct_set(&t, s->t, s->n) < 0) { free(f); return cmp_fail(err, err_sz, "out of memory"); }
    /* sorted group keys */
    int order[NGROUPS], no = 0;
    for (int gi = 0; gi < NGROUPS; gi++) {
        int used = 0;
        for (size_t k = 0; k < nf; k++) if (f[k].g == gi) used = 1;
        if (used) order[no++] = gi;
    }
    for (int a = 0; a < no; a++)
        for (int b = a + 1; b < no; b++)
            if (strcmp(GROUPS[order[b]].key, GROUPS[order[a]].key) < 0) { int x = order[a]; order[a] = order[b]; order[b] = x; }
    for (int oi = 0; oi < no; oi++) {
        int gi = order[oi];
        sgrp *G = &s->g[gi];
        char key[24];
        snprintf(key, sizeof key, "\"%s\":", GROUPS[gi].key);
        const uint8_t *gp = memfind(t.p, t.n, key, 0);
        if (!gp || memfind(t.p, t.n, key, (size_t)(gp - t.p) + 1)) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
        const uint8_t *kp = memfind(t.p, t.n, "\"$0x450ce2f0\":", (size_t)(gp - t.p));
        if (!kp) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
        size_t p = (size_t)(kp - t.p) + strlen("\"$0x450ce2f0\":");
        if (p < t.n && t.p[p] == '{') {                    /* {"$content":"<name>","$data": */
            const char *pre = "{\"$content\":\"";
            if (p + strlen(pre) > t.n || memcmp(t.p + p, pre, strlen(pre)) != 0) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
            p += strlen(pre);
            while (p < t.n && ((t.p[p] >= 'a' && t.p[p] <= 'z') || (t.p[p] >= '0' && t.p[p] <= '9') || t.p[p] == '_')) p++;
            const char *mid = "\",\"$data\":";
            if (p + strlen(mid) > t.n || memcmp(t.p + p, mid, strlen(mid)) != 0) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
            p += strlen(mid);
        }
        if (p >= t.n || t.p[p] != '[') { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
        size_t vs = p + 1, ve = vs;
        while (ve < t.n && t.p[ve] != ']') ve++;
        if (ve >= t.n) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
        size_t count = 0;
        if (ve > vs) { count = 1; for (size_t q = vs; q < ve; q++) if (t.p[q] == ',') count++; }
        if (count != G->count) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "layout_changed"); }
        gj_span *toks = malloc((count ? count : 1) * sizeof *toks);
        if (!toks) { ct_free(&t); free(f); return cmp_fail(err, err_sz, "out of memory"); }
        size_t q = vs, ti = 0;
        while (ti < count) {
            size_t e = q;
            while (e < ve && t.p[e] != ',') e++;
            toks[ti].s = q; toks[ti].e = e; ti++;
            q = e + 1;
        }
        ctext nt = {0};
        int bad = 0;
        for (size_t r = 0; r < count && !bad; r++) {
            if (r) ct_put(&nt, ",", 1);
            sfinal *e = ffind(f, nf, gi, r);
            if (!e) { ct_put(&nt, t.p + toks[r].s, toks[r].e - toks[r].s); continue; }
            /* the old token must read as the value the row had */
            gj_span ts = toks[r];
            while (ts.s < ts.e && (t.p[ts.s] == ' ')) ts.s++;
            cval old;
            if (parse_cval(t.p, ts, &old) < 0 || !same(GROUPS[gi].type, old, G->val[r])) { bad = 1; break; }
            if (GROUPS[gi].type == ST_BOOL && old.k != CV_BOOL) { bad = 1; break; }
            char b[64];
            fmt_val(GROUPS[gi].type, e->nv, b);
            ct_puts(&nt, b);
        }
        free(toks);
        if (bad) { ct_free(&nt); ct_free(&t); free(f); return cmp_fail(err, err_sz, "verify_failed"); }
        if (ct_splice(&t, vs, ve, nt.p ? nt.p : (uint8_t *)"", nt.n) < 0) { ct_free(&nt); ct_free(&t); free(f); return cmp_fail(err, err_sz, "out of memory"); }
        ct_free(&nt);
    }
    free(f);
    *out = t.p;
    *out_n = t.n;
    return 1;
}

int cst_open(csave *s, cstats **st, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n;
    if (cs_text(s, 0x0635cbd9u, &t, &n, err, err_sz) < 0) return -1;
    return cst_load(st, t, n, err, err_sz);
}

int cst_commit(cstats *st, csave *s, char *err, size_t err_sz) {
    uint8_t *o = NULL;
    size_t on = 0;
    int r = cst_apply(st, &o, &on, err, err_sz);
    if (r < 0) return -1;
    if (r == 0) return 0;
    int w = cs_set(s, 0x0635cbd9u, o, on, err, err_sz);
    free(o);
    return w < 0 ? -1 : 1;
}

/* ================================================================ checklist */
double cmp_overall(const cstats *st) {
    double acc = 0.0;
    for (int i = 0; i < CMP_LINES_N; i++) {
        cval v = cst_value(st, CMP_TP, CMP_LINES[i].qual, CST_STORY);
        double p = v.k == CV_NONE ? 0.0 : cv_num(v);
        double wgt = (double)(float)((double)CMP_LINES[i].weight / 100.0);
        double term = (double)(float)(wgt * (double)(float)p);
        acc = (double)(float)(acc + term);
    }
    return acc;
}

int cmp_refresh_overall(cstats *st) {
    if (cst_value(st, CMP_TP, 0, CST_STORY).k == CV_NONE) return 1;
    cst_set(st, CMP_TP, 0, CST_STORY, cv_float(cmp_overall(st)));
    return 0;
}

int cmp_checklist_apply(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) { cs_close(&s); return -1; }
    if (cmp_refresh_overall(st)) { cst_free(st); cs_close(&s); return cmp_fail(err, err_sz, "layout_changed"); }
    int r = cst_commit(st, &s, err, err_sz);
    cst_free(st);
    if (r > 0) {
        r = cs_build(&s, err, err_sz);
        if (r == 0) cmp_log(log, "completion.checklist: 100%% completion recomputed");
    }
    cs_close(&s);
    return r < 0 ? -1 : 0;
}

int g6_checklist_recompute(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    return cmp_checklist_apply(j, log, err, err_sz);
}

/* ================================================================ challenges records and scores */
#define K_SETS "$0x38dd9b9b"
int cmp_ch_records(const uint8_t *t, size_t n, cmp_chrec_t **out, size_t *cnt, char *err, size_t err_sz) {
    char k_sets[16], k_setid[16], k_list[16], k_param[16], k_id[16], k_done[16];
    cmp_key(k_sets, g6_joaat("savedChallengeSets"));
    cmp_key(k_setid, g6_joaat("challengeSetId"));
    cmp_key(k_list, g6_joaat("savedChallenges"));
    cmp_key(k_param, g6_joaat("pSaveParam"));
    cmp_key(k_id, g6_joaat("challengeId"));
    cmp_key(k_done, g6_joaat("isComplete"));
    char k_sec[16];
    cmp_key(k_sec, CMP_SEC_CHALLENGES);
    gj_span sets;
    *out = NULL;
    *cnt = 0;
    if (sj_walk(t, n, &sets, CMP_CODE, k_sec, k_sets, (const char *)NULL) < 0) return cmp_fail(err, err_sz, "layout_changed");
    sj_it it;
    gj_span sv;
    if (sj_arr(&it, t, n, sets.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
    size_t c = 0, cap = 0;
    cmp_chrec_t *a = NULL;
    int r;
    while ((r = sj_arr_next(&it, &sv)) == 1) {
        gj_span idv = {0, 0}, lv = {0, 0};
        int has_id = 0, has_l = 0;
        sj_it mi;
        sj_mem m;
        if (sj_obj(&mi, t, n, sv.s) < 0) goto bad;
        int rr;
        while ((rr = sj_obj_next(&mi, &m)) == 1) {
            if (sj_key_is(t, &m, k_setid)) { idv.s = m.vs; idv.e = m.ve; has_id = 1; }
            else if (sj_key_is(t, &m, k_list)) { lv.s = m.vs; lv.e = m.ve; has_l = 1; }
        }
        if (rr < 0 || !has_id || !has_l) goto bad;
        uint32_t sid;
        if (sj_hexval(t, n, idv.s, &sid) < 0) goto bad;
        sj_it li;
        gj_span rv;
        if (sj_arr(&li, t, n, lv.s) < 0) goto bad;
        int idx = 0;
        while ((rr = sj_arr_next(&li, &rv)) == 1) {
            gj_span dv = {0, 0}, pv = {0, 0}, iv = {0, 0};
            int hd = 0, hp = 0, hi = 0;
            sj_it ri;
            if (sj_obj(&ri, t, n, rv.s) < 0) goto bad;
            int r3;
            while ((r3 = sj_obj_next(&ri, &m)) == 1) {
                if (sj_key_is(t, &m, k_done)) { dv.s = m.vs; dv.e = m.ve; hd = 1; }
                else if (sj_key_is(t, &m, k_param)) { pv.s = m.vs; pv.e = m.ve; hp = 1; }
                else if (sj_key_is(t, &m, k_id)) { iv.s = m.vs; iv.e = m.ve; hi = 1; }
            }
            if (r3 < 0 || !hd || !hp || !hi) goto bad;
            if (!sj_tok_eq(t, dv, "true") && !sj_tok_eq(t, dv, "false")) goto bad;
            uint32_t id;
            if (sj_hexval(t, n, iv.s, &id) < 0) goto bad;
            if (c == cap) {
                cap = cap ? cap * 2 : 256;
                cmp_chrec_t *p = realloc(a, cap * sizeof *p);
                if (!p) goto bad;
                a = p;
            }
            a[c].set = sid; a[c].id = id; a[c].index = idx++; a[c].done = sj_tok_eq(t, dv, "true");
            a[c].rec = rv; a[c].param = pv; a[c].done_span = dv;
            c++;
        }
        if (rr < 0) goto bad;
    }
    if (r < 0) goto bad;
    *out = a;
    *cnt = c;
    return 0;
bad:
    free(a);
    return cmp_fail(err, err_sz, "layout_changed");
}

int cmp_ch_scores(const uint8_t *t, size_t n, gj_span param, cmp_score_t **out, size_t *cnt, size_t *cap,
                  char *err, size_t err_sz) {
    if (param.s >= n || t[param.s] != '{') return 0;
    static char k_sub[16], k_score[16], k_src[16], k_base[16], k_item[16], k_scope[16];
    if (!k_sub[0]) {
        cmp_key(k_sub, g6_joaat("saveParams"));
        cmp_key(k_score, g6_joaat("score"));
        cmp_key(k_src, g6_joaat("sourceId"));
        cmp_key(k_base, g6_joaat("BaseId"));
        cmp_key(k_item, g6_joaat("ItemId"));
        cmp_key(k_scope, g6_joaat("Scope"));
    }
    gj_span sub = {0, 0}, score = {0, 0}, src = {0, 0};
    int hsub = 0, hscore = 0, hsrc = 0;
    sj_it it;
    sj_mem m;
    if (sj_obj(&it, t, n, param.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
    int r;
    while ((r = sj_obj_next(&it, &m)) == 1) {          /* dict(): the last of a key wins */
        if (sj_key_is(t, &m, k_sub)) { sub.s = m.vs; sub.e = m.ve; hsub = 1; }
        else if (sj_key_is(t, &m, k_score)) { score.s = m.vs; score.e = m.ve; hscore = 1; }
        else if (sj_key_is(t, &m, k_src)) { src.s = m.vs; src.e = m.ve; hsrc = 1; }
    }
    if (r < 0) return cmp_fail(err, err_sz, "layout_changed");
    if (hsub) {
        sj_it ai;
        gj_span ev;
        if (sj_arr(&ai, t, n, sub.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
        while ((r = sj_arr_next(&ai, &ev)) == 1)
            if (cmp_ch_scores(t, n, ev, out, cnt, cap, err, err_sz) < 0) return -1;
        if (r < 0) return cmp_fail(err, err_sz, "layout_changed");
    }
    if (hscore && hsrc && t[src.s] == '{') {
        gj_span b = {0, 0}, i = {0, 0}, sc = {0, 0};
        int hb = 0, hi = 0, hs = 0;
        sj_it si;
        if (sj_obj(&si, t, n, src.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
        while ((r = sj_obj_next(&si, &m)) == 1) {
            if (sj_key_is(t, &m, k_base)) { b.s = m.vs; b.e = m.ve; hb = 1; }
            else if (sj_key_is(t, &m, k_item)) { i.s = m.vs; i.e = m.ve; hi = 1; }
            else if (sj_key_is(t, &m, k_scope)) { sc.s = m.vs; sc.e = m.ve; hs = 1; }
        }
        if (r < 0) return cmp_fail(err, err_sz, "layout_changed");
        if (hb) {
            if (!hi || !hs) return cmp_fail(err, err_sz, "bad_request");        /* KeyError in Python */
            uint32_t bb, ii, oo;
            if (sj_hexval(t, n, b.s, &bb) < 0 || sj_hexval(t, n, i.s, &ii) < 0 || sj_hexval(t, n, sc.s, &oo) < 0)
                return cmp_fail(err, err_sz, "layout_changed");
            if (*cnt == *cap) {
                size_t nc = *cap ? *cap * 2 : 16;
                cmp_score_t *p = realloc(*out, nc * sizeof *p);
                if (!p) return cmp_fail(err, err_sz, "out of memory");
                *out = p;
                *cap = nc;
            }
            (*out)[*cnt].score = score;
            (*out)[*cnt].base = bb;
            (*out)[*cnt].item = ii;
            (*out)[*cnt].scope = oo;
            (*cnt)++;
        }
    }
    return 0;
}

int cmp_moves_put(cmp_moves *m, uint32_t base, uint32_t qual, uint32_t owner, cval old, cval now) {
    for (size_t i = 0; i < m->n; i++) {
        if (m->v[i].base == base && m->v[i].qual == qual && m->v[i].owner == owner) {
            m->v[i].now = now;        /* (first old, latest) */
            return 0;
        }
    }
    if (m->n == m->cap) {
        size_t c = m->cap ? m->cap * 2 : 32;
        cmp_moved_t *p = realloc(m->v, c * sizeof *p);
        if (!p) return -1;
        m->v = p;
        m->cap = c;
    }
    m->v[m->n].base = base; m->v[m->n].qual = qual; m->v[m->n].owner = owner;
    m->v[m->n].old = old; m->v[m->n].now = now;
    m->n++;
    return 0;
}

void cmp_moves_free(cmp_moves *m) {
    free(m->v);
    memset(m, 0, sizeof *m);
}

typedef struct { size_t a, z; char tok[32]; } tedit;

static int tedit_cmp(const void *x, const void *y) {
    const tedit *a = x, *b = y;
    return a->a < b->a ? 1 : a->a > b->a ? -1 : 0;     /* from the end */
}

static int apply_tedits(const uint8_t *t, size_t n, tedit *e, size_t ne, uint8_t **out, size_t *out_n,
                        char *err, size_t err_sz) {
    if (!ne) { *out = NULL; *out_n = 0; return 0; }
    qsort(e, ne, sizeof *e, tedit_cmp);
    ctext c = {0};
    if (ct_set(&c, t, n) < 0) return cmp_fail(err, err_sz, "out of memory");
    size_t last = n + 1;
    for (size_t i = 0; i < ne; i++) {
        if (e[i].z > last) { ct_free(&c); return cmp_fail(err, err_sz, "layout_changed"); }
        if (ct_splice(&c, e[i].a, e[i].z, e[i].tok, strlen(e[i].tok)) < 0) { ct_free(&c); return cmp_fail(err, err_sz, "out of memory"); }
        last = e[i].a;
    }
    *out = c.p;
    *out_n = c.n;
    return 1;
}

int cmp_mirror_trackers(const uint8_t *t, size_t n, const cmp_moves *moved, uint8_t **out, size_t *out_n,
                        char *err, size_t err_sz) {
    *out = NULL;
    *out_n = 0;
    cmp_chrec_t *recs = NULL;
    size_t nr = 0;
    if (cmp_ch_records(t, n, &recs, &nr, err, err_sz) < 0) return -1;
    tedit *e = NULL;
    size_t ne = 0, ce = 0;
    cmp_score_t *sc = NULL;
    size_t cs = 0;
    for (size_t i = 0; i < nr; i++) {
        if (recs[i].done) continue;
        size_t ns = 0;
        if (cmp_ch_scores(t, n, recs[i].param, &sc, &ns, &cs, err, err_sz) < 0) { free(recs); free(sc); free(e); return -1; }
        for (size_t k = 0; k < ns; k++) {
            const cmp_moved_t *mv = NULL;
            for (size_t q = 0; q < moved->n; q++)
                if (moved->v[q].base == sc[k].base && moved->v[q].qual == sc[k].item && moved->v[q].owner == sc[k].scope) {
                    mv = &moved->v[q];
                    break;
                }
            if (!mv) continue;
            gj_span s = sc[k].score;
            size_t p = s.s;
            while (p < s.e && t[p] == '-') p++;
            int digits = p < s.e;
            for (size_t q = p; q < s.e; q++) if (t[q] < '0' || t[q] > '9') digits = 0;
            if (mv->old.k == CV_BOOL || mv->old.k == CV_FLOAT || !digits) continue;
            char old[32];
            snprintf(old, sizeof old, "%lld", mv->old.i);
            if (!sj_tok_eq(t, s, old)) continue;
            if (ne == ce) {
                ce = ce ? ce * 2 : 16;
                tedit *pp = realloc(e, ce * sizeof *pp);
                if (!pp) { free(recs); free(sc); free(e); return cmp_fail(err, err_sz, "out of memory"); }
                e = pp;
            }
            e[ne].a = s.s;
            e[ne].z = s.e;
            snprintf(e[ne].tok, sizeof e[ne].tok, "%lld", mv->now.k == CV_FLOAT ? (long long)mv->now.f : mv->now.i);
            ne++;
        }
    }
    free(recs);
    free(sc);
    int r = apply_tedits(t, n, e, ne, out, out_n, err, err_sz);
    free(e);
    return r;
}

int cmp_mirror_into(csave *s, const cmp_moves *moved, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n;
    if (cs_text(s, CMP_SEC_CHALLENGES, &t, &n, err, err_sz) < 0) return -1;
    uint8_t *o = NULL;
    size_t on = 0;
    int r = cmp_mirror_trackers(t, n, moved, &o, &on, err, err_sz);
    if (r < 0) return -1;
    if (o && (on != n || memcmp(o, t, n) != 0)) {
        int w = cs_set(s, CMP_SEC_CHALLENGES, o, on, err, err_sz);
        free(o);
        return w < 0 ? -1 : 1;
    }
    free(o);
    return 0;
}

int cmp_track_scores(const uint8_t *t, size_t n, const cmp_track_t *tr, size_t ntr, uint8_t **out, size_t *out_n,
                     char *err, size_t err_sz) {
    *out = NULL;
    *out_n = 0;
    cmp_chrec_t *recs = NULL;
    size_t nr = 0;
    if (cmp_ch_records(t, n, &recs, &nr, err, err_sz) < 0) return -1;
    tedit *e = NULL;
    size_t ne = 0, ce = 0;
    cmp_score_t *sc = NULL;
    size_t cs = 0;
    for (size_t i = 0; i < nr; i++) {
        if (recs[i].done) continue;
        size_t ns = 0;
        if (cmp_ch_scores(t, n, recs[i].param, &sc, &ns, &cs, err, err_sz) < 0) { free(recs); free(sc); free(e); return -1; }
        for (size_t k = 0; k < ns; k++) {
            for (size_t q = 0; q < ntr; q++) {
                if (tr[q].base != sc[k].base || tr[q].item != sc[k].item || tr[q].scope != sc[k].scope) continue;
                char old[32];
                snprintf(old, sizeof old, "%lld", tr[q].old);
                if (sj_tok_eq(t, sc[k].score, old)) {
                    if (ne == ce) {
                        ce = ce ? ce * 2 : 16;
                        tedit *pp = realloc(e, ce * sizeof *pp);
                        if (!pp) { free(recs); free(sc); free(e); return cmp_fail(err, err_sz, "out of memory"); }
                        e = pp;
                    }
                    e[ne].a = sc[k].score.s;
                    e[ne].z = sc[k].score.e;
                    snprintf(e[ne].tok, sizeof e[ne].tok, "%lld", tr[q].now);
                    ne++;
                }
                break;
            }
        }
    }
    free(recs);
    free(sc);
    int r = apply_tedits(t, n, e, ne, out, out_n, err, err_sz);
    free(e);
    return r;
}

/* ================================================================ unlock lists (weaponunlocks._lists) */
static int typed_check(const uint8_t *t, size_t n, size_t obj, const char *content, int *has, gj_span *inner,
                       gj_span **toks, size_t *ntok) {
    sj_it it;
    sj_mem m;
    int hc = 0;
    gj_span cv = {0, 0};
    if (sj_obj(&it, t, n, obj) < 0) return -1;
    int r;
    while ((r = sj_obj_next(&it, &m)) == 1) {
        if (sj_key_is(t, &m, "$content")) { hc = 1; cv.s = m.vs; cv.e = m.ve; }
        else if (!sj_key_is(t, &m, "$data")) return -1;
    }
    if (r < 0 || !hc) return -1;
    char want[32];
    snprintf(want, sizeof want, "\"%s\"", content);
    if (!sj_tok_eq(t, cv, want)) return -1;
    return sj_typed(t, n, obj, has, inner, toks, ntok);
}

static size_t count_str(const uint8_t *t, size_t n, const char *needle) {
    size_t c = 0, k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (t[i] == (uint8_t)needle[0] && memcmp(t + i, needle, k) == 0) { c++; i += k - 1; }
    return c;
}

void cmp_ul_free(cmp_ulists *ul) {
    for (size_t i = 0; i < ul->nl; i++) free(ul->l[i].toks);
    free(ul->l);
    free(ul->e);
    memset(ul, 0, sizeof *ul);
}

static int ul_add(cmp_ulists *ul, uint32_t id, int sec, int pos, int state) {
    if (ul->n == ul->cap) {
        size_t c = ul->cap ? ul->cap * 2 : 1024;
        cmp_ul_ent *p = realloc(ul->e, c * sizeof *p);
        if (!p) return -1;
        ul->e = p;
        ul->cap = c;
    }
    ul->e[ul->n].id = id; ul->e[ul->n].sec = sec; ul->e[ul->n].pos = pos; ul->e[ul->n].state = state;
    ul->n++;
    return 0;
}

const cmp_ul_ent *cmp_ul_find(const cmp_ulists *ul, uint32_t id) {
    for (size_t i = 0; i < ul->n; i++) if (ul->e[i].id == id) return &ul->e[i];
    return NULL;
}

static int ul_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

int cmp_ul_read(const csave *s, cmp_ulists *ul, char *err, size_t err_sz) {
    memset(ul, 0, sizeof *ul);
    const char *K1 = "\"$0xc17a88eb\"", *K2 = "\"$0xd681b464\"";
    for (uint32_t si = 0; si < s->n; si++) {
        const uint8_t *t;
        size_t n;
        cs_text_i(s, si, &t, &n);
        size_t c1 = count_str(t, n, K1), c2 = count_str(t, n, K2);
        if (!c1 && !c2) continue;
        if (c1 != 1 || c2 != 1) goto bad;
        char ks[16];
        gj_span pay;
        if (sj_walk(t, n, &pay, CMP_CODE, cmp_key(ks, s->j->hash[si]), (const char *)NULL) < 0) goto bad;
        gj_span idv, stv;
        if (sj_member(t, n, pay.s, "$0xc17a88eb", &idv) < 0 || sj_member(t, n, pay.s, "$0xd681b464", &stv) < 0) goto bad;
        int h1, h2;
        gj_span in1, in2, *it1 = NULL, *it2 = NULL;
        size_t n1 = 0, n2 = 0;
        if (typed_check(t, n, idv.s, "int_array", &h1, &in1, &it1, &n1) < 0) goto bad;
        if (typed_check(t, n, stv.s, "char_array", &h2, &in2, &it2, &n2) < 0) { free(it1); goto bad; }
        if (n1 != n2) { free(it1); free(it2); goto bad; }
        for (size_t i = 0; i < n1; i++) {
            gj_span a = it1[i], b = it2[i];
            size_t p = a.s;
            if (p < a.e && t[p] == '-') p++;
            if (p >= a.e) { free(it1); free(it2); goto bad; }
            for (size_t q = p; q < a.e; q++) if (t[q] < '0' || t[q] > '9') { free(it1); free(it2); goto bad; }
            long long v;
            if (sj_tok_ll(t, a, &v) < 0 || v < -2147483648LL || v > 4294967295LL) { free(it1); free(it2); goto bad; }
            if (b.e <= b.s || b.e - b.s > 3) { free(it1); free(it2); goto bad; }
            for (size_t q = b.s; q < b.e; q++) if (t[q] < '0' || t[q] > '9') { free(it1); free(it2); goto bad; }
            long long st;
            sj_tok_ll(t, b, &st);
            if (st > 255) { free(it1); free(it2); goto bad; }
            if (ul_add(ul, (uint32_t)v, (int)si, (int)i, (int)st) < 0) { free(it1); free(it2); goto bad; }
        }
        free(it1);
        cmp_ul_list *nl = realloc(ul->l, (ul->nl + 1) * sizeof *nl);
        if (!nl) { free(it2); goto bad; }
        ul->l = nl;
        ul->l[ul->nl].sec = (int)si;
        ul->l[ul->nl].has = h2;
        ul->l[ul->nl].inner = in2;
        ul->l[ul->nl].toks = it2;
        ul->l[ul->nl].ntok = n2;
        ul->nl++;
    }
    /* every id once across the lists */
    if (ul->n > 1) {
        uint32_t *ids = malloc(ul->n * sizeof *ids);
        if (!ids) goto bad;
        for (size_t i = 0; i < ul->n; i++) ids[i] = ul->e[i].id;
        qsort(ids, ul->n, sizeof *ids, ul_cmp);
        for (size_t i = 1; i < ul->n; i++) if (ids[i] == ids[i - 1]) { free(ids); goto bad; }
        free(ids);
    }
    return 0;
bad:
    cmp_ul_free(ul);
    return cmp_fail(err, err_sz, "unlock_layout");
}

int cmp_ul_write(csave *s, const cmp_ulists *ul, const cmp_ul_change *ch, size_t n, char *err, size_t err_sz) {
    for (size_t li = 0; li < ul->nl; li++) {
        const cmp_ul_list *L = &ul->l[li];
        int touched = 0;
        for (size_t k = 0; k < n; k++) {
            const cmp_ul_ent *e = cmp_ul_find(ul, ch[k].id);
            if (e && e->sec == L->sec) touched = 1;
        }
        if (!touched) continue;
        if (!L->has) return cmp_fail(err, err_sz, "verify_failed");
        const uint8_t *t;
        size_t tn;
        cs_text_i(s, (uint32_t)L->sec, &t, &tn);
        ctext j = {0};
        for (size_t i = 0; i < L->ntok; i++) {
            if (i) ct_put(&j, ",", 1);
            int nv = -1;
            for (size_t k = 0; k < n; k++) {
                const cmp_ul_ent *e = cmp_ul_find(ul, ch[k].id);
                if (e && e->sec == L->sec && e->pos == (int)i) {
                    char old[8];
                    snprintf(old, sizeof old, "%d", ch[k].old);
                    if (!sj_tok_eq(t, L->toks[i], old)) { ct_free(&j); return cmp_fail(err, err_sz, "verify_failed"); }
                    nv = ch[k].now;
                }
            }
            if (nv >= 0) ct_printf(&j, "%d", nv);
            else ct_put(&j, t + L->toks[i].s, L->toks[i].e - L->toks[i].s);
        }
        ctext o = {0};
        ct_set(&o, t, tn);
        if (ct_splice(&o, L->inner.s, L->inner.e, j.p ? j.p : (uint8_t *)"", j.n) < 0) { ct_free(&j); ct_free(&o); return cmp_fail(err, err_sz, "out of memory"); }
        ct_free(&j);
        int r = cs_set_i(s, (uint32_t)L->sec, o.p, o.n, err, err_sz);
        ct_free(&o);
        if (r < 0) return -1;
    }
    return 0;
}

/* ================================================================ discovery */
const cmp_dcat_t *cmp_dcat(uint32_t h) {
    for (int i = 0; i < CMP_DCATS_N; i++) if (CMP_DCATS[i].hash == h) return &CMP_DCATS[i];
    return NULL;
}

void cmp_disc_free(cmp_dstate_t *ds) {
    free(ds->names);
    free(ds->recs);
    memset(ds, 0, sizeof *ds);
}

const cmp_drec_t *cmp_disc_rec(const cmp_dstate_t *ds, uint32_t h) {
    for (size_t i = 0; i < ds->nrecs; i++) if (ds->recs[i].hash == h) return &ds->recs[i];   /* dict: last wins below */
    return NULL;
}

int cmp_disc_named(const cmp_dstate_t *ds, uint32_t h) {
    for (size_t i = 0; i < ds->nnames; i++) if (ds->names[i] == h) return 1;
    return 0;
}

static int popcount32(uint32_t x) {
    int c = 0;
    while (x) { c += x & 1; x >>= 1; }
    return c;
}

int cmp_disc_state(const uint8_t *t, size_t n, cmp_dstate_t *ds, char *err, size_t err_sz) {
    memset(ds, 0, sizeof *ds);
    char ks[16], k_disc[16], k_name[16];
    cmp_key(k_disc, g6_joaat("Discovered"));
    cmp_key(k_name, g6_joaat("Name"));
    gj_span root;
    if (sj_walk(t, n, &root, CMP_CODE, cmp_key(ks, CMP_SEC_DISCOVERY), (const char *)NULL) < 0) goto bad;
    gj_span dsv, rsv;
    if (sj_member(t, n, root.s, k_disc, &dsv) < 0 || sj_member(t, n, root.s, "$0x713b0597", &rsv) < 0) goto bad;
    sj_it it;
    gj_span v;
    int r;
    size_t cap = 0;
    if (sj_arr(&it, t, n, dsv.s) < 0) goto bad;
    while ((r = sj_arr_next(&it, &v)) == 1) {
        uint32_t h;
        if (sj_hexval(t, n, v.s, &h) < 0) goto bad;
        if (ds->nnames == cap) {
            cap = cap ? cap * 2 : 64;
            uint32_t *p = realloc(ds->names, cap * sizeof *p);
            if (!p) goto bad;
            ds->names = p;
        }
        ds->names[ds->nnames++] = h;
    }
    if (r < 0) goto bad;
    cap = 0;
    if (sj_arr(&it, t, n, rsv.s) < 0) goto bad;
    int idx = 0;
    while ((r = sj_arr_next(&it, &v)) == 1) {
        gj_span nv, bv;
        if (sj_member(t, n, v.s, k_name, &nv) < 0 || sj_member(t, n, v.s, k_disc, &bv) < 0) goto bad;
        uint32_t h;
        if (sj_hexval(t, n, nv.s, &h) < 0) goto bad;
        gj_span bitsv;
        if (sj_member(t, n, bv.s, "$bits", &bitsv) < 0) goto bad;
        long long bits;
        if (sj_tok_ll(t, bitsv, &bits) < 0) goto bad;
        int has;
        gj_span inner, *toks = NULL;
        size_t nt = 0;
        if (sj_typed(t, n, bv.s, &has, &inner, &toks, &nt) < 0) goto bad;
        int found = 0;
        for (size_t i = 0; i < nt; i++) {
            gj_span q = toks[i];
            if (q.e - q.s >= 2 && t[q.s] == '"') { q.s++; q.e--; }
            uint64_t w;
            if (hexval_of(t + q.s, q.e - q.s, &w) < 0) { free(toks); goto bad; }
            found += popcount32((uint32_t)w);
        }
        free(toks);
        if (ds->nrecs == cap) {
            cap = cap ? cap * 2 : 64;
            cmp_drec_t *p = realloc(ds->recs, cap * sizeof *p);
            if (!p) goto bad;
            ds->recs = p;
        }
        /* {hash: record}: a hash seen twice keeps the later record */
        cmp_drec_t *dst = NULL;
        for (size_t i = 0; i < ds->nrecs; i++) if (ds->recs[i].hash == h) dst = &ds->recs[i];
        if (!dst) dst = &ds->recs[ds->nrecs++];
        dst->hash = h; dst->index = idx; dst->bits = (int)bits; dst->found = found; dst->nwords = (int)nt;
        dst->span = v; dst->bits_obj = bv;
        idx++;
    }
    if (r < 0) goto bad;
    return 0;
bad:
    cmp_disc_free(ds);
    return cmp_fail(err, err_sz, "layout_changed");
}

static int disc_label(char *b, size_t sz, uint32_t h, int n) {
    const cmp_dcat_t *c = cmp_dcat(h);
    if (c && c->label) return snprintf(b, sz, "%s", c->label);
    return n ? snprintf(b, sz, "Category %08x (%d locations)", h, n) : snprintf(b, sz, "Category %08x", h);
}

int cmp_disc_apply_ids(gjsav_t *j, const uint32_t *ids, size_t nids, int mode, int include_new, gj_buf *log,
                       char *err, size_t err_sz) {
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t0;
    size_t n0;
    cmp_dstate_t ds;
    int rc = -1;
    uint32_t *mv = NULL, *fill = NULL, *add = NULL;
    size_t nmv = 0, nfill = 0, nadd = 0;
    ctext t = {0};
    if (cs_text(&s, CMP_SEC_DISCOVERY, &t0, &n0, err, err_sz) < 0) { cs_close(&s); return -1; }
    if (cmp_disc_state(t0, n0, &ds, err, err_sz) < 0) { cs_close(&s); return -1; }
    mv = malloc((nids + 1) * sizeof *mv);
    fill = malloc((nids + 1) * sizeof *fill);
    add = malloc((nids + 1) * sizeof *add);
    if (!mv || !fill || !add) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    for (size_t i = 0; i < nids; i++) {
        uint32_t h = ids[i];
        int dup = 0;
        for (size_t k = 0; k < i; k++) if (ids[k] == h) dup = 1;          /* dict.fromkeys */
        if (dup || cmp_disc_named(&ds, h)) continue;
        const cmp_drec_t *rec = cmp_disc_rec(&ds, h);
        if (rec) {
            if (mode == 0) mv[nmv++] = h;
            else if (rec->found < rec->bits) fill[nfill++] = h;
        } else if (include_new && cmp_dcat(h)) add[nadd++] = h;
    }
    if (!nmv && !nfill && !nadd) { rc = 0; goto out; }
    if (ct_set(&t, t0, n0) < 0) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    /* 1) fill bitsets, the later span first */
    for (size_t a = 0; a < nfill; a++)
        for (size_t b = a + 1; b < nfill; b++)
            if (cmp_disc_rec(&ds, fill[b])->span.s > cmp_disc_rec(&ds, fill[a])->span.s) {
                uint32_t x = fill[a]; fill[a] = fill[b]; fill[b] = x;
            }
    for (size_t k = 0; k < nfill; k++) {
        const cmp_drec_t *rec = cmp_disc_rec(&ds, fill[k]);
        int has;
        gj_span inner;
        size_t nt = 0;
        gj_span *toks = NULL;
        if (sj_typed(t.p, t.n, rec->bits_obj.s, &has, &inner, &toks, &nt) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        free(toks);
        size_t nw = (size_t)(rec->bits / 32) + (rec->bits % 32 ? 1 : 0);
        if (nw != nt || !has) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        ctext w = {0};
        for (int q = 0; q < rec->bits / 32; q++) ct_printf(&w, "%s\"0xFFFFFFFF\"", q ? "," : "");
        if (rec->bits % 32) ct_printf(&w, "%s\"0x%08X\"", rec->bits / 32 ? "," : "", (unsigned)((1u << (rec->bits % 32)) - 1));
        ct_splice(&t, inner.s, inner.e, w.p, w.n);
        ct_free(&w);
        char lab[96];
        disc_label(lab, sizeof lab, rec->hash, rec->bits);
        cmp_log(log, "completion.discovery: %s %d -> %d (bits)", lab, rec->found, rec->bits);
    }
    /* 2) remove moved records */
    if (nmv) {
        char ks[16];
        gj_span root, rs;
        if (sj_walk(t.p, t.n, &root, CMP_CODE, cmp_key(ks, CMP_SEC_DISCOVERY), (const char *)NULL) < 0 ||
            sj_member(t.p, t.n, root.s, "$0x713b0597", &rs) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        gj_span *els = NULL;
        size_t ne = 0;
        if (sj_elements(t.p, t.n, rs.s, &els, &ne) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        ctext w = {0};
        ct_put(&w, "[", 1);
        int first = 1;
        for (size_t i = 0; i < ne; i++) {
            int drop = 0;
            for (size_t k = 0; k < nmv; k++) if (cmp_disc_rec(&ds, mv[k])->index == (int)i) drop = 1;
            if (drop) continue;
            if (!first) ct_put(&w, ",", 1);
            first = 0;
            ct_put(&w, t.p + els[i].s, els[i].e - els[i].s);
        }
        ct_put(&w, "]", 1);
        free(els);
        ct_splice(&t, rs.s, rs.e, w.p, w.n);
        ct_free(&w);
        for (size_t k = 0; k < nmv; k++) {
            const cmp_drec_t *rec = cmp_disc_rec(&ds, mv[k]);
            char lab[96];
            disc_label(lab, sizeof lab, rec->hash, rec->bits);
            cmp_log(log, "completion.discovery: %s %d -> %d", lab, rec->found, rec->bits);
        }
    }
    /* 3) names appended to Discovered */
    if (nmv || nadd) {
        char ks[16], kd[16];
        gj_span root, dsp;
        if (sj_walk(t.p, t.n, &root, CMP_CODE, cmp_key(ks, CMP_SEC_DISCOVERY), (const char *)NULL) < 0 ||
            sj_member(t.p, t.n, root.s, cmp_key(kd, g6_joaat("Discovered")), &dsp) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        ctext w = {0};
        if (dsp.e - dsp.s > 2) ct_put(&w, ",", 1);
        int first = 1;
        for (size_t k = 0; k < nmv; k++) { ct_printf(&w, "%s{\"$data\":\"0x%08x\"}", first ? "" : ",", mv[k]); first = 0; }
        for (size_t k = 0; k < nadd; k++) { ct_printf(&w, "%s{\"$data\":\"0x%08x\"}", first ? "" : ",", add[k]); first = 0; }
        ct_splice(&t, dsp.e - 1, dsp.e - 1, w.p, w.n);
        ct_free(&w);
        for (size_t k = 0; k < nadd; k++) {
            char lab[96];
            disc_label(lab, sizeof lab, add[k], cmp_dcat(add[k])->bits);
            cmp_log(log, "completion.discovery: %s added complete", lab);
        }
    }
    if (cs_set(&s, CMP_SEC_DISCOVERY, t.p, t.n, err, err_sz) < 0 || cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    ct_free(&t);
    free(mv);
    free(fill);
    free(add);
    cmp_disc_free(&ds);
    cs_close(&s);
    return rc;
}

int cmp_disc_collectible_state(gjsav_t *j, uint32_t h, int *found, int *bits) {
    int i = gjsav_find(j, CMP_SEC_DISCOVERY);
    if (i < 0) return -1;
    cmp_dstate_t ds;
    char e[64];
    if (cmp_disc_state(j->buf + j->off[i], j->sz[i], &ds, e, sizeof e) < 0) return -2;
    int r;
    if (cmp_disc_named(&ds, h)) r = 0;
    else {
        const cmp_drec_t *rec = cmp_disc_rec(&ds, h);
        if (rec) { r = 2; if (found) *found = rec->found; if (bits) *bits = rec->bits; }
        else r = 1;
    }
    cmp_disc_free(&ds);
    return r;
}

int cmp_disc_writable(int state, uint32_t h) {
    const cmp_dcat_t *c = cmp_dcat(h);
    int unconf = c && c->unconfirmed;
    return state != -1 && state != 0 && (!unconf || state == 2);
}

int cmp_disc_complete_collectible(gjsav_t *j, const uint32_t *ids, size_t n, gj_buf *log, char *err, size_t err_sz) {
    for (size_t i = 0; i < n; i++) {
        const cmp_dcat_t *c = cmp_dcat(ids[i]);
        if (!c || c->kind != 4) return cmp_fail(err, err_sz, "bad_request");
    }
    for (size_t i = 0; i < n; i++) {
        const cmp_dcat_t *c = cmp_dcat(ids[i]);
        if (c->unconfirmed && cmp_disc_collectible_state(j, ids[i], NULL, NULL) != 2) return cmp_fail(err, err_sz, "not_offered");
    }
    return cmp_disc_apply_ids(j, ids, n, 0, 1, log, err, err_sz);
}

/* ================================================================ inventory rows */
#define K_INVS "$0x789bdd41"
#define K_MAIN "$0xfc8f2620"
#define K_GUID "$0xb4bfeab1"
#define K_PARENT "$0xc5730137"
#define K_ITEM "$0xbe8e255c"
#define K_SLOT "$0x12ae4287"
#define K_QTY "$0xe3fead7a"
#define K_FLAG "$0x63b44f39"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
static const char *const K_SUBLISTS[4] = {"$0x6ebbccb1", "$0xc500ddf4", "$0x9098d12e", "$0x1085013f"};

static int col_ll(const uint8_t *t, size_t n, size_t obj, const char *key, long long **out, size_t *cnt) {
    gj_span v;
    *out = NULL;
    *cnt = 0;
    int r = gj_member(t, n, obj, key, &v);
    if (r == 1) return 0;                      /* _data(None) = [] */
    if (r < 0) return -1;
    if (t[v.s] == 'n') return 0;
    return load_ll(t, n, v.s, out, cnt);
}

void cmp_inv_free(cmp_inv_t *v) {
    free(v->guid); free(v->parent); free(v->item); free(v->slot); free(v->qty); free(v->parents); free(v->used);
    memset(v, 0, sizeof *v);
}

int cmp_inv_count(const uint8_t *t, size_t n, int *count) {
    char ks[16];
    gj_span invs;
    if (sj_walk(t, n, &invs, CMP_CODE, cmp_key(ks, CMP_SEC_INVENTORY), K_INVS, (const char *)NULL) < 0) return -1;
    size_t c = 0;
    if (gj_array_len(t, n, invs.s, &c) < 0) return -1;
    *count = (int)c;
    return 0;
}

int cmp_inv_read(const uint8_t *t, size_t n, int nth, cmp_inv_t *v, char *err, size_t err_sz) {
    memset(v, 0, sizeof *v);
    gj_span code, sec, invs, inv;
    char ks[16];
    if (gj_member(t, n, 0, CMP_CODE, &code) != 0 || gj_member(t, n, code.s, cmp_key(ks, CMP_SEC_INVENTORY), &sec) != 0 ||
        gj_member(t, n, sec.s, K_INVS, &invs) != 0 || gj_array_n(t, n, invs.s, (size_t)nth, &inv) != 0 || t[inv.s] != '{')
        return cmp_fail(err, err_sz, "layout_changed");
    gj_span main;
    size_t c1, c2, c3, c4, c5;
    if (gj_member(t, n, inv.s, K_MAIN, &main) == 0 && t[main.s] == '{') {
        if (col_ll(t, n, main.s, K_GUID, &v->guid, &c1) < 0 || col_ll(t, n, main.s, K_PARENT, &v->parent, &c2) < 0 ||
            col_ll(t, n, main.s, K_ITEM, &v->item, &c3) < 0 || col_ll(t, n, main.s, K_SLOT, &v->slot, &c4) < 0 ||
            col_ll(t, n, main.s, K_QTY, &v->qty, &c5) < 0) { cmp_inv_free(v); return cmp_fail(err, err_sz, "layout_changed"); }
        v->n = c1;
    }
    if (col_ll(t, n, inv.s, K_PARENTS, &v->parents, &v->nparents) < 0) { cmp_inv_free(v); return cmp_fail(err, err_sz, "layout_changed"); }
    long long *items = NULL;
    size_t ni = 0;
    if (col_ll(t, n, inv.s, K_ITEMS, &items, &ni) < 0) { cmp_inv_free(v); return cmp_fail(err, err_sz, "layout_changed"); }
    free(items);
    v->items_n = ni;
    /* used = guids | parents | sublist guids */
    size_t cap = v->n + v->nparents + 64, nu = 0;
    v->used = malloc(cap * sizeof *v->used);
    if (!v->used) { cmp_inv_free(v); return cmp_fail(err, err_sz, "out of memory"); }
    for (size_t i = 0; i < v->n; i++) v->used[nu++] = v->guid[i];
    for (size_t i = 0; i < v->nparents; i++) v->used[nu++] = v->parents[i];
    for (int k = 0; k < 4; k++) {
        gj_span sl;
        if (gj_member(t, n, inv.s, K_SUBLISTS[k], &sl) != 0 || t[sl.s] != '{') continue;
        long long *g = NULL;
        size_t ng = 0;
        if (col_ll(t, n, sl.s, K_GUID, &g, &ng) < 0) { cmp_inv_free(v); return cmp_fail(err, err_sz, "layout_changed"); }
        if (nu + ng > cap) {
            cap = nu + ng + 64;
            long long *p = realloc(v->used, cap * sizeof *p);
            if (!p) { free(g); cmp_inv_free(v); return cmp_fail(err, err_sz, "out of memory"); }
            v->used = p;
        }
        for (size_t i = 0; i < ng; i++) v->used[nu++] = g[i];
        free(g);
    }
    v->nused = nu;
    return 0;
}

static int index_after(const uint8_t *t, size_t n, const char *needle, size_t from, size_t *at) {
    const uint8_t *p = memfind(t, n, needle, from);
    if (!p) return -1;
    *at = (size_t)(p - t);
    return 0;
}

/* money._array_end: the ']' after the first "key": from the nth inventory's main list */
static int array_end(const uint8_t *t, size_t n, int nth, const char *key, size_t *end) {
    size_t p;
    if (index_after(t, n, "\"" K_INVS "\":", 0, &p) < 0) return -1;
    for (int k = 0; k <= nth; k++)
        if (index_after(t, n, "\"" K_MAIN "\":", p + 1, &p) < 0) return -1;
    char kk[24];
    snprintf(kk, sizeof kk, "\"%s\":", key);
    size_t q;
    if (index_after(t, n, kk, p, &q) < 0) return -1;
    if (index_after(t, n, "]", q, end) < 0) return -1;
    return 0;
}

static int inv_append(ctext *t, int nth, const char *key, const char *val) {
    size_t e;
    if (array_end(t->p, t->n, nth, key, &e) < 0) return -1;
    char b[48];
    int k = snprintf(b, sizeof b, ",%s", val);
    return ct_splice(t, e, e, b, (size_t)k);
}

int cmp_inv_parent_index(ctext *t, int nth, long long guid, long long *idx, char *err, size_t err_sz) {
    cmp_inv_t v;
    if (cmp_inv_read(t->p, t->n, nth, &v, err, err_sz) < 0) return -1;
    for (size_t i = 0; i < v.nparents; i++)
        if (v.parents[i] == guid) { *idx = (long long)i; cmp_inv_free(&v); return 0; }
    *idx = (long long)v.nparents;
    cmp_inv_free(&v);
    char b[32];
    snprintf(b, sizeof b, "%lld", guid);
    if (inv_append(t, nth, K_PARENTS, b) < 0) return cmp_fail(err, err_sz, "layout_changed");
    return 0;
}

int cmp_inv_add_row(ctext *t, int nth, long long parent_idx, long long item, long long slot, long long qty,
                    int equipped, long long *row, char *err, size_t err_sz) {
    cmp_inv_t v;
    if (cmp_inv_read(t->p, t->n, nth, &v, err, err_sz) < 0) return -1;
    if (!v.n) { cmp_inv_free(&v); return cmp_fail(err, err_sz, "bad_request"); }     /* max([]) */
    long long g = v.guid[0];
    for (size_t i = 1; i < v.n; i++) if (v.guid[i] > g) g = v.guid[i];
    g++;
    for (;;) {
        int used = 0;
        for (size_t i = 0; i < v.nused; i++) if (v.used[i] == g) { used = 1; break; }
        if (!used) break;
        g++;
    }
    long long r = (long long)v.n;
    cmp_inv_free(&v);
    char b[32];
    struct { const char *k; long long x; } cols[5] = {{K_GUID, g}, {K_PARENT, parent_idx}, {K_ITEM, item}, {K_SLOT, slot}, {K_QTY, qty}};
    for (int k = 0; k < 5; k++) {
        snprintf(b, sizeof b, "%lld", cols[k].x);
        if (inv_append(t, nth, cols[k].k, b) < 0) return cmp_fail(err, err_sz, "layout_changed");
    }
    if (inv_append(t, nth, K_FLAG, equipped ? "true" : "false") < 0) return cmp_fail(err, err_sz, "layout_changed");
    snprintf(b, sizeof b, "%lld", (r << 4) | 1);
    if (inv_append(t, nth, K_ITEMS, b) < 0) return cmp_fail(err, err_sz, "layout_changed");
    if (row) *row = r;
    return 0;
}

/* ================================================================ request JSON */
jv jv_root(const uint8_t *t, size_t n, gj_span v) {
    jv r = {t, n, v, 1};
    return r;
}

jv jv_get(jv o, const char *key) {
    jv r = {o.t, o.n, {0, 0}, 0};
    if (!o.ok || o.v.s >= o.n || o.t[o.v.s] != '{') return r;
    /* json.loads keeps the last of a repeated key */
    size_t i = 0;
    gj_span k, v;
    int rr, found = 0;
    while ((rr = gj_member_n(o.t, o.n, o.v.s, i++, &k, &v)) == 0) {
        size_t kl = strlen(key);
        if (k.e - k.s == kl && memcmp(o.t + k.s, key, kl) == 0) { r.v = v; found = 1; }
    }
    r.ok = found;
    return r;
}

int jv_kind(jv v) {
    if (!v.ok) return JV_MISSING;
    uint8_t c = v.t[v.v.s];
    if (c == '{') return JV_OBJ;
    if (c == '[') return JV_ARR;
    if (c == '"') return JV_STR;
    if (c == 'n') return JV_NULL;
    if (c == 't' || c == 'f') return JV_BOOL;
    for (size_t i = v.v.s; i < v.v.e; i++) if (v.t[i] == '.' || v.t[i] == 'e' || v.t[i] == 'E') return JV_FLOAT;
    return JV_INT;
}

size_t jv_len(jv v) {
    int k = jv_kind(v);
    size_t c = 0;
    if (k == JV_ARR) gj_array_len(v.t, v.n, v.v.s, &c);
    else if (k == JV_OBJ) { gj_span a, b; while (gj_member_n(v.t, v.n, v.v.s, c, &a, &b) == 0) c++; }
    else if (k == JV_STR) c = v.v.e - v.v.s - 2;
    return c;
}

int jv_truthy(jv v) {
    switch (jv_kind(v)) {
        case JV_MISSING: case JV_NULL: return 0;
        case JV_BOOL: return v.t[v.v.s] == 't';
        case JV_INT: { long long x = 0; gj_i64(v.t, v.v, &x); return x != 0; }
        case JV_FLOAT: { double d = 0; int ii; g6_tok_num(v.t, v.v, &d, &ii, NULL); return d != 0.0; }
        default: return jv_len(v) != 0;
    }
}

int jv_is_true(jv v) { return jv_kind(v) == JV_BOOL && v.t[v.v.s] == 't'; }
int jv_is_false(jv v) { return jv_kind(v) == JV_BOOL && v.t[v.v.s] == 'f'; }
int jv_is_list(jv v) { return jv_kind(v) == JV_ARR; }

int jv_str(jv v, char *out, size_t sz) {
    if (jv_kind(v) != JV_STR) return -1;
    return gj_tok_str(v.t, v.v, out, sz);
}

int jv_str_eq(jv v, const char *lit) {
    char b[256];
    if (jv_str(v, b, sizeof b) < 0) return 0;
    return strcmp(b, lit) == 0;
}

jv jv_at(jv a, size_t i) {
    jv r = {a.t, a.n, {0, 0}, 0};
    if (jv_kind(a) != JV_ARR) return r;
    if (gj_array_n(a.t, a.n, a.v.s, i, &r.v) == 0) r.ok = 1;
    return r;
}

int jv_member_at(jv o, size_t i, char *key, size_t key_sz, jv *val) {
    if (jv_kind(o) != JV_OBJ) return -1;
    gj_span k, v;
    if (gj_member_n(o.t, o.n, o.v.s, i, &k, &v) != 0) return -1;
    gj_span ks = {k.s - 1, k.e + 1};
    if (gj_tok_str(o.t, ks, key, key_sz) < 0) return -1;
    val->t = o.t; val->n = o.n; val->v = v; val->ok = 1;
    return 0;
}

int jv_ll(jv v, long long *out) {
    int k = jv_kind(v);
    if (k == JV_INT) return gj_i64(v.t, v.v, out);
    if (k == JV_FLOAT) {
        double d;
        int ii;
        if (g6_tok_num(v.t, v.v, &d, &ii, NULL) < 0 || d != floor(d)) return -1;
        *out = (long long)d;
        return 0;
    }
    return -1;
}

int jv_hexid(jv v, uint32_t *out) {
    int k = jv_kind(v);
    if (k == JV_INT) {
        long long x;
        if (gj_i64(v.t, v.v, &x) < 0) return -1;
        *out = (uint32_t)x;
        return 0;
    }
    if (k != JV_STR) return -1;
    char b[64];
    if (jv_str(v, b, sizeof b) < 0) return -1;
    const char *p = b;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    uint64_t x;
    if (hexval_of((const uint8_t *)p, strlen(p), &x) < 0) return -1;
    *out = (uint32_t)x;
    return 0;
}

/* ================================================================ shared readers */
int cmp_chapter(const csave *s, int *cur, int *done) {
    const uint8_t *t;
    size_t n;
    *cur = 0;
    *done = 0;
    int i = gjsav_find(s->j, 0x8496351du);
    if (i < 0) return 1;
    cs_text_i(s, (uint32_t)i, &t, &n);
    gj_span code, sec, tags;
    char ks[16];
    if (gj_member(t, n, 0, CMP_CODE, &code) != 0 || gj_member(t, n, code.s, cmp_key(ks, 0x8496351du), &sec) != 0 ||
        t[sec.s] != '{' || gj_member(t, n, sec.s, "$0x87fcfc4b", &tags) != 0 || t[tags.s] != '[') return 1;
    int maxc = 0, maxd = 0, anyc = 0, anyd = 0;
    for (size_t k = 0;; k++) {
        gj_span e, idv;
        if (gj_array_n(t, n, tags.s, k, &e) != 0) break;
        if (t[e.s] != '{' || gj_member(t, n, e.s, "$0x964561c1", &idv) != 0) continue;
        uint32_t h;
        if (t[idv.s] == '{') { if (gj_u32_hex(t, n, idv.s, &h) != 0) continue; }
        else { long long x; if (gj_i64(t, idv, &x) < 0) continue; h = (uint32_t)x; }
        for (int q = 0; q < CMP_SP_CHAPTER_TAGS_N; q++)
            if (CMP_SP_CHAPTER_TAGS[q].hash == h) { int c = atoi(CMP_SP_CHAPTER_TAGS[q].label); anyc = 1; if (c > maxc) maxc = c; }
        for (int q = 0; q < CMP_SP_CHAPTER_DONE_TAGS_N; q++)
            if (CMP_SP_CHAPTER_DONE_TAGS[q].hash == h) { int c = atoi(CMP_SP_CHAPTER_DONE_TAGS[q].label); anyd = 1; if (c > maxd) maxd = c; }
    }
    if (!anyc && !anyd) return 1;
    *cur = anyc ? maxc : 0;     /* 0 stands for None */
    *done = maxd;
    return 0;
}

int cmp_completion_records(const csave *s, uint32_t **ids, int **types, size_t *n) {
    *ids = NULL;
    *types = NULL;
    *n = 0;
    int i = gjsav_find(s->j, 0x5299e475u);
    if (i < 0) return -1;
    const uint8_t *t;
    size_t tn;
    cs_text_i(s, (uint32_t)i, &t, &tn);
    gj_span sb, sec, inner, recs;
    char ks[16];
    if (gj_member(t, tn, 0, CMP_SCRIPT, &sb) != 0 || gj_member(t, tn, sb.s, cmp_key(ks, 0x5299e475u), &sec) != 0 ||
        gj_member(t, tn, sec.s, CMP_INNER, &inner) != 0 || t[inner.s] != '{' ||
        gj_member(t, tn, inner.s, "$0x7ed0c5af", &recs) != 0 || t[recs.s] != '[') return -1;
    size_t cnt = 0;
    gj_array_len(t, tn, recs.s, &cnt);
    uint32_t *a = malloc((cnt + 1) * sizeof *a);
    int *b = malloc((cnt + 1) * sizeof *b);
    if (!a || !b) { free(a); free(b); return -1; }
    char kt[16];
    cmp_key(kt, g6_joaat("CompletionType"));
    size_t c = 0, pos = recs.s + 1;
    for (size_t k = 0; k < cnt; k++) {
        gj_span e, idv, tv;
        if (gj_value(t, tn, pos, &e) < 0) break;
        pos = e.e;
        gj_ws(t, tn, pos, &pos);
        if (pos < tn && t[pos] == ',') pos++;
        if (t[e.s] != '{' || gj_member(t, tn, e.s, "$0xea0ddfb4", &idv) != 0) continue;
        uint32_t h;
        if (t[idv.s] == '{') { if (gj_u32_hex(t, tn, idv.s, &h) != 0) continue; }
        else { long long x; if (gj_i64(t, idv, &x) < 0) continue; h = (uint32_t)x; }
        long long ty = 0;
        if (gj_member(t, tn, e.s, kt, &tv) == 0) gj_i64(t, tv, &ty);
        a[c] = h;
        b[c] = (int)ty;
        c++;
    }
    *ids = a;
    *types = b;
    *n = c;
    return 0;
}
