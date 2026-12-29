/* The universal editor's binary formats (uv_tree.h): MessagePack (Unity's MessagePack-CSharp and others) and .NET
 * BinaryFormatter (MS-NRBF, Unity's classic save serializer).
 *
 * MessagePack: maps and arrays count elements, not bytes, so a value is written again at any length where it is
 * (UE_MPACK): numbers in their own family (an int stays an int, a float its width), text as text.
 * BinaryFormatter: objects by id with their class's member names and types; members referred to by id are put
 * under the member that refers to them. Primitives are fixed-width little-endian (UE_LE); strings are 7-bit length
 * prefixed UTF-8 with nothing around them that counts bytes (UE_NRSTR). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_tree.h"

/* ================================================================ MessagePack */
typedef struct {
    utree *t;
    const uint8_t *d;
    size_t n, p;
    int bad;
} mp_t;

static uint64_t be(const uint8_t *p, int w) {
    uint64_t v = 0;
    for (int i = 0; i < w; i++) v = v << 8 | p[i];
    return v;
}

static int mp_need(mp_t *m, size_t k) {
    if (m->p + k > m->n) { m->bad = 1; return 0; }
    return 1;
}

static const char *mp_text(mp_t *m, size_t at, size_t len) {
    char *s = rd_alloc(m->t->a, len + 1);
    if (!s) return "";
    memcpy(s, m->d + at, len);
    for (size_t i = 0; i < len; i++) if (!s[i]) s[i] = ' ';
    s[len] = 0;
    return s;
}

/* the length of a str / bin / ext / container header at p: type, its size bytes */
static int mp_value(mp_t *m, unode *parent, const char *key, int32_t index, int depth);

static int mp_container(mp_t *m, unode *n, uint32_t count, int is_map, int depth) {
    if (count > m->n - m->p) { m->bad = 1; return -1; }
    for (uint32_t i = 0; i < count && !m->bad; i++) {
        const char *key = NULL;
        if (is_map) {
            /* a key: text, a number, or anything else named by its place */
            uint8_t b = m->d[m->p];
            if (b >= 0xa0 && b <= 0xbf) { size_t l = b & 0x1f; m->p++; if (!mp_need(m, l)) return -1; key = mp_text(m, m->p, l); m->p += l; }
            else if (b == 0xd9 || b == 0xda || b == 0xdb) {
                int w = b == 0xd9 ? 1 : b == 0xda ? 2 : 4;
                m->p++;
                if (!mp_need(m, (size_t)w)) return -1;
                size_t l = (size_t)be(m->d + m->p, w);
                m->p += (size_t)w;
                if (!mp_need(m, l)) return -1;
                key = mp_text(m, m->p, l);
                m->p += l;
            } else if (b <= 0x7f) { key = rd_printf(m->t->a, "%u", b); m->p++; }
            else if (b >= 0xcc && b <= 0xd3) {
                int w = 1 << ((b - 0xcc) & 3);
                int sign = b >= 0xd0;
                m->p++;
                if (!mp_need(m, (size_t)w)) return -1;
                uint64_t u = be(m->d + m->p, w);
                m->p += (size_t)w;
                if (sign) { int64_t sv = w == 1 ? (int8_t)u : w == 2 ? (int16_t)u : w == 4 ? (int32_t)u : (int64_t)u; key = rd_printf(m->t->a, "%lld", (long long)sv); }
                else key = rd_printf(m->t->a, "%llu", (unsigned long long)u);
            } else if (b >= 0xe0) { key = rd_printf(m->t->a, "%d", (int)(int8_t)b); m->p++; }
            else {
                /* a key that is a container or bytes: skipped over as a value of its own */
                mp_t skip = *m;
                key = rd_printf(m->t->a, "key %u", i + 1);
                if (mp_value(&skip, NULL, NULL, -1, depth + 1) < 0) { m->bad = 1; return -1; }
                m->p = skip.p;
            }
            if (!mp_need(m, 1)) return -1;
        }
        if (mp_value(m, n, key, is_map ? -1 : (int32_t)i, depth + 1) < 0) return -1;
    }
    return m->bad ? -1 : 0;
}

