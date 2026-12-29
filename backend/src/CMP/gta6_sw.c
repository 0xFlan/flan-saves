/* Shared helpers for the attributes, world extras and raw tools ports.
 *
 * Port of parts of Save Garage featurelib.py, savedit.py (stat_rows, coerce, _same, _apply_stats, money_bases),
 * money.py (money_bases, stash_base), heistprep._id and hashnames.lookup (Copyright (C) 2026 NotHGM / Save Garage
 * contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#include "gta6_sw.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "miniz_tinfl.h"
#include "gta6_names_blob.inc"

#define SEC_STATS 0x0635cbd9u

int sw_fail(char *err, size_t err_sz, const char *code) {
    if (err && err_sz) snprintf(err, err_sz, "%s", code);
    return -1;
}

int sw_failf(char *err, size_t err_sz, const char *fmt, ...) {
    if (err && err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* ---------------------------------------------------------------- scanner */
int sw_members(const uint8_t *t, size_t n, size_t obj, sw_kv **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    if (obj >= n || t[obj] != '{') return -1;
    size_t p = obj + 1, c = 0, cap = 0;
    sw_kv *v = NULL;
    gj_ws(t, n, p, &p);
    if (p < n && t[p] == '}') return 0;
    for (;;) {
        gj_ws(t, n, p, &p);
        if (p >= n || t[p] != '"') goto bad;
        gj_span ks;
        if (gj_value(t, n, p, &ks) < 0) goto bad;
        p = ks.e;
        gj_ws(t, n, p, &p);
        if (p >= n || t[p] != ':') goto bad;
        p++;
        gj_span vs;
        if (gj_value(t, n, p, &vs) < 0) goto bad;
        if (c == cap) {
            cap = cap ? cap * 2 : 16;
            sw_kv *q = realloc(v, cap * sizeof(*q));
            if (!q) goto bad;
            v = q;
        }
        v[c].k.s = ks.s + 1;
        v[c].k.e = ks.e - 1;
        v[c].v = vs;
        c++;
        p = vs.e;
        gj_ws(t, n, p, &p);
        if (p >= n) goto bad;
        if (t[p] == ',') { p++; continue; }
        if (t[p] == '}') break;
        goto bad;
    }
    *out = v;
    *cnt = c;
    return 0;
bad:
    free(v);
    return -1;
}

int sw_elements(const uint8_t *t, size_t n, size_t arr, gj_span **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    if (arr >= n || t[arr] != '[') return -1;
    size_t p = arr + 1, c = 0, cap = 0;
    gj_span *v = NULL;
    gj_ws(t, n, p, &p);
    if (p < n && t[p] == ']') return 0;
    for (;;) {
        gj_span vs;
        if (gj_value(t, n, p, &vs) < 0) goto bad;
        if (c == cap) {
            cap = cap ? cap * 2 : 16;
            gj_span *q = realloc(v, cap * sizeof(*q));
            if (!q) goto bad;
            v = q;
        }
        v[c++] = vs;
        p = vs.e;
        gj_ws(t, n, p, &p);
        if (p >= n) goto bad;
        if (t[p] == ',') { p++; continue; }
        if (t[p] == ']') break;
        goto bad;
    }
    *out = v;
    *cnt = c;
    return 0;
bad:
    free(v);
    return -1;
}

int sw_key_is(const uint8_t *t, gj_span k, const char *lit) {
    size_t l = strlen(lit);
    return k.e - k.s == l && memcmp(t + k.s, lit, l) == 0;
}

long sw_find(const uint8_t *t, const sw_kv *m, size_t cnt, const char *key) {
    for (size_t i = 0; i < cnt; i++)
        if (sw_key_is(t, m[i].k, key)) return (long)i;
    return -1;
}

int sw_dup_keys(const uint8_t *t, const sw_kv *m, size_t cnt) {
    for (size_t i = 0; i < cnt; i++)
        for (size_t k = i + 1; k < cnt; k++)
            if (m[i].k.e - m[i].k.s == m[k].k.e - m[k].k.s &&
                memcmp(t + m[i].k.s, t + m[k].k.s, m[i].k.e - m[i].k.s) == 0) return 1;
    return 0;
}

int sw_walk(const uint8_t *t, size_t n, gj_span *out, ...) {
    gj_span cur;
    if (gj_value(t, n, 0, &cur) < 0) return -1;
    va_list ap;
    va_start(ap, out);
    const char *k;
    while ((k = va_arg(ap, const char *)) != NULL) {
        if (t[cur.s] != '{' || gj_member(t, n, cur.s, k, &cur) != 0) { va_end(ap); return -1; }
    }
    va_end(ap);
    *out = cur;
    return 0;
}

