/* Garage: the vehicle compendium and the 100% figure after an add (every owned model is discovered in game-written
 * saves). Port of Save Garage vehicles_compendium.apply ({'count': 'all', 'models': [...]}), compendium._append,
 * checklist.refresh_overall / checklist.apply and activities2.mirror_trackers with challenges._records/_scores
 * (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE;
 * see GTA6-NOTICE.txt). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

#define FOR_100 200

static double f32(double x) { return (double)(float)x; }

static double pct32(long long count, long long total) {
    if (!total) return 0.0;
    long long c = count < total ? count : total;
    return f32(f32((double)c / (double)total) * 100.0);
}

static uint32_t K(const char *s) { return g6_joaat(s); }

/* checklist.refresh_overall: the overall figure from the cached line percentages, float32, in screen order */
static int refresh_overall(gg_stats_t *st, int *had) {
    uint32_t TP = K("totalprogressmade"), S = K("story000");
    double dv;
    long long iv;
    int ty;
    *had = gg_stats_get(st, TP, 0, S, &dv, &iv, &ty) == 1;
    if (!*had) return 0;
    double acc = 0.0;
    for (size_t i = 0; i < gg_n_lines(); i++) {
        uint32_t q;
        int w;
        gg_line(i, &q, &w);
        double p = 0.0;
        if (gg_stats_get(st, TP, q, S, &dv, &iv, &ty) == 1) p = ty == 2 ? dv : (double)iv;
        acc = f32(acc + f32(f32(w / 100.0) * f32(p)));
    }
    gg_stats_set_float(st, TP, 0, S, acc);
    return 0;
}

static int write_stats(gjsav_t *j, gg_stats_t *st, int *changed, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n, idx;
    uint8_t *o;
    size_t on;
    *changed = 0;
    if (g6_section(j, GG_SEC_STATS, &t, &n, &idx, err, err_sz) < 0) return -1;
    int w = gg_stats_write(st, &o, &on, err, err_sz);
    if (w < 0) return -1;
    if (!w) return 0;
    int r = gjsav_replace(j, idx, o, on, err, err_sz);
    free(o);
    *changed = 1;
    return r;
}

/* {"$data":"0x...."} -> value */
static int hexval(const uint8_t *t, size_t n, gj_span obj, uint32_t *out) {
    gj_span d;
    char b[24];
    if (t[obj.s] != '{' || gj_member(t, n, obj.s, "$data", &d) != 0 || gj_tok_str(t, d, b, sizeof b) < 0) return -1;
    *out = (uint32_t)strtoul(b, NULL, 16);
    return 0;
}

typedef struct { uint32_t base, item, scope; long long old, new_; } moved_t;

static void scores(const uint8_t *t, size_t n, gj_span ps, const moved_t *mv, size_t nmv, gj_edits *ed) {
    char ks[16], kscore[16], ksrc[16], kb[16], ki[16], ksc[16];
    snprintf(ks, sizeof ks, "$0x%08x", K("saveParams"));
    snprintf(kscore, sizeof kscore, "$0x%08x", K("score"));
    snprintf(ksrc, sizeof ksrc, "$0x%08x", K("sourceId"));
    snprintf(kb, sizeof kb, "$0x%08x", K("BaseId"));
    snprintf(ki, sizeof ki, "$0x%08x", K("ItemId"));
    snprintf(ksc, sizeof ksc, "$0x%08x", K("Scope"));
    if (t[ps.s] != '{') return;
    gj_span sub, sc, src;
    if (gj_member(t, n, ps.s, ks, &sub) == 0 && t[sub.s] == '[') {
        size_t cnt = 0;
        gj_array_len(t, n, sub.s, &cnt);
        for (size_t i = 0; i < cnt; i++) {
            gj_span el;
            gj_array_n(t, n, sub.s, i, &el);
            scores(t, n, el, mv, nmv, ed);
        }
    }
    if (gj_member(t, n, ps.s, kscore, &sc) == 0 && gj_member(t, n, ps.s, ksrc, &src) == 0 && t[src.s] == '{') {
        gj_span b, it, scp;
        uint32_t vb, vi, vs;
        if (gj_member(t, n, src.s, kb, &b) != 0) return;
        if (gj_member(t, n, src.s, ki, &it) != 0 || gj_member(t, n, src.s, ksc, &scp) != 0) return;
        if (hexval(t, n, b, &vb) < 0 || hexval(t, n, it, &vi) < 0 || hexval(t, n, scp, &vs) < 0) return;
        for (size_t m = 0; m < nmv; m++) {
            if (mv[m].base != vb || mv[m].item != vi || mv[m].scope != vs) continue;
            size_t s = sc.s;
            if (t[s] == '-') s++;
            int digits = s < sc.e;
            for (size_t q = s; q < sc.e; q++) digits &= t[q] >= '0' && t[q] <= '9';
            if (!digits) continue;
            char ob[32];
            snprintf(ob, sizeof ob, "%lld", mv[m].old);
            if (sc.e - sc.s != strlen(ob) || memcmp(t + sc.s, ob, strlen(ob))) continue;
            char nb[32];
            snprintf(nb, sizeof nb, "%lld", mv[m].new_);
            gj_edits_add(ed, sc.s, sc.e, nb, strlen(nb));
        }
    }
}

