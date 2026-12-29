/* Unreal Engine GVAS property tree read / write.
 *
 * Port of GVASParser / GVASNode.serialized / gvasFString from 0xFlan/ps5-save-editor
 * (Sources/PS5SaveEditorCore/ReadyOrNotSave.swift). See gvas.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gvas.h"

typedef struct {
    rd_arena *a;
    const uint8_t *b;
    size_t n, pos;
    int64_t base;
} gp;

static const char *const raw_struct_types[] = {
    "DateTime", "Guid", "Timespan", "Vector", "Vector2D", "Rotator", "Quat",
    "LinearColor", "Color", "IntPoint", "Box", "Box2D", "GameplayTag", NULL
};

static int is_raw_struct(const char *t) {
    for (int i = 0; raw_struct_types[i]; i++) if (!strcmp(raw_struct_types[i], t)) return 1;
    return 0;
}

/* ---- UTF helpers ---- */
static int utf8_valid(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        size_t len; uint32_t cp;
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
        else return 0;
        if (i + len > n) return 0;
        for (size_t k = 1; k < len; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp < 0xE000))
            return 0;
        i += len;
    }
    return 1;
}

/* UTF-16LE units -> UTF-8; NULL (→ "") on unpaired surrogates, like Foundation. */
static char *utf16_to_utf8(rd_arena *a, const uint8_t *p, size_t units) {
    char *out = rd_alloc(a, units * 3 + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < units; i++) {
        uint32_t u = (uint32_t)p[2 * i] | ((uint32_t)p[2 * i + 1] << 8);
        if (u >= 0xD800 && u < 0xDC00) {
            if (i + 1 >= units) return rd_strdup(a, "");
            uint32_t lo = (uint32_t)p[2 * i + 2] | ((uint32_t)p[2 * i + 3] << 8);
            if (lo < 0xDC00 || lo >= 0xE000) return rd_strdup(a, "");
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            i++;
        } else if (u >= 0xDC00 && u < 0xE000) {
            return rd_strdup(a, "");
        }
        if (u < 0x80) out[w++] = (char)u;
        else if (u < 0x800) { out[w++] = (char)(0xC0 | (u >> 6)); out[w++] = (char)(0x80 | (u & 0x3F)); }
        else if (u < 0x10000) {
            out[w++] = (char)(0xE0 | (u >> 12)); out[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); out[w++] = (char)(0x80 | (u & 0x3F));
        } else {
            out[w++] = (char)(0xF0 | (u >> 18)); out[w++] = (char)(0x80 | ((u >> 12) & 0x3F));
            out[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); out[w++] = (char)(0x80 | (u & 0x3F));
        }
    }
    out[w] = 0;
    return out;
}

/* ---- reader ---- */
static int rd_u8(gp *p, uint8_t *v) { if (p->pos + 1 > p->n) return -1; *v = p->b[p->pos++]; return 0; }
static int rd_i32(gp *p, int32_t *v) { if (p->pos + 4 > p->n) return -1; *v = (int32_t)rd_le32(p->b + p->pos); p->pos += 4; return 0; }
static int rd_i64(gp *p, int64_t *v) { if (p->pos + 8 > p->n) return -1; *v = (int64_t)rd_le64(p->b + p->pos); p->pos += 8; return 0; }
static int rd_bytes(gp *p, size_t cnt, const uint8_t **out) {
    if (p->pos > p->n || cnt > p->n - p->pos) return -1;
    *out = p->b + p->pos;
    p->pos += cnt;
    return 0;
}

static int rd_fstring(gp *p, gv_str *out) {
    size_t start = p->pos;
    int32_t count;
    if (rd_i32(p, &count) < 0) return -1;
    const char *s;
    if (count == 0) {
        s = "";
    } else if (count > 0) {
        if ((size_t)count > p->n - p->pos) return -1;
        const uint8_t *raw = p->b + p->pos;
        size_t len = (size_t)count;
        p->pos += len;
        while (len && raw[len - 1] == 0) len--;
        s = utf8_valid(raw, len) ? rd_strndup(p->a, (const char *)raw, len) : "";
    } else {
        size_t units = (size_t)(-(int64_t)count);
        if (units > (p->n - p->pos) / 2) return -1;
        const uint8_t *raw = p->b + p->pos;
        p->pos += units * 2;
        char *t = utf16_to_utf8(p->a, raw, units);
        if (!t) return -1;
        size_t l = strlen(t);  /* trailing NULs end the C string already */
        (void)l;
        s = t;
    }
    if (!s) return -1;
    out->s = s;
    out->raw = p->b + start;
    out->raw_len = (uint32_t)(p->pos - start);
    return 0;
}

static int parse_props(gp *p, int64_t end, gv_node ***nodes, size_t *n_nodes, size_t *term_s, size_t *term_e);

static void val_init(gv_value *v, gv_kind k) { memset(v, 0, sizeof(*v)); v->k = k; v->off = -1; }

