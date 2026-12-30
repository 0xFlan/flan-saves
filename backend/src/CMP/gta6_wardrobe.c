/* Wardrobe for GTA VI story saves (Flan Saves): the item catalogue's wardrobe adds, unlock all clothing, remove
 * clothes, the unlock-list states those adds need, saved outfits, the outfit editor and equip/unequip by hash.
 *
 * Port of Save Garage items.py (the Wardrobe's own adds: _State, _Plan.wear, _console, _layout, _edit, _verify,
 * worn_kits, look_styles, _left_out_log, remove_garments, _drop_edit, _drop_verify), weaponunlocks.py (after_edit),
 * removeclothes.py, outfits.py, outfiteditor.py and equip.py, with the inventory reader of guns.py (_view, _column,
 * _inventories) copied from gta6_rows.c (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the
 * additional terms in its NOTICE; see GTA6-NOTICE.txt).
 *
 * Every table that doesn't depend on the save (the item catalogue, the bundled and story outfits, the game's wear
 * states, garment families and kinds, the evidence sets the outfit editor checks against) comes out of Save Garage's
 * own modules through tools/gen_wardrobe.py into gta6_wardrobe_blob.inc; this file is the part that reads the save.
 *
 * Inventory section d3f59a5e (rows appended column by column, as gta6_rows.c does), PlayerAppearance section
 * 9653b39d (PlayerSavedOutfits: one record per slot, rewritten in place), and the unlock lists (UnlockItemHashArray /
 * UnlockItemPackedDataArray, state tokens rewritten). Nothing is re-serialised. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_wardrobe.h"
#include "miniz_tinfl.h"
#include "gta6_wardrobe_blob.inc"

#define SEC_INV 0xd3f59a5eU
#define SEC_LOOKS 0x9653b39dU
#define K_CODE "$0x7a47cb05"
#define K_INVS "$0x789bdd41"
#define K_INV_ID "$0x3e226822"
#define K_HISTORY "$0x62edb0ef"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
#define K_G "$0xb4bfeab1"
#define K_P "$0xc5730137"
#define K_I "$0xbe8e255c"
#define K_S "$0x12ae4287"
#define K_Q "$0xe3fead7a"
#define K_F "$0x63b44f39"
#define K_WEAR "$0x9dac6294"
#define K_PLAYERS "$0x32fe6867"
#define K_OUTFITS "$0x05d6ce7c"
#define K_ACTIVE "$0x6a7e136d"
#define K_PREFERRED "$0x8272bc03"
#define K_KITS "$0xfb5bb20d"
#define K_KIT "$0x65121749"
#define K_STATE "$0x3eaddcd7"
#define K_LABEL "$0xce95106e"
#define K_UNLOCK_IDS "$0xc17a88eb"
#define K_UNLOCK_STATES "$0xd681b464"

#define ROOT_ITEM 1328661203U
#define CONTAINER 2049686053U
#define CONTAINER_SLOT 1610159611U
#define MAX_COLS 40
#define OWNED_STATE 15

/* the generator's table order (tools/gen_wardrobe.py) */
enum { T_CAT, T_OUTFITS, T_KITS, T_OO, T_STR, T_SLOTS, T_WEAR, T_WSTATES, T_FAMILY, T_GKIND, T_KINDSTATES, T_KSTATES,
       T_SEENBY, T_STATES, T_OWNER_LABELS, T_TRYON, T_ONE_BODY, T_DROPPED, T_DROPPED_OK, T_NO_SHOW, T_OWNED_ONLY_G,
       T_HEADS, T_HAIRK, T_PS5, T_HIDES, T_TIGHTS, T_UNDIES, T_VEST, T_NAMED_SLOT, T_CONST, T_COUNT };
/* catalogue kinds and flags (gen_wardrobe.py KINDS, F_*) */
enum { K_CLOTHING = 1, K_NAIL, K_HAIR, K_MAKEUP, K_PIERCING, K_TATTOO, K_GRILLZ, K_TOENAIL, K_PH_WALL, K_PH_CASE,
       K_PH_RING, K_PH_TINT, K_WEAPON, K_WEAPON_KIT, K_ATTACHMENT, K_CAMO, K_FINISH };
#define CF_STORY (1u << 10)
#define CF_WATCH (1u << 11)
#define CF_ITEMDB (1u << 12)
#define CF_BASE (1u << 13)
#define CF_SHOP (1u << 14)
#define CF_OWNER_ONLY (1u << 15)
#define CF_KIND(f) ((f) & 31u)
#define CF_LIST(f) (((f) >> 5) & 7u)
#define CF_WHO(f) (((f) >> 8) & 3u)

static const char *const WHO[2] = {"lucia", "jason"};
static const char *const NAME[2] = {"Lucia", "Jason"};
static const uint32_t INVENTORY_ID[2] = {3221225474U, 3221225475U};
static const uint32_t ROOT_SLOT[2] = {3735493626U, 3497820045U};
static const uint32_t OUTFIT_KEY[2] = {0xd058819fU, 0x072b3ff4U};       /* joaat player_lucia / player_jason */
static const char *const LISTS[5] = {"$0xfc8f2620", "$0x6ebbccb1", "$0xc500ddf4", "$0x9098d12e", "$0x1085013f"};
static const char *const MAIN_COLUMNS[6] = {K_G, K_P, K_I, K_S, K_Q, K_F};
static const char *const WEAPON_COLUMNS[14] = {K_G, K_P, K_I, K_S, K_Q, K_F, "$0x4b22373a", "$0xc0251e62",
                                               "$0x73d707b5", "$0xce559722", "$0x37cd3fc1", "$0xc84eb3e9",
                                               "$0x0882cd47", "$0x590ad213"};
static const char *const WARDROBE_COLUMNS[7] = {K_G, K_P, K_I, K_S, K_Q, K_F, K_WEAR};
static const char *const BOOL_COLUMNS[4] = {"$0xc84eb3e9", "$0x0882cd47", K_F, "$0x590ad213"};
static const char *const ENTRY_KEYS[11] = {"$key", K_OUTFITS, K_ACTIVE, K_PREFERRED, "$0x5e8a4ee1", "$0x65be54f8",
                                           "$0x80f2b967", "$0xcabbe057", "$0x86a96822", "$0xfb82c1d0", "$0x3d5b2169"};
static const uint32_t BEARD_SLOTS[3] = {0x1eeeb258U, 0x104ddb0aU, 0xda736954U};

static size_t g_edit_start[2];

void g6_wardrobe_edit_start(size_t lucia, size_t jason) {
    g_edit_start[0] = lucia;
    g_edit_start[1] = jason;
}