static int mp_value(mp_t *m, unode *parent, const char *key, int32_t index, int depth) {
    if (depth > 64 || !mp_need(m, 1)) { m->bad = 1; return -1; }
    size_t at = m->p;
    uint8_t b = m->d[m->p++];
    unode *n = NULL;
#define LEAF(kind) do { if (parent) { n = un_new(m->t, parent, key, index, kind); if (!n) return -1; n->off = at; n->enc = UE_MPACK; } } while (0)
    if (b <= 0x7f || b >= 0xe0) {
        LEAF(UN_INT);
        if (n) { long long v = b <= 0x7f ? b : (int)(int8_t)b; n->inum = v; n->num = (double)v; n->is_signed = b >= 0xe0; n->width = 1; }
    } else if ((b >= 0x80 && b <= 0x9f) || b == 0xdc || b == 0xdd || b == 0xde || b == 0xdf) {
        int is_map = (b >= 0x80 && b <= 0x8f) || b == 0xde || b == 0xdf;
        uint32_t count;
        if (b <= 0x9f) count = b & 0x0f;
        else {
            int w = (b == 0xdc || b == 0xde) ? 2 : 4;
            if (!mp_need(m, (size_t)w)) return -1;
            count = (uint32_t)be(m->d + m->p, w);
            m->p += (size_t)w;
        }
        unode *c = NULL;
        if (parent) {
            c = un_new(m->t, parent, key, index, is_map ? UN_OBJ : UN_ARR);
            if (!c) return -1;
            c->off = at;
            c->type = is_map ? "map" : "array";
        }
        if (c) { if (mp_container(m, c, count, is_map, depth) < 0) return -1; c->end = m->p; }
        else {
            /* skipping: walk without nodes */
            for (uint32_t i = 0; i < count * (is_map ? 2u : 1u) && !m->bad; i++) if (mp_value(m, NULL, NULL, -1, depth + 1) < 0) return -1;
        }
        return m->bad ? -1 : 0;
    } else if ((b >= 0xa0 && b <= 0xbf) || b == 0xd9 || b == 0xda || b == 0xdb) {
        size_t l;
        if (b <= 0xbf) l = b & 0x1f;
        else {
            int w = b == 0xd9 ? 1 : b == 0xda ? 2 : 4;
            if (!mp_need(m, (size_t)w)) return -1;
            l = (size_t)be(m->d + m->p, w);
            m->p += (size_t)w;
        }
        if (!mp_need(m, l)) return -1;
        LEAF(UN_STR);
        if (n) n->str = mp_text(m, m->p, l);
        m->p += l;
    } else if (b == 0xc0) {
        if (parent) { n = un_new(m->t, parent, key, index, UN_NULL); if (!n) return -1; n->off = at; }
    } else if (b == 0xc2 || b == 0xc3) {
        LEAF(UN_BOOL);
        if (n) { n->num = b == 0xc3; n->inum = b == 0xc3; }
    } else if (b == 0xca || b == 0xcb) {
        int w = b == 0xca ? 4 : 8;
        if (!mp_need(m, (size_t)w)) return -1;
        LEAF(UN_FLOAT);
        uint64_t u = be(m->d + m->p, w);
        if (n) {
            if (w == 4) { uint32_t x = (uint32_t)u; float f; memcpy(&f, &x, 4); n->num = f; }
            else { double f; memcpy(&f, &u, 8); n->num = f; }
            n->width = (uint8_t)w;
            if (!isfinite(n->num)) n->enc = UE_NONE;
        }
        m->p += (size_t)w;
    } else if (b >= 0xcc && b <= 0xd3) {
        int w = 1 << ((b - 0xcc) & 3);
        int sign = b >= 0xd0;
        if (!mp_need(m, (size_t)w)) return -1;
        uint64_t u = be(m->d + m->p, w);
        LEAF(UN_INT);
        if (n) {
            n->width = (uint8_t)w;
            n->is_signed = (uint8_t)sign;
            if (sign) { int64_t sv = w == 1 ? (int8_t)u : w == 2 ? (int16_t)u : w == 4 ? (int32_t)u : (int64_t)u; n->inum = sv; n->num = (double)sv; }
            else { n->unum = u; n->inum = (long long)u; n->num = (double)u; }
        }
        m->p += (size_t)w;
    } else if (b == 0xc4 || b == 0xc5 || b == 0xc6 || b == 0xc7 || b == 0xc8 || b == 0xc9 || (b >= 0xd4 && b <= 0xd8)) {
        /* bytes and extension types: kept as they are */
        size_t l;
        int ext = b >= 0xc7;
        if (b >= 0xd4 && b <= 0xd8) l = (size_t)1 << (b - 0xd4);
        else {
            int w = (b == 0xc4 || b == 0xc7) ? 1 : (b == 0xc5 || b == 0xc8) ? 2 : 4;
            if (!mp_need(m, (size_t)w)) return -1;
            l = (size_t)be(m->d + m->p, w);
            m->p += (size_t)w;
        }
        if (ext) { if (!mp_need(m, 1)) return -1; m->p++; }
        if (!mp_need(m, l)) return -1;
        if (parent) {
            n = un_new(m->t, parent, key, index, UN_OPAQUE);
            if (!n) return -1;
            n->off = at;
            n->str = rd_printf(m->t->a, "%s, %zu bytes", ext ? "Extension data" : "Bytes", l);
        }
        m->p += l;
    } else {
        m->bad = 1;                                      /* 0xc1: never used */
        return -1;
    }
#undef LEAF
    if (n) n->end = m->p;
    return 0;
}

/* MessagePack when it starts with a map or an array and reads exactly to the end */
int uv_looks_msgpack(const uint8_t *d, size_t n) {
    if (n < 4 || n > 64u * 1024 * 1024) return 0;
    uint8_t b = d[0];
    int container = (b >= 0x80 && b <= 0x9f) || b == 0xdc || b == 0xdd || b == 0xde || b == 0xdf;
    if (!container || b == 0x80 || b == 0x90) return 0;
    rd_arena a;
    rd_arena_init(&a);
    utree t;
    memset(&t, 0, sizeof t);
    t.a = &a;
    t.limit = 2000000;
    mp_t m = {&t, d, n, 0, 0};
    int ok = mp_value(&m, NULL, NULL, -1, 0) == 0 && !m.bad && m.p == n;
    rd_arena_free(&a);
    return ok;
}