static int parse_array(gp *p, const char *inner, size_t end, gv_value *out) {
    int32_t count;
    if (!strcmp(inner, "ByteProperty")) {
        if (rd_i32(p, &count) < 0) return -1;
        if (count < 0 || (size_t)count > end - p->pos) return -1;
        val_init(out, GVK_BYTES);
        out->off = p->base + (int64_t)p->pos;
        if (rd_bytes(p, (size_t)count, &out->data) < 0) return -1;
        out->len = (size_t)count;
        return p->pos == end ? 0 : -1;
    }
    if (rd_i32(p, &count) < 0) return -1;
    if (count < 0 || p->pos > end || (size_t)count > end - p->pos) return -1;
    val_init(out, GVK_ARRAY);
    out->inner.s = inner;
    out->n_elems = (size_t)count;
    out->elems = rd_alloc(p->a, (size_t)(count ? count : 1) * sizeof(gv_value));
    if (!out->elems) return -1;
    if (!strcmp(inner, "StructProperty")) {
        if (count > 0) {
            gv_inner_tag *it = rd_alloc(p->a, sizeof(*it));
            const uint8_t *g;
            uint8_t hg;
            if (!it || rd_fstring(p, &it->name) < 0 || rd_fstring(p, &it->type) < 0 || rd_i64(p, &it->declared) < 0 ||
                rd_fstring(p, &it->struct_type) < 0 || rd_bytes(p, 16, &g) < 0)
                return -1;
            memcpy(it->guid, g, 16);
            if (rd_u8(p, &hg) < 0) return -1;
            if (hg) {
                if (rd_bytes(p, 16, &g) < 0) return -1;
                it->has_pguid = 1;
                memcpy(it->pguid, g, 16);
            }
            out->itag = it;
            size_t el_start = p->pos;
            int raw_mode = is_raw_struct(it->struct_type.s);
            if (!raw_mode) {
                for (int32_t i = 0; i < count; i++) {
                    gv_value *e = &out->elems[i];
                    val_init(e, GVK_STRUCT);
                    if (parse_props(p, -1, &e->nodes, &e->n_nodes, NULL, NULL) < 0) { raw_mode = 2; break; }
                }
                if (raw_mode == 2) p->pos = el_start;
            }
            if (raw_mode) {
                if (p->pos > end) return -1;
                size_t remaining = end - p->pos;
                if (remaining % (size_t)count) return -1;
                size_t esz = remaining / (size_t)count;
                for (int32_t i = 0; i < count; i++) {
                    gv_value *e = &out->elems[i];
                    val_init(e, GVK_RAW);
                    if (rd_bytes(p, esz, &e->data) < 0) return -1;
                    e->len = esz;
                }
            }
        }
        return p->pos == end ? 0 : -1;
    }
    for (int32_t i = 0; i < count; i++) {
        gv_value *e = &out->elems[i];
        int64_t at = p->base + (int64_t)p->pos;
        if (!strcmp(inner, "IntProperty")) { val_init(e, GVK_INT); if (rd_i32(p, &e->i32) < 0) return -1; }
        else if (!strcmp(inner, "Int64Property")) { val_init(e, GVK_INT64); if (rd_i64(p, &e->i64) < 0) return -1; }
        else if (!strcmp(inner, "FloatProperty")) {
            int32_t b; val_init(e, GVK_FLOAT);
            if (rd_i32(p, &b) < 0) return -1;
            memcpy(&e->f, &b, 4);
        } else if (!strcmp(inner, "DoubleProperty")) {
            int64_t b; val_init(e, GVK_DOUBLE);
            if (rd_i64(p, &b) < 0) return -1;
            memcpy(&e->d, &b, 8);
        } else if (!strcmp(inner, "BoolProperty")) {
            uint8_t b; val_init(e, GVK_BOOL);
            if (rd_u8(p, &b) < 0) return -1;
            e->b = b != 0;
        } else if (!strcmp(inner, "NameProperty") || !strcmp(inner, "StrProperty") ||
                   !strcmp(inner, "ObjectProperty") || !strcmp(inner, "EnumProperty")) {
            val_init(e, GVK_STRING);
            if (rd_fstring(p, &e->s) < 0) return -1;
        } else {
            return -1;
        }
        e->off = at;
    }
    return p->pos == end ? 0 : -1;
}

static int parse_map_key(gp *p, const char *type, gv_value *v) {
    if (!strcmp(type, "StrProperty") || !strcmp(type, "NameProperty") || !strcmp(type, "EnumProperty") ||
        !strcmp(type, "ObjectProperty")) {
        val_init(v, GVK_STRING);
        return rd_fstring(p, &v->s);
    }
    if (!strcmp(type, "SoftObjectProperty")) {
        val_init(v, GVK_SOFTOBJ);
        if (rd_fstring(p, &v->s) < 0 || rd_fstring(p, &v->s2) < 0 || rd_fstring(p, &v->s3) < 0) return -1;
        return 0;
    }
    v->off = p->base + (int64_t)p->pos;
    if (!strcmp(type, "IntProperty")) { val_init(v, GVK_INT); v->off = p->base + (int64_t)p->pos; return rd_i32(p, &v->i32); }
    if (!strcmp(type, "Int64Property")) { val_init(v, GVK_INT64); v->off = p->base + (int64_t)p->pos; return rd_i64(p, &v->i64); }
    return -1;
}

