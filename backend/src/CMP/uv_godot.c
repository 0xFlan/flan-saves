/* The universal editor's Godot binary Variant reader (var_to_bytes / FileAccess.store_var), Godot 3 and 4 (uv_tree.h).
 *
 * Numbers are fixed-width little-endian (UE_LE: ints and floats in the width their header flag says, bools as a u32);
 * strings are a u32 length + UTF-8 + zeros up to 4 bytes (UE_PAD4: written again at any length, the u32 length in front
 * of a store_var frame fixed through size_at). Dictionaries and arrays count elements, so nothing else changes.
 * The two versions number their types differently: the whole file must parse as one of them, exactly. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_tree.h"

enum { T_NIL, T_BOOL, T_INT, T_FLOAT, T_STR, T_V2, T_V2I, T_R2, T_R2I, T_V3, T_V3I, T_T2D, T_V4, T_V4I, T_PLANE, T_QUAT, T_AABB, T_BASIS,
       T_T3D, T_PROJ, T_COLOR, T_SNAME, T_NPATH, T_RID, T_OBJ, T_CALLABLE, T_SIGNAL, T_DICT, T_ARRAY, T_PBYTE, T_PI32, T_PI64, T_PF32,
       T_PF64, T_PSTR, T_PV2, T_PV3, T_PCOL, T_PV4, T_BAD };

static const uint8_t G4[] = {T_NIL, T_BOOL, T_INT, T_FLOAT, T_STR, T_V2, T_V2I, T_R2, T_R2I, T_V3, T_V3I, T_T2D, T_V4, T_V4I, T_PLANE, T_QUAT,
                             T_AABB, T_BASIS, T_T3D, T_PROJ, T_COLOR, T_SNAME, T_NPATH, T_RID, T_OBJ, T_CALLABLE, T_SIGNAL, T_DICT, T_ARRAY,
                             T_PBYTE, T_PI32, T_PI64, T_PF32, T_PF64, T_PSTR, T_PV2, T_PV3, T_PCOL, T_PV4};
static const uint8_t G3[] = {T_NIL, T_BOOL, T_INT, T_FLOAT, T_STR, T_V2, T_R2, T_V3, T_T2D, T_PLANE, T_QUAT, T_AABB, T_BASIS, T_T3D, T_COLOR,
                             T_NPATH, T_RID, T_OBJ, T_DICT, T_ARRAY, T_PBYTE, T_PI32, T_PF32, T_PSTR, T_PV2, T_PV3, T_PCOL};

typedef struct {
    utree *t;
    const uint8_t *d;
    size_t n;
    int ver, build;
    size_t vals;                       /* values that are not nil: how much the file says */
    int bad;
} gv_t;

#define MAXARR 2048                    /* elements of a packed array shown one by one; more are kept as a block */
#define CNAMES "xyzw"

static const char *const NAMES[][17] = {
    [T_V2] = {"x", "y"}, [T_V2I] = {"x", "y"}, [T_R2] = {"x", "y", "width", "height"}, [T_R2I] = {"x", "y", "width", "height"},
    [T_V3] = {"x", "y", "z"}, [T_V3I] = {"x", "y", "z"}, [T_V4] = {"x", "y", "z", "w"}, [T_V4I] = {"x", "y", "z", "w"},
    [T_PLANE] = {"x", "y", "z", "d"}, [T_QUAT] = {"x", "y", "z", "w"}, [T_AABB] = {"x", "y", "z", "width", "height", "depth"},
    [T_COLOR] = {"r", "g", "b", "a"}, [T_T2D] = {"xx", "xy", "yx", "yy", "ox", "oy"},
    [T_BASIS] = {"m00", "m01", "m02", "m10", "m11", "m12", "m20", "m21", "m22"},
    [T_T3D] = {"m00", "m01", "m02", "m10", "m11", "m12", "m20", "m21", "m22", "ox", "oy", "oz"},
    [T_PROJ] = {"m00", "m01", "m02", "m03", "m10", "m11", "m12", "m13", "m20", "m21", "m22", "m23", "m30", "m31", "m32", "m33"},
};
static int ncomp(int ty) {
    switch (ty) {
    case T_V2: case T_V2I: return 2;
    case T_V3: case T_V3I: return 3;
    case T_R2: case T_R2I: case T_V4: case T_V4I: case T_PLANE: case T_QUAT: case T_COLOR: return 4;
    case T_AABB: case T_T2D: return 6;
    case T_BASIS: return 9;
    case T_T3D: return 12;
    case T_PROJ: return 16;
    default: return 0;
    }
}
static int is_int_vec(int ty) { return ty == T_V2I || ty == T_V3I || ty == T_V4I || ty == T_R2I; }
static const char *type_name(int ty) {
    static const char *const N[] = {"nil", "bool", "int", "float", "String", "Vector2", "Vector2i", "Rect2", "Rect2i", "Vector3", "Vector3i", "Transform2D", "Vector4",
                                    "Vector4i", "Plane", "Quaternion", "AABB", "Basis", "Transform3D", "Projection", "Color", "StringName", "NodePath", "RID", "Object",
                                    "Callable", "Signal", "Dictionary", "Array", "PackedByteArray", "PackedInt32Array", "PackedInt64Array", "PackedFloat32Array",
                                    "PackedFloat64Array", "PackedStringArray", "PackedVector2Array", "PackedVector3Array", "PackedColorArray", "PackedVector4Array"};
    return ty < T_BAD ? N[ty] : "?";
}

