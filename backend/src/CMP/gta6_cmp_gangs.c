/* GTA VI Completion: gang operations (counter only, and the experimental 'Clear gang operations already found').
 *
 * Port of Save Garage gangs.py's apply, read's canClear rules and _clear_found (Copyright (C) 2026 NotHGM / Save Garage
 * contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt). A hideout held back only by a
 * luxury watch (issue #116, PALMER) needs the wardrobe, items and collectibles parts of the game logic; it is refused
 * with not_offered here instead of being cleared. */
#include "gta6_cmp.h"
#include "gta6_completion_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define J(s) g6_joaat(s)
#define SEC_STATS 0x0635cbd9u
#define SEC_ENT 0xdee848cau
#define SEC_DIS 0x940e954du
#define G_OF 39
#define ST CST_STORY

#define ST_TIP 0x04
#define ST_DISCOVERED 0x10
#define ST_HIT 0x80
#define ST_CLEARED 0x800
#define FS_CLEARED 0x80
#define FS_DISCOVERED 0x200
#define ST_CLEAR_SET 0x8ba
#define ST_TRANSIENT 0x400
#define ST_UNSEEN_CLEARED 0x200
#define FS_TRANSIENT 0xc00
#define B_SLOT_TAKEN 0x0e3a164eu
#define B_SLOT_ITEM 0x6112a557u

typedef struct { size_t a, z; char tok[24]; } gedit;

static int gedit_cmp(const void *x, const void *y) {
    const gedit *a = x, *b = y;
    return a->a < b->a ? 1 : a->a > b->a ? -1 : 0;
}

/* the edits applied from the end; NULL when there are none */
static int g_apply_edits(const uint8_t *t, size_t n, gedit *e, size_t ne, ctext *out) {
    if (ct_set(out, t, n) < 0) return -1;
    qsort(e, ne, sizeof *e, gedit_cmp);
    for (size_t i = 0; i < ne; i++) if (ct_splice(out, e[i].a, e[i].z, e[i].tok, strlen(e[i].tok)) < 0) return -1;
    return 0;
}

static int g_add(gedit **v, size_t *n, size_t *cap, gj_span s, const char *tok) {
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 32;
        gedit *p = realloc(*v, *cap * sizeof **v);
        if (!p) return -1;
        *v = p;
    }
    (*v)[*n].a = s.s;
    (*v)[*n].z = s.e;
    snprintf((*v)[*n].tok, sizeof (*v)[*n].tok, "%s", tok);
    (*n)++;
    return 0;
}

/* ---------------------------------------------------------------- Enterprises / Discovery records */
typedef struct {
    uint32_t id;
    long long status;
    int unlocked, robbed, recovery;       /* TasksUnlocked is True; the two timestamps are non-zero */
    int ntasks, nresolved;
} erec;

typedef struct { uint32_t name; long long flags; } frec;

static int tok_ll(const uint8_t *t, gj_span s, long long *v) { return sj_tok_ll(t, s, v); }