static int parse_map_value(gp *p, const char *type, gv_value *v) {
    int64_t at = p->base + (int64_t)p->pos;
    if (!strcmp(type, "StructProperty")) {
        val_init(v, GVK_STRUCT);
        return parse_props(p, -1, &v->nodes, &v->n_nodes, NULL, NULL);
    }
    if (!strcmp(type, "IntProperty")) { val_init(v, GVK_INT); v->off = at; return rd_i32(p, &v->i32); }
    if (!strcmp(type, "Int64Property")) { val_init(v, GVK_INT64); v->off = at; return rd_i64(p, &v->i64); }
    if (!strcmp(type, "FloatProperty")) {
        int32_t b; val_init(v, GVK_FLOAT); v->off = at;
        if (rd_i32(p, &b) < 0) return -1;
        memcpy(&v->f, &b, 4);
        return 0;
    }
    if (!strcmp(type, "DoubleProperty")) {
        int64_t b; val_init(v, GVK_DOUBLE); v->off = at;
        if (rd_i64(p, &b) < 0) return -1;
        memcpy(&v->d, &b, 8);
        return 0;
    }
    if (!strcmp(type, "BoolProperty")) {
        uint8_t b; val_init(v, GVK_BOOL); v->off = at;
        if (rd_u8(p, &b) < 0) return -1;
        v->b = b != 0;
        return 0;
    }
    if (!strcmp(type, "StrProperty") || !strcmp(type, "NameProperty") || !strcmp(type, "EnumProperty") ||
        !strcmp(type, "ObjectProperty")) {
        val_init(v, GVK_STRING);
        return rd_fstring(p, &v->s);
    }
    if (!strcmp(type, "SoftObjectProperty")) {
        val_init(v, GVK_SOFTOBJ);
        if (rd_fstring(p, &v->s) < 0 || rd_fstring(p, &v->s2) < 0 || rd_fstring(p, &v->s3) < 0) return -1;
        return 0;
    }
    if (!strcmp(type, "ByteProperty")) { val_init(v, GVK_BYTE); v->off = at; return rd_u8(p, &v->byte); }
    return -1;
}

static int parse_map(gp *p, const char *kt, const char *vt, size_t end, gv_value *out) {
    int32_t ktr, count;
    if (rd_i32(p, &ktr) < 0 || rd_i32(p, &count) < 0) return -1;
    if (count < 0 || p->pos > end || (size_t)count > end - p->pos) return -1;
    val_init(out, GVK_MAP);
    out->keys_to_remove = ktr;
    out->n_elems = (size_t)count;
    out->keys = rd_alloc(p->a, (size_t)(count ? count : 1) * sizeof(gv_value));
    out->elems = rd_alloc(p->a, (size_t)(count ? count : 1) * sizeof(gv_value));
    if (!out->keys || !out->elems) return -1;
    for (int32_t i = 0; i < count; i++) {
        if (parse_map_key(p, kt, &out->keys[i]) < 0) return -1;
        if (parse_map_value(p, vt, &out->elems[i]) < 0) return -1;
    }
    return p->pos == end ? 0 : -1;
}

static int parse_set_elem(gp *p, const char *inner, gv_value *v) {
    int64_t at = p->base + (int64_t)p->pos;
    if (!strcmp(inner, "NameProperty") || !strcmp(inner, "StrProperty") || !strcmp(inner, "EnumProperty")) {
        val_init(v, GVK_STRING);
        return rd_fstring(p, &v->s);
    }
    if (!strcmp(inner, "IntProperty")) { val_init(v, GVK_INT); v->off = at; return rd_i32(p, &v->i32); }
    if (!strcmp(inner, "Int64Property")) { val_init(v, GVK_INT64); v->off = at; return rd_i64(p, &v->i64); }
    if (!strcmp(inner, "FloatProperty")) {
        int32_t b; val_init(v, GVK_FLOAT); v->off = at;
        if (rd_i32(p, &b) < 0) return -1;
        memcpy(&v->f, &b, 4);
        return 0;
    }
    if (!strcmp(inner, "BoolProperty")) {
        uint8_t b; val_init(v, GVK_BOOL); v->off = at;
        if (rd_u8(p, &b) < 0) return -1;
        v->b = b != 0;
        return 0;
    }
    return -1;
}

static int parse_set(gp *p, const char *inner, size_t end, gv_value *out) {
    int32_t ktr, count;
    if (rd_i32(p, &ktr) < 0 || rd_i32(p, &count) < 0) return -1;
    if (count < 0 || p->pos > end || (size_t)count > end - p->pos) return -1;
    val_init(out, GVK_SET);
    out->keys_to_remove = ktr;
    out->n_elems = (size_t)count;
    out->elems = rd_alloc(p->a, (size_t)(count ? count : 1) * sizeof(gv_value));
    if (!out->elems) return -1;
    for (int32_t i = 0; i < count; i++) if (parse_set_elem(p, inner, &out->elems[i]) < 0) return -1;
    return p->pos == end ? 0 : -1;
}

static int raw_rest(gp *p, size_t start, size_t end, gv_value *v) {
    p->pos = start;
    val_init(v, GVK_RAW);
    if (end < start || rd_bytes(p, end - start, &v->data) < 0) return -1;
    v->len = end - start;
    return 0;
}

