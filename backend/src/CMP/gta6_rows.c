/* Inventory rows for GTA VI story saves: the shared "add rows" engine and the
 * missing-ammo feature built on it.
 *
 * Port of Save Garage guns.py (_view, _column, _inventories), items.py
 * (_console, _layout, _edit, _verify, _append_column), featurelib.typed_append
 * and ammo.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3
 * with the additional terms in its NOTICE; see GTA6-NOTICE.txt).
 *
 * Inventory section d3f59a5e: {"$0x7a47cb05":{"$0xd3f59a5e":{..."$0x789bdd41":[inv,...]}}}.
 * Each inventory has five lists (main, vehicles, weapons, wardrobe, character),
 * each a set of parallel columns (typed arrays {"$content":..,"$data":[..]} or,
 * for true/false, bare lists), plus Items ((pos << 4) | list), ParentGuids and
 * OwnedWeaponsHistory. New rows are appended to every column of their list,
 * column by column; nothing is re-serialised. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"

#define SEC_INVENTORY 0xd3f59a5eU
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

#define ROOT_ITEM 1328661203U
#define CONTAINER 2049686053U
#define CONTAINER_SLOT 1610159611U
#define AMMO_SLOT 2953934914U
#define ITEM_MAX 5492
#define ITEM_HEADROOM 300
#define MAX_COLS 40

static const char *const LISTS[5] = {"$0xfc8f2620", "$0x6ebbccb1", "$0xc500ddf4", "$0x9098d12e", "$0x1085013f"};
static const char *const MAIN_COLUMNS[6] = {K_G, K_P, K_I, K_S, K_Q, K_F};
static const char *const WEAPON_COLUMNS[14] = {K_G, K_P, K_I, K_S, K_Q, K_F, "$0x4b22373a", "$0xc0251e62",
                                               "$0x73d707b5", "$0xce559722", "$0x37cd3fc1", "$0xc84eb3e9",
                                               "$0x0882cd47", "$0x590ad213"};
static const char *const BOOL_COLUMNS[4] = {"$0xc84eb3e9", "$0x0882cd47", K_F, "$0x590ad213"};
static const uint32_t INVENTORY_ID[2] = {3221225474U, 3221225475U};
static const uint32_t ROOT_SLOT[2] = {3735493626U, 3497820045U};
static const char *const WHO[2] = {"lucia", "jason"};

/* ammo.py ORDER: standard, special, non-lethal. */
typedef struct { uint32_t item; const char *type; int full; const char *label; int special; int nonlethal; } ammo_kind_t;
static const ammo_kind_t AMMO_KINDS[] = {
    {0x743d4f54U, "pistol", 100, "Pistol ammo", 0, 0}, {0x64356159U, "revolver", 100, "Revolver ammo", 0, 0},
    {0x6c7d23b8U, "smg", 300, "SMG ammo", 0, 0}, {0x0d05319fU, "rifle", 300, "Assault rifle ammo", 0, 0},
    {0x90083d3bU, "shotgun", 100, "Shotgun ammo", 0, 0}, {0x4c98087bU, "sniper", 80, "Sniper rifle ammo", 0, 0},
    {0x7bcb8955U, "marksman", 120, "Tactical rifle ammo", 0, 0}, {0x6aa1343fU, "mg", 200, "Machine gun ammo", 0, 0},
    {0x9fc5c882U, "minigun", 300, "Minigun ammo", 0, 0}, {0x0fbfda6fU, "sporting", 200, "Small game rifle ammo", 0, 0},
    {0x57bd498fU, "launched_grenade", 12, "Grenade launcher ammo", 1, 0}, {0x171f0cf9U, "special_flare", 6, "Flare gun ammo", 1, 0},
    {0x7ee6caa1U, "special_stun", 12, "Coil Shocker charge", 1, 0}, {0x96a68870U, "launched_rpg", 5, "RPG ammo", 1, 0},
    {0x785b097bU, "speargun", 10, "Speargun ammo", 1, 0}, {0xc2a7045aU, "pistol_rubber", 100, "Rubber pistol ammo", 0, 1},
    {0x30240037U, "rifle_rubber", 300, "Rubber assault rifle ammo", 0, 1},
    {0x8328416bU, "sniper_non_lethal", 80, "Sniper rifle non-lethal ammo", 0, 1},
};
#define N_AMMO ((int)(sizeof AMMO_KINDS / sizeof AMMO_KINDS[0]))

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static int key_is(const uint8_t *t, gj_span k, const char *lit) {
    size_t n = strlen(lit);
    return (size_t)(k.e - k.s) == n && !memcmp(t + k.s, lit, n);
}

static int member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val) {
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj, i, &k, &v);
        if (r != 0) return -1;
        if (key_is(t, k, key)) { *val = v; return 0; }
    }
}

/* ---- columns ---- */

typedef struct {
    char key[16];
    int is_bool;      /* bare true/false list */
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
    gj_span span;
    uint32_t inv_id;
    list_t lists[5];
    long long *items; size_t n_items; gj_span items_span, items_data;
    long long *parents; size_t n_parents; gj_span parents_span, parents_data;
    uint32_t *history; size_t n_history;
    int n_members;
    char member_keys[24][16];
} inv_t;

static void col_free(col_t *c) { free(c->v); c->v = NULL; c->n = 0; }

static void inv_free(inv_t *v) {
    for (int l = 0; l < 5; l++) for (int c = 0; c < v->lists[l].ncols; c++) col_free(&v->lists[l].cols[c]);
    free(v->items); free(v->parents); free(v->history);
    memset(v, 0, sizeof *v);
}

static int is_bool_col(const char *key) {
    for (int i = 0; i < 4; i++) if (!strcmp(BOOL_COLUMNS[i], key)) return 1;
    return 0;
}

