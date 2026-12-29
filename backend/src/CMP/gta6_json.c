#include "gta6_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GJ_MAX_DEPTH 256

static int is_ws(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

void gj_ws(const uint8_t *t, size_t n, size_t i, size_t *out) {
    while (i < n && is_ws(t[i])) i++;
    *out = i;
}

static int skip_string(const uint8_t *t, size_t n, size_t i, size_t *out) {
    if (i >= n || t[i] != '"') return -1;
    size_t p = i + 1;
    while (p < n) {
        uint8_t c = t[p++];
        if (c == '"') { *out = p; return 0; }
        if (c == '\\') {
            if (p >= n) return -1;
            p++;
        }
    }
    return -1;
}

static int skip_raw(const uint8_t *t, size_t n, size_t i, size_t *out, int depth) {
    if (depth > GJ_MAX_DEPTH || i >= n) return -1;
    uint8_t c = t[i];
    if (c == '"') return skip_string(t, n, i, out);
    if (c == '{') {
        size_t p = i + 1;
        gj_ws(t, n, p, &p);
        if (p < n && t[p] == '}') { *out = p + 1; return 0; }
        for (;;) {
            gj_ws(t, n, p, &p);
            if (p >= n || t[p] != '"' || skip_string(t, n, p, &p) < 0) return -1;
            gj_ws(t, n, p, &p);
            if (p >= n || t[p] != ':') return -1;
            p++;
            gj_ws(t, n, p, &p);
            if (skip_raw(t, n, p, &p, depth + 1) < 0) return -1;
            gj_ws(t, n, p, &p);
            if (p >= n) return -1;
            if (t[p] == ',') { p++; continue; }
            if (t[p] == '}') { *out = p + 1; return 0; }
            return -1;
        }
    }
    if (c == '[') {
        size_t p = i + 1;
        gj_ws(t, n, p, &p);
        if (p < n && t[p] == ']') { *out = p + 1; return 0; }
        for (;;) {
            gj_ws(t, n, p, &p);
            if (p >= n) return -1;
            if (skip_raw(t, n, p, &p, depth + 1) < 0) return -1;
            gj_ws(t, n, p, &p);
            if (p >= n) return -1;
            if (t[p] == ',') { p++; continue; }
            if (t[p] == ']') { *out = p + 1; return 0; }
            return -1;
        }
    }
    size_t p = i;
    while (p < n) {
        uint8_t d = t[p];
        if (d == ',' || d == '}' || d == ']' || is_ws(d)) break;
        if (!((d >= '0' && d <= '9') || d == '-' || d == '+' || d == '.' || d == 'e' || d == 'E' ||
              (d >= 'a' && d <= 'z'))) return -1;
        p++;
    }
    if (p == i) return -1;
    *out = p;
    return 0;
}

int gj_value(const uint8_t *t, size_t n, size_t i, gj_span *out) {
    gj_ws(t, n, i, &i);
    size_t end;
    if (skip_raw(t, n, i, &end, 0) < 0) return -1;
    out->s = i;
    out->e = end;
    return 0;
}

int gj_member_n(const uint8_t *t, size_t n, size_t obj, size_t idx, gj_span *key_inner, gj_span *val) {
    if (obj >= n || t[obj] != '{') return -1;
    size_t p = obj + 1;
    for (size_t k = 0;; k++) {
        gj_ws(t, n, p, &p);
        if (p >= n) return -1;
        if (t[p] == '}') return 1;
        if (t[p] != '"') return -1;
        size_t ks = p + 1, ke;
        if (skip_string(t, n, p, &ke) < 0) return -1;
        p = ke;
        gj_ws(t, n, p, &p);
        if (p >= n || t[p] != ':') return -1;
        p++;
        gj_ws(t, n, p, &p);
        size_t vs = p, ve;
        if (skip_raw(t, n, vs, &ve, 0) < 0) return -1;
        if (k == idx) {
            if (key_inner) { key_inner->s = ks; key_inner->e = ke - 1; }
            if (val) { val->s = vs; val->e = ve; }
            return 0;
        }
        p = ve;
        gj_ws(t, n, p, &p);
        if (p >= n) return -1;
        if (t[p] == ',') { p++; continue; }
        if (t[p] == '}') return 1;
        return -1;
    }
}

int gj_member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val) {
    if (obj >= n || t[obj] != '{') return -1;
    size_t key_len = strlen(key);
    size_t p = obj + 1;
    for (;;) {
        gj_ws(t, n, p, &p);
        if (p >= n) return -1;
        if (t[p] == '}') return 1;
        if (t[p] != '"') return -1;
        size_t ks = p + 1, ke;
        if (skip_string(t, n, p, &ke) < 0) return -1;
        p = ke;
        gj_ws(t, n, p, &p);
        if (p >= n || t[p] != ':') return -1;
        p++;
        gj_ws(t, n, p, &p);
        size_t vs = p, ve;
        if (skip_raw(t, n, vs, &ve, 0) < 0) return -1;
        if (ke - 1 - ks == key_len && memcmp(t + ks, key, key_len) == 0) {
            if (val) { val->s = vs; val->e = ve; }
            return 0;
        }
        p = ve;
        gj_ws(t, n, p, &p);
        if (p >= n) return -1;
        if (t[p] == ',') { p++; continue; }
        if (t[p] == '}') return 1;
        return -1;
    }
}

