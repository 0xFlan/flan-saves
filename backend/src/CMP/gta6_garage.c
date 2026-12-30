/* Garage apply: properties, adding vehicles (plain, police looks and variants, police spec, edition cars, special
 * vehicles, standouts, ScooterBrothers calls), removing and replacing cars, plates and upgrades, written the way Save
 * Garage writes them.
 * Port of Save Garage garage.py _apply_main, _apply_removes, _plan, _build, _write_inventory, _write_records,
 * _write_record_edits, _write_unlock, _write_ledger, _plates, _upgrades, _plan_plates, _plan_upgrades and their
 * helpers (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE;
 * see GTA6-NOTICE.txt). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

#define K_INVS "$0x789bdd41"
#define K_MAIN "$0xfc8f2620"
#define K_VEH "$0x6ebbccb1"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
#define K_RECORDS "$0x74b31be3"
#define SCRIPT "$0x24d043f2"
#define K_LEDGER_WRAP "$0x45a134ec"
#define LEDGER_PENDING "$0x92a8e532"
#define LEDGER_CHECKING "$0x1e1e8a08"
#define LEDGER_SAVINGS "$0xf4a14422"
#define K_ENTRY "$0x9d8e7980"
#define K_OWNER "$0x6d0bd92f"
#define K_BALANCE "$0x818f6f6d"
#define K_TRACK_SERIAL "$0xfc9de891"
#define LUCIA 0xc0000002u
#define REAL_ESTATE 0xbde010d8u
#define REAL_ESTATE_X706 6980245290434382473LL
#define LEDGER_CAP 100
#define GUID_GAP 1000ull
#define PARKED_BITS 32
#define MAX_VEHICLES 40
#define ITEM_MAX 5492
#define ITEM_HEADROOM 300
#define AUTOSAVE_MAX 2080000u
#define TRACKER_ITEM_A 0x2650b00fu
#define TRACKER_ITEM_I 0x24532939u

static uint32_t S_AMBIENT, S_GARAGE, S_TRUNK, S_REGISTRATION, SPOT[3], GARAGE_ITEM[3], PROPERTY_STORAGE,
    VEHICLE_STORAGE_PERSONAL, VEHICLE_STORAGE_POOL = 0xd74179c5u, TRUNK_ITEM[17], STORY000, K_UNLOCK_IDS_H,
    K_UNLOCK_STATES_H;
static const uint32_t UPGRADE_ITEM_FIXED[2] = {0xd543d54bu, 0xd82793dfu};
static const uint32_t UPGRADE_WORD_FIXED[2] = {0x03b0dbd7u, 0x20d4dd0au};
static uint32_t UPGRADE_ITEM[3], UPGRADE_WORD[3];
static const char *const UPGRADE_SLOT[3] = {"induction", "transmission", "boost"};
static const char *const UPGRADE_NAME[3] = {"turbo", "transmission", "nitrous"};
static const char *const UPGRADE_LABEL[3] = {"Turbo", "Transmission", "Nitrous"};

static void init(void) {
    if (S_GARAGE) return;
    S_AMBIENT = g6_joaat("slotid_garage_container_ambient");
    S_GARAGE = g6_joaat("slotid_garage");
    S_TRUNK = g6_joaat("slotid_trunk");
    S_REGISTRATION = g6_joaat("slotid_registration");
    for (int k = 0; k < 3; k++) {
        SPOT[k] = gg_joaatf("slotid_vehicle_%d", k);
        GARAGE_ITEM[k] = gg_joaatf("garage_0%d", k + 1);
    }
    PROPERTY_STORAGE = g6_joaat("property_storage");
    VEHICLE_STORAGE_PERSONAL = g6_joaat("vehicle_storage_personal");
    int sizes[5] = {2, 4, 6, 10, 16};
    for (int i = 0; i < 5; i++) TRUNK_ITEM[sizes[i]] = gg_joaatf("vehicle_trunk_storage_%d", sizes[i]);
    STORY000 = g6_joaat("story000");
    K_UNLOCK_IDS_H = g6_joaat("UnlockItemHashArray");
    K_UNLOCK_STATES_H = g6_joaat("UnlockItemPackedDataArray");
    UPGRADE_ITEM[0] = UPGRADE_ITEM_FIXED[0];
    UPGRADE_ITEM[1] = UPGRADE_ITEM_FIXED[1];
    UPGRADE_ITEM[2] = g6_joaat("vehiclemod_nitrous_boost_basic");
    UPGRADE_WORD[0] = UPGRADE_WORD_FIXED[0];
    UPGRADE_WORD[1] = UPGRADE_WORD_FIXED[1];
    UPGRADE_WORD[2] = g6_joaat("nitrous_boost_basic");
}

static int spot_index(uint32_t slot) {
    for (int k = 0; k < 3; k++) if (SPOT[k] == slot) return k;
    return -1;
}
static int garage_capacity(uint32_t item) {
    for (int k = 0; k < 3; k++) if (GARAGE_ITEM[k] == item) return k + 1;
    return 0;
}
static int is_exp_kind(int kind) {
    return kind == PK_SAFEHOUSE || kind == PK_STORY || kind == PK_IMPOUND || kind == PK_UNAVAILABLE;
}
static int spot_order(int cap, int ambient, int i) {
    static const int o[4][3] = {{0}, {0}, {1, 0}, {0, 1, 2}};
    if (cap == 2 && ambient) return i;
    return o[cap][i];
}

static void logf_(gj_buf *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void logf_(gj_buf *log, const char *fmt, ...) {
    if (!log) return;
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (log->len) gj_buf_putc(log, ',');
    gj_buf_puts(log, b);
}

/* ---- sets of u32 / u64 (sorted arrays) ---- */
typedef struct { uint32_t *v; size_t n, cap; } set32_t;
static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}
static int set32_has(const set32_t *s, uint32_t x) {
    size_t lo = 0, hi = s->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (s->v[m] == x) return 1;
        if (s->v[m] < x) lo = m + 1; else hi = m;
    }
    return 0;
}
static int set32_add(set32_t *s, uint32_t x) {
    if (set32_has(s, x)) return 0;
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 256;
        uint32_t *p = realloc(s->v, s->cap * sizeof *p);
        if (!p) return -1;
        s->v = p;
    }
    size_t i = s->n;
    while (i > 0 && s->v[i - 1] > x) { s->v[i] = s->v[i - 1]; i--; }
    s->v[i] = x;
    s->n++;
    return 0;
}
static void set32_free(set32_t *s) { free(s->v); memset(s, 0, sizeof *s); }

/* ---- the save context (garage._context) ---- */
typedef struct { int sec; uint32_t hash; size_t pos; long long state; } unlock_hit_t;
typedef struct {
    gg_recs_t recs;
    set32_t serials, keys, rec_ids, numbers, tracked;
    unlock_hit_t *unlock; size_t n_unlock;
    uint64_t *guids; size_t n_guids;      /* every GUID in use (masked to 64 bits) */
} ctx_t;

static void ctx_free(ctx_t *c) {
    gg_recs_free(&c->recs);
    set32_free(&c->serials); set32_free(&c->keys); set32_free(&c->rec_ids); set32_free(&c->numbers);
    set32_free(&c->tracked);
    free(c->unlock);
    free(c->guids);
    memset(c, 0, sizeof *c);
}

/* every integer token of a JSON text (garage._all_ints over a parsed document), masked to 32 bits */
static void all_ints(const uint8_t *t, size_t n, set32_t *out) {
    size_t i = 0;
    while (i < n) {
        uint8_t ch = t[i];
        if (ch == '"') {
            i++;
            while (i < n && t[i] != '"') { if (t[i] == '\\') i++; i++; }
            i++;
            continue;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            size_t s = i;
            int frac = 0;
            i++;
            while (i < n && ((t[i] >= '0' && t[i] <= '9') || t[i] == '.' || t[i] == 'e' || t[i] == 'E' || t[i] == '+' ||
                             t[i] == '-')) {
                if (t[i] == '.' || t[i] == 'e' || t[i] == 'E') frac = 1;
                i++;
            }
            if (!frac) {
                char b[48];
                size_t l = i - s < 47 ? i - s : 47;
                memcpy(b, t + s, l);
                b[l] = 0;
                unsigned long long u;
                if (b[0] == '-') u = (unsigned long long)strtoll(b, NULL, 10);
                else u = strtoull(b, NULL, 10);
                set32_add(out, (uint32_t)u);
            }
            continue;
        }
        i++;
    }
}

static const uint8_t *memfind(const uint8_t *h, size_t hn, const char *needle) {
    size_t l = strlen(needle);
    if (l > hn) return NULL;
    for (size_t i = 0; i + l <= hn; i++) if (h[i] == (uint8_t)needle[0] && !memcmp(h + i, needle, l)) return h + i;
    return NULL;
}

static int ctx_load(gjsav_t *j, const gg_view_t *v, ctx_t *c, char *err, size_t err_sz) {
    memset(c, 0, sizeof *c);
    c->guids = malloc(sizeof(uint64_t) * (v->n_guids_all + 1));
    if (!c->guids) return gg_fail(err, err_sz, "out of memory");
    memcpy(c->guids, v->guids_all, sizeof(uint64_t) * v->n_guids_all);
    c->n_guids = v->n_guids_all;
    for (size_t i = 0; i < v->n_serials_all; i++) set32_add(&c->serials, v->serials_all[i]);
    for (size_t i = 0; i < v->n_keys_all; i++) set32_add(&c->keys, v->keys_all[i]);
    const uint8_t *vt;
    size_t vn;
    if (g6_section(j, GG_SEC_VEH, &vt, &vn, NULL, err, err_sz) < 0) return gg_fail(err, err_sz, "garage_layout");
    if (gg_recs(vt, vn, &c->recs, err, err_sz) < 0) return -1;
    if (!c->recs.all_dicts_with_id) return gg_fail(err, err_sz, "garage_layout");
    for (size_t i = 0; i < c->recs.count; i++) {
        gg_rec_t *r = &c->recs.r[i];
        set32_add(&c->rec_ids, (uint32_t)r->id);
        if (r->raw && r->raw_n >= 26) set32_add(&c->numbers, (uint32_t)(r->raw[24] | r->raw[25] << 8));
    }
    const uint8_t *tt;
    size_t tn;
    char e2[64];
    if (g6_section(j, GG_SEC_TRACK, &tt, &tn, NULL, e2, sizeof e2) == 0) {
        gj_span whole;
        if (gj_value(tt, tn, 0, &whole) == 0) all_ints(tt, tn, &c->tracked);
    }
    /* the unlock lists naming properties */
    char kid[16], kst[16];
    snprintf(kid, sizeof kid, "\"$0x%08x\"", K_UNLOCK_IDS_H);
    snprintf(kst, sizeof kst, "$0x%08x", K_UNLOCK_STATES_H);
    size_t cap = 0;
    for (uint32_t s = 0; s < j->n; s++) {
        const uint8_t *t = j->buf + j->off[s];
        size_t n = j->sz[s];
        if (!memfind(t, n, kid + 1 - 1) && !memfind(t, n, kid)) continue;
        gj_span pl, iv, sv, ic, sc;
        if (g6_payload_span(t, n, j->hash[s], &pl) < 0 || t[pl.s] != '{') continue;
        char kidb[16];
        snprintf(kidb, sizeof kidb, "$0x%08x", K_UNLOCK_IDS_H);
        if (gj_member(t, n, pl.s, kidb, &iv) != 0 || gj_member(t, n, pl.s, kst, &sv) != 0) continue;
        if (t[iv.s] != '{' || t[sv.s] != '{') continue;
        if (gj_data_span(t, n, iv.s, &ic) < 0 || gj_data_span(t, n, sv.s, &sc) < 0) continue;
        long long *ids = NULL, *st = NULL;
        size_t ni = 0, ns = 0;
        if ((ic.e > ic.s && gg_ints(t, n, ic, &ids, &ni) < 0) || (sc.e > sc.s && gg_ints(t, n, sc, &st, &ns) < 0) ||
            ni != ns) {
            free(ids); free(st);
            continue;
        }
        for (size_t i = 0; i < ni; i++) {
            uint32_t x = (uint32_t)ids[i];
            if (!gg_property(x)) continue;
            if (c->n_unlock == cap) {
                cap = cap ? cap * 2 : 32;
                c->unlock = realloc(c->unlock, cap * sizeof *c->unlock);
            }
            c->unlock[c->n_unlock++] = (unlock_hit_t){(int)s, x, i, st[i]};
        }
        free(ids); free(st);
    }
    return 0;
}

/* ---- garages and spots ---- */
typedef struct { uint32_t pid; int kind, ambient, capacity; long row; uint32_t item; int goff; } garage_t;

static size_t garages(const gg_view_t *v, const uint32_t *planned, size_t np, garage_t *out, size_t max) {
    size_t c = 0;
    for (size_t i = 0; i < v->n_owned; i++) {
        const gg_owned_t *o = &v->owned[i];
        const g6g_property_t *p = gg_property(o->pid);
        if (!p || !o->shape_ok || p->kind == PK_IMPOUND) continue;
        for (int k = 0; k < o->n_cont; k++) {
            int g = o->cont[k].garage;
            if (g < 0 || !garage_capacity(v->rows[g].item)) continue;
            if (c < max)
                out[c++] = (garage_t){o->pid, p->kind, v->rows[o->cont[k].row].slot == S_AMBIENT,
                                      garage_capacity(v->rows[g].item), g, v->rows[g].item, 0};
        }
    }
    for (size_t i = 0; i < np; i++) {
        const g6g_property_t *p = gg_property(planned[i]);
        if (!p || p->kind == PK_IMPOUND) continue;
        for (int k = 0; k < p->n_cont; k++)
            if (garage_capacity(p->cont[k].gitem) && c < max)
                out[c++] = (garage_t){p->id, p->kind, p->cont[k].cslot == S_AMBIENT, garage_capacity(p->cont[k].gitem), -1,
                                      p->cont[k].gitem, p->cont[k].goff};
    }
    return c;
}

typedef struct { uint32_t pid; int ambient, k; } spotkey_t;
typedef struct { spotkey_t *v; size_t n, cap; } spots_t;
static int spots_has(const spots_t *s, uint32_t pid, int amb, int k) {
    for (size_t i = 0; i < s->n; i++) if (s->v[i].pid == pid && s->v[i].ambient == amb && s->v[i].k == k) return 1;
    return 0;
}
static void spots_add(spots_t *s, uint32_t pid, int amb, int k) {
    if (spots_has(s, pid, amb, k)) return;
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->v = realloc(s->v, s->cap * sizeof *s->v);
    }
    s->v[s->n++] = (spotkey_t){pid, amb, k};
}

static const gg_row_t *by_guid(const gg_view_t *v, long long g) {
    long i = gg_find_guid(v, g);
    return i < 0 ? NULL : &v->rows[i];
}

/* garage._taken */
static void taken_spots(const gg_view_t *v, spots_t *out) {
    for (size_t i = 0; i < v->n_veh; i++) {
        const gg_row_t *r = &v->rows[v->veh[i]];
        const gg_row_t *par = by_guid(v, r->parent_guid);
        int have_here = 0;
        uint32_t here = 0;
        if (par && par->slot == S_GARAGE) {
            const gg_row_t *cont = by_guid(v, par->parent_guid);
            const gg_row_t *prop = cont ? by_guid(v, cont->parent_guid) : NULL;
            if (prop) {
                here = prop->item;
                have_here = 1;
                int k = spot_index(r->slot);
                if (k >= 0) spots_add(out, here, cont->slot == S_AMBIENT, k);
            }
        }
        uint32_t pid = (uint32_t)r->cols[VC_PROP];
        int k = spot_index((uint32_t)r->cols[VC_PARK]);
        if (pid && k >= 0 && !(have_here && pid == here)) {
            spots_add(out, pid, 0, k);
            spots_add(out, pid, 1, k);
        }
    }
}

/* the spot a vehicle row stands in (_locate_vehicle). where: 0 garage, 1 exclusive, 2 impound, 3 storage */
static int locate_vehicle(const gg_view_t *v, const gg_row_t *r, const garage_t *gs, size_t ng, spotkey_t *spot,
                          int *has_spot) {
    const gg_row_t *par = by_guid(v, r->parent_guid);
    *has_spot = 0;
    if (par && par->slot == S_GARAGE) {
        const gg_row_t *cont = by_guid(v, par->parent_guid);
        const gg_row_t *prop = cont ? by_guid(v, cont->parent_guid) : NULL;
        const g6g_property_t *p = prop ? gg_property(prop->item) : NULL;
        if (prop && p && p->kind == PK_IMPOUND) return 2;
        if (prop && spot_index(r->slot) >= 0) {
            *spot = (spotkey_t){prop->item, cont->slot == S_AMBIENT, spot_index(r->slot)};
            *has_spot = 1;
        }
        return 0;
    }
    if (par == &v->rows[v->exclusive]) {
        uint32_t pid = (uint32_t)r->cols[VC_PROP];
        int k = spot_index((uint32_t)r->cols[VC_PARK]);
        if (pid && k >= 0) {
            int main_std = 0, main_amb = 0;
            for (size_t i = 0; i < ng; i++)
                if (gs[i].pid == pid) { if (gs[i].ambient) main_amb = 1; else main_std = 1; }
            *spot = (spotkey_t){pid, !main_std && main_amb, k};
            *has_spot = 1;
        }
        return 1;
    }
    return r->cols[VC_IMPOUND] ? 2 : 3;
}

/* ---- records of rows ---- */
static const gg_rec_t *rec_of_key(const ctx_t *c, uint32_t key) {
    long i = gg_recs_last_by_id(&c->recs, key);
    return i < 0 ? NULL : &c->recs.r[i];
}

static int rec_words(const gg_rec_t *r, uint32_t **w, size_t *n) {
    const uint8_t *wp;
    size_t wc;
    *w = NULL;
    *n = 0;
    if (!r || !r->raw || gg_record_words(r->raw, r->raw_n, &wp, &wc) < 0) return -1;
    *w = malloc(sizeof(uint32_t) * (wc + 1));
    for (size_t i = 0; i < wc; i++) (*w)[i] = gg_rd32(wp + 4 * i);
    *n = wc;
    return 0;
}

/* garagepolicevariants.named */
static const g6g_variant_t *named_variant(uint32_t mh, const uint32_t *w, size_t n) {
    const g6g_variant_t *best = NULL;
    size_t bn = 0;
    double bs = 0;
    for (int i = 0; i < gg_n_variants; i++) {
        const g6g_variant_t *v = &gg_variants[i];
        if (v->model != mh) continue;
        const gg_child_t *sig;
        size_t ns;
        if (gg_list(v->sig, &sig, &ns) < 0 || !ns) continue;
        size_t hit = 0;
        for (size_t a = 0; a < ns; a++)
            for (size_t b = 0; b < n; b++) if (w[b] == sig[a].item) { hit++; break; }
        double share = (double)hit / (double)ns;
        if ((double)hit >= 0.8 * (double)ns && (!best || hit > bn || (hit == bn && share > bs))) {
            best = v;
            bn = hit;
            bs = share;
        }
    }
    return best;
}

static int model_has_variants(uint32_t mh) {
    for (int i = 0; i < gg_n_variants; i++) if (gg_variants[i].model == mh) return 1;
    return 0;
}

/* _police_variant: the variant a row's record is, or NULL */
static const g6g_variant_t *police_variant(const ctx_t *c, const gg_row_t *r) {
    uint32_t key = (uint32_t)r->cols[VC_KEY];
    if (!key) return NULL;
    const gg_rec_t *rec = rec_of_key(c, key);
    uint32_t mh;
    if (!rec || !rec->raw || gg_record_model(rec->raw, rec->raw_n, &mh) < 0 || !model_has_variants(mh)) return NULL;
    const g6g_model_t *m = gg_model(mh);
    if (!m || m->item != r->item) return NULL;
    uint32_t *w;
    size_t n;
    if (rec_words(rec, &w, &n) < 0) { w = NULL; n = 0; }
    const g6g_variant_t *v = named_variant(mh, w, n);
    free(w);
    return v;
}

static int is_police_look(const ctx_t *c, const gg_row_t *r) {
    uint32_t key = (uint32_t)r->cols[VC_KEY];
    if (!key) return 0;
    const gg_rec_t *rec = rec_of_key(c, key);
    uint32_t mh;
    if (!rec || !rec->raw || gg_record_model(rec->raw, rec->raw_n, &mh) < 0) return 0;
    const g6g_model_t *m = gg_model(mh);
    if (!m || !(m->flags & MF_POLICE_PARTS) || m->item != r->item) return 0;
    uint32_t *w;
    size_t n;
    if (rec_words(rec, &w, &n) < 0) return 0;
    int ok = gg_police_marker_all(w, n);
    free(w);
    return ok;
}

/* ---- the plan (garage._plan) ---- */
typedef struct {
    g6_garage_add_t a;
    int mode;                     /* 1 donor, 0 none */
    int kind;                     /* 0 garage, 1 edition */
    garage_t g;
    int k;
} plan_add_t;

static int build_of_model(const g6g_model_t *m, int edition, gg_build_t *b) {
    int idx = m->b_plain;
    if (edition) {
        const g6g_edition_t *e = gg_edition(m->hash);
        idx = e ? e->build : -1;
    }
    if (idx < 0) return 0;
    gg_build(idx, b);
    return 1;
}

static int record_mode(const g6_garage_add_t *a, char *err, size_t err_sz) {
    if (a->police || a->has_standout) return 1;
    const g6g_model_t *m = gg_model(a->model);
    gg_build_t b;
    int have = build_of_model(m, a->edition, &b);
    if (a->record == G6G_REC_DONOR) {
        if (!have) return gg_fail(err, err_sz, "no_donor");
        return 1;
    }
    if (a->record == G6G_REC_NONE) return 0;
    if (a->edition) return 0;
    if (m->tag == TAG_SEEN) return have;
    return have && (m->src == 1 || !(m->flags & MF_D_UPGRADES));
}