/* Typed array {"$content":..,"$data":[ints]} (or bare bool list): values + spans. */
static int read_column(const uint8_t *t, size_t n, gj_span v, int bools, col_t *c, int strict) {
    c->span = v;
    c->data.s = c->data.e = 0;
    c->v = NULL; c->n = 0;
    if (bools) {
        if (t[v.s] != '[') return -1;
        size_t cnt = 0;
        if (gj_array_len(t, n, v.s, &cnt) < 0) return -1;
        c->v = malloc(sizeof(long long) * (cnt + 1));
        if (!c->v) return -1;
        for (size_t i = 0; i < cnt; i++) {
            gj_span el;
            if (gj_array_n(t, n, v.s, i, &el) != 0) return -1;
            if (gj_tok_raw_eq(t, el, "true")) c->v[i] = 1;
            else if (gj_tok_raw_eq(t, el, "false")) c->v[i] = 0;
            else return -1;
        }
        c->n = cnt;
        c->is_bool = 1;
        return 0;
    }
    if (t[v.s] == '[') {   /* other lists' own bare columns: only their length matters */
        if (strict) return -1;
        size_t cnt = 0;
        if (gj_array_len(t, n, v.s, &cnt) < 0) return -1;
        c->v = calloc(cnt + 1, sizeof(long long));
        c->n = cnt;
        c->is_bool = 1;
        return 0;
    }
    if (t[v.s] != '{') return -1;
    for (size_t i = 0;; i++) {
        gj_span k, val;
        int r = gj_member_n(t, n, v.s, i, &k, &val);
        if (r < 0) return -1;
        if (r == 1) break;
        if (key_is(t, k, "$data")) {
            if (t[val.s] != '[') return -1;
            c->data = val;
        } else if (!key_is(t, k, "$content")) {
            return -1;
        }
    }
    if (c->data.e) {
        size_t cnt = 0;
        if (gj_array_len(t, n, c->data.s, &cnt) < 0) return -1;
        c->v = malloc(sizeof(long long) * (cnt + 1));
        if (!c->v) return -1;
        for (size_t i = 0; i < cnt; i++) {
            gj_span el;
            if (gj_array_n(t, n, c->data.s, i, &el) != 0 || gj_i64(t, el, &c->v[i]) < 0) {
                if (strict) return -1;
                c->v[i] = 0;
            }
        }
        c->n = cnt;
    }
    return 0;
}

static col_t *col_find(list_t *l, const char *key) {
    for (int i = 0; i < l->ncols; i++) if (!strcmp(l->cols[i].key, key)) return &l->cols[i];
    return NULL;
}

/* guns._inventories + guns._view's structural checks (the rules every edit keeps). */
static int read_inventory(const uint8_t *t, size_t n, gj_span iv, int who, inv_t *out) {
    memset(out, 0, sizeof *out);
    out->span = iv;
    if (t[iv.s] != '{') return -1;
    int have_lists = 0, have_id = 0, have_items = 0, have_parents = 0, have_hist = 0;
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, iv.s, i, &k, &v);
        if (r < 0) return -1;
        if (r == 1) break;
        if (out->n_members < 24 && (size_t)(k.e - k.s) < 16) {
            memcpy(out->member_keys[out->n_members], t + k.s, k.e - k.s);
            out->member_keys[out->n_members][k.e - k.s] = 0;
        }
        out->n_members++;
        if (key_is(t, k, K_INV_ID)) {
            long long id = 0;
            if (gj_i64(t, v, &id) < 0) return -1;
            out->inv_id = (uint32_t)id;
            have_id = 1;
        } else if (key_is(t, k, K_ITEMS)) {
            col_t c;
            memset(&c, 0, sizeof c);
            if (read_column(t, n, v, 0, &c, 1) < 0) { col_free(&c); return -1; }
            out->items = c.v; out->n_items = c.n; out->items_span = v; out->items_data = c.data;
            have_items = 1;
        } else if (key_is(t, k, K_PARENTS)) {
            col_t c;
            memset(&c, 0, sizeof c);
            if (read_column(t, n, v, 0, &c, 1) < 0) { col_free(&c); return -1; }
            out->parents = c.v; out->n_parents = c.n; out->parents_span = v; out->parents_data = c.data;
            have_parents = 1;
        } else if (key_is(t, k, K_HISTORY)) {
            if (t[v.s] != '[') return -1;
            size_t cnt = 0;
            if (gj_array_len(t, n, v.s, &cnt) < 0) return -1;
            out->history = malloc(sizeof(uint32_t) * (cnt + 1));
            for (size_t h = 0; h < cnt; h++) {
                gj_span el, d;
                char buf[16];
                if (gj_array_n(t, n, v.s, h, &el) != 0 || t[el.s] != '{' || member(t, n, el.s, "$data", &d) < 0 ||
                    gj_tok_str(t, d, buf, sizeof buf) < 0 || strlen(buf) != 10 || buf[0] != '0' || buf[1] != 'x')
                    return -1;
                out->history[h] = (uint32_t)strtoul(buf + 2, NULL, 16);
                if (h && out->history[h] <= out->history[h - 1]) return -1;
            }
            out->n_history = cnt;
            have_hist = 1;
        } else {
            for (int l = 0; l < 5; l++) {
                if (!key_is(t, k, LISTS[l])) continue;
                list_t *L = &out->lists[l];
                L->span = v;
                if (t[v.s] != '{') return -1;
                for (size_t c = 0;; c++) {
                    gj_span ck, cv;
                    int rr = gj_member_n(t, n, v.s, c, &ck, &cv);
                    if (rr < 0) return -1;
                    if (rr == 1) break;
                    if (L->ncols >= MAX_COLS || (size_t)(ck.e - ck.s) >= 16) return -1;
                    col_t *col = &L->cols[L->ncols];
                    memset(col, 0, sizeof *col);
                    memcpy(col->key, t + ck.s, ck.e - ck.s);
                    col->key[ck.e - ck.s] = 0;
                    int core = !strcmp(col->key, K_G) || !strcmp(col->key, K_P) || !strcmp(col->key, K_I) ||
                               !strcmp(col->key, K_S) || !strcmp(col->key, K_Q);
                    int strict = core || l == 0 || l == 2;
                    int bools = is_bool_col(col->key) && (l == 0 || l == 2);
                    if (read_column(t, n, cv, bools, col, strict) < 0) return -1;
                    L->ncols++;
                }
                have_lists |= 1 << l;
            }
        }
    }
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

typedef struct { int list; size_t pos; long long guid; long long parent; uint32_t item, slot; long long parent_guid; } row_t;