int gj_next_token(const uint8_t *t, size_t n, size_t *pos, size_t end, gj_span *tok) {
    size_t p = *pos;
    if (end > n) return -1;
    gj_ws(t, end, p, &p);
    if (p >= end) { *pos = p; return 0; }
    size_t e;
    if (skip_raw(t, end, p, &e, 0) < 0) return -1;
    tok->s = p;
    tok->e = e;
    p = e;
    gj_ws(t, end, p, &p);
    if (p < end) {
        if (t[p] != ',') return -1;
        p++;
    }
    *pos = p;
    return 1;
}

int gj_array_n(const uint8_t *t, size_t n, size_t arr, size_t idx, gj_span *val) {
    if (arr >= n || t[arr] != '[') return -1;
    size_t end;
    if (skip_raw(t, n, arr, &end, 0) < 0) return -1;
    size_t pos = arr + 1, content_end = end - 1;
    gj_span tok;
    size_t i = 0;
    for (;;) {
        int r = gj_next_token(t, n, &pos, content_end, &tok);
        if (r <= 0) return r == 0 ? 1 : -1;
        if (i == idx) { if (val) *val = tok; return 0; }
        i++;
    }
}

int gj_array_len(const uint8_t *t, size_t n, size_t arr, size_t *count) {
    if (arr >= n || t[arr] != '[') return -1;
    size_t end;
    if (skip_raw(t, n, arr, &end, 0) < 0) return -1;
    size_t pos = arr + 1, content_end = end - 1, c = 0;
    gj_span tok;
    for (;;) {
        int r = gj_next_token(t, n, &pos, content_end, &tok);
        if (r < 0) return -1;
        if (r == 0) break;
        c++;
    }
    if (count) *count = c;
    return 0;
}

int gj_data_span(const uint8_t *t, size_t n, size_t start, gj_span *content) {
    if (start >= n) return -1;
    size_t arr = start;
    if (t[start] == '{') {
        gj_span d;
        int r = gj_member(t, n, start, "$data", &d);
        if (r == 1) { content->s = content->e = 0; return 1; }
        if (r < 0) return -1;
        arr = d.s;
    }
    if (arr >= n || t[arr] != '[') return -1;
    size_t end;
    if (skip_raw(t, n, arr, &end, 0) < 0) return -1;
    size_t s = arr + 1, e = end - 1;
    gj_ws(t, n, s, &s);
    if (s > e) s = e;
    size_t q = e;
    while (q > s && is_ws(t[q - 1])) q--;
    if (q < s) q = s;
    content->s = s;
    content->e = q;
    return 0;
}

int gj_i64(const uint8_t *t, gj_span s, long long *out) {
    if (s.e <= s.s || s.e - s.s >= 48) return -1;
    char buf[48];
    memcpy(buf, t + s.s, s.e - s.s);
    buf[s.e - s.s] = 0;
    char *end = NULL;
    long long v = strtoll(buf, &end, 10);
    if (end == buf || *end != 0) return -1;
    if (out) *out = v;
    return 0;
}