static int need(gv_t *g, size_t p, size_t k) {
    if (p > g->n || k > g->n - p) { g->bad = 1; return 0; }
    return 1;
}

static unode *leaf_num(gv_t *g, unode *parent, const char *key, int32_t index, size_t off, int width, int flt, int sign, int boolean) {
    if (!g->build) return NULL;
    unode *n = un_new(g->t, parent, key, index, boolean ? UN_BOOL : flt ? UN_FLOAT : UN_INT);
    if (!n) { g->bad = 1; return NULL; }
    const uint8_t *q = g->d + off;
    n->enc = UE_LE;
    n->width = (uint8_t)width;
    n->is_signed = (uint8_t)(sign && !boolean);
    n->off = off;
    n->end = off + (size_t)width;
    if (flt) {
        if (width == 4) { uint32_t b = rd_le32(q); float f; memcpy(&f, &b, 4); n->num = f; }
        else { uint64_t b = rd_le64(q); double x; memcpy(&x, &b, 8); n->num = x; }
    } else {
        uint64_t u = width == 4 ? rd_le32(q) : rd_le64(q);
        if (sign) { int64_t s = width == 4 ? (int32_t)u : (int64_t)u; n->inum = s; n->num = (double)s; }
        else { n->unum = u; n->inum = (long long)u; n->num = boolean ? (u != 0) : (double)u; if (boolean) n->unum = u != 0; }
    }
    if (boolean) { n->num = rd_le32(q) != 0; n->inum = (long long)n->num; }
    return n;
}

/* a String / StringName / key at *p: u32 length, UTF-8, zeros to 4. text in *s (when building), the bytes [*o, *e) */
static int gv_string(gv_t *g, size_t *p, const char **s, size_t *o, size_t *e) {
    if (!need(g, *p, 4)) return -1;
    uint32_t l = rd_le32(g->d + *p);
    size_t pad = (4 - (l & 3)) & 3;
    if (l > g->n || !need(g, *p + 4, (size_t)l + pad)) { g->bad = 1; return -1; }
    for (size_t i = 0; i < pad; i++) if (g->d[*p + 4 + l + i]) { g->bad = 1; return -1; }
    if (o) *o = *p;
    if (s && g->build) {
        char *x = rd_alloc(g->t->a, (size_t)l + 1);
        if (!x) { g->bad = 1; return -1; }
        memcpy(x, g->d + *p + 4, l);
        for (size_t i = 0; i < l; i++) if (!x[i]) x[i] = ' ';
        *s = x;
    }
    *p += 4 + l + pad;
    if (e) *e = *p;
    return 0;
}

static unode *leaf_str(gv_t *g, unode *parent, const char *key, int32_t index, size_t *p, int writable, const char *type) {
    const char *s = NULL;
    size_t o = 0, e = 0;
    if (gv_string(g, p, &s, &o, &e) < 0 || !g->build) return NULL;
    unode *n = un_new(g->t, parent, key, index, UN_STR);
    if (!n) { g->bad = 1; return NULL; }
    n->str = s;
    n->off = o;
    n->end = e;
    n->type = type;
    if (writable) n->enc = UE_PAD4; else n->readonly = 1;
    return n;
}

static int gv_value(gv_t *g, unode *parent, const char *key, int32_t index, size_t *p, size_t end, int depth, unode **out);

