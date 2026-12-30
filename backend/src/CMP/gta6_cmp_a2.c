/* GTA VI Completion: activities2 (video games, races, race challenges, shooting ranges, pool, mini golf, drones, Bret's
 * decks, the game's own race records, the activity menu unlocks and the range cheats).
 *
 * Port of Save Garage activities2.py's apply (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the
 * additional terms in its NOTICE; see GTA6-NOTICE.txt). Tables come from gta6_completion_data.inc. */
#include "gta6_cmp.h"
#include "gta6_completion_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define J(s) g6_joaat(s)
#define SEC_STATS 0x0635cbd9u
#define A2_POOLS 0xba7a26cau
#define A2_SCRIPT 0xc5c89169u
#define K_POOL_STATES 0x86ed7191u
#define K_CONTENT_UNLOCKS 0xee18971au
#define K_CONTENT_ID 0x7ba4461cu
#define K_UNLOCK 0x98bab591u
#define FINISHED 0x5bf7f75eu
#define FIRST 0x6d65fff1u
#define SECOND 0x7437b693u
#define THIRD 0xafe8c284u
#define VC_POOL_ID 0x84f50707u
#define GOLD 4
#define BRONZE 2
#define PASSED 1
#define MEDAL_INT_GOLD 3
#define RANGE_CHEAT_AT 25
#define RED_HEADLIGHTS 0xcbb3299du
#define B_POOL_FLAG 0x68ea5b9fu
#define B_DECKS 0xa49f352bu
#define ST CST_STORY
#define TP CMP_TP

enum { L_VIDEO, L_RACES, L_RCHAL, L_RANGES, L_POOL, L_GOLF, L_DRONES, L_BRET, N_LINES };

/* ---------------------------------------------------------------- Edit: queued stat changes + the moved rows */
typedef struct { cstats *st; cmp_moves mv; int bad; } a2ed;

static cval ed_get(a2ed *e, uint32_t b, uint32_t q, uint32_t o) {
    cval v = cst_value(e->st, b, q, o);
    if (v.k == CV_NONE) { e->bad = 1; return cv_int(0); }
    return v;
}
static long long ed_n(a2ed *e, uint32_t b, uint32_t q, uint32_t o) { return ed_get(e, b, q, o).i; }
static int ed_is(a2ed *e, uint32_t b, uint32_t q, uint32_t o) { return cv_truthy(ed_get(e, b, q, o)); }

static int ed_put(a2ed *e, uint32_t b, uint32_t q, uint32_t o, cval nw) {
    cval old = ed_get(e, b, q, o);
    if (e->bad || cv_eq_typed(old, nw)) return 0;
    cst_set(e->st, b, q, o, nw);
    cmp_moves_put(&e->mv, b, q, o, old, cst_value(e->st, b, q, o));
    return 1;
}
static void ed_add(a2ed *e, uint32_t b, uint32_t q, uint32_t o, long long n) {
    if (n) ed_put(e, b, q, o, cv_int(ed_get(e, b, q, o).i + n));
}
/* Raise a counter to target, never lowering it; returns how much it moved. */
static long long raise_to(a2ed *e, uint32_t b, uint32_t q, uint32_t o, long long target) {
    long long cur = ed_n(e, b, q, o);
    if (target > cur) { ed_put(e, b, q, o, cv_int(target)); return target - cur; }
    return 0;
}

static void percent(a2ed *e, int line, long long count) {
    const cmp_a2line_t *L = &CMP_A2_LINES[line];
    ed_put(e, TP, L->pq, ST, cv_float(cmp_pct32(count, L->total)));
}
/* Raise the line counter by n_new and set its percentage; returns the new counter. */
static long long counter(a2ed *e, int line, long long n_new) {
    const cmp_a2line_t *L = &CMP_A2_LINES[line];
    ed_add(e, L->cbase, L->cqual, L->cowner, n_new);
    long long v = ed_n(e, L->cbase, L->cqual, L->cowner);
    percent(e, line, v);
    return v;
}
/* the line counter raised to a recount of the items done, never lowered, and its percentage */
static long long recount(a2ed *e, int line, long long n) {
    const cmp_a2line_t *L = &CMP_A2_LINES[line];
    raise_to(e, L->cbase, L->cqual, L->cowner, n);
    long long v = ed_n(e, L->cbase, L->cqual, L->cowner);
    percent(e, line, v);
    return v;
}
static long long counter_gap(a2ed *e, int line) {
    const cmp_a2line_t *L = &CMP_A2_LINES[line];
    long long g = L->total - ed_n(e, L->cbase, L->cqual, L->cowner);
    return g > 0 ? g : 0;
}

/* ---------------------------------------------------------------- per-line writers: (counter, new) */
static void ap_videogames(a2ed *e, int level, long long *val, long long *nw) {
    long long n = 0;
    uint32_t any = J("arcadegameany");
    for (int i = 0; i < CMP_A2_ARCADE_N; i++) {
        uint32_t g = CMP_A2_ARCADE[i].hash;
        if (!ed_is(e, J("started"), 0, g)) {
            n++;
            if (level == 0) ed_put(e, J("started"), 0, g, cv_bool(1));
        }
    }
    if (level == 0 && n) ed_put(e, J("started"), 0, any, cv_bool(1));
    if (level == 1) n = counter_gap(e, L_VIDEO);
    *val = counter(e, L_VIDEO, n);
    *nw = n;
}

static void ap_races(a2ed *e, int level, long long *val, long long *nw) {
    if (level == 1) {
        long long n = counter_gap(e, L_RACES);
        *val = counter(e, L_RACES, n);
        *nw = n;
        return;
    }
    long long rows = 0;
    uint32_t RW = J("raceswon"), RP = J("racesplayed");
    for (int i = 0; i < CMP_A2_RACES_N; i++) {
        uint32_t r = CMP_A2_RACES[i];
        if (!ed_is(e, RW, r, ST)) {
            rows++;
            ed_put(e, RW, r, ST, cv_int(1));
            ed_add(e, RP, r, ST, 1);
        }
    }
    for (int i = 0; i < CMP_A2_RGROUPS_N; i++) {
        const cmp_rgroup_t *g = &CMP_A2_RGROUPS[i];
        long long k = g->size - ed_n(e, J("uniqueraceswon"), g->hash, ST);
        if (k <= 0) continue;
        ed_put(e, J("uniqueraceswon"), g->hash, ST, cv_int(g->size));
        if (ed_n(e, J("uniqueracesplayed"), g->hash, ST) < g->size) ed_put(e, J("uniqueracesplayed"), g->hash, ST, cv_int(g->size));
        static const char *const B[] = {"raceswon", "racesplayed", "racescompleted", "firstplacereached"};
        for (int b = 0; b < 4; b++) ed_add(e, J(B[b]), g->hash, ST, k);
    }
    long long won = 0;
    for (int i = 0; i < CMP_A2_RACES_N; i++) won += ed_is(e, RW, CMP_A2_RACES[i], ST);
    *val = recount(e, L_RACES, won);
    *nw = rows;
}

/* Wins the nine VC races and updates the VC group and the story counter. */
static long long ap_vc(a2ed *e) {
    long long n = 0;
    uint32_t RW = J("raceswon"), RP = J("racesplayed"), vcg = J("vcgroup");
    for (int i = 0; i < CMP_A2_VC_RACES_N; i++) {
        uint32_t r = CMP_A2_VC_RACES[i];
        if (!ed_is(e, RW, r, ST)) {
            n++;
            ed_put(e, RW, r, ST, cv_int(1));
            ed_add(e, RP, r, ST, 1);
        }
    }
    long long total = CMP_A2_VC_RACES_N;
    long long gn = total - ed_n(e, J("uniqueraceswon"), vcg, ST);
    if (gn < 0) gn = 0;
    raise_to(e, J("uniqueracesplayed"), vcg, ST, total);
    static const char *const B[] = {"uniqueraceswon", "raceswon", "racesplayed", "racescompleted", "firstplacereached"};
    for (int b = 0; b < 5; b++) ed_add(e, J(B[b]), vcg, ST, gn);
    if (n) counter(e, L_RACES, n);
    return n;
}

static void ap_racechallenges(a2ed *e, int level, long long *val, long long *nw) {
    const cmp_a2line_t *L = &CMP_A2_LINES[L_RCHAL];
    if (level == 1) {
        long long n = counter_gap(e, L_RCHAL);
        *val = counter(e, L_RCHAL, n);
        *nw = n;
        return;
    }
    long long n = 0;
    for (int i = 0; i < CMP_A2_RCHAL_N; i++) {
        uint32_t c = CMP_A2_RCHAL[i].hash;
        if (ed_n(e, J("highestmedal"), c, ST) < GOLD) { n++; ed_put(e, J("highestmedal"), c, ST, cv_int(GOLD)); }
    }
    if (!n) { *val = ed_n(e, L->cbase, L->cqual, L->cowner); *nw = 0; return; }
    raise_to(e, L->cbase, L->cqual, L->cowner, CMP_A2_RCHAL_N);
    long long v = ed_n(e, L->cbase, L->cqual, L->cowner);
    percent(e, L_RCHAL, v);
    *val = v;
    *nw = n;
}

/* ---------------------------------------------------------------- shooting ranges */
typedef struct { uint32_t b, q, o; long long n; } mcount;
static void mc_bump(mcount *v, int *cnt, uint32_t b, uint32_t q, uint32_t o, long long x) {
    for (int i = 0; i < *cnt; i++) if (v[i].b == b && v[i].q == q && v[i].o == o) { v[i].n += x; return; }
    v[*cnt].b = b; v[*cnt].q = q; v[*cnt].o = o; v[*cnt].n = x;
    (*cnt)++;
}
static long long mc_get(const mcount *v, int cnt, uint32_t b, uint32_t q, uint32_t o) {
    for (int i = 0; i < cnt; i++) if (v[i].b == b && v[i].q == q && v[i].o == o) return v[i].n;
    return 0;
}
/* _medal_counts: bronze / silver / gold = courses at >= 2 / 3 / 4, total = sum of (min(m, gold) - 1, at least 0) */
static int medal_counts(const long long *medals, mcount *out) {
    static const char *const BASES[3] = {"shootingrangebronzemedals", "shootingrangesilvermedals", "shootingrangegoldmedals"};
    static const int NEED[3] = {2, 3, 4};
    int cnt = 0;
    uint32_t TOT = J("shootingrangetotalmedals");
    for (int c = 0; c < CMP_A2_COURSES_N; c++) {
        const cmp_course_t *C = &CMP_A2_COURSES[c];
        long long m = medals[c];
        for (int b = 0; b < 3; b++) {
            long long hit = m >= NEED[b];
            uint32_t B = J(BASES[b]);
            mc_bump(out, &cnt, B, 0, C->range_h, hit);
            mc_bump(out, &cnt, B, C->tier_h, C->venue_h, hit);
            mc_bump(out, &cnt, B, 0, C->venue_h, hit);
            mc_bump(out, &cnt, B, 0, ST, hit);
        }
        long long w = (m < GOLD ? m : GOLD) - 1;
        if (w < 0) w = 0;
        mc_bump(out, &cnt, TOT, 0, C->range_h, w);
        mc_bump(out, &cnt, TOT, C->tier_h, C->venue_h, w);
        mc_bump(out, &cnt, TOT, 0, C->venue_h, w);
        mc_bump(out, &cnt, TOT, 0, ST, w);
    }
    return cnt;
}

/* A medal counter after a course pick: raised to its recount; when a pick lowered a medal it drops by what the recount
 * dropped, never below the recount. */
static void settle(a2ed *e, uint32_t b, uint32_t q, uint32_t o, long long was, long long now) {
    if (now >= was) { raise_to(e, b, q, o, now); return; }
    long long cur = ed_n(e, b, q, o), nw = cur - (was - now);
    if (nw < now) nw = now;
    if (nw != cur) ed_put(e, b, q, o, cv_int(nw));
}

static void course_name(char *out, size_t n, const cmp_course_t *c) { snprintf(out, n, "%s/%s", c->range, c->tier); }

