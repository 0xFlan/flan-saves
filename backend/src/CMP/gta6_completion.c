/* GTA VI Completion: the 'completion' edit key, every part in savedit.apply's order, then the 100% figure.
 *
 * Port of Save Garage savedit.py's Completion step (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3
 * with the additional terms in its NOTICE; see GTA6-NOTICE.txt). The parts not ported yet are refused with
 * not_offered, nothing written. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_cmp.h"

int g6_completion_parse(const uint8_t *t, size_t n, gj_span obj, g6_completion_choice_t *out, char *err, size_t err_sz) {
    (void)n;
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '{') return cmp_fail(err, err_sz, "bad_request: completion is not an object");
    out->len = obj.e - obj.s;
    out->json = malloc(out->len + 1);
    if (!out->json) return cmp_fail(err, err_sz, "out of memory");
    memcpy(out->json, t + obj.s, out->len);
    out->json[out->len] = 0;
    return 0;
}

void g6_completion_free(g6_completion_choice_t *c) {
    free(c->json);
    c->json = NULL;
    c->len = 0;
}


/* ================================================================ shopintros.py ({'experimental': True, 'mark': 'all'})
 * ScriptShops 7459c1a4 / ShopIntroTutorialSaveData 0328bf05: a {ShopId, TutorialSeenCount 1} row for each mod shop the
 * list doesn't have, after the rows there or in place of the game's empty row. */
#define SI_SEC 0x7459c1a4u
static const uint32_t SI_SHOPS[] = {0xa50a3046u, 0x80ab3a7bu, 0x43a5885au, 0x4af2946eu, 0xfab575e7u, 0xb141812bu, 0x22818a74u,
                                    0xf780caa4u, 0x9acba35cu, 0xa18dfe8cu, 0x7ccf6b5bu, 0x668b6175u, 0xa12c7e4eu};
#define SI_N (sizeof SI_SHOPS / sizeof SI_SHOPS[0])
static const char SI_EMPTY[] = "{\"$0x94c33bd6\":{\"$data\":\"0x00000000\"},\"$0x36671760\":0}";

/* the list span and its shop ids; *empty for the game's empty row; -1 layout_changed */
static int si_list(const uint8_t *t, size_t n, gj_span *ls, uint32_t *ids, size_t *nid, int *empty) {
    gj_span a, b, c;
    *nid = 0;
    *empty = 0;
    if (gj_member(t, n, 0, "$0x24d043f2", &a) != 0 || gj_member(t, n, a.s, "$0x7459c1a4", &b) != 0 ||
        gj_member(t, n, b.s, "$0x45a134ec", &c) != 0 || gj_member(t, n, c.s, "$0x0328bf05", ls) != 0 || t[ls->s] != '[')
        return -1;
    size_t k = 0;
    if (gj_array_len(t, n, ls->s, &k) < 0) return -1;
    /* the compact array the game writes: '[' rows joined by ',' ']' */
    size_t at = ls->s + 1;
    for (size_t i = 0; i < k; i++) {
        gj_span el;
        if (gj_array_n(t, n, ls->s, i, &el) != 0 || el.s != at) return -1;
        at = el.e + 1;
        if (t[el.e] != (i + 1 < k ? ',' : ']')) return -1;
    }
    if (k == 0 || at != ls->e) return -1;
    gj_span el;
    gj_array_n(t, n, ls->s, 0, &el);
    if (k == 1 && el.e - el.s == sizeof SI_EMPTY - 1 && !memcmp(t + el.s, SI_EMPTY, el.e - el.s)) { *empty = 1; return 0; }
    for (size_t i = 0; i < k; i++) {
        gj_array_n(t, n, ls->s, i, &el);
        char want[80];
        uint32_t h = 0;
        gj_span sv;
        if (gj_member(t, n, el.s, "$0x94c33bd6", &sv) != 0 || gj_u32_hex(t, n, sv.s, &h) != 0 || !h) return -1;
        snprintf(want, sizeof want, "{\"$0x94c33bd6\":{\"$data\":\"0x%08x\"},\"$0x36671760\":1}", h);
        if ((size_t)(el.e - el.s) != strlen(want) || memcmp(t + el.s, want, strlen(want))) return -1;
        for (size_t q = 0; q < *nid; q++) if (ids[q] == h) return -1;
        if (*nid < 64) ids[(*nid)++] = h;
    }
    return 0;
}