/* the Enterprises Data records; -1 layout_changed */
static int ent_records(const uint8_t *t, size_t n, erec **out, size_t *cnt) {
    char ks[16], kd[16];
    gj_span arr;
    *out = NULL;
    *cnt = 0;
    if (sj_walk(t, n, &arr, CMP_CODE, cmp_key(ks, SEC_ENT), cmp_key(kd, J("Data")), (const char *)NULL) < 0) return -1;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t, n, arr.s) < 0) return -1;
    size_t cap = 64;
    erec *v = malloc(cap * sizeof *v);
    char kid[16], kst[16], ktk[16], ktu[16], krb[16], krc[16], kres[16];
    cmp_key(kid, J("Id")); cmp_key(kst, J("Status")); cmp_key(ktk, J("Tasks")); cmp_key(ktu, J("TasksUnlocked"));
    cmp_key(krb, J("RobbedTimestamp")); cmp_key(krc, J("RecoveryTimestamp")); cmp_key(kres, J("IsResolved"));
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span a;
        long long x;
        erec rec;
        memset(&rec, 0, sizeof rec);
        if (sj_member(t, n, e.s, kid, &a) < 0 || tok_ll(t, a, &x) < 0) { free(v); return -1; }
        rec.id = (uint32_t)(x & 0xffffffffLL);
        if (sj_member(t, n, e.s, kst, &a) < 0 || tok_ll(t, a, &rec.status) < 0) { free(v); return -1; }
        if (sj_member(t, n, e.s, ktu, &a) == 0) rec.unlocked = sj_tok_eq(t, a, "true");
        if (sj_member(t, n, e.s, krb, &a) == 0 && tok_ll(t, a, &x) == 0) rec.robbed = x != 0;
        if (sj_member(t, n, e.s, krc, &a) == 0 && tok_ll(t, a, &x) == 0) rec.recovery = x != 0;
        if (sj_member(t, n, e.s, ktk, &a) == 0 && t[a.s] == '[') {
            sj_it ti;
            gj_span te;
            if (sj_arr(&ti, t, n, a.s) < 0) { free(v); return -1; }
            int rr;
            while ((rr = sj_arr_next(&ti, &te)) == 1) {
                gj_span rv;
                rec.ntasks++;
                if (sj_member(t, n, te.s, kres, &rv) == 0 && sj_tok_eq(t, rv, "true")) rec.nresolved++;
            }
            if (rr < 0) { free(v); return -1; }
        }
        if (*cnt == cap) { cap *= 2; v = realloc(v, cap * sizeof *v); }
        v[(*cnt)++] = rec;
    }
    if (r < 0) { free(v); return -1; }
    *out = v;
    return 0;
}

/* a Discovery Name: {"$data":"0x..."} or a plain int */
static int name_hash(const uint8_t *t, size_t n, gj_span v, uint32_t *h) {
    if (t[v.s] == '{') return sj_hexval(t, n, v.s, h);
    long long x;
    if (tok_ll(t, v, &x) < 0) return -1;
    *h = (uint32_t)(x & 0xffffffffLL);
    return 0;
}

static int flag_records(const uint8_t *t, size_t n, frec **out, size_t *cnt) {
    char ks[16], kf[16], kn[16], ksf[16];
    gj_span arr;
    *out = NULL;
    *cnt = 0;
    if (sj_walk(t, n, &arr, CMP_CODE, cmp_key(ks, SEC_DIS), cmp_key(kf, J("FlagState")), (const char *)NULL) < 0) return -1;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t, n, arr.s) < 0) return -1;
    size_t cap = 64;
    frec *v = malloc(cap * sizeof *v);
    cmp_key(kn, J("Name"));
    cmp_key(ksf, J("StateFlags"));
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span a, b;
        frec f;
        if (sj_member(t, n, e.s, kn, &a) < 0 || name_hash(t, n, a, &f.name) < 0 || sj_member(t, n, e.s, ksf, &b) < 0 ||
            tok_ll(t, b, &f.flags) < 0) { free(v); return -1; }
        if (*cnt == cap) { cap *= 2; v = realloc(v, cap * sizeof *v); }
        v[(*cnt)++] = f;
    }
    if (r < 0) { free(v); return -1; }
    *out = v;
    return 0;
}

/* ---------------------------------------------------------------- read: which locations the clear offers */
enum { W_OK, W_CLEARED, W_NOT_COUNTED, W_NO_RECORD, W_NOT_FOUND, W_OUT_OF_STEP, W_ITEMS_LEFT };
static const char *const WHY[] = {NULL, "cleared", "not_counted", "no_record", "not_found", "out_of_step", "items_left"};
typedef struct { int why, watch_left, cleared; } gstate;

static cval stat_or(const cstats *st, uint32_t b, uint32_t q, uint32_t o) { return cst_value(st, b, q, o); }
static long long stat_n(const cstats *st, uint32_t b, uint32_t q, uint32_t o) {
    cval v = cst_value(st, b, q, o);
    return v.k == CV_NONE ? 0 : v.i;
}