static int fail(char *err, size_t err_sz, const char *fmt, ...) {
    if (err && err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* ================================================================ the generated tables */

typedef struct { const uint32_t *v; uint32_t n, w; } tab_t;
static struct {
    int ok;
    uint8_t *raw;
    tab_t t[T_COUNT];
    uint32_t *cat_ix;          /* (id, catalogue index) sorted by id */
    uint32_t *fam_by;          /* (family, garment) sorted */
    uint32_t n_fam;
} WD;

static int cmp_u32x2(const void *a, const void *b) {
    const uint32_t *x = a, *y = b;
    if (x[0] != y[0]) return x[0] < y[0] ? -1 : 1;
    return x[1] < y[1] ? -1 : x[1] > y[1];
}

static int wd_load(char *err, size_t err_sz) {
    if (WD.ok) return 0;
    uint8_t *raw = malloc(G6_WD_RAW_LEN);
    if (!raw) return fail(err, err_sz, "out of memory");
    size_t got = tinfl_decompress_mem_to_mem(raw, G6_WD_RAW_LEN, G6_WD_Z, G6_WD_Z_LEN, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (got != G6_WD_RAW_LEN || memcmp(raw, "G6WD", 4)) { free(raw); return fail(err, err_sz, "wardrobe data damaged"); }
    const uint32_t *u = (const uint32_t *)(raw + 4);
    if (u[0] != 1 || u[1] != T_COUNT) { free(raw); return fail(err, err_sz, "wardrobe data version"); }
    const uint32_t *p = u + 2, *end = (const uint32_t *)(raw + G6_WD_RAW_LEN);
    for (int i = 0; i < T_COUNT; i++) {
        if (p + 2 > end) { free(raw); return fail(err, err_sz, "wardrobe data damaged"); }
        WD.t[i].n = p[0];
        WD.t[i].w = p[1];
        WD.t[i].v = p + 2;
        p += 2 + (size_t)p[0] * p[1];
        if (p > end) { free(raw); return fail(err, err_sz, "wardrobe data damaged"); }
    }
    const tab_t *c = &WD.t[T_CAT];
    WD.cat_ix = malloc(sizeof(uint32_t) * 2 * (c->n + 1));
    const tab_t *f = &WD.t[T_FAMILY];
    WD.fam_by = malloc(sizeof(uint32_t) * 2 * (f->n + 1));
    if (!WD.cat_ix || !WD.fam_by) { free(raw); free(WD.cat_ix); free(WD.fam_by); return fail(err, err_sz, "out of memory"); }
    for (uint32_t i = 0; i < c->n; i++) { WD.cat_ix[2 * i] = c->v[3 * i]; WD.cat_ix[2 * i + 1] = i; }
    qsort(WD.cat_ix, c->n, 8, cmp_u32x2);
    for (uint32_t i = 0; i < f->n; i++) { WD.fam_by[2 * i] = f->v[2 * i + 1]; WD.fam_by[2 * i + 1] = f->v[2 * i]; }
    qsort(WD.fam_by, f->n, 8, cmp_u32x2);
    WD.n_fam = f->n;
    WD.raw = raw;
    WD.ok = 1;
    return 0;
}

static const uint32_t *row_of(int t, uint32_t i) { return WD.t[t].v + (size_t)i * WD.t[t].w; }

/* first row of a table sorted on its leading k columns that matches key[0..k-1], or -1 */
static long tab_find(int t, const uint32_t *key, int k) {
    const tab_t *tb = &WD.t[t];
    long lo = 0, hi = (long)tb->n;
    while (lo < hi) {
        long mid = (lo + hi) / 2;
        const uint32_t *r = tb->v + (size_t)mid * tb->w;
        int c = 0;
        for (int i = 0; i < k && !c; i++) c = r[i] < key[i] ? -1 : r[i] > key[i];
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    if (lo >= (long)tb->n) return -1;
    const uint32_t *r = tb->v + (size_t)lo * tb->w;
    for (int i = 0; i < k; i++) if (r[i] != key[i]) return -1;
    return lo;
}

static int tab_has1(int t, uint32_t a) { return tab_find(t, &a, 1) >= 0; }
static int tab_has2(int t, uint32_t a, uint32_t b) { uint32_t k[2] = {a, b}; return tab_find(t, k, 2) >= 0; }

/* the catalogue entry of an item: its flags, or 0 (and *slot) when it isn't one */
static long cat_index(uint32_t id) {
    const tab_t *c = &WD.t[T_CAT];
    long lo = 0, hi = (long)c->n;
    while (lo < hi) {
        long mid = (lo + hi) / 2;
        if (WD.cat_ix[2 * mid] < id) lo = mid + 1; else hi = mid;
    }
    return lo < (long)c->n && WD.cat_ix[2 * lo] == id ? (long)WD.cat_ix[2 * lo + 1] : -1;
}

static uint32_t cat_flags(uint32_t id, uint32_t *slot) {
    long i = cat_index(id);
    if (i < 0) return 0;
    if (slot) *slot = row_of(T_CAT, (uint32_t)i)[1];
    return row_of(T_CAT, (uint32_t)i)[2];
}

static int is_gear(uint32_t f) { uint32_t k = CF_KIND(f); return k >= K_WEAPON && k <= K_FINISH; }
static int is_phone(uint32_t f) { uint32_t k = CF_KIND(f); return k >= K_PH_WALL && k <= K_PH_TINT; }
static int who_ok(uint32_t f, int who) { return (CF_WHO(f) >> who) & 1; }
static int is_variant_kit(uint32_t id) { uint32_t f = cat_flags(id, NULL); return f && CF_KIND(f) == K_WEAPON_KIT && !(f & CF_BASE); }
static int is_garment(uint32_t id) { uint32_t f = cat_flags(id, NULL); return f && CF_KIND(f) == K_CLOTHING; }
static int owner_only(uint32_t id) { uint32_t f = cat_flags(id, NULL); return f && (f & CF_OWNER_ONLY); }

static const char *outfit_id(uint32_t oi, size_t *len) {
    const uint32_t *o = row_of(T_OUTFITS, oi);
    *len = o[9];
    return (const char *)WD.t[T_STR].v + o[8];
}

/* ================================================================ JSON spans */

typedef struct { gj_span k, v; } mem_t;

static int key_is(const uint8_t *t, gj_span k, const char *lit) {
    size_t n = strlen(lit);
    return (size_t)(k.e - k.s) == n && !memcmp(t + k.s, lit, n);
}

/* the elements of the array at s (O(n)); *out malloc'd */
static int elems(const uint8_t *t, size_t n, size_t s, gj_span **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    if (s >= n || t[s] != '[') return -1;
    size_t cap = 16, k = 0, p = s + 1;
    gj_span *a = malloc(sizeof(gj_span) * cap);
    if (!a) return -1;
    gj_ws(t, n, p, &p);
    if (p < n && t[p] == ']') { *out = a; return 0; }
    for (;;) {
        gj_span v;
        if (gj_value(t, n, p, &v) < 0) { free(a); return -1; }
        if (k == cap) {
            cap *= 2;
            gj_span *b = realloc(a, sizeof(gj_span) * cap);
            if (!b) { free(a); return -1; }
            a = b;
        }
        a[k++] = v;
        p = v.e;
        gj_ws(t, n, p, &p);
        if (p >= n) { free(a); return -1; }
        if (t[p] == ',') { p++; continue; }
        if (t[p] == ']') break;
        free(a);
        return -1;
    }
    *out = a;
    *cnt = k;
    return 0;
}

/* the members of the object at s (key spans without quotes) */
static int membs(const uint8_t *t, size_t n, size_t s, mem_t **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    if (s >= n || t[s] != '{') return -1;
    size_t cap = 16, k = 0, p = s + 1;
    mem_t *a = malloc(sizeof(mem_t) * cap);
    if (!a) return -1;
    gj_ws(t, n, p, &p);
    if (p < n && t[p] == '}') { *out = a; return 0; }
    for (;;) {
        gj_span ks;
        if (p >= n || t[p] != '"' || gj_value(t, n, p, &ks) < 0) { free(a); return -1; }
        p = ks.e;
        gj_ws(t, n, p, &p);
        if (p >= n || t[p] != ':') { free(a); return -1; }
        p++;
        gj_span v;
        if (gj_value(t, n, p, &v) < 0) { free(a); return -1; }
        if (k == cap) {
            cap *= 2;
            mem_t *b = realloc(a, sizeof(mem_t) * cap);
            if (!b) { free(a); return -1; }
            a = b;
        }
        a[k].k.s = ks.s + 1;
        a[k].k.e = ks.e - 1;
        a[k].v = v;
        k++;
        p = v.e;
        gj_ws(t, n, p, &p);
        if (p >= n) { free(a); return -1; }
        if (t[p] == ',') { p++; gj_ws(t, n, p, &p); continue; }
        if (t[p] == '}') break;
        free(a);
        return -1;
    }
    *out = a;
    *cnt = k;
    return 0;
}

static int member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val) {
    mem_t *m = NULL;
    size_t c = 0;
    if (membs(t, n, obj, &m, &c) < 0) return -1;
    for (size_t i = 0; i < c; i++)
        if (key_is(t, m[i].k, key)) { *val = m[i].v; free(m); return 0; }
    free(m);
    return 1;
}

static int hexval(const uint8_t *s, size_t len, uint32_t *out) {
    uint32_t v = 0;
    if (!len || len > 8) return -1;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 0;
}

/* "0x" + 8 hex digits as a JSON string token -> value (player._HASH) */
static int hash_str(const uint8_t *t, gj_span v, uint32_t *out) {
    if (v.e - v.s != 12 || t[v.s] != '"' || t[v.s + 1] != '0' || t[v.s + 2] != 'x' || t[v.e - 1] != '"') return -1;
    return hexval(t + v.s + 3, 8, out);
}

/* player._hash_of: a typed hash {"$data":"0x........"} (only that member) or a "0x........" string */
static int hash_of(const uint8_t *t, size_t n, gj_span v, uint32_t *out) {
    if (t[v.s] == '{') {
        mem_t *m = NULL;
        size_t c = 0;
        if (membs(t, n, v.s, &m, &c) < 0) return -1;
        int ok = c == 1 && key_is(t, m[0].k, "$data");
        gj_span d = ok ? m[0].v : v;
        free(m);
        if (!ok) return -1;
        v = d;
    }
    return hash_str(t, v, out);
}

/* walk CodeSaveBlocks / $0x<sec> / key from the section's root -> the value span */
static int sec_walk(const uint8_t *t, size_t n, uint32_t sec, const char *key, gj_span *out) {
    gj_span code, pay;
    char k[16];
    if (n == 0 || member(t, n, 0, K_CODE, &code) != 0) return -1;
    snprintf(k, sizeof k, "$0x%08x", sec);
    if (member(t, n, code.s, k, &pay) != 0) return -1;
    if (!key) { *out = pay; return 0; }
    return member(t, n, pay.s, key, out) == 0 ? 0 : -1;
}

static int is_int_tok(const uint8_t *t, gj_span s) {
    size_t i = s.s;
    if (i < s.e && t[i] == '-') i++;
    if (i >= s.e) return 0;
    for (; i < s.e; i++) if (t[i] < '0' || t[i] > '9') return 0;
    return 1;
}

/* the element tokens of a typed array object or a bare list (items._array_tokens); content: the comma list's span */
static int value_tokens(const uint8_t *t, size_t n, gj_span v, gj_span **toks, size_t *nt, gj_span *content, int *typed_empty) {
    *toks = NULL;
    *nt = 0;
    if (typed_empty) *typed_empty = 0;
    gj_span c;
    int r = gj_data_span(t, n, v.s, &c);
    if (r < 0) return -1;
    if (content) *content = c;
    if (r == 1) { if (typed_empty) *typed_empty = 1; return 0; }
    size_t cap = 64;
    gj_span *a = malloc(sizeof(gj_span) * cap);
    if (!a) return -1;
    size_t pos = c.s;
    for (;;) {
        gj_span tok;
        int q = gj_next_token(t, n, &pos, c.e, &tok);
        if (q < 0) { free(a); return -1; }
        if (q == 0) break;
        if (*nt == cap) {
            cap *= 2;
            gj_span *b = realloc(a, sizeof(gj_span) * cap);
            if (!b) { free(a); return -1; }
            a = b;
        }
        a[(*nt)++] = tok;
    }
    *toks = a;
    return 0;
}

/* ================================================================ small sets */

typedef g6_u32set_t u32set_t;

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void set_free(u32set_t *s) { free(s->v); memset(s, 0, sizeof *s); }

static int set_push(u32set_t *s, uint32_t x) {
    if (s->n == s->cap) {
        size_t c = s->cap ? s->cap * 2 : 64;
        uint32_t *v = realloc(s->v, sizeof(uint32_t) * c);
        if (!v) return -1;
        s->v = v;
        s->cap = c;
    }
    s->v[s->n++] = x;
    s->sorted = 0;
    return 0;
}

static void set_seal(u32set_t *s) {
    if (s->sorted) return;
    qsort(s->v, s->n, sizeof(uint32_t), cmp_u32);
    size_t k = 0;
    for (size_t i = 0; i < s->n; i++) if (!k || s->v[k - 1] != s->v[i]) s->v[k++] = s->v[i];
    s->n = k;
    s->sorted = 1;
}

static int set_has(u32set_t *s, uint32_t x) {
    if (!s->sorted) {
        for (size_t i = 0; i < s->n; i++) if (s->v[i] == x) return 1;
        return 0;
    }
    return bsearch(&x, s->v, s->n, sizeof(uint32_t), cmp_u32) != NULL;
}

/* ================================================================ inventories (guns._inventories / _view, from gta6_rows.c) */

typedef struct {
    char key[16];
    int is_bool;      /* bare list */
    gj_span span;     /* the column value */
    gj_span data;     /* "$data" array span of a typed array (s == e == 0 when absent) */
    long long *v;
    size_t n;
} col_t;

typedef struct {
    gj_span span;
    col_t cols[MAX_COLS];
    int ncols;
} list_t;

typedef struct {
    int ok;           /* 0 read, -1 layout (items_layout), -2 damaged */
    gj_span span;
    uint32_t inv_id;
    list_t lists[5];
    long long *items; size_t n_items; gj_span items_span, items_data;
    long long *parents; size_t n_parents; gj_span parents_span, parents_data;
    uint32_t *history; size_t n_history; gj_span history_span;
    int n_members;
    char member_keys[24][16];
} inv_t;

typedef struct { gj_span arr; size_t count; inv_t *inv; } invs_t;

static void col_free(col_t *c) { free(c->v); c->v = NULL; c->n = 0; }

static void inv_free(inv_t *v) {
    for (int l = 0; l < 5; l++) for (int c = 0; c < v->lists[l].ncols; c++) col_free(&v->lists[l].cols[c]);
    free(v->items); free(v->parents); free(v->history);
    memset(v, 0, sizeof *v);
}

static void invs_free(invs_t *s) {
    if (s->inv) for (size_t i = 0; i < s->count; i++) inv_free(&s->inv[i]);
    free(s->inv);
    memset(s, 0, sizeof *s);
}

static int is_bool_col(const char *key) {
    for (int i = 0; i < 4; i++) if (!strcmp(BOOL_COLUMNS[i], key)) return 1;
    return 0;
}

/* guns._column: a typed array {"$content":..,"$data":[ints]} or, for true/false, a bare list of bools. strict: the
 * types are checked (else a bare list's length only, and non-ints read as 0). */
static int read_column(const uint8_t *t, size_t n, gj_span v, int bools, col_t *c, int strict) {
    c->span = v;
    c->data.s = c->data.e = 0;
    c->v = NULL;
    c->n = 0;
    if (bools || t[v.s] == '[') {
        if (t[v.s] != '[') return -1;
        if (!bools && strict) return -1;
        gj_span *el = NULL;
        size_t cnt = 0;
        if (elems(t, n, v.s, &el, &cnt) < 0) return -1;
        c->v = calloc(cnt + 1, sizeof(long long));
        if (!c->v) { free(el); return -1; }
        for (size_t i = 0; i < cnt; i++) {
            if (gj_tok_raw_eq(t, el[i], "true")) c->v[i] = 1;
            else if (gj_tok_raw_eq(t, el[i], "false")) c->v[i] = 0;
            else if (bools) { free(el); return -1; }
        }
        free(el);
        c->n = cnt;
        c->is_bool = 1;
        return 0;
    }
    if (t[v.s] != '{') return -1;
    mem_t *m = NULL;
    size_t mc = 0;
    if (membs(t, n, v.s, &m, &mc) < 0) return -1;
    for (size_t i = 0; i < mc; i++) {
        if (key_is(t, m[i].k, "$data")) {
            if (t[m[i].v.s] != '[') { free(m); return -1; }
            c->data = m[i].v;
        } else if (!key_is(t, m[i].k, "$content")) {
            free(m);
            return -1;
        }
    }
    free(m);
    if (c->data.e) {
        gj_span *tk = NULL, content;
        size_t cnt = 0;
        if (value_tokens(t, n, v, &tk, &cnt, &content, NULL) < 0) return -1;
        c->v = malloc(sizeof(long long) * (cnt + 1));
        if (!c->v) { free(tk); return -1; }
        for (size_t i = 0; i < cnt; i++) {
            if (!is_int_tok(t, tk[i]) || gj_i64(t, tk[i], &c->v[i]) < 0) {
                if (strict) { free(tk); return -1; }
                c->v[i] = 0;
            }
        }
        free(tk);
        c->n = cnt;
    }
    return 0;
}

static col_t *col_find(const list_t *l, const char *key) {
    for (int i = 0; i < l->ncols; i++) if (!strcmp(l->cols[i].key, key)) return (col_t *)&l->cols[i];
    return NULL;
}

/* guns._view's structural checks for one of the characters' inventories */
static int read_inventory(const uint8_t *t, size_t n, gj_span iv, int who, inv_t *out) {
    memset(out, 0, sizeof *out);
    out->span = iv;
    if (t[iv.s] != '{') return -1;
    mem_t *m = NULL;
    size_t mc = 0;
    if (membs(t, n, iv.s, &m, &mc) < 0) return -1;
    int have_lists = 0, have_id = 0, have_items = 0, have_parents = 0, have_hist = 0, rc = 0;
    for (size_t i = 0; i < mc && !rc; i++) {
        gj_span k = m[i].k, v = m[i].v;
        if (out->n_members < 24 && (size_t)(k.e - k.s) < 16) {
            memcpy(out->member_keys[out->n_members], t + k.s, k.e - k.s);
            out->member_keys[out->n_members][k.e - k.s] = 0;
        }
        out->n_members++;
        if (key_is(t, k, K_INV_ID)) {
            long long id = 0;
            if (!is_int_tok(t, v) || gj_i64(t, v, &id) < 0) { rc = -1; break; }
            out->inv_id = (uint32_t)id;
            have_id = 1;
        } else if (key_is(t, k, K_ITEMS) || key_is(t, k, K_PARENTS)) {
            col_t c;
            memset(&c, 0, sizeof c);
            if (read_column(t, n, v, 0, &c, 1) < 0) { col_free(&c); rc = -1; break; }
            if (key_is(t, k, K_ITEMS)) { out->items = c.v; out->n_items = c.n; out->items_span = v; out->items_data = c.data; have_items = 1; }
            else { out->parents = c.v; out->n_parents = c.n; out->parents_span = v; out->parents_data = c.data; have_parents = 1; }
        } else if (key_is(t, k, K_HISTORY)) {
            gj_span *el = NULL;
            size_t cnt = 0;
            if (elems(t, n, v.s, &el, &cnt) < 0) { rc = -1; break; }
            out->history = malloc(sizeof(uint32_t) * (cnt + 1));
            out->history_span = v;
            for (size_t h = 0; h < cnt && !rc; h++) {
                gj_span d;
                uint32_t x;
                if (t[el[h].s] != '{' || member(t, n, el[h].s, "$data", &d) != 0 || hash_str(t, d, &x) < 0) rc = -1;
                else {
                    out->history[h] = x;
                    if (h && x <= out->history[h - 1]) rc = -1;
                }
            }
            free(el);
            out->n_history = cnt;
            have_hist = 1;
        } else {
            for (int l = 0; l < 5 && !rc; l++) {
                if (!key_is(t, k, LISTS[l])) continue;
                list_t *L = &out->lists[l];
                L->span = v;
                mem_t *cm = NULL;
                size_t cc = 0;
                if (membs(t, n, v.s, &cm, &cc) < 0) { rc = -1; break; }
                for (size_t c = 0; c < cc && !rc; c++) {
                    if (L->ncols >= MAX_COLS || (size_t)(cm[c].k.e - cm[c].k.s) >= 16) { rc = -1; break; }
                    col_t *col = &L->cols[L->ncols];
                    memset(col, 0, sizeof *col);
                    memcpy(col->key, t + cm[c].k.s, cm[c].k.e - cm[c].k.s);
                    col->key[cm[c].k.e - cm[c].k.s] = 0;
                    int core = !strcmp(col->key, K_G) || !strcmp(col->key, K_P) || !strcmp(col->key, K_I) ||
                               !strcmp(col->key, K_S) || !strcmp(col->key, K_Q);
                    int strict = core || l == 0 || l == 2;
                    int bools = is_bool_col(col->key) && (l == 0 || l == 2);
                    if (read_column(t, n, cm[c].v, bools, col, strict) < 0) { rc = -1; break; }
                    L->ncols++;
                }
                free(cm);
                have_lists |= 1 << l;
            }
        }
    }
    free(m);
    if (rc) return -1;
    if (!have_id || !have_items || !have_parents || !have_hist || have_lists != 0x1f) return -1;
    if (out->inv_id != INVENTORY_ID[who]) return -1;
    for (int l = 0; l < 5; l++) {
        list_t *L = &out->lists[l];
        for (int c = 0; c < 6; c++) if (!col_find(L, MAIN_COLUMNS[c])) return -1;
        if (l == 0) {
            if (L->ncols != 6) return -1;
            for (int c = 0; c < 6; c++) if (strcmp(L->cols[c].key, MAIN_COLUMNS[c])) return -1;
        }
        if (l == 2) {
            if (L->ncols != 14) return -1;
            for (int c = 0; c < 14; c++) if (strcmp(L->cols[c].key, WEAPON_COLUMNS[c])) return -1;
        }
        size_t rows = col_find(L, K_G)->n;
        for (int c = 0; c < L->ncols; c++) if (L->cols[c].n != rows) return -1;
    }
    return 0;
}

/* guns._inventories: every inventory (Lucia's and Jason's in full, the others' GUIDs, ParentGuids and items) */
static int read_invs(const uint8_t *t, size_t n, invs_t *s) {
    memset(s, 0, sizeof *s);
    if (sec_walk(t, n, SEC_INV, K_INVS, &s->arr) < 0 || t[s->arr.s] != '[') return -1;
    gj_span *el = NULL;
    size_t cnt = 0;
    if (elems(t, n, s->arr.s, &el, &cnt) < 0 || cnt < 2) { free(el); return -1; }
    s->count = cnt;
    s->inv = calloc(cnt, sizeof(inv_t));
    if (!s->inv) { free(el); return -1; }
    for (size_t i = 0; i < cnt; i++) {
        inv_t *v = &s->inv[i];
        if (i < 2) {
            if (read_inventory(t, n, el[i], (int)i, v) < 0) {
                inv_free(v);
                v->ok = -1;
            }
            v->span = el[i];
            continue;
        }
        memset(v, 0, sizeof *v);
        v->span = el[i];
        gj_span pv;
        if (t[el[i].s] != '{') continue;
        if (member(t, n, el[i].s, K_PARENTS, &pv) == 0) {
            col_t c;
            memset(&c, 0, sizeof c);
            if (read_column(t, n, pv, 0, &c, 0) == 0) { v->parents = c.v; v->n_parents = c.n; } else col_free(&c);
        }
        for (int l = 0; l < 5; l++) {
            gj_span lv, gv;
            if (member(t, n, el[i].s, LISTS[l], &lv) != 0 || t[lv.s] != '{') continue;
            const char *ks[2] = {K_G, K_I};
            for (int q = 0; q < 2; q++) {
                if (member(t, n, lv.s, ks[q], &gv) != 0) continue;
                col_t *c = &v->lists[l].cols[v->lists[l].ncols];
                memset(c, 0, sizeof *c);
                snprintf(c->key, sizeof c->key, "%s", ks[q]);
                if (read_column(t, n, gv, 0, c, 0) == 0) v->lists[l].ncols++; else col_free(c);
            }
        }
    }
    free(el);
    return 0;
}

typedef struct { int list; size_t pos; long long guid, parent; uint32_t item, slot; long long parent_guid; } row_t;

typedef struct {
    row_t *rows;
    size_t n;
    long long root, container;
    long long *by_guid;        /* (guid, row index) pairs sorted by guid */
    int has_ward, has_phone;
    long long ward, phone;
    const inv_t *inv;
} view_t;

static void view_free(view_t *v) { free(v->rows); free(v->by_guid); memset(v, 0, sizeof *v); }

static int cmp_ll(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

static int cmp_ll2(const void *a, const void *b) { return cmp_ll(a, b); }

static const row_t *view_row(const view_t *v, long long guid) {
    size_t lo = 0, hi = v->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (v->by_guid[2 * mid] < guid) lo = mid + 1; else hi = mid;
    }
    return lo < v->n && v->by_guid[2 * lo] == guid ? &v->rows[v->by_guid[2 * lo + 1]] : NULL;
}

/* guns._view's rules; 0, -1 layout, -2 damaged */
static int view_make(const inv_t *inv, int who, view_t *out) {
    memset(out, 0, sizeof *out);
    out->inv = inv;
    if (inv->ok) return inv->ok;
    size_t total = 0;
    for (int l = 0; l < 5; l++) total += col_find(&inv->lists[l], K_G)->n;
    row_t *rows = malloc(sizeof(row_t) * (total + 1));
    long long *want = malloc(sizeof(long long) * (total + 1));
    long long *bg = malloc(sizeof(long long) * 2 * (total + 1));
    long long *items = malloc(sizeof(long long) * (inv->n_items + 1));
    long long *par = malloc(sizeof(long long) * (inv->n_parents + 1));
    char *used = calloc(inv->n_parents + 1, 1);
    int rc = 0;
    if (!rows || !want || !bg || !items || !par || !used) rc = -1;
    size_t k = 0;
    for (int l = 0; l < 5 && !rc; l++) {
        const list_t *L = &inv->lists[l];
        const col_t *g = col_find(L, K_G), *p = col_find(L, K_P), *it = col_find(L, K_I), *s = col_find(L, K_S);
        for (size_t i = 0; i < g->n; i++) {
            rows[k] = (row_t){l + 1, i, g->v[i], p->v[i], (uint32_t)it->v[i], (uint32_t)s->v[i], 0};
            want[k] = ((long long)i << 4) | (l + 1);
            bg[2 * k] = g->v[i];
            bg[2 * k + 1] = (long long)k;
            k++;
        }
    }
    if (!rc) {
        qsort(bg, total, 2 * sizeof(long long), cmp_ll2);
        for (size_t i = 1; i < total && !rc; i++) if (bg[2 * i] == bg[2 * i - 2]) rc = -2;
        memcpy(par, inv->parents, sizeof(long long) * inv->n_parents);
        qsort(par, inv->n_parents, sizeof(long long), cmp_ll);
        for (size_t i = 1; i < inv->n_parents && !rc; i++) if (par[i] == par[i - 1]) rc = -2;
    }
    if (!rc) {
        memcpy(items, inv->items, sizeof(long long) * inv->n_items);
        qsort(items, inv->n_items, sizeof(long long), cmp_ll);
        qsort(want, total, sizeof(long long), cmp_ll);
        if (inv->n_items != total || (total && memcmp(want, items, sizeof(long long) * total))) rc = -2;
    }
    out->rows = rows;
    out->n = total;
    out->by_guid = bg;
    if (!rc) {
        size_t n_used = 0;
        for (size_t a = 0; a < total && !rc; a++) {
            if (rows[a].parent < 0 || (size_t)rows[a].parent >= inv->n_parents) { rc = -2; break; }
            long long pg = inv->parents[rows[a].parent];
            if (!view_row(out, pg)) { rc = -2; break; }
            if (!used[rows[a].parent]) { used[rows[a].parent] = 1; n_used++; }
            rows[a].parent_guid = pg;
        }
        if (!rc && n_used != inv->n_parents) rc = -2;
    }
    if (!rc) {
        int nroot = 0, ncont = 0;
        long long cont_parent = 0;
        for (size_t a = 0; a < total; a++) {
            if (rows[a].list == 5 && rows[a].item == ROOT_ITEM && rows[a].slot == ROOT_SLOT[who]) { nroot++; out->root = rows[a].guid; }
            if (rows[a].list == 1 && rows[a].item == CONTAINER && rows[a].slot == CONTAINER_SLOT) {
                ncont++;
                out->container = rows[a].guid;
                cont_parent = rows[a].parent_guid;
            }
        }
        if (nroot != 1 || ncont != 1 || cont_parent != out->root) rc = -1;
    }
    free(want); free(items); free(par); free(used);
    if (rc) { out->rows = NULL; out->by_guid = NULL; free(rows); free(bg); return rc; }
    /* items._State: the containers the adds go under (one each, under the root, main list), else none */
    int nw = 0, np = 0;
    for (size_t a = 0; a < total; a++) {
        const row_t *r = &rows[a];
        if (r->parent_guid != out->root || r->guid == out->root || r->list != 1) continue;
        if (r->item == G6_WD_WARDROBE && r->slot == G6_WD_WARDROBE_SLOT) { nw++; out->ward = r->guid; }
        if (r->item == G6_WD_PHONE && r->slot == G6_WD_PHONE_SLOT) { np++; out->phone = r->guid; }
    }
    out->has_ward = nw == 1;
    out->has_phone = np == 1;
    return 0;
}

/* items._State's wardrobe list check: exactly WARDROBE_COLUMNS, typed as guns._column wants (F a bare bool list) */
static int wardrobe_cols_ok(const uint8_t *t, size_t n, const inv_t *v) {
    const list_t *L = &v->lists[3];
    if (L->ncols != 7) return 0;
    for (int c = 0; c < 7; c++) {
        if (strcmp(L->cols[c].key, WARDROBE_COLUMNS[c])) return 0;
        col_t tmp;
        memset(&tmp, 0, sizeof tmp);
        int ok = read_column(t, n, L->cols[c].span, c == 5, &tmp, 1) == 0;
        col_free(&tmp);
        if (!ok) return 0;
    }
    return 1;
}

/* items._State: guns._view (guns_layout read as items_layout) plus the wardrobe list's columns. -> 0, or the code */
static const char *state_make(const uint8_t *t, size_t n, const inv_t *inv, int who, view_t *out) {
    int r = view_make(inv, who, out);
    if (r == -2) return "inventory_damaged";
    if (r < 0) return "items_layout";
    if (!wardrobe_cols_ok(t, n, inv)) { view_free(out); return "items_layout"; }
    return NULL;
}

/* the wardrobe list's EquippedFlags (a bare bool list): values per row, or NULL */
static const col_t *ward_flags(const inv_t *inv) { return col_find(&inv->lists[3], K_F); }

static int has_item(const view_t *v, uint32_t item) {
    for (size_t i = 0; i < v->n; i++) if (v->rows[i].item == item) return 1;
    return 0;
}

/* the item column values of every list of every inventory (weaponunlocks.held); -1 when one can't be read */
static int held_all(const invs_t *s, u32set_t *out) {
    for (size_t i = 0; i < s->count; i++) {
        const inv_t *v = &s->inv[i];
        if (i < 2 && v->ok) return -1;
        for (int l = 0; l < 5; l++) {
            const col_t *c = col_find(&v->lists[l], K_I);
            if (!c) continue;
            for (size_t r = 0; r < c->n; r++) set_push(out, (uint32_t)c->v[r]);
        }
    }
    set_seal(out);
    return 0;
}

/* items._console: (high 32 bits, every GUID in use, highest low part of that console) */
typedef struct { uint64_t high; uint64_t *used; size_t n_used, cap; int sorted; uint64_t low; } console_t;

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

static int used_add(console_t *c, uint64_t u) {
    if (c->n_used == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 4096;
        uint64_t *v = realloc(c->used, sizeof(uint64_t) * c->cap);
        if (!v) return -1;
        c->used = v;
    }
    c->used[c->n_used++] = u;
    return 0;
}

static int used_has(const console_t *c, uint64_t u) {
    if (bsearch(&u, c->used, c->sorted, sizeof(uint64_t), cmp_u64)) return 1;
    for (size_t i = c->sorted; i < c->n_used; i++) if (c->used[i] == u) return 1;
    return 0;
}

static int read_console(const invs_t *s, console_t *c) {
    memset(c, 0, sizeof *c);
    long long root = 0;
    int found = 0;
    for (size_t i = 0; i < 2 && !found; i++) {
        const inv_t *v = &s->inv[i];
        for (int l = 0; l < 5 && !found; l++) {
            const col_t *g = col_find(&v->lists[l], K_G), *p = col_find(&v->lists[l], K_P);
            if (!g || !p) continue;
            for (size_t r = 0; r < g->n; r++) {
                long long pi = p->v[r];
                if (pi >= 0 && (size_t)pi < v->n_parents && v->parents[pi] == g->v[r]) { root = g->v[r]; found = 1; break; }
            }
        }
    }
    if (!found) return -1;
    c->high = ((uint64_t)root) >> 32;
    for (size_t i = 0; i < s->count; i++) {
        const inv_t *v = &s->inv[i];
        for (int l = 0; l < 5; l++) {
            const col_t *g = col_find(&v->lists[l], K_G);
            if (!g) continue;
            for (size_t r = 0; r < g->n; r++) if (used_add(c, (uint64_t)g->v[r]) < 0) return -1;
        }
        for (size_t q = 0; q < v->n_parents; q++) if (used_add(c, (uint64_t)v->parents[q]) < 0) return -1;
    }
    qsort(c->used, c->n_used, sizeof(uint64_t), cmp_u64);
    c->sorted = c->n_used;
    for (size_t i = 0; i < c->n_used; i++)
        if ((c->used[i] >> 32) == c->high && (c->used[i] & 0xffffffffULL) > c->low) c->low = c->used[i] & 0xffffffffULL;
    return 0;
}

static int next_guid(console_t *c, long long *out) {
    for (;;) {
        c->low++;
        if (c->low > 0xffffffffULL) return -1;
        uint64_t u = (c->high << 32) | c->low;
        if (!used_has(c, u)) {
            if (used_add(c, u) < 0) return -1;
            *out = (long long)u;
            return 0;
        }
    }
}

/* money.item_cap with the edit's start (g6_wardrobe_edit_start) */
static size_t item_cap(size_t n, int who) {
    size_t cap = G6_WD_ITEM_MAX + G6_WD_ITEM_HEADROOM;
    if (n > cap) cap = n;
    if (who >= 0 && g_edit_start[who] > cap) cap = g_edit_start[who];
    return cap;
}

static int item_over(size_t n, size_t add, int who) { return add > 0 && n + add > item_cap(n, who); }

/* ================================================================ the save's sections */

static int sec_text(const gjsav_t *j, uint32_t hash, const uint8_t **t, size_t *n, size_t *idx) {
    int i = gjsav_find(j, hash);
    if (i < 0) return -1;
    *t = j->buf + j->off[i];
    *n = j->sz[i];
    if (idx) *idx = (size_t)i;
    return 0;
}

/* the section's text replaced (rebuilt from the file as the current step began), only when it changed */
static int sec_put(gjsav_t *j, uint32_t hash, const uint8_t *nt, size_t nl, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n, idx;
    if (sec_text(j, hash, &t, &n, &idx) < 0) return fail(err, err_sz, "verify_failed");
    if (n == nl && !memcmp(t, nt, n)) return 0;
    return gjsav_replace(j, idx, nt, nl, err, err_sz);
}

/* ================================================================ PlayerAppearance records */

static int lit(const uint8_t *t, size_t *p, size_t e, const char *s) {
    size_t n = strlen(s);
    if (*p + n > e || memcmp(t + *p, s, n)) return 0;
    *p += n;
    return 1;
}

static int hex8_lower(const uint8_t *t, size_t *p, size_t e, uint32_t *out) {
    if (*p + 8 > e) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t c = t[*p + i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;
    }
    *p += 8;
    *out = v;
    return 1;
}

/* KIT: {"$0x65121749":{"$data":"0x<garment>"},"$0x3eaddcd7":{"$data":"0x<state>"}} at *p */
static int kit_at(const uint8_t *t, size_t *p, size_t e, uint32_t *g, uint32_t *s) {
    size_t q = *p;
    if (!lit(t, &q, e, "{\"$0x65121749\":{\"$data\":\"0x") || !hex8_lower(t, &q, e, g) ||
        !lit(t, &q, e, "\"},\"$0x3eaddcd7\":{\"$data\":\"0x") || !hex8_lower(t, &q, e, s) || !lit(t, &q, e, "\"}}"))
        return 0;
    *p = q;
    return 1;
}

static int kit_full(const uint8_t *t, gj_span v, uint32_t *g, uint32_t *s) {
    size_t p = v.s;
    return kit_at(t, &p, v.e, g, s) && p == v.e;
}

#define MAX_REC_KITS 256
typedef struct {
    uint32_t slot, label;
    long long flag;
    int flag_zero;            /* the flag's text is exactly "0" */
    size_t nk;
    uint32_t g[MAX_REC_KITS], s[MAX_REC_KITS];
    gj_span span;
} rec_t;

/* outfits.RECORD fullmatch of the record at v */
static int record_match(const uint8_t *t, gj_span v, rec_t *r) {
    size_t p = v.s, e = v.e;
    r->span = v;
    r->nk = 0;
    if (!lit(t, &p, e, "{\"$key\":\"0x") || !hex8_lower(t, &p, e, &r->slot) || !lit(t, &p, e, "\",\"$0xfb5bb20d\":["))
        return 0;
    if (p < e && t[p] == '{') {
        for (;;) {
            uint32_t g, s;
            if (!kit_at(t, &p, e, &g, &s)) return 0;
            if (r->nk >= MAX_REC_KITS) return 0;
            r->g[r->nk] = g;
            r->s[r->nk] = s;
            r->nk++;
            if (p < e && t[p] == ',') { p++; continue; }
            break;
        }
    }
    if (!lit(t, &p, e, "],\"$0x890aca98\":[],\"$0xce95106e\":{\"$data\":\"0x") || !hex8_lower(t, &p, e, &r->label) ||
        !lit(t, &p, e, "\"},\"$0xd690d968\":"))
        return 0;
    size_t d = p;
    long long f = 0;
    while (p < e && t[p] >= '0' && t[p] <= '9') { if (f < 100000000000LL) f = f * 10 + (t[p] - '0'); p++; }
    if (p == d || !lit(t, &p, e, "}") || p != e) return 0;
    r->flag = f;
    r->flag_zero = p - d == 2 && t[d] == '0';
    return 1;
}

/* outfits.record_text */
static void record_text(gj_buf *b, uint32_t slot, const uint32_t *g, const uint32_t *s, size_t nk, uint32_t label, long long flag) {
    gj_buf_printf(b, "{\"$key\":\"0x%08x\",\"$0xfb5bb20d\":[", slot);
    for (size_t i = 0; i < nk; i++)
        gj_buf_printf(b, "%s{\"$0x65121749\":{\"$data\":\"0x%08x\"},\"$0x3eaddcd7\":{\"$data\":\"0x%08x\"}}", i ? "," : "", g[i], s[i]);
    gj_buf_printf(b, "],\"$0x890aca98\":[],\"$0xce95106e\":{\"$data\":\"0x%08x\"},\"$0xd690d968\":%lld}", label, flag);
}

/* player._active_outfit_kits: the KitNames of the outfit `who` has on (a kit without one is left out); -1 when the
 * entry or that outfit can't be located */
static int active_kits(const uint8_t *t, size_t n, int who, u32set_t *out, gj_span *kits_span) {
    gj_span s;
    if (sec_walk(t, n, SEC_LOOKS, K_PLAYERS, &s) < 0 || t[s.s] != '[') return -1;
    gj_span *es = NULL;
    size_t ne = 0;
    if (elems(t, n, s.s, &es, &ne) < 0) return -1;
    int rc = -1;
    for (size_t i = 0; i < ne; i++) {
        if (t[es[i].s] != '{') break;
        mem_t *m = NULL;
        size_t nm = 0;
        if (membs(t, n, es[i].s, &m, &nm) < 0) break;
        gj_span key = {0, 0}, act = {0, 0}, saved = {0, 0};
        int dup = 0, hk = 0, ha = 0, hs = 0;
        for (size_t q = 0; q < nm; q++) {
            if (key_is(t, m[q].k, "$key")) { dup |= hk; hk = 1; key = m[q].v; }
            else if (key_is(t, m[q].k, K_ACTIVE)) { dup |= ha; ha = 1; act = m[q].v; }
            else if (key_is(t, m[q].k, K_OUTFITS)) { dup |= hs; hs = 1; saved = m[q].v; }
        }
        free(m);
        if (dup) break;
        uint32_t kh;
        if (!hk || hash_of(t, n, key, &kh) < 0 || kh != OUTFIT_KEY[who]) continue;
        if (!ha || !hs || t[saved.s] != '[') break;
        uint32_t active;
        int have_active = hash_of(t, n, act, &active) == 0;
        gj_span *rs = NULL;
        size_t nr = 0;
        if (elems(t, n, saved.s, &rs, &nr) < 0) break;
        int hits = 0, bad = 0;
        gj_span ks = {0, 0};
        int ks_ok = 0;
        for (size_t r = 0; r < nr && !bad; r++) {
            mem_t *rm = NULL;
            size_t nrm = 0;
            if (t[rs[r].s] != '{' || membs(t, n, rs[r].s, &rm, &nrm) < 0) { bad = 1; break; }
            gj_span rk = {0, 0}, kk = {0, 0};
            int hrk = 0, hkk = 0;
            for (size_t q = 0; q < nrm; q++) {
                if (key_is(t, rm[q].k, "$key")) { if (hrk) bad = 1; hrk = 1; rk = rm[q].v; }
                else if (key_is(t, rm[q].k, K_KITS)) { if (hkk) bad = 1; hkk = 1; kk = rm[q].v; }
            }
            free(rm);
            uint32_t rh;
            if (hrk && have_active && hash_of(t, n, rk, &rh) == 0 && rh == active) {
                hits++;
                ks_ok = hkk;
                ks = kk;
            }
        }
        free(rs);
        if (bad || !have_active || hits != 1 || !ks_ok || t[ks.s] != '[') break;
        gj_span *kel = NULL;
        size_t nk = 0;
        if (elems(t, n, ks.s, &kel, &nk) < 0) break;
        int ok = 1;
        for (size_t q = 0; q < nk && ok; q++) {
            if (t[kel[q].s] != '{') { ok = 0; break; }
            mem_t *km = NULL;
            size_t nkm = 0;
            if (membs(t, n, kel[q].s, &km, &nkm) < 0) { ok = 0; break; }
            int dk = 0, hkit = 0;
            gj_span kv = {0, 0};
            for (size_t z = 0; z < nkm; z++) if (key_is(t, km[z].k, K_KIT)) { dk |= hkit; hkit = 1; kv = km[z].v; }
            free(km);
            if (dk) { ok = 0; break; }
            uint32_t g;
            if (hkit && hash_of(t, n, kv, &g) == 0 && out) set_push(out, g);
        }
        free(kel);
        if (!ok) break;
        if (kits_span) *kits_span = ks;
        rc = 0;
        break;
    }
    free(es);
    if (out) set_seal(out);
    return rc;
}

/* charlooks._entry + records(): the KitNames of `who`'s records that hold a head (outfit slots and the worn record
 * left out), the kits of records in the game's form only; items.look_styles keeps the hair among them */
static int look_styles(const uint8_t *t, size_t n, int who, u32set_t *out) {
    gj_span s;
    if (sec_walk(t, n, SEC_LOOKS, K_PLAYERS, &s) < 0 || t[s.s] != '[') return -1;
    gj_span *es = NULL;
    size_t ne = 0;
    if (elems(t, n, s.s, &es, &ne) < 0) return -1;
    char want[16];
    snprintf(want, sizeof want, "\"0x%08x\"", OUTFIT_KEY[who]);
    gj_span saved = {0, 0};
    int mine = 0, bad = 0;
    for (size_t i = 0; i < ne && !bad; i++) {
        if (t[es[i].s] != '{') continue;
        mem_t *m = NULL;
        size_t nm = 0;
        if (membs(t, n, es[i].s, &m, &nm) < 0) { bad = 1; break; }
        gj_span key = {0, 0}, sv = {0, 0};
        int hk = 0, hs = 0;
        for (size_t q = 0; q < nm; q++) {              /* a dict: the last value of a repeated key */
            if (key_is(t, m[q].k, "$key")) { hk = 1; key = m[q].v; }
            else if (key_is(t, m[q].k, K_OUTFITS)) { hs = 1; sv = m[q].v; }
        }
        free(m);
        if (hk && key.e - key.s == 12 && !memcmp(t + key.s, want, 12)) {
            mine++;
            saved = hs ? sv : (gj_span){0, 0};
        }
    }
    free(es);
    if (bad || mine != 1 || !saved.e || t[saved.s] != '[') return -1;
    gj_span *rs = NULL;
    size_t nr = 0;
    if (elems(t, n, saved.s, &rs, &nr) < 0) return -1;
    for (size_t r = 0; r < nr; r++) {
        if (t[rs[r].s] != '{') continue;
        mem_t *rm = NULL;
        size_t nrm = 0;
        if (membs(t, n, rs[r].s, &rm, &nrm) < 0) { free(rs); return -1; }
        gj_span rk = {0, 0}, kk = {0, 0};
        int hrk = 0, hkk = 0;
        for (size_t q = 0; q < nrm; q++) {
            if (key_is(t, rm[q].k, "$key")) { hrk = 1; rk = rm[q].v; }
            else if (key_is(t, rm[q].k, K_KITS)) { hkk = 1; kk = rm[q].v; }
        }
        free(rm);
        uint32_t slot;
        size_t p = rk.s + 1;
        if (!hrk || rk.e - rk.s != 12 || t[rk.s] != '"' || !lit(t, &p, rk.e, "0x") || !hex8_lower(t, &p, rk.e, &slot) ||
            !hkk || t[kk.s] != '[')
            continue;
        if (slot == G6_WD_WORN_RECORD) continue;
        int outfit_slot = 0;
        for (uint32_t q = 0; q < WD.t[T_SLOTS].n; q++)
            if (row_of(T_SLOTS, q)[0] == slot && row_of(T_SLOTS, q)[1]) outfit_slot = 1;
        if (outfit_slot) continue;
        gj_span *kel = NULL;
        size_t nk = 0;
        if (elems(t, n, kk.s, &kel, &nk) < 0) { free(rs); return -1; }
        int odd = 0, head = 0;
        uint32_t *ks = malloc(sizeof(uint32_t) * (nk + 1));
        for (size_t q = 0; q < nk; q++) {
            uint32_t g, st;
            if (kit_full(t, kel[q], &g, &st)) ks[q] = g;
            else {
                odd = 1;
                ks[q] = 0;
                /* a head written another way still counts: the first "0x<8 hex>" in it */
                for (size_t z = kel[q].s; z + 12 <= kel[q].e; z++) {
                    size_t pp = z + 1;
                    uint32_t hx;
                    if (t[z] == '"' && lit(t, &pp, kel[q].e, "0x") && hex8_lower(t, &pp, kel[q].e, &hx) && pp < kel[q].e && t[pp] == '"') {
                        ks[q] = hx;
                        break;
                    }
                }
            }
            if (ks[q] && tab_has2(T_HEADS, (uint32_t)who, ks[q])) head = 1;
        }
        if (head && !odd)
            for (size_t q = 0; q < nk; q++) if (tab_has2(T_HAIRK, (uint32_t)who, ks[q])) set_push(out, ks[q]);
        free(ks);
        free(kel);
    }
    free(rs);
    set_seal(out);
    return 0;
}

/* ================================================================ the unlock lists (weaponunlocks.py) */

typedef struct { uint32_t id; int sec; size_t pos; int state; } unlock_t;
typedef struct {
    unlock_t *v;              /* sorted by id */
    size_t n;
    int nsec;
    struct { int sec; gj_span states; gj_span *toks; size_t ntok; } s[8];
} unlocks_t;

static void unlocks_free(unlocks_t *u) {
    free(u->v);
    for (int i = 0; i < u->nsec; i++) free(u->s[i].toks);
    memset(u, 0, sizeof *u);
}

static int cmp_unlock(const void *a, const void *b) {
    const unlock_t *x = a, *y = b;
    return x->id < y->id ? -1 : x->id > y->id;
}

static size_t count_of(const uint8_t *t, size_t n, const char *s) {
    size_t k = strlen(s), c = 0;
    for (size_t i = 0; i + k <= n; i++) if (t[i] == s[0] && !memcmp(t + i, s, k)) c++;
    return c;
}

/* challenges._typed: the typed array object at v must be {"$content":"<content>"[,"$data":[..]]} */
static int typed_tokens(const uint8_t *t, size_t n, gj_span v, const char *content, gj_span **toks, size_t *nt, gj_span *data) {
    mem_t *m = NULL;
    size_t nm = 0;
    *toks = NULL;
    *nt = 0;
    data->s = data->e = 0;
    if (t[v.s] != '{' || membs(t, n, v.s, &m, &nm) < 0) return -1;
    int ok = 1, hc = 0;
    char want[32];
    snprintf(want, sizeof want, "\"%s\"", content);
    for (size_t i = 0; i < nm; i++) {
        if (key_is(t, m[i].k, "$content")) { hc = 1; if (!key_is(t, m[i].v, want)) ok = 0; }
        else if (!key_is(t, m[i].k, "$data")) ok = 0;
    }
    free(m);
    if (!ok || !hc) return -1;
    gj_span c;
    int te;
    if (value_tokens(t, n, v, toks, nt, &c, &te) < 0) return -1;
    if (!te) *data = c;
    return 0;
}

static int byte_tok(const uint8_t *t, gj_span s, int *out) {
    size_t len = s.e - s.s;
    if (len < 1 || len > 3) return 0;
    int v = 0;
    for (size_t i = s.s; i < s.e; i++) { if (t[i] < '0' || t[i] > '9') return 0; v = v * 10 + (t[i] - '0'); }
    *out = v;
    return 1;
}

/* weaponunlocks._lists over every section of the save; -1 unlock_layout */
static int read_unlocks(const gjsav_t *j, unlocks_t *u) {
    memset(u, 0, sizeof *u);
    char kid[24], kst[24];
    snprintf(kid, sizeof kid, "\"%s\"", K_UNLOCK_IDS);
    snprintf(kst, sizeof kst, "\"%s\"", K_UNLOCK_STATES);
    size_t cap = 0;
    for (uint32_t i = 0; i < j->n; i++) {
        const uint8_t *t = j->buf + j->off[i];
        size_t n = j->sz[i];
        size_t ci = count_of(t, n, kid), cs = count_of(t, n, kst);
        if (!ci && !cs) continue;
        if (ci != 1 || cs != 1 || u->nsec >= 8) { unlocks_free(u); return -1; }
        gj_span pay, vi, vs;
        if (sec_walk(t, n, j->hash[i], NULL, &pay) < 0 || t[pay.s] != '{' || member(t, n, pay.s, K_UNLOCK_IDS, &vi) != 0 ||
            member(t, n, pay.s, K_UNLOCK_STATES, &vs) != 0) { unlocks_free(u); return -1; }
        gj_span *ti = NULL, *ts = NULL, di, ds;
        size_t ni = 0, ns = 0;
        if (typed_tokens(t, n, vi, "int_array", &ti, &ni, &di) < 0 || typed_tokens(t, n, vs, "char_array", &ts, &ns, &ds) < 0 ||
            ni != ns) { free(ti); free(ts); unlocks_free(u); return -1; }
        int sec = u->nsec++;
        u->s[sec].sec = (int)i;
        u->s[sec].states = ds;
        u->s[sec].toks = ts;
        u->s[sec].ntok = ns;
        if (u->n + ni > cap) {
            cap = (u->n + ni) * 2 + 64;
            unlock_t *nv = realloc(u->v, sizeof(unlock_t) * cap);
            if (!nv) { free(ti); unlocks_free(u); return -1; }
            u->v = nv;
        }
        for (size_t k = 0; k < ni; k++) {
            long long x;
            int st;
            if (!is_int_tok(t, ti[k]) || gj_i64(t, ti[k], &x) < 0 || x < -0x80000000LL || x > 0xffffffffLL ||
                !byte_tok(t, ts[k], &st) || st > 255) { free(ti); unlocks_free(u); return -1; }
            u->v[u->n++] = (unlock_t){(uint32_t)x, sec, k, st};
        }
        free(ti);
    }
    if (u->n) qsort(u->v, u->n, sizeof(unlock_t), cmp_unlock);
    for (size_t k = 1; k < u->n; k++) if (u->v[k].id == u->v[k - 1].id) { unlocks_free(u); return -1; }
    return 0;
}

static unlock_t *unlock_find(const unlocks_t *u, uint32_t id) {
    unlock_t key = {id, 0, 0, 0};
    return u->n ? bsearch(&key, u->v, u->n, sizeof(unlock_t), cmp_unlock) : NULL;
}

typedef struct { uint32_t id; int sec; size_t pos; int old, neu; } unlock_todo_t;

/* weaponunlocks._plan: the states to raise (owned variants | 15, owned garments 0 -> 15) and lower (variants nobody
 * holds any more). -1 unlock_layout (nothing to do then, after_edit leaves the save as it is). */
static int unlock_plan(const gjsav_t *j, unlock_todo_t **todo, size_t *nt, size_t *n_var, size_t *n_gar, size_t *n_stale) {
    *todo = NULL;
    *nt = *n_var = *n_gar = *n_stale = 0;
    u32set_t have = {0};
    invs_t s;
    memset(&s, 0, sizeof s);
    const uint8_t *t;
    size_t n;
    int inv_ok = sec_text(j, SEC_INV, &t, &n, NULL) == 0 && read_invs(t, n, &s) == 0;
    if (inv_ok) {
        for (int who = 0; who < 2; who++) {
            view_t v;
            if (view_make(&s.inv[who], who, &v) < 0) continue;
            for (size_t r = 0; r < v.n; r++) {
                uint32_t x = v.rows[r].item;
                if (is_variant_kit(x) || is_garment(x)) set_push(&have, x);
            }
            view_free(&v);
        }
    }
    set_seal(&have);
    unlocks_t u;
    if (read_unlocks(j, &u) < 0) { set_free(&have); invs_free(&s); return have.n ? -1 : 0; }
    unlock_todo_t *td = malloc(sizeof(unlock_todo_t) * (have.n + u.n + 1));
    size_t k = 0;
    for (size_t i = 0; i < have.n; i++) {
        unlock_t *e = unlock_find(&u, have.v[i]);
        if (!e) continue;
        int var = is_variant_kit(have.v[i]);
        int neu = var ? (e->state | OWNED_STATE) : (e->state == 0 ? OWNED_STATE : e->state);
        if (neu != e->state) {
            td[k++] = (unlock_todo_t){e->id, e->sec, e->pos, e->state, neu};
            if (var) (*n_var)++; else (*n_gar)++;
        }
    }
    /* _stale: variants at 15 nobody holds a row of (any inventory) */
    int any = 0;
    for (size_t i = 0; i < u.n; i++)
        if (is_variant_kit(u.v[i].id) && u.v[i].id != G6_WD_GAME_UNHELD && !set_has(&have, u.v[i].id) &&
            (u.v[i].state & OWNED_STATE) == OWNED_STATE) any = 1;
    if (any && inv_ok) {
        u32set_t held = {0};
        if (held_all(&s, &held) == 0) {
            for (size_t i = 0; i < u.n; i++)
                if (is_variant_kit(u.v[i].id) && u.v[i].id != G6_WD_GAME_UNHELD && !set_has(&have, u.v[i].id) &&
                    (u.v[i].state & OWNED_STATE) == OWNED_STATE && !set_has(&held, u.v[i].id)) {
                    td[k++] = (unlock_todo_t){u.v[i].id, u.v[i].sec, u.v[i].pos, u.v[i].state, u.v[i].state & ~OWNED_STATE};
                    (*n_stale)++;
                }
        }
        set_free(&held);
    }
    unlocks_free(&u);
    set_free(&have);
    invs_free(&s);
    *todo = td;
    *nt = k;
    return 0;
}

/* weaponunlocks.after_edit: the save with those states written (each list's state tokens), checked; unchanged when
 * the unlock lists aren't as expected */
static int unlocks_after_edit(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    gjsav_begin_feature(j);                       /* weaponunlocks: Save(out) of the file items.apply built */
    unlock_todo_t *td = NULL;
    size_t nt, nv, ng, ns;
    if (unlock_plan(j, &td, &nt, &nv, &ng, &ns) < 0 || !nt) { free(td); return 0; }
    unlocks_t u;
    if (read_unlocks(j, &u) < 0) { free(td); return 0; }
    int rc = 0;
    for (int si = 0; si < u.nsec && !rc; si++) {
        gj_edits ed;
        gj_edits_init(&ed);
        int any = 0;
        for (size_t k = 0; k < nt; k++) {
            if (td[k].sec != si) continue;
            if (!u.s[si].states.e) { rc = fail(err, err_sz, "verify_failed"); break; }
            gj_span tok = u.s[si].toks[td[k].pos];
            int old;
            const uint8_t *t = j->buf + j->off[u.s[si].sec];
            if (!byte_tok(t, tok, &old) || old != td[k].old) { rc = fail(err, err_sz, "verify_failed"); break; }
            gj_edits_addf(&ed, tok.s, tok.e, "%d", td[k].neu);
            any = 1;
        }
        if (!rc && any) {
            int sec = u.s[si].sec;
            uint8_t *nt2 = NULL;
            size_t nl = 0;
            if (gj_edits_apply(&ed, j->buf + j->off[sec], j->sz[sec], &nt2, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
            else rc = gjsav_replace(j, (size_t)sec, nt2, nl, err, err_sz);
            free(nt2);
        }
        gj_edits_free(&ed);
    }
    unlocks_free(&u);
    if (!rc) {                                    /* read back: every state as planned, nothing left to raise */
        unlocks_t u2;
        if (read_unlocks(j, &u2) < 0) rc = fail(err, err_sz, "verify_failed");
        else {
            for (size_t k = 0; k < nt && !rc; k++) {
                unlock_t *e = unlock_find(&u2, td[k].id);
                if (!e || e->state != td[k].neu) rc = fail(err, err_sz, "verify_failed");
            }
            unlocks_free(&u2);
        }
        unlock_todo_t *t2 = NULL;
        size_t n2 = 0, a, b, c;
        if (!rc && (unlock_plan(j, &t2, &n2, &a, &b, &c) < 0 || n2)) rc = fail(err, err_sz, "verify_failed");
        free(t2);
    }
    if (!rc && log) {
        if (nv) gj_buf_printf(log, "items: Weapon variants made equippable: %zu\n", nv);
        if (ng) gj_buf_printf(log, "items: Owned garments shown in the wardrobe: %zu\n", ng);
        if (ns) gj_buf_printf(log, "items: Weapon variants no longer held, no longer marked owned: %zu\n", ns);
    }
    free(td);
    return rc;
}

/* ================================================================ adding catalogue items (items.apply, wardrobe kinds) */

typedef struct { int list; uint32_t item, slot; long long parent; } newrow_t;

typedef struct {
    int used;
    view_t v;
    newrow_t *rows;
    size_t n, cap;
    u32set_t worn, styles, new_items, held_slots;
    int styles_on;
    uint32_t *worn_left, *beard_left, *hair_left;
    size_t n_worn_left, n_beard_left, n_hair_left;
    size_t added, skipped_has, skipped_worn, skipped_barber;
} plan_t;

static void plan_free(plan_t *p) {
    view_free(&p->v);
    free(p->rows);
    set_free(&p->worn); set_free(&p->styles); set_free(&p->new_items); set_free(&p->held_slots);
    free(p->worn_left); free(p->beard_left); free(p->hair_left);
    memset(p, 0, sizeof *p);
}

static int push_u32(uint32_t **a, size_t *n, uint32_t x) {
    uint32_t *b = realloc(*a, sizeof(uint32_t) * (*n + 1));
    if (!b) return -1;
    *a = b;
    b[(*n)++] = x;
    return 0;
}

static int plan_has_row_at(const plan_t *p, uint32_t slot) {
    for (size_t i = 0; i < p->n; i++) if (p->rows[i].list == 1 && p->rows[i].slot == slot) return 1;
    return 0;
}

/* items._Plan.wear: 0 added, 1 skipped (has, worn_piece, barber_slot), -1 refused (err) */
static int plan_wear(plan_t *p, int who, uint32_t x, char *err, size_t err_sz) {
    uint32_t slot = 0, f = cat_flags(x, &slot);
    if (has_item(&p->v, x) || set_has(&p->new_items, x)) { p->skipped_has++; return 1; }
    if (CF_KIND(f) == K_CLOTHING && set_has(&p->worn, x)) {
        push_u32(&p->worn_left, &p->n_worn_left, x);
        p->skipped_worn++;
        return 1;
    }
    int beard = slot == BEARD_SLOTS[0] || slot == BEARD_SLOTS[1] || slot == BEARD_SLOTS[2];
    if (who == 1 && CF_LIST(f) == 1 && beard && (set_has(&p->held_slots, slot) || plan_has_row_at(p, slot))) {
        push_u32(&p->beard_left, &p->n_beard_left, x);
        p->skipped_barber++;
        return 1;
    }
    if (p->styles_on && CF_LIST(f) == 1 && (slot == G6_WD_HAIR_STYLE_SLOT || slot == G6_WD_HAIR_COLOUR_SLOT) &&
        (set_has(&p->held_slots, slot) || plan_has_row_at(p, slot) ||
         (slot == G6_WD_HAIR_STYLE_SLOT && p->styles.n && !set_has(&p->styles, x)))) {
        push_u32(&p->hair_left, &p->n_hair_left, x);
        p->skipped_barber++;
        return 1;
    }
    int phone = is_phone(f);
    if (phone ? !p->v.has_phone : !p->v.has_ward) return fail(err, err_sz, "items_layout");
    if (p->n == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 64;
        newrow_t *r = realloc(p->rows, sizeof(newrow_t) * p->cap);
        if (!r) return fail(err, err_sz, "out of memory");
        p->rows = r;
    }
    p->rows[p->n++] = (newrow_t){(int)CF_LIST(f), x, slot, phone ? p->v.phone : p->v.ward};
    set_push(&p->new_items, x);
    set_seal(&p->new_items);
    p->added++;
    return 0;
}

/* items._choice for the wardrobe kinds: -1 refused (err) */
static int check_entry(int who, uint32_t item, char *err, size_t err_sz) {
    uint32_t f = cat_flags(item, NULL);
    if (!f) return fail(err, err_sz, "not_offered: Item 0x%08X is not in the catalogue", item);
    if (!who_ok(f, who)) return fail(err, err_sz, "not_offered: Item 0x%08X can't be given to %s", item, NAME[who]);
    if (is_gear(f)) return fail(err, err_sz, "not_ported: weapons, kits and parts are added by the guns module");
    return 0;
}

/* the text outside the inventories in `edited` (bit per index) is byte for byte the same (items._outside_unchanged) */
static int outside_unchanged(const uint8_t *t, size_t n, const uint8_t *t2, size_t n2, unsigned edited) {
    invs_t a, b;
    gj_span s1, s2;
    if (sec_walk(t, n, SEC_INV, K_INVS, &s1) < 0 || sec_walk(t2, n2, SEC_INV, K_INVS, &s2) < 0) return 0;
    gj_span *e1 = NULL, *e2 = NULL;
    size_t c1 = 0, c2 = 0;
    int ok = elems(t, n, s1.s, &e1, &c1) == 0 && elems(t2, n2, s2.s, &e2, &c2) == 0 && c1 == c2 && c1;
    (void)a; (void)b;
    if (ok) ok = e1[0].s == e2[0].s && !memcmp(t, t2, e1[0].s) && n - e1[c1 - 1].e == n2 - e2[c2 - 1].e &&
                 !memcmp(t + e1[c1 - 1].e, t2 + e2[c2 - 1].e, n - e1[c1 - 1].e);
    for (size_t i = 0; ok && i < c1; i++) {
        if (!(i < 32 && (edited >> i) & 1) &&
            (e1[i].e - e1[i].s != e2[i].e - e2[i].s || memcmp(t + e1[i].s, t2 + e2[i].s, e1[i].e - e1[i].s))) ok = 0;
        if (ok && i + 1 < c1 && (e1[i + 1].s - e1[i].e != e2[i + 1].s - e2[i].e ||
                                 memcmp(t + e1[i].e, t2 + e2[i].e, e1[i + 1].s - e1[i].e))) ok = 0;
    }
    free(e1);
    free(e2);
    return ok;
}

static int same_col(const col_t *a, const col_t *b, size_t upto) {
    if (b->n < upto || a->n < upto) return 0;
    for (size_t i = 0; i < upto; i++) if (a->v[i] != b->v[i]) return 0;
    return 1;
}

/* items.apply for wardrobe entries (worn_guard: the Wardrobe's own adds). *wrote set when the save changed. */
static int items_apply_core(gjsav_t *j, const g6_wd_add_t *add, size_t n_add, int worn_guard, const char *label,
                            gj_buf *log, int *wrote, char *err, size_t err_sz) {
    if (wrote) *wrote = 0;
    if (wd_load(err, err_sz) < 0) return -1;
    /* _choice: each (who, item) once, in the order given */
    g6_wd_add_t *e = malloc(sizeof(g6_wd_add_t) * (n_add + 1));
    size_t ne = 0;
    for (size_t i = 0; i < n_add; i++) {
        if (add[i].who < 0 || add[i].who > 1) { free(e); return fail(err, err_sz, "bad_request"); }
        if (check_entry(add[i].who, add[i].item, err, err_sz) < 0) { free(e); return -1; }
        int dup = 0;
        for (size_t k = 0; k < ne && !dup; k++) dup = e[k].who == add[i].who && e[k].item == add[i].item;
        if (!dup) e[ne++] = add[i];
    }
    if (!ne) { free(e); return 0; }
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0) { free(e); return fail(err, err_sz, "items_layout"); }
    invs_t s;
    if (read_invs(t, n, &s) < 0) { free(e); return fail(err, err_sz, "items_layout"); }
    const uint8_t *lt = NULL;
    size_t ln = 0;
    int have_looks = sec_text(j, SEC_LOOKS, &lt, &ln, NULL) == 0;
    int hair_rows = 0;
    for (size_t i = 0; i < ne; i++) {
        uint32_t slot = 0, f = cat_flags(e[i].item, &slot);
        if (CF_LIST(f) == 1 && (slot == G6_WD_HAIR_STYLE_SLOT || slot == G6_WD_HAIR_COLOUR_SLOT)) hair_rows = 1;
    }
    plan_t P[2];
    memset(P, 0, sizeof P);
    int rc = 0;
    for (size_t i = 0; i < ne && !rc; i++) {
        int who = e[i].who;
        plan_t *p = &P[who];
        if (!p->used) {
            const char *why = state_make(t, n, &s.inv[who], who, &p->v);
            if (why) { rc = fail(err, err_sz, "%s", why); break; }
            p->used = 1;
            for (size_t r = 0; r < p->v.n; r++)
                if (p->v.rows[r].list == 1 && p->v.has_ward && p->v.rows[r].parent_guid == p->v.ward) set_push(&p->held_slots, p->v.rows[r].slot);
            set_seal(&p->held_slots);
            if (worn_guard && have_looks) active_kits(lt, ln, who, &p->worn, NULL);
            set_seal(&p->worn);
            if (worn_guard && hair_rows) {
                p->styles_on = 1;
                if (have_looks && look_styles(lt, ln, who, &p->styles) < 0) set_free(&p->styles);
                set_seal(&p->styles);
            }
        }
        if (plan_wear(p, who, e[i].item, err, err_sz) < 0) rc = -1;
    }
    free(e);
    /* the left-out lines (items._left_out_log) */
    gj_buf left;
    gj_buf_init(&left);
    for (int who = 0; who < 2 && !rc; who++) {
        plan_t *p = &P[who];
        if (p->n_worn_left) {
            gj_buf_printf(&left, "items: Clothes left out (%s), part of the outfit %s has on:", NAME[who], who ? "he" : "she");
            for (size_t k = 0; k < p->n_worn_left; k++) gj_buf_printf(&left, " %08x", p->worn_left[k]);
            gj_buf_putc(&left, '\n');
        }
        if (p->n_hair_left) {
            gj_buf_printf(&left, "items: Hair left out (%s), pick it in the Barber, which puts it on %s looks too:", NAME[who], who ? "his" : "her");
            for (size_t k = 0; k < p->n_hair_left; k++) gj_buf_printf(&left, " %08x", p->hair_left[k]);
            gj_buf_putc(&left, '\n');
        }
        if (p->n_beard_left) {
            gj_buf_printf(&left, "items: Facial hair left out (%s), he has one already, pick it in the Barber:", NAME[who]);
            for (size_t k = 0; k < p->n_beard_left; k++) gj_buf_printf(&left, " %08x", p->beard_left[k]);
            gj_buf_putc(&left, '\n');
        }
    }
    int any = P[0].n || P[1].n;
    console_t con;
    memset(&con, 0, sizeof con);
    uint8_t *nt = NULL;
    size_t nl = 0;
    long long *guids[2] = {NULL, NULL};
    long long *pidx[2] = {NULL, NULL};
    size_t n_newpar[2] = {0, 0};
    long long *newpar[2] = {NULL, NULL};
    if (!rc && any) {
        if (read_console(&s, &con) < 0) rc = fail(err, err_sz, "items_layout");
        for (int who = 0; who < 2 && !rc; who++) {   /* Lucia's GUIDs first, then Jason's */
            plan_t *p = &P[who];
            if (!p->n) continue;
            const inv_t *inv = &s.inv[who];
            if (item_over(inv->n_items, p->n, who)) {
                rc = fail(err, err_sz, "item_limit: %s: %zu in use, %zu to add, at most %zu", WHO[who], inv->n_items, p->n,
                          item_cap(inv->n_items, who));
                break;
            }
            guids[who] = malloc(sizeof(long long) * p->n);
            pidx[who] = malloc(sizeof(long long) * p->n);
            newpar[who] = malloc(sizeof(long long) * p->n);
            for (size_t r = 0; r < p->n && !rc; r++)
                if (next_guid(&con, &guids[who][r]) < 0) rc = fail(err, err_sz, "guid_overflow");
            for (size_t r = 0; r < p->n && !rc; r++) {          /* _layout: ParentGuids indices, new parents appended */
                long long pg = p->rows[r].parent, ix = -1;
                for (size_t q = 0; q < inv->n_parents; q++) if (inv->parents[q] == pg) { ix = (long long)q; break; }
                for (size_t q = 0; q < n_newpar[who] && ix < 0; q++) if (newpar[who][q] == pg) ix = (long long)(inv->n_parents + q);
                if (ix < 0) { ix = (long long)(inv->n_parents + n_newpar[who]); newpar[who][n_newpar[who]++] = pg; }
                pidx[who][r] = ix;
            }
        }
        gj_edits ed;
        gj_edits_init(&ed);
        for (int who = 0; who < 2 && !rc; who++) {           /* _edit: every column of the lists the rows go to */
            plan_t *p = &P[who];
            if (!p->n) continue;
            const inv_t *inv = &s.inv[who];
            size_t counts[5];
            for (int l = 0; l < 5; l++) counts[l] = col_find(&inv->lists[l], K_G)->n;
            gj_buf items;
            gj_buf_init(&items);
            gj_buf cols[5][7];
            int used_l[5] = {0};
            for (int l = 0; l < 5; l++) for (int c = 0; c < 7; c++) gj_buf_init(&cols[l][c]);
            for (size_t r = 0; r < p->n; r++) {
                int l = p->rows[r].list - 1;
                const char *sep = used_l[l] ? "," : "";
                gj_buf_printf(&cols[l][0], "%s%lld", sep, guids[who][r]);
                gj_buf_printf(&cols[l][1], "%s%lld", sep, pidx[who][r]);
                gj_buf_printf(&cols[l][2], "%s%u", sep, p->rows[r].item);
                gj_buf_printf(&cols[l][3], "%s%u", sep, p->rows[r].slot);
                gj_buf_printf(&cols[l][4], "%s1", sep);
                gj_buf_printf(&cols[l][5], "%sfalse", sep);
                gj_buf_printf(&cols[l][6], "%s0", sep);
                gj_buf_printf(&items, "%s%lld", r ? "," : "", ((long long)counts[l] << 4) | (l + 1));
                counts[l]++;
                used_l[l] = 1;
            }
            for (int l = 0; l < 5 && !rc; l++) {
                if (!used_l[l]) continue;
                const list_t *L = &inv->lists[l];
                int want = l == 3 ? 7 : 6;
                if (L->ncols != want) { rc = fail(err, err_sz, "items_layout"); break; }
                for (int c = 0; c < L->ncols && !rc; c++) {
                    int k = -1;
                    for (int q = 0; q < want; q++) if (!strcmp(L->cols[c].key, (l == 3 ? WARDROBE_COLUMNS : MAIN_COLUMNS)[q])) k = q;
                    if (k < 0) { rc = fail(err, err_sz, "items_layout"); break; }
                    const col_t *col = &L->cols[c];
                    gj_buf_putc(&cols[l][k], 0);
                    const char *tok = cols[l][k].data;
                    if (t[col->span.s] == '[') {
                        size_t close = col->span.e - 1;
                        gj_edits_addf(&ed, close, close, "%s%s", col->span.e - col->span.s > 2 ? "," : "", tok);
                    } else if (col->data.e) {
                        size_t close = col->data.e - 1;
                        gj_edits_addf(&ed, close, close, "%s%s", col->data.e - col->data.s > 2 ? "," : "", tok);
                    } else {
                        gj_edits_addf(&ed, col->span.e - 1, col->span.e - 1, ",\"$data\":[%s]", tok);
                    }
                }
            }
            gj_buf_putc(&items, 0);
            if (!rc) {
                gj_span is = inv->items_span, id = inv->items_data;
                if (id.e) gj_edits_addf(&ed, id.e - 1, id.e - 1, "%s%s", id.e - id.s > 2 ? "," : "", items.data);
                else gj_edits_addf(&ed, is.e - 1, is.e - 1, ",\"$data\":[%s]", items.data);
            }
            if (!rc && n_newpar[who]) {
                gj_buf pb;
                gj_buf_init(&pb);
                for (size_t q = 0; q < n_newpar[who]; q++) gj_buf_printf(&pb, "%s%lld", q ? "," : "", newpar[who][q]);
                gj_buf_putc(&pb, 0);
                gj_span ps = inv->parents_span, pd = inv->parents_data;
                if (pd.e) gj_edits_addf(&ed, pd.e - 1, pd.e - 1, "%s%s", pd.e - pd.s > 2 ? "," : "", pb.data);
                else gj_edits_addf(&ed, ps.e - 1, ps.e - 1, ",\"$data\":[%s]", pb.data);
                gj_buf_free(&pb);
            }
            gj_buf_free(&items);
            for (int l = 0; l < 5; l++) for (int c = 0; c < 7; c++) gj_buf_free(&cols[l][c]);
        }
        if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
        gj_edits_free(&ed);
    }
    /* _verify: the new inventory is the old one plus exactly the planned rows, Items entries and ParentGuids */
    if (!rc && any) {
        invs_t s2;
        unsigned edited = (P[0].n ? 1u : 0) | (P[1].n ? 2u : 0);
        if (read_invs(nt, nl, &s2) < 0 || s2.count != s.count || !outside_unchanged(t, n, nt, nl, edited)) rc = fail(err, err_sz, "verify_failed");
        for (int who = 0; who < 2 && !rc; who++) {
            plan_t *p = &P[who];
            if (!p->n) continue;
            const inv_t *a = &s.inv[who], *b = &s2.inv[who];
            view_t v2;
            if (view_make(b, who, &v2) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
            view_free(&v2);
            size_t addl[5] = {0};
            for (size_t r = 0; r < p->n; r++) addl[p->rows[r].list - 1]++;
            for (int l = 0; l < 5 && !rc; l++) {
                const list_t *La = &a->lists[l], *Lb = &b->lists[l];
                if (La->ncols != Lb->ncols) { rc = fail(err, err_sz, "verify_failed"); break; }
                for (int c = 0; c < La->ncols && !rc; c++) {
                    const col_t *ca = &La->cols[c], *cb = &Lb->cols[c];
                    if (strcmp(ca->key, cb->key) || cb->n != ca->n + addl[l] || !same_col(ca, cb, ca->n)) { rc = fail(err, err_sz, "verify_failed"); break; }
                    size_t q = ca->n;
                    for (size_t r = 0; r < p->n && !rc; r++) {
                        if (p->rows[r].list - 1 != l) continue;
                        long long want = 0;
                        if (!strcmp(ca->key, K_G)) want = guids[who][r];
                        else if (!strcmp(ca->key, K_P)) want = pidx[who][r];
                        else if (!strcmp(ca->key, K_I)) want = p->rows[r].item;
                        else if (!strcmp(ca->key, K_S)) want = p->rows[r].slot;
                        else if (!strcmp(ca->key, K_Q)) want = 1;
                        if (cb->v[q++] != want) rc = fail(err, err_sz, "verify_failed");
                    }
                }
            }
            if (!rc && (b->n_items != a->n_items + p->n || b->n_parents != a->n_parents + n_newpar[who] ||
                        b->n_history != a->n_history)) rc = fail(err, err_sz, "verify_failed");
            for (size_t q = 0; !rc && q < a->n_items; q++) if (a->items[q] != b->items[q]) rc = fail(err, err_sz, "verify_failed");
            for (size_t q = 0; !rc && q < a->n_parents; q++) if (a->parents[q] != b->parents[q]) rc = fail(err, err_sz, "verify_failed");
            for (size_t q = 0; !rc && q < n_newpar[who]; q++) if (b->parents[a->n_parents + q] != newpar[who][q]) rc = fail(err, err_sz, "verify_failed");
            for (size_t q = 0; !rc && q < a->n_history; q++) if (a->history[q] != b->history[q]) rc = fail(err, err_sz, "verify_failed");
        }
        invs_free(&s2);
    }
    if (!rc && any) {
        rc = sec_put(j, SEC_INV, nt, nl, err, err_sz);
        if (!rc && wrote) *wrote = 1;
        if (!rc && log)
            for (int who = 0; who < 2; who++)
                if (P[who].n)
                    gj_buf_printf(log, "items: %s (%s): %zu added, %zu already there, Items %zu -> %zu\n", label, NAME[who],
                                  P[who].added, P[who].skipped_has, s.inv[who].n_items, s.inv[who].n_items + P[who].n);
        if (!rc) rc = unlocks_after_edit(j, log, err, err_sz);
    }
    if (!rc && log && left.len) gj_buf_put(log, left.data, left.len);
    gj_buf_free(&left);
    for (int who = 0; who < 2; who++) { free(guids[who]); free(pidx[who]); free(newpar[who]); plan_free(&P[who]); }
    free(con.used);
    free(nt);
    invs_free(&s);
    return rc;
}

int g6_wd_items_apply(gjsav_t *j, const g6_wd_items_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c || !c->n) return 0;
    return items_apply_core(j, c->add, c->n, c->worn_guard, "Items added", log, NULL, err, err_sz);
}

/* ================================================================ PlayerSavedOutfits layout (outfits._layout) */

#define N_SLOTS 31
typedef struct {
    gj_span entry[2];          /* by character (0 Lucia, 1 Jason) */
    gj_span rec[2][N_SLOTS];   /* the records, in the save's slot order */
    uint32_t active[2];        /* ActiveOutfitSlot */
    int active_ok[2];
} lay_t;

static uint32_t slot_at(int i) { return row_of(T_SLOTS, (uint32_t)i)[0]; }
static int slot_is_outfit(uint32_t slot) {
    for (uint32_t q = 0; q < WD.t[T_SLOTS].n; q++) if (row_of(T_SLOTS, q)[0] == slot) return (int)row_of(T_SLOTS, q)[1];
    return 0;
}
static int slot_index(uint32_t slot) {
    for (int q = 0; q < N_SLOTS; q++) if (slot_at(q) == slot) return q;
    return -1;
}
/* its number among the 11 outfit slots in the save's order (1..11), 0 for a game slot */
static int outfit_number(uint32_t slot) {
    int k = 0;
    for (int q = 0; q < N_SLOTS; q++) {
        if (!row_of(T_SLOTS, (uint32_t)q)[1]) continue;
        k++;
        if (slot_at(q) == slot) return k;
    }
    return 0;
}

static int lay_bad(char *detail, size_t dsz, const char *fmt, ...) {
    if (detail && dsz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(detail, dsz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* every check of outfits._layout; -1 outfits_layout with detail */
static int outfits_layout(const uint8_t *t, size_t n, lay_t *L, char *detail, size_t dsz) {
    memset(L, 0, sizeof *L);
    gj_span s;
    if (sec_walk(t, n, SEC_LOOKS, K_PLAYERS, &s) < 0)
        return lay_bad(detail, dsz, "PlayerSavedOutfits ($0x32fe6867) is not in the PlayerAppearance section");
    gj_span *es = NULL;
    size_t ne = 0;
    if (elems(t, n, s.s, &es, &ne) < 0) return lay_bad(detail, dsz, "the section could not be read");
    if (ne != 2) { free(es); return lay_bad(detail, dsz, "PlayerSavedOutfits holds %zu character entries, expected 2", ne); }
    int rc = 0;
    for (int k = 0; k < 2 && !rc; k++) {            /* the entries' order: Jason, Lucia */
        int who = k == 0 ? 1 : 0;
        mem_t *m = NULL;
        size_t nm = 0;
        if (membs(t, n, es[k].s, &m, &nm) < 0) { rc = lay_bad(detail, dsz, "the section could not be read"); break; }
        int keys_ok = nm == 11;
        for (size_t q = 0; q < nm && keys_ok; q++) keys_ok = key_is(t, m[q].k, ENTRY_KEYS[q]);
        if (!keys_ok) { free(m); rc = lay_bad(detail, dsz, "%s: the entry's keys are not the 11 expected", WHO[who]); break; }
        char want[16];
        snprintf(want, sizeof want, "\"0x%08x\"", OUTFIT_KEY[who]);
        if (!key_is(t, m[0].v, want)) { free(m); rc = lay_bad(detail, dsz, "%s: the entries are not in the order Jason, Lucia", WHO[who]); break; }
        L->entry[who] = es[k];
        gj_span act = m[2].v, recs = m[1].v;
        mem_t *am = NULL;
        size_t na = 0;
        L->active_ok[who] = t[act.s] == '{' && membs(t, n, act.s, &am, &na) == 0 && na >= 1;
        if (L->active_ok[who]) {
            gj_span d = {0, 0};
            for (size_t q = 0; q < na; q++) if (key_is(t, am[q].k, "$data")) d = am[q].v;
            L->active_ok[who] = d.e && d.e - d.s >= 4 && t[d.s] == '"' && t[d.s + 1] == '0' && t[d.s + 2] == 'x' &&
                                hexval(t + d.s + 3, d.e - d.s - 4, &L->active[who]) == 0;
        }
        free(am);
        free(m);
        gj_span *rs = NULL;
        size_t nr = 0;
        if (elems(t, n, recs.s, &rs, &nr) < 0) { rc = lay_bad(detail, dsz, "the section could not be read"); break; }
        if (nr != N_SLOTS) { free(rs); rc = lay_bad(detail, dsz, "%s: %zu saved-outfit slots, expected 31", WHO[who], nr); break; }
        for (int q = 0; q < N_SLOTS && !rc; q++) {
            rec_t r;
            uint32_t slot = slot_at(q);
            int outfit = row_of(T_SLOTS, (uint32_t)q)[1];
            if (!record_match(t, rs[q], &r)) {
                rc = outfit ? lay_bad(detail, dsz, "%s: outfit slot %d (%08x) is not a record of the expected shape", WHO[who], outfit_number(slot), slot)
                            : lay_bad(detail, dsz, "%s: game slot %08x is not a record of the expected shape", WHO[who], slot);
                break;
            }
            if (r.slot != slot) { rc = lay_bad(detail, dsz, "%s: slot %08x is where slot %08x was expected", WHO[who], r.slot, slot); break; }
            if (!outfit && r.label) { rc = lay_bad(detail, dsz, "%s: game slot %08x is named", WHO[who], slot); break; }
            if (!outfit && !r.nk && !r.label && !r.flag_zero) { rc = lay_bad(detail, dsz, "%s: game slot %08x is empty but its flag is set", WHO[who], slot); break; }
            L->rec[who][q] = rs[q];
        }
        free(rs);
    }
    free(es);
    return rc;
}

static int rec_eq(const uint8_t *t, gj_span a, const uint8_t *b, size_t bl) {
    return a.e - a.s == bl && !memcmp(t + a.s, b, bl);
}

static void empty_text(gj_buf *b, uint32_t slot) { record_text(b, slot, NULL, NULL, 0, 0, 0); }

static int rec_is_empty(const uint8_t *t, gj_span r, uint32_t slot) {
    gj_buf b;
    gj_buf_init(&b);
    empty_text(&b, slot);
    int eq = rec_eq(t, r, (const uint8_t *)b.data, b.len);
    gj_buf_free(&b);
    return eq;
}

/* outfits._leftover / _vacant / _unknown */
static int rec_leftover(const uint8_t *t, gj_span r) {
    rec_t x;
    return record_match(t, r, &x) && !x.nk && x.label != 0 && x.label != G6_WD_OUTFIT_LABEL;
}
static int rec_vacant(const uint8_t *t, gj_span r, uint32_t slot) { return rec_is_empty(t, r, slot) || rec_leftover(t, r); }
static int rec_unknown(const uint8_t *t, gj_span r) {
    rec_t x;
    if (!record_match(t, r, &x) || x.label) return 0;
    return x.nk || !x.flag_zero;
}

/* ================================================================ saved outfits (outfits.py) */

#define KEY_LEN 20
static int outfit_who(uint32_t oi) { return (int)row_of(T_OUTFITS, oi)[0]; }
static int outfit_story(uint32_t oi) { return (int)row_of(T_OUTFITS, oi)[4]; }

static int outfit_by_id(const uint8_t *s, size_t len) {
    for (uint32_t i = 0; i < WD.t[T_OUTFITS].n; i++) {
        size_t l;
        const char *id = outfit_id(i, &l);
        if (l == len && !memcmp(id, s, len)) return (int)i;
    }
    return -1;
}

static int outfit_has_oo(uint32_t oi) { return row_of(T_OUTFITS, oi)[11] != 0; }

static int oo_piece(uint32_t oi, uint32_t g) {
    const uint32_t *o = row_of(T_OUTFITS, oi);
    for (uint32_t k = 0; k < o[11]; k++) if (row_of(T_OO, o[10] + k)[0] == g) return 1;
    return 0;
}

/* outfits.outfit_text: the bundled record with the key of `slot`, without the pieces left out (drop_all: every
 * OWNED_ONLY piece; else those `have` lacks) */
static void outfit_text(gj_buf *b, uint32_t oi, uint32_t slot, int drop_mode, u32set_t *have) {
    const uint32_t *o = row_of(T_OUTFITS, oi);
    uint32_t *g = malloc(sizeof(uint32_t) * (o[7] + 1)), *st = malloc(sizeof(uint32_t) * (o[7] + 1));
    size_t k = 0;
    for (uint32_t q = 0; q < o[7]; q++) {
        const uint32_t *kt = row_of(T_KITS, o[6] + q);
        if (drop_mode && oo_piece(oi, kt[0]) && (drop_mode == 1 || !have || !set_has(have, kt[0]))) continue;
        g[k] = kt[0];
        st[k] = kt[1];
        k++;
    }
    record_text(b, slot, g, st, k, o[2], o[3]);
    free(g);
    free(st);
}

/* whether a record's body (after its key) is one of the outfit's bodies (_bodies: bundled, and without its
 * OWNED_ONLY pieces) */
static int outfit_body_is(uint32_t oi, const uint8_t *body, size_t blen) {
    for (int mode = 0; mode < 2; mode++) {
        if (mode && !outfit_has_oo(oi)) break;
        gj_buf b;
        gj_buf_init(&b);
        outfit_text(&b, oi, 0, mode, NULL);
        int eq = b.len - KEY_LEN == blen && !memcmp(b.data + KEY_LEN, body, blen);
        gj_buf_free(&b);
        if (eq) return 1;
    }
    return 0;
}

/* outfits._catalog: catalogue clothing the Wardrobe adds to this character (not gear, not the owner-only armour) */
static int outfit_catalog(uint32_t g, int who) {
    uint32_t f = cat_flags(g, NULL);
    return f && !(f & CF_OWNER_ONLY) && who_ok(f, who) && !is_gear(f);
}

static int g6_wd_have(const gjsav_t *j, int who, u32set_t *have) {
    const uint8_t *t;
    size_t n;
    invs_t s;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0 || read_invs(t, n, &s) < 0) return -1;
    view_t v;
    const char *why = state_make(t, n, &s.inv[who], who, &v);
    if (!why) {
        for (size_t r = 0; r < v.n; r++) set_push(have, v.rows[r].item);
        set_seal(have);
        view_free(&v);
    }
    invs_free(&s);
    return why ? -1 : 0;
}

typedef struct { uint8_t *b; size_t n; } bytes_t;

/* outfits._plan for one character */
typedef struct {
    gj_buf target[N_SLOTS];    /* the record each slot should hold */
    int has_target[N_SLOTS];
    int state_of_add[512];     /* per add: 1 add, 2 has, 3 slot_in_use */
    uint32_t where[512];
} oplan_t;

static void oplan_free(oplan_t *p) { for (int i = 0; i < N_SLOTS; i++) gj_buf_free(&p->target[i]); }

static int outfit_plan(const uint8_t *t, const gj_span *rec, const int *adds, size_t n_add, const uint32_t *clears, size_t n_clear,
                       const g6_wd_outfit_pick_t *pk, int have_mode, u32set_t *have, oplan_t *P) {
    memset(P, 0, sizeof *P);
    int cleared[N_SLOTS] = {0}, vacant[N_SLOTS] = {0}, freeslot[N_SLOTS] = {0}, chosen[N_SLOTS] = {0};
    for (size_t c = 0; c < n_clear; c++) {
        int q = slot_index(clears[c]);
        cleared[q] = 1;
        gj_buf_init(&P->target[q]);
        empty_text(&P->target[q], clears[c]);
        P->has_target[q] = 1;
    }
    int n_vacant = 0, n_outfit = 0;
    for (int q = 0; q < N_SLOTS; q++) {
        if (!row_of(T_SLOTS, (uint32_t)q)[1]) continue;
        n_outfit++;
        uint32_t slot = slot_at(q);
        if (cleared[q] || rec_vacant(t, rec[q], slot)) { vacant[q] = 1; n_vacant++; }
        if (vacant[q] && slot != G6_WD_HIDDEN && !rec_unknown(t, rec[q])) freeslot[q] = 1;
    }
    for (size_t k = 0; k < pk->n_place; k++) chosen[slot_index(pk->place_slot[k])] = 1;
    /* held: the bodies of the records that stay */
    int held[N_SLOTS] = {0};
    for (int q = 0; q < N_SLOTS; q++)
        if (row_of(T_SLOTS, (uint32_t)q)[1] && !cleared[q] && !rec_vacant(t, rec[q], slot_at(q))) held[q] = 1;
    int filled = n_outfit - n_vacant;
    gj_buf newbody[N_SLOTS];
    int has_new[N_SLOTS] = {0};
    for (int round = 0; round < 2; round++) {
        for (size_t a = 0; a < n_add; a++) {
            int oi = adds[a];
            int pi = -1;
            for (size_t k = 0; k < pk->n_place; k++) if (pk->place_id[k] == oi) pi = (int)k;
            if ((round == 0) != (pi >= 0)) continue;
            int in_held = 0;
            for (int q = 0; q < N_SLOTS && !in_held; q++) {
                if (held[q]) in_held = outfit_body_is((uint32_t)oi, t + rec[q].s + KEY_LEN, rec[q].e - rec[q].s - KEY_LEN);
                else if (has_new[q]) in_held = outfit_body_is((uint32_t)oi, (const uint8_t *)newbody[q].data + KEY_LEN, newbody[q].len - KEY_LEN);
            }
            int put = -1;
            if (in_held) P->state_of_add[a] = 2;
            else if (round == 0) {
                int q = slot_index(pk->place_slot[pi]);
                int replace = !rec_vacant(t, rec[q], slot_at(q));
                if (freeslot[q] && (replace || filled < (int)G6_WD_LIMIT)) put = q;
                else P->state_of_add[a] = 3;
            } else {
                int q0 = -1;
                for (int q = 0; q < N_SLOTS && q0 < 0; q++) if (freeslot[q] && !chosen[q]) q0 = q;
                if (q0 >= 0 && filled < (int)G6_WD_LIMIT) put = q0;
                else P->state_of_add[a] = 3;
            }
            if (put >= 0) {
                freeslot[put] = 0;
                filled++;
                gj_buf_free(&P->target[put]);
                gj_buf_init(&P->target[put]);
                outfit_text(&P->target[put], (uint32_t)oi, slot_at(put), have_mode, have);
                P->has_target[put] = 1;
                gj_buf_init(&newbody[put]);
                gj_buf_put(&newbody[put], P->target[put].data, P->target[put].len);
                has_new[put] = 1;
                P->state_of_add[a] = 1;
                P->where[a] = slot_at(put);
            }
        }
    }
    for (int q = 0; q < N_SLOTS; q++) if (has_new[q]) gj_buf_free(&newbody[q]);
    return 0;
}

static int parse_slot_key(const uint8_t *t, gj_span v, uint32_t *out, char *err, size_t err_sz) {
    char buf[32];
    if (!gj_tok_is_string(t, v) || gj_tok_str(t, v, buf, sizeof buf) < 0) return fail(err, err_sz, "bad_request");
    const char *p = buf;
    while (*p == ' ') p++;
    if ((p[0] == '0') && (p[1] == 'x' || p[1] == 'X')) p += 2;
    size_t l = strlen(p);
    while (l && p[l - 1] == ' ') l--;
    uint32_t x;
    if (!l || l > 8 || hexval((const uint8_t *)p, l, &x) < 0) return fail(err, err_sz, "bad_request");
    if (!slot_is_outfit(x)) return fail(err, err_sz, "not_offered");
    *out = x;
    return 0;
}

static int cmp_outfit_order(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

int g6_wd_outfits_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_outfits_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) return fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < nm; i++)
        if (!key_is(t, m[i].k, "lucia") && !key_is(t, m[i].k, "jason")) { free(m); return fail(err, err_sz, "bad_request"); }
    int rc = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        gj_span spec = {0, 0};
        for (size_t i = 0; i < nm; i++) if (key_is(t, m[i].k, WHO[who])) spec = m[i].v;
        if (!spec.e || gj_tok_raw_eq(t, spec, "null")) continue;
        g6_wd_outfit_pick_t *pk = &out->who[who];
        gj_span add = {0, 0}, clear = {0, 0}, place = {0, 0};
        if (t[spec.s] == '{') {
            mem_t *sm = NULL;
            size_t ns = 0;
            if (membs(t, n, spec.s, &sm, &ns) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            for (size_t q = 0; q < ns && !rc; q++) {
                if (key_is(t, sm[q].k, "add")) add = sm[q].v;
                else if (key_is(t, sm[q].k, "clear")) clear = sm[q].v;
                else if (key_is(t, sm[q].k, "place")) place = sm[q].v;
                else rc = fail(err, err_sz, "bad_request");
            }
            free(sm);
            if (rc) break;
        } else add = spec;
        pk->add = malloc(sizeof(int) * (WD.t[T_OUTFITS].n + 1));
        if (add.e && !gj_tok_raw_eq(t, add, "null")) {
            if (gj_tok_streq(t, add, "all")) {
                for (uint32_t i = 0; i < WD.t[T_OUTFITS].n; i++)
                    if (outfit_who(i) == who && !outfit_story(i)) pk->add[pk->n_add++] = (int)i;
            } else {
                gj_span *el = NULL;
                size_t ne = 0;
                if (t[add.s] != '[' || elems(t, n, add.s, &el, &ne) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
                for (size_t q = 0; q < ne && !rc; q++) {
                    char id[64];
                    if (!gj_tok_is_string(t, el[q]) || gj_tok_str(t, el[q], id, sizeof id) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
                }
                for (size_t q = 0; q < ne && !rc; q++) {
                    char id[64];
                    gj_tok_str(t, el[q], id, sizeof id);
                    if (!strcmp(id, "l-ca6379ea") && who == 0) continue;           /* outfits.RETIRED */
                    int oi = outfit_by_id((const uint8_t *)id, strlen(id));
                    if (oi < 0 || outfit_who((uint32_t)oi) != who) { rc = fail(err, err_sz, "not_offered: Saved outfit %s can't be given to %s", id, NAME[who]); break; }
                    int dup = 0;
                    for (size_t z = 0; z < pk->n_add; z++) dup |= pk->add[z] == oi;
                    if (!dup) pk->add[pk->n_add++] = oi;
                }
                free(el);
                if (rc) break;
                qsort(pk->add, pk->n_add, sizeof(int), cmp_outfit_order);   /* outfitdata's order */
            }
        }
        if (clear.e && !gj_tok_raw_eq(t, clear, "null")) {
            gj_span *el = NULL;
            size_t ne = 0;
            if (t[clear.s] != '[' || elems(t, n, clear.s, &el, &ne) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            uint32_t got[64];
            size_t ng = 0;
            for (size_t q = 0; q < ne && !rc && ng < 64; q++) if (parse_slot_key(t, el[q], &got[ng], err, err_sz) < 0) rc = -1; else ng++;
            free(el);
            if (rc) break;
            for (int q = 0; q < N_SLOTS; q++)             /* sorted by the save's order, each once */
                for (size_t z = 0; z < ng; z++) if (got[z] == slot_at(q)) { pk->clear[pk->n_clear++] = got[z]; break; }
        }
        if (place.e && !gj_tok_raw_eq(t, place, "null")) {
            mem_t *pm = NULL;
            size_t np = 0;
            if (t[place.s] != '{' || membs(t, n, place.s, &pm, &np) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            int ids[64];
            uint32_t sls[64];
            size_t k = 0;
            for (size_t q = 0; q < np && !rc; q++) {       /* every slot key first */
                char id[64];
                size_t kl = pm[q].k.e - pm[q].k.s;
                if (kl >= sizeof id || k >= 64) { rc = fail(err, err_sz, "bad_request"); break; }
                memcpy(id, t + pm[q].k.s, kl);
                id[kl] = 0;
                if (!strcmp(id, "l-ca6379ea")) continue;                     /* RETIRED (any character) */
                if (parse_slot_key(t, pm[q].v, &sls[k], err, err_sz) < 0) { rc = -1; break; }
                ids[k++] = outfit_by_id((const uint8_t *)id, strlen(id));
            }
            free(pm);
            for (size_t q = 0; q < k && !rc; q++)
                if (sls[q] == G6_WD_HIDDEN) rc = fail(err, err_sz, "not_offered: a saved outfit can't go in outfit slot 0x%08x, which the game's wardrobe doesn't list", sls[q]);
            for (size_t q = 0; q < k && !rc; q++) {
                int in_add = 0;
                for (size_t z = 0; z < pk->n_add; z++) in_add |= pk->add[z] == ids[q];
                for (size_t z = 0; z < q; z++) if (sls[z] == sls[q]) in_add = 0;
                if (ids[q] < 0 || !in_add || pk->n_place >= 11) { rc = fail(err, err_sz, "bad_request"); break; }
                pk->place_id[pk->n_place] = ids[q];
                pk->place_slot[pk->n_place] = sls[q];
                pk->n_place++;
            }
            if (rc) break;
        }
        pk->given = pk->n_add || pk->n_clear;
    }
    free(m);
    if (rc) g6_wd_outfits_free(out);
    return rc;
}

void g6_wd_outfits_free(g6_wd_outfits_t *c) {
    for (int w = 0; w < 2; w++) free(c->who[w].add);
    memset(c, 0, sizeof *c);
}

/* outfits._verify: the section is the old one with exactly the planned records replaced, laid out as before */
static int splice_records(const uint8_t *t, size_t n, const lay_t *L, gj_buf w[2][N_SLOTS], const int has[2][N_SLOTS],
                          uint8_t **nt, size_t *nl, char *err, size_t err_sz) {
    gj_edits ed;
    gj_edits_init(&ed);
    for (int who = 0; who < 2; who++)
        for (int q = 0; q < N_SLOTS; q++)
            if (has[who][q]) gj_edits_add(&ed, L->rec[who][q].s, L->rec[who][q].e, w[who][q].data, w[who][q].len);
    int rc = gj_edits_apply(&ed, t, n, nt, nl) < 0 ? fail(err, err_sz, "verify_failed") : 0;
    gj_edits_free(&ed);
    if (rc) return rc;
    lay_t L2;
    char d[160];
    if (outfits_layout(*nt, *nl, &L2, d, sizeof d) < 0) { free(*nt); *nt = NULL; return fail(err, err_sz, "verify_failed"); }
    for (int who = 0; who < 2; who++)
        for (int q = 0; q < N_SLOTS; q++) {
            gj_span a = L->rec[who][q], b = L2.rec[who][q];
            int ok = has[who][q] ? rec_eq(*nt, b, (const uint8_t *)w[who][q].data, w[who][q].len)
                                 : (a.e - a.s == b.e - b.s && !memcmp(t + a.s, *nt + b.s, a.e - a.s));
            if (!ok) { free(*nt); *nt = NULL; return fail(err, err_sz, "verify_failed"); }
        }
    /* everything outside the records byte for byte: the text before the first and after the last changed record */
    return 0;
}

int g6_wd_outfits_apply(gjsav_t *j, const g6_wd_outfits_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (wd_load(err, err_sz) < 0) return -1;
    if (!c->who[0].given && !c->who[1].given) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t0;
    size_t n0;
    lay_t L;
    char detail[200];
    if (sec_text(j, SEC_LOOKS, &t0, &n0, NULL) < 0) return fail(err, err_sz, "outfits_layout: the PlayerAppearance section (9653b39d) is missing from this save");
    if (outfits_layout(t0, n0, &L, detail, sizeof detail) < 0) return fail(err, err_sz, "outfits_layout: %s", detail);
    uint8_t *t0c = malloc(n0 + 1);            /* the section as found (the item adds below rebuild the file) */
    if (!t0c) return fail(err, err_sz, "out of memory");
    memcpy(t0c, t0, n0);
    t0 = t0c;
    uint32_t clears[2][11];
    size_t n_clear[2] = {0, 0};
    int kept[2] = {0, 0};
    for (int who = 0; who < 2; who++) {                     /* THE OUTFIT BEING WORN: never cleared or replaced */
        for (size_t k = 0; k < c->who[who].n_clear; k++) {
            if (L.active_ok[who] && c->who[who].clear[k] == L.active[who]) { kept[who] = 1; continue; }
            clears[who][n_clear[who]++] = c->who[who].clear[k];
        }
    }
    gj_buf writes[2][N_SLOTS];
    int has_w[2][N_SLOTS];
    memset(has_w, 0, sizeof has_w);
    int added_slot[2][512];
    uint32_t added_where[2][512];
    size_t n_added[2] = {0, 0};
    int any = 0, rc = 0;
    u32set_t have[2] = {{0}, {0}};
    int have_ok[2] = {0, 0};
    for (int who = 0; who < 2 && !rc; who++) {
        const g6_wd_outfit_pick_t *pk = &c->who[who];
        if (!pk->n_add && !n_clear[who]) continue;
        int need_have = 0;
        for (size_t a = 0; a < pk->n_add; a++) need_have |= outfit_has_oo((uint32_t)pk->add[a]);
        if (need_have) have_ok[who] = g6_wd_have(j, who, &have[who]) == 0;
        oplan_t P;
        outfit_plan(t0, L.rec[who], pk->add, pk->n_add > 512 ? 512 : pk->n_add, clears[who], n_clear[who], pk,
                    need_have ? 2 : 1, have_ok[who] ? &have[who] : NULL, &P);
        for (int q = 0; q < N_SLOTS; q++) {
            if (!P.has_target[q]) continue;
            if (!rec_eq(t0, L.rec[who][q], (const uint8_t *)P.target[q].data, P.target[q].len)) {
                gj_buf_init(&writes[who][q]);
                gj_buf_put(&writes[who][q], P.target[q].data, P.target[q].len);
                has_w[who][q] = 1;
                any = 1;
            }
        }
        for (size_t a = 0; a < pk->n_add && a < 512; a++)
            if (P.state_of_add[a] == 1 && has_w[who][slot_index(P.where[a])]) {
                added_slot[who][n_added[who]] = pk->add[a];
                added_where[who][n_added[who]] = P.where[a];
                n_added[who]++;
            }
        oplan_free(&P);
    }
    if (!any || rc) {
        for (int w = 0; w < 2; w++) set_free(&have[w]);
        for (int w = 0; w < 2; w++) for (int q = 0; q < N_SLOTS; q++) if (has_w[w][q]) gj_buf_free(&writes[w][q]);
        free(t0c);
        return rc;
    }
    /* 1. the garments the Wardrobe can add for the outfits being written */
    g6_wd_add_t *need = NULL;
    size_t n_need = 0, lacking[2] = {0, 0};
    const uint8_t *it;
    size_t in;
    invs_t s;
    memset(&s, 0, sizeof s);
    int inv_read = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        uint32_t gs[1024];
        size_t ng = 0;
        for (size_t a = 0; a < n_added[who]; a++) {
            const uint32_t *o = row_of(T_OUTFITS, (uint32_t)added_slot[who][a]);
            for (uint32_t k = 0; k < o[7]; k++) {
                uint32_t g = row_of(T_KITS, o[6] + k)[0];
                int dup = 0;
                for (size_t z = 0; z < ng; z++) dup |= gs[z] == g;
                if (!dup && outfit_catalog(g, who) && ng < 1024) gs[ng++] = g;
            }
        }
        if (!ng) continue;
        if (!inv_read) {
            if (sec_text(j, SEC_INV, &it, &in, NULL) < 0 || read_invs(it, in, &s) < 0) { rc = fail(err, err_sz, "items_layout"); break; }
            inv_read = 1;
        }
        view_t v;
        const char *why = state_make(it, in, &s.inv[who], who, &v);
        if (why) { rc = fail(err, err_sz, "%s", why); break; }
        for (size_t z = 0; z < ng; z++)
            if (!has_item(&v, gs[z])) {
                need = realloc(need, sizeof(g6_wd_add_t) * (n_need + 1));
                need[n_need++] = (g6_wd_add_t){who, gs[z]};
                lacking[who]++;
            }
        view_free(&v);
    }
    invs_free(&s);
    if (!rc && n_need) rc = items_apply_core(j, need, n_need, 0, "Items added for saved outfits", log, NULL, err, err_sz);
    free(need);
    /* 2. the records, then re-read and compared */
    if (!rc) {
        gjsav_begin_feature(j);
        const uint8_t *t;
        size_t n;
        uint8_t *nt = NULL;
        size_t nl = 0;
        if (sec_text(j, SEC_LOOKS, &t, &n, NULL) < 0 || n != n0 || memcmp(t, t0c, n)) rc = fail(err, err_sz, "verify_failed");
        if (!rc && (rc = splice_records(t, n, &L, writes, has_w, &nt, &nl, err, err_sz)) == 0)
            rc = sec_put(j, SEC_LOOKS, nt, nl, err, err_sz);
        free(nt);
    }
    if (!rc && log) {
        for (int who = 0; who < 2; who++) {
            size_t cl = 0;
            for (int q = 0; q < N_SLOTS; q++) if (has_w[who][q] && rec_is_empty((const uint8_t *)writes[who][q].data, (gj_span){0, writes[who][q].len}, slot_at(q))) cl++;
            if (cl) gj_buf_printf(log, "outfits: Saved outfit slots cleared (%s): %zu\n", NAME[who], cl);
            if (n_added[who]) {
                gj_buf_printf(log, "outfits: Saved outfits added (%s): %zu, garments added %zu:", NAME[who], n_added[who], lacking[who]);
                for (size_t a = 0; a < n_added[who]; a++) {
                    size_t l;
                    const char *id = outfit_id((uint32_t)added_slot[who][a], &l);
                    gj_buf_printf(log, " %.*s@%08x", (int)l, id, added_where[who][a]);
                }
                gj_buf_putc(log, '\n');
            }
            if (kept[who]) gj_buf_printf(log, "outfits: Outfit slot %08x kept: it is the outfit %s is wearing\n", L.active[who], NAME[who]);
        }
    }
    for (int w = 0; w < 2; w++) set_free(&have[w]);
    for (int w = 0; w < 2; w++) for (int q = 0; q < N_SLOTS; q++) if (has_w[w][q]) gj_buf_free(&writes[w][q]);
    free(t0c);
    return rc;
}

/* ================================================================ request parsing (items, clothingAll) */

static int who_of(const uint8_t *t, gj_span v) {
    if (gj_tok_streq(t, v, "lucia")) return 0;
    if (gj_tok_streq(t, v, "jason")) return 1;
    return -1;
}

/* items._hex: 8 hex digits, with or without 0x */
static int item_hex(const uint8_t *t, gj_span v, uint32_t *out) {
    char buf[16];
    if (!gj_tok_is_string(t, v) || gj_tok_str(t, v, buf, sizeof buf) < 0) return -1;
    const char *p = buf;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    if (strlen(p) != 8) return -1;
    return hexval((const uint8_t *)p, 8, out);
}

static int add_push(g6_wd_items_t *c, int who, uint32_t item) {
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 256;
        g6_wd_add_t *a = realloc(c->add, sizeof(g6_wd_add_t) * c->cap);
        if (!a) return -1;
        c->add = a;
    }
    c->add[c->n++] = (g6_wd_add_t){who, item};
    return 0;
}

int g6_wd_items_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_items_t *out, char *err, size_t err_sz) {
    if (!out->add) memset(out, 0, sizeof *out);
    out->worn_guard = 1;
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) return fail(err, err_sz, "bad_request");
    gj_span add = {0, 0};
    int rc = 0;
    for (size_t i = 0; i < nm; i++) {
        if (key_is(t, m[i].k, "add")) add = m[i].v;
        else rc = fail(err, err_sz, "bad_request");
    }
    free(m);
    if (rc || !add.e || gj_tok_raw_eq(t, add, "null")) return rc;
    gj_span *el = NULL;
    size_t ne = 0;
    if (t[add.s] != '[' || elems(t, n, add.s, &el, &ne) < 0) return fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < ne && !rc; i++) {
        mem_t *em = NULL;
        size_t nem = 0;
        if (t[el[i].s] != '{' || membs(t, n, el[i].s, &em, &nem) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
        int who = -1, has_item = 0, gun = 0;
        uint32_t item = 0;
        for (size_t q = 0; q < nem && !rc; q++) {
            if (key_is(t, em[q].k, "owner")) who = who_of(t, em[q].v);
            else if (key_is(t, em[q].k, "item")) { has_item = 1; if (item_hex(t, em[q].v, &item) < 0) has_item = -1; }
            else if (key_is(t, em[q].k, "gun")) gun = !gj_tok_raw_eq(t, em[q].v, "null");
            else rc = fail(err, err_sz, "bad_request");
        }
        free(em);
        if (rc) break;
        if (who < 0 || has_item != 1) { rc = fail(err, err_sz, "bad_request"); break; }
        if (check_entry(who, item, err, err_sz) < 0) { rc = -1; break; }
        if (gun) { rc = fail(err, err_sz, "bad_request"); break; }       /* a gun only goes with gear */
        if (add_push(out, who, item) < 0) rc = fail(err, err_sz, "out of memory");
    }
    free(el);
    return rc;
}

int g6_wd_clothing_choice(g6_wd_items_t *out, int who, int story, int watches) {
    if (wd_load(NULL, 0) < 0) return -1;
    out->worn_guard = 1;
    for (int w = 0; w < 2; w++) {
        if (who >= 0 && who != w) continue;
        for (uint32_t i = 0; i < WD.t[T_CAT].n; i++) {          /* items.clothing_ids, in catalogue order */
            const uint32_t *r = row_of(T_CAT, i);
            uint32_t f = r[2];
            if (CF_LIST(f) != 4 || !who_ok(f, w) || (!story && (f & CF_STORY)) || (!watches && (f & CF_WATCH)) || (f & CF_ITEMDB))
                continue;
            if (add_push(out, w, r[0]) < 0) return -1;
        }
    }
    return 0;
}

int g6_wd_clothing_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_items_t *out, char *err, size_t err_sz) {
    if (!out->add) memset(out, 0, sizeof *out);
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) return fail(err, err_sz, "bad_request");
    int who = -1, story = 0, watches = 0, rc = 0;
    for (size_t i = 0; i < nm && !rc; i++) {
        gj_span v = m[i].v;
        if (key_is(t, m[i].k, "who")) {
            if (gj_tok_streq(t, v, "both")) who = -1;
            else if ((who = who_of(t, v)) < 0) rc = fail(err, err_sz, "bad_request");
        } else if (key_is(t, m[i].k, "story") || key_is(t, m[i].k, "watches")) {
            int b = gj_tok_raw_eq(t, v, "true") ? 1 : gj_tok_raw_eq(t, v, "false") ? 0 : -1;
            if (b < 0) rc = fail(err, err_sz, "bad_request");
            else if (key_is(t, m[i].k, "story")) story = b; else watches = b;
        } else rc = fail(err, err_sz, "bad_request");
    }
    free(m);
    if (rc) return rc;
    return g6_wd_clothing_choice(out, who, story, watches) < 0 ? fail(err, err_sz, "out of memory") : 0;
}

void g6_wd_items_free(g6_wd_items_t *c) { free(c->add); memset(c, 0, sizeof *c); }

/* ================================================================ removing rows (items._drop_edit / _drop_verify) */

/* the nth inventory's list `li` (0..4) loses the rows at drop (sorted positions); Items renumbers that list */
static int drop_edit(const uint8_t *t, size_t n, const inv_t *inv, int li, const size_t *drop, size_t nd, gj_edits *ed) {
    const list_t *L = &inv->lists[li];
    for (int c = 0; c < L->ncols; c++) {
        gj_span *tk = NULL, content;
        size_t nt = 0;
        if (value_tokens(t, n, L->cols[c].span, &tk, &nt, &content, NULL) < 0) return -1;
        if (!nt) { free(tk); continue; }                 /* an empty column: left as written */
        gj_buf b;
        gj_buf_init(&b);
        int first = 1;
        size_t d = 0;
        for (size_t i = 0; i < nt; i++) {
            while (d < nd && drop[d] < i) d++;
            if (d < nd && drop[d] == i) continue;
            if (!first) gj_buf_putc(&b, ',');
            gj_buf_put(&b, t + tk[i].s, tk[i].e - tk[i].s);
            first = 0;
        }
        gj_edits_add(ed, content.s, content.e, b.data ? b.data : "", b.len);
        gj_buf_free(&b);
        free(tk);
    }
    gj_span *it = NULL, ic;
    size_t ni = 0;
    if (value_tokens(t, n, inv->items_span, &it, &ni, &ic, NULL) < 0) return -1;
    gj_buf b;
    gj_buf_init(&b);
    int first = 1;
    for (size_t i = 0; i < ni; i++) {
        long long x = 0;
        if (gj_i64(t, it[i], &x) < 0) { free(it); gj_buf_free(&b); return -1; }
        long long ln = x & 0xf, ix = x >> 4;
        if (ln == li + 1) {
            int gone = 0;
            long long below = 0;
            for (size_t q = 0; q < nd; q++) {
                if ((long long)drop[q] == ix) gone = 1;
                if ((long long)drop[q] < ix) below++;
            }
            if (gone) continue;
            if (!first) gj_buf_putc(&b, ',');
            gj_buf_printf(&b, "%lld", ((ix - below) << 4) | ln);
        } else {
            if (!first) gj_buf_putc(&b, ',');
            gj_buf_put(&b, t + it[i].s, it[i].e - it[i].s);
        }
        first = 0;
    }
    if (ni) gj_edits_add(ed, ic.s, ic.e, b.data ? b.data : "", b.len);
    gj_buf_free(&b);
    free(it);
    return 0;
}

/* _drop_verify: the new inventory is the old one with exactly those rows gone, Items renumbered, everything else the
 * same, and guns._view's rules hold */
static int drop_verify(const inv_t *a, const inv_t *b, int who, int li, const size_t *drop, size_t nd) {
    view_t v;
    if (view_make(b, who, &v) < 0) return -1;
    view_free(&v);
    for (int l = 0; l < 5; l++) {
        const list_t *La = &a->lists[l], *Lb = &b->lists[l];
        if (La->ncols != Lb->ncols) return -1;
        for (int c = 0; c < La->ncols; c++) {
            const col_t *ca = &La->cols[c], *cb = &Lb->cols[c];
            if (strcmp(ca->key, cb->key)) return -1;
            if (l != li) { if (ca->n != cb->n || !same_col(ca, cb, ca->n)) return -1; continue; }
            if (cb->n + nd != ca->n) return -1;
            size_t k = 0, d = 0;
            for (size_t i = 0; i < ca->n; i++) {
                while (d < nd && drop[d] < i) d++;
                if (d < nd && drop[d] == i) continue;
                if (ca->v[i] != cb->v[k++]) return -1;
            }
        }
    }
    if (b->n_parents != a->n_parents || b->n_history != a->n_history || b->n_items + nd != a->n_items) return -1;
    for (size_t q = 0; q < a->n_parents; q++) if (a->parents[q] != b->parents[q]) return -1;
    size_t k = 0;
    for (size_t i = 0; i < a->n_items; i++) {
        long long x = a->items[i], ln = x & 0xf, ix = x >> 4;
        if (ln == li + 1) {
            int gone = 0;
            long long below = 0;
            for (size_t q = 0; q < nd; q++) { if ((long long)drop[q] == ix) gone = 1; if ((long long)drop[q] < ix) below++; }
            if (gone) continue;
            x = ((ix - below) << 4) | ln;
        }
        if (k >= b->n_items || b->items[k++] != x) return -1;
    }
    return 0;
}

/* ================================================================ remove clothes (removeclothes.py) */

static int is_clothing_for(uint32_t item, int who) {
    uint32_t f = cat_flags(item, NULL);
    return f && CF_LIST(f) == 4 && who_ok(f, who) && !(f & CF_OWNER_ONLY);
}

static int story_kept(uint32_t item) {
    uint32_t f = cat_flags(item, NULL);
    return f && (f & CF_STORY) && !(f & CF_SHOP);
}

/* removeclothes._outfit_garments: the garments a character's saved outfits hold (all 11 outfit slots) */
static int outfit_garments(const uint8_t *lt, size_t ln, int who, u32set_t *out) {
    lay_t L;
    char d[200];
    if (outfits_layout(lt, ln, &L, d, sizeof d) < 0) return -1;
    for (int q = 0; q < N_SLOTS; q++) {
        if (!row_of(T_SLOTS, (uint32_t)q)[1]) continue;
        rec_t r;
        if (!record_match(lt, L.rec[who][q], &r)) continue;
        for (size_t k = 0; k < r.nk; k++) set_push(out, r.g[k]);
    }
    set_seal(out);
    return 0;
}

typedef struct {
    const char *problem;
    u32set_t offered, kept_ids, unmarked;
    size_t kept[4];            /* story, worn, outfit, other */
} rc_status_t;

static void rc_status_free(rc_status_t *s) { set_free(&s->offered); set_free(&s->kept_ids); set_free(&s->unmarked); }

/* removeclothes._status for one character */
static void rc_status(const uint8_t *t, size_t n, const invs_t *s, int inv_ok, const uint8_t *lt, size_t ln, int have_lt,
                      int who, rc_status_t *st) {
    memset(st, 0, sizeof *st);
    if (!inv_ok) { st->problem = "items_layout"; return; }
    u32set_t in_outfits = {0};
    if (!have_lt || outfit_garments(lt, ln, who, &in_outfits) < 0) { st->problem = "outfits_layout"; set_free(&in_outfits); return; }
    u32set_t on = {0};
    if (have_lt) active_kits(lt, ln, who, &on, NULL);
    set_seal(&on);
    view_t v;
    int r = view_make(&s->inv[who], who, &v);
    if (r < 0) { st->problem = r == -2 ? "inventory_damaged" : "guns_layout"; set_free(&in_outfits); set_free(&on); return; }
    if (!wardrobe_cols_ok(t, n, &s->inv[who])) { st->problem = "items_layout"; view_free(&v); set_free(&in_outfits); set_free(&on); return; }
    const col_t *flags = ward_flags(&s->inv[who]);
    u32set_t parents_in_use = {0};
    u32set_t good = {0}, bad = {0};
    long long *piu = malloc(sizeof(long long) * (v.n + 1));
    size_t npiu = 0;
    for (size_t i = 0; i < v.n; i++) if (v.rows[i].parent_guid != v.rows[i].guid) piu[npiu++] = v.rows[i].parent_guid;
    qsort(piu, npiu, sizeof(long long), cmp_ll);
    for (size_t i = 0; i < v.n; i++) {
        const row_t *rw = &v.rows[i];
        int is_parent = bsearch(&rw->guid, piu, npiu, sizeof(long long), cmp_ll) != NULL;
        const row_t *parent = view_row(&v, rw->parent_guid);
        int not_worn = rw->list == 4 && rw->pos < flags->n && flags->v[rw->pos] == 0;
        if (rw->list == 4 && is_clothing_for(rw->item, who)) {
            int why = -1;
            if (story_kept(rw->item)) why = 0;
            else if (!not_worn) why = 1;
            else if (set_has(&in_outfits, rw->item)) why = 2;
            else if (is_parent || !parent || parent->item != G6_WD_WARDROBE) why = 3;
            if (why < 0) set_push(&st->offered, rw->item);
            else { st->kept[why]++; set_push(&st->kept_ids, rw->item); }
        }
        /* _unmarked */
        if (on.n && set_has(&on, rw->item)) {
            if (rw->list == 4 && is_clothing_for(rw->item, who) && !set_has(&in_outfits, rw->item) && not_worn && !is_parent &&
                parent && parent->item == G6_WD_WARDROBE)
                set_push(&good, rw->item);
            else set_push(&bad, rw->item);
        }
    }
    (void)parents_in_use;
    set_seal(&st->kept_ids);
    set_seal(&bad);
    u32set_t off = {0};
    set_seal(&st->offered);
    for (size_t i = 0; i < st->offered.n; i++) if (!set_has(&st->kept_ids, st->offered.v[i])) set_push(&off, st->offered.v[i]);
    set_seal(&off);
    set_free(&st->offered);
    st->offered = off;
    set_seal(&good);
    for (size_t i = 0; i < good.n; i++) if (!set_has(&bad, good.v[i])) set_push(&st->unmarked, good.v[i]);
    set_seal(&st->unmarked);
    free(piu);
    set_free(&good); set_free(&bad); set_free(&in_outfits); set_free(&on);
    view_free(&v);
}

int g6_wd_remove_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_remove_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0 || !nm) { free(m); return fail(err, err_sz, "bad_request"); }
    int rc = 0;
    for (size_t i = 0; i < nm && !rc; i++) {
        gj_span v = m[i].v;
        gj_span *el = NULL;
        size_t ne = 0;
        int all = key_is(t, m[i].k, "all"), fix = key_is(t, m[i].k, "wornFix"), rem = key_is(t, m[i].k, "remove");
        if (!all && !fix && !rem) { rc = fail(err, err_sz, "bad_request"); break; }
        if (t[v.s] != '[' || elems(t, n, v.s, &el, &ne) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
        for (size_t q = 0; q < ne && !rc; q++) {
            if (all || fix) {
                int who = who_of(t, el[q]);
                if (who < 0) rc = fail(err, err_sz, "bad_request");
                else if (all) out->all[who] = 1; else out->worn_fix[who] = 1;
                continue;
            }
            mem_t *em = NULL;
            size_t nem = 0;
            if (t[el[q].s] != '{' || membs(t, n, el[q].s, &em, &nem) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            int who = -2, hi = 0;
            uint32_t item = 0;
            for (size_t z = 0; z < nem && !rc; z++) {
                if (key_is(t, em[z].k, "owner")) who = who_of(t, em[z].v);
                else if (key_is(t, em[z].k, "item")) { hi = 1; if (item_hex(t, em[z].v, &item) < 0) hi = -1; }
                else rc = fail(err, err_sz, "bad_request");
            }
            free(em);
            if (!rc && (nem != 2 || who < 0 || hi != 1)) rc = fail(err, err_sz, "bad_request");
            if (!rc) {
                out->remove = realloc(out->remove, sizeof(g6_wd_add_t) * (out->n + 1));
                out->remove[out->n++] = (g6_wd_add_t){who, item};
            }
        }
        free(el);
    }
    free(m);
    if (rc) g6_wd_remove_free(out);
    return rc;
}

void g6_wd_remove_free(g6_wd_remove_t *c) { free(c->remove); memset(c, 0, sizeof *c); }

/* items.remove_garments for the targets of each character -> rows removed (0: nothing to remove) */
static int remove_garments(gjsav_t *j, u32set_t targets[2], size_t removed[2], char *err, size_t err_sz) {
    removed[0] = removed[1] = 0;
    const uint8_t *t;
    size_t n;
    invs_t s;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0 || read_invs(t, n, &s) < 0) return fail(err, err_sz, "items_layout");
    size_t *drop[2] = {NULL, NULL};
    size_t nd[2] = {0, 0};
    int rc = 0;
    for (int who = 0; who < 2 && !rc; who++) {          /* _garment_plan */
        if (!targets[who].n) continue;
        view_t v;
        int r = view_make(&s.inv[who], who, &v);
        if (r < 0) { rc = fail(err, err_sz, r == -2 ? "inventory_damaged" : "guns_layout"); break; }
        if (!wardrobe_cols_ok(t, n, &s.inv[who])) { view_free(&v); rc = fail(err, err_sz, "items_layout"); break; }
        const col_t *flags = ward_flags(&s.inv[who]);
        long long *piu = malloc(sizeof(long long) * (v.n + 1));
        size_t npiu = 0;
        for (size_t i = 0; i < v.n; i++) if (v.rows[i].parent_guid != v.rows[i].guid) piu[npiu++] = v.rows[i].parent_guid;
        qsort(piu, npiu, sizeof(long long), cmp_ll);
        drop[who] = malloc(sizeof(size_t) * (v.n + 1));
        char *gone = calloc(v.n + 1, 1);
        for (size_t i = 0; i < v.n && !rc; i++) {
            const row_t *rw = &v.rows[i];
            if (!set_has(&targets[who], rw->item)) continue;
            const row_t *parent = view_row(&v, rw->parent_guid);
            if (rw->list != 4 || bsearch(&rw->guid, piu, npiu, sizeof(long long), cmp_ll) || !parent || parent->item != G6_WD_WARDROBE)
                rc = fail(err, err_sz, "items_layout");
            else if (rw->pos >= flags->n || flags->v[rw->pos] != 0) rc = fail(err, err_sz, "garment_worn");
            else { drop[who][nd[who]++] = rw->pos; gone[i] = 1; }
        }
        if (!rc && nd[who]) {                           /* the wardrobe keeps its body and saved-outfit rows */
            char *used = calloc(s.inv[who].n_parents + 1, 1);
            size_t nu = 0;
            for (size_t i = 0; i < v.n; i++)
                if (!gone[i] && v.rows[i].parent >= 0 && (size_t)v.rows[i].parent < s.inv[who].n_parents && !used[v.rows[i].parent]) {
                    used[v.rows[i].parent] = 1;
                    nu++;
                }
            if (nu != s.inv[who].n_parents) rc = fail(err, err_sz, "items_layout");
            free(used);
        }
        free(gone);
        free(piu);
        view_free(&v);
        /* positions sorted */
        for (size_t a = 1; a < nd[who]; a++)
            for (size_t b = a; b > 0 && drop[who][b - 1] > drop[who][b]; b--) { size_t x = drop[who][b]; drop[who][b] = drop[who][b - 1]; drop[who][b - 1] = x; }
    }
    uint8_t *nt = NULL;
    size_t nl = 0;
    if (!rc && (nd[0] || nd[1])) {
        gj_edits ed;
        gj_edits_init(&ed);
        for (int who = 0; who < 2 && !rc; who++)
            if (nd[who] && drop_edit(t, n, &s.inv[who], 3, drop[who], nd[who], &ed) < 0) rc = fail(err, err_sz, "items_layout");
        if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
        gj_edits_free(&ed);
        if (!rc) {
            invs_t s2;
            unsigned edited = (nd[0] ? 1u : 0) | (nd[1] ? 2u : 0);
            if (read_invs(nt, nl, &s2) < 0 || s2.count != s.count || !outside_unchanged(t, n, nt, nl, edited)) rc = fail(err, err_sz, "verify_failed");
            for (int who = 0; who < 2 && !rc; who++) {
                if (!nd[who]) continue;
                if (drop_verify(&s.inv[who], &s2.inv[who], who, 3, drop[who], nd[who]) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
                view_t v2;                              /* nothing of them is left */
                if (view_make(&s2.inv[who], who, &v2) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
                for (size_t i = 0; i < v2.n && !rc; i++) if (set_has(&targets[who], v2.rows[i].item)) rc = fail(err, err_sz, "verify_failed");
                view_free(&v2);
            }
            invs_free(&s2);
        }
        if (!rc) rc = sec_put(j, SEC_INV, nt, nl, err, err_sz);
        if (!rc) { removed[0] = nd[0]; removed[1] = nd[1]; }
    }
    free(nt);
    free(drop[0]);
    free(drop[1]);
    invs_free(&s);
    return rc;
}

int g6_wd_remove_apply(gjsav_t *j, const g6_wd_remove_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (wd_load(err, err_sz) < 0) return -1;
    int any = c->n || c->all[0] || c->all[1] || c->worn_fix[0] || c->worn_fix[1];
    if (!any) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t, *lt = NULL;
    size_t n, ln = 0;
    invs_t s;
    memset(&s, 0, sizeof s);
    int inv_ok = sec_text(j, SEC_INV, &t, &n, NULL) == 0 && read_invs(t, n, &s) == 0;
    int have_lt = sec_text(j, SEC_LOOKS, &lt, &ln, NULL) == 0;
    u32set_t targets[2] = {{0}, {0}};
    size_t fixed[2] = {0, 0};
    int rc = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        int asked = c->all[who] || c->worn_fix[who];
        for (size_t i = 0; i < c->n; i++) asked |= c->remove[i].who == who;
        if (!asked) continue;
        rc_status_t st;
        rc_status(t, n, &s, inv_ok, lt, ln, have_lt, who, &st);
        if (st.problem) {
            rc = fail(err, err_sz, "%s", !strcmp(st.problem, "outfits_layout") ? "items_layout" : st.problem);
            rc_status_free(&st);
            break;
        }
        for (size_t i = 0; i < c->n && !rc; i++) {
            if (c->remove[i].who != who) continue;
            uint32_t h = c->remove[i].item;
            if (set_has(&st.offered, h)) { set_push(&targets[who], h); continue; }
            if (!is_clothing_for(h, who)) rc = fail(err, err_sz, "not_offered: 0x%08X is not clothing %s can have: only clothing is removed", h, NAME[who]);
            else if (story_kept(h)) rc = fail(err, err_sz, "not_offered: 0x%08X is kept: the story gives it, and the game won't give it again", h);
            else if (set_has(&st.kept_ids, h)) rc = fail(err, err_sz, "not_offered: 0x%08X is kept: it is being worn, in a saved outfit, or not stored the way the game stores a bought garment", h);
        }
        if (c->all[who]) for (size_t i = 0; i < st.offered.n; i++) set_push(&targets[who], st.offered.v[i]);
        if (c->worn_fix[who]) for (size_t i = 0; i < st.unmarked.n; i++) { set_push(&targets[who], st.unmarked.v[i]); fixed[who]++; }
        set_seal(&targets[who]);
        rc_status_free(&st);
    }
    invs_free(&s);
    size_t removed[2] = {0, 0};
    if (!rc && (targets[0].n || targets[1].n)) rc = remove_garments(j, targets, removed, err, err_sz);
    if (!rc && log)
        for (int who = 0; who < 2; who++)
            if (removed[who])
                gj_buf_printf(log, "removeClothing: Clothing removed (%s): %zu%s\n", NAME[who], removed[who],
                              fixed[who] ? " (worn but not marked worn: taken out)" : "");
    set_free(&targets[0]);
    set_free(&targets[1]);
    return rc;
}

/* ================================================================ inspect (what Flan Saves' Wardrobe shows) */

/* {"characters":[{"key","problem","items","itemsFree","have":[garment ids it owns],"activeSlot":hex|null,
 *   "slots":[{"slot":hex,"state":"empty"|"outfit"|"custom","outfit":id|null}]}]} */
static int shop_kind(const row_t *rw, const view_t *v);

int g6_wardrobe_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    if (wd_load(err, err_sz) < 0) return -1;
    const uint8_t *it, *lt;
    size_t inn, ln;
    int have_inv = sec_text(j, SEC_INV, &it, &inn, NULL) == 0;
    invs_t s;
    int invs_ok = have_inv && read_invs(it, inn, &s) == 0;
    lay_t L;
    char detail[200];
    int have_lt = sec_text(j, SEC_LOOKS, &lt, &ln, NULL) == 0;
    int lay_ok = have_lt && outfits_layout(lt, ln, &L, detail, sizeof detail) == 0;
    gj_buf_puts(out, "{\"characters\":[");
    for (int who = 0; who < 2; who++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\"", who ? "," : "", who ? "jason" : "lucia");
        view_t v;
        const char *why = invs_ok ? state_make(it, inn, &s.inv[who], who, &v) : "items_layout";
        if (why) {
            gj_buf_puts(out, ",\"problem\":\"");
            gj_buf_esc(out, why);
            gj_buf_puts(out, "\",\"have\":[]");
        } else {
            size_t items = s.inv[who].n_items;
            gj_buf_printf(out, ",\"problem\":null,\"items\":%zu,\"itemsFree\":%zu,\"have\":[", items, item_cap(items, who) - items);
            u32set_t seen = {0};
            int first = 1;
            for (size_t r = 0; r < v.n; r++) {
                uint32_t x = v.rows[r].item;
                if (!is_garment(x) || set_has(&seen, x)) continue;
                set_push(&seen, x);
                set_seal(&seen);
                gj_buf_printf(out, "%s\"%08x\"", first ? "" : ",", x);
                first = 0;
            }
            set_free(&seen);
            gj_buf_puts(out, "]");
            view_free(&v);
            /* removeclothes.status: the garments that can be taken back out (not story-given, worn, in an outfit) */
            rc_status_t st;
            rc_status(it, inn, &s, invs_ok, lt, ln, have_lt, who, &st);
            if (st.problem) {
                gj_buf_puts(out, ",\"removeProblem\":\"");
                gj_buf_esc(out, st.problem);
                gj_buf_puts(out, "\",\"removable\":[]");
            } else {
                gj_buf_puts(out, ",\"removeProblem\":null,\"removable\":[");
                for (size_t q = 0; q < st.offered.n; q++) gj_buf_printf(out, "%s\"%08x\"", q ? "," : "", st.offered.v[q]);
                gj_buf_puts(out, "]");
            }
            rc_status_free(&st);
            /* the shop cosmetics items.remove takes out (no tattoos or piercings here) and the nail rows nails.py keeps */
            view_t sv;
            if (view_make(&s.inv[who], who, &sv) == 0) {
                gj_buf_puts(out, ",\"shop\":[");
                u32set_t seen2 = {0};
                int f2 = 1;
                for (size_t r = 0; r < sv.n; r++) {
                    int k = shop_kind(&sv.rows[r], &sv);
                    if (!k || k == K_TATTOO || k == K_PIERCING || set_has(&seen2, sv.rows[r].item)) continue;
                    set_push(&seen2, sv.rows[r].item);
                    set_seal(&seen2);
                    gj_buf_printf(out, "%s{\"id\":\"%08x\",\"kind\":%d,\"slot\":\"%08x\"}", f2 ? "" : ",", sv.rows[r].item, k,
                                  sv.rows[r].slot);
                    f2 = 0;
                }
                set_free(&seen2);
                gj_buf_puts(out, "]");
                view_free(&sv);
            }
        }
        if (lay_ok) {
            if (L.active_ok[who]) gj_buf_printf(out, ",\"activeSlot\":\"%08x\"", L.active[who]);
            else gj_buf_puts(out, ",\"activeSlot\":null");
            gj_buf_puts(out, ",\"slots\":[");
            int first = 1;
            for (int q = 0; q < N_SLOTS; q++) {
                uint32_t slot = slot_at(q);
                if (!slot_is_outfit(slot) || !L.rec[who][q].e) continue;
                gj_span r = L.rec[who][q];
                const char *state = "custom";
                const char *oid = NULL;
                size_t oid_len = 0;
                if (rec_vacant(lt, r, slot)) state = "empty";
                else if (r.e - r.s > KEY_LEN) {
                    for (uint32_t oi = 0; oi < WD.t[T_OUTFITS].n; oi++) {
                        if (outfit_who(oi) != who) continue;
                        if (outfit_body_is(oi, lt + r.s + KEY_LEN, r.e - r.s - KEY_LEN)) {
                            state = "outfit";
                            oid = outfit_id(oi, &oid_len);
                            break;
                        }
                    }
                }
                gj_buf_printf(out, "%s{\"slot\":\"%08x\",\"listed\":%s,\"state\":\"%s\",\"outfit\":", first ? "" : ",", slot,
                              slot == 0xa1205245U ? "false" : "true", state);
                if (oid) {
                    gj_buf_putc(out, '"');
                    gj_buf_esc_n(out, (const uint8_t *)oid, oid_len);
                    gj_buf_puts(out, "\"}");
                } else {
                    gj_buf_puts(out, "null}");
                }
                first = 0;
            }
            gj_buf_puts(out, "]");
        } else {
            gj_buf_puts(out, ",\"activeSlot\":null,\"slots\":[]");
        }
        gj_buf_puts(out, "}");
    }
    gj_buf_puts(out, "],\"risk\":\"experimental\"}");
    if (invs_ok) invs_free(&s);
    return 0;
}