static int hexval(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex8(const uint8_t *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        int d = hexval(p[i]);
        if (d < 0) return -1;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 0;
}

int sw_hash_of(const uint8_t *t, size_t n, gj_span v, uint32_t *out) {
    if (t[v.s] == '{') {
        sw_kv *m;
        size_t c;
        if (sw_members(t, n, v.s, &m, &c) < 0) return 1;
        if (c != 1 || !sw_key_is(t, m[0].k, "$data")) { free(m); return 1; }
        v = m[0].v;
        free(m);
    }
    if (v.e - v.s != 12 || t[v.s] != '"' || t[v.s + 1] != '0' || t[v.s + 2] != 'x' || t[v.e - 1] != '"') return 1;
    return hex8(t + v.s + 3, out) < 0 ? 1 : 0;
}

int sw_id(const uint8_t *t, size_t n, size_t vs, uint32_t *out) {
    sw_kv *m;
    size_t c;
    if (sw_members(t, n, vs, &m, &c) < 0) return -1;
    if (c != 1 || !sw_key_is(t, m[0].k, "$data")) { free(m); return -1; }
    gj_span tok = m[0].v;
    free(m);
    if (tok.e - tok.s != 12 || memcmp(t + tok.s, "\"0x", 3) != 0 || t[tok.e - 1] != '"') return -1;
    return hex8(t + tok.s + 3, out);
}

int sw_typed_values(const uint8_t *t, size_t n, size_t obj, int *has_data, gj_span *data_inner,
                    gj_span **toks, size_t *ntok) {
    *has_data = 0;
    *toks = NULL;
    *ntok = 0;
    sw_kv *m;
    size_t c;
    if (sw_members(t, n, obj, &m, &c) < 0) return -1;
    long i = sw_find(t, m, c, "$data");
    if (i < 0) { free(m); return 0; }
    gj_span d = m[i].v;
    free(m);
    if (t[d.s] != '[') return -1;
    *has_data = 1;
    data_inner->s = d.s + 1;
    data_inner->e = d.e - 1;
    /* inner.split(b',') of the bytes between the brackets */
    size_t cap = 0, k = 0;
    gj_span *v = NULL;
    if (data_inner->e > data_inner->s) {
        size_t a = data_inner->s;
        for (size_t p = data_inner->s; p <= data_inner->e; p++) {
            if (p == data_inner->e || t[p] == ',') {
                if (k == cap) {
                    cap = cap ? cap * 2 : 64;
                    gj_span *q = realloc(v, cap * sizeof(*q));
                    if (!q) { free(v); return -1; }
                    v = q;
                }
                v[k].s = a;
                v[k].e = p;
                k++;
                a = p + 1;
            }
        }
    }
    *toks = v;
    *ntok = k;
    return 0;
}

int sw_is_int(const uint8_t *t, gj_span s) {
    size_t p = s.s;
    if (p < s.e && t[p] == '-') p++;
    if (p >= s.e) return 0;
    if (t[p] == '0') return p + 1 == s.e;
    for (; p < s.e; p++) if (t[p] < '0' || t[p] > '9') return 0;
    return 1;
}

int sw_is_float(const uint8_t *t, gj_span s) {
    size_t p = s.s, d1 = 0, d2 = 0;
    if (p < s.e && t[p] == '-') p++;
    while (p < s.e && t[p] >= '0' && t[p] <= '9') { p++; d1++; }
    if (!d1 || p >= s.e || t[p] != '.') return 0;
    p++;
    while (p < s.e && t[p] >= '0' && t[p] <= '9') { p++; d2++; }
    return d2 && p == s.e;
}

long long sw_tok_ll(const uint8_t *t, gj_span s) {
    char b[48];
    size_t l = s.e - s.s;
    if (l >= sizeof b) l = sizeof b - 1;
    memcpy(b, t + s.s, l);
    b[l] = 0;
    return strtoll(b, NULL, 10);
}

double sw_tok_d(const uint8_t *t, gj_span s) {
    char b[64];
    size_t l = s.e - s.s;
    if (l >= sizeof b) l = sizeof b - 1;
    memcpy(b, t + s.s, l);
    b[l] = 0;
    return strtod(b, NULL);
}

double sw_f32(double v) { return (double)(float)v; }

int sw_buf_double(gj_buf *b, double v) {
    if (v != v) return gj_buf_puts(b, "NaN");
    if (isinf(v)) return gj_buf_puts(b, v > 0 ? "Infinity" : "-Infinity");
    char s[40];
    for (int p = 1; p <= 17; p++) {
        snprintf(s, sizeof s, "%.*g", p, v);
        if (strtod(s, NULL) == v) break;
    }
    int whole = 1;
    for (const char *c = s; *c; c++) if (*c == '.' || *c == 'e' || *c == 'n' || *c == 'i') { whole = 0; break; }
    gj_buf_puts(b, s);
    return whole ? gj_buf_puts(b, ".0") : 0;
}

long long sw_floordiv(long long a, long long b) {
    long long q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
    return q;
}

long long sw_mod(long long a, long long b) { return a - sw_floordiv(a, b) * b; }

uint32_t sw_joaat(const char *s) { return g6_joaat(s); }

/* ---------------------------------------------------------------- request values */
int sw_jval(const uint8_t *t, gj_span v, sw_num *out) {
    memset(out, 0, sizeof(*out));
    if (v.e <= v.s) { out->kind = SW_NONE; return 0; }
    uint8_t c = t[v.s];
    if (gj_tok_raw_eq(t, v, "null")) { out->kind = SW_NONE; return 0; }
    if (gj_tok_raw_eq(t, v, "true")) { out->kind = SW_BOOL; out->i = 1; out->f = 1; return 0; }
    if (gj_tok_raw_eq(t, v, "false")) { out->kind = SW_BOOL; return 0; }
    if (c == '"') { out->kind = SW_STR; return 0; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char b[80];
        size_t l = v.e - v.s;
        if (l >= sizeof b) { out->kind = SW_INT; out->big = 1; out->f = c == '-' ? -1e300 : 1e300; return 0; }
        memcpy(b, t + v.s, l);
        b[l] = 0;
        int isf = 0;
        for (size_t i = 0; i < l; i++) if (b[i] == '.' || b[i] == 'e' || b[i] == 'E') isf = 1;
        if (isf) {
            out->kind = SW_FLOAT;
            out->f = strtod(b, NULL);
            return 0;
        }
        out->kind = SW_INT;
        errno = 0;
        out->i = strtoll(b, NULL, 10);
        out->f = strtod(b, NULL);
        if (errno == ERANGE) out->big = 1;
        return 0;
    }
    out->kind = SW_OTHER;
    return 0;
}

int sw_jget(const uint8_t *t, size_t n, gj_span obj, const char *key, gj_span *v) {
    if (obj.s >= n || t[obj.s] != '{') return -1;
    return gj_member(t, n, obj.s, key, v);
}

int sw_jis_obj(const uint8_t *t, gj_span v) { return v.e > v.s && t[v.s] == '{'; }

int sw_jkeys_in(const uint8_t *t, size_t n, gj_span obj, const char *const *allowed) {
    sw_kv *m;
    size_t c;
    if (sw_members(t, n, obj.s, &m, &c) < 0) return 0;
    for (size_t i = 0; i < c; i++) {
        int ok = 0;
        for (const char *const *a = allowed; *a; a++) if (sw_key_is(t, m[i].k, *a)) { ok = 1; break; }
        if (!ok) { free(m); return 0; }
    }
    free(m);
    return 1;
}

/* ---------------------------------------------------------------- stats */
const char *const SW_GROUP_KEY[SW_NGROUPS] = {
    "$0x085ee24c", "$0x0d49085d", "$0x77096582", "$0x21b27639", "$0x456ae73c",
    "$0xa17a2c2b", "$0x40ee3695", "$0x97232209", "$0x35e4daa8",
};
const int SW_GROUP_TYPE[SW_NGROUPS] = {
    SWT_INT32, SWT_FLOAT, SWT_BOOL, SWT_BOOL, SWT_U8, SWT_INT16, SWT_U32, SWT_INT64, SWT_INT64,
};
#define MONEY_GROUP 7

const char *sw_type_name(int type) {
    switch (type) {
        case SWT_INT32: return "int32";
        case SWT_FLOAT: return "float";
        case SWT_BOOL: return "bool";
        case SWT_U8: return "u8";
        case SWT_INT16: return "int16";
        case SWT_U32: return "u32";
        default: return "int64";
    }
}

void sw_stats_free(sw_stats_t *s) {
    if (!s) return;
    for (int g = 0; g < SW_NGROUPS; g++) {
        free(s->g[g].b); free(s->g[g].q); free(s->g[g].o); free(s->g[g].v); free(s->g[g].tok);
    }
    free(s->A); free(s->Q); free(s->O); free(s->w); free(s->ch);
    memset(s, 0, sizeof(*s));
}

/* _arr(x): a typed {"$data":[...]} object, a plain list, or nothing. */
static int arr_tokens(const uint8_t *t, size_t n, gj_span v, gj_span **toks, size_t *cnt) {
    *toks = NULL;
    *cnt = 0;
    if (t[v.s] == '{') {
        gj_span d;
        int r = gj_member(t, n, v.s, "$data", &d);
        if (r == 1) return 0;
        if (r < 0) return -1;
        v = d;
    }
    if (t[v.s] == 'n') return 0;      /* null */
    return sw_elements(t, n, v.s, toks, cnt);
}

static int tok_num(const uint8_t *t, gj_span s, sw_num *out) {
    if (sw_jval(t, s, out) < 0) return -1;
    if (out->kind != SW_INT && out->kind != SW_FLOAT && out->kind != SW_BOOL) return -1;
    return 0;
}

static int load_table(const uint8_t *t, size_t n, size_t payload, const char *key, uint32_t **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    gj_span v;
    int r = gj_member(t, n, payload, key, &v);
    if (r == 1) return 0;
    if (r < 0) return -1;
    gj_span *toks;
    size_t c;
    if (arr_tokens(t, n, v, &toks, &c) < 0) return -1;
    if (!c) { free(toks); return 0; }
    uint32_t *a = malloc(c * sizeof(*a));
    if (!a) { free(toks); return -1; }
    for (size_t i = 0; i < c; i++) a[i] = (uint32_t)(unsigned long long)sw_tok_ll(t, toks[i]);
    free(toks);
    *out = a;
    *cnt = c;
    return 0;
}

static int where_cmp(const void *x, const void *y) {
    const sw_where_t *a = x, *b = y;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    if (a->q != b->q) return a->q < b->q ? -1 : 1;
    if (a->o != b->o) return a->o < b->o ? -1 : 1;
    if (a->g != b->g) return a->g < b->g ? -1 : 1;
    return a->r < b->r ? -1 : a->r > b->r;
}

int sw_stats_load(const uint8_t *t, size_t n, sw_stats_t *s, char *err, size_t err_sz) {
    memset(s, 0, sizeof(*s));
    s->t = t;
    s->n = n;
    gj_span payload;
    if (g6_payload_span(t, n, SEC_STATS, &payload) < 0 || t[payload.s] != '{')
        return sw_fail(err, err_sz, "layout_changed");
    if (load_table(t, n, payload.s, G6_STAT_BASE_TABLE, &s->A, &s->nA) < 0 ||
        load_table(t, n, payload.s, G6_STAT_QUAL_TABLE, &s->Q, &s->nQ) < 0 ||
        load_table(t, n, payload.s, G6_STAT_OWNER_TABLE, &s->O, &s->nO) < 0) {
        sw_stats_free(s);
        return sw_fail(err, err_sz, "layout_changed");
    }
    static const char *cols[4] = {G6_STAT_BASE, G6_STAT_QUAL, G6_STAT_OWNER, G6_STAT_VALUE};
    size_t total = 0;
    for (int gi = 0; gi < SW_NGROUPS; gi++) {
        gj_span gv;
        int r = gj_member(t, n, payload.s, SW_GROUP_KEY[gi], &gv);
        if (r == 1) continue;
        if (r < 0) { sw_stats_free(s); return sw_fail(err, err_sz, "layout_changed"); }
        if (t[gv.s] != '{') continue;           /* not a dict: skipped, as stat_rows does */
        sw_group_t *g = &s->g[gi];
        g->present = 1;
        g->type = SW_GROUP_TYPE[gi];
        gj_span *ct[4] = {0};
        size_t cn[4] = {0};
        for (int c = 0; c < 4; c++) {
            gj_span cv;
            int rc = gj_member(t, n, gv.s, cols[c], &cv);
            if (rc < 0 || (rc == 0 && arr_tokens(t, n, cv, &ct[c], &cn[c]) < 0)) {
                for (int k = 0; k < 4; k++) free(ct[k]);
                sw_stats_free(s);
                return sw_fail(err, err_sz, "layout_changed");
            }
        }
        if (cn[1] != cn[0] || cn[2] != cn[0] || cn[3] != cn[0]) {
            for (int k = 0; k < 4; k++) free(ct[k]);
            sw_stats_free(s);
            return sw_fail(err, err_sz, "layout_changed");
        }
        size_t c = cn[0];
        g->count = c;
        g->b = malloc((c + 1) * sizeof(long long));
        g->q = malloc((c + 1) * sizeof(long long));
        g->o = malloc((c + 1) * sizeof(long long));
        g->v = calloc(c + 1, sizeof(sw_num));
        g->tok = ct[3];
        ct[3] = NULL;
        if (!g->b || !g->q || !g->o || !g->v) {
            for (int k = 0; k < 4; k++) free(ct[k]);
            sw_stats_free(s);
            return sw_fail(err, err_sz, "out of memory");
        }
        for (size_t r2 = 0; r2 < c; r2++) {
            g->b[r2] = sw_tok_ll(t, ct[0][r2]);
            g->q[r2] = sw_tok_ll(t, ct[1][r2]);
            g->o[r2] = sw_tok_ll(t, ct[2][r2]);
            if (tok_num(t, g->tok[r2], &g->v[r2]) < 0) {
                for (int k = 0; k < 4; k++) free(ct[k]);
                sw_stats_free(s);
                return sw_fail(err, err_sz, "layout_changed");
            }
        }
        for (int k = 0; k < 4; k++) free(ct[k]);
        total += c;
    }
    s->w = malloc((total + 1) * sizeof(sw_where_t));
    if (!s->w) { sw_stats_free(s); return sw_fail(err, err_sz, "out of memory"); }
    size_t k = 0;
    for (int gi = 0; gi < SW_NGROUPS; gi++) {
        sw_group_t *g = &s->g[gi];
        for (size_t r = 0; r < g->count; r++) {
            if (g->b[r] < 0 || g->q[r] < 0 || g->o[r] < 0 || (size_t)g->b[r] >= s->nA ||
                (size_t)g->q[r] >= s->nQ || (size_t)g->o[r] >= s->nO) {
                sw_stats_free(s);
                return sw_fail(err, err_sz, "layout_changed");
            }
            s->w[k].a = s->A[g->b[r]];
            s->w[k].q = s->Q[g->q[r]];
            s->w[k].o = s->O[g->o[r]];
            s->w[k].g = gi;
            s->w[k].r = r;
            k++;
        }
    }
    s->nw = k;
    qsort(s->w, k, sizeof(sw_where_t), where_cmp);
    return 0;
}

int sw_stats_row(const sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, int *g, size_t *r) {
    /* binary search for the last entry with this key (the dict keeps the last row written) */
    size_t lo = 0, hi = s->nw;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const sw_where_t *w = &s->w[mid];
        int le = w->a < a || (w->a == a && (w->q < q || (w->q == q && w->o <= o)));
        if (le) lo = mid + 1; else hi = mid;
    }
    if (!lo) return -1;
    const sw_where_t *w = &s->w[lo - 1];
    if (w->a != a || w->q != q || w->o != o) return -1;
    *g = w->g;
    *r = w->r;
    return 0;
}

