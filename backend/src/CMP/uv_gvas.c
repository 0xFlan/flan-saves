/* Unreal Engine GVAS saves for the universal editor: a tolerant reader (see uv_tree.h).
 *
 * Reads the header of every engine version (UE4: save game versions 1 and 2; UE5: version 3 with the UE5 package
 * version, custom versions in the optimized format, any branch name) and both property tag layouts:
 *   - UE4 and UE5 before 5.4: name, type, size, array index, the type's header (struct name and guid, bool value, enum
 *     name, inner type, key and value types), the property guid flag, and from UE5 package version 1011 the
 *     extension byte;
 *   - UE5 5.4 and later (package version 1012+): name, the complete type name (a small tree: StructProperty(Vector(
 *     /Script/CoreUObject))), size, a flags byte (array index, guid, extensions, the bool's value in bit 0x10).
 * Every value whose layout is fully understood becomes a node with its offset; a property that doesn't read exactly
 * to its declared size is kept as an opaque node and skipped by its size, so one unknown property never takes the
 * rest of the file with it. Only numbers and booleans are writable (same width, in place); strings are shown. */
#include <stdio.h>
#include <string.h>

#include "uv_tree.h"

typedef struct ptype ptype;
struct ptype {
    const char *name;
    ptype *params;
    int np;
};

typedef struct {
    utree *t;
    const uint8_t *b;
    size_t n;
    int ext, complete, lwc;
    int soft3;          /* soft object paths are package, asset, sub path (UE5 1007+) */
    int depth;
} gr;

#define MAX_DEPTH 48

static int u8at(gr *g, size_t *p, size_t end, uint8_t *v) {
    if (*p + 1 > end) return -1;
    *v = g->b[(*p)++];
    return 0;
}
static int i32at(gr *g, size_t *p, size_t end, int32_t *v) {
    if (end < 4 || *p > end - 4) return -1;
    *v = (int32_t)rd_le32(g->b + *p);
    *p += 4;
    return 0;
}

/* FString: length (with the NUL; negative: UTF-16 units), text. Strict: the terminator must be there. */
static int fstr(gr *g, size_t *p, size_t end, const char **out) {
    int32_t len;
    size_t at = *p;
    if (i32at(g, &at, end, &len) < 0) return -1;
    if (len == 0) { *out = ""; *p = at; return 0; }
    if (len > 0) {
        if (len > (1 << 22) || (size_t)len > end - at || g->b[at + (size_t)len - 1] != 0) return -1;
        *out = rd_strndup(g->t->a, (const char *)g->b + at, (size_t)len - 1);
        *p = at + (size_t)len;
        return *out ? 0 : -1;
    }
    if (len < -(1 << 21)) return -1;
    size_t units = (size_t)(-(int64_t)len);
    if (units * 2 > end - at || g->b[at + units * 2 - 2] || g->b[at + units * 2 - 1]) return -1;
    char *s = rd_alloc(g->t->a, units * 3 + 1);
    if (!s) return -1;
    size_t w = 0;
    for (size_t i = 0; i + 1 < units; i++) {
        uint32_t u = (uint32_t)g->b[at + 2 * i] | ((uint32_t)g->b[at + 2 * i + 1] << 8);
        if (u >= 0xD800 && u < 0xDC00 && i + 2 < units) {
            uint32_t lo = (uint32_t)g->b[at + 2 * i + 2] | ((uint32_t)g->b[at + 2 * i + 3] << 8);
            if (lo >= 0xDC00 && lo < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); i++; }
        }
        if (u < 0x80) s[w++] = (char)u;
        else if (u < 0x800) { s[w++] = (char)(0xC0 | (u >> 6)); s[w++] = (char)(0x80 | (u & 0x3F)); }
        else if (u < 0x10000) { s[w++] = (char)(0xE0 | (u >> 12)); s[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); s[w++] = (char)(0x80 | (u & 0x3F)); }
        else { s[w++] = (char)(0xF0 | (u >> 18)); s[w++] = (char)(0x80 | ((u >> 12) & 0x3F)); s[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); s[w++] = (char)(0x80 | (u & 0x3F)); }
    }
    s[w] = 0;
    *out = s;
    *p = at + units * 2;
    return 0;
}

static int is(const char *a, const char *b) { return a && b && !strcmp(a, b); }

/* UE5.4 type names: name, the number of parameters, the parameters */
static int typename_at(gr *g, size_t *p, size_t end, ptype *ty, int depth) {
    int32_t np;
    if (depth > 8 || fstr(g, p, end, &ty->name) < 0 || i32at(g, p, end, &np) < 0 || np < 0 || np > 8) return -1;
    ty->np = np;
    ty->params = np ? rd_alloc(g->t->a, (size_t)np * sizeof *ty->params) : NULL;
    if (np && !ty->params) return -1;
    for (int i = 0; i < np; i++) if (typename_at(g, p, end, &ty->params[i], depth + 1) < 0) return -1;
    return 0;
}