/* ================================================================ not ported yet: the outfit editor and equip */
int g6_wd_editor_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_editor_t *out, char *err, size_t err_sz) {
    (void)t; (void)n; (void)obj; memset(out, 0, sizeof *out);
    return fail(err, err_sz, "not_offered: the outfit editor is not ported yet");
}
void g6_wd_editor_free(g6_wd_editor_t *c) { (void)c; }
int g6_wd_editor_apply(gjsav_t *j, const g6_wd_editor_t *c, gj_buf *log, char *err, size_t err_sz) {
    (void)j; (void)c; (void)log;
    return fail(err, err_sz, "not_offered: the outfit editor is not ported yet");
}
int g6_wd_outfit_slot_twice(const g6_wd_outfits_t *o, const g6_wd_editor_t *e) { (void)o; (void)e; return 0; }
int g6_wd_equip_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_equip_t *out, char *err, size_t err_sz) {
    (void)t; (void)n; (void)obj; memset(out, 0, sizeof *out);
    return fail(err, err_sz, "not_offered: equip is not ported yet");
}
int g6_wd_equip_apply(gjsav_t *j, const g6_wd_equip_t *c, const uint8_t *ev, size_t el, gj_buf *log, char *err, size_t err_sz) {
    (void)j; (void)c; (void)ev; (void)el; (void)log;
    return fail(err, err_sz, "not_offered: equip is not ported yet");
}
uint8_t *g6_wd_looks_copy(const gjsav_t *j, size_t *len) { (void)j; *len = 0; return NULL; }
int g6_wd_equip_inspect(const gjsav_t *j, int who, uint32_t hash, gj_buf *out, char *err, size_t err_sz) {
    (void)j; (void)who; (void)hash; (void)out;
    return fail(err, err_sz, "not_offered: equip is not ported yet");
}