int sw_stats_value(const sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, sw_num *v) {
    int g;
    size_t r;
    if (sw_stats_row(s, a, q, o, &g, &r) < 0) return -1;
    for (size_t i = 0; i < s->nch; i++)
        if (s->ch[i].g == g && s->ch[i].r == r) { *v = s->ch[i].nv; return 0; }
    *v = s->g[g].v[r];
    return 0;
}

static double num_d(sw_num v) { return v.kind == SW_FLOAT ? v.f : (double)v.i; }

int sw_same(int type, sw_num a, sw_num b) {
    if (type == SWT_BOOL) {
        int x = a.kind == SW_FLOAT ? a.f != 0 : a.i != 0, y = b.kind == SW_FLOAT ? b.f != 0 : b.i != 0;
        return x == y;
    }
    if (type == SWT_FLOAT) {
        double x = num_d(a), y = num_d(b), tol = fabs(y) * 1e-6;
        if (tol < 1e-6) tol = 1e-6;
        return fabs(x - y) <= tol;
    }
    long long x = a.kind == SW_FLOAT ? (long long)a.f : a.i, y = b.kind == SW_FLOAT ? (long long)b.f : b.i;
    return x == y;
}

int sw_stats_set(sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, sw_num nv) {
    int g;
    size_t r;
    if (sw_stats_row(s, a, q, o, &g, &r) < 0) return 1;
    if (s->g[g].type == SWT_FLOAT) {
        nv.f = sw_f32(num_d(nv));
        nv.kind = SW_FLOAT;
    }
    size_t at = s->nch;
    for (size_t i = 0; i < s->nch; i++) if (s->ch[i].g == g && s->ch[i].r == r) { at = i; break; }
    if (sw_same(s->g[g].type, s->g[g].v[r], nv)) {
        if (at < s->nch) {                       /* changes.pop: later entries move up */
            memmove(&s->ch[at], &s->ch[at + 1], (s->nch - at - 1) * sizeof(sw_change_t));
            s->nch--;
        }
        return 0;
    }
    if (at == s->nch) {
        if (s->nch == s->cap) {
            size_t nc = s->cap ? s->cap * 2 : 16;
            sw_change_t *p = realloc(s->ch, nc * sizeof(*p));
            if (!p) return -1;
            s->ch = p;
            s->cap = nc;
        }
        s->nch++;
    }
    s->ch[at].g = g;
    s->ch[at].r = r;
    s->ch[at].nv = nv;
    return 0;
}

