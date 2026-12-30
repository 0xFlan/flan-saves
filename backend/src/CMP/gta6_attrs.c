/* Attributes: player.py (attributes, criminal profile, relationship, vest), levels.py, growth.py and All stats.
 *
 * Port of Save Garage player.py, levels.py, growth.py, savedit.py (stats_table, _apply_stats) and copyedits.py
 * (_stats) (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE;
 * see GTA6-NOTICE.txt). Every value is replaced in place after its old token is checked; nothing is re-serialised. */
#include "gta6_attrs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_sw.h"

#define SEC_CHAR 0x22a87829u            /* PlayerCharacter */
#define SEC_LOOKS 0x9653b39du           /* PlayerAppearance */
#define SEC_INV 0xd3f59a5eu             /* Inventory */
#define SEC_STATS 0x0635cbd9u
#define SEC_PHYS 0x46f14889u            /* ScriptCharacterPhysique */

#define K_SETS "$0xdad204f6"
#define K_NAME "$0xacec22be"
#define K_ATTRS "$0x749dbb9e"
#define K_PROFILE "$0x177caa16"
#define K_PROFILE_LEVEL "$0x5a5b3473"
#define K_REL "$0xab1347a3"
#define K_REL_CAP "$0x41319109"
#define K_REL_LOW "$0xe32a3fbf"
#define K_REL_LEVEL "$0x650b110b"
#define K_REL_OFF "$0xa166f47a"
#define K_REL_LOCKED "$0x5a51aa09"
#define K_OUTFITS "$0x32fe6867"
#define K_PARTS "$0x5e8a4ee1"
#define K_ARMOUR "$0x45b925e3"
#define K_MAX "$0x9f8e2fa0"
#define K_PART_FLAG "$0x8034969a"
#define K_CACHED "$0x65be54f8"
#define K_ACTIVE "$0x6a7e136d"
#define K_SAVED "$0x05d6ce7c"
#define K_KITS "$0xfb5bb20d"
#define K_KIT "$0x65121749"
#define K_KIT_STATE "$0x3eaddcd7"
#define KIT_BASE 0x44e21c90u
#define K_INVENTORIES "$0x789bdd41"
#define K_INVENTORY_ID "$0x3e226822"
#define K_WARDROBE "$0x9098d12e"
#define K_ITEM "$0xbe8e255c"
#define K_SLOT "$0x12ae4287"
#define K_FLAG "$0x63b44f39"

#define N_ATTRS 37
#define METER_SLOT 24
#define METER_FULL 100
static const int SKILL_SLOTS[7] = {9, 10, 13, 15, 19, 20, 35};
#define SKILL_MIN 1
#define SKILL_MAX 99
#define PROFILE_MIN -100.0
#define PROFILE_MAX 4.0
#define PROFILE_FORCE_LEVEL 0
#define REL_FORCE_LEVEL 4
#define N_PARTS 6
#define VEST_PART 1
#define VEST_ARMOUR 150.0

static const char *const WHO[2] = {"lucia", "jason"};
static const char *const WHO_NAME[2] = {"Lucia", "Jason"};
static const uint32_t INVENTORY_ID[2] = {0xc0000002u, 0xc0000003u};

static uint32_t set_name(int w) { return g6_joaat(WHO[w]); }
static uint32_t outfit_key(int w) { return g6_joaat(w ? "player_jason" : "player_lucia"); }
static uint32_t vest_black(int w) {
    return g6_joaat(w ? "garment_s01_armortorsomilitary_mr1_000_001" : "garment_s01_armortorsomilitary_fr1_000_001");
}
static int is_vest(int w, uint32_t h) {
    char b[64];
    for (int k = 1; k <= 4; k++) {
        snprintf(b, sizeof b, "garment_s01_armortorsomilitary_%s_000_%03d", w ? "mr1" : "fr1", k);
        if (g6_joaat(b) == h) return 1;
    }
    return 0;
}

static void hexkey(char *b, uint32_t h) { snprintf(b, 16, "$0x%08x", h); }

/* _spans: members of an object; a repeated key or anything but an object is layout_changed. */
static int spans(const uint8_t *t, size_t n, size_t s, sw_kv **m, size_t *c) {
    if (sw_members(t, n, s, m, c) < 0) return -1;
    if (sw_dup_keys(t, *m, *c)) { free(*m); *m = NULL; return -1; }
    return 0;
}

static int get(const uint8_t *t, const sw_kv *m, size_t c, const char *key, gj_span *v) {
    long i = sw_find(t, m, c, key);
    if (i < 0) return 0;
    *v = m[i].v;
    return 1;
}

/* ================================================================ player.py: finding the values */
/* _root: the PlayerCharacter payload's members. */
static int pl_root(const uint8_t *t, size_t n, sw_kv **m, size_t *c) {
    char k[16];
    hexkey(k, SEC_CHAR);
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, NULL) < 0) return -1;
    return spans(t, n, s.s, m, c);
}

/* _sets: the attribute set of each character (element spans). Codes: attributes_layout / layout_changed. */
static int pl_sets(const uint8_t *t, size_t n, const sw_kv *root, size_t nr, gj_span sets[2], const char **code) {
    gj_span arr;
    if (!get(t, root, nr, K_SETS, &arr) || t[arr.s] != '[') { *code = "attributes_layout"; return -1; }
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, arr.s, &el, &ne) < 0) { *code = "layout_changed"; return -1; }
    int have[2] = {0, 0};
    for (size_t i = 0; i < ne; i++) {
        if (t[el[i].s] != '{') { free(el); *code = "attributes_layout"; return -1; }
        sw_kv *m;
        size_t c;
        if (spans(t, n, el[i].s, &m, &c) < 0) { free(el); *code = "layout_changed"; return -1; }
        gj_span nm;
        uint32_t h;
        int who = -1;
        if (get(t, m, c, K_NAME, &nm) && sw_hash_of(t, n, nm, &h) == 0) {
            if (h == set_name(0)) who = 0;
            else if (h == set_name(1)) who = 1;
        }
        free(m);
        if (who < 0) continue;
        if (have[who]) { free(el); *code = "attributes_layout"; return -1; }
        have[who] = 1;
        sets[who] = el[i];
    }
    free(el);
    if (!have[0] || !have[1]) { *code = "attributes_layout"; return -1; }
    return 0;
}

/* _attributes: the int_array object and its 37 tokens. */
static int pl_attributes(const uint8_t *t, size_t n, gj_span set, size_t *obj, gj_span toks[N_ATTRS], const char **code) {
    sw_kv *m;
    size_t c;
    if (spans(t, n, set.s, &m, &c) < 0) { *code = "layout_changed"; return -1; }
    gj_span a;
    int ok = get(t, m, c, K_ATTRS, &a);
    free(m);
    if (!ok || t[a.s] != '{') { *code = "attributes_layout"; return -1; }
    sw_kv *om;
    size_t oc;
    if (spans(t, n, a.s, &om, &oc) < 0) { *code = "layout_changed"; return -1; }
    gj_span ct;
    int hc = get(t, om, oc, "$content", &ct);
    free(om);
    if (!hc || !gj_tok_raw_eq(t, ct, "\"int_array\"")) { *code = "attributes_layout"; return -1; }
    int has;
    gj_span inner, *tv;
    size_t nt;
    if (sw_typed_values(t, n, a.s, &has, &inner, &tv, &nt) < 0) { *code = "layout_changed"; return -1; }
    if (nt != N_ATTRS) { free(tv); *code = "attributes_layout"; return -1; }
    for (size_t i = 0; i < nt; i++) {
        if (!sw_is_int(t, tv[i])) { free(tv); *code = "attributes_layout"; return -1; }
        toks[i] = tv[i];
    }
    free(tv);
    *obj = a.s;
    return 0;
}

static int pl_member_tok(const uint8_t *t, size_t n, gj_span set, const char *key, gj_span *tok) {
    sw_kv *m;
    size_t c;
    if (spans(t, n, set.s, &m, &c) < 0) return -1;
    int ok = get(t, m, c, key, tok);
    free(m);
    return ok ? 0 : 1;
}

/* _profile: the criminal profile token (a float), else layout_changed. */
static int pl_profile(const uint8_t *t, size_t n, gj_span set, gj_span *tok) {
    if (pl_member_tok(t, n, set, K_PROFILE, tok) != 0 || !sw_is_float(t, *tok)) return -1;
    return 0;
}

typedef struct {
    long long value, lower, cap, level;
    int locked, disabled;
    gj_span tok[6];                      /* value, lowerCap, cap, level, locked, disabled */
} rel_t;

static int pl_relationship(const uint8_t *t, const sw_kv *root, size_t nr, rel_t *r) {
    static const char *ik[4] = {K_REL, K_REL_LOW, K_REL_CAP, K_REL_LEVEL};
    long long *iv[4] = {&r->value, &r->lower, &r->cap, &r->level};
    for (int i = 0; i < 4; i++) {
        gj_span v;
        if (!get(t, root, nr, ik[i], &v) || !sw_is_int(t, v)) return -1;
        *iv[i] = sw_tok_ll(t, v);
        r->tok[i] = v;
    }
    static const char *bk[2] = {K_REL_LOCKED, K_REL_OFF};
    int *bv[2] = {&r->locked, &r->disabled};
    for (int i = 0; i < 2; i++) {
        gj_span v;
        if (!get(t, root, nr, bk[i], &v)) return -1;
        if (gj_tok_raw_eq(t, v, "true")) *bv[i] = 1;
        else if (gj_tok_raw_eq(t, v, "false")) *bv[i] = 0;
        else return -1;
        r->tok[4 + i] = v;
    }
    if (r->lower > r->cap) return -1;
    return 0;
}

static const char *rel_problem(const rel_t *r) {
    return r->disabled ? "relationship_disabled" : r->locked ? "relationship_locked" : NULL;
}

/* ---- PlayerAppearance: armour parts and the outfit worn now ---- */
typedef struct {
    int present;
    size_t nparts;
    gj_span armour[16], max[16], flag[16];
    int too_many;
    gj_span cached;
    int in_outfit;                       /* -1 can't tell, 0, 1 */
    gj_span entry;
} outfit_t;

/* The SavedOutfits record of the outfit worn now; 0 found (rec = element span), -1 none / can't tell. */
static int active_record(const uint8_t *t, size_t n, const sw_kv *m, size_t c, gj_span *rec) {
    gj_span act, saved;
    if (!get(t, m, c, K_ACTIVE, &act) || !get(t, m, c, K_SAVED, &saved)) return -1;
    uint32_t active = 0;
    int have_active = sw_hash_of(t, n, act, &active) == 0;
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, saved.s, &el, &ne) < 0) return -1;
    int hits = 0;
    for (size_t i = 0; i < ne; i++) {
        sw_kv *rm;
        size_t rc;
        if (spans(t, n, el[i].s, &rm, &rc) < 0) { free(el); return -1; }
        gj_span k;
        uint32_t h;
        if (get(t, rm, rc, "$key", &k)) {
            int hk = sw_hash_of(t, n, k, &h) == 0;
            if ((hk && have_active && h == active) || (!hk && !have_active)) {
                hits++;
                *rec = el[i];
            }
        }
        free(rm);
    }
    free(el);
    if (!have_active || hits != 1) return -1;
    return 0;
}

/* The IncludedKits array of a record (0 ok). */
static int record_kits(const uint8_t *t, size_t n, gj_span rec, gj_span *kits) {
    sw_kv *m;
    size_t c;
    if (spans(t, n, rec.s, &m, &c) < 0) return -1;
    int ok = get(t, m, c, K_KITS, kits);
    free(m);
    return ok ? 0 : -1;
}

/* Whether any kit of the array is one of the character's vests: 1/0, -1 can't tell. */
static int kits_have_vest(const uint8_t *t, size_t n, gj_span kits, int w) {
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, kits.s, &el, &ne) < 0) return -1;
    int any = 0;
    for (size_t i = 0; i < ne; i++) {
        sw_kv *m;
        size_t c;
        if (spans(t, n, el[i].s, &m, &c) < 0) { free(el); return -1; }
        gj_span k;
        uint32_t h;
        if (get(t, m, c, K_KIT, &k) && sw_hash_of(t, n, k, &h) == 0 && is_vest(w, h)) any = 1;
        free(m);
    }
    free(el);
    return any;
}

static int in_outfit(const uint8_t *t, size_t n, const sw_kv *m, size_t c, int w) {
    gj_span rec, kits;
    if (active_record(t, n, m, c, &rec) < 0 || record_kits(t, n, rec, &kits) < 0) return -1;
    return kits_have_vest(t, n, kits, w);
}

/* _outfits: each character's armour parts and bCachedArmourValues. -1 layout_changed. */
static int pl_outfits(const uint8_t *t, size_t n, outfit_t out[2]) {
    memset(out, 0, 2 * sizeof(outfit_t));
    char k[16];
    hexkey(k, SEC_LOOKS);
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, K_OUTFITS, NULL) < 0 || t[s.s] != '[') return -1;
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, s.s, &el, &ne) < 0) return -1;
    for (size_t i = 0; i < ne; i++) {
        if (t[el[i].s] != '{') { free(el); return -1; }
        sw_kv *m;
        size_t c;
        if (spans(t, n, el[i].s, &m, &c) < 0) { free(el); return -1; }
        gj_span kv;
        uint32_t h;
        int who = -1;
        if (get(t, m, c, "$key", &kv) && sw_hash_of(t, n, kv, &h) == 0)
            who = h == outfit_key(0) ? 0 : h == outfit_key(1) ? 1 : -1;
        if (who < 0) { free(m); continue; }
        gj_span parts, cached;
        if (out[who].present || !get(t, m, c, K_PARTS, &parts) || !get(t, m, c, K_CACHED, &cached) || t[parts.s] != '[') {
            free(m); free(el);
            return -1;
        }
        outfit_t *o = &out[who];
        o->present = 1;
        o->cached = cached;
        o->entry = el[i];
        gj_span *pe;
        size_t np;
        if (sw_elements(t, n, parts.s, &pe, &np) < 0) { free(m); free(el); return -1; }
        for (size_t p = 0; p < np; p++) {
            sw_kv *pm;
            size_t pc;
            if (t[pe[p].s] != '{' || spans(t, n, pe[p].s, &pm, &pc) < 0) { free(pe); free(m); free(el); return -1; }
            gj_span a, x, f;
            if (pc != 3 || !get(t, pm, pc, K_ARMOUR, &a) || !get(t, pm, pc, K_MAX, &x) || !get(t, pm, pc, K_PART_FLAG, &f)) {
                free(pm); free(pe); free(m); free(el);
                return -1;
            }
            free(pm);
            if (p < 16) { o->armour[p] = a; o->max[p] = x; o->flag[p] = f; }
            else o->too_many = 1;
        }
        o->nparts = np;
        free(pe);
        o->in_outfit = in_outfit(t, n, m, c, who);
        free(m);
    }
    free(el);
    return 0;
}

enum { VS_UNKNOWN, VS_WORN, VS_STORED, VS_CAN_ADD, VS_NO_VEST };
static const char *const VS_NAME[] = {"unknown", "worn", "stored", "can_add", "no_vest"};