static ptype mk(gr *g, const char *name, const char *p0, const char *p1) {
    ptype t = {name, NULL, 0};
    int n = (p0 ? 1 : 0) + (p1 ? 1 : 0);
    if (n) {
        t.params = rd_alloc(g->t->a, (size_t)n * sizeof *t.params);
        if (t.params) {
            if (p0) t.params[t.np++] = (ptype){p0, NULL, 0};
            if (p1) t.params[t.np++] = (ptype){p1, NULL, 0};
        }
    }
    return t;
}
static const char *param(const ptype *t, int i) { return t && i < t->np ? t->params[i].name : NULL; }

/* ---------------------------------------------------------------- leaves */
static unode *leaf_num(gr *g, unode *parent, const char *key, int32_t index, size_t off, int width, int sign, int flt) {
    unode *n = un_new(g->t, parent, key, index, flt ? UN_FLOAT : UN_INT);
    if (!n) return NULL;
    const uint8_t *q = g->b + off;
    n->enc = UE_LE;
    n->width = (uint8_t)width;
    n->is_signed = (uint8_t)sign;
    n->off = off;
    n->end = off + (size_t)width;
    if (flt) {
        if (width == 4) { uint32_t b = rd_le32(q); float f; memcpy(&f, &b, 4); n->num = f; }
        else { uint64_t b = rd_le64(q); double d; memcpy(&d, &b, 8); n->num = d; }
    } else {
        uint64_t u = width == 1 ? q[0] : width == 2 ? (uint64_t)(q[0] | q[1] << 8) : width == 4 ? rd_le32(q) : rd_le64(q);
        if (sign) {
            int64_t s = width == 1 ? (int8_t)u : width == 2 ? (int16_t)u : width == 4 ? (int32_t)u : (int64_t)u;
            n->inum = s;
            n->num = (double)s;
        } else {
            n->unum = u;
            n->inum = (long long)u;
            n->num = (double)u;
        }
    }
    return n;
}

static unode *leaf_str(gr *g, unode *parent, const char *key, int32_t index, const char *s, size_t off, size_t end) {
    unode *n = un_new(g->t, parent, key, index, UN_STR);
    if (!n) return NULL;
    n->str = s;
    n->off = off;
    n->end = end;
    n->readonly = 1;
    return n;
}
/* one FString exactly [off, end): text that can change, every size around it fixed when it does */
static void writable_str(unode *n) { n->readonly = 0; n->enc = UE_FSTR; }
/* a soft object path of nstr strings whose last (the sub path, [sub, end)) is empty: the path can change */
static void soft_writable(unode *n, int nstr, const char *subpath, size_t sub, size_t end) {
    if (!subpath || *subpath || end <= sub || end - sub > 8 || !n->str || n->str[0] != '/') return;
    if (nstr == 2 && strchr(n->str, ':')) return;
    n->readonly = 0;
    n->enc = UE_SOFT;
    n->width = (uint8_t)nstr;
    n->decimals = (uint8_t)(end - sub);
}

static void opaque(gr *g, unode *n, const char *what, size_t off, size_t end) {
    n->kind = UN_OPAQUE;
    n->nkids = 0;
    n->str = what;
    n->off = off;
    n->end = end;
    (void)g;
}

/* ---------------------------------------------------------------- structs with a binary layout */
static int scalar_width(const char *type, int *sign, int *flt) {
    *sign = 1;
    *flt = 0;
    if (is(type, "IntProperty")) return 4;
    if (is(type, "Int64Property")) return 8;
    if (is(type, "Int16Property")) return 2;
    if (is(type, "Int8Property")) return 1;
    if (is(type, "UInt32Property")) { *sign = 0; return 4; }
    if (is(type, "UInt64Property")) { *sign = 0; return 8; }
    if (is(type, "UInt16Property")) { *sign = 0; return 2; }
    if (is(type, "FloatProperty")) { *flt = 1; return 4; }
    if (is(type, "DoubleProperty")) { *flt = 1; return 8; }
    return 0;
}

