/* Garage inventory view: Lucia's inventory 0 (every vehicle and property of both characters) read and checked the
 * way Save Garage garage.py _rows/_view/_context read it.
 * Port of Save Garage garage.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the
 * additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

#define K_INVS "$0x789bdd41"
#define K_INV_ID "$0x3e226822"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
#define K_G "$0xb4bfeab1"
#define K_P "$0xc5730137"
#define K_I "$0xbe8e255c"
#define K_S "$0x12ae4287"
#define K_Q "$0xe3fead7a"
#define K_F "$0x63b44f39"
#define LUCIA 0xc0000002u

static const char *const LISTS[5] = {"$0xfc8f2620", "$0x6ebbccb1", "$0xc500ddf4", "$0x9098d12e", "$0x1085013f"};
static const char *const MAIN_COLUMNS[6] = {K_G, K_P, K_I, K_S, K_Q, K_F};
static const char *const VEH_EXTRA[VC_N] = {"$0x3ac987de", "$0xc63eb2eb", "$0x851442d9", "$0xb3d46c50", "$0xa5a2cfed",
                                            "$0xd65b1f97", "$0x28ce0fff", "$0xfb1eff6a", "$0xb4ca9f4d", "$0xa0481ea1",
                                            "$0xcba9e511", "$0x953769aa", "$0x6a775761"};

static uint32_t PROPERTY_STORAGE, IMPOUND_STORAGE, EXCLUSIVE, S_PROPERTY;

static void init_hashes(void) {
    if (PROPERTY_STORAGE) return;
    PROPERTY_STORAGE = g6_joaat("property_storage");
    IMPOUND_STORAGE = g6_joaat("property_storage_impound");
    EXCLUSIVE = g6_joaat("vehicle_storage_exclusive");
    S_PROPERTY = g6_joaat("slotid_property");
}

void gg_view_free(gg_view_t *v) {
    free(v->items); free(v->parents); free(v->rows); free(v->by_guid); free(v->kids); free(v->owned); free(v->veh);
    free(v->guids_all); free(v->serials_all); free(v->keys_all);
    memset(v, 0, sizeof *v);
}

/* A typed int column ({"$content":..,"$data":[ints]}) or a bare true/false list. 0 ok, -1 not that shape. */
typedef struct { long long *v; size_t n; gj_span data; int is_bool; } colv_t;

static int read_col(const uint8_t *t, size_t n, gj_span val, int bools, int loose, colv_t *c) {
    memset(c, 0, sizeof *c);
    if (bools) {
        if (t[val.s] != '[') return -1;
        gj_span inner = {val.s + 1, val.e - 1};
        size_t pos = inner.s, cap = 0;
        gj_span tok;
        int r;
        while ((r = gj_next_token(t, n, &pos, inner.e, &tok)) == 1) {
            if (c->n == cap) {
                cap = cap ? cap * 2 : 64;
                long long *p = realloc(c->v, cap * sizeof *p);
                if (!p) return -1;
                c->v = p;
            }
            if (gj_tok_raw_eq(t, tok, "true")) c->v[c->n++] = 1;
            else if (gj_tok_raw_eq(t, tok, "false")) c->v[c->n++] = 0;
            else return -1;
        }
        if (r < 0) return -1;
        c->data = inner;
        c->is_bool = 1;
        return 0;
    }
    if (t[val.s] == '[') {
        if (!loose) return -1;
        size_t cnt = 0;
        if (gj_array_len(t, n, val.s, &cnt) < 0) return -1;
        c->n = cnt;
        c->is_bool = 1;
        c->data.s = val.s + 1;
        c->data.e = val.e - 1;
        return 0;
    }
    if (t[val.s] != '{') return -1;
    int have = 0;
    for (size_t i = 0;; i++) {
        gj_span k, x;
        int r = gj_member_n(t, n, val.s, i, &k, &x);
        if (r < 0) return -1;
        if (r == 1) break;
        if (gg_key_is(t, k, "$data")) {
            if (t[x.s] != '[') return -1;
            c->data.s = x.s + 1;
            c->data.e = x.e - 1;
            have = 1;
        } else if (!gg_key_is(t, k, "$content") && !loose) {
            return -1;
        }
    }
    if (have) {
        if (loose) {
            size_t cnt = 0;
            if (gj_array_len(t, n, c->data.s - 1, &cnt) < 0) return -1;
            c->n = cnt;
            return 0;
        }
        if (gg_ints(t, n, c->data, &c->v, &c->n) < 0) return -1;
    }
    return 0;
}