int uv_read_msgpack(utree *t, const uint8_t *d, size_t n) {
    if (!uv_looks_msgpack(d, n)) return -1;
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) return -1;
    root->type = "msgpack";
    mp_t m = {t, d, n, 0, 0};
    if (mp_value(&m, root, NULL, -1, 0) < 0 || m.bad || m.p != n) return -1;
    /* the document's own container is the root */
    if (root->nkids == 1 && (root->kids[0]->kind == UN_OBJ || root->kids[0]->kind == UN_ARR)) {
        unode *top = root->kids[0];
        root->kids = top->kids;
        root->nkids = top->nkids;
        root->kcap = top->kcap;
        root->kind = top->kind;
        for (uint32_t i = 0; i < root->nkids; i++) root->kids[i]->parent = root;
    }
    t->root = root;
    t->engine = "MessagePack";
    return 0;
}

/* ================================================================ .NET BinaryFormatter (MS-NRBF) */
enum { PT_BOOL = 1, PT_BYTE = 2, PT_CHAR = 3, PT_DECIMAL = 5, PT_DOUBLE = 6, PT_I16 = 7, PT_I32 = 8, PT_I64 = 9,
       PT_SBYTE = 10, PT_SINGLE = 11, PT_TIMESPAN = 12, PT_DATETIME = 13, PT_U16 = 14, PT_U32 = 15, PT_U64 = 16,
       PT_NULL = 17, PT_STRING = 18 };

typedef struct {
    int32_t id;
    const char *name;
    int32_t count;
    const char **names;
    uint8_t *btype;         /* BinaryTypeEnum per member (NULL: untyped, every value a record) */
    uint8_t *ptype;         /* primitive type of a Primitive / PrimitiveArray member */
} nr_class;

typedef struct { int32_t id; unode *n; } nr_obj;
typedef struct { unode *at; int32_t id; } nr_ref;

typedef struct {
    utree *t;
    const uint8_t *d;
    size_t n, p;
    int bad;
    nr_class *cls;
    size_t ncls, ccls;
    nr_obj *obj;
    size_t nobj, cobj;
    nr_ref *ref;
    size_t nref, cref;
} nr_t;

static int nr_need(nr_t *r, size_t k) {
    if (r->p + k > r->n) { r->bad = 1; return 0; }
    return 1;
}
static int32_t nr_i32(nr_t *r) {
    if (!nr_need(r, 4)) return 0;
    int32_t v = (int32_t)rd_le32(r->d + r->p);
    r->p += 4;
    return v;
}
static uint8_t nr_u8(nr_t *r) {
    if (!nr_need(r, 1)) return 0;
    return r->d[r->p++];
}
/* a LengthPrefixedString: 7-bit length, UTF-8 */
static const char *nr_str(nr_t *r, size_t *start) {
    if (start) *start = r->p;
    size_t len = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        uint8_t b = nr_u8(r);
        if (r->bad) return "";
        len |= (size_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) break;
        if (shift == 28) { r->bad = 1; return ""; }
    }
    if (len > 16u * 1024 * 1024 || !nr_need(r, len)) { r->bad = 1; return ""; }
    char *s = rd_alloc(r->t->a, len + 1);
    if (!s) { r->bad = 1; return ""; }
    memcpy(s, r->d + r->p, len);
    for (size_t i = 0; i < len; i++) if (!s[i]) s[i] = ' ';
    s[len] = 0;
    r->p += len;
    return s;
}

/* "<gold>k__BackingField" -> "gold" */
static const char *nr_member(nr_t *r, const char *m) {
    const char *lt = strchr(m, '<'), *gt = lt ? strchr(lt, '>') : NULL;
    if (lt && gt && strstr(gt, "k__BackingField")) return rd_printf(r->t->a, "%.*s", (int)(gt - lt - 1), lt + 1);
    return m;
}

static int prim_width(int pt) {
    switch (pt) {
    case PT_BOOL: case PT_BYTE: case PT_SBYTE: return 1;
    case PT_I16: case PT_U16: return 2;
    case PT_I32: case PT_U32: case PT_SINGLE: return 4;
    case PT_I64: case PT_U64: case PT_DOUBLE: case PT_TIMESPAN: case PT_DATETIME: return 8;
    default: return 0;
    }
}