int cmp_shopintros_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    size_t nm = jv_len(ch);
    for (size_t i = 0; i < nm; i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "experimental") && strcmp(key, "mark")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    jv mark = jv_get(ch, "mark");
    if (mark.ok && jv_kind(mark) != JV_NULL && !jv_str_eq(mark, "all")) return cmp_fail(err, err_sz, "bad_request");
    if (!jv_truthy(mark)) return 0;
    if (!jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "experimental_off: mod shop intros are experimental");
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, SI_SEC, &t, &n, &idx, e2, sizeof e2) < 0) return cmp_fail(err, err_sz, "layout_changed");
    gj_span ls;
    uint32_t ids[64];
    size_t nid;
    int empty;
    if (si_list(t, n, &ls, ids, &nid, &empty) < 0) return cmp_fail(err, err_sz, "layout_changed");
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_putc(&b, '[');
    if (!empty) gj_buf_put(&b, t + ls.s + 1, ls.e - ls.s - 2);
    size_t added = 0;
    for (size_t q = 0; q < SI_N; q++) {
        int have = 0;
        for (size_t z = 0; z < nid; z++) have |= ids[z] == SI_SHOPS[q];
        if (have) continue;
        gj_buf_printf(&b, "%s{\"$0x94c33bd6\":{\"$data\":\"0x%08x\"},\"$0x36671760\":1}", (empty && !added) ? "" : ",", SI_SHOPS[q]);
        added++;
    }
    gj_buf_putc(&b, ']');
    int rc = 0;
    if (added) {
        gj_edits ed;
        gj_edits_init(&ed);
        gj_edits_add(&ed, ls.s, ls.e, b.data, b.len);
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        if (gj_edits_apply(&ed, t, n, &t2, &n2) < 0) rc = cmp_fail(err, err_sz, "verify_failed");
        gj_edits_free(&ed);
        if (!rc) {
            gj_span l2;
            uint32_t i2[64];
            size_t n2id;
            int e3;
            if (si_list(t2, n2, &l2, i2, &n2id, &e3) < 0 || e3 || n2id != nid + added) rc = cmp_fail(err, err_sz, "verify_failed");
        }
        if (!rc) rc = gjsav_replace(j, idx, t2, n2, err, err_sz);
        free(t2);
        if (!rc) cmp_log(log, "completion.shopIntros: Mod shop intros seen: %zu -> %zu", nid, nid + added);
    }
    gj_buf_free(&b);
    return rc;
}

/* ================================================================ encounters.py
 * Cooldowns 749dffa7 / FamilyCooldowns 4eaa5ba8: each picked family's records whose ExpireTimes never ends
 * (0xFFFFFFFF) get 0, in place; nothing else changes. */
#define EN_SEC 0x749dffa7u
static const uint32_t EN_FAMILIES[] = {0x3a4319f1u, 0x8cb946acu};   /* the Dumpster Lawyer, the VR guy */

/* the typed array's tokens (content spans); -1 layout_changed; range: values within [lo, 0xFFFFFFFF] */
static int en_ints(const uint8_t *t, size_t n, size_t obj, const char *key, long long lo, gj_span **tok, long long **val, size_t *cnt) {
    gj_span v, content;
    *tok = NULL;
    *val = NULL;
    *cnt = 0;
    if (gj_member(t, n, obj, key, &v) != 0 || t[v.s] != '{') return -1;
    if (gj_data_span(t, n, v.s, &content) != 0) return -1;
    size_t cap = 64, k = 0, pos = content.s;
    gj_span *tk = malloc(cap * sizeof *tk);
    long long *vv = malloc(cap * sizeof *vv);
    gj_span one;
    int r;
    while ((r = gj_next_token(t, n, &pos, content.e, &one)) == 1) {
        long long x;
        if (k == cap) { cap *= 2; tk = realloc(tk, cap * sizeof *tk); vv = realloc(vv, cap * sizeof *vv); }
        size_t q = one.s;
        if (q < one.e && t[q] == '-') q++;
        int digits = q < one.e;
        for (size_t z = q; z < one.e; z++) digits &= t[z] >= '0' && t[z] <= '9';
        if (!digits || gj_i64(t, one, &x) != 0 || x < lo || x > 0xffffffffLL) { free(tk); free(vv); return -1; }
        tk[k] = one;
        vv[k++] = x;
    }
    if (r < 0) { free(tk); free(vv); return -1; }
    *tok = tk;
    *val = vv;
    *cnt = k;
    return 0;
}