/* _vest_state. on: -1 None. *have: 0 when armour/top are None. */
static int vest_state(const uint8_t *t, const outfit_t *o, int owns, int on, double *armour, double *top, int *have) {
    *have = 0;
    if (!o || !o->present || o->nparts != N_PARTS) return VS_UNKNOWN;
    double a[N_PARTS], x[N_PARTS];
    int f[N_PARTS];
    for (int p = 0; p < N_PARTS; p++) {
        if (!sw_is_float(t, o->armour[p]) || !sw_is_float(t, o->max[p])) return VS_UNKNOWN;
        if (gj_tok_raw_eq(t, o->flag[p], "true")) f[p] = 1;
        else if (gj_tok_raw_eq(t, o->flag[p], "false")) f[p] = 0;
        else return VS_UNKNOWN;
        a[p] = sw_tok_d(t, o->armour[p]);
        x[p] = sw_tok_d(t, o->max[p]);
    }
    double sa = 0, sx = 0;
    for (int p = 0; p < N_PARTS; p++) { sa += a[p]; sx += x[p]; }
    *armour = sa;
    *top = sx;
    *have = 1;
    int cached_t = gj_tok_raw_eq(t, o->cached, "true"), cached_f = gj_tok_raw_eq(t, o->cached, "false");
    if ((!cached_t && !cached_f) || on < 0 || o->in_outfit < 0 || on != o->in_outfit) return VS_UNKNOWN;
    int kept = 0;
    for (int p = 0; p < N_PARTS; p++) if (a[p] != 0.0 || x[p] != 0.0) kept = 1;
    if (on) return kept ? VS_WORN : VS_UNKNOWN;
    if (kept) return VS_STORED;
    int any_flag = 0;
    for (int p = 0; p < N_PARTS; p++) if (f[p]) any_flag = 1;
    if (cached_t || any_flag) return VS_UNKNOWN;
    return owns ? VS_CAN_ADD : VS_NO_VEST;
}

/* money._data of a wardrobe column: element tokens (a typed {"$data":[...]} object or a bare list). */
static int col_data(const uint8_t *t, size_t n, const sw_kv *m, size_t c, const char *key, gj_span **toks, size_t *cnt) {
    *toks = NULL;
    *cnt = 0;
    gj_span v;
    if (!get(t, m, c, key, &v)) return 0;
    if (t[v.s] == '{') {
        gj_span d;
        int r = gj_member(t, n, v.s, "$data", &d);
        if (r == 1) return 0;
        if (r < 0) return -1;
        v = d;
    }
    if (t[v.s] == 'n') return 0;
    if (t[v.s] != '[') return -1;
    return sw_elements(t, n, v.s, toks, cnt);
}

static int tok_int(const uint8_t *t, gj_span s, long long *v) {
    sw_num x;
    sw_jval(t, s, &x);
    if (x.kind == SW_INT) { *v = x.i; return 1; }
    if (x.kind == SW_BOOL) { *v = x.i; return 1; }
    return 0;
}

typedef struct {
    int known;                           /* 0: the inventory couldn't be read (vests = {}, rows = {}) */
    int owns[2], on[2];                  /* on: -1 None */
    int has_row[2];
    size_t row_nth[2], row_idx[2];
    uint32_t row_vest[2];
} vests_t;

/* _vests and _vest_rows together. */
static void pl_vests(const uint8_t *t, size_t n, vests_t *v) {
    memset(v, 0, sizeof(*v));
    char k[16];
    hexkey(k, SEC_INV);
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, K_INVENTORIES, NULL) < 0 || t[s.s] != '[') return;
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, s.s, &el, &ne) < 0) return;
    vests_t tmp;
    memset(&tmp, 0, sizeof tmp);
    for (size_t nth = 0; nth < ne; nth++) {
        if (t[el[nth].s] != '{') { free(el); return; }    /* inv.get on a non-dict: AttributeError */
        sw_kv *m;
        size_t c;
        if (sw_members(t, n, el[nth].s, &m, &c) < 0) { free(el); return; }
        gj_span idv;
        long long iid;
        int who = -1;
        long ix = -1;
        for (size_t q = 0; q < c; q++) if (sw_key_is(t, m[q].k, K_INVENTORY_ID)) ix = (long)q;   /* last wins */
        if (ix >= 0) {
            idv = m[ix].v;
            if (tok_int(t, idv, &iid)) {
                uint32_t u = (uint32_t)((unsigned long long)iid & 0xffffffffu);
                if (u == INVENTORY_ID[0]) who = 0;
                else if (u == INVENTORY_ID[1]) who = 1;
            }
        }
        if (who < 0) { free(m); continue; }
        long wx = -1;
        for (size_t q = 0; q < c; q++) if (sw_key_is(t, m[q].k, K_WARDROBE)) wx = (long)q;
        gj_span *items = NULL, *slots = NULL, *flags = NULL;
        size_t ni = 0, ns = 0, nf = 0;
        if (wx >= 0 && t[m[wx].v.s] == '{') {
            sw_kv *wm;
            size_t wc;
            if (sw_members(t, n, m[wx].v.s, &wm, &wc) < 0) { free(m); free(el); return; }
            if (col_data(t, n, wm, wc, K_ITEM, &items, &ni) < 0 || col_data(t, n, wm, wc, K_SLOT, &slots, &ns) < 0 ||
                col_data(t, n, wm, wc, K_FLAG, &flags, &nf) < 0) {
                free(items); free(slots); free(flags); free(wm); free(m); free(el);
                return;
            }
            free(wm);
        }
        free(m);
        int any_vest = 0, known = 1, on = 0, row_found = 0;
        for (size_t i = 0; i < ni; i++) {
            long long x;
            if (!tok_int(t, items[i], &x)) continue;
            uint32_t h = (uint32_t)((unsigned long long)x & 0xffffffffu);
            if (!is_vest(who, h)) continue;
            any_vest = 1;
            long long sv;
            if (i < ns && tok_int(t, slots[i], &sv) && (uint32_t)((unsigned long long)sv & 0xffffffffu) == g6_joaat("slotid_wardrobe_armor_torso")) {
                int fb = i < nf && (gj_tok_raw_eq(t, flags[i], "true") || gj_tok_raw_eq(t, flags[i], "false"));
                if (!fb) known = 0;
                else if (gj_tok_raw_eq(t, flags[i], "true")) on = 1;
                if (fb && !row_found) {
                    row_found = 1;
                    tmp.has_row[who] = 1;
                    tmp.row_nth[who] = nth;
                    tmp.row_idx[who] = i;
                    tmp.row_vest[who] = h;
                }
            }
        }
        free(items); free(slots); free(flags);
        tmp.owns[who] = any_vest;
        tmp.on[who] = known ? on : -1;
    }
    free(el);
    *v = tmp;
    v->known = 1;
}

/* _active_kits: the IncludedKits array of the outfit worn now and whether a vest is among them; -1 can't locate. */
static int pl_active_kits(const uint8_t *t, size_t n, int w, gj_span *kits, int *present) {
    char k[16];
    hexkey(k, SEC_LOOKS);
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, K_OUTFITS, NULL) < 0 || t[s.s] != '[') return -1;
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, s.s, &el, &ne) < 0) return -1;
    for (size_t i = 0; i < ne; i++) {
        if (t[el[i].s] != '{') { free(el); return -1; }
        sw_kv *m;
        size_t c;
        if (spans(t, n, el[i].s, &m, &c) < 0) { free(el); return -1; }
        gj_span kv;
        uint32_t h;
        if (!get(t, m, c, "$key", &kv) || sw_hash_of(t, n, kv, &h) != 0 || h != outfit_key(w)) { free(m); continue; }
        gj_span rec;
        int r = active_record(t, n, m, c, &rec);
        free(m);
        free(el);
        if (r < 0 || record_kits(t, n, rec, kits) < 0 || t[kits->s] != '[') return -1;
        int pv = kits_have_vest(t, n, *kits, w);
        if (pv < 0) return -1;
        *present = pv;
        return 0;
    }
    free(el);
    return -1;
}

/* ================================================================ player.py: read */
static const struct { const char *key, *name; double score; int level; int has_seen; double lo, hi; int tested; } PROFILES[6] = {
    {"professional", "Professional", 4.0, 0, 1, 4.0, PROFILE_MAX, 1},
    {"hardened", "Hardened", -25.0, 0, 1, -27.0, -24.2, 1},
    {"violent", "Violent", -55.0, 0, 0, 0, 0, 0},
    {"psycho", "Psycho", -100.0, 0, 0, 0, 0, 0},
    {"psycho_breaking", "Psycho (Breaking Point)", -100.0, 2, 0, 0, 0, 0},
    {"irredeemable", "Irredeemable", -100.0, 3, 0, 0, 0, 0},
};

static const char *profile_tier(int have_v, double v, int have_level, long long level) {
    if (have_level && level >= 3) return "irredeemable";
    if (have_level && level) return "psycho_breaking";
    if (!have_v) return NULL;
    for (int i = 0; i < 6; i++) {
        if (PROFILES[i].level != 0) continue;
        if (PROFILES[i].has_seen && PROFILES[i].lo <= v && v <= PROFILES[i].hi) return PROFILES[i].key;
        if (!PROFILES[i].has_seen && sw_f32(v) == sw_f32(PROFILES[i].score)) return PROFILES[i].key;
    }
    return NULL;
}

static void put_str_or_null(gj_buf *o, const char *s) {
    if (!s) { gj_buf_puts(o, "null"); return; }
    gj_buf_putc(o, '"');
    gj_buf_esc(o, s);
    gj_buf_putc(o, '"');
}

static int section_text(const gjsav_t *j, uint32_t h, const uint8_t **t, size_t *n) {
    int idx = gjsav_find(j, h);
    if (idx < 0) return -1;
    *t = j->buf + j->off[idx];
    *n = j->sz[idx];
    return 0;
}

int g6_player_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t, *lt, *it;
    size_t n, ln, in;
    if (section_text(j, SEC_CHAR, &t, &n) < 0 || section_text(j, SEC_LOOKS, &lt, &ln) < 0)
        return sw_fail(err, err_sz, "layout_changed");
    sw_kv *root = NULL;
    size_t nr = 0;
    gj_span sets[2];
    const char *set_problem = "attributes_layout";
    int have_root = pl_root(t, n, &root, &nr) == 0, have_sets = 0;
    if (!have_root) set_problem = "layout_changed";
    else {
        const char *code = NULL;
        if (pl_sets(t, n, root, nr, sets, &code) == 0) { have_sets = 1; set_problem = NULL; }
        else set_problem = code;
    }
    outfit_t outfits[2];
    if (pl_outfits(lt, ln, outfits) < 0) memset(outfits, 0, sizeof outfits);
    vests_t vs;
    memset(&vs, 0, sizeof vs);
    if (section_text(j, SEC_INV, &it, &in) == 0) pl_vests(it, in, &vs);
    gj_buf_puts(out, "{\"feature\":\"player\",\"characters\":[");
    for (int w = 0; w < 2; w++) {
        if (w) gj_buf_putc(out, ',');
        gj_buf_printf(out, "{\"key\":\"%s\",\"name\":\"%s\"", WHO[w], WHO_NAME[w]);
        const char *aprob = set_problem;
        int have_meter = 0, meter = 0, skills[7];
        int have_level = 0, have_prof = 0;
        long long level = 0;
        double prof = 0;
        if (have_sets) {
            size_t obj;
            gj_span toks[N_ATTRS];
            const char *code = NULL;
            if (pl_attributes(t, n, sets[w], &obj, toks, &code) == 0) {
                have_meter = 1;
                meter = (int)sw_tok_ll(t, toks[METER_SLOT]);
                for (int i = 0; i < 7; i++) skills[i] = (int)sw_tok_ll(t, toks[SKILL_SLOTS[i]]);
            } else aprob = code;
            gj_span lv;
            if (pl_member_tok(t, n, sets[w], K_PROFILE_LEVEL, &lv) == 0 && sw_is_int(t, lv)) {
                have_level = 1;
                level = sw_tok_ll(t, lv);
            }
            gj_span pt;
            if (pl_profile(t, n, sets[w], &pt) == 0) { have_prof = 1; prof = sw_tok_d(t, pt); }
        }
        if (have_meter) {
            gj_buf_printf(out, ",\"meter\":%d,\"skills\":[", meter);
            for (int i = 0; i < 7; i++) gj_buf_printf(out, "%s%d", i ? "," : "", skills[i]);
            gj_buf_puts(out, "]");
        } else gj_buf_puts(out, ",\"meter\":null,\"skills\":null");
        gj_buf_puts(out, ",\"profile\":");
        if (have_prof) sw_buf_double(out, prof); else gj_buf_puts(out, "null");
        gj_buf_puts(out, ",\"profileTier\":");
        put_str_or_null(out, have_prof ? profile_tier(have_prof, prof, have_level, level) : NULL);
        if (have_level) gj_buf_printf(out, ",\"profileLevel\":%lld", level);
        else gj_buf_puts(out, ",\"profileLevel\":null");
        gj_buf_printf(out, ",\"profileHeld\":%s", have_level && level != PROFILE_FORCE_LEVEL ? "true" : "false");
        gj_buf_puts(out, ",\"attributesProblem\":");
        put_str_or_null(out, aprob);
        int owns = vs.known ? vs.owns[w] : -1;
        int on = vs.known ? vs.on[w] : -1;
        double armour = 0, top = 0;
        int have = 0;
        int state = vest_state(lt, &outfits[w], owns > 0, on, &armour, &top, &have);
        int can_wear = (state == VS_CAN_ADD || state == VS_STORED) && vs.known && vs.has_row[w];
        gj_buf_printf(out, ",\"vest\":{\"state\":\"%s\",\"armour\":", VS_NAME[state]);
        if (have) sw_buf_double(out, armour); else gj_buf_puts(out, "null");
        gj_buf_puts(out, ",\"max\":");
        if (have) sw_buf_double(out, top); else gj_buf_puts(out, "null");
        gj_buf_printf(out, ",\"owned\":%s,\"canWear\":%s}}", owns < 0 ? "null" : owns ? "true" : "false",
                      can_wear ? "true" : "false");
    }
    gj_buf_puts(out, "],\"relationship\":");
    rel_t rel;
    if (!have_root) gj_buf_puts(out, "{\"problem\":\"layout_changed\"}");
    else if (pl_relationship(t, root, nr, &rel) < 0) gj_buf_puts(out, "{\"problem\":\"layout_changed\"}");
    else {
        gj_buf_printf(out, "{\"value\":%lld,\"lowerCap\":%lld,\"cap\":%lld,\"level\":%lld,\"locked\":%s,\"disabled\":%s,\"problem\":",
                      rel.value, rel.lower, rel.cap, rel.level, rel.locked ? "true" : "false", rel.disabled ? "true" : "false");
        put_str_or_null(out, rel_problem(&rel));
        gj_buf_putc(out, '}');
    }
    free(root);
    gj_buf_puts(out, ",\"meterSlot\":24,\"meterFull\":100,\"skillSlots\":[9,10,13,15,19,20,35],\"skillMin\":1,"
                     "\"skillMax\":99,\"skillChoices\":[60,99],\"profileMin\":-100.0,\"profileMax\":4.0,"
                     "\"profileNewGame\":-25.0,\"vestArmour\":150.0,\"profiles\":[");
    for (int i = 0; i < 6; i++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\",\"name\":\"%s\",\"value\":", i ? "," : "", PROFILES[i].key, PROFILES[i].name);
        sw_buf_double(out, PROFILES[i].score);
        gj_buf_printf(out, ",\"level\":%d,\"seen\":[", PROFILES[i].level);
        if (PROFILES[i].has_seen) {
            sw_buf_double(out, PROFILES[i].lo);
            gj_buf_putc(out, ',');
            sw_buf_double(out, PROFILES[i].hi);
        }
        gj_buf_printf(out, "],\"tested\":%s}", PROFILES[i].tested ? "true" : "false");
    }
    gj_buf_puts(out, "],\"profileLevelMin\":0,\"profileLevelMax\":3,\"relationshipForceLevel\":4,\"profileForceLevel\":0,"
                     "\"risk\":{\"profileForce\":\"experimental\",\"profileLevel\":\"experimental\",\"meter\":\"caution\","
                     "\"skills\":\"experimental\",\"profile\":{\"jason\":\"tested\",\"lucia\":\"experimental\"},"
                     "\"relationship\":\"tested\",\"vest\":\"tested\",\"wearVest\":\"experimental\",\"removeVest\":\"tested\"},"
                     "\"removeVestPorted\":false}");
    return 0;
}