/* money.money_bases / stash_base: the first index of each name's hash, else the usual index past the table's end. */
int sw_money_bases(const sw_stats_t *s, long long out[5]) {
    static const struct { const char *name; long long usual; } M[5] = {
        {"moneyownednowpocket", 265}, {"moneyownednowbank", 262}, {"moneyownednow", 274},
        {"moneyownednowsavings", 275}, {"moneyownednowstash", 266},
    };
    int k = 0;
    for (int i = 0; i < 5; i++) {
        uint32_t h = g6_joaat(M[i].name);
        long long at = -1;
        for (size_t x = 0; x < s->nA; x++) if (s->A[x] == h) { at = (long long)x; break; }
        if (at < 0 && M[i].usual >= (long long)s->nA) at = M[i].usual;
        if (at >= 0) out[k++] = at;
    }
    return k;
}

int sw_is_protected(const sw_stats_t *s, int g, long long base_index) {
    if (g != MONEY_GROUP) return 0;
    long long mb[5];
    int k = sw_money_bases(s, mb);
    for (int i = 0; i < k; i++) if (mb[i] == base_index) return 1;
    return 0;
}

/* savedit.coerce; 0 ok, -1 with bad_value / out_of_range in err. */
int sw_coerce(int type, sw_num v, sw_num *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    if (type == SWT_BOOL) {
        if (v.kind == SW_BOOL) { *out = v; return 0; }
        if ((v.kind == SW_INT && !v.big && (v.i == 0 || v.i == 1)) || (v.kind == SW_FLOAT && (v.f == 0.0 || v.f == 1.0))) {
            out->kind = SW_BOOL;
            out->i = v.kind == SW_INT ? v.i : (long long)v.f;
            return 0;
        }
        return sw_fail(err, err_sz, "bad_value");
    }
    if (v.kind != SW_INT && v.kind != SW_FLOAT) return sw_fail(err, err_sz, "bad_value");
    if (type == SWT_FLOAT) {
        double f = v.kind == SW_FLOAT ? v.f : (v.big ? v.f : (double)v.i);
        if (!isfinite(f) || !(f >= 0.0 && f <= 1e12)) return sw_fail(err, err_sz, "out_of_range");
        out->kind = SW_FLOAT;
        out->f = f;
        return 0;
    }
    long long hi;
    switch (type) {
        case SWT_INT32: hi = 2147483647LL; break;
        case SWT_U8: hi = 127; break;
        case SWT_INT16: hi = 32767; break;
        case SWT_U32: hi = 4294967295LL; break;
        default: hi = 9223372036854775807LL; break;
    }
    long long i;
    if (v.kind == SW_FLOAT) {
        if (!isfinite(v.f)) return sw_fail(err, err_sz, "bad_value");
        if (floor(v.f) != v.f) return sw_fail(err, err_sz, "bad_value");
        if (v.f < 0 || v.f > (double)hi) return sw_fail(err, err_sz, "out_of_range");
        i = (long long)v.f;
    } else {
        if (v.big) return sw_fail(err, err_sz, "out_of_range");
        i = v.i;
    }
    if (i < 0 || i > hi) return sw_fail(err, err_sz, "out_of_range");
    out->kind = SW_INT;
    out->i = i;
    return 0;
}

