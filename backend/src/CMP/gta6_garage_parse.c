/* Garage request parsing: the checks Save Garage garage.py _choice makes, in its order, before anything is read.
 * Port of Save Garage garage.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional
 * terms in its NOTICE; see GTA6-NOTICE.txt). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

enum { JT_NULL = 1, JT_BOOL, JT_INT, JT_NUM, JT_STR, JT_LIST, JT_DICT };

static int jtype(const uint8_t *t, gj_span v) {
    uint8_t c = t[v.s];
    if (c == '{') return JT_DICT;
    if (c == '[') return JT_LIST;
    if (c == '"') return JT_STR;
    if (gj_tok_raw_eq(t, v, "true") || gj_tok_raw_eq(t, v, "false")) return JT_BOOL;
    if (gj_tok_raw_eq(t, v, "null")) return JT_NULL;
    double d;
    int isint;
    long long i;
    if (g6_tok_num(t, v, &d, &isint, &i) == 0) return isint ? JT_INT : JT_NUM;
    return 0;
}

static int jbool(const uint8_t *t, gj_span v) { return gj_tok_raw_eq(t, v, "true"); }

static int jstr(const uint8_t *t, gj_span v, char *out, size_t sz) {
    return jtype(t, v) == JT_STR && gj_tok_str(t, v, out, sz) == 0 ? 0 : -1;
}

static int is_hex8(const char *s, uint32_t *out) {
    if (s[0] == '0' && s[1] == 'x') s += 2;
    if (strlen(s) != 8) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return 0;
        v = v << 4 | d;
    }
    *out = v;
    return 1;
}

/* garage._hexid: an int 0..2^32-1 or "(0x)?XXXXXXXX". */
static int jhexid(const uint8_t *t, gj_span v, uint32_t *out) {
    int ty = jtype(t, v);
    if (ty == JT_INT) {
        double d;
        int isint;
        long long i;
        g6_tok_num(t, v, &d, &isint, &i);
        if (i < 0 || i > 0xffffffffLL) return -1;
        *out = (uint32_t)i;
        return 0;
    }
    char b[40];
    if (ty != JT_STR || gj_tok_str(t, v, b, sizeof b) < 0) return -1;
    return is_hex8(b, out) ? 0 : -1;
}

static int keys_within(const uint8_t *t, size_t n, gj_span obj, const char *const *allowed) {
    for (size_t i = 0;; i++) {
        gj_span k, x;
        int r = gj_member_n(t, n, obj.s, i, &k, &x);
        if (r < 0) return 0;
        if (r == 1) return 1;
        int ok = 0;
        for (int a = 0; allowed[a] && !ok; a++) ok = gg_key_is(t, k, allowed[a]);
        if (!ok) return 0;
    }
}

static int has_key(const uint8_t *t, size_t n, gj_span obj, const char *key) {
    gj_span v;
    return gj_member(t, n, obj.s, key, &v) == 0;
}

static int nkeys(const uint8_t *t, size_t n, gj_span obj) {
    int c = 0;
    for (size_t i = 0;; i++) {
        gj_span k, x;
        if (gj_member_n(t, n, obj.s, i, &k, &x) != 0) return c;
        c++;
    }
}

/* get(key) with None for missing or null: 0 missing/null, 1 present */
static int getv(const uint8_t *t, size_t n, gj_span obj, const char *key, gj_span *v) {
    if (gj_member(t, n, obj.s, key, v) != 0) return 0;
    return jtype(t, *v) == JT_NULL ? 0 : 1;
}

static int list_n(const uint8_t *t, size_t n, gj_span v, size_t *cnt) { return gj_array_len(t, n, v.s, cnt); }

static int push_u32(uint32_t **a, size_t *n, uint32_t x) {
    for (size_t i = 0; i < *n; i++) if ((*a)[i] == x) return 0;
    uint32_t *p = realloc(*a, sizeof(uint32_t) * (*n + 1));
    if (!p) return -1;
    p[(*n)++] = x;
    *a = p;
    return 0;
}

/* a list of record ids ("untrack", "untag" and "renumber" lists): each _hexid, nonzero, deduplicated */
static int key_list(const uint8_t *t, size_t n, gj_span v, uint32_t **out, size_t *cnt, char *err, size_t err_sz) {
    size_t c;
    if (list_n(t, n, v, &c) < 0) return gg_fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < c; i++) {
        gj_span x;
        uint32_t k;
        gj_array_n(t, n, v.s, i, &x);
        if (jhexid(t, x, &k) < 0 || !k) return gg_fail(err, err_sz, "bad_request");
        if (push_u32(out, cnt, k) < 0) return gg_fail(err, err_sz, "out of memory");
    }
    return 0;
}

/* "<property>(:ambient)?(:N)?" (garage._SPOT) */
static int parse_spot(const char *s, g6_garage_spot_t *sp) {
    uint32_t pid;
    char hex[11];
    size_t i = 0;
    if (s[0] == '0' && s[1] == 'x') i = 2;
    if (strlen(s + i) < 8) return -1;
    memcpy(hex, s + i, 8);
    hex[8] = 0;
    if (!is_hex8(hex, &pid)) return -1;
    const char *p = s + i + 8;
    sp->set = 1;
    sp->pid = pid;
    sp->ambient = 0;
    sp->k = -1;
    if (!strncmp(p, ":ambient", 8)) { sp->ambient = 1; p += 8; }
    if (p[0] == ':' && p[1] >= '0' && p[1] <= '9' && !p[2]) { sp->k = p[1] - '0'; p += 2; }
    return *p ? -1 : 0;
}