/* ================================================================ player.py: apply */
/* _number: 0 ok, -1 bad_value. */
static int number(sw_num v, int whole, long long *iv, double *dv) {
    if (v.kind != SW_INT && v.kind != SW_FLOAT) return -1;
    if (v.kind == SW_FLOAT && !isfinite(v.f)) return -1;
    if (whole) {
        if (v.kind == SW_FLOAT && floor(v.f) != v.f) return -1;
        if (v.kind == SW_INT && v.big) { *iv = v.f > 0 ? 9223372036854775807LL : -9223372036854775807LL - 1; return 0; }
        *iv = v.kind == SW_FLOAT ? (long long)v.f : v.i;
        return 0;
    }
    *dv = v.kind == SW_FLOAT ? v.f : (double)v.i;
    return 0;
}

int g6_player_parse(const uint8_t *t, size_t n, gj_span obj, g6_player_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    static const char *const keys[] = {"lucia", "jason", "relationship", "relationshipForce", NULL};
    static const char *const ckeys[] = {"meter", "skills", "profile", "profileLevel", "profileForce", "vest", "wearVest",
                                        "removeVest", NULL};
    if (!sw_jis_obj(t, obj) || !sw_jkeys_in(t, n, obj, keys)) return sw_fail(err, err_sz, "bad_request");
    out->set = 1;
    for (int w = 0; w < 2; w++) {
        gj_span c;
        sw_num x;
        if (sw_jget(t, n, obj, WHO[w], &c) != 0) continue;
        sw_jval(t, c, &x);
        if (x.kind == SW_NONE) continue;
        if (!sw_jis_obj(t, c) || !sw_jkeys_in(t, n, c, ckeys)) return sw_fail(err, err_sz, "bad_request");
        g6_player_char_t *pc = &out->c[w];
        pc->set = 1;
        gj_span v;
        if (sw_jget(t, n, c, "meter", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (!gj_tok_raw_eq(t, v, "\"full\"")) return sw_fail(err, err_sz, "bad_request");
            pc->meter = 1;
        }
        if (sw_jget(t, n, c, "skills", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (number(x, 1, &pc->skills, NULL) < 0) return sw_fail(err, err_sz, "bad_value");
            if (pc->skills < SKILL_MIN || pc->skills > SKILL_MAX) return sw_fail(err, err_sz, "out_of_range");
            pc->has_skills = 1;
        }
        if (sw_jget(t, n, c, "profile", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (number(x, 0, NULL, &pc->profile) < 0) return sw_fail(err, err_sz, "bad_value");
            if (!(PROFILE_MIN <= pc->profile && pc->profile <= PROFILE_MAX)) return sw_fail(err, err_sz, "out_of_range");
            pc->has_profile = 1;
        }
        if (sw_jget(t, n, c, "profileLevel", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (number(x, 1, &pc->level, NULL) < 0) return sw_fail(err, err_sz, "bad_value");
            if (pc->level < 0 || pc->level > 3) return sw_fail(err, err_sz, "out_of_range");
            pc->has_level = 1;
        }
        if (sw_jget(t, n, c, "profileForce", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (!gj_tok_raw_eq(t, v, "true")) return sw_fail(err, err_sz, "bad_request");
            if (pc->has_level && pc->level) return sw_fail(err, err_sz, "bad_request");
            pc->force = 1;
        }
        if (sw_jget(t, n, c, "vest", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (!gj_tok_raw_eq(t, v, "true")) return sw_fail(err, err_sz, "bad_request");
            pc->vest = 1;
        }
        if (sw_jget(t, n, c, "wearVest", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (!gj_tok_raw_eq(t, v, "true")) return sw_fail(err, err_sz, "bad_request");
            pc->wear_vest = 1;
        }
        if (sw_jget(t, n, c, "removeVest", &v) == 0 && (sw_jval(t, v, &x), x.kind != SW_NONE)) {
            if (!gj_tok_raw_eq(t, v, "true") || pc->vest || pc->wear_vest) return sw_fail(err, err_sz, "bad_request");
            pc->remove_vest = 1;
        }
    }
    gj_span r, f;
    sw_num rv = {0}, fv = {0};
    int hr = sw_jget(t, n, obj, "relationship", &r) == 0 && (sw_jval(t, r, &rv), rv.kind != SW_NONE);
    int hf = sw_jget(t, n, obj, "relationshipForce", &f) == 0 && (sw_jval(t, f, &fv), fv.kind != SW_NONE);
    if (hr && hf) return sw_fail(err, err_sz, "bad_request");
    if (hf) {
        if (!gj_tok_raw_eq(t, f, "true")) return sw_fail(err, err_sz, "bad_request");
        out->rel_force = 1;
    }
    if (hr) {
        if (number(rv, 1, &out->rel, NULL) < 0) return sw_fail(err, err_sz, "bad_value");
        out->has_rel = 1;
    }
    return 0;
}

/* Replace [s,e) of a malloc'd text with rep; returns the new text (old freed). */
static uint8_t *splice(uint8_t *t, size_t *n, size_t s, size_t e, const char *rep, size_t rl) {
    size_t nl = *n - (e - s) + rl;
    uint8_t *o = malloc(nl + 1);
    if (!o) { free(t); return NULL; }
    memcpy(o, t, s);
    memcpy(o + s, rep, rl);
    memcpy(o + s + rl, t + e, *n - e);
    o[nl] = 0;
    free(t);
    *n = nl;
    return o;
}

static void profile_token(double v, char out[64]) {
    v = sw_f32(v);
    snprintf(out, 64, "%.6f", v ? v : 0.0);
}

static int zero_tok(const uint8_t *t, gj_span s) { return sw_is_float(t, s) && sw_tok_d(t, s) == 0.0; }

int g6_player_apply(gjsav_t *j, const g6_player_choice_t *ch, gj_buf *log, char *err, size_t err_sz) {
    if (!ch || !ch->set) return 0;
    for (int w = 0; w < 2; w++)
        if (ch->c[w].remove_vest)
            return sw_fail(err, err_sz, "not_offered: removeVest needs the inventory row removal (items.remove_vests), not ported yet");
    uint8_t *t = NULL, *t0 = NULL, *lt = NULL, *inv = NULL;
    size_t n = 0, n0 = 0, ln = 0, inl = 0;
    int looks_changed = 0, inv_changed = 0;
    if (sw_section_copy(j, SEC_CHAR, &t, &n) < 0 || sw_section_copy(j, SEC_CHAR, &t0, &n0) < 0) {
        free(t);
        return sw_fail(err, err_sz, "layout_changed");
    }
    int logged = 0;
    const char *code = NULL;
#define BAIL(c) do { code = (c); goto fail; } while (0)
    for (int w = 0; w < 2; w++) {
        g6_player_char_t c = ch->c[w];
        long long want[N_ATTRS];
        int has_want[N_ATTRS] = {0};
        int any = 0;
        if (c.meter) { want[METER_SLOT] = METER_FULL; has_want[METER_SLOT] = 1; any = 1; }
        if (c.has_skills) for (int i = 0; i < 7; i++) { want[SKILL_SLOTS[i]] = c.skills; has_want[SKILL_SLOTS[i]] = 1; any = 1; }
        if (any) {
            sw_kv *root;
            size_t nr;
            gj_span sets[2];
            if (pl_root(t, n, &root, &nr) < 0) BAIL("layout_changed");
            if (pl_sets(t, n, root, nr, sets, &code) < 0) { free(root); goto fail; }
            free(root);
            size_t obj;
            gj_span toks[N_ATTRS];
            if (pl_attributes(t, n, sets[w], &obj, toks, &code) < 0) goto fail;
            sw_splices_t sp = {0};
            int meter_from = -1, skill_any = 0;
            for (int i = 0; i < N_ATTRS; i++) {
                if (!has_want[i]) continue;
                long long old = sw_tok_ll(t, toks[i]);
                if (want[i] <= old) continue;                       /* raise only */
                sw_sp_addf(&sp, toks[i].s, toks[i].e, "%lld", want[i]);
                if (i == METER_SLOT) meter_from = (int)old;
                else skill_any = 1;
            }
            if (sp.n) {
                uint8_t *nt;
                size_t nl;
                if (sw_sp_apply(&sp, t, n, &nt, &nl) < 0) { sw_sp_free(&sp); BAIL("verify_failed"); }
                free(t);
                t = nt;
                n = nl;
                logged = 1;
                if (log && meter_from >= 0) gj_buf_printf(log, "player: Special meter (%s) %d -> 100\n", WHO_NAME[w], meter_from);
                if (log && skill_any) gj_buf_printf(log, "player: Skills (%s) -> %lld\n", WHO_NAME[w], c.skills);
            }
            sw_sp_free(&sp);
        }
        if (c.force) {
            double target = c.has_profile ? c.profile : 4.0;
            sw_kv *root;
            size_t nr;
            gj_span sets[2];
            if (pl_root(t, n, &root, &nr) < 0) BAIL("layout_changed");
            if (pl_sets(t, n, root, nr, sets, &code) < 0) { free(root); goto fail; }
            free(root);
            gj_span lv;
            if (pl_member_tok(t, n, sets[w], K_PROFILE_LEVEL, &lv) != 0 || !sw_is_int(t, lv)) BAIL("layout_changed");
            if (sw_tok_ll(t, lv) != PROFILE_FORCE_LEVEL) {
                long long from = sw_tok_ll(t, lv);
                t = splice(t, &n, lv.s, lv.e, "0", 1);
                if (!t) BAIL("out of memory");
                logged = 1;
                if (log) gj_buf_printf(log, "player: Criminal profile level (%s) %lld -> 0 (forced)\n", WHO_NAME[w], from);
            } else {
                gj_span pt;
                if (pl_profile(t, n, sets[w], &pt) < 0) BAIL("layout_changed");
                char want_tok[64];
                profile_token(target, want_tok);
                if (!gj_tok_raw_eq(t, pt, want_tok)) BAIL("profile_not_held");
            }
            c.has_profile = 1;
            c.profile = target;
        } else if (c.has_level) {
            sw_kv *root;
            size_t nr;
            gj_span sets[2];
            if (pl_root(t, n, &root, &nr) < 0) BAIL("layout_changed");
            if (pl_sets(t, n, root, nr, sets, &code) < 0) { free(root); goto fail; }
            free(root);
            gj_span lv;
            if (pl_member_tok(t, n, sets[w], K_PROFILE_LEVEL, &lv) != 0 || !sw_is_int(t, lv)) BAIL("layout_changed");
            if (sw_tok_ll(t, lv) != c.level) {
                char b[24];
                long long from = sw_tok_ll(t, lv);
                snprintf(b, sizeof b, "%lld", c.level);
                t = splice(t, &n, lv.s, lv.e, b, strlen(b));
                if (!t) BAIL("out of memory");
                logged = 1;
                if (log) gj_buf_printf(log, "player: Criminal profile level (%s) %lld -> %lld\n", WHO_NAME[w], from, c.level);
            }
        }
        if (c.has_profile) {
            sw_kv *root;
            size_t nr;
            gj_span sets[2];
            if (pl_root(t, n, &root, &nr) < 0) BAIL("layout_changed");
            if (pl_sets(t, n, root, nr, sets, &code) < 0) { free(root); goto fail; }
            free(root);
            gj_span pt;
            if (pl_profile(t, n, sets[w], &pt) < 0) BAIL("layout_changed");
            char nt[64];
            profile_token(c.profile, nt);
            if (!gj_tok_raw_eq(t, pt, nt)) {
                t = splice(t, &n, pt.s, pt.e, nt, strlen(nt));
                if (!t) BAIL("out of memory");
                logged = 1;
                if (log) gj_buf_printf(log, "player: Criminal profile (%s) -> %s\n", WHO_NAME[w], nt);
            }
        }
    }
    if (ch->rel_force || ch->has_rel) {
        sw_kv *root;
        size_t nr;
        rel_t rel;
        if (pl_root(t, n, &root, &nr) < 0) BAIL("layout_changed");
        if (pl_relationship(t, root, nr, &rel) < 0) { free(root); BAIL("layout_changed"); }
        free(root);
        if (ch->rel_force) {
            sw_splices_t sp = {0};
            if (rel.locked) sw_sp_add(&sp, rel.tok[4].s, rel.tok[4].e, "false", 5);
            if (rel.disabled) sw_sp_add(&sp, rel.tok[5].s, rel.tok[5].e, "false", 5);
            if (rel.value != rel.cap) sw_sp_addf(&sp, rel.tok[0].s, rel.tok[0].e, "%lld", rel.cap);
            if (rel.level != REL_FORCE_LEVEL) sw_sp_addf(&sp, rel.tok[3].s, rel.tok[3].e, "%d", REL_FORCE_LEVEL);
            if (sp.n) {
                uint8_t *nt;
                size_t nl;
                if (sw_sp_apply(&sp, t, n, &nt, &nl) < 0) { sw_sp_free(&sp); BAIL("verify_failed"); }
                free(t);
                t = nt;
                n = nl;
                logged = 1;
                if (log) gj_buf_printf(log, "player: Relationship %lld -> %lld (forced)\n", rel.value, rel.cap);
            }
            sw_sp_free(&sp);
        } else {
            const char *p = rel_problem(&rel);
            if (p) BAIL(p);
            if (!(rel.lower <= ch->rel && ch->rel <= rel.cap)) BAIL("out_of_range");
            if (ch->rel != rel.value) {
                char b[24];
                snprintf(b, sizeof b, "%lld", ch->rel);
                t = splice(t, &n, rel.tok[0].s, rel.tok[0].e, b, strlen(b));
                if (!t) BAIL("out of memory");
                logged = 1;
                if (log) gj_buf_printf(log, "player: Relationship %lld -> %lld\n", rel.value, ch->rel);
            }
        }
    }
    int char_changed = n != n0 || memcmp(t, t0, n) != 0;
    /* the vest: armour for a bare vest, and 'wear the vest' */
    if (ch->c[0].vest || ch->c[0].wear_vest || ch->c[1].vest || ch->c[1].wear_vest) {
        if (sw_section_copy(j, SEC_LOOKS, &lt, &ln) < 0 || sw_section_copy(j, SEC_INV, &inv, &inl) < 0) BAIL("layout_changed");
        outfit_t outfits[2];
        if (pl_outfits(lt, ln, outfits) < 0) BAIL("layout_changed");
        vests_t vs;
        pl_vests(inv, inl, &vs);
        if (!vs.known) BAIL("layout_changed");
        sw_splices_t sp = {0};
        int flag_who[2] = {0, 0};
        for (int w = 0; w < 2; w++) {
            if (!ch->c[w].vest && !ch->c[w].wear_vest) continue;
            int wear = ch->c[w].wear_vest;
            double a, x;
            int have;
            int state = vest_state(lt, &outfits[w], vs.owns[w], vs.on[w], &a, &x, &have);
            if (state == VS_CAN_ADD) {
                const outfit_t *o = &outfits[w];
                if (!zero_tok(lt, o->armour[VEST_PART]) || !zero_tok(lt, o->max[VEST_PART]) ||
                    !gj_tok_raw_eq(lt, o->cached, "false")) { sw_sp_free(&sp); BAIL("verify_failed"); }
                sw_sp_add(&sp, o->armour[VEST_PART].s, o->armour[VEST_PART].e, "150.000000", 10);
                sw_sp_add(&sp, o->max[VEST_PART].s, o->max[VEST_PART].e, "150.000000", 10);
                sw_sp_add(&sp, o->cached.s, o->cached.e, "true", 4);
                if (log) gj_buf_printf(log, "player: Vest (%s) 0 -> 150\n", WHO_NAME[w]);
            } else if (state != VS_WORN && state != VS_STORED) {
                sw_sp_free(&sp);
                BAIL(state == VS_NO_VEST ? "no_vest" : "layout_changed");
            }
            if (wear && state != VS_WORN) {
                if (!vs.has_row[w]) { sw_sp_free(&sp); BAIL("no_vest"); }
                gj_span kits;
                int present;
                if (pl_active_kits(lt, ln, w, &kits, &present) < 0) { sw_sp_free(&sp); BAIL("layout_changed"); }
                if (!present) {
                    gj_buf nb;
                    gj_buf_init(&nb);
                    gj_buf_put(&nb, lt + kits.s, kits.e - kits.s - 1);
                    if (!(kits.e - kits.s == 2 && lt[kits.s] == '[' && lt[kits.s + 1] == ']')) gj_buf_putc(&nb, ',');
                    gj_buf_printf(&nb, "{\"%s\":{\"$data\":\"0x%08x\"},\"%s\":{\"$data\":\"0x%08x\"}}]", K_KIT,
                                  vs.row_vest[w] ? vs.row_vest[w] : vest_black(w), K_KIT_STATE, KIT_BASE);
                    sw_sp_add(&sp, kits.s, kits.e, nb.data, nb.len);
                    gj_buf_free(&nb);
                }
                flag_who[w] = 1;
                if (log) gj_buf_printf(log, "player: Wear the vest (%s) %s -> worn\n", WHO_NAME[w], VS_NAME[state]);
            }
        }
        if (sp.n) {
            uint8_t *nt;
            size_t nl;
            if (sw_sp_apply(&sp, lt, ln, &nt, &nl) < 0) { sw_sp_free(&sp); BAIL("verify_failed"); }
            free(lt);
            lt = nt;
            ln = nl;
            looks_changed = 1;
            logged = 1;
        }
        sw_sp_free(&sp);
        for (int w = 0; w < 2; w++) {
            if (!flag_who[w]) continue;
            /* je.put at [CODE, key(SEC_INV), K_INVENTORIES, nth, K_WARDROBE, K_FLAG, idx] */
            char k[16];
            hexkey(k, SEC_INV);
            gj_span s, el, wv, fv, tok;
            if (sw_walk(inv, inl, &s, G6_CODE_KEY, k, K_INVENTORIES, NULL) < 0 ||
                gj_array_n(inv, inl, s.s, vs.row_nth[w], &el) != 0 ||
                gj_member(inv, inl, el.s, K_WARDROBE, &wv) != 0 || gj_member(inv, inl, wv.s, K_FLAG, &fv) != 0 ||
                inv[fv.s] != '[' || gj_array_n(inv, inl, fv.s, vs.row_idx[w], &tok) != 0)
                BAIL("stale_item");
            if (!gj_tok_raw_eq(inv, tok, "false")) BAIL("verify_failed");
            inv = splice(inv, &inl, tok.s, tok.e, "true", 4);
            if (!inv) BAIL("out of memory");
            inv_changed = 1;
            logged = 1;
        }
    }
    if (!logged) {
        free(t); free(t0); free(lt); free(inv);
        return 0;
    }
    if (char_changed && sw_set_section(j, SEC_CHAR, t, n, err, err_sz) < 0) goto fail_err;
    if (looks_changed && sw_set_section(j, SEC_LOOKS, lt, ln, err, err_sz) < 0) goto fail_err;
    if (inv_changed && sw_set_section(j, SEC_INV, inv, inl, err, err_sz) < 0) goto fail_err;
    free(t); free(t0); free(lt); free(inv);
    return 0;
fail:
    sw_fail(err, err_sz, code ? code : "layout_changed");
fail_err:
    free(t); free(t0); free(lt); free(inv);
    return -1;
#undef BAIL
}

/* ================================================================ growth.py */
static const char *const CAP_QUAL[4] = {"healthmax", "staminamax", "meleestaminamax", "specialabilitymax"};
static const char *const CAP_LABEL[4] = {"Health capacity", "Stamina capacity", "Melee stamina capacity", "Focus capacity"};
#define CAP_MAX 100

typedef struct {
    int present;
    long long value, mirror;
    gj_span span[2];
    int have_points, have_rank;   /* the stats rows exist */
    sw_num points, rank;
    int consistent, out_of_step, can_line_up;
} cap_t;

typedef struct { int present; cap_t cap[4]; } gchar_t;

static uint32_t owner_char(int w) { return g6_joaat(w ? "charjason" : "charlucia"); }

static int is_plain_int(sw_num v) { return v.kind == SW_INT && !v.big; }

/* growth._inspect. Codes: growth_layout, layout_changed. */
static int growth_inspect(const uint8_t *t, size_t n, const sw_stats_t *st, gchar_t chars[2], const char **code) {
    memset(chars, 0, 2 * sizeof(gchar_t));
    char k[16], ka[16];
    hexkey(k, SEC_CHAR);
    hexkey(ka, g6_joaat("attributeSet"));
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, ka, NULL) < 0) { *code = "layout_changed"; return -1; }
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, s.s, &el, &ne) < 0) { *code = "layout_changed"; return -1; }
    for (size_t i = 0; i < ne; i++) {
        gj_span nm, at;
        if (t[el[i].s] != '{' || gj_member(t, n, el[i].s, K_NAME, &nm) != 0) { free(el); *code = "layout_changed"; return -1; }
        uint32_t h;
        int who = -1;
        if (sw_hash_of(t, n, nm, &h) == 0) who = h == g6_joaat("lucia") ? 0 : h == g6_joaat("jason") ? 1 : -1;
        if (who < 0) continue;
        if (gj_member(t, n, el[i].s, K_ATTRS, &at) != 0) { free(el); *code = "layout_changed"; return -1; }
        int has;
        gj_span inner, *tv;
        size_t nt;
        if (sw_typed_values(t, n, at.s, &has, &inner, &tv, &nt) < 0) { free(el); *code = "layout_changed"; return -1; }
        if (!has || nt < 34) { free(tv); free(el); *code = "growth_layout"; return -1; }
        for (size_t x = 0; x < nt; x++)
            if (!sw_is_int(t, tv[x])) { free(tv); free(el); *code = "growth_layout"; return -1; }
        gchar_t *gc = &chars[who];
        memset(gc, 0, sizeof(*gc));
        gc->present = 1;
        for (int q = 0; q < 4; q++) {
            cap_t *c = &gc->cap[q];
            c->present = 1;
            c->value = sw_tok_ll(t, tv[q]);
            c->mirror = sw_tok_ll(t, tv[q + 30]);
            c->span[0] = tv[q];
            c->span[1] = tv[q + 30];
            uint32_t qh = g6_joaat(CAP_QUAL[q]);
            c->have_points = sw_stats_value(st, g6_joaat("points"), qh, owner_char(who), &c->points) == 0;
            c->have_rank = sw_stats_value(st, g6_joaat("rank"), qh, owner_char(who), &c->rank) == 0;
            int all_int = c->have_points && c->have_rank && is_plain_int(c->points) && is_plain_int(c->rank);
            c->consistent = all_int && c->value == c->mirror && c->mirror == c->points.i && c->points.i == c->rank.i;
            int in_range = all_int && c->value >= 0 && c->value <= CAP_MAX && c->mirror >= 0 && c->mirror <= CAP_MAX &&
                           c->points.i >= 0 && c->points.i <= CAP_MAX && c->rank.i >= 0 && c->rank.i <= CAP_MAX;
            if (!in_range) {
                c->consistent = 0;
                c->out_of_step = 1;
                c->can_line_up = all_int;
            }
        }
        free(tv);
    }
    free(el);
    if (!chars[0].present || !chars[1].present) { *code = "growth_layout"; return -1; }
    return 0;
}

static void put_num(gj_buf *o, int have, sw_num v) {
    if (!have) { gj_buf_puts(o, "null"); return; }
    if (v.kind == SW_BOOL) gj_buf_puts(o, v.i ? "true" : "false");
    else if (v.kind == SW_FLOAT) sw_buf_double(o, v.f);
    else gj_buf_printf(o, "%lld", v.i);
}

int g6_growth_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    const uint8_t *t, *stt;
    size_t n, sn;
    const char *code = NULL;
    gchar_t chars[2];
    sw_stats_t st;
    int have_st = 0;
    if (section_text(j, SEC_CHAR, &t, &n) < 0 || section_text(j, SEC_STATS, &stt, &sn) < 0) code = "layout_changed";
    else if (sw_stats_load(stt, sn, &st, NULL, 0) < 0) code = "layout_changed";
    else {
        have_st = 1;
        growth_inspect(t, n, &st, chars, &code);
    }
    if (have_st) sw_stats_free(&st);
    gj_buf_puts(out, "{\"max\":100,\"characters\":[");
    if (!code) {
        for (int w = 0; w < 2; w++) {
            gj_buf_printf(out, "%s{\"key\":\"%s\",\"name\":\"%s\",\"capacities\":{", w ? "," : "", WHO[w], WHO_NAME[w]);
            for (int q = 0; q < 4; q++) {
                cap_t *c = &chars[w].cap[q];
                gj_buf_printf(out, "%s\"%s\":{\"value\":%lld,\"label\":\"%s\",\"max\":100,\"consistent\":%s", q ? "," : "",
                              CAP_QUAL[q], c->value, CAP_LABEL[q], c->consistent ? "true" : "false");
                if (c->out_of_step) {
                    gj_buf_printf(out, ",\"outOfStep\":true,\"copies\":[%lld,%lld,", c->value, c->mirror);
                    put_num(out, c->have_points, c->points);
                    gj_buf_putc(out, ',');
                    put_num(out, c->have_rank, c->rank);
                    gj_buf_printf(out, "],\"canLineUp\":%s", c->can_line_up ? "true" : "false");
                }
                gj_buf_putc(out, '}');
            }
            gj_buf_puts(out, "}}");
        }
        gj_buf_puts(out, "],\"problem\":null}");
    } else gj_buf_printf(out, "],\"problem\":\"%s\"}", code);
    return 0;
}

int g6_growth_parse(const uint8_t *t, size_t n, gj_span obj, g6_growth_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    static const char *const keys[] = {"lucia", "jason", NULL};
    static const char *const qkeys[] = {"healthmax", "staminamax", "meleestaminamax", "specialabilitymax", NULL};
    if (!sw_jis_obj(t, obj) || !sw_jkeys_in(t, n, obj, keys)) return sw_fail(err, err_sz, "bad_request");
    out->set = 1;
    for (int w = 0; w < 2; w++) {
        gj_span c;
        if (sw_jget(t, n, obj, WHO[w], &c) != 0) continue;
        if (!sw_jis_obj(t, c) || !sw_jkeys_in(t, n, c, qkeys)) return sw_fail(err, err_sz, "bad_request");
        out->present[w] = 1;
        for (int q = 0; q < 4; q++) {
            gj_span v;
            if (sw_jget(t, n, c, CAP_QUAL[q], &v) != 0) continue;
            sw_num x;
            sw_jval(t, v, &x);
            if (x.kind != SW_INT || x.big || x.i < 0 || x.i > CAP_MAX) return sw_fail(err, err_sz, "out_of_range");
            out->has[w][q] = 1;
            out->v[w][q] = x.i;
        }
    }
    return 0;
}

int g6_growth_apply(gjsav_t *j, const g6_growth_choice_t *ch, gj_buf *log, char *err, size_t err_sz) {
    if (!ch || !ch->set) return 0;
    const uint8_t *t, *stt;
    size_t n, sn;
    if (section_text(j, SEC_CHAR, &t, &n) < 0 || section_text(j, SEC_STATS, &stt, &sn) < 0)
        return sw_fail(err, err_sz, "layout_changed");
    sw_stats_t st;
    if (sw_stats_load(stt, sn, &st, err, err_sz) < 0) return -1;
    gchar_t chars[2];
    const char *code = NULL;
    if (growth_inspect(t, n, &st, chars, &code) < 0) { sw_stats_free(&st); return sw_fail(err, err_sz, code); }
    sw_splices_t sp = {0};
    int logged = 0;
    for (int w = 0; w < 2; w++) {
        if (!ch->present[w]) continue;
        for (int q = 0; q < 4; q++) {
            if (!ch->has[w][q]) continue;
            cap_t *c = &chars[w].cap[q];
            long long v = ch->v[w][q];
            if (c->out_of_step && !c->can_line_up) { sw_sp_free(&sp); sw_stats_free(&st); return sw_fail(err, err_sz, "growth_layout"); }
            if (c->value != v) sw_sp_addf(&sp, c->span[0].s, c->span[0].e, "%lld", v);
            if (c->mirror != v) sw_sp_addf(&sp, c->span[1].s, c->span[1].e, "%lld", v);
            int differs = c->value != v || c->mirror != v;
            sw_num pv = c->points, rv = c->rank;
            /* any(x != v) over value, mirror, points, rank (None != v; True == 1) */
            if (!c->have_points || (pv.kind == SW_FLOAT ? pv.f != (double)v : pv.i != v)) differs = 1;
            if (!c->have_rank || (rv.kind == SW_FLOAT ? rv.f != (double)v : rv.i != v)) differs = 1;
            if (differs) {
                logged = 1;
                if (log) gj_buf_printf(log, "growth: %s (%s) %lld -> %lld\n", CAP_LABEL[q], WHO_NAME[w], c->value, v);
            }
            sw_num nv = {0};
            nv.kind = SW_INT;
            nv.i = v;
            sw_stats_set(&st, g6_joaat("points"), g6_joaat(CAP_QUAL[q]), owner_char(w), nv);
            sw_stats_set(&st, g6_joaat("rank"), g6_joaat(CAP_QUAL[q]), owner_char(w), nv);
        }
    }
    if (!logged) { sw_sp_free(&sp); sw_stats_free(&st); return 0; }
    uint8_t *nt = NULL, *ns = NULL;
    size_t nl = 0, nsl = 0, changed = 0;
    if (sw_sp_apply(&sp, t, n, &nt, &nl) < 0) { sw_sp_free(&sp); sw_stats_free(&st); return sw_fail(err, err_sz, "verify_failed"); }
    sw_sp_free(&sp);
    if (sw_stats_commit(&st, &ns, &nsl, &changed, err, err_sz) < 0) { free(nt); sw_stats_free(&st); return -1; }
    sw_stats_free(&st);
    int rc = 0;
    if (!(nl == n && memcmp(nt, t, n) == 0)) rc = sw_set_section(j, SEC_CHAR, nt, nl, err, err_sz);
    if (rc == 0 && ns) rc = sw_set_section(j, SEC_STATS, ns, nsl, err, err_sz);
    free(nt);
    free(ns);
    if (rc < 0) return -1;
    /* read back: all four copies of each chosen capacity hold the value */
    if (section_text(j, SEC_CHAR, &t, &n) < 0 || section_text(j, SEC_STATS, &stt, &sn) < 0 ||
        sw_stats_load(stt, sn, &st, err, err_sz) < 0) return sw_fail(err, err_sz, "verify_failed");
    if (growth_inspect(t, n, &st, chars, &code) < 0) { sw_stats_free(&st); return sw_fail(err, err_sz, code); }
    sw_stats_free(&st);
    for (int w = 0; w < 2; w++) {
        if (!ch->present[w]) continue;
        for (int q = 0; q < 4; q++) {
            if (!ch->has[w][q]) continue;
            cap_t *c = &chars[w].cap[q];
            long long v = ch->v[w][q];
            int pe = c->have_points && (c->points.kind == SW_FLOAT ? c->points.f == (double)v : c->points.i == v);
            int re = c->have_rank && (c->rank.kind == SW_FLOAT ? c->rank.f == (double)v : c->rank.i == v);
            if (!(c->value == v && c->mirror == v && pe && re))
                return sw_fail(err, err_sz, "verify_failed");
        }
    }
    return 0;
}

/* ================================================================ levels.py */
static const char *const L_ATTR[3] = {"muscle", "cardio", "focus"};
static const char *const L_LABEL[3] = {"Strength", "Cardio", "Focus"};
static const char *const L_LEVEL[3] = {"$0x2c4379f2", "$0x381bd0ae", "$0xd3de8c6b"};
static const char *const L_POINTS[3] = {"$0x6d5fdcac", "$0xbbacaf36", "$0x168792d9"};
static const char *const L_METER[2] = {"$0x9e5680ec", "$0x62d12a89"};
static const char *const L_RECORD[2] = {"$0x149f1b42", "$0x6e3c5198"};
#define L_PROGRESS "$0x98a91935"
#define L_WLEVEL "$0x1f03ac22"
#define L_WPOINTS "$0x08afad69"
#define WEIGHT_MAX 3
#define WEIGHT_AT_TOP 0
#define SLOT_MUSCLE 29
#define SLOT_WEIGHT 14
static const long long LEVEL_MAX[3] = {4, 3, 3};
static long long char_max(int w, int a) { return a == 0 && w == 1 ? 3 : LEVEL_MAX[a]; }
static const long long MUSCLE_LOOK[2][5] = {{40, 60, 80, 90, 100}, {40, 60, 80, 100, 0}};
static const int MUSCLE_LOOK_N[2] = {5, 4};
static const long long WEIGHT_LOOK[4] = {40, 60, 80, 100};

typedef struct { int have; gj_span span; long long v; } ltok_t;
typedef struct {
    ltok_t level[3], points[3], progress, meter[2];
    int has_weight;
    ltok_t wlevel, wpoints;
} phys_t;

static int l_token(const uint8_t *t, size_t n, int w, const char *k, ltok_t *out) {
    char ks[16];
    hexkey(ks, SEC_PHYS);
    gj_span s;
    if (sw_walk(t, n, &s, G6_SCRIPT_KEY, ks, "$0x45a134ec", L_RECORD[w], k, NULL) < 0 || !sw_is_int(t, s)) return -1;
    out->have = 1;
    out->span = s;
    out->v = sw_tok_ll(t, s);
    return 0;
}

static uint32_t qh(const char *q) { return g6_joaat(q); }

static int num_is_int(sw_num v) { return v.kind == SW_INT || v.kind == SW_BOOL; }
static double num_dv(sw_num v) { return v.kind == SW_FLOAT ? v.f : (double)v.i; }

/* levels._load: the physique tokens (the stats are loaded by the caller). -1 levels_layout. */
static int l_load(const uint8_t *t, size_t n, const sw_stats_t *st, phys_t ph[2]) {
    memset(ph, 0, 2 * sizeof(phys_t));
    for (int w = 0; w < 2; w++)
        for (int a = 0; a < 3; a++)
            if (l_token(t, n, w, L_LEVEL[a], &ph[w].level[a]) < 0 || l_token(t, n, w, L_POINTS[a], &ph[w].points[a]) < 0)
                return -1;
    for (int w = 0; w < 2; w++) {
        if (l_token(t, n, w, L_PROGRESS, &ph[w].progress) < 0) return -1;
        for (int a = 0; a < 2; a++) if (l_token(t, n, w, L_METER[a], &ph[w].meter[a]) < 0) ph[w].meter[a].have = 0;
        ltok_t wl = {0}, wp = {0};
        if (l_token(t, n, w, L_WLEVEL, &wl) == 0 && l_token(t, n, w, L_WPOINTS, &wp) == 0) {
            ph[w].has_weight = 1;
            ph[w].wlevel = wl;
            ph[w].wpoints = wp;
        }
    }
    int g;
    size_t r;
    for (int a = 0; a < 3; a++)
        for (int w = 0; w < 2; w++)
            if (sw_stats_row(st, qh("currentlevel"), qh(L_ATTR[a]), owner_char(w), &g, &r) < 0) return -1;
    static const char *const wk[3] = {"currentlevel", "numlevelups", "numleveldowns"};
    for (int w = 0; w < 2; w++) {
        if (!ph[w].has_weight) continue;
        for (int k = 0; k < 3; k++) {
            sw_num v;
            if (sw_stats_value(st, qh(wk[k]), qh("weight"), owner_char(w), &v) < 0 || !num_is_int(v)) { ph[w].has_weight = 0; break; }
        }
    }
    return 0;
}

typedef struct { int have; gj_span span[2]; long long v[2]; } llook_t;   /* [0] muscle slot 29, [1] weight slot 14 */

/* levels._looks: slots 29 and 14 of each character's attributes (all or nothing). */
static void l_looks(const gjsav_t *j, llook_t looks[2]) {
    memset(looks, 0, 2 * sizeof(llook_t));
    const uint8_t *t;
    size_t n;
    if (section_text(j, SEC_CHAR, &t, &n) < 0) return;
    char k[16], ka[16];
    hexkey(k, SEC_CHAR);
    hexkey(ka, g6_joaat("attributeSet"));
    gj_span s;
    if (sw_walk(t, n, &s, G6_CODE_KEY, k, ka, NULL) < 0) return;
    gj_span *el;
    size_t ne;
    if (sw_elements(t, n, s.s, &el, &ne) < 0) return;
    llook_t tmp[2];
    memset(tmp, 0, sizeof tmp);
    for (size_t i = 0; i < ne; i++) {
        gj_span nm, at;
        if (t[el[i].s] != '{' || gj_member(t, n, el[i].s, K_NAME, &nm) != 0) { free(el); return; }
        uint32_t h;
        int who = -1;
        if (sw_hash_of(t, n, nm, &h) == 0) who = h == g6_joaat("lucia") ? 0 : h == g6_joaat("jason") ? 1 : -1;
        if (who < 0 || tmp[who].have) continue;
        if (gj_member(t, n, el[i].s, K_ATTRS, &at) != 0) { free(el); return; }
        int has;
        gj_span inner, *tv;
        size_t nt;
        if (sw_typed_values(t, n, at.s, &has, &inner, &tv, &nt) < 0) { free(el); return; }
        if (!has || nt <= SLOT_MUSCLE) { free(tv); continue; }
        if (sw_is_int(t, tv[SLOT_MUSCLE]) && sw_is_int(t, tv[SLOT_WEIGHT])) {
            tmp[who].have = 1;
            tmp[who].span[0] = tv[SLOT_MUSCLE];
            tmp[who].span[1] = tv[SLOT_WEIGHT];
            tmp[who].v[0] = sw_tok_ll(t, tv[SLOT_MUSCLE]);
            tmp[who].v[1] = sw_tok_ll(t, tv[SLOT_WEIGHT]);
        }
        free(tv);
    }
    free(el);
    memcpy(looks, tmp, sizeof tmp);
}

static long long in_range(long long v) { return v < 0 ? 0 : v > WEIGHT_MAX ? WEIGHT_MAX : v; }
/* a level that moved: its sessions toward the next level start again, or the ring is full at the top (THE RING AT THE
 * TOP, Save Garage 1.70.0: the counter holds 3 with the top strength or cardio level in game saves) */
#define METER_TOP 3
static void meter_set(sw_splices_t *sp, const ltok_t *m, long long v) {
    if (m->have && m->v != v) sw_sp_addf(sp, m->span.s, m->span.e, "%lld", v);
}

static long long weight_with(int w, long long strength, long long weight) { return strength >= char_max(w, 0) ? WEIGHT_AT_TOP : weight; }
static long long muscle_look(int w, long long i) {
    if (i < 0) i += MUSCLE_LOOK_N[w];
    if (i < 0 || i >= MUSCLE_LOOK_N[w]) return -1;
    return MUSCLE_LOOK[w][i];
}
static long long weight_look(long long i) {
    if (i < 0) i += 4;
    if (i < 0 || i >= 4) return -1;
    return WEIGHT_LOOK[i];
}

typedef struct {
    int present;
    long long value, level, weight, pick, expected;
    int have_look;
    long long look_m, look_w;
    const char *problems[8];
    int np;
} body_t;

static void l_body(const phys_t *ph, const sw_stats_t *st, int w, const llook_t *look, body_t *b) {
    memset(b, 0, sizeof(*b));
    if (!ph[w].has_weight) return;
    b->present = 1;
    uint32_t o = owner_char(w);
    long long lvl = ph[w].level[0].v, prog = ph[w].progress.v, raw = ph[w].wlevel.v;
    sw_num stat, ups, downs, cm;
    sw_stats_value(st, qh("currentlevel"), qh("weight"), o, &stat);
    sw_stats_value(st, qh("numlevelups"), qh("weight"), o, &ups);
    sw_stats_value(st, qh("numleveldowns"), qh("weight"), o, &downs);
    double cmv = 0;
    if (sw_stats_value(st, qh("currentlevel"), qh("muscle"), o, &cm) == 0) cmv = num_dv(cm);
    long long top = char_max(w, 0);
    if (lvl > top || cmv > (double)top || sw_floordiv(prog, 4) > top) b->problems[b->np++] = "above_top";
    if (prog != 4 * lvl + raw) b->problems[b->np++] = "body_value";
    if (!(0 <= raw && raw <= WEIGHT_MAX) || !(0 <= stat.i && stat.i <= WEIGHT_MAX)) b->problems[b->np++] = "weight_range";
    if (stat.i != raw || ups.i - downs.i != stat.i) b->problems[b->np++] = "weight_copies";
    if (ph[w].points[0].v || ph[w].wpoints.v) b->problems[b->np++] = "points";
    if ((lvl >= top && raw > WEIGHT_AT_TOP) || (4 * top + WEIGHT_AT_TOP < prog && prog < 4 * (top + 1)))
        b->problems[b->np++] = "top_weight";
    long long pick = lvl < top ? lvl : top, weight = in_range(raw);
    if (look && look->have) {
        b->have_look = 1;
        b->look_m = look->v[0];
        b->look_w = look->v[1];
        if (look->v[0] != muscle_look(w, pick) || look->v[1] != weight_look(weight)) b->problems[b->np++] = "look";
    }
    if (pick == top && weight > WEIGHT_AT_TOP) pick = top - 1;
    b->value = prog;
    b->level = lvl;
    b->weight = weight;
    b->pick = pick;
    b->expected = 4 * pick + weight_with(w, pick, weight);
}

typedef struct {
    int problem;                          /* 1: levels_layout */
    phys_t ph[2];
    sw_num stat[2][3];
    int have_stat[2][3];
    int stuck[2][3];
    body_t body[2];
    int has_weight[2];
    long long wv[2];
    sw_num wstat[2];
} lread_t;

static int l_read(const gjsav_t *j, lread_t *r) {
    memset(r, 0, sizeof(*r));
    const uint8_t *t, *stt;
    size_t n, sn;
    sw_stats_t st;
    if (section_text(j, SEC_PHYS, &t, &n) < 0 || section_text(j, SEC_STATS, &stt, &sn) < 0) { r->problem = 1; return 0; }
    if (sw_stats_load(stt, sn, &st, NULL, 0) < 0) { r->problem = 1; return 0; }
    if (l_load(t, n, &st, r->ph) < 0) { sw_stats_free(&st); r->problem = 1; return 0; }
    llook_t looks[2];
    l_looks(j, looks);
    for (int w = 0; w < 2; w++) {
        long long prog = r->ph[w].progress.v;
        for (int a = 0; a < 3; a++) {
            r->have_stat[w][a] = sw_stats_value(&st, qh("currentlevel"), qh(L_ATTR[a]), owner_char(w), &r->stat[w][a]) == 0;
            long long top = char_max(w, a);
            double sv = r->have_stat[w][a] ? num_dv(r->stat[w][a]) : 0;
            r->stuck[w][a] = r->ph[w].level[a].v > top || sv > (double)top || (a == 0 && sw_floordiv(prog, 4) > top);
        }
        if (r->ph[w].has_weight) {
            r->has_weight[w] = 1;
            r->wv[w] = r->ph[w].wlevel.v;
            sw_stats_value(&st, qh("currentlevel"), qh("weight"), owner_char(w), &r->wstat[w]);
            l_body(r->ph, &st, w, &looks[w], &r->body[w]);
        }
    }
    sw_stats_free(&st);
    return 0;
}

static void put_sw(gj_buf *o, int have, sw_num v) { put_num(o, have, v); }

static void l_repair_choice(const lread_t *r, g6_levels_choice_t *c, int *any) {
    memset(c, 0, sizeof(*c));
    *any = 0;
    if (r->problem) return;
    c->set = 1;
    for (int w = 0; w < 2; w++) {
        int has = 0;
        for (int a = 0; a < 3; a++) {
            if (r->stuck[w][a] && !(a == 0 && r->body[w].present)) {
                c->c[w].has[a] = 1;
                c->c[w].v[a] = char_max(w, a);
                has = 1;
            }
        }
        if (r->body[w].present && r->body[w].np) {
            c->c[w].has[4] = 1;
            c->c[w].v[4] = r->body[w].pick;
            has = 1;
        }
        if (has) {
            c->present[w] = 1;
            c->order[c->n++] = w;
            *any = 1;
        }
    }
}

int g6_levels_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    lread_t r;
    l_read(j, &r);
    gj_buf_puts(out, "{\"feature\":\"levels\",\"characters\":[");
    for (int w = 0; w < 2; w++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\",\"name\":\"%s\",\"levels\":{", w ? "," : "", WHO[w], WHO_NAME[w]);
        if (!r.problem) {
            long long prog = r.ph[w].progress.v;
            for (int a = 0; a < 3; a++) {
                gj_buf_printf(out, "%s\"%s\":{\"value\":%lld,\"stat\":", a ? "," : "", L_ATTR[a], r.ph[w].level[a].v);
                put_sw(out, r.have_stat[w][a], r.stat[w][a]);
                gj_buf_printf(out, ",\"max\":%lld", char_max(w, a));
                if (a == 0)
                    gj_buf_printf(out, ",\"progress\":%lld,\"progressConsistent\":%s", prog,
                                  sw_floordiv(prog, 4) == r.ph[w].level[0].v ? "true" : "false");
                gj_buf_printf(out, ",\"stuck\":%s}", r.stuck[w][a] ? "true" : "false");
            }
        }
        gj_buf_puts(out, "},\"weight\":");
        if (!r.problem && r.has_weight[w]) {
            long long wv = r.wv[w], prog = r.ph[w].progress.v, sv = r.wstat[w].i;
            int oor = !(0 <= wv && wv <= WEIGHT_MAX) || !(0 <= sv && sv <= WEIGHT_MAX) || !(sw_mod(prog, 4) <= WEIGHT_MAX);
            gj_buf_printf(out, "{\"value\":%lld,\"raw\":%lld,\"stat\":", in_range(wv), wv);
            put_sw(out, 1, r.wstat[w]);
            gj_buf_printf(out, ",\"max\":3,\"outOfRange\":%s,\"inShape\":%lld,\"consistent\":%s,\"bodyShape\":%lld}",
                          oor ? "true" : "false", sw_mod(prog, 4), sw_mod(prog, 4) == wv ? "true" : "false", prog);
            const body_t *b = &r.body[w];
            gj_buf_printf(out, ",\"body\":{\"value\":%lld,\"level\":%lld,\"weight\":%lld,\"pick\":%lld,\"expected\":%lld,\"look\":",
                          b->value, b->level, b->weight, b->pick, b->expected);
            if (b->have_look) gj_buf_printf(out, "{\"muscle\":%lld,\"weight\":%lld}", b->look_m, b->look_w);
            else gj_buf_puts(out, "null");
            gj_buf_puts(out, ",\"problems\":[");
            for (int i = 0; i < b->np; i++) gj_buf_printf(out, "%s\"%s\"", i ? "," : "", b->problems[i]);
            gj_buf_printf(out, "],\"needsRepair\":%s}}", b->np ? "true" : "false");
        } else gj_buf_puts(out, "null,\"body\":null}");
    }
    gj_buf_puts(out, "],\"max\":{\"muscle\":4,\"cardio\":3,\"focus\":3},\"charMax\":{\"lucia\":{\"muscle\":4,\"cardio\":3,"
                     "\"focus\":3},\"jason\":{\"muscle\":3,\"cardio\":3,\"focus\":3}},\"weightMax\":3,\"weightOffered\":true,"
                     "\"problem\":");
    gj_buf_puts(out, r.problem ? "\"levels_layout\"" : "null");
    gj_buf_puts(out, ",\"repair\":");
    g6_levels_choice_t c;
    int any;
    l_repair_choice(&r, &c, &any);
    if (!any) gj_buf_puts(out, "null");
    else {
        gj_buf_putc(out, '{');
        for (int k = 0; k < c.n; k++) {
            int w = c.order[k], first = 1;
            gj_buf_printf(out, "%s\"%s\":{", k ? "," : "", WHO[w]);
            static const char *const nm[5] = {"muscle", "cardio", "focus", "weight", "body"};
            for (int a = 0; a < 5; a++) {
                if (!c.c[w].has[a]) continue;
                gj_buf_printf(out, "%s\"%s\":%lld", first ? "" : ",", nm[a], c.c[w].v[a]);
                first = 0;
            }
            gj_buf_putc(out, '}');
        }
        gj_buf_putc(out, '}');
    }
    gj_buf_puts(out, ",\"risk\":\"experimental\"}");
    return 0;
}