static int cmp_guid_ctx_rows;
static const gg_row_t *SORT_ROWS;
static int cmp_by_guid(const void *a, const void *b) {
    long long x = SORT_ROWS[*(const size_t *)a].guid, y = SORT_ROWS[*(const size_t *)b].guid;
    return x < y ? -1 : x > y;
}
static int cmp_by_parent(const void *a, const void *b) {
    size_t i = *(const size_t *)a, j = *(const size_t *)b;
    long long x = SORT_ROWS[i].parent_guid, y = SORT_ROWS[j].parent_guid;
    if (x != y) return x < y ? -1 : 1;
    return i < j ? -1 : i > j;
}
static int cmp_ll(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

long gg_find_guid(const gg_view_t *v, long long guid) {
    size_t lo = 0, hi = v->n_rows;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        long long g = v->rows[v->by_guid[mid]].guid;
        if (g == guid) return (long)v->by_guid[mid];
        if (g < guid) lo = mid + 1; else hi = mid;
    }
    return -1;
}

void gg_kids(const gg_view_t *v, long long guid, size_t *first, size_t *count) {
    size_t lo = 0, hi = v->n_rows;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (v->rows[v->kids[mid]].parent_guid < guid) lo = mid + 1; else hi = mid;
    }
    size_t e = lo;
    while (e < v->n_rows && v->rows[v->kids[e]].parent_guid == guid) e++;
    *first = lo;
    *count = e - lo;
}

const gg_owned_t *gg_owned(const gg_view_t *v, uint32_t pid) {
    for (size_t i = 0; i < v->n_owned; i++) if (v->owned[i].pid == pid) return &v->owned[i];
    return NULL;
}

static int push_u64(uint64_t **a, size_t *n, size_t *cap, uint64_t x) {
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 1024;
        uint64_t *p = realloc(*a, *cap * sizeof *p);
        if (!p) return -1;
        *a = p;
    }
    (*a)[(*n)++] = x;
    return 0;
}
static int push_u32(uint32_t **a, size_t *n, size_t *cap, uint32_t x) {
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 256;
        uint32_t *p = realloc(*a, *cap * sizeof *p);
        if (!p) return -1;
        *a = p;
    }
    (*a)[(*n)++] = x;
    return 0;
}

