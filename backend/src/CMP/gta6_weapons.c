/* Weapons for GTA VI story saves: the shared core (text edits as Save Garage makes them, the inventory reader with
 * guns._view's checks, the row writers, the compendium and 100% steps, the unlock lists) and the features built on it:
 * guns.apply, the weapon gear of items.apply, gungear.apply, consumables.apply and weaponunlocks.apply.
 *
 * Port of Save Garage guns.py, gungear.py, items.py (_State, _Plan for weapons, kits and parts, _console, _layout,
 * _edit, _verify, _drop_edit, _drop_verify), consumables.py, weaponunlocks.py, compendium.py (weapons), checklist.py
 * (the overall figure), money.py (RowBatch, _fresh_guid, _append, _set) and featurelib.py's scanner and typed arrays
 * (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see
 * GTA6-NOTICE.txt). Data: gta6_weapons_data.inc from backend/tools/gen_weapons.py (Save Garage's own tables).
 *
 * Inventory section d3f59a5e: {"$0x7a47cb05":{"$0xd3f59a5e":{"$0x789bdd41":[inv,...],...}}}. Lucia is inventory 0 and
 * Jason inventory 1; each has five lists (main, vehicles, weapons, wardrobe, character) of parallel columns, Items
 * ((pos << 4) | list), ParentGuids, AwardIds and OwnedWeaponsHistory. Nothing is re-serialised: every write is a splice
 * into the game's own text at exactly the place Save Garage splices it, so the bytes come out the same. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_weapons.h"
#include "gta6_weapons_data.inc"

#define SEC_INV 0xd3f59a5eU
#define SEC_COMP 0xdbf71c51U
#define SEC_STATS 0x0635cbd9U
#define K_CODE "$0x7a47cb05"
#define K_INVS "$0x789bdd41"
#define K_INV_ID "$0x3e226822"
#define K_HISTORY "$0x62edb0ef"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
#define K_AWARDS "$0x767f4a33"
#define K_AWARD_IDS "$0x1234eb01"
#define K_AWARD_COUNTS "$0x1085b437"
#define K_MAIN "$0xfc8f2620"
#define K_WEAPONS "$0xc500ddf4"
#define K_WARDROBE "$0x9098d12e"
#define K_G "$0xb4bfeab1"
#define K_P "$0xc5730137"
#define K_I "$0xbe8e255c"
#define K_S "$0x12ae4287"
#define K_Q "$0xe3fead7a"
#define K_F "$0x63b44f39"
#define K_WEAR "$0x9dac6294"
#define K_DAMAGE "$0x4b22373a"
#define K_ATTACH "$0xc0251e62"
#define K_X73 "$0x73d707b5"
#define K_LOCATIONS "$0xce559722"
#define K_SOURCES "$0x37cd3fc1"
#define K_FAVOURITE "$0xc84eb3e9"
#define K_X08 "$0x0882cd47"
#define K_X59 "$0x590ad213"

#define ROOT_ITEM 0x4f31c2d3U            /* joaat character */
#define CONTAINER 0x7a2bba25U            /* weapon_container */
#define CONTAINER_SLOT 0x5ff915fbU       /* slotid_weapon_container */
#define AMMO_SLOT 0xb0117842U            /* slotid_ammo */
#define CAMO_SLOT 0x06ff21b4U
#define WARDROBE_ITEM 0x350bcc77U        /* wardrobe */
#define WARDROBE_SLOT 0x3dabbfa7U        /* slotid_wardrobe */
#define ITEM_MAX 5492
#define ITEM_HEADROOM 300
#define M32 0xffffffffULL

static const char *const LISTS[5] = {K_MAIN, "$0x6ebbccb1", K_WEAPONS, K_WARDROBE, "$0x1085013f"};
static const char *const MAIN_COLUMNS[6] = {K_G, K_P, K_I, K_S, K_Q, K_F};
static const char *const WEAPON_COLUMNS[14] = {K_G, K_P, K_I, K_S, K_Q, K_F, K_DAMAGE, K_ATTACH, K_X73, K_LOCATIONS,
                                               K_SOURCES, K_FAVOURITE, K_X08, K_X59};
static const char *const WARDROBE_COLUMNS[7] = {K_G, K_P, K_I, K_S, K_Q, K_F, K_WEAR};
static const uint32_t INVENTORY_ID[2] = {0xc0000002U, 0xc0000003U};
static const char *const WHO[2] = {"lucia", "jason"};
static const char *const NAME[2] = {"Lucia", "Jason"};

static uint32_t ROOT_SLOT[2], POCKET, UNARMED, OWNED_SLOT, UNOWNED_SLOT;

static void wpn_init(void) {
    static int done;
    if (done) return;
    ROOT_SLOT[0] = g6_joaat("slotid_character_0");
    ROOT_SLOT[1] = g6_joaat("slotid_character_1");
    POCKET = g6_joaat("slotid_pocket");
    UNARMED = g6_joaat("weaponspec_unarmed_default");
    OWNED_SLOT = g6_joaat("slotid_owned_weapons_0");
    UNOWNED_SLOT = g6_joaat("slotid_unowned_weapons_0");
    done = 1;
}

/* ================================================================ errors */

static int fail_at(char *err, size_t err_sz, const char *code, int line) {
#ifdef WPN_DEBUG
    fprintf(stderr, "wpn: %s at line %d\n", code, line);
#else
    (void)line;
#endif
    if (err && err_sz) snprintf(err, err_sz, "%s", code);
    return -1;
}
#define fail(e, s, c) fail_at((e), (s), (c), __LINE__)

static int failf(char *err, size_t err_sz, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#include <stdarg.h>
static int failf(char *err, size_t err_sz, const char *fmt, ...) {
    if (err && err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* An error code with "guns_layout" mapped to the feature's own layout code, as each Save Garage module renames it. */
static int remap(char *err, size_t err_sz, const char *from, const char *to) {
    size_t n = strlen(from);
    if (err && !strncmp(err, from, n) && (err[n] == 0 || err[n] == ':')) {
        char rest[256];
        snprintf(rest, sizeof rest, "%s", err + n);
        snprintf(err, err_sz, "%s%s", to, rest);
    }
    return -1;
}

/* ================================================================ small containers */

typedef struct { uint64_t *k; size_t cap, n; } hset_t;     /* open-addressing set of uint64 (0 kept on the side) */

static uint64_t hmix(uint64_t x) {
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33;
    return x;
}

static void hs_free(hset_t *s) { free(s->k); memset(s, 0, sizeof *s); }

static int hs_has0;   /* unused marker */

typedef struct { hset_t s; int zero; } uset_t;

static int us_grow(uset_t *u) {
    size_t nc = u->s.cap ? u->s.cap * 2 : 1024;
    uint64_t *nk = calloc(nc, sizeof(uint64_t));
    if (!nk) return -1;
    for (size_t i = 0; i < u->s.cap; i++) {
        uint64_t x = u->s.k[i];
        if (!x) continue;
        size_t p = hmix(x) & (nc - 1);
        while (nk[p]) p = (p + 1) & (nc - 1);
        nk[p] = x;
    }
    free(u->s.k);
    u->s.k = nk;
    u->s.cap = nc;
    return 0;
}

static int us_has(const uset_t *u, uint64_t x) {
    if (!x) return u->zero;
    if (!u->s.cap) return 0;
    size_t p = hmix(x) & (u->s.cap - 1);
    while (u->s.k[p]) {
        if (u->s.k[p] == x) return 1;
        p = (p + 1) & (u->s.cap - 1);
    }
    return 0;
}

static int us_add(uset_t *u, uint64_t x) {
    if (!x) { u->zero = 1; return 0; }
    if ((u->s.n + 1) * 2 > u->s.cap && us_grow(u) < 0) return -1;
    size_t p = hmix(x) & (u->s.cap - 1);
    while (u->s.k[p]) {
        if (u->s.k[p] == x) return 0;
        p = (p + 1) & (u->s.cap - 1);
    }
    u->s.k[p] = x;
    u->s.n++;
    return 0;
}

static void us_free(uset_t *u) { hs_free(&u->s); u->zero = 0; (void)hs_has0; }

/* growable arrays */
#define VEC(T) struct { T *v; size_t n, cap; }
#define VPUSH(vec, x) (((vec).n == (vec).cap ? vgrow((void **)&(vec).v, &(vec).cap, sizeof(*(vec).v)) : 0) < 0 ? -1 : ((vec).v[(vec).n++] = (x), 0))
static int vgrow(void **v, size_t *cap, size_t el) {
    size_t nc = *cap ? *cap * 2 : 16;
    void *p = realloc(*v, nc * el);
    if (!p) return -1;
    *v = p;
    *cap = nc;
    return 0;
}
typedef VEC(uint32_t) u32vec;
typedef VEC(long long) i64vec;
typedef VEC(size_t) szvec;

static int u32_in(const uint32_t *a, size_t n, uint32_t x) {
    for (size_t i = 0; i < n; i++) if (a[i] == x) return 1;
    return 0;
}

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static int u32_bs(const uint32_t *a, size_t n, uint32_t x) {   /* a sorted */
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (a[m] < x) lo = m + 1;
        else hi = m;
    }
    return lo < n && a[lo] == x;
}

/* ================================================================ data lookups */

static const wd_recipe_t *recipe_of(uint32_t spec) {
    size_t lo = 0, hi = WD_RECIPES_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_RECIPES[m].spec < spec) lo = m + 1;
        else hi = m;
    }
    return lo < WD_RECIPES_N && WD_RECIPES[lo].spec == spec ? &WD_RECIPES[lo] : NULL;
}

static const wd_wlabel_t *wlabel_of(uint32_t h) {
    size_t lo = 0, hi = WD_WLABELS_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_WLABELS[m].h < h) lo = m + 1;
        else hi = m;
    }
    return lo < WD_WLABELS_N && WD_WLABELS[lo].h == h ? &WD_WLABELS[lo] : NULL;
}

static const wd_gunvar_t *gunvar_of(uint32_t gun) {
    size_t lo = 0, hi = WD_GUNVARS_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_GUNVARS[m].gun < gun) lo = m + 1;
        else hi = m;
    }
    return lo < WD_GUNVARS_N && WD_GUNVARS[lo].gun == gun ? &WD_GUNVARS[lo] : NULL;
}

static const wd_legend_t *legend_of(uint32_t kit) {
    size_t lo = 0, hi = WD_LEGEND_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_LEGEND[m].kit < kit) lo = m + 1;
        else hi = m;
    }
    return lo < WD_LEGEND_N && WD_LEGEND[lo].kit == kit ? &WD_LEGEND[lo] : NULL;
}

static const wd_award_t *award_of(uint32_t kit) {
    size_t lo = 0, hi = WD_AWARDS_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_AWARDS[m].kit < kit) lo = m + 1;
        else hi = m;
    }
    return lo < WD_AWARDS_N && WD_AWARDS[lo].kit == kit ? &WD_AWARDS[lo] : NULL;
}

static const wd_cat_t *cat_of(uint32_t id) {
    size_t lo = 0, hi = WD_CAT_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_CAT[m].id < id) lo = m + 1;
        else hi = m;
    }
    return lo < WD_CAT_N && WD_CAT[lo].id == id ? &WD_CAT[lo] : NULL;
}

static const wd_catgun_t *catgun_of(uint32_t w) {
    size_t lo = 0, hi = WD_CATGUNS_N;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (WD_CATGUNS[m].w < w) lo = m + 1;
        else hi = m;
    }
    return lo < WD_CATGUNS_N && WD_CATGUNS[lo].w == w ? &WD_CATGUNS[lo] : NULL;
}

static const wd_cand_t *cand_of(uint32_t h) {
    for (size_t i = 0; i < WD_CANDS_N; i++) if (WD_CANDS[i].h == h) return &WD_CANDS[i];
    return NULL;
}

static int kit_max(uint32_t w) {
    for (size_t i = 0; i < WD_GAME_KITS_N; i++)
        if (WD_GAME_KITS[i].gun == w) return WD_GAME_KITS[i].n > WD_GAME_MAX_KITS ? WD_GAME_KITS[i].n : WD_GAME_MAX_KITS;
    return WD_GAME_MAX_KITS;
}

static const char *wlabel(uint32_t h) {
    const wd_wlabel_t *l = wlabel_of(h);
    return l ? l->label : "";
}

/* items._gun_name / _what: the catalogue's text, else the weapon label, else the hash. */
static const char *item_name(uint32_t h, char *buf, size_t sz) {
    const wd_cat_t *c = cat_of(h);
    if (c && c->label) return c->label;
    const wd_wlabel_t *l = wlabel_of(h);
    if (l && l->label && l->label[0]) return l->label;
    if (c && c->name) return c->name;
    snprintf(buf, sz, "0x%08X", h);
    return buf;
}

/* ================================================================ the text buffer and the scanner (featurelib) */

typedef struct { uint8_t *p; size_t n, cap; } tb_t;

static int tb_set(tb_t *b, const uint8_t *src, size_t n) {
    b->p = malloc(n + 1);
    if (!b->p) return -1;
    memcpy(b->p, src, n);
    b->p[n] = 0;
    b->n = n;
    b->cap = n + 1;
    return 0;
}

static void tb_free(tb_t *b) { free(b->p); memset(b, 0, sizeof *b); }

static int tb_splice(tb_t *b, size_t s, size_t e, const void *rep, size_t len) {
    if (s > e || e > b->n) return -1;
    size_t nn = b->n - (e - s) + len;
    if (nn + 1 > b->cap) {
        size_t nc = b->cap * 2 > nn + 1 ? b->cap * 2 : nn + 1;
        uint8_t *p = realloc(b->p, nc);
        if (!p) return -1;
        b->p = p;
        b->cap = nc;
    }
    memmove(b->p + s + len, b->p + e, b->n - e);
    if (len) memcpy(b->p + s, rep, len);
    b->n = nn;
    b->p[nn] = 0;
    return 0;
}

static int tb_insert(tb_t *b, size_t at, const char *s, size_t len) { return tb_splice(b, at, at, s, len); }

/* bytes.index: the first needle at or after from, or -1. */
static long long t_index(const uint8_t *t, size_t n, const char *needle, size_t from) {
    size_t nl = strlen(needle);
    if (!nl || n < nl) return -1;
    for (size_t i = from; i + nl <= n; i++) {
        const uint8_t *p = memchr(t + i, needle[0], n - nl + 1 - i);
        if (!p) return -1;
        i = (size_t)(p - t);
        if (!memcmp(p, needle, nl)) return (long long)i;
    }
    return -1;
}

static size_t s_string_end(const uint8_t *t, size_t n, size_t i) {
    for (size_t j = i + 1; j < n; j++) {
        if (t[j] == '\\') { j++; continue; }
        if (t[j] == '"') return j + 1;
    }
    return 0;
}

/* featurelib.value_end: index just past the value starting at i; 0 when it isn't one. */
static size_t s_value_end(const uint8_t *t, size_t n, size_t i) {
    if (i >= n) return 0;
    uint8_t c = t[i];
    if (c == '"') return s_string_end(t, n, i);
    if (c == '{' || c == '[') {
        int depth = 0;
        while (i < n) {
            c = t[i];
            if (c == '"') {
                size_t e = s_string_end(t, n, i);
                if (!e) return 0;
                i = e;
                continue;
            }
            if (c == '{' || c == '[') depth++;
            else if (c == '}' || c == ']') {
                if (--depth == 0) return i + 1;
            }
            i++;
        }
        return 0;
    }
    size_t j = i;
    while (j < n && t[j] != ',' && t[j] != '}' && t[j] != ']') j++;
    if (j == i || j >= n) return 0;
    return j;
}

typedef struct { size_t ks, ke, vs, ve; } mem_t;     /* key without its quotes, and the value */
typedef VEC(mem_t) memvec;

static int key_eq(const uint8_t *t, const mem_t *m, const char *k) {
    size_t n = strlen(k);
    return m->ke - m->ks == n && !memcmp(t + m->ks, k, n);
}

/* featurelib.members */
static int s_members(const uint8_t *t, size_t n, size_t i, memvec *out) {
    out->n = 0;
    if (i >= n || t[i] != '{') return -1;
    i++;
    if (i < n && t[i] == '}') return 0;
    for (;;) {
        if (i >= n || t[i] != '"') return -1;
        size_t ke = s_string_end(t, n, i);
        if (!ke || ke >= n || t[ke] != ':') return -1;
        size_t vs = ke + 1, ve = s_value_end(t, n, vs);
        if (!ve || ve >= n) return -1;
        mem_t m = {i + 1, ke - 1, vs, ve};
        if (VPUSH(*out, m) < 0) return -1;
        if (t[ve] == ',') i = ve + 1;
        else if (t[ve] == '}') return 0;
        else return -1;
    }
}

typedef VEC(gj_span) spvec;
static int r_members(const uint8_t *t, size_t n, size_t obj, memvec *out);
static int r_elements(const uint8_t *t, size_t n, size_t arr, spvec *out);

/* featurelib.elements */
static int s_elements(const uint8_t *t, size_t n, size_t i, spvec *out) {
    out->n = 0;
    if (i >= n || t[i] != '[') return -1;
    i++;
    if (i < n && t[i] == ']') return 0;
    for (;;) {
        size_t ve = s_value_end(t, n, i);
        if (!ve || ve >= n) return -1;
        gj_span s = {i, ve};
        if (VPUSH(*out, s) < 0) return -1;
        if (t[ve] == ',') i = ve + 1;
        else if (t[ve] == ']') return 0;
        else return -1;
    }
}

static int s_member(const uint8_t *t, size_t n, size_t obj, const char *key, size_t *vs, size_t *ve) {
    memvec m = {0};
    int rc = s_members(t, n, obj, &m);
    if (rc == 0) {
        rc = -1;
        for (size_t i = 0; i < m.n; i++)
            if (key_eq(t, &m.v[i], key)) { *vs = m.v[i].vs; *ve = m.v[i].ve; rc = 0; break; }
    }
    free(m.v);
    return rc;
}

/* featurelib.typed_values: the inside of "$data" (has = 0 when the typed array has none). */
static int s_typed_data(const uint8_t *t, size_t n, size_t obj, int *has, size_t *ds, size_t *de) {
    memvec m = {0};
    *has = 0;
    if (s_members(t, n, obj, &m) < 0) { free(m.v); return -1; }
    for (size_t i = 0; i < m.n; i++) {
        if (key_eq(t, &m.v[i], "$data")) {
            if (t[m.v[i].vs] != '[') { free(m.v); return -1; }
            *has = 1;
            *ds = m.v[i].vs + 1;
            *de = m.v[i].ve - 1;
            break;
        }
    }
    free(m.v);
    return 0;
}

/* featurelib.typed_append: tokens ("a,b,c", not empty) appended to the typed array object at obj. */
static int tb_typed_append(tb_t *b, size_t obj, const char *tokens, size_t len) {
    if (!len) return 0;
    int has = 0;
    size_t ds = 0, de = 0;
    if (s_typed_data(b->p, b->n, obj, &has, &ds, &de) < 0) return -1;
    if (!has) {
        size_t end = s_value_end(b->p, b->n, obj);
        if (!end) return -1;
        gj_buf x;
        gj_buf_init(&x);
        gj_buf_puts(&x, ",\"$data\":[");
        gj_buf_put(&x, tokens, len);
        gj_buf_puts(&x, "]");
        int rc = tb_insert(b, end - 1, x.data, x.len);
        gj_buf_free(&x);
        return rc;
    }
    if (de > ds) {
        if (tb_insert(b, de, ",", 1) < 0) return -1;
        de++;
    }
    return tb_insert(b, de, tokens, len);
}

/* items._append_column: tokens appended to a typed array object or a bare true/false list at vs. */
static int tb_append_column(tb_t *b, size_t vs, const char *tokens, size_t len) {
    if (!len) return 0;
    if (b->p[vs] == '[') {
        size_t ve = s_value_end(b->p, b->n, vs);
        if (!ve) return -1;
        if (ve - vs > 2) {
            if (tb_insert(b, ve - 1, ",", 1) < 0) return -1;
            ve++;
        }
        return tb_insert(b, ve - 1, tokens, len);
    }
    return tb_typed_append(b, vs, tokens, len);
}

/* fl.walk(t, CODE, key(SEC), K_INVS) and the nth element. */
static int inv_span(const uint8_t *t, size_t n, size_t nth, size_t *s, size_t *e, size_t *count) {
    size_t a, z, b2, z2, c, z3;
    if (s_member(t, n, 0, K_CODE, &a, &z) < 0) return -1;
    char k[16];
    snprintf(k, sizeof k, "$0x%08x", SEC_INV);
    if (s_member(t, n, a, k, &b2, &z2) < 0) return -1;
    if (s_member(t, n, b2, K_INVS, &c, &z3) < 0) return -1;
    spvec el = {0};
    if (s_elements(t, n, c, &el) < 0 || nth >= el.n) { free(el.v); return -1; }
    *s = el.v[nth].s;
    *e = el.v[nth].e;
    if (count) *count = el.n;
    free(el.v);
    return 0;
}

/* money._main: start of the nth inventory's main list ("first such key" text search, as money.py finds it). */
static long long m_main(const uint8_t *t, size_t n, int nth) {
    long long p = t_index(t, n, "\"" K_INVS "\":", 0);
    if (p < 0) return -1;
    for (int i = 0; i <= nth; i++) {
        p = t_index(t, n, "\"" K_MAIN "\":", (size_t)p + 1);
        if (p < 0) return -1;
    }
    return p;
}

/* money._array_end: the first ']' after the first "key": from the nth inventory's main list on. */
static long long m_array_end(const uint8_t *t, size_t n, int nth, const char *key) {
    long long m = m_main(t, n, nth);
    if (m < 0) return -1;
    char k[24];
    snprintf(k, sizeof k, "\"%s\":", key);
    long long p = t_index(t, n, k, (size_t)m);
    if (p < 0) return -1;
    const uint8_t *q = memchr(t + p, ']', n - (size_t)p);
    return q ? (long long)(q - t) : -1;
}

/* money._append */
static int m_append(tb_t *b, int nth, const char *key, const char *value) {
    long long e = m_array_end(b->p, b->n, nth, key);
    if (e < 0) return -1;
    char x[48];
    int l = snprintf(x, sizeof x, ",%s", value);
    return tb_insert(b, (size_t)e, x, (size_t)l);
}