static int has_edition(const gg_view_t *v, const char *edition) {
    for (int i = 0; i < gg_n_editions; i++) {
        const g6g_edition_t *e = &gg_editions[i];
        if (strcmp(e->edition, edition)) continue;
        if (gg_owned(v, e->garage)) return 1;
        const g6g_model_t *m = gg_model(e->model);
        for (size_t r = 0; m && r < v->n_veh; r++) if (v->rows[v->veh[r]].item == m->item) return 1;
    }
    return 0;
}

static int same_car(const ctx_t *c, const gg_row_t *r, const g6_garage_add_t *a) {
    const g6g_model_t *m = gg_model(a->model);
    if (r->item != m->item) return 0;
    const g6g_variant_t *pv = police_variant(c, r);
    if (a->has_variant) return pv && pv->key == a->variant;
    return !pv && is_police_look(c, r) == (a->police ? 1 : 0);
}

static int gamebuild_gated(const g6g_model_t *m) { return m->src == 2 && !(m->flags & MF_SPECIAL); }

static int plan(const g6_garage_choice_t *req, const g6_garage_add_t *adds, size_t n_adds, const gg_view_t *v,
                const ctx_t *c, uint32_t **gives_out, size_t *n_gives, plan_add_t **out, size_t *n_out, char *err,
                size_t err_sz) {
    uint32_t *gives = calloc(req->n_give + gg_n_editions + 1, sizeof *gives);
    size_t ng = 0;
    plan_add_t *pa = calloc(n_adds + 1, sizeof *pa);
    size_t np = 0;
    spots_t taken = {0}, reserved = {0};
    set32_t have_slots = {0};
    garage_t gs[128];
    size_t ngs;
    int rc = -1;
    for (size_t i = 0; i < req->n_give; i++) if (!gg_owned(v, req->give[i])) gives[ng++] = req->give[i];
    for (size_t i = 0; i < v->n_veh; i++) {
        const gg_row_t *r = &v->rows[v->veh[i]];
        if (by_guid(v, r->parent_guid) == &v->rows[v->exclusive]) set32_add(&have_slots, r->slot);
    }
    taken_spots(v, &taken);
    uint32_t extra[8];
    size_t nextra = 0;
    for (size_t i = 0; i < n_adds; i++) {
        const g6_garage_add_t *a = &adds[i];
        if (!a->edition) continue;
        const g6g_edition_t *e = gg_edition(a->model);
        if (set32_has(&have_slots, e->slot)) continue;
        const g6g_model_t *m = gg_model(a->model);
        if ((m->flags & MF_EDITION_EXP) && !req->experimental) { gg_fail(err, err_sz, "edition_not_delivered"); goto out; }
        int mode = record_mode(a, err, err_sz);
        if (mode < 0) goto out;
        if (a->has_plate && mode != 1) { gg_fail(err, err_sz, "bad_request"); goto out; }
        uint32_t gpid = e->garage;
        if (spots_has(&taken, gpid, 0, 0) || spots_has(&taken, gpid, 1, 0)) { gg_fail(err, err_sz, "spot_taken"); goto out; }
        int known = gg_owned(v, gpid) != NULL;
        for (size_t q = 0; q < ng; q++) known |= gives[q] == gpid;
        for (size_t q = 0; q < nextra; q++) known |= extra[q] == gpid;
        if (mode == 1 && !known && nextra < 8) extra[nextra++] = gpid;
        set32_add(&have_slots, e->slot);
        spots_add(&taken, gpid, 0, 0);
        spots_add(&taken, gpid, 1, 0);
        pa[np].a = *a;
        pa[np].mode = mode;
        pa[np].kind = 1;
        np++;
    }
    for (size_t q = 0; q < nextra; q++) gives[ng++] = extra[q];
    ngs = garages(v, gives, ng, gs, 128);
    for (size_t i = 0; i < n_adds; i++)
        if (!adds[i].edition && !adds[i].spot_auto && adds[i].spot.set && adds[i].spot.k >= 0)
            spots_add(&reserved, adds[i].spot.pid, adds[i].spot.ambient, adds[i].spot.k);
    for (size_t i = 0; i < n_adds; i++) {
        const g6_garage_add_t *a = &adds[i];
        if (a->edition) continue;
        const g6g_model_t *m = gg_model(a->model);
        int mode = record_mode(a, err, err_sz);
        if (mode < 0) goto out;
        if (a->has_plate && mode != 1) { gg_fail(err, err_sz, "bad_request"); goto out; }
        int have_pick = 0, auto_ = a->spot_auto && a->spot.set;
        garage_t pg;
        int pk = 0;
        int spot_set = a->spot.set;
        if (auto_) {
            const garage_t *g = NULL;
            for (size_t q = 0; q < ngs && !g; q++) if (gs[q].pid == a->spot.pid && gs[q].ambient == a->spot.ambient) g = &gs[q];
            int k = a->spot.k;
            int fits = g && k >= 0 && k < g->capacity && (!a->spot.ambient || req->experimental);
            if (fits && spots_has(&taken, a->spot.pid, a->spot.ambient, k) && g->row >= 0 && !a->has_slot_model) {
                int same = 0;
                for (size_t r = 0; r < v->n_veh && !same; r++) {
                    const gg_row_t *x = &v->rows[v->veh[r]];
                    same = x->parent_guid == v->rows[g->row].guid && x->slot == SPOT[k] && same_car(c, x, a);
                }
                if (same) continue;
            }
            if (fits && !spots_has(&taken, a->spot.pid, a->spot.ambient, k) &&
                !spots_has(&reserved, a->spot.pid, a->spot.ambient, k)) {
                pg = *g;
                pk = k;
                have_pick = 1;
            }
            spot_set = 0;
        }
        if (have_pick) {
        } else if (!spot_set) {
            if (!auto_ && !a->has_slot_model) {
                int owned = 0;
                for (size_t r = 0; r < v->n_veh && !owned; r++) owned = same_car(c, &v->rows[v->veh[r]], a);
                if (owned) continue;
            }
            /* sorted by (ambient, priority), stable */
            size_t ord[128];
            for (size_t q = 0; q < ngs; q++) ord[q] = q;
            for (size_t x = 1; x < ngs; x++)
                for (size_t y = x; y > 0; y--) {
                    const garage_t *A = &gs[ord[y - 1]], *B = &gs[ord[y]];
                    int pa_ = A->kind == PK_GARAGE || A->kind == PK_UNAVAILABLE ? 0 : A->kind == PK_SAFEHOUSE || A->kind == PK_STORY ? 1 : A->kind == PK_EDITION ? 2 : 3;
                    int pb_ = B->kind == PK_GARAGE || B->kind == PK_UNAVAILABLE ? 0 : B->kind == PK_SAFEHOUSE || B->kind == PK_STORY ? 1 : B->kind == PK_EDITION ? 2 : 3;
                    if (A->ambient > B->ambient || (A->ambient == B->ambient && pa_ > pb_)) {
                        size_t tmp = ord[y]; ord[y] = ord[y - 1]; ord[y - 1] = tmp;
                    } else break;
                }
            for (size_t q = 0; q < ngs && !have_pick; q++) {
                const garage_t *g = &gs[ord[q]];
                if (g->ambient && (auto_ || !req->experimental)) continue;
                for (int s = 0; s < g->capacity; s++) {
                    int k = spot_order(g->capacity, g->ambient, s);
                    if (!spots_has(&taken, g->pid, g->ambient, k) && !spots_has(&reserved, g->pid, g->ambient, k)) {
                        pg = *g;
                        pk = k;
                        have_pick = 1;
                        break;
                    }
                }
            }
            if (!have_pick) {
                int parking = 0;
                if (!(auto_ && req->experimental))
                    for (size_t q = 0; q < ngs && !parking; q++) {
                        if (!gs[q].ambient) continue;
                        for (int s = 0; s < gs[q].capacity; s++) {
                            int k = spot_order(gs[q].capacity, 1, s);
                            if (!spots_has(&taken, gs[q].pid, 1, k) && !spots_has(&reserved, gs[q].pid, 1, k)) parking = 1;
                        }
                    }
                gg_fail(err, err_sz, parking ? "parking_only" : "no_free_spot");
                goto out;
            }
        } else {
            uint32_t pid = a->spot.pid;
            int ambient = a->spot.ambient, k = a->spot.k;
            const g6g_property_t *p = gg_property(pid);
            if (!p || p->kind == PK_IMPOUND) { gg_fail(err, err_sz, "bad_spot"); goto out; }
            const gg_owned_t *o = gg_owned(v, pid);
            int given = 0;
            for (size_t q = 0; q < ng; q++) given |= gives[q] == pid;
            if (!o && !given) { gg_fail(err, err_sz, "not_owned"); goto out; }
            if (o && !o->shape_ok) { gg_fail(err, err_sz, "garage_layout"); goto out; }
            const garage_t *g = NULL;
            for (size_t q = 0; q < ngs && !g; q++) if (gs[q].pid == pid && gs[q].ambient == ambient) g = &gs[q];
            if (!g) { gg_fail(err, err_sz, "bad_spot"); goto out; }
            if (a->has_standout && (g->kind != PK_GARAGE || g->row < 0)) { gg_fail(err, err_sz, "bad_spot"); goto out; }
            if (k < 0) {
                if (!a->has_slot_model && g->row >= 0) {
                    int here = 0;
                    for (size_t r = 0; r < v->n_veh && !here; r++) {
                        const gg_row_t *x = &v->rows[v->veh[r]];
                        here = x->parent_guid == v->rows[g->row].guid && same_car(c, x, a);
                    }
                    if (here) continue;
                }
                for (int s = 0; s < g->capacity && k < 0; s++) {
                    int kk = spot_order(g->capacity, ambient, s);
                    if (!spots_has(&taken, pid, ambient, kk) && !spots_has(&reserved, pid, ambient, kk)) k = kk;
                }
                if (k < 0) { gg_fail(err, err_sz, "spot_taken"); goto out; }
            }
            if (k >= g->capacity) { gg_fail(err, err_sz, "bad_spot"); goto out; }
            if (spots_has(&taken, pid, ambient, k)) {
                const gg_row_t *here = NULL;
                for (size_t r = 0; r < v->n_veh && !here; r++) {
                    const gg_row_t *x = &v->rows[v->veh[r]];
                    if (g->row >= 0 && x->parent_guid == v->rows[g->row].guid && x->slot == SPOT[k]) here = x;
                }
                if (here && a->has_slot_model) {
                    const gg_rec_t *entry = rec_of_key(c, (uint32_t)here->cols[VC_KEY]);
                    uint32_t rm = 0;
                    const g6g_model_t *sm = gg_model(a->slot_model);
                    int same = here->item == sm->item && entry && entry->raw &&
                               gg_record_model(entry->raw, entry->raw_n, &rm) == 0 && rm == a->model;
                    if (same && a->has_standout) {
                        const g6g_standout_t *so = gg_standout(a->model, a->standout);
                        gg_build_t sb;
                        gg_build(so->build, &sb);
                        uint32_t *w = NULL;
                        size_t wn = 0;
                        same = ((uint32_t)here->cols[VC_PRESET] == sb.preset) && rec_words(entry, &w, &wn) == 0 &&
                               wn == sb.n && !memcmp(w, sb.words, 4 * wn);
                        free(w);
                    }
                    if (same) continue;
                    gg_fail(err, err_sz, "spot_taken");
                    goto out;
                }
                if (here && here->item == m->item) {
                    if (!a->has_standout) {
                        if (same_car(c, here, a)) continue;
                        gg_fail(err, err_sz, "spot_taken");
                        goto out;
                    }
                    const g6g_standout_t *so = gg_standout(a->model, a->standout);
                    gg_build_t sb;
                    gg_build(so->build, &sb);
                    const gg_rec_t *entry = rec_of_key(c, (uint32_t)here->cols[VC_KEY]);
                    uint32_t *w = NULL;
                    size_t wn = 0;
                    int same = (uint32_t)here->cols[VC_PRESET] == sb.preset && entry && entry->raw &&
                               rec_words(entry, &w, &wn) == 0 && wn == sb.n && !memcmp(w, sb.words, 4 * wn) &&
                               gg_rd32(entry->raw + 16) == sb.spec && gg_rd32(entry->raw + 20) == sb.model;
                    free(w);
                    if (same) continue;
                }
                gg_fail(err, err_sz, "spot_taken");
                goto out;
            }
            pg = *g;
            pk = k;
            have_pick = 1;
        }
        if (m->tag == TAG_EDITION && m->edition[0] && !req->experimental && !has_edition(v, m->edition)) {
            gg_failf(err, err_sz, "edition_not_owned: %s", m->edition);
            goto out;
        }
        if (mode == 1 && !req->experimental && !a->police && !a->has_standout && gamebuild_gated(m)) {
            gg_fail(err, err_sz, "experimental_only");
            goto out;
        }
        if (mode == 0 && !req->experimental) {
            gg_build_t b;
            gg_fail(err, err_sz, a->record == G6G_REC_NONE && build_of_model(m, 0, &b) ? "no_record_asked" : "no_parts_record");
            goto out;
        }
        spots_add(&taken, pg.pid, pg.ambient, pk);
        pa[np].a = *a;
        pa[np].mode = mode;
        pa[np].kind = 0;
        pa[np].g = pg;
        pa[np].k = pk;
        np++;
    }
    rc = 0;
out:
    free(taken.v);
    free(reserved.v);
    set32_free(&have_slots);
    if (rc < 0) { free(gives); free(pa); return -1; }
    *gives_out = gives;
    *n_gives = ng;
    *out = pa;
    *n_out = np;
    return 0;
}

/* ---- new rows, records ---- */
typedef struct {
    int list;
    long long guid, parent_guid;
    uint32_t item, slot;
    long long qty;
    int eq;
    long long cols[VC_N];
    long long p;                  /* parent index, set when written */
} newrow_t;

typedef struct { uint32_t key; gg_build_t b; uint32_t spec; int has_plate; uint8_t plate[8]; int number; } newrec_t;

typedef struct {
    int what;                     /* 0 property, 1 vehicle, 2 edition car */
    uint32_t pid;
    size_t first, count;
    const plan_add_t *add;
    uint32_t key;
} object_t;

typedef struct {
    uint32_t hi;
    set32_t taken;                /* low parts in use (and given out) */
    uint64_t next;
} guids_t;

static int guids_init(guids_t *g, const ctx_t *c, uint32_t hi) {
    memset(g, 0, sizeof *g);
    g->hi = hi;
    uint32_t top = 0;
    int any = 0;
    for (size_t i = 0; i < c->n_guids; i++) {
        uint64_t x = c->guids[i];
        if ((uint32_t)(x >> 32) != hi) continue;
        uint32_t lo = (uint32_t)x;
        set32_add(&g->taken, lo);
        if (!any || lo > top) top = lo;
        any = 1;
    }
    g->next = (uint64_t)(any ? top : 0) + GUID_GAP;
    return 0;
}

static int guids_block(guids_t *g, size_t n, long long *out, char *err, size_t err_sz) {
    uint64_t lo = g->next;
    int clash = lo + n - 1 > 0xffffffffull;
    for (uint64_t x = lo; !clash && x < lo + n; x++) clash = set32_has(&g->taken, (uint32_t)x);
    if (clash) {
        int found = 0;
        long long prev = -1;
        for (size_t i = 0; i <= g->taken.n && !found; i++) {
            long long b = i < g->taken.n ? (long long)g->taken.v[i] : 0x100000000LL;
            if (b - prev - 1 >= (long long)(n + 2 * GUID_GAP)) { lo = (uint64_t)(prev + 1) + GUID_GAP; found = 1; }
            prev = b;
        }
        if (!found) return gg_fail(err, err_sz, "guid_overflow");
    }
    for (size_t i = 0; i < n; i++) {
        set32_add(&g->taken, (uint32_t)(lo + i));
        out[i] = (long long)(((uint64_t)g->hi << 32) | (lo + i));
    }
    g->next = lo + n;
    return 0;
}

static uint32_t fresh32(const char *seed, set32_t *taken) {
    for (int k = 0;; k++) {
        uint32_t x = gg_joaatf("%s:%d", seed, k);
        if (!set32_has(taken, x) && x != 0 && x != 0xffffffffu) {
            set32_add(taken, x);
            return x;
        }
    }
}

static int fresh_number(uint32_t key, set32_t *taken) {
    uint32_t n = ((key >> 16) ^ key) & 0xffff;
    if (!n) n = 1;
    int k = 0;
    while (set32_has(taken, n) || !n) {
        k++;
        n = gg_joaatf("sgarage/number/%08x/%d", key, k) & 0xffff;
    }
    set32_add(taken, n);
    return (int)n;
}

static long long s32(uint32_t x) { return (long long)(int32_t)x; }

static void main_row(newrow_t *r, long long guid, long long parent, uint32_t item, uint32_t slot, int eq) {
    memset(r, 0, sizeof *r);
    r->list = 1;
    r->guid = guid;
    r->parent_guid = parent;
    r->item = item;
    r->slot = slot;
    r->qty = 1;
    r->eq = eq;
}

static void vehicle_row(newrow_t *r, long long guid, long long parent, uint32_t item, uint32_t slot, uint32_t park,
                        uint32_t serial, uint32_t key, int bits, uint32_t prop, uint32_t preset, uint32_t owner) {
    memset(r, 0, sizeof *r);
    r->list = 2;
    r->guid = guid;
    r->parent_guid = parent;
    r->item = item;
    r->slot = slot;
    r->qty = 1;
    r->eq = 0;
    r->cols[VC_PARK] = s32(park);
    r->cols[VC_SERIAL] = s32(serial);
    r->cols[VC_KEY] = s32(key);
    r->cols[VC_BITS] = bits;
    r->cols[VC_OWNER] = s32(owner);
    r->cols[VC_PROP] = s32(prop);
    r->cols[VC_PRESET] = s32(preset);
    r->cols[VC_X95] = 1;
}

typedef struct {
    newrow_t *rows; size_t n_rows, cap_rows;
    newrec_t *recs; size_t n_recs;
    object_t *objs; size_t n_objs;
} built_t;

static void built_free(built_t *b) { free(b->rows); free(b->recs); free(b->objs); memset(b, 0, sizeof *b); }

static newrow_t *push_row(built_t *b) {
    if (b->n_rows == b->cap_rows) {
        b->cap_rows = b->cap_rows ? b->cap_rows * 2 : 64;
        b->rows = realloc(b->rows, b->cap_rows * sizeof *b->rows);
    }
    return &b->rows[b->n_rows++];
}

typedef struct { long long guid; const uint32_t *rows_item, *rows_slot; int n; } upgrade_rows_t;