static int parse_value(gp *p, gv_node *nd, size_t end) {
    const char *type = nd->type.s;
    gv_value *v = &nd->v;
    int64_t at = p->base + (int64_t)p->pos;
    if (!strcmp(type, "BoolProperty")) { val_init(v, GVK_BOOL); v->b = nd->tbool; v->off = nd->tbool_off; return 0; }
    if (!strcmp(type, "StructProperty")) {
        size_t start = p->pos;
        if (is_raw_struct(nd->t1.s)) return raw_rest(p, start, end, v);
        val_init(v, GVK_STRUCT);
        if (parse_props(p, (int64_t)end, &v->nodes, &v->n_nodes, NULL, NULL) == 0 && p->pos == end) return 0;
        return raw_rest(p, start, end, v);
    }
    if (!strcmp(type, "ArrayProperty")) {
        size_t start = p->pos;
        if (parse_array(p, nd->t1.s, end, v) == 0) return 0;
        return raw_rest(p, start, end, v);
    }
    if (!strcmp(type, "EnumProperty")) { val_init(v, GVK_ENUM); return rd_fstring(p, &v->s); }
    if (!strcmp(type, "ByteProperty")) {
        if (!nd->t1.s[0]) { val_init(v, GVK_BYTE); v->off = at; return rd_u8(p, &v->byte); }
        val_init(v, GVK_STRING);
        return rd_fstring(p, &v->s);
    }
    if (!strcmp(type, "MapProperty")) {
        size_t start = p->pos;
        if (parse_map(p, nd->t1.s, nd->t2.s, end, v) == 0) return 0;
        return raw_rest(p, start, end, v);
    }
    if (!strcmp(type, "SetProperty")) {
        size_t start = p->pos;
        if (parse_set(p, nd->t1.s, end, v) == 0) return 0;
        return raw_rest(p, start, end, v);
    }
    if (!strcmp(type, "StrProperty") || !strcmp(type, "NameProperty") || !strcmp(type, "ObjectProperty") ||
        !strcmp(type, "SoftObjectProperty")) {
        val_init(v, GVK_STRING);
        return rd_fstring(p, &v->s);
    }
    if (!strcmp(type, "IntProperty")) { val_init(v, GVK_INT); v->off = at; return rd_i32(p, &v->i32); }
    if (!strcmp(type, "Int64Property")) { val_init(v, GVK_INT64); v->off = at; return rd_i64(p, &v->i64); }
    if (!strcmp(type, "FloatProperty")) {
        int32_t b; val_init(v, GVK_FLOAT); v->off = at;
        if (rd_i32(p, &b) < 0) return -1;
        memcpy(&v->f, &b, 4);
        return 0;
    }
    if (!strcmp(type, "DoubleProperty")) {
        int64_t b; val_init(v, GVK_DOUBLE); v->off = at;
        if (rd_i64(p, &b) < 0) return -1;
        memcpy(&v->d, &b, 8);
        return 0;
    }
    return raw_rest(p, p->pos, end, v);
}

/* end < 0: read until a "None" / empty name (terminator span returned). */
static int parse_props(gp *p, int64_t end, gv_node ***nodes, size_t *n_nodes, size_t *term_s, size_t *term_e) {
    rd_vec list = {0};
    for (;;) {
        if (end >= 0 && (int64_t)p->pos >= end) {
            if (term_s) *term_s = *term_e = p->pos;
            break;
        }
        if (p->pos + 4 > p->n) return -1;
        size_t tstart = p->pos;
        gv_str name;
        if (rd_fstring(p, &name) < 0) return -1;
        if (!strcmp(name.s, "None") || !name.s[0]) {
            if (term_s) { *term_s = tstart; *term_e = p->pos; }
            break;
        }
        gv_node *nd = rd_alloc(p->a, sizeof(*nd));
        if (!nd) return -1;
        nd->name = name;
        int64_t size;
        if (rd_fstring(p, &nd->type) < 0 || rd_i64(p, &size) < 0 || size < 0) return -1;
        const char *type = nd->type.s;
        const uint8_t *g;
        uint8_t u;
        if (!strcmp(type, "BoolProperty")) {
            nd->tbool_off = p->base + (int64_t)p->pos;
            if (rd_u8(p, &u) < 0) return -1;
            nd->tk = GT_BOOL; nd->tbool = u != 0;
        } else if (!strcmp(type, "StructProperty")) {
            nd->tk = GT_STRUCT;
            if (rd_fstring(p, &nd->t1) < 0 || rd_bytes(p, 16, &g) < 0) return -1;
            memcpy(nd->tguid, g, 16);
        } else if (!strcmp(type, "ArrayProperty")) {
            nd->tk = GT_ARRAY;
            if (rd_fstring(p, &nd->t1) < 0) return -1;
        } else if (!strcmp(type, "EnumProperty")) {
            nd->tk = GT_ENUM;
            if (rd_fstring(p, &nd->t1) < 0) return -1;
        } else if (!strcmp(type, "ByteProperty")) {
            nd->tk = GT_BYTE;
            if (rd_fstring(p, &nd->t1) < 0) return -1;
        } else if (!strcmp(type, "MapProperty")) {
            nd->tk = GT_MAP;
            if (rd_fstring(p, &nd->t1) < 0 || rd_fstring(p, &nd->t2) < 0) return -1;
        } else if (!strcmp(type, "SetProperty")) {
            nd->tk = GT_SET;
            if (rd_fstring(p, &nd->t1) < 0) return -1;
        } else {
            nd->tk = GT_NONE;
        }
        if (rd_u8(p, &u) < 0) return -1;
        if (u) {
            if (rd_bytes(p, 16, &g) < 0) return -1;
            nd->has_pguid = 1;
            memcpy(nd->pguid, g, 16);
        }
        size_t body = p->pos;
        if ((uint64_t)size > p->n - body) return -1;
        size_t body_end = body + (size_t)size;
        if (parse_value(p, nd, body_end) < 0 || p->pos != body_end) return -1;
        if (rd_vec_push(p->a, &list, nd) < 0) return -1;
    }
    *nodes = (gv_node **)list.v;
    *n_nodes = list.n;
    return 0;
}