/* GUIDs, ParentGuids, serials and keys of one other inventory (garage._context: whatever is there, loosely). */
static int scan_inventory(const uint8_t *t, size_t n, gj_span iv, gg_view_t *v, size_t *cg, size_t *cs, size_t *ck) {
    if (t[iv.s] != '{') return 0;
    for (int l = 0; l < 5; l++) {
        gj_span lv, cv;
        if (gj_member(t, n, iv.s, LISTS[l], &lv) != 0 || t[lv.s] != '{') continue;
        const char *want[3] = {K_G, VEH_EXTRA[VC_SERIAL], VEH_EXTRA[VC_KEY]};
        for (int w = 0; w < (l == 1 ? 3 : 1); w++) {
            if (gj_member(t, n, lv.s, want[w], &cv) != 0 || t[cv.s] != '{') continue;
            gj_span d;
            if (gj_member(t, n, cv.s, "$data", &d) != 0 || t[d.s] != '[') continue;
            gj_span inner = {d.s + 1, d.e - 1};
            size_t pos = inner.s;
            gj_span tok;
            while (gj_next_token(t, n, &pos, inner.e, &tok) == 1) {
                long long x;
                if (t[tok.s] == '"' || gj_tok_raw_eq(t, tok, "true") || gj_tok_raw_eq(t, tok, "false")) continue;
                if (gj_i64(t, tok, &x) < 0) {
                    long long *one = NULL;
                    size_t c1 = 0;
                    gj_span s1 = tok;
                    if (gg_ints(t, n, s1, &one, &c1) < 0 || c1 != 1) { free(one); continue; }
                    x = one[0];
                    free(one);
                }
                if (w == 0) push_u64(&v->guids_all, &v->n_guids_all, cg, (uint64_t)x);
                else if (w == 1) push_u32(&v->serials_all, &v->n_serials_all, cs, (uint32_t)x);
                else push_u32(&v->keys_all, &v->n_keys_all, ck, (uint32_t)x);
            }
        }
    }
    gj_span pv, d;
    if (gj_member(t, n, iv.s, K_PARENTS, &pv) == 0 && t[pv.s] == '{' && gj_member(t, n, pv.s, "$data", &d) == 0 &&
        t[d.s] == '[') {
        long long *vals = NULL;
        size_t c = 0;
        gj_span inner = {d.s + 1, d.e - 1};
        if (gg_ints(t, n, inner, &vals, &c) == 0)
            for (size_t i = 0; i < c; i++) push_u64(&v->guids_all, &v->n_guids_all, cg, (uint64_t)vals[i]);
        free(vals);
    }
    return 0;
}