/* guns._member_span: the first "key": after the nth inventory's main list; its value must be an object or array. */
static int m_member_span(const uint8_t *t, size_t n, int nth, const char *key, size_t *vs, size_t *ve) {
    long long m = m_main(t, n, nth);
    if (m < 0) return -1;
    char k[24];
    int kl = snprintf(k, sizeof k, "\"%s\":", key);
    long long p = t_index(t, n, k, (size_t)m);
    if (p < 0) return -1;
    *vs = (size_t)p + (size_t)kl;
    if (*vs >= n || (t[*vs] != '{' && t[*vs] != '[')) return -1;
    *ve = s_value_end(t, n, *vs);
    return *ve ? 0 : -1;
}

/* money._set on guns._flag_span: the main list's EquippedFlags token idx from old to new. */
static int m_set_flag(tb_t *b, int nth, size_t idx, int oldv, int newv) {
    long long e = m_array_end(b->p, b->n, nth, K_F);
    if (e < 0) return -1;
    long long s = e;
    while (s > 0 && b->p[s - 1] != '[') s--;
    if (s <= 0) return -1;
    /* the idx-th comma-separated token in [s, e) */
    size_t p = (size_t)s, k = 0;
    while (k < idx) {
        const uint8_t *c = memchr(b->p + p, ',', (size_t)e - p);
        if (!c) return -1;
        p = (size_t)(c - b->p) + 1;
        k++;
    }
    const uint8_t *c = memchr(b->p + p, ',', (size_t)e - p);
    size_t q = c ? (size_t)(c - b->p) : (size_t)e;
    const char *o = oldv ? "true" : "false", *nw = newv ? "true" : "false";
    if (q - p != strlen(o) || memcmp(b->p + p, o, q - p)) return -1;
    return tb_splice(b, p, q, nw, strlen(nw));
}

/* ================================================================ one inventory, read with guns._view's checks */

#define WMAX_COLS 32
#define WMAX_MEMBERS 24

typedef struct {
    char key[16];
    size_t vs, ve;           /* the column's value */
    int bare;                /* a bare [..] list */
    int only_cd;             /* typed: no keys but $content and $data */
    int has_data, data_list; /* typed: "$data" present, and it is a list */
    size_t ds, de;           /* typed: the "$data" list value [..] */
    int kinds;               /* bit 0 ints, 1 bools, 2 anything else */
    long long *v;
    size_t n;
} wcol_t;

typedef struct { size_t vs, ve; wcol_t cols[WMAX_COLS]; int ncols; int ok; } wlist_t;

typedef struct {
    size_t s, e;
    int nm;
    char mkey[WMAX_MEMBERS][16];
    size_t mvs[WMAX_MEMBERS], mve[WMAX_MEMBERS];
    int has_id; long long inv_id; int id_int;
    wlist_t lists[5]; int have_lists;
    int has_items, has_parents, has_hist, has_awards;
    wcol_t items, parents;
    uint32_t *history; size_t n_history; int hist_ok;
    wcol_t award_ids, award_counts; int awards_ok;
} winv_t;

typedef struct {
    int list; size_t pos;
    long long guid, parent, pguid, qty;
    uint32_t item, slot;
    int flag;                /* 1 true, 0 false, -1 not a bool */
} wrow_t;

typedef struct {
    wrow_t *rows; size_t n;
    size_t *by_guid;         /* row indices sorted by guid */
    size_t *by_parent;       /* row indices sorted by parent guid, then row order */
    long long root, container;
    u32vec weapons, ammo;    /* sorted unique */
} wview_t;

static void wcol_free(wcol_t *c) { free(c->v); c->v = NULL; c->n = 0; }

static void winv_free(winv_t *v) {
    for (int l = 0; l < 5; l++) for (int c = 0; c < v->lists[l].ncols; c++) wcol_free(&v->lists[l].cols[c]);
    wcol_free(&v->items); wcol_free(&v->parents); wcol_free(&v->award_ids); wcol_free(&v->award_counts);
    free(v->history);
    memset(v, 0, sizeof *v);
}

static void wview_free(wview_t *w) {
    free(w->rows); free(w->by_guid); free(w->by_parent); free(w->weapons.v); free(w->ammo.v);
    memset(w, 0, sizeof *w);
}

static int parse_tokens(const uint8_t *t, size_t n, size_t arr, wcol_t *c) {
    spvec el = {0};
    if (s_elements(t, n, arr, &el) < 0) { free(el.v); return -1; }
    c->v = calloc(el.n + 1, sizeof(long long));
    if (!c->v) { free(el.v); return -1; }
    c->n = el.n;
    for (size_t i = 0; i < el.n; i++) {
        gj_span s = el.v[i];
        long long x;
        if (gj_tok_raw_eq(t, s, "true")) { c->v[i] = 1; c->kinds |= 2; }
        else if (gj_tok_raw_eq(t, s, "false")) { c->v[i] = 0; c->kinds |= 2; }
        else if ((t[s.s] == '-' || (t[s.s] >= '0' && t[s.s] <= '9')) && gj_i64(t, s, &x) == 0) { c->v[i] = x; c->kinds |= 1; }
        else c->kinds |= 4;
    }
    free(el.v);
    return 0;
}

static int read_col(const uint8_t *t, size_t n, size_t vs, size_t ve, wcol_t *c) {
    c->vs = vs; c->ve = ve;
    if (t[vs] == '[') { c->bare = 1; return parse_tokens(t, n, vs, c); }
    if (t[vs] != '{') return -2;   /* neither */
    memvec m = {0};
    if (s_members(t, n, vs, &m) < 0) { free(m.v); return -1; }
    c->only_cd = 1;
    for (size_t i = 0; i < m.n; i++) {
        if (key_eq(t, &m.v[i], "$data")) {
            c->has_data = 1;
            c->data_list = t[m.v[i].vs] == '[';
            c->ds = m.v[i].vs; c->de = m.v[i].ve;
        } else if (!key_eq(t, &m.v[i], "$content")) c->only_cd = 0;
    }
    free(m.v);
    if (c->has_data && c->data_list) return parse_tokens(t, n, c->ds, c);
    c->v = calloc(1, sizeof(long long));
    return c->v ? 0 : -1;
}

/* guns._column: a typed int array (only $content and $data, ints) or, bools, a bare true/false list. */
static int col_typed_ok(const wcol_t *c, int bools) {
    if (bools) return c->bare && !(c->kinds & ~2);
    if (c->bare || !c->only_cd || (c->has_data && !c->data_list)) return 0;
    return !(c->kinds & ~1);
}

static int is_bool_key(const char *k) {
    return !strcmp(k, K_F) || !strcmp(k, K_FAVOURITE) || !strcmp(k, K_X08) || !strcmp(k, K_X59);
}

static wcol_t *col_of(wlist_t *L, const char *key) {
    for (int i = 0; i < L->ncols; i++) if (!strcmp(L->cols[i].key, key)) return &L->cols[i];
    return NULL;
}

static int imember(const winv_t *v, const char *key) {
    for (int i = 0; i < v->nm && i < WMAX_MEMBERS; i++) if (!strcmp(v->mkey[i], key)) return i;
    return -1;
}

/* Parse the inventory object at [s, e). who < 0: other inventories (only what items._console / held read).
 * Returns 0, or -1 with err guns_layout / inventory_damaged (who >= 0 only). */
static int winv_read(const uint8_t *t, size_t n, size_t s, size_t e, int who, winv_t *v, char *err, size_t err_sz) {
    memset(v, 0, sizeof *v);
    v->s = s; v->e = e;
    if (t[s] != '{') return fail(err, err_sz, "guns_layout");
    memvec m = {0};
    if (s_members(t, n, s, &m) < 0) { free(m.v); return fail(err, err_sz, "guns_layout"); }
    v->nm = (int)m.n;
    for (size_t i = 0; i < m.n; i++) {
        mem_t *mm = &m.v[i];
        char k[16] = {0};
        if (mm->ke - mm->ks < sizeof k) memcpy(k, t + mm->ks, mm->ke - mm->ks);
        if (i < WMAX_MEMBERS) { memcpy(v->mkey[i], k, sizeof k); v->mvs[i] = mm->vs; v->mve[i] = mm->ve; }
        if (!strcmp(k, K_INV_ID)) {
            gj_span sp = {mm->vs, mm->ve};
            v->has_id = 1;
            v->id_int = gj_i64(t, sp, &v->inv_id) == 0;
        } else if (!strcmp(k, K_ITEMS)) {
            v->has_items = 1;
            if (read_col(t, n, mm->vs, mm->ve, &v->items) == -1) goto bad;
        } else if (!strcmp(k, K_PARENTS)) {
            v->has_parents = 1;
            if (read_col(t, n, mm->vs, mm->ve, &v->parents) == -1) goto bad;
        } else if (!strcmp(k, K_HISTORY)) {
            v->has_hist = 1;
            v->hist_ok = 0;
            if (t[mm->vs] == '[') {
                spvec el = {0};
                if (s_elements(t, n, mm->vs, &el) == 0) {
                    v->history = malloc(sizeof(uint32_t) * (el.n + 1));
                    v->hist_ok = v->history != NULL;
                    for (size_t h = 0; h < el.n && v->hist_ok; h++) {
                        memvec hm = {0};
                        /* {"$data":"0x%08x"}, lower-case hex */
                        if (s_members(t, n, el.v[h].s, &hm) < 0 || hm.n != 1 || !key_eq(t, &hm.v[0], "$data") ||
                            hm.v[0].ve - hm.v[0].vs != 12 || t[hm.v[0].vs] != '"' || t[hm.v[0].vs + 1] != '0' ||
                            t[hm.v[0].vs + 2] != 'x') v->hist_ok = 0;
                        else {
                            uint32_t x = 0;
                            for (int q = 0; q < 8; q++) {
                                uint8_t c = t[hm.v[0].vs + 3 + q];
                                if (c >= '0' && c <= '9') x = x * 16 + (c - '0');
                                else if (c >= 'a' && c <= 'f') x = x * 16 + (c - 'a' + 10);
                                else { v->hist_ok = 0; break; }
                            }
                            v->history[h] = x;
                        }
                        free(hm.v);
                    }
                    v->n_history = el.n;
                }
                free(el.v);
            }
        } else if (!strcmp(k, K_AWARDS)) {
            v->has_awards = 1;
            v->awards_ok = 0;
            memvec am = {0};
            if (t[mm->vs] == '{' && s_members(t, n, mm->vs, &am) == 0 && am.n == 2) {
                int ia = -1, ic = -1;
                for (int q = 0; q < 2; q++) {
                    if (key_eq(t, &am.v[q], K_AWARD_IDS)) ia = q;
                    else if (key_eq(t, &am.v[q], K_AWARD_COUNTS)) ic = q;
                }
                if (ia >= 0 && ic >= 0 && read_col(t, n, am.v[ia].vs, am.v[ia].ve, &v->award_ids) == 0 &&
                    read_col(t, n, am.v[ic].vs, am.v[ic].ve, &v->award_counts) == 0 &&
                    col_typed_ok(&v->award_ids, 0) && col_typed_ok(&v->award_counts, 0) &&
                    v->award_ids.n == v->award_counts.n)
                    v->awards_ok = 1;
            }
            free(am.v);
        } else {
            for (int l = 0; l < 5; l++) {
                if (strcmp(k, LISTS[l])) continue;
                wlist_t *L = &v->lists[l];
                L->vs = mm->vs; L->ve = mm->ve;
                v->have_lists |= 1 << l;
                L->ok = 0;
                if (t[mm->vs] != '{') break;
                memvec cm = {0};
                if (s_members(t, n, mm->vs, &cm) < 0) { free(cm.v); break; }
                L->ok = 1;
                for (size_t c = 0; c < cm.n; c++) {
                    if (L->ncols >= WMAX_COLS || cm.v[c].ke - cm.v[c].ks >= 16) { L->ok = 0; break; }
                    wcol_t *col = &L->cols[L->ncols++];
                    memcpy(col->key, t + cm.v[c].ks, cm.v[c].ke - cm.v[c].ks);
                    if (read_col(t, n, cm.v[c].vs, cm.v[c].ve, col) != 0) { L->ok = 0; break; }
                }
                free(cm.v);
                break;
            }
        }
    }
    free(m.v);
    if (who < 0) return 0;
    /* guns._view's checks, in its order */
    if (!v->has_id || !v->has_items || !v->has_parents || !v->has_hist || v->have_lists != 0x1f) return fail(err, err_sz, "guns_layout");
    if (!v->id_int || ((uint64_t)v->inv_id & M32) != INVENTORY_ID[who]) return fail(err, err_sz, "guns_layout");
    for (int l = 0; l < 5; l++) {
        wlist_t *L = &v->lists[l];
        if (!L->ok) return fail(err, err_sz, "guns_layout");
        for (int c = 0; c < 6; c++) if (!col_of(L, MAIN_COLUMNS[c])) return fail(err, err_sz, "guns_layout");
        if (l == 0) {
            if (L->ncols != 6) return fail(err, err_sz, "guns_layout");
            for (int c = 0; c < 6; c++) if (strcmp(L->cols[c].key, MAIN_COLUMNS[c])) return fail(err, err_sz, "guns_layout");
        }
        if (l == 2) {
            if (L->ncols != 14) return fail(err, err_sz, "guns_layout");
            for (int c = 0; c < 14; c++) if (strcmp(L->cols[c].key, WEAPON_COLUMNS[c])) return fail(err, err_sz, "guns_layout");
        }
        size_t rows = col_of(L, K_G)->n;
        for (int c = 0; c < L->ncols; c++) {
            wcol_t *col = &L->cols[c];
            int core = !strcmp(col->key, K_G) || !strcmp(col->key, K_P) || !strcmp(col->key, K_I) ||
                       !strcmp(col->key, K_S) || !strcmp(col->key, K_Q);
            if (core || l == 0 || l == 2) {
                if (!col_typed_ok(col, is_bool_key(col->key))) return fail(err, err_sz, "guns_layout");
            } else if (!col->bare && col->has_data && !col->data_list) return fail(err, err_sz, "guns_layout");
            if (col->n != rows) return fail(err, err_sz, "guns_layout");
        }
    }
    if (!col_typed_ok(&v->items, 0) || !col_typed_ok(&v->parents, 0)) return fail(err, err_sz, "guns_layout");
    return 0;
bad:
    free(m.v);
    return fail(err, err_sz, "guns_layout");
}

static const wview_t *g_sort_view;
static int cmp_by_guid(const void *a, const void *b) {
    long long x = g_sort_view->rows[*(const size_t *)a].guid, y = g_sort_view->rows[*(const size_t *)b].guid;
    return x < y ? -1 : x > y;
}
static int cmp_by_parent(const void *a, const void *b) {
    size_t i = *(const size_t *)a, j = *(const size_t *)b;
    long long x = g_sort_view->rows[i].pguid, y = g_sort_view->rows[j].pguid;
    if (x != y) return x < y ? -1 : 1;
    return i < j ? -1 : i > j;
}
static int cmp_ll(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

static void u32_sort_unique(u32vec *v) {
    if (!v->n) return;
    qsort(v->v, v->n, sizeof(uint32_t), cmp_u32);
    size_t w = 1;
    for (size_t i = 1; i < v->n; i++) if (v->v[i] != v->v[w - 1]) v->v[w++] = v->v[i];
    v->n = w;
}

/* The rest of guns._view: the rows, the damage rules, the root and weapon container, the history. */
static int wview_build(const winv_t *v, int who, wview_t *w, char *err, size_t err_sz) {
    memset(w, 0, sizeof *w);
    size_t total = 0;
    for (int l = 0; l < 5; l++) total += col_of((wlist_t *)&v->lists[l], K_G)->n;
    w->rows = calloc(total + 1, sizeof(wrow_t));
    w->by_guid = calloc(total + 1, sizeof(size_t));
    w->by_parent = calloc(total + 1, sizeof(size_t));
    long long *want = calloc(total + 1, sizeof(long long)), *items = NULL, *par = NULL;
    if (!w->rows || !w->by_guid || !w->by_parent || !want) { free(want); wview_free(w); return fail(err, err_sz, "out of memory"); }
    size_t k = 0;
    for (int l = 0; l < 5; l++) {
        wlist_t *L = (wlist_t *)&v->lists[l];
        wcol_t *g = col_of(L, K_G), *p = col_of(L, K_P), *it = col_of(L, K_I), *s = col_of(L, K_S), *q = col_of(L, K_Q),
               *f = col_of(L, K_F);
        int fbool = f && f->bare && !(f->kinds & ~2);
        for (size_t i = 0; i < g->n; i++) {
            wrow_t *r = &w->rows[k];
            r->list = l + 1; r->pos = i; r->guid = g->v[i]; r->parent = p->v[i];
            r->item = (uint32_t)((uint64_t)it->v[i] & M32); r->slot = (uint32_t)((uint64_t)s->v[i] & M32);
            r->qty = q->v[i];
            r->flag = fbool ? (int)f->v[i] : -1;
            want[k] = ((long long)i << 4) | (l + 1);
            w->by_guid[k] = k;
            w->by_parent[k] = k;
            k++;
        }
    }
    w->n = total;
    int rc = 0;
    g_sort_view = w;
    qsort(w->by_guid, total, sizeof(size_t), cmp_by_guid);
    for (size_t i = 1; i < total && !rc; i++)
        if (w->rows[w->by_guid[i]].guid == w->rows[w->by_guid[i - 1]].guid) rc = -2;
    if (!rc) {
        par = malloc(sizeof(long long) * (v->parents.n + 1));
        if (!par) rc = -1;
        else {
            memcpy(par, v->parents.v, sizeof(long long) * v->parents.n);
            qsort(par, v->parents.n, sizeof(long long), cmp_ll);
            for (size_t i = 1; i < v->parents.n; i++) if (par[i] == par[i - 1]) rc = -2;
        }
    }
    if (!rc) {
        items = malloc(sizeof(long long) * (v->items.n + 1));
        if (!items) rc = -1;
        else {
            memcpy(items, v->items.v, sizeof(long long) * v->items.n);
            qsort(items, v->items.n, sizeof(long long), cmp_ll);
            qsort(want, total, sizeof(long long), cmp_ll);
            if (v->items.n != total || (total && memcmp(items, want, sizeof(long long) * total))) rc = -2;
        }
    }
    if (!rc) {
        char *used = calloc(v->parents.n + 1, 1);
        size_t n_used = 0;
        for (size_t a = 0; a < total && !rc; a++) {
            wrow_t *r = &w->rows[a];
            if (r->parent < 0 || (size_t)r->parent >= v->parents.n) { rc = -2; break; }
            long long pg = v->parents.v[r->parent];
            /* the parent GUID is a row's */
            size_t lo = 0, hi = total;
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (w->rows[w->by_guid[mid]].guid < pg) lo = mid + 1;
                else hi = mid;
            }
            if (lo >= total || w->rows[w->by_guid[lo]].guid != pg) { rc = -2; break; }
            if (!used[r->parent]) { used[r->parent] = 1; n_used++; }
            r->pguid = pg;
        }
        if (!rc && n_used != v->parents.n) rc = -2;
        free(used);
    }
    if (!rc) {
        int nroot = 0, ncont = 0;
        long long cont_parent = 0;
        for (size_t a = 0; a < total; a++) {
            wrow_t *r = &w->rows[a];
            if (r->list == 5 && r->item == ROOT_ITEM && r->slot == ROOT_SLOT[who]) { nroot++; w->root = r->guid; }
        }
        if (nroot != 1) rc = -1;
        for (size_t a = 0; a < total && !rc; a++) {
            wrow_t *r = &w->rows[a];
            if (r->list == 1 && r->item == CONTAINER && r->slot == CONTAINER_SLOT) { ncont++; w->container = r->guid; cont_parent = r->pguid; }
        }
        if (!rc && (ncont != 1 || cont_parent != w->root)) rc = -1;
    }
    if (!rc) {
        if (!v->hist_ok) rc = -1;
        for (size_t h = 1; h < v->n_history && !rc; h++) if (v->history[h] <= v->history[h - 1]) rc = -1;
    }
    free(want); free(items); free(par);
    if (rc) {
        wview_free(w);
        return fail(err, err_sz, rc == -2 ? "inventory_damaged" : "guns_layout");
    }
    qsort(w->by_parent, total, sizeof(size_t), cmp_by_parent);
    for (size_t a = 0; a < total; a++) {
        wrow_t *r = &w->rows[a];
        if (r->list == 3) VPUSH(w->weapons, r->item);
        if (r->list == 1 && r->slot == AMMO_SLOT && r->pguid == w->root) VPUSH(w->ammo, r->item);
    }
    u32_sort_unique(&w->weapons);
    u32_sort_unique(&w->ammo);
    return 0;
}

/* The rows under parent GUID g, in the order of view['rows'] (list by list, position by position). */
static size_t kids_of(const wview_t *w, long long g, size_t *first) {
    size_t lo = 0, hi = w->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (w->rows[w->by_parent[m]].pguid < g) lo = m + 1;
        else hi = m;
    }
    size_t e = lo;
    while (e < w->n && w->rows[w->by_parent[e]].pguid == g) e++;
    *first = lo;
    return e - lo;
}

static const wrow_t *row_by_guid(const wview_t *w, long long g) {
    size_t lo = 0, hi = w->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (w->rows[w->by_guid[m]].guid < g) lo = m + 1;
        else hi = m;
    }
    return lo < w->n && w->rows[w->by_guid[lo]].guid == g ? &w->rows[w->by_guid[lo]] : NULL;
}

static int has_u32(const u32vec *v, uint32_t x) { return u32_bs(v->v, v->n, x); }

/* ---- the whole section: Lucia's and Jason's inventories read and checked, the others' GUIDs ---- */

typedef struct {
    size_t count;
    winv_t inv[2];
    int ok[2];
    char problem[2][48];
    wview_t view[2];
    size_t arr_s;            /* the inventories array */
} wsec_t;

static void wsec_free(wsec_t *s) {
    for (int i = 0; i < 2; i++) { winv_free(&s->inv[i]); wview_free(&s->view[i]); }
    memset(s, 0, sizeof *s);
}

/* guns._inventories + _view for both characters; a character that fails keeps its problem code (no error). */
static int wsec_read(const uint8_t *t, size_t n, wsec_t *s, char *err, size_t err_sz) {
    wpn_init();
    memset(s, 0, sizeof *s);
    size_t a, z;
    if (inv_span(t, n, 0, &a, &z, &s->count) < 0 || s->count < 2) return fail(err, err_sz, "guns_layout");
    for (int who = 0; who < 2; who++) {
        if (inv_span(t, n, (size_t)who, &a, &z, NULL) < 0) return fail(err, err_sz, "guns_layout");
        char e2[64] = "";
        if (winv_read(t, n, a, z, who, &s->inv[who], e2, sizeof e2) == 0 &&
            wview_build(&s->inv[who], who, &s->view[who], e2, sizeof e2) == 0)
            s->ok[who] = 1;
        else
            snprintf(s->problem[who], sizeof s->problem[who], "%s", e2);
    }
    return 0;
}