/* only: per-course flags (NULL for all 42); picks: wanted highestmedal per course or -1 (NULL for none); *nchanges gets
 * how many medals were written */
static void ap_ranges(a2ed *e, int level, const char *only, const int *picks, long long *val, long long *nw, int *nchanges) {
    const cmp_a2line_t *L = &CMP_A2_LINES[L_RANGES];
    if (nchanges) *nchanges = 0;
    if (level == 1) {
        long long n = counter_gap(e, L_RANGES);
        *val = counter(e, L_RANGES, n);
        *nw = n;
        return;
    }
    uint32_t HM = J("highestmedal"), UNL = J("unlocked"), TC = J("timescompleted");
    long long before[64], after[64];
    for (int c = 0; c < CMP_A2_COURSES_N; c++) {
        const cmp_course_t *C = &CMP_A2_COURSES[c];
        before[c] = after[c] = ed_n(e, HM, C->tier_h, C->range_h);
    }
    for (int c = 0; c < CMP_A2_COURSES_N; c++) {
        const cmp_course_t *C = &CMP_A2_COURSES[c];
        long long want;
        if (picks) {
            if (picks[c] < 0) continue;
            want = picks[c] ? picks[c] : (ed_n(e, TC, C->tier_h, C->range_h) >= 1 ? PASSED : 0);
        } else if (only && !only[c]) continue;
        else want = GOLD;
        long long old = before[c];
        long long nv = (!picks || want == GOLD) ? (old > want ? old : want) : want;
        after[c] = nv;
        if (nv != old) {
            ed_put(e, HM, C->tier_h, C->range_h, cv_int(nv));
            if (nchanges) (*nchanges)++;
        }
        if (nv >= BRONZE) {
            if (!ed_is(e, UNL, C->tier_h, C->range_h)) ed_put(e, UNL, C->tier_h, C->range_h, cv_bool(1));
            if (ed_n(e, TC, C->tier_h, C->range_h) < 1) ed_put(e, TC, C->tier_h, C->range_h, cv_int(1));
        }
    }
    mcount r0[128], r1[128];
    int n0 = medal_counts(before, r0), n1 = medal_counts(after, r1);
    uint32_t GM = J("shootingrangegoldmedals");
    long long gold_new = mc_get(r1, n1, GM, 0, ST) - mc_get(r0, n0, GM, 0, ST);
    for (int i = 0; i < n1; i++) {
        if (r1[i].b == GM && r1[i].q == 0 && r1[i].o == ST) continue;
        settle(e, r1[i].b, r1[i].q, r1[i].o, mc_get(r0, n0, r1[i].b, r1[i].q, r1[i].o), r1[i].n);
    }
    /* unlocks, recounted from the courses and never lowered */
    uint32_t owners[16];
    long long unl[16] = {0}, done[16] = {0};
    int no = 0;
    for (int c = 0; c < CMP_A2_COURSES_N; c++) {
        const cmp_course_t *C = &CMP_A2_COURSES[c];
        long long u = ed_is(e, UNL, C->tier_h, C->range_h), d = ed_n(e, TC, C->tier_h, C->range_h) >= 1;
        uint32_t ow[2] = {C->range_h, C->venue_h};
        for (int k = 0; k < 2; k++) {
            int at = -1;
            for (int q = 0; q < no; q++) if (owners[q] == ow[k]) at = q;
            if (at < 0) { at = no++; owners[at] = ow[k]; }
            unl[at] += u;
            done[at] += d;
        }
    }
    for (int q = 0; q < no; q++) {
        if (unl[q] && !ed_is(e, UNL, 0, owners[q])) ed_put(e, UNL, 0, owners[q], cv_bool(1));
        raise_to(e, J("challengesunlocked"), 0, owners[q], unl[q]);
        raise_to(e, J("uniquechallengescompleted"), 0, owners[q], done[q]);
    }
    long long ranges_n[2] = {0, 0};
    for (int v = 0; v < CMP_A2_VENUES_N; v++) {
        for (int r = 0; r < CMP_A2_RANGES_N; r++)
            if (!strcmp(CMP_A2_RANGES[r].label, CMP_A2_VENUES[v].name) && ed_is(e, UNL, 0, CMP_A2_RANGES[r].hash)) ranges_n[v]++;
        raise_to(e, J("shootingrangecoursesunlocked"), 0, CMP_A2_VENUES[v].hash, ranges_n[v]);
    }
    long long locs = 0, chs = 0;
    for (int v = 0; v < CMP_A2_VENUES_N; v++) {
        locs += ed_is(e, UNL, 0, CMP_A2_VENUES[v].hash);
        for (int q = 0; q < no; q++) if (owners[q] == CMP_A2_VENUES[v].hash) chs += unl[q];
    }
    raise_to(e, J("shootingrangelocationsunlocked"), 0, ST, locs);
    raise_to(e, J("shootingrangecoursesunlocked"), 0, ST, ranges_n[0] + ranges_n[1]);
    raise_to(e, J("shootingrangechallengesunlocked"), 0, ST, chs);
    settle(e, L->cbase, L->cqual, L->cowner, mc_get(r0, n0, GM, 0, ST), mc_get(r1, n1, GM, 0, ST));
    long long v = ed_n(e, L->cbase, L->cqual, L->cowner);
    percent(e, L_RANGES, v);
    *val = v;
    *nw = gold_new;
}

static void ap_pool(a2ed *e, int level, long long *val, long long *nw) {
    if (level == 1) {
        long long n = counter_gap(e, L_POOL);
        *val = counter(e, L_POOL, n);
        *nw = n;
        return;
    }
    long long n = 0;
    for (int i = 0; i < CMP_A2_POOL_VENUES_N; i++) {
        uint32_t v = CMP_A2_POOL_VENUES[i];
        if (!ed_is(e, B_POOL_FLAG, v, ST)) {
            n++;
            ed_put(e, B_POOL_FLAG, v, ST, cv_bool(1));
            ed_add(e, J("gameswon"), v, ST, 1);
        }
    }
    ed_add(e, J("gameswon"), J("pool"), ST, n);
    ed_add(e, J("gamesstarted"), J("pool"), ST, n);
    *val = counter(e, L_POOL, n);
    *nw = n;
}

static void ap_minigolf(a2ed *e, int level, long long *val, long long *nw) {
    if (level == 1) {
        long long n = counter_gap(e, L_GOLF);
        *val = counter(e, L_GOLF, n);
        *nw = n;
        return;
    }
    long long n = 0;
    uint32_t H18 = J("holes18");
    for (int i = 0; i < CMP_A2_MINIGOLF_N; i++) {
        uint32_t o = CMP_A2_MINIGOLF[i].hash;
        if (!ed_is(e, J("coursecompleted"), 0, o)) {
            n++;
            ed_put(e, J("coursecompleted"), 0, o, cv_bool(1));
            ed_add(e, J("gamescompleted"), H18, o, 1);
        }
    }
    ed_add(e, J("gamescompleted"), H18, ST, n);
    ed_add(e, J("gamesstarted"), H18, ST, n);
    *val = counter(e, L_GOLF, n);
    *nw = n;
}

static void ap_drones(a2ed *e, int level, long long *val, long long *nw) {
    if (level == 1) {
        long long n = counter_gap(e, L_DRONES);
        *val = counter(e, L_DRONES, n);
        *nw = n;
        return;
    }
    long long new_routes = 0;
    uint32_t CS = J("completionstate"), AT = J("attempts");
    for (int i = 0; i < CMP_A2_DRONE_VENUES_N; i++) {
        uint32_t v = CMP_A2_DRONE_VENUES[i].hash;
        if (!ed_is(e, J("found"), 0, v)) ed_put(e, J("found"), 0, v, cv_bool(1));
        for (int r = 0; r < CMP_A2_DRONE_ROUTES_N; r++) {
            uint32_t rt = CMP_A2_DRONE_ROUTES[r];
            long long cur = ed_n(e, CS, rt, v);
            if (!cur) new_routes++;
            if ((cur | 3) != cur) ed_put(e, CS, rt, v, cv_int(cur | 3));
            if (ed_n(e, AT, rt, v) < 1) ed_put(e, AT, rt, v, cv_int(1));
        }
        long long c = 0;
        for (int r = 0; r < CMP_A2_DRONE_ROUTES_N; r++) c += ed_n(e, CS, CMP_A2_DRONE_ROUTES[r], v) != 0;
        raise_to(e, J("routescompleted"), 0, v, c);
    }
    long long found = 0, done = 0;
    for (int i = 0; i < CMP_A2_DRONE_VENUES_N; i++) found += ed_is(e, J("found"), 0, CMP_A2_DRONE_VENUES[i].hash);
    raise_to(e, J("droneracesfound"), 0, ST, found);
    for (int i = 0; i < CMP_A2_DRONE_VENUES_N; i++)
        for (int r = 0; r < CMP_A2_DRONE_ROUTES_N; r++) done += ed_n(e, CS, CMP_A2_DRONE_ROUTES[r], CMP_A2_DRONE_VENUES[i].hash) != 0;
    *val = recount(e, L_DRONES, done);
    *nw = new_routes;
}

/* Both counters raised to 15, never lowered, each whatever the other holds. */
static void ap_bret(a2ed *e, long long *val, long long *nw) {
    long long total = CMP_A2_LINES[L_BRET].total;
    long long contact = raise_to(e, B_DECKS, J("cs_bret_vogel"), ST, total);
    long long story = raise_to(e, B_DECKS, 0, ST, total);
    long long v = ed_n(e, B_DECKS, 0, ST);
    percent(e, L_BRET, v);
    *val = v;
    *nw = contact > story ? contact : story;
}

/* ---------------------------------------------------------------- the game's race records (ContentPools, ints) */
typedef struct { uint64_t c; uint32_t u; } cpair;

static uint64_t parse_u64(const uint8_t *t, gj_span s) {
    char b[40];
    size_t n = s.e - s.s;
    if (n >= sizeof b) n = sizeof b - 1;
    memcpy(b, t + s.s, n);
    b[n] = 0;
    return b[0] == '-' ? (uint64_t)strtoll(b, NULL, 10) : strtoull(b, NULL, 10);
}

typedef struct { uint32_t pool; size_t at; } pstate;

/* {pool hash: start of its contentPoolStates object}; -1 layout_changed */
static int pool_states(const uint8_t *t, size_t n, pstate **out, size_t *cnt) {
    char ks[16], k1[16];
    gj_span arr;
    *out = NULL;
    *cnt = 0;
    if (sj_walk(t, n, &arr, CMP_CODE, cmp_key(ks, A2_POOLS), cmp_key(k1, K_POOL_STATES), (const char *)NULL) < 0) return -1;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t, n, arr.s) < 0) return -1;
    size_t cap = 16;
    pstate *v = malloc(cap * sizeof *v);
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span k;
        if (sj_member(t, n, e.s, "$key", &k) < 0 || t[k.s] != '"') { free(v); return -1; }
        char *end;
        char b[24];
        size_t l = k.e - k.s - 2;
        if (l >= sizeof b) { free(v); return -1; }
        memcpy(b, t + k.s + 1, l);
        b[l] = 0;
        unsigned long long h = strtoull(b, &end, 16);
        if (end == b || *end) { free(v); return -1; }
        if (*cnt == cap) { cap *= 2; v = realloc(v, cap * sizeof *v); }
        v[*cnt].pool = (uint32_t)h;
        v[*cnt].at = e.s;
        (*cnt)++;
    }
    if (r < 0) { free(v); return -1; }
    *out = v;
    return 0;
}

/* the (ContentId, unlock) pairs of the pool object at a; *arr gets the array's span start; *last_end the end of the last
 * element (or the array start + 1) */