static int cmp_ll(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

static long long *sorted_copy(const long long *v, size_t n) {
    long long *c = malloc(sizeof(long long) * (n + 1));
    if (!c) return NULL;
    if (n) memcpy(c, v, sizeof(long long) * n);
    qsort(c, n, sizeof(long long), cmp_ll);
    return c;
}

static int has_dup(const long long *sorted, size_t n) {
    for (size_t i = 1; i < n; i++) if (sorted[i] == sorted[i - 1]) return 1;
    return 0;
}

static int in_sorted(const long long *sorted, size_t n, long long x) {
    return bsearch(&x, sorted, n, sizeof(long long), cmp_ll) != NULL;
}

/* guns._view's consistency rules; fills rows and the root guid. Returns 0, -1 layout, -2 damaged. */
static int view_rows(const inv_t *v, int who, row_t **rows_out, size_t *n_out, long long *root, long long *container) {
    size_t total = 0;
    for (int l = 0; l < 5; l++) total += col_find((list_t *)&v->lists[l], K_G)->n;
    row_t *rows = malloc(sizeof(row_t) * (total + 1));
    long long *guids = malloc(sizeof(long long) * (total + 1));
    long long *want = malloc(sizeof(long long) * (total + 1));
    if (!rows || !guids || !want) { free(rows); free(guids); free(want); return -1; }
    size_t k = 0;
    for (int l = 0; l < 5; l++) {
        list_t *L = (list_t *)&v->lists[l];
        const col_t *g = col_find(L, K_G), *p = col_find(L, K_P), *it = col_find(L, K_I), *s = col_find(L, K_S);
        for (size_t i = 0; i < g->n; i++) {
            rows[k] = (row_t){l + 1, i, g->v[i], p->v[i], (uint32_t)it->v[i], (uint32_t)s->v[i], 0};
            guids[k] = g->v[i];
            want[k] = ((long long)i << 4) | (l + 1);
            k++;
        }
    }
    int rc = 0;
    qsort(guids, total, sizeof(long long), cmp_ll);
    long long *par = sorted_copy(v->parents, v->n_parents);
    long long *items = sorted_copy(v->items, v->n_items);
    if (!par || !items) rc = -1;
    if (!rc && (has_dup(guids, total) || has_dup(par, v->n_parents))) rc = -2;
    if (!rc) {   /* Items is the multiset of (pos << 4) | list */
        qsort(want, total, sizeof(long long), cmp_ll);
        if (v->n_items != total || (total && memcmp(want, items, sizeof(long long) * total))) rc = -2;
    }
    if (!rc) {   /* parent indices valid, pointing at known guids; every ParentGuids entry used */
        char *used = calloc(v->n_parents + 1, 1);
        size_t n_used = 0;
        for (size_t a = 0; a < total && !rc; a++) {
            if (rows[a].parent < 0 || (size_t)rows[a].parent >= v->n_parents) { rc = -2; break; }
            long long pg = v->parents[rows[a].parent];
            if (!in_sorted(guids, total, pg)) { rc = -2; break; }
            if (!used[rows[a].parent]) { used[rows[a].parent] = 1; n_used++; }
            rows[a].parent_guid = pg;
        }
        if (!rc && n_used != v->n_parents) rc = -2;
        free(used);
    }
    if (!rc) {
        int nroot = 0, ncont = 0;
        long long cont_parent = 0;
        for (size_t a = 0; a < total; a++) {
            if (rows[a].list == 5 && rows[a].item == ROOT_ITEM && rows[a].slot == ROOT_SLOT[who]) { nroot++; *root = rows[a].guid; }
            if (rows[a].list == 1 && rows[a].item == CONTAINER && rows[a].slot == CONTAINER_SLOT) { ncont++; *container = rows[a].guid; cont_parent = rows[a].parent_guid; }
        }
        if (nroot != 1 || ncont != 1 || cont_parent != *root) rc = -1;
    }
    free(guids); free(want); free(par); free(items);
    if (rc) { free(rows); return rc; }
    *rows_out = rows;
    *n_out = total;
    return 0;
}

/* ---- the inventories array ---- */

typedef struct {
    gj_span arr;
    size_t count;
    inv_t *inv;
} invs_t;

static void invs_free(invs_t *s) {
    if (s->inv) for (size_t i = 0; i < s->count; i++) inv_free(&s->inv[i]);
    free(s->inv);
    memset(s, 0, sizeof *s);
}

static int read_invs(const uint8_t *t, size_t n, invs_t *s, char *err, size_t err_sz) {
    memset(s, 0, sizeof *s);
    gj_span payload;
    if (g6_payload_span(t, n, SEC_INVENTORY, &payload) < 0) return fail(err, err_sz, "ammo_layout");
    if (member(t, n, payload.s, K_INVS, &s->arr) < 0 || t[s->arr.s] != '[') return fail(err, err_sz, "ammo_layout");
    if (gj_array_len(t, n, s->arr.s, &s->count) < 0 || s->count < 2 || s->count > 4096) return fail(err, err_sz, "ammo_layout");
    s->inv = calloc(s->count, sizeof(inv_t));
    if (!s->inv) return fail(err, err_sz, "out of memory");
    for (size_t i = 0; i < s->count; i++) {
        gj_span el;
        if (gj_array_n(t, n, s->arr.s, i, &el) != 0) { invs_free(s); return fail(err, err_sz, "ammo_layout"); }
        if (i < 2) {
            if (read_inventory(t, n, el, (int)i, &s->inv[i]) < 0) { invs_free(s); return fail(err, err_sz, "ammo_layout"); }
        } else {
            /* other inventories: only their GUIDs and ParentGuids (console GUID range) */
            inv_t *v = &s->inv[i];
            memset(v, 0, sizeof *v);
            v->span = el;
            gj_span pv;
            if (t[el.s] == '{' && member(t, n, el.s, K_PARENTS, &pv) == 0) {
                col_t c;
                memset(&c, 0, sizeof c);
                if (read_column(t, n, pv, 0, &c, 0) == 0) { v->parents = c.v; v->n_parents = c.n; }
            }
            for (int l = 0; l < 5; l++) {
                gj_span lv, gv;
                if (t[el.s] == '{' && member(t, n, el.s, LISTS[l], &lv) == 0 && t[lv.s] == '{' &&
                    member(t, n, lv.s, K_G, &gv) == 0) {
                    col_t *c = &v->lists[l].cols[0];
                    memset(c, 0, sizeof *c);
                    snprintf(c->key, sizeof c->key, "%s", K_G);
                    if (read_column(t, n, gv, 0, c, 0) == 0) v->lists[l].ncols = 1;
                }
            }
        }
    }
    return 0;
}

/* items._console: (high 32 bits, used set, highest low part of that console). */
typedef struct { uint64_t high; uint64_t *used; size_t n_used, cap; uint64_t low; } console_t;

static int used_has(const console_t *c, uint64_t u) {
    for (size_t i = 0; i < c->n_used; i++) if (c->used[i] == u) return 1;
    return 0;
}

static void used_add(console_t *c, uint64_t u) {
    if (c->n_used == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 1024;
        c->used = realloc(c->used, sizeof(uint64_t) * c->cap);
    }
    c->used[c->n_used++] = u;
}

static int read_console(const invs_t *s, console_t *c) {
    memset(c, 0, sizeof *c);
    long long root = 0;
    int found = 0;
    for (size_t i = 0; i < 2 && !found; i++) {
        const inv_t *v = &s->inv[i];
        for (int l = 0; l < 5 && !found; l++) {
            col_t *g = col_find((list_t *)&v->lists[l], K_G), *p = col_find((list_t *)&v->lists[l], K_P);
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
            col_t *g = col_find((list_t *)&v->lists[l], K_G);
            if (!g) continue;
            for (size_t r = 0; r < g->n; r++) used_add(c, (uint64_t)g->v[r]);
        }
        for (size_t q = 0; q < v->n_parents; q++) used_add(c, (uint64_t)v->parents[q]);
    }
    for (size_t i = 0; i < c->n_used; i++)
        if ((c->used[i] >> 32) == c->high && (c->used[i] & 0xffffffffULL) > c->low) c->low = c->used[i] & 0xffffffffULL;
    return 0;
}

static int next_guid(console_t *c, long long *out) {
    for (;;) {
        c->low++;
        if (c->low > 0xffffffffULL) return -1;
        uint64_t u = (c->high << 32) | c->low;
        if (!used_has(c, u)) { used_add(c, u); *out = (long long)u; return 0; }
    }
}

/* ---- missing ammo ---- */

typedef struct { int have[N_AMMO]; size_t n_items; long long root; int problem; } ammo_state_t;

static int ammo_index(uint32_t item) {
    for (int i = 0; i < N_AMMO; i++) if (AMMO_KINDS[i].item == item) return i;
    return -1;
}

/* ammo.py _State: existing ammo rows, each one main-list row under the root holding >= 1. */
static int ammo_state(const inv_t *v, int who, ammo_state_t *st) {
    memset(st, 0, sizeof *st);
    row_t *rows = NULL;
    size_t nr = 0;
    long long cont = 0;
    int r = view_rows(v, who, &rows, &nr, &st->root, &cont);
    if (r < 0) return r;
    const col_t *q = col_find((list_t *)&v->lists[0], K_Q);
    for (size_t k = 0; k < nr; k++) {
        int a = ammo_index(rows[k].item);
        if (a < 0 || rows[k].slot != AMMO_SLOT) continue;
        if (rows[k].list != 1 || rows[k].parent_guid != st->root || st->have[a] || q->v[rows[k].pos] < 1) { free(rows); return -1; }
        st->have[a] = 1;
    }
    st->n_items = v->n_items;
    free(rows);
    return 0;
}

static size_t item_cap(size_t n) {
    size_t cap = ITEM_MAX + ITEM_HEADROOM;
    return n > cap ? n : cap;
}

int g6_missing_ammo_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    if (g6_section((gjsav_t *)j, SEC_INVENTORY, &t, &n, &si, err, err_sz) < 0) return -1;
    invs_t s;
    int ok = read_invs(t, n, &s, err, err_sz) == 0;
    gj_buf_puts(out, "{\"characters\":[");
    for (int who = 0; who < 2; who++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\",", who ? "," : "", WHO[who]);
        ammo_state_t st;
        int r = ok ? ammo_state(&s.inv[who], who, &st) : -1;
        if (r < 0) {
            gj_buf_printf(out, "\"problem\":\"%s\",\"missing\":[]}", r == -2 ? "inventory_damaged" : "ammo_layout");
            continue;
        }
        gj_buf_printf(out, "\"problem\":null,\"items\":%zu,\"itemsFree\":%zu,\"missing\":[", st.n_items,
                      item_cap(st.n_items) - st.n_items);
        int first = 1;
        for (int a = 0; a < N_AMMO; a++) {
            if (st.have[a]) continue;
            gj_buf_printf(out, "%s{\"id\":\"%08x\",\"type\":\"%s\",\"label\":\"%s\",\"full\":%d,\"special\":%s,\"nonLethal\":%s}",
                          first ? "" : ",", AMMO_KINDS[a].item, AMMO_KINDS[a].type, AMMO_KINDS[a].label,
                          AMMO_KINDS[a].full, AMMO_KINDS[a].special ? "true" : "false",
                          AMMO_KINDS[a].nonlethal ? "true" : "false");
            first = 0;
        }
        gj_buf_puts(out, "]}");
    }
    gj_buf_puts(out, "],\"risk\":\"experimental\"}");
    if (ok) invs_free(&s);
    return 0;
}