static int wsec_need(const wsec_t *s, int who, char *err, size_t err_sz) {
    if (s->ok[who]) return 0;
    return fail(err, err_sz, s->problem[who][0] ? s->problem[who] : "guns_layout");
}

/* item_cap / item_over (money.py) with no edit_start floor: the Save Garage module called on its own. */
static long long item_cap(long long n) {
    long long cap = ITEM_MAX + ITEM_HEADROOM;
    return n > cap ? n : cap;
}

static int item_check(int who, long long n, long long add, char *err, size_t err_sz) {
    if (add > 0 && n + add > item_cap(n))
        return failf(err, err_sz, "item_limit: %s: %lld in use, %lld to add, at most %lld", WHO[who], n, add, item_cap(n));
    return 0;
}

/* Every inventory but the edited ones (mask bit per character) and the rest of the section are byte for byte the
 * same: the text before Lucia's inventory, between, and after Jason's. */
static int same_outside(const uint8_t *a, size_t an, const uint8_t *b, size_t bn, int mask) {
    size_t s[2], e[2], s2[2], e2[2];
    for (int i = 0; i < 2; i++) {
        if (inv_span(a, an, (size_t)i, &s[i], &e[i], NULL) < 0 || inv_span(b, bn, (size_t)i, &s2[i], &e2[i], NULL) < 0) return -1;
    }
    if (s[0] != s2[0] || memcmp(a, b, s[0])) return -1;
    if (!(mask & 1) && (e[0] - s[0] != e2[0] - s2[0] || memcmp(a + s[0], b + s2[0], e[0] - s[0]))) return -1;
    if (s[1] - e[0] != s2[1] - e2[0] || memcmp(a + e[0], b + e2[0], s[1] - e[0])) return -1;
    if (!(mask & 2) && (e[1] - s[1] != e2[1] - s2[1] || memcmp(a + s[1], b + s2[1], e[1] - s[1]))) return -1;
    if (an - e[1] != bn - e2[1] || memcmp(a + e[1], b + e2[1], an - e[1])) return -1;
    return 0;
}

/* ================================================================ writing rows (money.RowBatch, guns.py, items.py) */

enum { RK_PARENTS, RK_G, RK_P, RK_I, RK_S, RK_Q, RK_F, RK_ITEMS, RK_N };
static const char *const RK_KEYS[RK_N] = {K_PARENTS, K_G, K_P, K_I, K_S, K_Q, K_F, K_ITEMS};

/* What an edit is expected to leave in one character's inventory: the old one plus exactly these appended values
 * (per list and column, Items, ParentGuids, AwardIds), these history entries and these main-list flags turned. */
typedef struct {
    i64vec add[5][WMAX_COLS];
    i64vec items_add, parents_add, award_ids_add, award_counts_add;
    u32vec hist_add;
    szvec flag_pos;
    i64vec flag_val;
} wexp_t;

static void wexp_free(wexp_t *x) {
    for (int l = 0; l < 5; l++) for (int c = 0; c < WMAX_COLS; c++) free(x->add[l][c].v);
    free(x->items_add.v); free(x->parents_add.v); free(x->award_ids_add.v); free(x->award_counts_add.v);
    free(x->hist_add.v); free(x->flag_pos.v); free(x->flag_val.v);
    memset(x, 0, sizeof *x);
}

static int col_index(const winv_t *v, int l, const char *key) {
    for (int i = 0; i < v->lists[l].ncols; i++) if (!strcmp(v->lists[l].cols[i].key, key)) return i;
    return -1;
}

/* money._inventory + RowBatch: the nth inventory read once, appends kept per key and written by flush(). */
typedef struct {
    tb_t *tb;
    int nth;
    long long gmax;           /* max(v['guid']): the main list's GUIDs, with the rows added here */
    long long main_n;         /* len(v['guid']) */
    i64vec parents;
    uset_t used;
    long long items_n;
    gj_buf vals[RK_N];
    int nvals[RK_N];
    wexp_t *exp;              /* the values appended, for the read-back */
    const winv_t *old;        /* the inventory as the edit found it (column order for exp) */
} rbatch_t;

static void rb_free(rbatch_t *b) {
    free(b->parents.v);
    us_free(&b->used);
    for (int k = 0; k < RK_N; k++) gj_buf_free(&b->vals[k]);
}

static int rb_init(rbatch_t *b, tb_t *tb, int nth, wexp_t *exp, const winv_t *old, char *err, size_t err_sz) {
    memset(b, 0, sizeof *b);
    b->tb = tb; b->nth = nth; b->exp = exp; b->old = old;
    for (int k = 0; k < RK_N; k++) gj_buf_init(&b->vals[k]);
    size_t s, e;
    winv_t v;
    if (inv_span(tb->p, tb->n, (size_t)nth, &s, &e, NULL) < 0 || winv_read(tb->p, tb->n, s, e, -1, &v, NULL, 0) < 0)
        return fail(err, err_sz, "guns_layout");
    wcol_t *g = col_of(&v.lists[0], K_G);
    if (!g || !g->n) { winv_free(&v); return fail(err, err_sz, "guns_layout"); }
    b->gmax = g->v[0];
    for (size_t i = 0; i < g->n; i++) { if (g->v[i] > b->gmax) b->gmax = g->v[i]; us_add(&b->used, (uint64_t)g->v[i]); }
    b->main_n = (long long)g->n;
    for (size_t i = 0; i < v.parents.n; i++) { VPUSH(b->parents, v.parents.v[i]); us_add(&b->used, (uint64_t)v.parents.v[i]); }
    for (int l = 1; l < 5; l++) {
        wcol_t *gl = col_of(&v.lists[l], K_G);
        if (gl) for (size_t i = 0; i < gl->n; i++) us_add(&b->used, (uint64_t)gl->v[i]);
    }
    b->items_n = (long long)v.items.n;
    winv_free(&v);
    return 0;
}

/* money._fresh_guid */
static int rb_fresh(rbatch_t *b, long long *out, char *err, size_t err_sz) {
    if (b->gmax == 0x7fffffffffffffffLL) return fail(err, err_sz, "out_of_range");
    long long g = b->gmax + 1;
    while (us_has(&b->used, (uint64_t)g)) {
        if (g == 0x7fffffffffffffffLL) return fail(err, err_sz, "out_of_range");
        g++;
    }
    us_add(&b->used, (uint64_t)g);
    *out = g;
    return 0;
}

static void rb_val(rbatch_t *b, int k, const char *tok) {
    if (b->nvals[k]++) gj_buf_putc(&b->vals[k], ',');
    gj_buf_puts(&b->vals[k], tok);
}

/* RowBatch.parent_index */
static long long rb_parent_index(rbatch_t *b, long long guid) {
    for (size_t i = 0; i < b->parents.n; i++) if (b->parents.v[i] == guid) return (long long)i;
    char x[24];
    snprintf(x, sizeof x, "%lld", guid);
    rb_val(b, RK_PARENTS, x);
    VPUSH(b->parents, guid);
    us_add(&b->used, (uint64_t)guid);
    if (b->exp) VPUSH(b->exp->parents_add, guid);
    return (long long)b->parents.n - 1;
}

static void exp_main(rbatch_t *b, const char *key, long long v) {
    if (!b->exp) return;
    int c = col_index(b->old, 0, key);
    if (c >= 0) VPUSH(b->exp->add[0][c], v);
}

/* RowBatch.add_row: a main-list row registered in Items. */
static int rb_add_row(rbatch_t *b, long long pidx, uint32_t item, uint32_t slot, long long qty, int eq, long long *guid_out,
                      char *err, size_t err_sz) {
    long long g;
    if (rb_fresh(b, &g, err, err_sz) < 0) return -1;
    long long row = b->main_n;
    char x[32];
    snprintf(x, sizeof x, "%lld", g); rb_val(b, RK_G, x);
    snprintf(x, sizeof x, "%lld", pidx); rb_val(b, RK_P, x);
    snprintf(x, sizeof x, "%u", item); rb_val(b, RK_I, x);
    snprintf(x, sizeof x, "%u", slot); rb_val(b, RK_S, x);
    snprintf(x, sizeof x, "%lld", qty); rb_val(b, RK_Q, x);
    rb_val(b, RK_F, eq ? "true" : "false");
    snprintf(x, sizeof x, "%lld", (row << 4) | 1); rb_val(b, RK_ITEMS, x);
    if (g > b->gmax) b->gmax = g;
    b->main_n++;
    b->items_n++;
    exp_main(b, K_G, g); exp_main(b, K_P, pidx); exp_main(b, K_I, item); exp_main(b, K_S, slot); exp_main(b, K_Q, qty);
    exp_main(b, K_F, eq ? 1 : 0);
    if (b->exp) VPUSH(b->exp->items_add, (row << 4) | 1);
    if (guid_out) *guid_out = g;
    return 0;
}

/* RowBatch.flush: every value asked for, each list's values in one go before its closing bracket. */
static int rb_flush(rbatch_t *b, char *err, size_t err_sz) {
    long long ends[RK_N];
    int order[RK_N], no = 0;
    for (int k = 0; k < RK_N; k++) {
        if (!b->nvals[k]) continue;
        ends[k] = m_array_end(b->tb->p, b->tb->n, b->nth, RK_KEYS[k]);
        if (ends[k] < 0) return fail(err, err_sz, "guns_layout");
        for (int q = 0; q < no; q++) if (ends[order[q]] == ends[k]) return fail(err, err_sz, "guns_layout");
        order[no++] = k;
    }
    if (!no) return 0;
    /* ascending by position */
    for (int a = 1; a < no; a++)
        for (int q = a; q > 0 && ends[order[q]] < ends[order[q - 1]]; q--) { int x = order[q]; order[q] = order[q - 1]; order[q - 1] = x; }
    size_t add = 0;
    for (int q = 0; q < no; q++) add += 1 + b->vals[order[q]].len;
    uint8_t *np = malloc(b->tb->n + add + 1);
    if (!np) return fail(err, err_sz, "out of memory");
    size_t w = 0, last = 0;
    for (int q = 0; q < no; q++) {
        size_t e = (size_t)ends[order[q]];
        memcpy(np + w, b->tb->p + last, e - last); w += e - last;
        np[w++] = ',';
        memcpy(np + w, b->vals[order[q]].data, b->vals[order[q]].len); w += b->vals[order[q]].len;
        last = e;
    }
    memcpy(np + w, b->tb->p + last, b->tb->n - last); w += b->tb->n - last;
    np[w] = 0;
    free(b->tb->p);
    b->tb->p = np; b->tb->n = w; b->tb->cap = w + 1;
    for (int k = 0; k < RK_N; k++) { b->vals[k].len = 0; b->nvals[k] = 0; }
    return 0;
}

/* guns._append_weapon_row: one row in the weapons list (14 columns, the last first) and its Items entry. */
typedef struct { long long g, p; uint32_t item, slot; long long qty; int flag; long long damage, attach, x73, loc, src; int fav, x08, x59; } wrowvals_t;

static int append_weapon_row(tb_t *tb, int nth, const wrowvals_t *rv, wexp_t *exp, const winv_t *old, char *err, size_t err_sz) {
    size_t ws, we;
    if (m_member_span(tb->p, tb->n, nth, K_WEAPONS, &ws, &we) < 0) return fail(err, err_sz, "guns_layout");
    memvec m = {0};
    if (s_members(tb->p, tb->n, ws, &m) < 0 || m.n != 14) { free(m.v); return fail(err, err_sz, "guns_layout"); }
    for (int c = 0; c < 14; c++) if (!key_eq(tb->p, &m.v[c], WEAPON_COLUMNS[c])) { free(m.v); return fail(err, err_sz, "guns_layout"); }
    int has;
    size_t ds = 0, de = 0;
    if (s_typed_data(tb->p, tb->n, m.v[0].vs, &has, &ds, &de) < 0) { free(m.v); return fail(err, err_sz, "guns_layout"); }
    long long row = 0;
    if (has && de > ds) { row = 1; for (size_t i = ds; i < de; i++) if (tb->p[i] == ',') row++; }
    long long vals[14] = {rv->g, rv->p, rv->item, rv->slot, rv->qty, rv->flag, rv->damage, rv->attach, rv->x73, rv->loc,
                          rv->src, rv->fav, rv->x08, rv->x59};
    for (int c = 13; c >= 0; c--) {
        char tok[32];
        int bools = c == 5 || c == 11 || c == 12 || c == 13;
        if (bools) snprintf(tok, sizeof tok, "%s", vals[c] ? "true" : "false");
        else if (c == 2 || c == 3 || c == 7 || c == 9 || c == 10) snprintf(tok, sizeof tok, "%u", (uint32_t)vals[c]);
        else snprintf(tok, sizeof tok, "%lld", vals[c]);
        size_t vs = m.v[c].vs;
        if (tb->p[vs] == '[') {
            size_t ve = s_value_end(tb->p, tb->n, vs);
            char x[40];
            int l = snprintf(x, sizeof x, "%s%s", ve - vs > 2 ? "," : "", tok);
            if (!ve || tb_insert(tb, ve - 1, x, (size_t)l) < 0) { free(m.v); return fail(err, err_sz, "guns_layout"); }
        } else if (tb_typed_append(tb, vs, tok, strlen(tok)) < 0) { free(m.v); return fail(err, err_sz, "guns_layout"); }
        if (exp) {
            int ci = col_index(old, 2, WEAPON_COLUMNS[c]);
            if (ci >= 0) VPUSH(exp->add[2][ci], vals[c]);
        }
    }
    free(m.v);
    char it[32];
    snprintf(it, sizeof it, "%lld", (row << 4) | 3);
    if (m_append(tb, nth, K_ITEMS, it) < 0) return fail(err, err_sz, "guns_layout");
    if (exp) VPUSH(exp->items_add, (row << 4) | 3);
    return 0;
}

/* guns._add_history / items._insert_history: weapons put in OwnedWeaponsHistory in their sorted places. */
static int insert_history_at(tb_t *tb, size_t vs, uint32_t h) {
    spvec el = {0};
    if (s_elements(tb->p, tb->n, vs, &el) < 0) { free(el.v); return -1; }
    char tok[32];
    snprintf(tok, sizeof tok, "{\"$data\":\"0x%08x\"}", h);
    size_t pos = (size_t)-1;
    for (size_t i = 0; i < el.n; i++) {
        size_t dvs, dve;
        if (s_member(tb->p, tb->n, el.v[i].s, "$data", &dvs, &dve) < 0 || dve - dvs < 4) { free(el.v); return -1; }
        char hx[16] = {0};
        size_t l = dve - dvs - 4;
        if (l > 15) l = 15;
        memcpy(hx, tb->p + dvs + 3, l);
        if (strtoul(hx, NULL, 16) > h) { pos = el.v[i].s; break; }
    }
    int rc;
    if (pos == (size_t)-1) {
        size_t ve = s_value_end(tb->p, tb->n, vs);
        char x[40];
        int l = snprintf(x, sizeof x, "%s%s", el.n ? "," : "", tok);
        rc = ve ? tb_insert(tb, ve - 1, x, (size_t)l) : -1;
    } else {
        char x[40];
        int l = snprintf(x, sizeof x, "%s,", tok);
        rc = tb_insert(tb, pos, x, (size_t)l);
    }
    free(el.v);
    return rc;
}

static int add_history(tb_t *tb, int nth, const uint32_t *hs, size_t n, wexp_t *exp) {
    uint32_t *s = malloc(sizeof(uint32_t) * (n + 1));
    if (!s) return -1;
    memcpy(s, hs, sizeof(uint32_t) * n);
    qsort(s, n, sizeof(uint32_t), cmp_u32);
    for (size_t i = 0; i < n; i++) {
        size_t vs, ve;
        if (m_member_span(tb->p, tb->n, nth, K_HISTORY, &vs, &ve) < 0 || insert_history_at(tb, vs, s[i]) < 0) { free(s); return -1; }
        if (exp) VPUSH(exp->hist_add, s[i]);
    }
    free(s);
    return 0;
}

/* ================================================================ reading back */

static int col_prefix_ok(const uint8_t *ot, const wcol_t *o, const uint8_t *nt, const wcol_t *nw, const i64vec *add,
                         const szvec *fpos, const i64vec *fval) {
    if (o->bare != nw->bare) return 0;
    size_t na = add ? add->n : 0;
    if (nw->n != o->n + na) return 0;
    for (size_t i = 0; i < o->n; i++) {
        long long want = o->v[i];
        if (fpos) for (size_t q = 0; q < fpos->n; q++) if (fpos->v[q] == i) want = fval->v[q];
        if (nw->v[i] != want) return 0;
    }
    for (size_t i = 0; i < na; i++) if (nw->v[o->n + i] != add->v[i]) return 0;
    if ((o->kinds & ~nw->kinds) & 4) return 0;
    if (!o->bare) {
        /* the typed array's own text ($content) as it was */
        size_t oa = o->has_data ? o->ds : o->ve - 1, ob = o->has_data ? o->de : o->ve - 1;
        size_t na_ = nw->has_data ? nw->ds : nw->ve - 1, nb = nw->has_data ? nw->de : nw->ve - 1;
        if (oa - o->vs != na_ - nw->vs || memcmp(ot + o->vs, nt + nw->vs, oa - o->vs)) {
            if (!(o->has_data == 0 && nw->has_data)) return 0;
            /* "$data" added to an empty typed array: the rest of the object as it was */
            if (memcmp(ot + o->vs, nt + nw->vs, o->ve - 1 - o->vs)) return 0;
        }
        if (o->has_data && (o->ve - ob != nw->ve - nb || memcmp(ot + ob, nt + nb, o->ve - ob))) return 0;
    }
    return 1;
}

/* The nth inventory of new text nt is the old one (ot) plus exactly exp, and passes guns._view's checks. */
static int verify_inv(const uint8_t *ot, size_t on, const uint8_t *nt, size_t nn, int who, const wexp_t *exp,
                      int awards_changed, char *err, size_t err_sz) {
    size_t os, oe, ns, ne;
    if (inv_span(ot, on, (size_t)who, &os, &oe, NULL) < 0 || inv_span(nt, nn, (size_t)who, &ns, &ne, NULL) < 0)
        return fail(err, err_sz, "verify_failed");
    winv_t o, w;
    wview_t wv;
    char e2[64];
    if (winv_read(ot, on, os, oe, who, &o, e2, sizeof e2) < 0) { winv_free(&o); return fail(err, err_sz, "verify_failed"); }
    if (winv_read(nt, nn, ns, ne, who, &w, e2, sizeof e2) < 0 || wview_build(&w, who, &wv, e2, sizeof e2) < 0) {
        winv_free(&o); winv_free(&w);
        return fail(err, err_sz, "verify_failed");
    }
    wview_free(&wv);
    int ok = o.nm == w.nm;
    for (int i = 0; ok && i < o.nm && i < WMAX_MEMBERS; i++) {
        if (strcmp(o.mkey[i], w.mkey[i])) { ok = 0; break; }
        const char *k = o.mkey[i];
        int is_list = 0;
        for (int l = 0; l < 5; l++) if (!strcmp(k, LISTS[l])) is_list = 1;
        if (is_list || !strcmp(k, K_ITEMS) || !strcmp(k, K_PARENTS) || !strcmp(k, K_HISTORY)) continue;
        if (!strcmp(k, K_AWARDS) && awards_changed) continue;
        if (o.mve[i] - o.mvs[i] != w.mve[i] - w.mvs[i] || memcmp(ot + o.mvs[i], nt + w.mvs[i], o.mve[i] - o.mvs[i])) ok = 0;
    }
    for (int l = 0; ok && l < 5; l++) {
        wlist_t *A = &o.lists[l], *B = &w.lists[l];
        if (A->ncols != B->ncols) { ok = 0; break; }
        for (int c = 0; ok && c < A->ncols; c++) {
            if (strcmp(A->cols[c].key, B->cols[c].key)) { ok = 0; break; }
            int flags = l == 0 && !strcmp(A->cols[c].key, K_F);
            if (!col_prefix_ok(ot, &A->cols[c], nt, &B->cols[c], &exp->add[l][c], flags ? &exp->flag_pos : NULL,
                               flags ? &exp->flag_val : NULL))
                ok = 0;
        }
    }
    if (ok && (!col_prefix_ok(ot, &o.items, nt, &w.items, &exp->items_add, NULL, NULL) ||
               !col_prefix_ok(ot, &o.parents, nt, &w.parents, &exp->parents_add, NULL, NULL)))
        ok = 0;
    if (ok && awards_changed) {
        if (!o.has_awards || !o.awards_ok || !w.awards_ok ||
            !col_prefix_ok(ot, &o.award_ids, nt, &w.award_ids, &exp->award_ids_add, NULL, NULL) ||
            !col_prefix_ok(ot, &o.award_counts, nt, &w.award_counts, &exp->award_counts_add, NULL, NULL))
            ok = 0;
    }
    if (ok) {
        /* history: the old entries and the new ones, sorted, each once */
        if (w.n_history != o.n_history + exp->hist_add.n) ok = 0;
        size_t a = 0;
        for (size_t i = 0; ok && i < w.n_history; i++) {
            if (a < o.n_history && o.history[a] == w.history[i]) a++;
            else if (!u32_in(exp->hist_add.v, exp->hist_add.n, w.history[i])) ok = 0;
        }
        if (a != o.n_history) ok = 0;
    }
    winv_free(&o);
    winv_free(&w);
    return ok ? 0 : fail(err, err_sz, "verify_failed");
}

/* ================================================================ guns.held_weapons / check_kept */

typedef struct { long long guid, pguid, qty; int list, flag; uint32_t item, slot; } held_t;
typedef struct { held_t *v; size_t n, cap; int ok; } heldset_t;

static int cmp_held(const void *a, const void *b) {
    long long x = ((const held_t *)a)->guid, y = ((const held_t *)b)->guid;
    return x < y ? -1 : x > y;
}

/* Every row a character holds under its weapon container, for both characters (a character whose inventory can't be
 * read is left out). */