static int build_all(const gg_view_t *v, const ctx_t *c, const uint32_t *gives, size_t ng, const plan_add_t *adds,
                     size_t na, const upgrade_rows_t *ups, size_t nu, built_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    guids_t G;
    guids_init(&G, c, v->own_hi);
    set32_t serial_taken = {0}, key_taken = {0}, num_taken = {0};
    for (size_t i = 0; i < c->serials.n; i++) set32_add(&serial_taken, c->serials.v[i]);
    for (size_t i = 0; i < c->tracked.n; i++) {
        set32_add(&serial_taken, c->tracked.v[i]);
        set32_add(&key_taken, c->tracked.v[i]);
    }
    for (int i = 0; i < gg_n_editions; i++) { set32_add(&serial_taken, gg_editions[i].serial); set32_add(&serial_taken, gg_editions[i].kit); }
    for (size_t i = 0; i < c->rec_ids.n; i++) set32_add(&key_taken, c->rec_ids.v[i]);
    for (size_t i = 0; i < c->keys.n; i++) set32_add(&key_taken, c->keys.v[i]);
    for (size_t i = 0; i < c->numbers.n; i++) set32_add(&num_taken, c->numbers.v[i]);
    out->recs = calloc(na + 1, sizeof *out->recs);
    out->objs = calloc(ng + na + 1, sizeof *out->objs);
    struct { uint32_t pid; int ambient; long long guid; } gg_[64];
    size_t ngg = 0;
    int rc = -1;
    long long block[1100];
    for (size_t i = 0; i < ng; i++) {
        const g6g_property_t *p = gg_property(gives[i]);
        int size = 0;
        for (int k = 0; k < p->n_cont; k++) {
            if (p->cont[k].coff > size) size = p->cont[k].coff;
            if (p->cont[k].goff >= 0 && p->cont[k].goff > size) size = p->cont[k].goff;
        }
        size += 1;
        if (guids_block(&G, (size_t)size, block, err, err_sz) < 0) goto out;
        long long parent = p->storage == PROPERTY_STORAGE ? v->rows[v->storage].guid : v->rows[v->impound].guid;
        size_t first = out->n_rows;
        main_row(push_row(out), block[0], parent, p->id, g6_joaat("slotid_property"), 0);
        for (int k = 0; k < p->n_cont; k++) {
            main_row(push_row(out), block[p->cont[k].coff], block[0], p->cont[k].cont, p->cont[k].cslot, 0);
            if (p->cont[k].gitem != 0xffffffffu) {
                main_row(push_row(out), block[p->cont[k].goff], block[p->cont[k].coff], p->cont[k].gitem, S_GARAGE, 0);
                int amb = p->cont[k].cslot == S_AMBIENT;
                int found = 0;
                for (size_t q = 0; q < ngg; q++)
                    if (gg_[q].pid == p->id && gg_[q].ambient == amb) { gg_[q].guid = block[p->cont[k].goff]; found = 1; }
                if (!found && ngg < 64) { gg_[ngg].pid = p->id; gg_[ngg].ambient = amb; gg_[ngg].guid = block[p->cont[k].goff]; ngg++; }
            }
        }
        out->objs[out->n_objs++] = (object_t){0, p->id, first, out->n_rows - first, NULL, 0};
    }
    for (size_t i = 0; i < na; i++) {
        const plan_add_t *pa = &adds[i];
        const g6_garage_add_t *a = &pa->a;
        const g6g_model_t *m = gg_model(a->model);
        size_t first = out->n_rows;
        char seed[96];
        if (pa->kind == 1) {
            const g6g_edition_t *e = gg_edition(a->model);
            if (guids_block(&G, 4, block, err, err_sz) < 0) goto out;
            uint32_t key = 0;
            if (pa->mode == 1) {
                snprintf(seed, sizeof seed, "sgarage/record/%08x/%u", a->model, (uint32_t)block[0]);
                key = fresh32(seed, &key_taken);
                newrec_t *nr = &out->recs[out->n_recs++];
                memset(nr, 0, sizeof *nr);
                nr->key = key;
                gg_build(e->build, &nr->b);
                nr->has_plate = a->has_plate;
                memcpy(nr->plate, a->plate, 8);
                nr->number = -1;
            }
            vehicle_row(push_row(out), block[0], v->rows[v->exclusive].guid, m->item, e->slot, SPOT[0], e->serial, key,
                        key ? e->bits : 0, e->garage, key ? e->preset : 0, 0);
            main_row(push_row(out), block[1], block[0], e->kit, e->kit_slot, 1);
            main_row(push_row(out), block[2], block[0], e->registration, S_REGISTRATION, 1);
            main_row(push_row(out), block[3], block[0], TRUNK_ITEM[e->trunk], S_TRUNK, 1);
            out->objs[out->n_objs++] = (object_t){2, 0, first, out->n_rows - first, pa, key};
            continue;
        }
        /* child rows and the record's build */
        const gg_child_t *kids = NULL;
        size_t nkids = 0;
        gg_build_t b;
        int have_b = 0;
        if (a->has_standout) {
            const g6g_standout_t *so = gg_standout(a->model, a->standout);
            gg_build(so->build, &b);
            have_b = 1;
            if (b.children >= 0) gg_list(b.children, &kids, &nkids);
        } else {
            int lst = m->c_plain;
            if (a->has_variant) lst = gg_variant(a->variant)->child;
            else if (a->police) lst = m->c_police;
            if (lst >= 0) gg_list(lst, &kids, &nkids);
            if (pa->mode == 1) {
                int bi = a->has_variant ? gg_variant(a->variant)->build : a->police ? m->b_police :
                         a->armed ? m->b_armed : m->b_plain;
                if (bi >= 0) { gg_build(bi, &b); have_b = 1; }
            }
        }
        uint32_t spec = 0;
        if (a->police_spec) {
            if (!have_b) { gg_fail(err, err_sz, "no_donor"); goto out; }
            spec = m->pspec;
        }
        if (guids_block(&G, 1 + nkids, block, err, err_sz) < 0) goto out;
        long long gguid = 0;
        if (pa->g.row >= 0) gguid = v->rows[pa->g.row].guid;
        else for (size_t q = 0; q < ngg; q++) if (gg_[q].pid == pa->g.pid && gg_[q].ambient == pa->g.ambient) gguid = gg_[q].guid;
        snprintf(seed, sizeof seed, "sgarage/serial/%08x/%u", a->model, (uint32_t)block[0]);
        uint32_t serial = fresh32(seed, &serial_taken);
        uint32_t preset = have_b ? b.preset : 0;
        uint32_t key = 0;
        if (pa->mode == 1) {
            if (!have_b) { gg_fail(err, err_sz, "no_donor"); goto out; }
            snprintf(seed, sizeof seed, "sgarage/record/%08x/%u", a->model, (uint32_t)block[0]);
            key = fresh32(seed, &key_taken);
            int keep0 = b.kind != 0 && b.n >= 26 && b.bytes[24] == 0 && b.bytes[25] == 0;
            newrec_t *nr = &out->recs[out->n_recs++];
            memset(nr, 0, sizeof *nr);
            nr->key = key;
            nr->b = b;
            nr->spec = spec;
            nr->has_plate = a->has_plate;
            memcpy(nr->plate, a->plate, 8);
            nr->number = keep0 ? -1 : fresh_number(key, &num_taken);
        }
        const g6g_model_t *inv_m = a->has_slot_model ? gg_model(a->slot_model) : m;
        vehicle_row(push_row(out), block[0], gguid, inv_m->item, SPOT[pa->k], SPOT[pa->k], serial, key,
                    key ? PARKED_BITS : 0, pa->g.pid, preset, a->owner);
        for (size_t q = 0; q < nkids; q++) {
            if (kids[q].item == TRACKER_ITEM_A || kids[q].item == TRACKER_ITEM_I) continue;
            main_row(push_row(out), block[1 + q], block[0], kids[q].item, kids[q].slot, kids[q].eq);
        }
        out->objs[out->n_objs++] = (object_t){1, pa->g.pid, first, out->n_rows - first, pa, key};
    }
    for (size_t i = 0; i < nu; i++) {
        if (!ups[i].n) continue;
        if (guids_block(&G, (size_t)ups[i].n, block, err, err_sz) < 0) goto out;
        for (int q = 0; q < ups[i].n; q++) main_row(push_row(out), block[q], ups[i].guid, ups[i].rows_item[q], ups[i].rows_slot[q], 0);
    }
    rc = 0;
out:
    set32_free(&G.taken);
    set32_free(&serial_taken);
    set32_free(&key_taken);
    set32_free(&num_taken);
    if (rc < 0) built_free(out);
    return rc;
}

/* ---- writing the inventory in place (garage._write_inventory) ---- */
static int find_after(const uint8_t *t, size_t n, size_t from, const char *needle, size_t *at) {
    const uint8_t *p = memfind(t + from, n - from, needle);
    if (!p) return -1;
    *at = (size_t)(p - t);
    return 0;
}

static size_t main_start(const uint8_t *t, size_t n) {
    size_t p, q;
    if (find_after(t, n, 0, "\"" K_INVS "\":", &p) < 0) return (size_t)-1;
    if (find_after(t, n, p + 1, "\"" K_MAIN "\":", &q) < 0) return (size_t)-1;
    return q;
}

/* money._array_end: the first ']' after the key, from the main list on */
static int array_end(const uint8_t *t, size_t n, const char *key, size_t *at) {
    size_t m = main_start(t, n), k;
    char nd[32];
    snprintf(nd, sizeof nd, "\"%s\":", key);
    if (m == (size_t)-1 || find_after(t, n, m, nd, &k) < 0) return -1;
    const uint8_t *p = memchr(t + k, ']', n - k);
    if (!p) return -1;
    *at = (size_t)(p - t);
    return 0;
}

static void tok_of(char *b, size_t sz, long long v, int is_bool) {
    if (is_bool) snprintf(b, sz, "%s", v ? "true" : "false");
    else snprintf(b, sz, "%lld", v);
}

static int write_inventory(const uint8_t *t, size_t n, const gg_view_t *v, built_t *bt, uint8_t **out, size_t *out_n,
                           char *err, size_t err_sz) {
    gj_edits ed;
    gj_edits_init(&ed);
    gj_buf pb, ib;
    gj_buf_init(&pb);
    gj_buf_init(&ib);
    long long *parents = malloc(sizeof(long long) * (v->n_parents + bt->n_rows + 1));
    size_t np = v->n_parents, n_new_parents = 0;
    memcpy(parents, v->parents, sizeof(long long) * v->n_parents);
    size_t n_main = v->lists[0].n, n_veh = v->lists[1].n, add_main = 0, add_veh = 0;
    for (size_t i = 0; i < bt->n_rows; i++) {
        newrow_t *r = &bt->rows[i];
        long idx = -1;
        for (size_t q = 0; q < np && idx < 0; q++) if (parents[q] == r->parent_guid) idx = (long)q;
        if (idx < 0) {
            idx = (long)np;
            parents[np++] = r->parent_guid;
            gj_buf_printf(&pb, ",%lld", r->parent_guid);
            n_new_parents++;
        }
        r->p = idx;
        if (r->list == 1) gj_buf_printf(&ib, ",%lld", (long long)(((n_main + add_main++) << 4) | 1));
        else gj_buf_printf(&ib, ",%lld", (long long)(((n_veh + add_veh++) << 4) | 2));
    }
    free(parents);
    size_t at;
    int rc = -1;
    if (n_new_parents) {
        if (array_end(t, n, K_PARENTS, &at) < 0) goto bad;
        gj_edits_add(&ed, at, at, pb.data, pb.len);
    }
    if (array_end(t, n, K_ITEMS, &at) < 0) goto bad;
    gj_edits_add(&ed, at, at, ib.data, ib.len);
    if (add_veh) {
        const gg_list_t *L = &v->lists[1];
        for (int c = 0; c < L->ncols; c++) {
            gj_buf tb;
            gj_buf_init(&tb);
            int first = 1;
            for (size_t i = 0; i < bt->n_rows; i++) {
                newrow_t *r = &bt->rows[i];
                if (r->list != 2) continue;
                long long val;
                if (c == 0) val = r->guid;
                else if (c == 1) val = r->p;
                else if (c == 2) val = r->item;
                else if (c == 3) val = r->slot;
                else if (c == 4) val = r->qty;
                else if (c == 5) val = r->eq;
                else val = r->cols[c - 6];
                char b[32];
                tok_of(b, sizeof b, val, L->is_bool[c]);
                if (!first) gj_buf_putc(&tb, ',');
                gj_buf_puts(&tb, b);
                first = 0;
            }
            gj_span cv = L->val[c];
            if (t[cv.s] == '[') {
                int empty = cv.e - cv.s <= 2;
                gj_buf o;
                gj_buf_init(&o);
                if (!empty) gj_buf_putc(&o, ',');
                gj_buf_put(&o, tb.data, tb.len);
                gj_edits_add(&ed, cv.e - 1, cv.e - 1, o.data, o.len);
                gj_buf_free(&o);
            } else if (L->data[c].s || L->data[c].e) {
                gj_buf o;
                gj_buf_init(&o);
                if (L->data[c].e > L->data[c].s) gj_buf_putc(&o, ',');
                gj_buf_put(&o, tb.data, tb.len);
                gj_edits_add(&ed, L->data[c].e, L->data[c].e, o.data, o.len);
                gj_buf_free(&o);
            } else {
                gj_buf o;
                gj_buf_init(&o);
                gj_buf_puts(&o, ",\"$data\":[");
                gj_buf_put(&o, tb.data, tb.len);
                gj_buf_putc(&o, ']');
                gj_edits_add(&ed, cv.e - 1, cv.e - 1, o.data, o.len);
                gj_buf_free(&o);
            }
            gj_buf_free(&tb);
        }
    }
    if (add_main) {
        static const char *const MC[6] = {"$0xb4bfeab1", "$0xc5730137", "$0xbe8e255c", "$0x12ae4287", "$0xe3fead7a",
                                          "$0x63b44f39"};
        for (int c = 0; c < 6; c++) {
            gj_buf tb;
            gj_buf_init(&tb);
            for (size_t i = 0; i < bt->n_rows; i++) {
                newrow_t *r = &bt->rows[i];
                if (r->list != 1) continue;
                long long val = c == 0 ? r->guid : c == 1 ? r->p : c == 2 ? r->item : c == 3 ? r->slot : c == 4 ? r->qty : r->eq;
                char b[32];
                tok_of(b, sizeof b, val, c == 5);
                gj_buf_putc(&tb, ',');
                gj_buf_puts(&tb, b);
            }
            if (array_end(t, n, MC[c], &at) < 0) { gj_buf_free(&tb); goto bad; }
            gj_edits_add(&ed, at, at, tb.data, tb.len);
            gj_buf_free(&tb);
        }
    }
    if (gj_edits_apply(&ed, t, n, out, out_n) < 0) goto bad;
    rc = 0;
bad:
    gj_edits_free(&ed);
    gj_buf_free(&pb);
    gj_buf_free(&ib);
    if (rc < 0) return gg_fail(err, err_sz, "garage_layout");
    return 0;
}

/* the written inventory against the expected one (_verify_inventory): the old rows as they were, the new rows as
 * planned, Items and ParentGuids extended, and every rule of the view still holding */
static int verify_inventory(const uint8_t *t2, size_t n2, const gg_view_t *v, const built_t *bt, char *err, size_t err_sz) {
    gg_view_t w;
    if (gg_view(t2, n2, &w, err, err_sz) < 0) return gg_fail(err, err_sz, "verify_failed");
    int bad = w.lists[0].n + w.lists[1].n != v->lists[0].n + v->lists[1].n + bt->n_rows || w.n_invs != v->n_invs ||
              w.lists[2].n != v->lists[2].n || w.lists[3].n != v->lists[3].n || w.lists[4].n != v->lists[4].n;
    for (size_t i = 0; !bad && i < v->n_items; i++) bad = w.items[i] != v->items[i];
    for (size_t i = 0; !bad && i < v->n_parents; i++) bad = w.parents[i] != v->parents[i];
    /* old rows */
    size_t wi = 0;
    for (int l = 0; l < 5 && !bad; l++) {
        size_t base_old = 0, base_new = 0;
        for (int q = 0; q < l; q++) { base_old += v->lists[q].n; base_new += w.lists[q].n; }
        for (size_t i = 0; i < v->lists[l].n && !bad; i++) {
            const gg_row_t *a = &v->rows[base_old + i], *b = &w.rows[base_new + i];
            bad = a->guid != b->guid || a->parent != b->parent || a->item != b->item || a->slot != b->slot ||
                  a->qty != b->qty || a->eq != b->eq || memcmp(a->cols, b->cols, sizeof a->cols);
        }
        /* new rows of this list, in order */
        size_t k = v->lists[l].n;
        for (size_t i = 0; i < bt->n_rows && !bad; i++) {
            const newrow_t *r = &bt->rows[i];
            if (r->list != l + 1) continue;
            const gg_row_t *b = &w.rows[base_new + k++];
            bad = b->guid != r->guid || b->parent != r->p || b->item != r->item || b->slot != r->slot || b->qty != r->qty ||
                  b->eq != r->eq || (l == 1 && memcmp(b->cols, r->cols, sizeof r->cols));
        }
    }
    (void)wi;
    gg_view_free(&w);
    return bad ? gg_fail(err, err_sz, "verify_failed") : 0;
}

/* ---- removing cars (garage._apply_removes) ---- */
typedef struct { int status; int has_spot; spotkey_t spot; } freed_t;

static int write_removes(gjsav_t *j, const g6_garage_choice_t *req, freed_t *freed, gj_buf *log, int *changed,
                         char *err, size_t err_sz);

/* ---- plates and upgrades of parked cars (garage._plates / _upgrades) ---- */
typedef struct {
    uint32_t key;
    long index;
    int have_plate;
    char plate[12];
    const char *why;
    size_t offset;
    uint8_t old[8];
    const char *state;
    int tested, reverts;
    long mm_index;                /* a character's personal car: its record, for the car editor only (expcodes' fork) */
} car_t;

static void cars_of(const gg_view_t *v, const gg_recs_t *rs, car_t *cars) {
    for (size_t i = 0; i < v->n_veh; i++) {
        const gg_row_t *r = &v->rows[v->veh[i]];
        car_t *car = &cars[i];
        memset(car, 0, sizeof *car);
        car->index = -1;
        car->mm_index = -1;
        car->state = "none";
        car->tested = 1;
        uint32_t key = (uint32_t)r->cols[VC_KEY];
        car->key = key;
        const gg_row_t *par = by_guid(v, r->parent_guid);
        const gg_row_t *cont = par && par->slot == S_GARAGE ? by_guid(v, par->parent_guid) : NULL;
        const gg_row_t *prop = cont ? by_guid(v, cont->parent_guid) : NULL;
        if (!key) { car->why = "no_record"; continue; }
        size_t refs = 0;
        for (size_t q = 0; q < v->n_keys_all; q++) refs += v->keys_all[q] == key;
        size_t hits[4];
        size_t nh = gg_recs_by_id(rs, key, hits, 4);
        const g6g_property_t *pp = prop ? gg_property(prop->item) : NULL;
        if (!prop || cont->slot == S_AMBIENT || spot_index(r->slot) < 0 || (pp && pp->kind == PK_IMPOUND)) {
            car->why = "not_parked";
            if (refs == 1 && nh == 1) {
                const gg_rec_t *rec = &rs->r[hits[0]];
                size_t off;
                if (par && par->item == VEHICLE_STORAGE_PERSONAL && !r->cols[VC_IMPOUND]) car->mm_index = (long)hits[0];
                if (rec->raw && gg_record_plate(rec->raw, rec->raw_n, &off) >= 0) {
                    car->have_plate = gg_plate_text(rec->raw + off, car->plate);
                    const char *st = gg_plate_state(rec->raw + off);
                    car->state = st ? st : "none";
                }
            }
            continue;
        }
        if (nh == 1) {
            const gg_rec_t *rec = &rs->r[hits[0]];
            size_t off;
            if (rec->raw && gg_record_plate(rec->raw, rec->raw_n, &off) >= 0) {
                car->have_plate = gg_plate_text(rec->raw + off, car->plate);
                const char *st = gg_plate_state(rec->raw + off);
                car->state = st ? st : "none";
            }
        }
        if (refs != 1 || nh != 1) { car->why = "shared"; continue; }
        car->index = (long)hits[0];
        const gg_rec_t *rec = &rs->r[hits[0]];
        const g6g_model_t *m = gg_model_by_item(r->item);
        size_t off = 0;
        int form = rec->raw ? gg_record_plate(rec->raw, rec->raw_n, &off) : -1;
        if (form < 0 || !m || !m->name[0] || gg_rd32(rec->raw + 16) != gg_joaatf("%s_base_spec", m->name)) {
            car->why = "layout";
            continue;
        }
        car->offset = off;
        memcpy(car->old, rec->raw + off, 8);
        car->have_plate = gg_plate_text(car->old, car->plate);
        car->why = form != 0 ? "street_record" : !car->have_plate ? "no_plate" : NULL;
        car->tested = car->why == NULL;
        car->reverts = car->why == NULL && (car->old[7] == ' ' || car->old[7] == 0);
    }
}

typedef struct {
    long long guid;
    uint32_t key;
    long index;
    int add[3], n_add;
    uint32_t words[3];
    int n_words;
    uint32_t rows_item[3], rows_slot[3];
    int n_rows;
    uint32_t pid;
    int spot;
} up_plan_t;

typedef struct {
    long long guid;
    uint32_t key;
    long index;
    size_t offset;
    uint8_t old[8], new_[8];
    char from[12], to[12];
    uint32_t pid;
    int spot;
} plate_plan_t;

/* ---- the main write ---- */
static int vt_record_edits(const uint8_t *t, size_t n, const gg_recs_t *rs, const plate_plan_t *pl, size_t npl,
                           const up_plan_t *up, size_t nup, gj_edits *ed, char *err, size_t err_sz) {
    for (size_t i = 0; i < rs->count; i++) {
        const plate_plan_t *p = NULL;
        const up_plan_t *u = NULL;
        for (size_t q = 0; q < npl; q++) if (pl[q].index == (long)i) p = &pl[q];
        for (size_t q = 0; q < nup; q++) if (up[q].index == (long)i && up[q].n_words) u = &up[q];
        if (!p && !u) continue;
        const gg_rec_t *r = &rs->r[i];
        if (!r->data_ok || !r->bytes_data.e) return gg_fail(err, err_sz, "verify_failed");
        uint8_t *raw = malloc(r->data_n + 1);
        size_t rn = r->data_n;
        memcpy(raw, r->data, rn);
        if (p) {
            if (memcmp(raw + p->offset, p->old, 8)) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
            memcpy(raw + p->offset, p->new_, 8);
            uint8_t *o;
            size_t on;
            if (gg_record_drop_words(raw, rn, gg_plate_text_word, &o, &on) < 0) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
            free(raw);
            raw = o;
            rn = on;
        }
        if (u) {
            uint8_t *o;
            size_t on;
            if (gg_record_add_words(raw, rn, u->words, (size_t)u->n_words, &o, &on) < 0) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
            free(raw);
            raw = o;
            rn = on;
        }
        uint32_t crc = gg_crc32(raw, rn);
        gj_buf b;
        gj_buf_init(&b);
        for (size_t q = 0; q < rn; q++) gj_buf_printf(&b, q ? ",%u" : "%u", raw[q]);
        gj_edits_add(ed, r->bytes_data.s, r->bytes_data.e, b.data, b.len);
        gj_buf_free(&b);
        char cb[24];
        snprintf(cb, sizeof cb, "%lld", r->crc_signed ? (long long)(int32_t)crc : (long long)crc);
        gj_edits_add(ed, r->crc_tok.s, r->crc_tok.e, cb, strlen(cb));
        free(raw);
    }
    (void)t;
    (void)n;
    return 0;
}

static void model_label_of(uint32_t mh, char *out, size_t sz) {
    const g6g_model_t *m = gg_model(mh);
    if (m && m->label[0]) snprintf(out, sz, "%s", m->label);
    else if (m && m->name[0]) snprintf(out, sz, "%s", m->name);
    else snprintf(out, sz, "%08x", mh);
}

static void esc(char *out, size_t sz, const char *s) {
    size_t o = 0;
    for (; *s && o + 3 < sz; s++) {
        if (*s == '"' || *s == '\\') out[o++] = '\\';
        out[o++] = *s;
    }
    out[o] = 0;
}

int gg_compendium_after_add(gjsav_t *j, const uint32_t *models, size_t n, gj_buf *log, char *err, size_t err_sz);