static const char *item_label(uint32_t h) {
    for (int i = 0; i < CMP_G_ITEMS_N; i++) if (CMP_G_ITEMS[i].hash == h) return CMP_G_ITEMS[i].name;
    return NULL;
}
static int is_watch_label(const char *l) {
    return l && (!strcmp(l, "Crowex Watch") || !strcmp(l, "Blanc & Giroux Watch") || !strcmp(l, "Novak Watch"));
}

/* -1 layout_changed */
static int gangs_read(const uint8_t *et, size_t en, const uint8_t *dt, size_t dn, const cstats *st, gstate *out) {
    erec *er = NULL;
    frec *fr = NULL;
    size_t ne = 0, nf = 0;
    if (ent_records(et, en, &er, &ne) < 0 || flag_records(dt, dn, &fr, &nf) < 0) { free(er); free(fr); return -1; }
    for (int i = 0; i < CMP_GLOCS_N; i++) {
        const cmp_gloc_t *L = &CMP_GLOCS[i];
        uint32_t o = L->owner;
        cval disc = stat_or(st, J("ganglocationdiscovered"), 0, o), clr = stat_or(st, J("ganglocationcleared"), 0, o);
        if (disc.k == CV_NONE || clr.k == CV_NONE) { free(er); free(fr); return -1; }
        long long hits = stat_n(st, J("successfulhits"), 0, o);
        int discovered = cv_truthy(disc), cleared = cv_truthy(clr);
        int item_left = 0, watch_left = 0;
        for (int q = 0; q < 4; q++) {
            cval taken = stat_or(st, B_SLOT_TAKEN, CMP_G_SLOTS[q], o), item = stat_or(st, B_SLOT_ITEM, CMP_G_SLOTS[q], o);
            int it = item.k != CV_NONE && cv_truthy(item), tk = taken.k != CV_NONE && cv_truthy(taken);
            if (it && !tk) {
                item_left = 1;
                if (is_watch_label(item_label((uint32_t)(item.i & 0xffffffffLL)))) watch_left = 1;
            }
        }
        const erec *e = NULL;
        for (size_t k = 0; k < ne; k++) if (er[k].id == o) e = &er[k];       /* a dict: the last record of an Id */
        const frec *f = NULL;
        for (size_t k = 0; k < nf; k++) if (fr[k].name == o) f = &fr[k];
        int sync;
        if (!e) sync = !(discovered || cleared || hits);
        else {
            int rd = (e->status & ST_DISCOVERED) != 0, rh = (e->status & ST_HIT) != 0, rc = (e->status & ST_CLEARED) != 0;
            int recovering = e->robbed && e->recovery;
            sync = rd == discovered && rc == cleared &&
                   (rh == (hits != 0) || (rh && rc && cleared) || (hits && !rh && !rc && !cleared && recovering));
        }
        if (f) sync = sync && ((f->flags & FS_DISCOVERED) != 0) == discovered && ((f->flags & FS_CLEARED) != 0) == cleared;
        int why;
        if (cleared) why = W_CLEARED;
        else if (!L->counted) why = W_NOT_COUNTED;
        else if (!e) why = W_NO_RECORD;
        else if (!(discovered && (e->status & ST_DISCOVERED) && e->unlocked && f && (f->flags & FS_DISCOVERED))) why = W_NOT_FOUND;
        else if (!sync) why = W_OUT_OF_STEP;
        else if (item_left) why = W_ITEMS_LEFT;
        else why = W_OK;
        out[i].why = why;
        out[i].watch_left = watch_left;
        out[i].cleared = cleared;
    }
    free(er);
    free(fr);
    return 0;
}

static void hex8(char *b, uint32_t h) { snprintf(b, 16, "%08x", h); }