int gj_tok_is_string(const uint8_t *t, gj_span s) {
    return s.e - s.s >= 2 && t[s.s] == '"' && t[s.e - 1] == '"';
}

int gj_tok_raw_eq(const uint8_t *t, gj_span s, const char *lit) {
    size_t n = strlen(lit);
    return s.e - s.s == n && memcmp(t + s.s, lit, n) == 0;
}

int gj_tok_streq(const uint8_t *t, gj_span s, const char *lit) {
    size_t n = strlen(lit);
    return gj_tok_is_string(t, s) && s.e - s.s - 2 == n && memcmp(t + s.s + 1, lit, n) == 0;
}

int gj_tok_str(const uint8_t *t, gj_span s, char *out, size_t out_sz) {
    if (!gj_tok_is_string(t, s) || !out || out_sz == 0) return -1;
    size_t w = 0;
    for (size_t p = s.s + 1; p + 1 < s.e; p++) {
        unsigned char c = t[p];
        if (c == '\\' && p + 2 < s.e) {
            p++;
            c = t[p];
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'b') c = '\b';
            else if (c == 'f') c = '\f';
            else if (c == 'u') {
                if (p + 4 >= s.e) return -1;
                unsigned v = 0;
                for (int k = 0; k < 4; k++) {
                    unsigned char h = t[++p];
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= h - '0';
                    else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v |= h - 'A' + 10;
                    else return -1;
                }
                c = v < 0x80 ? (unsigned char)v : '?';
            }
        }
        if (w + 1 >= out_sz) return -1;
        out[w++] = (char)c;
    }
    out[w] = 0;
    return 0;
}

int gj_u32_hex(const uint8_t *t, size_t n, size_t obj, uint32_t *out) {
    if (obj >= n || t[obj] != '{') return 1;
    gj_span d;
    int r = gj_member(t, n, obj, "$data", &d);
    if (r == 1) return 1;
    if (r < 0) return -1;
    gj_span s = d;
    if (!gj_tok_is_string(t, s)) return -1;
    char buf[32];
    if (gj_tok_str(t, s, buf, sizeof(buf)) < 0) return -1;
    const char *p = buf;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    if (!*p) return -1;
    uint64_t v = 0;
    int digits = 0;
    for (; *p; p++) {
        unsigned d2;
        if (*p >= '0' && *p <= '9') d2 = (unsigned)(*p - '0');
        else if (*p >= 'a' && *p <= 'f') d2 = (unsigned)(*p - 'a' + 10);
        else if (*p >= 'A' && *p <= 'F') d2 = (unsigned)(*p - 'A' + 10);
        else return -1;
        v = (v << 4) | d2;
        digits++;
        if (digits > 16) return -1;
    }
    if (out) *out = (uint32_t)v;
    return 0;
}

/* ---- growable output buffer ---- */

void gj_buf_init(gj_buf *b) { memset(b, 0, sizeof(*b)); }

void gj_buf_free(gj_buf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static int gj_buf_reserve(gj_buf *b, size_t extra) {
    if (extra > SIZE_MAX - b->len - 1) return -1;
    size_t need = b->len + extra + 1;
    if (need <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    char *p = realloc(b->data, cap);
    if (!p) return -1;
    b->data = p;
    b->cap = cap;
    return 0;
}

int gj_buf_put(gj_buf *b, const void *data, size_t len) {
    if (gj_buf_reserve(b, len) < 0) return -1;
    if (len) memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = 0;
    return 0;
}

int gj_buf_puts(gj_buf *b, const char *s) { return gj_buf_put(b, s, strlen(s)); }

int gj_buf_putc(gj_buf *b, char c) { return gj_buf_put(b, &c, 1); }

int gj_buf_printf(gj_buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) { va_end(ap2); return -1; }
    if (gj_buf_reserve(b, (size_t)need) < 0) { va_end(ap2); return -1; }
    vsnprintf(b->data + b->len, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)need;
    return 0;
}

int gj_buf_esc_n(gj_buf *b, const uint8_t *s, size_t n) {
    if (gj_buf_reserve(b, n * 6) < 0) return -1;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c == '"' || c == '\\') { char e[2] = {'\\', (char)c}; if (gj_buf_put(b, e, 2) < 0) return -1; }
        else if (c == '\n') { if (gj_buf_puts(b, "\\n") < 0) return -1; }
        else if (c == '\r') { if (gj_buf_puts(b, "\\r") < 0) return -1; }
        else if (c == '\t') { if (gj_buf_puts(b, "\\t") < 0) return -1; }
        else if (c < 0x20) { if (gj_buf_printf(b, "\\u%04x", c) < 0) return -1; }
        else if (gj_buf_putc(b, (char)c) < 0) return -1;
    }
    return 0;
}