/* ================================================================ items.remove (removeItems) and nails.py
 * The shop cosmetics a character owns as main-list rows: hair, make-up, nail polish, grillz (items._shop_kind), taken
 * out the way items.remove does. Tattoos and piercings go through tattoos.py / lookrepair.py there (their kits in the
 * look records too): not ported yet, refused. nails.py keeps one manicure / pedicure, or none, through the same path. */
static const struct { uint32_t slot; int kind; } SHOP_SLOTS[] = {
    {0x68146fbfu, K_HAIR}, {0xc428c925u, K_HAIR}, {0xd1845892u, K_MAKEUP}, {0x908ce235u, K_NAIL},
    {0x6d815602u, K_TOENAIL}, {0x6c67c3c3u, K_GRILLZ}, {0x1eeeb258u, K_HAIR}, {0x104ddb0au, K_HAIR}, {0xda736954u, K_HAIR},
};
static int removable_kind(int k) {
    return k == K_HAIR || k == K_MAKEUP || k == K_NAIL || k == K_TOENAIL || k == K_GRILLZ || k == K_TATTOO || k == K_PIERCING;
}
/* items._shop_kind: the REMOVABLE kind of a main-list row, else 0 */
static int shop_kind(const row_t *rw, const view_t *v) {
    if (rw->list != 1) return 0;
    uint32_t f = cat_flags(rw->item, NULL);
    if (f) return removable_kind((int)CF_KIND(f)) ? (int)CF_KIND(f) : 0;
    int k = 0;
    for (size_t i = 0; i < sizeof SHOP_SLOTS / sizeof SHOP_SLOTS[0]; i++) if (SHOP_SLOTS[i].slot == rw->slot) k = SHOP_SLOTS[i].kind;
    if (!k) return 0;
    const row_t *p = view_row(v, rw->parent_guid);
    if (!p || p->list != 1 || p->item != G6_WD_WARDROBE) return 0;
    return k;
}