/* activities2.mirror_trackers over challenges._records */
static int mirror_trackers(gjsav_t *j, const moved_t *mv, size_t nmv, char *err, size_t err_sz) {
    if (!nmv) return 0;
    const uint8_t *t;
    size_t n, idx;
    if (g6_section(j, GG_SEC_CHALLENGES, &t, &n, &idx, err, err_sz) < 0) return gg_fail(err, err_sz, "layout_changed");
    gj_span pl, sets;
    char ksets[16], klist[16], kparam[16], kdone[16];
    snprintf(ksets, sizeof ksets, "$0x%08x", K("savedChallengeSets"));
    snprintf(klist, sizeof klist, "$0x%08x", K("savedChallenges"));
    snprintf(kparam, sizeof kparam, "$0x%08x", K("pSaveParam"));
    snprintf(kdone, sizeof kdone, "$0x%08x", K("isComplete"));
    if (g6_payload_span(t, n, GG_SEC_CHALLENGES, &pl) < 0 || gj_member(t, n, pl.s, ksets, &sets) != 0 || t[sets.s] != '[')
        return gg_fail(err, err_sz, "layout_changed");
    gj_edits ed;
    gj_edits_init(&ed);
    size_t ns = 0;
    gj_array_len(t, n, sets.s, &ns);
    for (size_t i = 0; i < ns; i++) {
        gj_span set, lst;
        gj_array_n(t, n, sets.s, i, &set);
        if (gj_member(t, n, set.s, klist, &lst) != 0 || t[lst.s] != '[') { gj_edits_free(&ed); return gg_fail(err, err_sz, "layout_changed"); }
        size_t nr = 0;
        gj_array_len(t, n, lst.s, &nr);
        for (size_t r = 0; r < nr; r++) {
            gj_span rec, done, param;
            gj_array_n(t, n, lst.s, r, &rec);
            if (gj_member(t, n, rec.s, kdone, &done) != 0 || gj_member(t, n, rec.s, kparam, &param) != 0) {
                gj_edits_free(&ed);
                return gg_fail(err, err_sz, "layout_changed");
            }
            if (gj_tok_raw_eq(t, done, "true")) continue;
            if (!gj_tok_raw_eq(t, done, "false")) { gj_edits_free(&ed); return gg_fail(err, err_sz, "layout_changed"); }
            scores(t, n, param, mv, nmv, &ed);
        }
    }
    int rc = 0;
    if (ed.n) {
        uint8_t *o;
        size_t on;
        rc = gj_edits_apply(&ed, t, n, &o, &on) < 0 ? gg_fail(err, err_sz, "verify_failed")
                                                     : gjsav_replace(j, idx, o, on, err, err_sz);
        if (rc == 0) free(o);
    }
    gj_edits_free(&ed);
    return rc;
}