static void target_id(g6_garage_target_t *tg) {
    if (tg->kind == G6G_T_SPOT)
        snprintf(tg->tid, sizeof tg->tid, "%08x:%s%d", tg->spot.pid, tg->spot.ambient ? "ambient:" : "", tg->spot.k);
    else if (tg->kind == G6G_T_GUID)
        snprintf(tg->tid, sizeof tg->tid, "guid:%016llx", (unsigned long long)tg->guid);
    else
        snprintf(tg->tid, sizeof tg->tid, "%08x", tg->key);
}

static int parse_guid(const char *s, uint64_t *g) {
    if (strncmp(s, "guid:", 5)) return 0;
    s += 5;
    if (s[0] == '0' && s[1] == 'x') s += 2;
    if (strlen(s) != 16) return -1;
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return -1;
        v = v << 4 | d;
    }
    *g = v;
    return 1;
}

/* garage._remove_ident */
static int remove_ident(const uint8_t *t, gj_span v, g6_garage_target_t *tg, char *err, size_t err_sz) {
    memset(tg, 0, sizeof *tg);
    char b[64];
    if (jtype(t, v) == JT_STR && gj_tok_str(t, v, b, sizeof b) == 0) {
        uint64_t g;
        int r = parse_guid(b, &g);
        if (r == 1) {
            if (!g) return gg_fail(err, err_sz, "bad_request");
            tg->kind = G6G_T_GUID;
            tg->guid = g;
            target_id(tg);
            return 0;
        }
        if (strchr(b, ':')) {
            if (parse_spot(b, &tg->spot) < 0 || tg->spot.k < 0) return gg_fail(err, err_sz, "bad_request");
            tg->kind = G6G_T_SPOT;
            target_id(tg);
            return 0;
        }
    }
    uint32_t k;
    if (jhexid(t, v, &k) < 0 || !k) return gg_fail(err, err_sz, "bad_request");
    tg->kind = G6G_T_KEY;
    tg->key = k;
    target_id(tg);
    return 0;
}

static int owner_val(const uint8_t *t, size_t n, gj_span obj, const char *key, uint32_t *out, char *err, size_t err_sz) {
    gj_span v;
    *out = 0;
    if (!getv(t, n, obj, key, &v)) return 0;
    char b[16];
    if (jstr(t, v, b, sizeof b) == 0) {
        if (!strcmp(b, "jason")) { *out = g6_joaat("player_jason"); return 0; }
        if (!strcmp(b, "lucia")) { *out = g6_joaat("player_lucia"); return 0; }
    }
    return gg_fail(err, err_sz, "bad_request");
}

static const g6g_variant_t *variant_of(uint32_t vh, uint32_t mh) {
    const g6g_variant_t *v = gg_variant(vh);
    return v && v->model == mh && v->build >= 0 ? v : NULL;
}

/* garage._mod_set: {slot: part} or [[slot, part], ...]; a slot by its suffix or its hash, a part as 8 hex digits (or an int),
 * null for the stock. mod_unknown_slot, mod_slot_twice, mod_unknown_part, bad_request (nothing set, another shape). */