/* the main-list rows of targets[who] that are shop cosmetics, out of both inventories (items.remove after its checks) */
static int remove_shop_rows(gjsav_t *j, u32set_t targets[2], size_t removed[2], char *err, size_t err_sz) {
    removed[0] = removed[1] = 0;
    const uint8_t *t;
    size_t n;
    invs_t s;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0 || read_invs(t, n, &s) < 0) return fail(err, err_sz, "items_layout");
    size_t *drop[2] = {NULL, NULL};
    size_t nd[2] = {0, 0};
    int rc = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        if (!targets[who].n) continue;
        view_t v;
        int r = view_make(&s.inv[who], who, &v);
        if (r < 0) { rc = fail(err, err_sz, r == -2 ? "inventory_damaged" : "guns_layout"); break; }
        long long *piu = malloc(sizeof(long long) * (v.n + 1));
        size_t npiu = 0;
        for (size_t i = 0; i < v.n; i++) if (v.rows[i].parent_guid != v.rows[i].guid) piu[npiu++] = v.rows[i].parent_guid;
        qsort(piu, npiu, sizeof(long long), cmp_ll);
        drop[who] = malloc(sizeof(size_t) * (v.n + 1));
        char *gone = calloc(v.n + 1, 1);
        for (size_t i = 0; i < v.n && !rc; i++) {
            const row_t *rw = &v.rows[i];
            if (rw->list != 1 || !set_has(&targets[who], rw->item) || !shop_kind(rw, &v)) continue;
            if (bsearch(&rw->guid, piu, npiu, sizeof(long long), cmp_ll)) { rc = fail(err, err_sz, "items_layout"); break; }
            drop[who][nd[who]++] = rw->pos;
            gone[i] = 1;
        }
        if (!rc && nd[who]) {                           /* every ParentGuids entry keeps a row under it */
            char *used = calloc(s.inv[who].n_parents + 1, 1);
            size_t nu = 0;
            for (size_t i = 0; i < v.n; i++)
                if (!gone[i] && v.rows[i].parent >= 0 && (size_t)v.rows[i].parent < s.inv[who].n_parents && !used[v.rows[i].parent]) {
                    used[v.rows[i].parent] = 1;
                    nu++;
                }
            if (nu != s.inv[who].n_parents) rc = fail(err, err_sz, "items_layout");
            free(used);
        }
        free(gone);
        free(piu);
        view_free(&v);
        for (size_t a = 1; a < nd[who]; a++)
            for (size_t b = a; b > 0 && drop[who][b - 1] > drop[who][b]; b--) { size_t x = drop[who][b]; drop[who][b] = drop[who][b - 1]; drop[who][b - 1] = x; }
        /* the same position twice (two lists never share a main-list position): keep one */
        size_t w = 0;
        for (size_t a = 0; a < nd[who]; a++) if (!w || drop[who][w - 1] != drop[who][a]) drop[who][w++] = drop[who][a];
        nd[who] = w;
    }
    uint8_t *nt = NULL;
    size_t nl = 0;
    if (!rc && (nd[0] || nd[1])) {
        gj_edits ed;
        gj_edits_init(&ed);
        for (int who = 0; who < 2 && !rc; who++)
            if (nd[who] && drop_edit(t, n, &s.inv[who], 0, drop[who], nd[who], &ed) < 0) rc = fail(err, err_sz, "items_layout");
        if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
        gj_edits_free(&ed);
        if (!rc) {
            invs_t s2;
            unsigned edited = (nd[0] ? 1u : 0) | (nd[1] ? 2u : 0);
            if (read_invs(nt, nl, &s2) < 0 || s2.count != s.count || !outside_unchanged(t, n, nt, nl, edited)) rc = fail(err, err_sz, "verify_failed");
            for (int who = 0; who < 2 && !rc; who++)
                if (nd[who] && drop_verify(&s.inv[who], &s2.inv[who], who, 0, drop[who], nd[who]) < 0) rc = fail(err, err_sz, "verify_failed");
            invs_free(&s2);
        }
        if (!rc) rc = sec_put(j, SEC_INV, nt, nl, err, err_sz);
        if (!rc) { removed[0] = nd[0]; removed[1] = nd[1]; }
    }
    free(nt);
    free(drop[0]);
    free(drop[1]);
    invs_free(&s);
    return rc;
}