int g6_levels_parse(const uint8_t *t, size_t n, gj_span obj, g6_levels_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    static const char *const keys[] = {"lucia", "jason", NULL};
    static const char *const ckeys[] = {"muscle", "cardio", "focus", "weight", "body", NULL};
    sw_kv *m;
    size_t c;
    if (!sw_jis_obj(t, obj) || sw_members(t, n, obj.s, &m, &c) < 0) return sw_fail(err, err_sz, "bad_request");
    if (!c || !sw_jkeys_in(t, n, obj, keys)) { free(m); return sw_fail(err, err_sz, "bad_request"); }
    out->set = 1;
    for (size_t i = 0; i < c; i++) {
        int w = sw_key_is(t, m[i].k, "lucia") ? 0 : 1;
        gj_span cv = m[i].v;
        sw_kv *cm;
        size_t cc;
        if (!sw_jis_obj(t, cv) || !sw_jkeys_in(t, n, cv, ckeys) || sw_members(t, n, cv.s, &cm, &cc) < 0) {
            free(m);
            return sw_fail(err, err_sz, "bad_request");
        }
        g6_levels_char_t lc;
        memset(&lc, 0, sizeof lc);
        int any = 0;
        for (size_t q = 0; q < cc; q++) {
            static const char *const nm[5] = {"muscle", "cardio", "focus", "weight", "body"};
            int a = 0;
            for (a = 0; a < 5; a++) if (sw_key_is(t, cm[q].k, nm[a])) break;
            sw_num x;
            sw_jval(t, cm[q].v, &x);
            if (x.kind != SW_INT) { free(cm); free(m); return sw_fail(err, err_sz, "bad_request"); }
            long long top = a == 3 ? WEIGHT_MAX : char_max(w, a == 4 ? 0 : a);
            if (x.big || x.i < 0 || x.i > top) { free(cm); free(m); return sw_fail(err, err_sz, "out_of_range"); }
            lc.has[a] = 1;
            lc.v[a] = x.i;
            any = 1;
        }
        free(cm);
        if (lc.has[4] && lc.has[0] && lc.v[4] != lc.v[0]) { free(m); return sw_fail(err, err_sz, "bad_request"); }
        if (any) {
            if (!out->present[w]) out->order[out->n++] = w;
            out->present[w] = 1;
            out->c[w] = lc;
        }
    }
    free(m);
    return 0;
}