static int nr_prim(nr_t *r, unode *parent, const char *key, int32_t index, int pt) {
    size_t at = r->p;
    if (pt == PT_STRING || pt == PT_DECIMAL) {
        size_t s0;
        const char *s = nr_str(r, &s0);
        if (r->bad) return -1;
        unode *n = un_new(r->t, parent, key, index, UN_STR);
        if (!n) return -1;
        n->str = s;
        n->off = s0;
        n->end = r->p;
        if (pt == PT_STRING) n->enc = UE_NRSTR; else n->readonly = 1;
        return 0;
    }
    if (pt == PT_CHAR) {
        /* one UTF-8 character */
        if (!nr_need(r, 1)) return -1;
        uint8_t b = r->d[r->p];
        size_t l = b >= 0xf0 ? 4 : b >= 0xe0 ? 3 : b >= 0xc0 ? 2 : 1;
        if (!nr_need(r, l)) return -1;
        unode *n = un_new(r->t, parent, key, index, UN_STR);
        if (!n) return -1;
        char *s = rd_alloc(r->t->a, l + 1);
        if (s) { memcpy(s, r->d + r->p, l); s[l] = 0; }
        n->str = s ? s : "";
        n->readonly = 1;
        n->off = at;
        r->p += l;
        n->end = r->p;
        return 0;
    }
    if (pt == PT_NULL) { unode *n = un_new(r->t, parent, key, index, UN_NULL); return n ? 0 : -1; }
    int w = prim_width(pt);
    if (!w || !nr_need(r, (size_t)w)) { r->bad = 1; return -1; }
    const uint8_t *q = r->d + r->p;
    unode *n;
    if (pt == PT_BOOL) {
        n = un_new(r->t, parent, key, index, UN_BOOL);
        if (!n) return -1;
        n->enc = q[0] <= 1 ? UE_BOOLBYTE : UE_NONE;
        n->num = q[0] != 0;
        n->inum = q[0];
    } else if (pt == PT_SINGLE || pt == PT_DOUBLE) {
        n = un_new(r->t, parent, key, index, UN_FLOAT);
        if (!n) return -1;
        if (w == 4) { uint32_t x = rd_le32(q); float f; memcpy(&f, &x, 4); n->num = f; }
        else { uint64_t x = rd_le64(q); double f; memcpy(&f, &x, 8); n->num = f; }
        n->enc = isfinite(n->num) ? UE_LE : UE_NONE;
    } else {
        n = un_new(r->t, parent, key, index, UN_INT);
        if (!n) return -1;
        int sign = pt == PT_SBYTE || pt == PT_I16 || pt == PT_I32 || pt == PT_I64 || pt == PT_TIMESPAN || pt == PT_DATETIME;
        uint64_t u = w == 1 ? q[0] : w == 2 ? (uint64_t)(q[0] | q[1] << 8) : w == 4 ? rd_le32(q) : rd_le64(q);
        if (pt == PT_DATETIME) u &= 0x3FFFFFFFFFFFFFFFull;   /* the kind bits */
        n->is_signed = (uint8_t)sign;
        if (sign) { int64_t sv = w == 1 ? (int8_t)u : w == 2 ? (int16_t)u : w == 4 ? (int32_t)u : (int64_t)u; n->inum = sv; n->num = (double)sv; }
        else { n->unum = u; n->inum = (long long)u; n->num = (double)u; }
        n->enc = pt == PT_DATETIME || pt == PT_TIMESPAN ? UE_NONE : UE_LE;
        if (n->enc == UE_NONE) n->readonly = 1;
    }
    n->width = (uint8_t)w;
    n->off = at;
    n->end = at + (size_t)w;
    r->p += (size_t)w;
    return 0;
}

static int nr_record(nr_t *r, unode *parent, const char *key, int32_t index, int depth, int *nulls);

static nr_class *nr_find(nr_t *r, int32_t id) {
    for (size_t i = 0; i < r->ncls; i++) if (r->cls[i].id == id) return &r->cls[i];
    return NULL;
}

static void nr_put_obj(nr_t *r, int32_t id, unode *n) {
    if (r->nobj == r->cobj) {
        size_t c = r->cobj ? r->cobj * 2 : 64;
        nr_obj *nv = realloc(r->obj, c * sizeof *nv);
        if (!nv) { r->bad = 1; return; }
        r->obj = nv;
        r->cobj = c;
    }
    r->obj[r->nobj++] = (nr_obj){id, n};
}

/* ClassInfo, then MemberTypeInfo when typed */
static nr_class *nr_classinfo(nr_t *r, int typed) {
    if (r->ncls == r->ccls) {
        size_t c = r->ccls ? r->ccls * 2 : 16;
        nr_class *nv = realloc(r->cls, c * sizeof *nv);
        if (!nv) { r->bad = 1; return NULL; }
        r->cls = nv;
        r->ccls = c;
    }
    nr_class *c = &r->cls[r->ncls];
    memset(c, 0, sizeof *c);
    c->id = nr_i32(r);
    c->name = nr_str(r, NULL);
    c->count = nr_i32(r);
    if (r->bad || c->count < 0 || (size_t)c->count > r->n - r->p) { r->bad = 1; return NULL; }
    c->names = rd_alloc(r->t->a, ((size_t)c->count + 1) * sizeof *c->names);
    for (int32_t i = 0; c->names && i < c->count && !r->bad; i++) c->names[i] = nr_member(r, nr_str(r, NULL));
    if (typed) {
        c->btype = rd_alloc(r->t->a, (size_t)c->count + 1);
        c->ptype = rd_alloc(r->t->a, (size_t)c->count + 1);
        if (!c->btype || !c->ptype || !nr_need(r, (size_t)c->count)) { r->bad = 1; return NULL; }
        for (int32_t i = 0; i < c->count; i++) c->btype[i] = r->d[r->p + (size_t)i];
        r->p += (size_t)c->count;
        for (int32_t i = 0; i < c->count && !r->bad; i++) {
            switch (c->btype[i]) {
            case 0: case 7: c->ptype[i] = nr_u8(r); break;            /* Primitive, PrimitiveArray */
            case 3: nr_str(r, NULL); break;                          /* SystemClass: its name */
            case 4: nr_str(r, NULL); nr_i32(r); break;               /* Class: name, library */
            case 1: case 2: case 5: case 6: break;
            default: r->bad = 1;
            }
        }
    }
    if (r->bad || !c->names) return NULL;
    r->ncls++;
    return c;
}

static int nr_members(nr_t *r, unode *obj, const nr_class *c, int depth) {
    for (int32_t i = 0; i < c->count && !r->bad; i++) {
        const char *key = c->names[i];
        if (c->btype && c->btype[i] == 0) { if (nr_prim(r, obj, key, -1, c->ptype[i]) < 0) return -1; }
        else {
            int nulls = 0;
            if (nr_record(r, obj, key, -1, depth + 1, &nulls) < 0) return -1;
            if (nulls > 1) { r->bad = 1; return -1; }          /* several nulls stand for array elements only */
        }
    }
    return r->bad ? -1 : 0;
}

