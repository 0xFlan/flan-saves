/* Completion port: compendium, discovery, challenges (menu challenges and profile awards), gyms, meditation spots,
 * robberies, fencing, optional tasks (counter), basketball hoops and the vehicle compendium.
 *
 * Port of Save Garage compendium.py, discovery.py, challenges.py, gyms.py, activities.py, robberies.py, fencing.py,
 * tasks.py, hoops.py and vehicles_compendium.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3
 * with the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#include "gta6_cmp.h"
#include "gta6_completion_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define J(s) g6_joaat(s)
#define SEC_STATS 0x0635cbd9u
#define SEC_COMP 0xdbf71c51u
#define C_ANIMALS2 0x4fa68fa3u
#define C_BASE 0x2b12592fu
#define C_STANDARD 0x8dc8c123u
#define EMPTY_PARAM "{\"$type\":\"0x209f39e2\"}"

static int in_u32(const uint32_t *a, size_t n, uint32_t x) {
    for (size_t i = 0; i < n; i++) if (a[i] == x) return 1;
    return 0;
}

/* ================================================================ compendium */
typedef struct { int type; uint32_t *names; size_t n; } dlist;

/* compendium._lists: {type: [(hash, flag)]} */
static int comp_lists(const uint8_t *t, size_t n, dlist out[8], char *err, size_t err_sz) {
    memset(out, 0, 8 * sizeof *out);
    char ks[16], kl[16], kt[16], kn[16], kf[16];
    cmp_key(kl, J("DiscoverableMemoryData"));
    cmp_key(kt, J("DiscoverableType"));
    cmp_key(kn, J("NameHashes"));
    cmp_key(kf, J("Flags"));
    gj_span lst;
    if (sj_walk(t, n, &lst, CMP_CODE, cmp_key(ks, SEC_COMP), kl, (const char *)NULL) < 0) return cmp_fail(err, err_sz, "layout_changed");
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t, n, lst.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span tv, nv, fv;
        if (sj_member(t, n, e.s, kt, &tv) < 0 || sj_member(t, n, e.s, kn, &nv) < 0 || sj_member(t, n, e.s, kf, &fv) < 0) goto bad;
        long long ty;
        if (sj_tok_ll(t, tv, &ty) < 0 || ty < 0 || ty > 7) goto bad;
        int h1 = 0, h2 = 0;
        gj_span i1, i2, *t1 = NULL, *t2 = NULL;
        size_t n1 = 0, n2 = 0;
        if (t[nv.s] == '{') { if (sj_typed(t, n, nv.s, &h1, &i1, &t1, &n1) < 0) goto bad; }
        if (t[fv.s] == '{') { if (sj_typed(t, n, fv.s, &h2, &i2, &t2, &n2) < 0) { free(t1); goto bad; } }
        free(t2);
        if (n1 != n2) { free(t1); goto bad; }
        free(out[ty].names);
        out[ty].type = (int)ty;
        out[ty].names = malloc((n1 ? n1 : 1) * sizeof(uint32_t));
        out[ty].n = n1;
        for (size_t i = 0; i < n1; i++) {
            long long v;
            if (sj_tok_ll(t, t1[i], &v) < 0) { free(t1); goto bad; }
            out[ty].names[i] = (uint32_t)v;
        }
        free(t1);
    }
    if (r < 0) goto bad;
    return 0;
bad:
    for (int i = 0; i < 8; i++) free(out[i].names);
    memset(out, 0, 8 * sizeof *out);
    return cmp_fail(err, err_sz, "layout_changed");
}

static void lists_free(dlist l[8]) {
    for (int i = 0; i < 8; i++) free(l[i].names);
}

/* featurelib.typed_append */
static int typed_append(ctext *t, size_t obj, const uint32_t *vals, size_t n, int flag_mode, int flag) {
    if (!n) return 0;
    int has;
    gj_span inner;
    gj_span *toks = NULL;
    size_t nt = 0;
    if (sj_typed(t->p, t->n, obj, &has, &inner, &toks, &nt) < 0) return -1;
    free(toks);
    ctext w = {0};
    for (size_t i = 0; i < n; i++) {
        if (i) ct_put(&w, ",", 1);
        if (flag_mode) ct_printf(&w, "%d", flag);
        else ct_printf(&w, "%u", vals[i]);
    }
    int r;
    if (!has) {
        size_t end;
        if (sj_value_end(t->p, t->n, obj, &end) < 0) { ct_free(&w); return -1; }
        ctext x = {0};
        ct_puts(&x, ",\"$data\":[");
        ct_put(&x, w.p, w.n);
        ct_puts(&x, "]");
        r = ct_splice(t, end - 1, end - 1, x.p, x.n);
        ct_free(&x);
    } else {
        ctext x = {0};
        if (nt) ct_put(&x, ",", 1);
        ct_put(&x, w.p, w.n);
        r = ct_splice(t, inner.e, inner.e, x.p, x.n);
        ct_free(&x);
    }
    ct_free(&w);
    return r;
}

/* compendium._append */
static int comp_append(ctext *t, int typ, const uint32_t *hashes, size_t n, int flag, char *err, size_t err_sz) {
    char ks[16], kl[16], kt[16], kn[16], kf[16];
    cmp_key(kl, J("DiscoverableMemoryData"));
    cmp_key(kt, J("DiscoverableType"));
    cmp_key(kn, J("NameHashes"));
    cmp_key(kf, J("Flags"));
    gj_span lst;
    if (sj_walk(t->p, t->n, &lst, CMP_CODE, cmp_key(ks, SEC_COMP), kl, (const char *)NULL) < 0) return cmp_fail(err, err_sz, "layout_changed");
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t->p, t->n, lst.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span tv, nv, fv;
        if (sj_member(t->p, t->n, e.s, kt, &tv) < 0 || sj_member(t->p, t->n, e.s, kn, &nv) < 0 ||
            sj_member(t->p, t->n, e.s, kf, &fv) < 0) return cmp_fail(err, err_sz, "layout_changed");
        long long ty;
        if (sj_tok_ll(t->p, tv, &ty) < 0) return cmp_fail(err, err_sz, "bad_request");
        if (ty != typ) continue;
        if (!(nv.s < fv.s)) return cmp_fail(err, err_sz, "layout_changed");
        int h1, h2;
        gj_span i1, i2, *t1 = NULL, *t2 = NULL;
        size_t n1 = 0, n2 = 0;
        if (sj_typed(t->p, t->n, nv.s, &h1, &i1, &t1, &n1) < 0 || sj_typed(t->p, t->n, fv.s, &h2, &i2, &t2, &n2) < 0) {
            free(t1); free(t2);
            return cmp_fail(err, err_sz, "layout_changed");
        }
        free(t1); free(t2);
        if (n1 != n2) return cmp_fail(err, err_sz, "layout_changed");
        size_t names_obj = nv.s, flags_obj = fv.s;
        if (typed_append(t, flags_obj, NULL, n, 1, flag) < 0) return cmp_fail(err, err_sz, "layout_changed");
        if (typed_append(t, names_obj, hashes, n, 0, 0) < 0) return cmp_fail(err, err_sz, "layout_changed");
        return 0;
    }
    return cmp_fail(err, err_sz, "layout_changed");
}

static int group_type(const char *g) {
    if (!strcmp(g, "animals")) return 1;
    if (!strcmp(g, "vehicles")) return 3;
    if (!strcmp(g, "weapons")) return 5;
    return -1;
}

typedef struct { int ngroups; char groups[8][16]; int unverified, flag, has_only; uint32_t *only; size_t nonly; } comp_choice;