static int mod_set(const uint8_t *t, size_t n, gj_span sv, g6_garage_mod_t *m, char *err, size_t err_sz) {
    if (gm_load(err, err_sz) < 0) return -1;
    size_t cnt = 0;
    int is_dict = jtype(t, sv) == JT_DICT, is_list = jtype(t, sv) == JT_LIST;
    if (is_dict) cnt = (size_t)nkeys(t, n, sv);
    else if (is_list) { if (list_n(t, n, sv, &cnt) < 0) return gg_fail(err, err_sz, "bad_request"); }
    else return gg_fail(err, err_sz, "bad_request");
    if (is_list)                                       /* every element a two-element list */
        for (size_t i = 0; i < cnt; i++) {
            gj_span e;
            size_t en;
            gj_array_n(t, n, sv.s, i, &e);
            if (jtype(t, e) != JT_LIST || list_n(t, n, e, &en) < 0 || en != 2) return gg_fail(err, err_sz, "bad_request");
        }
    if (!cnt) return gg_fail(err, err_sz, "bad_request");
    if (cnt > G6G_MOD_MAX) return gg_fail(err, err_sz, "mod_slot_twice");
    for (size_t i = 0; i < cnt; i++) {
        gj_span kspan, pv;
        char name[64] = {0};
        int slot_is_str;
        if (is_dict) {
            gj_span kk;
            if (gj_member_n(t, n, sv.s, i, &kk, &pv) != 0) return gg_fail(err, err_sz, "bad_request");
            slot_is_str = 1;
            size_t kl = kk.e - kk.s;
            if (kl >= sizeof name) return gg_fail(err, err_sz, "mod_unknown_slot");
            memcpy(name, t + kk.s, kl);
            if (strchr(name, '\\')) return gg_fail(err, err_sz, "mod_unknown_slot");
        } else {
            gj_span e;
            gj_array_n(t, n, sv.s, i, &e);
            gj_array_n(t, n, e.s, 0, &kspan);
            gj_array_n(t, n, e.s, 1, &pv);
            slot_is_str = jtype(t, kspan) == JT_STR && gj_tok_str(t, kspan, name, sizeof name) == 0;
        }
        if (!slot_is_str) return gg_fail(err, err_sz, "mod_unknown_slot");
        for (char *q = name; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
        const char *low = name[0] == '0' && name[1] == 'x' ? name + 2 : name;
        int slot = gm_slot_index(low);
        if (slot < 0) {
            for (int q = 0; q < gm_n_slots() && slot < 0; q++) {
                char hx[12];
                snprintf(hx, sizeof hx, "%08x", g6_joaat(gm_slot_name(q)));
                if (!strcmp(hx, low)) slot = q;
            }
        }
        if (slot < 0) return gg_fail(err, err_sz, "mod_unknown_slot");
        for (int q = 0; q < m->n; q++) if (m->slot[q] == slot) return gg_fail(err, err_sz, "mod_slot_twice");
        m->slot[m->n] = slot;
        if (jtype(t, pv) == JT_NULL) { m->has_word[m->n] = 0; m->word[m->n] = 0; }
        else {
            if (jhexid(t, pv, &m->word[m->n]) < 0) return gg_fail(err, err_sz, "mod_unknown_part");
            m->has_word[m->n] = 1;
        }
        m->n++;
    }
    return 0;
}

void g6_garage_free(g6_garage_choice_t *c) {
    if (!c) return;
    free(c->add); free(c->give); free(c->unown); free(c->plates); free(c->upgrades); free(c->remove); free(c->replace);
    free(c->untag); free(c->untrack); free(c->owners); free(c->renumber); free(c->mods); free(c->finishes);
    memset(c, 0, sizeof *c);
}

static const char *const TOP_KEYS[] = {"add", "properties", "plates", "upgrades", "remove", "replace", "untag", "untrack",
                                       "tracker", "experimental", "autosave", "mods", "partSwaps", "mmSwaps", "finishes",
                                       "sirens", "owners", "shared", "moves", "specs", "trunks", "condition", "renumber",
                                       "bulletproof", NULL};
static const char *const UPGRADE_TOP[] = {"upgrade", "engine", "transmission", "turbo", "nitrous", "boost", "brakes",
                                          "suspension", "armour", "armor", "stage", "kers", NULL};
static const char *const ADD_KEYS[] = {"model", "spot", "record", "edition", "trunk", "plate", "police", "variant",
                                       "standout", "mods", "siren", "owner", "slotModel", "policeSpec", "armed",
                                       "trunkEdit", "mmswap", "spotAuto", "bulletproof", NULL};
static const char *const UPGRADE_ADD[] = {"upgrades", "upgrade", "engine", "transmission", "turbo", "nitrous", "boost",
                                          "brakes", "suspension", "armour", "armor", "stage", "kers", NULL};
static const char *const REPLACE_KEYS[] = {"key", "model", "record", "plate", "police", "variant", "standout",
                                           "policeSpec", NULL};

static int record_of(const uint8_t *t, size_t n, gj_span obj, int *rec) {
    gj_span v;
    *rec = G6G_REC_AUTO;
    if (gj_member(t, n, obj.s, "record", &v) != 0) return 0;
    char b[8];
    if (jstr(t, v, b, sizeof b) < 0) return -1;
    if (!strcmp(b, "auto")) *rec = G6G_REC_AUTO;
    else if (!strcmp(b, "donor")) *rec = G6G_REC_DONOR;
    else if (!strcmp(b, "none")) *rec = G6G_REC_NONE;
    else return -1;
    return 0;
}

/* a later feature of the Garage this port doesn't write yet: refused, never half-done */
static int later(const uint8_t *t, size_t n, gj_span obj, const char *key, char *err, size_t err_sz) {
    gj_span v;
    if (!getv(t, n, obj, key, &v)) return 0;
    size_t c = 1;
    if (jtype(t, v) == JT_LIST) gj_array_len(t, n, v.s, &c);
    if (jtype(t, v) == JT_DICT) c = (size_t)nkeys(t, n, v);
    if (!c) return 0;
    return gg_failf(err, err_sz, "not_supported_yet: garage %s is not ported yet", key);
}

int g6_garage_parse(const uint8_t *t, size_t n, gj_span obj, g6_garage_choice_t *c, char *err, size_t err_sz) {
    memset(c, 0, sizeof *c);
    c->ledger = 1;
    c->autosave = -1;
    gj_span v;
    size_t cnt;
#define BAD(code) do { g6_garage_free(c); return gg_fail(err, err_sz, code); } while (0)
    if (jtype(t, obj) != JT_DICT) BAD("bad_request");
    for (int i = 0; UPGRADE_TOP[i]; i++) if (has_key(t, n, obj, UPGRADE_TOP[i])) BAD("not_supported_yet");
    if (!keys_within(t, n, obj, TOP_KEYS)) BAD("bad_request");
    /* renumber */
    if (getv(t, n, obj, "renumber", &v)) {
        char b[8];
        if (jstr(t, v, b, sizeof b) == 0 && !strcmp(b, "all")) c->renumber_all = 1;
        else if (jtype(t, v) == JT_LIST) { if (key_list(t, n, v, &c->renumber, &c->n_renumber, err, err_sz) < 0) { g6_garage_free(c); return -1; } }
        else BAD("bad_request");
    }
    /* untrack */
    if (getv(t, n, obj, "untrack", &v)) {
        if (jtype(t, v) != JT_LIST) BAD("bad_request");
        if (key_list(t, n, v, &c->untrack, &c->n_untrack, err, err_sz) < 0) { g6_garage_free(c); return -1; }
    }
    if (gj_member(t, n, obj.s, "tracker", &v) == 0) {
        if (jtype(t, v) != JT_BOOL) BAD("bad_request");
        c->tracker = jbool(t, v);
    }
    if (getv(t, n, obj, "untag", &v)) {
        char b[8];
        if (jstr(t, v, b, sizeof b) == 0 && !strcmp(b, "all")) c->untag_all = 1;
        else if (jtype(t, v) == JT_LIST) { if (key_list(t, n, v, &c->untag, &c->n_untag, err, err_sz) < 0) { g6_garage_free(c); return -1; } }
        else BAD("bad_request");
    }
    int blank = gj_member(t, n, obj.s, "experimental", &v) == 0 && gj_tok_raw_eq(t, v, "true");
    /* plates */
    if (getv(t, n, obj, "plates", &v)) {
        if (jtype(t, v) != JT_LIST || list_n(t, n, v, &cnt) < 0) BAD("bad_request");
        c->plates = calloc(cnt + 1, sizeof *c->plates);
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv, fv, tv;
            gj_array_n(t, n, v.s, i, &x);
            static const char *const PK[] = {"key", "from", "to", NULL};
            if (jtype(t, x) != JT_DICT || !keys_within(t, n, x, PK) || nkeys(t, n, x) != 3) BAD("bad_request");
            gj_member(t, n, x.s, "key", &kv);
            gj_member(t, n, x.s, "from", &fv);
            gj_member(t, n, x.s, "to", &tv);
            g6_garage_plate_t *p = &c->plates[c->n_plates];
            if (jstr(t, fv, p->from, sizeof p->from) < 0) BAD("bad_request");
            if (jhexid(t, kv, &p->key) < 0 || !p->key) BAD("bad_request");
            for (size_t j = 0; j < c->n_plates; j++) if (c->plates[j].key == p->key) BAD("bad_request");
            char to[64];
            if (jstr(t, tv, to, sizeof to) < 0) BAD("bad_plate");
            if (gg_plate_bytes(to, blank, p->to_bytes, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            gg_plate_text(p->to_bytes, p->to);
            c->n_plates++;
        }
    }
    /* upgrades */
    if (getv(t, n, obj, "upgrades", &v)) {
        if (jtype(t, v) != JT_LIST || list_n(t, n, v, &cnt) < 0) BAD("bad_request");
        c->upgrades = calloc(cnt + 1, sizeof *c->upgrades);
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv, av;
            size_t na;
            gj_array_n(t, n, v.s, i, &x);
            static const char *const UK[] = {"key", "add", NULL};
            if (jtype(t, x) != JT_DICT || !keys_within(t, n, x, UK) || nkeys(t, n, x) != 2) BAD("bad_request");
            gj_member(t, n, x.s, "key", &kv);
            gj_member(t, n, x.s, "add", &av);
            if (jtype(t, av) != JT_LIST || list_n(t, n, av, &na) < 0 || !na) BAD("bad_request");
            g6_garage_upgrade_t *u = &c->upgrades[c->n_upgrades];
            if (jhexid(t, kv, &u->key) < 0 || !u->key) BAD("bad_request");
            for (size_t j = 0; j < c->n_upgrades; j++) if (c->upgrades[j].key == u->key) BAD("bad_request");
            for (size_t a = 0; a < na; a++) {
                gj_span nv;
                char nm[32];
                gj_array_n(t, n, av.s, a, &nv);
                if (jstr(t, nv, nm, sizeof nm) < 0) BAD("bad_request");
                for (char *q = nm; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
                int id = !strcmp(nm, "turbo") ? 0 : !strcmp(nm, "transmission") ? 1 : !strcmp(nm, "nitrous") ? 2 : -1;
                if (id < 0) {
                    int known = 0;
                    for (int q = 0; UPGRADE_ADD[q]; q++) known |= !strcmp(nm, UPGRADE_ADD[q]);
                    known |= !strcmp(nm, "mods");
                    if (known) BAD("not_supported_yet");
                    BAD("bad_request");
                }
                int dup = 0;
                for (int q = 0; q < u->n_add; q++) dup |= u->add[q] == id;
                if (!dup) u->add[u->n_add++] = id;
            }
            c->n_upgrades++;
        }
    }
    if (gj_member(t, n, obj.s, "experimental", &v) == 0) {
        if (jtype(t, v) != JT_BOOL) BAD("bad_request");
        c->experimental = jbool(t, v);
    }
    if (gj_member(t, n, obj.s, "autosave", &v) == 0 && jtype(t, v) != JT_NULL) {
        if (jtype(t, v) != JT_BOOL) BAD("bad_request");
        c->autosave = jbool(t, v);
    }
    /* the car editor and the rest not ported yet */
    /* mods: the visible mods of parked cars (garage.py MODS), EXPERIMENTAL only */
    if (getv(t, n, obj, "mods", &v)) {
        if (jtype(t, v) != JT_LIST || list_n(t, n, v, &cnt) < 0) BAD("bad_request");
        c->mods = calloc(cnt + 1, sizeof *c->mods);
        if (!c->mods) BAD("out of memory");
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv, sv, fv;
            gj_array_n(t, n, v.s, i, &x);
            if (jtype(t, x) != JT_DICT || gj_member(t, n, x.s, "key", &kv) != 0 || gj_member(t, n, x.s, "set", &sv) != 0) BAD("bad_request");
            for (size_t q = 0;; q++) {
                gj_span k2, v2;
                int r = gj_member_n(t, n, x.s, q, &k2, &v2);
                if (r < 0) BAD("bad_request");
                if (r == 1) break;
                if (!gg_key_is(t, k2, "key") && !gg_key_is(t, k2, "set") && !gg_key_is(t, k2, "force")) BAD("bad_request");
            }
            int force = 0;
            if (gj_member(t, n, x.s, "force", &fv) == 0) {
                if (jtype(t, fv) != JT_BOOL) BAD("bad_request");
                force = jbool(t, fv);
            }
            g6_garage_mod_t *m = &c->mods[c->n_mods];
            if (jhexid(t, kv, &m->key) < 0 || !m->key) BAD("bad_request");
            for (size_t j = 0; j < c->n_mods; j++) if (c->mods[j].key == m->key) BAD("bad_request");
            if (mod_set(t, n, sv, m, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            if (force) BAD("not_supported_yet");           /* the FORCE override of expcodes' fork is not ported */
            c->n_mods++;
        }
    }
    static const char *const LATER[] = {"partSwaps", "mmSwaps", "bulletproof", "sirens", "specs", NULL};
    for (int i = 0; LATER[i]; i++) if (later(t, n, obj, LATER[i], err, err_sz) < 0) { g6_garage_free(c); return -1; }
    if (c->n_mods && !c->experimental) BAD("experimental_only");
    /* finishes: the paint finish of parked cars (garage.py PAINT FINISH), EXPERIMENTAL only */
    if (getv(t, n, obj, "finishes", &v)) {
        if (jtype(t, v) != JT_LIST || list_n(t, n, v, &cnt) < 0) BAD("bad_request");
        if (gm_load(err, err_sz) < 0) { g6_garage_free(c); return -1; }
        c->finishes = calloc(cnt + 1, sizeof *c->finishes);
        if (!c->finishes) BAD("out of memory");
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv, fv;
            gj_array_n(t, n, v.s, i, &x);
            if (jtype(t, x) != JT_DICT || nkeys(t, n, x) != 2 || gj_member(t, n, x.s, "key", &kv) != 0 ||
                gj_member(t, n, x.s, "finish", &fv) != 0)
                BAD("bad_request");
            g6_garage_mod_t *m = &c->finishes[c->n_finishes];
            if (jhexid(t, kv, &m->key) < 0) BAD("bad_request");
            if (jhexid(t, fv, &m->finish) < 0) BAD("paint_unknown");
            if (!m->key) BAD("bad_request");
            for (size_t j = 0; j < c->n_finishes; j++) if (c->finishes[j].key == m->key) BAD("bad_request");
            if (!gm_finish(m->finish)) BAD("paint_unknown");
            c->n_finishes++;
        }
        if (c->n_finishes && !c->experimental) BAD("experimental_only");
    }
    /* owners */
    if (getv(t, n, obj, "owners", &v)) {
        if (jtype(t, v) != JT_LIST || list_n(t, n, v, &cnt) < 0) BAD("bad_request");
        c->owners = calloc(cnt + 1, sizeof *c->owners);
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv;
            gj_array_n(t, n, v.s, i, &x);
            static const char *const OK_[] = {"key", "owner", NULL};
            if (jtype(t, x) != JT_DICT || !keys_within(t, n, x, OK_) || nkeys(t, n, x) != 2) BAD("bad_request");
            gj_member(t, n, x.s, "key", &kv);
            g6_garage_owner_t *o = &c->owners[c->n_owners];
            char b[64];
            uint64_t g;
            if (jtype(t, kv) == JT_STR && gj_tok_str(t, kv, b, sizeof b) == 0 && parse_guid(b, &g) == 1) {
                if (!g) BAD("bad_request");
                o->is_guid = 1;
                o->guid = g;
            } else if (jhexid(t, kv, &o->key) < 0 || !o->key) {
                BAD("bad_request");
            }
            for (size_t j = 0; j < c->n_owners; j++)
                if (c->owners[j].is_guid == o->is_guid && c->owners[j].key == o->key && c->owners[j].guid == o->guid)
                    BAD("bad_request");
            if (owner_val(t, n, x, "owner", &o->owner, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            c->n_owners++;
        }
        if (c->n_owners && !c->experimental) BAD("experimental_only");
    }
    /* properties */
    gj_span props = {0, 0};
    int have_props = getv(t, n, obj, "properties", &props);
    gj_span adds = {0, 0};
    int have_adds = getv(t, n, obj, "add", &adds);
    if ((have_adds && jtype(t, adds) != JT_LIST) || (have_props && jtype(t, props) != JT_DICT)) BAD("bad_request");
    if (have_props) {
        static const char *const PRK[] = {"give", "ledger", "remove", NULL};
        if (!keys_within(t, n, props, PRK)) BAD("bad_request");
        if (getv(t, n, props, "give", &v)) {
            if (jtype(t, v) != JT_LIST) BAD("bad_request");
        }
        gj_span lv;
        if (gj_member(t, n, props.s, "ledger", &lv) == 0) {
            if (jtype(t, lv) != JT_BOOL) BAD("bad_request");
            c->ledger = jbool(t, lv);
        }
        if (getv(t, n, props, "give", &v)) {
            list_n(t, n, v, &cnt);
            for (size_t i = 0; i < cnt; i++) {
                gj_span x;
                uint32_t pid;
                gj_array_n(t, n, v.s, i, &x);
                if (jhexid(t, x, &pid) < 0) BAD("bad_request");
                const g6g_property_t *p = gg_property(pid);
                if (!p) BAD("unknown_property");
                if ((p->kind == PK_SAFEHOUSE || p->kind == PK_STORY || p->kind == PK_IMPOUND || p->kind == PK_UNAVAILABLE) &&
                    !c->experimental)
                    BAD("experimental_only");
                push_u32(&c->give, &c->n_give, pid);
            }
        }
        if (getv(t, n, props, "remove", &v)) {
            if (jtype(t, v) != JT_LIST) BAD("bad_request");
            list_n(t, n, v, &cnt);
            for (size_t i = 0; i < cnt; i++) {
                gj_span x;
                uint32_t pid;
                gj_array_n(t, n, v.s, i, &x);
                if (jhexid(t, x, &pid) < 0) BAD("bad_request");
                const g6g_property_t *p = gg_property(pid);
                if (!p) BAD("unknown_property");
                if (p->unown[0]) {
                    g6_garage_free(c);
                    return gg_failf(err, err_sz, "not_removable: %s", p->label);
                }
                for (size_t j = 0; j < c->n_give; j++) if (c->give[j] == pid) BAD("bad_request");
                push_u32(&c->unown, &c->n_unown, pid);
            }
            if (c->n_unown && !c->experimental) BAD("experimental_only");
        }
    }
    /* adds */
    if (have_adds) {
        list_n(t, n, adds, &cnt);
        c->add = calloc(cnt + 64 + 1, sizeof *c->add);
        for (size_t i = 0; i < cnt; i++) {
            gj_span a, x;
            gj_array_n(t, n, adds.s, i, &a);
            if (jtype(t, a) != JT_DICT) BAD("bad_request");
            for (int q = 0; UPGRADE_ADD[q]; q++) if (has_key(t, n, a, UPGRADE_ADD[q])) BAD("not_supported_yet");
            if (!has_key(t, n, a, "model") || !keys_within(t, n, a, ADD_KEYS)) BAD("bad_request");
            g6_garage_add_t *p = &c->add[c->n_add];
            memset(p, 0, sizeof *p);
            gj_member(t, n, a.s, "model", &x);
            if (jhexid(t, x, &p->model) < 0) BAD("bad_request");
            const g6g_model_t *m = gg_model(p->model);
            if (!m) BAD("unknown_model");
            if (m->flags & MF_HELD) BAD("model_held_back");
            if (gj_member(t, n, a.s, "edition", &x) == 0) {
                if (jtype(t, x) != JT_BOOL) BAD("bad_request");
                p->edition = jbool(t, x);
            }
            if (record_of(t, n, a, &p->record) < 0) BAD("bad_request");
            char spot[64] = {0};
            int have_spot = getv(t, n, a, "spot", &x);
            if (have_spot && jstr(t, x, spot, sizeof spot) < 0) BAD("bad_request");
            int has_trunk = getv(t, n, a, "trunk", &x);
            int trunk = 0;
            if (has_trunk) {
                if (jtype(t, x) != JT_INT) BAD("bad_request");
                double d; int isi; long long iv;
                g6_tok_num(t, x, &d, &isi, &iv);
                trunk = (int)iv;
            }
            if (getv(t, n, a, "plate", &x)) {
                char pl[64];
                if (jstr(t, x, pl, sizeof pl) < 0) BAD("bad_plate");
                if (gg_plate_bytes(pl, blank, p->plate, err, err_sz) < 0) { g6_garage_free(c); return -1; }
                p->has_plate = 1;
            }
            if (gj_member(t, n, a.s, "spotAuto", &x) == 0) {
                if (jtype(t, x) != JT_BOOL) BAD("bad_request");
                p->spot_auto = jbool(t, x);
            }
            if (p->spot_auto && (!have_spot || p->edition || has_key(t, n, a, "standout"))) BAD("bad_request");
            if (gj_member(t, n, a.s, "police", &x) == 0) {
                if (jtype(t, x) != JT_BOOL) BAD("bad_request");
                p->police = jbool(t, x);
            }
            if (owner_val(t, n, a, "owner", &p->owner, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            if (p->owner) {
                if (!c->experimental) BAD("experimental_only");
                if (p->edition) BAD("bad_request");
            }
            if (gj_member(t, n, a.s, "variant", &x) == 0) {
                uint32_t vh;
                if (jhexid(t, x, &vh) < 0 || !vh || !p->police) BAD("bad_request");
                const g6g_variant_t *var = variant_of(vh, p->model);
                if (!var) BAD("no_police_variant");
                if (var->exp && !c->experimental) BAD("experimental_only");
                p->has_variant = 1;
                p->variant = vh;
            }
            if (p->police) {
                if (p->edition || p->record == G6G_REC_NONE) BAD("bad_request");
                if (!p->has_variant && m->b_police < 0) BAD("no_police_build");
            }
            int own;
            if (p->edition) {
                const g6g_edition_t *e = gg_edition(p->model);
                if (!e) BAD("no_edition_car");
                if (have_spot) BAD("bad_spot");
                own = e->trunk;
            } else {
                own = m->trunk;
            }
            if (has_trunk && trunk != own) BAD("not_supported_yet");
            int pspec_req = gj_member(t, n, a.s, "policeSpec", &x) == 0 && gj_tok_raw_eq(t, x, "true");
            if (!p->edition && m->tag == TAG_UNSEEN && !(m->flags & MF_SPECIAL) && !c->experimental && !p->police &&
                !pspec_req)
                BAD("model_not_garageable");
            if (have_spot) {
                if (parse_spot(spot, &p->spot) < 0) BAD("bad_spot");
                if (p->spot.ambient && !c->experimental) BAD("experimental_only");
            }
            if (later(t, n, a, "mods", err, err_sz) < 0 || later(t, n, a, "mmswap", err, err_sz) < 0 ||
                later(t, n, a, "siren", err, err_sz) < 0 || later(t, n, a, "trunkEdit", err, err_sz) < 0) {
                g6_garage_free(c);
                return -1;
            }
            if (gj_member(t, n, a.s, "policeSpec", &x) == 0) {
                if (jtype(t, x) != JT_BOOL) BAD("bad_request");
                if (jbool(t, x)) {
                    if (!m->pspec) BAD("no_police_spec");
                    const char *clash = p->edition ? "edition" : has_key(t, n, a, "standout") ? "standout" :
                                        getv(t, n, a, "slotModel", &v) ? "call" :
                                        p->record == G6G_REC_NONE ? "norecord" : NULL;
                    if (clash) {
                        g6_garage_free(c);
                        return gg_failf(err, err_sz, "police_spec_conflict");
                    }
                    if (!(m->flags & MF_PSPEC_PS5) && !c->experimental) BAD("experimental_only");
                    p->police_spec = 1;
                }
            }
            gj_span sv;
            int has_standout = has_key(t, n, a, "standout");
            uint32_t preset = 0;
            if (has_standout) {
                gj_member(t, n, a.s, "standout", &sv);
            }
            if (getv(t, n, a, "slotModel", &x)) {
                uint32_t sm;
                if (jhexid(t, x, &sm) < 0) BAD("bad_slot_model");
                if (!c->experimental) BAD("experimental_only");
                if (p->record == G6G_REC_NONE) BAD("bad_request");
                const g6g_standout_t *so = NULL;
                if (has_standout) {
                    if (jhexid(t, sv, &preset) < 0) BAD("bad_request");
                    so = gg_standout(p->model, preset);
                    if (!so) BAD("unknown_standout");
                }
                const g6g_model_t *smm = gg_model(sm);
                int callany = (m->flags & (MF_CALLABLE | MF_CALLABLE_EXP)) != 0;
                if (!smm || !(smm->flags & MF_SLOT_CAR) || !callany || p->edition || p->police || p->has_variant ||
                    (has_standout && !so->called))
                    BAD("bad_slot_model");
                p->record = G6G_REC_DONOR;
                p->has_slot_model = 1;
                p->slot_model = sm;
            } else if (has_standout) {
                if (jhexid(t, sv, &preset) < 0) BAD("bad_request");
                const g6g_standout_t *so = gg_standout(p->model, preset);
                if (so && so->called) BAD("standout_call_only");
            }
            if (gj_member(t, n, a.s, "armed", &x) == 0) {
                if (jtype(t, x) != JT_BOOL) BAD("bad_request");
                p->armed = jbool(t, x);
            }
            if (p->armed && (!p->has_slot_model || has_standout)) BAD("bad_request");
            if (p->armed) {
                if (m->b_armed < 0) BAD("no_armed_build");
                if (p->police_spec) BAD("bad_request");
            }
            if (has_standout) {
                if (!c->experimental) BAD("experimental_only");
                if (p->edition || p->police || p->has_variant || p->record == G6G_REC_NONE || has_trunk) BAD("bad_request");
                if (!p->spot.set || p->spot.k < 0) BAD("bad_spot");
                if (p->spot.ambient) BAD("bad_spot");
                if (jhexid(t, sv, &preset) < 0) BAD("bad_request");
                const g6g_standout_t *so = gg_standout(p->model, preset);
                if (!so) BAD("unknown_standout");
                if (so->build < 0) BAD("invalid_standout");
                p->has_standout = 1;
                p->standout = preset;
                p->record = G6G_REC_DONOR;
            }
            if (later(t, n, a, "bulletproof", err, err_sz) < 0) { g6_garage_free(c); return -1; }
            c->n_add++;
        }
    }
    /* remove and replace */
    gj_span rmv = {0, 0}, rpl = {0, 0};
    int have_rm = getv(t, n, obj, "remove", &rmv), have_rp = getv(t, n, obj, "replace", &rpl);
    if ((have_rm && jtype(t, rmv) != JT_LIST) || (have_rp && jtype(t, rpl) != JT_LIST)) BAD("bad_request");
    if (have_rm) {
        list_n(t, n, rmv, &cnt);
        c->remove = calloc(cnt + 1, sizeof *c->remove);
        for (size_t i = 0; i < cnt; i++) {
            gj_span x;
            g6_garage_target_t tg;
            gj_array_n(t, n, rmv.s, i, &x);
            if (remove_ident(t, x, &tg, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            int dup = 0;
            for (size_t j = 0; j < c->n_remove; j++) dup |= !strcmp(c->remove[j].tid, tg.tid);
            if (!dup) c->remove[c->n_remove++] = tg;
        }
    }
    if (have_rp) {
        list_n(t, n, rpl, &cnt);
        c->replace = calloc(cnt + 1, sizeof *c->replace);
        for (size_t i = 0; i < cnt; i++) {
            gj_span x, kv, mv;
            gj_array_n(t, n, rpl.s, i, &x);
            if (jtype(t, x) != JT_DICT || !has_key(t, n, x, "key") || !has_key(t, n, x, "model") ||
                !keys_within(t, n, x, REPLACE_KEYS))
                BAD("bad_request");
            g6_garage_replace_t *r = &c->replace[c->n_replace];
            memset(r, 0, sizeof *r);
            gj_member(t, n, x.s, "key", &kv);
            if (remove_ident(t, kv, &r->target, err, err_sz) < 0) { g6_garage_free(c); return -1; }
            for (size_t j = 0; j < c->n_remove; j++) if (!strcmp(c->remove[j].tid, r->target.tid)) BAD("bad_request");
            for (size_t j = 0; j < c->n_replace; j++) if (!strcmp(c->replace[j].target.tid, r->target.tid)) BAD("bad_request");
            gj_member(t, n, x.s, "model", &mv);
            if (jhexid(t, mv, &r->model) < 0) BAD("bad_request");
            const g6g_model_t *m = gg_model(r->model);
            if (!m) BAD("unknown_model");
            if (m->flags & MF_HELD) BAD("model_held_back");
            if (getv(t, n, x, "plate", &v)) {
                char pl[64];
                if (jstr(t, v, pl, sizeof pl) < 0) BAD("bad_plate");
                if (gg_plate_bytes(pl, blank, r->plate, err, err_sz) < 0) { g6_garage_free(c); return -1; }
                r->has_plate = 1;
            }
            if (has_key(t, n, x, "standout")) {
                gj_span psv;
                if (gj_member(t, n, x.s, "policeSpec", &psv) == 0 && jtype(t, psv) != JT_NULL && !gj_tok_raw_eq(t, psv, "false") &&
                    !(jtype(t, psv) == JT_INT && gj_tok_raw_eq(t, psv, "0")))
                    BAD("police_spec_conflict");
                static const char *const RS[] = {"key", "model", "plate", "standout", "policeSpec", NULL};
                if (!keys_within(t, n, x, RS)) BAD("bad_request");
                if (!c->experimental) BAD("experimental_only");
                gj_span sv;
                uint32_t preset;
                gj_member(t, n, x.s, "standout", &sv);
                if (jhexid(t, sv, &preset) < 0) BAD("bad_request");
                const g6g_standout_t *so = gg_standout(r->model, preset);
                if (!so) BAD("unknown_standout");
                if (so->called) BAD("standout_call_only");
                if (so->build < 0) BAD("invalid_standout");
                r->has_standout = 1;
                r->standout = preset;
                r->record = G6G_REC_DONOR;
                c->n_replace++;
                continue;
            }
            if (record_of(t, n, x, &r->record) < 0) BAD("bad_request");
            if (gj_member(t, n, x.s, "police", &v) == 0) {
                if (jtype(t, v) != JT_BOOL) BAD("bad_request");
                r->police = jbool(t, v);
            }
            if (r->police && r->record == G6G_REC_NONE) BAD("bad_request");
            if (gj_member(t, n, x.s, "variant", &v) == 0) {
                uint32_t vh;
                if (jhexid(t, v, &vh) < 0 || !vh || !r->police) BAD("bad_request");
                const g6g_variant_t *var = variant_of(vh, r->model);
                if (!var) BAD("no_police_variant");
                if (var->exp && !c->experimental) BAD("experimental_only");
                r->has_variant = 1;
                r->variant = vh;
            }
            if (r->police && !r->has_variant && m->b_police < 0) BAD("no_police_build");
            if (gj_member(t, n, x.s, "policeSpec", &v) == 0) {
                if (jtype(t, v) != JT_BOOL) BAD("bad_request");
                if (jbool(t, v)) {
                    if (!m->pspec) BAD("no_police_spec");
                    if (r->record == G6G_REC_NONE) BAD("police_spec_conflict");
                    if (!(m->flags & MF_PSPEC_PS5) && !c->experimental) BAD("experimental_only");
                    r->record = G6G_REC_DONOR;
                    r->police_spec = 1;
                }
            }
            if (m->tag == TAG_UNSEEN && !(m->flags & MF_SPECIAL) && !c->experimental && !r->police && !r->police_spec)
                BAD("model_not_garageable");
            c->n_replace++;
        }
    }
    static const char *const LATER2[] = {"shared", "moves", "trunks", "condition", NULL};
    for (int i = 0; LATER2[i]; i++) if (later(t, n, obj, LATER2[i], err, err_sz) < 0) { g6_garage_free(c); return -1; }
    if ((c->renumber_all || c->n_renumber) && !c->experimental) BAD("experimental_only");
    if (c->n_unown) {
        for (size_t i = 0; i < c->n_add; i++)
            for (size_t j = 0; j < c->n_unown; j++)
                if (c->add[i].spot.set && c->add[i].spot.pid == c->unown[j]) {
                    g6_garage_free(c);
                    return gg_fail(err, err_sz, "bad_spot: that garage is removed in this same edit");
                }
    }
    return 0;
#undef BAD
}