/* a known struct of fixed size: its fields as leaves; 0 ok, -1 not one of these (or not this size) */
static int binary_struct(gr *g, const char *sname, unode *n, size_t p, size_t end) {
    size_t sz = end - p;
    static const char *const XYZ[] = {"X", "Y", "Z", "W"};
    static const char *const PYR[] = {"Pitch", "Yaw", "Roll"};
    static const char *const RGBA[] = {"R", "G", "B", "A"};
    static const char *const BGRA[] = {"B", "G", "R", "A"};
    const char *const *names = NULL;
    int count = 0, fw = 0, flt = 1, sign = 1;
    if (is(sname, "Vector") || is(sname, "Vector3f") || is(sname, "Vector3d")) { names = XYZ; count = 3; }
    else if (is(sname, "Vector2D") || is(sname, "Vector2f")) { names = XYZ; count = 2; }
    else if (is(sname, "Vector4") || is(sname, "Quat") || is(sname, "Plane") || is(sname, "Vector4f") || is(sname, "Quat4f")) { names = XYZ; count = 4; }
    else if (is(sname, "Rotator") || is(sname, "Rotator3f")) { names = PYR; count = 3; }
    else if (is(sname, "LinearColor")) { names = RGBA; count = 4; fw = 4; }
    else if (is(sname, "Color")) { names = BGRA; count = 4; fw = 1; flt = 0; sign = 0; }
    else if (is(sname, "IntPoint")) { names = XYZ; count = 2; fw = 4; flt = 0; }
    else if (is(sname, "IntVector")) { names = XYZ; count = 3; fw = 4; flt = 0; }
    else if (is(sname, "DateTime") || is(sname, "Timespan")) {
        if (sz != 8) return -1;
        n->kind = UN_OBJ;
        unode *l = leaf_num(g, n, "Ticks", -1, p, 8, 1, 0);
        if (l) l->type = sname;
        return 0;
    } else if (is(sname, "Guid")) {
        if (sz != 16) return -1;
        char hex[40];
        for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02X", g->b[p + i]);
        opaque(g, n, rd_strdup(g->t->a, hex), p, end);
        return 0;
    } else {
        return -1;
    }
    if (!fw) {
        if (sz == (size_t)count * 4) fw = 4;
        else if (sz == (size_t)count * 8) fw = 8;
        else return -1;
    }
    if (sz != (size_t)count * (size_t)fw) return -1;
    n->kind = UN_OBJ;
    for (int i = 0; i < count; i++) leaf_num(g, n, names[i], -1, p + (size_t)i * (size_t)fw, fw, sign, flt);
    return 0;
}

static size_t binary_struct_size(gr *g, const char *sname) {
    int d = g->lwc ? 8 : 4;
    if (is(sname, "Vector") || is(sname, "Rotator")) return 3 * (size_t)d;
    if (is(sname, "Vector2D")) return 2 * (size_t)d;
    if (is(sname, "Vector4") || is(sname, "Quat") || is(sname, "Plane")) return 4 * (size_t)d;
    if (is(sname, "LinearColor")) return 16;
    if (is(sname, "Color")) return 4;
    if (is(sname, "IntPoint") || is(sname, "DateTime") || is(sname, "Timespan")) return 8;
    if (is(sname, "IntVector")) return 12;
    if (is(sname, "Guid")) return 16;
    return 0;
}

/* ---------------------------------------------------------------- property lists */
static int read_props(gr *g, size_t *p, size_t end, unode *parent, int until_end);
static int read_value(gr *g, const ptype *ty, unode *n, size_t p, size_t end);
static int header(gr *g, size_t start, size_t end, size_t *p, int *ue5, char *eng, size_t eng_sz, const char **cls);

/* one element of an array / set / map of a given inner type; *p advanced. Elements of variable size (strings,
 * structs) are read in sequence. */
static int read_elem(gr *g, const ptype *inner, unode *parent, const char *key, int32_t index, size_t *p, size_t end,
                     const char *struct_name, size_t fixed) {
    const char *it = inner->name;
    int sign, flt;
    int w = scalar_width(it, &sign, &flt);
    if (w) {
        if (*p + (size_t)w > end) return -1;
        if (!leaf_num(g, parent, key, index, *p, w, sign, flt)) return -1;
        *p += (size_t)w;
        return 0;
    }
    if (is(it, "BoolProperty")) {
        if (*p + 1 > end) return -1;
        unode *n = un_new(g->t, parent, key, index, UN_BOOL);
        if (!n) return -1;
        n->enc = UE_BOOLBYTE;
        n->off = *p;
        n->end = *p + 1;
        n->num = g->b[*p] != 0;
        n->inum = g->b[*p];
        *p += 1;
        return 0;
    }
    if (is(it, "ByteProperty") && fixed == 1) {
        if (*p + 1 > end) return -1;
        unode *n = leaf_num(g, parent, key, index, *p, 1, 0, 0);
        *p += 1;
        return n ? 0 : -1;
    }
    if (is(it, "StrProperty") || is(it, "NameProperty") || is(it, "EnumProperty") || is(it, "ObjectProperty") ||
        is(it, "ByteProperty") || is(it, "ClassProperty") || is(it, "WeakObjectProperty") || is(it, "InterfaceProperty")) {
        const char *s;
        size_t at = *p;
        if (fstr(g, p, end, &s) < 0) return -1;
        unode *l = leaf_str(g, parent, key, index, s, at, *p);
        if (!l) return -1;
        writable_str(l);
        return 0;
    }
    if (is(it, "SoftObjectProperty") || is(it, "SoftClassProperty")) {
        const char *a, *b2;
        size_t at = *p;
        if (fstr(g, p, end, &a) < 0) return -1;
        size_t sub = *p;
        if (fstr(g, p, end, &b2) < 0) return -1;
        /* UE5: package, asset, sub path */
        size_t save = *p;
        const char *c3 = NULL;
        if (g->soft3) { sub = *p; if (fstr(g, p, end, &c3) < 0) { *p = save; c3 = NULL; } }
        unode *l = leaf_str(g, parent, key, index, *b2 && *a ? rd_printf(g->t->a, "%s.%s", a, b2) : a, at, *p);
        if (!l) return -1;
        soft_writable(l, c3 ? 3 : 2, c3 ? c3 : b2, sub, *p);
        return 0;
    }
    if (is(it, "StructProperty")) {
        unode *n = un_new(g->t, parent, key, index, UN_OBJ);
        if (!n) return -1;
        n->type = struct_name;
        size_t bs = struct_name ? binary_struct_size(g, struct_name) : 0;
        if (fixed && fixed != (size_t)-1) {
            if (*p + fixed > end || binary_struct(g, struct_name, n, *p, *p + fixed) < 0) return -1;
            *p += fixed;
            return 0;
        }
        if (bs && *p + bs <= end && fixed != (size_t)-1) {
            /* a native struct (no tags) */
            size_t save = *p;
            if (binary_struct(g, struct_name, n, *p, *p + bs) == 0) { *p += bs; return 0; }
            *p = save;
        }
        n->off = *p;
        if (read_props(g, p, end, n, 0) < 0) return -1;
        n->end = *p;
        return 0;
    }
    return -1;
}