/* compendium._append(t, T_VEHICLES, keys, 1) */
static int append_vehicles(gjsav_t *j, const uint32_t *keys, size_t nk, char *err, size_t err_sz) {
    const uint8_t *t;
    size_t n, idx;
    if (g6_section(j, GG_SEC_COMPENDIUM, &t, &n, &idx, err, err_sz) < 0) return gg_fail(err, err_sz, "layout_changed");
    char klist[16], ktype[16], knames[16], kflags[16];
    snprintf(klist, sizeof klist, "$0x%08x", K("DiscoverableMemoryData"));
    snprintf(ktype, sizeof ktype, "$0x%08x", K("DiscoverableType"));
    snprintf(knames, sizeof knames, "$0x%08x", K("NameHashes"));
    snprintf(kflags, sizeof kflags, "$0x%08x", K("Flags"));
    gj_span pl, lst;
    if (g6_payload_span(t, n, GG_SEC_COMPENDIUM, &pl) < 0 || gj_member(t, n, pl.s, klist, &lst) != 0 || t[lst.s] != '[')
        return gg_fail(err, err_sz, "layout_changed");
    size_t ne = 0;
    gj_array_len(t, n, lst.s, &ne);
    for (size_t i = 0; i < ne; i++) {
        gj_span e, ty, nm, fl;
        long long tv;
        gj_array_n(t, n, lst.s, i, &e);
        if (gj_member(t, n, e.s, ktype, &ty) != 0 || gj_i64(t, ty, &tv) < 0) return gg_fail(err, err_sz, "layout_changed");
        if (tv != 3) continue;
        if (gj_member(t, n, e.s, knames, &nm) != 0 || gj_member(t, n, e.s, kflags, &fl) != 0 || nm.s >= fl.s)
            return gg_fail(err, err_sz, "layout_changed");
        gj_edits ed;
        gj_edits_init(&ed);
        gj_span *objs[2] = {&fl, &nm};
        for (int o = 0; o < 2; o++) {
            gj_span ob = *objs[o], d;
            gj_buf b;
            gj_buf_init(&b);
            int has = t[ob.s] == '{' && gj_member(t, n, ob.s, "$data", &d) == 0 && t[d.s] == '[';
            int empty = has ? d.e - d.s <= 2 : 1;
            if (!has) gj_buf_puts(&b, ",\"$data\":[");
            for (size_t k = 0; k < nk; k++) {
                if (k || (has && !empty)) gj_buf_putc(&b, ',');
                if (o == 0) gj_buf_puts(&b, "1");
                else gj_buf_printf(&b, "%u", keys[k]);
            }
            if (!has) gj_buf_putc(&b, ']');
            size_t at = has ? d.e - 1 : ob.e - 1;
            gj_edits_add(&ed, at, at, b.data, b.len);
            gj_buf_free(&b);
        }
        uint8_t *out;
        size_t on;
        int r = gj_edits_apply(&ed, t, n, &out, &on);
        gj_edits_free(&ed);
        if (r < 0) return gg_fail(err, err_sz, "verify_failed");
        r = gjsav_replace(j, idx, out, on, err, err_sz);
        free(out);
        return r;
    }
    return gg_fail(err, err_sz, "layout_changed");
}

static int listed(const gjsav_t *j0, uint32_t key, int *is) {
    gjsav_t *j = (gjsav_t *)j0;
    const uint8_t *t;
    size_t n, idx;
    char e[64];
    *is = 0;
    if (g6_section(j, GG_SEC_COMPENDIUM, &t, &n, &idx, e, sizeof e) < 0) return -1;
    char klist[16], ktype[16], knames[16];
    snprintf(klist, sizeof klist, "$0x%08x", K("DiscoverableMemoryData"));
    snprintf(ktype, sizeof ktype, "$0x%08x", K("DiscoverableType"));
    snprintf(knames, sizeof knames, "$0x%08x", K("NameHashes"));
    gj_span pl, lst;
    if (g6_payload_span(t, n, GG_SEC_COMPENDIUM, &pl) < 0 || gj_member(t, n, pl.s, klist, &lst) != 0) return -1;
    size_t ne = 0;
    gj_array_len(t, n, lst.s, &ne);
    for (size_t i = 0; i < ne; i++) {
        gj_span el, ty, nm, d;
        long long tv;
        gj_array_n(t, n, lst.s, i, &el);
        if (gj_member(t, n, el.s, ktype, &ty) != 0 || gj_i64(t, ty, &tv) < 0 || tv != 3) continue;
        if (gj_member(t, n, el.s, knames, &nm) != 0 || t[nm.s] != '{' || gj_member(t, n, nm.s, "$data", &d) != 0) continue;
        gj_span inner = {d.s + 1, d.e - 1};
        long long *vals = NULL;
        size_t nv = 0;
        if (gg_ints(t, n, inner, &vals, &nv) < 0) return -1;
        for (size_t q = 0; q < nv; q++) if ((uint32_t)vals[q] == key) *is = 1;
        free(vals);
    }
    return 0;
}