static int apply_main(gjsav_t *j, const g6_garage_choice_t *req, const g6_garage_add_t *adds, size_t n_adds,
                      gj_buf *log, char *err, size_t err_sz) {
    if (!n_adds && !req->n_give && !req->n_plates && !req->n_upgrades) return 0;
    const uint8_t *t;
    size_t tn, inv_idx;
    if (g6_section(j, GG_SEC_INV, &t, &tn, &inv_idx, err, err_sz) < 0) return gg_fail(err, err_sz, "garage_layout");
    gg_view_t v;
    if (gg_view(t, tn, &v, err, err_sz) < 0) return -1;
    ctx_t c;
    uint32_t *gives = NULL;
    size_t ng = 0, na = 0;
    plan_add_t *pa = NULL;
    car_t *cars = NULL;
    plate_plan_t *pl = NULL;
    up_plan_t *up = NULL;
    size_t npl = 0, nup = 0;
    built_t bt = {0};
    uint8_t *t2 = NULL, *vt2 = NULL, *st2 = NULL, *lt2 = NULL;
    gg_stats_t *st = NULL;
    int rc = -1;
    if (ctx_load(j, &v, &c, err, err_sz) < 0) { gg_view_free(&v); return -1; }
    if (plan(req, adds, n_adds, &v, &c, &gives, &ng, &pa, &na, err, err_sz) < 0) goto out;
    /* plates and upgrades of parked cars */
    cars = calloc(v.n_veh + 1, sizeof *cars);
    cars_of(&v, &c.recs, cars);
    pl = calloc(req->n_plates + 1, sizeof *pl);
    for (size_t i = 0; i < req->n_plates; i++) {
        const g6_garage_plate_t *e = &req->plates[i];
        long hit = -1;
        int nhits = 0;
        for (size_t q = 0; q < v.n_veh; q++) if (cars[q].key == e->key) { if (hit < 0) hit = (long)q; nhits++; }
        if (hit < 0) { gg_fail(err, err_sz, "stale_item"); goto out; }
        car_t *car = &cars[hit];
        int editable = !car->why || !strcmp(car->why, "no_plate") || !strcmp(car->why, "street_record");
        if (nhits != 1 || !editable) { gg_fail(err, err_sz, "read_only"); goto out; }
        if (!memcmp(car->old, e->to_bytes, 8)) continue;
        if (strcmp(car->have_plate ? car->plate : "", e->from)) { gg_fail(err, err_sz, "stale_item"); goto out; }
        const gg_row_t *r = &v.rows[v.veh[hit]];
        const gg_row_t *cont = by_guid(&v, by_guid(&v, r->parent_guid)->parent_guid);
        plate_plan_t *p = &pl[npl++];
        p->guid = r->guid;
        p->key = e->key;
        p->index = car->index;
        p->offset = car->offset;
        memcpy(p->old, car->old, 8);
        memcpy(p->new_, e->to_bytes, 8);
        snprintf(p->from, sizeof p->from, "%s", car->have_plate ? car->plate : "");
        snprintf(p->to, sizeof p->to, "%s", e->to);
        p->pid = by_guid(&v, cont->parent_guid)->item;
        p->spot = spot_index(r->slot);
    }
    up = calloc(req->n_upgrades + 1, sizeof *up);
    for (size_t i = 0; i < req->n_upgrades; i++) {
        const g6_garage_upgrade_t *e = &req->upgrades[i];
        long hit = -1;
        int nhits = 0;
        for (size_t q = 0; q < v.n_veh; q++) if (cars[q].key == e->key) { if (hit < 0) hit = (long)q; nhits++; }
        if (hit < 0) { gg_fail(err, err_sz, "stale_item"); goto out; }
        car_t *car = &cars[hit];
        const char *why = car->why && strcmp(car->why, "no_plate") ? car->why : NULL;
        const gg_row_t *r = &v.rows[v.veh[hit]];
        const g6g_model_t *m = gg_model_by_item(r->item);
        uint32_t *w = NULL;
        size_t wn = 0;
        if (!why && (rec_words(&c.recs.r[car->index], &w, &wn) < 0 || !m || !m->name[0])) why = "layout";
        if (nhits != 1 || why) { free(w); gg_fail(err, err_sz, "read_only"); goto out; }
        up_plan_t *u = &up[nup];
        memset(u, 0, sizeof *u);
        size_t kf, kc;
        gg_kids(&v, r->guid, &kf, &kc);
        int state[3];             /* 0 can add, 1 installed, 2 blocked */
        uint32_t slot_h[3];
        int has_item[3], has_word[3];
        for (int q = 0; q < 3; q++) {
            slot_h[q] = gg_joaatf("slotid_vmod_%s_base_%s", m->name, UPGRADE_SLOT[q]);
            int hi = 0, other = 0;
            for (size_t x = 0; x < kc; x++) {
                const gg_row_t *k = &v.rows[v.kids[kf + x]];
                if (k->slot != slot_h[q]) continue;
                if (k->item == UPGRADE_ITEM[q]) hi = 1; else other = 1;
            }
            int hw = 0;
            for (size_t x = 0; x < wn; x++) hw |= w[x] == UPGRADE_WORD[q];
            has_item[q] = hi;
            has_word[q] = hw;
            state[q] = other ? 2 : hw ? 1 : 0;
        }
        free(w);
        for (int q = 0; q < e->n_add; q++) {
            int id = e->add[q];
            if (state[id] == 2) { gg_fail(err, err_sz, "slot_in_use"); goto out; }
            if (state[id] == 1) continue;
            u->add[u->n_add++] = id;
            if (!has_item[id]) { u->rows_item[u->n_rows] = UPGRADE_ITEM[id]; u->rows_slot[u->n_rows++] = slot_h[id]; }
            if (!has_word[id]) u->words[u->n_words++] = UPGRADE_WORD[id];
        }
        if (!u->n_add) continue;
        const gg_row_t *cont = by_guid(&v, by_guid(&v, r->parent_guid)->parent_guid);
        u->guid = r->guid;
        u->key = e->key;
        u->index = car->index;
        u->pid = by_guid(&v, cont->parent_guid)->item;
        u->spot = spot_index(r->slot);
        nup++;
    }
    if (!ng && !na && !npl && !nup) { rc = 0; goto out; }
    {
        upgrade_rows_t *ur = calloc(nup + 1, sizeof *ur);
        for (size_t i = 0; i < nup; i++) {
            ur[i].guid = up[i].guid;
            ur[i].n = up[i].n_rows;
            ur[i].rows_item = up[i].rows_item;
            ur[i].rows_slot = up[i].rows_slot;
        }
        int br = build_all(&v, &c, gives, ng, pa, na, ur, nup, &bt, err, err_sz);
        free(ur);
        if (br < 0) goto out;
    }
    {
        size_t cap = (size_t)ITEM_MAX + ITEM_HEADROOM;
        if (v.n_items > cap) cap = v.n_items;
        if (bt.n_rows > 0 && v.n_items + bt.n_rows > cap) {
            gg_failf(err, err_sz, "item_limit: lucia: %zu in use, %zu to add, at most %zu; vehicles of both characters are kept in lucia's inventory",
                     v.n_items, bt.n_rows, cap);
            goto out;
        }
        size_t nveh_new = 0;
        for (size_t i = 0; i < bt.n_rows; i++) nveh_new += bt.rows[i].list == 2;
        if (v.n_veh + nveh_new > MAX_VEHICLES && bt.n_rows) { gg_fail(err, err_sz, "vehicle_limit"); goto out; }
    }
    /* the inventory */
    if (bt.n_rows) {
        size_t n2;
        if (write_inventory(t, tn, &v, &bt, &t2, &n2, err, err_sz) < 0) goto out;
        if (verify_inventory(t2, n2, &v, &bt, err, err_sz) < 0) goto out;
        if (gjsav_replace(j, inv_idx, t2, n2, err, err_sz) < 0) goto out;
    }
    /* the vehicle records: plate and upgrade edits in place, then the new records */
    if (bt.n_recs || npl || nup) {
        const uint8_t *vt;
        size_t vn, vidx;
        if (g6_section(j, GG_SEC_VEH, &vt, &vn, &vidx, err, err_sz) < 0) goto out;
        gg_recs_t rs;
        if (gg_recs(vt, vn, &rs, err, err_sz) < 0) goto out;
        uint32_t footer = 2;
        for (size_t i = rs.count; i-- > 0;) {
            const gg_rec_t *r = &rs.r[i];
            if (r->raw && gg_record_tlvs(r->raw, r->raw_n, NULL, 0) >= 0) { footer = gg_rd32(r->raw + r->raw_n - 8); break; }
        }
        gj_edits ed;
        gj_edits_init(&ed);
        if (vt_record_edits(vt, vn, &rs, pl, npl, up, nup, &ed, err, err_sz) < 0) { gj_edits_free(&ed); gg_recs_free(&rs); goto out; }
        if (bt.n_recs) {
            gj_buf rb;
            gj_buf_init(&rb);
            if (rs.list.e - rs.list.s > 2) gj_buf_putc(&rb, ',');
            for (size_t i = 0; i < bt.n_recs; i++) {
                newrec_t *nr = &bt.recs[i];
                uint8_t *raw;
                size_t rn;
                uint32_t crc;
                if (gg_build_record(&nr->b, nr->spec, nr->has_plate ? nr->plate : NULL, footer, nr->key, nr->number, &raw, &rn,
                                    &crc, err, err_sz) < 0) {
                    gj_buf_free(&rb); gj_edits_free(&ed); gg_recs_free(&rs); goto out;
                }
                if (i) gj_buf_putc(&rb, ',');
                gj_buf_printf(&rb, "{\"$0x1b60404d\":%u,\"$0x68c27e33\":1,\"$0x5405a4f4\":%u,\"$0x08ccb621\":{\"$content\":\"char_array\",\"$data\":[",
                              nr->key, crc);
                for (size_t q = 0; q < rn; q++) gj_buf_printf(&rb, q ? ",%u" : "%u", raw[q]);
                gj_buf_puts(&rb, "]}}");
                free(raw);
            }
            gj_edits_add(&ed, rs.list.e - 1, rs.list.e - 1, rb.data, rb.len);
            gj_buf_free(&rb);
        }
        size_t vn2;
        int ra = gj_edits_apply(&ed, vt, vn, &vt2, &vn2);
        gj_edits_free(&ed);
        size_t old_count = rs.count;
        gg_recs_free(&rs);
        if (ra < 0) { gg_fail(err, err_sz, "verify_failed"); goto out; }
        /* read back: every record valid where edited or new, plates and words as planned */
        gg_recs_t r2;
        if (gg_recs(vt2, vn2, &r2, err, err_sz) < 0) goto out;
        int bad = r2.count != old_count + bt.n_recs;
        for (size_t i = 0; !bad && i < bt.n_recs; i++) {
            const gg_rec_t *x = &r2.r[old_count + i];
            bad = !x->raw || (uint32_t)x->id != bt.recs[i].key;
        }
        for (size_t i = 0; !bad && i < npl; i++) {
            const gg_rec_t *x = &r2.r[pl[i].index];
            size_t off;
            bad = !x->raw || gg_record_plate(x->raw, x->raw_n, &off) < 0 || memcmp(x->raw + off, pl[i].new_, 8);
        }
        for (size_t i = 0; !bad && i < nup; i++) {
            const gg_rec_t *x = &r2.r[up[i].index];
            uint32_t *w;
            size_t wn;
            if (!x->raw || rec_words(x, &w, &wn) < 0) { bad = 1; break; }
            for (int q = 0; q < up[i].n_words && !bad; q++) {
                int hit = 0;
                for (size_t z = 0; z < wn; z++) hit |= w[z] == up[i].words[q];
                bad = !hit;
            }
            free(w);
        }
        gg_recs_free(&r2);
        if (bad) { gg_fail(err, err_sz, "verify_failed"); goto out; }
        if (gjsav_replace(j, vidx, vt2, vn2, err, err_sz) < 0) goto out;
        for (size_t i = 0; i < npl; i++) {
            char lab[96], el[200];
            const gg_row_t *r = by_guid(&v, pl[i].guid);
            const g6g_model_t *m = gg_model_by_item(r->item);
            model_label_of(m ? m->hash : r->item, lab, sizeof lab);
            esc(el, sizeof el, lab);
            logf_(log, "{\"what\":\"garage\",\"step\":\"plate\",\"key\":\"%08x\",\"label\":\"Plate: %s (spot %d)\",\"from\":\"%s\",\"to\":\"%s\"}",
                  pl[i].key, el, pl[i].spot + 1, pl[i].from, pl[i].to);
        }
        for (size_t i = 0; i < nup; i++) {
            char names[64] = "";
            for (int q = 0; q < up[i].n_add; q++) {
                strcat(names, q ? ", " : "");
                strcat(names, UPGRADE_LABEL[up[i].add[q]]);
            }
            logf_(log, "{\"what\":\"garage\",\"step\":\"upgrade\",\"key\":\"%08x\",\"to\":\"%s\",\"experimental\":true}", up[i].key, names);
        }
    }
    /* unlock lists for the properties */
    {
        int done_sec[64];
        int nds = 0;
        for (size_t i = 0; i < ng; i++) {
            const g6g_property_t *p = gg_property(gives[i]);
            size_t hits = 0, hi = 0;
            for (size_t q = 0; q < c.n_unlock; q++) if (c.unlock[q].hash == p->id) { hits++; hi = q; }
            (void)hi;
        }
        /* per section: positions to change */
        for (uint32_t s = 0; s < j->n; s++) {
            gj_edits ed;
            gj_edits_init(&ed);
            int any = 0;
            const uint8_t *ut = j->buf + j->off[s];
            size_t un = j->sz[s];
            gj_span pl_, sv, sc;
            char kst[16];
            snprintf(kst, sizeof kst, "$0x%08x", K_UNLOCK_STATES_H);
            for (size_t i = 0; i < ng; i++) {
                const g6g_property_t *p = gg_property(gives[i]);
                if (p->state < 0) continue;
                size_t hits = 0, hi = 0;
                for (size_t q = 0; q < c.n_unlock; q++) if (c.unlock[q].hash == p->id) { hits++; hi = q; }
                if (hits != 1 || c.unlock[hi].sec != (int)s || c.unlock[hi].state == p->state) continue;
                if (g6_payload_span(ut, un, j->hash[s], &pl_) < 0 || gj_member(ut, un, pl_.s, kst, &sv) != 0 ||
                    gj_data_span(ut, un, sv.s, &sc) < 0) {
                    gj_edits_free(&ed);
                    gg_fail(err, err_sz, "verify_failed");
                    goto out;
                }
                size_t pos = sc.s, k = 0;
                gj_span tok;
                while (gj_next_token(ut, un, &pos, sc.e, &tok) == 1) {
                    if (k++ == c.unlock[hi].pos) {
                        char ob[24], nb[24];
                        snprintf(ob, sizeof ob, "%lld", c.unlock[hi].state);
                        if (tok.e - tok.s != strlen(ob) || memcmp(ut + tok.s, ob, strlen(ob))) {
                            gj_edits_free(&ed);
                            gg_fail(err, err_sz, "verify_failed");
                            goto out;
                        }
                        snprintf(nb, sizeof nb, "%d", p->state);
                        gj_edits_add(&ed, tok.s, tok.e, nb, strlen(nb));
                        any = 1;
                        break;
                    }
                }
            }
            if (any) {
                uint8_t *o;
                size_t on;
                if (gj_edits_apply(&ed, ut, un, &o, &on) < 0 || gjsav_replace(j, s, o, on, err, err_sz) < 0) {
                    gj_edits_free(&ed);
                    gg_fail(err, err_sz, "verify_failed");
                    goto out;
                }
                free(o);
                if (nds < 64) done_sec[nds++] = (int)s;
            }
            gj_edits_free(&ed);
        }
        (void)done_sec;
    }
    /* stats: propertiesowned, ownednow */
    {
        const uint8_t *s_t;
        size_t s_n, s_idx;
        if (g6_section(j, GG_SEC_STATS, &s_t, &s_n, &s_idx, err, err_sz) < 0) goto out;
        st = gg_stats_open(s_t, s_n, err, err_sz);
        if (!st) goto out;
        int counted = 0;
        for (size_t i = 0; i < ng; i++) counted += gg_property(gives[i])->counted;
        if (counted) {
            double dv;
            long long iv;
            int ty;
            if (gg_stats_get(st, g6_joaat("propertiesowned"), 0, STORY000, &dv, &iv, &ty) == 1)
                gg_stats_set_int(st, g6_joaat("propertiesowned"), 0, STORY000, iv + counted);
        }
        for (size_t i = 0; i < bt.n_objs; i++) {
            if (bt.objs[i].what == 0) continue;
            const g6g_model_t *m = gg_model(bt.objs[i].add->a.model);
            if (!m->name[0]) continue;
            uint32_t q = gg_joaatf("%s_base_spec", m->name);
            double dv;
            long long iv;
            int ty;
            if (gg_stats_get(st, g6_joaat("ownednow"), q, STORY000, &dv, &iv, &ty) == 1 && ty == 3 && !iv)
                gg_stats_set_bool(st, g6_joaat("ownednow"), q, STORY000, 1);
        }
    }
    /* the checking ledger: a $0 Vice City Real Estate entry per sold garage given */
    if (req->ledger) {
        size_t nsold = 0;
        for (size_t i = 0; i < ng; i++) nsold += gg_property(gives[i])->sold;
        if (nsold) {
            const uint8_t *lt;
            size_t ln, lidx;
            if (g6_section(j, GG_SEC_LEDGER, &lt, &ln, &lidx, err, err_sz) < 0) goto out;
            gj_span w0, w1, w2, chk;
            char sk[16];
            snprintf(sk, sizeof sk, "$0x%08x", GG_SEC_LEDGER);
            if (gj_member(lt, ln, 0, SCRIPT, &w0) != 0 || gj_member(lt, ln, w0.s, sk, &w1) != 0 ||
                gj_member(lt, ln, w1.s, K_LEDGER_WRAP, &w2) != 0 || gj_member(lt, ln, w2.s, LEDGER_CHECKING, &chk) != 0 ||
                lt[chk.s] != '[') {
                gg_fail(err, err_sz, "garage_layout");
                goto out;
            }
            size_t nchk = 0;
            gj_array_len(lt, ln, chk.s, &nchk);
            long long next_id = -1, last_id = -1, balance = 0;
            int have_real = 0;
            const char *lists[3] = {LEDGER_PENDING, LEDGER_CHECKING, LEDGER_SAVINGS};
            for (int L = 0; L < 3; L++) {
                gj_span lv;
                if (gj_member(lt, ln, w2.s, lists[L], &lv) != 0 || lt[lv.s] != '[') continue;
                size_t cnt = 0;
                gj_array_len(lt, ln, lv.s, &cnt);
                for (size_t e = 0; e < cnt; e++) {
                    gj_span el, x;
                    long long id, ow, bal;
                    gj_array_n(lt, ln, lv.s, e, &el);
                    if (lt[el.s] != '{' || gj_member(lt, ln, el.s, K_ENTRY, &x) != 0 || gj_i64(lt, x, &id) < 0) continue;
                    if (id + 1 > next_id) next_id = id + 1;
                    if (L != 1) continue;
                    if (gj_member(lt, ln, el.s, K_OWNER, &x) != 0 || gj_i64(lt, x, &ow) < 0) continue;
                    if (ow != (long long)LUCIA && ow != (long long)LUCIA + 1) continue;
                    if (gj_member(lt, ln, el.s, K_BALANCE, &x) != 0 || gj_i64(lt, x, &bal) < 0) continue;
                    if (!have_real || id > last_id) { last_id = id; balance = bal; }
                    have_real = 1;
                }
            }
            if (have_real) {
                size_t total = nchk + nsold, drop = total > LEDGER_CAP ? total - LEDGER_CAP : 0;
                gj_buf nb;
                gj_buf_init(&nb);
                gj_buf_putc(&nb, '[');
                int first = 1;
                for (size_t e = drop; e < nchk; e++) {
                    gj_span el;
                    gj_array_n(lt, ln, chk.s, e, &el);
                    if (!first) gj_buf_putc(&nb, ',');
                    gj_buf_put(&nb, lt + el.s, el.e - el.s);
                    first = 0;
                }
                for (size_t i = 0; i < nsold; i++) {
                    if (!first) gj_buf_putc(&nb, ',');
                    gj_buf_printf(&nb, "{\"$0x9d8e7980\":%lld,\"$0x6d0bd92f\":%u,\"$0xf0e40798\":{\"$data\":\"0x00000000\"},"
                                       "\"$0x37f7ebed\":{\"$data\":\"0x00000000\"},\"$0xd876c338\":{\"$data\":\"0x%08x\"},"
                                       "\"$0xcfcdc72c\":0,\"$0x706a1287\":%lld,\"$0xa662d8be\":0,\"$0x818f6f6d\":%lld}",
                                  next_id + (long long)i, LUCIA, REAL_ESTATE, REAL_ESTATE_X706, balance);
                    first = 0;
                }
                gj_buf_putc(&nb, ']');
                gj_edits ed;
                gj_edits_init(&ed);
                gj_edits_add(&ed, chk.s, chk.e, nb.data, nb.len);
                gj_buf_free(&nb);
                size_t ln2;
                int ra = gj_edits_apply(&ed, lt, ln, &lt2, &ln2);
                gj_edits_free(&ed);
                if (ra < 0 || gjsav_replace(j, lidx, lt2, ln2, err, err_sz) < 0) { gg_fail(err, err_sz, "verify_failed"); goto out; }
            }
        }
    }
    /* logs */
    for (size_t i = 0; i < ng; i++) {
        const g6g_property_t *p = gg_property(gives[i]);
        char el[160];
        esc(el, sizeof el, p->label);
        logf_(log, "{\"what\":\"garage\",\"step\":\"property\",\"property\":\"%08x\",\"label\":\"Property given: %s\",\"from\":\"\",\"to\":\"owned\",\"experimental\":%s}",
              p->id, el, is_exp_kind(p->kind) ? "true" : "false");
    }
    for (size_t i = 0; i < bt.n_objs; i++) {
        const object_t *o = &bt.objs[i];
        if (o->what == 0) continue;
        char lab[96], el[200], pl_[200];
        model_label_of(o->add->a.model, lab, sizeof lab);
        esc(el, sizeof el, lab);
        if (o->what == 2) {
            logf_(log, "{\"what\":\"garage\",\"step\":\"edition_car\",\"model\":\"%08x\",\"label\":\"Edition car added: %s\",\"to\":\"%s\",\"rows\":%zu}",
                  o->add->a.model, el, o->key ? "delivered" : "waiting for delivery", o->count);
        } else {
            esc(pl_, sizeof pl_, gg_property(o->add->g.pid) ? gg_property(o->add->g.pid)->label : "");
            logf_(log, "{\"what\":\"garage\",\"step\":\"vehicle\",\"model\":\"%08x\",\"label\":\"Vehicle added: %s (%s%s, spot %d of %d)\",\"spot\":\"%08x:%s%d\",\"key\":\"%08x\",\"record\":\"%s\",\"rows\":%zu,\"police\":%s}",
                  o->add->a.model, el, pl_, o->add->g.ambient ? ", parking" : "", o->add->k + 1, o->add->g.capacity,
                  o->add->g.pid, o->add->g.ambient ? "ambient:" : "", o->add->k, o->key, o->add->mode ? "donor" : "none",
                  o->count, o->add->a.police ? "true" : "false");
        }
    }
    {
        size_t sn;
        const uint8_t *s_t;
        size_t s_n, s_idx;
        g6_section(j, GG_SEC_STATS, &s_t, &s_n, &s_idx, err, err_sz);
        int w = gg_stats_write(st, &st2, &sn, err, err_sz);
        if (w < 0) goto out;
        if (w > 0) {
            if (gjsav_replace(j, s_idx, st2, sn, err, err_sz) < 0) goto out;
        } else if (!bt.n_rows && !bt.n_recs && !npl && !nup) {
            /* nothing written: the save as it was */
        }
        if (w == 0 && !bt.n_rows && !npl && !nup && !ng) {
        }
    }
    /* s.build(): even when only unchanged sections were set, the file is rebuilt */
    {
        const uint8_t *it;
        size_t in, ii;
        if (g6_section(j, GG_SEC_INV, &it, &in, &ii, err, err_sz) < 0) goto out;
        uint8_t *copy = malloc(in + 1);
        memcpy(copy, it, in);
        int rr = gjsav_replace(j, ii, copy, in, err, err_sz);
        free(copy);
        if (rr < 0) goto out;
    }
    /* the compendium for added models it lacks, then the 100% figure */
    {
        uint32_t models[128];
        size_t nm = 0;
        for (size_t i = 0; i < bt.n_objs && nm < 128; i++) if (bt.objs[i].what) models[nm++] = bt.objs[i].add->a.model;
        if (nm) {
            gjsav_begin_feature(j);
            if (gg_compendium_after_add(j, models, nm, log, err, err_sz) < 0) goto out;
        }
    }
    rc = 0;
out:
    gg_stats_close(st);
    free(t2); free(vt2); free(st2); free(lt2);
    free(gives); free(pa); free(cars); free(pl); free(up);
    built_free(&bt);
    ctx_free(&c);
    gg_view_free(&v);
    return rc;
}