int g6_wd_shop_remove_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_shop_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) { free(m); return fail(err, err_sz, "bad_request"); }
    int rc = 0;
    gj_span list = {0, 0};
    int have = 0;
    for (size_t i = 0; i < nm && !rc; i++) {
        if (key_is(t, m[i].k, "remove")) { list = m[i].v; have = 1; }
        else rc = fail(err, err_sz, "bad_request");
    }
    free(m);
    if (rc) return rc;
    if (!have) return 0;
    gj_span *el = NULL;
    size_t ne = 0;
    if (t[list.s] != '[' || elems(t, n, list.s, &el, &ne) < 0) { free(el); return fail(err, err_sz, "bad_request"); }
    for (size_t q = 0; q < ne && !rc; q++) {
        mem_t *em = NULL;
        size_t nem = 0;
        if (t[el[q].s] != '{' || membs(t, n, el[q].s, &em, &nem) < 0) { free(em); rc = fail(err, err_sz, "bad_request"); break; }
        int who = -1, hi = 0;
        uint32_t item = 0;
        for (size_t z = 0; z < nem && !rc; z++) {
            if (key_is(t, em[z].k, "owner")) who = who_of(t, em[z].v);
            else if (key_is(t, em[z].k, "item")) { if (item_hex(t, em[z].v, &item) < 0) rc = fail(err, err_sz, "bad_request"); hi = 1; }
            else rc = fail(err, err_sz, "bad_request");
        }
        free(em);
        if (rc) break;
        if (who < 0) { rc = fail(err, err_sz, "bad_request"); break; }
        (void)hi;
        uint32_t f = cat_flags(item, NULL);
        int k = f ? (int)CF_KIND(f) : 0;
        if (f && !removable_kind(k)) {
            rc = fail(err, err_sz, "not_offered: Item %08x isn't a hairstyle, make-up, nail, grillz, piercing or tattoo item, so it isn't removed", item);
            break;
        }
        if (k == K_TATTOO || k == K_PIERCING) {
            rc = fail(err, err_sz, "not_offered: taking out tattoos and piercings is not ported yet");
            break;
        }
        set_push(&out->targets[who], item);
    }
    free(el);
    set_seal(&out->targets[0]);
    set_seal(&out->targets[1]);
    return rc;
}

