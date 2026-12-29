/* Shared helpers for the Ready or Not / Dragon's Dogma 2 editors (see rd_common.h). */
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rd_common.h"

/* ---- arena ---- */
struct rd_arena_chunk { rd_arena_chunk *next; size_t cap, used; uint8_t data[]; };

void rd_arena_init(rd_arena *a) { memset(a, 0, sizeof(*a)); }

void rd_arena_free(rd_arena *a) {
    rd_arena_chunk *c = a->head;
    while (c) { rd_arena_chunk *n = c->next; free(c); c = n; }
    memset(a, 0, sizeof(*a));
}

void *rd_alloc(rd_arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n == 0) n = 16;
    rd_arena_chunk *c = a->head;
    if (!c || c->cap - c->used < n) {
        size_t cap = n > 65536 ? n : 65536;
        c = malloc(sizeof(rd_arena_chunk) + cap + 16);
        if (!c) return NULL;
        c->cap = cap + 16;
        c->used = 0;
        /* keep data 16-byte aligned */
        size_t mis = (size_t)(uintptr_t)c->data & 15;
        if (mis) c->used = 16 - mis;
        c->next = a->head;
        a->head = c;
        if (c->cap - c->used < n) return NULL;
    }
    void *p = c->data + c->used;
    c->used += n;
    a->used_total += n;
    memset(p, 0, n);
    return p;
}

void *rd_memdup(rd_arena *a, const void *p, size_t n) {
    uint8_t *q = rd_alloc(a, n + 1);
    if (q && n) memcpy(q, p, n);
    return q;
}

char *rd_strdup(rd_arena *a, const char *s) { return s ? rd_strndup(a, s, strlen(s)) : NULL; }

char *rd_strndup(rd_arena *a, const char *s, size_t n) {
    char *q = rd_alloc(a, n + 1);
    if (q) { memcpy(q, s, n); q[n] = 0; }
    return q;
}

char *rd_printf(rd_arena *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return NULL;
    char *q = rd_alloc(a, (size_t)n + 1);
    if (!q) return NULL;
    va_start(ap, fmt);
    vsnprintf(q, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return q;
}

int rd_vec_push(rd_arena *a, rd_vec *v, void *p) {
    if (v->n == v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 8;
        void **nv = rd_alloc(a, cap * sizeof(void *));
        if (!nv) return -1;
        if (v->n) memcpy(nv, v->v, v->n * sizeof(void *));
        v->v = nv;
        v->cap = cap;
    }
    v->v[v->n++] = p;
    return 0;
}

/* ---- map ---- */
static uint64_t rd_hash(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    while (*s) { h ^= (uint8_t)*s++; h *= 1099511628211ULL; }
    return h;
}

static int rd_map_grow(rd_arena *a, rd_map *m) {
    size_t cap = m->cap ? m->cap * 2 : 256;
    const char **keys = rd_alloc(a, cap * sizeof(*keys));
    size_t *vals = rd_alloc(a, cap * sizeof(*vals));
    if (!keys || !vals) return -1;
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->keys[i]) continue;
        size_t j = (size_t)rd_hash(m->keys[i]) & (cap - 1);
        while (keys[j]) j = (j + 1) & (cap - 1);
        keys[j] = m->keys[i];
        vals[j] = m->vals[i];
    }
    m->keys = keys;
    m->vals = vals;
    m->cap = cap;
    return 0;
}

int rd_map_put(rd_arena *a, rd_map *m, const char *key, size_t val) {
    if ((m->n + 1) * 2 > m->cap && rd_map_grow(a, m) < 0) return -1;
    size_t j = (size_t)rd_hash(key) & (m->cap - 1);
    while (m->keys[j]) {
        if (!strcmp(m->keys[j], key)) { m->vals[j] = val; return 0; }
        j = (j + 1) & (m->cap - 1);
    }
    m->keys[j] = key;
    m->vals[j] = val;
    m->n++;
    return 0;
}

int rd_map_get(const rd_map *m, const char *key, size_t *val) {
    if (!m->cap) return 0;
    size_t j = (size_t)rd_hash(key) & (m->cap - 1);
    while (m->keys[j]) {
        if (!strcmp(m->keys[j], key)) { if (val) *val = m->vals[j]; return 1; }
        j = (j + 1) & (m->cap - 1);
    }
    return 0;
}

/* ---- parsing ---- */
int rd_parse_int(const char *s, long long *out) {
    if (!s || !*s) return -1;
    const char *p = s;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = *p == '-'; p++; }
    if (!*p) return -1;
    unsigned long long v = 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        unsigned d = (unsigned)(*p - '0');
        if (v > (9223372036854775808ULL - d) / 10) return -1;
        v = v * 10 + d;
    }
    if (!neg && v > 9223372036854775807ULL) return -1;
    *out = neg ? (long long)(0 - v) : (long long)v;
    return 0;
}

int rd_parse_double(const char *s, double *out) {
    if (!s || !*s) return -1;
    if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f' || *s == '\v') return -1;
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (!end || *end) return -1;
    *out = v;
    return 0;
}