static int comp_run(gjsav_t *j, const comp_choice *c, int *added_out, gj_buf *log, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    dlist lists[8];
    ctext t = {0};
    int rc = -1, any = 0;
    uint32_t *add = NULL;
    if (added_out) *added_out = 0;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t0;
    size_t n0;
    if (cs_text(&s, SEC_COMP, &t0, &n0, err, err_sz) < 0) { cs_close(&s); return -1; }
    if (comp_lists(t0, n0, lists, err, err_sz) < 0) { cs_close(&s); return -1; }
    if (ct_set(&t, t0, n0) < 0 || cst_open(&s, &st, err, err_sz) < 0) goto out;
    add = malloc(CMP_CANDS_N * sizeof *add);
    if (!add) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    for (int gi = 0; gi < c->ngroups; gi++) {
        int typ = group_type(c->groups[gi]);
        int gflag = typ == 5 ? 1 : c->flag;
        size_t na = 0;
        int cnt[6] = {0, 0, 0, 0, 0, 0};  /* animals vehicles base weapons standard tabs */
        for (int k = 0; k < CMP_CANDS_N; k++) {
            const cmp_cand_t *cd = &CMP_CANDS[k];
            if (cd->type != typ) continue;
            if (in_u32(lists[typ].names, lists[typ].n, cd->hash) || in_u32(add, na, cd->hash)) continue;
            if (c->has_only && !in_u32(c->only, c->nonly, cd->hash)) continue;
            if (!cd->seen && typ == 5 && !c->unverified) continue;
            add[na++] = cd->hash;
            for (int b = 0; b < 6; b++) if (cd->counts & (1 << b)) cnt[b]++;
        }
        if (!na) continue;
        if (comp_append(&t, typ, add, na, gflag, err, err_sz) < 0) goto out;
        /* Save Garage reads 'present' from the lists as the section was read, for every group named */
        any = 1;
        if (added_out) *added_out += (int)na;
        cmp_log(log, "completion.compendium: %s +%zu (flag %d)", c->groups[gi], na, gflag);
        cval cur, cur2;
        if (typ == 1) {
            cur = cst_value(st, J("studied"), J("animals"), CST_STORY);
            cur2 = cst_value(st, J("studied"), C_ANIMALS2, CST_STORY);
            if (cur.k == CV_NONE || cur2.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
            cst_set(st, J("studied"), J("animals"), CST_STORY, cv_int(cur.i + cnt[0]));
            long long m = cur2.i + cnt[5] < 232 ? cur2.i + cnt[5] : 232;   /* the tabs' count: not the pets in costume */
            cst_set(st, J("studied"), C_ANIMALS2, CST_STORY, cv_int(cur2.i > m ? cur2.i : m));
            cst_set(st, CMP_TP, J("animalsdiscovered"), CST_STORY, cv_float(cmp_pct32(cur.i + cnt[0], 100)));
        } else if (typ == 5) {
            cur = cst_value(st, J("studied"), J("weapons"), CST_STORY);
            cur2 = cst_value(st, J("studied"), C_STANDARD, CST_STORY);
            if (cur.k == CV_NONE || cur2.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
            cst_set(st, J("studied"), J("weapons"), CST_STORY, cv_int(cur.i + cnt[3]));
            cst_set(st, J("studied"), C_STANDARD, CST_STORY, cv_int(cur2.i + cnt[4]));
            cst_set(st, CMP_TP, J("weaponsdiscovered"), CST_STORY, cv_float(cmp_pct32(cur2.i + cnt[4], 50)));
        } else {
            cur = cst_value(st, J("studied"), J("vehicles"), CST_STORY);
            cur2 = cst_value(st, J("studied"), C_BASE, CST_STORY);
            if (cur.k == CV_NONE || cur2.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
            cst_set(st, J("studied"), J("vehicles"), CST_STORY, cv_int(cur.i + cnt[1]));
            cst_set(st, J("studied"), C_BASE, CST_STORY, cv_int(cur2.i + cnt[2]));
            cst_set(st, CMP_TP, J("vehiclesdiscovered"), CST_STORY, cv_float(cmp_pct32(cur2.i + cnt[2], 200)));
            cmp_log(log, "completion.compendium: vehicle page counters not updated");
        }
    }
    if (!any) { rc = 0; goto out; }
    if (cs_set(&s, SEC_COMP, t.p, t.n, err, err_sz) < 0) goto out;
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    free(add);
    ct_free(&t);
    cst_free(st);
    lists_free(lists);
    cs_close(&s);
    return rc;
}

int cmp_compendium_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    comp_choice c;
    memset(&c, 0, sizeof c);
    jv g = jv_get(ch, "groups");
    if (!g.ok) {
        c.ngroups = 2;
        strcpy(c.groups[0], "animals");
        strcpy(c.groups[1], "weapons");
    } else if (jv_kind(g) == JV_ARR) {
        size_t n = jv_len(g);
        for (size_t i = 0; i < n; i++) {
            char b[16];
            jv x = jv_at(g, i);
            if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0 || group_type(b) < 0) return cmp_fail(err, err_sz, "unknown_group");
            if (c.ngroups < 8) strcpy(c.groups[c.ngroups++], b);
        }
    } else if (jv_kind(g) == JV_STR) {
        return cmp_fail(err, err_sz, "unknown_group");        /* set('animals') is its letters */
    } else return cmp_fail(err, err_sz, "bad_request");
    c.unverified = jv_truthy(jv_get(ch, "unverified_ok"));
    for (int i = 0; i < c.ngroups; i++)
        if (!strcmp(c.groups[i], "vehicles") && !c.unverified) return cmp_fail(err, err_sz, "vehicles_unverified");
    jv f = jv_get(ch, "flag");
    long long flag = 1;
    if (f.ok) {
        if (jv_kind(f) == JV_BOOL) flag = jv_is_true(f);
        else if (jv_kind(f) == JV_STR) { char b[24]; jv_str(f, b, sizeof b); char *e; flag = strtoll(b, &e, 10); if (e == b || *e) return cmp_fail(err, err_sz, "bad_request"); }
        else if (jv_ll(f, &flag) < 0) return cmp_fail(err, err_sz, "bad_request");
    }
    if (flag != 1 && flag != 3) return cmp_fail(err, err_sz, "bad_value");
    c.flag = (int)flag;
    jv ids = jv_get(ch, "ids");
    if (jv_truthy(ids)) {
        if (jv_kind(ids) != JV_ARR) return cmp_fail(err, err_sz, "bad_request");
        size_t n = jv_len(ids);
        c.only = malloc((n + 1) * sizeof *c.only);
        if (!c.only) return cmp_fail(err, err_sz, "out of memory");
        for (size_t i = 0; i < n; i++) {
            if (jv_hexid(jv_at(ids, i), &c.only[c.nonly]) < 0) { free(c.only); return cmp_fail(err, err_sz, "bad_request"); }
            c.nonly++;
        }
        c.has_only = 1;
    }
    int r = comp_run(j, &c, NULL, log, err, err_sz);
    free(c.only);
    return r;
}

int g6_compendium_add(gjsav_t *j, const char *group, const uint32_t *ids, size_t n, int flag, int unverified_ok,
                      int *added, gj_buf *log, char *err, size_t err_sz) {
    comp_choice c;
    memset(&c, 0, sizeof c);
    if (group_type(group) < 0) return cmp_fail(err, err_sz, "unknown_group");
    if (!strcmp(group, "vehicles") && !unverified_ok) return cmp_fail(err, err_sz, "vehicles_unverified");
    if (flag != 1 && flag != 3) return cmp_fail(err, err_sz, "bad_value");
    c.ngroups = 1;
    snprintf(c.groups[0], sizeof c.groups[0], "%s", group);
    c.unverified = unverified_ok;
    c.flag = flag;
    if (n) { c.has_only = 1; c.only = (uint32_t *)ids; c.nonly = n; }
    return comp_run(j, &c, added, log, err, err_sz);
}

int g6_compendium_listed(const gjsav_t *j, int type, uint32_t **ids, size_t *n, char *err, size_t err_sz) {
    *ids = NULL;
    *n = 0;
    int i = gjsav_find(j, SEC_COMP);
    if (i < 0 || type < 0 || type > 7) return cmp_fail(err, err_sz, "layout_changed");
    dlist l[8];
    if (comp_lists(j->buf + j->off[i], j->sz[i], l, err, err_sz) < 0) return -1;
    *ids = l[type].names;
    *n = l[type].n;
    l[type].names = NULL;
    lists_free(l);
    return 0;
}

int g6_compendium_candidate(int type, uint32_t hash, int *seen, const char **name) {
    for (int k = 0; k < CMP_CANDS_N; k++) {
        if (CMP_CANDS[k].type == type && CMP_CANDS[k].hash == hash) {
            if (seen) *seen = CMP_CANDS[k].seen;
            if (name) *name = CMP_CANDS[k].name;
            return 1;
        }
    }
    return 0;
}

int cmp_read_compendium(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int si = gjsav_find(j, SEC_COMP), ss = gjsav_find(j, SEC_STATS);
    if (si < 0 || ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    dlist l[8];
    if (comp_lists(j->buf + j->off[si], j->sz[si], l, err, err_sz) < 0) return -1;
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) { lists_free(l); return -1; }
    static const char *gn[3] = {"animals", "vehicles", "weapons"};
    static const int gt[3] = {1, 3, 5};
    gj_buf_puts(o, "{\"groups\":[");
    for (int g = 0; g < 3; g++) {
        int typ = gt[g], cands = 0, disc = 0, mseen = 0, mnamed = 0;
        for (int k = 0; k < CMP_CANDS_N; k++) {
            if (CMP_CANDS[k].type != typ) continue;
            cands++;
            int d = in_u32(l[typ].names, l[typ].n, CMP_CANDS[k].hash);
            disc += d;
            if (!d && CMP_CANDS[k].seen) mseen++;
            if (!d && !CMP_CANDS[k].seen) mnamed++;
        }
        gj_buf_printf(o, "%s{\"group\":\"%s\",\"type\":%d,\"listed\":%zu,\"candidates\":%d,\"discovered\":%d,"
                         "\"missingSeen\":%d,\"missingNamed\":%d,\"experimental\":%s}",
                      g ? "," : "", gn[g], typ, l[typ].n, cands, disc, mseen, mnamed, typ == 3 ? "true" : "false");
    }
    cval a = cst_value(st, J("studied"), J("animals"), CST_STORY), b = cst_value(st, J("studied"), C_BASE, CST_STORY),
         w = cst_value(st, J("studied"), C_STANDARD, CST_STORY);
    gj_buf_printf(o, "],\"checklist\":[{\"label\":\"ANIMALS\",\"value\":%lld,\"of\":100},{\"label\":\"BASE MODEL VEHICLES\","
                     "\"value\":%lld,\"of\":200},{\"label\":\"STANDARD ISSUE WEAPONS\",\"value\":%lld,\"of\":50}],"
                     "\"people\":%zu,\"equipment\":%zu}",
                  a.i, b.i, w.i < 50 ? w.i : 50, l[0].n, l[6].n);
    cst_free(st);
    lists_free(l);
    return 0;
}

/* ================================================================ discovery */
static int resolve_cat(jv x, uint32_t *out) {
    int k = jv_kind(x);
    if (k == JV_INT) { long long v; jv_ll(x, &v); *out = (uint32_t)v; return 0; }
    if (k != JV_STR) return -1;
    char b[128];
    if (jv_str(x, b, sizeof b) < 0) return -1;
    for (int i = 0; i < CMP_DCATS_N; i++)
        if (CMP_DCATS[i].name && !strcmp(CMP_DCATS[i].name, b)) { *out = CMP_DCATS[i].hash; return 0; }
    const char *hex = (b[0] == '0' && (b[1] == 'x' || b[1] == 'X')) ? b + 2 : b;
    int pref = hex != b;
    if ((pref || strlen(b) == 8) && *hex) {
        int ok = 1;
        for (const char *p = hex; *p; p++) {
            char c = (char)(*p | 0x20);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) ok = 0;
        }
        if (ok) { *out = (uint32_t)strtoull(hex, NULL, 16); return 0; }
    }
    *out = J(b);
    return 0;
}

int cmp_discovery_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    jv m = jv_get(ch, "mode");
    int mode = 0;
    if (m.ok) {
        if (jv_str_eq(m, "move")) mode = 0;
        else if (jv_str_eq(m, "bits")) mode = 1;
        else return cmp_fail(err, err_sz, "bad_request");
    }
    int allow_unknown = jv_truthy(jv_get(ch, "allow_unknown"));
    int allow_stunt = jv_truthy(jv_get(ch, "allow_stunt")), allow_coll = jv_truthy(jv_get(ch, "allow_collectible"));
    jv want = jv_get(ch, "categories");
    uint32_t *ids = NULL;
    size_t n = 0;
    int si = gjsav_find(j, CMP_SEC_DISCOVERY);
    if (si < 0) return cmp_fail(err, err_sz, "layout_changed");
    cmp_dstate_t ds;
    if (cmp_disc_state(j->buf + j->off[si], j->sz[si], &ds, err, err_sz) < 0) return -1;
    if (!want.ok || jv_str_eq(want, "all")) {
        ids = malloc((CMP_DCATS_N + ds.nrecs + 1) * sizeof *ids);
        if (!ids) { cmp_disc_free(&ds); return cmp_fail(err, err_sz, "out of memory"); }
        for (int i = 0; i < CMP_DCATS_N; i++)
            if (CMP_DCATS[i].kind == 0 || (allow_unknown && CMP_DCATS[i].kind == 1)) ids[n++] = CMP_DCATS[i].hash;
        if (allow_unknown) {
            /* records in text order, each hash once (dict order of first insertion) */
            for (size_t r = 0; r < ds.nrecs; r++) if (!cmp_dcat(ds.recs[r].hash)) ids[n++] = ds.recs[r].hash;
        }
    } else {
        if (jv_kind(want) != JV_ARR) { cmp_disc_free(&ds); return cmp_fail(err, err_sz, "bad_request"); }
        size_t k = jv_len(want);
        ids = malloc((k + 1) * sizeof *ids);
        if (!ids) { cmp_disc_free(&ds); return cmp_fail(err, err_sz, "out of memory"); }
        for (size_t i = 0; i < k; i++) {
            uint32_t h;
            if (resolve_cat(jv_at(want, i), &h) < 0) { free(ids); cmp_disc_free(&ds); return cmp_fail(err, err_sz, "bad_request"); }
            const cmp_dcat_t *c = cmp_dcat(h);
            int kind = c ? c->kind : 1;
            if (kind >= 2 && !(kind == 2 && allow_stunt) && !(kind == 4 && allow_coll)) {
                free(ids);
                cmp_disc_free(&ds);
                return cmp_fail(err, err_sz, kind == 2 ? "blocked_stunt" : kind == 3 ? "blocked_gang" : "blocked_collectible");
            }
            if (kind == 1 && !allow_unknown) { free(ids); cmp_disc_free(&ds); return cmp_fail(err, err_sz, "unknown_category"); }
            ids[n++] = h;
        }
    }
    cmp_disc_free(&ds);
    jv inc = jv_get(ch, "include_not_started");
    int include_new = inc.ok ? jv_truthy(inc) : 1;
    int r = cmp_disc_apply_ids(j, ids, n, mode, include_new, log, err, err_sz);
    free(ids);
    return r;
}

int cmp_read_discovery(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int si = gjsav_find(j, CMP_SEC_DISCOVERY);
    if (si < 0) return cmp_fail(err, err_sz, "layout_changed");
    cmp_dstate_t ds;
    if (cmp_disc_state(j->buf + j->off[si], j->sz[si], &ds, err, err_sz) < 0) return -1;
    static const char *kinds[] = {"place", "unknown", "stunt", "gang", "collectible"};
    gj_buf_puts(o, "{\"categories\":[");
    int first = 1, complete = 0, partial = 0, notstarted = 0;
    for (int i = 0; i < CMP_DCATS_N; i++) {
        const cmp_dcat_t *c = &CMP_DCATS[i];
        const cmp_drec_t *r = cmp_disc_rec(&ds, c->hash);
        const char *state = r ? "partial" : cmp_disc_named(&ds, c->hash) ? "complete" : "not_started";
        int found = r ? r->found : (!strcmp(state, "complete") ? c->bits : 0);
        if (!strcmp(state, "complete")) complete++;
        else if (r) partial++;
        else notstarted++;
        gj_buf_printf(o, "%s{\"id\":\"%08x\",\"label\":", first ? "" : ",", c->hash);
        first = 0;
        if (c->label) { gj_buf_putc(o, '"'); gj_buf_esc(o, c->label); gj_buf_putc(o, '"'); }
        else gj_buf_printf(o, "\"Category %08x (%d locations)\"", c->hash, r ? r->bits : c->bits);
        gj_buf_printf(o, ",\"kind\":\"%s\",\"locations\":%d,\"found\":%d,\"state\":\"%s\",\"editable\":%s,\"experimental\":%s}",
                      kinds[c->kind], r ? r->bits : c->bits, found, state, c->kind <= 1 ? "true" : "false",
                      c->kind == 1 ? "true" : "false");
    }
    for (size_t k = 0; k < ds.nrecs; k++) {
        if (cmp_dcat(ds.recs[k].hash)) continue;
        partial++;
        gj_buf_printf(o, ",{\"id\":\"%08x\",\"label\":\"Category %08x (%d locations)\",\"kind\":\"unknown\",\"locations\":%d,"
                         "\"found\":%d,\"state\":\"partial\",\"editable\":true,\"experimental\":true}",
                      ds.recs[k].hash, ds.recs[k].hash, ds.recs[k].bits, ds.recs[k].bits, ds.recs[k].found);
    }
    gj_buf_printf(o, "],\"counts\":{\"complete\":%d,\"partial\":%d,\"notStarted\":%d}}", complete, partial, notstarted);
    cmp_disc_free(&ds);
    return 0;
}

/* ================================================================ challenges */
#define B_COUNTER 0x9d4a8e5cu
static uint32_t b_counter(void) { return J("challengescompleted"); }

static const cmp_named_t *ch_cat(uint32_t sid) {
    for (int i = 0; i < CMP_CH_CATS_N; i++) if (CMP_CH_CATS[i].hash == sid) return &CMP_CH_CATS[i];
    return NULL;
}

typedef struct { size_t a, z; const char *tok; char buf[32]; } sedit;