static int pool_pairs(const uint8_t *t, size_t n, size_t a, cpair **out, size_t *cnt, size_t *arr_s, size_t *arr_end) {
    char k1[16], k2[16], k3[16];
    gj_span arr;
    *out = NULL;
    *cnt = 0;
    if (sj_member(t, n, a, cmp_key(k1, K_CONTENT_UNLOCKS), &arr) < 0 || t[arr.s] != '[') return -1;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t, n, arr.s) < 0) return -1;
    size_t cap = 32;
    cpair *v = malloc(cap * sizeof *v);
    size_t last = arr.s + 1;
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span c, u;
        uint32_t h;
        if (sj_member(t, n, e.s, cmp_key(k2, K_CONTENT_ID), &c) < 0 || sj_member(t, n, e.s, cmp_key(k3, K_UNLOCK), &u) < 0 ||
            sj_hexval(t, n, u.s, &h) < 0) { free(v); return -1; }
        if (*cnt == cap) { cap *= 2; v = realloc(v, cap * sizeof *v); }
        v[*cnt].c = parse_u64(t, c);
        v[*cnt].u = h;
        (*cnt)++;
        last = e.e;
    }
    if (r < 0) { free(v); return -1; }
    *out = v;
    *arr_s = arr.s;
    *arr_end = last;
    return 0;
}

/* t with the JSON rows added at the end of the array (ends at arr_end; had rows when arr_end > arr_s + 1) */
static int append_rows(ctext *t, size_t arr_s, size_t arr_end, int had, const ctext *rows) {
    (void)arr_s;
    ctext x = {0};
    if (had) ct_put(&x, ",", 1);
    ct_put(&x, rows->p, rows->n);
    int r = ct_splice(t, arr_end, arr_end, x.p, x.n);
    ct_free(&x);
    return r;
}

static int has_pair(const cpair *p, size_t n, uint64_t c, uint32_t u) {
    for (size_t i = 0; i < n; i++) if (p[i].c == c && p[i].u == u) return 1;
    return 0;
}

typedef struct { int nadded[CMP_A2_POOLS_N]; int missing[CMP_A2_POOLS_N]; } pool_info;

/* _race_content: every places unlock of the pools' known ContentIds that the save lacks, appended at the end of that
 * pool's list. pools: indexes into CMP_A2_POOLS. 0 ok, -1 layout_changed (a pool in strict missing, or unreadable). */
static int race_content(ctext *t, const int *pools, int np, uint32_t strict, pool_info *info) {
    memset(info, 0, sizeof *info);
    for (int q = 0; q < np; q++) {
        const cmp_pool_t *P = &CMP_A2_POOLS[pools[q]];
        pstate *ps;
        size_t nps, at = 0;
        int found = 0;
        if (pool_states(t->p, t->n, &ps, &nps) < 0) return -1;
        for (size_t i = 0; i < nps; i++) if (ps[i].pool == P->pool) { at = ps[i].at; found = 1; break; }
        free(ps);
        cpair *pairs = NULL;
        size_t npairs = 0, arr_s = 0, arr_end = 0;
        if (!found || pool_pairs(t->p, t->n, at, &pairs, &npairs, &arr_s, &arr_end) < 0) {
            if (P->pool == strict) return -1;
            info->missing[pools[q]] = 1;
            continue;
        }
        ctext rows = {0};
        int added = 0;
        for (int c = 0; c < P->n; c++) {
            uint64_t cid = CMP_A2_CONTENT[P->first + c];
            for (int u = 0; u < P->nplaces; u++) {
                if (has_pair(pairs, npairs, cid, P->places[u])) continue;
                char k2[16], k3[16];
                ct_printf(&rows, "%s{\"%s\":%llu,\"%s\":{\"$data\":\"0x%08x\"}}", added ? "," : "", cmp_key(k2, K_CONTENT_ID),
                          (unsigned long long)cid, cmp_key(k3, K_UNLOCK), P->places[u]);
                added++;
            }
        }
        free(pairs);
        if (added) {
            append_rows(t, arr_s, arr_end, arr_end > arr_s + 1, &rows);
            info->nadded[pools[q]] = added;
        }
        ct_free(&rows);
    }
    return 0;
}

/* the ScriptContentPersistent ints list: its array start, or -1 */
static int sp_ints(const uint8_t *t, size_t n, gj_span *arr) {
    char k1[16], k2[16], k3[16], k4[16];
    if (sj_walk(t, n, arr, cmp_key(k1, 0x24d043f2u), cmp_key(k2, A2_SCRIPT), cmp_key(k3, 0x45a134ecu), cmp_key(k4, 0x0924889du),
                (const char *)NULL) < 0 || t[arr->s] != '[') return -1;
    return 0;
}

/* _vc_best: the VC races' best-finish ints raised to first, the missing ones added. *changed 1 when the text moved; -1 error */
static int vc_best(ctext *t, int *changed) {
    gj_span arr;
    *changed = 0;
    if (sp_ints(t->p, t->n, &arr) < 0) return -1;
    char kk[16], kv[16];
    cmp_key(kk, 0x6098a50eu);
    cmp_key(kv, 0xf4e53011u);
    int found[16] = {0};
    gj_span lower[64];
    int nl = 0;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t->p, t->n, arr.s) < 0) return -1;
    size_t last = arr.s + 1;
    int had = 0, r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span k, v;
        uint32_t h;
        if (sj_member(t->p, t->n, e.s, kk, &k) < 0 || sj_hexval(t->p, t->n, k.s, &h) < 0 ||
            sj_member(t->p, t->n, e.s, kv, &v) < 0) return -1;
        last = e.e;
        had = 1;
        for (int i = 0; i < CMP_A2_VC_BEST_N; i++) {
            if (CMP_A2_VC_BEST[i] != h) continue;
            found[i] = 1;
            long long x;
            if (sj_tok_ll(t->p, v, &x) < 0) return -1;
            uint32_t m = (uint32_t)(x & 0xffffffffLL);
            if ((m == FINISHED || m == SECOND || m == THIRD) && nl < 64) lower[nl++] = v;
        }
    }
    if (r < 0) return -1;
    ctext rows = {0};
    int nnew = 0;
    for (int i = 0; i < CMP_A2_VC_BEST_N; i++) {
        if (found[i]) continue;
        ct_printf(&rows, "%s{\"%s\":{\"$data\":\"0x%08x\"},\"%s\":%u}", nnew ? "," : "", kk, CMP_A2_VC_BEST[i], kv, FIRST);
        nnew++;
    }
    if (nnew) append_rows(t, arr.s, last, had, &rows);
    ct_free(&rows);
    char first[16];
    snprintf(first, sizeof first, "%u", FIRST);
    for (int i = nl - 1; i >= 0; i--) ct_splice(t, lower[i].s, lower[i].e, first, strlen(first));
    *changed = nnew || nl;
    return 0;
}

/* _medal_ints: every known race challenge medal int below gold raised to gold; returns how many (-1 error) */
static int medal_ints(ctext *t) {
    gj_span arr;
    if (sp_ints(t->p, t->n, &arr) < 0) return -1;
    char kk[16], kv[16];
    cmp_key(kk, 0x6098a50eu);
    cmp_key(kv, 0xf4e53011u);
    gj_span lower[64];
    int nl = 0;
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t->p, t->n, arr.s) < 0) return -1;
    int r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span k, v;
        uint32_t h;
        if (sj_member(t->p, t->n, e.s, kk, &k) < 0 || sj_hexval(t->p, t->n, k.s, &h) < 0 ||
            sj_member(t->p, t->n, e.s, kv, &v) < 0) return -1;
        int known = 0;
        for (int i = 0; i < CMP_A2_RCHAL_N; i++) known |= CMP_A2_RCHAL[i].medal_int && CMP_A2_RCHAL[i].medal_int == h;
        if (!known) continue;
        long long x;
        if (sj_tok_ll(t->p, v, &x) < 0) return -1;
        if (x >= 0 && x < MEDAL_INT_GOLD && nl < 64) lower[nl++] = v;
    }
    if (r < 0) return -1;
    for (int i = nl - 1; i >= 0; i--) ct_splice(t, lower[i].s, lower[i].e, "3", 1);
    return nl;
}

/* ---------------------------------------------------------------- unlock lists */
/* _raise_unlocks: each id the lists hold gets state | 2 where that bit is clear. 0 ok (built or nothing to do), -1 err
 * ("unlock_layout" when the lists can't be read) */
static int raise_unlocks(gjsav_t *j, const uint32_t *ids, size_t n, int *built, char *err, size_t err_sz) {
    csave s;
    cmp_ulists ul;
    *built = 0;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cmp_ul_read(&s, &ul, err, err_sz) < 0) { cs_close(&s); return -1; }
    cmp_ul_change *ch = calloc(n ? n : 1, sizeof *ch);
    size_t nc = 0;
    for (size_t i = 0; i < n; i++) {
        const cmp_ul_ent *en = cmp_ul_find(&ul, ids[i]);
        int dup = 0;
        for (size_t q = 0; q < nc; q++) dup |= ch[q].id == ids[i];
        if (!en || dup || (en->state & 2)) continue;
        ch[nc].id = ids[i];
        ch[nc].old = en->state;
        ch[nc].now = en->state | 2;
        nc++;
    }
    int rc = 0;
    if (nc) {
        if (cmp_ul_write(&s, &ul, ch, nc, err, err_sz) < 0 || cs_build(&s, err, err_sz) < 0) rc = -1;
        else *built = 1;
    }
    free(ch);
    cmp_ul_free(&ul);
    cs_close(&s);
    return rc;
}

/* _range_cheats: each range cheat whose story000 counter reads 25 or more is unlocked the way challenges.apply_cheats
 * does it (only unlocked, never locked); a cheat list the engine can't take leaves the save as it is. */
static int range_cheats(gjsav_t *j, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    uint32_t due[3];
    int nd = 0;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) { cs_close(&s); return -1; }
    for (int i = 0; i < 3; i++) {
        cval v = cst_value(st, CMP_A2_RANGE_CHEATS[i][0], 0, ST);
        if (v.k != CV_NONE && v.i >= RANGE_CHEAT_AT) due[nd++] = CMP_A2_RANGE_CHEATS[i][1];
    }
    cst_free(st);
    cs_close(&s);
    if (!nd) return 0;
    gjsav_begin_feature(j);
    char e2[160];
    (void)g6_cheats_apply(j, 0, due, (size_t)nd, 0, NULL, e2, sizeof e2);   /* a list it can't take: the line's own write stands */
    return 0;
}

/* ---------------------------------------------------------------- apply */
static int line_index(const char *k) {
    for (int i = 0; i < CMP_A2_LINES_N; i++) if (!strcmp(CMP_A2_LINES[i].key, k)) return i;
    return -1;
}