int gv_parse_file(rd_arena *a, const uint8_t *data, size_t len, gv_file *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    if (len < 42) return rd_fail(err, err_sz, "gvas_layout: GVAS file is too short");
    if (memcmp(data, "GVAS", 4)) return rd_fail(err, err_sz, "gvas_layout: GVAS header is missing");
    gp p = {a, data, len, 38, 0};
    int32_t fmt, cc;
    if (rd_i32(&p, &fmt) < 0 || rd_i32(&p, &cc) < 0) return rd_fail(err, err_sz, "gvas_layout: GVAS file ended early");
    if (cc < 0 || (size_t)cc > (len - p.pos) / 20) return rd_fail(err, err_sz, "gvas_layout: GVAS custom version table is invalid");
    p.pos += (size_t)cc * 20;
    if (rd_fstring(&p, &out->class_name) < 0) return rd_fail(err, err_sz, "gvas_layout: GVAS class name is invalid");
    out->header = data;
    out->header_len = p.pos;
    size_t ts = 0, te = 0;
    if (parse_props(&p, -1, &out->props, &out->n_props, &ts, &te) < 0)
        return rd_fail(err, err_sz, "gvas_layout: GVAS property list is invalid");
    out->term = data + ts;
    out->term_len = te - ts;
    out->trailer = data + p.pos;
    out->trailer_len = len - p.pos;
    return 0;
}

int gv_parse_list(rd_arena *a, const uint8_t *data, size_t len, int64_t base,
                  gv_node ***nodes, size_t *n_nodes, const uint8_t **trailer, size_t *trailer_len) {
    gp p = {a, data, len, 0, base};
    size_t ts, te;
    if (parse_props(&p, -1, nodes, n_nodes, &ts, &te) < 0) return -1;
    *trailer = data + p.pos;
    *trailer_len = len - p.pos;
    return 0;
}

/* ---- writer ---- */
static int put_le32(gj_buf *o, uint32_t v) { uint8_t b[4]; rd_put32(b, v); return gj_buf_put(o, b, 4); }
static int put_le64(gj_buf *o, uint64_t v) { uint8_t b[8]; rd_put64(b, v); return gj_buf_put(o, b, 8); }
static int put_u8(gj_buf *o, uint8_t v) { return gj_buf_put(o, &v, 1); }

int gv_write_fstring(gj_buf *o, const char *s) {
    size_t n = strlen(s);
    if (!n) return put_le32(o, 0);
    int ascii = 1;
    for (size_t i = 0; i < n; i++) if ((uint8_t)s[i] >= 0x80) { ascii = 0; break; }
    if (ascii) {
        if (put_le32(o, (uint32_t)(n + 1)) < 0 || gj_buf_put(o, s, n) < 0) return -1;
        return put_u8(o, 0);
    }
    /* UTF-8 -> UTF-16LE (+ NUL), negative unit count */
    size_t cap = n * 2 + 2, w = 0;
    uint8_t *u = malloc(cap * 2);
    if (!u) return -1;
    for (size_t i = 0; i < n;) {
        uint8_t c = (uint8_t)s[i];
        uint32_t cp;
        size_t l;
        if (c < 0x80) { cp = c; l = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < n) { cp = ((uint32_t)(c & 0x1F) << 6) | (s[i + 1] & 0x3F); l = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < n) { cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); l = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[i + 1] & 0x3F) << 12) | ((uint32_t)(s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            l = 4;
        } else { cp = 0xFFFD; l = 1; }
        i += l;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            uint32_t hi = 0xD800 + (cp >> 10), lo = 0xDC00 + (cp & 0x3FF);
            u[2 * w] = (uint8_t)hi; u[2 * w + 1] = (uint8_t)(hi >> 8); w++;
            u[2 * w] = (uint8_t)lo; u[2 * w + 1] = (uint8_t)(lo >> 8); w++;
        } else {
            u[2 * w] = (uint8_t)cp; u[2 * w + 1] = (uint8_t)(cp >> 8); w++;
        }
    }
    u[2 * w] = 0; u[2 * w + 1] = 0; w++;
    int r = put_le32(o, (uint32_t)(-(int32_t)w));
    if (r == 0) r = gj_buf_put(o, u, w * 2);
    free(u);
    return r;
}

int gv_write_str(gj_buf *o, const gv_str *s) {
    if (s->raw) return gj_buf_put(o, s->raw, s->raw_len);
    return gv_write_fstring(o, s->s ? s->s : "");
}

static int write_props_none(gv_node *const *nodes, size_t n, gj_buf *o) {
    for (size_t i = 0; i < n; i++) if (gv_write_node(nodes[i], o) < 0) return -1;
    return gv_write_fstring(o, "None");
}

static int is_str_type(const char *t, int with_object, int with_enum) {
    return !strcmp(t, "StrProperty") || !strcmp(t, "NameProperty") || (with_enum && !strcmp(t, "EnumProperty")) ||
           (with_object && !strcmp(t, "ObjectProperty"));
}