static int read_array(gr *g, const ptype *ty, unode *n, size_t p, size_t end, int is_set) {
    int32_t count;
    if (is_set) {
        int32_t rm;
        if (i32at(g, &p, end, &rm) < 0 || rm != 0) return -1;   /* removed keys: not in saves */
    }
    size_t count_at = p;
    if (i32at(g, &p, end, &count) < 0 || count < 0 || (size_t)count > end - p + 1) return -1;
    const ptype *inner = ty->np ? &ty->params[0] : NULL;
    if (!inner || !inner->name) return -1;
    n->kind = UN_ARR;
    n->type = inner->name;
    const char *sname = NULL;
    size_t fixed = 0;
    if (is(inner->name, "StructProperty")) {
        sname = param(inner, 0);
        if (!g->complete && !is_set) {
            /* UE4 / early UE5: the elements' tag */
            const char *nm, *tp;
            int32_t sz, ix;
            uint8_t hg;
            if (fstr(g, &p, end, &nm) < 0 || fstr(g, &p, end, &tp) < 0 || !is(tp, "StructProperty")) return -1;
            n->size2_at = (int64_t)p;
            if (i32at(g, &p, end, &sz) < 0 || i32at(g, &p, end, &ix) < 0 || fstr(g, &p, end, &sname) < 0)
                return -1;
            if (p + 16 > end) return -1;
            p += 16;
            if (u8at(g, &p, end, &hg) < 0) return -1;
            if (hg) { if (p + 16 > end) return -1; p += 16; }
            if (g->ext) { uint8_t ex; if (u8at(g, &p, end, &ex) < 0 || ex) return -1; }
            if (sz < 0 || (size_t)sz != end - p) return -1;
            size_t bs = binary_struct_size(g, sname);
            if (count && (size_t)sz % (size_t)count == 0) {
                size_t each = (size_t)sz / (size_t)count;
                int sign, flt;
                (void)sign; (void)flt;
                if (bs || each == 12 || each == 24 || each == 16 || each == 32) {
                    /* fixed-size elements, if the struct is one we know */
                    unode probe = {0};
                    if (binary_struct(g, sname, &probe, p, p + each) == 0) fixed = each;
                }
            }
            if (!fixed) fixed = (size_t)-1;    /* tagged elements */
        }
    } else if (is(inner->name, "ByteProperty")) {
        fixed = end - p == (size_t)count ? 1 : 0;
        if (fixed == 1 && count > 64 && !memcmp(g->b + p, "GVAS", 4)) {
            /* a whole save inside a byte array (UE5 games that keep sub-saves): its values in place, at their offsets */
            size_t q;
            int ue5n;
            char eng[64];
            const char *cls;
            uint32_t before = n->nkids;
            if (header(g, p, end, &q, &ue5n, eng, sizeof eng, &cls) == 0) {
                n->kind = UN_OBJ;
                n->type = cls;
                if (read_props(g, &q, end, n, 0) == 0 && n->nkids > before) { n->count_at = (int64_t)count_at; return 0; }
                n->nkids = 0;
            }
        }
        if (fixed == 1 && count > 64) {
            /* a byte blob: often an object saved as its own property list (Ready or Not's ObjectBytes) */
            size_t q = p;
            uint32_t before = n->nkids;
            n->kind = UN_OBJ;
            n->type = "embedded";
            if (read_props(g, &q, end, n, 0) == 0 && n->nkids > before) { n->count_at = (int64_t)count_at; return 0; }
            n->nkids = 0;
            opaque(g, n, rd_printf(g->t->a, "%d bytes", count), p, end);
            return 0;
        }
    }
    for (int32_t i = 0; i < count; i++) {
        if (g->t->count >= g->t->limit) { g->t->truncated = 1; return 0; }
        if (read_elem(g, inner, n, NULL, i, &p, end, sname, fixed) < 0) return -1;
    }
    return p == end ? 0 : -1;
}