void sw_type_range(int type, double *lo, double *hi) {
    *lo = 0;
    switch (type) {
        case SWT_INT32: *hi = 2147483647.0; break;
        case SWT_FLOAT: *hi = 1e12; break;
        case SWT_BOOL: *hi = 1; break;
        case SWT_U8: *hi = 127; break;
        case SWT_INT16: *hi = 32767; break;
        case SWT_U32: *hi = 4294967295.0; break;
        default: *hi = 9223372036854775807.0; break;
    }
}

static void fmt_val(int type, sw_num v, char out[64]) {
    if (type == SWT_BOOL) snprintf(out, 64, "%s", (v.kind == SW_FLOAT ? v.f != 0 : v.i != 0) ? "true" : "false");
    else if (type == SWT_FLOAT) snprintf(out, 64, "%.6f", num_d(v));
    else snprintf(out, 64, "%lld", v.kind == SW_FLOAT ? (long long)v.f : v.i);
}

typedef struct { int g; size_t r; sw_num nv; } fin_t;

static long fin_find(const fin_t *f, size_t n, int g, size_t r) {
    for (size_t i = 0; i < n; i++) if (f[i].g == g && f[i].r == r) return (long)i;
    return -1;
}

static int fin_set(fin_t **f, size_t *n, size_t *cap, int g, size_t r, sw_num nv) {
    long at = fin_find(*f, *n, g, r);
    if (at >= 0) { (*f)[at].nv = nv; return 0; }
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 32;
        fin_t *p = realloc(*f, nc * sizeof(*p));
        if (!p) return -1;
        *f = p;
        *cap = nc;
    }
    (*f)[*n].g = g;
    (*f)[*n].r = r;
    (*f)[*n].nv = nv;
    (*n)++;
    return 0;
}