int cmp_activities2_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    /* extras */
    int want_unlocks = 0;
    jv ex = jv_get(ch, "extras");
    if (ex.ok) {
        if (jv_kind(ex) != JV_ARR) return cmp_fail(err, err_sz, "bad_request");
        for (size_t i = 0; i < jv_len(ex); i++) {
            jv x = jv_at(ex, i);
            if (jv_kind(x) != JV_STR || !jv_str_eq(x, "unlocks")) return cmp_fail(err, err_sz, "bad_request");
            want_unlocks = 1;
        }
    }
    /* lines */
    int order[16], nord = 0, vc = 0;
    jv lines = jv_get(ch, "lines");
    if (!lines.ok ? !want_unlocks : (jv_kind(lines) == JV_STR && jv_str_eq(lines, "all"))) {
        for (int i = 0; i < CMP_A2_LINES_N; i++) order[nord++] = i;
    } else if (!lines.ok) {
        /* extras and no lines: none */
    } else if (jv_kind(lines) == JV_ARR || jv_kind(lines) == JV_OBJ) {
        int obj = jv_kind(lines) == JV_OBJ;
        for (size_t i = 0; i < jv_len(lines); i++) {
            char b[40];
            jv x;
            if (obj) { if (jv_member_at(lines, i, b, sizeof b, &x) < 0) return cmp_fail(err, err_sz, "unknown_line"); }
            else {
                x = jv_at(lines, i);
                if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0) return cmp_fail(err, err_sz, "unknown_line");
            }
            if (!strcmp(b, "vc")) { vc = 1; continue; }
            int li = line_index(b);
            if (li < 0) return cmp_fail(err, err_sz, "unknown_line");
            int dup = 0;
            for (int q = 0; q < nord; q++) dup |= order[q] == li;
            if (!dup) order[nord++] = li;
        }
    } else return cmp_fail(err, err_sz, "bad_request");
    /* a bad name anywhere is unknown_line before any level check: handled above in list order */
    /* levels */
    int level[N_LINES];
    for (int i = 0; i < N_LINES; i++) level[i] = -1;
    jv lv = jv_get(ch, "level");
    int lv_obj = lv.ok && jv_kind(lv) == JV_OBJ;
    int lvl_all = 0;
    if (lv.ok && !lv_obj) {
        if (jv_kind(lv) == JV_STR && jv_str_eq(lv, "full")) lvl_all = 0;
        else if (jv_kind(lv) == JV_STR && jv_str_eq(lv, "counter")) lvl_all = 1;
        else if (nord || vc) return cmp_fail(err, err_sz, "bad_request");
    }
    for (int q = 0; q < nord; q++) {
        int li = order[q], v = lvl_all;
        if (lv_obj) {
            jv x = jv_get(lv, CMP_A2_LINES[li].key);
            v = 0;
            if (x.ok) {
                if (jv_kind(x) == JV_STR && jv_str_eq(x, "full")) v = 0;
                else if (jv_kind(x) == JV_STR && jv_str_eq(x, "counter")) v = 1;
                else return cmp_fail(err, err_sz, "bad_request");
            }
        }
        level[li] = v;
    }
    if (vc && lv_obj) {
        jv x = jv_get(lv, "vc");
        if (x.ok && !(jv_kind(x) == JV_STR && jv_str_eq(x, "full"))) return cmp_fail(err, err_sz, "bad_request");
    }
    if (vc && lv.ok && !lv_obj && lvl_all != 0) return cmp_fail(err, err_sz, "bad_request");
    if (level[L_BRET] >= 0) level[L_BRET] = 1;
    int in_keys[N_LINES] = {0};
    for (int q = 0; q < nord; q++) in_keys[order[q]] = 1;
    /* courses / medals */
    char only[64] = {0};
    int have_only = 0, picks[64], have_picks = 0;
    for (int i = 0; i < 64; i++) picks[i] = -1;
    jv oc = jv_get(ch, "courses");
    if (oc.ok && jv_kind(oc) != JV_NULL) {
        if (jv_kind(oc) != JV_ARR || !in_keys[L_RANGES] || level[L_RANGES] != 0) return cmp_fail(err, err_sz, "bad_request");
        for (size_t i = 0; i < jv_len(oc); i++) {
            jv x = jv_at(oc, i);
            char b[80];
            if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0) return cmp_fail(err, err_sz, "bad_request");
            int hit = -1;
            for (int c = 0; c < CMP_A2_COURSES_N; c++) {
                char nm[80];
                course_name(nm, sizeof nm, &CMP_A2_COURSES[c]);
                if (!strcmp(nm, b)) hit = c;
            }
            if (hit < 0) return cmp_fail(err, err_sz, "bad_request");
            only[hit] = 1;
        }
        have_only = 1;
    }
    jv om = jv_get(ch, "medals");
    if (om.ok && jv_kind(om) != JV_NULL) {
        if (have_only || jv_kind(om) != JV_OBJ || !jv_len(om) || !in_keys[L_RANGES] || level[L_RANGES] != 0)
            return cmp_fail(err, err_sz, "bad_request");
        int experimental_needed = 0;
        for (size_t i = 0; i < jv_len(om); i++) {
            char k[80], v[24];
            jv x;
            if (jv_member_at(om, i, k, sizeof k, &x) < 0 || jv_kind(x) != JV_STR || jv_str(x, v, sizeof v) < 0)
                return cmp_fail(err, err_sz, "bad_request");
            int hit = -1, pv = -1;
            for (int c = 0; c < CMP_A2_COURSES_N; c++) {
                char nm[80];
                course_name(nm, sizeof nm, &CMP_A2_COURSES[c]);
                if (!strcmp(nm, k)) hit = c;
            }
            if (!strcmp(v, "none")) pv = 0; else if (!strcmp(v, "bronze")) pv = 2; else if (!strcmp(v, "silver")) pv = 3;
            else if (!strcmp(v, "gold")) pv = 4;
            if (hit < 0 || pv < 0) return cmp_fail(err, err_sz, "bad_request");
            picks[hit] = pv;
            if (pv != GOLD) experimental_needed = 1;
        }
        if (experimental_needed && !jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "range_medals_experimental");
        have_picks = 1;
    }
    int unverified = jv_truthy(jv_get(ch, "unverified_ok"));
    int blocked = 0;
    for (int q = 0; q < nord; q++) {
        int conf = CMP_A2_LINES[order[q]].conf;
        if (((conf == 2 || conf == 3) && level[order[q]] == 0) || conf == 4) blocked = 1;
    }
    if ((blocked || vc) && !unverified) return cmp_fail(err, err_sz, "unverified");

    csave s;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    a2ed ed;
    memset(&ed, 0, sizeof ed);
    int rc = -1, logged = 0, built = 0, keep = 0, medals = 0;
    if (cst_open(&s, &ed.st, err, err_sz) < 0) { cs_close(&s); return -1; }
    /* the race records: the VC pick's pool, every known pool with the races line; the drone routes; the ranges */
    int pools[CMP_A2_POOLS_N], np = 0;
    if (level[L_RACES] == 0) { for (int i = 0; i < CMP_A2_RACE_POOLS_N; i++) pools[np++] = i; }
    else if (vc) pools[np++] = 0;
    if (level[L_DRONES] == 0) pools[np++] = CMP_A2_DRONE_POOL_I;
    int ranges_rec = level[L_RANGES] == 0;
    if (ranges_rec && have_only) { for (int c = 0; c < CMP_A2_COURSES_N; c++) ranges_rec &= only[c]; }
    if (ranges_rec && have_picks) {
        for (int c = 0; c < CMP_A2_COURSES_N && ranges_rec; c++) {
            const cmp_course_t *C = &CMP_A2_COURSES[c];
            ranges_rec = picks[c] >= 0 ? picks[c] == GOLD : ed_n(&ed, J("highestmedal"), C->tier_h, C->range_h) >= GOLD;
        }
    }
    if (ed.bad) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (ranges_rec) for (int i = CMP_A2_RANGE_POOL_0; i < CMP_A2_POOLS_N; i++) pools[np++] = i;
    ctext pt = {0}, sp = {0};
    int have_pt = 0, have_sp = 0;
    uint32_t strict = vc ? VC_POOL_ID : 0;
    if (np) {
        const uint8_t *t;
        size_t n;
        char e2[96];
        int ok = cs_text(&s, A2_POOLS, &t, &n, e2, sizeof e2) == 0;
        pool_info info;
        if (ok) {
            ct_set(&pt, t, n);
            ok = race_content(&pt, pools, np, strict, &info) == 0;
        }
        if (!ok) {
            ct_free(&pt);
            memset(&pt, 0, sizeof pt);
            if (strict) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        } else {
            if (pt.n != n || memcmp(pt.p, t, n)) have_pt = 1;
            int vc_in = 0;
            for (int q = 0; q < np; q++) vc_in |= CMP_A2_POOLS[pools[q]].pool == VC_POOL_ID;
            if (vc_in && !info.missing[0]) {
                const uint8_t *t2;
                size_t n2;
                if (cs_text(&s, A2_SCRIPT, &t2, &n2, e2, sizeof e2) == 0) {
                    ct_set(&sp, t2, n2);
                    int ch2 = 0;
                    if (vc_best(&sp, &ch2) < 0) {
                        ct_free(&sp);
                        memset(&sp, 0, sizeof sp);
                        if (strict) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
                    } else if (ch2) have_sp = 1;
                } else if (strict) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
            }
        }
    }
    if (vc) {
        long long nn = ap_vc(&ed);
        if (ed.mv.n) logged = 1;
        (void)nn;
    }
    if (have_pt) { cs_set(&s, A2_POOLS, pt.p, pt.n, err, err_sz); }
    if (have_sp) { cs_set(&s, A2_SCRIPT, sp.p, sp.n, err, err_sz); }
    if (have_pt || have_sp) { logged = 1; keep = 1; }
    if (level[L_RCHAL] == 0 && !have_sp) {
        const uint8_t *t;
        size_t n;
        char e2[96];
        if (cs_text(&s, A2_SCRIPT, &t, &n, e2, sizeof e2) == 0) {
            ctext x = {0};
            ct_set(&x, t, n);
            int m = medal_ints(&x);
            if (m > 0) { cs_set(&s, A2_SCRIPT, x.p, x.n, err, err_sz); medals = m; }
            ct_free(&x);
        }
    } else if (level[L_RCHAL] == 0) {
        int m = medal_ints(&sp);
        if (m < 0) { cmp_fail(err, err_sz, "layout_changed"); ct_free(&pt); ct_free(&sp); goto out; }
        if (m > 0) { cs_set(&s, A2_SCRIPT, sp.p, sp.n, err, err_sz); medals = m; }
    }
    if (medals) { logged = 1; keep = 1; }
    for (int q = 0; q < nord; q++) {
        int li = order[q];
        long long val = 0, nw = 0;
        int nch = 0;
        switch (li) {
            case L_VIDEO: ap_videogames(&ed, level[li], &val, &nw); break;
            case L_RACES: ap_races(&ed, level[li], &val, &nw); break;
            case L_RCHAL: ap_racechallenges(&ed, level[li], &val, &nw); break;
            case L_RANGES:
                if (have_picks) { ap_ranges(&ed, level[li], NULL, picks, &val, &nw, &nch); if (nch) logged = 1; continue; }
                ap_ranges(&ed, level[li], have_only ? only : NULL, NULL, &val, &nw, NULL);
                break;
            case L_POOL: ap_pool(&ed, level[li], &val, &nw); break;
            case L_GOLF: ap_minigolf(&ed, level[li], &val, &nw); break;
            case L_DRONES: ap_drones(&ed, level[li], &val, &nw); break;
            default: ap_bret(&ed, &val, &nw); break;
        }
        if (nw) logged = 1;
    }
    ct_free(&pt);
    ct_free(&sp);
    if (ed.bad) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (logged || ed.mv.n) {
        /* finish: the overall figure, the trackers that mirror moved rows, then both sections */
        cmp_refresh_overall(ed.st);
        int tr = cmp_mirror_into(&s, &ed.mv, err, err_sz);
        if (tr < 0) goto out;
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(ed.st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
        if (r > 0 || tr || keep) {
            if (cs_build(&s, err, err_sz) < 0) goto out;
            built = 1;
        }
    }
    cst_free(ed.st);
    ed.st = NULL;
    cs_close(&s);
    rc = 0;
    {
        uint32_t ids[64];
        size_t ni = 0;
        for (int i = 0; i < CMP_A2_UNLOCKS_N; i++) {
            int line = line_index(CMP_A2_UNLOCKS[i].label);
            if (want_unlocks || (line >= 0 && in_keys[line] && level[line] == 0)) ids[ni++] = CMP_A2_UNLOCKS[i].hash;
        }
        if (in_keys[L_RCHAL]) ids[ni++] = RED_HEADLIGHTS;
        if (ni) {
            int b2 = 0;
            char e2[96] = {0};
            if (raise_unlocks(j, ids, ni, &b2, e2, sizeof e2) < 0) {
                if (strcmp(e2, "unlock_layout") || want_unlocks) { cmp_fail(err, err_sz, e2[0] ? e2 : "unlock_layout"); rc = -1; }
            }
            built |= b2;
        }
    }
    if (rc == 0 && in_keys[L_RANGES]) rc = range_cheats(j, err, err_sz);
    (void)built;
    cmp_moves_free(&ed.mv);
    cmp_log(log, "completion.activities2: done");
    return rc;
out:
    cmp_moves_free(&ed.mv);
    cst_free(ed.st);
    cs_close(&s);
    return rc;
}