static const char *key_text(gr *g, unode *k) {
    if (!k) return NULL;
    if (k->kind == UN_STR) return k->str;
    if (k->kind == UN_INT) return rd_printf(g->t->a, "%lld", k->inum);
    return NULL;
}

static int read_map(gr *g, const ptype *ty, unode *n, size_t p, size_t end) {
    int32_t rm, count;
    if (ty->np < 2) return -1;
    const ptype *kt = &ty->params[0], *vt = &ty->params[1];
    if (i32at(g, &p, end, &rm) < 0 || rm != 0 || i32at(g, &p, end, &count) < 0 || count < 0 || (size_t)count > end - p) return -1;
    n->kind = UN_OBJ;
    n->type = "MapProperty";
    unode scratch = {0};
    for (int32_t i = 0; i < count; i++) {
        if (g->t->count >= g->t->limit) { g->t->truncated = 1; return 0; }
        /* the key first, into scratch */
        scratch.nkids = 0;
        size_t kp = p;
        const char *ksname = param(kt, 0);
        size_t kfixed = 0;
        if (is(kt->name, "StructProperty") && !ksname) {
            /* UE4 doesn't say which struct a key is: a property list, else a Guid */
            size_t save = p;
            unode *tmp = un_new(g->t, &scratch, NULL, 0, UN_OBJ);
            if (!tmp || read_props(g, &p, end, tmp, 0) < 0) { p = save; ksname = "Guid"; kfixed = 16; scratch.nkids = 0; }
            else { kfixed = 0; goto have_key; }
        }
        if (read_elem(g, kt, &scratch, NULL, 0, &p, end, ksname, kfixed) < 0) return -1;
    have_key:;
        unode *k = scratch.nkids ? scratch.kids[0] : NULL;
        const char *kt_text = key_text(g, k);
        int dup = 0;
        if (kt_text) for (uint32_t q = 0; q < n->nkids && !dup; q++) dup = n->kids[q]->key && !strcmp(n->kids[q]->key, kt_text);
        const char *vsname = param(vt, 0);
        size_t vfixed = 0;
        if (is(vt->name, "StructProperty") && !vsname) vfixed = (size_t)-1;   /* UE4: a property list */
        if (kt_text && !dup && k->kind != UN_OBJ) {
            /* keyed by its name: Gold -> 500 */
            if (read_elem(g, vt, n, kt_text, -1, &p, end, vsname, vfixed) < 0) return -1;
        } else {
            unode *e = un_new(g->t, n, NULL, i, UN_OBJ);
            if (!e) return -1;
            /* re-read the key under the entry so its offsets stay valid */
            size_t kp2 = kp;
            if (read_elem(g, kt, e, "Key", -1, &kp2, end, ksname, kfixed) < 0) return -1;
            if (read_elem(g, vt, e, "Value", -1, &p, end, vsname, vfixed) < 0) return -1;
        }
    }
    return p == end ? 0 : -1;
}

/* a TextProperty: flags, history, then its strings. A plain text (history -1 with its string, or 0: namespace, key,
 * source) is writable through its last string; any other history is shown as its last string. */
static int read_text(gr *g, unode *n, size_t p, size_t end) {
    {
        size_t q = p;
        int32_t flags;
        uint8_t hist;
        if (i32at(g, &q, end, &flags) == 0 && u8at(g, &q, end, &hist) == 0) {
            const char *a1, *a2, *a3;
            size_t s3 = 0;
            int ok = 0;
            if (hist == 0xFF) {
                int32_t inv;
                if (i32at(g, &q, end, &inv) == 0 && inv == 1) { s3 = q; ok = fstr(g, &q, end, &a3) == 0 && q == end; }
                else if (inv == 0 && q == end) { n->kind = UN_STR; n->str = ""; n->readonly = 1; n->off = p; n->end = end; return 0; }
            } else if (hist == 0) {
                if (fstr(g, &q, end, &a1) == 0 && fstr(g, &q, end, &a2) == 0) { s3 = q; ok = fstr(g, &q, end, &a3) == 0 && q == end; }
            }
            if (ok) {
                n->kind = UN_STR;
                n->str = a3;
                n->off = s3;
                n->end = end;
                n->readonly = 0;
                n->enc = UE_FSTR;
                return 0;
            }
        }
    }
    const char *last = NULL;
    for (size_t q = p; q + 4 <= end; q++) {
        size_t at = q;
        const char *s;
        if (fstr(g, &at, end, &s) == 0 && at <= end && *s) { last = s; q = at - 1; }
    }
    n->kind = UN_STR;
    n->str = last ? last : "";
    n->readonly = 1;
    n->off = p;
    n->end = end;
    return 0;
}