/* Append tokens to a typed array column (featurelib.typed_append) or a bare bool list. */
static int append_column(gj_edits *ed, const uint8_t *t, gj_span col, gj_span data, int bare, const char *tokens) {
    if (bare) {
        size_t close = col.e - 1;                    /* ']' */
        int empty = (col.e - col.s) <= 2;
        return gj_edits_addf(ed, close, close, "%s%s", empty ? "" : ",", tokens);
    }
    if (data.e) {
        size_t close = data.e - 1;
        int empty = (data.e - data.s) <= 2;
        return gj_edits_addf(ed, close, close, "%s%s", empty ? "" : ",", tokens);
    }
    size_t close = col.e - 1;                        /* the typed array object's '}' */
    (void)t;
    return gj_edits_addf(ed, close, close, ",\"$data\":[%s]", tokens);
}

/* choices[who][a] = 1 to add ammo kind a for that character. */
int g6_missing_ammo_apply(gjsav_t *j, const int choices[2][32], gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    if (g6_section(j, SEC_INVENTORY, &t, &n, &si, err, err_sz) < 0) return -1;
    invs_t s;
    if (read_invs(t, n, &s, err, err_sz) < 0) return -1;
    int add[2][N_AMMO];
    int n_add[2] = {0, 0};
    ammo_state_t st[2];
    for (int who = 0; who < 2; who++) {
        memset(add[who], 0, sizeof add[who]);
        int any = 0;
        for (int a = 0; a < N_AMMO; a++) any |= choices[who][a];
        if (!any) continue;
        int r = ammo_state(&s.inv[who], who, &st[who]);
        if (r < 0) { invs_free(&s); return fail(err, err_sz, r == -2 ? "inventory_damaged" : "ammo_layout"); }
        for (int a = 0; a < N_AMMO; a++) if (choices[who][a] && !st[who].have[a]) { add[who][a] = 1; n_add[who]++; }
        if (n_add[who] && st[who].n_items + (size_t)n_add[who] > item_cap(st[who].n_items)) {
            invs_free(&s);
            return fail(err, err_sz, "item_limit: this character's inventory is full");
        }
    }
    if (!n_add[0] && !n_add[1]) { invs_free(&s); return 0; }
    console_t con;
    if (read_console(&s, &con) < 0) { invs_free(&s); return fail(err, err_sz, "ammo_layout"); }
    gj_edits ed;
    gj_edits_init(&ed);
    int rc = 0;
    /* GUIDs: Lucia's first, then Jason's (items.apply order). */
    long long guids[2][N_AMMO];
    for (int who = 0; who < 2 && !rc; who++)
        for (int a = 0; a < N_AMMO; a++)
            if (add[who][a] && next_guid(&con, &guids[who][a]) < 0) rc = fail(err, err_sz, "guid_overflow");
    for (int who = 0; who < 2 && !rc; who++) {
        if (!n_add[who]) continue;
        inv_t *v = &s.inv[who];
        /* parent index of the root (already in ParentGuids) */
        long long pidx = -1;
        for (size_t q = 0; q < v->n_parents; q++) if (v->parents[q] == st[who].root) { pidx = (long long)q; break; }
        if (pidx < 0) { rc = fail(err, err_sz, "ammo_layout"); break; }
        size_t count = col_find(&v->lists[0], K_G)->n;
        gj_buf cg, cp, ci, cs, cq, cf, items;
        gj_buf_init(&cg); gj_buf_init(&cp); gj_buf_init(&ci); gj_buf_init(&cs); gj_buf_init(&cq); gj_buf_init(&cf);
        gj_buf_init(&items);
        int first = 1;
        for (int a = 0; a < N_AMMO; a++) {
            if (!add[who][a]) continue;
            const char *sep = first ? "" : ",";
            gj_buf_printf(&cg, "%s%lld", sep, guids[who][a]);
            gj_buf_printf(&cp, "%s%lld", sep, pidx);
            gj_buf_printf(&ci, "%s%u", sep, AMMO_KINDS[a].item);
            gj_buf_printf(&cs, "%s%u", sep, AMMO_SLOT);
            gj_buf_printf(&cq, "%s%d", sep, AMMO_KINDS[a].full);
            gj_buf_printf(&cf, "%sfalse", sep);
            gj_buf_printf(&items, "%s%lld", sep, ((long long)count << 4) | 1);
            count++;
            first = 0;
        }
        list_t *L = &v->lists[0];
        gj_buf *vals[6] = {&cg, &cp, &ci, &cs, &cq, &cf};
        for (int c = 0; c < 6 && !rc; c++) {
            col_t *col = col_find(L, MAIN_COLUMNS[c]);
            gj_buf_putc(vals[c], 0);
            if (append_column(&ed, t, col->span, col->data, col->is_bool, vals[c]->data) < 0) rc = fail(err, err_sz, "out of memory");
        }
        gj_buf_putc(&items, 0);
        if (!rc && append_column(&ed, t, v->items_span, v->items_data, 0, items.data) < 0) rc = fail(err, err_sz, "out of memory");
        gj_buf_free(&cg); gj_buf_free(&cp); gj_buf_free(&ci); gj_buf_free(&cs); gj_buf_free(&cq); gj_buf_free(&cf);
        gj_buf_free(&items);
    }
    uint8_t *nt = NULL;
    size_t nl = 0;
    if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
    gj_edits_free(&ed);
    free(con.used);
    if (!rc) {
        /* read back: both inventories still pass the checks and hold the new rows at a full load */
        invs_t s2;
        char e2[64];
        if (read_invs(nt, nl, &s2, e2, sizeof e2) < 0) rc = fail(err, err_sz, "verify_failed");
        else {
            for (int who = 0; who < 2 && !rc; who++) {
                ammo_state_t a2;
                if (ammo_state(&s2.inv[who], who, &a2) < 0) { rc = fail(err, err_sz, "verify_failed"); break; }
                for (int a = 0; a < N_AMMO; a++)
                    if (n_add[who] && (add[who][a] || st[who].have[a]) && !a2.have[a]) rc = fail(err, err_sz, "verify_failed");
            }
            invs_free(&s2);
        }
    }
    if (!rc) rc = gjsav_replace(j, si, nt, nl, err, err_sz);
    free(nt);
    if (!rc && log) {
        for (int who = 0; who < 2; who++)
            for (int a = 0; a < N_AMMO; a++)
                if (add[who][a]) gj_buf_printf(log, "missing ammo: %s (%s) 0 -> %d\n", AMMO_KINDS[a].label, who ? "Jason" : "Lucia", AMMO_KINDS[a].full);
    }
    invs_free(&s);
    return rc;
}