/* a dictionary key as the name of its value */
static const char *key_name(gv_t *g, size_t at, size_t kend, uint32_t ord) {
    if (!g->build) return NULL;
    uint32_t h = rd_le32(g->d + at);
    int ty = (h & 0xffff) < (g->ver == 4 ? sizeof G4 : sizeof G3) ? (g->ver == 4 ? G4 : G3)[h & 0xffff] : T_BAD;
    if (ty == T_STR || ty == T_SNAME) {
        uint32_t l = rd_le32(g->d + at + 4);
        if (l > 0 && at + 8 + l <= kend) {
            char *x = rd_alloc(g->t->a, (size_t)l + 1);
            if (x) { memcpy(x, g->d + at + 8, l); for (uint32_t i = 0; i < l; i++) if (!x[i] || (uint8_t)x[i] < 32) x[i] = ' '; return x; }
        }
    } else if (ty == T_INT) {
        long long v = (h >> 16) & 1 ? (long long)(int64_t)rd_le64(g->d + at + 4) : (long long)(int32_t)rd_le32(g->d + at + 4);
        return rd_printf(g->t->a, "%lld", v);
    }
    return rd_printf(g->t->a, "key %u", ord + 1);
}

static const char *uniq(gv_t *g, unode *parent, const char *k) {
    if (!g->build || !parent) return k;
    int seen = 0;
    for (uint32_t i = 0; i < parent->nkids; i++) if (parent->kids[i]->key && !strncmp(parent->kids[i]->key, k, strlen(k)) && (!parent->kids[i]->key[strlen(k)] || parent->kids[i]->key[strlen(k)] == '#')) seen++;
    return seen ? rd_printf(g->t->a, "%s#%d", k, seen + 1) : k;
}

static int typed_info(gv_t *g, int kind, size_t *p) {
    if (kind == 1) { if (!need(g, *p, 4)) return -1; uint32_t t = rd_le32(g->d + *p); if ((t & 0xffff) > 40) { g->bad = 1; return -1; } *p += 4; return 0; }
    if (kind == 2 || kind == 3) return gv_string(g, p, NULL, NULL, NULL);
    return 0;
}