static int count_keep(sw_stats_t *st, const char *a, uint32_t o, long long v) {
    sw_num ups, downs;
    if (sw_stats_value(st, qh("numlevelups"), qh(a), o, &ups) < 0 || sw_stats_value(st, qh("numleveldowns"), qh(a), o, &downs) < 0)
        return 0;
    if (!num_is_int(ups) || !num_is_int(downs) || ups.i - downs.i == v) return 0;
    sw_num nv = {0};
    nv.kind = SW_INT;
    if (ups.i - downs.i < v) {
        nv.i = v + downs.i;
        sw_stats_set(st, qh("numlevelups"), qh(a), o, nv);
    } else {
        nv.i = ups.i - v;
        sw_stats_set(st, qh("numleveldowns"), qh(a), o, nv);
    }
    return 0;
}

static int stat_eq(int have, sw_num v, long long x) { return have && (v.kind == SW_FLOAT ? v.f == (double)x : v.i == x); }

int g6_levels_apply(gjsav_t *j, const g6_levels_choice_t *ch, gj_buf *log, char *err, size_t err_sz) {
    if (!ch || !ch->set) return 0;
    const uint8_t *t, *stt;
    size_t n, sn;
    if (section_text(j, SEC_PHYS, &t, &n) < 0) return sw_fail(err, err_sz, "levels_layout");
    if (section_text(j, SEC_STATS, &stt, &sn) < 0) return sw_fail(err, err_sz, "layout_changed");
    sw_stats_t st;
    if (sw_stats_load(stt, sn, &st, err, err_sz) < 0) return -1;
    phys_t ph[2];
    if (l_load(t, n, &st, ph) < 0) { sw_stats_free(&st); return sw_fail(err, err_sz, "levels_layout"); }
    for (int k = 0; k < ch->n; k++) {
        int w = ch->order[k];
        if ((ch->c[w].has[4] || ch->c[w].has[3]) && !ph[w].has_weight) {
            sw_stats_free(&st);
            return sw_fail(err, err_sz, "levels_layout: this save doesn't hold the weight where the game keeps it");
        }
    }
    llook_t looks[2];
    l_looks(j, looks);
    sw_splices_t sp = {0}, lsp = {0};
    int logged = 0;
    for (int k = 0; k < ch->n; k++) {
        int w = ch->order[k];
        uint32_t o = owner_char(w);
        g6_levels_char_t c = ch->c[w];
        if (c.has[4]) { c.has[0] = 1; c.v[0] = c.v[4]; c.has[4] = 0; }
        if (ph[w].has_weight && (c.has[3] || c.has[0])) {
            long long now = ph[w].level[0].v, points = ph[w].points[0].v, raw = ph[w].wlevel.v, wpoints = ph[w].wpoints.v;
            long long prog = ph[w].progress.v;
            long long sv = c.has[0] ? c.v[0] : (now < char_max(w, 0) ? now : char_max(w, 0));
            long long wv = weight_with(w, sv, c.has[3] ? c.v[3] : in_range(raw));
            sw_num stat_now, wstat, ups, downs;
            int hs = sw_stats_value(&st, qh("currentlevel"), qh("muscle"), o, &stat_now) == 0;
            sw_stats_value(&st, qh("currentlevel"), qh("weight"), o, &wstat);
            sw_stats_value(&st, qh("numlevelups"), qh("weight"), o, &ups);
            sw_stats_value(&st, qh("numleveldowns"), qh("weight"), o, &downs);
            if (now != sv) {
                sw_sp_addf(&sp, ph[w].level[0].span.s, ph[w].level[0].span.e, "%lld", sv);
                meter_set(&sp, &ph[w].meter[0], now < sv && sv == char_max(w, 0) ? METER_TOP : 0);
            }
            if (points) sw_sp_add(&sp, ph[w].points[0].span.s, ph[w].points[0].span.e, "0", 1);
            if (raw != wv) sw_sp_addf(&sp, ph[w].wlevel.span.s, ph[w].wlevel.span.e, "%lld", wv);
            if (wpoints) sw_sp_add(&sp, ph[w].wpoints.span.s, ph[w].wpoints.span.e, "0", 1);
            if (prog != 4 * sv + wv) sw_sp_addf(&sp, ph[w].progress.span.s, ph[w].progress.span.e, "%lld", 4 * sv + wv);
            sw_num x = {0};
            x.kind = SW_INT;
            x.i = sv;
            sw_stats_set(&st, qh("currentlevel"), qh("muscle"), o, x);
            x.i = wv;
            sw_stats_set(&st, qh("currentlevel"), qh("weight"), o, x);
            count_keep(&st, "weight", o, wv);
            int moved_m = 0, moved_w = 0;
            if (looks[w].have) {
                long long lm = muscle_look(w, sv), lw = weight_look(wv);
                if (looks[w].v[0] != lm) { sw_sp_addf(&lsp, looks[w].span[0].s, looks[w].span[0].e, "%lld", lm); moved_m = 1; }
                if (looks[w].v[1] != lw) { sw_sp_addf(&lsp, looks[w].span[1].s, looks[w].span[1].e, "%lld", lw); moved_w = 1; }
            }
            if (now != sv || !stat_eq(hs, stat_now, sv) || sw_floordiv(prog, 4) != sv || points || moved_m) {
                logged = 1;
                if (log) gj_buf_printf(log, "levels: Strength level (%s) %lld -> %lld\n", WHO_NAME[w], now + 1, sv + 1);
            }
            if (raw != wv || !stat_eq(1, wstat, wv) || ups.i - downs.i != wv || wpoints || sw_mod(prog, 4) != wv || moved_w) {
                logged = 1;
                if (log) gj_buf_printf(log, "levels: Weight level (%s) %lld -> %lld\n", WHO_NAME[w], raw + 1, wv + 1);
            }
            c.has[0] = c.has[3] = 0;
        }
        for (int a = 0; a < 3; a++) {
            if (!c.has[a]) continue;
            long long v = c.v[a], now = ph[w].level[a].v, points = ph[w].points[a].v;
            sw_num stat_now;
            int hs = sw_stats_value(&st, qh("currentlevel"), qh(L_ATTR[a]), o, &stat_now) == 0;
            if (now != v) {
                sw_sp_addf(&sp, ph[w].level[a].span.s, ph[w].level[a].span.e, "%lld", v);
                if (a < 2) meter_set(&sp, &ph[w].meter[a], now < v && v == char_max(w, a) ? METER_TOP : 0);
                if (points) sw_sp_add(&sp, ph[w].points[a].span.s, ph[w].points[a].span.e, "0", 1);
            }
            int moved = 0;
            if (a == 0) {
                long long prog = ph[w].progress.v;
                if (sw_floordiv(prog, 4) != v || sw_mod(prog, 4) > WEIGHT_MAX) {
                    sw_sp_addf(&sp, ph[w].progress.span.s, ph[w].progress.span.e, "%lld", 4 * v);
                    moved = 1;
                }
            }
            sw_num x = {0};
            x.kind = SW_INT;
            x.i = v;
            sw_stats_set(&st, qh("currentlevel"), qh(L_ATTR[a]), o, x);
            if (a == 1 || a == 2) count_keep(&st, L_ATTR[a], o, v);
            if (now != v || !stat_eq(hs, stat_now, v) || moved) {
                logged = 1;
                if (log) gj_buf_printf(log, "levels: %s level (%s) %lld -> %lld\n", L_LABEL[a], WHO_NAME[w], now + 1, v + 1);
            }
        }
    }
    if (!logged) { sw_sp_free(&sp); sw_sp_free(&lsp); sw_stats_free(&st); return 0; }
    uint8_t *nt = NULL, *nl_t = NULL, *ns = NULL;
    size_t nl = 0, nll = 0, nsl = 0, changed = 0;
    int rc = 0;
    if (sw_sp_apply(&sp, t, n, &nt, &nl) < 0) rc = sw_fail(err, err_sz, "verify_failed");
    const uint8_t *ct = NULL;
    size_t cn = 0;
    if (rc == 0 && lsp.n) {
        if (section_text(j, SEC_CHAR, &ct, &cn) < 0 || sw_sp_apply(&lsp, ct, cn, &nl_t, &nll) < 0) rc = sw_fail(err, err_sz, "verify_failed");
    }
    if (rc == 0 && sw_stats_commit(&st, &ns, &nsl, &changed, err, err_sz) < 0) rc = -1;
    sw_sp_free(&sp);
    sw_sp_free(&lsp);
    sw_stats_free(&st);
    if (rc == 0 && !(nl == n && memcmp(nt, t, n) == 0)) rc = sw_set_section(j, SEC_PHYS, nt, nl, err, err_sz);
    if (rc == 0 && nl_t) rc = sw_set_section(j, SEC_CHAR, nl_t, nll, err, err_sz);
    if (rc == 0 && ns) rc = sw_set_section(j, SEC_STATS, ns, nsl, err, err_sz);
    free(nt);
    free(nl_t);
    free(ns);
    if (rc < 0) return -1;
    /* read back: both copies hold the chosen levels and the body agrees */
    lread_t r;
    l_read(j, &r);
    if (r.problem) return sw_fail(err, err_sz, "verify_failed");
    for (int w = 0; w < 2; w++) {
        if (!ch->present[w]) continue;
        g6_levels_char_t c = ch->c[w];
        if (c.has[4]) { c.has[0] = 1; c.v[0] = c.v[4]; c.has[4] = 0; }
        for (int a = 0; a < 4; a++) {
            if (!c.has[a]) continue;
            if (a == 3) {
                long long v = weight_with(w, r.ph[w].level[0].v, c.v[3]);
                if (!r.has_weight[w] || r.wv[w] != v || !stat_eq(1, r.wstat[w], v)) return sw_fail(err, err_sz, "verify_failed");
                continue;
            }
            if (r.ph[w].level[a].v != c.v[a] || !stat_eq(r.have_stat[w][a], r.stat[w][a], c.v[a]))
                return sw_fail(err, err_sz, "verify_failed");
            if (a == 0 && sw_floordiv(r.ph[w].progress.v, 4) != r.ph[w].level[0].v) return sw_fail(err, err_sz, "verify_failed");
        }
        if ((c.has[0] || c.has[3]) && r.body[w].present) {
            if (r.body[w].np || r.body[w].value != 4 * r.ph[w].level[0].v + r.wv[w]) return sw_fail(err, err_sz, "verify_failed");
        }
    }
    return 0;
}