static int read_value(gr *g, const ptype *ty, unode *n, size_t p, size_t end) {
    const char *t = ty->name;
    n->type = t;
    int sign, flt;
    int w = scalar_width(t, &sign, &flt);
    if (w) {
        if (end - p != (size_t)w) return -1;
        const uint8_t *q = g->b + p;
        n->kind = flt ? UN_FLOAT : UN_INT;
        n->enc = UE_LE;
        n->width = (uint8_t)w;
        n->is_signed = (uint8_t)sign;
        n->off = p;
        n->end = end;
        if (flt) {
            if (w == 4) { uint32_t b = rd_le32(q); float f; memcpy(&f, &b, 4); n->num = f; }
            else { uint64_t b = rd_le64(q); double d; memcpy(&d, &b, 8); n->num = d; }
        } else {
            uint64_t u = w == 1 ? q[0] : w == 2 ? (uint64_t)(q[0] | q[1] << 8) : w == 4 ? rd_le32(q) : rd_le64(q);
            if (sign) { int64_t s = w == 1 ? (int8_t)u : w == 2 ? (int16_t)u : w == 4 ? (int32_t)u : (int64_t)u; n->inum = s; n->num = (double)s; }
            else { n->unum = u; n->inum = (long long)u; n->num = (double)u; }
        }
        return 0;
    }
    if (is(t, "ByteProperty")) {
        const char *en = param(ty, 0);
        if (end - p == 1 && (!en || is(en, "None"))) {
            n->kind = UN_INT; n->enc = UE_LE; n->width = 1; n->is_signed = 0; n->off = p; n->end = end;
            n->unum = g->b[p]; n->inum = g->b[p]; n->num = g->b[p];
            return 0;
        }
        if (end - p == 1) {           /* an enum stored as its number */
            n->kind = UN_INT; n->enc = UE_LE; n->width = 1; n->is_signed = 0; n->off = p; n->end = end;
            n->unum = g->b[p]; n->inum = g->b[p]; n->num = g->b[p]; n->readonly = 1;
            return 0;
        }
        size_t q = p;
        const char *s;
        if (fstr(g, &q, end, &s) < 0 || q != end) return -1;
        n->kind = UN_STR; n->str = s; n->readonly = 1; n->off = p; n->end = end;
        writable_str(n);
        return 0;
    }
    if (is(t, "StrProperty") || is(t, "NameProperty") || is(t, "EnumProperty") || is(t, "ObjectProperty") ||
        is(t, "ClassProperty") || is(t, "WeakObjectProperty") || is(t, "LazyObjectProperty") || is(t, "InterfaceProperty")) {
        size_t q = p;
        const char *s;
        if (fstr(g, &q, end, &s) < 0) return -1;
        if (q != end) {
            /* an object path with more after it (soft paths): show the first string */
            if (!is(t, "ObjectProperty")) return -1;
        }
        n->kind = UN_STR; n->str = s; n->readonly = 1; n->off = p; n->end = end;
        if (q == end) writable_str(n);
        return 0;
    }
    if (is(t, "SoftObjectProperty") || is(t, "SoftClassProperty")) {
        size_t q = p;
        const char *a1, *a2 = "", *a3 = NULL;
        if (fstr(g, &q, end, &a1) < 0) return -1;
        size_t sub = q;
        if (q < end && fstr(g, &q, end, &a2) < 0) return -1;
        size_t sub3 = q;
        if (q < end && fstr(g, &q, end, &a3) < 0) a3 = NULL;
        n->kind = UN_STR; n->str = *a2 && *a1 ? rd_printf(g->t->a, "%s.%s", a1, a2) : a1; n->readonly = 1; n->off = p; n->end = end;
        /* the whole value read as 2 (UE4) or 3 (UE5) strings: writable while its sub path is empty */
        if (q == end && sub < end) soft_writable(n, a3 ? 3 : 2, a3 ? a3 : a2, a3 ? sub3 : sub, end);
        return 0;
    }
    if (is(t, "TextProperty")) return read_text(g, n, p, end);
    if (is(t, "StructProperty")) {
        const char *sname = param(ty, 0);
        n->kind = UN_OBJ;
        n->type = sname ? sname : "StructProperty";
        n->off = p;
        n->end = end;
        if (sname && binary_struct(g, sname, n, p, end) == 0) return 0;
        if (is(sname, "GameplayTagContainer")) {
            int32_t c;
            size_t q = p;
            if (i32at(g, &q, end, &c) < 0 || c < 0 || (size_t)c > end - q) return -1;
            n->kind = UN_ARR;
            for (int32_t i = 0; i < c; i++) {
                const char *s;
                size_t at = q;
                if (fstr(g, &q, end, &s) < 0) return -1;
                leaf_str(g, n, NULL, i, s, at, q);
            }
            return q == end ? 0 : -1;
        }
        size_t q = p;
        if (read_props(g, &q, end, n, 1) == 0 && q == end) return 0;
        /* a native struct we don't know */
        n->nkids = 0;
        return -1;
    }
    if (is(t, "ArrayProperty") || is(t, "SetProperty") || is(t, "MapProperty")) {
        int set = is(t, "SetProperty");
        int rc = is(t, "MapProperty") ? read_map(g, ty, n, p, end) : read_array(g, ty, n, p, end, set);
        if (rc < 0 && (strstr(param(ty, 0) ? param(ty, 0) : "", "Soft") || strstr(param(ty, 1) ? param(ty, 1) : "", "Soft"))) {
            /* the other soft path layout */
            n->nkids = 0;
            g->soft3 = !g->soft3;
            rc = is(t, "MapProperty") ? read_map(g, ty, n, p, end) : read_array(g, ty, n, p, end, set);
            if (rc < 0) g->soft3 = !g->soft3;
        }
        return rc;
    }
    return -1;
}