static int gv_value(gv_t *g, unode *parent, const char *key, int32_t index, size_t *p, size_t end, int depth, unode **out) {
    if (depth > 32 || *p + 4 > end) { g->bad = 1; return -1; }
    uint32_t hdr = rd_le32(g->d + *p);
    uint32_t tn = hdr & 0xffff, fl = hdr >> 16;
    size_t at = *p;
    int ty = tn < (g->ver == 4 ? sizeof G4 : sizeof G3) ? (g->ver == 4 ? G4 : G3)[tn] : T_BAD;
    if (ty == T_BAD) { g->bad = 1; return -1; }
    *p += 4;
    int w64 = (int)(fl & 1);
    unode *n = NULL;
    if (out) *out = NULL;
    if (ty != T_NIL) g->vals++;
    if (g->vals > 4000000) { g->bad = 1; return -1; }
    switch (ty) {
    case T_NIL:
        if (g->build) { n = un_new(g->t, parent, key, index, UN_NULL); if (!n) { g->bad = 1; return -1; } n->off = at; n->type = "nil"; }
        break;
    case T_BOOL:
        if (!need(g, *p, 4) || rd_le32(g->d + *p) > 1) { g->bad = 1; return -1; }
        n = leaf_num(g, parent, key, index, *p, 4, 0, 0, 1);
        *p += 4;
        break;
    case T_INT: {
        int w = w64 ? 8 : 4;
        if (!need(g, *p, (size_t)w)) return -1;
        n = leaf_num(g, parent, key, index, *p, w, 0, 1, 0);
        *p += (size_t)w;
        break;
    }
    case T_FLOAT: {
        int w = w64 ? 8 : 4;
        if (!need(g, *p, (size_t)w)) return -1;
        n = leaf_num(g, parent, key, index, *p, w, 1, 1, 0);
        *p += (size_t)w;
        break;
    }
    case T_STR: case T_SNAME:
        n = leaf_str(g, parent, key, index, p, 1, ty == T_STR ? NULL : "StringName");
        break;
    case T_NPATH: {
        if (!need(g, *p, 4)) return -1;
        uint32_t c0 = rd_le32(g->d + *p);
        size_t start = *p;
        char *txt = NULL;
        if (c0 & 0x80000000u) {
            if (!need(g, *p, 12)) return -1;
            uint32_t nn = c0 & 0x7fffffffu, sn = rd_le32(g->d + *p + 4), fl2 = rd_le32(g->d + *p + 8);
            *p += 12;
            if (nn > 4096 || sn > 4096 || fl2 > 1) { g->bad = 1; return -1; }
            for (uint32_t i = 0; i < nn + sn; i++) {
                const char *s = NULL;
                if (gv_string(g, p, &s, NULL, NULL) < 0) return -1;
                if (g->build && s) txt = txt ? rd_printf(g->t->a, "%s%s%s", txt, i == nn ? ":" : i ? "/" : "", s) : (char *)s;
            }
            if (g->build && fl2 && txt) txt = rd_printf(g->t->a, "/%s", txt);
        } else {
            const char *s = NULL;
            if (gv_string(g, p, &s, NULL, NULL) < 0) return -1;
            txt = (char *)s;
        }
        if (g->build) {
            n = un_new(g->t, parent, key, index, UN_STR);
            if (!n) { g->bad = 1; return -1; }
            n->str = txt ? txt : "";
            n->off = start;
            n->end = *p;
            n->readonly = 1;
            n->type = "NodePath";
        }
        break;
    }
    case T_RID:
        if (!need(g, *p, 8)) return -1;
        if (g->build) { n = un_new(g->t, parent, key, index, UN_OPAQUE); if (!n) { g->bad = 1; return -1; } n->off = *p; n->end = *p + 8; n->str = "RID"; }
        *p += 8;
        break;
    case T_CALLABLE: case T_SIGNAL:
        if (g->build) { n = un_new(g->t, parent, key, index, UN_OPAQUE); if (!n) { g->bad = 1; return -1; } n->off = at; n->end = *p; n->str = type_name(ty); }
        break;
    case T_OBJ: {
        if (fl & 1) {                                       /* an object by id */
            if (!need(g, *p, 8)) return -1;
            if (g->build) { n = un_new(g->t, parent, key, index, UN_OPAQUE); if (!n) { g->bad = 1; return -1; } n->off = *p; n->end = *p + 8; n->str = "Object (id)"; }
            *p += 8;
            break;
        }
        const char *cls = NULL;
        if (!need(g, *p, 4)) return -1;
        int null_obj = rd_le32(g->d + *p) == 0;
        if (gv_string(g, p, &cls, NULL, NULL) < 0) return -1;
        if (g->build) {
            n = un_new(g->t, parent, key, index, UN_OBJ);
            if (!n) { g->bad = 1; return -1; }
            n->off = at;
            n->type = cls && *cls ? cls : "null Object";
        }
        if (null_obj) break;                                /* an empty class name is a null object: no properties */
        if (!need(g, *p, 4)) return -1;
        uint32_t pc = rd_le32(g->d + *p);
        *p += 4;
        if (pc > (g->n - *p) / 8) { g->bad = 1; return -1; }
        for (uint32_t i = 0; i < pc; i++) {
            const char *pn = NULL;
            if (gv_string(g, p, &pn, NULL, NULL) < 0) return -1;
            if (gv_value(g, n, g->build ? uniq(g, n, pn && *pn ? pn : "property") : NULL, -1, p, end, depth + 1, NULL) < 0) return -1;
        }
        break;
    }
    case T_DICT: {
        if (!need(g, *p, 4)) return -1;
        int kk = 0, vk = 0;
        if (g->ver == 4) { kk = (int)(fl & 3); vk = (int)((fl >> 2) & 3); }
        if (typed_info(g, kk, p) < 0 || typed_info(g, vk, p) < 0) return -1;
        if (!need(g, *p, 4)) return -1;
        uint32_t c = rd_le32(g->d + *p) & 0x7fffffffu;
        *p += 4;
        if (c > (end - *p) / 8) { g->bad = 1; return -1; }
        if (g->build) { n = un_new(g->t, parent, key, index, UN_OBJ); if (!n) { g->bad = 1; return -1; } n->off = at; n->type = "Dictionary"; }
        for (uint32_t i = 0; i < c; i++) {
            size_t ks = *p;
            int sb = g->build;
            g->build = 0;
            int kr = gv_value(g, NULL, NULL, -1, p, end, depth + 1, NULL);
            g->build = sb;
            if (kr < 0) return -1;
            const char *kn = g->build ? key_name(g, ks, *p, i) : NULL;
            if (gv_value(g, n, g->build ? uniq(g, n, kn) : NULL, -1, p, end, depth + 1, NULL) < 0) return -1;
        }
        break;
    }
    case T_ARRAY: {
        if (!need(g, *p, 4)) return -1;
        if (g->ver == 4 && typed_info(g, (int)(fl & 3), p) < 0) return -1;
        if (!need(g, *p, 4)) return -1;
        uint32_t c = rd_le32(g->d + *p) & 0x7fffffffu;
        *p += 4;
        if (c > (end - *p) / 4) { g->bad = 1; return -1; }
        if (g->build) { n = un_new(g->t, parent, key, index, UN_ARR); if (!n) { g->bad = 1; return -1; } n->off = at; n->type = "Array"; }
        for (uint32_t i = 0; i < c; i++) if (gv_value(g, n, NULL, (int32_t)i, p, end, depth + 1, NULL) < 0) return -1;
        break;
    }
    case T_PBYTE: {
        if (!need(g, *p, 4)) return -1;
        uint32_t l = rd_le32(g->d + *p);
        size_t pad = (4 - (l & 3)) & 3;
        if (l > g->n || !need(g, *p + 4, (size_t)l + pad)) { g->bad = 1; return -1; }
        if (g->build) { n = un_new(g->t, parent, key, index, UN_OPAQUE); if (!n) { g->bad = 1; return -1; } n->off = *p; n->end = *p + 4 + l + pad; n->str = rd_printf(g->t->a, "PackedByteArray, %u bytes", l); }
        *p += 4 + l + pad;
        break;
    }
    case T_PI32: case T_PI64: case T_PF32: case T_PF64: {
        if (!need(g, *p, 4)) return -1;
        uint32_t c = rd_le32(g->d + *p);
        int w = (ty == T_PI32 || ty == T_PF32) ? 4 : 8, flt = ty == T_PF32 || ty == T_PF64;
        if (c > g->n / (size_t)w || !need(g, *p + 4, (size_t)c * (size_t)w)) { g->bad = 1; return -1; }
        if (g->build) {
            if (c <= MAXARR) {
                n = un_new(g->t, parent, key, index, UN_ARR);
                if (!n) { g->bad = 1; return -1; }
                n->off = at;
                n->type = type_name(ty);
                for (uint32_t i = 0; i < c; i++) leaf_num(g, n, NULL, (int32_t)i, *p + 4 + (size_t)i * (size_t)w, w, flt, 1, 0);
            } else {
                n = un_new(g->t, parent, key, index, UN_OPAQUE);
                if (!n) { g->bad = 1; return -1; }
                n->off = *p;
                n->end = *p + 4 + (size_t)c * (size_t)w;
                n->str = rd_printf(g->t->a, "%s, %u values", type_name(ty), c);
            }
        }
        *p += 4 + (size_t)c * (size_t)w;
        break;
    }
    case T_PSTR: {
        if (!need(g, *p, 4)) return -1;
        uint32_t c = rd_le32(g->d + *p);
        *p += 4;
        if (c > (end - *p) / 4) { g->bad = 1; return -1; }
        if (g->build) { n = un_new(g->t, parent, key, index, UN_ARR); if (!n) { g->bad = 1; return -1; } n->off = at; n->type = "PackedStringArray"; }
        for (uint32_t i = 0; i < c; i++) {
            unode *e = leaf_str(g, n, NULL, (int32_t)i, p, 1, NULL);
            if (g->bad) return -1;
            (void)e;
        }
        break;
    }
    case T_PV2: case T_PV3: case T_PCOL: case T_PV4: {
        if (!need(g, *p, 4)) return -1;
        uint32_t c = rd_le32(g->d + *p);
        int k = ty == T_PV2 ? 2 : ty == T_PV3 ? 3 : 4, w = ty == T_PCOL ? 4 : (w64 ? 8 : 4);
        size_t each = (size_t)k * (size_t)w;
        if (c > g->n / each || !need(g, *p + 4, (size_t)c * each)) { g->bad = 1; return -1; }
        if (g->build) {
            if (c <= 512) {
                n = un_new(g->t, parent, key, index, UN_ARR);
                if (!n) { g->bad = 1; return -1; }
                n->off = at;
                n->type = type_name(ty);
                int sub = ty == T_PV2 ? T_V2 : ty == T_PV3 ? T_V3 : ty == T_PCOL ? T_COLOR : T_V4;
                for (uint32_t i = 0; i < c; i++) {
                    unode *e = un_new(g->t, n, NULL, (int32_t)i, UN_OBJ);
                    if (!e) { g->bad = 1; return -1; }
                    e->type = type_name(sub);
                    for (int q = 0; q < k; q++) leaf_num(g, e, NAMES[sub][q], -1, *p + 4 + (size_t)i * each + (size_t)q * (size_t)w, w, 1, 1, 0);
                }
            } else {
                n = un_new(g->t, parent, key, index, UN_OPAQUE);
                if (!n) { g->bad = 1; return -1; }
                n->off = *p;
                n->end = *p + 4 + (size_t)c * each;
                n->str = rd_printf(g->t->a, "%s, %u values", type_name(ty), c);
            }
        }
        *p += 4 + (size_t)c * each;
        break;
    }
    default: {
        int k = ncomp(ty);
        if (!k) { g->bad = 1; return -1; }
        int ints = is_int_vec(ty), w = ty == T_COLOR ? 4 : ints ? 4 : (w64 ? 8 : 4);
        if (!need(g, *p, (size_t)k * (size_t)w)) return -1;
        if (g->build) {
            n = un_new(g->t, parent, key, index, UN_OBJ);
            if (!n) { g->bad = 1; return -1; }
            n->off = at;
            n->type = type_name(ty);
            for (int q = 0; q < k; q++) leaf_num(g, n, NAMES[ty][q], -1, *p + (size_t)q * (size_t)w, w, !ints, 1, 0);
        }
        *p += (size_t)k * (size_t)w;
    }
    }
    if (g->bad) return -1;
    if (n && (n->kind == UN_OBJ || n->kind == UN_ARR || n->kind == UN_NULL)) n->end = *p;
    if (out) *out = n;
    return 0;
}