int gg_view(const uint8_t *t, size_t n, gg_view_t *v, char *err, size_t err_sz) {
    init_hashes();
    memset(v, 0, sizeof *v);
    v->t = t;
    v->n = n;
    colv_t cols[5][24];
    memset(cols, 0, sizeof cols);
    int rc = -1;
    const char *code = "garage_layout";
#define BAD(c) do { code = (c); goto out; } while (0)
    if (g6_payload_span(t, n, GG_SEC_INV, &v->payload) < 0 || t[v->payload.s] != '{') BAD("garage_layout");
    if (gj_member(t, n, v->payload.s, K_INVS, &v->invs) != 0 || t[v->invs.s] != '[') BAD("garage_layout");
    size_t ninv = 0;
    if (gj_array_len(t, n, v->invs.s, &ninv) < 0 || !ninv) BAD("garage_layout");
    v->n_invs = (int)ninv;
    if (gj_array_n(t, n, v->invs.s, 0, &v->inv0) != 0 || t[v->inv0.s] != '{') BAD("garage_layout");
    gj_span idv, itv, pav;
    if (gj_member(t, n, v->inv0.s, K_INV_ID, &idv) != 0) BAD("garage_layout");
    for (int l = 0; l < 5; l++) if (gj_member(t, n, v->inv0.s, LISTS[l], &v->lists[l].span) != 0) BAD("garage_layout");
    if (gj_member(t, n, v->inv0.s, K_ITEMS, &itv) != 0 || gj_member(t, n, v->inv0.s, K_PARENTS, &pav) != 0)
        BAD("garage_layout");
    {
        double dv;
        int isint;
        long long iv;
        if (t[idv.s] == '"' || g6_tok_num(t, idv, &dv, &isint, &iv) < 0 || !isint || ((uint32_t)iv & GG_M32) != LUCIA)
            BAD("garage_layout");
    }
    /* main and vehicle lists: exactly MAIN_COLUMNS / VEH_COLUMNS, in order */
    for (int l = 0; l < 5; l++) {
        gg_list_t *L = &v->lists[l];
        if (t[L->span.s] != '{') BAD("garage_layout");
        for (size_t i = 0;; i++) {
            gj_span k, x;
            int r = gj_member_n(t, n, L->span.s, i, &k, &x);
            if (r < 0) BAD("garage_layout");
            if (r == 1) break;
            if (L->ncols >= 24 || k.e - k.s >= 16) BAD("garage_layout");
            memcpy(L->keys[L->ncols], t + k.s, k.e - k.s);
            L->keys[L->ncols][k.e - k.s] = 0;
            L->val[L->ncols] = x;
            L->ncols++;
        }
        for (int c = 0; c < 6; c++) {
            int hit = 0;
            for (int j = 0; j < L->ncols; j++) hit |= !strcmp(L->keys[j], MAIN_COLUMNS[c]);
            if (!hit) BAD("garage_layout");
        }
    }
    if (v->lists[0].ncols != 6) BAD("garage_layout");
    for (int c = 0; c < 6; c++) if (strcmp(v->lists[0].keys[c], MAIN_COLUMNS[c])) BAD("garage_layout");
    if (v->lists[1].ncols != 6 + VC_N) BAD("garage_layout");
    for (int c = 0; c < 6; c++) if (strcmp(v->lists[1].keys[c], MAIN_COLUMNS[c])) BAD("garage_layout");
    for (int c = 0; c < VC_N; c++) if (strcmp(v->lists[1].keys[6 + c], VEH_EXTRA[c])) BAD("garage_layout");
    /* columns (_rows/_column) */
    for (int l = 0; l < 5; l++) {
        gg_list_t *L = &v->lists[l];
        for (int c = 0; c < L->ncols; c++) {
            int main_col = 0;
            for (int m = 0; m < 6; m++) main_col |= !strcmp(L->keys[c], MAIN_COLUMNS[m]);
            int strict = main_col || l < 2;
            int bools = strict && (!strcmp(L->keys[c], K_F) || !strcmp(L->keys[c], VEH_EXTRA[VC_X95]));
            if (read_col(t, n, L->val[c], bools, !strict, &cols[l][c]) < 0) BAD("garage_layout");
            L->data[c] = cols[l][c].data;
            L->is_bool[c] = cols[l][c].is_bool;
        }
        L->n = cols[l][0].n;     /* GUIDs are column 0 in every list checked here (MAIN_COLUMNS first) */
        size_t gi = 0;
        for (int c = 0; c < L->ncols; c++) if (!strcmp(L->keys[c], K_G)) gi = (size_t)c;
        L->n = cols[l][gi].n;
        for (int c = 0; c < L->ncols; c++) if (cols[l][c].n != L->n) BAD("garage_layout");
    }
    {
        colv_t ci, cp;
        if (read_col(t, n, itv, 0, 0, &ci) < 0) BAD("garage_layout");
        v->items = ci.v; v->n_items = ci.n; v->items_val = itv; v->items_data = ci.data;
        if (read_col(t, n, pav, 0, 0, &cp) < 0) BAD("garage_layout");
        v->parents = cp.v; v->n_parents = cp.n; v->parents_val = pav; v->parents_data = cp.data;
    }
    size_t total = 0;
    for (int l = 0; l < 5; l++) total += v->lists[l].n;
    if (!v->n_items || !v->n_parents || !v->lists[0].n) BAD("garage_layout");
    v->rows = calloc(total + 1, sizeof *v->rows);
    if (!v->rows) BAD("out of memory");
    for (int l = 0; l < 5; l++) {
        gg_list_t *L = &v->lists[l];
        int ix[6 + VC_N];
        for (int c = 0; c < 6 + VC_N; c++) ix[c] = -1;
        for (int c = 0; c < L->ncols; c++) {
            for (int m = 0; m < 6; m++) if (!strcmp(L->keys[c], MAIN_COLUMNS[m])) ix[m] = c;
            if (l == 1) for (int m = 0; m < VC_N; m++) if (!strcmp(L->keys[c], VEH_EXTRA[m])) ix[6 + m] = c;
        }
        /* GUID, parent, item, slot must be ints (main columns are strict in every list) */
        for (size_t i = 0; i < L->n; i++) {
            gg_row_t *r = &v->rows[v->n_rows++];
            r->list = l + 1;
            r->pos = i;
            if (!cols[l][ix[0]].v || !cols[l][ix[1]].v || !cols[l][ix[2]].v || !cols[l][ix[3]].v) BAD("garage_layout");
            r->guid = cols[l][ix[0]].v[i];
            r->parent = cols[l][ix[1]].v[i];
            r->item = (uint32_t)cols[l][ix[2]].v[i];
            r->slot = (uint32_t)cols[l][ix[3]].v[i];
            r->qty = cols[l][ix[4]].v ? cols[l][ix[4]].v[i] : 0;
            r->eq = cols[l][ix[5]].v ? (int)cols[l][ix[5]].v[i] : 0;
            if (l == 1) for (int m = 0; m < VC_N; m++) r->cols[m] = cols[l][ix[6 + m]].v[i];
        }
    }
    /* unique GUIDs and ParentGuids, Items == every row once, parents in range and known, every parent used */
    {
        long long *g = malloc(sizeof(long long) * (v->n_rows + 1));
        long long *p = malloc(sizeof(long long) * (v->n_parents + 1));
        long long *it = malloc(sizeof(long long) * (v->n_items + 1));
        long long *ex = malloc(sizeof(long long) * (v->n_rows + 1));
        if (!g || !p || !it || !ex) { free(g); free(p); free(it); free(ex); BAD("out of memory"); }
        for (size_t i = 0; i < v->n_rows; i++) {
            g[i] = v->rows[i].guid;
            ex[i] = (long long)((v->rows[i].pos << 4) | (size_t)v->rows[i].list);
        }
        memcpy(p, v->parents, sizeof(long long) * v->n_parents);
        memcpy(it, v->items, sizeof(long long) * v->n_items);
        qsort(g, v->n_rows, sizeof *g, cmp_ll);
        qsort(p, v->n_parents, sizeof *p, cmp_ll);
        qsort(it, v->n_items, sizeof *it, cmp_ll);
        qsort(ex, v->n_rows, sizeof *ex, cmp_ll);
        int dup = 0;
        for (size_t i = 1; i < v->n_rows; i++) dup |= g[i] == g[i - 1];
        for (size_t i = 1; i < v->n_parents; i++) dup |= p[i] == p[i - 1];
        int items_bad = v->n_items != v->n_rows;
        for (size_t i = 0; !items_bad && i < v->n_rows; i++) items_bad = it[i] != ex[i];
        free(p); free(it); free(ex);
        if (dup || items_bad) { free(g); BAD("inventory_damaged"); }
        unsigned char *used = calloc(v->n_parents + 1, 1);
        if (!used) { free(g); BAD("out of memory"); }
        for (size_t i = 0; i < v->n_rows; i++) {
            gg_row_t *r = &v->rows[i];
            if (r->parent < 0 || (size_t)r->parent >= v->n_parents ||
                !bsearch(&v->parents[r->parent], g, v->n_rows, sizeof *g, cmp_ll)) {
                free(g); free(used); BAD("inventory_damaged");
            }
            used[r->parent] = 1;
            r->parent_guid = v->parents[r->parent];
        }
        free(g);
        for (size_t i = 0; i < v->n_parents; i++) if (!used[i]) { free(used); BAD("inventory_damaged"); }
        free(used);
    }
    v->by_guid = malloc(sizeof(size_t) * (v->n_rows + 1));
    v->kids = malloc(sizeof(size_t) * (v->n_rows + 1));
    if (!v->by_guid || !v->kids) BAD("out of memory");
    for (size_t i = 0; i < v->n_rows; i++) v->by_guid[i] = v->kids[i] = i;
    SORT_ROWS = v->rows;
    qsort(v->by_guid, v->n_rows, sizeof(size_t), cmp_by_guid);
    qsort(v->kids, v->n_rows, sizeof(size_t), cmp_by_parent);
    /* the three storages, each exactly once in the main list */
    {
        uint32_t want[3] = {PROPERTY_STORAGE, IMPOUND_STORAGE, EXCLUSIVE};
        size_t *dst[3] = {&v->storage, &v->impound, &v->exclusive};
        for (int w = 0; w < 3; w++) {
            int c = 0;
            for (size_t i = 0; i < v->n_rows; i++)
                if (v->rows[i].list == 1 && v->rows[i].item == want[w]) { *dst[w] = i; c++; }
            if (c != 1) BAD("garage_layout");
        }
    }
    /* owned properties with their containers and garages */
    v->owned = calloc(v->n_rows + 1, sizeof *v->owned);
    if (!v->owned) BAD("out of memory");
    for (size_t i = 0; i < v->n_rows; i++) {
        gg_row_t *r = &v->rows[i];
        if (r->list != 1 || r->slot != S_PROPERTY ||
            (r->parent_guid != v->rows[v->storage].guid && r->parent_guid != v->rows[v->impound].guid))
            continue;
        gg_owned_t *o = NULL;
        for (size_t k = 0; k < v->n_owned; k++) if (v->owned[k].pid == r->item) o = &v->owned[k];
        if (!o) o = &v->owned[v->n_owned++];     /* a dict: a later row of the same item replaces the first */
        memset(o, 0, sizeof *o);
        o->pid = r->item;
        o->row = i;
        size_t f, c;
        gg_kids(v, r->guid, &f, &c);
        /* sorted by GUID */
        size_t tmp[64];
        size_t nc = c < 64 ? c : 64;
        for (size_t k = 0; k < nc; k++) tmp[k] = v->kids[f + k];
        for (size_t a = 1; a < nc; a++)
            for (size_t b = a; b > 0 && v->rows[tmp[b]].guid < v->rows[tmp[b - 1]].guid; b--) {
                size_t x = tmp[b]; tmp[b] = tmp[b - 1]; tmp[b - 1] = x;
            }
        for (size_t k = 0; k < nc && o->n_cont < 8; k++) {
            gg_cont_t *ct = &o->cont[o->n_cont++];
            ct->row = tmp[k];
            ct->garage = -1;
            size_t f2, c2;
            gg_kids(v, v->rows[tmp[k]].guid, &f2, &c2);
            for (size_t q = 0; q < c2; q++) {
                if (v->rows[v->kids[f2 + q]].list != 1) continue;
                ct->n_garages++;
                ct->garage = (int)v->kids[f2 + q];
            }
            if (ct->n_garages != 1) ct->garage = -1;
        }
        const g6g_property_t *p = gg_property(r->item);
        int ok = p != NULL && (int)c == p->n_cont && c <= 8;
        for (int k = 0; ok && k < p->n_cont; k++) {
            const gg_cont_t *ct = &o->cont[k];
            const gg_row_t *cr = &v->rows[ct->row];
            uint32_t gitem = ct->garage >= 0 ? v->rows[ct->garage].item : 0xffffffffu;
            ok = cr->item == p->cont[k].cont && cr->slot == p->cont[k].cslot && gitem == p->cont[k].gitem &&
                 ct->n_garages == (p->cont[k].gitem != 0xffffffffu ? 1 : 0);
        }
        o->shape_ok = ok;
    }
    v->veh = malloc(sizeof(size_t) * (v->n_rows + 1));
    if (!v->veh) BAD("out of memory");
    for (size_t i = 0; i < v->n_rows; i++) if (v->rows[i].list == 2) v->veh[v->n_veh++] = i;
    v->own_hi = (uint32_t)((uint64_t)v->rows[v->storage].guid >> 32);
    /* every inventory: GUIDs, ParentGuids, serials, keys */
    {
        size_t cg = 0, cs = 0, ck = 0;
        for (size_t k = 0; k < ninv; k++) {
            gj_span iv;
            if (gj_array_n(t, n, v->invs.s, k, &iv) != 0) BAD("garage_layout");
            scan_inventory(t, n, iv, v, &cg, &cs, &ck);
        }
    }
    rc = 0;
out:
    for (int l = 0; l < 5; l++) for (int c = 0; c < 24; c++) free(cols[l][c].v);
    if (rc < 0) {
        /* items/parents arrays belong to v now */
        gg_view_free(v);
        return gg_fail(err, err_sz, code);
    }
    (void)cmp_guid_ctx_rows;
    return 0;
#undef BAD
}