/* properties until "None" (until_end: a struct's list, which may also simply end at its size) */
static int read_props(gr *g, size_t *p, size_t end, unode *parent, int until_end) {
    if (++g->depth > MAX_DEPTH) { g->depth--; return -1; }
    int rc = -1;
    for (;;) {
        if (until_end && *p == end) { rc = 0; break; }
        if (g->t->count >= g->t->limit) { g->t->truncated = 1; rc = 0; break; }
        const char *name;
        if (fstr(g, p, end, &name) < 0) break;
        if (!*name || is(name, "None")) { rc = 0; break; }
        ptype ty = {0};
        int32_t size, aidx = 0;
        size_t flags_at = 0;
        uint8_t flags = 0;
        int boolv = -1;
        size_t bool_at = 0;
        size_t size_at = 0;
        if (g->complete) {
            if (typename_at(g, p, end, &ty, 0) < 0) break;
            size_at = *p;
            if (i32at(g, p, end, &size) < 0) break;
            flags_at = *p;
            if (u8at(g, p, end, &flags) < 0) break;
            if (flags & 0x01) { if (i32at(g, p, end, &aidx) < 0) break; }
            if (flags & 0x02) { if (*p + 16 > end) break; *p += 16; }
            if (flags & 0x04) { uint8_t ex; if (u8at(g, p, end, &ex) < 0) break; if (ex & 0x02) { if (*p + 1 > end) break; *p += 1; } }
            if (is(ty.name, "BoolProperty")) { boolv = (flags & 0x10) != 0; bool_at = flags_at; }
        } else {
            const char *tname;
            if (fstr(g, p, end, &tname) < 0) break;
            size_at = *p;
            if (i32at(g, p, end, &size) < 0 || i32at(g, p, end, &aidx) < 0) break;
            if (is(tname, "StructProperty")) {
                const char *sn;
                if (fstr(g, p, end, &sn) < 0 || *p + 16 > end) break;
                *p += 16;
                ty = mk(g, tname, sn, NULL);
            } else if (is(tname, "BoolProperty")) {
                uint8_t v;
                bool_at = *p;
                if (u8at(g, p, end, &v) < 0) break;
                boolv = v != 0;
                ty = mk(g, tname, NULL, NULL);
            } else if (is(tname, "ByteProperty") || is(tname, "EnumProperty") || is(tname, "ArrayProperty") || is(tname, "SetProperty")) {
                const char *a1;
                if (fstr(g, p, end, &a1) < 0) break;
                ty = mk(g, tname, a1, NULL);
            } else if (is(tname, "MapProperty")) {
                const char *k1, *v1;
                if (fstr(g, p, end, &k1) < 0 || fstr(g, p, end, &v1) < 0) break;
                ty = mk(g, tname, k1, v1);
            } else {
                ty = mk(g, tname, NULL, NULL);
            }
            /* UE4's array / map inner types name a type, not a struct: give arrays of structs their struct later */
            uint8_t hg;
            if (u8at(g, p, end, &hg) < 0) break;
            if (hg) { if (*p + 16 > end) break; *p += 16; }
            if (g->ext) { uint8_t ex; if (u8at(g, p, end, &ex) < 0) break; if (ex & 0x02) { if (*p + 1 > end) break; *p += 1; } }
        }
        if (size < 0 || (size_t)size > end - *p) break;
        size_t body = *p, bend = *p + (size_t)size;
        unode *n = un_new(g->t, parent, name, aidx ? aidx : -1, UN_OBJ);
        if (!n) break;
        if (aidx) { n->index = aidx; }
        n->size_at = (int64_t)size_at;
        if (boolv >= 0) {
            n->kind = UN_BOOL;
            n->type = "BoolProperty";
            n->num = boolv;
            n->inum = boolv;
            n->off = bool_at;
            n->end = bool_at + 1;
            if (g->complete) { n->enc = UE_BITFLAG; n->bit = 0x10; }
            else n->enc = UE_BOOLBYTE;
        } else {
            /* UE4: an array's inner type is a plain name; read_value wants it as a parameter tree */
            if (!g->complete && (is(ty.name, "ArrayProperty") || is(ty.name, "SetProperty")) && ty.np == 1) {
                ptype *in = &ty.params[0];
                (void)in;
            }
            size_t kids_before = g->t->count;
            (void)kids_before;
            if (read_value(g, &ty, n, body, bend) < 0) opaque(g, n, ty.name ? ty.name : "?", body, bend);
        }
        *p = bend;
    }
    g->depth--;
    return rc;
}