/* all variants of the file (bare, or each behind its u32 length): 0 ok; *nv how many. root NULL: only checked */
static int gv_run(gv_t *g, int prefixed, uint32_t *nv, unode *root) {
    size_t p = 0;
    uint32_t cnt = 0;
    g->vals = 0;
    g->bad = 0;
    while (p < g->n) {
        size_t pre = p, e = g->n;
        if (prefixed) {
            if (p + 8 > g->n) return -1;
            uint32_t l = rd_le32(g->d + p);
            p += 4;
            if (l < 4 || l > g->n - p) return -1;
            e = p + l;
        }
        if (++cnt > 64) return -1;
        unode *vn = NULL;
        char nm[24];
        snprintf(nm, sizeof nm, "variant %u", cnt);
        if (gv_value(g, root, g->build && root ? rd_strdup(g->t->a, nm) : NULL, -1, &p, e, 0, &vn) < 0) return -1;
        if (prefixed && p != e) return -1;
        if (vn && prefixed) vn->size_at = (int64_t)pre;
    }
    *nv = cnt;
    return cnt ? 0 : -1;
}

int uv_read_godotvar(utree *t, const uint8_t *d, size_t n) {
    if (n < 12 || n > 64u * 1024 * 1024) return -1;
    size_t zeros = 0, m = n < 4096 ? n : 4096;
    for (size_t i = 0; i < m; i++) zeros += !d[i];
    if (zeros == m) return -1;
    for (int ver = 4; ver >= 3; ver--)
        for (int prefixed = 0; prefixed < 2; prefixed++) {
            gv_t g = {t, d, n, ver, 0, 0, 0};
            uint32_t nv = 0;
            if (gv_run(&g, prefixed, &nv, NULL) < 0 || g.vals < 2) continue;
            /* it parses exactly: one dictionary / array is the root itself, anything else goes under a root */
            gv_t b = {t, d, n, ver, 1, 0, 0};
            uint32_t first = rd_le32(d + (prefixed ? 4 : 0)) & 0xffff;
            int ty = first < (ver == 4 ? sizeof G4 : sizeof G3) ? (ver == 4 ? G4 : G3)[first] : T_BAD;
            t->engine = ver == 4 ? "Godot 4" : "Godot 3";
            if (nv == 1 && (ty == T_DICT || ty == T_ARRAY)) {
                size_t p = prefixed ? 4 : 0;
                unode *vn = NULL;
                if (gv_value(&b, NULL, NULL, -1, &p, n, 0, &vn) < 0 || !vn) return -1;
                if (prefixed) vn->size_at = 0;
                t->root = vn;
                return 0;
            }
            unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
            if (!root) return -1;
            if (gv_run(&b, prefixed, &nv, root) < 0) return -1;
            t->root = root;
            return 0;
        }
    return -1;
}