int cmp_encounters_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    size_t nm = jv_len(ch);
    for (size_t i = 0; i < nm; i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "experimental") && strcmp(key, "families")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    jv fams = jv_get(ch, "families");
    uint32_t pick[8];
    size_t np = 0;
    if (jv_truthy(fams)) {
        if (!jv_is_list(fams)) return cmp_fail(err, err_sz, "bad_request");
        for (size_t i = 0; i < jv_len(fams); i++) {
            jv x = jv_at(fams, i);
            char b[24];
            if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0) return cmp_fail(err, err_sz, "bad_request");
            char *end;
            unsigned long long h = strtoull(b, &end, 16);
            if (!b[0] || *end) return cmp_fail(err, err_sz, "bad_request");
            int known = 0;
            for (size_t q = 0; q < 2; q++) known |= EN_FAMILIES[q] == (uint32_t)h && h <= 0xffffffffULL;
            if (!known) return cmp_failf(err, err_sz, "not_offered: %s", b);
            int dup = 0;
            for (size_t q = 0; q < np; q++) dup |= pick[q] == (uint32_t)h;
            if (!dup && np < 8) pick[np++] = (uint32_t)h;
        }
    } else if (fams.ok && jv_kind(fams) != JV_NULL && jv_kind(fams) != JV_ARR) {
        return cmp_fail(err, err_sz, "bad_request");
    }
    if (np && !jv_is_true(jv_get(ch, "experimental")))
        return cmp_fail(err, err_sz, "experimental_off: street encounter resets are experimental");
    if (!np) return 0;
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, EN_SEC, &t, &n, &idx, e2, sizeof e2) < 0) return cmp_fail(err, err_sz, "layout_changed");
    gj_span a, b, fc;
    if (gj_member(t, n, 0, "$0x7a47cb05", &a) != 0 || gj_member(t, n, a.s, "$0x749dffa7", &b) != 0 ||
        gj_member(t, n, b.s, "$0x4eaa5ba8", &fc) != 0 || t[fc.s] != '{')
        return cmp_fail(err, err_sz, "layout_changed");
    gj_span *tn = NULL, *te = NULL, *tv = NULL, *tc = NULL;
    long long *vn = NULL, *ve = NULL, *vv = NULL, *vc = NULL;
    size_t kn = 0, ke = 0, kv = 0, kc = 0;
    int rc = 0;
    if (en_ints(t, n, fc.s, "$0x126c38b0", 0, &tn, &vn, &kn) < 0 || en_ints(t, n, fc.s, "$0x3fe7456c", 0, &te, &ve, &ke) < 0 ||
        en_ints(t, n, fc.s, "$0x2db5fcdb", -0x80000000LL, &tv, &vv, &kv) < 0 ||
        en_ints(t, n, fc.s, "$0x3e37b632", -0x80000000LL, &tc, &vc, &kc) < 0 || !(kn == ke && ke == kv && kv == kc))
        rc = cmp_fail(err, err_sz, "layout_changed");
    gj_edits ed;
    gj_edits_init(&ed);
    size_t changed = 0;
    for (size_t i = 0; !rc && i < kn; i++) {
        int picked = 0;
        for (size_t q = 0; q < np; q++) picked |= (uint32_t)vn[i] == pick[q];
        if (!picked || ve[i] != 0xffffffffLL) continue;
        gj_edits_add(&ed, te[i].s, te[i].e, "0", 1);
        changed++;
    }
    if (!rc && changed) {
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        if (gj_edits_apply(&ed, t, n, &t2, &n2) < 0) rc = cmp_fail(err, err_sz, "verify_failed");
        if (!rc) rc = gjsav_replace(j, idx, t2, n2, err, err_sz);
        free(t2);
        if (!rc) cmp_log(log, "completion.encounters: Street encounter records reset: %zu", changed);
    }
    gj_edits_free(&ed);
    free(tn); free(te); free(tv); free(tc);
    free(vn); free(ve); free(vv); free(vc);
    return rc;
}