static int write_f32(gj_buf *o, float f) { uint32_t b; memcpy(&b, &f, 4); return put_le32(o, b); }
static int write_f64(gj_buf *o, double d) { uint64_t b; memcpy(&b, &d, 8); return put_le64(o, b); }

static int write_array_elem(gj_buf *o, const gv_value *e, const char *inner) {
    if (!strcmp(inner, "IntProperty")) return e->k == GVK_INT ? put_le32(o, (uint32_t)e->i32) : -1;
    if (!strcmp(inner, "Int64Property")) return e->k == GVK_INT64 ? put_le64(o, (uint64_t)e->i64) : -1;
    if (!strcmp(inner, "FloatProperty")) return e->k == GVK_FLOAT ? write_f32(o, e->f) : -1;
    if (!strcmp(inner, "DoubleProperty")) return e->k == GVK_DOUBLE ? write_f64(o, e->d) : -1;
    if (!strcmp(inner, "BoolProperty")) return e->k == GVK_BOOL ? put_u8(o, e->b ? 1 : 0) : -1;
    if (is_str_type(inner, 1, 1)) return (e->k == GVK_STRING || e->k == GVK_ENUM) ? gv_write_str(o, &e->s) : -1;
    if (e->k == GVK_RAW) return gj_buf_put(o, e->data, e->len);
    return -1;
}

static int write_map_key(gj_buf *o, const gv_value *v, const char *type) {
    if (is_str_type(type, 1, 1)) return (v->k == GVK_STRING || v->k == GVK_ENUM) ? gv_write_str(o, &v->s) : -1;
    if (!strcmp(type, "SoftObjectProperty")) {
        if (v->k != GVK_SOFTOBJ) return -1;
        if (gv_write_str(o, &v->s) < 0 || gv_write_str(o, &v->s2) < 0) return -1;
        return gv_write_str(o, &v->s3);
    }
    if (!strcmp(type, "IntProperty")) return v->k == GVK_INT ? put_le32(o, (uint32_t)v->i32) : -1;
    if (!strcmp(type, "Int64Property")) return v->k == GVK_INT64 ? put_le64(o, (uint64_t)v->i64) : -1;
    return -1;
}

static int write_map_value(gj_buf *o, const gv_value *v, const char *type) {
    if (!strcmp(type, "StructProperty")) {
        if (v->k == GVK_STRUCT) return write_props_none(v->nodes, v->n_nodes, o);
        if (v->k == GVK_RAW) return gj_buf_put(o, v->data, v->len);
        return -1;
    }
    if (!strcmp(type, "IntProperty")) return v->k == GVK_INT ? put_le32(o, (uint32_t)v->i32) : -1;
    if (!strcmp(type, "Int64Property")) return v->k == GVK_INT64 ? put_le64(o, (uint64_t)v->i64) : -1;
    if (!strcmp(type, "FloatProperty")) return v->k == GVK_FLOAT ? write_f32(o, v->f) : -1;
    if (!strcmp(type, "DoubleProperty")) return v->k == GVK_DOUBLE ? write_f64(o, v->d) : -1;
    if (!strcmp(type, "BoolProperty")) return v->k == GVK_BOOL ? put_u8(o, v->b ? 1 : 0) : -1;
    if (is_str_type(type, 1, 1)) return (v->k == GVK_STRING || v->k == GVK_ENUM) ? gv_write_str(o, &v->s) : -1;
    if (!strcmp(type, "SoftObjectProperty")) {
        if (v->k != GVK_SOFTOBJ) return -1;
        if (gv_write_str(o, &v->s) < 0 || gv_write_str(o, &v->s2) < 0) return -1;
        return gv_write_str(o, &v->s3);
    }
    if (!strcmp(type, "ByteProperty")) return v->k == GVK_BYTE ? put_u8(o, v->byte) : -1;
    return -1;
}

static int write_set_elem(gj_buf *o, const gv_value *v, const char *inner) {
    if (is_str_type(inner, 0, 1)) return (v->k == GVK_STRING || v->k == GVK_ENUM) ? gv_write_str(o, &v->s) : -1;
    if (!strcmp(inner, "IntProperty")) return v->k == GVK_INT ? put_le32(o, (uint32_t)v->i32) : -1;
    if (!strcmp(inner, "Int64Property")) return v->k == GVK_INT64 ? put_le64(o, (uint64_t)v->i64) : -1;
    if (!strcmp(inner, "FloatProperty")) return v->k == GVK_FLOAT ? write_f32(o, v->f) : -1;
    if (!strcmp(inner, "BoolProperty")) return v->k == GVK_BOOL ? put_u8(o, v->b ? 1 : 0) : -1;
    return -1;
}