int gg_compendium_after_add(gjsav_t *j, const uint32_t *models, size_t n, gj_buf *log, char *err, size_t err_sz) {
    /* the models (in vehicles_compendium.ORDER) the compendium lacks */
    const g6g_model_t *add[128];
    size_t na = 0;
    for (int order = 0; order < 4096 && na < 128; order++) {
        const g6g_model_t *hit = NULL;
        for (int i = 0; i < gg_n_models && !hit; i++) if (gg_models[i].corder == order) hit = &gg_models[i];
        if (!hit) {
            int any = 0;
            for (int i = 0; i < gg_n_models; i++) any |= gg_models[i].corder > order;
            if (!any) break;
            continue;
        }
        int asked = 0;
        for (size_t q = 0; q < n; q++) asked |= models[q] == hit->hash;
        if (!asked) continue;
        int is;
        if (listed(j, hit->ckey, &is) < 0) return gg_fail(err, err_sz, "layout_changed");
        if (!is) add[na++] = hit;
    }
    if (!na) return 0;
    uint32_t keys[128];
    for (size_t i = 0; i < na; i++) keys[i] = add[i]->ckey;
    const uint8_t *st_t;
    size_t st_n, st_idx;
    if (g6_section(j, GG_SEC_STATS, &st_t, &st_n, &st_idx, err, err_sz) < 0) return -1;
    gg_stats_t *st = gg_stats_open(st_t, st_n, err, err_sz);
    if (!st) return -1;
    uint32_t STUDIED = K("studied"), S = K("story000"), CV = K("vehicles"), CB = 0x2b12592fu;
    double dv;
    long long base, iv;
    int ty;
    if (gg_stats_get(st, STUDIED, CB, S, &dv, &base, &ty) != 1) { gg_stats_close(st); return gg_fail(err, err_sz, "layout_changed"); }
    if (append_vehicles(j, keys, na, err, err_sz) < 0) { gg_stats_close(st); return -1; }
    /* per page, in order of first appearance */
    uint32_t pq[32];
    int pk[32], pc[32];
    size_t np = 0;
    for (size_t i = 0; i < na; i++) {
        size_t q = 0;
        while (q < np && pq[q] != add[i]->cq) q++;
        if (q == np) { pq[np] = add[i]->cq; pk[np] = 0; np++; }
        pk[q]++;
    }
    long long total = 0;
    for (size_t q = 0; q < np; q++) {
        if (gg_stats_get(st, STUDIED, pq[q], S, &dv, &iv, &ty) != 1) { gg_stats_close(st); return gg_fail(err, err_sz, "layout_changed"); }
        int cap = -1;
        for (size_t i = 0; i < na; i++) if (add[i]->cq == pq[q]) cap = add[i]->ccap;
        long long lim = cap >= 0 ? cap : iv + pk[q];
        long long k = lim - iv < pk[q] ? lim - iv : pk[q];
        pc[q] = (int)(k > 0 ? k : 0);
        total += pc[q];
    }
    moved_t mv[40];
    size_t nmv = 0;
    struct { uint32_t q; long long k; } bumps[34];
    size_t nb = 0;
    bumps[nb].q = CV; bumps[nb++].k = total;
    bumps[nb].q = CB; bumps[nb++].k = total;
    for (size_t q = 0; q < np; q++) { bumps[nb].q = pq[q]; bumps[nb++].k = pc[q]; }
    for (size_t i = 0; i < nb; i++) {
        if (gg_stats_get(st, STUDIED, bumps[i].q, S, &dv, &iv, &ty) != 1) { gg_stats_close(st); return gg_fail(err, err_sz, "layout_changed"); }
        if (bumps[i].k) {
            gg_stats_set_int(st, STUDIED, bumps[i].q, S, iv + bumps[i].k);
            int found = 0;
            for (size_t m = 0; m < nmv; m++)
                if (mv[m].item == bumps[i].q) { mv[m].old = iv; mv[m].new_ = iv + bumps[i].k; found = 1; }
            if (!found && nmv < 40) mv[nmv++] = (moved_t){STUDIED, bumps[i].q, S, iv, iv + bumps[i].k};
        }
    }
    gg_stats_set_float(st, K("totalprogressmade"), K("vehiclesdiscovered"), S, pct32(base + total, FOR_100));
    int had;
    refresh_overall(st, &had);
    if (mirror_trackers(j, mv, nmv, err, err_sz) < 0) { gg_stats_close(st); return -1; }
    int changed;
    /* the stats section text may have moved: reopen the pending edits on the current text */
    if (write_stats(j, st, &changed, err, err_sz) < 0) { gg_stats_close(st); return -1; }
    gg_stats_close(st);
    if (log) {
        if (log->len) gj_buf_putc(log, ',');
        gj_buf_printf(log, "{\"what\":\"completion\",\"step\":\"compendium_vehicles\",\"added\":%zu,\"counted\":%lld}", na, total);
    }
    /* checklist.apply({'overall': 'recompute'}): a new build, rebuilt only when the figure moves */
    gjsav_begin_feature(j);
    if (g6_section(j, GG_SEC_STATS, &st_t, &st_n, &st_idx, err, err_sz) < 0) return -1;
    st = gg_stats_open(st_t, st_n, err, err_sz);
    if (!st) return -1;
    refresh_overall(st, &had);
    if (!had) { gg_stats_close(st); return gg_fail(err, err_sz, "layout_changed"); }
    int r = write_stats(j, st, &changed, err, err_sz);
    gg_stats_close(st);
    return r;
}