/* ---- removes ---- */
static int cmp_size(const void *a, const void *b) {
    size_t x = *(const size_t *)a, y = *(const size_t *)b;
    return x < y ? -1 : x > y;
}

/* ---- garage._clean_tracking: ScriptVehicleTracking (39f9d084) without the removed cars' serials. A car named in the
 * personal-vehicle, impound or world-position lists loses its entry (the impound list's only entry becomes all zero),
 * a character's last driven car becomes -1, and the one-entry list dc7073fc becomes all zero. vehicle_active when the
 * car is the only personal vehicle or the world positions would be left empty; verify_failed for an unseen shape.
 * Returns 0 with *out NULL when nothing changes. */
#define K_TRACK_WRAP "$0x45a134ec"
static int track_hit(const uint8_t *t, size_t n, gj_span el, const set32_t *drop) {
    if (t[el.s] != '{') return 0;
    gj_span v;
    if (gj_member(t, n, el.s, K_TRACK_SERIAL, &v) != 0) return 0;
    size_t q = v.s;
    if (q < v.e && t[q] == '-') q++;
    if (q >= v.e) return 0;
    for (size_t z = q; z < v.e; z++) if (t[z] < '0' || t[z] > '9') return 0;
    long long x = 0;
    if (gj_i64(t, v, &x) != 0) return 0;
    return set32_has(drop, (uint32_t)((unsigned long long)x & 0xffffffffULL));
}
static int track_zeroed(const uint8_t *t, size_t n, gj_span el, gj_edits *ed) {
    for (size_t m = 0;; m++) {
        gj_span k, v;
        int r = gj_member_n(t, n, el.s, m, &k, &v);
        if (r == 1) return 0;
        if (r < 0) return -1;
        size_t q = v.s, len = v.e - v.s;
        int is_int = len > 0;
        if (q < v.e && t[q] == '-') q++;
        if (q >= v.e) is_int = 0;
        for (size_t z = q; z < v.e && is_int; z++) if (t[z] < '0' || t[z] > '9') is_int = 0;
        if (is_int) gj_edits_add(ed, v.s, v.e, "0", 1);
        else if ((len == 4 && !memcmp(t + v.s, "true", 4)) || (len == 5 && !memcmp(t + v.s, "false", 5))) gj_edits_add(ed, v.s, v.e, "false", 5);
        else {
            static const char pre[] = "{\"$data\":\"0x";
            int ok = len == sizeof pre - 1 + 16 + 2 && !memcmp(t + v.s, pre, sizeof pre - 1) && t[v.e - 2] == '"' && t[v.e - 1] == '}';
            for (size_t z = 0; ok && z < 16; z++) {
                uint8_t c = t[v.s + sizeof pre - 1 + z];
                ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            }
            if (!ok) return -1;
            gj_edits_add(ed, v.s, v.e, "{\"$data\":\"0x0000000000000000\"}", 30);
        }
    }
}
static int clean_tracking(const uint8_t *t, size_t n, const set32_t *drop, uint8_t **out, size_t *out_n, char *err, size_t err_sz) {
    *out = NULL;
    *out_n = 0;
    if (!drop->n) return 0;
    char sk[16];
    snprintf(sk, sizeof sk, "$0x%08x", GG_SEC_TRACK);
    gj_span w0, w1, wrap;
    if (gj_member(t, n, 0, SCRIPT, &w0) != 0 || t[w0.s] != '{' || gj_member(t, n, w0.s, sk, &w1) != 0 || t[w1.s] != '{' ||
        gj_member(t, n, w1.s, K_TRACK_WRAP, &wrap) != 0 || t[wrap.s] != '{')
        return 0;
    static const char *const lists[5] = {"$0x0e889caa", "$0x464def97", "$0xdc7073fc", "$0x7babc747", "$0xe2508dec"};
    enum { PERSONAL, IMPOUND, ONE, LAST, WORLD };
    gj_edits ed;
    gj_edits_init(&ed);
    int rc = 0;
    gj_buf nb;
    gj_buf_init(&nb);
    for (int L = 0; L < 5 && !rc; L++) {
        gj_span arr;
        if (gj_member(t, n, wrap.s, lists[L], &arr) != 0 || t[arr.s] != '[') continue;
        size_t cnt = 0;
        if (gj_array_len(t, n, arr.s, &cnt) < 0) { rc = gg_fail(err, err_sz, "verify_failed"); break; }
        size_t hits = 0;
        for (size_t i = 0; i < cnt; i++) {
            gj_span el;
            if (gj_array_n(t, n, arr.s, i, &el) != 0) { rc = gg_fail(err, err_sz, "verify_failed"); break; }
            hits += (size_t)track_hit(t, n, el, drop);
        }
        if (rc || !hits) continue;
        if (L == LAST) {
            for (size_t i = 0; i < cnt; i++) {
                gj_span el, v;
                gj_array_n(t, n, arr.s, i, &el);
                if (!track_hit(t, n, el, drop)) continue;
                if (gj_member(t, n, el.s, K_TRACK_SERIAL, &v) != 0) { rc = gg_fail(err, err_sz, "verify_failed"); break; }
                gj_edits_add(&ed, v.s, v.e, "-1", 2);
            }
        } else if (L == ONE || (L == IMPOUND && hits == cnt)) {
            if (cnt != 1) { rc = gg_fail(err, err_sz, L == ONE ? "verify_failed" : "vehicle_active"); break; }
            gj_span el;
            gj_array_n(t, n, arr.s, 0, &el);
            if (track_zeroed(t, n, el, &ed) < 0) { rc = gg_fail(err, err_sz, "verify_failed"); break; }
        } else {
            if (hits == cnt) { rc = gg_fail(err, err_sz, "vehicle_active"); break; }
            nb.len = 0;
            int first = 1;
            for (size_t i = 0; i < cnt; i++) {
                gj_span el;
                gj_array_n(t, n, arr.s, i, &el);
                if (track_hit(t, n, el, drop)) continue;
                if (!first) gj_buf_putc(&nb, ',');
                gj_buf_put(&nb, t + el.s, el.e - el.s);
                first = 0;
            }
            gj_edits_add(&ed, arr.s + 1, arr.e - 1, nb.data ? nb.data : "", nb.len);
        }
    }
    gj_buf_free(&nb);
    if (!rc && ed.n) {
        if (gj_edits_apply(&ed, t, n, out, out_n) < 0) rc = gg_fail(err, err_sz, "out of memory");
        else {
            gj_span all;
            if (gj_value(*out, *out_n, 0, &all) != 0) { free(*out); *out = NULL; rc = gg_fail(err, err_sz, "verify_failed"); }
        }
    }
    gj_edits_free(&ed);
    return rc;
}

/* The inventory with the rows `removed` (row indices) spliced out of its lists, their Items entries and the freed
 * ParentGuids gone and the parent indices and Items renumbered (garage._remove_layout, _remove_inventory), read back
 * (_expected_after_remove). */
static int splice_rows(gjsav_t *j, size_t inv_idx, const gg_view_t *v_, const size_t *removed, size_t nrem, char *err, size_t err_sz) {
    const gg_view_t v = *v_;
    {
        uint8_t *t2 = NULL;
        unsigned char *drop_row = calloc(v.n_rows + 1, 1);
        for (size_t q = 0; q < nrem; q++) drop_row[removed[q]] = 1;
        /* kept guids (parents of kept rows) */
        size_t *list_base = calloc(6, sizeof *list_base);
        for (int l = 1; l < 6; l++) list_base[l] = list_base[l - 1] + (l - 1 < 5 ? v.lists[l - 1].n : 0);
        long long *kept_par = malloc(sizeof(long long) * (v.n_parents + 1));
        long *new_idx = malloc(sizeof(long) * (v.n_parents + 1));
        unsigned char *pkeep = calloc(v.n_parents + 1, 1);
        for (size_t i = 0; i < v.n_rows; i++) if (!drop_row[i]) pkeep[v.rows[i].parent] = 1;
        size_t nkp = 0;
        for (size_t i = 0; i < v.n_parents; i++) {
            new_idx[i] = pkeep[i] ? (long)nkp : -1;
            if (pkeep[i]) kept_par[nkp++] = v.parents[i];
        }
        gj_edits ed;
        gj_edits_init(&ed);
        for (int l = 0; l < 5; l++) {
            const gg_list_t *L = &v.lists[l];
            int dropped = 0, pchanged = 0;
            for (size_t i = 0; i < L->n; i++) {
                size_t ri = list_base[l] + i;
                if (drop_row[ri]) dropped = 1;
                else if (new_idx[v.rows[ri].parent] != v.rows[ri].parent) pchanged = 1;
            }
            if (!dropped && !pchanged) continue;
            for (int ccol = 0; ccol < L->ncols; ccol++) {
                int is_p = !strcmp(L->keys[ccol], "$0xc5730137");
                if (!is_p && !dropped) continue;
                gj_span data = L->data[ccol];
                if (!data.s && !data.e) { gj_edits_free(&ed); free(drop_row); free(list_base); free(kept_par); free(new_idx); free(pkeep); return gg_fail(err, err_sz, "verify_failed"); }
                gj_buf nb;
                gj_buf_init(&nb);
                size_t pos = data.s, k = 0;
                gj_span tok;
                int first = 1;
                while (gj_next_token(v.t, v.n, &pos, data.e, &tok) == 1) {
                    size_t ri = list_base[l] + k;
                    if (!drop_row[ri]) {
                        if (!first) gj_buf_putc(&nb, ',');
                        if (is_p) gj_buf_printf(&nb, "%ld", new_idx[v.rows[ri].parent]);
                        else gj_buf_put(&nb, v.t + tok.s, tok.e - tok.s);
                        first = 0;
                    }
                    k++;
                }
                gj_edits_add(&ed, data.s, data.e, nb.data ? nb.data : "", nb.len);
                gj_buf_free(&nb);
            }
        }
        /* Items: renumbered, the dropped rows' entries gone */
        {
            gj_buf nb;
            gj_buf_init(&nb);
            int first = 1;
            for (size_t i = 0; i < v.n_items; i++) {
                long long it = v.items[i];
                int l = (int)(it & 0xf);
                long long p = it >> 4;
                if (l < 1 || l > 5) continue;
                size_t ri = list_base[l - 1] + (size_t)p;
                if (drop_row[ri]) continue;
                long long np = p;
                for (size_t q = 0; q < (size_t)p; q++) if (drop_row[list_base[l - 1] + q]) np--;
                if (!first) gj_buf_putc(&nb, ',');
                gj_buf_printf(&nb, "%lld", (np << 4) | l);
                first = 0;
            }
            gj_edits_add(&ed, v.items_data.s, v.items_data.e, nb.data ? nb.data : "", nb.len);
            gj_buf_free(&nb);
        }
        {
            gj_buf nb;
            gj_buf_init(&nb);
            size_t pos = v.parents_data.s, k = 0;
            gj_span tok;
            int first = 1;
            while (gj_next_token(v.t, v.n, &pos, v.parents_data.e, &tok) == 1) {
                if (pkeep[k]) {
                    if (!first) gj_buf_putc(&nb, ',');
                    gj_buf_put(&nb, v.t + tok.s, tok.e - tok.s);
                    first = 0;
                }
                k++;
            }
            gj_edits_add(&ed, v.parents_data.s, v.parents_data.e, nb.data ? nb.data : "", nb.len);
            gj_buf_free(&nb);
        }
        size_t n2;
        int ra = gj_edits_apply(&ed, v.t, v.n, &t2, &n2);
        gj_edits_free(&ed);
        /* verify: the view of the result is the old one less exactly those rows */
        int bad = ra < 0;
        if (!bad) {
            gg_view_t w;
            if (gg_view(t2, n2, &w, err, err_sz) < 0) bad = 1;
            else {
                bad = w.n_rows != v.n_rows - nrem;
                size_t wi = 0;
                for (size_t i = 0; !bad && i < v.n_rows; i++) {
                    if (drop_row[i]) continue;
                    const gg_row_t *a = &v.rows[i], *b = &w.rows[wi++];
                    bad = a->guid != b->guid || a->parent_guid != b->parent_guid || a->item != b->item || a->slot != b->slot ||
                          a->qty != b->qty || a->eq != b->eq || memcmp(a->cols, b->cols, sizeof a->cols) || a->list != b->list;
                }
                if (!bad) bad = w.n_parents != nkp;
                gg_view_free(&w);
            }
        }
        free(drop_row); free(list_base); free(kept_par); free(new_idx); free(pkeep);
        if (bad) { free(t2); return gg_fail(err, err_sz, "verify_failed"); }
        int rr = gjsav_replace(j, inv_idx, t2, n2, err, err_sz);
        free(t2);
        if (rr < 0) return -1;
    }
    return 0;
}

static int write_removes(gjsav_t *j, const g6_garage_choice_t *req, freed_t *freed, gj_buf *log, int *changed,
                         char *err, size_t err_sz) {
    *changed = 0;
    const uint8_t *t;
    size_t tn, inv_idx;
    if (g6_section(j, GG_SEC_INV, &t, &tn, &inv_idx, err, err_sz) < 0) return gg_fail(err, err_sz, "garage_layout");
    gg_view_t v;
    if (gg_view(t, tn, &v, err, err_sz) < 0) return -1;
    garage_t gs[128];
    size_t ngs = garages(&v, NULL, 0, gs, 128);
    const uint8_t *vt;
    size_t vn, vidx;
    gg_recs_t rs;
    memset(&rs, 0, sizeof rs);
    int rc = -1;
    size_t *chosen = NULL, nch = 0;
    size_t *removed = NULL, nrem = 0;
    size_t *drop = NULL, ndrop = 0;
    uint8_t *t2 = NULL, *vt2 = NULL;
    if (g6_section(j, GG_SEC_VEH, &vt, &vn, &vidx, err, err_sz) < 0 || gg_recs(vt, vn, &rs, err, err_sz) < 0) {
        gg_view_free(&v);
        return gg_fail(err, err_sz, "garage_layout");
    }
    size_t nd = req->n_remove + req->n_replace;
    chosen = calloc(nd + 1, sizeof *chosen);
    long long *rm_guids = calloc(nd + 1, sizeof *rm_guids), *rp_guids = calloc(nd + 1, sizeof *rp_guids);
    size_t nrm = 0, nrp = 0;
    for (size_t d = 0; d < nd; d++) {
        const g6_garage_target_t *tg = d < req->n_remove ? &req->remove[d] : &req->replace[d - req->n_remove].target;
        int need_spot = d >= req->n_remove;
        long row = -1;
        for (size_t i = 0; i < v.n_veh && row < 0; i++) {
            const gg_row_t *r = &v.rows[v.veh[i]];
            if (tg->kind == G6G_T_KEY) { if ((uint32_t)r->cols[VC_KEY] == tg->key) row = (long)v.veh[i]; }
            else if (tg->kind == G6G_T_GUID) { if ((uint64_t)r->guid == tg->guid) row = (long)v.veh[i]; }
            else {
                spotkey_t sp;
                int hs;
                locate_vehicle(&v, r, gs, ngs, &sp, &hs);
                if (hs && sp.pid == tg->spot.pid && sp.ambient == tg->spot.ambient && sp.k == tg->spot.k) row = (long)v.veh[i];
            }
        }
        freed[d].status = 0;
        if (row < 0) continue;
        spotkey_t sp;
        int hs;
        int where = locate_vehicle(&v, &v.rows[row], gs, ngs, &sp, &hs);
        long long g = v.rows[row].guid;
        if (need_spot) {
            if (where != 0 || !hs) { gg_fail(err, err_sz, "bad_spot"); goto out; }
            for (size_t q = 0; q < nrm; q++) if (rm_guids[q] == g) { gg_fail(err, err_sz, "bad_request"); goto out; }
            for (size_t q = 0; q < nrp; q++) if (rp_guids[q] == g) { gg_fail(err, err_sz, "bad_request"); goto out; }
            rp_guids[nrp++] = g;
        } else {
            rm_guids[nrm++] = g;
        }
        freed[d].status = 1;
        freed[d].has_spot = hs;
        freed[d].spot = sp;
        int dup = 0;
        for (size_t q = 0; q < nch; q++) dup |= chosen[q] == (size_t)row;
        if (!dup) chosen[nch++] = (size_t)row;
    }
    if (!nch) { rc = 0; goto out; }
    removed = calloc(v.n_rows + 1, sizeof *removed);
    drop = calloc(nch + 1, sizeof *drop);
    unsigned char *in_removed = calloc(v.n_rows + 1, 1);
    set32_t removed_serials = {0};
    for (size_t q = 0; q < nch; q++) {
        size_t row = chosen[q];
        /* the subtree */
        size_t start = nrem;
        if (!in_removed[row]) { in_removed[row] = 1; removed[nrem++] = row; }
        size_t stack[4096], sp = 0, cnt_sub = 1;
        stack[sp++] = row;
        unsigned char *seen = calloc(v.n_rows + 1, 1);
        seen[row] = 1;
        while (sp) {
            size_t g = stack[--sp];
            size_t f, c2;
            gg_kids(&v, v.rows[g].guid, &f, &c2);
            for (size_t k = 0; k < c2; k++) {
                size_t ch = v.kids[f + k];
                if (seen[ch]) continue;
                seen[ch] = 1;
                cnt_sub++;
                if (v.rows[ch].list != 1 && v.rows[ch].list != 2) {
                    free(seen); free(in_removed); set32_free(&removed_serials);
                    gg_fail(err, err_sz, "remove_unsupported");
                    goto out;
                }
                if (!in_removed[ch]) { in_removed[ch] = 1; removed[nrem++] = ch; }
                if (sp < 4096) stack[sp++] = ch;
            }
        }
        free(seen);
        (void)start;
        const gg_row_t *r = &v.rows[row];
        uint32_t key = (uint32_t)r->cols[VC_KEY], ser = (uint32_t)r->cols[VC_SERIAL];
        if (ser) set32_add(&removed_serials, ser);
        size_t hits[4];
        size_t nh = key ? gg_recs_by_id(&rs, key, hits, 4) : 0;
        if (key) {
            size_t refs = 0;
            for (size_t z = 0; z < v.n_keys_all; z++) refs += v.keys_all[z] == key;
            if (refs != 1 || nh > 1) { free(in_removed); set32_free(&removed_serials); gg_fail(err, err_sz, "record_shared"); goto out; }
            if (nh) {
                int dup = 0;
                for (size_t z = 0; z < ndrop; z++) dup |= drop[z] == hits[0];
                if (!dup) drop[ndrop++] = hits[0];
            }
        }
        const g6g_model_t *m = gg_model_by_item(r->item);
        char lab[96], el[200];
        model_label_of(m ? m->hash : r->item, lab, sizeof lab);
        esc(el, sizeof el, lab);
        logf_(log, "{\"what\":\"garage\",\"step\":\"remove\",\"guid\":\"%016llx\",\"key\":\"%08x\",\"label\":\"Vehicle removed: %s\",\"rows\":%zu}",
              (unsigned long long)r->guid, key, el, cnt_sub);
    }
    free(in_removed);
    if (splice_rows(j, inv_idx, &v, removed, nrem, err, err_sz) < 0) { set32_free(&removed_serials); goto out; }
    if (ndrop) {
        qsort(drop, ndrop, sizeof *drop, cmp_size);
        if (g6_section(j, GG_SEC_VEH, &vt, &vn, &vidx, err, err_sz) < 0) { set32_free(&removed_serials); goto out; }
        gg_recs_t r2;
        if (gg_recs(vt, vn, &r2, err, err_sz) < 0) { set32_free(&removed_serials); goto out; }
        gj_buf nb;
        gj_buf_init(&nb);
        gj_buf_putc(&nb, '[');
        int first = 1;
        for (size_t i = 0; i < r2.count; i++) {
            int dropped = 0;
            for (size_t z = 0; z < ndrop; z++) dropped |= drop[z] == i;
            if (dropped) continue;
            if (!first) gj_buf_putc(&nb, ',');
            gj_buf_put(&nb, vt + r2.r[i].el.s, r2.r[i].el.e - r2.r[i].el.s);
            first = 0;
        }
        gj_buf_putc(&nb, ']');
        gj_edits ed;
        gj_edits_init(&ed);
        gj_edits_add(&ed, r2.list.s, r2.list.e, nb.data, nb.len);
        gj_buf_free(&nb);
        size_t vn2;
        int ra = gj_edits_apply(&ed, vt, vn, &vt2, &vn2);
        gj_edits_free(&ed);
        size_t want = r2.count - ndrop;
        gg_recs_free(&r2);
        gg_recs_t r3;
        if (ra < 0 || gg_recs(vt2, vn2, &r3, err, err_sz) < 0) { set32_free(&removed_serials); gg_fail(err, err_sz, "verify_failed"); goto out; }
        int bad = r3.count != want;
        gg_recs_free(&r3);
        if (bad || gjsav_replace(j, vidx, vt2, vn2, err, err_sz) < 0) { set32_free(&removed_serials); gg_fail(err, err_sz, "verify_failed"); goto out; }
    }
    /* tracking: the removed cars' serials no kept row has (garage._clean_tracking) */
    if (removed_serials.n) {
        set32_t drop = {0};
        const gg_row_t *rows = v.rows;
        for (size_t q = 0; q < removed_serials.n; q++) {
            uint32_t s = removed_serials.v[q];
            int kept = 0;
            for (size_t i = 0; i < v.n_veh && !kept; i++) {
                size_t ri = v.veh[i];
                int gone = 0;
                for (size_t z = 0; z < nrem; z++) gone |= removed[z] == ri;
                if (!gone && (uint32_t)rows[ri].cols[VC_SERIAL] == s) kept = 1;
            }
            if (!kept && s) set32_add(&drop, s);
        }
        const uint8_t *tt;
        size_t ttn, tidx;
        char e2[64];
        if (drop.n && g6_section(j, GG_SEC_TRACK, &tt, &ttn, &tidx, e2, sizeof e2) == 0) {
            uint8_t *tt2 = NULL;
            size_t tn2 = 0;
            int cr = clean_tracking(tt, ttn, &drop, &tt2, &tn2, err, err_sz);
            if (cr == 0 && tt2 && gjsav_replace(j, tidx, tt2, tn2, err, err_sz) < 0) cr = -1;
            free(tt2);
            if (cr < 0) { set32_free(&drop); set32_free(&removed_serials); goto out; }
        }
        set32_free(&drop);
    }
    set32_free(&removed_serials);
    *changed = 1;
    rc = 0;
out:
    free(chosen); free(removed); free(drop); free(t2); free(vt2);
    free(rm_guids); free(rp_guids);
    gg_recs_free(&rs);
    gg_view_free(&v);
    return rc;
}