static void held_weapons(const uint8_t *t, size_t n, heldset_t out[2]) {
    memset(out, 0, sizeof(heldset_t) * 2);
    wsec_t s;
    if (wsec_read(t, n, &s, NULL, 0) < 0) { wsec_free(&s); return; }
    for (int who = 0; who < 2; who++) {
        if (!s.ok[who]) continue;
        const wview_t *w = &s.view[who];
        out[who].ok = 1;
        char *seen = calloc(w->n + 1, 1);
        szvec queue = {0};
        VPUSH(queue, (size_t)-1);
        long long cur = w->container;
        size_t qi = 0;
        i64vec gq = {0};
        VPUSH(gq, cur);
        while (gq.n) {
            long long g = gq.v[--gq.n];
            size_t f, k = kids_of(w, g, &f);
            for (size_t i = 0; i < k; i++) {
                size_t ri = w->by_parent[f + i];
                const wrow_t *r = &w->rows[ri];
                if (seen[ri] || r->guid == g) continue;
                seen[ri] = 1;
                held_t h = {r->guid, r->pguid, r->qty, r->list, r->flag, r->item, r->slot};
                VPUSH(out[who], h);
                VPUSH(gq, r->guid);
            }
        }
        (void)qi;
        free(queue.v); free(gq.v); free(seen);
        qsort(out[who].v, out[who].n, sizeof(held_t), cmp_held);
    }
    wsec_free(&s);
}

static void held_free(heldset_t h[2]) { free(h[0].v); free(h[1].v); memset(h, 0, sizeof(heldset_t) * 2); }

/* unequipped: GUIDs whose equipped flag may have turned off (legendary / standout kits put in use). */
static int check_kept(const heldset_t before[2], const heldset_t after[2], const i64vec unequipped[2], int strict,
                      char *err, size_t err_sz) {
    for (int who = 0; who < 2; who++) {
        if (!before[who].ok) continue;
        if (!after[who].ok) return failf(err, err_sz, "weapons_lost: %s's weapons can't be read after the edit", NAME[who]);
        for (size_t i = 0; i < before[who].n; i++) {
            const held_t *o = &before[who].v[i];
            held_t key = *o;
            const held_t *nw = bsearch(&key, after[who].v, after[who].n, sizeof(held_t), cmp_held);
            int oflag = o->flag;
            if (unequipped) for (size_t q = 0; q < unequipped[who].n; q++) if (unequipped[who].v[q] == o->guid) oflag = 0;
            int same = nw && nw->list == o->list && nw->item == o->item && nw->pguid == o->pguid &&
                       (!strict || (nw->slot == o->slot && nw->qty == o->qty && nw->flag == oflag));
            if (!same) {
                char b[16];
                return failf(err, err_sz, "weapons_lost: %s (%s) would be lost or changed", item_name(o->item, b, sizeof b), NAME[who]);
            }
        }
    }
    return 0;
}

/* ================================================================ stats (featurelib.Stats + savedit._apply_stats) */
/* The minimal part the compendium and the 100% figure need; the Completion port owns the full checklist. */

#define K_STAT_BASE "$0x92f37a48"
#define K_STAT_QUAL "$0x4d20ff5b"
#define K_STAT_OWNER "$0x46be9d78"
#define K_STAT_VAL "$0x450ce2f0"

enum { ST_INT32, ST_FLOAT, ST_BOOL, ST_U8, ST_INT16, ST_U32, ST_INT64 };
static const struct { const char *key; int type; } ST_GROUPS[] = {
    {"$0x085ee24c", ST_INT32}, {"$0x0d49085d", ST_FLOAT}, {"$0x77096582", ST_BOOL}, {"$0x21b27639", ST_BOOL},
    {"$0x456ae73c", ST_U8}, {"$0xa17a2c2b", ST_INT16}, {"$0x40ee3695", ST_U32}, {"$0x97232209", ST_INT64},
    {"$0x35e4daa8", ST_INT64},
};
#define ST_NG 9

typedef struct {
    int present;
    long long *base, *qual, *owner;
    double *val;
    size_t n;
} stgroup_t;

typedef struct { int g; size_t r; double nv; } stchange_t;

typedef struct {
    const uint8_t *t; size_t n;
    uint32_t *bt, *qt, *ot; size_t nbt, nqt, not_;
    stgroup_t g[ST_NG];
    stchange_t ch[16]; int nch;
} wstats_t;

static void wstats_free(wstats_t *s) {
    free(s->bt); free(s->qt); free(s->ot);
    for (int g = 0; g < ST_NG; g++) { free(s->g[g].base); free(s->g[g].qual); free(s->g[g].owner); free(s->g[g].val); }
    memset(s, 0, sizeof *s);
}

static int st_numlist(const uint8_t *t, size_t n, size_t vs, double **dv, long long **iv, size_t *cnt) {
    size_t arr = vs;
    if (t[vs] == '{') {
        int has; size_t ds, de;
        if (s_typed_data(t, n, vs, &has, &ds, &de) < 0) return -1;
        if (!has) { *cnt = 0; if (dv) *dv = calloc(1, sizeof(double)); if (iv) *iv = calloc(1, sizeof(long long)); return 0; }
        arr = ds - 1;
    }
    spvec el = {0};
    if (s_elements(t, n, arr, &el) < 0) { free(el.v); return -1; }
    if (dv) *dv = calloc(el.n + 1, sizeof(double));
    if (iv) *iv = calloc(el.n + 1, sizeof(long long));
    for (size_t i = 0; i < el.n; i++) {
        char b[64] = {0};
        size_t l = el.v[i].e - el.v[i].s;
        if (l > 63) l = 63;
        memcpy(b, t + el.v[i].s, l);
        if (dv) (*dv)[i] = !strcmp(b, "true") ? 1.0 : !strcmp(b, "false") ? 0.0 : strtod(b, NULL);
        if (iv) (*iv)[i] = strtoll(b, NULL, 10);
    }
    *cnt = el.n;
    free(el.v);
    return 0;
}

static int wstats_read(const uint8_t *t, size_t n, wstats_t *s) {
    memset(s, 0, sizeof *s);
    s->t = t; s->n = n;
    gj_span pl;
    if (g6_payload_span(t, n, SEC_STATS, &pl) < 0) return -1;
    size_t vs, ve;
    long long *tmp = NULL;
    size_t c;
    const char *tk[3] = {"$0x50983a95", "$0x592f1d24", "$0xe93457ea"};
    uint32_t **dst[3] = {&s->bt, &s->qt, &s->ot};
    size_t *dn[3] = {&s->nbt, &s->nqt, &s->not_};
    for (int k = 0; k < 3; k++) {
        if (s_member(t, n, pl.s, tk[k], &vs, &ve) < 0) { *dst[k] = calloc(1, 4); continue; }
        if (st_numlist(t, n, vs, NULL, &tmp, &c) < 0) return -1;
        *dst[k] = malloc(sizeof(uint32_t) * (c + 1));
        for (size_t i = 0; i < c; i++) (*dst[k])[i] = (uint32_t)((uint64_t)tmp[i] & M32);
        *dn[k] = c;
        free(tmp); tmp = NULL;
    }
    for (int g = 0; g < ST_NG; g++) {
        size_t gs, ge;
        if (s_member(t, n, pl.s, ST_GROUPS[g].key, &gs, &ge) < 0 || t[gs] != '{') continue;
        stgroup_t *G = &s->g[g];
        size_t a, b, cnt[4] = {0, 0, 0, 0};
        const char *ck[3] = {K_STAT_BASE, K_STAT_QUAL, K_STAT_OWNER};
        long long **cd[3] = {&G->base, &G->qual, &G->owner};
        for (int k = 0; k < 3; k++) {
            if (s_member(t, n, gs, ck[k], &a, &b) < 0 || st_numlist(t, n, a, NULL, cd[k], &cnt[k]) < 0) return -1;
        }
        if (s_member(t, n, gs, K_STAT_VAL, &a, &b) < 0 || st_numlist(t, n, a, &G->val, NULL, &cnt[3]) < 0) return -1;
        if (cnt[0] != cnt[1] || cnt[0] != cnt[2] || cnt[0] != cnt[3]) return -1;
        G->n = cnt[0];
        G->present = 1;
    }
    return 0;
}

/* Stats.where[(base, qual, owner)]: the last row with those hashes. */
static int st_find(const wstats_t *s, uint32_t base, uint32_t qual, uint32_t owner, int *gi, size_t *ri) {
    int found = 0;
    for (int g = 0; g < ST_NG; g++) {
        const stgroup_t *G = &s->g[g];
        if (!G->present) continue;
        for (size_t r = 0; r < G->n; r++) {
            long long b = G->base[r], q = G->qual[r], o = G->owner[r];
            if (b < 0 || (size_t)b >= s->nbt || q < 0 || (size_t)q >= s->nqt || o < 0 || (size_t)o >= s->not_) continue;
            if (s->bt[b] == base && s->qt[q] == qual && s->ot[o] == owner) { *gi = g; *ri = r; found = 1; }
        }
    }
    return found ? 0 : -1;
}

static double f32(double x) { return (double)(float)x; }

static int st_same(int type, double a, double b) {
    if (type == ST_BOOL) return (a != 0) == (b != 0);
    if (type == ST_FLOAT) { double d = a - b; if (d < 0) d = -d; double tol = (b < 0 ? -b : b) * 1e-6; return d <= (tol > 1e-6 ? tol : 1e-6); }
    return (long long)a == (long long)b;
}

static int st_value(const wstats_t *s, uint32_t base, uint32_t qual, double *out) {
    int g; size_t r;
    if (st_find(s, base, qual, g6_joaat("story000"), &g, &r) < 0) return -1;
    for (int i = 0; i < s->nch; i++) if (s->ch[i].g == g && s->ch[i].r == r) { *out = s->ch[i].nv; return 0; }
    *out = s->g[g].val[r];
    return 0;
}

/* Stats.set (owner story000). Returns -1 when the row is missing. */
static int st_set(wstats_t *s, uint32_t base, uint32_t qual, double nv) {
    int g; size_t r;
    if (st_find(s, base, qual, g6_joaat("story000"), &g, &r) < 0) return -1;
    int type = ST_GROUPS[g].type;
    if (type == ST_FLOAT) nv = f32(nv);
    double old = s->g[g].val[r];
    int at = -1;
    for (int i = 0; i < s->nch; i++) if (s->ch[i].g == g && s->ch[i].r == r) at = i;
    if (st_same(type, old, nv)) {
        if (at >= 0) { s->ch[at] = s->ch[--s->nch]; }
        return 0;
    }
    if (at < 0) { if (s->nch >= 16) return -1; at = s->nch++; }
    s->ch[at].g = g; s->ch[at].r = r; s->ch[at].nv = nv;
    return 0;
}

/* savedit._apply_stats for the changes queued (stat values only; none of them is a money or earned row). New text in
 * *out (malloc'd) or NULL when nothing changes. */
static int st_apply(wstats_t *s, uint8_t **out, size_t *out_len, int *changed, char *err, size_t err_sz) {
    static const double HI[] = {2147483647.0, 1e12, 1, 127, 32767, 4294967295.0, 9223372036854775807.0};
    *out = NULL;
    *changed = 0;
    stchange_t fin[32];
    int nf = 0;
    for (int i = 0; i < s->nch; i++) {
        int g = s->ch[i].g, type = ST_GROUPS[g].type;
        double nv = s->ch[i].nv, old = s->g[g].val[s->ch[i].r];
        if (type != ST_BOOL && (nv < 0 || nv > HI[type])) return fail(err, err_sz, "out_of_range");
        if (st_same(type, nv, old)) continue;
        fin[nf++] = s->ch[i];
    }
    /* the game-wide total (owner 0) kept equal to Lucia + Jason where it was before */
    int base_n = nf;
    for (int i = 0; i < base_n; i++) {
        int g = fin[i].g;
        stgroup_t *G = &s->g[g];
        size_t r = fin[i].r;
        if (ST_GROUPS[g].type == ST_BOOL || (G->owner[r] != 1 && G->owner[r] != 2)) continue;
        long long rr[3] = {-1, -1, -1};
        for (size_t q = 0; q < G->n; q++)
            if (G->base[q] == G->base[r] && G->qual[q] == G->qual[r] && G->owner[q] >= 0 && G->owner[q] <= 2) rr[G->owner[q]] = (long long)q;
        if (rr[0] < 0 || rr[1] < 0 || rr[2] < 0) continue;
        int explicit0 = 0;
        for (int q = 0; q < base_n; q++) if (fin[q].g == g && fin[q].r == (size_t)rr[0]) explicit0 = 1;
        if (explicit0) continue;
        double v0 = G->val[rr[0]], v1 = G->val[rr[1]], v2 = G->val[rr[2]];
        if (!st_same(ST_GROUPS[g].type, v0, v1 + v2)) continue;
        for (int q = 0; q < nf; q++) {
            if (fin[q].g != g) continue;
            if (fin[q].r == (size_t)rr[1]) v1 = fin[q].nv;
            if (fin[q].r == (size_t)rr[2]) v2 = fin[q].nv;
        }
        double tot = v1 + v2;
        if (!st_same(ST_GROUPS[g].type, tot, v0) && nf < 32) { fin[nf].g = g; fin[nf].r = (size_t)rr[0]; fin[nf].nv = tot; nf++; }
    }
    if (!nf) return 0;
    tb_t tb;
    if (tb_set(&tb, s->t, s->n) < 0) return fail(err, err_sz, "out of memory");
    for (int g = 0; g < ST_NG; g++) {
        int any = 0;
        for (int i = 0; i < nf; i++) if (fin[i].g == g) any = 1;
        if (!any) continue;
        /* savedit._val_span: the group's key once in the text, its value array after it */
        char key[24];
        snprintf(key, sizeof key, "\"%s\":", ST_GROUPS[g].key);
        long long gp = t_index(tb.p, tb.n, key, 0);
        if (gp < 0 || t_index(tb.p, tb.n, key, (size_t)gp + 1) >= 0) { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
        long long k = t_index(tb.p, tb.n, "\"" K_STAT_VAL "\":", (size_t)gp);
        if (k < 0) { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
        size_t p = (size_t)k + strlen("\"" K_STAT_VAL "\":");
        if (tb.p[p] == '{') {
            const char *pre = "{\"$content\":\"";
            if (strncmp((const char *)tb.p + p, pre, strlen(pre))) { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
            p += strlen(pre);
            while (p < tb.n && ((tb.p[p] >= 'a' && tb.p[p] <= 'z') || (tb.p[p] >= '0' && tb.p[p] <= '9') || tb.p[p] == '_')) p++;
            if (strncmp((const char *)tb.p + p, "\",\"$data\":", 10)) { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
            p += 10;
        }
        if (tb.p[p] != '[') { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
        size_t vs = p + 1;
        const uint8_t *q = memchr(tb.p + vs, ']', tb.n - vs);
        if (!q) { tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
        size_t ve = (size_t)(q - tb.p);
        /* tokens */
        szvec ts = {0}, te = {0};
        size_t a = vs;
        if (ve > vs) {
            for (size_t i = vs; i <= ve; i++) if (i == ve || tb.p[i] == ',') { VPUSH(ts, a); VPUSH(te, i); a = i + 1; }
        }
        if (ts.n != s->g[g].n) { free(ts.v); free(te.v); tb_free(&tb); return fail(err, err_sz, "layout_changed"); }
        gj_buf nb;
        gj_buf_init(&nb);
        for (size_t r = 0; r < ts.n; r++) {
            if (r) gj_buf_putc(&nb, ',');
            int hit = -1;
            for (int i = 0; i < nf; i++) if (fin[i].g == g && fin[i].r == r) hit = i;
            if (hit < 0) { gj_buf_put(&nb, tb.p + ts.v[r], te.v[r] - ts.v[r]); continue; }
            int type = ST_GROUPS[g].type;
            double v = fin[hit].nv;
            if (type == ST_BOOL) gj_buf_puts(&nb, v != 0 ? "true" : "false");
            else if (type == ST_FLOAT) gj_buf_printf(&nb, "%.6f", v);
            else gj_buf_printf(&nb, "%lld", (long long)v);
        }
        int rc = tb_splice(&tb, vs, ve, nb.data, nb.len);
        gj_buf_free(&nb); free(ts.v); free(te.v);
        if (rc < 0) { tb_free(&tb); return fail(err, err_sz, "out of memory"); }
    }
    *out = tb.p;
    *out_len = tb.n;
    *changed = nf;
    return 0;
}

/* ================================================================ compendium.apply (weapons) and checklist.apply */

#define K_DISC_LIST "$0x1b02caf4"
#define K_DISC_TYPE "$0x53786a88"
#define K_DISC_NAMES "$0x872289a1"

static uint32_t K_DISC_FLAGS_H;

/* compendium._lists for the weapons (type 5): the hashes listed, after checking every entry's two arrays. */
static int comp_weapons(const uint8_t *t, size_t n, u32vec *out, size_t *entry_vs) {
    char kf[16];
    if (!K_DISC_FLAGS_H) K_DISC_FLAGS_H = g6_joaat("Flags");
    snprintf(kf, sizeof kf, "$0x%08x", K_DISC_FLAGS_H);
    gj_span pl;
    size_t ls, le;
    if (g6_payload_span(t, n, SEC_COMP, &pl) < 0 || s_member(t, n, pl.s, K_DISC_LIST, &ls, &le) < 0) return -1;
    spvec el = {0};
    if (s_elements(t, n, ls, &el) < 0) { free(el.v); return -1; }
    int rc = 0;
    out->n = 0;
    if (entry_vs) *entry_vs = 0;
    for (size_t i = 0; i < el.n && !rc; i++) {
        size_t ts, te, ns, ne, fs, fe;
        if (s_member(t, n, el.v[i].s, K_DISC_TYPE, &ts, &te) < 0 || s_member(t, n, el.v[i].s, K_DISC_NAMES, &ns, &ne) < 0 ||
            s_member(t, n, el.v[i].s, kf, &fs, &fe) < 0) { rc = -1; break; }
        long long typ = 0, *nv = NULL, *fv = NULL;
        size_t nn = 0, nfl = 0;
        gj_span tsp = {ts, te};
        if (gj_i64(t, tsp, &typ) < 0) { rc = -1; break; }
        if (t[ns] == 'n') nn = 0; else if (st_numlist(t, n, ns, NULL, &nv, &nn) < 0) { rc = -1; break; }
        if (t[fs] == 'n') nfl = 0; else if (st_numlist(t, n, fs, NULL, &fv, &nfl) < 0) { free(nv); rc = -1; break; }
        if (nn != nfl) rc = -1;
        if (!rc && typ == 5) {
            for (size_t q = 0; q < nn; q++) VPUSH(*out, (uint32_t)((uint64_t)nv[q] & M32));
            if (entry_vs) *entry_vs = el.v[i].s;
        }
        free(nv); free(fv);
    }
    free(el.v);
    return rc;
}

int g6_wpn_compendium_weapons(gjsav_t *j, const uint32_t *ids, size_t n_ids, int unverified_ok, int *added,
                              gj_buf *log, char *err, size_t err_sz) {
    if (added) *added = 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_COMP, &t, &n, &si, err, err_sz) < 0) return -1;
    u32vec found = {0};
    if (comp_weapons(t, n, &found, NULL) < 0) { free(found.v); return fail(err, err_sz, "layout_changed"); }
    u32_sort_unique(&found);
    u32vec add = {0};
    int nw = 0, nstd = 0;
    for (size_t i = 0; i < WD_CANDS_N; i++) {
        const wd_cand_t *c = &WD_CANDS[i];
        if (has_u32(&found, c->h) || u32_in(add.v, add.n, c->h)) continue;
        if (ids && !u32_in(ids, n_ids, c->h)) continue;
        if (!c->seen && !unverified_ok) continue;
        VPUSH(add, c->h);
        nw += c->c_weapons;
        nstd += c->c_standard;
    }
    free(found.v);
    if (!add.n) { free(add.v); return 0; }
    /* compendium._append: Flags first (later in the text), then NameHashes */
    tb_t tb;
    if (tb_set(&tb, t, n) < 0) { free(add.v); return fail(err, err_sz, "out of memory"); }
    char kf[16];
    snprintf(kf, sizeof kf, "$0x%08x", K_DISC_FLAGS_H);
    u32vec tmp = {0};
    size_t ev = 0;
    int rc = comp_weapons(tb.p, tb.n, &tmp, &ev);
    free(tmp.v);
    size_t ns, ne, fs, fe;
    if (rc < 0 || !ev || s_member(tb.p, tb.n, ev, K_DISC_NAMES, &ns, &ne) < 0 || s_member(tb.p, tb.n, ev, kf, &fs, &fe) < 0 || ns >= fs) {
        tb_free(&tb); free(add.v);
        return fail(err, err_sz, "layout_changed");
    }
    gj_buf ft, nt;
    gj_buf_init(&ft); gj_buf_init(&nt);
    for (size_t i = 0; i < add.n; i++) {
        gj_buf_printf(&ft, "%s1", i ? "," : "");
        gj_buf_printf(&nt, "%s%u", i ? "," : "", add.v[i]);
    }
    rc = tb_typed_append(&tb, fs, ft.data, ft.len);
    if (!rc) rc = tb_typed_append(&tb, ns, nt.data, nt.len);
    gj_buf_free(&ft); gj_buf_free(&nt);
    if (rc < 0) { tb_free(&tb); free(add.v); return fail(err, err_sz, "layout_changed"); }
    /* the counters */
    const uint8_t *st_t;
    size_t st_n, st_i;
    if (g6_section(j, SEC_STATS, &st_t, &st_n, &st_i, err, err_sz) < 0) { tb_free(&tb); free(add.v); return -1; }
    wstats_t st;
    double cw, cs;
    uint32_t studied = g6_joaat("studied");
    if (wstats_read(st_t, st_n, &st) < 0 || st_value(&st, studied, g6_joaat("weapons"), &cw) < 0 ||
        st_value(&st, studied, 0x8dc8c123U, &cs) < 0) {
        wstats_free(&st); tb_free(&tb); free(add.v);
        return fail(err, err_sz, "layout_changed");
    }
    st_set(&st, studied, g6_joaat("weapons"), cw + nw);
    st_set(&st, studied, 0x8dc8c123U, cs + nstd);
    double c = cs + nstd, tot = 50;
    double pct = f32(f32((c < tot ? c : tot) / tot) * 100.0);
    st_set(&st, g6_joaat("totalprogressmade"), g6_joaat("weaponsdiscovered"), pct);
    uint8_t *snew = NULL;
    size_t snl = 0;
    int changed = 0;
    if (st_apply(&st, &snew, &snl, &changed, err, err_sz) < 0) { wstats_free(&st); tb_free(&tb); free(add.v); return -1; }
    wstats_free(&st);
    /* read back: the new weapons listed */
    u32vec chk = {0};
    if (comp_weapons(tb.p, tb.n, &chk, NULL) < 0) rc = -1;
    for (size_t i = 0; !rc && i < add.n; i++) if (!u32_in(chk.v, chk.n, add.v[i])) rc = -1;
    free(chk.v);
    if (rc < 0) { free(snew); tb_free(&tb); free(add.v); return fail(err, err_sz, "verify_failed"); }
    rc = gjsav_replace(j, si, tb.p, tb.n, err, err_sz);
    tb_free(&tb);
    if (!rc && snew) {
        if (g6_section(j, SEC_STATS, &st_t, &st_n, &st_i, err, err_sz) < 0) rc = -1;
        else rc = gjsav_replace(j, st_i, snew, snl, err, err_sz);
    }
    free(snew);
    if (!rc) {
        if (added) *added = (int)add.n;
        if (log) gj_buf_printf(log, "compendium: %zu weapons discovered (standard issue +%d)\n", add.n, nstd);
    }
    free(add.v);
    return rc;
}

int g6_wpn_checklist_recompute(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_STATS, &t, &n, &si, err, err_sz) < 0) return -1;
    wstats_t st;
    uint32_t tp = g6_joaat("totalprogressmade");
    double old;
    if (wstats_read(t, n, &st) < 0 || st_value(&st, tp, 0, &old) < 0) { wstats_free(&st); return fail(err, err_sz, "layout_changed"); }
    double acc = 0.0;
    for (size_t i = 0; i < WD_LINES_N; i++) {
        double p = 0.0;
        if (st_value(&st, tp, WD_LINES[i].qual, &p) < 0) p = 0.0;
        acc = f32(acc + f32(f32(WD_LINES[i].weight / 100.0) * f32(p)));
    }
    st_set(&st, tp, 0, acc);
    uint8_t *snew = NULL;
    size_t snl = 0;
    int changed = 0;
    if (st_apply(&st, &snew, &snl, &changed, err, err_sz) < 0) { wstats_free(&st); return -1; }
    wstats_free(&st);
    if (!snew) return 0;
    int rc = gjsav_replace(j, si, snew, snl, err, err_sz);
    free(snew);
    if (!rc && log) gj_buf_printf(log, "100%% completion: %.6f -> %.6f\n", old, acc);
    return rc;
}

/* guns._discover: what the characters now have (and, everything, every weapon and finish the saves list) put in the
 * compendium, then the 100% figure. */
static int discover(gjsav_t *j, const u32vec *hashes, int everything, int named_kits, gj_buf *log, char *err, size_t err_sz) {
    if (!hashes->n && !everything) return 0;
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_COMP, &t, &n, &si, err, err_sz) < 0) return -1;
    u32vec found = {0}, miss = {0};
    if (comp_weapons(t, n, &found, NULL) < 0) { free(found.v); return fail(err, err_sz, "layout_changed"); }
    u32_sort_unique(&found);
    int unverified = 0;
    for (size_t i = 0; i < WD_CANDS_N; i++) {
        const wd_cand_t *c = &WD_CANDS[i];
        int want = u32_in(hashes->v, hashes->n, c->h) && !u32_bs(wd_unlisted, WD_UNLISTED_N, c->h);
        if (everything && (c->seen || (named_kits && c->named_finish))) want = 1;
        if (!want || has_u32(&found, c->h) || u32_in(miss.v, miss.n, c->h)) continue;
        VPUSH(miss, c->h);
        if (!c->seen) unverified = 1;
    }
    free(found.v);
    if (!miss.n) { free(miss.v); return 0; }
    int added = 0;
    int rc = g6_wpn_compendium_weapons(j, miss.v, miss.n, unverified, &added, log, err, err_sz);
    if (!rc && (size_t)added != miss.n) rc = fail(err, err_sz, "verify_failed");
    free(miss.v);
    if (!rc) rc = g6_wpn_checklist_recompute(j, log, err, err_sz);
    return rc;
}