static int write_body(const gv_node *nd, gj_buf *tag, gj_buf *o, int64_t *size) {
    const char *type = nd->type.s;
    const gv_value *v = &nd->v;
    size_t start = o->len;
    *size = -1;
    if (!strcmp(type, "BoolProperty")) {
        if (nd->tk != GT_BOOL) return -1;
        if (put_u8(tag, nd->tbool ? 1 : 0) < 0) return -1;
        *size = 0;
        return 0;
    }
    if (!strcmp(type, "StructProperty")) {
        if (nd->tk != GT_STRUCT) return -1;
        if (gv_write_str(tag, &nd->t1) < 0 || gj_buf_put(tag, nd->tguid, 16) < 0) return -1;
        if (v->k == GVK_STRUCT) { if (write_props_none(v->nodes, v->n_nodes, o) < 0) return -1; }
        else if (v->k == GVK_RAW) { if (gj_buf_put(o, v->data, v->len) < 0) return -1; }
        else return -1;
    } else if (!strcmp(type, "ArrayProperty")) {
        if (nd->tk != GT_ARRAY) return -1;
        if (gv_write_str(tag, &nd->t1) < 0) return -1;
        const char *inner = nd->t1.s;
        if (v->k == GVK_RAW) {
            if (gj_buf_put(o, v->data, v->len) < 0) return -1;
        } else if (!strcmp(inner, "ByteProperty")) {
            if (v->k != GVK_BYTES) return -1;
            if (put_le32(o, (uint32_t)v->len) < 0 || gj_buf_put(o, v->data, v->len) < 0) return -1;
        } else {
            if (v->k != GVK_ARRAY) return -1;
            if (put_le32(o, (uint32_t)v->n_elems) < 0) return -1;
            if (!strcmp(inner, "StructProperty")) {
                if (v->n_elems) {
                    if (!v->itag) return -1;
                    gj_buf el;
                    gj_buf_init(&el);
                    for (size_t i = 0; i < v->n_elems; i++) {
                        const gv_value *e = &v->elems[i];
                        int r;
                        if (e->k == GVK_STRUCT) r = write_props_none(e->nodes, e->n_nodes, &el);
                        else if (e->k == GVK_RAW) r = gj_buf_put(&el, e->data, e->len);
                        else r = -1;
                        if (r < 0) { gj_buf_free(&el); return -1; }
                    }
                    const gv_inner_tag *it = v->itag;
                    int r = gv_write_str(o, &it->name);
                    if (!r) r = gv_write_str(o, &it->type);
                    if (!r) r = put_le64(o, (uint64_t)el.len);
                    if (!r) r = gv_write_str(o, &it->struct_type);
                    if (!r) r = gj_buf_put(o, it->guid, 16);
                    if (!r) r = it->has_pguid ? (put_u8(o, 1) || gj_buf_put(o, it->pguid, 16)) : put_u8(o, 0);
                    if (!r && el.len) r = gj_buf_put(o, el.data, el.len);
                    gj_buf_free(&el);
                    if (r) return -1;
                }
            } else {
                for (size_t i = 0; i < v->n_elems; i++) if (write_array_elem(o, &v->elems[i], inner) < 0) return -1;
            }
        }
    } else if (!strcmp(type, "EnumProperty")) {
        if (nd->tk != GT_ENUM) return -1;
        if (gv_write_str(tag, &nd->t1) < 0) return -1;
        if (v->k != GVK_ENUM && v->k != GVK_STRING) return -1;
        if (gv_write_str(o, &v->s) < 0) return -1;
    } else if (!strcmp(type, "ByteProperty")) {
        if (nd->tk != GT_BYTE) return -1;
        if (gv_write_str(tag, &nd->t1) < 0) return -1;
        if (!nd->t1.s[0]) { if (v->k != GVK_BYTE || put_u8(o, v->byte) < 0) return -1; }
        else { if (v->k != GVK_STRING || gv_write_str(o, &v->s) < 0) return -1; }
    } else if (!strcmp(type, "MapProperty")) {
        if (nd->tk != GT_MAP) return -1;
        if (gv_write_str(tag, &nd->t1) < 0 || gv_write_str(tag, &nd->t2) < 0) return -1;
        if (v->k == GVK_RAW) { if (gj_buf_put(o, v->data, v->len) < 0) return -1; }
        else {
            if (v->k != GVK_MAP) return -1;
            if (put_le32(o, (uint32_t)v->keys_to_remove) < 0 || put_le32(o, (uint32_t)v->n_elems) < 0) return -1;
            for (size_t i = 0; i < v->n_elems; i++) {
                if (write_map_key(o, &v->keys[i], nd->t1.s) < 0) return -1;
                if (write_map_value(o, &v->elems[i], nd->t2.s) < 0) return -1;
            }
        }
    } else if (!strcmp(type, "SetProperty")) {
        if (nd->tk != GT_SET) return -1;
        if (gv_write_str(tag, &nd->t1) < 0) return -1;
        if (v->k == GVK_RAW) { if (gj_buf_put(o, v->data, v->len) < 0) return -1; }
        else {
            if (v->k != GVK_SET) return -1;
            if (put_le32(o, (uint32_t)v->keys_to_remove) < 0 || put_le32(o, (uint32_t)v->n_elems) < 0) return -1;
            for (size_t i = 0; i < v->n_elems; i++) if (write_set_elem(o, &v->elems[i], nd->t1.s) < 0) return -1;
        }
    } else if (!strcmp(type, "StrProperty") || !strcmp(type, "NameProperty") || !strcmp(type, "ObjectProperty") ||
               !strcmp(type, "SoftObjectProperty")) {
        if (v->k != GVK_STRING || gv_write_str(o, &v->s) < 0) return -1;
    } else if (!strcmp(type, "IntProperty")) {
        if (v->k != GVK_INT || put_le32(o, (uint32_t)v->i32) < 0) return -1;
        *size = 4;
        return 0;
    } else if (!strcmp(type, "Int64Property")) {
        if (v->k != GVK_INT64 || put_le64(o, (uint64_t)v->i64) < 0) return -1;
        *size = 8;
        return 0;
    } else if (!strcmp(type, "FloatProperty")) {
        if (v->k != GVK_FLOAT || write_f32(o, v->f) < 0) return -1;
        *size = 4;
        return 0;
    } else if (!strcmp(type, "DoubleProperty")) {
        if (v->k != GVK_DOUBLE || write_f64(o, v->d) < 0) return -1;
        *size = 8;
        return 0;
    } else {
        if (v->k == GVK_RAW && gj_buf_put(o, v->data, v->len) < 0) return -1;
    }
    *size = (int64_t)(o->len - start);
    return 0;
}