/* ---- the car editor: mods and paint finishes of parked cars (garage._car_mods, _mod_changes, _finish_state,
 * _finish_changes, _plan_mods, _apply_mods; EXPERIMENTAL, not tested on a PS5, as in Save Garage) ---- */
#define MS_ROWS 8
typedef struct {
    int present;
    int has_word;
    uint32_t word;
    size_t n_words;
    size_t rows[MS_ROWS];         /* row indices under the car at slotid_vmod_<model>_base_<slot> */
    size_t n_rows;
    uint32_t slot_id;
    int locked;
} mslot_t;

typedef struct {
    uint32_t key;
    long index;
    const char *why;
    const g6g_model_t *m;
    uint32_t *words;
    size_t n_words;
    const gm_model_t *gmm;
    mslot_t *slots;               /* one per editor slot */
} mstate_t;

static void mstate_free(mstate_t *s) { free(s->words); free(s->slots); memset(s, 0, sizeof *s); }

static const g6g_model_t *model_last_by_item(uint32_t item) {   /* by_item = {m['item']: m ...}: the last model wins */
    const g6g_model_t *hit = NULL;
    for (int i = 0; i < gg_n_models; i++) if (gg_models[i].item == item) hit = &gg_models[i];
    return hit;
}

static int row_has_kids(const gg_view_t *v, long long guid) {
    size_t f, c;
    gg_kids(v, guid, &f, &c);
    return c > 0;
}

static int mods_state(const gg_view_t *v, const gg_recs_t *rs, const car_t *car, const gg_row_t *r, mstate_t *st) {
    memset(st, 0, sizeof *st);
    const char *cw = car->why;
    const char *why = (!cw || !strcmp(cw, "no_plate") || !strcmp(cw, "street_record")) ? NULL : cw;
    long idx = car->index;
    if (cw && !strcmp(cw, "not_parked") && car->mm_index >= 0) { why = NULL; idx = car->mm_index; }
    st->key = car->key;
    st->index = idx;
    st->why = why;
    st->m = model_last_by_item(r->item);
    if (why) return 0;
    const gg_rec_t *rec = idx >= 0 ? &rs->r[idx] : NULL;
    uint32_t rm = 0;
    if (!rec || !rec->raw || rec_words(rec, &st->words, &st->n_words) < 0 || !st->m || !st->m->name[0] ||
        gg_record_model(rec->raw, rec->raw_n, &rm) < 0 || rm != st->m->hash) {
        st->why = "layout";
        return 0;
    }
    st->gmm = gm_model(st->m->hash);
    if (!st->gmm) { st->why = "no_slots"; return 0; }
    int ns = gm_n_slots();
    st->slots = calloc((size_t)ns + 1, sizeof *st->slots);
    if (!st->slots) return -1;
    size_t kf, kc;
    gg_kids(v, r->guid, &kf, &kc);
    uint32_t *tmp = malloc(sizeof(uint32_t) * (st->n_words + 1));
    for (uint32_t q = 0; q < st->gmm->n_slots; q++) {
        const gm_slot_t *gs = &st->gmm->slots[q];
        mslot_t *ms = &st->slots[gs->slot];
        size_t nw = gm_slot_words(st->gmm, gs, st->words, st->n_words, tmp);
        ms->present = 1;
        ms->n_words = nw;
        ms->has_word = nw == 1;
        ms->word = nw == 1 ? tmp[0] : 0;
        ms->slot_id = gg_joaatf("slotid_vmod_%s_base_%s", st->m->name, gm_slot_name(gs->slot));
        size_t nr = 0;
        int bad_row = 0;
        for (size_t x = 0; x < kc; x++) {
            size_t ri = v->kids[kf + x];
            const gg_row_t *k = &v->rows[ri];
            if (k->slot != ms->slot_id) continue;
            if (nr < MS_ROWS) ms->rows[nr] = ri;
            nr++;
            if (k->list != 1 || row_has_kids(v, k->guid)) bad_row = 1;
        }
        ms->n_rows = nr < MS_ROWS ? nr : MS_ROWS;
        ms->locked = nw > 1 || nr > 1 || bad_row;
    }
    free(tmp);
    return 0;
}

static int has_u32(const uint32_t *v, size_t n, uint32_t x) {
    for (size_t i = 0; i < n; i++) if (v[i] == x) return 1;
    return 0;
}

typedef struct { uint32_t item, slot; } madd_t;
typedef struct { int slot, has_old, has_new; uint32_t old, nw; } mchange_t;
typedef struct {
    const gg_row_t *row;
    size_t row_index;
    long vi;                      /* index in v.veh */
    uint32_t *words;
    size_t n_words;
    size_t *remove; size_t n_remove;
    madd_t *add; size_t n_add;
    mchange_t *changes; size_t n_changes;
    gm_want_t *want; size_t n_want;
    uint32_t finish;              /* a finish plan */
    int is_finish;
} mplan_t;

static void mplan_free(mplan_t *p) { free(p->words); free(p->remove); free(p->add); free(p->changes); free(p->want); memset(p, 0, sizeof *p); }

/* garage._mod_changes */
static int mod_changes(const gg_view_t *v, const mstate_t *st, const gm_want_t *want, size_t nw, mplan_t *p, char *err, size_t err_sz) {
    p->words = malloc(sizeof(uint32_t) * (st->n_words + nw + 1));
    p->n_words = st->n_words;
    memcpy(p->words, st->words, sizeof(uint32_t) * st->n_words);
    p->remove = calloc(nw + 1, sizeof *p->remove);
    p->add = calloc(nw + 1, sizeof *p->add);
    p->changes = calloc(nw + 1, sizeof *p->changes);
    for (size_t i = 0; i < nw; i++) {
        const mslot_t *ss = &st->slots[want[i].slot];
        if (!ss->present) return gg_fail(err, err_sz, "mod_wrong_slot");
        if (ss->locked) return gg_fail(err, err_sz, "mod_slot_locked");
        int has_old = ss->has_word;
        uint32_t old = ss->word;
        uint32_t want_item = want[i].has_word ? want[i].item : 0;
        const gg_row_t *have = ss->n_rows ? &v->rows[ss->rows[0]] : NULL;
        int rows_ok = (!have && !want_item) || (have && have->item == want_item);
        int same = has_old == want[i].has_word && (!has_old || old == want[i].word);
        if (same && rows_ok) continue;
        if (!same) {
            if (!has_old) p->words[p->n_words++] = want[i].word;
            else if (!want[i].has_word) {
                size_t k = 0;
                while (k < p->n_words && p->words[k] != old) k++;
                if (k < p->n_words) { memmove(p->words + k, p->words + k + 1, sizeof(uint32_t) * (p->n_words - k - 1)); p->n_words--; }
            } else {
                size_t k = 0;
                while (k < p->n_words && p->words[k] != old) k++;
                if (k < p->n_words) p->words[k] = want[i].word;
            }
        }
        if (!rows_ok) {
            if (have) p->remove[p->n_remove++] = ss->rows[0];
            if (want_item) { p->add[p->n_add].item = want_item; p->add[p->n_add].slot = ss->slot_id; p->n_add++; }
        }
        mchange_t *ch = &p->changes[p->n_changes++];
        ch->slot = want[i].slot;
        ch->has_old = has_old;
        ch->old = old;
        ch->has_new = want[i].has_word;
        ch->nw = want[i].word;
    }
    for (size_t i = 0; i < p->n_words; i++)
        if (gm_is_tracker_word(p->words[i]) && !has_u32(st->words, st->n_words, p->words[i])) return gg_fail(err, err_sz, "verify_failed");
    for (size_t i = 0; i < p->n_add; i++) if (gm_is_tracker_item(p->add[i].item)) return gg_fail(err, err_sz, "verify_failed");
    return 0;
}

/* garage._finish_state */
typedef struct {
    const char *why;
    int has_item;
    uint32_t item;
    size_t at[3];
    int have_at;
    size_t rows[MS_ROWS];
    size_t n_rows;
    uint32_t slot;
} fstate_t;

static void finish_state(const gg_view_t *v, const mstate_t *st, const gg_row_t *r, fstate_t *out) {
    memset(out, 0, sizeof *out);
    out->why = st ? st->why : "layout";
    if (!st || out->why) return;
    const g6g_model_t *m = st->m ? gg_model(st->m->hash) : NULL;
    if (!st->words || !m || !m->name[0]) { out->why = "layout"; return; }
    const uint32_t *w = st->words;
    for (int k = 0; k < 3; k++) {
        int n = 0;
        size_t at = 0;
        for (size_t i = 0; i < st->n_words; i++) {
            const gm_finish_t *f = gm_finish_of_part(w[i]);
            if (f && f->parts[k] == w[i]) { n++; at = i; }
        }
        if (n != 1) { out->why = "paint_layout"; return; }
        out->at[k] = at;
    }
    uint32_t seen[8];
    int ns = 0;
    for (size_t i = 0; i < st->n_words; i++)
        if (gm_finish_of_part(w[i]) && !has_u32(seen, (size_t)ns, w[i]) && ns < 8) seen[ns++] = w[i];
    if (ns != 3) { out->why = "paint_layout"; return; }
    size_t kf, kc;
    gg_kids(v, r->guid, &kf, &kc);
    out->slot = gg_joaatf("slotid_vmod_%s_base_manufacturer_paint_type", m->name);
    uint32_t pns = gg_joaatf("slotid_vmod_%s_base_paynspray_paint", m->name);
    int pns_hit = 0;
    for (size_t x = 0; x < kc; x++) {
        size_t ri = v->kids[kf + x];
        if (v->rows[ri].slot == out->slot && out->n_rows < MS_ROWS) out->rows[out->n_rows++] = ri;
        if (v->rows[ri].slot == pns) pns_hit = 1;
    }
    out->have_at = 1;
    uint32_t i0 = gm_finish_of_part(w[out->at[0]])->item, i1 = gm_finish_of_part(w[out->at[1]])->item,
             i2 = gm_finish_of_part(w[out->at[2]])->item;
    if (i0 == i1 && i1 == i2) { out->has_item = 1; out->item = i0; }
    if (pns_hit) out->why = "paint_pns";
}

/* garage._finish_changes: 1 changed (the plan filled), 0 as asked already, -1 refused */
static int finish_changes(const gg_view_t *v, const fstate_t *fs, const mstate_t *st, uint32_t item, mplan_t *p, char *err, size_t err_sz) {
    if (fs->why) return gg_fail(err, err_sz, !strcmp(fs->why, "paint_layout") || !strcmp(fs->why, "paint_pns") ? fs->why : "read_only");
    const gm_finish_t *f = gm_finish(item);
    if (fs->n_rows > 1) return gg_fail(err, err_sz, "mod_slot_locked");
    for (size_t i = 0; i < fs->n_rows; i++)
        if (v->rows[fs->rows[i]].list != 1 || row_has_kids(v, v->rows[fs->rows[i]].guid)) return gg_fail(err, err_sz, "mod_slot_locked");
    uint32_t want_item = f->shop ? item : 0;
    uint32_t *words = malloc(sizeof(uint32_t) * (st->n_words + 1));
    memcpy(words, st->words, sizeof(uint32_t) * st->n_words);
    for (int k = 0; k < 3; k++) words[fs->at[k]] = f->parts[k];
    int rows_ok = want_item ? (fs->n_rows == 1 && v->rows[fs->rows[0]].item == want_item) : fs->n_rows == 0;
    int same = !memcmp(words, st->words, sizeof(uint32_t) * st->n_words);
    if (same && rows_ok) { free(words); return 0; }
    p->words = words;
    p->n_words = st->n_words;
    p->remove = calloc(2, sizeof *p->remove);
    p->add = calloc(2, sizeof *p->add);
    if (!rows_ok) {
        for (size_t i = 0; i < fs->n_rows; i++) p->remove[p->n_remove++] = fs->rows[i];
        if (want_item) { p->add[0].item = want_item; p->add[0].slot = fs->slot; p->n_add = 1; }
    }
    for (size_t i = 0; i < p->n_words; i++)
        if (gm_is_tracker_word(words[i]) && !has_u32(st->words, st->n_words, words[i])) return gg_fail(err, err_sz, "verify_failed");
    p->is_finish = 1;
    p->finish = item;
    return 1;
}