static int sedit_cmp(const void *x, const void *y) {
    const sedit *a = x, *b = y;
    return a->a < b->a ? 1 : a->a > b->a ? -1 : 0;
}

static int apply_sedits(const uint8_t *t, size_t n, sedit *e, size_t ne, ctext *out, char *err, size_t err_sz) {
    qsort(e, ne, sizeof *e, sedit_cmp);
    if (ct_set(out, t, n) < 0) return cmp_fail(err, err_sz, "out of memory");
    size_t last = n + 1;
    for (size_t i = 0; i < ne; i++) {
        if (e[i].z > last) return cmp_fail(err, err_sz, "layout_changed");
        const char *tok = e[i].tok ? e[i].tok : e[i].buf;
        if (ct_splice(out, e[i].a, e[i].z, tok, strlen(tok)) < 0) return cmp_fail(err, err_sz, "out of memory");
        last = e[i].a;
    }
    return 0;
}

static int parse_h(jv x, uint32_t *out) {
    /* fl.h(x if int else ('0x' + x if not x.startswith('0x') else x)): int(..., 16) */
    return jv_hexid(x, out);
}

int cmp_challenges_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t;
    size_t n;
    cmp_chrec_t *recs = NULL;
    size_t nr = 0;
    uint32_t *picked = NULL;
    size_t np = 0;
    cstats *st = NULL;
    sedit *ed = NULL;
    cmp_score_t *sc = NULL;
    ctext nt = {0};
    int rc = -1;
    if (cs_text(&s, CMP_SEC_CHALLENGES, &t, &n, err, err_sz) < 0 || cmp_ch_records(t, n, &recs, &nr, err, err_sz) < 0) goto out;
    picked = malloc((nr + 64) * sizeof *picked);
    if (!picked) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    jv cl = jv_get(ch, "challenges");
    if (cl.ok) {
        if (jv_kind(cl) != JV_ARR) { cmp_fail(err, err_sz, "unknown_challenge"); goto out; }
        size_t k = jv_len(cl);
        uint32_t *want = malloc((k + 1) * sizeof *want);
        size_t nw = 0;
        for (size_t i = 0; i < k; i++) {
            uint32_t h;
            if (parse_h(jv_at(cl, i), &h) < 0) { free(want); cmp_fail(err, err_sz, "bad_request"); goto out; }
            want[nw++] = h;
        }
        for (size_t i = 0; i < nw; i++) {
            int known = 0;
            for (size_t r = 0; r < nr; r++) if (recs[r].id == want[i]) known = 1;
            if (!known) { free(want); cmp_fail(err, err_sz, "unknown_challenge"); goto out; }
        }
        for (size_t r = 0; r < nr; r++)
            if (in_u32(want, nw, recs[r].id) && !ch_cat(recs[r].set)) { free(want); cmp_fail(err, err_sz, "not_editable"); goto out; }
        for (size_t i = 0; i < nw; i++) if (!in_u32(picked, np, want[i])) picked[np++] = want[i];
        free(want);
    }
    jv cats = jv_get(ch, "categories");
    if (cats.ok || !cl.ok) {
        int keys[8] = {0};
        if (!cats.ok || jv_str_eq(cats, "all")) for (int i = 0; i < 8; i++) keys[i] = 1;
        else if (jv_kind(cats) == JV_ARR) {
            size_t k = jv_len(cats);
            for (size_t i = 0; i < k; i++) {
                char b[32];
                int f = -1;
                if (jv_str(jv_at(cats, i), b, sizeof b) == 0)
                    for (int q = 0; q < CMP_CH_CATS_N; q++) if (!strcmp(CMP_CH_CATS[q].name, b)) f = q;
                if (f < 0) { cmp_fail(err, err_sz, "unknown_category"); goto out; }
                keys[f] = 1;
            }
        } else { cmp_fail(err, err_sz, jv_kind(cats) == JV_STR ? "unknown_category" : "bad_request"); goto out; }
        for (size_t r = 0; r < nr; r++) {
            for (int q = 0; q < CMP_CH_CATS_N; q++)
                if (keys[q] && CMP_CH_CATS[q].hash == recs[r].set && !in_u32(picked, np, recs[r].id)) {
                    uint32_t *p = realloc(picked, (np + 2) * sizeof *p);
                    if (!p) { cmp_fail(err, err_sz, "out of memory"); goto out; }
                    picked = p;
                    picked[np++] = recs[r].id;
                }
        }
    }
    size_t ntg = 0;
    for (size_t r = 0; r < nr; r++) if (ch_cat(recs[r].set) && in_u32(picked, np, recs[r].id) && !recs[r].done) ntg++;
    if (!ntg) { rc = 0; goto out; }
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    /* per set, in the order of the targets */
    uint32_t sets[16];
    long long setn[16], olds[16];
    int ns = 0;
    for (size_t r = 0; r < nr; r++) {
        if (!(ch_cat(recs[r].set) && in_u32(picked, np, recs[r].id) && !recs[r].done)) continue;
        int f = -1;
        for (int q = 0; q < ns; q++) if (sets[q] == recs[r].set) f = q;
        if (f < 0) { f = ns++; sets[f] = recs[r].set; setn[f] = 0; }
        setn[f]++;
    }
    for (int q = 0; q < ns; q++) {
        cval cur = cst_value(st, b_counter(), sets[q], CST_STORY);
        if (cur.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        olds[q] = cur.i;
        cst_set(st, b_counter(), sets[q], CST_STORY, cv_int(cur.i + setn[q]));
    }
    cval tot = cst_value(st, b_counter(), 0, CST_STORY);
    if (tot.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
    cst_set(st, b_counter(), 0, CST_STORY, cv_int(tot.i + (long long)ntg));
    cst_set(st, CMP_TP, J("challengescompleted"), CST_STORY, cv_float(cmp_pct32(tot.i + (long long)ntg, 70)));
    size_t ne = 0, ce = ntg * 2 + 64;
    ed = calloc(ce, sizeof *ed);
    if (!ed) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    for (size_t r = 0; r < nr; r++) {
        if (!(ch_cat(recs[r].set) && in_u32(picked, np, recs[r].id) && !recs[r].done)) continue;
        ed[ne].a = recs[r].done_span.s; ed[ne].z = recs[r].done_span.e; ed[ne].tok = "true"; ne++;
        ed[ne].a = recs[r].param.s; ed[ne].z = recs[r].param.e; ed[ne].tok = EMPTY_PARAM; ne++;
        const cmp_named_t *c = ch_cat(recs[r].set);
        cmp_log(log, "completion.challenges: %s challenge %d (%08x) completed", c->label, recs[r].index + 1, recs[r].id);
    }
    size_t cs = 0;
    for (size_t r = 0; r < nr; r++) {
        if (recs[r].done) continue;
        if (ch_cat(recs[r].set) && in_u32(picked, np, recs[r].id)) continue;      /* done_ids */
        size_t nsc = 0;
        if (cmp_ch_scores(t, n, recs[r].param, &sc, &nsc, &cs, err, err_sz) < 0) goto out;
        for (size_t k = 0; k < nsc; k++) {
            if (sc[k].base != b_counter() || sc[k].scope != CST_STORY) continue;
            long long old, nw;
            if (sc[k].item == 0) { old = tot.i; nw = tot.i + (long long)ntg; }
            else {
                int f = -1;
                for (int q = 0; q < ns; q++) if (sets[q] == sc[k].item) f = q;
                if (f < 0) continue;
                old = olds[f];
                nw = olds[f] + setn[f];
            }
            char ob[32];
            snprintf(ob, sizeof ob, "%lld", old);
            if (!sj_tok_eq(t, sc[k].score, ob)) continue;
            if (ne == ce) {
                ce *= 2;
                sedit *p = realloc(ed, ce * sizeof *p);
                if (!p) { cmp_fail(err, err_sz, "out of memory"); goto out; }
                ed = p;
            }
            ed[ne].a = sc[k].score.s; ed[ne].z = sc[k].score.e; ed[ne].tok = NULL;
            snprintf(ed[ne].buf, sizeof ed[ne].buf, "%lld", nw);
            ne++;
        }
    }
    if (apply_sedits(t, n, ed, ne, &nt, err, err_sz) < 0) goto out;
    if (cs_set(&s, CMP_SEC_CHALLENGES, nt.p, nt.n, err, err_sz) < 0) goto out;
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    ct_free(&nt);
    free(sc);
    free(ed);
    free(picked);
    free(recs);
    cst_free(st);
    cs_close(&s);
    return rc;
}

/* ---------------------------------------------------------------- profile awards */
#define AWARD_SET 0x348d4be2u

static int hex8(const char *x, uint32_t *out) {
    const char *p = x;
    if (p[0] == '0' && p[1] == 'x') p += 2;
    if (strlen(p) != 8) return -1;
    for (int i = 0; i < 8; i++) {
        char c = p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return -1;
    }
    *out = (uint32_t)strtoul(p, NULL, 16);
    return 0;
}

static int awards_check(const uint8_t *t, const cmp_chrec_t *recs, size_t nr, char *err, size_t err_sz) {
    size_t c = 0;
    for (size_t r = 0; r < nr; r++) {
        if (recs[r].set != AWARD_SET) continue;
        c++;
        for (size_t q = 0; q < r; q++) if (recs[q].set == AWARD_SET && recs[q].id == recs[r].id) return cmp_fail(err, err_sz, "layout_changed");
    }
    if (c != 54) return cmp_fail(err, err_sz, "layout_changed");
    for (size_t r = 0; r < nr; r++) {
        if (recs[r].set != AWARD_SET) continue;
        gj_span p = recs[r].param;
        if (sj_tok_eq(t, p, EMPTY_PARAM)) continue;
        if (recs[r].done) return cmp_fail(err, err_sz, "layout_changed");
        const char *c1 = "{\"$type\":3423802967,", *c2 = "{\"$type\":4011723164,";
        size_t l1 = strlen(c1), l2 = strlen(c2);
        if (!((p.e - p.s >= l1 && !memcmp(t + p.s, c1, l1)) || (p.e - p.s >= l2 && !memcmp(t + p.s, c2, l2))))
            return cmp_fail(err, err_sz, "award_condition");
    }
    return 0;
}

int cmp_awards_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ || jv_len(ch) != 1 || !jv_get(ch, "awards").ok) return cmp_fail(err, err_sz, "bad_request");
    jv want = jv_get(ch, "awards");
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t;
    size_t n;
    cmp_chrec_t *recs = NULL;
    size_t nr = 0;
    uint32_t *ids = NULL;
    size_t ni = 0;
    sedit *ed = NULL;
    ctext nt = {0};
    int rc = -1, all = 0;
    if (cs_text(&s, CMP_SEC_CHALLENGES, &t, &n, err, err_sz) < 0 || cmp_ch_records(t, n, &recs, &nr, err, err_sz) < 0) goto out;
    if (awards_check(t, recs, nr, err, err_sz) < 0) goto out;
    if (jv_str_eq(want, "all")) all = 1;
    else {
        if (jv_kind(want) != JV_ARR) { cmp_fail(err, err_sz, "bad_request"); goto out; }
        size_t k = jv_len(want);
        ids = malloc((k + 1) * sizeof *ids);
        for (size_t i = 0; i < k; i++) {
            char b[32];
            uint32_t h;
            if (jv_str(jv_at(want, i), b, sizeof b) < 0 || hex8(b, &h) < 0) { cmp_fail(err, err_sz, "bad_request"); goto out; }
            ids[ni++] = h;
        }
        for (size_t i = 0; i < ni; i++) {
            int ok = 0;
            for (size_t r = 0; r < nr; r++) if (recs[r].set == AWARD_SET && recs[r].id == ids[i]) ok = 1;
            if (!ok) { cmp_fail(err, err_sz, "unknown_challenge"); goto out; }
        }
    }
    ed = calloc(110, sizeof *ed);
    size_t ne = 0;
    for (size_t r = 0; r < nr; r++) {
        if (recs[r].set != AWARD_SET || recs[r].done || (!all && !in_u32(ids, ni, recs[r].id))) continue;
        ed[ne].a = recs[r].done_span.s; ed[ne].z = recs[r].done_span.e; ed[ne].tok = "true"; ne++;
        ed[ne].a = recs[r].param.s; ed[ne].z = recs[r].param.e; ed[ne].tok = EMPTY_PARAM; ne++;
        cmp_log(log, "completion.awards: profile award %08x completed", recs[r].id);
    }
    if (!ne) { rc = 0; goto out; }
    if (apply_sedits(t, n, ed, ne, &nt, err, err_sz) < 0) goto out;
    if (cs_set(&s, CMP_SEC_CHALLENGES, nt.p, nt.n, err, err_sz) < 0 || cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    ct_free(&nt);
    free(ed);
    free(ids);
    free(recs);
    cs_close(&s);
    return rc;
}