/* one record at r->p, as the child key/index of parent (NULL: a top-level object). *nulls: how many null
 * elements it stood for (ObjectNullMultiple) */
static int nr_record(nr_t *r, unode *parent, const char *key, int32_t index, int depth, int *nulls) {
    if (depth > 48) { r->bad = 1; return -1; }
    *nulls = 0;
    for (;;) {
        if (!nr_need(r, 1)) return -1;
        size_t at = r->p;
        uint8_t rt = r->d[r->p++];
        switch (rt) {
        case 12: nr_i32(r); nr_str(r, NULL); if (r->bad) return -1; continue;   /* BinaryLibrary, then the value */
        case 1: case 2: case 3: case 4: case 5: {
            nr_class *c;
            int32_t oid;
            if (rt == 1) {
                oid = nr_i32(r);
                int32_t meta = nr_i32(r);
                nr_class *m = nr_find(r, meta);
                if (r->bad || !m) { r->bad = 1; return -1; }
                c = m;
            } else {
                c = nr_classinfo(r, rt == 4 || rt == 5);
                if (!c) return -1;
                if (rt == 3 || rt == 5) nr_i32(r);                              /* library id */
                oid = c->id;
            }
            unode *o = un_new(r->t, parent, key, index, UN_OBJ);
            if (!o) return -1;
            o->type = c->name;
            o->off = at;
            nr_put_obj(r, oid, o);
            if (nr_members(r, o, c, depth) < 0) return -1;
            o->end = r->p;
            return 0;
        }
        case 6: {
            int32_t oid = nr_i32(r);
            if (nr_prim(r, parent, key, index, PT_STRING) < 0) return -1;
            nr_put_obj(r, oid, parent->kids[parent->nkids - 1]);
            return 0;
        }
        case 8: { uint8_t pt = nr_u8(r); return r->bad ? -1 : nr_prim(r, parent, key, index, pt); }
        case 9: {
            int32_t id = nr_i32(r);
            if (r->bad) return -1;
            unode *n = un_new(r->t, parent, key, index, UN_NULL);
            if (!n) return -1;
            n->off = at;
            n->end = r->p;
            if (r->nref == r->cref) {
                size_t cc = r->cref ? r->cref * 2 : 64;
                nr_ref *nv = realloc(r->ref, cc * sizeof *nv);
                if (!nv) { r->bad = 1; return -1; }
                r->ref = nv;
                r->cref = cc;
            }
            r->ref[r->nref++] = (nr_ref){n, id};
            return 0;
        }
        case 10: { unode *n = un_new(r->t, parent, key, index, UN_NULL); *nulls = 1; return n ? 0 : -1; }
        case 13: case 14: {
            int32_t k = rt == 13 ? nr_u8(r) : nr_i32(r);
            if (r->bad || k < 0) { r->bad = 1; return -1; }
            *nulls = k;
            return 0;
        }
        case 7: case 15: case 16: case 17: {
            int32_t oid = nr_i32(r), len = 0;
            int pt = 0, kind = 1;                                 /* 0 primitive, 1 records */
            if (rt == 7) {
                uint8_t at2 = nr_u8(r);
                int32_t rank = nr_i32(r);
                if (r->bad || rank < 1 || rank > 8) { r->bad = 1; return -1; }
                int64_t total = 1;
                for (int32_t q = 0; q < rank; q++) { int32_t l = nr_i32(r); if (l < 0) { r->bad = 1; return -1; } total *= l; if (total > (int64_t)r->n) { r->bad = 1; return -1; } }
                if (at2 >= 3 && at2 <= 5) for (int32_t q = 0; q < rank; q++) nr_i32(r);
                uint8_t bt = nr_u8(r);
                if (bt == 0 || bt == 7) { pt = nr_u8(r); kind = bt == 0 ? 0 : 1; }
                else if (bt == 3) nr_str(r, NULL);
                else if (bt == 4) { nr_str(r, NULL); nr_i32(r); }
                len = (int32_t)total;
            } else {
                len = nr_i32(r);
                if (rt == 15) { pt = nr_u8(r); kind = 0; }
            }
            if (r->bad || len < 0 || (size_t)len > r->n) { r->bad = 1; return -1; }
            unode *a = un_new(r->t, parent, key, index, UN_ARR);
            if (!a) return -1;
            a->off = at;
            a->type = "array";
            nr_put_obj(r, oid, a);
            for (int32_t i = 0; i < len && !r->bad;) {
                if (kind == 0) { if (nr_prim(r, a, NULL, i, pt) < 0) return -1; i++; continue; }
                int k = 0;
                if (nr_record(r, a, NULL, i, depth + 1, &k) < 0) return -1;
                i += k > 1 ? k : 1;
            }
            a->end = r->p;
            return r->bad ? -1 : 0;
        }
        default:
            r->bad = 1;
            return -1;
        }
    }
}