/* ================================================================ racetrials.py
 * {'experimental': true, 'trials': {id: {'time': ms | 'score': n, 'medal': 'bronze'|'silver'|'gold'}}, 'recount': true}
 * A race challenge's medal (highestmedal, 2-4) and best time or score (besttime / bestscore), with the map's medal int
 * (ScriptContentPersistent 0924889d: 1-3) and the result right before it. Only a trial whose medal int is in the save,
 * and its result only where the stats and the list agree. 'recount' puts the gold counter back to the medals. Port of
 * Save Garage racetrials.py (GPL v3 with its NOTICE terms; see GTA6-NOTICE.txt). */
#define RT_TIME_MIN 1000
#define RT_TIME_MAX 3599999
#define RT_SCORE_MAX 99999
static const char *const RT_MEDAL[5] = {NULL, NULL, "bronze", "silver", "gold"};
static const struct { uint32_t c; long long t[3]; const char *label; int scored; } RT_INFO[] = {
    {0x5f1c728du, {20000, 25000, 30000}, "Mud Club oval trial", 0},
    {0x751cc590u, {21000, 32000, 55000}, "Boone Speedway time trial", 0},
    {0x9caae678u, {165000, 195000, 240000}, "Mud Club dirt track trial", 0},
    {0xf1ce4060u, {195000, 225000, 255000}, NULL, 0},           /* gellhornracewayambienttimetrial */
    {0xac802adfu, {11000, 15000, 20000}, NULL, 0},              /* gellhornracewaydragstrip */
    {0xe656ded1u, {65000, 75000, 85000}, "Mount Kalaga cycling trial", 0},
    {0x4f1f599eu, {3000, 2000, 1000}, "Hamlet BMX stunt run", 1},
    {0x5d16f293u, {3000, 2000, 1000}, "Waning Sands motocross stunt run", 1},
    {0x1dcf1743u, {1600, 800, 400}, NULL, 1},                   /* mudclubairtime */
    {0xdb9cc39du, {20000, 30000, 60000}, NULL, 0},              /* mudclubhillclimb */
    {0x51fbd5e3u, {32000, 45000, 60000}, NULL, 0},              /* mudclubswamprun */
    {0x90bfb16au, {8000, 10000, 12000}, NULL, 0},               /* mudclubdragstrip */
};
#define RT_N ((int)(sizeof RT_INFO / sizeof RT_INFO[0]))

/* the race challenge row of trial i (CMP_A2_RCHAL), -1 when the table doesn't have it with a medal int */
static int rt_chal(int i) {
    for (int q = 0; q < CMP_A2_RCHAL_N; q++)
        if (CMP_A2_RCHAL[q].hash == RT_INFO[i].c && CMP_A2_RCHAL[q].medal_int) return q;
    return -1;
}
static void rt_id(int i, char out[40]) {
    int q = rt_chal(i);
    if (q >= 0 && CMP_A2_RCHAL[q].name) snprintf(out, 40, "%s", CMP_A2_RCHAL[q].name);
    else snprintf(out, 40, "%08x", RT_INFO[i].c);
}
static const char *rt_label(int i) {
    int q = rt_chal(i);
    return RT_INFO[i].label ? RT_INFO[i].label : q >= 0 && CMP_A2_RCHAL[q].label ? CMP_A2_RCHAL[q].label : "";
}
static uint32_t rt_base(int i) { return RT_INFO[i].scored ? J("bestscore") : J("besttime"); }

typedef struct { uint32_t key; long long v; gj_span span; } rt_int_t;
/* _ints: (key, value, span) of the ints list, in file order */
static int rt_ints(const uint8_t *t, size_t n, rt_int_t **out, size_t *cnt) {
    gj_span arr, *el = NULL;
    size_t k = 0;
    *out = NULL;
    *cnt = 0;
    if (sp_ints(t, n, &arr) < 0 || sj_elements(t, n, arr.s, &el, &k) < 0) return -1;
    rt_int_t *r = calloc(k + 1, sizeof *r);
    if (!r) { free(el); return -1; }
    char kk[16], kv[16];
    cmp_key(kk, 0x6098a50eu);
    cmp_key(kv, 0xf4e53011u);
    for (size_t i = 0; i < k; i++) {
        gj_span a, v;
        if (sj_member(t, n, el[i].s, kv, &v) < 0 || sj_member(t, n, el[i].s, kk, &a) < 0 || sj_hexval(t, n, a.s, &r[i].key) < 0 ||
            sj_tok_ll(t, v, &r[i].v) < 0) { free(el); free(r); return -1; }
        r[i].span = v;
    }
    free(el);
    *out = r;
    *cnt = k;
    return 0;
}

/* an integral stat value as Python compares it (None: 0 with *has 0) */
static long long rt_val(const cstats *st, uint32_t b, uint32_t q, int *has, int *integral) {
    cval v = cst_value(st, b, q, ST);
    *has = v.k != CV_NONE;
    double d = *has ? cv_num(v) : 0;
    *integral = *has && d == (double)(long long)d;
    return (long long)d;
}
static int rt_medal(const cstats *st, int i) {   /* 2-4, or 0 when not one of NAMES */
    int has, ig;
    long long m = rt_val(st, J("highestmedal"), RT_INFO[i].c, &has, &ig);
    return has && ig && m >= 2 && m <= 4 ? (int)m : 0;
}

typedef struct { int ok; int medal_at; int time_at; long long ms; } rt_got_t;   /* time_at -1: not timed */
static void rt_find(const cstats *st, const rt_int_t *ints, size_t ni, rt_got_t *got) {
    for (int i = 0; i < RT_N; i++) {
        got[i].ok = 0;
        got[i].time_at = -1;
        int q = rt_chal(i);
        if (q < 0) continue;
        int at = -1, nat = 0;
        for (size_t z = 0; z < ni; z++) if (ints[z].key == CMP_A2_RCHAL[q].medal_int) { at = (int)z; nat++; }
        if (nat != 1 || at == 0 || !rt_medal(st, i) || ints[at].v < 1 || ints[at].v > 3) continue;
        got[i].ok = 1;
        got[i].medal_at = at;
        int has, ig;
        long long ms = rt_val(st, rt_base(i), RT_INFO[i].c, &has, &ig);
        cval raw = cst_value(st, rt_base(i), RT_INFO[i].c, ST);
        if (has && cv_num(raw) > 0 && cv_num(raw) == (double)ints[at - 1].v) { got[i].time_at = at - 1; got[i].ms = ms; }
    }
}

static int rt_golds(const cstats *st, int *bad) {
    int n = 0;
    for (int q = 0; q < CMP_A2_RCHAL_N; q++) {
        cval v = cst_value(st, J("highestmedal"), CMP_A2_RCHAL[q].hash, ST);
        if (v.k == CV_NONE) { if (bad) *bad = 1; continue; }
        n += cv_num(v) >= 4;
    }
    return n;
}

/* read() into out; got/ints as found (NULL: read them here) */
static int rt_read(gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) { cs_close(&s); return -1; }
    rt_got_t got[RT_N];
    memset(got, 0, sizeof got);
    for (int i = 0; i < RT_N; i++) got[i].time_at = -1;
    const uint8_t *t;
    size_t n, ni = 0;
    rt_int_t *ints = NULL;
    if (cs_text(&s, A2_SCRIPT, &t, &n, NULL, 0) == 0 && rt_ints(t, n, &ints, &ni) == 0) rt_find(st, ints, ni, got);
    int has, ig;
    long long counted = rt_val(st, CMP_A2_LINES[L_RCHAL].cbase, CMP_A2_LINES[L_RCHAL].cqual, &has, &ig);
    gj_buf_printf(out, "{\"min\":%d,\"max\":%d,\"scoreMax\":%d,\"counted\":%lld,\"golds\":%d,\"trials\":[", RT_TIME_MIN, RT_TIME_MAX,
                  RT_SCORE_MAX, has ? counted : 0, rt_golds(st, NULL));
    int first = 1;
    for (int i = 0; i < RT_N; i++) {
        if (rt_chal(i) < 0) continue;
        char id[40];
        rt_id(i, id);
        int m = rt_medal(st, i);
        gj_buf_printf(out, "%s{\"id\":\"%s\",\"label\":\"", first ? "" : ",", id);
        first = 0;
        gj_buf_esc(out, rt_label(i));
        gj_buf_printf(out, "\",\"available\":%s,\"medal\":", got[i].ok ? "true" : "false");
        if (m) gj_buf_printf(out, "\"%s\"", RT_MEDAL[m]); else gj_buf_puts(out, "null");
        gj_buf_puts(out, ",\"mapMedal\":");
        if (got[i].ok) gj_buf_printf(out, "\"%s\"", RT_MEDAL[ints[got[i].medal_at].v + 1]); else gj_buf_puts(out, "null");
        char res[24] = "null";
        if (got[i].ok && got[i].time_at >= 0) snprintf(res, sizeof res, "%lld", got[i].ms);
        gj_buf_printf(out, ",\"time\":%s,\"score\":%s,\"targets\":{\"gold\":%lld,\"silver\":%lld,\"bronze\":%lld}}",
                      RT_INFO[i].scored ? "null" : res, RT_INFO[i].scored ? res : "null", RT_INFO[i].t[0], RT_INFO[i].t[1], RT_INFO[i].t[2]);
    }
    gj_buf_puts(out, "]}");
    free(ints);
    cst_free(st);
    cs_close(&s);
    return 0;
}

int cmp_read_racetrials(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) { return rt_read(j, o, err, err_sz); }

typedef struct { int i; int has_medal, medal; int has_res; long long res; } rt_pick_t;