/* ================================================================ heistprep.py ({'towers': 2 | 3, 'intel': true})
 * ScriptHeist e9bcf3c7 / HeistUnlockEntrySaveData 13d56f77 [{HeistId, UnlockId}]: tower pairs {0,X},{bank,X} added
 * after the last tower record; Monty's intel {bank, fa0ce8b8} right after The Missing Link's {bank, d27a069b}. */
#define HP_SEC 0xe9bcf3c7u
#define HP_BANK 0xcab3254fu
#define HP_COMPLETE 0x4367d27fu
#define HP_MISSING 0xd27a069bu
#define HP_INTEL 0xfa0ce8b8u
static const uint32_t HP_TOWERS[3] = {0x57837023u, 0x69d514c6u, 0x7bac3874u};
typedef struct { uint32_t heist, unlock; gj_span row; int order; } hrec_t;   /* order 0: HeistId first, 1: UnlockId first */

static int hp_id(const uint8_t *t, size_t n, size_t s, uint32_t *out) {
    gj_span k, v, k2, v2;
    if (t[s] != '{' || gj_member_n(t, n, s, 0, &k, &v) != 0 || gj_member_n(t, n, s, 1, &k2, &v2) != 1) return -1;
    if (k.e - k.s != 5 || memcmp(t + k.s, "$data", 5) || v.e - v.s != 12 || memcmp(t + v.s, "\"0x", 3) || t[v.e - 1] != '"') return -1;
    uint32_t x = 0;
    for (size_t z = v.s + 3; z < v.e - 1; z++) {
        uint8_t c = t[z];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        x = x << 4 | (uint32_t)d;
    }
    *out = x;
    return 0;
}

static int hp_records(const uint8_t *t, size_t n, hrec_t **out, size_t *cnt, uint32_t *active, size_t *nact) {
    gj_span a, b, c, lst, act;
    *out = NULL;
    *cnt = *nact = 0;
    if (gj_member(t, n, 0, "$0x24d043f2", &a) != 0 || gj_member(t, n, a.s, "$0xe9bcf3c7", &b) != 0 ||
        gj_member(t, n, b.s, "$0x45a134ec", &c) != 0 || gj_member(t, n, c.s, "$0x13d56f77", &lst) != 0 || t[lst.s] != '[' ||
        gj_member(t, n, c.s, "$0xa68c48d1", &act) != 0 || t[act.s] != '[')
        return -1;
    size_t k = 0;
    gj_array_len(t, n, lst.s, &k);
    hrec_t *r = calloc(k + 1, sizeof *r);
    if (!r) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span el, k0, v0, k1, v1, k2, v2;
        if (gj_array_n(t, n, lst.s, i, &el) != 0 || t[el.s] != '{' || gj_member_n(t, n, el.s, 0, &k0, &v0) != 0 ||
            gj_member_n(t, n, el.s, 1, &k1, &v1) != 0 || gj_member_n(t, n, el.s, 2, &k2, &v2) != 1) { free(r); return -1; }
        int h0 = k0.e - k0.s == 11 && !memcmp(t + k0.s, "$0x6af8802a", 11), u0 = k0.e - k0.s == 11 && !memcmp(t + k0.s, "$0x7f8ac802", 11);
        int h1 = k1.e - k1.s == 11 && !memcmp(t + k1.s, "$0x6af8802a", 11), u1 = k1.e - k1.s == 11 && !memcmp(t + k1.s, "$0x7f8ac802", 11);
        if (!((h0 && u1) || (u0 && h1))) { free(r); return -1; }
        uint32_t x0, x1;
        if (hp_id(t, n, v0.s, &x0) < 0 || hp_id(t, n, v1.s, &x1) < 0) { free(r); return -1; }
        r[i].heist = h0 ? x0 : x1;
        r[i].unlock = h0 ? x1 : x0;
        r[i].order = h0 ? 0 : 1;
        r[i].row = el;
    }
    size_t ka = 0;
    gj_array_len(t, n, act.s, &ka);
    for (size_t i = 0; i < ka; i++) {
        gj_span el, k0, v0, k1, v1;
        uint32_t x;
        if (gj_array_n(t, n, act.s, i, &el) != 0 || t[el.s] != '{' || gj_member_n(t, n, el.s, 0, &k0, &v0) != 0 ||
            gj_member_n(t, n, el.s, 1, &k1, &v1) != 1 || k0.e - k0.s != 11 || memcmp(t + k0.s, "$0xe30a73b2", 11) ||
            hp_id(t, n, v0.s, &x) < 0) { free(r); return -1; }
        if (*nact < 8) active[(*nact)++] = x;
    }
    *out = r;
    *cnt = k;
    return 0;
}