/* Parse {"lucia": "all" | ["hex",...], "jason": ...} into choices. */
int g6_missing_ammo_parse(const uint8_t *t, size_t n, gj_span obj, int choices[2][32], char *err, size_t err_sz) {
    memset(choices, 0, sizeof(int) * 2 * 32);
    if (t[obj.s] != '{') return fail(err, err_sz, "bad_request: missingAmmo is not an object");
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj.s, i, &k, &v);
        if (r < 0) return fail(err, err_sz, "bad_request: missingAmmo is malformed");
        if (r == 1) break;
        int who = key_is(t, k, "lucia") ? 0 : (key_is(t, k, "jason") ? 1 : -1);
        if (who < 0) return fail(err, err_sz, "bad_request: missingAmmo names lucia or jason");
        if (gj_tok_streq(t, v, "all")) {
            for (int a = 0; a < N_AMMO; a++) choices[who][a] = !AMMO_KINDS[a].nonlethal;
            continue;
        }
        if (t[v.s] != '[') return fail(err, err_sz, "bad_request: missingAmmo list");
        size_t cnt = 0;
        gj_array_len(t, n, v.s, &cnt);
        for (size_t q = 0; q < cnt; q++) {
            gj_span el;
            char buf[16];
            if (gj_array_n(t, n, v.s, q, &el) != 0 || gj_tok_str(t, el, buf, sizeof buf) < 0 || strlen(buf) != 8)
                return fail(err, err_sz, "bad_request: missingAmmo id");
            int a = ammo_index((uint32_t)strtoul(buf, NULL, 16));
            if (a < 0) return fail(err, err_sz, "not_offered");
            choices[who][a] = 1;
        }
    }
    return 0;
}