void g6_wd_shop_free(g6_wd_shop_t *c) { set_free(&c->targets[0]); set_free(&c->targets[1]); }

int g6_wd_shop_remove_apply(gjsav_t *j, g6_wd_shop_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c->targets[0].n && !c->targets[1].n) return 0;
    size_t removed[2];
    if (remove_shop_rows(j, c->targets, removed, err, err_sz) < 0) return -1;
    if (removed[0] || removed[1])
        if (log) gj_buf_printf(log, "removeItems: %zu of Lucia's and %zu of Jason's shop items taken out\n", removed[0], removed[1]);
    return 0;
}

/* ---------------------------------------------------------------- nails.py */
static const uint32_t NAIL_SLOT[2] = {0x908ce235u, 0x6d815602u};   /* manicure, pedicure */
static int nail_rows(const view_t *v, uint32_t slot, uint32_t *ids, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < v->n; i++) {
        const row_t *rw = &v->rows[i];
        if (rw->slot != slot) continue;
        int sk = shop_kind(rw, v);
        if ((sk == K_NAIL || sk == K_TOENAIL) && k < cap) ids[k++] = rw->item;
    }
    return (int)k;
}

int g6_nails_parse(const uint8_t *t, size_t n, gj_span obj, g6_nails_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (wd_load(err, err_sz) < 0) return -1;
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) { free(m); return fail(err, err_sz, "bad_request"); }
    int rc = 0;
    for (size_t i = 0; i < nm && !rc; i++) {
        int who = key_is(t, m[i].k, "lucia") ? 0 : key_is(t, m[i].k, "jason") ? 1 : -1;
        if (who < 0 || t[m[i].v.s] != '{') { rc = fail(err, err_sz, "bad_request"); break; }
        mem_t *km = NULL;
        size_t nk = 0;
        if (membs(t, n, m[i].v.s, &km, &nk) < 0) { free(km); rc = fail(err, err_sz, "bad_request"); break; }
        for (size_t q = 0; q < nk && !rc; q++) {
            int kind = key_is(t, km[q].k, "manicure") ? 0 : key_is(t, km[q].k, "pedicure") ? 1 : -1;
            if (kind < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            gj_span v = km[q].v;
            if (gj_tok_raw_eq(t, v, "null")) continue;
            if (gj_tok_streq(t, v, "none")) { out->pick[who][kind] = 1; out->keep[who][kind] = 0; continue; }
            uint32_t id;
            if (!gj_tok_is_string(t, v) || item_hex(t, v, &id) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            out->pick[who][kind] = 2;
            out->keep[who][kind] = id;
        }
        free(km);
    }
    free(m);
    return rc;
}

int g6_nails_apply(gjsav_t *j, const g6_nails_t *c, gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n;
    invs_t s;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0 || read_invs(t, n, &s) < 0) return fail(err, err_sz, "items_layout: the inventory can't be read");
    u32set_t drop[2] = {{0}, {0}};
    int rc = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        if (!c->pick[who][0] && !c->pick[who][1]) continue;
        view_t v;
        int r = view_make(&s.inv[who], who, &v);
        if (r < 0) { rc = fail(err, err_sz, r == -2 ? "inventory_damaged" : "items_layout"); break; }
        for (int kind = 0; kind < 2 && !rc; kind++) {
            if (!c->pick[who][kind]) continue;
            uint32_t ids[256];
            int k = nail_rows(&v, NAIL_SLOT[kind], ids, 256);
            if (c->pick[who][kind] == 2) {
                int owned = 0;
                for (int q = 0; q < k; q++) owned |= ids[q] == c->keep[who][kind];
                if (!owned) {
                    rc = fail(err, err_sz, "not_offered: %08x isn't a nail polish %s owns in this save, so it can't be kept",
                              c->keep[who][kind], who ? "Jason" : "Lucia");
                    break;
                }
            }
            for (int q = 0; q < k; q++)
                if (c->pick[who][kind] == 1 || ids[q] != c->keep[who][kind]) set_push(&drop[who], ids[q]);
        }
        view_free(&v);
        set_seal(&drop[who]);
    }
    invs_free(&s);
    if (!rc && (drop[0].n || drop[1].n)) {
        size_t removed[2];
        rc = remove_shop_rows(j, drop, removed, err, err_sz);
        if (!rc && log) gj_buf_printf(log, "nails: %zu of Lucia's and %zu of Jason's nail polish rows taken out\n", removed[0], removed[1]);
    }
    set_free(&drop[0]);
    set_free(&drop[1]);
    return rc;
}