long long rd_round_half_away(double v) { return (long long)round(v); }

int rd_has_prefix(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

int rd_has_suffix(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && memcmp(s + a - b, suf, b) == 0;
}

size_t rd_utf8_count(const char *s) {
    size_t n = 0;
    for (; *s; s++) if (((uint8_t)*s & 0xC0) != 0x80) n++;
    return n;
}

int rd_ascii_lower_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

char *rd_ascii_lower(rd_arena *a, const char *s) {
    char *q = rd_strdup(a, s);
    if (q) for (char *p = q; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
    return q;
}

static size_t rd_put_utf8(char *o, uint32_t cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int rd_hex4(const uint8_t *p, uint32_t *v) {
    *v = 0;
    for (int k = 0; k < 4; k++) {
        uint8_t h = p[k];
        *v <<= 4;
        if (h >= '0' && h <= '9') *v |= h - '0';
        else if (h >= 'a' && h <= 'f') *v |= h - 'a' + 10;
        else if (h >= 'A' && h <= 'F') *v |= h - 'A' + 10;
        else return -1;
    }
    return 0;
}

char *rd_json_str(rd_arena *a, const uint8_t *t, gj_span s) {
    if (s.e < s.s + 2 || t[s.s] != '"' || t[s.e - 1] != '"') return NULL;
    char *out = rd_alloc(a, (s.e - s.s) * 2 + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t p = s.s + 1; p + 1 < s.e; p++) {
        uint8_t c = t[p];
        if (c != '\\') { out[w++] = (char)c; continue; }
        if (p + 2 >= s.e) return NULL;
        c = t[++p];
        switch (c) {
        case 'n': out[w++] = '\n'; break;
        case 'r': out[w++] = '\r'; break;
        case 't': out[w++] = '\t'; break;
        case 'b': out[w++] = '\b'; break;
        case 'f': out[w++] = '\f'; break;
        case 'u': {
            uint32_t v, lo;
            if (p + 4 >= s.e || rd_hex4(t + p + 1, &v) < 0) return NULL;
            p += 4;
            if (v >= 0xD800 && v < 0xDC00 && p + 6 < s.e && t[p + 1] == '\\' && t[p + 2] == 'u' &&
                rd_hex4(t + p + 3, &lo) == 0 && lo >= 0xDC00 && lo < 0xE000) {
                v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                p += 6;
            }
            if (v == 0) return NULL;
            w += rd_put_utf8(out + w, v);
            break;
        }
        default: out[w++] = (char)c; break;
        }
    }
    out[w] = 0;
    return out;
}

char *rd_json_text(rd_arena *a, const uint8_t *t, gj_span tok) {
    if (tok.e > tok.s && t[tok.s] == '"') return rd_json_str(a, t, tok);
    if (tok.e <= tok.s || t[tok.s] == '{' || t[tok.s] == '[') return NULL;
    if (tok.e - tok.s == 4 && !memcmp(t + tok.s, "null", 4)) return NULL;
    return rd_strndup(a, (const char *)t + tok.s, tok.e - tok.s);
}

void rd_files_free(rd_file *files, size_t n) {
    if (!files) return;
    for (size_t i = 0; i < n; i++) { free(files[i].data); free((void *)files[i].key); }
    free(files);
}

int rd_fail(char *err, size_t err_sz, const char *fmt, ...) {
    if (err && err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

int rd_parse_edits(rd_arena *a, const char *body, size_t len, rd_edits *out, char *err, size_t err_sz) {
    const uint8_t *t = (const uint8_t *)body;
    gj_span root, ed;
    memset(out, 0, sizeof(*out));
    if (!body || gj_value(t, len, 0, &root) < 0 || t[root.s] != '{')
        return rd_fail(err, err_sz, "bad_request: body must be a JSON object");
    int r = gj_member(t, len, root.s, "edits", &ed);
    if (r != 0) return rd_fail(err, err_sz, "bad_request: \"edits\" is required");
    size_t cap = 16, n = 0;
    rd_edit *v = rd_alloc(a, cap * sizeof(*v));
    if (!v) return rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0;; i++) {
        gj_span k, val;
        const char *id = NULL, *text = NULL;
        if (t[ed.s] == '{') {
            r = gj_member_n(t, len, ed.s, i, &k, &val);
            if (r == 1) break;
            if (r < 0) return rd_fail(err, err_sz, "bad_request: bad edits object");
            gj_span kq = {k.s - 1, k.e + 1};
            id = rd_json_str(a, t, kq);
            text = rd_json_text(a, t, val);
        } else if (t[ed.s] == '[') {
            gj_span el, idv, vv;
            r = gj_array_n(t, len, ed.s, i, &el);
            if (r == 1) break;
            if (r < 0 || t[el.s] != '{') return rd_fail(err, err_sz, "bad_request: bad edits array");
            if (gj_member(t, len, el.s, "id", &idv) != 0 || gj_member(t, len, el.s, "value", &vv) != 0)
                return rd_fail(err, err_sz, "bad_request: each edit needs \"id\" and \"value\"");
            id = rd_json_str(a, t, idv);
            text = rd_json_text(a, t, vv);
        } else {
            return rd_fail(err, err_sz, "bad_request: \"edits\" must be an object or array");
        }
        if (!id || !text) return rd_fail(err, err_sz, "bad_request: edit %zu has a bad id or value", i);
        if (n == cap) {
            rd_edit *nv = rd_alloc(a, cap * 2 * sizeof(*nv));
            if (!nv) return rd_fail(err, err_sz, "out_of_memory");
            memcpy(nv, v, n * sizeof(*nv));
            v = nv;
            cap *= 2;
        }
        v[n].id = id;
        v[n].text = text;
        n++;
    }
    out->v = v;
    out->n = n;
    return 0;
}

const char *rd_edit_get(const rd_edits *e, const char *id) {
    const char *r = NULL;
    for (size_t i = 0; i < e->n; i++) if (!strcmp(e->v[i].id, id)) r = e->v[i].text;
    return r;
}

/* ---- fields ---- */
gf_field *gf_add(rd_arena *a, gf_list *l, const char *id, const char *section, const char *label, const char *detail) {
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 64;
        gf_field *nv = rd_alloc(a, cap * sizeof(*nv));
        if (!nv) return NULL;
        if (l->n) memcpy(nv, l->v, l->n * sizeof(*nv));
        l->v = nv;
        l->cap = cap;
    }
    gf_field *f = &l->v[l->n++];
    memset(f, 0, sizeof(*f));
    f->id = id;
    f->section = section;
    f->label = label;
    f->detail = detail;
    return f;
}

const gf_field *gf_find(const gf_list *l, const char *id) {
    for (size_t i = 0; i < l->n; i++) if (!strcmp(l->v[i].id, id)) return &l->v[i];
    return NULL;
}

int gf_write_value(gj_buf *b, const gf_field *f) {
    switch (f->vkind) {
    case GV_INTEGER: return gj_buf_printf(b, "%lld", f->ival);
    case GV_TOGGLE: return gj_buf_puts(b, f->bval ? "true" : "false");
    case GV_ACTION: return gj_buf_puts(b, "null");
    case GV_CHOICE:
    case GV_TEXT:
        if (gj_buf_putc(b, '"') < 0 || gj_buf_esc(b, f->sval ? f->sval : "") < 0) return -1;
        return gj_buf_putc(b, '"');
    }
    return -1;
}

static int gf_str(gj_buf *b, const char *k, const char *v) {
    if (gj_buf_printf(b, "\"%s\":", k) < 0) return -1;
    if (!v) return gj_buf_puts(b, "null");
    if (gj_buf_putc(b, '"') < 0 || gj_buf_esc(b, v) < 0) return -1;
    return gj_buf_putc(b, '"');
}

int gf_write_json(gj_buf *b, const gf_list *l) {
    static const char *kinds[] = {"integer", "text", "toggle", "choice", "action", "readOnly"};
    if (gj_buf_putc(b, '[') < 0) return -1;
    for (size_t i = 0; i < l->n; i++) {
        const gf_field *f = &l->v[i];
        if (i && gj_buf_putc(b, ',') < 0) return -1;
        if (gj_buf_putc(b, '{') < 0 || gf_str(b, "id", f->id) < 0 || gj_buf_putc(b, ',') < 0 ||
            gf_str(b, "section", f->section) < 0 || gj_buf_putc(b, ',') < 0 ||
            gf_str(b, "label", f->label) < 0 || gj_buf_putc(b, ',') < 0 ||
            gf_str(b, "detail", f->detail) < 0)
            return -1;
        if (gj_buf_printf(b, ",\"kind\":{\"type\":\"%s\"", kinds[f->kind]) < 0) return -1;
        if (f->kind == GF_INTEGER && gj_buf_printf(b, ",\"min\":%lld,\"max\":%lld", f->min, f->max) < 0) return -1;
        if (f->kind == GF_TEXT && gj_buf_printf(b, ",\"maxLength\":%d", f->max_len) < 0) return -1;
        if (f->kind == GF_CHOICE) {
            if (gj_buf_puts(b, ",\"options\":[") < 0) return -1;
            for (size_t k = 0; k < f->n_opts; k++) {
                if (k && gj_buf_putc(b, ',') < 0) return -1;
                if (gj_buf_putc(b, '{') < 0 || gf_str(b, "value", f->opts[k].value) < 0 || gj_buf_putc(b, ',') < 0 ||
                    gf_str(b, "label", f->opts[k].label) < 0 || gj_buf_putc(b, '}') < 0)
                    return -1;
            }
            if (gj_buf_putc(b, ']') < 0) return -1;
        }
        if (gj_buf_puts(b, "},\"value\":") < 0 || gf_write_value(b, f) < 0 || gj_buf_putc(b, '}') < 0) return -1;
    }
    return gj_buf_putc(b, ']');
}