static int hp_has(const hrec_t *r, size_t n, uint32_t h, uint32_t u) {
    for (size_t i = 0; i < n; i++) if (r[i].heist == h && r[i].unlock == u) return 1;
    return 0;
}
static int hp_active(const uint32_t *a, size_t n, uint32_t h) {
    for (size_t i = 0; i < n; i++) if (a[i] == h) return 1;
    return 0;
}
static int hp_ntowers(const hrec_t *r, size_t n) {
    int k = 0;
    for (int q = 0; q < 3; q++) k += hp_has(r, n, 0, HP_TOWERS[q]) && hp_has(r, n, HP_BANK, HP_TOWERS[q]);
    return k;
}
static void hp_rec(gj_buf *b, int order, uint32_t h, uint32_t u) {
    if (order == 0) gj_buf_printf(b, "{\"$0x6af8802a\":{\"$data\":\"0x%08x\"},\"$0x7f8ac802\":{\"$data\":\"0x%08x\"}}", h, u);
    else gj_buf_printf(b, "{\"$0x7f8ac802\":{\"$data\":\"0x%08x\"},\"$0x6af8802a\":{\"$data\":\"0x%08x\"}}", u, h);
}

/* one insertion into the section text; *t2 malloc'd */
static int hp_insert(const uint8_t *t, size_t n, size_t at, const gj_buf *ins, uint8_t **t2, size_t *n2) {
    gj_edits ed;
    gj_edits_init(&ed);
    gj_edits_add(&ed, at, at, ins->data, ins->len);
    int r = gj_edits_apply(&ed, t, n, t2, n2);
    gj_edits_free(&ed);
    return r;
}