/* ================================================================ weaponunlocks.py */

#define K_UNLOCK_IDS "$0xc17a88eb"
#define K_UNLOCK_STATES "$0xd681b464"

typedef struct { uint32_t id; int sec; size_t pos; int state; } ufound_t;
typedef struct { int sec; size_t ds, de; int has; } ulist_t;
typedef struct { ufound_t *v; size_t n, cap; ulist_t lists[16]; int nl; } unlocks_t;

static int cmp_ufound(const void *a, const void *b) { return cmp_u32(&((const ufound_t *)a)->id, &((const ufound_t *)b)->id); }

static size_t count_of(const uint8_t *t, size_t n, const char *needle) {
    size_t c = 0;
    long long p = 0;
    while ((p = t_index(t, n, needle, (size_t)p)) >= 0) { c++; p++; }
    return c;
}

/* challenges._typed: a typed array of this $content with nothing but its "$data". */
static int typed_of(const uint8_t *t, size_t n, size_t obj, const char *content, size_t *ds, size_t *de, int *has) {
    memvec m = {0};
    if (s_members(t, n, obj, &m) < 0) { free(m.v); return -1; }
    int okc = 0;
    *has = 0;
    for (size_t i = 0; i < m.n; i++) {
        if (key_eq(t, &m.v[i], "$content")) {
            size_t l = strlen(content);
            okc = m.v[i].ve - m.v[i].vs == l + 2 && t[m.v[i].vs] == '"' && !memcmp(t + m.v[i].vs + 1, content, l);
        } else if (key_eq(t, &m.v[i], "$data")) {
            if (t[m.v[i].vs] != '[') { free(m.v); return -1; }
            *has = 1; *ds = m.v[i].vs + 1; *de = m.v[i].ve - 1;
        } else { free(m.v); return -1; }
    }
    free(m.v);
    return okc ? 0 : -1;
}

static int tok_list(const uint8_t *t, size_t ds, size_t de, szvec *ts, szvec *te) {
    ts->n = te->n = 0;
    if (de <= ds) return 0;
    size_t a = ds;
    for (size_t i = ds; i <= de; i++) if (i == de || t[i] == ',') { VPUSH(*ts, a); VPUSH(*te, i); a = i + 1; }
    return 0;
}

/* weaponunlocks._lists over every section of the save. */
static int unlocks_read(const gjsav_t *j, unlocks_t *u) {
    memset(u, 0, sizeof *u);
    int rc = 0;
    for (uint32_t k = 0; k < j->n && !rc; k++) {
        const uint8_t *t = j->buf + j->off[k];
        size_t n = j->sz[k];
        size_t ci = count_of(t, n, "\"" K_UNLOCK_IDS "\""), cs = count_of(t, n, "\"" K_UNLOCK_STATES "\"");
        if (!ci && !cs) continue;
        if (ci != 1 || cs != 1) { rc = -1; break; }
        gj_span pl;
        size_t is, ie, ss, se;
        if (g6_payload_span(t, n, j->hash[k], &pl) < 0 || s_member(t, n, pl.s, K_UNLOCK_IDS, &is, &ie) < 0 ||
            s_member(t, n, pl.s, K_UNLOCK_STATES, &ss, &se) < 0) { rc = -1; break; }
        size_t ids_s = 0, ids_e = 0, st_s = 0, st_e = 0;
        int hi = 0, hs = 0;
        if (typed_of(t, n, is, "int_array", &ids_s, &ids_e, &hi) < 0 || typed_of(t, n, ss, "char_array", &st_s, &st_e, &hs) < 0) { rc = -1; break; }
        szvec a = {0}, b = {0}, c = {0}, d = {0};
        if (hi) tok_list(t, ids_s, ids_e, &a, &b);
        if (hs) tok_list(t, st_s, st_e, &c, &d);
        if (a.n != c.n || u->nl >= 16) rc = -1;
        for (size_t i = 0; !rc && i < a.n; i++) {
            char x[32] = {0};
            size_t l = b.v[i] - a.v[i];
            if (!l || l > 20) { rc = -1; break; }
            memcpy(x, t + a.v[i], l);
            for (size_t q = (x[0] == '-'); q < l; q++) if (x[q] < '0' || x[q] > '9') rc = -1;
            if (rc || (x[0] == '-' && l == 1)) { rc = -1; break; }
            long long v = strtoll(x, NULL, 10);
            if (v < -2147483648LL || v > 4294967295LL) { rc = -1; break; }
            size_t sl = d.v[i] - c.v[i];
            if (sl < 1 || sl > 3) { rc = -1; break; }
            int sv = 0;
            for (size_t q = 0; q < sl; q++) {
                uint8_t ch = t[c.v[i] + q];
                if (ch < '0' || ch > '9') { rc = -1; break; }
                sv = sv * 10 + (ch - '0');
            }
            if (rc || sv > 255) { rc = -1; break; }
            ufound_t f = {(uint32_t)((uint64_t)v & M32), (int)k, i, sv};
            VPUSH(*u, f);
        }
        if (!rc) {
            u->lists[u->nl].sec = (int)k;
            u->lists[u->nl].has = hs;
            u->lists[u->nl].ds = st_s;
            u->lists[u->nl].de = st_e;
            u->nl++;
        }
        free(a.v); free(b.v); free(c.v); free(d.v);
    }
    if (!rc && u->n) {
        qsort(u->v, u->n, sizeof(ufound_t), cmp_ufound);
        for (size_t i = 1; i < u->n; i++) if (u->v[i].id == u->v[i - 1].id) rc = -1;
    }
    return rc;
}

static const ufound_t *ufind(const unlocks_t *u, uint32_t id) {
    ufound_t key = {id, 0, 0, 0};
    return u->n ? bsearch(&key, u->v, u->n, sizeof(ufound_t), cmp_ufound) : NULL;
}

/* weaponunlocks.owned: {variant kit or garment: owners}, from Lucia's and Jason's rows (bit 1 Lucia, 2 Jason). */
typedef struct { uint32_t id; int who; } uowned_t;
typedef VEC(uowned_t) uownvec;

static int cmp_uowned(const void *a, const void *b) { return cmp_u32(&((const uowned_t *)a)->id, &((const uowned_t *)b)->id); }

static int unlock_owned(const gjsav_t *j, uownvec *out) {
    out->n = 0;
    const uint8_t *t;
    size_t n, si;
    if (g6_section((gjsav_t *)j, SEC_INV, &t, &n, &si, NULL, 0) < 0) return 0;
    wsec_t s;
    if (wsec_read(t, n, &s, NULL, 0) < 0) { wsec_free(&s); return 0; }
    for (int who = 0; who < 2; who++) {
        if (!s.ok[who]) continue;
        u32vec items = {0};
        for (size_t i = 0; i < s.view[who].n; i++) VPUSH(items, s.view[who].rows[i].item);
        u32_sort_unique(&items);
        for (size_t i = 0; i < items.n; i++) {
            uint32_t x = items.v[i];
            if (!u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, x) && !u32_bs(wd_garments, WD_GARMENTS_N, x)) continue;
            int found = 0;
            for (size_t q = 0; q < out->n; q++) if (out->v[q].id == x) { out->v[q].who |= 1 << who; found = 1; }
            if (!found) { uowned_t o = {x, 1 << who}; VPUSH(*out, o); }
        }
        free(items.v);
    }
    wsec_free(&s);
    if (out->n) qsort(out->v, out->n, sizeof(uowned_t), cmp_uowned);
    return 0;
}

/* weaponunlocks.held: every item any inventory's rows hold (all of them); -1 when one can't be read. */
static int unlock_held(const gjsav_t *j, u32vec *out) {
    out->n = 0;
    const uint8_t *t;
    size_t n, si;
    if (g6_section((gjsav_t *)j, SEC_INV, &t, &n, &si, NULL, 0) < 0) return -1;
    size_t a, z, cnt = 0;
    if (inv_span(t, n, 0, &a, &z, &cnt) < 0) return -1;
    for (size_t i = 0; i < cnt; i++) {
        if (inv_span(t, n, i, &a, &z, NULL) < 0) return -1;
        if (t[a] != '{') continue;
        for (int l = 0; l < 5; l++) {
            size_t ls, le, is, ie;
            if (s_member(t, n, a, LISTS[l], &ls, &le) < 0) continue;
            if (t[ls] != '{' || s_member(t, n, ls, K_I, &is, &ie) < 0) return -1;
            long long *iv = NULL;
            size_t c = 0;
            if (st_numlist(t, n, is, NULL, &iv, &c) < 0) { free(iv); return -1; }
            for (size_t q = 0; q < c; q++) VPUSH(*out, (uint32_t)((uint64_t)iv[q] & M32));
            free(iv);
        }
    }
    u32_sort_unique(out);
    return 0;
}

typedef struct { uint32_t id; int sec; size_t pos; int old, nw; } utodo_t;
typedef VEC(utodo_t) utodovec;

/* weaponunlocks._plan. Returns -1 (unlock_layout) when the lists can't be read and there is something to raise. */
static int unlock_plan(const gjsav_t *j, unlocks_t *u, utodovec *todo, u32vec *unlisted, uownvec *have) {
    todo->n = 0;
    unlisted->n = 0;
    unlock_owned(j, have);
    int lrc = unlocks_read(j, u);
    if (!have->n) {
        if (lrc < 0) { u->n = 0; return 0; }
    } else if (lrc < 0) return -1;
    for (size_t i = 0; i < have->n; i++) {
        uint32_t k = have->v[i].id;
        const ufound_t *f = ufind(u, k);
        int variant = u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, k);
        if (!f) { if (variant) VPUSH(*unlisted, k); continue; }
        int nw = variant ? (f->state | 15) : (f->state == 0 ? 15 : f->state);
        if (nw != f->state) { utodo_t x = {k, f->sec, f->pos, f->state, nw}; VPUSH(*todo, x); }
    }
    /* _stale: variants at 15 nobody holds any more */
    u32vec cand = {0};
    for (size_t i = 0; i < u->n; i++) {
        const ufound_t *f = &u->v[i];
        if (!u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, f->id) || u32_bs(wd_game_unheld, WD_GAME_UNHELD_N, f->id)) continue;
        int owned = 0;
        for (size_t q = 0; q < have->n; q++) if (have->v[q].id == f->id) owned = 1;
        if (owned || (f->state & 15) != 15) continue;
        VPUSH(cand, f->id);
    }
    if (cand.n) {
        u32vec rows = {0};
        if (unlock_held(j, &rows) == 0) {
            for (size_t i = 0; i < cand.n; i++) {
                if (has_u32(&rows, cand.v[i])) continue;
                const ufound_t *f = ufind(u, cand.v[i]);
                utodo_t x = {f->id, f->sec, f->pos, f->state, f->state & ~15};
                int dup = 0;
                for (size_t q = 0; q < todo->n; q++) if (todo->v[q].id == x.id) { todo->v[q] = x; dup = 1; }
                if (!dup) VPUSH(*todo, x);
            }
        }
        free(rows.v);
    }
    free(cand.v);
    return 0;
}

/* weaponunlocks._apply: the states rewritten in the lists' text, read back. only_unheld: after_removal. */
static int unlock_apply(gjsav_t *j, int only_unheld, int quiet_layout, gj_buf *log, char *err, size_t err_sz) {
    gjsav_begin_feature(j);
    unlocks_t u;
    utodovec todo = {0};
    u32vec unlisted = {0};
    uownvec have = {0};
    int rc = unlock_plan(j, &u, &todo, &unlisted, &have);
    if (rc < 0) {
        free(u.v); free(todo.v); free(unlisted.v); free(have.v);
        return quiet_layout ? 0 : fail(err, err_sz, "unlock_layout");
    }
    if (only_unheld) {
        size_t w = 0;
        for (size_t i = 0; i < todo.n; i++)
            if (u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, todo.v[i].id) && todo.v[i].nw < todo.v[i].old) todo.v[w++] = todo.v[i];
        todo.n = w;
    }
    int raised = 0, garm = 0, lowered = 0;
    for (size_t i = 0; i < todo.n; i++) {
        int variant = u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, todo.v[i].id);
        if (!variant) garm++;
        else if (todo.v[i].nw > todo.v[i].old) raised++;
        else lowered++;
    }
    for (int li = 0; !rc && li < u.nl && todo.n; li++) {
        int sec = u.lists[li].sec;
        int any = 0;
        for (size_t i = 0; i < todo.n; i++) if (todo.v[i].sec == sec) any = 1;
        if (!any) continue;
        if (!u.lists[li].has) { rc = fail(err, err_sz, "verify_failed"); break; }
        const uint8_t *t = j->buf + j->off[sec];
        size_t n = j->sz[sec];
        szvec ts = {0}, te = {0};
        tok_list(t, u.lists[li].ds, u.lists[li].de, &ts, &te);
        gj_buf nb;
        gj_buf_init(&nb);
        gj_buf_put(&nb, t, u.lists[li].ds);
        for (size_t p = 0; p < ts.n; p++) {
            if (p) gj_buf_putc(&nb, ',');
            int hit = -1;
            for (size_t i = 0; i < todo.n; i++) if (todo.v[i].sec == sec && todo.v[i].pos == p) hit = (int)i;
            if (hit < 0) { gj_buf_put(&nb, t + ts.v[p], te.v[p] - ts.v[p]); continue; }
            char old[8];
            int ol = snprintf(old, sizeof old, "%d", todo.v[hit].old);
            if ((size_t)ol != te.v[p] - ts.v[p] || memcmp(old, t + ts.v[p], (size_t)ol)) { rc = fail(err, err_sz, "verify_failed"); break; }
            gj_buf_printf(&nb, "%d", todo.v[hit].nw);
        }
        if (!rc) gj_buf_put(&nb, t + u.lists[li].de, n - u.lists[li].de);
        free(ts.v); free(te.v);
        if (!rc) rc = gjsav_replace(j, (size_t)sec, (const uint8_t *)nb.data, nb.len, err, err_sz);
        gj_buf_free(&nb);
    }
    if (!rc && todo.n) {
        /* read back: each id at its new state, and nothing left to change */
        unlocks_t u2;
        utodovec t2 = {0};
        u32vec ul2 = {0};
        uownvec h2 = {0};
        if (unlocks_read(j, &u2) < 0) rc = fail(err, err_sz, "verify_failed");
        for (size_t i = 0; !rc && i < todo.n; i++) {
            const ufound_t *f = ufind(&u2, todo.v[i].id);
            if (!f || f->state != todo.v[i].nw) rc = fail(err, err_sz, "verify_failed");
        }
        free(u2.v);
        if (!rc && unlock_plan(j, &u2, &t2, &ul2, &h2) == 0) {
            size_t left = 0;
            for (size_t i = 0; i < t2.n; i++)
                if (!only_unheld || (u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, t2.v[i].id) && t2.v[i].nw < t2.v[i].old)) left++;
            if (left) rc = fail(err, err_sz, "verify_failed");
        }
        free(u2.v); free(t2.v); free(ul2.v); free(h2.v);
    }
    if (!rc && log && todo.n) {
        if (raised) gj_buf_printf(log, "Weapon variants made equippable: %d\n", raised);
        if (garm) gj_buf_printf(log, "Owned garments shown in the wardrobe: %d\n", garm);
        if (lowered) gj_buf_printf(log, "Weapon variants no longer held, no longer marked owned: %d\n", lowered);
    }
    free(u.v); free(todo.v); free(unlisted.v); free(have.v);
    return rc;
}

/* weaponunlocks.after_edit (items.apply, guns.apply) and after_removal (gungear.apply): unlock_layout leaves the save. */
static int unlock_after_edit(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) { return unlock_apply(j, 0, 1, log, err, err_sz); }
static int unlock_after_removal(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) { return unlock_apply(j, 1, 1, log, err, err_sz); }

int g6_fix_variants_parse(const uint8_t *t, size_t n, gj_span v, int *out, char *err, size_t err_sz) {
    *out = 0;
    if (gj_tok_raw_eq(t, v, "true")) { *out = 1; return 0; }
    if (gj_tok_raw_eq(t, v, "false") || gj_tok_raw_eq(t, v, "null")) return 0;
    if (t[v.s] == '{') {
        memvec m = {0};
        if (r_members(t, n, v.s, &m) == 0 && m.n == 1 && key_eq(t, &m.v[0], "variants")) {
            gj_span x = {m.v[0].vs, m.v[0].ve};
            if (gj_tok_streq(t, x, "owned")) { free(m.v); *out = 1; return 0; }
        }
        free(m.v);
    }
    return fail(err, err_sz, "bad_request");
}

int g6_fix_variants_apply(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    wpn_init();
    return unlock_apply(j, 0, 0, log, err, err_sz);
}

int g6_fix_variants_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    wpn_init();
    unlocks_t u;
    utodovec todo = {0};
    u32vec unlisted = {0};
    uownvec have = {0};
    if (unlock_plan(j, &u, &todo, &unlisted, &have) < 0) {
        gj_buf_puts(out, "{\"count\":0,\"ids\":[],\"owned\":0,\"unlisted\":0,\"garments\":0,\"stale\":0,\"staleIds\":[],\"problem\":\"unlock_layout\"}");
    } else {
        int owned = 0, garm = 0;
        for (size_t i = 0; i < have.n; i++) if (u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, have.v[i].id)) owned++;
        gj_buf_puts(out, "{\"count\":");
        int cnt = 0, stale = 0;
        for (size_t i = 0; i < todo.n; i++) {
            int variant = u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, todo.v[i].id);
            if (variant && todo.v[i].nw > todo.v[i].old) cnt++;
            else if (variant) stale++;
            else garm++;
        }
        gj_buf_printf(out, "%d,\"ids\":[", cnt);
        int first = 1;
        for (size_t i = 0; i < todo.n; i++)
            if (u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, todo.v[i].id) && todo.v[i].nw > todo.v[i].old) {
                gj_buf_printf(out, "%s\"%08x\"", first ? "" : ",", todo.v[i].id);
                first = 0;
            }
        gj_buf_printf(out, "],\"owned\":%d,\"unlisted\":%zu,\"garments\":%d,\"stale\":%d,\"staleIds\":[", owned, unlisted.n, garm, stale);
        first = 1;
        for (size_t i = 0; i < todo.n; i++)
            if (u32_bs(wd_variant_kits, WD_VARIANT_KITS_N, todo.v[i].id) && todo.v[i].nw < todo.v[i].old) {
                gj_buf_printf(out, "%s\"%08x\"", first ? "" : ",", todo.v[i].id);
                first = 0;
            }
        gj_buf_puts(out, "],\"problem\":null}");
    }
    free(u.v); free(todo.v); free(unlisted.v); free(have.v);
    return 0;
}

/* ================================================================ choices: shared parsing */

/* The request's JSON may hold whitespace: its objects and arrays are read with gta6_json's scanner. */
static int r_members(const uint8_t *t, size_t n, size_t obj, memvec *out) {
    out->n = 0;
    gj_ws(t, n, obj, &obj);
    if (obj >= n || t[obj] != '{') return -1;
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj, i, &k, &v);
        if (r < 0) return -1;
        if (r == 1) return 0;
        mem_t m = {k.s, k.e, v.s, v.e};
        if (VPUSH(*out, m) < 0) return -1;
    }
}