int gj_buf_esc(gj_buf *b, const char *s) { return gj_buf_esc_n(b, (const uint8_t *)s, strlen(s)); }

char *gj_buf_take(gj_buf *b) {
    if (gj_buf_reserve(b, 0) < 0) return NULL;
    b->data[b->len] = 0;
    char *p = b->data;
    memset(b, 0, sizeof(*b));
    return p;
}

/* ---- deferred splices ---- */

void gj_edits_init(gj_edits *e) { memset(e, 0, sizeof(*e)); }

void gj_edits_free(gj_edits *e) {
    for (size_t i = 0; i < e->n; i++) free(e->v[i].rep);
    free(e->v);
    memset(e, 0, sizeof(*e));
}

int gj_edits_add(gj_edits *e, size_t s, size_t end, const void *rep, size_t len) {
    if (e->n == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 16;
        gj_edit *p = realloc(e->v, cap * sizeof(*p));
        if (!p) return -1;
        e->v = p;
        e->cap = cap;
    }
    uint8_t *copy = malloc(len ? len : 1);
    if (!copy) return -1;
    if (len) memcpy(copy, rep, len);
    e->v[e->n].s = s;
    e->v[e->n].e = end;
    e->v[e->n].rep = copy;
    e->v[e->n].len = len;
    e->n++;
    return 0;
}

int gj_edits_addf(gj_edits *e, size_t s, size_t end, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) { va_end(ap2); return -1; }
    char *tmp = malloc((size_t)need + 1);
    if (!tmp) { va_end(ap2); return -1; }
    vsnprintf(tmp, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    int r = gj_edits_add(e, s, end, tmp, (size_t)need);
    free(tmp);
    return r;
}

static int edit_cmp(const void *a, const void *b) {
    const gj_edit *x = (const gj_edit *)a, *y = (const gj_edit *)b;
    if (x->s < y->s) return -1;
    if (x->s > y->s) return 1;
    if (x->e < y->e) return -1;
    if (x->e > y->e) return 1;
    return 0;
}

int gj_edits_apply(gj_edits *e, const uint8_t *t, size_t t_len, uint8_t **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    if (e->n == 0) {
        uint8_t *copy = malloc(t_len + 1);
        if (!copy) return -1;
        if (t_len) memcpy(copy, t, t_len);
        copy[t_len] = 0;
        *out = copy;
        *out_len = t_len;
        return 0;
    }
    qsort(e->v, e->n, sizeof(*e->v), edit_cmp);
    size_t new_len = t_len;
    size_t prev_end = 0;
    for (size_t i = 0; i < e->n; i++) {
        gj_edit *x = &e->v[i];
        if (x->s > x->e || x->e > t_len || x->s < prev_end) return -1;
        if (x->len > x->e - x->s) new_len += x->len - (x->e - x->s);
        else new_len -= (x->e - x->s) - x->len;
        prev_end = x->e;
    }
    uint8_t *dst = malloc(new_len + 1);
    if (!dst) return -1;
    size_t r = 0, w = 0;
    for (size_t i = 0; i < e->n; i++) {
        gj_edit *x = &e->v[i];
        if (x->s > r) {
            memcpy(dst + w, t + r, x->s - r);
            w += x->s - r;
        }
        if (x->len) { memcpy(dst + w, x->rep, x->len); w += x->len; }
        r = x->e;
    }
    if (r < t_len) { memcpy(dst + w, t + r, t_len - r); w += t_len - r; }
    dst[w] = 0;
    *out = dst;
    *out_len = w;
    return 0;
}