int cmp_heistprep_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    size_t nm = jv_len(ch);
    for (size_t i = 0; i < nm; i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "towers") && strcmp(key, "intel")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    jv iv = jv_get(ch, "intel"), tv = jv_get(ch, "towers");
    if (iv.ok && jv_kind(iv) != JV_NULL && jv_kind(iv) != JV_BOOL) return cmp_fail(err, err_sz, "bad_request");
    long long want = -1;
    if (tv.ok && jv_kind(tv) != JV_NULL) {
        if (jv_kind(tv) == JV_BOOL || jv_ll(tv, &want) < 0 || jv_kind(tv) != JV_INT || want < 1 || want > 3)
            return cmp_fail(err, err_sz, "bad_request");
    }
    gjsav_begin_feature(j);
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, HP_SEC, &t, &n, &idx, e2, sizeof e2) < 0) return cmp_fail(err, err_sz, "layout_changed");
    uint8_t *cur = malloc(n + 1);
    if (!cur) return cmp_fail(err, err_sz, "out of memory");
    memcpy(cur, t, n);
    size_t cn = n;
    int rc = 0, changed = 0;
    hrec_t *r = NULL;
    size_t nr = 0, na = 0;
    uint32_t act[8];
    /* Monty's intel first (heistprep.apply: _add_intel, then _raise_towers) */
    if (jv_is_true(iv)) {
        if (hp_records(cur, cn, &r, &nr, act, &na) < 0) rc = cmp_fail(err, err_sz, "layout_changed");
        const char *why = NULL;
        if (!rc) {
            if (hp_has(r, nr, 0, HP_INTEL)) why = "out_of_step";
            else if (hp_has(r, nr, HP_BANK, HP_INTEL)) why = "has_intel";
            else if (hp_has(r, nr, HP_BANK, HP_COMPLETE)) why = "heist_done";
            else if (!hp_active(act, na, HP_BANK)) why = "not_active";
            else if (!hp_has(r, nr, HP_BANK, HP_MISSING)) why = "no_missing_link";
        }
        if (!rc && why && strcmp(why, "has_intel")) rc = cmp_failf(err, err_sz, "intel_not_now: %s", why);
        if (!rc && !why) {
            for (size_t i = 1; i < nr && !rc; i++) if (r[i].order != r[0].order) rc = cmp_fail(err, err_sz, "layout_changed");
            size_t at = 0;
            int hits = 0;
            for (size_t i = 0; i < nr; i++) if (r[i].heist == HP_BANK && r[i].unlock == HP_MISSING) { at = r[i].row.e; hits++; }
            if (!rc && hits != 1) rc = cmp_fail(err, err_sz, "layout_changed");
            if (!rc) {
                gj_buf b;
                gj_buf_init(&b);
                gj_buf_putc(&b, ',');
                hp_rec(&b, r[0].order, HP_BANK, HP_INTEL);
                uint8_t *t2;
                size_t n2;
                if (hp_insert(cur, cn, at, &b, &t2, &n2) < 0) rc = cmp_fail(err, err_sz, "verify_failed");
                else { free(cur); cur = t2; cn = n2; changed = 1; cmp_log(log, "completion.heistPrep: Monty's intel added"); }
                gj_buf_free(&b);
            }
        }
        free(r);
        r = NULL;
    }
    if (!rc && want > 0) {
        if (hp_records(cur, cn, &r, &nr, act, &na) < 0) rc = cmp_fail(err, err_sz, "layout_changed");
        int have = rc ? 0 : hp_ntowers(r, nr);
        if (!rc && want > have) {
            const char *why = NULL;
            int lone = 0;
            for (int q = 0; q < 3; q++) lone |= hp_has(r, nr, 0, HP_TOWERS[q]) != hp_has(r, nr, HP_BANK, HP_TOWERS[q]);
            if (lone) why = "out_of_step";
            else if (hp_has(r, nr, HP_BANK, HP_COMPLETE)) why = "heist_done";
            else if (!hp_active(act, na, HP_BANK)) why = "not_active";
            else if (have == 0) why = "no_towers";
            else if (have >= 3) why = "all_towers";
            if (why) rc = cmp_failf(err, err_sz, "towers_not_now: %s", why);
            for (size_t i = 1; i < nr && !rc; i++) if (r[i].order != r[0].order) rc = cmp_fail(err, err_sz, "layout_changed");
            if (!rc) {
                size_t last = 0;
                for (size_t i = 0; i < nr; i++)
                    for (int q = 0; q < 3; q++) if (r[i].unlock == HP_TOWERS[q]) last = i;
                gj_buf b;
                gj_buf_init(&b);
                int added = 0;
                for (int q = 0; q < 3 && have + added < want; q++) {
                    if (hp_has(r, nr, 0, HP_TOWERS[q]) && hp_has(r, nr, HP_BANK, HP_TOWERS[q])) continue;
                    gj_buf_putc(&b, ',');
                    hp_rec(&b, r[0].order, 0, HP_TOWERS[q]);
                    gj_buf_putc(&b, ',');
                    hp_rec(&b, r[0].order, HP_BANK, HP_TOWERS[q]);
                    added++;
                }
                uint8_t *t2;
                size_t n2;
                if (hp_insert(cur, cn, r[last].row.e, &b, &t2, &n2) < 0) rc = cmp_fail(err, err_sz, "verify_failed");
                else {
                    free(cur); cur = t2; cn = n2; changed = 1;
                    cmp_log(log, "completion.heistPrep: Cell towers rigged: %d -> %d", have, have + added);
                }
                gj_buf_free(&b);
            }
        }
        free(r);
    }
    if (!rc && changed) {
        hrec_t *r2;
        size_t n2r, n2a;
        uint32_t a2[8];
        if (hp_records(cur, cn, &r2, &n2r, a2, &n2a) < 0) rc = cmp_fail(err, err_sz, "verify_failed");
        else free(r2);
        if (!rc) rc = gjsav_replace(j, idx, cur, cn, err, err_sz);
    }
    free(cur);
    return rc;
}