static int r_elements(const uint8_t *t, size_t n, size_t arr, spvec *out) {
    out->n = 0;
    gj_ws(t, n, arr, &arr);
    if (arr >= n || t[arr] != '[') return -1;
    for (size_t i = 0;; i++) {
        gj_span v;
        int r = gj_array_n(t, n, arr, i, &v);
        if (r < 0) return -1;
        if (r == 1) return 0;
        if (VPUSH(*out, v) < 0) return -1;
    }
}

/* A JSON string token holding 8 hex digits, with or without 0x (guns._HEX / items._hex). */
static int tok_hex(const uint8_t *t, size_t vs, size_t ve, uint32_t *out) {
    gj_span s = {vs, ve};
    char b[24];
    if (gj_tok_str(t, s, b, sizeof b) < 0) return -1;
    const char *p = b;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    if (strlen(p) != 8) return -1;
    uint32_t x = 0;
    for (int i = 0; i < 8; i++) {
        char c = p[i];
        x <<= 4;
        if (c >= '0' && c <= '9') x |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') x |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') x |= (uint32_t)(c - 'A' + 10);
        else return -1;
    }
    *out = x;
    return 0;
}

static int tok_null(const uint8_t *t, size_t vs, size_t ve) { gj_span s = {vs, ve}; return gj_tok_raw_eq(t, s, "null"); }
static int tok_is_bool(const uint8_t *t, size_t vs, size_t ve, int *b) {
    gj_span s = {vs, ve};
    if (gj_tok_raw_eq(t, s, "true")) { *b = 1; return 1; }
    if (gj_tok_raw_eq(t, s, "false")) { *b = 0; return 1; }
    return 0;
}
/* Python truthiness of a JSON value (for choice.get('named') and the like). */
static int tok_truthy(const uint8_t *t, size_t vs, size_t ve) {
    gj_span s = {vs, ve};
    if (gj_tok_raw_eq(t, s, "true")) return 1;
    if (gj_tok_raw_eq(t, s, "false") || gj_tok_raw_eq(t, s, "null") || gj_tok_raw_eq(t, s, "0") ||
        gj_tok_raw_eq(t, s, "\"\"") || gj_tok_raw_eq(t, s, "[]") || gj_tok_raw_eq(t, s, "{}")) return 0;
    return 1;
}

typedef struct { int set, all, named; u32vec ids; } wsel_t;

static void wsel_free(wsel_t *s) { free(s->ids.v); memset(s, 0, sizeof *s); }

/* 'all' or a list of hex strings (each once, in the order given). */
static int parse_sel(const uint8_t *t, size_t n, size_t vs, size_t ve, wsel_t *out) {
    memset(out, 0, sizeof *out);
    out->set = 1;
    gj_span s = {vs, ve};
    if (gj_tok_streq(t, s, "all")) { out->all = 1; return 0; }
    if (t[vs] != '[') return -1;
    spvec el = {0};
    if (r_elements(t, n, vs, &el) < 0) { free(el.v); return -1; }
    for (size_t i = 0; i < el.n; i++) if (t[el.v[i].s] != '"') { free(el.v); return -1; }
    for (size_t i = 0; i < el.n; i++) {
        uint32_t h;
        if (tok_hex(t, el.v[i].s, el.v[i].e, &h) < 0) { free(el.v); return -1; }
        if (!u32_in(out->ids.v, out->ids.n, h)) VPUSH(out->ids, h);
    }
    out->named = 1;
    free(el.v);
    return 0;
}

static int who_key(const uint8_t *t, const mem_t *m) {
    if (key_eq(t, m, "lucia")) return 0;
    if (key_eq(t, m, "jason")) return 1;
    return -1;
}

/* ================================================================ guns.py */

struct g6_guns_choice {
    wsel_t verified[2], experimental[2], copy[2];     /* resolved: verified/experimental hold the specs in order */
    wsel_t variants[2], mods[2], legendary[2];
    int named, discover, complete;
    int standout_set, standout_all;
    u32vec standout;
};

void g6_guns_free(g6_guns_choice_t *c) {
    if (!c) return;
    for (int w = 0; w < 2; w++) {
        wsel_free(&c->verified[w]); wsel_free(&c->experimental[w]); wsel_free(&c->copy[w]);
        wsel_free(&c->variants[w]); wsel_free(&c->mods[w]); wsel_free(&c->legendary[w]);
    }
    free(c->standout.v);
    free(c);
}

static const uint32_t *offered_of(int who, size_t *n) { *n = who ? WD_OFFERED_JASON_N : WD_OFFERED_LUCIA_N; return who ? wd_offered_jason : wd_offered_lucia; }
static const uint32_t *experimental_of(int who, size_t *n) {
    *n = who ? WD_EXPERIMENTAL_JASON_N : WD_EXPERIMENTAL_LUCIA_N;
    return who ? wd_experimental_jason : wd_experimental_lucia;
}

static int is_thrown(uint32_t spec) { const wd_recipe_t *r = recipe_of(spec); return r && r->thrown; }

/* guns._parse_specs: the specs of 'all' or the ids, in the allowed list's order. */
static int resolve_specs(wsel_t *s, const uint32_t *allowed, size_t na, char *err, size_t err_sz) {
    if (s->all) {
        s->ids.n = 0;
        for (size_t i = 0; i < na; i++) VPUSH(s->ids, allowed[i]);
        s->named = 0;
        return 0;
    }
    for (size_t i = 0; i < s->ids.n; i++)
        if (!u32_in(allowed, na, s->ids.v[i])) {
            char b[16];
            return failf(err, err_sz, "not_offered: Weapon '%s' (0x%08X) is not offered here", item_name(s->ids.v[i], b, sizeof b), s->ids.v[i]);
        }
    u32vec o = {0};
    for (size_t i = 0; i < na; i++) if (u32_in(s->ids.v, s->ids.n, allowed[i])) VPUSH(o, allowed[i]);
    free(s->ids.v);
    s->ids = o;
    return 0;
}

static int parse_who_sub(const uint8_t *t, size_t n, size_t vs, wsel_t out[2], char *err, size_t err_sz) {
    if (t[vs] != '{') return fail(err, err_sz, "bad_request");
    memvec m = {0};
    if (r_members(t, n, vs, &m) < 0) { free(m.v); return fail(err, err_sz, "bad_request"); }
    for (size_t i = 0; i < m.n; i++) if (who_key(t, &m.v[i]) < 0) { free(m.v); return fail(err, err_sz, "bad_request"); }
    for (size_t i = 0; i < m.n; i++) {
        int w = who_key(t, &m.v[i]);
        if (tok_null(t, m.v[i].vs, m.v[i].ve)) continue;
        wsel_free(&out[w]);
        if (parse_sel(t, n, m.v[i].vs, m.v[i].ve, &out[w]) < 0) { free(m.v); return fail(err, err_sz, "bad_request"); }
    }
    free(m.v);
    return 0;
}

int g6_guns_parse(const uint8_t *t, size_t n, gj_span obj, g6_guns_choice_t **out, char *err, size_t err_sz) {
    wpn_init();
    *out = NULL;
    if (t[obj.s] != '{') return fail(err, err_sz, "bad_request");
    g6_guns_choice_t *c = calloc(1, sizeof *c);
    if (!c) return fail(err, err_sz, "out of memory");
    memvec m = {0};
    if (r_members(t, n, obj.s, &m) < 0) goto bad;
    /* _extras */
    for (size_t i = 0; i < m.n; i++) {
        int b;
        if ((key_eq(t, &m.v[i], "named") || key_eq(t, &m.v[i], "discover") || key_eq(t, &m.v[i], "complete")) &&
            !tok_is_bool(t, m.v[i].vs, m.v[i].ve, &b)) goto bad;
    }
    for (size_t i = 0; i < m.n; i++) {
        wsel_t *dst = key_eq(t, &m.v[i], "variants") ? c->variants : key_eq(t, &m.v[i], "mods") ? c->mods :
                      key_eq(t, &m.v[i], "legendary") ? c->legendary : NULL;
        if (!dst || tok_null(t, m.v[i].vs, m.v[i].ve)) continue;
        if (parse_who_sub(t, n, m.v[i].vs, dst, err, err_sz) < 0) goto fail_;
        /* _parse_owned: a set of hashes, no order */
    }
    for (size_t i = 0; i < m.n; i++) {
        if (key_eq(t, &m.v[i], "named")) c->named = tok_truthy(t, m.v[i].vs, m.v[i].ve);
        if (key_eq(t, &m.v[i], "discover")) c->discover = tok_truthy(t, m.v[i].vs, m.v[i].ve);
        if (key_eq(t, &m.v[i], "complete")) c->complete = tok_truthy(t, m.v[i].vs, m.v[i].ve);
    }
    if (c->complete) {
        for (int w = 0; w < 2; w++) {
            wsel_free(&c->variants[w]); wsel_free(&c->mods[w]);
            c->variants[w].set = c->variants[w].all = 1;
            c->mods[w].set = c->mods[w].all = 1;
        }
        c->discover = 1;
    }
    /* _choice over the other keys */
    for (size_t i = 0; i < m.n; i++) {
        mem_t *mm = &m.v[i];
        if (key_eq(t, mm, "variants") || key_eq(t, mm, "mods") || key_eq(t, mm, "named") || key_eq(t, mm, "discover") ||
            key_eq(t, mm, "complete") || key_eq(t, mm, "legendary") || key_eq(t, mm, "standout")) continue;
        int w = who_key(t, mm);
        if (w < 0 && !key_eq(t, mm, "experimental") && !key_eq(t, mm, "copy")) goto bad;
    }
    for (int w = 0; w < 2; w++) {
        for (size_t i = 0; i < m.n; i++) {
            if (who_key(t, &m.v[i]) != w || tok_null(t, m.v[i].vs, m.v[i].ve)) continue;
            wsel_free(&c->verified[w]);
            if (parse_sel(t, n, m.v[i].vs, m.v[i].ve, &c->verified[w]) < 0) goto bad;
            size_t na;
            const uint32_t *al = offered_of(w, &na);
            if (resolve_specs(&c->verified[w], al, na, err, err_sz) < 0) goto fail_;
        }
    }
    for (size_t i = 0; i < m.n; i++) {
        mem_t *mm = &m.v[i];
        int exp = key_eq(t, mm, "experimental");
        if ((!exp && !key_eq(t, mm, "copy")) || tok_null(t, mm->vs, mm->ve)) continue;
        if (parse_who_sub(t, n, mm->vs, exp ? c->experimental : c->copy, err, err_sz) < 0) goto fail_;
        if (exp)
            for (int w = 0; w < 2; w++) {
                if (!c->experimental[w].set) continue;
                size_t na;
                const uint32_t *al = experimental_of(w, &na);
                if (resolve_specs(&c->experimental[w], al, na, err, err_sz) < 0) goto fail_;
            }
    }
    /* the same weapon named in two buckets for one character */
    for (int w = 0; w < 2; w++) {
        u32vec seen = {0};
        wsel_t *bk[3] = {&c->verified[w], &c->experimental[w], &c->copy[w]};
        for (int b = 0; b < 3; b++) {
            if (!bk[b]->set || !bk[b]->named) continue;
            for (size_t q = 0; q < bk[b]->ids.n; q++) if (u32_in(seen.v, seen.n, bk[b]->ids.v[q])) { free(seen.v); goto bad; }
            for (size_t q = 0; q < bk[b]->ids.n; q++) VPUSH(seen, bk[b]->ids.v[q]);
        }
        free(seen.v);
    }
    if (c->complete)
        for (int w = 0; w < 2; w++) {
            size_t na;
            const uint32_t *al;
            wsel_free(&c->verified[w]);
            c->verified[w].set = c->verified[w].all = 1;
            al = offered_of(w, &na);
            resolve_specs(&c->verified[w], al, na, NULL, 0);
            wsel_free(&c->experimental[w]);
            c->experimental[w].set = c->experimental[w].all = 1;
            al = experimental_of(w, &na);
            resolve_specs(&c->experimental[w], al, na, NULL, 0);
        }
    /* standout */
    for (size_t i = 0; i < m.n; i++) {
        if (!key_eq(t, &m.v[i], "standout") || tok_null(t, m.v[i].vs, m.v[i].ve)) continue;
        wsel_t s;
        if (parse_sel(t, n, m.v[i].vs, m.v[i].ve, &s) < 0) { wsel_free(&s); goto bad; }
        c->standout_set = 1;
        c->standout_all = s.all;
        c->standout = s.ids;
    }
    free(m.v);
    *out = c;
    return 0;
bad:
    fail(err, err_sz, "bad_request");
fail_:
    free(m.v);
    g6_guns_free(c);
    return -1;
}

/* ---- planned guns (guns._recipe_plan / _copy_sources) ---- */

typedef struct { int pidx; uint32_t item, slot; long long qty; int eq; } wnode_t;
typedef struct {
    uint32_t item;
    int thrown, copy, experimental;
    uint32_t ammo; long long amount;
    wnode_t *tree; size_t ntree;
    long long rows;
    uint16_t rank;
} wplan_t;
typedef VEC(wplan_t) wplanvec;

static void wplans_free(wplanvec *v) { for (size_t i = 0; i < v->n; i++) free(v->v[i].tree); free(v->v); memset(v, 0, sizeof *v); }

static int recipe_plan(uint32_t spec, wplan_t *p) {
    memset(p, 0, sizeof *p);
    const wd_recipe_t *r = recipe_of(spec);
    if (!r) return -1;
    p->item = spec;
    if (r->thrown) { p->thrown = 1; p->ammo = r->ammo; p->amount = r->amount; p->rows = 2; return 0; }
    if (!r->kit) { p->rows = 1; return 0; }
    p->ntree = 1 + r->n_mods;
    p->tree = calloc(p->ntree, sizeof(wnode_t));
    if (!p->tree) return -1;
    p->tree[0] = (wnode_t){-1, r->kit, r->kit_slot, 1, 1};
    for (size_t i = 0; i < r->n_mods; i++) p->tree[1 + i] = (wnode_t){0, WD_MODS[r->mods_at + i][0], WD_MODS[r->mods_at + i][1], 1, 1};
    p->rows = 1 + (long long)p->ntree;
    return 0;
}

/* guns._state / _plan_state */
static int plan_state(uint32_t item, int thrown, uint32_t ammo, const wview_t *w) {
    if (has_u32(&w->weapons, item)) return 0;                      /* owned */
    if (thrown && has_u32(&w->ammo, ammo)) return 2;               /* ammo_only */
    return 1;                                                      /* can_add */
}

/* guns._copy_sources: the weapons under this character's weapon container that can be copied, one plan per weapon. */
static int copy_sources(const winv_t *inv, const wview_t *w, wplanvec *out) {
    (void)inv;
    u32vec items = {0};
    for (size_t i = 0; i < w->n; i++) {
        const wrow_t *r = &w->rows[i];
        if (r->list == 3 && r->pguid == w->container && r->item != UNARMED && !u32_in(items.v, items.n, r->item)) VPUSH(items, r->item);
    }
    for (size_t ii = 0; ii < items.n; ii++) {
        uint32_t h = items.v[ii];
        wplan_t best;
        int have = 0;
        long long bk0 = 0, bk1 = 0, bk2 = 0;
        for (size_t i = 0; i < w->n; i++) {
            const wrow_t *wr = &w->rows[i];
            if (wr->list != 3 || wr->pguid != w->container || wr->item != h) continue;
            wplan_t p;
            memset(&p, 0, sizeof p);
            long long k0, k1, k2 = -(long long)wr->pos;
            if (wr->slot == UNOWNED_SLOT) {
                if (!is_thrown(h)) continue;
                const wd_recipe_t *r = recipe_of(h);
                p.item = h; p.thrown = 1; p.ammo = r->ammo; p.amount = r->amount; p.rows = 2; p.copy = 1;
                k0 = 1; k1 = 0;
            } else {
                const wd_wlabel_t *lb = wlabel_of(h);
                if (!lb || !lb->label || !lb->label[0]) continue;
                /* subtree: a breadth-first walk of the main-list rows under it */
                VEC(wnode_t) tree = {0};
                typedef struct { int pidx; size_t ri; } qn_t;
                VEC(qn_t) q = {0};
                size_t f, k = kids_of(w, wr->guid, &f);
                for (size_t c = 0; c < k; c++) { qn_t x = {-1, w->by_parent[f + c]}; VPUSH(q, x); }
                int bad = 0;
                for (size_t qi = 0; qi < q.n; qi++) {
                    const wrow_t *nd = &w->rows[q.v[qi].ri];
                    if (nd->list != 1 || nd->qty < 1) { bad = 1; break; }
                    int idx = (int)tree.n;
                    wnode_t x = {q.v[qi].pidx, nd->item, nd->slot, nd->qty, nd->flag == 1};
                    VPUSH(tree, x);
                    size_t f2, k2c = kids_of(w, nd->guid, &f2);
                    for (size_t c = 0; c < k2c; c++) { qn_t y = {idx, w->by_parent[f2 + c]}; VPUSH(q, y); }
                    if (q.n > 100000) { bad = 1; break; }
                }
                free(q.v);
                if (bad) { free(tree.v); continue; }
                p.item = h; p.copy = 1; p.tree = tree.v; p.ntree = tree.n; p.rows = 1 + (long long)tree.n;
                k0 = wr->slot == OWNED_SLOT ? 2 : 1;
                k1 = (long long)tree.n;
            }
            int better = !have || k0 > bk0 || (k0 == bk0 && (k1 > bk1 || (k1 == bk1 && k2 > bk2)));
            if (better) {
                if (have) free(best.tree);
                best = p; have = 1; bk0 = k0; bk1 = k1; bk2 = k2;
            } else free(p.tree);
        }
        if (have) {
            const wd_wlabel_t *lb = wlabel_of(h);
            best.rank = lb ? lb->rank : 0xffff;
            VPUSH(*out, best);
        }
    }
    free(items.v);
    return 0;
}

/* ---- _add_planned and _add_guns ---- */

static int add_planned(rbatch_t *b, int who, const wplan_t *wp, const wview_t *w, char *err, size_t err_sz) {
    long long cidx = rb_parent_index(b, w->container);
    long long g;
    if (rb_fresh(b, &g, err, err_sz) < 0) return -1;
    if (rb_flush(b, err, err_sz) < 0) return -1;
    const wd_recipe_t *r = recipe_of(wp->item);
    long long damage = wp->thrown && r ? r->damage : 0, x73 = wp->thrown && r ? r->x73 : 0;
    wrowvals_t rv = {g, cidx, wp->item, wp->thrown ? UNOWNED_SLOT : OWNED_SLOT, 1, 0, damage, (long long)M32, x73,
                     wp->thrown ? INVENTORY_ID[who] : 0, wp->thrown ? 0 : INVENTORY_ID[who], 1, 1, 0};
    if (append_weapon_row(b->tb, b->nth, &rv, b->exp, b->old, err, err_sz) < 0) return -1;
    b->items_n++;
    if (wp->thrown) {
        long long ridx = rb_parent_index(b, w->root);
        return rb_add_row(b, ridx, wp->ammo, AMMO_SLOT, wp->amount, 0, NULL, err, err_sz);
    }
    long long *guids = calloc(wp->ntree + 1, sizeof(long long));
    if (!guids) return fail(err, err_sz, "out of memory");
    for (size_t i = 0; i < wp->ntree; i++) {
        const wnode_t *nd = &wp->tree[i];
        long long pg = nd->pidx < 0 ? g : guids[nd->pidx];
        long long pi = rb_parent_index(b, pg);
        if (rb_add_row(b, pi, nd->item, nd->slot, nd->qty, nd->eq, &guids[i], err, err_sz) < 0) { free(guids); return -1; }
    }
    free(guids);
    return 0;
}

static int cmp_plan_rank(const void *a, const void *b) {
    const wplan_t *x = a, *y = b;
    if (x->rank != y->rank) return x->rank < y->rank ? -1 : 1;
    return cmp_u32(&x->item, &y->item);
}

