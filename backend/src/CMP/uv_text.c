/* The universal editor's text formats and tree basics (see uv_tree.h): JSON (with the comments and trailing commas
 * some games write), INI / key=value / Lua-style tables, and XML (with Apple plists' key/value dictionaries).
 * Every parser is bounded: a depth limit, the tree's node limit, and every read checked against the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_tree.h"

/* ---------------------------------------------------------------- the tree */
unode *un_new(utree *t, unode *parent, const char *key, int32_t index, un_kind kind) {
    if (t->count >= t->limit) { t->truncated = 1; return NULL; }
    unode *n = rd_alloc(t->a, sizeof *n);
    if (!n) return NULL;
    n->key = key;
    n->index = index;
    n->kind = (uint8_t)kind;
    n->parent = parent;
    n->size_at = n->size2_at = n->count_at = -1;
    if (parent) {
        if (parent->nkids == parent->kcap) {
            uint32_t cap = parent->kcap ? parent->kcap * 2 : 4;
            unode **nk = rd_alloc(t->a, cap * sizeof *nk);
            if (!nk) return NULL;
            if (parent->nkids) memcpy(nk, parent->kids, parent->nkids * sizeof *nk);
            parent->kids = nk;
            parent->kcap = cap;
        }
        parent->kids[parent->nkids++] = n;
    }
    t->count++;
    return n;
}