static size_t count_occ(const uint8_t *t, size_t n, const char *needle) {
    size_t l = strlen(needle), c = 0;
    for (size_t i = 0; i + l <= n; i++) if (t[i] == needle[0] && memcmp(t + i, needle, l) == 0) c++;
    return c;
}

static sw_num num_add(sw_num a, sw_num b) {
    sw_num r = {0};
    if (a.kind == SW_FLOAT || b.kind == SW_FLOAT) { r.kind = SW_FLOAT; r.f = num_d(a) + num_d(b); }
    else { r.kind = SW_INT; r.i = a.i + b.i; }
    return r;
}

static sw_num num_sub(sw_num a, sw_num b) {
    sw_num r = {0};
    if (a.kind == SW_FLOAT || b.kind == SW_FLOAT) { r.kind = SW_FLOAT; r.f = num_d(a) - num_d(b); }
    else { r.kind = SW_INT; r.i = a.i - b.i; }
    return r;
}

static int num_nonzero(sw_num a) { return a.kind == SW_FLOAT ? a.f != 0.0 : a.i != 0; }

#define LIFETIME_EARNED 0xd5188146u

static int is_earn_source(uint32_t h) {
    return h == g6_joaat("tasks") || h == g6_joaat("robberies") || h == g6_joaat("safe") ||
           h == g6_joaat("till") || h == g6_joaat("pickups");
}

int sw_apply_stats(const sw_stats_t *s, const sw_stat_req_t *req, size_t n, uint8_t **out, size_t *out_len,
                   size_t *changed, char *err, size_t err_sz) {
    *out = NULL;
    *out_len = 0;
    if (changed) *changed = 0;
    fin_t *fin = NULL;
    size_t nf = 0, cap = 0;
    int *explicit_total = NULL;     /* parallel to fin: owner 0 rows named by the request */
    for (size_t i = 0; i < n; i++) {
        const sw_stat_req_t *c = &req[i];
        if (c->g < 0 || !s->g[c->g].present) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "stale_item"); }
        const sw_group_t *G = &s->g[c->g];
        if (c->row < 0 || (size_t)c->row >= G->count) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "stale_item"); }
        size_t r = (size_t)c->row;
        if (G->b[r] != c->base || G->q[r] != c->qual || G->o[r] != c->owner) {
            free(fin); free(explicit_total);
            return sw_fail(err, err_sz, "stale_item");
        }
        if (!sw_same(G->type, G->v[r], c->value)) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "stale_item"); }
        if (sw_is_protected(s, c->g, G->b[r])) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "protected_stat"); }
        sw_num nv;
        if (sw_coerce(G->type, c->newValue, &nv, err, err_sz) < 0) { free(fin); free(explicit_total); return -1; }
        if (sw_same(G->type, nv, G->v[r])) continue;
        size_t before = nf;
        if (fin_set(&fin, &nf, &cap, c->g, r, nv) < 0) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
        if (nf != before) {
            int *p = realloc(explicit_total, cap * sizeof(int));
            if (!p) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
            explicit_total = p;
            explicit_total[nf - 1] = 0;
        }
        if (G->o[r] == 0) explicit_total[fin_find(fin, nf, c->g, r)] = 1;
    }
    /* game-wide total (owner 0) = Lucia + Jason where it was equal before */
    size_t n_explicit = nf;
    for (size_t k = 0; k < n_explicit; k++) {
        int g = fin[k].g;
        size_t r = fin[k].r;
        const sw_group_t *G = &s->g[g];
        if (G->type == SWT_BOOL || (G->o[r] != 1 && G->o[r] != 2)) continue;
        long long rr[3] = {-1, -1, -1};
        /* where[(g, base, qual, owner)] keeps the last row with that key */
        for (size_t x = 0; x < G->count; x++) {
            if (G->b[x] != G->b[r] || G->q[x] != G->q[r]) continue;
            if (G->o[x] >= 0 && G->o[x] <= 2) rr[G->o[x]] = (long long)x;
        }
        if (rr[0] < 0 || rr[1] < 0 || rr[2] < 0) continue;
        long at0 = fin_find(fin, nf, g, (size_t)rr[0]);
        if (at0 >= 0 && explicit_total[at0]) continue;
        sw_num v0 = G->v[rr[0]], v1 = G->v[rr[1]], v2 = G->v[rr[2]];
        if (!sw_same(G->type, v0, num_add(v1, v2))) continue;
        long a1 = fin_find(fin, nf, g, (size_t)rr[1]), a2 = fin_find(fin, nf, g, (size_t)rr[2]);
        sw_num tot;
        if (sw_coerce(G->type, num_add(a1 >= 0 ? fin[a1].nv : v1, a2 >= 0 ? fin[a2].nv : v2), &tot, err, err_sz) < 0) {
            free(fin); free(explicit_total);
            return -1;
        }
        if (!sw_same(G->type, tot, v0)) {
            size_t before = nf;
            if (fin_set(&fin, &nf, &cap, g, (size_t)rr[0], tot) < 0) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
            if (nf != before) {
                int *p = realloc(explicit_total, cap * sizeof(int));
                if (!p) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
                explicit_total = p;
                explicit_total[nf - 1] = 0;
            }
        }
    }
    /* the money-earned totals follow the earned sources edited */
    sw_num delta[3];
    memset(delta, 0, sizeof delta);
    delta[1].kind = delta[2].kind = SW_INT;
    for (size_t k = 0; k < nf; k++) {
        const sw_group_t *G = &s->g[fin[k].g];
        size_t r = fin[k].r;
        if (s->A[G->b[r]] == LIFETIME_EARNED && G->q[r] && is_earn_source(s->Q[G->q[r]]) && (G->o[r] == 1 || G->o[r] == 2))
            delta[G->o[r]] = num_add(delta[G->o[r]], num_sub(fin[k].nv, G->v[r]));
    }
    if (num_nonzero(delta[1]) || num_nonzero(delta[2])) {
        for (int g = 0; g < SW_NGROUPS; g++) {
            const sw_group_t *G = &s->g[g];
            if (!G->present) continue;
            for (size_t r = 0; r < G->count; r++) {
                if (s->A[G->b[r]] != LIFETIME_EARNED || G->q[r] != 0 || fin_find(fin, nf, g, r) >= 0) continue;
                long long o = G->o[r];
                sw_num add = {0};
                add.kind = SW_INT;
                if (o == 0) add = num_add(delta[1], delta[2]);
                else if (o == 1 || o == 2) add = delta[o];
                if (!num_nonzero(add)) continue;
                sw_num sum = num_add(G->v[r], add);
                if (sum.kind == SW_FLOAT ? sum.f < 0 : sum.i < 0) { sum.kind = SW_INT; sum.i = 0; sum.f = 0; }
                sw_num nv;
                if (sw_coerce(G->type, sum, &nv, err, err_sz) < 0) { free(fin); free(explicit_total); return -1; }
                size_t before = nf;
                if (fin_set(&fin, &nf, &cap, g, r, nv) < 0) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
                if (nf != before) {
                    int *p = realloc(explicit_total, cap * sizeof(int));
                    if (!p) { free(fin); free(explicit_total); return sw_fail(err, err_sz, "out of memory"); }
                    explicit_total = p;
                    explicit_total[nf - 1] = 0;
                }
            }
        }
    }
    free(explicit_total);
    if (!nf) { free(fin); return 0; }
    /* _val_span's checks: each written group's key is in the text once */
    for (int g = 0; g < SW_NGROUPS; g++) {
        int any = 0;
        for (size_t k = 0; k < nf; k++) if (fin[k].g == g) { any = 1; break; }
        if (!any) continue;
        char key[24];
        snprintf(key, sizeof key, "\"%s\":", SW_GROUP_KEY[g]);
        if (count_occ(s->t, s->n, key) != 1) { free(fin); return sw_fail(err, err_sz, "layout_changed"); }
    }
    sw_splices_t sp = {0};
    for (size_t k = 0; k < nf; k++) {
        const sw_group_t *G = &s->g[fin[k].g];
        char tok[64];
        fmt_val(G->type, fin[k].nv, tok);
        gj_span ts = G->tok[fin[k].r];
        if (sw_sp_add(&sp, ts.s, ts.e, tok, strlen(tok)) < 0) { sw_sp_free(&sp); free(fin); return sw_fail(err, err_sz, "out of memory"); }
    }
    int rc = sw_sp_apply(&sp, s->t, s->n, out, out_len);
    sw_sp_free(&sp);
    if (changed) *changed = nf;
    free(fin);
    if (rc < 0) return sw_fail(err, err_sz, "layout_changed");
    return 0;
}