/* ---------------------------------------------------------------- the file */
static int header(gr *g, size_t start, size_t end, size_t *p, int *ue5, char *eng, size_t eng_sz, const char **cls) {
    int32_t sgv, ue4v, ue5v = 0, cfmt, cc;
    if (end < start || end - start < 32 || memcmp(g->b + start, "GVAS", 4)) return -1;
    *p = start + 4;
    if (i32at(g, p, end, &sgv) < 0 || i32at(g, p, end, &ue4v) < 0) return -1;
    if (sgv < 1 || sgv > 8) return -1;
    if (sgv >= 3 && i32at(g, p, end, &ue5v) < 0) return -1;
    if (*p + 10 > end) return -1;
    unsigned maj = g->b[*p] | g->b[*p + 1] << 8, min = g->b[*p + 2] | g->b[*p + 3] << 8, pat = g->b[*p + 4] | g->b[*p + 5] << 8;
    *p += 10;
    const char *branch;
    if (fstr(g, p, end, &branch) < 0) return -1;
    if (sgv >= 2) {
        if (i32at(g, p, end, &cfmt) < 0 || i32at(g, p, end, &cc) < 0 || cc < 0 || cc > 100000) return -1;
        for (int32_t i = 0; i < cc; i++) {
            if (*p + 20 > end) return -1;
            *p += 20;
            if (cfmt == 2) { const char *fname; if (fstr(g, p, end, &fname) < 0) return -1; }
        }
    }
    if (fstr(g, p, end, cls) < 0) return -1;
    /* UE 5.4+ saves can have one zero byte after the class name: skipped when a property name follows it */
    if (*p + 5 <= end && g->b[*p] == 0) {
        int32_t l = (int32_t)(g->b[*p + 1] | g->b[*p + 2] << 8 | g->b[*p + 3] << 16 | (uint32_t)g->b[*p + 4] << 24);
        if (l > 1 && l < 256 && *p + 5 + (size_t)l <= end && g->b[*p + 5 + l - 1] == 0) {
            int ok = 1;
            for (int32_t i = 0; i < l - 1 && ok; i++) ok = g->b[*p + 5 + i] >= 0x20 && g->b[*p + 5 + i] < 0x7f;
            if (ok) *p += 1;
        }
    }
    *ue5 = ue5v;
    if (maj) snprintf(eng, eng_sz, "Unreal Engine %u.%u%s%s", maj, min, pat ? "." : "", pat ? rd_printf(g->t->a, "%u", pat) : "");
    else snprintf(eng, eng_sz, "Unreal Engine %s", ue5v >= 1000 ? "5" : "4");
    return 0;
}

int uv_read_gvas(utree *t, const uint8_t *d, size_t n) {
    gr g = {t, d, n, 0, 0, 0, 0};
    size_t p0;
    int ue5;
    char eng[64];
    const char *cls;
    if (header(&g, 0, n, &p0, &ue5, eng, sizeof eng, &cls) < 0) return -1;
    t->engine = rd_strdup(t->a, eng);
    t->detail = cls;
    /* the layouts to try, most likely first */
    int tries[4][2];
    int nt = 0;
    int ext = ue5 >= 1011, cmp = ue5 >= 1012;
    tries[nt][0] = ext; tries[nt][1] = cmp; nt++;
    tries[nt][0] = !ext; tries[nt][1] = cmp; nt++;
    tries[nt][0] = ext; tries[nt][1] = !cmp; nt++;
    tries[nt][0] = !ext; tries[nt][1] = !cmp; nt++;
    size_t best_count = 0;
    int best = -1;
    unode *best_root = NULL;
    size_t best_used = 0;
    for (int i = 0; i < nt; i++) {
        size_t before = t->count;
        g.ext = tries[i][0];
        g.complete = tries[i][1];
        g.lwc = ue5 >= 1004;
        g.soft3 = ue5 >= 1007;
        g.depth = 0;
        unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
        if (!root) return -1;
        root->type = cls;
        size_t p = p0;
        int rc = read_props(&g, &p, n, root, 0);
        size_t made = t->count - before;
        if (rc == 0) { best_root = root; best = i; best_used = made; break; }   /* read to its "None" (an empty save too) */
        if (root->nkids > best_count) { best_count = root->nkids; best_root = root; best = i; best_used = made; }
    }
    (void)best_used;
    if (best < 0 || !best_root) return -1;
    t->root = best_root;
    return 0;
}