int uv_read_nrbf(utree *t, const uint8_t *d, size_t n) {
    static const uint8_t HDR[] = {0x00, 0x01, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    if (n < sizeof HDR + 1 || memcmp(d, HDR, sizeof HDR)) return -1;
    int32_t root_id = (int32_t)rd_le32(d + 1);
    nr_t r;
    memset(&r, 0, sizeof r);
    r.t = t;
    r.d = d;
    r.n = n;
    r.p = sizeof HDR;
    unode *top = un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!top) return -1;
    top->type = "BinaryFormatter";
    int rc = 0;
    while (!r.bad && r.p < n) {
        if (d[r.p] == 11) { r.p++; break; }                       /* MessageEnd */
        int k;
        if (nr_record(&r, top, NULL, (int32_t)top->nkids, 0, &k) < 0) { rc = -1; break; }
    }
    if (r.bad) rc = -1;
    /* references: the object goes under the member that refers to it (each once, never inside itself) */
    for (size_t i = 0; rc == 0 && i < r.nref; i++) {
        unode *at = r.ref[i].at, *o = NULL;
        for (size_t k = 0; k < r.nobj && !o; k++) if (r.obj[k].id == r.ref[i].id) o = r.obj[k].n;
        if (!o || o->parent != top) continue;
        int inside = 0;
        for (unode *p = at; p && !inside; p = p->parent) inside = p == o;
        if (inside) continue;
        at->kind = o->kind;
        at->type = o->type;
        at->kids = o->kids;
        at->nkids = o->nkids;
        at->kcap = o->kcap;
        at->str = o->str;
        at->enc = o->enc;
        at->off = o->off;
        at->end = o->end;
        at->width = o->width;
        at->num = o->num;
        at->readonly = o->readonly;
        for (uint32_t q = 0; q < at->nkids; q++) at->kids[q]->parent = at;
        o->parent = NULL;                                          /* taken out of the top level below */
        o->nkids = 0;
        for (size_t k = 0; k < r.nobj; k++) if (r.obj[k].n == o) r.obj[k].n = at;
    }
    if (rc == 0) {
        uint32_t w = 0;
        for (uint32_t i = 0; i < top->nkids; i++) if (top->kids[i]->parent == top) top->kids[w++] = top->kids[i];
        top->nkids = w;
        /* the root object's members are the file's */
        unode *root = NULL;
        for (size_t k = 0; k < r.nobj && !root; k++) if (r.obj[k].id == root_id && r.obj[k].n->parent == top) root = r.obj[k].n;
        if (root && top->nkids == 1) {
            top->kids = root->kids;
            top->nkids = root->nkids;
            top->kcap = root->kcap;
            top->type = root->type;
            for (uint32_t q = 0; q < top->nkids; q++) top->kids[q]->parent = top;
        }
        t->root = top;
        t->engine = "Unity (.NET BinaryFormatter)";
        t->detail = top->type;
    }
    free(r.cls);
    free(r.obj);
    free(r.ref);
    return rc;
}

/* ================================================================ writing */
static void put_be(gj_buf *o, uint64_t v, int w) {
    uint8_t b[8];
    for (int i = 0; i < w; i++) b[i] = (uint8_t)(v >> (8 * (w - 1 - i)));
    gj_buf_put(o, b, (size_t)w);
}

int uv_bin_encode(gj_buf *o, const unode *n, int is_bool, double nv, int nb, const char *ns) {
    if (n->enc == UE_NRSTR) {
        if (!ns) return -1;
        size_t l = strlen(ns);
        uint8_t b[5];
        int k = 0;
        size_t v = l;
        do { b[k] = (uint8_t)(v & 0x7f); v >>= 7; if (v) b[k] |= 0x80; k++; } while (v && k < 5);
        gj_buf_put(o, b, (size_t)k);
        gj_buf_put(o, ns, l);
        return 0;
    }
    if (n->enc != UE_MPACK) return -1;
    if (n->kind == UN_STR) {
        if (!ns) return -1;
        size_t l = strlen(ns);
        if (l < 32) { uint8_t b = (uint8_t)(0xa0 | l); gj_buf_put(o, &b, 1); }
        else if (l < 256) { uint8_t b[2] = {0xd9, (uint8_t)l}; gj_buf_put(o, b, 2); }
        else if (l < 65536) { uint8_t b = 0xda; gj_buf_put(o, &b, 1); put_be(o, l, 2); }
        else { uint8_t b = 0xdb; gj_buf_put(o, &b, 1); put_be(o, l, 4); }
        gj_buf_put(o, ns, l);
        return 0;
    }
    if (n->kind == UN_BOOL || (is_bool && n->kind != UN_INT)) { uint8_t b = nb ? 0xc3 : 0xc2; return gj_buf_put(o, &b, 1); }
    if (n->kind == UN_FLOAT) {
        if (!isfinite(nv)) return -1;
        if (n->width == 4) { float f = (float)nv; uint32_t x; memcpy(&x, &f, 4); uint8_t b = 0xca; gj_buf_put(o, &b, 1); put_be(o, x, 4); }
        else { uint64_t x; memcpy(&x, &nv, 8); uint8_t b = 0xcb; gj_buf_put(o, &b, 1); put_be(o, x, 8); }
        return 0;
    }
    if (n->kind != UN_INT) return -1;
    double r = is_bool ? nb : nearbyint(nv);
    if (r >= 0) {
        if (r > 18446744073709551615.0) return -1;
        uint64_t u = (uint64_t)r;
        if (u <= 0x7f) { uint8_t b = (uint8_t)u; return gj_buf_put(o, &b, 1); }
        int w = u <= 0xff ? 1 : u <= 0xffff ? 2 : u <= 0xffffffffu ? 4 : 8;
        uint8_t b = (uint8_t)(0xcc + (w == 1 ? 0 : w == 2 ? 1 : w == 4 ? 2 : 3));
        gj_buf_put(o, &b, 1);
        put_be(o, u, w);
        return 0;
    }
    if (r < -9223372036854775808.0) return -1;
    int64_t s = (int64_t)r;
    if (s >= -32) { uint8_t b = (uint8_t)(int8_t)s; return gj_buf_put(o, &b, 1); }
    int w = s >= -128 ? 1 : s >= -32768 ? 2 : s >= -2147483648LL ? 4 : 8;
    uint8_t b = (uint8_t)(0xd0 + (w == 1 ? 0 : w == 2 ? 1 : w == 4 ? 2 : 3));
    gj_buf_put(o, &b, 1);
    put_be(o, (uint64_t)s, w);
    return 0;
}