int sw_stats_commit(const sw_stats_t *s, uint8_t **out, size_t *out_len, size_t *changed, char *err, size_t err_sz) {
    *out = NULL;
    *out_len = 0;
    if (changed) *changed = 0;
    if (!s->nch) return 0;
    sw_stat_req_t *req = calloc(s->nch, sizeof(*req));
    if (!req) return sw_fail(err, err_sz, "out of memory");
    for (size_t i = 0; i < s->nch; i++) {
        const sw_group_t *G = &s->g[s->ch[i].g];
        size_t r = s->ch[i].r;
        req[i].g = s->ch[i].g;
        req[i].row = (long long)r;
        req[i].base = G->b[r];
        req[i].qual = G->q[r];
        req[i].owner = G->o[r];
        req[i].value = G->v[r];
        req[i].newValue = s->ch[i].nv;
    }
    int rc = sw_apply_stats(s, req, s->nch, out, out_len, changed, err, err_sz);
    free(req);
    return rc;
}

/* ---------------------------------------------------------------- sections */
int sw_set_section(gjsav_t *j, uint32_t hash, const uint8_t *text, size_t len, char *err, size_t err_sz) {
    int idx = gjsav_find(j, hash);
    if (idx < 0) return sw_fail(err, err_sz, "layout_changed");
    return gjsav_replace(j, (size_t)idx, text, len, err, err_sz);
}

int sw_section_copy(const gjsav_t *j, uint32_t hash, uint8_t **text, size_t *len) {
    int idx = gjsav_find(j, hash);
    if (idx < 0) return -1;
    uint8_t *p = malloc(j->sz[idx] + 1);
    if (!p) return -1;
    memcpy(p, j->buf + j->off[idx], j->sz[idx]);
    p[j->sz[idx]] = 0;
    *text = p;
    *len = j->sz[idx];
    return 0;
}