static int cmp_row_triple(const void *a, const void *b) {
    const long long *x = a, *y = b;
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

/* One garage._apply_mods: `ents` are the {key, set} (or {key, finish}) entries. */
static int apply_mods_pass(gjsav_t *j, const g6_garage_mod_t *ents, size_t nents, int finish, gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t tn, inv_idx;
    if (g6_section(j, GG_SEC_INV, &t, &tn, &inv_idx, err, err_sz) < 0) return gg_fail(err, err_sz, "garage_layout");
    gg_view_t v;
    if (gg_view(t, tn, &v, err, err_sz) < 0) return -1;
    const uint8_t *vt;
    size_t vn, vidx;
    gg_recs_t rs;
    memset(&rs, 0, sizeof rs);
    if (g6_section(j, GG_SEC_VEH, &vt, &vn, &vidx, err, err_sz) < 0 || gg_recs(vt, vn, &rs, err, err_sz) < 0) {
        gg_view_free(&v);
        return gg_fail(err, err_sz, "garage_layout");
    }
    int rc = -1;
    car_t *cars = calloc(v.n_veh + 1, sizeof *cars);
    mstate_t *states = calloc(v.n_veh + 1, sizeof *states);
    mplan_t *plan_ = calloc(nents + 1, sizeof *plan_);
    size_t np = 0;
    uint8_t *t2 = NULL, *vt2 = NULL;
    gg_view_t v2;
    gg_recs_t rs2;
    int have_v2 = 0, have_rs2 = 0;
    ctx_t c;
    int have_c = 0;
    built_t bt = {0};
    cars_of(&v, &rs, cars);
    for (size_t i = 0; i < v.n_veh; i++) if (mods_state(&v, &rs, &cars[i], &v.rows[v.veh[i]], &states[i]) < 0) { gg_fail(err, err_sz, "out of memory"); goto out; }
    /* _plan_mods */
    for (size_t e = 0; e < nents; e++) {
        long hit = -1;
        int nh = 0;
        for (size_t i = 0; i < v.n_veh; i++)
            if ((uint32_t)v.rows[v.veh[i]].cols[VC_KEY] == ents[e].key) { if (hit < 0) hit = (long)i; nh++; }
        if (!nh) { gg_fail(err, err_sz, "stale_item"); goto out; }
        if (nh != 1) { gg_fail(err, err_sz, "record_shared"); goto out; }
        const gg_row_t *r = &v.rows[v.veh[hit]];
        mstate_t *st = &states[hit];
        mplan_t *p = &plan_[np];
        memset(p, 0, sizeof *p);
        if (finish) {
            fstate_t fs;
            finish_state(&v, st, r, &fs);
            int fr = finish_changes(&v, &fs, st, ents[e].finish, p, err, err_sz);
            if (fr < 0) { mplan_free(p); goto out; }
            if (!fr) continue;
        } else {
            if (st->why) { gg_fail(err, err_sz, "read_only"); goto out; }
            gm_want_t want[G6G_MOD_MAX];
            const char *code = NULL;
            if (gm_check(st->m->hash, ents[e].slot, ents[e].word, ents[e].has_word, (size_t)ents[e].n, 0, want, &code) < 0) {
                gg_fail(err, err_sz, code);
                goto out;
            }
            if (mod_changes(&v, st, want, (size_t)ents[e].n, p, err, err_sz) < 0) { mplan_free(p); goto out; }
            if (!p->n_changes) { mplan_free(p); continue; }
            p->want = malloc(sizeof(gm_want_t) * (size_t)ents[e].n);
            memcpy(p->want, want, sizeof(gm_want_t) * (size_t)ents[e].n);
            p->n_want = (size_t)ents[e].n;
        }
        p->row = r;
        p->row_index = v.veh[hit];
        p->vi = hit;
        np++;
    }
    if (!np) { rc = 0; goto out; }
    /* the rows taken out */
    {
        size_t nrem = 0;
        size_t *removed = calloc(v.n_rows + 1, sizeof *removed);
        for (size_t i = 0; i < np; i++) for (size_t q = 0; q < plan_[i].n_remove; q++) removed[nrem++] = plan_[i].remove[q];
        if (nrem) {
            int sr = splice_rows(j, inv_idx, &v, removed, nrem, err, err_sz);
            free(removed);
            if (sr < 0) goto out;
        } else {
            free(removed);
        }
    }
    /* the rows put in (fresh GUIDs, as the game writes a new row for a new item) */
    size_t nnew = 0;
    for (size_t i = 0; i < np; i++) nnew += plan_[i].n_add;
    gg_view_t vv;
    int have_vv = 0;
    if (nnew) {
        const uint8_t *t1;
        size_t tn1, idx1;
        if (g6_section(j, GG_SEC_INV, &t1, &tn1, &idx1, err, err_sz) < 0) { gg_fail(err, err_sz, "garage_layout"); goto out; }
        if (gg_view(t1, tn1, &vv, err, err_sz) < 0) goto out;
        have_vv = 1;
        size_t cap = (size_t)ITEM_MAX + ITEM_HEADROOM;
        if (vv.n_items > cap) cap = vv.n_items;
        if (vv.n_items + nnew > cap) {
            gg_failf(err, err_sz, "item_limit: lucia: %zu in use, %zu to add, at most %zu; vehicles of both characters are kept in lucia's inventory",
                     vv.n_items, nnew, cap);
            goto out;
        }
        if (ctx_load(j, &vv, &c, err, err_sz) < 0) goto out;
        have_c = 1;
        upgrade_rows_t *ur = calloc(np + 1, sizeof *ur);
        uint32_t (*ri)[2] = NULL;
        (void)ri;
        uint32_t *items = malloc(sizeof(uint32_t) * (nnew + 1)), *slots_ = malloc(sizeof(uint32_t) * (nnew + 1));
        size_t at = 0;
        for (size_t i = 0; i < np; i++) {
            ur[i].guid = plan_[i].row->guid;
            ur[i].n = (int)plan_[i].n_add;
            ur[i].rows_item = items + at;
            ur[i].rows_slot = slots_ + at;
            for (size_t q = 0; q < plan_[i].n_add; q++) { items[at] = plan_[i].add[q].item; slots_[at] = plan_[i].add[q].slot; at++; }
        }
        int br = build_all(&vv, &c, NULL, 0, NULL, 0, ur, np, &bt, err, err_sz);
        free(ur); free(items); free(slots_);
        if (br < 0) goto out;
        size_t n2;
        if (write_inventory(t1, tn1, &vv, &bt, &t2, &n2, err, err_sz) < 0) goto out;
        if (verify_inventory(t2, n2, &vv, &bt, err, err_sz) < 0) goto out;
        if (gjsav_replace(j, idx1, t2, n2, err, err_sz) < 0) goto out;
    }
    /* the records' word lists */
    {
        const uint8_t *vt1;
        size_t vn1, vidx1;
        if (g6_section(j, GG_SEC_VEH, &vt1, &vn1, &vidx1, err, err_sz) < 0) goto out;
        gg_recs_t r1;
        if (gg_recs(vt1, vn1, &r1, err, err_sz) < 0) goto out;
        gj_edits ed;
        gj_edits_init(&ed);
        size_t nedit = 0;
        for (size_t i = 0; i < np; i++) {
            const mstate_t *st = &states[plan_[i].vi];
            if (plan_[i].n_words == st->n_words && !memcmp(plan_[i].words, st->words, sizeof(uint32_t) * st->n_words)) continue;
            const gg_rec_t *r = &r1.r[st->index];
            uint8_t *raw = NULL;
            size_t rn = 0;
            if (!r->raw || gg_record_set_words(r->raw, r->raw_n, plan_[i].words, plan_[i].n_words, &raw, &rn) < 0) {
                gj_edits_free(&ed); gg_recs_free(&r1); gg_fail(err, err_sz, "verify_failed"); goto out;
            }
            uint32_t crc = gg_crc32(raw, rn);
            gj_buf b;
            gj_buf_init(&b);
            for (size_t q = 0; q < rn; q++) gj_buf_printf(&b, q ? ",%u" : "%u", raw[q]);
            gj_edits_add(&ed, r->bytes_data.s, r->bytes_data.e, b.data, b.len);
            gj_buf_free(&b);
            char cb[24];
            snprintf(cb, sizeof cb, "%lld", r->crc_signed ? (long long)(int32_t)crc : (long long)crc);
            gj_edits_add(&ed, r->crc_tok.s, r->crc_tok.e, cb, strlen(cb));
            free(raw);
            nedit++;
        }
        if (nedit) {
            size_t vn2;
            int ra = gj_edits_apply(&ed, vt1, vn1, &vt2, &vn2);
            gj_edits_free(&ed);
            size_t count = r1.count;
            if (ra < 0 || gg_recs(vt2, vn2, &rs2, err, err_sz) < 0) { gg_recs_free(&r1); gg_fail(err, err_sz, "verify_failed"); goto out; }
            have_rs2 = 1;
            int bad = rs2.count != count;
            for (size_t q = 0; !bad && q < count; q++) {
                int edited = 0;
                for (size_t i = 0; i < np; i++) if (states[plan_[i].vi].index == (long)q &&
                    !(plan_[i].n_words == states[plan_[i].vi].n_words && !memcmp(plan_[i].words, states[plan_[i].vi].words, sizeof(uint32_t) * plan_[i].n_words))) edited = 1;
                const gg_rec_t *a = &r1.r[q], *b2 = &rs2.r[q];
                if (!edited) bad = a->el.e - a->el.s != b2->el.e - b2->el.s || memcmp(vt1 + a->el.s, vt2 + b2->el.s, a->el.e - a->el.s);
                else bad = !b2->raw;
            }
            gg_recs_free(&r1);
            if (bad || gjsav_replace(j, vidx1, vt2, vn2, err, err_sz) < 0) { gg_fail(err, err_sz, "verify_failed"); goto out; }
        } else {
            gj_edits_free(&ed);
            gg_recs_free(&r1);
        }
    }
    /* read back: each car is still the same vehicle, its rows are the old ones less those taken out and the new ones, and
     * its words and slots read back as planned */
    {
        const uint8_t *tt;
        size_t ttn;
        const uint8_t *vv2;
        size_t vvn;
        if (g6_section(j, GG_SEC_INV, &tt, &ttn, NULL, err, err_sz) < 0 || gg_view(tt, ttn, &v2, err, err_sz) < 0) { gg_fail(err, err_sz, "verify_failed"); goto out; }
        have_v2 = 1;
        gg_recs_t r3;
        if (g6_section(j, GG_SEC_VEH, &vv2, &vvn, NULL, err, err_sz) < 0 || gg_recs(vv2, vvn, &r3, err, err_sz) < 0) { gg_fail(err, err_sz, "verify_failed"); goto out; }
        car_t *cars2 = calloc(v2.n_veh + 1, sizeof *cars2);
        cars_of(&v2, &r3, cars2);
        int bad = 0;
        for (size_t i = 0; i < np && !bad; i++) {
            const gg_row_t *r = plan_[i].row;
            long ri2 = gg_find_guid(&v2, r->guid);
            long vi2 = -1;
            for (size_t q = 0; q < v2.n_veh; q++) if (v2.veh[q] == (size_t)ri2) vi2 = (long)q;
            if (ri2 < 0 || vi2 < 0) { bad = 1; break; }
            const gg_row_t *r2 = &v2.rows[ri2];
            mstate_t st2;
            mods_state(&v2, &r3, &cars2[vi2], r2, &st2);
            const mstate_t *st = &states[plan_[i].vi];
            if (st2.why || st2.n_words != plan_[i].n_words || memcmp(st2.words, plan_[i].words, sizeof(uint32_t) * st2.n_words) ||
                r2->parent_guid != r->parent_guid || r2->item != r->item || r2->slot != r->slot || r2->qty != r->qty ||
                r2->eq != r->eq || memcmp(r2->cols, r->cols, sizeof r->cols)) bad = 1;
            /* the rows under the car */
            long long (*before)[3] = calloc(v.n_rows + 1, sizeof *before), (*after)[3] = calloc(v2.n_rows + 1, sizeof *after);
            size_t nb = 0, na = 0, kf, kc;
            gg_kids(&v, r->guid, &kf, &kc);
            for (size_t x = 0; x < kc; x++) {
                size_t k = v.kids[kf + x];
                int gone = 0;
                for (size_t z = 0; z < plan_[i].n_remove; z++) gone |= plan_[i].remove[z] == k;
                if (gone) continue;
                before[nb][0] = v.rows[k].guid; before[nb][1] = v.rows[k].item; before[nb][2] = v.rows[k].slot; nb++;
            }
            gg_kids(&v2, r2->guid, &kf, &kc);
            for (size_t x = 0; x < kc; x++) {
                const gg_row_t *k = &v2.rows[v2.kids[kf + x]];
                after[na][0] = k->guid; after[na][1] = k->item; after[na][2] = k->slot; na++;
            }
            /* added = after rows not among the before rows; the rest must be the before rows, in order */
            size_t nadd = 0, kept = 0;
            long long (*added)[3] = calloc(na + 1, sizeof *added);
            for (size_t a = 0; a < na; a++) {
                int in_before = 0;
                for (size_t b2 = 0; b2 < nb; b2++) if (!memcmp(before[b2], after[a], sizeof after[a])) in_before = 1;
                if (in_before) { if (kept >= nb || memcmp(before[kept], after[a], sizeof after[a])) bad = 1; kept++; }
                else { added[nadd][0] = after[a][1]; added[nadd][1] = after[a][2]; added[nadd][2] = 0; nadd++; }
            }
            if (kept != nb || nadd != plan_[i].n_add) bad = 1;
            if (!bad) {
                long long (*want_add)[3] = calloc(plan_[i].n_add + 1, sizeof *want_add);
                for (size_t q = 0; q < plan_[i].n_add; q++) { want_add[q][0] = plan_[i].add[q].item; want_add[q][1] = plan_[i].add[q].slot; }
                qsort(added, nadd, sizeof *added, cmp_row_triple);
                qsort(want_add, nadd, sizeof *want_add, cmp_row_triple);
                if (nadd && memcmp(added, want_add, sizeof *added * nadd)) bad = 1;
                free(want_add);
            }
            for (size_t a = 0; a < nadd; a++) if (gm_is_tracker_item((uint32_t)added[a][0])) bad = 1;
            free(before); free(after); free(added);
            for (size_t q = 0; !bad && q < plan_[i].n_want; q++) {
                const gm_want_t *w = &plan_[i].want[q];
                const mslot_t *ss = st2.slots ? &st2.slots[w->slot] : NULL;
                int ok = ss && ss->present && ss->has_word == w->has_word && (!w->has_word || ss->word == w->word);
                int changed = 0;
                for (size_t z = 0; z < plan_[i].n_changes; z++) changed |= plan_[i].changes[z].slot == w->slot;
                if (ok && changed) {
                    uint32_t want_item = w->has_word ? w->item : 0;
                    ok = want_item ? (ss->n_rows == 1 && v2.rows[ss->rows[0]].item == want_item) : ss->n_rows == 0;
                }
                if (!ok) bad = 1;
            }
            for (size_t q = 0; !bad && q < st2.n_words; q++)
                if (gm_is_tracker_word(st2.words[q]) && !has_u32(st->words, st->n_words, st2.words[q])) bad = 1;
            if (!bad && plan_[i].is_finish) {
                fstate_t fs2;
                finish_state(&v2, &st2, r2, &fs2);
                if (fs2.why || !fs2.has_item || fs2.item != plan_[i].finish) bad = 1;
            }
            mstate_free(&st2);
        }
        free(cars2);
        gg_recs_free(&r3);
        if (bad) { gg_fail(err, err_sz, "verify_failed"); goto out; }
    }
    /* the log */
    for (size_t i = 0; i < np; i++) {
        const mstate_t *st = &states[plan_[i].vi];
        const gg_row_t *r = plan_[i].row;
        char lab[96], el[200], to[1200] = "", from[1200] = "";
        model_label_of(st->m->hash, lab, sizeof lab);
        esc(el, sizeof el, lab);
        if (plan_[i].is_finish) {
            const gm_finish_t *f = gm_finish(plan_[i].finish);
            logf_(log, "{\"what\":\"garage\",\"step\":\"paint\",\"key\":\"%08x\",\"label\":\"Paint finish (experimental): %s\","
                       "\"to\":\"%s\",\"finish\":\"%08x\",\"shift\":%s,\"rows\":{\"added\":%zu,\"removed\":%zu},\"experimental\":true,\"tested\":false}",
                  st->key, el, f->has_name ? f->name : "unnamed finish", plan_[i].finish, f->shift ? "true" : "false",
                  plan_[i].n_add, plan_[i].n_remove);
            continue;
        }
        for (size_t q = 0; q < plan_[i].n_changes; q++) {
            const mchange_t *ch = &plan_[i].changes[q];
            char a[80], b[80];
            if (ch->has_old) snprintf(a, sizeof a, "%s %08x", gm_slot_label(ch->slot), ch->old);
            else snprintf(a, sizeof a, "%s stock", gm_slot_label(ch->slot));
            if (ch->has_new) snprintf(b, sizeof b, "%s %08x", gm_slot_label(ch->slot), ch->nw);
            else snprintf(b, sizeof b, "%s stock", gm_slot_label(ch->slot));
            if (strlen(from) + strlen(a) + 3 < sizeof from) strcat(strcat(from, q ? ", " : ""), a);
            if (strlen(to) + strlen(b) + 3 < sizeof to) strcat(strcat(to, q ? ", " : ""), b);
        }
        logf_(log, "{\"what\":\"garage\",\"step\":\"mods\",\"model\":\"%08x\",\"key\":\"%08x\",\"label\":\"Mods (experimental): %s\","
                   "\"from\":\"%s\",\"to\":\"%s\",\"rows\":{\"added\":%zu,\"removed\":%zu},\"experimental\":true,\"tested\":false}",
              st->m->hash, st->key, el, from, to, plan_[i].n_add, plan_[i].n_remove);
        (void)r;
    }
    rc = 0;
out:
    for (size_t i = 0; i < np; i++) mplan_free(&plan_[i]);
    free(plan_);
    for (size_t i = 0; i < v.n_veh; i++) mstate_free(&states[i]);
    free(states);
    free(cars);
    free(t2);
    free(vt2);
    built_free(&bt);
    if (have_c) ctx_free(&c);
    if (have_vv) gg_view_free(&vv);
    if (have_v2) gg_view_free(&v2);
    if (have_rs2) gg_recs_free(&rs2);
    gg_recs_free(&rs);
    gg_view_free(&v);
    return rc;
}

static int apply_mods(gjsav_t *j, const g6_garage_choice_t *req, gj_buf *log, char *err, size_t err_sz) {
    if (!req->n_mods && !req->n_finishes) return 0;
    if (gm_load(err, err_sz) < 0) return -1;
    if (req->n_mods && apply_mods_pass(j, req->mods, req->n_mods, 0, log, err, err_sz) < 0) return -1;
    if (req->n_finishes && apply_mods_pass(j, req->finishes, req->n_finishes, 1, log, err, err_sz) < 0) return -1;
    return 0;
}

int g6_garage_apply(gjsav_t *j, const g6_garage_choice_t *req, gj_buf *log, char *err, size_t err_sz) {
    init();
    if (gg_data_ready(err, err_sz) < 0) return -1;
    if (req->n_unown) return gg_fail(err, err_sz, "not_supported_yet: garage properties.remove is not ported yet");
    if (req->n_untrack || req->renumber_all || req->n_renumber || req->untag_all || req->n_untag || req->n_owners ||
        req->tracker)
        return gg_fail(err, err_sz, "not_supported_yet: garage untrack/renumber/untag/owners/tracker are not ported yet");
    g6_garage_add_t *adds = calloc(req->n_add + req->n_replace + 1, sizeof *adds);
    if (!adds) return gg_fail(err, err_sz, "out of memory");
    memcpy(adds, req->add, sizeof *adds * req->n_add);
    size_t na = req->n_add;
    int rc = -1;
    if (req->n_remove || req->n_replace) {
        freed_t *freed = calloc(req->n_remove + req->n_replace + 1, sizeof *freed);
        int changed = 0;
        if (write_removes(j, req, freed, log, &changed, err, err_sz) < 0) { free(freed); goto out; }
        for (size_t i = 0; i < req->n_replace; i++) {
            const freed_t *f = &freed[req->n_remove + i];
            if (f->status != 1) continue;
            const g6_garage_replace_t *rp = &req->replace[i];
            g6_garage_add_t *a = &adds[na];
            memset(a, 0, sizeof *a);
            a->model = rp->model;
            a->record = rp->record;
            a->has_plate = rp->has_plate;
            memcpy(a->plate, rp->plate, 8);
            a->from_replace = 1;
            if (f->has_spot) { a->spot.set = 1; a->spot.pid = f->spot.pid; a->spot.ambient = f->spot.ambient; a->spot.k = f->spot.k; }
            if (rp->has_standout) {
                if (f->has_spot && f->spot.ambient) { free(freed); gg_fail(err, err_sz, "bad_spot"); goto out; }
                a->has_standout = 1;
                a->standout = rp->standout;
                a->record = G6G_REC_DONOR;
            } else {
                if (f->has_spot && f->spot.ambient && !req->experimental) { free(freed); gg_fail(err, err_sz, "experimental_only"); goto out; }
                a->police = rp->police;
                a->has_variant = rp->has_variant;
                a->variant = rp->variant;
                a->police_spec = rp->police_spec;
            }
            na++;
        }
        free(freed);
        if (changed) gjsav_begin_feature(j);
    }
    if (apply_mods(j, req, log, err, err_sz) < 0) goto out;     /* the mods and finishes of parked cars, in place, before the rest */
    if (apply_main(j, req, adds, na, log, err, err_sz) < 0) goto out;
    if (req->autosave == 1 && j->size > AUTOSAVE_MAX) { gg_fail(err, err_sz, "autosave_too_big"); goto out; }
    rc = 0;
out:
    free(adds);
    return rc;
}

/* ---- inspect: the save-dependent half of garage.read() ---- */
/* ---- inspect: a car's mods and paint finish (garage._mods_view, _finish_view) ---- */
static void emit_car_mods(gj_buf *o, const gg_view_t *v, const mstate_t *st, const gg_row_t *r) {
    gj_buf_printf(o, ",\"modEdit\":%s", st->why ? "false" : "true");
    if (st->why) gj_buf_printf(o, ",\"modWhy\":\"%s\",\"mods\":null", st->why);
    else {
        gj_buf_puts(o, ",\"modWhy\":null,\"mods\":{\"words\":[");
        int first = 1;
        for (size_t i = 0; i < st->n_words; i++) {
            if (gm_is_tracker_word(st->words[i])) continue;
            gj_buf_printf(o, "%s\"%08x\"", first ? "" : ",", st->words[i]);
            first = 0;
        }
        gj_buf_puts(o, "],\"slots\":{");
        first = 1;
        for (uint32_t q = 0; q < st->gmm->n_slots; q++) {
            const gm_slot_t *gs = &st->gmm->slots[q];
            const mslot_t *ss = &st->slots[gs->slot];
            gj_buf_printf(o, "%s\"%s\":{\"part\":", first ? "" : ",", gm_slot_name(gs->slot));
            first = 0;
            if (ss->has_word) gj_buf_printf(o, "\"%08x\"", ss->word); else gj_buf_puts(o, "null");
            if (ss->n_rows == 1) gj_buf_printf(o, ",\"item\":\"%08x\"", v->rows[ss->rows[0]].item); else gj_buf_puts(o, ",\"item\":null");
            gj_buf_printf(o, ",\"locked\":%s", ss->locked ? "true" : "false");
            if (ss->has_word && !gm_has_option(gs, ss->word) && gm_swap_slot(ss->word) >= 0) {
                uint32_t d = gm_swap_donor(ss->word);
                gj_buf_printf(o, ",\"other\":\"%08x\"", d ? d : st->m->hash);
            }
            gj_buf_putc(o, '}');
        }
        gj_buf_puts(o, "}}");
    }
    fstate_t fs;
    finish_state(v, st, r, &fs);
    const gm_finish_t *f = fs.has_item ? gm_finish(fs.item) : NULL;
    gj_buf_puts(o, ",\"paintFinish\":{\"item\":");
    if (f) gj_buf_printf(o, "\"%08x\"", f->item); else gj_buf_puts(o, "null");
    if (f && f->has_name) { char el[200]; esc(el, sizeof el, f->name); gj_buf_printf(o, ",\"name\":\"%s\"", el); } else gj_buf_puts(o, ",\"name\":null");
    gj_buf_printf(o, ",\"shift\":%s,\"edit\":%s,\"why\":", f && f->shift ? "true" : "false", fs.why ? "false" : "true");
    if (fs.why) gj_buf_printf(o, "\"%s\"}", fs.why); else gj_buf_puts(o, "null}");
}

/* garage.mod_catalogue + paint_finishes: the editor's slots, the options of the save's own models, the finishes */
static void emit_mod_catalogue(gj_buf *o, const uint32_t *models, size_t nm) {
    gj_buf_puts(o, ",\"mods\":{\"experimental\":true,\"tested\":false,\"note\":\"Experimental, not tested on a PS5: changes the visible parts "
                   "of a parked car (or of a car you add) the way the game writes a mod-shop purchase (the part in the car's record, the shop's "
                   "item under the car). Back up your save first.\",\"newNote\":\"These slots are new in this version: experimental and not "
                   "tested on a PS5. They are written the way the game writes a shop purchase.\",\"slots\":[");
    for (int i = 0; i < gm_n_slots(); i++)
        gj_buf_printf(o, "%s{\"slot\":\"%s\",\"hash\":\"%08x\",\"label\":\"%s\",\"new\":%s}", i ? "," : "", gm_slot_name(i),
                      g6_joaat(gm_slot_name(i)), gm_slot_label(i), gm_slot_flags(i) & 1 ? "true" : "false");
    gj_buf_puts(o, "],\"models\":{");
    set32_t names = {0}, pnames = {0};          /* the parts whose names and wheel types go with the options; plate designs */
    int firstm = 1;
    for (size_t m = 0; m < nm; m++) {
        const gm_model_t *gm = gm_model(models[m]);
        if (!gm) continue;
        gj_buf_printf(o, "%s\"%08x\":[", firstm ? "" : ",", gm->hash);
        firstm = 0;
        for (uint32_t q = 0; q < gm->n_slots; q++) {
            const gm_slot_t *gs = &gm->slots[q];
            size_t no;
            uint32_t *opts = gm_options(gs, &no);
            size_t nl = 0;
            const uint32_t *lw = NULL;
            if (!strcmp(gm_slot_name(gs->slot), "livery")) lw = gm_liveries(gm->hash, &nl, NULL);
            gj_buf_printf(o, "%s{\"slot\":\"%s\",\"hash\":\"%08x\",\"label\":\"%s\",\"stock\":[", q ? "," : "", gm_slot_name(gs->slot),
                          g6_joaat(gm_slot_name(gs->slot)), gm_slot_label(gs->slot));
            for (uint32_t z = 0; z < gs->n_stock; z++) gj_buf_printf(o, "%s\"%08x\"", z ? "," : "", gs->stock[z]);
            gj_buf_puts(o, "],\"options\":[");
            for (size_t z = 0; z < no; z++) {
                gj_buf_printf(o, "%s\"%08x\"", z ? "," : "", opts[z]);
                set32_add(&names, opts[z]);
                if (!strcmp(gm_slot_name(gs->slot), "plate_front_rear") && gm_plate_name(opts[z])) set32_add(&pnames, opts[z]);
            }
            for (size_t z = 0; z < nl; z++) { gj_buf_printf(o, "%s\"%08x\"", no + z ? "," : "", lw[z]); set32_add(&names, lw[z]); }
            gj_buf_printf(o, "],\"nullable\":%s,\"new\":%s,\"model3d\":%s}", gs->nullable ? "true" : "false",
                          gm_slot_flags(gs->slot) & 1 ? "true" : "false", gm_slot_flags(gs->slot) & 2 ? "false" : "true");
            free(opts);
        }
        gj_buf_putc(o, ']');
    }
    gj_buf_puts(o, "},\"names\":{");
    int first = 1;
    for (size_t i = 0; i < names.n; i++) {
        const char *nm_ = gm_name(names.v[i]);
        if (!nm_ && set32_has(&pnames, names.v[i])) nm_ = gm_plate_name(names.v[i]);
        {
            const char *ln = NULL;
            int hit = 0;
            for (size_t m = 0; m < nm && !hit; m++) hit = gm_livery(models[m], names.v[i], &ln);   /* a livery's own name wins */
            if (hit) nm_ = ln;
        }
        if (!nm_) continue;
        char el[300];
        esc(el, sizeof el, nm_);
        gj_buf_printf(o, "%s\"%08x\":\"%s\"", first ? "" : ",", names.v[i], el);
        first = 0;
    }
    gj_buf_puts(o, "},\"groups\":{");
    first = 1;
    for (size_t i = 0; i < names.n; i++) {
        const char *g = gm_group(names.v[i]);
        if (!g) continue;
        char el[200];
        esc(el, sizeof el, g);
        gj_buf_printf(o, "%s\"%08x\":\"%s\"", first ? "" : ",", names.v[i], el);
        first = 0;
    }
    gj_buf_puts(o, "}},\"paintFinishes\":{\"experimental\":true,\"tested\":false,\"items\":[");
    for (int i = 0; i < gm_n_offer(); i++) {
        const gm_finish_t *f = gm_finish(gm_offer_at(i));
        char el[200];
        gj_buf_printf(o, "%s{\"item\":\"%08x\",\"name\":", i ? "," : "", f->item);
        if (f->has_name) { esc(el, sizeof el, f->name); gj_buf_printf(o, "\"%s\"", el); } else gj_buf_puts(o, "null");
        gj_buf_printf(o, ",\"shift\":%s,\"shop\":%s,\"film\":%s,\"flakes\":%s,\"seenOn\":[", f->shift ? "true" : "false",
                      f->shop ? "true" : "false", f->film, f->flakes ? "true" : "false");
        for (uint32_t z = 0; z < f->n_seen; z++) { esc(el, sizeof el, gm_str(f->seen[z])); gj_buf_printf(o, "%s\"%s\"", z ? "," : "", el); }
        gj_buf_printf(o, "],\"parts\":[\"%08x\",\"%08x\",\"%08x\"]}", f->parts[0], f->parts[1], f->parts[2]);
    }
    gj_buf_puts(o, "]}");
    set32_free(&names);
    set32_free(&pnames);
}

static void put_hex_or_null(gj_buf *o, const char *key, int have, uint32_t v) {
    if (have) gj_buf_printf(o, ",\"%s\":\"%08x\"", key, v);
    else gj_buf_printf(o, ",\"%s\":null", key);
}

static uint32_t trunk_size_of(uint32_t item) {
    int sizes[5] = {2, 4, 6, 10, 16};
    for (int i = 0; i < 5; i++) if (TRUNK_ITEM[sizes[i]] == item) return (uint32_t)sizes[i];
    return 0;
}

int g6_garage_inspect(const gjsav_t *j0, gj_buf *o, char *err, size_t err_sz) {
    gjsav_t *j = (gjsav_t *)j0;
    init();
    if (gg_data_ready(err, err_sz) < 0) return -1;
    const uint8_t *t;
    size_t tn;
    gj_buf_printf(o, "{\"feature\":\"garage\",\"size\":%zu,\"autosaveMax\":%u,\"itemLimit\":4095,\"itemReserve\":300,"
                     "\"itemMax\":%d,\"itemHeadroom\":%d,\"maxVehicles\":%d",
                  j->size, AUTOSAVE_MAX, ITEM_MAX, ITEM_HEADROOM, MAX_VEHICLES);
    gg_view_t v;
    ctx_t c;
    char perr[64] = {0};
    int have_v = g6_section(j, GG_SEC_INV, &t, &tn, NULL, perr, sizeof perr) == 0 && gg_view(t, tn, &v, perr, sizeof perr) == 0;
    if (have_v && ctx_load(j, &v, &c, perr, sizeof perr) < 0) { gg_view_free(&v); have_v = 0; }
    if (!have_v) {
        gj_buf_puts(o, ",\"problem\":");
        gj_buf_esc(o, perr[0] ? perr : "garage_layout");
    } else {
        gj_buf_puts(o, ",\"problem\":null");
    }
    if (have_v) {
        size_t cap = (size_t)ITEM_MAX + ITEM_HEADROOM;
        if (v.n_items > cap) cap = v.n_items;
        gj_buf_printf(o, ",\"items\":%zu,\"itemsFree\":%zu", v.n_items, cap > v.n_items ? cap - v.n_items : 0);
        garage_t gs[128];
        size_t ngs = garages(&v, NULL, 0, gs, 128);
        spots_t taken = {0};
        taken_spots(&v, &taken);
        set32_t modm = {0};
        car_t *cars = calloc(v.n_veh + 1, sizeof *cars);
        cars_of(&v, &c.recs, cars);
        gj_buf_puts(o, ",\"vehicles\":[");
        for (size_t i = 0; i < v.n_veh; i++) {
            const gg_row_t *r = &v.rows[v.veh[i]];
            const car_t *car = &cars[i];
            const g6g_model_t *mi = gg_model_by_item(r->item);
            uint32_t mh = mi ? mi->hash : 0;
            int have_mh = mi != NULL, modded = 0;
            const g6g_model_t *slot_m = NULL;
            uint32_t key = (uint32_t)r->cols[VC_KEY];
            size_t hits[4];
            size_t nh = key ? gg_recs_by_id(&c.recs, key, hits, 4) : 0;
            const gg_rec_t *rec1 = nh == 1 ? &c.recs.r[hits[0]] : NULL;
            uint32_t rm;
            if (rec1 && rec1->raw && gg_record_model(rec1->raw, rec1->raw_n, &rm) == 0 && gg_model(rm) && (!have_mh || rm != mh)) {
                slot_m = mi;
                mh = rm;
                have_mh = 1;
                modded = 1;
            }
            const gg_row_t *par = by_guid(&v, r->parent_guid);
            const char *where = par && par->slot == S_GARAGE ? "garage" : par == &v.rows[v.exclusive] ? "exclusive" :
                                r->cols[VC_IMPOUND] ? "impound" : "storage";
            char spot_id[48] = "";
            if (!strcmp(where, "garage")) {
                const gg_row_t *cont = by_guid(&v, par->parent_guid);
                const gg_row_t *prop = cont ? by_guid(&v, cont->parent_guid) : NULL;
                const g6g_property_t *pp = prop ? gg_property(prop->item) : NULL;
                if (prop && pp && pp->kind == PK_IMPOUND) where = "impound";
                else if (prop && spot_index(r->slot) >= 0)
                    snprintf(spot_id, sizeof spot_id, "%08x:%s%d", prop->item, cont->slot == S_AMBIENT ? "ambient:" : "",
                             spot_index(r->slot));
            } else if (r->cols[VC_PROP] && spot_index((uint32_t)r->cols[VC_PARK]) >= 0) {
                uint32_t pid = (uint32_t)r->cols[VC_PROP];
                int ms = 0, ma = 0;
                for (size_t q = 0; q < ngs; q++) if (gs[q].pid == pid) { if (gs[q].ambient) ma = 1; else ms = 1; }
                snprintf(spot_id, sizeof spot_id, "%08x:%s%d", pid, !ms && ma ? "ambient:" : "", spot_index((uint32_t)r->cols[VC_PARK]));
            }
            const char *storage = NULL;
            if (!strcmp(where, "storage")) {
                uint32_t pi = par ? par->item : 0;
                storage = par && pi == VEHICLE_STORAGE_PERSONAL ? "personal" : par && pi == VEHICLE_STORAGE_POOL ? "pool" : "other";
            }
            uint32_t ser = (uint32_t)r->cols[VC_SERIAL];
            /* tracked: the serial named in ScriptVehicleTracking under $0xfc9de891 */
            int tracked = 0;
            if (ser) {
                const uint8_t *tt;
                size_t ttn;
                char e2[64];
                if (g6_section(j, GG_SEC_TRACK, &tt, &ttn, NULL, e2, sizeof e2) == 0) {
                    char nd[48], nd2[48];
                    snprintf(nd, sizeof nd, "\"%s\":%lld,", K_TRACK_SERIAL, (long long)(int32_t)ser);
                    snprintf(nd2, sizeof nd2, "\"%s\":%u,", K_TRACK_SERIAL, ser);
                    tracked = memfind(tt, ttn, nd) || memfind(tt, ttn, nd2);
                    snprintf(nd, sizeof nd, "\"%s\":%lld}", K_TRACK_SERIAL, (long long)(int32_t)ser);
                    snprintf(nd2, sizeof nd2, "\"%s\":%u}", K_TRACK_SERIAL, ser);
                    tracked |= memfind(tt, ttn, nd) || memfind(tt, ttn, nd2);
                }
            }
            uint32_t ow = (uint32_t)r->cols[VC_OWNER];
            const char *owner = ow == g6_joaat("player_jason") ? "jason" : ow == g6_joaat("player_lucia") ? "lucia" : NULL;
            const g6g_variant_t *pv = police_variant(&c, r);
            char lab[128], el[260];
            if (have_mh) model_label_of(mh, lab, sizeof lab);
            else snprintf(lab, sizeof lab, "%08x", r->item);
            esc(el, sizeof el, lab);
            if (i) gj_buf_putc(o, ',');
            gj_buf_puts(o, "{");
            gj_buf_printf(o, "\"model\":");
            if (have_mh) gj_buf_printf(o, "\"%08x\"", mh); else gj_buf_puts(o, "null");
            gj_buf_printf(o, ",\"item\":\"%08x\",\"label\":\"%s\",\"where\":\"%s\"", r->item, el, where);
            if (storage) gj_buf_printf(o, ",\"storage\":\"%s\"", storage); else gj_buf_puts(o, ",\"storage\":null");
            gj_buf_printf(o, ",\"guid\":\"%016llx\",\"tracked\":%s,\"modded\":%s", (unsigned long long)r->guid,
                          tracked ? "true" : "false", modded ? "true" : "false");
            if (slot_m) { model_label_of(slot_m->hash, lab, sizeof lab); esc(el, sizeof el, lab); gj_buf_printf(o, ",\"slotModel\":\"%s\"", el); }
            else gj_buf_puts(o, ",\"slotModel\":null");
            if (owner) gj_buf_printf(o, ",\"owner\":\"%s\"", owner); else gj_buf_puts(o, ",\"owner\":null");
            gj_buf_printf(o, ",\"policeLook\":%s", pv || is_police_look(&c, r) ? "true" : "false");
            put_hex_or_null(o, "policeVariant", pv != NULL, pv ? pv->key : 0);
            if (pv) { esc(el, sizeof el, pv->label); gj_buf_printf(o, ",\"policeVariantLabel\":\"%s\"", el); }
            else gj_buf_puts(o, ",\"policeVariantLabel\":null");
            gj_buf_printf(o, ",\"heldBack\":%s", mi && (mi->flags & MF_HELD) ? "true" : "false");
            put_hex_or_null(o, "property", r->cols[VC_PROP] != 0, (uint32_t)r->cols[VC_PROP]);
            int sk = spot_index((uint32_t)r->cols[VC_PARK]);
            if (sk >= 0) gj_buf_printf(o, ",\"spot\":%d", sk); else gj_buf_puts(o, ",\"spot\":null");
            if (spot_id[0]) gj_buf_printf(o, ",\"spotId\":\"%s\"", spot_id); else gj_buf_puts(o, ",\"spotId\":null");
            gj_buf_printf(o, ",\"record\":%s", key ? "true" : "false");
            put_hex_or_null(o, "key", key != 0, key);
            if (car->have_plate) { esc(el, sizeof el, car->plate); gj_buf_printf(o, ",\"plate\":\"%s\"", el); }
            else gj_buf_puts(o, ",\"plate\":null");
            int pe = !car->why || !strcmp(car->why, "no_plate") || !strcmp(car->why, "street_record");
            gj_buf_printf(o, ",\"plateEdit\":%s", pe ? "true" : "false");
            if (car->why) gj_buf_printf(o, ",\"plateWhy\":\"%s\"", car->why); else gj_buf_puts(o, ",\"plateWhy\":null");
            gj_buf_printf(o, ",\"plateState\":\"%s\",\"plateTested\":%s,\"plateReverts\":%s", car->state,
                          car->tested ? "true" : "false", car->reverts ? "true" : "false");
            /* upgrades */
            const char *uwhy = car->why && strcmp(car->why, "no_plate") ? car->why : NULL;
            uint32_t *w = NULL;
            size_t wn = 0;
            if (!uwhy && (car->index < 0 || rec_words(&c.recs.r[car->index], &w, &wn) < 0 || !mi || !mi->name[0])) uwhy = "layout";
            gj_buf_printf(o, ",\"upgradeEdit\":%s", uwhy ? "false" : "true");
            if (uwhy) gj_buf_printf(o, ",\"upgradeWhy\":\"%s\",\"upgrades\":null", uwhy);
            else {
                gj_buf_puts(o, ",\"upgradeWhy\":null,\"upgrades\":{");
                const char *grp[3] = {"installed", "canAdd", "blocked"};
                int st_[3];
                size_t kf, kc;
                gg_kids(&v, r->guid, &kf, &kc);
                for (int q = 0; q < 3; q++) {
                    uint32_t sh = gg_joaatf("slotid_vmod_%s_base_%s", mi->name, UPGRADE_SLOT[q]);
                    int other = 0, hw = 0;
                    for (size_t x = 0; x < kc; x++) {
                        const gg_row_t *k = &v.rows[v.kids[kf + x]];
                        if (k->slot == sh && k->item != UPGRADE_ITEM[q]) other = 1;
                    }
                    for (size_t x = 0; x < wn; x++) hw |= w[x] == UPGRADE_WORD[q];
                    st_[q] = other ? 2 : hw ? 0 : 1;
                }
                for (int g = 0; g < 3; g++) {
                    gj_buf_printf(o, "%s\"%s\":[", g ? "," : "", grp[g]);
                    int first = 1;
                    for (int q = 0; q < 3; q++) if (st_[q] == g) { gj_buf_printf(o, "%s\"%s\"", first ? "" : ",", UPGRADE_NAME[q]); first = 0; }
                    gj_buf_putc(o, ']');
                }
                gj_buf_putc(o, '}');
            }
            free(w);
            {
                mstate_t ms;
                if (gm_load(perr, sizeof perr) == 0 && mods_state(&v, &c.recs, car, r, &ms) == 0) {
                    emit_car_mods(o, &v, &ms, r);
                    mstate_free(&ms);
                }
                if (have_mh) set32_add(&modm, mh);
            }
            gj_buf_printf(o, ",\"nameWords\":[\"%08x\",\"%08x\"]", (uint32_t)r->cols[VC_B3], (uint32_t)r->cols[VC_A5]);
            /* trunk */
            {
                size_t kf, kc;
                gg_kids(&v, r->guid, &kf, &kc);
                const gg_row_t *tr = NULL;
                for (size_t x = 0; x < kc && !tr; x++) if (v.rows[v.kids[kf + x]].slot == S_TRUNK) tr = &v.rows[v.kids[kf + x]];
                if (!tr) gj_buf_puts(o, ",\"trunk\":{\"size\":0,\"item\":null,\"guid\":null,\"slots\":0}");
                else {
                    size_t f2, c2;
                    gg_kids(&v, tr->guid, &f2, &c2);
                    gj_buf_printf(o, ",\"trunk\":{\"size\":%u,\"item\":\"%08x\",\"guid\":\"%016llx\",\"slots\":%zu}",
                                  trunk_size_of(tr->item), tr->item, (unsigned long long)tr->guid, c2);
                }
            }
            if (mi) gj_buf_printf(o, ",\"trunkGame\":%d", mi->trunk);
            else gj_buf_puts(o, ",\"trunkGame\":null");
            gj_buf_printf(o, ",\"repairCost\":%lld,\"bits\":%lld,\"preset\":\"%08x\"}", r->cols[VC_REPAIR], r->cols[VC_BITS],
                          (uint32_t)r->cols[VC_PRESET]);
        }
        gj_buf_puts(o, "]");
        free(cars);
        emit_mod_catalogue(o, modm.v, modm.n);
        set32_free(&modm);
        /* spots */
        gj_buf_puts(o, ",\"spots\":[");
        int first = 1, nfree = 0;
        for (size_t q = 0; q < ngs; q++) {
            const g6g_property_t *p = gg_property(gs[q].pid);
            char el[200];
            esc(el, sizeof el, p ? p->label : "");
            for (int k = 0; k < gs[q].capacity; k++) {
                int fr = !spots_has(&taken, gs[q].pid, gs[q].ambient, k);
                if (fr && !gs[q].ambient) nfree++;
                gj_buf_printf(o, "%s{\"id\":\"%08x:%s%d\",\"property\":\"%08x\",\"label\":\"%s\",\"garage\":\"garage_0%d\","
                                 "\"ambient\":%s,\"index\":%d,\"free\":%s,\"experimental\":%s}",
                              first ? "" : ",", gs[q].pid, gs[q].ambient ? "ambient:" : "", k, gs[q].pid, el, gs[q].capacity,
                              gs[q].ambient ? "true" : "false", k, fr ? "true" : "false", gs[q].ambient ? "true" : "false");
                first = 0;
            }
        }
        gj_buf_printf(o, "],\"freeSpots\":%d", nfree);
        free(taken.v);
        /* propertiesOwned */
        {
            const uint8_t *s_t;
            size_t s_n;
            int rule = 0;
            for (size_t q = 0; q < v.n_owned; q++) { const g6g_property_t *p = gg_property(v.owned[q].pid); if (p && p->counted) rule++; }
            gg_stats_t *st = g6_section(j, GG_SEC_STATS, &s_t, &s_n, NULL, perr, sizeof perr) == 0 ? gg_stats_open(s_t, s_n, perr, sizeof perr) : NULL;
            double dv;
            long long iv = 0;
            int ty, have = st && gg_stats_get(st, g6_joaat("propertiesowned"), 0, STORY000, &dv, &iv, &ty) == 1;
            if (have) gj_buf_printf(o, ",\"propertiesOwned\":{\"value\":%lld,\"rule\":%d,\"consistent\":%s}", iv, rule, iv == rule ? "true" : "false");
            else gj_buf_printf(o, ",\"propertiesOwned\":{\"value\":null,\"rule\":%d,\"consistent\":false}", rule);
            gg_stats_close(st);
        }
    }
    /* properties */
    gj_buf_puts(o, ",\"properties\":[");
    static const char *const KN[] = {"garage", "safehouse", "story", "impound", "unavailable", "edition", "property"};
    for (int i = 0; i < gg_n_properties; i++) {
        const g6g_property_t *p = &gg_properties[i];
        const gg_owned_t *ow = have_v ? gg_owned(&v, p->id) : NULL;
        long long state = 0;
        int have_state = 0;
        if (have_v) for (size_t q = 0; q < c.n_unlock && !have_state; q++) if (c.unlock[q].hash == p->id) { state = c.unlock[q].state; have_state = 1; }
        char el[200];
        esc(el, sizeof el, p->label);
        gj_buf_printf(o, "%s{\"id\":\"%08x\",\"kind\":\"%s\",\"label\":\"%s\",\"owned\":%s", i ? "," : "", p->id, KN[p->kind], el,
                      ow ? "true" : "false");
        if (ow) gj_buf_printf(o, ",\"layoutOk\":%s", ow->shape_ok ? "true" : "false"); else gj_buf_puts(o, ",\"layoutOk\":null");
        gj_buf_printf(o, ",\"experimental\":%s", is_exp_kind(p->kind) ? "true" : "false");
        if (have_state) gj_buf_printf(o, ",\"catalog\":%lld", state); else gj_buf_puts(o, ",\"catalog\":null");
        gj_buf_printf(o, ",\"counted\":%s,\"sold\":%s,\"storyGiven\":%s,\"removable\":%s}", p->counted ? "true" : "false",
                      p->sold ? "true" : "false", p->story ? "true" : "false", p->unown[0] ? "false" : "true");
    }
    gj_buf_puts(o, "]");
    /* edition cars owned */
    gj_buf_puts(o, ",\"editionCars\":[");
    for (int i = 0; i < gg_n_editions; i++) {
        const g6g_edition_t *e = &gg_editions[i];
        int have = 0;
        for (size_t q = 0; have_v && q < v.n_veh && !have; q++) {
            const gg_row_t *r = &v.rows[v.veh[q]];
            have = r->slot == e->slot && by_guid(&v, r->parent_guid) == &v.rows[v.exclusive];
        }
        gj_buf_printf(o, "%s{\"model\":\"%08x\",\"owned\":%s}", i ? "," : "", e->model, have ? "true" : "false");
    }
    gj_buf_puts(o, "]}");
    if (have_v) { ctx_free(&c); gg_view_free(&v); }
    return 0;
}