/* ================================================================ binary property lists (bplist00) */
/* Objects by offset (the trailer: offset size, reference size, count, top object, offset table). Numbers are
 * big-endian and written in place at their width (UE_BE), booleans by their marker byte (0x08 false, 0x09 true: bit 0,
 * UE_BITFLAG); text and data are shown as they are. */
typedef struct {
    utree *t;
    const uint8_t *d;
    size_t n;
    int osz, rsz;
    uint64_t count, top, table;
    int bad;
    uint8_t *uses;          /* how many references each object has (2 means two or more): a shared one isn't changed */
} bp_t;

static uint64_t bp_off(bp_t *b, uint64_t obj) {
    if (obj >= b->count) { b->bad = 1; return 0; }
    size_t at = (size_t)(b->table + obj * (uint64_t)b->osz);
    if (at + (size_t)b->osz > b->n) { b->bad = 1; return 0; }
    uint64_t o = be(b->d + at, b->osz);
    if (o < 8 || o >= b->n) { b->bad = 1; return 0; }
    return o;
}

/* the count of an array / dict / string / data at p (its info nibble, or the int object after it); *body: where the
 * contents start */
static uint64_t bp_len(bp_t *b, size_t p, size_t *body) {
    uint8_t info = b->d[p] & 0x0F;
    if (info != 0x0F) { *body = p + 1; return info; }
    if (p + 2 > b->n || (b->d[p + 1] & 0xF0) != 0x10) { b->bad = 1; return 0; }
    int w = 1 << (b->d[p + 1] & 0x0F);
    if (w > 8 || p + 2 + (size_t)w > b->n) { b->bad = 1; return 0; }
    *body = p + 2 + (size_t)w;
    return be(b->d + p + 2, w);
}

static void bp_leaf_done(bp_t *b, unode *n, uint64_t obj) {
    if (n && b->uses && obj < b->count && b->uses[obj] > 1 && n->enc != UE_NONE) { n->enc = UE_NONE; n->readonly = 1; }
}