int cmp_racetrials_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    /* _check */
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    jv picks = jv_get(ch, "trials"), rec = jv_get(ch, "recount");
    if (picks.ok && jv_kind(picks) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < jv_len(ch); i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "trials") && strcmp(key, "experimental") && strcmp(key, "recount")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    size_t np = picks.ok ? jv_len(picks) : 0;
    if ((rec.ok && !jv_is_true(rec)) || (!np && !rec.ok)) return cmp_fail(err, err_sz, "bad_request");
    rt_pick_t pk[RT_N];
    int npk = 0;
    for (size_t z = 0; z < np; z++) {
        char key[40];
        jv p;
        if (jv_member_at(picks, z, key, sizeof key, &p) < 0) return cmp_fail(err, err_sz, "bad_request");
        int f = -1;
        for (int i = 0; i < RT_N && f < 0; i++) {
            char id[40];
            if (rt_chal(i) < 0) continue;
            rt_id(i, id);
            if (!strcmp(id, key)) f = i;
        }
        if (f < 0 || jv_kind(p) != JV_OBJ || !jv_len(p) || npk >= RT_N) return cmp_fail(err, err_sz, "bad_request");
        const char *rk = RT_INFO[f].scored ? "score" : "time";
        rt_pick_t *x = &pk[npk];
        memset(x, 0, sizeof *x);
        x->i = f;
        for (size_t q = 0; q < jv_len(p); q++) {
            char k2[16];
            jv v;
            if (jv_member_at(p, q, k2, sizeof k2, &v) < 0) return cmp_fail(err, err_sz, "bad_request");
            if (!strcmp(k2, "medal")) {
                char b[16];
                int m = 0;
                if (jv_kind(v) == JV_STR && jv_str(v, b, sizeof b) == 0)
                    for (int w = 2; w <= 4; w++) if (!strcmp(b, RT_MEDAL[w])) m = w;
                if (!m) return cmp_fail(err, err_sz, "bad_request");
                x->has_medal = 1;
                x->medal = m;
            } else if (!strcmp(k2, rk)) {
                long long lo = RT_INFO[f].scored ? 1 : RT_TIME_MIN, hi = RT_INFO[f].scored ? RT_SCORE_MAX : RT_TIME_MAX;
                if (jv_kind(v) != JV_INT || jv_ll(v, &x->res) < 0 || x->res < lo || x->res > hi) return cmp_fail(err, err_sz, "bad_request");
                x->has_res = 1;
            } else {
                return cmp_fail(err, err_sz, "bad_request");
            }
        }
        int dup = 0;
        for (int q = 0; q < npk; q++) if (pk[q].i == f) { pk[q] = *x; dup = 1; }   /* a repeated key: the last one (json) */
        if (!dup) npk++;
    }
    if (!jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "unverified");

    csave s;
    a2ed ed;
    memset(&ed, 0, sizeof ed);
    int rc = -1;
    rt_int_t *ints = NULL;
    size_t ni = 0;
    uint8_t *t2 = NULL;
    size_t n2 = 0;
    long long *want = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &ed.st, err, err_sz) < 0) goto out;
    const uint8_t *t;
    size_t n;
    if (cs_text(&s, A2_SCRIPT, &t, &n, err, err_sz) < 0) goto out;
    if (rt_ints(t, n, &ints, &ni) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    want = calloc(ni + 1, sizeof *want);
    if (!want) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    for (size_t z = 0; z < ni; z++) want[z] = ints[z].v;
    rt_got_t got[RT_N];
    rt_find(ed.st, ints, ni, got);
    gj_edits ge;
    gj_edits_init(&ge);
    int nchanged = 0, golds = 0;
    for (int q = 0; q < npk; q++) {
        const rt_pick_t *x = &pk[q];
        int i = x->i;
        if (!got[i].ok || (x->has_res && got[i].time_at < 0)) { gj_edits_free(&ge); cmp_fail(err, err_sz, "not_offered"); goto out; }
        if (x->has_medal) {
            int old = rt_medal(ed.st, i);
            golds += (x->medal == 4) - (old == 4);
            ed_put(&ed, J("highestmedal"), RT_INFO[i].c, ST, cv_int(x->medal));
            int at = got[i].medal_at;
            if (ints[at].v != x->medal - 1) {
                char b[24];
                int bl = snprintf(b, sizeof b, "%d", x->medal - 1);
                gj_edits_add(&ge, ints[at].span.s, ints[at].span.e, b, (size_t)bl);
                want[at] = x->medal - 1;
                nchanged++;
            }
        }
        if (x->has_res) {
            ed_put(&ed, rt_base(i), RT_INFO[i].c, ST, cv_int(x->res));
            int at = got[i].time_at;
            if (ints[at].v != x->res) {
                char b[24];
                int bl = snprintf(b, sizeof b, "%lld", x->res);
                gj_edits_add(&ge, ints[at].span.s, ints[at].span.e, b, (size_t)bl);
                want[at] = x->res;
                nchanged++;
            }
        }
    }
    const cmp_a2line_t *L = &CMP_A2_LINES[L_RCHAL];
    if (golds) {
        long long cnt = ed_n(&ed, L->cbase, L->cqual, L->cowner) + golds;
        if (cnt < 0) cnt = 0;
        if (cnt > CMP_A2_RCHAL_N) cnt = CMP_A2_RCHAL_N;
        ed_put(&ed, L->cbase, L->cqual, L->cowner, cv_int(cnt));
        percent(&ed, L_RCHAL, cnt);
    }
    if (jv_is_true(rec)) {
        int bad = 0;
        long long g = rt_golds(ed.st, &bad);
        if (bad) ed.bad = 1;
        int has, ig;
        long long old = rt_val(ed.st, L->cbase, L->cqual, &has, &ig);
        if (!has) old = 0;
        cval oldv = cst_value(ed.st, L->cbase, L->cqual, ST);
        if (!ed.bad && (oldv.k == CV_NONE || cv_num(oldv) != (double)g)) {
            ed_put(&ed, L->cbase, L->cqual, L->cowner, cv_int(g));
            percent(&ed, L_RCHAL, g);
        }
        (void)old;
    }
    if (ed.bad) { gj_edits_free(&ge); cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (!nchanged && !ed.mv.n) { gj_edits_free(&ge); rc = 0; goto out; }
    if (nchanged) {
        int r = gj_edits_apply(&ge, t, n, &t2, &n2);
        gj_edits_free(&ge);
        if (r < 0 || cs_set(&s, A2_SCRIPT, t2, n2, err, err_sz) < 0) { if (r < 0) cmp_fail(err, err_sz, "verify_failed"); goto out; }
    } else {
        gj_edits_free(&ge);
    }
    /* finish */
    cmp_refresh_overall(ed.st);
    {
        int tr = cmp_mirror_into(&s, &ed.mv, err, err_sz);
        if (tr < 0) goto out;
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(ed.st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
        if ((r > 0 || tr || nchanged) && cs_build(&s, err, err_sz) < 0) goto out;
    }
    cst_free(ed.st);
    ed.st = NULL;
    cs_close(&s);
    /* read-back: the same ints in the same order with the planned values, every pick as asked */
    {
        csave s2;
        cstats *st2 = NULL;
        rt_int_t *now = NULL;
        size_t nn = 0;
        int opened = cs_open(&s2, j, err, err_sz) == 0, ok = opened;
        if (ok && (cst_open(&s2, &st2, err, err_sz) < 0 || cs_text(&s2, A2_SCRIPT, &t, &n, err, err_sz) < 0 || rt_ints(t, n, &now, &nn) < 0)) ok = 0;
        if (ok && nn != ni) ok = 0;
        for (size_t z = 0; ok && z < ni; z++) ok = now[z].key == ints[z].key && now[z].v == want[z];
        if (ok) {
            rt_got_t g2[RT_N];
            rt_find(st2, now, nn, g2);
            for (int q = 0; ok && q < npk; q++) {
                const rt_pick_t *x = &pk[q];
                int i = x->i;
                if (x->has_medal) ok = rt_medal(st2, i) == x->medal && g2[i].ok && now[g2[i].medal_at].v + 1 == x->medal;
                if (ok && x->has_res) ok = g2[i].ok && g2[i].time_at >= 0 && g2[i].ms == x->res;
            }
        }
        free(now);
        cst_free(st2);
        if (opened) cs_close(&s2);
        if (!ok) { free(ints); free(want); free(t2); cmp_moves_free(&ed.mv); return cmp_fail(err, err_sz, "verify_failed"); }
    }
    free(ints);
    free(want);
    free(t2);
    cmp_moves_free(&ed.mv);
    cmp_log(log, "completion.raceTrials: %d trial(s)%s", npk, jv_is_true(rec) ? ", recounted" : "");
    return 0;
out:
    free(ints);
    free(want);
    free(t2);
    cmp_moves_free(&ed.mv);
    cst_free(ed.st);
    cs_close(&s);
    return rc;
}

/* ================================================================ trackraces.py
 * {'experimental': true, 'tracks': [ids], 'times': {'longloopccw' | 'gellhornsuper': ms}}: a track's races marked as
 * won, as the VC pick writes them (raceswon rows, the group counters, the best-finish ints, each race's four places in
 * ContentPools), and the two timed races' best time. Port of Save Garage trackraces.py (GPL v3 with its NOTICE terms;
 * see GTA6-NOTICE.txt). */
#define TR_DNF 0xd56f86b2u
#define TR_TIME_MIN 1000
#define TR_TIME_MAX 3599999
#define TR_UNCLEAR 1u                                 /* _places' 'unclear' (no place hash is 1) */
enum { TG_MUD, TG_GEL, TG_BOONE, TG_LC, TG_AMB };
static const char *const TR_GROUP[5] = {"thrillbillymudclubgroup", "gellhornracewaygroup", "hamletboonespeedwaygroup", "lcgroup", "ambrosiagroup"};
typedef struct { uint32_t pool; uint64_t c[8]; int n; } tr_content_t;
typedef struct { uint32_t key; const char *name; int group; } tr_race_t;
typedef struct {
    const char *id, *label;
    tr_content_t content[2]; int ncontent;
    uint32_t rows[8]; int nrows;
    tr_race_t races[8]; int nraces;
    uint32_t time;                                    /* 0: no time */
} tr_track_t;
static const tr_track_t TR_TRACKS[] = {
    {"mudclub", "Thrillbilly Mud Club",
     {{0x9ec1083fu, {2039622518256011525ULL, 15059952780815541214ULL, 17599838790851741887ULL, 4811724570658957761ULL,
                     10185257648005578806ULL, 16784166808144382910ULL, 14320664996387376458ULL, 2239388264970363519ULL}, 8}}, 1,
     {0x138ed13eu, 0x1545ad16u, 0x3bc1fa0eu, 0x4849131cu, 0x7a88f79bu, 0x933828f9u, 0xe9bf7da0u, 0xff7f818au}, 8,
     {{0xf3b0fb25u, "Trash Dash", TG_MUD}, {0x1047b452u, "Sludge Rush", TG_MUD}, {0xe19ad6f9u, "Dirt Slam", TG_MUD},
      {0xfd7c8ebcu, "Muck Scramble", TG_MUD}, {0x2cc46d4bu, "Hog Hustle", TG_MUD}, {0xc5ef1fa2u, "Big Mud", TG_MUD},
      {0x0e56e76au, "Skid Loop", TG_MUD}, {0xdc1902efu, "Figure 8 Blitz", TG_MUD}}, 8, 0},
    {"gellhornboone", "Gellhorn Raceway and Boone Speedway",
     {{0xbfaffcf7u, {7660754032274180637ULL, 9957873496586276405ULL, 17261886506930777255ULL, 18147016645745410066ULL}, 4},
      {0x1db1d389u, {15138881205248943165ULL, 17791781650385063227ULL}, 2}}, 2,
     {0x2c40df1au, 0xbc6ebba5u, 0xbf54853bu, 0xcd8a21a6u, 0xe2b74c00u, 0xf600aec8u}, 6,
     {{0x998aaf1cu, "Gellhorn: Basic Loop", TG_GEL}, {0x857486f0u, "Gellhorn: Short Loop", TG_GEL},
      {0xfd177638u, "Gellhorn: Intermediate Loop CCW", TG_GEL}, {0x6a5650b4u, "Gellhorn: Long Loop", TG_GEL},
      {0x0da211e9u, "Boone: Oval", TG_BOONE}, {0x50ed987fu, "Boone: Figure 8", TG_BOONE}}, 6, 0},
    {"gellhornmore", "Gellhorn Raceway: Rallycross and two CCW loops",
     {{0xbfaffcf7u, {17840055136248928344ULL}, 1}, {0x1f34d7c2u, {1055918245373025402ULL, 12782810242465819753ULL}, 2}}, 2,
     {0x1759b54cu, 0x39ef7a77u, 0x8a528867u}, 3,
     {{0x17a76b0bu, "Rallycross Loop", TG_GEL}, {0xcfc91b9cu, "Short Loop CCW", TG_GEL}, {0xeb50d2abu, "Full Loop CCW", TG_GEL}}, 3, 0},
    {"longloopccw", "Gellhorn Raceway: Long Loop CCW", {{0x1f34d7c2u, {13025858227868371125ULL}, 1}}, 1,
     {0xaad55c3du}, 1, {{0, "Long Loop CCW", TG_GEL}}, 1, 0xd0841d0eu},
    {"gellhornsuper", "Gellhorn Raceway: supercars",
     {{0xb787ddc5u, {9575171683640795916ULL, 10369173055453853368ULL, 7835001531331106742ULL}, 3}}, 1,
     {0x40500734u, 0x968b33a9u, 0xb9dffa52u}, 3,
     {{0, "Basic Loop CCW", TG_GEL}, {0xb3206247u, "Intermediate Loop", TG_GEL}, {0xa2d1c1aau, "Full Loop", TG_GEL}}, 3, 0xe1ecbfe3u},
    {"ambrosia", "Ambrosia Raceway: demolition derby", {{0x5817eb3fu, {13390334994304345520ULL, 4507775264382761673ULL}, 2}}, 1,
     {0xecd5c9f9u, 0xfc237a04u}, 2, {{0xaf734146u, "Demolition Derby: Oval", TG_AMB}, {0xd72fc000u, "Demolition Derby: Figure 8", TG_AMB}}, 2, 0},
    {"animalcrackers", "Animal Crackers",
     {{0xbaa70621u, {1094681648421568734ULL, 4803756959253002185ULL, 6334154882373750684ULL, 8723286411736757189ULL,
                     12844785222174220682ULL, 14923257305148517583ULL, 16619870802636057607ULL, 17826950485965497026ULL}, 8}}, 1,
     {0x063f3aefu, 0x2df90ee6u, 0x3a97b294u, 0x520f3da1u, 0x959544acu, 0xa9710164u, 0xdc4de70du, 0xf2f6f630u}, 8,
     {{0x76ead056u, "Grayson: Red Canyon Run", TG_LC}, {0x553e0d01u, "Grayson: Farm Tour", TG_LC},
      {0xe8c6312bu, "Red Shaw: Strip Mine", TG_LC}, {0xa9118e7du, "Red Shaw: Mountainside", TG_LC},
      {0xe20aa69cu, "Ranchers: Golf Tour", TG_LC}, {0x8eb4ffeau, "Ranchers: Log Jam", TG_LC},
      {0xb560d7e6u, "Big Pine: Wetlands Circuit", TG_LC}, {0xaff8c279u, "Big Pine: Landfill", TG_LC}}, 8, 0},
};
#define TR_N ((int)(sizeof TR_TRACKS / sizeof TR_TRACKS[0]))
static const uint32_t TR_PLACES[4] = {FINISHED, FIRST, SECOND, THIRD};

static const char *tr_place_name(uint32_t p) {
    return p == FIRST ? "first" : p == SECOND ? "second" : p == THIRD ? "third" : p == FINISHED ? "finished" : p == TR_DNF ? "dnf" : NULL;
}

/* the save as trackraces reads it: held ints (last of each key), pool states, ContentPools text */
typedef struct {
    rt_int_t *ints; size_t ni;
    pstate *ps; size_t nps;
    const uint8_t *pt; size_t pn;
    const cstats *st;
} tr_view;

static int tr_held(const tr_view *v, uint32_t key, uint32_t *out) {
    int f = 0;
    for (size_t i = 0; i < v->ni; i++) if (v->ints[i].key == key) { *out = (uint32_t)(v->ints[i].v & 0xffffffffLL); f = 1; }
    return f;
}
static int tr_have(const tr_view *v, uint32_t pool, size_t *at) {
    for (size_t i = 0; i < v->nps; i++) if (v->ps[i].pool == pool) { if (at) *at = v->ps[i].at; return 1; }
    return 0;
}
/* the pool's pairs (malloc'ed), -1 unreadable */
static int tr_pairs(const tr_view *v, uint32_t pool, cpair **pairs, size_t *np) {
    size_t at, as, ae;
    *pairs = NULL;
    *np = 0;
    if (!tr_have(v, pool, &at)) return -1;
    return pool_pairs(v->pt, v->pn, at, pairs, np, &as, &ae);
}

/* place of each race (0: none) -> places[]; -1 a read error */
static int tr_won_before(const tr_view *v, const tr_track_t *tr, const uint32_t *ints, int n, int *out) {
    *out = 0;
    int raced = 0, notfirst = 0;
    for (int i = 0; i < n; i++) if (ints[i]) { raced++; notfirst |= ints[i] != FIRST; }
    for (int c = 0; c < tr->ncontent; c++) if (!tr_have(v, tr->content[c].pool, NULL)) return 0;
    if (!notfirst) return 0;
    int wins = 0;
    for (int c = 0; c < tr->ncontent; c++) {
        cpair *p;
        size_t np;
        if (tr_pairs(v, tr->content[c].pool, &p, &np) < 0) return -1;
        for (int k = 0; k < tr->content[c].n; k++) wins += has_pair(p, np, tr->content[c].c[k], FIRST);
        free(p);
    }
    *out = wins == (tr->races[0].key ? raced : tr->nraces);
    return 0;
}

static int tr_places(const tr_view *v, const tr_track_t *tr, uint32_t *places) {
    for (int i = 0; i < tr->nraces; i++) {
        places[i] = 0;
        if (tr->races[i].key) tr_held(v, tr->races[i].key, &places[i]);
    }
    int timed = tr->races[0].key == 0, won;
    if (tr_won_before(v, tr, timed ? places + 1 : places, timed ? tr->nraces - 1 : tr->nraces, &won) < 0) return -1;
    if (won) {
        for (int i = 0; i < tr->nraces; i++) places[i] = places[i] || (timed && i == 0) ? FIRST : 0;
        return 0;
    }
    if (!timed) return 0;
    uint32_t left[16];
    int nl = 0;
    for (int c = 0; c < tr->ncontent; c++) {
        cpair *p = NULL;
        size_t np = 0;
        if (tr_have(v, tr->content[c].pool, NULL) && tr_pairs(v, tr->content[c].pool, &p, &np) < 0) return -1;
        for (int k = 0; k < tr->content[c].n; k++) {
            uint32_t best = 0;
            static const uint32_t ORDER[4] = {FIRST, SECOND, THIRD, FINISHED};
            for (int o = 0; o < 4 && !best; o++) if (has_pair(p, np, tr->content[c].c[k], ORDER[o])) best = ORDER[o];
            left[nl++] = best;
        }
        free(p);
    }
    for (int i = 1; i < tr->nraces; i++) {
        int f = -1;
        for (int q = 0; q < nl && f < 0; q++) if (left[q] == places[i]) f = q;
        if (f < 0) { places[0] = TR_UNCLEAR; return 0; }
        for (int q = f; q + 1 < nl; q++) left[q] = left[q + 1];
        nl--;
    }
    /* left + places[1:]: what is left goes first (one race without an int) */
    uint32_t rest[8];
    int nr = 0;
    for (int i = 1; i < tr->nraces; i++) rest[nr++] = places[i];
    int k = 0;
    for (int q = 0; q < nl && k < 8; q++) places[k++] = left[q];
    for (int q = 0; q < nr && k < 8; q++) places[k++] = rest[q];
    return 0;
}

/* the pairs a track's pools lack (_missing): how many */
static int tr_missing(const tr_view *v, const tr_track_t *tr, int *nmiss) {
    *nmiss = 0;
    for (int c = 0; c < tr->ncontent; c++) {
        cpair *p;
        size_t np;
        if (tr_pairs(v, tr->content[c].pool, &p, &np) < 0) return -1;
        for (int k = 0; k < tr->content[c].n; k++)
            for (int u = 0; u < 4; u++) *nmiss += !has_pair(p, np, tr->content[c].c[k], TR_PLACES[u]);
        free(p);
    }
    return 0;
}

typedef struct { int ok, done, nrows, nints; uint32_t rows[8]; int ints[8]; uint32_t places[8]; } tr_state_t;

static int tr_state(const tr_view *v, const tr_track_t *tr, tr_state_t *o) {
    memset(o, 0, sizeof *o);
    for (int r = 0; r < tr->nrows; r++) if (!cv_truthy(cst_value(v->st, J("raceswon"), tr->rows[r], ST))) o->rows[o->nrows++] = tr->rows[r];
    if (tr_places(v, tr, o->places) < 0) return -1;
    for (int i = 0; i < tr->nraces; i++) if (o->places[i] != FIRST) o->ints[o->nints++] = i;
    int known = 1;
    for (int i = 0; i < tr->nraces; i++) known &= !o->places[i] || tr_place_name(o->places[i]) != NULL;
    if (tr->time) {
        uint32_t tv = 0;
        long long t = tr_held(v, tr->time, &tv) ? (long long)tv : 0;
        known &= t >= TR_TIME_MIN && t <= TR_TIME_MAX;
    }
    int ok = known;
    for (int c = 0; c < tr->ncontent; c++) ok &= tr_have(v, tr->content[c].pool, NULL);
    for (int r = 0; r < tr->nrows; r++) ok &= cst_value(v->st, J("raceswon"), tr->rows[r], ST).k != CV_NONE;
    ok = ok && (!o->nrows || o->nrows == o->nints);
    int nmiss = 0;
    if (ok && tr_missing(v, tr, &nmiss) < 0) return -1;
    o->ok = ok;
    o->done = ok && !o->nrows && !o->nints && !nmiss;
    return 0;
}

static int tr_view_open(csave *s, const cstats *st, tr_view *v) {
    memset(v, 0, sizeof *v);
    v->st = st;
    const uint8_t *t;
    size_t n;
    if (cs_text(s, A2_SCRIPT, &t, &n, NULL, 0) < 0 || rt_ints(t, n, &v->ints, &v->ni) < 0) return -1;
    if (cs_text(s, A2_POOLS, &v->pt, &v->pn, NULL, 0) < 0 || pool_states(v->pt, v->pn, &v->ps, &v->nps) < 0) {
        free(v->ints);
        v->ints = NULL;
        return -1;
    }
    return 0;
}
static void tr_view_close(tr_view *v) { free(v->ints); free(v->ps); memset(v, 0, sizeof *v); }

/* read() into out (NULL: only done[] / tm[]) */
static int tr_read(gjsav_t *j, gj_buf *out, int *done, long long *tm, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0) { cs_close(&s); return -1; }
    tr_view v;
    int have = tr_view_open(&s, st, &v) == 0;
    if (out) gj_buf_printf(out, "{\"min\":%d,\"max\":%d,\"tracks\":[", TR_TIME_MIN, TR_TIME_MAX);
    for (int i = 0; i < TR_N; i++) {
        const tr_track_t *tr = &TR_TRACKS[i];
        tr_state_t o;
        memset(&o, 0, sizeof o);
        if (have && tr_state(&v, tr, &o) < 0) memset(&o, 0, sizeof o);
        int won = 0;
        for (int r = 0; r < tr->nrows; r++) won += cv_truthy(cst_value(st, J("raceswon"), tr->rows[r], ST));
        uint32_t tv = 0;
        int has_t = o.ok && tr->time && tr_held(&v, tr->time, &tv);
        if (done) done[i] = o.done;
        if (tm) tm[i] = has_t ? (long long)tv : -1;
        if (!out) continue;
        gj_buf_printf(out, "%s{\"id\":\"%s\",\"label\":\"", i ? "," : "", tr->id);
        gj_buf_esc(out, tr->label);
        gj_buf_printf(out, "\",\"available\":%s,\"done\":%s,\"of\":%d,\"won\":%d,\"time\":", o.ok ? "true" : "false",
                      o.done ? "true" : "false", tr->nraces, won);
        if (has_t) gj_buf_printf(out, "%u", tv); else gj_buf_puts(out, "null");
        gj_buf_puts(out, ",\"races\":[");
        for (int r = 0; r < tr->nraces; r++) {
            uint32_t p = o.places[r];
            const char *pn = tr_place_name(p);
            gj_buf_printf(out, "%s{\"name\":\"", r ? "," : "");
            gj_buf_esc(out, tr->races[r].name);
            gj_buf_puts(out, "\",\"place\":");
            if (pn) gj_buf_printf(out, "\"%s\"", pn); else gj_buf_puts(out, "null");
            gj_buf_printf(out, ",\"timed\":%s", tr->races[r].key ? "false" : "true");
            uint32_t last = FIRST;
            if (have && tr->races[r].key && p == FIRST) { last = 0; tr_held(&v, tr->races[r].key, &last); }
            if (tr_place_name(last) && last != FIRST) gj_buf_printf(out, ",\"last\":\"%s\"", tr_place_name(last));
            gj_buf_putc(out, '}');
        }
        gj_buf_puts(out, "]}");
    }
    if (out) gj_buf_puts(out, "]}");
    if (have) tr_view_close(&v);
    cst_free(st);
    cs_close(&s);
    return 0;
}

int cmp_read_trackraces(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) { return tr_read(j, o, NULL, NULL, err, err_sz); }

/* _race_content for one pool: the places pairs its contents lack, appended at the end of its list. -1 layout */
static int tr_add_pairs(ctext *t, uint32_t pool, const uint64_t *c, int nc) {
    pstate *ps;
    size_t nps, at = 0;
    int found = 0;
    if (pool_states(t->p, t->n, &ps, &nps) < 0) return -1;
    for (size_t i = 0; i < nps; i++) if (ps[i].pool == pool) { at = ps[i].at; found = 1; break; }
    free(ps);
    cpair *pairs = NULL;
    size_t np = 0, as = 0, ae = 0;
    if (!found || pool_pairs(t->p, t->n, at, &pairs, &np, &as, &ae) < 0) return -1;
    ctext rows = {0};
    int added = 0;
    char k2[16], k3[16];
    cmp_key(k2, K_CONTENT_ID);
    cmp_key(k3, K_UNLOCK);
    for (int q = 0; q < nc; q++)
        for (int u = 0; u < 4; u++) {
            if (has_pair(pairs, np, c[q], TR_PLACES[u])) continue;
            ct_printf(&rows, "%s{\"%s\":%llu,\"%s\":{\"$data\":\"0x%08x\"}}", added ? "," : "", k2, (unsigned long long)c[q], k3, TR_PLACES[u]);
            added++;
        }
    free(pairs);
    int r = added ? append_rows(t, as, ae, ae > as + 1, &rows) : 0;
    ct_free(&rows);
    return r < 0 ? -1 : 0;
}

/* _vc_best with the given keys: each one's int raised to first from finished/second/third, the missing ones added in
 * keys' order; then the times (the first int of each key). -1 layout */
static int tr_best(ctext *t, const uint32_t *keys, int nk, const uint32_t *tkeys, const long long *tvals, int nt) {
    gj_span arr;
    if (sp_ints(t->p, t->n, &arr) < 0) return -1;
    char kk[16], kv[16];
    cmp_key(kk, 0x6098a50eu);
    cmp_key(kv, 0xf4e53011u);
    int found[64] = {0};
    typedef struct { gj_span v; char rep[24]; } fix;
    fix fx[128];
    int nf = 0, tdone[8] = {0};
    sj_it it;
    gj_span e;
    if (sj_arr(&it, t->p, t->n, arr.s) < 0) return -1;
    size_t last = arr.s + 1;
    int had = 0, r;
    while ((r = sj_arr_next(&it, &e)) == 1) {
        gj_span k, v;
        uint32_t h;
        if (sj_member(t->p, t->n, e.s, kk, &k) < 0 || sj_hexval(t->p, t->n, k.s, &h) < 0 || sj_member(t->p, t->n, e.s, kv, &v) < 0) return -1;
        last = e.e;
        had = 1;
        int in_keys = 0;
        for (int i = 0; i < nk; i++) if (keys[i] == h) { found[i] = 1; in_keys = 1; }
        long long x;
        if (sj_tok_ll(t->p, v, &x) < 0) return -1;
        uint32_t m = (uint32_t)(x & 0xffffffffLL);
        int set = 0;
        if (in_keys && (m == FINISHED || m == SECOND || m == THIRD) && nf < 128) {
            fx[nf].v = v;
            snprintf(fx[nf].rep, sizeof fx[nf].rep, "%u", FIRST);
            nf++;
            set = 1;
        }
        for (int q = 0; q < nt; q++)
            if (tkeys[q] == h && !tdone[q]) {
                tdone[q] = 1;
                if (set) snprintf(fx[nf - 1].rep, sizeof fx[nf - 1].rep, "%lld", tvals[q]);
                else if (nf < 128) { fx[nf].v = v; snprintf(fx[nf].rep, sizeof fx[nf].rep, "%lld", tvals[q]); nf++; }
            }
    }
    if (r < 0) return -1;
    ctext rows = {0};
    int nnew = 0;
    for (int i = 0; i < nk; i++) {
        int dup = 0;
        for (int p = 0; p < i; p++) dup |= keys[p] == keys[i];
        if (found[i] || dup) continue;
        ct_printf(&rows, "%s{\"%s\":{\"$data\":\"0x%08x\"},\"%s\":%u}", nnew ? "," : "", kk, keys[i], kv, FIRST);
        nnew++;
    }
    if (nnew) append_rows(t, arr.s, last, had, &rows);
    ct_free(&rows);
    for (int i = nf - 1; i >= 0; i--) ct_splice(t, fx[i].v.s, fx[i].v.e, fx[i].rep, strlen(fx[i].rep));
    return 0;
}

int cmp_trackraces_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    jv ids = jv_get(ch, "tracks"), times = jv_get(ch, "times");
    if ((ids.ok && !jv_is_list(ids)) || (times.ok && jv_kind(times) != JV_OBJ)) return cmp_fail(err, err_sz, "bad_request");
    size_t nid = ids.ok ? jv_len(ids) : 0, ntm = times.ok ? jv_len(times) : 0;
    if (!nid && !ntm) return cmp_fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < jv_len(ch); i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "tracks") && strcmp(key, "times") && strcmp(key, "experimental")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    int order[TR_N], norder = 0, want[TR_N] = {0};
    for (size_t i = 0; i < nid; i++) {
        jv x = jv_at(ids, i);
        char b[40];
        int f = -1;
        if (jv_kind(x) == JV_STR && jv_str(x, b, sizeof b) == 0)
            for (int q = 0; q < TR_N && f < 0; q++) if (!strcmp(TR_TRACKS[q].id, b)) f = q;
        if (f < 0) return cmp_fail(err, err_sz, "bad_request");
        if (!want[f]) order[norder++] = f;
        want[f] = 1;
    }
    int tt[8], nt = 0;
    long long tv[8];
    for (size_t i = 0; i < ntm; i++) {
        char key[40];
        jv v;
        int f = -1;
        if (jv_member_at(times, i, key, sizeof key, &v) < 0) return cmp_fail(err, err_sz, "bad_request");
        for (int q = 0; q < TR_N && f < 0; q++) if (!strcmp(TR_TRACKS[q].id, key) && TR_TRACKS[q].time) f = q;
        long long x;
        if (f < 0 || jv_kind(v) != JV_INT || jv_ll(v, &x) < 0 || x < TR_TIME_MIN || x > TR_TIME_MAX || nt >= 8)
            return cmp_fail(err, err_sz, "bad_request");
        int dup = -1;
        for (int q = 0; q < nt; q++) if (tt[q] == f) dup = q;
        if (dup >= 0) tv[dup] = x;
        else { tt[nt] = f; tv[nt] = x; nt++; }
    }
    if (!jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "unverified");

    csave s;
    a2ed ed;
    memset(&ed, 0, sizeof ed);
    tr_view v;
    int have_v = 0, rc = -1;
    ctext pt = {0}, sp = {0};
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &ed.st, err, err_sz) < 0) goto out;
    if (tr_view_open(&s, ed.st, &v) < 0) { cmp_fail(err, err_sz, "bad_request"); goto out; }
    have_v = 1;
    int nlog = 0, total = 0, todo[TR_N], ntodo = 0;
    uint32_t keys[64];
    int nk = 0;
    for (int q = 0; q < norder; q++) {
        const tr_track_t *tr = &TR_TRACKS[order[q]];
        tr_state_t o;
        if (tr_state(&v, tr, &o) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (!o.ok) { cmp_fail(err, err_sz, "not_offered"); goto out; }
        if (o.done) continue;
        for (int r = 0; r < o.nrows; r++) {
            ed_put(&ed, J("raceswon"), o.rows[r], ST, cv_int(1));
            ed_add(&ed, J("racesplayed"), o.rows[r], ST, 1);
        }
        if (o.nrows) {
            int seen[5] = {0};
            for (int r = 0; r < tr->nraces; r++) {
                int g = tr->races[r].group;
                if (seen[g]) continue;
                seen[g] = 1;
                int n = 0, nw = 0;
                for (int k = 0; k < o.nints; k++) n += tr->races[o.ints[k]].group == g;
                for (int k = 0; k < tr->nraces; k++) nw += tr->races[k].group == g && !o.places[k];
                static const char *const BASES[5] = {"uniqueraceswon", "raceswon", "racesplayed", "racescompleted", "firstplacereached"};
                for (int b = 0; b < 5; b++) if (n) ed_add(&ed, J(BASES[b]), J(TR_GROUP[g]), ST, n);
                if (nw) ed_add(&ed, J("uniqueracesplayed"), J(TR_GROUP[g]), ST, nw);
            }
        }
        total += o.nrows;
        for (int r = 0; r < tr->nraces; r++) if (tr->races[r].key && nk < 64) keys[nk++] = tr->races[r].key;
        todo[ntodo++] = order[q];
        nlog++;
        cmp_log(log, "completion.trackRaces: %s: %d race(s) marked as won", tr->label, o.nrows);
    }
    for (int q = 0; q < nt; q++) {
        tr_state_t o;
        if (tr_state(&v, &TR_TRACKS[tt[q]], &o) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (!o.ok) { cmp_fail(err, err_sz, "not_offered"); goto out; }
        uint32_t cur = 0;
        tr_held(&v, TR_TRACKS[tt[q]].time, &cur);
        if ((long long)cur != tv[q]) { nlog++; cmp_log(log, "completion.trackRaces: %s: best time %u -> %lld", TR_TRACKS[tt[q]].label, cur, tv[q]); }
    }
    if (ed.bad) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (!nlog) { rc = 0; goto out; }
    if (total) counter(&ed, L_RACES, total);
    if (ed.bad) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    int keep = 0;
    if (ct_set(&pt, v.pt, v.pn) < 0) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    for (int q = 0; q < ntodo; q++) {
        const tr_track_t *tr = &TR_TRACKS[todo[q]];
        for (int c = 0; c < tr->ncontent; c++)
            if (tr_add_pairs(&pt, tr->content[c].pool, tr->content[c].c, tr->content[c].n) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    }
    if (pt.n != v.pn || memcmp(pt.p, v.pt, pt.n)) {
        if (cs_set(&s, A2_POOLS, pt.p, pt.n, err, err_sz) < 0) goto out;
        keep = 1;
    }
    {
        const uint8_t *t;
        size_t n;
        if (cs_text(&s, A2_SCRIPT, &t, &n, err, err_sz) < 0 || ct_set(&sp, t, n) < 0) goto out;
        uint32_t tkeys[8];
        for (int q = 0; q < nt; q++) tkeys[q] = TR_TRACKS[tt[q]].time;
        if (tr_best(&sp, keys, nk, tkeys, tv, nt) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (sp.n != n || memcmp(sp.p, t, n)) {
            if (cs_set(&s, A2_SCRIPT, sp.p, sp.n, err, err_sz) < 0) goto out;
            keep = 1;
        }
    }
    tr_view_close(&v);
    have_v = 0;
    /* finish */
    cmp_refresh_overall(ed.st);
    {
        int tr = cmp_mirror_into(&s, &ed.mv, err, err_sz);
        if (tr < 0) goto out;
        uint8_t *o = NULL;
        size_t on = 0;
        int r = cst_apply(ed.st, &o, &on, err, err_sz);
        if (r < 0) goto out;
        if (r > 0) { int w = cs_set(&s, SEC_STATS, o, on, err, err_sz); free(o); if (w < 0) goto out; }
        if ((r > 0 || tr || keep) && cs_build(&s, err, err_sz) < 0) goto out;
    }
    cst_free(ed.st);
    ed.st = NULL;
    cs_close(&s);
    ct_free(&pt);
    ct_free(&sp);
    cmp_moves_free(&ed.mv);
    /* read-back: every track asked for done, every time as asked */
    {
        int done[TR_N];
        long long tm[TR_N];
        if (tr_read(j, NULL, done, tm, err, err_sz) < 0) return -1;
        for (int q = 0; q < norder; q++) if (!done[order[q]]) return cmp_fail(err, err_sz, "verify_failed");
        for (int q = 0; q < nt; q++) if (tm[tt[q]] != tv[q]) return cmp_fail(err, err_sz, "verify_failed");
    }
    return 0;
out:
    if (have_v) tr_view_close(&v);
    ct_free(&pt);
    ct_free(&sp);
    cmp_moves_free(&ed.mv);
    cst_free(ed.st);
    cs_close(&s);
    return rc;
}