typedef int (*part_fn)(gjsav_t *, jv, gj_buf *, char *, size_t);
static const struct { const char *key; part_fn fn; int counts; } STEPS[] = {
    {"compendium", cmp_compendium_apply, 1}, {"discovery", cmp_discovery_apply, 1},
    {"challenges", cmp_challenges_apply, 1}, {"cheats", NULL, 0}, {"awards", cmp_awards_apply, 0},
    {"gyms", cmp_gyms_apply, 1}, {"activities", cmp_activities_apply, 1}, {"robberies", cmp_robberies_apply, 1},
    {"fencing", cmp_fencing_apply, 1}, {"activities2", NULL, 1}, {"rangeRewards", NULL, 0}, {"hoops", cmp_hoops_apply, 1},
    {"vehicles", cmp_vehicles_apply, 1}, {"gangs", NULL, 1}, {"collectibles", NULL, 1}, {"tasks", cmp_tasks_apply, 1},
    {"sidemissions", NULL, 1}, {"missedEvents", NULL, 0}, {"storyFixes", NULL, 0}, {"hideoutWatches", NULL, 0},
    {"heistPrep", cmp_heistprep_apply, 0}, {"shopIntros", cmp_shopintros_apply, 0}, {"storyBlock", NULL, 0}, {"encounters", cmp_encounters_apply, 0},
};
#define N_STEPS (sizeof STEPS / sizeof STEPS[0])

int g6_completion_apply_ex(gjsav_t *j, const g6_completion_choice_t *c, int skip_stunts, gj_buf *log,
                           char *err, size_t err_sz) {
    return g6_completion_apply_cb(j, c, skip_stunts, NULL, NULL, log, err, err_sz);
}

int g6_completion_apply(gjsav_t *j, const g6_completion_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    return g6_completion_apply_cb(j, c, 1, NULL, NULL, log, err, err_sz);
}

int g6_completion_apply_cb(gjsav_t *j, const g6_completion_choice_t *c, int skip_stunts, g6_completion_cheats_fn cheats,
                           void *ctx, gj_buf *log, char *err, size_t err_sz) {
    (void)skip_stunts;
    const uint8_t *t = (const uint8_t *)c->json;
    gj_span all = {0, c->len};
    jv root = jv_root(t, c->len, all);
    /* refuse first, nothing written: a key savedit doesn't know, a part not ported yet */
    size_t nm = jv_len(root);
    for (size_t i = 0; i < nm; i++) {
        char key[40];
        jv val;
        if (jv_member_at(root, i, key, sizeof key, &val) < 0) return cmp_fail(err, err_sz, "bad_request");
        if (!jv_truthy(val)) continue;
        int known = 0;
        for (size_t s = 0; s < N_STEPS; s++) {
            if (strcmp(STEPS[s].key, key)) continue;
            known = 1;
            if (!STEPS[s].fn && strcmp(key, "cheats")) return cmp_failf(err, err_sz, "not_offered: Completion's %s is not ported yet", key);
        }
        if (!known && (!strcmp(key, "stunts") || !strcmp(key, "stuntDiscovery")))
            return cmp_failf(err, err_sz, "not_offered: Completion's %s is not ported yet", key);
    }
    int recompute = 0;
    for (size_t s = 0; s < N_STEPS; s++) {
        jv ch = jv_get(root, STEPS[s].key);
        int run_cheats = !strcmp(STEPS[s].key, "cheats") && cheats != NULL;
        if (!run_cheats && !jv_truthy(ch)) continue;
        if (run_cheats) {
            if (cheats(j, jv_truthy(ch) ? &ch : NULL, ctx, log, err, err_sz) < 0) return -1;
            continue;
        }
        if (!STEPS[s].fn) continue;                 /* cheats without a callback: nothing to run */
        if (STEPS[s].fn(j, ch, log, err, err_sz) < 0) return -1;
        recompute |= STEPS[s].counts;
    }
    if (recompute) {
        if (g6_checklist_recompute(j, log, err, err_sz) < 0) return -1;
    }
    return 0;
}