static void logf_(gj_buf *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void logf_(gj_buf *log, const char *fmt, ...) {
    if (!log) return;
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    gj_buf_puts(log, b);
}

/* Replace the inventory section with tb after checking it: every other inventory as it was, the edited ones the old
 * one plus exactly exp. */
static int commit_inv(gjsav_t *j, size_t si, const uint8_t *t, size_t n, tb_t *tb, int mask, wexp_t exp[2], const int awards[2],
                      char *err, size_t err_sz) {
    if (same_outside(t, n, tb->p, tb->n, mask) < 0) return fail(err, err_sz, "verify_failed");
    for (int who = 0; who < 2; who++)
        if ((mask >> who) & 1 && verify_inv(t, n, tb->p, tb->n, who, &exp[who], awards ? awards[who] : 0, err, err_sz) < 0) return -1;
    return gjsav_replace(j, si, tb->p, tb->n, err, err_sz);
}

/* guns._add_guns: the guns of want added. discovered: the weapons added. */
static int add_guns(gjsav_t *j, const wsel_t ver[2], const wsel_t exper[2], const wsel_t copy[2], u32vec *discovered,
                    int *changed, gj_buf *log, char *err, size_t err_sz) {
    int targets = 0;
    for (int w = 0; w < 2; w++) if (ver[w].set || exper[w].set || copy[w].set) targets |= 1 << w;
    if (!targets) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    int rc = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        if ((targets >> w) & 1) rc = wsec_need(&s, w, err, err_sz);
        if (!rc && copy[w].set) rc = wsec_need(&s, 1 - w, err, err_sz);
    }
    wplanvec src[2] = {{0}, {0}};
    for (int w = 0; w < 2 && !rc; w++)
        if (copy[1 - w].set) copy_sources(&s.inv[w], &s.view[w], &src[w]);
    wplanvec add[2] = {{0}, {0}};
    for (int w = 0; w < 2 && !rc; w++) {
        if (!((targets >> w) & 1)) continue;
        const wview_t *v = &s.view[w];
        u32vec seen = {0};
        if (copy[w].set) {
            wplanvec *sv = &src[1 - w];
            u32vec hashes = {0};
            if (copy[w].all) {
                wplanvec tmp = {0};
                for (size_t i = 0; i < sv->n; i++) VPUSH(tmp, sv->v[i]);
                if (tmp.n) qsort(tmp.v, tmp.n, sizeof(wplan_t), cmp_plan_rank);
                for (size_t i = 0; i < tmp.n; i++) VPUSH(hashes, tmp.v[i].item);
                free(tmp.v);
            } else for (size_t i = 0; i < copy[w].ids.n; i++) VPUSH(hashes, copy[w].ids.v[i]);
            for (size_t i = 0; i < hashes.n && !rc; i++) {
                uint32_t h = hashes.v[i];
                if (has_u32(&v->weapons, h)) continue;
                const wplan_t *wp = NULL;
                for (size_t q = 0; q < sv->n; q++) if (sv->v[q].item == h) wp = &sv->v[q];
                char b[16];
                if (!wp) {
                    if (copy[w].named) rc = failf(err, err_sz, "not_offered: Weapon '%s' (0x%08X) can't be copied: %s doesn't carry it",
                                                  item_name(h, b, sizeof b), h, NAME[1 - w]);
                    continue;
                }
                int st = plan_state(wp->item, wp->thrown, wp->ammo, v);
                if (st == 2 && copy[w].named) { rc = failf(err, err_sz, "not_offered: %s: %s has its ammo only, so it is left alone", item_name(h, b, sizeof b), NAME[w]); break; }
                if (st == 1 && !u32_in(seen.v, seen.n, h)) {
                    wplan_t p = *wp;
                    p.tree = NULL;
                    if (wp->ntree) { p.tree = malloc(sizeof(wnode_t) * wp->ntree); memcpy(p.tree, wp->tree, sizeof(wnode_t) * wp->ntree); }
                    VPUSH(add[w], p);
                    VPUSH(seen, h);
                }
            }
            free(hashes.v);
        }
        const wsel_t *bk[2] = {&ver[w], &exper[w]};
        for (int b2 = 0; b2 < 2 && !rc; b2++) {
            if (!bk[b2]->set) continue;
            for (size_t i = 0; i < bk[b2]->ids.n && !rc; i++) {
                uint32_t h = bk[b2]->ids.v[i];
                if (u32_in(seen.v, seen.n, h)) continue;
                const wd_recipe_t *r = recipe_of(h);
                int st = plan_state(h, r && r->thrown, r ? r->ammo : 0, v);
                char b[16];
                if (st == 2 && bk[b2]->named) { rc = failf(err, err_sz, "not_offered: %s: %s has its ammo only, so it is left alone", item_name(h, b, sizeof b), NAME[w]); break; }
                if (st == 1) {
                    wplan_t p;
                    if (recipe_plan(h, &p) < 0) { rc = fail(err, err_sz, "not_offered"); break; }
                    p.experimental = b2 == 1;
                    VPUSH(add[w], p);
                    VPUSH(seen, h);
                }
            }
        }
        free(seen.v);
        if (!rc && add[w].n) {
            long long rows = 0;
            for (size_t i = 0; i < add[w].n; i++) rows += add[w].v[i].rows;
            rc = item_check(w, (long long)s.inv[w].items.n, rows, err, err_sz);
        }
    }
    wplans_free(&src[0]); wplans_free(&src[1]);
    if (rc || (!add[0].n && !add[1].n)) { wplans_free(&add[0]); wplans_free(&add[1]); wsec_free(&s); return rc; }
    tb_t tb;
    wexp_t exp[2];
    memset(exp, 0, sizeof exp);
    if (tb_set(&tb, t, n) < 0) rc = fail(err, err_sz, "out of memory");
    int mask = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        if (!add[w].n) continue;
        mask |= 1 << w;
        rbatch_t b;
        if (rb_init(&b, &tb, w, &exp[w], &s.inv[w], err, err_sz) < 0) { rc = -1; rb_free(&b); break; }
        for (size_t i = 0; i < add[w].n && !rc; i++) rc = add_planned(&b, w, &add[w].v[i], &s.view[w], err, err_sz);
        if (!rc) rc = rb_flush(&b, err, err_sz);
        rb_free(&b);
        u32vec hist = {0};
        for (size_t i = 0; i < add[w].n; i++)
            if (!add[w].v[i].thrown && !u32_in(s.inv[w].history, s.inv[w].n_history, add[w].v[i].item)) VPUSH(hist, add[w].v[i].item);
        if (!rc && hist.n && add_history(&tb, w, hist.v, hist.n, &exp[w]) < 0) rc = fail(err, err_sz, "guns_layout");
        free(hist.v);
    }
    if (!rc) rc = commit_inv(j, si, t, n, &tb, mask, exp, NULL, err, err_sz);
    if (!rc) {
        *changed = 1;
        for (int w = 0; w < 2; w++) {
            int nr = 0, nc = 0;
            for (size_t i = 0; i < add[w].n; i++) {
                if (add[w].v[i].copy) nc++; else nr++;
                if (!u32_in(discovered->v, discovered->n, add[w].v[i].item)) VPUSH(*discovered, add[w].v[i].item);
            }
            if (nr) logf_(log, "Guns added (%s): %d\n", NAME[w], nr);
            if (nc) logf_(log, "Guns copied to %s: %d\n", NAME[w], nc);
        }
    }
    for (int w = 0; w < 2; w++) wexp_free(&exp[w]);
    tb_free(&tb);
    wplans_free(&add[0]); wplans_free(&add[1]);
    wsec_free(&s);
    return rc;
}

/* ---- legendary / standout kits (guns._legendary, _standout, _write_kits) ---- */

/* The first weapons-list row of gun under the container at slotid_owned_weapons_0. */
static const wrow_t *owned_row(const wview_t *w, uint32_t gun) {
    for (size_t i = 0; i < w->n; i++) {
        const wrow_t *r = &w->rows[i];
        if (r->list == 3 && r->item == gun && r->pguid == w->container && r->slot == OWNED_SLOT) return r;
    }
    return NULL;
}

/* Every kit (child item) under any weapons-list row of the character. */
static void held_kits(const wview_t *w, u32vec *out) {
    out->n = 0;
    for (size_t i = 0; i < w->n; i++) {
        if (w->rows[i].list != 3) continue;
        size_t f, k = kids_of(w, w->rows[i].guid, &f);
        for (size_t c = 0; c < k; c++) VPUSH(*out, w->rows[w->by_parent[f + c]].item);
    }
    u32_sort_unique(out);
}

static int gun_spec_for(uint32_t gun, int who, int *experimental) {
    if (!u32_in(wd_item_names, WD_ITEM_NAMES_N, gun)) return 0;   /* _ITEMS_BY_HASH.get(gun) is None */
    size_t na;
    const uint32_t *a = offered_of(who, &na);
    if (u32_in(a, na, gun)) { *experimental = 0; return 1; }
    a = experimental_of(who, &na);
    if (u32_in(a, na, gun) && !is_thrown(gun)) { *experimental = 1; return 1; }
    return 0;
}

enum { LS_NONE, LS_OWNED, LS_ADD, LS_WITH_GUN };

/* guns._legendary_states for one kit */
static int legendary_state(const wview_t *w, const u32vec *held, const wd_legend_t *e, int who) {
    if (has_u32(held, e->kit)) return LS_OWNED;
    const wrow_t *row = owned_row(w, e->gun);
    if (row) {
        size_t f, k = kids_of(w, row->guid, &f);
        for (size_t c = 0; c < k; c++) {
            const wrow_t *kr = &w->rows[w->by_parent[f + c]];
            if (kr->list == 1 && kr->slot != e->slot) return LS_NONE;
        }
        return LS_ADD;
    }
    int ex;
    if (!has_u32(&w->weapons, e->gun) && gun_spec_for(e->gun, who, &ex)) return LS_WITH_GUN;
    return LS_NONE;
}

typedef struct { long long pguid; uint32_t kit, slot; int on; } kitrow_t;
typedef struct { VEC(kitrow_t) rows; szvec off; u32vec awards; } kitplan_t;

static void kitplan_free(kitplan_t *p) { free(p->rows.v); free(p->off.v); free(p->awards.v); memset(p, 0, sizeof *p); }

/* guns._award_ids: (ids, counts) of the AwardIds; -1 when malformed; 1 when missing. */
static int award_ids(const winv_t *v, u32vec *ids) {
    ids->n = 0;
    if (!v->has_awards) return 1;
    if (!v->awards_ok) return -1;
    for (size_t i = 0; i < v->award_ids.n; i++) VPUSH(*ids, (uint32_t)((uint64_t)v->award_ids.v[i] & M32));
    return 0;
}

/* guns._write_kits: the kits unequipped, the kit rows, the award ids; checked. */
static int write_kits(gjsav_t *j, kitplan_t plans[2], int pmask, i64vec unequipped[2], int *changed, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    int rc = 0;
    for (int w = 0; w < 2 && !rc; w++)
        if ((pmask >> w) & 1) {
            rc = wsec_need(&s, w, err, err_sz);
            if (!rc) rc = item_check(w, (long long)s.inv[w].items.n, (long long)plans[w].rows.n, err, err_sz);
        }
    tb_t tb;
    wexp_t exp[2];
    memset(exp, 0, sizeof exp);
    int awards[2] = {0, 0}, mask = 0;
    if (!rc && tb_set(&tb, t, n) < 0) rc = fail(err, err_sz, "out of memory");
    else if (rc) memset(&tb, 0, sizeof tb);
    for (int w = 0; w < 2 && !rc; w++) {
        if (!((pmask >> w) & 1)) continue;
        kitplan_t *p = &plans[w];
        const wview_t *v = &s.view[w];
        wcol_t *fc = col_of(&s.inv[w].lists[0], K_F);
        for (size_t i = 0; i < p->off.n && !rc; i++) {
            const wrow_t *r = &v->rows[p->off.v[i]];
            if (fc->v[r->pos]) {
                if (m_set_flag(&tb, w, r->pos, 1, 0) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
                VPUSH(unequipped[w], r->guid);
                VPUSH(exp[w].flag_pos, r->pos);
                VPUSH(exp[w].flag_val, 0);
                mask |= 1 << w;
            }
        }
        if (!rc && p->rows.n) {
            mask |= 1 << w;
            rbatch_t b;
            if (rb_init(&b, &tb, w, &exp[w], &s.inv[w], err, err_sz) < 0) rc = -1;
            for (size_t i = 0; i < p->rows.n && !rc; i++) {
                long long pi = rb_parent_index(&b, p->rows.v[i].pguid);
                rc = rb_add_row(&b, pi, p->rows.v[i].kit, p->rows.v[i].slot, 1, p->rows.v[i].on, NULL, err, err_sz);
            }
            if (!rc) rc = rb_flush(&b, err, err_sz);
            rb_free(&b);
        }
        if (!rc && p->awards.n) {
            mask |= 1 << w;
            awards[w] = 1;
            size_t ia, za, ab, zb;
            gj_buf ct, it;
            gj_buf_init(&ct); gj_buf_init(&it);
            for (size_t i = 0; i < p->awards.n; i++) {
                gj_buf_printf(&ct, "%s1", i ? "," : "");
                gj_buf_printf(&it, "%s%u", i ? "," : "", p->awards.v[i]);
                VPUSH(exp[w].award_counts_add, 1);
                VPUSH(exp[w].award_ids_add, p->awards.v[i]);
            }
            /* guns._award_obj: counts first, then ids, each found again */
            if (inv_span(tb.p, tb.n, (size_t)w, &ia, &za, NULL) < 0 || s_member(tb.p, tb.n, ia, K_AWARDS, &ab, &zb) < 0 ||
                s_member(tb.p, tb.n, ab, K_AWARD_COUNTS, &ia, &za) < 0 || tb_typed_append(&tb, ia, ct.data, ct.len) < 0 ||
                inv_span(tb.p, tb.n, (size_t)w, &ia, &za, NULL) < 0 || s_member(tb.p, tb.n, ia, K_AWARDS, &ab, &zb) < 0 ||
                s_member(tb.p, tb.n, ab, K_AWARD_IDS, &ia, &za) < 0 || tb_typed_append(&tb, ia, it.data, it.len) < 0)
                rc = fail(err, err_sz, "guns_layout");
            gj_buf_free(&ct); gj_buf_free(&it);
        }
    }
    if (!rc && mask) {
        rc = commit_inv(j, si, t, n, &tb, mask, exp, awards, err, err_sz);
        if (!rc) *changed = 1;
    }
    for (int w = 0; w < 2; w++) wexp_free(&exp[w]);
    tb_free(&tb);
    wsec_free(&s);
    return rc;
}

/* guns._legendary_picks: the kits of the choice, resolved; a gun a kit needs added to the buckets. */
static int legendary_picks(gjsav_t *j, const g6_guns_choice_t *c, u32vec kits[2], wsel_t ver[2], wsel_t exper[2],
                           char *err, size_t err_sz) {
    int any = 0;
    for (int w = 0; w < 2; w++) if (c->legendary[w].set) any = 1;
    if (!any) return 0;
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    int rc = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        if (!c->legendary[w].set) continue;
        if ((rc = wsec_need(&s, w, err, err_sz)) < 0) break;
        u32vec held = {0};
        held_kits(&s.view[w], &held);
        kits[w].n = 0;
        if (c->legendary[w].all) {
            for (size_t i = 0; i < WD_LEGEND_N; i++) {
                int st = legendary_state(&s.view[w], &held, &WD_LEGEND[i], w);
                if (st == LS_ADD || st == LS_WITH_GUN) VPUSH(kits[w], WD_LEGEND[i].kit);
            }
        } else {
            for (size_t i = 0; i < c->legendary[w].ids.n; i++) {
                uint32_t k = c->legendary[w].ids.v[i];
                const wd_legend_t *e = legend_of(k);
                int st = e ? legendary_state(&s.view[w], &held, e, w) : LS_NONE;
                if (!e || st == LS_NONE) {
                    char b[16];
                    rc = failf(err, err_sz, "not_offered: %s is not offered to %s", item_name(k, b, sizeof b), NAME[w]);
                    break;
                }
                if (st != LS_OWNED && !u32_in(kits[w].v, kits[w].n, k)) VPUSH(kits[w], k);
            }
        }
        if (kits[w].n) qsort(kits[w].v, kits[w].n, sizeof(uint32_t), cmp_u32);
        for (size_t i = 0; !rc && i < kits[w].n; i++) {
            const wd_legend_t *e = legend_of(kits[w].v[i]);
            if (legendary_state(&s.view[w], &held, e, w) != LS_WITH_GUN) continue;
            int ex = 0;
            gun_spec_for(e->gun, w, &ex);
            wsel_t *b = ex ? &exper[w] : &ver[w];
            if (!b->set) { b->set = 1; b->named = 1; }
            if (!u32_in(b->ids.v, b->ids.n, e->gun)) VPUSH(b->ids, e->gun);
        }
        free(held.v);
    }
    wsec_free(&s);
    return rc;
}

static int legendary(gjsav_t *j, u32vec kits[2], i64vec unequipped[2], int *changed, gj_buf *log, char *err, size_t err_sz) {
    if (!kits[0].n && !kits[1].n) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    kitplan_t plans[2];
    memset(plans, 0, sizeof plans);
    int rc = 0, pmask = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        if (!kits[w].n) continue;
        if ((rc = wsec_need(&s, w, err, err_sz)) < 0) break;
        const wview_t *v = &s.view[w];
        u32vec held = {0}, have_aw = {0};
        held_kits(v, &held);
        int ar = award_ids(&s.inv[w], &have_aw);
        if (ar < 0) { rc = fail(err, err_sz, "guns_layout"); free(held.v); free(have_aw.v); break; }
        u32vec ks = {0};
        for (size_t i = 0; i < kits[w].n; i++) if (!has_u32(&held, kits[w].v[i])) VPUSH(ks, kits[w].v[i]);
        for (size_t i = 0; i < ks.n && !rc; i++) {
            const wd_legend_t *e = legend_of(ks.v[i]);
            const wrow_t *row = owned_row(v, e->gun);
            if (!row) { rc = fail(err, err_sz, "verify_failed"); break; }
            size_t f, k = kids_of(v, row->guid, &f);
            szvec kids = {0};
            for (size_t c = 0; c < k; c++) {
                size_t ri = v->by_parent[f + c];
                if (v->rows[ri].list != 1) continue;
                if (v->rows[ri].slot != e->slot) rc = fail(err, err_sz, "verify_failed");
                VPUSH(kids, ri);
            }
            if (rc) { free(kids.v); break; }
            uint32_t last = 0;
            for (size_t q = 0; q < ks.n; q++) if (legend_of(ks.v[q])->gun == e->gun) last = ks.v[q];
            int on = last == e->kit;
            kitrow_t kr = {row->guid, e->kit, e->slot, on};
            VPUSH(plans[w].rows, kr);
            if (on) for (size_t q = 0; q < kids.n; q++) {
                int dup = 0;
                for (size_t z = 0; z < plans[w].off.n; z++) if (plans[w].off.v[z] == kids.v[q]) dup = 1;
                if (!dup) VPUSH(plans[w].off, kids.v[q]);
            }
            free(kids.v);
            const wd_award_t *aw = award_of(e->kit);
            if (aw && ar == 0 && aw->gun == e->gun && !u32_in(have_aw.v, have_aw.n, aw->award) &&
                !u32_in(plans[w].awards.v, plans[w].awards.n, aw->award))
                VPUSH(plans[w].awards, aw->award);
        }
        if (plans[w].rows.n) pmask |= 1 << w;
        free(ks.v); free(held.v); free(have_aw.v);
    }
    wsec_free(&s);
    if (!rc && pmask) rc = write_kits(j, plans, pmask, unequipped, changed, err, err_sz);
    if (!rc) for (int w = 0; w < 2; w++) if (plans[w].rows.n) logf_(log, "Standout weapons added (%s): %zu\n", NAME[w], plans[w].rows.n);
    kitplan_free(&plans[0]); kitplan_free(&plans[1]);
    return rc;
}

/* teleport._state's character: PlayerPed's model, the same as LastPlayerCharacter, Lucia or Jason. */
static int active_character(gjsav_t *j, int *who) {
    const uint8_t *pt, *st;
    size_t pn, sn, pi, sidx;
    char e[8];
    if (g6_section(j, 0xe528fe31U, &pt, &pn, &pi, e, sizeof e) < 0 || g6_section(j, 0xec2a7ce9U, &st, &sn, &sidx, e, sizeof e) < 0) return -1;
    size_t a, z, b2, z2, ms, me, ps, pe, c1, c2, d1, d2, ls, le;
    if (s_member(pt, pn, 0, K_CODE, &a, &z) < 0 || s_member(pt, pn, a, "$0xe528fe31", &b2, &z2) < 0 ||
        s_member(pt, pn, b2, "$0x4e97df33", &ms, &me) < 0 || s_member(pt, pn, b2, "$0x0c928991", &ps, &pe) < 0) return -1;
    if (s_member(st, sn, 0, "$0x24d043f2", &a, &z) < 0 || s_member(st, sn, a, "$0xec2a7ce9", &c1, &c2) < 0 ||
        s_member(st, sn, c1, "$0x45a134ec", &d1, &d2) < 0 || s_member(st, sn, d1, "$0xdee94c27", &a, &z) < 0 ||
        s_member(st, sn, a, "$0x72f469e2", &ls, &le) < 0) return -1;
    long long model, last;
    gj_span msp = {ms, me}, lsp = {ls, le};
    if (gj_i64(pt, msp, &model) < 0 || gj_i64(st, lsp, &last) < 0) return -1;
    /* both positions {$x, $y, $z}; the player's not all zero */
    const char *ax[3] = {"$x", "$y", "$z"};
    memvec m = {0};
    int any = 0;
    if (s_members(pt, pn, ps, &m) < 0 || m.n != 3) { free(m.v); return -1; }
    for (int i = 0; i < 3; i++) {
        size_t vs, ve;
        if (s_member(pt, pn, ps, ax[i], &vs, &ve) < 0) { free(m.v); return -1; }
        char b[48] = {0};
        memcpy(b, pt + vs, ve - vs < 47 ? ve - vs : 47);
        char *endp;
        double d = strtod(b, &endp);
        if (endp == b) { free(m.v); return -1; }
        if (d != 0) any = 1;
    }
    free(m.v);
    size_t sps, spe;
    if (s_member(st, sn, a, "$0x2118c848", &sps, &spe) < 0) return -1;
    memvec m2 = {0};
    if (s_members(st, sn, sps, &m2) < 0 || m2.n != 3) { free(m2.v); return -1; }
    free(m2.v);
    uint32_t mh = (uint32_t)((uint64_t)model & M32), lh = (uint32_t)((uint64_t)last & M32);
    if (!mh || !any) return -1;
    if (mh != lh) return -1;
    if (mh == g6_joaat("player_lucia")) *who = 0;
    else if (mh == g6_joaat("player_jason")) *who = 1;
    else return -1;
    return 0;
}

typedef struct { const wrow_t *gun; szvec kits; int have, fits, award; } sside_t;

/* guns._standout_char */
static int standout_side(const wview_t *w, const winv_t *inv, const wd_award_t *a, sside_t *o) {
    memset(o, 0, sizeof *o);
    o->gun = owned_row(w, a->gun);
    if (o->gun) {
        size_t f, k = kids_of(w, o->gun->guid, &f);
        o->fits = 1;
        for (size_t c = 0; c < k; c++) {
            size_t ri = w->by_parent[f + c];
            if (w->rows[ri].list == 1) VPUSH(o->kits, ri);
            if (w->rows[ri].list != 1 || w->rows[ri].slot != a->slot) o->fits = 0;
        }
    }
    u32vec held = {0};
    held_kits(w, &held);
    o->have = has_u32(&held, a->kit);
    free(held.v);
    u32vec aw = {0};
    if (award_ids(inv, &aw) != 0) { free(aw.v); return -1; }
    o->award = u32_in(aw.v, aw.n, a->award);
    free(aw.v);
    return 0;
}

enum { SS_OWNED, SS_READY, SS_NEEDS_GUN, SS_LAYOUT };

static int standout_state(const sside_t sd[2]) {
    if (sd[0].have && sd[0].award && sd[1].have && sd[1].award) return SS_OWNED;
    for (int w = 0; w < 2; w++) if (!sd[w].have && !sd[w].gun) return SS_NEEDS_GUN;
    for (int w = 0; w < 2; w++) if (!sd[w].have && !sd[w].fits) return SS_LAYOUT;
    return SS_READY;
}