int cmp_read_challenges(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int si = gjsav_find(j, CMP_SEC_CHALLENGES), ss = gjsav_find(j, SEC_STATS);
    if (si < 0 || ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    const uint8_t *t = j->buf + j->off[si];
    size_t n = j->sz[si];
    cmp_chrec_t *recs = NULL;
    size_t nr = 0;
    if (cmp_ch_records(t, n, &recs, &nr, err, err_sz) < 0) return -1;
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) { free(recs); return -1; }
    gj_buf_puts(o, "{\"categories\":[");
    int total = 0;
    for (int q = 0; q < CMP_CH_CATS_N; q++) {
        int done = 0, of = 0;
        gj_buf_printf(o, "%s{\"id\":\"%08x\",\"key\":\"%s\",\"label\":\"%s\",\"challenges\":[", q ? "," : "",
                      CMP_CH_CATS[q].hash, CMP_CH_CATS[q].name, CMP_CH_CATS[q].label);
        for (size_t r = 0; r < nr; r++) {
            if (recs[r].set != CMP_CH_CATS[q].hash) continue;
            const char *title = NULL;
            for (int k = 0; k < CMP_CH_KNOWN_N; k++) if (CMP_CH_KNOWN[k].hash == recs[r].id) title = CMP_CH_KNOWN[k].name;
            gj_buf_printf(o, "%s{\"id\":\"%08x\",\"n\":%d,\"title\":", of ? "," : "", recs[r].id, recs[r].index + 1);
            if (title) { gj_buf_putc(o, '"'); gj_buf_esc(o, title); gj_buf_putc(o, '"'); }
            else gj_buf_printf(o, "\"%s challenge %d\"", CMP_CH_CATS[q].label, recs[r].index + 1);
            gj_buf_printf(o, ",\"done\":%s}", recs[r].done ? "true" : "false");
            of++;
            done += recs[r].done;
        }
        cval c = cst_value(st, b_counter(), CMP_CH_CATS[q].hash, CST_STORY);
        gj_buf_printf(o, "],\"done\":%d,\"of\":%d,\"counter\":%lld}", done, of, c.i);
        total += done;
    }
    int aw = 0, awd = 0;
    for (size_t r = 0; r < nr; r++) if (recs[r].set == AWARD_SET) { aw++; awd += recs[r].done; }
    cval tc = cst_value(st, b_counter(), 0, CST_STORY);
    gj_buf_printf(o, "],\"done\":%d,\"of\":80,\"checklist\":{\"label\":\"CHALLENGES COMPLETED\",\"value\":%lld,\"of\":70},"
                     "\"awards\":{\"done\":%d,\"of\":%d}}", total, tc.i, awd, aw);
    cst_free(st);
    free(recs);
    return 0;
}