/* ---- the barber hairstyle row (barber.py style_row / cut_style, items.py _remove_edit; Save Garage GPL-3.0) ---- */

#define WARDROBE_ITEM 889965687U
#define WARDROBE_SLOT 1034665895U
#define K_WEAR "$0x9dac6294"

/* Element tokens of a typed array or bare list value (items._array_tokens). */
static int value_tokens(const uint8_t *t, size_t n, gj_span v, gj_span **toks, size_t *nt, gj_span *content) {
    *toks = NULL;
    *nt = 0;
    gj_span c;
    int r = gj_data_span(t, n, v.s, &c);
    if (r < 0) return -1;
    if (content) *content = c;
    if (r == 1) return 0;                      /* typed object without "$data": empty */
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

static int row_token_ok(const uint8_t *t, gj_span s) {
    size_t i = s.s;
    if (gj_tok_raw_eq(t, s, "true") || gj_tok_raw_eq(t, s, "false")) return 1;
    if (i < s.e && t[i] == '-') i++;
    if (i >= s.e) return 0;
    for (; i < s.e; i++) if (t[i] < '0' || t[i] > '9') return 0;
    return 1;
}

static int wardrobe_guid(const uint8_t *t, size_t n, const inv_t *v, const row_t *rows, size_t nr, long long root, long long *ward) {
    /* items._State: the wardrobe list's columns exactly (G,P,I,S,Q,F,WearStatusHashes), typed as guns._column wants */
    static const char *const WCOLS[7] = {K_G, K_P, K_I, K_S, K_Q, K_F, K_WEAR};
    const list_t *L = &v->lists[3];
    if (L->ncols != 7) return -1;
    for (int c = 0; c < 7; c++) {
        if (strcmp(L->cols[c].key, WCOLS[c])) return -1;
        col_t tmp;
        memset(&tmp, 0, sizeof tmp);
        int ok = read_column(t, n, L->cols[c].span, c == 5, &tmp, 1) == 0;
        col_free(&tmp);
        if (!ok) return -1;
    }
    int found = 0;
    for (size_t i = 0; i < nr; i++)
        if (rows[i].parent_guid == root && rows[i].guid != root && rows[i].list == 1 && rows[i].item == WARDROBE_ITEM &&
            rows[i].slot == WARDROBE_SLOT) { found++; *ward = rows[i].guid; }
    return found == 1 ? 0 : -1;
}

int g6_style_cut(const uint8_t *t, size_t n, int who, const uint32_t *keep, size_t nkeep,
                 uint8_t **out, size_t *out_len, g6_style_copy_t *copy, char *why, size_t why_sz) {
    *out = NULL;
    *out_len = 0;
    memset(copy, 0, sizeof *copy);
    invs_t s;
    char e[64];
    if (read_invs(t, n, &s, e, sizeof e) < 0) { snprintf(why, why_sz, "layout"); return 0; }
    inv_t *v = &s.inv[who];
    row_t *rows = NULL;
    size_t nr = 0;
    long long root = 0, cont = 0, ward = 0;
    if (view_rows(v, who, &rows, &nr, &root, &cont) < 0 || wardrobe_guid(t, n, v, rows, nr, root, &ward) < 0) {
        free(rows); invs_free(&s);
        snprintf(why, why_sz, "layout");
        return 0;
    }
    /* _rows(st, STYLE_SLOT): main-list rows at the style slot under the wardrobe */
    size_t idx[64];
    size_t nidx = 0;
    for (size_t i = 0; i < nr && nidx < 64; i++)
        if (rows[i].slot == 0x68146fbfU && rows[i].list == 1 && rows[i].parent_guid == ward) idx[nidx++] = i;
    int kids_any = 0;
    for (size_t a = 0; a < nidx; a++)
        for (size_t i = 0; i < nr; i++)
            if (rows[i].parent_guid == rows[idx[a]].guid && rows[i].guid != rows[idx[a]].guid) kids_any = 1;
    size_t del[64];
    size_t ndel = 0;
    int rc = 0;
    if (nidx == 0) {
        snprintf(why, why_sz, "none");
        goto done;
    }
    if (nidx > 1) {                                  /* barber._several */
        if (kids_any) { snprintf(why, why_sz, "kids"); goto done; }
        long long stay = 0;
        int have_stay = 0;
        for (size_t a = 0; a < nidx && !have_stay; a++)
            for (size_t k = 0; k < nkeep; k++)
                if (rows[idx[a]].item == keep[k]) { stay = rows[idx[a]].guid; have_stay = 1; break; }
        for (size_t a = 0; a < nidx; a++) {
            if (have_stay && rows[idx[a]].guid == stay) continue;
            del[ndel++] = rows[idx[a]].pos;
            if (copy->n_items_list < 16) copy->items_list[copy->n_items_list++] = rows[idx[a]].item;
        }
        if (!ndel) { snprintf(why, why_sz, "same"); goto done; }
        copy->several = 1;
        copy->item = copy->items_list[0];
    } else {
        const row_t *r = &rows[idx[0]];
        if (kids_any) { snprintf(why, why_sz, "kids"); goto done; }
        /* the copy that puts it back byte for byte */
        const list_t *L = &v->lists[0];
        size_t ncols = (size_t)L->ncols;
        size_t len0 = 0;
        for (size_t c = 0; c < ncols; c++) {
            gj_span *tk = NULL;
            size_t nt = 0;
            if (value_tokens(t, n, L->cols[c].span, &tk, &nt, NULL) < 0) { snprintf(why, why_sz, "layout"); goto done; }
            if (c == 0) len0 = nt;
            int bad = nt != len0 || r->pos >= nt || !row_token_ok(t, tk[r->pos]) ||
                      (size_t)(tk[r->pos].e - tk[r->pos].s) >= sizeof copy->row[0];
            if (!bad) {
                memcpy(copy->row[c], t + tk[r->pos].s, tk[r->pos].e - tk[r->pos].s);
                copy->row[c][tk[r->pos].e - tk[r->pos].s] = 0;
            }
            free(tk);
            if (bad) { snprintf(why, why_sz, "layout"); goto done; }
        }
        copy->ncols = (int)ncols;
        gj_span *it = NULL;
        size_t ni = 0;
        if (value_tokens(t, n, v->items_span, &it, &ni, NULL) < 0) { snprintf(why, why_sz, "layout"); goto done; }
        long long want = ((long long)r->pos << 4) | 1;
        size_t hits = 0, at = 0;
        for (size_t i = 0; i < ni; i++) {
            long long x = 0;
            if (gj_i64(t, it[i], &x) == 0 && x == want) { hits++; at = i; }
        }
        int bad = hits != 1 || !row_token_ok(t, it[at]) || (size_t)(it[at].e - it[at].s) >= sizeof copy->entry;
        if (!bad) {
            memcpy(copy->entry, t + it[at].s, it[at].e - it[at].s);
            copy->entry[it[at].e - it[at].s] = 0;
        }
        free(it);
        if (bad) { snprintf(why, why_sz, "layout"); goto done; }
        copy->pos = r->pos;
        copy->at = at;
        copy->n = len0;
        copy->items = ni;
        copy->item = r->item;
        snprintf(copy->guid, sizeof copy->guid, "%lld", r->guid);
        for (size_t k = 0; k < nkeep; k++)
            if (keep[k] == r->item) { snprintf(why, why_sz, "same"); memset(copy, 0, sizeof *copy); goto done; }
        del[ndel++] = r->pos;
    }
    {
        /* items._remove_edit: every main-list column loses those positions, Items renumbers list 1 */
        gj_edits ed;
        gj_edits_init(&ed);
        const list_t *L = &v->lists[0];
        for (int c = 0; c < L->ncols && !rc; c++) {
            gj_span *tk = NULL, content;
            size_t nt = 0;
            if (value_tokens(t, n, L->cols[c].span, &tk, &nt, &content) < 0) { rc = -1; break; }
            if (!nt) { free(tk); continue; }
            gj_buf b;
            gj_buf_init(&b);
            int first = 1;
            for (size_t i = 0; i < nt; i++) {
                int drop = 0;
                for (size_t d = 0; d < ndel; d++) if (del[d] == i) drop = 1;
                if (drop) continue;
                if (!first) gj_buf_putc(&b, ',');
                gj_buf_put(&b, t + tk[i].s, tk[i].e - tk[i].s);
                first = 0;
            }
            if (gj_edits_add(&ed, content.s, content.e, b.data ? b.data : "", b.len) < 0) rc = -1;
            gj_buf_free(&b);
            free(tk);
        }
        gj_span *it = NULL, ic;
        size_t ni = 0;
        if (!rc && value_tokens(t, n, v->items_span, &it, &ni, &ic) < 0) rc = -1;
        if (!rc) {
            gj_buf b;
            gj_buf_init(&b);
            int first = 1;
            for (size_t i = 0; i < ni && !rc; i++) {
                long long x = 0;
                if (gj_i64(t, it[i], &x) < 0) { rc = -1; break; }
                long long ln = x & 0xf, ix = x >> 4;
                if (ln == 1) {
                    int drop = 0;
                    long long below = 0;
                    for (size_t d = 0; d < ndel; d++) {
                        if ((long long)del[d] == ix) drop = 1;
                        if ((long long)del[d] < ix) below++;
                    }
                    if (drop) continue;
                    if (!first) gj_buf_putc(&b, ',');
                    gj_buf_printf(&b, "%lld", ((ix - below) << 4) | 1);
                } else {
                    if (!first) gj_buf_putc(&b, ',');
                    gj_buf_put(&b, t + it[i].s, it[i].e - it[i].s);
                }
                first = 0;
            }
            if (!rc && gj_edits_add(&ed, ic.s, ic.e, b.data ? b.data : "", b.len) < 0) rc = -1;
            gj_buf_free(&b);
        }
        free(it);
        uint8_t *nt = NULL;
        size_t nl = 0;
        if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = -1;
        gj_edits_free(&ed);
        if (!rc) {
            /* items._remove_verify: the game's rules hold and exactly those rows are gone */
            invs_t s2;
            row_t *r2 = NULL;
            size_t n2 = 0;
            long long root2 = 0, cont2 = 0;
            if (read_invs(nt, nl, &s2, e, sizeof e) < 0) rc = -1;
            else {
                if (view_rows(&s2.inv[who], who, &r2, &n2, &root2, &cont2) < 0 || n2 + ndel != nr ||
                    col_find(&s2.inv[who].lists[0], K_G)->n + ndel != col_find(&v->lists[0], K_G)->n ||
                    s2.inv[who].n_items + ndel != v->n_items)
                    rc = -1;
                free(r2);
                invs_free(&s2);
            }
        }
        if (rc) {
            free(nt);
            snprintf(why, why_sz, "verify_failed");
        } else {
            *out = nt;
            *out_len = nl;
            copy->ok = 1;
        }
    }
done:
    free(rows);
    invs_free(&s);
    return rc;
}

/* barber.style_row: the one hairstyle row and its copy, read only ((none) copy->ok 0 with why) */
int g6_style_row(const uint8_t *t, size_t n, int who, g6_style_copy_t *copy, char *why, size_t why_sz) {
    uint8_t *out = NULL;
    size_t nl = 0;
    int rc = g6_style_cut(t, n, who, NULL, 0, &out, &nl, copy, why, why_sz);
    free(out);
    if (rc == 0 && copy->several) {
        memset(copy, 0, sizeof *copy);
        snprintf(why, why_sz, "several");
    }
    return rc;
}

/* barber.put_style: the kept hairstyle row back in its place, every token as it was. 0 written (*out set), 0 with
 * *out NULL when the row is already there, -1 restore_mismatch / verify_failed (err). */
int g6_style_put(const uint8_t *t, size_t n, int who, const g6_style_copy_t *copy, uint8_t **out, size_t *out_len,
                 char *err, size_t err_sz) {
    *out = NULL;
    *out_len = 0;
    invs_t s;
    char e[64];
    if (read_invs(t, n, &s, e, sizeof e) < 0) return fail(err, err_sz, "items_layout");
    inv_t *v = &s.inv[who];
    row_t *rows = NULL;
    size_t nr = 0;
    long long root = 0, cont = 0, ward = 0;
    int rc = 0;
    if (view_rows(v, who, &rows, &nr, &root, &cont) < 0 || wardrobe_guid(t, n, v, rows, nr, root, &ward) < 0) {
        rc = fail(err, err_sz, "items_layout");
        goto done;
    }
    {
        size_t nst = 0, at_row = 0;
        for (size_t i = 0; i < nr; i++)
            if (rows[i].slot == 0x68146fbfU && rows[i].list == 1 && rows[i].parent_guid == ward) { nst++; at_row = i; }
        if (nst) {
            char g[24];
            snprintf(g, sizeof g, "%lld", rows[at_row].guid);
            if (nst == 1 && !strcmp(g, copy->guid) && rows[at_row].item == copy->item) goto done;   /* already there */
            rc = fail(err, err_sz, "restore_mismatch: hairstyle row");
            goto done;
        }
    }
    {
        const list_t *L = &v->lists[0];
        gj_span *it = NULL, ic;
        size_t ni = 0;
        if (L->ncols != copy->ncols || value_tokens(t, n, v->items_span, &it, &ni, &ic) < 0 || ni != copy->items - 1 ||
            copy->pos >= copy->n || copy->at >= copy->items) {
            free(it);
            rc = fail(err, err_sz, "restore_mismatch: hairstyle row");
            goto done;
        }
        gj_edits ed;
        gj_edits_init(&ed);
        for (int c = 0; c < L->ncols && !rc; c++) {
            gj_span *tk = NULL, content;
            size_t nt = 0;
            if (value_tokens(t, n, L->cols[c].span, &tk, &nt, &content) < 0 || nt != copy->n - 1) {
                free(tk);
                rc = fail(err, err_sz, "restore_mismatch: hairstyle row");
                break;
            }
            gj_buf b;
            gj_buf_init(&b);
            int first = 1;
            for (size_t i = 0; i <= nt; i++) {
                if (i == copy->pos) {
                    if (!first) gj_buf_putc(&b, ',');
                    gj_buf_puts(&b, copy->row[c]);
                    first = 0;
                }
                if (i < nt) {
                    if (!first) gj_buf_putc(&b, ',');
                    gj_buf_put(&b, t + tk[i].s, tk[i].e - tk[i].s);
                    first = 0;
                }
            }
            if (!nt) {
                /* an empty column as the game writes it ({"$content":..} without "$data"): add the data */
                gj_buf_free(&b);
                gj_buf_init(&b);
                if (t[L->cols[c].span.s] == '[') gj_buf_puts(&b, copy->row[c]);
                else {
                    gj_buf_printf(&b, ",\"$data\":[%s]", copy->row[c]);
                    content.s = content.e = L->cols[c].span.e - 1;
                }
            }
            if (!rc && gj_edits_add(&ed, content.s, content.e, b.data ? b.data : "", b.len) < 0) rc = fail(err, err_sz, "out of memory");
            gj_buf_free(&b);
            free(tk);
        }
        if (!rc) {
            gj_buf b;
            gj_buf_init(&b);
            for (size_t i = 0, k = 0; i <= ni; i++) {
                if (i == copy->at) {
                    if (b.len) gj_buf_putc(&b, ',');
                    gj_buf_puts(&b, copy->entry);
                }
                if (k < ni && i < ni) {
                    long long x = 0;
                    gj_i64(t, it[k], &x);
                    if (b.len) gj_buf_putc(&b, ',');
                    if ((x & 0xf) == 1 && (x >> 4) >= (long long)copy->pos) gj_buf_printf(&b, "%lld", (((x >> 4) + 1) << 4) | 1);
                    else gj_buf_put(&b, t + it[k].s, it[k].e - it[k].s);
                    k++;
                }
            }
            if (gj_edits_add(&ed, ic.s, ic.e, b.data ? b.data : "", b.len) < 0) rc = fail(err, err_sz, "out of memory");
            gj_buf_free(&b);
        }
        free(it);
        uint8_t *nt = NULL;
        size_t nl = 0;
        if (!rc && gj_edits_apply(&ed, t, n, &nt, &nl) < 0) rc = fail(err, err_sz, "verify_failed");
        gj_edits_free(&ed);
        if (!rc) {
            /* the check: the game's rules hold, one more row, and the row is the copy's */
            invs_t s2;
            row_t *r2 = NULL;
            size_t n2 = 0;
            long long root2 = 0, cont2 = 0;
            int ok = 0;
            if (read_invs(nt, nl, &s2, e, sizeof e) == 0) {
                if (view_rows(&s2.inv[who], who, &r2, &n2, &root2, &cont2) == 0 && n2 == nr + 1 &&
                    s2.inv[who].n_items == v->n_items + 1) {
                    for (size_t i = 0; i < n2; i++) {
                        char g[24];
                        snprintf(g, sizeof g, "%lld", r2[i].guid);
                        if (r2[i].list == 1 && r2[i].pos == copy->pos && !strcmp(g, copy->guid) && r2[i].item == copy->item) ok = 1;
                    }
                }
                free(r2);
                invs_free(&s2);
            }
            if (!ok) { free(nt); rc = fail(err, err_sz, "verify_failed"); }
            else { *out = nt; *out_len = nl; }
        }
    }
done:
    free(rows);
    invs_free(&s);
    return rc;
}