int gv_write_node(const gv_node *nd, gj_buf *o) {
    gj_buf tag, body;
    gj_buf_init(&tag);
    gj_buf_init(&body);
    int64_t size;
    int r = write_body(nd, &tag, &body, &size);
    if (!r) r = gv_write_str(o, &nd->name);
    if (!r) r = gv_write_str(o, &nd->type);
    if (!r) r = put_le64(o, (uint64_t)size);
    if (!r && tag.len) r = gj_buf_put(o, tag.data, tag.len);
    if (!r) r = nd->has_pguid ? (put_u8(o, 1) || gj_buf_put(o, nd->pguid, 16)) : put_u8(o, 0);
    if (!r && body.len) r = gj_buf_put(o, body.data, body.len);
    gj_buf_free(&tag);
    gj_buf_free(&body);
    return r ? -1 : 0;
}

int gv_write_list(gv_node *const *nodes, size_t n, const uint8_t *trailer, size_t trailer_len, gj_buf *o) {
    if (write_props_none(nodes, n, o) < 0) return -1;
    return trailer_len ? gj_buf_put(o, trailer, trailer_len) : 0;
}

int gv_write_file(const gv_file *f, gj_buf *o) {
    if (gj_buf_put(o, f->header, f->header_len) < 0) return -1;
    for (size_t i = 0; i < f->n_props; i++) if (gv_write_node(f->props[i], o) < 0) return -1;
    if (f->term_len && gj_buf_put(o, f->term, f->term_len) < 0) return -1;
    if (f->trailer_len && gj_buf_put(o, f->trailer, f->trailer_len) < 0) return -1;
    return 0;
}

/* ---- tree helpers ---- */
gv_str gv_mkstr(rd_arena *a, const char *s) {
    gv_str r = {rd_strdup(a, s ? s : ""), NULL, 0};
    return r;
}

gv_node *gv_new_node(rd_arena *a, const char *name, const char *type) {
    gv_node *nd = rd_alloc(a, sizeof(*nd));
    if (!nd) return NULL;
    nd->name = gv_mkstr(a, name);
    nd->type = gv_mkstr(a, type);
    nd->t1 = gv_mkstr(a, "");
    nd->t2 = gv_mkstr(a, "");
    nd->v.off = -1;
    return nd;
}

int gv_type_is(const gv_node *nd, const char *type) { return !strcmp(nd->type.s, type); }
int gv_name_is(const gv_node *nd, const char *name) { return !strcmp(nd->name.s, name); }

static int visit_value(rd_arena *a, gv_value *v, rd_vec *out);

static int visit_nodes(rd_arena *a, gv_node *const *nodes, size_t n, rd_vec *out) {
    for (size_t i = 0; i < n; i++) {
        if (rd_vec_push(a, out, nodes[i]) < 0) return -1;
        if (visit_value(a, &nodes[i]->v, out) < 0) return -1;
    }
    return 0;
}

static int visit_value(rd_arena *a, gv_value *v, rd_vec *out) {
    switch (v->k) {
    case GVK_STRUCT: return visit_nodes(a, v->nodes, v->n_nodes, out);
    case GVK_ARRAY:
    case GVK_MAP:
    case GVK_SET:
        for (size_t i = 0; i < v->n_elems; i++) if (visit_value(a, &v->elems[i], out) < 0) return -1;
        return 0;
    default: return 0;
    }
}

int gv_all_nodes(rd_arena *a, gv_node *const *props, size_t n, rd_vec *out) {
    memset(out, 0, sizeof(*out));
    return visit_nodes(a, props, n, out);
}

gv_node *gv_first_named(gv_node *const *props, size_t n, const char *name) {
    for (size_t i = 0; i < n; i++) if (!strcmp(props[i]->name.s, name)) return props[i];
    return NULL;
}

int gv_append_node(rd_arena *a, gv_node ***arr, size_t *n, gv_node *nd) {
    gv_node **nv = rd_alloc(a, (*n + 1) * sizeof(gv_node *));
    if (!nv) return -1;
    if (*n) memcpy(nv, *arr, *n * sizeof(gv_node *));
    nv[*n] = nd;
    *arr = nv;
    (*n)++;
    return 0;
}

int gv_remove_named(gv_node **arr, size_t *n, const char *name) {
    size_t w = 0;
    for (size_t i = 0; i < *n; i++) if (strcmp(arr[i]->name.s, name)) arr[w++] = arr[i];
    int removed = (int)(*n - w);
    *n = w;
    return removed;
}