/* ================================================================ gyms */
#define PLAYER_ROOT 0x0u
int cmp_gyms_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    jv want = jv_kind(ch) == JV_OBJ ? jv_get(ch, "gyms") : ch;
    int pick[16], np = 0;
    if (!want.ok || jv_str_eq(want, "all")) { for (int i = 0; i < CMP_GYMS_N; i++) pick[np++] = i; }
    else if (jv_kind(want) == JV_ARR) {
        size_t k = jv_len(want);
        for (size_t i = 0; i < k; i++) {
            char b[64];
            int f = -1;
            if (jv_str(jv_at(want, i), b, sizeof b) == 0)
                for (int g = 0; g < CMP_GYMS_N; g++) if (!strcmp(CMP_GYMS[g].id, b)) f = g;
            if (f < 0) return cmp_fail(err, err_sz, "unknown_gym");
            if (np < 16) pick[np++] = f;
        }
    } else return cmp_fail(err, err_sz, jv_kind(want) == JV_STR ? "unknown_gym" : "bad_request");
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t0;
    size_t n0;
    ctext inv = {0};
    cstats *st = NULL;
    int rc = -1, added = 0, owned[16] = {0}, ninv = 0;
    if (cs_text(&s, CMP_SEC_INVENTORY, &t0, &n0, err, err_sz) < 0) goto out;
    if (cmp_inv_count(t0, n0, &ninv) < 0) { cmp_fail(err, err_sz, "bad_request"); goto out; }
    for (int nth = 0; nth < (ninv < 2 ? ninv : 2); nth++) {
        cmp_inv_t v;
        if (cmp_inv_read(t0, n0, nth, &v, err, err_sz) < 0) goto out;
        for (size_t r = 0; r < v.n; r++)
            for (int g = 0; g < CMP_GYMS_N; g++) if ((uint32_t)v.item[r] == CMP_GYMS[g].item) owned[g] = 1;
        cmp_inv_free(&v);
    }
    if (ct_set(&inv, t0, n0) < 0) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    {
        cmp_inv_t v;
        if (cmp_inv_read(inv.p, inv.n, 0, &v, err, err_sz) < 0) goto out;
        int has = 0;
        for (size_t r = 0; r < v.n; r++) if ((uint32_t)v.item[r] == J("sp_player")) has = 1;
        cmp_inv_free(&v);
        if (!has) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    }
    for (int i = 0; i < np; i++) {
        int g = pick[i];
        if (owned[g]) continue;
        cmp_inv_t v;
        if (cmp_inv_read(inv.p, inv.n, 0, &v, err, err_sz) < 0) goto out;
        long long guid = 0;
        for (size_t r = 0; r < v.n; r++) if ((uint32_t)v.item[r] == J("sp_player")) { guid = v.guid[r]; break; }
        cmp_inv_free(&v);
        long long pidx, row;
        if (cmp_inv_parent_index(&inv, 0, guid, &pidx, err, err_sz) < 0) goto out;
        if (cmp_inv_add_row(&inv, 0, pidx, CMP_GYMS[g].item, J("slotid_document"), 1, 0, &row, err, err_sz) < 0) goto out;
        added++;
        cmp_log(log, "completion.gyms: %s membership (row %lld)", CMP_GYMS[g].label, row);
    }
    if (!added) { rc = 0; goto out; }
    if (cs_set(&s, CMP_SEC_INVENTORY, inv.p, inv.n, err, err_sz) < 0) goto out;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    cval cur = cst_value(st, J("gymmembershipowned"), 0, CST_STORY);
    if (cur.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    cst_set(st, J("gymmembershipowned"), 0, CST_STORY, cv_int(cur.i + added));
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    ct_free(&inv);
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_gyms(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int si = gjsav_find(j, CMP_SEC_INVENTORY), ss = gjsav_find(j, SEC_STATS);
    if (si < 0 || ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    const uint8_t *t = j->buf + j->off[si];
    size_t n = j->sz[si];
    int owned[16] = {0}, ninv = 0, cnt = 0;
    if (cmp_inv_count(t, n, &ninv) < 0) return cmp_fail(err, err_sz, "layout_changed");
    for (int nth = 0; nth < (ninv < 2 ? ninv : 2); nth++) {
        cmp_inv_t v;
        if (cmp_inv_read(t, n, nth, &v, err, err_sz) < 0) return -1;
        for (size_t r = 0; r < v.n; r++)
            for (int g = 0; g < CMP_GYMS_N; g++) if ((uint32_t)v.item[r] == CMP_GYMS[g].item) owned[g] = 1;
        cmp_inv_free(&v);
    }
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    gj_buf_puts(o, "{\"gyms\":[");
    for (int g = 0; g < CMP_GYMS_N; g++) {
        cnt += owned[g];
        gj_buf_printf(o, "%s{\"id\":\"%s\",\"label\":\"%s\",\"area\":\"%s\",\"grade\":\"%s\",\"owned\":%s,\"usedGym\":%s}",
                      g ? "," : "", CMP_GYMS[g].id, CMP_GYMS[g].label, CMP_GYMS[g].area,
                      CMP_GYMS[g].confirmed ? "confirmed" : "likely", owned[g] ? "true" : "false",
                      cv_truthy(cst_value(st, J("gymused"), CMP_GYMS[g].used, CST_STORY)) ? "true" : "false");
    }
    cval c = cst_value(st, J("gymmembershipowned"), 0, CST_STORY);
    gj_buf_printf(o, "],\"owned\":%d,\"counter\":{\"label\":\"GYM MEMBERSHIPS PURCHASED\",\"value\":%lld,\"of\":8}}", cnt, c.i);
    cst_free(st);
    return 0;
}

/* ================================================================ meditation spots (activities.py) */
int cmp_activities_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    uint32_t ids[64];
    size_t ni = 0;
    jv want = jv_get(ch, "spots");
    if (!want.ok || jv_str_eq(want, "all")) { for (int i = 0; i < CMP_MED_SPOTS_N; i++) ids[ni++] = CMP_MED_SPOTS[i]; }
    else {
        int k = jv_kind(want);
        if (k != JV_ARR && k != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
        size_t m = jv_len(want);
        for (size_t i = 0; i < m && ni < 64; i++) {
            uint32_t h;
            if (k == JV_ARR) {
                if (jv_hexid(jv_at(want, i), &h) < 0) return cmp_fail(err, err_sz, "bad_request");
            } else {                               /* iterating a dict gives its keys */
                char key[64];
                jv v;
                if (jv_member_at(want, i, key, sizeof key, &v) < 0) return cmp_fail(err, err_sz, "bad_request");
                const char *p = (key[0] == '0' && (key[1] == 'x' || key[1] == 'X')) ? key + 2 : key;
                char *e;
                h = (uint32_t)strtoull(p, &e, 16);
                if (e == p || *e) return cmp_fail(err, err_sz, "bad_request");
            }
            if (!in_u32(CMP_MED_SPOTS, CMP_MED_SPOTS_N, h)) return cmp_fail(err, err_sz, "unknown_spot");
            ids[ni++] = h;
        }
    }
    jv cj = jv_get(ch, "character");
    uint32_t owner = J("charlucia");
    if (cj.ok) {
        if (jv_str_eq(cj, "lucia")) owner = J("charlucia");
        else if (jv_str_eq(cj, "jason")) owner = J("charjason");
        else return cmp_fail(err, err_sz, "bad_request");
    }
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    cstats *st = NULL;
    uint8_t *ct = NULL;
    int rc = -1;
    uint32_t newids[64];
    size_t nn = 0;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    for (size_t i = 0; i < ni; i++) {
        int dup = 0;
        for (size_t k = 0; k < i; k++) if (ids[k] == ids[i]) dup = 1;
        if (dup) continue;
        if (!cst_row(st, 0xa74bee3du, ids[i], CST_STORY, NULL, NULL, NULL)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (!cv_truthy(cst_value(st, 0xa74bee3du, ids[i], CST_STORY))) newids[nn++] = ids[i];
    }
    if (!nn) { rc = 0; goto out; }
    for (size_t i = 0; i < nn; i++) cst_set(st, 0xa74bee3du, newids[i], CST_STORY, cv_bool(1));
    cval u = cst_value(st, J("uniquemeditations"), 0, CST_STORY), tt = cst_value(st, J("totalmeditations"), 0, CST_STORY),
         c = cst_value(st, J("totalmeditations"), 0, owner);
    if (u.k == CV_NONE || tt.k == CV_NONE || c.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    cst_set(st, J("uniquemeditations"), 0, CST_STORY, cv_int(u.i + (long long)nn));
    cst_set(st, J("totalmeditations"), 0, CST_STORY, cv_int(tt.i + (long long)nn));
    cst_set(st, J("totalmeditations"), 0, owner, cv_int(c.i + (long long)nn));
    cst_set(st, CMP_TP, J("uniquemeditations"), CST_STORY, cv_float(cmp_pct32(u.i + (long long)nn, 15)));
    cmp_refresh_overall(st);
    cmp_log(log, "completion.activities: %zu meditation spots completed", nn);
    {
        const uint8_t *t;
        size_t n, on = 0;
        if (cs_text(&s, CMP_SEC_CHALLENGES, &t, &n, err, err_sz) < 0) goto out;
        cmp_track_t tr[2] = {{J("totalmeditations"), 0, CST_STORY, tt.i, tt.i + (long long)nn},
                             {J("uniquemeditations"), 0, CST_STORY, u.i, u.i + (long long)nn}};
        if (cmp_track_scores(t, n, tr, 2, &ct, &on, err, err_sz) < 0) goto out;
        if (ct && cs_set(&s, CMP_SEC_CHALLENGES, ct, on, err, err_sz) < 0) goto out;
    }
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    free(ct);
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_activities(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int ss = gjsav_find(j, SEC_STATS);
    if (ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    gj_buf_puts(o, "{\"spots\":[");
    int done = 0;
    for (int i = 0; i < CMP_MED_SPOTS_N; i++) {
        int present = cst_row(st, 0xa74bee3du, CMP_MED_SPOTS[i], CST_STORY, NULL, NULL, NULL);
        int d = present && cv_truthy(cst_value(st, 0xa74bee3du, CMP_MED_SPOTS[i], CST_STORY));
        done += d;
        gj_buf_printf(o, "%s{\"id\":\"%08x\",\"n\":%d,\"label\":\"Meditation spot %d\",\"present\":%s,\"done\":%s}", i ? "," : "",
                      CMP_MED_SPOTS[i], i + 1, i + 1, present ? "true" : "false", d ? "true" : "false");
    }
    cval u = cst_value(st, J("uniquemeditations"), 0, CST_STORY);
    gj_buf_printf(o, "],\"done\":%d,\"total\":%d,\"checklist\":{\"label\":\"MEDITATION SPOTS COMPLETED\",\"value\":%lld,\"of\":15}}",
                  done, CMP_MED_SPOTS_N, u.i);
    cst_free(st);
    return 0;
}

/* ================================================================ optional tasks (tasks.py, counter only) */
int cmp_tasks_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (!jv_is_true(jv_get(ch, "counter_only"))) return cmp_fail(err, err_sz, "counter_only_required");
    csave s;
    cstats *st = NULL;
    int rc = -1;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    cval cur = cst_value(st, J("sidetaskscompleted"), 0, CST_STORY);
    if (cur.k == CV_NONE || cst_value(st, CMP_TP, J("optionaltasks"), CST_STORY).k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (cur.i < CMP_TASKS_THRESHOLD) cst_set(st, J("sidetaskscompleted"), 0, CST_STORY, cv_int(CMP_TASKS_THRESHOLD));
    cst_set(st, CMP_TP, J("optionaltasks"), CST_STORY,
            cv_float(cmp_tasks_percent(cur.i > CMP_TASKS_THRESHOLD ? cur.i : CMP_TASKS_THRESHOLD)));
    if (cmp_refresh_overall(st)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    int r = cst_commit(st, &s, err, err_sz);
    if (r < 0) goto out;
    if (r > 0) {
        if (cs_build(&s, err, err_sz) < 0) goto out;
        cmp_log(log, "completion.tasks: optional tasks counter set (counter only)");
    }
    rc = 0;
out:
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_tasks(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int ss = gjsav_find(j, SEC_STATS);
    if (ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    csave s;
    memset(&s, 0, sizeof s);
    s.j = j;
    s.n = j->n;
    s.txt = calloc(j->n ? j->n : 1, sizeof *s.txt);
    s.len = calloc(j->n ? j->n : 1, sizeof *s.len);
    uint32_t *ids = NULL;
    int *types = NULL;
    size_t nr = 0;
    int records = 0;
    if (s.txt && s.len && cmp_completion_records(&s, &ids, &types, &nr) == 0)
        for (size_t i = 0; i < nr; i++) records += types[i] == 2 || types[i] == 3;
    free(ids);
    free(types);
    free(s.txt);
    free(s.len);
    cval c = cst_value(st, J("sidetaskscompleted"), 0, CST_STORY);
    gj_buf_printf(o, "{\"checklist\":{\"label\":\"OPTIONAL TASKS COMPLETED\",\"value\":%lld,\"of\":100},\"records\":%d,"
                     "\"threshold\":%d,\"counterOnly\":{\"experimental\":true}}", c.i, records, CMP_TASKS_THRESHOLD);
    cst_free(st);
    return 0;
}

/* ================================================================ robberies */
#define FULLYHIT 0x85209c63u
#define R_HIT 0x80000
#define R_FULL 0x80
#define R_TILLS 0x200
#define R_SAFE 0x400
#define R_VAULT 0x800
#define DUTCH_COURAGE 0xcbcf59ddu

static int rtype_of(const char *k) {
    for (int i = 0; i < CMP_RTYPES_N; i++) if (!strcmp(CMP_RTYPES[i].key, k)) return i;
    return -1;
}

static const cmp_rloc_t *rloc(uint32_t h) {
    for (int i = 0; i < CMP_RLOCS_N; i++) if (CMP_RLOCS[i].hash == h) return &CMP_RLOCS[i];
    return NULL;
}

/* robberies._ids */
static int r_ids(jv x, int allowed /* 0 writable, 1 banks */, const char *code, uint32_t *out, size_t *n,
                 char *err, size_t err_sz) {
    if (jv_kind(x) != JV_ARR && jv_kind(x) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    if (jv_kind(x) == JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    size_t k = jv_len(x);
    for (size_t i = 0; i < k; i++) {
        uint32_t h;
        if (jv_hexid(jv_at(x, i), &h) < 0) return cmp_fail(err, err_sz, "bad_request");
        const cmp_rloc_t *l = rloc(h);
        int ok = allowed == 0 ? (l && CMP_RTYPES[l->type].writable) : in_u32(CMP_R_BANKS, CMP_R_BANKS_N, h);
        if (!ok) return cmp_fail(err, err_sz, (!strcmp(code, "unknown_location") && l) ? "not_offered" : code);
        if (!in_u32(out, *n, h)) out[(*n)++] = h;
    }
    return 0;
}

static int r_vaults(jv v, uint32_t *out, size_t *n, char *err, size_t err_sz) {
    if (jv_kind(v) == JV_STR) {
        if (jv_str_eq(v, "likely") || jv_str_eq(v, "large")) { for (int i = 0; i < CMP_R_VAULT_LIKELY_N; i++) out[(*n)++] = CMP_R_VAULT_LIKELY[i]; return 0; }
        if (jv_str_eq(v, "known")) { for (int i = 0; i < CMP_R_VAULT_KNOWN_N; i++) out[(*n)++] = CMP_R_VAULT_KNOWN[i]; return 0; }
        return cmp_fail(err, err_sz, "bad_request");
    }
    return r_ids(v, 1, "unknown_bank", out, n, err, err_sz);
}

typedef struct { uint32_t h; int flags; } rwant;

int cmp_robberies_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    uint32_t full[256], vault[64];
    size_t nf = 0, nv = 0;
    if (jv_get(ch, "locations").ok) {
        if (r_ids(jv_get(ch, "locations"), 0, "unknown_location", full, &nf, err, err_sz) < 0) return -1;
        jv v = jv_get(ch, "vaults");
        if (v.ok && jv_kind(v) != JV_NULL && !jv_str_eq(v, "none"))
            if (r_vaults(v, vault, &nv, err, err_sz) < 0) return -1;
    } else {
        jv vaults = jv_get(ch, "vaults"), lines = jv_get(ch, "lines"), stick = jv_get(ch, "stickups");
        int sel[8] = {0};
        if (!lines.ok || jv_str_eq(lines, "all")) for (int i = 0; i < CMP_RLINES_N; i++) sel[i] = 1;
        else {
            if (jv_kind(lines) != JV_ARR) return cmp_fail(err, err_sz, jv_kind(lines) == JV_STR || jv_kind(lines) == JV_OBJ ? "unknown_line" : "bad_request");
            size_t k = jv_len(lines);
            for (size_t i = 0; i < k; i++) {
                char b[32];
                int f = -1;
                if (jv_str(jv_at(lines, i), b, sizeof b) == 0)
                    for (int q = 0; q < CMP_RLINES_N; q++) if (!strcmp(CMP_RLINES[q].key, b)) f = q;
                if (f < 0) return cmp_fail(err, err_sz, "unknown_line");
                sel[f] = 1;
            }
        }
        int liquor = 0;
        if (stick.ok) {
            if (jv_str_eq(stick, "convenience_liquor")) liquor = 1;
            else if (!jv_str_eq(stick, "convenience")) return cmp_fail(err, err_sz, "bad_request");
        }
        unsigned types = 0;
        for (int q = 0; q < CMP_RLINES_N; q++) if (sel[q]) types |= CMP_RLINES[q].types;
        int stickups_i = -1, vaults_i = -1;
        for (int q = 0; q < CMP_RLINES_N; q++) {
            if (!strcmp(CMP_RLINES[q].key, "stickups")) stickups_i = q;
            if (!strcmp(CMP_RLINES[q].key, "vaults")) vaults_i = q;
        }
        if (sel[stickups_i] && liquor) types |= 1u << rtype_of("liquor");
        for (int i = 0; i < CMP_RLOCS_N; i++) if (types & (1u << CMP_RLOCS[i].type)) full[nf++] = CMP_RLOCS[i].hash;
        if (sel[vaults_i]) {
            if (vaults.ok && (jv_kind(vaults) == JV_NULL || jv_str_eq(vaults, "none"))) return cmp_fail(err, err_sz, "bad_request");
            if (!vaults.ok) { for (int i = 0; i < CMP_R_VAULT_LIKELY_N; i++) vault[nv++] = CMP_R_VAULT_LIKELY[i]; }
            else if (r_vaults(vaults, vault, &nv, err, err_sz) < 0) return -1;
        }
    }
    rwant want[300];
    size_t nw = 0;
    for (size_t i = 0; i < nf + nv; i++) {
        uint32_t h = i < nf ? full[i] : vault[i - nf];
        int add = i < nf ? (CMP_RTYPES[rloc(h)->type].job ? (R_HIT | R_FULL | R_TILLS | R_SAFE) : (R_HIT | R_FULL)) : (R_HIT | R_VAULT);
        size_t k;
        for (k = 0; k < nw; k++) if (want[k].h == h) break;
        if (k == nw) { want[nw].h = h; want[nw].flags = 0; nw++; }
        want[k].flags |= add;
    }
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t;
    size_t n;
    cstats *st = NULL;
    int rc = -1;
    sedit *ed = NULL;
    ctext nt = {0}, app = {0};
    if (cs_text(&s, CMP_SEC_DISCOVERY, &t, &n, err, err_sz) < 0) goto out;
    /* _flagstate */
    char ks[16], kfs[16], kn[16], kf[16];
    cmp_key(kfs, J("FlagState"));
    cmp_key(kn, J("Name"));
    cmp_key(kf, J("StateFlags"));
    gj_span arr;
    if (sj_walk(t, n, &arr, CMP_CODE, cmp_key(ks, CMP_SEC_DISCOVERY), kfs, (const char *)NULL) < 0 || t[arr.s] != '[') {
        cmp_fail(err, err_sz, "layout_changed");
        goto out;
    }
    typedef struct { uint32_t h; gj_span f; long long v; } fsent;
    fsent *fs = NULL;
    size_t nfs = 0, cfs = 0;
    {
        sj_it it;
        gj_span e;
        sj_arr(&it, t, n, arr.s);
        int r;
        while ((r = sj_arr_next(&it, &e)) == 1) {
            gj_span nv2 = {0, 0}, fv = {0, 0};
            int hn = 0, hf = 0;
            sj_it mi;
            sj_mem m;
            if (sj_obj(&mi, t, n, e.s) < 0) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
            int rr;
            while ((rr = sj_obj_next(&mi, &m)) == 1) {
                if (sj_key_is(t, &m, kn)) { nv2.s = m.vs; nv2.e = m.ve; hn = 1; }
                else if (sj_key_is(t, &m, kf)) { fv.s = m.vs; fv.e = m.ve; hf = 1; }
            }
            uint32_t h;
            if (rr < 0 || !hn || !hf || t[nv2.s] != '{' || sj_hexval(t, n, nv2.s, &h) < 0) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
            int digits = fv.e > fv.s;
            for (size_t q = fv.s; q < fv.e; q++) if (t[q] < '0' || t[q] > '9') digits = 0;
            int dup = 0;
            for (size_t q = 0; q < nfs; q++) if (fs[q].h == h) dup = 1;
            if (!digits || dup) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
            if (nfs == cfs) {
                cfs = cfs ? cfs * 2 : 256;
                fsent *p = realloc(fs, cfs * sizeof *p);
                if (!p) { free(fs); cmp_fail(err, err_sz, "out of memory"); goto out; }
                fs = p;
            }
            long long v;
            sj_tok_ll(t, fv, &v);
            fs[nfs].h = h; fs[nfs].f = fv; fs[nfs].v = v; nfs++;
        }
        if (r < 0) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
    }
    if (cst_open(&s, &st, err, err_sz) < 0) { free(fs); goto out; }
    int new_hit = 0, new_full[16] = {0}, new_vault[16] = {0}, new_tills[16] = {0}, new_safes[16] = {0};
    int ofull[16], nofull = 0, ovault[16], novault = 0, otills[16], notills = 0, osafes[16], nosafes = 0;
    ed = calloc(nw + 2, sizeof *ed);
    size_t ne = 0;
    int nlog = 0, appends = 0;
    for (int i = 0; i < CMP_RLOCS_N; i++) {
        uint32_t h = CMP_RLOCS[i].hash;
        int wf = -1;
        for (size_t k = 0; k < nw; k++) if (want[k].h == h) wf = want[k].flags;
        if (wf < 0) continue;
        fsent *e = NULL;
        for (size_t q = 0; q < nfs; q++) if (fs[q].h == h) e = &fs[q];
        long long cur = e ? e->v : 0, nvv = cur | wf;
        if (nvv == cur && e) continue;
        int ty = CMP_RLOCS[i].type;
#define BUMPT(arr, ord, nord) do { if (!arr[ty]) ord[nord++] = ty; arr[ty]++; } while (0)
        if (!(cur & R_HIT)) new_hit++;
        if ((nvv & R_FULL) && !(cur & R_FULL)) BUMPT(new_full, ofull, nofull);
        if ((nvv & R_VAULT) && !(cur & R_VAULT)) BUMPT(new_vault, ovault, novault);
        if ((nvv & R_TILLS) && !(cur & R_TILLS)) BUMPT(new_tills, otills, notills);
        if ((nvv & R_SAFE) && !(cur & R_SAFE)) BUMPT(new_safes, osafes, nosafes);
        if (!e) {
            ct_printf(&app, "%s{\"%s\":{\"$data\":\"0x%08x\"},\"%s\":%lld}", appends ? "," : "", kn, h, kf, nvv);
            appends++;
        } else {
            ed[ne].a = e->f.s; ed[ne].z = e->f.e; ed[ne].tok = NULL;
            snprintf(ed[ne].buf, sizeof ed[ne].buf, "%lld", nvv);
            ne++;
        }
        nlog++;
        cmp_log(log, "completion.robberies: %s 0x%llx -> 0x%llx", CMP_RLOCS[i].label, (unsigned long long)cur, (unsigned long long)nvv);
    }
    /* _dc_miscounted, before any counter moves */
    int dc_fix = 0;
    {
        int dc_wanted = 0;
        for (size_t k = 0; k < nw; k++) if (want[k].h == DUTCH_COURAGE) dc_wanted = 1;
        fsent *e = NULL;
        for (size_t q = 0; q < nfs; q++) if (fs[q].h == DUTCH_COURAGE) e = &fs[q];
        if (dc_wanted && e && (e->v & R_FULL)) {
            cval liq = cst_value(st, FULLYHIT, CMP_RTYPES[rtype_of("liquor")].qual, CST_STORY);
            cval conv = cst_value(st, FULLYHIT, CMP_RTYPES[rtype_of("convenience")].qual, CST_STORY);
            int fullc = 0;
            for (int i = 0; i < CMP_RLOCS_N; i++) {
                if (CMP_RLOCS[i].type != rtype_of("liquor")) continue;
                for (size_t q = 0; q < nfs; q++) if (fs[q].h == CMP_RLOCS[i].hash && (fs[q].v & R_FULL)) fullc++;
            }
            dc_fix = liq.k != CV_NONE && conv.k != CV_NONE && conv.i >= 1 && liq.i == fullc - 1;
        }
    }
    if (!nlog && !dc_fix) { free(fs); rc = 0; goto out; }
#define BUMP(b, q, add) do { cval _c = cst_value(st, (b), (q), CST_STORY); \
        if (_c.k == CV_NONE) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; } \
        cst_set(st, (b), (q), CST_STORY, cv_int(_c.i + (add))); } while (0)
    if (new_hit) BUMP(FULLYHIT, 0, new_hit);
    {
        uint32_t lq[8];
        int ln[8], nl = 0;
        for (int k = 0; k < nofull; k++) {
            int ty = ofull[k];
            BUMP(FULLYHIT, CMP_RTYPES[ty].qual, new_full[ty]);
            int f = -1;
            for (int q = 0; q < nl; q++) if (lq[q] == CMP_RTYPES[ty].line_qual) f = q;
            if (f < 0) { f = nl++; lq[f] = CMP_RTYPES[ty].line_qual; ln[f] = 0; }
            ln[f] += new_full[ty];
        }
        for (int q = 0; q < nl; q++) BUMP(FULLYHIT, lq[q], ln[q]);
    }
    if (dc_fix) {
        BUMP(FULLYHIT, CMP_RTYPES[rtype_of("convenience")].qual, -1);
        BUMP(FULLYHIT, CMP_RTYPES[rtype_of("liquor")].qual, 1);
        cmp_log(log, "completion.robberies: Dutch Courage counted as a liquor store");
    }
    if (novault) {
        int total = 0;
        for (int k = 0; k < novault; k++) {
            int ty = ovault[k];
            BUMP(J("robbedvaultsunique"), CMP_RTYPES[ty].qual, new_vault[ty]);
            BUMP(J("robbedvaults"), CMP_RTYPES[ty].qual, new_vault[ty]);
            total += new_vault[ty];
        }
        BUMP(J("robbedvaultsunique"), 0, total);
        BUMP(J("robbedvaults"), 0, total);
    }
    for (int pass = 0; pass < 2; pass++) {
        int *added = pass ? new_safes : new_tills, *ord = pass ? osafes : otills, nord = pass ? nosafes : notills;
        uint32_t uniq = J(pass ? "robbedsafesunique" : "robbedtillsunique"), plain = J(pass ? "robbedsafes" : "robbedtills");
        if (!nord) continue;
        long long raised = 0, sum = 0;
        for (int k = 0; k < nord; k++) {
            int ty = ord[k];
            uint32_t q = CMP_RTYPES[ty].qual;
            BUMP(uniq, q, added[ty]);
            long long u = cst_value(st, uniq, q, CST_STORY).i;
            cval p = cst_value(st, plain, q, CST_STORY);
            if (p.k == CV_NONE) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
            if (p.i < u) { cst_set(st, plain, q, CST_STORY, cv_int(u)); raised += u - p.i; }
            sum += added[ty];
        }
        BUMP(uniq, 0, sum);
        if (raised) BUMP(plain, 0, raised);
    }
    for (int q = 0; q < CMP_RLINES_N; q++) {
        const cmp_rline_t *L = &CMP_RLINES[q];
        if (!L->pq) continue;
        cval cnt = cst_value(st, L->base, L->qual, CST_STORY);
        if (!cst_row(st, CMP_TP, L->pq, CST_STORY, NULL, NULL, NULL) || cnt.k == CV_NONE) { free(fs); cmp_fail(err, err_sz, "layout_changed"); goto out; }
        cst_set(st, CMP_TP, L->pq, CST_STORY, cv_float(cmp_pct32(cnt.i, L->total)));
    }
    cmp_refresh_overall(st);
    if (appends) {
        ctext w = {0};
        if (nfs) ct_put(&w, ",", 1);
        ct_put(&w, app.p, app.n);
        ed[ne].a = arr.e - 1; ed[ne].z = arr.e - 1; ed[ne].tok = NULL;
        /* the append can be long: splice it after the sorted edits */
        if (apply_sedits(t, n, ed, ne, &nt, err, err_sz) < 0) { ct_free(&w); free(fs); goto out; }
        /* arr.e - 1 is the last position; no other edit lies after it */
        size_t close = arr.e - 1;
        size_t shift = nt.n - n;           /* edits before close changed the length by this much */
        if (ct_splice(&nt, close + shift, close + shift, w.p, w.n) < 0) { ct_free(&w); free(fs); goto out; }
        ct_free(&w);
    } else if (apply_sedits(t, n, ed, ne, &nt, err, err_sz) < 0) { free(fs); goto out; }
    free(fs);
    if (cs_set(&s, CMP_SEC_DISCOVERY, nt.p, nt.n, err, err_sz) < 0) goto out;
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
#undef BUMP
#undef BUMPT
    ct_free(&nt);
    ct_free(&app);
    free(ed);
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_robberies(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int ss = gjsav_find(j, SEC_STATS);
    if (ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    gj_buf_puts(o, "{\"lines\":[");
    for (int q = 0; q < CMP_RLINES_N; q++) {
        const cmp_rline_t *L = &CMP_RLINES[q];
        cval v = cst_value(st, L->base, L->qual, CST_STORY);
        gj_buf_printf(o, "%s{\"key\":\"%s\",\"label\":\"", q ? "," : "", L->key);
        gj_buf_esc(o, L->label);
        gj_buf_printf(o, "\",\"value\":%lld,\"of\":%d,\"done\":%s,\"where\":\"%s\"}", v.i, L->total,
                      v.k != CV_NONE && v.i >= L->total ? "true" : "false", L->pq ? "100% checklist" : "Robberies page");
    }
    gj_buf_puts(o, "],\"vaultSets\":[\"likely\",\"known\",\"none\"],\"stickups\":[\"convenience\",\"convenience_liquor\"]}");
    cst_free(st);
    return 0;
}

/* ================================================================ fencing */
#define LME 0xd5188146u

static int fence_ok(const cmp_fline_t *L, const char *f) {
    for (int b = 0; b < 5; b++) if (L->buyers[b] && !strcmp(L->buyers[b], f)) return 1;
    return 0;
}

static const char *default_fence(const cstats *st, const cmp_fline_t *L) {
    const char *best = NULL;
    long long bv = 0;
    for (int b = 0; b < 5 && L->buyers[b]; b++) {
        cval v = cst_value(st, LME, L->qual, J(L->buyers[b]));
        long long x = v.k == CV_NONE ? 0 : v.i;
        if (!best || x > bv) { best = L->buyers[b]; bv = x; }
    }
    return best;
}

typedef struct { uint32_t b, q, o; long long d; } fdelta;

int cmp_fencing_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    int sel[4] = {0};
    jv lines = jv_get(ch, "lines");
    if (!lines.ok || jv_str_eq(lines, "all")) for (int i = 0; i < CMP_FLINES_N; i++) sel[i] = 1;
    else {
        if (jv_kind(lines) != JV_ARR) return cmp_fail(err, err_sz, jv_kind(lines) == JV_STR || jv_kind(lines) == JV_OBJ ? "unknown_line" : "bad_request");
        size_t k = jv_len(lines);
        for (size_t i = 0; i < k; i++) {
            char b[32];
            int f = -1;
            if (jv_str(jv_at(lines, i), b, sizeof b) == 0)
                for (int q = 0; q < CMP_FLINES_N; q++) if (!strcmp(CMP_FLINES[q].key, b)) f = q;
            if (f < 0) return cmp_fail(err, err_sz, "unknown_line");
            sel[f] = 1;
        }
    }
    jv cj = jv_get(ch, "character");
    const char *owner = "charlucia";
    if (cj.ok) {
        if (jv_str_eq(cj, "lucia")) owner = "charlucia";
        else if (jv_str_eq(cj, "jason")) owner = "charjason";
        else return cmp_fail(err, err_sz, "bad_request");
    }
    jv fences = jv_get(ch, "fences");
    if (jv_truthy(fences)) {
        if (jv_kind(fences) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
        size_t k = jv_len(fences);
        for (size_t i = 0; i < k; i++) {
            char key[32];
            jv v;
            int f = -1;
            if (jv_member_at(fences, i, key, sizeof key, &v) < 0) return cmp_fail(err, err_sz, "bad_request");
            for (int q = 0; q < CMP_FLINES_N; q++) if (!strcmp(CMP_FLINES[q].key, key)) f = q;
            if (f < 0) return cmp_fail(err, err_sz, "bad_request");
        }
    }
    csave s;
    cstats *st = NULL;
    uint8_t *ct = NULL;
    int rc = -1;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    /* the sales: (line, dollars, fence) */
    int sl[4], ns = 0;
    long long sd[4];
    char sf[4][32];
    for (int q = 0; q < CMP_FLINES_N; q++) {
        if (!sel[q]) continue;
        cval cur = cst_value(st, LME, CMP_FLINES[q].qual, CST_STORY);
        if (cur.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (cur.i < CMP_FLINES[q].total) {
            jv fv = jv_get(fences, CMP_FLINES[q].key);
            char b[32] = "";
            if (jv_truthy(fv)) {
                if (jv_str(fv, b, sizeof b) < 0) { cmp_fail(err, err_sz, "unknown_fence"); goto out; }
            } else snprintf(b, sizeof b, "%s", default_fence(st, &CMP_FLINES[q]));
            sl[ns] = q;
            sd[ns] = CMP_FLINES[q].total - cur.i;
            snprintf(sf[ns], sizeof sf[ns], "%s", b);
            ns++;
        }
    }
    if (!ns) { rc = 0; goto out; }
    fdelta dl[64];
    int nd = 0;
#define ADD(B, Q, O, D) do { uint32_t _b = (B), _q = (Q), _o = (O); int _f = -1; \
        for (int _k = 0; _k < nd; _k++) if (dl[_k].b == _b && dl[_k].q == _q && dl[_k].o == _o) _f = _k; \
        if (_f < 0) { _f = nd++; dl[_f].b = _b; dl[_f].q = _q; dl[_f].o = _o; dl[_f].d = 0; } dl[_f].d += (D); } while (0)
    for (int k = 0; k < ns; k++) {
        const cmp_fline_t *L = &CMP_FLINES[sl[k]];
        if (!fence_ok(L, sf[k])) { cmp_fail(err, err_sz, "unknown_fence"); goto out; }
        uint32_t own3[3] = {CST_STORY, J(owner), J(sf[k])};
        for (int x = 0; x < 3; x++) { ADD(LME, L->qual, own3[x], sd[k]); ADD(LME, J("soldfence"), own3[x], sd[k]); }
        for (int x = 0; x < 2; x++) { ADD(LME, 0, own3[x], sd[k]); ADD(LME, J("buckme"), own3[x], sd[k]); }
        if (!strcmp(L->key, "vehicles")) { ADD(J("fenced"), J("vehicle"), CST_STORY, 1); ADD(J("fenced"), J("vehicle"), J(sf[k]), 1); }
        cmp_log(log, "completion.fencing: %s sale of $%lld to %s", L->label, sd[k], sf[k]);
    }
#undef ADD
    long long olds[64];
    for (int k = 0; k < nd; k++) {
        cval cur = cst_value(st, dl[k].b, dl[k].q, dl[k].o);
        if (cur.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        olds[k] = cur.i;
        cst_set(st, dl[k].b, dl[k].q, dl[k].o, cv_int(cur.i + dl[k].d));
    }
    for (int k = 0; k < ns; k++) {
        const cmp_fline_t *L = &CMP_FLINES[sl[k]];
        if (!cst_row(st, CMP_TP, L->qual, CST_STORY, NULL, NULL, NULL)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        cst_set(st, CMP_TP, L->qual, CST_STORY, cv_float(cmp_pct32(cst_value(st, LME, L->qual, CST_STORY).i, L->total)));
    }
    cmp_refresh_overall(st);
    {
        cmp_track_t tr[64];
        size_t nt = 0;
        for (int k = 0; k < nd; k++) {
            if (dl[k].o != CST_STORY) continue;
            tr[nt].base = dl[k].b; tr[nt].item = dl[k].q; tr[nt].scope = CST_STORY;
            tr[nt].old = olds[k]; tr[nt].now = olds[k] + dl[k].d;
            nt++;
        }
        const uint8_t *t;
        size_t n, on = 0;
        if (cs_text(&s, CMP_SEC_CHALLENGES, &t, &n, err, err_sz) < 0) goto out;
        if (cmp_track_scores(t, n, tr, nt, &ct, &on, err, err_sz) < 0) goto out;
        if (ct && cs_set(&s, CMP_SEC_CHALLENGES, ct, on, err, err_sz) < 0) goto out;
    }
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    free(ct);
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_fencing(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int ss = gjsav_find(j, SEC_STATS);
    if (ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    gj_buf_puts(o, "{\"lines\":[");
    for (int q = 0; q < CMP_FLINES_N; q++) {
        const cmp_fline_t *L = &CMP_FLINES[q];
        cval v = cst_value(st, LME, L->qual, CST_STORY);
        gj_buf_printf(o, "%s{\"key\":\"%s\",\"label\":\"%s\",\"value\":%lld,\"of\":%d,\"missing\":%lld,\"defaultFence\":\"%s\",\"buyers\":[",
                      q ? "," : "", L->key, L->label, v.i, L->total, v.i < L->total ? L->total - v.i : 0, default_fence(st, L));
        for (int b = 0; b < 5 && L->buyers[b]; b++) gj_buf_printf(o, "%s\"%s\"", b ? "," : "", L->buyers[b]);
        gj_buf_printf(o, "],\"done\":%s}", v.i >= L->total ? "true" : "false");
    }
    gj_buf_puts(o, "]}");
    cst_free(st);
    return 0;
}

/* ================================================================ hoops */
#define SEC_TABLES 0xe4fcc5fau

static uint32_t hoop_h(int n) {
    char b[32];
    snprintf(b, sizeof b, "basketballhoop%d", n);
    return J(b);
}

typedef struct { gj_span obj; gj_span inner; gj_span *toks; size_t n; } tcol;

static int hoop_table(const uint8_t *t, size_t n, tcol cols[3], char *err, size_t err_sz) {
    char ks[16], ku[16], kk[16], kt[16], kf[16];
    cmp_key(ku, J("UniqueCollectibles"));
    cmp_key(kk, J("keys"));
    cmp_key(kt, J("timestampsSec"));
    cmp_key(kf, J("stateFlags"));
    memset(cols, 0, 3 * sizeof *cols);
    gj_span u;
    if (sj_walk(t, n, &u, CMP_CODE, cmp_key(ks, SEC_TABLES), ku, (const char *)NULL) < 0) return cmp_fail(err, err_sz, "layout_changed");
    sj_it it;
    sj_mem m;
    if (sj_obj(&it, t, n, u.s) < 0) return cmp_fail(err, err_sz, "layout_changed");
    int r, got = 0;
    while ((r = sj_obj_next(&it, &m)) == 1) {
        int c = sj_key_is(t, &m, kk) ? 0 : sj_key_is(t, &m, kt) ? 1 : sj_key_is(t, &m, kf) ? 2 : -1;
        if (c < 0) continue;
        free(cols[c].toks);
        int has;
        cols[c].obj.s = m.vs;
        cols[c].obj.e = m.ve;
        if (sj_typed(t, n, m.vs, &has, &cols[c].inner, &cols[c].toks, &cols[c].n) < 0) goto bad;
        got |= 1 << c;
    }
    if (r < 0 || got != 7 || cols[0].n != cols[1].n || cols[1].n != cols[2].n) goto bad;
    return 0;
bad:
    for (int c = 0; c < 3; c++) free(cols[c].toks);
    return cmp_fail(err, err_sz, "layout_changed");
}

static int hoop_index(const uint8_t *t, const tcol *keys, int n) {
    uint32_t h = hoop_h(n);
    int at = -1;
    for (size_t i = 0; i < keys->n; i++) {
        long long v;
        if (sj_tok_ll(t, keys->toks[i], &v) == 0 && (uint32_t)v == h) at = (int)i;   /* the last one wins */
    }
    return at;
}

static int hoops_complete_map(gjsav_t *j, const int scored[100], gj_buf *log, char *err, size_t err_sz) {
    uint32_t todo[8];
    size_t nt = 0;
    if (gjsav_find(j, CMP_SEC_DISCOVERY) < 0) return 0;
    for (int k = 0; k < CMP_HOOP_COUNTIES_N; k++) {
        int ci = CMP_HOOP_MAP_ORDER[k];
        uint32_t cat = CMP_HOOP_COUNTIES[ci].category;
        int st = cmp_disc_collectible_state(j, cat, NULL, NULL);
        if (st == -2) return cmp_fail(err, err_sz, "layout_changed");
        if (!cmp_disc_writable(st, cat)) continue;
        int all = 1;
        for (int h = 0; h < 100; h++) if (CMP_HOOP_COUNTY[h] == ci && !scored[h]) all = 0;
        if (all) todo[nt++] = cat;
    }
    if (!nt) return 0;
    return cmp_disc_complete_collectible(j, todo, nt, log, err, err_sz);
}

int cmp_hoops_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    int pick[100] = {0}, any_pick = 0;
    jv want = jv_get(ch, "hoops");
    if (!want.ok || jv_str_eq(want, "all")) { for (int i = 0; i < 100; i++) pick[i] = 1; any_pick = 1; }
    else {
        if (jv_kind(want) != JV_ARR) return cmp_fail(err, err_sz, "bad_request");
        size_t k = jv_len(want);
        for (size_t i = 0; i < k; i++) {
            jv x = jv_at(want, i);
            long long v;
            if (jv_kind(x) == JV_STR) { char b[24]; jv_str(x, b, sizeof b); char *e; v = strtoll(b, &e, 10); if (e == b || *e) return cmp_fail(err, err_sz, "bad_request"); }
            else if (jv_kind(x) == JV_BOOL) v = jv_is_true(x);
            else if (jv_kind(x) == JV_FLOAT) { double d; int ii; g6_tok_num(x.t, x.v, &d, &ii, NULL); v = (long long)d; }
            else if (jv_ll(x, &v) < 0) return cmp_fail(err, err_sz, "bad_request");
            if (v < 0 || v >= 100) return cmp_fail(err, err_sz, "unknown_hoop");
            pick[v] = 1;
            any_pick = 1;
        }
    }
    (void)any_pick;
    jv cc = jv_get(ch, "county_counters"), mp = jv_get(ch, "map"), sc = jv_get(ch, "scored"), sh = jv_get(ch, "shots"),
       er = jv_get(ch, "eris");
    int skip_county = 0, map_skip = 0, shots_skip = 0, eris = 1;
    if (cc.ok) { if (jv_str_eq(cc, "skip")) skip_county = 1; else if (!jv_str_eq(cc, "update")) return cmp_fail(err, err_sz, "bad_request"); }
    if (mp.ok) { if (jv_str_eq(mp, "skip")) map_skip = 1; else if (!jv_str_eq(mp, "complete")) return cmp_fail(err, err_sz, "bad_request"); }
    int do_score = sc.ok ? jv_truthy(sc) : 1;
    if (sh.ok) { if (jv_str_eq(sh, "skip")) shots_skip = 1; else if (!jv_str_eq(sh, "floor")) return cmp_fail(err, err_sz, "bad_request"); }
    if (er.ok) { if (jv_kind(er) != JV_BOOL) return cmp_fail(err, err_sz, "bad_request"); eris = jv_is_true(er); }
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    cstats *st = NULL;
    cmp_moves moved = {0};
    tcol cols[3];
    memset(cols, 0, sizeof cols);
    int rc = -1, scored[100] = {0}, newf[100] = {0}, news[100] = {0}, nnf = 0, nns = 0;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    uint32_t HF = J("hoopfound"), HS = J("hoopscored"), ALL = J("basketballhoopalllocations");
    for (int h = 0; h < 100; h++) {
        if (pick[h] && !cv_truthy(cst_value_or(st, HF, hoop_h(h), CST_STORY, cv_bool(0)))) { newf[h] = 1; nnf++; }
        if (pick[h] && do_score && !cv_truthy(cst_value_or(st, HS, hoop_h(h), CST_STORY, cv_bool(0)))) { news[h] = 1; nns++; }
        scored[h] = cv_truthy(cst_value_or(st, HS, hoop_h(h), CST_STORY, cv_bool(0))) || news[h];
    }
    int nsc = 0;
    for (int h = 0; h < 100; h++) nsc += scored[h];
    /* _scoring_plan */
    typedef struct { uint32_t b, q; cval v; } extra;
    extra ex[4];
    int nex = 0;
    {
        cval shots = cst_value(st, J("timesscored"), J("basketball"), CST_STORY),
             jump = cst_value(st, J("timesscored"), J("basketballshot"), CST_STORY),
             streak = cst_value(st, J("streakbest"), J("basketballscore"), CST_STORY);
        int isint_s = shots.k == CV_INT || shots.k == CV_BOOL, isint_j = jump.k == CV_INT || jump.k == CV_BOOL,
            isint_k = streak.k == CV_INT || streak.k == CV_BOOL;
        if (!shots_skip && nsc && isint_s && isint_j && shots.i < nsc) {
            long long add = nsc - shots.i;
            ex[nex].b = J("timesscored"); ex[nex].q = J("basketball"); ex[nex].v = cv_int(shots.i + add); nex++;
            ex[nex].b = J("timesscored"); ex[nex].q = J("basketballshot"); ex[nex].v = cv_int(jump.i + add); nex++;
        }
        if (!shots_skip && nsc && isint_k && streak.i < 1) { ex[nex].b = J("streakbest"); ex[nex].q = J("basketballscore"); ex[nex].v = cv_int(1); nex++; }
        cval e = cst_value(st, J("challengescompleted"), J("basketball"), CST_STORY);
        if (eris && nsc >= 100 && e.k == CV_BOOL && !e.i) { ex[nex].b = J("challengescompleted"); ex[nex].q = J("basketball"); ex[nex].v = cv_bool(1); nex++; }
    }
    if (!nnf && !nns && !nex) {
        cst_free(st);
        st = NULL;
        cs_close(&s);
        if (map_skip) return 0;
        return hoops_complete_map(j, scored, log, err, err_sz);
    }
    for (int kind = 0; kind < 2; kind++) {
        uint32_t B = kind ? HS : HF;
        int *nw = kind ? news : newf, cnt = kind ? nns : nnf;
        for (int h = 0; h < 100; h++)
            if (nw[h] && !cst_set(st, B, hoop_h(h), CST_STORY, cv_bool(1))) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (!cnt) continue;
        cval old = cst_value(st, B, ALL, CST_STORY);
        if (old.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
        cst_set(st, B, ALL, CST_STORY, cv_int(old.i + cnt));
        cmp_moves_put(&moved, B, ALL, CST_STORY, old, cst_value(st, B, ALL, CST_STORY));
        if (skip_county) { cmp_log(log, "completion.hoops: county counters skipped"); continue; }
        for (int c = 0; c < CMP_HOOP_COUNTIES_N; c++) {
            int add = 0;
            for (int h = 0; h < 100; h++) if (nw[h] && CMP_HOOP_COUNTY[h] == c) add++;
            if (!add) continue;
            cval o2 = cst_value(st, B, CMP_HOOP_COUNTIES[c].hash, CST_STORY);
            if (o2.k == CV_NONE) { cmp_fail(err, err_sz, "bad_request"); goto out; }
            cst_set(st, B, CMP_HOOP_COUNTIES[c].hash, CST_STORY, cv_int(o2.i + add));
            cmp_moves_put(&moved, B, CMP_HOOP_COUNTIES[c].hash, CST_STORY, o2, cv_int(o2.i + add));
        }
    }
    if (nns) cst_set(st, CMP_TP, ALL, CST_STORY, cv_float(cmp_pct32(cst_value(st, HS, ALL, CST_STORY).i, 90)));
    for (int k = 0; k < nex; k++) {
        cval old = cst_value(st, ex[k].b, ex[k].q, CST_STORY);
        if (!cst_set(st, ex[k].b, ex[k].q, CST_STORY, ex[k].v)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        cmp_moves_put(&moved, ex[k].b, ex[k].q, CST_STORY, old, ex[k].v);
    }
    cmp_refresh_overall(st);
    if (cmp_mirror_into(&s, &moved, err, err_sz) < 0) goto out;
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        /* s.set_text(STATS, txt) happens whatever the log */
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (nns) {
        const uint8_t *t;
        size_t n;
        if (cs_text(&s, SEC_TABLES, &t, &n, err, err_sz) < 0 || hoop_table(t, n, cols, err, err_sz) < 0) goto out;
        int changed = 0;
        char **tok_t = calloc(cols[1].n + 1, sizeof *tok_t), **tok_f = calloc(cols[2].n + 1, sizeof *tok_f);
        for (int h = 0; h < 100; h++) {
            if (!news[h]) continue;
            int i = hoop_index(t, &cols[0], h);
            if (i < 0) { cmp_log(log, "completion.hoops: table entry missing for hoop %d", h); continue; }
            long long tv, fv;
            sj_tok_ll(t, cols[1].toks[i], &tv);
            sj_tok_ll(t, cols[2].toks[i], &fv);
            if (tv == 1 && fv == 5) continue;
            if (tv != 0 || fv != 0) { cmp_log(log, "completion.hoops: table entry kept for hoop %d", h); continue; }
            tok_t[i] = "1";
            tok_f[i] = "5";
            changed = 1;
        }
        if (changed) {
            ctext nt = {0};
            ct_set(&nt, t, n);
            /* the later span first */
            int order[2] = {1, 2};
            if (cols[2].inner.s > cols[1].inner.s) { order[0] = 2; order[1] = 1; }
            for (int oi = 0; oi < 2; oi++) {
                int c = order[oi];
                char **tk = c == 1 ? tok_t : tok_f;
                ctext w = {0};
                for (size_t i = 0; i < cols[c].n; i++) {
                    if (i) ct_put(&w, ",", 1);
                    if (tk[i]) ct_puts(&w, tk[i]);
                    else ct_put(&w, t + cols[c].toks[i].s, cols[c].toks[i].e - cols[c].toks[i].s);
                }
                ct_splice(&nt, cols[c].inner.s, cols[c].inner.e, w.p, w.n);
                ct_free(&w);
            }
            int w = cs_set(&s, SEC_TABLES, nt.p, nt.n, err, err_sz);
            ct_free(&nt);
            if (w < 0) { free(tok_t); free(tok_f); goto out; }
        }
        free(tok_t);
        free(tok_f);
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    cmp_log(log, "completion.hoops: %d found, %d scored", nnf, nns);
    cst_free(st);
    st = NULL;
    cs_close(&s);
    for (int c = 0; c < 3; c++) free(cols[c].toks);
    cmp_moves_free(&moved);
    if (map_skip) return 0;
    return hoops_complete_map(j, scored, log, err, err_sz);
out:
    for (int c = 0; c < 3; c++) free(cols[c].toks);
    cmp_moves_free(&moved);
    cst_free(st);
    cs_close(&s);
    return rc;
}

int cmp_read_hoops(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int ss = gjsav_find(j, SEC_STATS);
    if (ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) return -1;
    int found = 0, scored = 0;
    gj_buf_puts(o, "{\"hoops\":[");
    for (int h = 0; h < 100; h++) {
        int f = cv_truthy(cst_value(st, J("hoopfound"), hoop_h(h), CST_STORY)), s = cv_truthy(cst_value(st, J("hoopscored"), hoop_h(h), CST_STORY));
        found += f;
        scored += s;
        gj_buf_printf(o, "%s{\"n\":%d,\"found\":%s,\"scored\":%s,\"county\":\"%s\"}", h ? "," : "", h, f ? "true" : "false",
                      s ? "true" : "false", CMP_HOOP_COUNTIES[CMP_HOOP_COUNTY[h]].label);
    }
    cval c = cst_value(st, J("hoopscored"), J("basketballhoopalllocations"), CST_STORY);
    gj_buf_printf(o, "],\"found\":%d,\"scored\":%d,\"total\":100,\"checklist\":{\"label\":\"BASKETBALL HOOPS\",\"value\":%lld,\"of\":90},"
                     "\"eris\":%s}", found, scored, c.i,
                  cv_truthy(cst_value(st, J("challengescompleted"), J("basketball"), CST_STORY)) ? "true" : "false");
    cst_free(st);
    return 0;
}

/* ================================================================ vehicles compendium */
int cmp_vehicles_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    jv cnt = jv_get(ch, "count"), want = jv_get(ch, "models"), held = jv_get(ch, "held"), fl = jv_get(ch, "flag");
    int is_held = 0, flag = 1, mode = 0;       /* mode 0 min, 1 all, 2 number */
    long long count = 0;
    if (held.ok) { if (jv_kind(held) != JV_BOOL) return cmp_fail(err, err_sz, "bad_request"); is_held = jv_is_true(held); }
    if (fl.ok) {
        long long f;
        if (jv_kind(fl) != JV_INT || jv_ll(fl, &f) < 0 || (f != 1 && f != 3)) {
            if (jv_kind(fl) == JV_FLOAT && jv_ll(fl, &f) == 0 && (f == 1 || f == 3)) flag = (int)f;
            else return cmp_fail(err, err_sz, "bad_request");
        } else flag = (int)f;
    }
    int wanted[CMP_VMODELS_N + 1];
    int has_want = want.ok && jv_kind(want) != JV_NULL;
    memset(wanted, 0, sizeof wanted);
    if (has_want) {
        if (jv_kind(want) == JV_STR || jv_kind(want) != JV_ARR) return cmp_fail(err, err_sz, "unknown_model");
        size_t k = jv_len(want);
        for (size_t i = 0; i < k; i++) {
            char b[64];
            int f = -1;
            if (jv_str(jv_at(want, i), b, sizeof b) == 0)
                for (int m = 0; m < CMP_VMODELS_N; m++) if (!strcmp(CMP_VMODELS[m].model, b)) f = m;
            if (f < 0) return cmp_fail(err, err_sz, "unknown_model");
            wanted[f] = 1;
        }
        for (int m = 0; m < CMP_VMODELS_N; m++) if (wanted[m] && CMP_VMODELS[m].held && !is_held) return cmp_fail(err, err_sz, "not_offered");
    }
    if (!cnt.ok || jv_str_eq(cnt, "min")) mode = 0;
    else if (jv_str_eq(cnt, "all")) mode = 1;
    else if (jv_kind(cnt) == JV_INT && jv_ll(cnt, &count) == 0 && count >= 0) mode = 2;
    else return cmp_fail(err, err_sz, "bad_request");
    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *t0;
    size_t n0;
    dlist lists[8];
    memset(lists, 0, sizeof lists);
    cstats *st = NULL;
    ctext t = {0};
    cmp_moves moved = {0};
    int rc = -1;
    uint32_t keys[CMP_VMODELS_N + 8];
    int addm[CMP_VMODELS_N + 8];
    size_t nk = 0, na = 0;
    if (cs_text(&s, SEC_COMP, &t0, &n0, err, err_sz) < 0 || comp_lists(t0, n0, lists, err, err_sz) < 0) goto out;
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    cval base = cst_value(st, J("studied"), C_BASE, CST_STORY);
    if (base.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    int pool[CMP_VMODELS_N + 8], npool = 0;
    for (int pass = 0; pass < 2; pass++) {
        const uint16_t *ord = pass ? CMP_V_HELD : CMP_V_ORDER;
        int no = pass ? CMP_V_HELD_N : CMP_V_ORDER_N;
        if (pass && !is_held) break;
        for (int i = 0; i < no; i++) {
            int m = ord[i];
            if (in_u32(lists[3].names, lists[3].n, CMP_VMODELS[m].key)) continue;
            if (has_want && !wanted[m]) continue;
            pool[npool++] = m;
        }
    }
    long long need = 200 - base.i;
    long long take = mode == 1 ? npool : mode == 0 ? (need > 0 ? need : 0) : count;
    for (int i = 0; i < npool && (long long)i < take; i++) { addm[na++] = pool[i]; keys[nk++] = CMP_VMODELS[pool[i]].key; }
    if (mode == 1 && !has_want)
        for (int i = 0; i < CMP_V_UNCOUNTED_N; i++) if (!in_u32(lists[3].names, lists[3].n, CMP_V_UNCOUNTED[i])) keys[nk++] = CMP_V_UNCOUNTED[i];
    if (mode == 0 && (long long)na < need) cmp_log(log, "completion.vehicles: short of target (%zu of %lld)", na, need);
    if (!nk) { rc = 0; goto out; }
    if (ct_set(&t, t0, n0) < 0 || comp_append(&t, 3, keys, nk, flag, err, err_sz) < 0) goto out;
    if (cs_set(&s, SEC_COMP, t.p, t.n, err, err_sz) < 0) goto out;
    int per_p[64], per_n[64], np = 0;
    for (size_t i = 0; i < na; i++) {
        int p = CMP_VMODELS[addm[i]].page, f = -1;
        for (int q = 0; q < np; q++) if (per_p[q] == p) f = q;
        if (f < 0) { f = np++; per_p[f] = p; per_n[f] = 0; }
        per_n[f]++;
    }
    long long counted[64], total = 0;
    for (int q = 0; q < np; q++) {
        const cmp_vpage_t *P = &CMP_VPAGES[per_p[q]];
        cval old = cst_value(st, J("studied"), P->qual, CST_STORY);
        if (old.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        long long cap = P->cap >= 0 ? P->cap : old.i + per_n[q];
        long long c = cap - old.i;
        if (c > per_n[q]) c = per_n[q];
        if (c < 0) c = 0;
        counted[q] = c;
        total += c;
    }
#define VBUMP(Q, K) do { cval _o = cst_value(st, J("studied"), (Q), CST_STORY); \
        if (_o.k == CV_NONE) { cmp_fail(err, err_sz, "layout_changed"); goto out; } \
        if (K) { cst_set(st, J("studied"), (Q), CST_STORY, cv_int(_o.i + (K))); \
                 cmp_moves_put(&moved, J("studied"), (Q), CST_STORY, _o, cv_int(_o.i + (K))); } } while (0)
    VBUMP(J("vehicles"), total);
    VBUMP(C_BASE, total);
    for (int q = 0; q < np; q++) VBUMP(CMP_VPAGES[per_p[q]].qual, counted[q]);
#undef VBUMP
    cst_set(st, CMP_TP, J("vehiclesdiscovered"), CST_STORY, cv_float(cmp_pct32(base.i + total, 200)));
    cmp_refresh_overall(st);
    cmp_log(log, "completion.vehicles: %zu added, %lld counted", nk, total);
    if (cmp_mirror_into(&s, &moved, err, err_sz) < 0) goto out;
    {
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
    }
    if (cs_build(&s, err, err_sz) < 0) goto out;
    rc = 0;
out:
    cmp_moves_free(&moved);
    ct_free(&t);
    cst_free(st);
    lists_free(lists);
    cs_close(&s);
    return rc;
}

int cmp_read_vehicles(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) {
    int si = gjsav_find(j, SEC_COMP), ss = gjsav_find(j, SEC_STATS);
    if (si < 0 || ss < 0) return cmp_fail(err, err_sz, "layout_changed");
    dlist l[8];
    if (comp_lists(j->buf + j->off[si], j->sz[si], l, err, err_sz) < 0) return -1;
    cstats *st = NULL;
    if (cst_load(&st, j->buf + j->off[ss], j->sz[ss], err, err_sz) < 0) { lists_free(l); return -1; }
    cval base = cst_value(st, J("studied"), C_BASE, CST_STORY);
    gj_buf_puts(o, "{\"pages\":[");
    int candidates = 0;
    for (int p = 0; p < CMP_VPAGES_N; p++) {
        int listed = 0, models = 0, missing = 0;
        for (int m = 0; m < CMP_VMODELS_N; m++) {
            if (CMP_VMODELS[m].page != p) continue;
            models++;
            int has = in_u32(l[3].names, l[3].n, CMP_VMODELS[m].key);
            listed += has;
            if (!has && !CMP_VMODELS[m].held) missing++;
        }
        candidates += missing;
        cval v = cst_value(st, J("studied"), CMP_VPAGES[p].qual, CST_STORY);
        gj_buf_printf(o, "%s{\"category\":\"%s\",\"value\":%lld,\"models\":%d,\"listed\":%d,\"missing\":%d,\"extra\":%s}",
                      p ? "," : "", CMP_VPAGES[p].cat, v.i, models, listed, missing, CMP_VPAGES[p].extra ? "true" : "false");
    }
    gj_buf_printf(o, "],\"checklist\":{\"label\":\"BASE MODEL VEHICLES\",\"value\":%lld,\"of\":200},\"listed\":%zu,"
                     "\"needed\":%lld,\"candidates\":%d}", base.i, l[3].n, base.i < 200 ? 200 - base.i : 0, candidates);
    cst_free(st);
    lists_free(l);
    return 0;
}