/* ================================================================ consumables.py
 * Each character's pocket consumables (Adrenaline, Zombix, Cigarettes, ...): one main-list row at slotid_pocket under
 * the character's row, its Quantities how many. 'max' fills to the most the game writes; a count sets it exactly (0
 * takes the row out, as the game does when the last one is used); a character without a row gets one. */
static const struct { const char *key, *name; uint32_t hash; int most, exp; } CONS[] = {
    {"adrenaline", "consumable_pocket_bullshark_001", 0, 3, 0}, {"zombix", "consumable_pocket_pills_001", 0, 5, 0},
    {"cigarettes", "consumable_pocket_cigarettes_001", 0, 40, 0}, {"cigar", "consumable_pocket_cigars_001", 0, 3, 0},
    {"vape", "consumable_pocket_vape_001", 0, 3, 0}, {"joint", "consumable_pocket_weed_420", 0, 3, 0},
    {"manifestick", "consumable_pocket_manifestick_001", 0, 10, 0},
    {"manifestick_pure", "consumable_pocket_manifestick_002", 0, 10, 0}, {"coke", NULL, 0x86c4f67du, 5, 0},
    {"trauma_kit", "consumable_pocket_trauma_kit_001", 0, 10, 1}, {"first_aid_kit", "consumable_pocket_first_aid_kit_001", 0, 10, 1},
    {"energy_bar", "consumable_pocket_health_bar_001", 0, 10, 1}, {"vet_pills", "consumable_pocket_vet_pills_001", 0, 2, 1},
    {"pet_snacks", "consumable_pocket_petsnack_001", 0, 10, 1},
};
#define N_CONS (sizeof CONS / sizeof CONS[0])
static uint32_t cons_hash[N_CONS];
static uint32_t POCKET;
static void cons_init(void) {
    if (POCKET) return;
    POCKET = g6_joaat("slotid_pocket");
    for (size_t i = 0; i < N_CONS; i++) cons_hash[i] = CONS[i].name ? g6_joaat(CONS[i].name) : CONS[i].hash;
}
static int cons_index(uint32_t h) {
    for (size_t i = 0; i < N_CONS; i++) if (cons_hash[i] == h) return (int)i;
    return -1;
}

int g6_consumables2_parse(const uint8_t *t, size_t n, gj_span obj, g6_cons2_t *out, char *err, size_t err_sz) {
    cons_init();
    memset(out, 0, sizeof *out);
    mem_t *m = NULL;
    size_t nm = 0;
    if (t[obj.s] != '{' || membs(t, n, obj.s, &m, &nm) < 0) { free(m); return fail(err, err_sz, "bad_request"); }
    int rc = 0;
    for (size_t i = 0; i < nm && !rc; i++) {
        int who = key_is(t, m[i].k, "lucia") ? 0 : key_is(t, m[i].k, "jason") ? 1 : -1;
        if (who < 0) { rc = fail(err, err_sz, "bad_request"); break; }
        gj_span v = m[i].v;
        if (gj_tok_raw_eq(t, v, "null")) continue;
        out->any[who] = 1;
        for (size_t q = 0; q < N_CONS; q++) out->want[who][q] = -1;      /* -1 not named, -2 max, else a count */
        if (gj_tok_streq(t, v, "all")) {
            for (size_t q = 0; q < N_CONS; q++) if (!CONS[q].exp) out->want[who][q] = -2;
            continue;
        }
        if (t[v.s] == '[') {
            gj_span *el = NULL;
            size_t ne = 0;
            if (elems(t, n, v.s, &el, &ne) < 0) { free(el); rc = fail(err, err_sz, "bad_request"); break; }
            for (size_t q = 0; q < ne && !rc; q++) {
                uint32_t id;
                if (!gj_tok_is_string(t, el[q])) { rc = fail(err, err_sz, "bad_request"); break; }
                if (item_hex(t, el[q], &id) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
                int ci = cons_index(id);
                if (ci < 0) { rc = fail(err, err_sz, "not_offered"); break; }
                out->want[who][ci] = -2;
            }
            free(el);
            continue;
        }
        if (t[v.s] != '{') { rc = fail(err, err_sz, "bad_request"); break; }
        mem_t *km = NULL;
        size_t nk = 0;
        if (membs(t, n, v.s, &km, &nk) < 0) { free(km); rc = fail(err, err_sz, "bad_request"); break; }
        int unknown = 0;
        for (size_t q = 0; q < nk && !rc; q++) {
            uint32_t id;
            gj_span kq = km[q].k;                                     /* the key's text, without its quotes */
            const uint8_t *kp = t + kq.s;
            size_t kl = kq.e - kq.s;
            if (kl >= 2 && kp[0] == '0' && (kp[1] == 'x' || kp[1] == 'X')) { kp += 2; kl -= 2; }
            if (kl != 8 || hexval(kp, 8, &id) < 0) { rc = fail(err, err_sz, "bad_request"); break; }
            long long c = 0;
            int val;
            if (gj_tok_streq(t, km[q].v, "max")) val = -2;
            else if (gj_tok_raw_eq(t, km[q].v, "true") || gj_tok_raw_eq(t, km[q].v, "false") || gj_i64(t, km[q].v, &c) < 0 || c < 0) {
                rc = fail(err, err_sz, "bad_request");
                break;
            } else {
                for (size_t z = km[q].v.s; z < km[q].v.e; z++) if (t[z] == '.' || t[z] == 'e' || t[z] == 'E') rc = fail(err, err_sz, "bad_request");
                if (rc) break;
                val = c > 1000000 ? 1000000 : (int)c;
            }
            int ci = cons_index(id);
            if (ci < 0) { unknown = 1; continue; }
            out->want[who][ci] = val;
        }
        free(km);
        if (!rc && unknown) rc = fail(err, err_sz, "not_offered");
    }
    free(m);
    return rc;
}

/* the pocket rows of one character: pos / guid / qty per consumable (-1 none); -1 consumables_layout */
static int cons_rows(const uint8_t *t, size_t n, const inv_t *inv, const view_t *v, long long pos[N_CONS], long long qty[N_CONS],
                     long long guid[N_CONS]) {
    (void)t; (void)n;
    const col_t *q = col_find(&inv->lists[0], K_Q);
    if (!q) return -1;
    for (size_t i = 0; i < N_CONS; i++) pos[i] = qty[i] = guid[i] = -1;
    for (size_t r = 0; r < v->n; r++) {
        const row_t *rw = &v->rows[r];
        int ci = cons_index(rw->item);
        if (ci < 0 || rw->slot != POCKET) continue;
        if (rw->list != 1 || rw->parent_guid != v->root || pos[ci] >= 0 || rw->pos >= q->n || q->v[rw->pos] < 1) return -1;
        pos[ci] = (long long)rw->pos;
        qty[ci] = q->v[rw->pos];
        guid[ci] = rw->guid;
    }
    return 0;
}

int g6_consumables2_apply(gjsav_t *j, const g6_cons2_t *c, gj_buf *log, char *err, size_t err_sz) {
    cons_init();
    if (!c->any[0] && !c->any[1]) return 0;
    const uint8_t *t;
    size_t n;
    invs_t s;
    if (sec_text(j, SEC_INV, &t, &n, NULL) < 0 || read_invs(t, n, &s) < 0) return fail(err, err_sz, "consumables_layout");
    int rc = 0;
    /* the plan per character: rows set in place, rows added (item, count), rows taken out */
    long long setpos[2][N_CONS], setold[2][N_CONS], setnew[2][N_CONS];
    size_t nset[2] = {0, 0};
    uint32_t additem[2][N_CONS];
    long long addqty[2][N_CONS];
    size_t nadd[2] = {0, 0};
    size_t droppos[2][N_CONS];
    size_t ndrop[2] = {0, 0};
    long long want_after[2][N_CONS], have_before[2][N_CONS];
    int planned[2] = {0, 0};
    for (int who = 0; who < 2 && !rc; who++) {
        if (!c->any[who]) continue;
        view_t v;
        int r = view_make(&s.inv[who], who, &v);
        if (r < 0) { rc = fail(err, err_sz, r == -2 ? "inventory_damaged" : "consumables_layout"); break; }
        long long pos[N_CONS], qty[N_CONS], guid[N_CONS];
        if (cons_rows(t, n, &s.inv[who], &v, pos, qty, guid) < 0) { view_free(&v); rc = fail(err, err_sz, "consumables_layout"); break; }
        int changed = 0;
        for (size_t q = 0; q < N_CONS && !rc; q++) {
            long long cur = qty[q] < 0 ? 0 : qty[q];
            have_before[who][q] = want_after[who][q] = cur;
            int w = c->want[who][q];
            if (w == -1) continue;
            long long nw = w == -2 ? (cur < CONS[q].most ? CONS[q].most : cur) : w;
            if (nw == cur) continue;
            if (nw > CONS[q].most) { rc = fail(err, err_sz, "bad_request: %s: %lld asked, at most %d", CONS[q].key, nw, CONS[q].most); break; }
            want_after[who][q] = nw;
            changed = 1;
            if (pos[q] < 0) { additem[who][nadd[who]] = cons_hash[q]; addqty[who][nadd[who]++] = nw; }
            else if (nw == 0) {
                int parent = 0;
                for (size_t z = 0; z < s.inv[who].n_parents; z++) parent |= s.inv[who].parents[z] == guid[q];
                if (parent) { rc = fail(err, err_sz, "consumables_layout"); break; }
                droppos[who][ndrop[who]++] = (size_t)pos[q];
            } else { setpos[who][nset[who]] = pos[q]; setold[who][nset[who]] = cur; setnew[who][nset[who]++] = nw; }
        }
        if (!rc && changed) {
            size_t ni = s.inv[who].n_items;
            if (nadd[who] > ndrop[who] && item_over(ni, nadd[who] - ndrop[who], who))
                rc = fail(err, err_sz, "item_limit: %s: %zu in use, %zu to add, at most %zu", WHO[who], ni - ndrop[who], nadd[who],
                          item_cap(ni, who));
            planned[who] = 1;
        }
        view_free(&v);
        for (size_t a = 1; a < ndrop[who]; a++)
            for (size_t b = a; b > 0 && droppos[who][b - 1] > droppos[who][b]; b--) { size_t x = droppos[who][b]; droppos[who][b] = droppos[who][b - 1]; droppos[who][b - 1] = x; }
    }
    if (rc || (!planned[0] && !planned[1])) { invs_free(&s); return rc; }
    console_t con;
    memset(&con, 0, sizeof con);
    if (read_console(&s, &con) < 0) { invs_free(&s); return fail(err, err_sz, "consumables_layout"); }
    /* 1. quantities in place, 2. rows taken out: one edit set on the original text (disjoint spans) */
    gj_edits ed;
    gj_edits_init(&ed);
    for (int who = 0; who < 2 && !rc; who++) {
        if (!nset[who]) continue;
        const col_t *q = col_find(&s.inv[who].lists[0], K_Q);
        gj_span *tk = NULL, content;
        size_t nt = 0;
        if (value_tokens(t, n, q->span, &tk, &nt, &content, NULL) < 0) { rc = fail(err, err_sz, "consumables_layout"); break; }
        for (size_t k = 0; k < nset[who] && !rc; k++) {
            size_t p = (size_t)setpos[who][k];
            char old[24];
            snprintf(old, sizeof old, "%lld", setold[who][k]);
            if (p >= nt || tk[p].e - tk[p].s != strlen(old) || memcmp(t + tk[p].s, old, strlen(old))) { rc = fail(err, err_sz, "verify_failed"); break; }
            /* a row that is also taken out never gets here (0 drops it) */
            gj_edits_addf(&ed, tk[p].s, tk[p].e, "%lld", setnew[who][k]);
        }
        free(tk);
    }
    uint8_t *t2 = NULL;
    size_t n2 = 0;
    if (!rc) {
        /* the drops rewrite whole columns: apply the quantity edits first, then drop on the result */
        if (gj_edits_apply(&ed, t, n, &t2, &n2) < 0) rc = fail(err, err_sz, "verify_failed");
    }
    gj_edits_free(&ed);
    if (!rc && (ndrop[0] || ndrop[1])) {
        invs_t s1;
        if (read_invs(t2, n2, &s1) < 0) rc = fail(err, err_sz, "verify_failed");
        else {
            gj_edits e2;
            gj_edits_init(&e2);
            for (int who = 0; who < 2 && !rc; who++)
                if (ndrop[who] && drop_edit(t2, n2, &s1.inv[who], 0, droppos[who], ndrop[who], &e2) < 0) rc = fail(err, err_sz, "consumables_layout");
            uint8_t *t3 = NULL;
            size_t n3 = 0;
            if (!rc && gj_edits_apply(&e2, t2, n2, &t3, &n3) < 0) rc = fail(err, err_sz, "verify_failed");
            gj_edits_free(&e2);
            if (!rc) {
                invs_t s2;
                if (read_invs(t3, n3, &s2) < 0) rc = fail(err, err_sz, "verify_failed");
                for (int who = 0; who < 2 && !rc; who++)
                    if (ndrop[who] && drop_verify(&s1.inv[who], &s2.inv[who], who, 0, droppos[who], ndrop[who]) < 0) rc = fail(err, err_sz, "verify_failed");
                if (!rc) invs_free(&s2);
                free(t2);
                t2 = t3;
                n2 = n3;
            } else free(t3);
            invs_free(&s1);
        }
    }
    /* 3. the new rows, appended to the main list (Lucia's GUIDs first, then Jason's) */
    if (!rc && (nadd[0] || nadd[1])) {
        invs_t s3;
        if (read_invs(t2, n2, &s3) < 0) rc = fail(err, err_sz, "verify_failed");
        long long guids[2][N_CONS];
        for (int who = 0; who < 2 && !rc; who++)
            for (size_t k = 0; k < nadd[who] && !rc; k++)
                if (next_guid(&con, &guids[who][k]) < 0) rc = fail(err, err_sz, "guid_overflow");
        gj_edits e3;
        gj_edits_init(&e3);
        for (int who = 0; who < 2 && !rc; who++) {
            if (!nadd[who]) continue;
            const inv_t *inv = &s3.inv[who];
            view_t v;
            if (view_make(inv, who, &v) < 0) { rc = fail(err, err_sz, "consumables_layout"); break; }
            long long root = v.root;
            view_free(&v);
            long long pidx = -1;
            for (size_t q = 0; q < inv->n_parents; q++) if (inv->parents[q] == root) { pidx = (long long)q; break; }
            if (pidx < 0) { rc = fail(err, err_sz, "consumables_layout"); break; }
            const list_t *L = &inv->lists[0];
            if (L->ncols != 6) { rc = fail(err, err_sz, "consumables_layout"); break; }
            size_t count = col_find(L, K_G)->n;
            gj_buf cols[6], items;
            for (int k = 0; k < 6; k++) gj_buf_init(&cols[k]);
            gj_buf_init(&items);
            for (size_t r = 0; r < nadd[who]; r++) {
                const char *sep = r ? "," : "";
                gj_buf_printf(&cols[0], "%s%lld", sep, guids[who][r]);
                gj_buf_printf(&cols[1], "%s%lld", sep, pidx);
                gj_buf_printf(&cols[2], "%s%u", sep, additem[who][r]);
                gj_buf_printf(&cols[3], "%s%u", sep, POCKET);
                gj_buf_printf(&cols[4], "%s%lld", sep, addqty[who][r]);
                gj_buf_printf(&cols[5], "%sfalse", sep);
                gj_buf_printf(&items, "%s%lld", r ? "," : "", ((long long)(count + r) << 4) | 1);
            }
            for (int ci = 0; ci < L->ncols && !rc; ci++) {
                int k = -1;
                for (int q = 0; q < 6; q++) if (!strcmp(L->cols[ci].key, MAIN_COLUMNS[q])) k = q;
                if (k < 0) { rc = fail(err, err_sz, "consumables_layout"); break; }
                const col_t *col = &L->cols[ci];
                gj_buf_putc(&cols[k], 0);
                if (t2[col->span.s] == '[') {
                    size_t close = col->span.e - 1;
                    gj_edits_addf(&e3, close, close, "%s%s", col->span.e - col->span.s > 2 ? "," : "", cols[k].data);
                } else if (col->data.e) {
                    size_t close = col->data.e - 1;
                    gj_edits_addf(&e3, close, close, "%s%s", col->data.e - col->data.s > 2 ? "," : "", cols[k].data);
                } else {
                    gj_edits_addf(&e3, col->span.e - 1, col->span.e - 1, ",\"$data\":[%s]", cols[k].data);
                }
            }
            if (!rc) {
                gj_buf_putc(&items, 0);
                gj_span is = inv->items_data.e ? inv->items_data : inv->items_span;
                size_t close = is.e - 1;
                gj_edits_addf(&e3, close, close, "%s%s", is.e - is.s > 2 ? "," : "", items.data);
            }
            for (int k = 0; k < 6; k++) gj_buf_free(&cols[k]);
            gj_buf_free(&items);
        }
        uint8_t *t4 = NULL;
        size_t n4 = 0;
        if (!rc && gj_edits_apply(&e3, t2, n2, &t4, &n4) < 0) rc = fail(err, err_sz, "verify_failed");
        gj_edits_free(&e3);
        if (!rc) { free(t2); t2 = t4; n2 = n4; } else free(t4);
        if (s3.inv) invs_free(&s3);
    }
    /* 4. read back: each chosen consumable at what it was set to, the rest as they were */
    if (!rc) {
        invs_t s4;
        unsigned edited = (planned[0] ? 1u : 0) | (planned[1] ? 2u : 0);
        if (read_invs(t2, n2, &s4) < 0 || s4.count != s.count || !outside_unchanged(t, n, t2, n2, edited)) rc = fail(err, err_sz, "verify_failed");
        for (int who = 0; who < 2 && !rc; who++) {
            if (!planned[who]) continue;
            view_t v;
            if (view_make(&s4.inv[who], who, &v) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
            long long pos[N_CONS], qty[N_CONS], guid[N_CONS];
            if (cons_rows(t2, n2, &s4.inv[who], &v, pos, qty, guid) < 0) rc = fail(err, err_sz, "verify_failed");
            for (size_t q = 0; q < N_CONS && !rc; q++) if ((qty[q] < 0 ? 0 : qty[q]) != want_after[who][q]) rc = fail(err, err_sz, "verify_failed");
            view_free(&v);
        }
        if (s4.inv) invs_free(&s4);
    }
    if (!rc) rc = sec_put(j, SEC_INV, t2, n2, err, err_sz);
    if (!rc && log)
        for (int who = 0; who < 2; who++)
            for (size_t q = 0; q < N_CONS; q++)
                if (want_after[who][q] != have_before[who][q])
                    gj_buf_printf(log, "consumables: %s (%s): %lld -> %lld\n", CONS[q].key, NAME[who], have_before[who][q], want_after[who][q]);
    free(t2);
    free(con.used);
    invs_free(&s);
    return rc;
}

/* consumables.read: per character, each consumable's count and the most */
int g6_consumables2_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    cons_init();
    const uint8_t *t;
    size_t n;
    invs_t s;
    int ok = sec_text(j, SEC_INV, &t, &n, NULL) == 0 && read_invs(t, n, &s) == 0;
    gj_buf_puts(out, "{\"characters\":[");
    for (int who = 0; who < 2; who++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\"", who ? "," : "", WHO[who]);
        view_t v;
        long long pos[N_CONS], qty[N_CONS], guid[N_CONS];
        int r = ok ? view_make(&s.inv[who], who, &v) : -1;
        if (r < 0) { gj_buf_puts(out, ",\"problem\":\"consumables_layout\"}"); continue; }
        if (cons_rows(t, n, &s.inv[who], &v, pos, qty, guid) < 0) {
            view_free(&v);
            gj_buf_puts(out, ",\"problem\":\"consumables_layout\"}");
            continue;
        }
        view_free(&v);
        size_t ni = s.inv[who].n_items;
        gj_buf_printf(out, ",\"problem\":null,\"items\":%zu,\"itemsFree\":%zu,\"consumables\":[", ni, item_cap(ni, who) - ni);
        for (size_t q = 0; q < N_CONS; q++)
            gj_buf_printf(out, "%s{\"id\":\"%08x\",\"key\":\"%s\",\"value\":%lld,\"max\":%d,\"experimental\":%s}", q ? "," : "", cons_hash[q],
                          CONS[q].key, qty[q] < 0 ? 0 : qty[q], CONS[q].most, CONS[q].exp ? "true" : "false");
        gj_buf_puts(out, "]}");
    }
    gj_buf_puts(out, "]}");
    if (ok) invs_free(&s);
    return 0;
}