int g6_levels_repair(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    lread_t r;
    l_read(j, &r);
    if (r.problem) return sw_fail(err, err_sz, "levels_layout");
    g6_levels_choice_t c;
    int any;
    l_repair_choice(&r, &c, &any);
    if (!any) return 0;
    return g6_levels_apply(j, &c, log, err, err_sz);
}

/* ================================================================ All stats */
enum { M_ROW = 1, M_BQO = 2, M_VALUE = 4, M_NEW = 8 };
typedef struct { sw_stat_req_t r; int miss; gj_span new_tok, label; const uint8_t *src; } as_req_t;

static int group_index(const uint8_t *t, gj_span v) {
    if (!gj_tok_is_string(t, v)) return -1;
    for (int g = 0; g < SW_NGROUPS; g++) {
        size_t l = strlen(SW_GROUP_KEY[g]);
        if (v.e - v.s == l + 2 && memcmp(t + v.s + 1, SW_GROUP_KEY[g], l) == 0) return g;
    }
    return -1;
}

/* int(x) of a request number (bool, int, float truncated); 0 ok, -1 not a number. */
static int req_int(const uint8_t *t, size_t n, gj_span obj, const char *key, long long *out) {
    gj_span v;
    if (sw_jget(t, n, obj, key, &v) != 0) return -1;
    sw_num x;
    sw_jval(t, v, &x);
    if (x.kind == SW_INT || x.kind == SW_BOOL) { *out = x.i; return 0; }
    if (x.kind == SW_FLOAT && isfinite(x.f)) { *out = (long long)x.f; return 0; }
    return -1;
}