/* ---------------------------------------------------------------- splices */
int sw_sp_add(sw_splices_t *sp, size_t s, size_t e, const char *rep, size_t len) {
    if (sp->n == sp->cap) {
        size_t nc = sp->cap ? sp->cap * 2 : 16;
        sw_splice_t *p = realloc(sp->v, nc * sizeof(*p));
        if (!p) return -1;
        sp->v = p;
        sp->cap = nc;
    }
    char *r = malloc(len + 1);
    if (!r) return -1;
    memcpy(r, rep, len);
    r[len] = 0;
    sp->v[sp->n].s = s;
    sp->v[sp->n].e = e;
    sp->v[sp->n].rep = r;
    sp->v[sp->n].len = len;
    sp->n++;
    return 0;
}

int sw_sp_addf(sw_splices_t *sp, size_t s, size_t e, const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    int l = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (l < 0 || (size_t)l >= sizeof b) return -1;
    return sw_sp_add(sp, s, e, b, (size_t)l);
}

static int sp_cmp(const void *a, const void *b) {
    const sw_splice_t *x = a, *y = b;
    if (x->s != y->s) return x->s < y->s ? -1 : 1;
    return x->e < y->e ? -1 : x->e > y->e;
}

int sw_sp_apply(sw_splices_t *sp, const uint8_t *t, size_t n, uint8_t **out, size_t *out_len) {
    qsort(sp->v, sp->n, sizeof(sw_splice_t), sp_cmp);
    size_t total = n;
    for (size_t i = 0; i < sp->n; i++) {
        if (sp->v[i].e < sp->v[i].s || sp->v[i].e > n) return -1;
        if (i && sp->v[i].s < sp->v[i - 1].e) return -1;
        total = total - (sp->v[i].e - sp->v[i].s) + sp->v[i].len;
    }
    uint8_t *o = malloc(total + 1);
    if (!o) return -1;
    size_t w = 0, p = 0;
    for (size_t i = 0; i < sp->n; i++) {
        memcpy(o + w, t + p, sp->v[i].s - p);
        w += sp->v[i].s - p;
        memcpy(o + w, sp->v[i].rep, sp->v[i].len);
        w += sp->v[i].len;
        p = sp->v[i].e;
    }
    memcpy(o + w, t + p, n - p);
    w += n - p;
    o[w] = 0;
    *out = o;
    *out_len = w;
    return 0;
}

void sw_sp_free(sw_splices_t *sp) {
    for (size_t i = 0; i < sp->n; i++) free(sp->v[i].rep);
    free(sp->v);
    memset(sp, 0, sizeof(*sp));
}

/* ---------------------------------------------------------------- names blob */
static struct {
    int ready, failed;
    uint8_t *raw;
    const uint8_t *tab[SWN_NTABLES];
    uint32_t cnt[SWN_NTABLES];
    const uint8_t *labels;
    uint32_t nlabels;
    const char *pool;
    uint32_t pool_len;
} NB;

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int names_ready(void) {
    if (NB.ready) return 1;
    if (NB.failed) return 0;
    NB.raw = malloc(G6_NAMES_RAW_LEN + 1);
    if (!NB.raw) { NB.failed = 1; return 0; }
    size_t got = tinfl_decompress_mem_to_mem(NB.raw, G6_NAMES_RAW_LEN, G6_NAMES_Z, G6_NAMES_Z_LEN,
                                             TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (got != G6_NAMES_RAW_LEN || memcmp(NB.raw, "SWN1", 4) != 0) { free(NB.raw); NB.raw = NULL; NB.failed = 1; return 0; }
    const uint8_t *p = NB.raw + 4;
    uint32_t nt = rd32(p);
    p += 4;
    if (nt != SWN_NTABLES) { free(NB.raw); NB.raw = NULL; NB.failed = 1; return 0; }
    for (uint32_t i = 0; i < nt; i++) {
        NB.cnt[i] = rd32(p);
        NB.tab[i] = p + 4;
        p += 4 + (size_t)8 * NB.cnt[i];
    }
    NB.nlabels = rd32(p);
    NB.labels = p + 4;
    p += 4 + (size_t)16 * NB.nlabels;
    NB.pool_len = rd32(p);
    NB.pool = (const char *)(p + 4);
    NB.ready = 1;
    return 1;
}

const char *sw_name(int table, uint32_t h) {
    if (table < 0 || table >= SWN_NTABLES || !names_ready()) return NULL;
    const uint8_t *t = NB.tab[table];
    size_t lo = 0, hi = NB.cnt[table];
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        uint32_t x = rd32(t + 8 * mid);
        if (x == h) return NB.pool + rd32(t + 8 * mid + 4);
        if (x < h) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

const char *sw_hashname(uint32_t h, const char **kind) {
    const char *k = sw_name(SWN_HASHNAME, h);
    if (!k) return NULL;
    if (kind) *kind = k;
    return k + strlen(k) + 1;
}

const char *sw_game_label(uint32_t a, uint32_t q, uint32_t o) {
    if (!names_ready()) return NULL;
    size_t lo = 0, hi = NB.nlabels;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const uint8_t *e = NB.labels + 16 * mid;
        uint32_t x = rd32(e), y = rd32(e + 4), z = rd32(e + 8);
        int cmp = x != a ? (x < a ? -1 : 1) : y != q ? (y < q ? -1 : 1) : z != o ? (z < o ? -1 : 1) : 0;
        if (!cmp) return NB.pool + rd32(e + 12);
        if (cmp < 0) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

int sw_lookup(long long v, const char **kind, const char **text) {
    if (v < -2147483648LL || v >= 4294967296LL || (v > -65536 && v < 65536)) return -1;
    const char *t = sw_hashname((uint32_t)((unsigned long long)v & 0xffffffffu), kind);
    if (!t) return -1;
    *text = t;
    return 0;
}