uint32_t un_hash_step(uint32_t h, const char *key, int32_t index) {
    h = (h ^ 0x1f) * 16777619u;
    if (key) for (const char *p = key; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    if (index >= 0) {
        h = (h ^ '[') * 16777619u;
        uint32_t v = (uint32_t)index;
        for (int i = 0; i < 4; i++) h = (h ^ (uint8_t)(v >> (8 * i))) * 16777619u;
    }
    return h;
}

static void hash_kids(unode *n, int depth) {
    if (depth > 200) return;
    for (uint32_t i = 0; i < n->nkids; i++) {
        unode *c = n->kids[i];
        c->hash = un_hash_step(n->hash, c->key, c->index);
        if (c->nkids) hash_kids(c, depth + 1);
    }
}

void un_hash_all(unode *n, uint32_t seed) {
    n->hash = seed;
    hash_kids(n, 0);
}

/* ---------------------------------------------------------------- number tokens */
/* a number token's kind and style; 0 ok */
static int num_token(const char *s, size_t len, unode *n) {
    char buf[64];
    if (!len || len >= sizeof buf) return -1;
    memcpy(buf, s, len);
    buf[len] = 0;
    const char *p = buf;
    if (*p == '-' || *p == '+') p++;
    if (!(*p >= '0' && *p <= '9') && !(*p == '.' && p[1] >= '0' && p[1] <= '9')) return -1;
    int dot = 0, ex = 0, dec = 0;
    for (const char *q = p; *q; q++) {
        if (*q >= '0' && *q <= '9') { if (dot && !ex) dec++; continue; }
        if (*q == '.' && !dot && !ex) { dot = 1; continue; }
        if ((*q == 'e' || *q == 'E') && !ex) { ex = 1; if (q[1] == '+' || q[1] == '-') q++; continue; }
        if ((*q == 'f' || *q == 'F') && !q[1] && (dot || ex)) { continue; }   /* 1.5f */
        return -1;
    }
    char *e;
    double v = strtod(buf, &e);
    if (e == buf) return -1;
    n->num = v;
    n->decimals = (uint8_t)(dec > 30 ? 30 : dec);
    n->expf = (uint8_t)ex;
    if (dot || ex) {
        n->kind = UN_FLOAT;
    } else {
        n->kind = UN_INT;
        if (buf[0] == '-') n->inum = strtoll(buf, NULL, 10);
        else { n->unum = strtoull(buf[0] == '+' ? buf + 1 : buf, NULL, 10); n->inum = (long long)n->unum; n->is_signed = 0; }
        if (buf[0] == '-') n->is_signed = 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- JSON */
typedef struct { utree *t; const uint8_t *b; size_t n, p; int depth; unode *root; } jp;

static void jws(jp *j) {
    for (;;) {
        while (j->p < j->n && (j->b[j->p] == ' ' || j->b[j->p] == '\n' || j->b[j->p] == '\r' || j->b[j->p] == '\t')) j->p++;
        if (j->p + 1 < j->n && j->b[j->p] == '/' && j->b[j->p + 1] == '/') { while (j->p < j->n && j->b[j->p] != '\n') j->p++; continue; }
        if (j->p + 1 < j->n && j->b[j->p] == '/' && j->b[j->p + 1] == '*') {
            j->p += 2;
            while (j->p + 1 < j->n && !(j->b[j->p] == '*' && j->b[j->p + 1] == '/')) j->p++;
            j->p = j->p + 2 <= j->n ? j->p + 2 : j->n;
            continue;
        }
        break;
    }
}

static void put_utf8(char *o, size_t *w, uint32_t u) {
    if (u < 0x80) o[(*w)++] = (char)u;
    else if (u < 0x800) { o[(*w)++] = (char)(0xC0 | (u >> 6)); o[(*w)++] = (char)(0x80 | (u & 0x3F)); }
    else if (u < 0x10000) { o[(*w)++] = (char)(0xE0 | (u >> 12)); o[(*w)++] = (char)(0x80 | ((u >> 6) & 0x3F)); o[(*w)++] = (char)(0x80 | (u & 0x3F)); }
    else { o[(*w)++] = (char)(0xF0 | (u >> 18)); o[(*w)++] = (char)(0x80 | ((u >> 12) & 0x3F)); o[(*w)++] = (char)(0x80 | ((u >> 6) & 0x3F)); o[(*w)++] = (char)(0x80 | (u & 0x3F)); }
}

static int hex4(const uint8_t *s, uint32_t *v) {
    *v = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t c = s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        *v = *v << 4 | (uint32_t)d;
    }
    return 0;
}

/* a string at j->p (the quote): decoded text; j->p past the closing quote */
static const char *jstring(jp *j) {
    if (j->p >= j->n || j->b[j->p] != '"') return NULL;
    size_t s = ++j->p, e = s;
    while (e < j->n && j->b[e] != '"') { if (j->b[e] == '\\') e++; e++; }
    if (e >= j->n) return NULL;
    char *o = rd_alloc(j->t->a, (e - s) + 1);
    if (!o) return NULL;
    size_t w = 0;
    for (size_t i = s; i < e; i++) {
        uint8_t c = j->b[i];
        if (c != '\\') { o[w++] = (char)c; continue; }
        if (++i >= e) break;
        c = j->b[i];
        switch (c) {
        case 'n': o[w++] = '\n'; break;
        case 't': o[w++] = '\t'; break;
        case 'r': o[w++] = '\r'; break;
        case 'b': o[w++] = '\b'; break;
        case 'f': o[w++] = '\f'; break;
        case 'u': {
            uint32_t u;
            if (i + 4 >= e + 1 || hex4(j->b + i + 1, &u) < 0) { o[w++] = '?'; break; }
            i += 4;
            if (u >= 0xD800 && u < 0xDC00 && i + 6 < e && j->b[i + 1] == '\\' && j->b[i + 2] == 'u') {
                uint32_t lo;
                if (hex4(j->b + i + 3, &lo) == 0 && lo >= 0xDC00 && lo < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
            }
            if (w + 4 > (e - s)) { o[w++] = '?'; break; }   /* (never: \uXXXX is 6 bytes, UTF-8 at most 4) */
            put_utf8(o, &w, u);
            break;
        }
        default: o[w++] = (char)c;
        }
    }
    o[w] = 0;
    j->p = e + 1;
    return o;
}

static int jvalue(jp *j, unode *parent, const char *key, int32_t index);

static int jkey_unique(utree *t, unode *obj, const char **key) {
    if (obj->nkids > 4000) return 0;
    int seen = 0;
    for (uint32_t i = 0; i < obj->nkids; i++) if (obj->kids[i]->key && !strcmp(obj->kids[i]->key, *key)) seen++;
    if (seen) *key = rd_printf(t->a, "%s#%d", *key, seen + 1);
    return 0;
}

static int jvalue(jp *j, unode *parent, const char *key, int32_t index) {
    jws(j);
    if (j->p >= j->n) return -1;
    uint8_t c = j->b[j->p];
    if (c == '{' || c == '[') {
        if (++j->depth > 64) return -1;
        unode *n = un_new(j->t, parent, key, index, c == '{' ? UN_OBJ : UN_ARR);
        if (!n) return j->t->truncated ? 0 : -1;
        if (!parent) j->root = n;
        n->off = j->p++;
        int32_t i = 0;
        for (;;) {
            jws(j);
            if (j->p >= j->n) return -1;
            if (j->b[j->p] == (c == '{' ? '}' : ']')) { j->p++; break; }
            if (c == '{') {
                const char *k = jstring(j);
                if (!k) return -1;
                jws(j);
                if (j->p >= j->n || j->b[j->p] != ':') return -1;
                j->p++;
                jkey_unique(j->t, n, &k);
                if (jvalue(j, n, k, -1) < 0) return -1;
            } else {
                if (jvalue(j, n, NULL, i++) < 0) return -1;
            }
            if (j->t->truncated) return 0;
            jws(j);
            if (j->p < j->n && j->b[j->p] == ',') { j->p++; continue; }
            if (j->p < j->n && j->b[j->p] == (c == '{' ? '}' : ']')) { j->p++; break; }
            return -1;
        }
        n->end = j->p;
        j->depth--;
        return 0;
    }
    if (c == '"') {
        size_t s = j->p;
        const char *str = jstring(j);
        if (!str) return -1;
        unode *n = un_new(j->t, parent, key, index, UN_STR);
        if (!n) return j->t->truncated ? 0 : -1;
        n->str = str;
        n->enc = UE_JSTR;
        n->off = s;
        n->end = j->p;
        return 0;
    }
    size_t s = j->p;
    while (j->p < j->n) {
        uint8_t d = j->b[j->p];
        if (d == ',' || d == '}' || d == ']' || d == ' ' || d == '\n' || d == '\r' || d == '\t' || d == '/') break;
        j->p++;
    }
    size_t len = j->p - s;
    if (!len) return -1;
    unode *n = un_new(j->t, parent, key, index, UN_NULL);
    if (!n) return j->t->truncated ? 0 : -1;
    n->off = s;
    n->end = j->p;
    n->enc = UE_TEXT;
    const char *tok = (const char *)j->b + s;
    if (len == 4 && !memcmp(tok, "true", 4)) { n->kind = UN_BOOL; n->num = 1; }
    else if (len == 5 && !memcmp(tok, "false", 5)) { n->kind = UN_BOOL; n->num = 0; }
    else if (len == 4 && !memcmp(tok, "null", 4)) { n->kind = UN_NULL; n->enc = UE_NONE; }
    else if (num_token(tok, len, n) < 0) return -1;
    return 0;
}

int uv_looks_json(const uint8_t *d, size_t n) {
    size_t p = 0;
    if (n >= 3 && d[0] == 0xef && d[1] == 0xbb && d[2] == 0xbf) p = 3;
    while (p < n && (d[p] == ' ' || d[p] == '\n' || d[p] == '\r' || d[p] == '\t')) p++;
    return p < n && (d[p] == '{' || d[p] == '[');
}

int uv_read_json(utree *t, const uint8_t *d, size_t n) {
    jp j = {t, d, n, 0, 0, NULL};
    if (n >= 3 && d[0] == 0xef && d[1] == 0xbb && d[2] == 0xbf) j.p = 3;
    jws(&j);
    if (j.p >= n || (d[j.p] != '{' && d[j.p] != '[')) return -1;
    if (jvalue(&j, NULL, NULL, -1) < 0) return -1;
    if (!t->truncated) {
        jws(&j);
        while (j.p < n && (d[j.p] == 0 || d[j.p] == ' ' || d[j.p] == '\n' || d[j.p] == '\r')) j.p++;
        if (j.p != n) return -1;               /* something else after the value: not a JSON file */
    }
    if (!j.root) return -1;
    t->root = j.root;
    return 0;
}

/* ---------------------------------------------------------------- key = value / INI / Lua tables */
typedef struct { size_t ls, le; } line_t;

static int kv_line(const uint8_t *t, size_t ls, size_t le, size_t *ks, size_t *ke, size_t *vs, size_t *ve, int *section) {
    *section = 0;
    while (ls < le && (t[ls] == ' ' || t[ls] == '\t')) ls++;
    while (le > ls && (t[le - 1] == '\r' || t[le - 1] == ' ' || t[le - 1] == '\t')) le--;
    if (ls >= le) return 0;
    if (t[ls] == '#' || t[ls] == ';' || (le - ls >= 2 && t[ls] == '/' && t[ls + 1] == '/') || (le - ls >= 2 && t[ls] == '-' && t[ls + 1] == '-')) return 0;
    if (t[ls] == '[' && t[le - 1] == ']' && !(le - ls > 2 && t[ls + 1] == '"')) {
        *section = 1;
        size_t a = ls + 1, b = le - 1;
        while (a < b && t[a] == '[') a++;
        while (b > a && t[b - 1] == ']') b--;
        *ks = a; *ke = b;
        return 1;
    }
    size_t eq = ls;
    int inq = 0;
    while (eq < le && (inq || (t[eq] != '=' && t[eq] != ':'))) { if (t[eq] == '"') inq = !inq; eq++; }
    if (eq >= le || eq == ls) return 0;
    size_t a = ls, b = eq;
    while (b > a && (t[b - 1] == ' ' || t[b - 1] == '\t')) b--;
    if (b - a >= 4 && t[a] == '[' && t[a + 1] == '"' && t[b - 1] == ']' && t[b - 2] == '"') { a += 2; b -= 2; }   /* ["key"] */
    if (b <= a || b - a > 80) return 0;
    for (size_t i = a; i < b; i++) if (t[i] < 32 || t[i] == '{' || t[i] == '}') return 0;
    size_t v0 = eq + 1;
    while (v0 < le && (t[v0] == ' ' || t[v0] == '\t')) v0++;
    size_t v1 = le;
    /* a value's trailing comma / semicolon and comment */
    if (v0 < v1 && (t[v0] == '"' || t[v0] == '\'')) {
        uint8_t q = t[v0];
        size_t e = v0 + 1;
        while (e < v1 && t[e] != q) { if (t[e] == '\\') e++; e++; }
        if (e >= v1) return 0;
        v1 = e + 1;
    } else {
        for (size_t i = v0; i < v1; i++)
            if ((t[i] == ';' || t[i] == '#') && i > v0 && (t[i - 1] == ' ' || t[i - 1] == '\t')) { v1 = i; break; }
        while (v1 > v0 && (t[v1 - 1] == ' ' || t[v1 - 1] == '\t' || t[v1 - 1] == ',' || t[v1 - 1] == ';')) v1--;
    }
    if (v1 > v0 && v1 - v0 > 256 && v1 - v0 <= 4u * 1024 * 1024) {
        /* a long run of hex digits (GameMaker's ds_map_write kept as text, in quotes or not) is still one value */
        size_t a2 = v0 + (t[v0] == '"' || t[v0] == '\''), b2 = v1 - (a2 > v0);
        int hex = b2 > a2 && b2 - a2 >= 24 && !((b2 - a2) & 1);
        for (size_t q = a2; q < b2 && hex; q++) hex = (t[q] >= '0' && t[q] <= '9') || (t[q] >= 'a' && t[q] <= 'f') || (t[q] >= 'A' && t[q] <= 'F');
        if (hex) { *ks = a; *ke = b; *vs = v0; *ve = v1; return 2; }
    }
    if (v1 <= v0 || v1 - v0 > 256 || t[v0] == '{') return 0;
    *ks = a; *ke = b; *vs = v0; *ve = v1;
    return 2;
}

int uv_kv_count(const uint8_t *d, size_t n) {
    size_t i = 0, lines = 0, good = 0;
    while (i < n && lines < 5000) {
        size_t ls = i;
        while (i < n && d[i] != '\n') i++;
        size_t le = i;
        if (i < n) i++;
        size_t ks, ke, vs, ve;
        int sec;
        size_t a = ls;
        while (a < le && (d[a] == ' ' || d[a] == '\t' || d[a] == '\r')) a++;
        if (a == le) continue;
        lines++;
        int r = kv_line(d, ls, le, &ks, &ke, &vs, &ve, &sec);
        if (r) good++;
        else if (d[a] == '#' || d[a] == ';' || d[a] == '/' || d[a] == '-' || d[a] == '}' || d[a] == '{') good++;   /* comments, braces */
    }
    return lines && good * 100 >= lines * 70 ? (int)good : 0;
}

static void text_value(utree *t, unode *n, const uint8_t *d, size_t vs, size_t ve) {
    const char *tok = (const char *)d + vs;
    size_t len = ve - vs;
    n->off = vs;
    n->end = ve;
    n->enc = UE_TEXT;
    static const char *const T[] = {"true", "True", "TRUE"};
    static const char *const F[] = {"false", "False", "FALSE"};
    for (int s = 0; s < 3; s++) {
        if (len == strlen(T[s]) && !memcmp(tok, T[s], len)) { n->kind = UN_BOOL; n->num = 1; n->bool_style = (uint8_t)s; return; }
        if (len == strlen(F[s]) && !memcmp(tok, F[s], len)) { n->kind = UN_BOOL; n->num = 0; n->bool_style = (uint8_t)s; return; }
    }
    if (len >= 2 && (tok[0] == '"' || tok[0] == '\'') && tok[len - 1] == tok[0]) {
        n->kind = UN_STR;
        n->quoted = (uint8_t)tok[0];
        n->str = rd_strndup(t->a, tok + 1, len - 2);
        return;
    }
    if (num_token(tok, len, n) == 0) {
        if (tok[0] == '0' && len > 1 && tok[1] >= '0' && tok[1] <= '9' && n->kind == UN_INT) { n->kind = UN_STR; n->str = rd_strndup(t->a, tok, len); }   /* 007: text */
        return;
    }
    n->kind = UN_STR;
    n->str = rd_strndup(t->a, tok, len);
}

/* ---------------------------------------------------------------- Godot ConfigFile / project.godot values
 * "key=value" where a value is a Godot literal: numbers, true / false, "text", &"StringName", [arrays], { "dictionaries" }
 * (over several lines), and constructors: Vector2(1, 2), Color(1, 0, 0, 1), PackedInt32Array(1, 2) ... Numbers, booleans and
 * text inside them are edited in place (UE_TEXT; text escaped as Godot writes it); other calls (ExtResource("1_a") ...) are
 * shown as they are. Only for files that show they are Godot's (gd_mode): other INI files read as before. */
typedef struct { utree *t; const uint8_t *b; size_t n, p; } gp;

static void gws(gp *g) { while (g->p < g->n && (g->b[g->p] == ' ' || g->b[g->p] == '\n' || g->b[g->p] == '\r' || g->b[g->p] == '\t')) g->p++; }
static int gident(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

/* the constructors whose arguments are the parts of one value: names of the parts */
static const char *gd_parts(const char *name, int *np, int *flt) {
    static const struct { const char *n; int k; const char *p; } T[] = {
        {"Vector2", 2, "x y"}, {"Vector2i", 2, "x y"}, {"Vector3", 3, "x y z"}, {"Vector3i", 3, "x y z"}, {"Vector4", 4, "x y z w"}, {"Vector4i", 4, "x y z w"},
        {"Color", 4, "r g b a"}, {"Rect2", 4, "x y width height"}, {"Rect2i", 4, "x y width height"}, {"Plane", 4, "x y z d"}, {"Quaternion", 4, "x y z w"},
        {"AABB", 6, "x y z width height depth"}, {"Transform2D", 6, "xx xy yx yy ox oy"}, {"Basis", 9, "m00 m01 m02 m10 m11 m12 m20 m21 m22"},
        {"Transform3D", 12, "m00 m01 m02 m10 m11 m12 m20 m21 m22 ox oy oz"}, {"Projection", 16, "m00 m01 m02 m03 m10 m11 m12 m13 m20 m21 m22 m23 m30 m31 m32 m33"}};
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (!strcmp(name, T[i].n)) { *np = T[i].k; *flt = name[strlen(name) - 1] != 'i'; return T[i].p; }
    return NULL;
}

static int gd_value(gp *g, unode *parent, const char *key, int32_t index, int flt, int depth);

/* the end of a balanced (...) / [...] / {...} group starting at p (strings skipped); 0 if it doesn't close */
static size_t gd_skip_group(gp *g, size_t p) {
    int depth = 0;
    for (; p < g->n; p++) {
        uint8_t c = g->b[p];
        if (c == '"') { p++; while (p < g->n && g->b[p] != '"') { if (g->b[p] == '\\') p++; p++; } if (p >= g->n) return 0; continue; }
        if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') { if (--depth == 0) return p + 1; }
    }
    return 0;
}

static unode *gd_text(gp *g, unode *parent, const char *key, int32_t index, size_t s, size_t e, const char *type) {
    unode *n = un_new(g->t, parent, key, index, UN_STR);
    if (!n) return NULL;
    n->off = s;
    n->end = e;
    n->readonly = 1;
    n->str = rd_strndup(g->t->a, (const char *)g->b + s, e - s);
    n->type = type;
    return n;
}

static int gd_value(gp *g, unode *parent, const char *key, int32_t index, int flt, int depth) {
    if (depth > 24) return -1;
    gws(g);
    if (g->p >= g->n) return -1;
    uint8_t c = g->b[g->p];
    const char *type = NULL;
    if ((c == '&' || c == '^') && g->p + 1 < g->n && g->b[g->p + 1] == '"') { type = c == '&' ? "StringName" : "NodePath"; g->p++; c = '"'; }
    if (c == '"') {
        jp j = {g->t, g->b, g->n, g->p, 0, NULL};
        size_t s = g->p;
        const char *str = jstring(&j);
        if (!str) return -1;
        unode *n = un_new(g->t, parent, key, index, UN_STR);
        if (!n) return -1;
        n->str = str;
        n->enc = UE_TEXT;
        n->off = s;
        n->end = j.p;
        n->quoted = '"';
        n->bit = 1;
        n->type = type;
        g->p = j.p;
        return 0;
    }
    if (c == '[' || c == '{') {
        int isd = c == '{';
        unode *n = un_new(g->t, parent, key, index, isd ? UN_OBJ : UN_ARR);
        if (!n) return -1;
        n->type = isd ? "dict" : "array";
        g->p++;
        int32_t i = 0;
        for (;;) {
            gws(g);
            if (g->p >= g->n) return -1;
            if (g->b[g->p] == (isd ? '}' : ']')) { g->p++; return 0; }
            if (isd) {
                const char *k = NULL;
                if (g->b[g->p] == '"') {
                    jp j = {g->t, g->b, g->n, g->p, 0, NULL};
                    k = jstring(&j);
                    if (!k) return -1;
                    g->p = j.p;
                } else {
                    size_t s = g->p;
                    while (g->p < g->n && (gident(g->b[g->p]) || g->b[g->p] == '-' || g->b[g->p] == '.')) g->p++;
                    if (g->p == s) return -1;
                    k = rd_strndup(g->t->a, (const char *)g->b + s, g->p - s);
                }
                if (!k) return -1;
                if (!*k) k = "(empty)";
                jkey_unique(g->t, n, &k);
                gws(g);
                if (g->p >= g->n || g->b[g->p] != ':') return -1;
                g->p++;
                if (gd_value(g, n, k, -1, 0, depth + 1) < 0) return -1;
            } else if (gd_value(g, n, NULL, i++, flt, depth + 1) < 0) return -1;
            gws(g);
            if (g->p < g->n && g->b[g->p] == ',') g->p++;
            else if (g->p >= g->n || g->b[g->p] != (isd ? '}' : ']')) return -1;
        }
    }
    if (gident(c) && !(c >= '0' && c <= '9')) {
        size_t s = g->p;
        while (g->p < g->n && gident(g->b[g->p])) g->p++;
        size_t l = g->p - s;
        const uint8_t *id = g->b + s;
        if ((l == 4 && !memcmp(id, "true", 4)) || (l == 5 && !memcmp(id, "false", 5))) {
            unode *n = un_new(g->t, parent, key, index, UN_BOOL);
            if (!n) return -1;
            n->enc = UE_TEXT;
            n->off = s;
            n->end = g->p;
            n->num = id[0] == 't';
            return 0;
        }
        if ((l == 4 && !memcmp(id, "null", 4)) || (l == 3 && (!memcmp(id, "inf", 3) || !memcmp(id, "nan", 3)))) {
            unode *n = gd_text(g, parent, key, index, s, g->p, NULL);
            if (!n) return -1;
            if (id[0] == 'n' && id[1] == 'u') { n->kind = UN_NULL; n->str = NULL; }
            return 0;
        }
        char name[40];
        if (l >= sizeof name) return -1;
        memcpy(name, id, l);
        name[l] = 0;
        size_t save = g->p;
        gws(g);
        if (g->p < g->n && g->b[g->p] == '[') {                    /* Array[int]([1, 2]) / Dictionary[String, int]({...}) */
            size_t e = gd_skip_group(g, g->p);
            if (!e) return -1;
            g->p = e;
            gws(g);
        }
        if (g->p >= g->n || g->b[g->p] != '(') { g->p = save; return -1; }
        if (!strcmp(name, "Array") || !strcmp(name, "Dictionary")) {
            g->p++;
            if (gd_value(g, parent, key, index, 0, depth + 1) < 0) return -1;
            gws(g);
            if (g->p >= g->n || g->b[g->p] != ')') return -1;
            g->p++;
            return 0;
        }
        int np = 0, pf = 0;
        const char *parts = gd_parts(name, &np, &pf);
        int packed = !strncmp(name, "Packed", 6) && strcmp(name, "PackedByteArray") && strcmp(name, "PackedStringArray") ? 1 : 0;
        int pstr = !strcmp(name, "PackedStringArray");
        if (!parts && !packed && !pstr) {                           /* another call: shown as it was written */
            size_t e = gd_skip_group(g, g->p);
            if (!e) return -1;
            unode *n = gd_text(g, parent, key, index, s, e, NULL);
            if (!n) return -1;
            g->p = e;
            return 0;
        }
        unode *n = un_new(g->t, parent, key, index, parts ? UN_OBJ : UN_ARR);
        if (!n) return -1;
        n->type = rd_strndup(g->t->a, name, l);
        g->p++;
        int32_t i = 0;
        int fl = parts ? pf : (strstr(name, "Float") || strstr(name, "Vector") || strstr(name, "Color"));
        for (;;) {
            gws(g);
            if (g->p >= g->n) return -1;
            if (g->b[g->p] == ')') { g->p++; break; }
            const char *pk = NULL;
            if (parts) {
                if (i >= np) return -1;
                const char *a = parts;
                for (int q = 0; q < i; q++) { while (*a && *a != ' ') a++; if (*a) a++; }
                const char *b2 = a;
                while (*b2 && *b2 != ' ') b2++;
                pk = rd_strndup(g->t->a, a, (size_t)(b2 - a));
            }
            if (gd_value(g, n, pk, parts ? -1 : i, fl, depth + 1) < 0) return -1;
            i++;
            gws(g);
            if (g->p < g->n && g->b[g->p] == ',') g->p++;
            else if (g->p >= g->n || g->b[g->p] != ')') return -1;
        }
        if (parts && i != np) return -1;
        return 0;
    }
    /* a number */
    size_t s = g->p;
    if (c == '-' && g->p + 1 < g->n && g->b[g->p + 1] == 'i') {      /* -inf */
        while (g->p < g->n && (gident(g->b[g->p]) || g->b[g->p] == '-')) g->p++;
        return gd_text(g, parent, key, index, s, g->p, NULL) ? 0 : -1;
    }
    while (g->p < g->n && ((g->b[g->p] >= '0' && g->b[g->p] <= '9') || g->b[g->p] == '-' || g->b[g->p] == '+' || g->b[g->p] == '.' || g->b[g->p] == 'e' || g->b[g->p] == 'E')) g->p++;
    if (g->p == s) return -1;
    unode *n = un_new(g->t, parent, key, index, UN_INT);
    if (!n) return -1;
    n->off = s;
    n->end = g->p;
    n->enc = UE_TEXT;
    if (num_token((const char *)g->b + s, g->p - s, n) < 0) return -1;
    if (flt && n->kind == UN_INT) { n->kind = UN_FLOAT; n->is_signed = 0; n->unum = 0; n->inum = 0; }
    n->bit = 1;                                   /* a Godot number: written with every digit it is given */
    return 0;
}

/* does this file show it is Godot's: a "config_version" line, the engine's header comment, a Godot constructor or a
 * dictionary written as Godot does */
static int gd_mode(const uint8_t *d, size_t n) {
    static const char *const C[] = {"Vector2(", "Vector2i(", "Vector3(", "Vector3i(", "Vector4(", "Color(", "Rect2(", "Rect2i(", "Transform2D(", "Transform3D(", "Basis(", "Quaternion(", "Plane(", "AABB(",
                                    "PackedStringArray(", "PackedInt32Array(", "PackedInt64Array(", "PackedFloat32Array(", "PackedFloat64Array(", "PackedByteArray(", "PackedVector2Array(",
                                    "PackedVector3Array(", "PackedColorArray(", "ExtResource(", "SubResource(", "NodePath(", "Array[", "Dictionary[", "Object(", "Projection("};
    size_t m = n < 65536 ? n : 65536, i = 0;
    while (i < m) {
        size_t ls = i;
        while (i < m && d[i] != '\n') i++;
        size_t le = i++;
        while (ls < le && (d[ls] == ' ' || d[ls] == '\t')) ls++;
        if (le - ls >= 15 && !memcmp(d + ls, "config_version=", 15)) return 1;
        if (le - ls >= 28 && !memcmp(d + ls, "; Engine configuration file.", 28)) return 1;
        if (ls >= le || d[ls] == ';' || d[ls] == '#' || d[ls] == '[') continue;
        size_t q = ls;
        int inq = 0;
        while (q < le && (inq || d[q] != '=')) { if (d[q] == '"') inq = !inq; q++; }
        if (q >= le) continue;
        q++;
        while (q < le && (d[q] == ' ' || d[q] == '\t')) q++;
        if (q >= le) continue;
        if ((d[q] == '&' || d[q] == '^') && q + 1 < le && d[q + 1] == '"') return 1;
        for (size_t k = 0; k < sizeof C / sizeof C[0]; k++) if (le - q >= strlen(C[k]) && !memcmp(d + q, C[k], strlen(C[k]))) return 1;
        if (d[q] == '{' && q + 1 == le) {                           /* { then a line of "key": value */
            size_t a = le + 1;
            while (a < m && (d[a] == ' ' || d[a] == '\t' || d[a] == '\r' || d[a] == '\n')) a++;
            if (a < m && d[a] == '"') {
                size_t b = a + 1;
                while (b < m && d[b] != '"' && d[b] != '\n') { if (d[b] == '\\') b++; b++; }
                if (b + 1 < m && d[b] == '"' && d[b + 1] == ':') return 1;
            }
        }
    }
    return 0;
}

/* a "key=value" line in a Godot file at i: the value read as a Godot literal under sec; 1 done (i after it), 0 not one */
static int gd_line(utree *t, const uint8_t *d, size_t n, size_t *pi, unode *sec) {
    size_t i = *pi, le = i;
    while (le < n && d[le] != '\n') le++;
    size_t ls = i;
    while (ls < le && (d[ls] == ' ' || d[ls] == '\t')) ls++;
    if (ls >= le || d[ls] == ';' || d[ls] == '#' || d[ls] == '[' || d[ls] == '\r') return 0;
    size_t eq = ls;
    int inq = 0;
    while (eq < le && (inq || d[eq] != '=')) { if (d[eq] == '"') inq = !inq; else if (inq && d[eq] == '\\') eq++; eq++; }
    if (eq >= le || eq == ls) return 0;
    size_t a = ls, b = eq;
    while (b > a && (d[b - 1] == ' ' || d[b - 1] == '\t')) b--;
    if (b - a >= 2 && d[a] == '"' && d[b - 1] == '"') { a++; b--; }
    if (b <= a || b - a > 120) return 0;
    const char *key = rd_strndup(t->a, (const char *)d + a, b - a);
    if (!key) return 0;
    jkey_unique(t, sec, &key);
    uint32_t keep = sec->nkids;
    gp g = {t, d, n, eq + 1};
    size_t before = t->count;
    if (gd_value(&g, sec, key, -1, 0, 0) < 0 || t->truncated) {
        sec->nkids = keep;                         /* not a literal this reads: the line goes the plain way */
        t->count = before;
        return 0;
    }
    size_t e = g.p;
    while (e < n && d[e] != '\n') {
        if (d[e] == ';') { while (e < n && d[e] != '\n') e++; break; }
        if (d[e] != ' ' && d[e] != '\t' && d[e] != '\r') { sec->nkids = keep; t->count = before; return 0; }
        e++;
    }
    *pi = e < n ? e + 1 : e;
    return 1;
}

int uv_read_kv(utree *t, const uint8_t *d, size_t n) {
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) return -1;
    unode *sec = root;
    size_t i = 0;
    int gm = gd_mode(d, n);
    while (i < n) {
        if (gm && gd_line(t, d, n, &i, sec)) continue;
        size_t ls = i;
        while (i < n && d[i] != '\n') i++;
        size_t le = i;
        if (i < n) i++;
        size_t ks, ke, vs, ve;
        int issec;
        int r = kv_line(d, ls, le, &ks, &ke, &vs, &ve, &issec);
        if (!r) continue;
        const char *key = rd_strndup(t->a, (const char *)d + ks, ke - ks);
        if (!key) return -1;
        if (r == 1) {
            /* a section; a repeated one ([[item]]) gets a number */
            int seen = 0;
            for (uint32_t k = 0; k < root->nkids; k++) if (root->kids[k]->kind == UN_OBJ && root->kids[k]->key && !strcmp(root->kids[k]->key, key)) seen++;
            sec = un_new(t, root, seen ? rd_printf(t->a, "%s#%d", key, seen + 1) : key, -1, UN_OBJ);
            if (!sec) return t->truncated ? 0 : -1;
            sec->type = "section";
            continue;
        }
        jkey_unique(t, sec, &key);
        unode *v = un_new(t, sec, key, -1, UN_STR);
        if (!v) return t->truncated ? 0 : -1;
        text_value(t, v, d, vs, ve);
    }
    t->root = root;
    return root->nkids ? 0 : -1;
}

/* ---------------------------------------------------------------- XML / plist */
typedef struct { utree *t; const uint8_t *b; size_t n, p; int depth; } xp;

static void xws(xp *x) { while (x->p < x->n && (x->b[x->p] == ' ' || x->b[x->p] == '\n' || x->b[x->p] == '\r' || x->b[x->p] == '\t')) x->p++; }
static int xstarts(xp *x, const char *s) { size_t l = strlen(s); return x->p + l <= x->n && !memcmp(x->b + x->p, s, l); }
static void xskip_to(xp *x, const char *s) {
    size_t l = strlen(s);
    while (x->p + l <= x->n && memcmp(x->b + x->p, s, l)) x->p++;
    x->p = x->p + l <= x->n ? x->p + l : x->n;
}
static int namech(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':' || c >= 0x80; }

/* entities decoded, for display */
static const char *xdecode(utree *t, const uint8_t *s, size_t n) {
    char *o = rd_alloc(t->a, n + 1);
    if (!o) return "";
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '&') { o[w++] = (char)s[i]; continue; }
        size_t e = i + 1;
        while (e < n && e < i + 10 && s[e] != ';') e++;
        if (e >= n || s[e] != ';') { o[w++] = '&'; continue; }
        const char *ent = (const char *)s + i + 1;
        size_t el = e - i - 1;
        if (el == 2 && !memcmp(ent, "lt", 2)) o[w++] = '<';
        else if (el == 2 && !memcmp(ent, "gt", 2)) o[w++] = '>';
        else if (el == 3 && !memcmp(ent, "amp", 3)) o[w++] = '&';
        else if (el == 4 && !memcmp(ent, "quot", 4)) o[w++] = '"';
        else if (el == 4 && !memcmp(ent, "apos", 4)) o[w++] = '\'';
        else if (el > 1 && ent[0] == '#') {
            unsigned long u = ent[1] == 'x' ? strtoul(ent + 2, NULL, 16) : strtoul(ent + 1, NULL, 10);
            if (u < 0x80 && u) o[w++] = (char)u; else o[w++] = '?';
        } else { o[w++] = '&'; continue; }
        i = e;
    }
    o[w] = 0;
    return o;
}

static int xelement(xp *x, unode *parent, const char *pkey);

/* the children of an element up to its end tag; text spans recorded when there are no child elements */
static int xcontent(xp *x, unode *el, const char *tag) {
    size_t text_s = x->p, text_e = x->p;
    int kids = 0;
    for (;;) {
        if (x->p >= x->n) return -1;
        if (x->b[x->p] != '<') { x->p++; text_e = x->p; continue; }
        if (xstarts(x, "<!--")) { xskip_to(x, "-->"); continue; }
        if (xstarts(x, "<![CDATA[")) { xskip_to(x, "]]>"); text_e = x->p; continue; }
        if (xstarts(x, "</")) {
            x->p += 2;
            size_t s = x->p;
            while (x->p < x->n && namech(x->b[x->p])) x->p++;
            if (x->p - s != strlen(tag) || memcmp(x->b + s, tag, x->p - s)) return -1;
            xws(x);
            if (x->p >= x->n || x->b[x->p] != '>') return -1;
            x->p++;
            break;
        }
        kids++;
        if (xelement(x, el, el->key) < 0) return -1;
        if (x->t->truncated) return 0;
    }
    if (!kids) {
        /* text: trimmed */
        size_t a = text_s, b = text_e;
        while (a < b && (x->b[a] == ' ' || x->b[a] == '\n' || x->b[a] == '\r' || x->b[a] == '\t')) a++;
        while (b > a && (x->b[b - 1] == ' ' || x->b[b - 1] == '\n' || x->b[b - 1] == '\r' || x->b[b - 1] == '\t')) b--;
        if (b > a) {
            unode *target = el;
            if (el->nkids) {          /* attributes and text: the text is "Value" */
                target = un_new(x->t, el, "Value", -1, UN_STR);
                if (!target) return x->t->truncated ? 0 : -1;
            }
            int has_markup = 0;
            for (size_t i = a; i < b; i++) has_markup |= x->b[i] == '<' || x->b[i] == '&';
            if (has_markup) { target->kind = UN_STR; target->str = xdecode(x->t, x->b + a, b - a); target->off = a; target->end = b; target->readonly = 1; }
            else {
                text_value(x->t, target, x->b, a, b);
                if (target->kind == UN_STR && target->quoted) { target->kind = UN_STR; target->quoted = 0; target->str = rd_strndup(x->t->a, (const char *)x->b + a, b - a); }
            }
        }
    }
    /* repeated child tags: number them so each has its own path */
    for (uint32_t i = 0; i < el->nkids; i++) {
        unode *c = el->kids[i];
        if (!c->key || c->index >= 0 || (c->type && !strcmp(c->type, "attr"))) continue;
        int dup = 0;
        for (uint32_t k = 0; k < el->nkids && !dup; k++) dup = k != i && el->kids[k]->key && !strcmp(el->kids[k]->key, c->key) && !(el->kids[k]->type && !strcmp(el->kids[k]->type, "attr"));
        if (!dup) continue;
        int32_t ix = 0;
        for (uint32_t k = 0; k < el->nkids; k++) {
            unode *d = el->kids[k];
            if (d->key && !strcmp(d->key, c->key) && !(d->type && !strcmp(d->type, "attr"))) d->index = ix++;
        }
    }
    return 0;
}

static int xelement(xp *x, unode *parent, const char *pkey) {
    (void)pkey;
    if (++x->depth > 64) return -1;
    if (x->p >= x->n || x->b[x->p] != '<') return -1;
    x->p++;
    size_t s = x->p;
    while (x->p < x->n && namech(x->b[x->p])) x->p++;
    if (x->p == s) return -1;
    const char *tag = rd_strndup(x->t->a, (const char *)x->b + s, x->p - s);
    /* plist dictionaries: <key>Name</key><integer>5</integer> -> Name = 5 */
    const char *key = tag;
    int plist_value = parent && parent->type && !strcmp(parent->type, "dict");
    if (plist_value && parent->nkids && parent->kids[parent->nkids - 1]->type && !strcmp(parent->kids[parent->nkids - 1]->type, "plistkey")) {
        unode *k = parent->kids[parent->nkids - 1];
        key = k->str ? k->str : tag;
        parent->nkids--;                  /* the <key> element itself goes away */
    }
    unode *el = un_new(x->t, parent, key, -1, UN_OBJ);
    if (!el) return x->t->truncated ? 0 : -1;
    el->type = tag;
    el->off = s - 1;
    /* attributes */
    for (;;) {
        xws(x);
        if (x->p >= x->n) return -1;
        if (x->b[x->p] == '/' || x->b[x->p] == '>') break;
        size_t as = x->p;
        while (x->p < x->n && namech(x->b[x->p])) x->p++;
        if (x->p == as) return -1;
        const char *an = rd_strndup(x->t->a, (const char *)x->b + as, x->p - as);
        xws(x);
        if (x->p >= x->n || x->b[x->p] != '=') return -1;
        x->p++;
        xws(x);
        if (x->p >= x->n || (x->b[x->p] != '"' && x->b[x->p] != '\'')) return -1;
        uint8_t q = x->b[x->p++];
        size_t vs = x->p;
        while (x->p < x->n && x->b[x->p] != q) x->p++;
        if (x->p >= x->n) return -1;
        size_t ve = x->p++;
        if (!strncmp(an, "xmlns", 5)) continue;
        unode *a = un_new(x->t, el, an, -1, UN_STR);
        if (!a) return x->t->truncated ? 0 : -1;
        a->type = "attr";
        int markup = 0;
        for (size_t i = vs; i < ve; i++) markup |= x->b[i] == '&' || x->b[i] == '<';
        if (markup || ve == vs) { a->str = xdecode(x->t, x->b + vs, ve - vs); a->off = vs; a->end = ve; a->readonly = markup; a->enc = markup ? UE_NONE : UE_TEXT; }
        else text_value(x->t, a, x->b, vs, ve);
    }
    if (x->b[x->p] == '/') {
        x->p++;
        if (x->p >= x->n || x->b[x->p] != '>') return -1;
        x->p++;
        if (!strcmp(tag, "true") || !strcmp(tag, "false")) {           /* a plist boolean: shown */
            el->kind = UN_BOOL; el->num = tag[0] == 't'; el->readonly = 1;
        }
        el->end = x->p;
        x->depth--;
        return 0;
    }
    x->p++;
    size_t content_s = x->p;
    if (!strcmp(tag, "dict")) el->type = "dict";
    if (!strcmp(tag, "array") && parent && parent->type && (!strcmp(parent->type, "dict") || !strcmp(parent->type, "plistarray")))
        el->type = "plistarray";
    if (xcontent(x, el, tag) < 0) return -1;
    if (el->kind == UN_OBJ || el->kind == UN_ARR) el->end = x->p;
    if (!strcmp(tag, "key") && parent && parent->type && !strcmp(parent->type, "dict")) {
        /* the name of the next value */
        size_t e = x->p;
        while (e > content_s && x->b[e - 1] != '<') e--;
        el->type = "plistkey";
        el->str = e > content_s ? xdecode(x->t, x->b + content_s, e - 1 - content_s) : "";
    }
    if (el->type && !strcmp(el->type, "plistarray")) {
        el->kind = UN_ARR;
        for (uint32_t i = 0; i < el->nkids; i++) el->kids[i]->index = (int32_t)i;
    }
    x->depth--;
    return 0;
}

int uv_looks_xml(const uint8_t *d, size_t n) {
    size_t p = 0;
    if (n >= 3 && d[0] == 0xef && d[1] == 0xbb && d[2] == 0xbf) p = 3;
    while (p < n && (d[p] == ' ' || d[p] == '\n' || d[p] == '\r' || d[p] == '\t')) p++;
    return p + 1 < n && d[p] == '<' && (d[p + 1] == '?' || d[p + 1] == '!' || namech(d[p + 1]));
}

int uv_read_xml(utree *t, const uint8_t *d, size_t n) {
    xp x = {t, d, n, 0, 0};
    if (n >= 3 && d[0] == 0xef && d[1] == 0xbb && d[2] == 0xbf) x.p = 3;
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) return -1;
    for (;;) {
        xws(&x);
        if (x.p >= n) break;
        if (xstarts(&x, "<?")) { xskip_to(&x, "?>"); continue; }
        if (xstarts(&x, "<!--")) { xskip_to(&x, "-->"); continue; }
        if (xstarts(&x, "<!")) { xskip_to(&x, ">"); continue; }
        if (d[x.p] != '<') return -1;
        if (xelement(&x, root, NULL) < 0) return -1;
        if (t->truncated) break;
    }
    if (!root->nkids) return -1;
    t->root = root;
    return 0;
}