/* ---------------------------------------------------------------- the clear */
static int clear_found(gjsav_t *j, jv want, gj_buf *log, int *did, char *err, size_t err_sz) {
    *did = 0;
    csave s;
    cstats *st = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *et, *dt;
    size_t en, dn;
    gstate gs[64];
    int rc = -1;
    if (cs_text(&s, SEC_ENT, &et, &en, err, err_sz) < 0 || cs_text(&s, SEC_DIS, &dt, &dn, err, err_sz) < 0) goto out;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    if (gangs_read(et, en, dt, dn, st, gs) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    /* the picks */
    char picked[64] = {0};
    int npick = 0;
    if (jv_kind(want) == JV_STR && jv_str_eq(want, "all")) {
        for (int i = 0; i < CMP_GLOCS_N; i++) {
            if (gs[i].why == W_ITEMS_LEFT && gs[i].watch_left) { cmp_fail(err, err_sz, "not_offered: clearing a hideout held back by a luxury watch is not ported yet"); goto out; }
            if (gs[i].why == W_OK) { picked[i] = 1; npick++; }
        }
    } else {
        if (jv_kind(want) != JV_ARR) { cmp_fail(err, err_sz, "bad_request"); goto out; }
        for (size_t k = 0; k < jv_len(want); k++) {
            jv x = jv_at(want, k);
            if (jv_kind(x) != JV_STR) { cmp_fail(err, err_sz, "bad_request"); goto out; }
        }
        for (size_t k = 0; k < jv_len(want); k++) {
            char b[40];
            jv x = jv_at(want, k);
            if (jv_str(x, b, sizeof b) < 0) { cmp_fail(err, err_sz, "gang_not_offered"); goto out; }
            for (char *p = b; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
            const char *id = !strncmp(b, "0x", 2) ? b + 2 : b;
            int at = -1;
            for (int i = 0; i < CMP_GLOCS_N; i++) {
                char h[16];
                hex8(h, CMP_GLOCS[i].owner);
                if (!strcmp(h, id)) at = i;
            }
            if (at >= 0 && gs[at].why == W_OK) { if (!picked[at]) { picked[at] = 1; npick++; } continue; }
            if (at >= 0 && gs[at].cleared) continue;                         /* cleared meanwhile: nothing to do */
            if (at >= 0 && gs[at].why == W_ITEMS_LEFT && gs[at].watch_left) {
                cmp_fail(err, err_sz, "not_offered: clearing a hideout held back by a luxury watch is not ported yet");
                goto out;
            }
            cmp_failf(err, err_sz, "gang_not_offered: %s", at >= 0 ? WHY[gs[at].why] : id);
            goto out;
        }
    }
    if (!npick) { rc = 0; goto out; }
    /* Enterprises: Status | 0x8ba without 0x400 (tip bit kept), every Task resolved with Progress 1 */
    gedit *ed = NULL;
    size_t nd = 0, cd = 0;
    char ks[16], kd[16], kid[16], kst[16], ktk[16], kres[16], kprog[16];
    cmp_key(kid, J("Id")); cmp_key(kst, J("Status")); cmp_key(ktk, J("Tasks")); cmp_key(kres, J("IsResolved")); cmp_key(kprog, J("Progress"));
    gj_span arr;
    if (sj_walk(et, en, &arr, CMP_CODE, cmp_key(ks, SEC_ENT), cmp_key(kd, J("Data")), (const char *)NULL) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    sj_it it;
    gj_span e;
    sj_arr(&it, et, en, arr.s);
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span a, sp;
        long long x, status;
        sj_member(et, en, e.s, kid, &a);
        tok_ll(et, a, &x);
        uint32_t o = (uint32_t)(x & 0xffffffffLL);
        int at = -1;
        for (int i = 0; i < CMP_GLOCS_N; i++) if (picked[i] && CMP_GLOCS[i].owner == o) at = i;
        if (at < 0) continue;
        sj_member(et, en, e.s, kst, &sp);
        tok_ll(et, sp, &status);
        long long ns = (status & ~(long long)(ST_TRANSIENT | ST_UNSEEN_CLEARED)) | ST_CLEAR_SET;
        if (ns != status) { char b[24]; snprintf(b, sizeof b, "%lld", ns); g_add(&ed, &nd, &cd, sp, b); }
        if (sj_member(et, en, e.s, ktk, &a) == 0 && et[a.s] == '[') {
            sj_it ti;
            gj_span te;
            sj_arr(&ti, et, en, a.s);
            while (sj_arr_next(&ti, &te) == 1) {
                gj_span rv, pv;
                if (sj_member(et, en, te.s, kres, &rv) == 0 && !sj_tok_eq(et, rv, "true")) g_add(&ed, &nd, &cd, rv, "true");
                if (sj_member(et, en, te.s, kprog, &pv) < 0) { free(ed); cmp_fail(err, err_sz, "layout_changed"); goto out; }
                long long pg;
                if (tok_ll(et, pv, &pg) == 0 && pg < 1) g_add(&ed, &nd, &cd, pv, "1");
            }
        }
    }
    ctext ent_new = {0};
    int ent_changed = nd > 0;
    if (ent_changed) g_apply_edits(et, en, ed, nd, &ent_new);
    free(ed);
    ed = NULL;
    nd = cd = 0;
    /* Discovery: the location's map flags | 0x80, without 0x400 / 0x800 */
    char kfs[16], kn[16], ksf[16];
    gj_span farr;
    if (sj_walk(dt, dn, &farr, CMP_CODE, cmp_key(ks, SEC_DIS), cmp_key(kfs, J("FlagState")), (const char *)NULL) < 0) { ct_free(&ent_new); cmp_fail(err, err_sz, "layout_changed"); goto out; }
    cmp_key(kn, J("Name"));
    cmp_key(ksf, J("StateFlags"));
    sj_arr(&it, dt, dn, farr.s);
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span a, b;
        uint32_t h;
        long long fv;
        if (sj_member(dt, dn, e.s, kn, &a) < 0 || name_hash(dt, dn, a, &h) < 0) continue;
        int at = -1;
        for (int i = 0; i < CMP_GLOCS_N; i++) if (picked[i] && CMP_GLOCS[i].owner == h) at = i;
        if (at < 0) continue;
        sj_member(dt, dn, e.s, ksf, &b);
        tok_ll(dt, b, &fv);
        long long nf = (fv & ~(long long)FS_TRANSIENT) | FS_CLEARED;
        if (nf != fv) { char bb[24]; snprintf(bb, sizeof bb, "%lld", nf); g_add(&ed, &nd, &cd, b, bb); }
    }
    ctext dis_new = {0};
    int dis_changed = nd > 0;
    if (dis_changed) g_apply_edits(dt, dn, ed, nd, &dis_new);
    free(ed);
    /* Stats: cleared, one successful hit; the per-gang and allgangs counters raised to the recount, never lowered */
    uint32_t ALLG = J("allgangs");
    for (int i = 0; i < CMP_GLOCS_N; i++) {
        if (!picked[i]) continue;
        uint32_t o = CMP_GLOCS[i].owner;
        if (!cst_set(st, J("ganglocationcleared"), 0, o, cv_bool(1))) { cmp_fail(err, err_sz, "layout_changed"); ct_free(&ent_new); ct_free(&dis_new); goto out; }
        if (stat_n(st, J("successfulhits"), 0, o) < 1) cst_set(st, J("successfulhits"), 0, o, cv_int(1));
    }
    static const char *const BASES[5] = {"ganglocationsdiscovered", "ganglocationscleared", "successfulhits", "uniquehits", "uniqueitemsfound"};
    long long sums[CMP_GANGS_N][5];
    memset(sums, 0, sizeof sums);
    for (int i = 0; i < CMP_GLOCS_N; i++) {
        int g = CMP_GLOCS[i].gang;
        if (g < 0) continue;
        uint32_t o = CMP_GLOCS[i].owner;
        long long hits = stat_n(st, J("successfulhits"), 0, o);
        sums[g][0] += cv_truthy(cst_value_or(st, J("ganglocationdiscovered"), 0, o, cv_bool(0)));
        sums[g][1] += cv_truthy(cst_value_or(st, J("ganglocationcleared"), 0, o, cv_bool(0)));
        sums[g][2] += hits;
        sums[g][3] += hits != 0;
        sums[g][4] += stat_n(st, J("uniqueitemsfound"), 0, o);
    }
    long long total[5] = {0};
    for (int g = 0; g < CMP_GANGS_N; g++)
        for (int b = 0; b < 5; b++) {
            total[b] += sums[g][b];
            cval cur = cst_value(st, J(BASES[b]), CMP_GANGS[g].qual, ST);
            if (cur.k != CV_NONE && cur.i < sums[g][b]) cst_set(st, J(BASES[b]), CMP_GANGS[g].qual, ST, cv_int(sums[g][b]));
        }
    for (int b = 0; b < 5; b++) {
        cval cur = cst_value(st, J(BASES[b]), ALLG, ST);
        if (cur.k != CV_NONE && cur.i < total[b]) cst_set(st, J(BASES[b]), ALLG, ST, cv_int(total[b]));
    }
    cst_set(st, CMP_TP, ALLG, ST, cv_float(cmp_pct32(stat_n(st, J("ganglocationscleared"), ALLG, ST), G_OF)));
    if (cmp_refresh_overall(st)) { cmp_fail(err, err_sz, "layout_changed"); ct_free(&ent_new); ct_free(&dis_new); goto out; }
    uint8_t *so = NULL;
    size_t sn = 0;
    int ar = cst_apply(st, &so, &sn, err, err_sz);
    if (ar < 0) { ct_free(&ent_new); ct_free(&dis_new); goto out; }
    if (ent_changed) cs_set(&s, SEC_ENT, ent_new.p, ent_new.n, err, err_sz);
    if (dis_changed) cs_set(&s, SEC_DIS, dis_new.p, dis_new.n, err, err_sz);
    if (ar > 0) { cs_set(&s, SEC_STATS, so, sn, err, err_sz); free(so); }
    ct_free(&ent_new);
    ct_free(&dis_new);
    if (cs_build(&s, err, err_sz) < 0) goto out;
    cmp_log(log, "completion.gangs: %d operation(s) cleared", npick);
    *did = 1;
    rc = 0;
out:
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_gangs_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < jv_len(ch); i++) {
        char key[40];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "counter_only") && strcmp(key, "clear_found") && strcmp(key, "experimental")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    jv cf = jv_get(ch, "clear_found");
    if (cf.ok && jv_kind(cf) != JV_NULL) {
        if (!jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "gang_experimental_off: clearing gang operations is experimental");
        int did;
        if (clear_found(j, cf, log, &did, err, err_sz) < 0) return -1;
        if (!jv_is_true(jv_get(ch, "counter_only"))) return 0;
    }
    if (!jv_is_true(jv_get(ch, "counter_only"))) return cmp_fail(err, err_sz, "counter_only_required");
    csave s;
    cstats *st = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    int rc = -1;
    if (cst_open(&s, &st, err, err_sz) < 0) { cs_close(&s); return -1; }
    uint32_t ALLG = J("allgangs");
    cval cur = cst_value(st, J("ganglocationscleared"), ALLG, ST);
    if (cur.k == CV_NONE || cst_value(st, CMP_TP, ALLG, ST).k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (cur.i < G_OF) cst_set(st, J("ganglocationscleared"), ALLG, ST, cv_int(G_OF));
    cst_set(st, CMP_TP, ALLG, ST, cv_float(cmp_pct32(G_OF, G_OF)));
    if (cmp_refresh_overall(st)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) {
            int w = cs_set(&s, SEC_STATS, o, on, err, err_sz);
            free(o);
            if (w < 0 || cs_build(&s, err, err_sz) < 0) goto out;
            cmp_log(log, "completion.gangs: counter only, no location was cleared");
        }
    }
    rc = 0;
out:
    cst_free(st);
    cs_close(&s);
    return rc;
}