int g6_allstats_parse(const uint8_t *t, size_t n, gj_span arr, g6_allstats_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    gj_span *el;
    size_t ne;
    if (t[arr.s] != '[' || sw_elements(t, n, arr.s, &el, &ne) < 0) return sw_fail(err, err_sz, "bad_request");
    as_req_t *rq = calloc(ne + 1, sizeof(*rq));
    if (!rq) { free(el); return sw_fail(err, err_sz, "out of memory"); }
    for (size_t i = 0; i < ne; i++) {
        gj_span o = el[i], v;
        as_req_t *q = &rq[i];
        q->src = t;
        if (!sw_jis_obj(t, o)) { free(el); free(rq); return sw_fail(err, err_sz, "bad_request"); }
        q->r.g = sw_jget(t, n, o, "group", &v) == 0 ? group_index(t, v) : -1;
        if (req_int(t, n, o, "row", &q->r.row) < 0) q->miss |= M_ROW;
        if (req_int(t, n, o, "base", &q->r.base) < 0 || req_int(t, n, o, "qual", &q->r.qual) < 0 ||
            req_int(t, n, o, "owner", &q->r.owner) < 0) q->miss |= M_BQO;
        if (sw_jget(t, n, o, "value", &v) == 0) sw_jval(t, v, &q->r.value); else q->miss |= M_VALUE;
        if (sw_jget(t, n, o, "newValue", &v) == 0) { sw_jval(t, v, &q->r.newValue); q->new_tok = v; } else q->miss |= M_NEW;
        if (sw_jget(t, n, o, "label", &v) == 0) q->label = v;
    }
    free(el);
    out->set = 1;
    out->n = ne;
    out->req = rq;
    return 0;
}

void g6_allstats_free(g6_allstats_choice_t *c) {
    if (!c) return;
    free(c->req);
    memset(c, 0, sizeof(*c));
}

/* _apply_stats' per-change checks in its order, so the first refusal is the one Save Garage gives. */
static int as_precheck(const sw_stats_t *s, const as_req_t *rq, size_t n, char *err, size_t err_sz) {
    for (size_t i = 0; i < n; i++) {
        const as_req_t *q = &rq[i];
        if (q->miss & M_ROW) return sw_fail(err, err_sz, "bad_request: stats");
        if (q->r.g < 0 || !s->g[q->r.g].present || q->r.row < 0 || (size_t)q->r.row >= s->g[q->r.g].count)
            return sw_fail(err, err_sz, "stale_item");
        const sw_group_t *G = &s->g[q->r.g];
        size_t r = (size_t)q->r.row;
        if (q->miss & M_BQO) return sw_fail(err, err_sz, "bad_request: stats");
        if (G->b[r] != q->r.base || G->q[r] != q->r.qual || G->o[r] != q->r.owner) return sw_fail(err, err_sz, "stale_item");
        if (q->miss & M_VALUE) return sw_fail(err, err_sz, "bad_request: stats");
        if (!sw_same(G->type, G->v[r], q->r.value)) return sw_fail(err, err_sz, "stale_item");
        if (sw_is_protected(s, q->r.g, G->b[r])) return sw_fail(err, err_sz, "protected_stat");
        if (q->miss & M_NEW) return sw_fail(err, err_sz, "bad_request: stats");
        sw_num nv;
        if (sw_coerce(G->type, q->r.newValue, &nv, err, err_sz) < 0) return -1;
    }
    return 0;
}

int g6_allstats_apply(gjsav_t *j, const g6_allstats_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c || !c->set || !c->n) return 0;
    const uint8_t *t;
    size_t n;
    if (section_text(j, SEC_STATS, &t, &n) < 0) return sw_fail(err, err_sz, "layout_changed");
    sw_stats_t s;
    if (sw_stats_load(t, n, &s, err, err_sz) < 0) return -1;
    const as_req_t *rq = c->req;
    if (as_precheck(&s, rq, c->n, err, err_sz) < 0) { sw_stats_free(&s); return -1; }
    sw_stat_req_t *req = calloc(c->n, sizeof(*req));
    if (!req) { sw_stats_free(&s); return sw_fail(err, err_sz, "out of memory"); }
    for (size_t i = 0; i < c->n; i++) req[i] = rq[i].r;
    uint8_t *nt = NULL;
    size_t nl = 0, changed = 0;
    int rc = sw_apply_stats(&s, req, c->n, &nt, &nl, &changed, err, err_sz);
    free(req);
    sw_stats_free(&s);
    if (rc < 0) return -1;
    if (!nt) return 0;
    rc = sw_set_section(j, SEC_STATS, nt, nl, err, err_sz);
    free(nt);
    if (rc == 0 && log) gj_buf_printf(log, "stats: %zu rows changed\n", changed);
    return rc;
}

static void put_key_name(gj_buf *o, const char *s) { put_str_or_null(o, s); }

int g6_allstats_table(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n;
    if (section_text(j, SEC_STATS, &t, &n) < 0) return sw_fail(err, err_sz, "layout_changed");
    sw_stats_t s;
    if (sw_stats_load(t, n, &s, err, err_sz) < 0) return -1;
    gj_buf_puts(out, "{\"groups\":[");
    int first = 1;
    for (int g = 0; g < SW_NGROUPS; g++) {
        const sw_group_t *G = &s.g[g];
        if (!G->present || !G->count) continue;
        gj_buf_printf(out, "%s{\"key\":\"%s\",\"type\":\"%s\"", first ? "" : ",", SW_GROUP_KEY[g], sw_type_name(G->type));
        first = 0;
        const long long *cols[3] = {G->b, G->q, G->o};
        static const char *cn[3] = {"base", "qual", "owner"};
        for (int k = 0; k < 3; k++) {
            gj_buf_printf(out, ",\"%s\":[", cn[k]);
            for (size_t r = 0; r < G->count; r++) gj_buf_printf(out, "%s%lld", r ? "," : "", cols[k][r]);
            gj_buf_putc(out, ']');
        }
        gj_buf_puts(out, ",\"value\":[");
        for (size_t r = 0; r < G->count; r++) {
            if (r) gj_buf_putc(out, ',');
            gj_buf_put(out, t + G->tok[r].s, G->tok[r].e - G->tok[r].s);
        }
        gj_buf_puts(out, "]}");
    }
    /* names (savedit.table_names + stats_table's labels and meanings) */
    gj_buf_puts(out, "],\"names\":{\"base\":[");
    for (size_t i = 0; i < s.nA; i++) {
        const char *nm = sw_name(SWN_BASE, s.A[i]);
        if (!nm) nm = sw_name(SWN_INFERRED_BASE, s.A[i]);
        if (i) gj_buf_putc(out, ',');
        put_key_name(out, nm);
    }
    gj_buf_puts(out, "],\"qual\":[");
    for (size_t i = 0; i < s.nQ; i++) {
        const char *nm = sw_name(SWN_QUAL, s.Q[i]);
        if (!nm) nm = sw_name(SWN_INFERRED_QUAL, s.Q[i]);
        if (i) gj_buf_putc(out, ',');
        put_key_name(out, nm);
    }
    gj_buf_puts(out, "],\"owner\":[");
    static const char *const OL[3] = {"Total", "Lucia", "Jason"};
    for (size_t i = 0; i < s.nO; i++) {
        const char *nm = i < 3 ? OL[i] : sw_name(SWN_OWNER, s.O[i]);
        if (i) gj_buf_putc(out, ',');
        put_key_name(out, nm);
    }
    gj_buf_puts(out, "],\"inferred\":{\"base\":[");
    first = 1;
    for (size_t i = 0; i < s.nA; i++)
        if (!sw_name(SWN_BASE, s.A[i]) && sw_name(SWN_INFERRED_BASE, s.A[i])) { gj_buf_printf(out, "%s%zu", first ? "" : ",", i); first = 0; }
    gj_buf_puts(out, "],\"qual\":[");
    first = 1;
    for (size_t i = 0; i < s.nQ; i++)
        if (!sw_name(SWN_QUAL, s.Q[i]) && sw_name(SWN_INFERRED_QUAL, s.Q[i])) { gj_buf_printf(out, "%s%zu", first ? "" : ",", i); first = 0; }
    gj_buf_puts(out, "]},\"qual_labels\":{");
    first = 1;
    gj_buf qm;
    gj_buf_init(&qm);
    int qm_first = 1;
    for (size_t i = 0; i < s.nQ; i++) {
        const char *l = sw_name(SWN_QUAL_LABEL, s.Q[i]);
        int named = sw_name(SWN_QUAL, s.Q[i]) || sw_name(SWN_INFERRED_QUAL, s.Q[i]);
        if (!l && !named) {
            l = sw_name(SWN_MEAN_QUAL, s.Q[i]);
            if (l) { gj_buf_printf(&qm, "%s%zu", qm_first ? "" : ",", i); qm_first = 0; }
        }
        if (!l) continue;
        gj_buf_printf(out, "%s\"%zu\":\"", first ? "" : ",", i);
        gj_buf_esc(out, l);
        gj_buf_putc(out, '"');
        first = 0;
    }
    gj_buf_puts(out, "},\"owner_labels\":{");
    first = 1;
    gj_buf om;
    gj_buf_init(&om);
    int om_first = 1;
    for (size_t i = 0; i < s.nO; i++) {
        const char *l = i > 2 ? sw_name(SWN_OWNER_LABEL, s.O[i]) : NULL;
        const char *nm = i < 3 ? OL[i] : sw_name(SWN_OWNER, s.O[i]);
        if (!l && !nm) {
            l = sw_name(SWN_MEAN_OWNER, s.O[i]);
            if (l) { gj_buf_printf(&om, "%s%zu", om_first ? "" : ",", i); om_first = 0; }
        }
        if (!l) continue;
        gj_buf_printf(out, "%s\"%zu\":\"", first ? "" : ",", i);
        gj_buf_esc(out, l);
        gj_buf_putc(out, '"');
        first = 0;
    }
    gj_buf_puts(out, "},\"base_meanings\":{");
    first = 1;
    gj_buf bm;
    gj_buf_init(&bm);
    for (size_t i = 0; i < s.nA; i++) {
        if (sw_name(SWN_BASE, s.A[i]) || sw_name(SWN_INFERRED_BASE, s.A[i])) continue;
        const char *l = sw_name(SWN_MEAN_BASE, s.A[i]);
        if (!l) continue;
        gj_buf_printf(out, "%s\"%zu\":\"", first ? "" : ",", i);
        gj_buf_esc(out, l);
        gj_buf_putc(out, '"');
        gj_buf_printf(&bm, "%s%zu", first ? "" : ",", i);
        first = 0;
    }
    gj_buf_puts(out, "},\"meaning\":{\"base\":[");
    if (bm.len) gj_buf_put(out, bm.data, bm.len);
    gj_buf_puts(out, "],\"qual\":[");
    if (qm.len) gj_buf_put(out, qm.data, qm.len);
    gj_buf_puts(out, "],\"owner\":[");
    if (om.len) gj_buf_put(out, om.data, om.len);
    gj_buf_puts(out, "]}},\"labels\":{");
    gj_buf_free(&bm);
    gj_buf_free(&qm);
    gj_buf_free(&om);
    first = 1;
    for (int g = 0; g < SW_NGROUPS; g++) {
        const sw_group_t *G = &s.g[g];
        for (size_t r = 0; r < G->count; r++) {
            const char *l = sw_game_label(s.A[G->b[r]], s.Q[G->q[r]], s.O[G->o[r]]);
            if (!l) continue;
            gj_buf_printf(out, "%s\"%s:%zu\":\"", first ? "" : ",", SW_GROUP_KEY[g], r);
            gj_buf_esc(out, l);
            gj_buf_putc(out, '"');
            first = 0;
        }
    }
    gj_buf_puts(out, "},\"means\":{");
    first = 1;
    for (int g = 0; g < SW_NGROUPS; g++) {
        const sw_group_t *G = &s.g[g];
        if (G->type != SWT_U32 && G->type != SWT_INT32 && G->type != SWT_INT64) continue;
        for (size_t r = 0; r < G->count; r++) {
            if (G->v[r].kind != SW_INT || G->v[r].big) continue;
            const char *kind, *text;
            if (sw_lookup(G->v[r].i, &kind, &text) < 0) continue;
            gj_buf_printf(out, "%s\"%s:%zu\":{\"kind\":\"", first ? "" : ",", SW_GROUP_KEY[g], r);
            gj_buf_esc(out, kind);
            gj_buf_puts(out, "\",\"text\":\"");
            gj_buf_esc(out, text);
            gj_buf_puts(out, "\"}");
            first = 0;
        }
    }
    long long mb[5];
    int nmb = sw_money_bases(&s, mb);
    gj_buf_printf(out, "},\"protected\":{\"%s\":[", SW_GROUP_KEY[7]);
    for (int i = 0; i < nmb; i++) gj_buf_printf(out, "%s%lld", i ? "," : "", mb[i]);
    gj_buf_puts(out, "]}}");
    sw_stats_free(&s);
    return 0;
}

/* ---- PS5 browser ---- */
typedef struct { int g; size_t r; char letter; int view_mask; char sort[96]; } prow_t;
enum { PV_ALL = 1, PV_NAMED = 2, PV_TOTAL = 4, PV_LUCIA = 8, PV_JASON = 16, PV_PLACES = 32 };
static const char *const PV_NAME[6] = {"all", "named", "total", "lucia", "jason", "places"};

static const char *base_text(const sw_stats_t *s, long long bi, char *tmp, size_t tsz) {
    const char *nm = sw_name(SWN_BASE, s->A[bi]);
    if (!nm) nm = sw_name(SWN_INFERRED_BASE, s->A[bi]);
    if (!nm) nm = sw_name(SWN_MEAN_BASE, s->A[bi]);
    if (!nm) { snprintf(tmp, tsz, "0x%08x", s->A[bi]); nm = tmp; }
    return nm;
}