static int standout(gjsav_t *j, const g6_guns_choice_t *c, u32vec *picked, i64vec unequipped[2], int *changed, gj_buf *log,
                    char *err, size_t err_sz) {
    if (!c->standout_set || (!c->standout_all && !c->standout.n)) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    int rc = wsec_need(&s, 0, err, err_sz);
    if (!rc) rc = wsec_need(&s, 1, err, err_sz);
    u32vec kits = {0};
    for (size_t i = 0; !rc && i < WD_AWARDS_N; i++) {     /* every state, as _standout_states reads them all */
        sside_t sd[2];
        for (int w = 0; w < 2 && !rc; w++)
            if (standout_side(&s.view[w], &s.inv[w], &WD_AWARDS[i], &sd[w]) < 0) rc = fail(err, err_sz, "guns_layout");
        if (!rc) { free(sd[0].kits.v); free(sd[1].kits.v); }
    }
    if (!rc) {
        size_t nk = c->standout_all ? WD_AWARDS_N : c->standout.n;
        for (size_t i = 0; i < nk && !rc; i++) {
            const wd_award_t *a = c->standout_all ? &WD_AWARDS[i] : award_of(c->standout.v[i]);
            char b[16];
            if (!a) { rc = failf(err, err_sz, "not_offered: %s is not a standout weapon", item_name(c->standout.v[i], b, sizeof b)); break; }
            sside_t sd[2];
            standout_side(&s.view[0], &s.inv[0], a, &sd[0]);
            standout_side(&s.view[1], &s.inv[1], a, &sd[1]);
            int st = standout_state(sd);
            free(sd[0].kits.v); free(sd[1].kits.v);
            if (!c->standout_all) {
                if (st == SS_NEEDS_GUN) { rc = failf(err, err_sz, "not_offered: %s needs its gun first", a->label); break; }
                if (st == SS_LAYOUT) { rc = failf(err, err_sz, "not_offered: %s: the gun it goes under isn't laid out the way the game writes it", a->label); break; }
            }
            if (st == SS_READY) VPUSH(kits, a->kit);
        }
    }
    int active = 0;
    if (!rc && kits.n && active_character(j, &active) < 0) rc = fail(err, err_sz, "standout_character");
    kitplan_t plans[2];
    memset(plans, 0, sizeof plans);
    if (!rc && kits.n) {
        u32vec lastg = {0}, lastk = {0};
        for (size_t i = 0; i < kits.n; i++) {
            const wd_award_t *a = award_of(kits.v[i]);
            sside_t sd;
            standout_side(&s.view[active], &s.inv[active], a, &sd);
            free(sd.kits.v);
            if (sd.have) continue;
            int found = 0;
            for (size_t q = 0; q < lastg.n; q++) if (lastg.v[q] == a->gun) { lastk.v[q] = a->kit; found = 1; }
            if (!found) { VPUSH(lastg, a->gun); VPUSH(lastk, a->kit); }
        }
        for (size_t i = 0; i < kits.n; i++) {
            const wd_award_t *a = award_of(kits.v[i]);
            for (int w = 0; w < 2; w++) {
                sside_t sd;
                standout_side(&s.view[w], &s.inv[w], a, &sd);
                if (!sd.have) {
                    uint32_t lk = 0;
                    for (size_t q = 0; q < lastg.n; q++) if (lastg.v[q] == a->gun) lk = lastk.v[q];
                    int on = w == active && lk == a->kit;
                    kitrow_t kr = {sd.gun->guid, a->kit, a->slot, on};
                    VPUSH(plans[w].rows, kr);
                    if (on) for (size_t q = 0; q < sd.kits.n; q++) {
                        int dup = 0;
                        for (size_t z = 0; z < plans[w].off.n; z++) if (plans[w].off.v[z] == sd.kits.v[q]) dup = 1;
                        if (!dup) VPUSH(plans[w].off, sd.kits.v[q]);
                    }
                }
                if (!sd.award) VPUSH(plans[w].awards, a->award);
                free(sd.kits.v);
            }
            VPUSH(*picked, a->kit);
        }
        free(lastg.v); free(lastk.v);
    }
    wsec_free(&s);
    if (!rc && kits.n) rc = write_kits(j, plans, 3, unequipped, changed, err, err_sz);
    if (!rc) for (int w = 0; w < 2; w++) if (plans[w].rows.n || plans[w].awards.n)
        logf_(log, "Standout weapons added (%s): %zu\n", NAME[w], plans[w].rows.n);
    kitplan_free(&plans[0]); kitplan_free(&plans[1]);
    free(kits.v);
    return rc;
}

/* ---- finishes and extra parts on guns a character has (guns._extend / _ext_plan) ---- */

typedef struct { long long pguid; uint32_t item, slot; int kind; int fit; } extrow_t;   /* kind 0 variant, 1 mod */
typedef VEC(extrow_t) extvec;

static void ext_plan(const wview_t *w, const winv_t *inv, const wsel_t *variants, const wsel_t *mods, int named, extvec *rows,
                     u32vec *seen_k, u32vec *named_k, u32vec *touched) {
    (void)inv;
    rows->n = 0;
    /* owned: the first row of each gun at slotid_owned_weapons_0, in the order of the gun hashes */
    VEC(const wrow_t *) owned = {0};
    u32vec items = {0};
    for (size_t i = 0; i < w->n; i++) {
        const wrow_t *r = &w->rows[i];
        if (r->list == 3 && r->pguid == w->container && r->slot == OWNED_SLOT && !u32_in(items.v, items.n, r->item)) {
            VPUSH(items, r->item);
            VPUSH(owned, r);
        }
    }
    for (size_t a = 1; a < owned.n; a++)
        for (size_t q = a; q > 0 && owned.v[q]->item < owned.v[q - 1]->item; q--) { const wrow_t *x = owned.v[q]; owned.v[q] = owned.v[q - 1]; owned.v[q - 1] = x; }
    for (size_t oi = 0; oi < owned.n; oi++) {
        const wrow_t *wr = owned.v[oi];
        uint32_t h = wr->item;
        size_t f, k = kids_of(w, wr->guid, &f);
        u32vec have = {0};
        int all_slot = 1;
        const wd_gunvar_t *gv = gunvar_of(h);
        for (size_t c = 0; c < k; c++) {
            const wrow_t *kr = &w->rows[w->by_parent[f + c]];
            if (kr->list != 1) continue;
            VPUSH(have, kr->item);
            if (!gv || !gv->has_slot || kr->slot != gv->slot) all_slot = 0;
        }
        if (variants->set && (variants->all || u32_in(variants->ids.v, variants->ids.n, h)) && gv && gv->has_slot && all_slot) {
            size_t ns = gv->n_seen, nn = named ? gv->n_named : 0;
            for (size_t q = 0; q < ns + nn; q++) {
                uint32_t kk = q < ns ? wd_kitpool[gv->seen_at + q] : wd_kitpool[gv->named_at + (q - ns)];
                if (u32_in(have.v, have.n, kk)) continue;
                VPUSH(have, kk);
                extrow_t x = {wr->guid, kk, gv->slot, 0, 0};
                VPUSH(*rows, x);
                if (!u32_in(touched->v, touched->n, h)) VPUSH(*touched, h);
                VPUSH(*(q < ns ? seen_k : named_k), kk);
            }
        }
        if (mods->set && (mods->all || u32_in(mods->ids.v, mods->ids.n, h)) && gv && gv->n_em) {
            const wrow_t *kit = NULL;
            for (size_t c = 0; c < k; c++) {
                const wrow_t *kr = &w->rows[w->by_parent[f + c]];
                if (kr->list == 1 && kr->item == gv->em_kit) { kit = kr; break; }
            }
            if (kit) {
                u32vec mhave = {0}, fitted = {0};
                size_t f2, k2 = kids_of(w, kit->guid, &f2);
                for (size_t c = 0; c < k2; c++) {
                    const wrow_t *pr = &w->rows[w->by_parent[f2 + c]];
                    VPUSH(mhave, pr->item);
                    if (pr->list == 1 && pr->flag == 1) VPUSH(fitted, pr->slot);
                }
                for (size_t q = 0; q < gv->n_em; q++) {
                    uint32_t m = WD_EMPOOL[gv->em_at + q][0], sl = WD_EMPOOL[gv->em_at + q][1];
                    if (u32_in(mhave.v, mhave.n, m)) continue;
                    VPUSH(mhave, m);
                    extrow_t x = {kit->guid, m, sl, 1, 0};
                    if (!u32_in(fitted.v, fitted.n, sl)) { VPUSH(fitted, sl); x.fit = 1; }
                    VPUSH(*rows, x);
                    if (!u32_in(touched->v, touched->n, h)) VPUSH(*touched, h);
                }
                free(mhave.v); free(fitted.v);
            }
        }
        free(have.v);
    }
    free(owned.v); free(items.v);
}

static int extend(gjsav_t *j, const g6_guns_choice_t *c, u32vec *seen_k, u32vec *named_k, int *changed, gj_buf *log,
                  char *err, size_t err_sz) {
    int any = 0;
    for (int w = 0; w < 2; w++) if (c->variants[w].set || c->mods[w].set) any |= 1 << w;
    if (!any) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, n, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    extvec rows[2] = {{0}, {0}};
    u32vec touched = {0};
    int rc = 0, mask = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        if (!((any >> w) & 1)) continue;
        if ((rc = wsec_need(&s, w, err, err_sz)) < 0) break;
        ext_plan(&s.view[w], &s.inv[w], &c->variants[w], &c->mods[w], c->named, &rows[w], seen_k, named_k, &touched);
        if (!rows[w].n) continue;
        rc = item_check(w, (long long)s.inv[w].items.n, (long long)rows[w].n, err, err_sz);
        mask |= 1 << w;
    }
    tb_t tb = {0};
    wexp_t exp[2];
    memset(exp, 0, sizeof exp);
    if (!rc && mask && tb_set(&tb, t, n) < 0) rc = fail(err, err_sz, "out of memory");
    for (int w = 0; w < 2 && !rc; w++) {
        if (!((mask >> w) & 1)) continue;
        rbatch_t b;
        if (rb_init(&b, &tb, w, &exp[w], &s.inv[w], err, err_sz) < 0) rc = -1;
        for (size_t i = 0; i < rows[w].n && !rc; i++) {
            long long pi = rb_parent_index(&b, rows[w].v[i].pguid);
            rc = rb_add_row(&b, pi, rows[w].v[i].item, rows[w].v[i].slot, 1, rows[w].v[i].fit, NULL, err, err_sz);
        }
        if (!rc) rc = rb_flush(&b, err, err_sz);
        rb_free(&b);
    }
    if (!rc && mask) {
        rc = commit_inv(j, si, t, n, &tb, mask, exp, NULL, err, err_sz);
        if (!rc) {
            *changed = 1;
            for (int w = 0; w < 2; w++) if (rows[w].n) {
                int nv = 0;
                for (size_t i = 0; i < rows[w].n; i++) nv += rows[w].v[i].kind == 0;
                logf_(log, "Gun finishes and parts added (%s): %d finishes, %d parts\n", NAME[w], nv, (int)rows[w].n - nv);
            }
        }
    }
    for (int w = 0; w < 2; w++) { wexp_free(&exp[w]); free(rows[w].v); }
    free(touched.v);
    tb_free(&tb);
    wsec_free(&s);
    return rc;
}

/* ---- guns.apply ---- */

int g6_guns_apply(gjsav_t *j, const g6_guns_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    wpn_init();
    const uint8_t *t;
    size_t n, si;
    if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    heldset_t before[2], after[2];
    held_weapons(t, n, before);
    wsel_t ver[2], exper[2];
    memset(ver, 0, sizeof ver);
    memset(exper, 0, sizeof exper);
    for (int w = 0; w < 2; w++) {
        ver[w] = c->verified[w]; ver[w].ids.v = NULL; ver[w].ids.n = ver[w].ids.cap = 0;
        for (size_t i = 0; i < c->verified[w].ids.n; i++) VPUSH(ver[w].ids, c->verified[w].ids.v[i]);
        exper[w] = c->experimental[w]; exper[w].ids.v = NULL; exper[w].ids.n = exper[w].ids.cap = 0;
        for (size_t i = 0; i < c->experimental[w].ids.n; i++) VPUSH(exper[w].ids, c->experimental[w].ids.v[i]);
    }
    u32vec kits[2] = {{0}, {0}}, discovered = {0}, seen_k = {0}, named_k = {0}, picked = {0};
    i64vec unequipped[2] = {{0}, {0}};
    int changed = 0;
    int rc = legendary_picks(j, c, kits, ver, exper, err, err_sz);
    if (!rc) rc = add_guns(j, ver, exper, c->copy, &discovered, &changed, log, err, err_sz);
    if (!rc) rc = legendary(j, kits, unequipped, &changed, log, err, err_sz);
    if (!rc) rc = extend(j, c, &seen_k, &named_k, &changed, log, err, err_sz);
    if (!rc) rc = standout(j, c, &picked, unequipped, &changed, log, err, err_sz);
    if (!rc) {
        u32vec all = {0};
        for (size_t i = 0; i < discovered.n; i++) VPUSH(all, discovered.v[i]);
        for (size_t i = 0; i < seen_k.n; i++) VPUSH(all, seen_k.v[i]);
        for (size_t i = 0; i < named_k.n; i++) VPUSH(all, named_k.v[i]);
        for (int w = 0; w < 2; w++) for (size_t i = 0; i < kits[w].n; i++) VPUSH(all, kits[w].v[i]);
        for (size_t i = 0; i < picked.n; i++) VPUSH(all, picked.v[i]);
        const uint8_t *t0 = j->buf;
        size_t n0 = j->size;
        rc = discover(j, &all, c->discover, c->named, log, err, err_sz);
        if (!rc && (j->buf != t0 || j->size != n0)) changed = 1;
        free(all.v);
    }
    if (!rc && changed) rc = unlock_after_edit(j, log, err, err_sz);
    if (!rc && (kits[0].n || kits[1].n)) {
        /* every legendary kit asked for is now under its gun */
        wsec_t s;
        memset(&s, 0, sizeof s);
        if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) rc = -1;
        if (!rc && wsec_read(t, n, &s, err, err_sz) < 0) rc = -1;
        for (int w = 0; w < 2 && !rc; w++) {
            if (!kits[w].n) continue;
            if (!s.ok[w]) { rc = fail(err, err_sz, "verify_failed"); break; }
            u32vec held = {0};
            held_kits(&s.view[w], &held);
            for (size_t i = 0; i < kits[w].n; i++) if (!has_u32(&held, kits[w].v[i])) rc = fail(err, err_sz, "verify_failed");
            free(held.v);
        }
        wsec_free(&s);
    }
    if (!rc) {
        if (g6_section(j, SEC_INV, &t, &n, &si, err, err_sz) < 0) rc = -1;
        else {
            held_weapons(t, n, after);
            rc = check_kept(before, after, unequipped, 1, err, err_sz);
            held_free(after);
        }
    }
    held_free(before);
    for (int w = 0; w < 2; w++) { free(ver[w].ids.v); free(exper[w].ids.v); free(kits[w].v); free(unequipped[w].v); }
    free(discovered.v); free(seen_k.v); free(named_k.v); free(picked.v);
    return rc;
}

/* What Flan Saves shows (a subset of guns.read): per character the guns it can add, owns or only has ammo for, verified
 * and experimental, and the legendary kits with their state. */
static void json_label(gj_buf *out, const char *key, const char *v) {
    gj_buf_printf(out, ",\"%s\":\"", key);
    gj_buf_esc(out, v ? v : "");
    gj_buf_puts(out, "\"");
}

int g6_guns_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    wpn_init();
    const uint8_t *t;
    size_t n, si;
    if (g6_section((gjsav_t *)j, SEC_INV, &t, &n, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    char e2[64];
    int ok = wsec_read(t, n, &s, e2, sizeof e2) == 0;
    gj_buf_puts(out, "{\"characters\":[");
    for (int w = 0; w < 2; w++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\"", w ? "," : "", WHO[w]);
        if (!ok || !s.ok[w]) {
            gj_buf_puts(out, ",\"problem\":\"");
            gj_buf_esc(out, ok && s.problem[w][0] ? s.problem[w] : "guns_layout");
            gj_buf_puts(out, "\",\"guns\":[],\"legendary\":[]}");
            continue;
        }
        const wview_t *v = &s.view[w];
        long long items = (long long)s.inv[w].items.n;
        gj_buf_printf(out, ",\"problem\":null,\"items\":%lld,\"itemsFree\":%lld,\"guns\":[", items, item_cap(items) - items);
        int first = 1;
        for (int bucket = 0; bucket < 2; bucket++) {
            size_t na;
            const uint32_t *a = bucket ? experimental_of(w, &na) : offered_of(w, &na);
            for (size_t i = 0; i < na; i++) {
                const wd_recipe_t *r = recipe_of(a[i]);
                const wd_wlabel_t *l = wlabel_of(a[i]);
                int st = plan_state(a[i], r && r->thrown, r ? r->ammo : 0, v);
                gj_buf_printf(out, "%s{\"id\":\"%08x\"", first ? "" : ",", a[i]);
                json_label(out, "label", l ? l->label : "");
                json_label(out, "kind", l ? l->kind : "");
                json_label(out, "type", l ? WD_TYPES[l->type] : "");
                gj_buf_printf(out, ",\"state\":\"%s\",\"experimental\":%s,\"thrown\":%s,\"new\":%s}",
                              st == 0 ? "owned" : st == 2 ? "ammo_only" : "can_add", bucket ? "true" : "false",
                              r && r->thrown ? "true" : "false", u32_in(wd_new155, WD_NEW155_N, a[i]) ? "true" : "false");
                first = 0;
            }
        }
        gj_buf_puts(out, "],\"legendary\":[");
        u32vec held = {0};
        held_kits(v, &held);
        first = 1;
        for (size_t i = 0; i < WD_LEGEND_N; i++) {
            const wd_legend_t *e = &WD_LEGEND[i];
            int st = legendary_state(v, &held, e, w);
            if (st == LS_NONE) continue;
            const wd_wlabel_t *gl = wlabel_of(e->gun);
            gj_buf_printf(out, "%s{\"id\":\"%08x\",\"gun\":\"%08x\"", first ? "" : ",", e->kit, e->gun);
            json_label(out, "label", e->label);
            json_label(out, "gunLabel", gl ? gl->label : "");
            gj_buf_printf(out, ",\"state\":\"%s\"}", st == LS_OWNED ? "owned" : st == LS_ADD ? "add" : "with_gun");
            first = 0;
        }
        free(held.v);
        gj_buf_puts(out, "]}");
    }
    gj_buf_puts(out, "],\"risk\":\"experimental\"}");
    if (ok) wsec_free(&s);
    return 0;
}

/* Not ported yet: weapon parts from the catalogue (items.py's gear), taking gear out (gungear.py) and adding
 * consumable rows (consumables.py). They refuse until they are, and the dispatcher doesn't offer them. */
struct g6_items_choice { int unused; };
struct g6_gungear_choice { int unused; };
struct g6_cons_choice { int unused; };
int g6_items_parse(const uint8_t *t, size_t n, gj_span obj, g6_items_choice_t **out, char *err, size_t err_sz) {
    (void)t; (void)n; (void)obj; *out = NULL; return fail(err, err_sz, "not_offered: weapon parts are not ported yet");
}
int g6_items_apply(gjsav_t *j, const g6_items_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    (void)j; (void)c; (void)log; return fail(err, err_sz, "not_offered: weapon parts are not ported yet");
}
void g6_items_free(g6_items_choice_t *c) { free(c); }
int g6_items_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)j; (void)out; return fail(err, err_sz, "not_offered: weapon parts are not ported yet");
}
int g6_gungear_parse(const uint8_t *t, size_t n, gj_span obj, g6_gungear_choice_t **out, char *err, size_t err_sz) {
    (void)t; (void)n; (void)obj; *out = NULL; return fail(err, err_sz, "not_offered: gun gear is not ported yet");
}
int g6_gungear_apply(gjsav_t *j, const g6_gungear_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    (void)j; (void)c; (void)log; return fail(err, err_sz, "not_offered: gun gear is not ported yet");
}
void g6_gungear_free(g6_gungear_choice_t *c) { free(c); }
int g6_gungear_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)j; (void)out; return fail(err, err_sz, "not_offered: gun gear is not ported yet");
}
int g6_consumables_parse(const uint8_t *t, size_t n, gj_span obj, g6_cons_choice_t **out, char *err, size_t err_sz) {
    (void)t; (void)n; (void)obj; *out = NULL; return fail(err, err_sz, "not_offered: consumable rows are not ported yet");
}
int g6_consumables_apply(gjsav_t *j, const g6_cons_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    (void)j; (void)c; (void)log; return fail(err, err_sz, "not_offered: consumable rows are not ported yet");
}
void g6_consumables_free(g6_cons_choice_t *c) { free(c); }
int g6_consumables_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)j; (void)out; return fail(err, err_sz, "not_offered: consumable rows are not ported yet");
}


/* ---- for rangerewards.py (gta6_completion.c): who holds an award, and awards given to the character in play ---- */

/* rangerewards._given: who[k] = 0 Lucia, 1 Jason (the first that holds ids[k] in its AwardIds) or -1. A character
 * without AwardIds: range_rewards_layout; AwardIds not as the game writes them: guns_layout. */
int g6_wpn_awards_held(gjsav_t *j, const uint32_t *ids, int n, int *who, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t tn, si;
    if (g6_section(j, SEC_INV, &t, &tn, &si, err, err_sz) < 0) return -1;
    wsec_t s;
    if (wsec_read(t, tn, &s, err, err_sz) < 0) { wsec_free(&s); return -1; }
    for (int k = 0; k < n; k++) who[k] = -1;
    int rc = 0;
    for (int w = 0; w < 2 && !rc; w++) {
        u32vec v = {0};
        int r = award_ids(&s.inv[w], &v);
        if (r == 1) rc = fail(err, err_sz, "range_rewards_layout");
        else if (r < 0) rc = fail(err, err_sz, "guns_layout");
        for (size_t i = 0; !rc && i < v.n; i++)
            for (int k = 0; k < n; k++) if (ids[k] == v.v[i] && who[k] < 0) who[k] = w;
        free(v.v);
    }
    wsec_free(&s);
    return rc;
}

/* guns._active_character + _write_kits with only awards: each appended with a count of 1 to the AwardIds of the
 * character the save was made as (*who_out). range_character when the save doesn't say who. */
int g6_wpn_give_awards(gjsav_t *j, const uint32_t *awards, int n, int *who_out, char *err, size_t err_sz) {
    wpn_init();
    int who;
    if (active_character(j, &who) < 0) return fail(err, err_sz, "range_character");
    *who_out = who;
    kitplan_t plans[2];
    memset(plans, 0, sizeof plans);
    for (int k = 0; k < n; k++) VPUSH(plans[who].awards, awards[k]);
    i64vec uneq[2] = {{0}, {0}};
    int changed = 0;
    int rc = write_kits(j, plans, 1 << who, uneq, &changed, err, err_sz);
    kitplan_free(&plans[0]);
    kitplan_free(&plans[1]);
    free(uneq[0].v);
    free(uneq[1].v);
    return rc;
}