/* {"overall": the 100% figure, "<part>": what its read() says, ...}: what the Completion page shows. A part whose
 * read fails gets {"problem": code}. */
int g6_completion_inspect(const gjsav_t *jc, gj_buf *out, char *err, size_t err_sz) {
    gjsav_t *j = (gjsav_t *)jc;                       /* the readers take the save as the apply side does; read only */
    static const struct { const char *key; int (*fn)(gjsav_t *, gj_buf *, char *, size_t); } R[] = {
        {"compendium", cmp_read_compendium}, {"discovery", cmp_read_discovery}, {"challenges", cmp_read_challenges},
        {"gyms", cmp_read_gyms}, {"activities", cmp_read_activities}, {"tasks", cmp_read_tasks},
        {"robberies", cmp_read_robberies}, {"fencing", cmp_read_fencing}, {"hoops", cmp_read_hoops},
        {"vehicles", cmp_read_vehicles},
    };
    gj_buf_puts(out, "{\"overall\":");
    {
        csave s;
        cstats *st = NULL;
        char e2[160];
        if (cs_open(&s, j, e2, sizeof e2) == 0 && cst_open(&s, &st, e2, sizeof e2) == 0) {
            cval v = cst_value(st, CMP_TP, 0, CST_STORY);
            if (v.k == CV_NONE) gj_buf_puts(out, "null");
            else gj_buf_printf(out, "%.3f", cv_num(v));
            gj_buf_printf(out, ",\"overallNow\":%.3f", cmp_overall(st));
            cst_free(st);
        } else {
            gj_buf_puts(out, "null");
        }
        cs_close(&s);
    }
    for (size_t i = 0; i < sizeof R / sizeof R[0]; i++) {
        gj_buf_printf(out, ",\"%s\":", R[i].key);
        gj_buf part;
        gj_buf_init(&part);
        char e2[160] = {0};
        if (R[i].fn(j, &part, e2, sizeof e2) < 0) {
            gj_buf_puts(out, "{\"problem\":\"");
            gj_buf_esc(out, e2[0] ? e2 : "layout_changed");
            gj_buf_puts(out, "\"}");
        } else {
            gj_buf_put(out, part.data ? part.data : "null", part.data ? part.len : 4);
        }
        gj_buf_free(&part);
    }
    /* heistPrep: what the two writes are offered for (heistprep.read's towers / intel) */
    {
        const uint8_t *t;
        size_t n, idx;
        char e2[96];
        hrec_t *r = NULL;
        size_t nr = 0, na = 0;
        uint32_t act[8];
        if (g6_section(j, HP_SEC, &t, &n, &idx, e2, sizeof e2) == 0 && hp_records(t, n, &r, &nr, act, &na) == 0) {
            int towers = hp_ntowers(r, nr), lone = 0;
            for (int q = 0; q < 3; q++) lone |= hp_has(r, nr, 0, HP_TOWERS[q]) != hp_has(r, nr, HP_BANK, HP_TOWERS[q]);
            int done = hp_has(r, nr, HP_BANK, HP_COMPLETE), active = hp_active(act, na, HP_BANK);
            int can_raise = !lone && !done && active && towers > 0 && towers < 3;
            int have_intel = hp_has(r, nr, HP_BANK, HP_INTEL);
            int can_intel = !hp_has(r, nr, 0, HP_INTEL) && !have_intel && !done && active && hp_has(r, nr, HP_BANK, HP_MISSING);
            gj_buf_printf(out, ",\"heistPrep\":{\"towers\":%d,\"canRaise\":%s,\"intel\":%s,\"canAdd\":%s}", towers,
                          can_raise ? "true" : "false", have_intel ? "true" : "false", can_intel ? "true" : "false");
            free(r);
        }
    }
    gj_buf_puts(out, "}");
    (void)err; (void)err_sz;
    return 0;
}