static const char *qual_text(const sw_stats_t *s, long long qi, char *tmp, size_t tsz) {
    if (!s->Q[qi]) return NULL;
    const char *nm = sw_name(SWN_QUAL_LABEL, s->Q[qi]);
    if (!nm) nm = sw_name(SWN_QUAL, s->Q[qi]);
    if (!nm) nm = sw_name(SWN_MEAN_QUAL, s->Q[qi]);
    if (!nm) { snprintf(tmp, tsz, "0x%08x", s->Q[qi]); nm = tmp; }
    return nm;
}

static const char *owner_text(const sw_stats_t *s, long long oi, char *tmp, size_t tsz) {
    static const char *const OL[3] = {"Total", "Lucia", "Jason"};
    if (oi < 3) return OL[oi];
    const char *nm = sw_name(SWN_OWNER_LABEL, s->O[oi]);
    if (!nm) nm = sw_name(SWN_OWNER, s->O[oi]);
    if (!nm) nm = sw_name(SWN_MEAN_OWNER, s->O[oi]);
    if (!nm) { snprintf(tmp, tsz, "0x%08x", s->O[oi]); nm = tmp; }
    return nm;
}

static int ci_contains(const char *hay, const char *needle) {
    if (!*needle) return 1;
    size_t nl = strlen(needle);
    for (const char *h = hay; *h; h++) {
        size_t k = 0;
        while (k < nl && h[k]) {
            char a = h[k], b = needle[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            k++;
        }
        if (k == nl) return 1;
    }
    return 0;
}

static int prow_cmp(const void *a, const void *b) {
    const prow_t *x = a, *y = b;
    int c = strcmp(x->sort, y->sort);
    if (c) return c;
    if (x->g != y->g) return x->g - y->g;
    return x->r < y->r ? -1 : x->r > y->r;
}

static void display_name(const sw_stats_t *s, int g, size_t r, char *buf, size_t sz) {
    const sw_group_t *G = &s->g[g];
    const char *l = sw_game_label(s->A[G->b[r]], s->Q[G->q[r]], s->O[G->o[r]]);
    char t1[16], t2[16];
    if (l) { snprintf(buf, sz, "%s", l); return; }
    const char *b = base_text(s, G->b[r], t1, sizeof t1), *q = qual_text(s, G->q[r], t2, sizeof t2);
    if (q) snprintf(buf, sz, "%s: %s", b, q);
    else snprintf(buf, sz, "%s", b);
}

int g6_allstats_page(const gjsav_t *j, const char *query, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n;
    if (section_text(j, SEC_STATS, &t, &n) < 0) return sw_fail(err, err_sz, "layout_changed");
    char view[16] = "all", letter[4] = "", q[96] = "";
    long long page = 0, per = 20;
    if (query && *query) {
        const uint8_t *qt = (const uint8_t *)query;
        size_t qn = strlen(query);
        gj_span root, v;
        if (gj_value(qt, qn, 0, &root) < 0 || qt[root.s] != '{') return sw_fail(err, err_sz, "bad_request");
        if (gj_member(qt, qn, root.s, "view", &v) == 0 && gj_tok_str(qt, v, view, sizeof view) < 0) return sw_fail(err, err_sz, "bad_request");
        if (gj_member(qt, qn, root.s, "letter", &v) == 0 && gj_tok_str(qt, v, letter, sizeof letter) < 0) return sw_fail(err, err_sz, "bad_request");
        if (gj_member(qt, qn, root.s, "q", &v) == 0 && gj_tok_str(qt, v, q, sizeof q) < 0) return sw_fail(err, err_sz, "bad_request");
        if (gj_member(qt, qn, root.s, "page", &v) == 0 && gj_i64(qt, v, &page) < 0) return sw_fail(err, err_sz, "bad_request");
        if (gj_member(qt, qn, root.s, "per", &v) == 0 && gj_i64(qt, v, &per) < 0) return sw_fail(err, err_sz, "bad_request");
    }
    if (per < 1) per = 1;
    if (per > 100) per = 100;
    if (page < 0) page = 0;
    int vmask = 0;
    for (int i = 0; i < 6; i++) if (!strcmp(view, PV_NAME[i])) vmask = 1 << i;
    if (!vmask) return sw_fail(err, err_sz, "bad_request: unknown view");
    sw_stats_t s;
    if (sw_stats_load(t, n, &s, err, err_sz) < 0) return -1;
    size_t total = 0;
    for (int g = 0; g < SW_NGROUPS; g++) total += s.g[g].count;
    prow_t *rows = calloc(total + 1, sizeof(*rows));
    if (!rows) { sw_stats_free(&s); return sw_fail(err, err_sz, "out of memory"); }
    size_t nr = 0, view_count[6] = {0}, letter_count[27] = {0};
    for (int g = 0; g < SW_NGROUPS; g++) {
        const sw_group_t *G = &s.g[g];
        for (size_t r = 0; r < G->count; r++) {
            char disp[200], full[400], t3[16];
            display_name(&s, g, r, disp, sizeof disp);
            const char *own = owner_text(&s, G->o[r], t3, sizeof t3);
            snprintf(full, sizeof full, "%s %s", disp, own);
            int mask = PV_ALL;
            if (sw_game_label(s.A[G->b[r]], s.Q[G->q[r]], s.O[G->o[r]])) mask |= PV_NAMED;
            if (G->o[r] == 0) mask |= PV_TOTAL;
            else if (G->o[r] == 1) mask |= PV_LUCIA;
            else if (G->o[r] == 2) mask |= PV_JASON;
            else mask |= PV_PLACES;
            char c0 = disp[0];
            if (c0 >= 'a' && c0 <= 'z') c0 = (char)(c0 - 'a' + 'A');
            char let = (c0 >= 'A' && c0 <= 'Z' && strncmp(disp, "0x", 2) != 0) ? c0 : '#';
            if (q[0] && !ci_contains(full, q)) continue;
            for (int i = 0; i < 6; i++) if (mask & (1 << i)) view_count[i]++;
            if (!(mask & vmask)) continue;
            letter_count[let == '#' ? 26 : let - 'A']++;
            if (letter[0] && letter[0] != let) continue;
            prow_t *p = &rows[nr++];
            p->g = g;
            p->r = r;
            p->letter = let;
            p->view_mask = mask;
            size_t k = 0;
            for (; disp[k] && k + 1 < sizeof p->sort; k++) {
                char c = disp[k];
                p->sort[k] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            }
            p->sort[k] = 0;
        }
    }
    qsort(rows, nr, sizeof(prow_t), prow_cmp);
    long long pages = ((long long)nr + per - 1) / per;
    if (pages < 1) pages = 1;
    if (page >= pages) page = pages - 1;
    gj_buf_printf(out, "{\"total\":%zu,\"page\":%lld,\"pages\":%lld,\"per\":%lld,\"views\":{", nr, page, pages, per);
    for (int i = 0; i < 6; i++) gj_buf_printf(out, "%s\"%s\":%zu", i ? "," : "", PV_NAME[i], view_count[i]);
    gj_buf_puts(out, "},\"letters\":{");
    int lf = 1;
    for (int i = 0; i < 27; i++) {
        if (!letter_count[i]) continue;
        gj_buf_printf(out, "%s\"%c\":%zu", lf ? "" : ",", i == 26 ? '#' : 'A' + i, letter_count[i]);
        lf = 0;
    }
    gj_buf_puts(out, "},\"rows\":[");
    for (long long i = page * per; i < (page + 1) * per && i < (long long)nr; i++) {
        const prow_t *p = &rows[i];
        const sw_group_t *G = &s.g[p->g];
        size_t r = p->r;
        char disp[200], t1[16], t2[16], t3[16];
        display_name(&s, p->g, r, disp, sizeof disp);
        const char *label = sw_game_label(s.A[G->b[r]], s.Q[G->q[r]], s.O[G->o[r]]);
        const char *qn = qual_text(&s, G->q[r], t2, sizeof t2);
        gj_buf_printf(out, "%s{\"group\":\"%s\",\"row\":%zu,\"base\":%lld,\"qual\":%lld,\"owner\":%lld,\"type\":\"%s\",\"value\":",
                      i == page * per ? "" : ",", SW_GROUP_KEY[p->g], r, G->b[r], G->q[r], G->o[r], sw_type_name(G->type));
        gj_buf_put(out, t + G->tok[r].s, G->tok[r].e - G->tok[r].s);
        gj_buf_puts(out, ",\"title\":\"");
        gj_buf_esc(out, disp);
        gj_buf_puts(out, "\",\"label\":");
        put_str_or_null(out, label);
        gj_buf_puts(out, ",\"name\":\"");
        gj_buf_esc(out, base_text(&s, G->b[r], t1, sizeof t1));
        gj_buf_puts(out, "\",\"qualName\":");
        put_str_or_null(out, qn);
        gj_buf_puts(out, ",\"ownerName\":\"");
        gj_buf_esc(out, owner_text(&s, G->o[r], t3, sizeof t3));
        int prot = sw_is_protected(&s, p->g, G->b[r]);
        double lo, hi;
        sw_type_range(G->type, &lo, &hi);
        gj_buf_printf(out, "\",\"editable\":%s,\"min\":", prot ? "false" : "true");
        sw_buf_double(out, lo);
        gj_buf_puts(out, ",\"max\":");
        sw_buf_double(out, hi);
        const char *kind, *text;
        if ((G->type == SWT_U32 || G->type == SWT_INT32 || G->type == SWT_INT64) && G->v[r].kind == SW_INT &&
            sw_lookup(G->v[r].i, &kind, &text) == 0) {
            gj_buf_puts(out, ",\"means\":{\"kind\":\"");
            gj_buf_esc(out, kind);
            gj_buf_puts(out, "\",\"text\":\"");
            gj_buf_esc(out, text);
            gj_buf_puts(out, "\"}");
        }
        gj_buf_putc(out, '}');
    }
    gj_buf_puts(out, "]}");
    free(rows);
    sw_stats_free(&s);
    return 0;
}

/* ---- copyedits._stats ---- */
int g6_allstats_copy(const gjsav_t *src, const gjsav_t *dst, const g6_allstats_choice_t *c, gj_buf *out,
                     char *err, size_t err_sz) {
    const uint8_t *st_t, *dt_t;
    size_t sn, dn;
    if (section_text(src, SEC_STATS, &st_t, &sn) < 0 || section_text(dst, SEC_STATS, &dt_t, &dn) < 0)
        return sw_fail(err, err_sz, "layout_changed");
    sw_stats_t S, D;
    if (sw_stats_load(st_t, sn, &S, err, err_sz) < 0) return -1;
    if (sw_stats_load(dt_t, dn, &D, err, err_sz) < 0) { sw_stats_free(&S); return -1; }
    gj_buf ok, skipped;
    gj_buf_init(&ok);
    gj_buf_init(&skipped);
    int of = 1, sf = 1;
    const as_req_t *rq = c ? c->req : NULL;
    for (size_t i = 0; c && i < c->n; i++) {
        const as_req_t *q = &rq[i];
        long long r = (q->miss & M_ROW) ? -1 : q->r.row;
        const uint8_t *lt = q->src;
        int has_label = q->label.e > q->label.s && gj_tok_is_string(lt, q->label) && q->label.e - q->label.s > 2;
        const sw_group_t *G = q->r.g >= 0 ? &S.g[q->r.g] : NULL;
        if (!G || !G->present || r < 0 || (size_t)r >= G->count) {
            gj_buf_printf(&skipped, "%s{\"part\":\"stats\",\"label\":", sf ? "" : ",");
            if (has_label) gj_buf_put(&skipped, lt + q->label.s, q->label.e - q->label.s); else gj_buf_puts(&skipped, "\"Stat\"");
            gj_buf_puts(&skipped, ",\"why\":\"not_found\"}");
            sf = 0;
            continue;
        }
        uint32_t a = S.A[G->b[r]], qq = S.Q[G->q[r]], o = S.O[G->o[r]];
        const sw_group_t *DG = &D.g[q->r.g];
        long long dr = -1;
        for (size_t x = 0; DG->present && x < DG->count; x++)
            if (D.A[DG->b[x]] == a && D.Q[DG->q[x]] == qq && D.O[DG->o[x]] == o) dr = (long long)x;
        if (dr < 0) {
            gj_buf_printf(&skipped, "%s{\"part\":\"stats\",\"label\":", sf ? "" : ",");
            if (has_label) gj_buf_put(&skipped, lt + q->label.s, q->label.e - q->label.s); else gj_buf_puts(&skipped, "\"Stat\"");
            gj_buf_puts(&skipped, ",\"why\":\"not_in_save\"}");
            sf = 0;
            continue;
        }
        if (sw_is_protected(&D, q->r.g, DG->b[dr])) continue;
        if (q->miss & M_NEW) { gj_buf_free(&ok); gj_buf_free(&skipped); sw_stats_free(&S); sw_stats_free(&D); return sw_fail(err, err_sz, "bad_request"); }
        sw_num nv;
        if (sw_coerce(DG->type, q->r.newValue, &nv, err, err_sz) < 0) {
            gj_buf_free(&ok); gj_buf_free(&skipped); sw_stats_free(&S); sw_stats_free(&D);
            return -1;
        }
        if (sw_same(DG->type, DG->v[dr], nv)) continue;
        gj_buf_printf(&ok, "%s{\"group\":\"%s\",\"row\":%lld,\"base\":%lld,\"qual\":%lld,\"owner\":%lld,\"value\":", of ? "" : ",",
                      SW_GROUP_KEY[q->r.g], dr, DG->b[dr], DG->q[dr], DG->o[dr]);
        gj_buf_put(&ok, dt_t + DG->tok[dr].s, DG->tok[dr].e - DG->tok[dr].s);
        gj_buf_puts(&ok, ",\"newValue\":");
        gj_buf_put(&ok, lt + q->new_tok.s, q->new_tok.e - q->new_tok.s);
        gj_buf_puts(&ok, ",\"label\":");
        if (has_label) gj_buf_put(&ok, lt + q->label.s, q->label.e - q->label.s); else gj_buf_puts(&ok, "\"\"");
        gj_buf_putc(&ok, '}');
        of = 0;
    }
    gj_buf_puts(out, "{\"stats\":[");
    if (ok.len) gj_buf_put(out, ok.data, ok.len);
    gj_buf_puts(out, "],\"skipped\":[");
    if (skipped.len) gj_buf_put(out, skipped.data, skipped.len);
    gj_buf_puts(out, "]}");
    gj_buf_free(&ok);
    gj_buf_free(&skipped);
    sw_stats_free(&S);
    sw_stats_free(&D);
    return 0;
}

/* player.relationship_rule for the raw browser (savebrowse.FIELD_RULES): 0 with the range the relationship may take,
 * 1 with why it is read-only */
int g6_attrs_rel_rule(const uint8_t *t, size_t n, double *lo, double *hi, const char **why) {
    sw_kv *root = NULL;
    size_t nr = 0;
    rel_t r;
    if (pl_root(t, n, &root, &nr) < 0 || pl_relationship(t, root, nr, &r) < 0) {
        free(root);
        *why = "set by the story to limit the relationship";
        return 1;
    }
    free(root);
    if (r.disabled) { *why = "the story has switched the relationship off at this point"; return 1; }
    if (r.locked) { *why = "the story has locked the relationship at this point"; return 1; }
    *lo = (double)r.lower;
    *hi = (double)r.cap;
    return 0;
}