static void bp_obj(bp_t *b, unode *parent, const char *key, int32_t index, uint64_t obj, int depth) {
    if (b->bad || depth > 48) { b->bad = 1; return; }
    size_t p = (size_t)bp_off(b, obj);
    if (b->bad) return;
    uint8_t m = b->d[p], hi = m >> 4, lo = m & 0x0F;
    unode *n;
    switch (hi) {
    case 0x0:
        if (m == 0x08 || m == 0x09) {
            n = un_new(b->t, parent, key, index, UN_BOOL);
            if (!n) { b->bad = 1; return; }
            n->num = m == 0x09;
            n->inum = m == 0x09;
            n->enc = UE_BITFLAG;
            n->bit = 1;
            n->off = p;
            n->end = p + 1;
            bp_leaf_done(b, n, obj);
        } else un_new(b->t, parent, key, index, UN_NULL);
        return;
    case 0x1: {
        int w = 1 << lo;
        if (w > 8 || p + 1 + (size_t)w > b->n) { b->bad = 1; return; }
        n = un_new(b->t, parent, key, index, UN_INT);
        if (!n) { b->bad = 1; return; }
        uint64_t u = be(b->d + p + 1, w);
        n->width = (uint8_t)w;
        n->is_signed = w == 8;                               /* 1, 2, 4 bytes: unsigned; 8: signed */
        if (w == 8) { n->inum = (long long)u; n->num = (double)(long long)u; }
        else { n->unum = u; n->inum = (long long)u; n->num = (double)u; }
        n->enc = UE_BE;
        n->off = p + 1;
        n->end = p + 1 + (size_t)w;
        bp_leaf_done(b, n, obj);
        return;
    }
    case 0x2: case 0x3: {
        int w = hi == 0x3 ? 8 : 1 << lo;
        if ((w != 4 && w != 8) || p + 1 + (size_t)w > b->n) { b->bad = 1; return; }
        n = un_new(b->t, parent, key, index, UN_FLOAT);
        if (!n) { b->bad = 1; return; }
        uint64_t u = be(b->d + p + 1, w);
        if (w == 4) { uint32_t x = (uint32_t)u; float f; memcpy(&f, &x, 4); n->num = f; }
        else { double f; memcpy(&f, &u, 8); n->num = f; }
        n->width = (uint8_t)w;
        n->enc = hi == 0x3 || !isfinite(n->num) ? UE_NONE : UE_BE;   /* a date is shown, not changed */
        if (hi == 0x3) n->readonly = 1;
        n->off = p + 1;
        n->end = p + 1 + (size_t)w;
        bp_leaf_done(b, n, obj);
        return;
    }
    case 0x4: case 0x5: case 0x6: case 0x8: {
        size_t body;
        uint64_t len = bp_len(b, p, &body);
        size_t bytes = hi == 0x6 ? (size_t)len * 2 : hi == 0x8 ? (size_t)lo + 1 : (size_t)len;
        if (hi == 0x8) body = p + 1;
        if (b->bad || len > b->n || body + bytes > b->n) { b->bad = 1; return; }
        if (hi == 0x4 || hi == 0x8) {
            n = un_new(b->t, parent, key, index, UN_OPAQUE);
            if (n) n->str = rd_printf(b->t->a, "%s, %zu bytes", hi == 0x8 ? "UID" : "Data", bytes);
            return;
        }
        n = un_new(b->t, parent, key, index, UN_STR);
        if (!n) { b->bad = 1; return; }
        char *s = rd_alloc(b->t->a, bytes * 2 + 1);
        size_t w2 = 0;
        for (size_t i = 0; s && i < (hi == 0x6 ? (size_t)len : bytes); i++) {
            uint32_t c = hi == 0x6 ? (uint32_t)(b->d[body + 2 * i] << 8 | b->d[body + 2 * i + 1]) : b->d[body + i];
            if (c < 0x80) s[w2++] = c ? (char)c : ' ';
            else if (c < 0x800) { s[w2++] = (char)(0xC0 | c >> 6); s[w2++] = (char)(0x80 | (c & 0x3F)); }
            else { s[w2++] = (char)(0xE0 | c >> 12); s[w2++] = (char)(0x80 | ((c >> 6) & 0x3F)); s[w2++] = (char)(0x80 | (c & 0x3F)); }
        }
        if (s) s[w2] = 0;
        n->str = s ? s : "";
        n->readonly = 1;
        n->off = p;
        n->end = body + bytes;
        return;
    }
    case 0xA: case 0xC: case 0xD: {
        size_t body;
        uint64_t len = bp_len(b, p, &body);
        int dict = hi == 0xD;
        size_t refs = (size_t)len * (dict ? 2 : 1);
        if (b->bad || len > b->count || body + refs * (size_t)b->rsz > b->n) { b->bad = 1; return; }
        n = un_new(b->t, parent, key, index, dict ? UN_OBJ : UN_ARR);
        if (!n) { b->bad = 1; return; }
        n->type = dict ? "dict" : "array";
        for (uint64_t i = 0; i < len && !b->bad; i++) {
            uint64_t vr = be(b->d + body + (size_t)((dict ? len + i : i) * (uint64_t)b->rsz), b->rsz);
            const char *k = NULL;
            if (dict) {
                uint64_t kr = be(b->d + body + (size_t)(i * (uint64_t)b->rsz), b->rsz);
                size_t kp = (size_t)bp_off(b, kr);
                if (b->bad) return;
                uint8_t km = b->d[kp] >> 4;
                if (km == 0x5 || km == 0x6) {
                    unode tmp;
                    memset(&tmp, 0, sizeof tmp);
                    size_t before = b->t->count;
                    bp_obj(b, &tmp, NULL, -1, kr, depth + 1);
                    if (b->bad) return;
                    k = tmp.nkids ? tmp.kids[0]->str : "key";
                    b->t->count = before + 1;
                } else k = rd_printf(b->t->a, "key %llu", (unsigned long long)i + 1);
            }
            bp_obj(b, n, k, dict ? -1 : (int32_t)i, vr, depth + 1);
        }
        return;
    }
    default:
        b->bad = 1;
    }
}

int uv_read_bplist(utree *t, const uint8_t *d, size_t n) {
    if (n < 40 || memcmp(d, "bplist00", 8)) return -1;
    const uint8_t *tr = d + n - 32;
    bp_t b = {t, d, n, tr[6], tr[7], be(tr + 8, 8), be(tr + 16, 8), be(tr + 24, 8), 0};
    if (b.osz < 1 || b.osz > 8 || b.rsz < 1 || b.rsz > 8 || !b.count || b.count > n || b.top >= b.count ||
        b.table < 8 || b.table + b.count * (uint64_t)b.osz > n - 32)
        return -1;
    /* every reference of every array, set and dict: what is shared */
    b.uses = calloc((size_t)b.count, 1);
    if (!b.uses) return -1;
    b.uses[b.top] = 1;
    for (uint64_t o = 0; o < b.count && !b.bad; o++) {
        size_t p = (size_t)bp_off(&b, o);
        if (b.bad) break;
        uint8_t hi = b.d[p] >> 4;
        if (hi != 0xA && hi != 0xC && hi != 0xD) continue;
        size_t body;
        uint64_t len = bp_len(&b, p, &body);
        size_t refs = (size_t)len * (hi == 0xD ? 2 : 1);
        if (b.bad || len > b.count || body + refs * (size_t)b.rsz > n) { b.bad = 1; break; }
        for (size_t i = 0; i < refs; i++) {
            uint64_t r = be(d + body + i * (size_t)b.rsz, b.rsz);
            if (r < b.count && b.uses[r] < 2) b.uses[r]++;
        }
    }
    unode *root = b.bad ? NULL : un_new(t, NULL, NULL, -1, UN_OBJ);
    if (!root) { free(b.uses); return -1; }
    root->type = "plist";
    bp_obj(&b, root, NULL, -1, b.top, 0);
    free(b.uses);
    b.uses = NULL;
    if (b.bad || !root->nkids) return -1;
    unode *top = root->kids[0];
    if (top->kind == UN_OBJ || top->kind == UN_ARR) {
        root->kids = top->kids;
        root->nkids = top->nkids;
        root->kcap = top->kcap;
        root->kind = top->kind;
        for (uint32_t i = 0; i < root->nkids; i++) root->kids[i]->parent = root;
    }
    t->root = root;
    t->engine = "Property list";
    return 0;
}
