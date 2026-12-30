/* GTA VI Completion: collectibles (magazines, books, cards, watches, magazine styles, flamingos, scan targets, unnamed
 * keys, Kenton's treasures, the extra pickups) and the repairs that put marked entries back.
 *
 * Port of Save Garage collectibles2.py's apply and the readers it needs (Copyright (C) 2026 NotHGM / Save Garage
 * contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt). The collectible card items
 * (card_items 'give', the card_items repair and cards_back) put rows into the inventories and are refused here with
 * not_offered, nothing written. */
#include "gta6_cmp.h"
#include "gta6_completion_data.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define J(s) g6_joaat(s)
#define SEC_STATS 0x0635cbd9u
#define SEC_COLL 0xe4fcc5fau
#define SEC_SPAWN 0xec2a7ce9u
#define AHOL_MAP 0x570bff9cu
#define ST CST_STORY
#define TP CMP_TP
#define DONE 5
#define RETURNED 7
#define SWEEP_MIN 20
#define KENTON_BURST 20
#define KENTON_BURST_S 150
#define B_SLOT_TAKEN 0x0e3a164eu
#define B_SLOT_ITEM 0x6112a557u

enum { C_MAG, C_BOOK, C_CARDS, C_WATCH, C_STYLE, C_FLAM, C_SCAN, C_UNID, C_KENTON, C_EXTRAS, C_N };
static const char *const CNAME[C_N] = {"magazines", "bookswaps", "cards", "watches", "magazinestyles", "flamingos",
                                       "scantargets", "unidentified", "kenton", "extras"};
static const char *const SEL_CODE[C_N] = {"unknown_magazine", "unknown_bookswap", "unknown_card", "unknown_watch", "unknown_style",
                                          "unknown_flamingo", "unknown_scan", "unknown_collectible", "unknown_kenton", "unknown_extra"};
enum { R_CARD_ITEMS, R_WYMAN, R_HIDEOUT, R_CARDS_BACK, R_MS_UNLOCK, R_MS_BACK, R_KENTON_BACK, R_N };
static const char *const RNAME[R_N] = {"card_items", "wyman_shells", "hideout_watches", "cards_back", "magazine_styles_unlock",
                                       "magazine_styles_back", "kenton_back"};
static const char *const REXP[R_N] = {NULL, "wymanshells", "hideoutwatches", "cardsback", "magstyleunlock", "magstylesback", "kentonback"};

/* ---------------------------------------------------------------- the two tables */
typedef struct {
    int u;                          /* 1 UniqueCollectibles (keys, time, flags), 0 Infinite (+ found, turned in) */
    int n, ncols;                   /* entries, columns after keys */
    uint32_t *key;
    long long *val[4];              /* time, flags, found, turned in */
    gj_span inner[5];               /* each column's content span (0 keys) */
    gj_span *tok[5];
    long long *ev[4];               /* queued new values (a column's edits) */
    uint8_t *has[4];
    int any[4];
} ctab;

typedef struct { ctab t[2]; } ctabs;   /* [0] unique, [1] infinite */

static void tabs_free(ctabs *T) {
    for (int k = 0; k < 2; k++) {
        ctab *t = &T->t[k];
        free(t->key);
        for (int c = 0; c < 5; c++) free(t->tok[c]);
        for (int c = 0; c < 4; c++) { free(t->val[c]); free(t->ev[c]); free(t->has[c]); }
    }
    memset(T, 0, sizeof *T);
}

static int tabs_load(ctabs *T, const uint8_t *t, size_t n) {
    char ks[16];
    gj_span root;
    memset(T, 0, sizeof *T);
    if (sj_walk(t, n, &root, CMP_CODE, cmp_key(ks, SEC_COLL), (const char *)NULL) < 0) return -1;
    static const char *const TN[2] = {"InfiniteCollectibles", "UniqueCollectibles"};
    for (int k = 0; k < 2; k++) {
        ctab *C = &T->t[k];
        int u = k;                                  /* [0] infinite (index 'I'), [1] unique ('U') */
        static const char *const NM[5] = {"keys", "timestampsSec", "stateFlags", "foundCounts", "turnedInCounts"};
        gj_span tv;
        char kt[16];
        if (sj_member(t, n, root.s, cmp_key(kt, J(TN[k])), &tv) < 0) return -1;
        C->u = u;
        C->ncols = u ? 2 : 4;
        C->n = u ? 722 : 887;
        for (int c = 0; c < 1 + C->ncols; c++) {
            char kk[16];
            gj_span v;
            int has;
            size_t nt = 0;
            if (sj_member(t, n, tv.s, cmp_key(kk, J(NM[c])), &v) < 0 || t[v.s] != '{') { tabs_free(T); return -1; }
            if (sj_typed(t, n, v.s, &has, &C->inner[c], &C->tok[c], &nt) < 0 || !has || (int)nt != C->n) { tabs_free(T); return -1; }
        }
        C->key = malloc(C->n * sizeof *C->key);
        for (int c = 0; c < C->ncols; c++) {
            C->val[c] = malloc(C->n * sizeof **C->val);
            C->ev[c] = calloc(C->n, sizeof **C->ev);
            C->has[c] = calloc(C->n, 1);
        }
        for (int i = 0; i < C->n; i++) {
            long long x;
            if (sj_tok_ll(t, C->tok[0][i], &x) < 0) { tabs_free(T); return -1; }
            C->key[i] = (uint32_t)(x & 0xffffffffLL);
            for (int c = 0; c < C->ncols; c++) {
                if (sj_tok_ll(t, C->tok[1 + c][i], &x) < 0) { tabs_free(T); return -1; }
                C->val[c][i] = x;
            }
        }
    }
    return 0;
}

#define TU(T) (&(T)->t[1])
#define TI(T) (&(T)->t[0])

static int tab_first(const ctab *C, uint32_t k) {
    for (int i = 0; i < C->n; i++) if (C->key[i] == k) return i;
    return -1;
}

/* the entry's columns (time, flags[, found, turned in]) with the queued edits when with_edits */
static void tab_entry(const ctab *C, int i, int with_edits, long long e[4]) {
    for (int c = 0; c < 4; c++) e[c] = 0;
    for (int c = 0; c < C->ncols; c++) e[c] = (with_edits && C->has[c][i]) ? C->ev[c][i] : C->val[c][i];
}
static long long tab_flags(const ctab *C, int i, int with_edits) {
    return (with_edits && C->has[1][i]) ? C->ev[1][i] : C->val[1][i];
}
static int is_found(long long f) { return f == DONE || f == RETURNED; }
static int entry_any(const long long *e) { return e[0] || e[1] || e[2] || e[3]; }

/* how many entries of the two tables carry timestamp ts (a bulk edit shares one) */
static int stamp_count(const ctabs *T, long long ts) {
    int c = 0;
    if (!ts) return 0;
    for (int k = 0; k < 2; k++) for (int i = 0; i < T->t[k].n; i++) c += T->t[k].val[0][i] == ts;
    return c;
}

static void mark_edit(ctab *C, int col, int i, long long v) { C->ev[col][i] = v; C->has[col][i] = 1; C->any[col] = 1; }
static void reset_entry(ctab *C, int i) { for (int c = 0; c < C->ncols; c++) mark_edit(C, c, i, 0); }

/* _write: the queued columns' tokens in place */
static int tabs_write(const uint8_t *t, size_t n, const ctabs *T, ctext *out) {
    typedef struct { gj_span span; ctext w; } job;
    job jobs[10];
    int nj = 0;
    for (int k = 0; k < 2; k++) {
        const ctab *C = &T->t[k];
        for (int c = 0; c < C->ncols; c++) {
            if (!C->any[c]) continue;
            job *jb = &jobs[nj++];
            memset(&jb->w, 0, sizeof jb->w);
            jb->span = C->inner[1 + c];
            for (int i = 0; i < C->n; i++) {
                if (i) ct_put(&jb->w, ",", 1);
                if (C->has[c][i]) ct_printf(&jb->w, "%lld", C->ev[c][i]);
                else ct_put(&jb->w, t + C->tok[1 + c][i].s, C->tok[1 + c][i].e - C->tok[1 + c][i].s);
            }
        }
    }
    for (int a = 0; a < nj; a++)
        for (int b = a + 1; b < nj; b++)
            if (jobs[b].span.s > jobs[a].span.s) { job x = jobs[a]; jobs[a] = jobs[b]; jobs[b] = x; }
    if (ct_set(out, t, n) < 0) return -1;
    for (int a = 0; a < nj; a++) {
        ct_splice(out, jobs[a].span.s, jobs[a].span.e, jobs[a].w.p ? jobs[a].w.p : (uint8_t *)"", jobs[a].w.n);
        ct_free(&jobs[a].w);
    }
    return 0;
}

/* ---------------------------------------------------------------- key sets */
typedef struct { const uint32_t *k; const char **nm; int n; } kset;

static int in_u32s(const uint32_t *a, int n, uint32_t x) {
    for (int i = 0; i < n; i++) if (a[i] == x) return 1;
    return 0;
}
static int in_named(const cmp_named_t *a, int n, uint32_t x) {
    for (int i = 0; i < n; i++) if (a[i].hash == x) return 1;
    return 0;
}
static int known_unique(uint32_t k) {
    return in_u32s(CMP_C_HOOPS, CMP_C_HOOPS_N, k) || in_u32s(CMP_C_AHOL, CMP_C_AHOL_N, k) || in_named(CMP_C_FLAMINGOS, CMP_C_FLAMINGOS_N, k) ||
           in_named(CMP_C_MAGAZINES, CMP_C_MAGAZINES_N, k) || in_named(CMP_C_BOOKSWAPS, CMP_C_BOOKSWAPS_N, k) ||
           in_named(CMP_C_WATCHES, CMP_C_WATCHES_N, k) || in_named(CMP_C_MAGSTYLES, CMP_C_MAGSTYLES_N, k) ||
           in_named(CMP_C_WYMAN, CMP_C_WYMAN_N, k) || in_u32s(CMP_C_SCAN146, CMP_C_SCAN146_N, k) ||
           in_u32s(CMP_C_KENTON, CMP_C_KENTON_N, k) || in_u32s(CMP_C_SHELLS, CMP_C_SHELLS_N, k);
}

/* the unique keys no group names, in the table's order, once each */
static int unnamed_unique(const ctabs *T, uint32_t *out) {
    const ctab *U = TU(T);
    int n = 0;
    for (int i = 0; i < U->n; i++) {
        uint32_t k = U->key[i];
        if (known_unique(k) || in_u32s(out, n, k)) continue;
        out[n++] = k;
    }
    return n;
}

/* True when every key's first entry is found (flags 5 or 7), counting the queued edits */
static int all_found(const ctab *C, const uint32_t *keys, int n) {
    for (int q = 0; q < n; q++) {
        int i = tab_first(C, keys[q]);
        if (i < 0 || !is_found(tab_flags(C, i, 1))) return 0;
    }
    return 1;
}
static int all_found_named(const ctab *C, const cmp_named_t *a, int n) {
    for (int q = 0; q < n; q++) {
        int i = tab_first(C, a[q].hash);
        if (i < 0 || !is_found(tab_flags(C, i, 1))) return 0;
    }
    return 1;
}

static int swept(const ctabs *T, const ctab *C, uint32_t k) {
    int i = tab_first(C, k);
    if (i < 0) return 0;
    long long e[4];
    tab_entry(C, i, 0, e);
    return is_found(e[1]) && stamp_count(T, e[0]) >= SWEEP_MIN;
}

/* a hideout's watch slot is taken (gangs.py: 0e3a164e under a slot whose 6112a557 label is a watch) */
static int hideout_taken(const cstats *st, uint32_t owner) {
    for (int q = 0; q < CMP_G_SLOTS_N; q++) {
        cval item = cst_value(st, B_SLOT_ITEM, CMP_G_SLOTS[q], owner);
        if (item.k == CV_NONE || !cv_truthy(item)) continue;
        const char *lab = NULL;
        for (int i = 0; i < CMP_G_ITEMS_N; i++) if (CMP_G_ITEMS[i].hash == (uint32_t)(item.i & 0xffffffffLL)) lab = CMP_G_ITEMS[i].name;
        if (!lab || !(!strcmp(lab, "Crowex Watch") || !strcmp(lab, "Blanc & Giroux Watch") || !strcmp(lab, "Novak Watch"))) continue;
        cval tk = cst_value(st, B_SLOT_TAKEN, CMP_G_SLOTS[q], owner);
        if (tk.k != CV_NONE && cv_truthy(tk)) return 1;
    }
    return 0;
}

static uint32_t watch_key(const char *name) {
    for (int i = 0; i < CMP_C_WATCHES_N; i++) if (!strcmp(CMP_C_WATCHES[i].name, name)) return CMP_C_WATCHES[i].hash;
    return 0;
}

static int line_of(const char *key) {
    for (int i = 0; i < CMP_LINES_N; i++) if (!strcmp(CMP_LINES[i].key, key)) return i;
    return -1;
}

/* checklist line's counter the way _line reads it: round(percent * of / 100); -1 when the percentage row is missing */
static int line_value(const cstats *st, const char *key, long long *val, int *of, uint32_t *qual) {
    int li = line_of(key);
    const cmp_line_t *L = &CMP_LINES[li];
    cval p = cst_value(st, TP, L->qual, ST);
    *of = L->of;
    *qual = L->qual;
    if (p.k == CV_NONE) return -1;
    *val = (long long)nearbyint(cv_num(p) * L->of / 100.0);
    return 0;
}

/* ---------------------------------------------------------------- selections */
typedef struct { const char *label; uint32_t key; } selitem;
typedef struct { selitem *v; int n; } sel;

static void sel_add(sel *s, const char *label, uint32_t key) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i].label, label) && s->v[i].key == key) return;
    s->v = realloc(s->v, (s->n + 1) * sizeof *s->v);
    s->v[s->n].label = label;
    s->v[s->n].key = key;
    s->n++;
}
static void sel_free(sel *s) { free(s->v); memset(s, 0, sizeof *s); }

typedef struct { const char *label; uint32_t key; } uitem;
typedef struct { uitem *v; int n; char (*lab)[12]; } universe;

static void uni_free(universe *u) { free(u->v); free(u->lab); memset(u, 0, sizeof *u); }
static void uni_add(universe *u, const char *l, uint32_t k) {
    u->v = realloc(u->v, (u->n + 1) * sizeof *u->v);
    u->v[u->n].label = l;
    u->v[u->n].key = k;
    u->n++;
}

/* one category's universe {label: key} (the single-table ones) */
static int universe_of(int c, const ctabs *T, universe *u) {
    memset(u, 0, sizeof *u);
    switch (c) {
        case C_SCAN:
            u->lab = calloc(CMP_C_SCAN146_N, sizeof *u->lab);
            for (int n = 0; n < CMP_C_SCAN146_N; n++) { snprintf(u->lab[n], sizeof u->lab[n], "%03d", n + 1); uni_add(u, u->lab[n], CMP_C_SCAN146[n]); }
            return 0;
        case C_UNID: {
            uint32_t un[1024];
            int n = unnamed_unique(T, un);
            u->lab = calloc(n ? n : 1, sizeof *u->lab);
            for (int i = 0; i < n; i++) { snprintf(u->lab[i], sizeof u->lab[i], "%08x", un[i]); uni_add(u, u->lab[i], un[i]); }
            return 0;
        }
        case C_MAG: for (int i = 0; i < CMP_C_MAGAZINES_N; i++) uni_add(u, CMP_C_MAGAZINES[i].name, CMP_C_MAGAZINES[i].hash); return 0;
        case C_BOOK: for (int i = 0; i < CMP_C_BOOKSWAPS_N; i++) uni_add(u, CMP_C_BOOKSWAPS[i].name, CMP_C_BOOKSWAPS[i].hash); return 0;
        case C_CARDS:
            u->lab = calloc(CMP_C_CARDS_N, sizeof *u->lab);
            for (int i = 0; i < CMP_C_CARDS_N; i++) { snprintf(u->lab[i], sizeof u->lab[i], "%08x", CMP_C_CARDS[i].key); uni_add(u, u->lab[i], CMP_C_CARDS[i].key); }
            return 0;
        case C_WATCH: for (int i = 0; i < CMP_C_WATCHES_N; i++) uni_add(u, CMP_C_WATCHES[i].name, CMP_C_WATCHES[i].hash); return 0;
        case C_STYLE: for (int i = 0; i < CMP_C_MAGSTYLES_N; i++) uni_add(u, CMP_C_MAGSTYLES[i].name, CMP_C_MAGSTYLES[i].hash); return 0;
        case C_FLAM: for (int i = 0; i < CMP_C_FLAMINGOS_N; i++) uni_add(u, CMP_C_FLAMINGOS[i].name, CMP_C_FLAMINGOS[i].hash); return 0;
    }
    return -1;
}

/* _select: 'all' or a list of names / hex ids -> picks in a fixed order; err code in *code */
static int select_items(jv choice_sel, int have, const universe *u, const char *code, sel *out, const char **ecode) {
    memset(out, 0, sizeof *out);
    if (!have || (jv_kind(choice_sel) == JV_STR && jv_str_eq(choice_sel, "all"))) {
        for (int i = 0; i < u->n; i++) sel_add(out, u->v[i].label, u->v[i].key);
        return 0;
    }
    if (jv_kind(choice_sel) != JV_ARR) { *ecode = "bad_request"; return -1; }
    for (size_t q = 0; q < jv_len(choice_sel); q++) {
        jv x = jv_at(choice_sel, q);
        char b[64];
        if (jv_kind(x) == JV_STR) { if (jv_str(x, b, sizeof b) < 0) { *ecode = code; sel_free(out); return -1; } }
        else if (jv_kind(x) == JV_INT) { long long v = 0; jv_ll(x, &v); snprintf(b, sizeof b, "%lld", v); }
        else { *ecode = code; sel_free(out); return -1; }
        for (char *p = b; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
        int hit = -1;
        for (int i = 0; i < u->n; i++) if (!strcmp(u->v[i].label, b)) { hit = i; break; }
        if (hit < 0) {
            char s2[64];
            size_t w = 0;
            for (const char *p = b; *p;) {                    /* x.replace('0x', '') */
                if (p[0] == '0' && p[1] == 'x') { p += 2; continue; }
                if (w + 1 < sizeof s2) s2[w++] = *p;
                p++;
            }
            s2[w] = 0;
            for (int i = 0; i < u->n; i++) {
                char h[16];
                snprintf(h, sizeof h, "%08x", u->v[i].key);
                if (!strcmp(h, s2)) { hit = i; break; }
            }
        }
        if (hit < 0) { *ecode = code; sel_free(out); return -1; }
        sel_add(out, u->v[hit].label, u->v[hit].key);
    }
    return 0;
}

/* ---------------------------------------------------------------- the marking jobs */
typedef struct { int table; const selitem *keys; int nkeys; long long col[4]; int has[4]; } job_t;

/* _mark: entries still all zero get the column values; returns how many (-1 layout_changed) */
static int mark_keys(ctabs *T, int table, const selitem *keys, int nkeys, const long long *colv, const int *colhas) {
    ctab *C = table ? TU(T) : TI(T);
    int n = 0;
    for (int q = 0; q < nkeys; q++) {
        int i = tab_first(C, keys[q].key);
        if (i < 0) return -1;
        long long cur[4];
        tab_entry(C, i, 0, cur);
        if (is_found(cur[1])) continue;
        if (entry_any(cur)) continue;                     /* entry_kept */
        if (C->has[1][i]) continue;
        for (int c = 0; c < C->ncols; c++) if (colhas[c]) mark_edit(C, c, i, colv[c]);
        n++;
    }
    return n;
}

/* how many of keys this edit marks (their first entry is among the queued flag edits) */
static int newly_u32(const ctab *C, const uint32_t *keys, int n) {
    int c = 0;
    for (int q = 0; q < n; q++) {
        int dup = 0;
        for (int p = 0; p < q; p++) dup |= keys[p] == keys[q];
        if (dup) continue;
        int i = tab_first(C, keys[q]);
        if (i >= 0 && C->has[1][i]) c++;
    }
    return c;
}

/* ---------------------------------------------------------------- misc readers */
static int save_time(csave *s, long long *now) {
    const uint8_t *t;
    size_t n;
    gj_span v;
    char k1[16], k2[16], k3[16], k4[16], k5[16];
    if (cs_text(s, SEC_SPAWN, &t, &n, NULL, 0) < 0) return -1;
    if (sj_walk(t, n, &v, cmp_key(k1, 0x24d043f2u), cmp_key(k2, SEC_SPAWN), cmp_key(k3, 0x45a134ecu), cmp_key(k4, 0xdee94c27u),
                cmp_key(k5, 0xebeb1c7fu), (const char *)NULL) < 0) return -1;
    return sj_tok_ll(t, v, now);
}

static int has_u32(const uint32_t *a, size_t n, uint32_t x) {
    for (size_t i = 0; i < n; i++) if (a[i] == x) return 1;
    return 0;
}

/* aliases as collectibles2.ALIASES expands a name; returns how many categories (0: not an alias) */
static int expand_alias(const char *name, int *out) {
    if (!strcmp(name, "styles")) { out[0] = C_WATCH; out[1] = C_STYLE; return 2; }
    if (!strcmp(name, "underwater") || !strcmp(name, "waink")) { out[0] = C_SCAN; return 1; }
    if (!strcmp(name, "playlists")) { out[0] = C_UNID; return 1; }
    if (!strcmp(name, "flamingoplaylists")) { out[0] = C_FLAM; out[1] = C_UNID; return 2; }
    if (!strcmp(name, "everything")) {
        int o[10] = {C_MAG, C_CARDS, C_WATCH, C_BOOK, C_STYLE, C_FLAM, C_SCAN, C_UNID, C_KENTON, C_EXTRAS};
        memcpy(out, o, sizeof o);
        return 10;
    }
    return 0;
}
static int cat_of(const char *name) {
    for (int i = 0; i < C_N; i++) if (!strcmp(CNAME[i], name)) return i;
    return -1;
}

typedef struct { char v[48][40]; int n; } strset;
static void ss_add(strset *s, const char *x) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i], x)) return;
    if (s->n < 48) snprintf(s->v[s->n++], 40, "%s", x);
}
static int ss_has(const strset *s, const char *x) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i], x)) return 1;
    return 0;
}
/* exp |= the alias members of name (category names of the alias) */
static void ss_alias(strset *s, const char *name) {
    int o[10];
    int n = expand_alias(name, o);
    for (int i = 0; i < n; i++) ss_add(s, CNAME[o[i]]);
}

static const char *const MS_GROUPS[4] = {"tattoo", "makeup", "hairstylefemale", "hairstylemale"};

/* ---------------------------------------------------------------- apply */
#define FAIL(code) do { cmp_fail(err, err_sz, code); goto out; } while (0)

int cmp_collectibles_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    if (jv_kind(ch) != JV_OBJ) return cmp_fail(err, err_sz, "bad_request");
    /* categories */
    jv rawj = jv_get(ch, "categories");
    int cats[32], ncat = 0;
    int raw_all = !rawj.ok || (jv_kind(rawj) == JV_STR && jv_str_eq(rawj, "all"));
    strset names;
    names.n = 0;
    char namebuf[32][40];
    int nnames = 0;
    if (raw_all) { cats[ncat++] = C_MAG; cats[ncat++] = C_CARDS; cats[ncat++] = C_WATCH; }
    else if (jv_kind(rawj) != JV_ARR) return cmp_fail(err, err_sz, "bad_request");
    else {
        for (size_t i = 0; i < jv_len(rawj); i++) {
            jv x = jv_at(rawj, i);
            char b[40];
            int o[10], k;
            if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0) { b[0] = '?'; b[1] = 0; }
            if (nnames < 32) snprintf(namebuf[nnames++], 40, "%s", b);
            k = expand_alias(b, o);
            if (!k) { int c = cat_of(b); o[0] = c < 0 ? 99 : c; k = 1; }
            for (int q = 0; q < k; q++) {
                int dup = 0;
                for (int p = 0; p < ncat; p++) dup |= cats[p] == o[q];
                if (!dup && ncat < 32) cats[ncat++] = o[q];
            }
        }
    }
    /* experimental opt-ins */
    strset exp;
    exp.n = 0;
    jv ej = jv_get(ch, "experimental");
    if (ej.ok && jv_truthy(ej)) {
        if (jv_kind(ej) == JV_ARR) {
            for (size_t i = 0; i < jv_len(ej); i++) {
                jv x = jv_at(ej, i);
                char b[40];
                if (jv_kind(x) != JV_STR || jv_str(x, b, sizeof b) < 0) return cmp_fail(err, err_sz, "bad_request");
                ss_add(&exp, b);
            }
        } else if (jv_kind(ej) == JV_STR) {
            char b[40], one[2] = {0, 0};
            jv_str(ej, b, sizeof b);
            for (char *p = b; *p; p++) { one[0] = *p; ss_add(&exp, one); }
        } else return cmp_fail(err, err_sz, "bad_request");
    }
    {
        strset base = exp;
        for (int i = 0; i < base.n; i++) ss_alias(&exp, base.v[i]);
        for (int i = 0; i < nnames; i++) if (!raw_all && !strcmp(namebuf[i], "everything")) ss_alias(&exp, "everything");
    }
    for (int q = 0; q < ncat; q++) {
        int c = cats[q];
        if (c == 99 || c < 0) return cmp_fail(err, err_sz, "unknown_category");
        if (CMP_C_CATS[c].state == 1 && !ss_has(&exp, CNAME[c])) return cmp_fail(err, err_sz, "unproven_format");
    }
    /* repairs */
    int rep[R_N] = {0};
    jv rj = jv_get(ch, "repair");
    if (rj.ok && jv_truthy(rj)) {
        if (jv_kind(rj) != JV_ARR) return cmp_fail(err, err_sz, "bad_request");
        for (size_t i = 0; i < jv_len(rj); i++) {
            jv x = jv_at(rj, i);
            char b[40];
            int hit = -1;
            if (jv_kind(x) == JV_STR && jv_str(x, b, sizeof b) == 0) for (int r = 0; r < R_N; r++) if (!strcmp(RNAME[r], b)) hit = r;
            if (hit < 0) return cmp_fail(err, err_sz, "bad_request");
            rep[hit] = 1;
        }
        for (int r = 0; r < R_N; r++) if (rep[r] && REXP[r] && !ss_has(&exp, REXP[r])) return cmp_fail(err, err_sz, "unproven_format");
    }
    int in_cats[C_N] = {0};
    for (int q = 0; q < ncat; q++) in_cats[cats[q]] = 1;
    jv ci = jv_get(ch, "card_items");
    int ci_skip = ci.ok && jv_str_eq(ci, "skip"), ci_give = ci.ok && jv_str_eq(ci, "give");
    if (in_cats[C_CARDS] && !ci_skip && !ci_give) return cmp_fail(err, err_sz, "card_items_unknown");
    if (in_cats[C_WATCH] && !jv_str_eq(jv_get(ch, "watch_items"), "skip")) return cmp_fail(err, err_sz, "watch_items_unknown");
    int give = (in_cats[C_CARDS] && ci_give) || rep[R_CARD_ITEMS];
    if (give) {
        jv w = jv_get(ch, "card_character");
        if (!jv_str_eq(w, "lucia") && !jv_str_eq(w, "jason")) return cmp_fail(err, err_sz, "bad_request");
    }
    int sets_pick = in_cats[C_CARDS] && jv_str_eq(jv_get(ch, "cards"), "sets_but_one");
    if (sets_pick && (!ss_has(&exp, "cardsets") || !ci_give)) return cmp_fail(err, err_sz, !ss_has(&exp, "cardsets") ? "unproven_format" : "bad_request");
    if (rep[R_CARDS_BACK]) {
        if (in_cats[C_CARDS]) return cmp_fail(err, err_sz, "bad_request");
        jv bs = jv_get(ch, "card_sets");
        if (!(jv_kind(bs) == JV_STR && jv_str_eq(bs, "all"))) {
            if (jv_kind(bs) != JV_ARR || !jv_len(bs)) return cmp_fail(err, err_sz, "bad_request");
            for (size_t i = 0; i < jv_len(bs); i++) {
                jv x = jv_at(bs, i);
                char b[64];
                int ok = 0;
                if (jv_kind(x) == JV_STR && jv_str(x, b, sizeof b) == 0)
                    for (int c = 0; c < CMP_C_CARDS_N; c++) ok |= !strcmp(CMP_C_CARDS[c].team, b);
                if (!ok) return cmp_fail(err, err_sz, "unknown_card_set");
            }
        }
    }
    if (rep[R_KENTON_BACK] && in_cats[C_KENTON]) return cmp_fail(err, err_sz, "bad_request");
    int mag_back[4] = {0};
    int have_mag_back = 0;
    if (rep[R_MS_BACK]) {
        if (in_cats[C_STYLE] || rep[R_MS_UNLOCK]) return cmp_fail(err, err_sz, "bad_request");
        jv mb = jv_get(ch, "magstyle_groups");
        if (!mb.ok) mag_back[0] = 1;
        else if (jv_kind(mb) == JV_STR && jv_str_eq(mb, "all")) for (int g = 0; g < 4; g++) mag_back[g] = 1;
        else {
            if (jv_kind(mb) != JV_ARR || !jv_len(mb)) return cmp_fail(err, err_sz, "bad_request");
            for (size_t i = 0; i < jv_len(mb); i++) {
                jv x = jv_at(mb, i);
                char b[40];
                int hit = -1;
                if (jv_kind(x) == JV_STR && jv_str(x, b, sizeof b) == 0) for (int g = 0; g < 4; g++) if (!strcmp(MS_GROUPS[g], b)) hit = g;
                if (hit < 0) return cmp_fail(err, err_sz, "bad_request");
                mag_back[hit] = 1;
            }
        }
        have_mag_back = 1;
    }
    if (give || rep[R_CARDS_BACK])
        return cmp_fail(err, err_sz, "not_offered: Completion's collectible card items (give, the card_items repair, cards_back) are not ported yet");

    /* the save */
    csave s;
    ctabs T;
    cstats *st = NULL;
    ctext coll_new = {0};
    sel sels[C_N];
    universe unis[C_N];
    memset(sels, 0, sizeof sels);
    memset(unis, 0, sizeof unis);
    memset(&T, 0, sizeof T);
    int rc = -1;
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    const uint8_t *ct;
    size_t cn;
    long long now = 0;
    if (cs_text(&s, SEC_COLL, &ct, &cn, err, err_sz) < 0) goto out;
    if (tabs_load(&T, ct, cn) < 0) FAIL("layout_changed");
    if (save_time(&s, &now) < 0) FAIL("layout_changed");
    if (cst_open(&s, &st, err, err_sz) < 0) goto out;
    /* gates: the scan family and the unnamed keys wait for the story (and the Wyman cars) */
    {
        static const int GATED[2] = {C_SCAN, C_UNID};
        for (int g = 0; g < 2; g++) {
            int c = GATED[g];
            if (!in_cats[c]) continue;
            cval story = cst_value(st, TP, J("story"), ST);
            int waiting = !(story.k != CV_NONE && cv_num(story) >= 99.999);
            if (c == C_UNID) {
                int all_cars = 1;
                for (int w = 0; w < CMP_C_WYMAN_N; w++) {
                    int i = tab_first(TU(&T), CMP_C_WYMAN[w].hash);
                    all_cars &= i >= 0 && is_found(tab_flags(TU(&T), i, 0));
                }
                waiting |= !all_cars;
            }
            if (!waiting) continue;
            for (int i = 0; i < nnames; i++) {
                int o[10], k = expand_alias(namebuf[i], o), hit = 0;
                if (!k) { o[0] = cat_of(namebuf[i]); k = 1; }
                for (int q = 0; q < k; q++) hit |= o[q] == c;
                if (hit && strcmp(namebuf[i], "everything")) FAIL("mission_scans");
            }
            in_cats[c] = 0;
            for (int q = 0; q < ncat; q++) if (cats[q] == c) { memmove(cats + q, cats + q + 1, (ncat - q - 1) * sizeof *cats); ncat--; break; }
        }
    }
    int kopen = 1;
    if (in_cats[C_KENTON] || rep[R_KENTON_BACK]) {
        uint32_t *ids = NULL;
        int *types = NULL;
        size_t nid = 0;
        int ok = cmp_completion_records(&s, &ids, &types, &nid) == 0;
        kopen = ok && has_u32(ids, nid, 0x8286bde8u) && has_u32(ids, nid, 0x8acced29u);
        free(ids);
        free(types);
        if (in_cats[C_KENTON] && !kopen) {
            for (int i = 0; i < nnames; i++) {
                int o[10], k = expand_alias(namebuf[i], o), hit = 0;
                if (!k) { o[0] = cat_of(namebuf[i]); k = 1; }
                for (int q = 0; q < k; q++) hit |= o[q] == C_KENTON;
                if (hit && strcmp(namebuf[i], "everything")) FAIL("kenton_missions");
            }
            in_cats[C_KENTON] = 0;
            for (int q = 0; q < ncat; q++) if (cats[q] == C_KENTON) { memmove(cats + q, cats + q + 1, (ncat - q - 1) * sizeof *cats); ncat--; break; }
        }
    }
    /* selections */
    for (int q = 0; q < ncat; q++) {
        int c = cats[q];
        if (c == C_KENTON || c == C_EXTRAS) continue;
        jv sj = jv_get(ch, CNAME[c]);
        const char *ecode = "bad_request";
        if (universe_of(c, &T, &unis[c]) < 0) FAIL("unknown_category");
        if (select_items(sj, sj.ok, &unis[c], SEL_CODE[c], &sels[c], &ecode) < 0) FAIL(ecode);
    }
    if (in_cats[C_WATCH]) {                      /* a hideout's watch only once its slot is taken */
        sel keep;
        memset(&keep, 0, sizeof keep);
        for (int i = 0; i < sels[C_WATCH].n; i++) {
            int held_out = 0;
            for (int h = 0; h < CMP_C_HIDEOUT_WATCHES_N; h++)
                if (!strcmp(CMP_C_HIDEOUT_WATCHES[h].label, sels[C_WATCH].v[i].label) && !hideout_taken(st, CMP_C_HIDEOUT_WATCHES[h].hash)) held_out = 1;
            if (!held_out) sel_add(&keep, sels[C_WATCH].v[i].label, sels[C_WATCH].v[i].key);
        }
        sel_free(&sels[C_WATCH]);
        sels[C_WATCH] = keep;
    }
    /* mark */
    int marked[C_N] = {0};
    int unmarked_styles = 0, unmarked_coll = 0;
    for (int q = 0; q < ncat; q++) {
        int c = cats[q];
        if (c == C_KENTON) {
            selitem tre[30];
            char lab[30][4];
            for (int n = 0; n < CMP_C_KENTON_N; n++) { snprintf(lab[n], sizeof lab[n], "%02d", n + 1); tre[n].label = lab[n]; tre[n].key = CMP_C_KENTON[n]; }
            long long cv[4] = {now, RETURNED, 0, 0};
            int ch2[4] = {1, 1, 0, 0};
            int m = mark_keys(&T, 1, tre, CMP_C_KENTON_N, cv, ch2);
            if (m < 0) FAIL("layout_changed");
            marked[c] += m;
            for (int d = 0; d < CMP_C_OCIO_N; d++) {
                selitem one = {"", CMP_C_OCIO[d]};
                long long iv[4] = {now, DONE, CMP_C_OCIO_COUNTS[d], 0};
                int ih[4] = {1, 1, 1, 0};
                m = mark_keys(&T, 0, &one, 1, iv, ih);
                if (m < 0) FAIL("layout_changed");
                marked[c] += m;
            }
        } else if (c == C_EXTRAS) {
            selitem *ah = malloc(CMP_C_AHOL_N * sizeof *ah), *inf = malloc(CMP_C_EXTRA_INF_N * sizeof *inf);
            for (int n = 0; n < CMP_C_AHOL_N; n++) { ah[n].label = ""; ah[n].key = CMP_C_AHOL[n]; }
            for (int n = 0; n < CMP_C_EXTRA_INF_N; n++) { inf[n].label = ""; inf[n].key = CMP_C_EXTRA_INF[n]; }
            long long uv[4] = {now, DONE, 0, 0}, iv[4] = {now, DONE, 1, 0};
            int uh[4] = {1, 1, 0, 0}, ih[4] = {1, 1, 1, 0};
            int m = mark_keys(&T, 1, ah, CMP_C_AHOL_N, uv, uh);
            int m2 = m < 0 ? -1 : mark_keys(&T, 0, inf, CMP_C_EXTRA_INF_N, iv, ih);
            free(ah);
            free(inf);
            if (m < 0 || m2 < 0) FAIL("layout_changed");
            marked[c] += m + m2;
        } else {
            int table = c == C_CARDS ? 0 : 1;
            long long nv[4] = {0, DONE, 0, 0};
            int nh[4] = {1, 1, 0, 0};
            nv[0] = (c == C_MAG || c == C_BOOK) ? 1 : now;
            if (c == C_CARDS) { nv[2] = 1; nh[2] = 1; }
            int m = mark_keys(&T, table, sels[c].v, sels[c].n, nv, nh);
            if (m < 0) FAIL("layout_changed");
            marked[c] += m;
        }
    }
    /* the repairs: entries back to zero */
    if (rep[R_WYMAN]) {
        for (int q = 0; q < CMP_C_SHELLS_N; q++) if (swept(&T, TU(&T), CMP_C_SHELLS[q])) reset_entry(TU(&T), tab_first(TU(&T), CMP_C_SHELLS[q]));
    }
    if (rep[R_HIDEOUT]) {
        int nfix = 0;
        for (int h = 0; h < CMP_C_HIDEOUT_WATCHES_N; h++) {
            uint32_t k = watch_key(CMP_C_HIDEOUT_WATCHES[h].label);
            if (k && swept(&T, TU(&T), k) && !hideout_taken(st, CMP_C_HIDEOUT_WATCHES[h].hash)) { reset_entry(TU(&T), tab_first(TU(&T), k)); nfix++; }
        }
        unmarked_styles = unmarked_coll = nfix;
    }
    if (have_mag_back) {
        int nb = 0;
        for (int g = 0; g < 4; g++) {
            if (!mag_back[g]) continue;
            for (int m = 0; m < CMP_C_MAGSTYLES_N; m++)
                if (!strcmp(CMP_C_MAGSTYLES[m].label, MS_GROUPS[g]) && swept(&T, TU(&T), CMP_C_MAGSTYLES[m].hash)) {
                    reset_entry(TU(&T), tab_first(TU(&T), CMP_C_MAGSTYLES[m].hash));
                    nb++;
                }
        }
        unmarked_styles += nb;
        unmarked_coll += nb;
    }
    /* Kenton's treasures put back at their wrecks */
    int kb_reset = 0, kb_after = 0;
    long long kb_cur_n = 0, kb_new_n = 0;
    int kb_cur_has = 0;
    if (rep[R_KENTON_BACK]) {
        kb_after = kopen;
        const ctab *U = TU(&T), *I = TI(&T);
        long long tre_t[30];
        int ntre = 0;
        for (int q = 0; q < CMP_C_KENTON_N; q++) {
            int i = tab_first(U, CMP_C_KENTON[q]);
            if (i >= 0 && is_found(U->val[1][i])) tre_t[ntre++] = U->val[0][i];
        }
        int rst_u[30], nru = 0;
        for (int q = 0; q < CMP_C_KENTON_N; q++) {
            int i = tab_first(U, CMP_C_KENTON[q]);
            if (i < 0 || !is_found(U->val[1][i])) continue;
            int burst = 0;
            for (int p = 0; p < ntre; p++) burst += llabs(tre_t[p] - U->val[0][i]) <= KENTON_BURST_S;
            if (U->val[0][i] <= 1 || stamp_count(&T, U->val[0][i]) >= SWEEP_MIN || burst >= KENTON_BURST) rst_u[nru++] = i;
        }
        int rst_i[4], nri = 0;
        for (int q = 0; q < CMP_C_OCIO_N; q++) {
            int i = tab_first(I, CMP_C_OCIO[q]);
            if (i >= 0 && I->val[1][i] == DONE && (I->val[0][i] <= 1 || stamp_count(&T, I->val[0][i]) >= SWEEP_MIN)) rst_i[nri++] = i;
        }
        kb_reset = nru + (kb_after ? 0 : nri);
        for (int q = 0; q < nru; q++) reset_entry(TU(&T), rst_u[q]);
        if (!kb_after) for (int q = 0; q < nri; q++) reset_entry(TI(&T), rst_i[q]);
        cval cur = cst_value(st, J("numcollected"), J("collectiblesetscompleted"), ST);
        kb_cur_has = cur.k != CV_NONE;
        kb_cur_n = cur.i;
        kb_new_n = kb_cur_n;
        if (kb_cur_has && kb_reset && !kb_after) {
            long long dbl = 0, tre = 0;
            for (int q = 0; q < CMP_C_OCIO_N; q++) {
                int i = tab_first(I, CMP_C_OCIO[q]);
                if (i < 0) continue;
                long long e[4];
                tab_entry(I, i, 1, e);
                if (e[1] == DONE) dbl += e[2];
            }
            for (int q = 0; q < CMP_C_KENTON_N; q++) {
                int i = tab_first(U, CMP_C_KENTON[q]);
                if (i >= 0 && is_found(tab_flags(U, i, 1))) tre++;
            }
            long long backed = (dbl >= 10 ? 1 : 0) + tre / 6;
            kb_new_n = kb_cur_n < backed ? kb_cur_n : backed;
        }
    }
    /* stats: the two lines that have no counter follow the number of entries newly found (or reset) */
    {
        static const struct { const char *line; int a, b; } LS[2] = {{"magazines", C_MAG, C_BOOK}, {"styles", C_WATCH, C_STYLE}};
        for (int q = 0; q < 2; q++) {
            int n = marked[LS[q].a] + marked[LS[q].b] - (q == 1 ? unmarked_styles : 0);
            if (!n) continue;
            long long val;
            int of;
            uint32_t qual;
            if (line_value(st, LS[q].line, &val, &of, &qual) < 0) FAIL("layout_changed");
            long long nv = val + n;
            if (nv < 0) nv = 0;
            cst_set(st, TP, qual, ST, cv_float(cmp_pct32(nv, of)));
        }
    }
    int picked_dbl = 0, picked_met = 0;
    if (in_cats[C_EXTRAS]) {
        picked_dbl = newly_u32(TI(&T), CMP_C_GOLD_DOUBLOONS, CMP_C_GOLD_DOUBLOONS_N);
        picked_met = newly_u32(TI(&T), CMP_C_METEORITES, CMP_C_METEORITES_N);
    }
    uint32_t NC = J("numcollected");
    long long n_coll = marked[C_CARDS] + marked[C_WATCH] + marked[C_STYLE] + picked_dbl + picked_met - unmarked_coll;
    if (n_coll) {
        cval cur = cst_value(st, NC, J("collectibles"), ST);
        if (cur.k == CV_NONE) FAIL("layout_changed");
        long long v = cur.i + n_coll;
        cst_set(st, NC, J("collectibles"), ST, cv_int(v < 0 ? 0 : v));
    }
    if (marked[C_CARDS]) {
        cval cur = cst_value(st, NC, J("collectiblecards"), ST);
        if (cur.k == CV_NONE) FAIL("layout_changed");
        cst_set(st, NC, J("collectiblecards"), ST, cv_int(cur.i + marked[C_CARDS]));
        int left = 0;
        for (int q = 0; q < CMP_C_CARDS_N; q++)
            for (int i = 0; i < TI(&T)->n; i++)
                if (TI(&T)->key[i] == CMP_C_CARDS[q].key && !is_found(TI(&T)->val[1][i]) && !TI(&T)->has[1][i]) left++;
        if (!left) cst_set(st, TP, J("soldsportscards"), ST, cv_float(cmp_pct32(15, 15)));
    }
    if (in_cats[C_CARDS] && !marked[C_CARDS]) {
        int all = 1;
        for (int q = 0; q < CMP_C_CARDS_N && all; q++) {
            int i = tab_first(TI(&T), CMP_C_CARDS[q].key);
            all &= i >= 0 && is_found(tab_flags(TI(&T), i, 1));
        }
        if (all) cst_set(st, TP, J("soldsportscards"), ST, cv_float(cmp_pct32(15, 15)));
    }
    int unlock_groups[3] = {0}, any_unlock = 0;
    if (in_cats[C_STYLE] || rep[R_MS_UNLOCK]) {
        for (int g = 0; g < CMP_C_MSU_N; g++) {
            uint32_t ks[64];
            int nk = 0;
            for (int m = 0; m < CMP_C_MAGSTYLES_N; m++) if (!strcmp(CMP_C_MAGSTYLES[m].label, CMP_C_MSU[g].group)) ks[nk++] = CMP_C_MAGSTYLES[m].hash;
            int done = all_found(TU(&T), ks, nk);
            unlock_groups[g] = done;
            any_unlock |= done;
        }
    }
    /* the experimental sweeps: lines with no counter follow the state of the tables */
    #define PUT(base, qual, v) do { if (!cst_set(st, base, qual, ST, cv_float(v))) FAIL("layout_changed"); } while (0)
    if (in_cats[C_SCAN] && all_found(TU(&T), CMP_C_SCAN146, CMP_C_SCAN146_N)) {
        PUT(TP, CMP_LINES[line_of("waink")].qual, 100.0);
        PUT(TP, CMP_LINES[line_of("underwater")].qual, 100.0);
    }
    uint32_t un[1024];
    int nun = unnamed_unique(&T, un);
    if (in_cats[C_UNID] && all_found(TU(&T), un, nun)) {
        if (all_found_named(TU(&T), CMP_C_MAGAZINES, CMP_C_MAGAZINES_N) && all_found_named(TU(&T), CMP_C_BOOKSWAPS, CMP_C_BOOKSWAPS_N))
            PUT(TP, J("booksandmagazines"), 100.0);
        if (all_found_named(TU(&T), CMP_C_WATCHES, CMP_C_WATCHES_N) && all_found_named(TU(&T), CMP_C_MAGSTYLES, CMP_C_MAGSTYLES_N))
            PUT(TP, J("styles"), 100.0);
    }
    if ((in_cats[C_FLAM] || in_cats[C_UNID]) && all_found_named(TU(&T), CMP_C_FLAMINGOS, CMP_C_FLAMINGOS_N) && all_found(TU(&T), un, nun)) {
        PUT(TP, 0x66d7b9ddu, 100.0);
        PUT(TP, 0x69ed6abbu, 100.0);
    }
    if (rep[R_KENTON_BACK] && kb_reset && !kb_after && kb_cur_has) {
        if (kb_new_n != kb_cur_n && !cst_set(st, J("numcollected"), J("collectiblesetscompleted"), ST, cv_int(kb_new_n))) FAIL("layout_changed");
        PUT(TP, J("soldkentontreasures"), cmp_pct32(kb_new_n < 5 ? kb_new_n : 5, 5));
    }
    if (in_cats[C_KENTON] && all_found(TU(&T), CMP_C_KENTON, CMP_C_KENTON_N) && all_found(TI(&T), CMP_C_OCIO, CMP_C_OCIO_N)) {
        cval sets = cst_value(st, J("numcollected"), J("collectiblesetscompleted"), ST);
        if ((sets.k == CV_NONE ? 0 : sets.i) < 6 && !cst_set(st, J("numcollected"), J("collectiblesetscompleted"), ST, cv_int(6))) FAIL("layout_changed");
        PUT(TP, J("soldkentontreasures"), 100.0);
    }
    int ahol_all = in_cats[C_EXTRAS] && all_found(TU(&T), CMP_C_AHOL, CMP_C_AHOL_N);
    /* write */
    int edits_any = 0;
    for (int k = 0; k < 2; k++) for (int c = 0; c < 4; c++) edits_any |= T.t[k].any[c];
    if (edits_any && tabs_write(ct, cn, &T, &coll_new) < 0) FAIL("out of memory");
    if (cmp_refresh_overall(st)) FAIL("layout_changed");
    {
        uint8_t *so = NULL;
        size_t sn = 0;
        int r = cst_apply(st, &so, &sn, err, err_sz);
        if (r < 0) goto out;
        int built = 0;
        if (edits_any || r > 0) {
            if (edits_any) cs_set(&s, SEC_COLL, coll_new.p, coll_new.n, err, err_sz);
            if (r > 0) { cs_set(&s, SEC_STATS, so, sn, err, err_sz); free(so); }
            if (cs_build(&s, err, err_sz) < 0) goto out;
            built = 1;
        }
        (void)built;
    }
    tabs_free(&T);
    cst_free(st);
    st = NULL;
    cs_close(&s);
    rc = 0;
    /* the Ahol map category follows the table after the edit (the tables were read before: as Save Garage reads them) */
    if (ahol_all) {
        int found = 0, bits = 0;
        int stt = cmp_disc_collectible_state(j, AHOL_MAP, &found, &bits);
        if (stt < 0) stt = -1;
        if (cmp_disc_writable(stt, AHOL_MAP)) {
            uint32_t id = AHOL_MAP;
            rc = cmp_disc_complete_collectible(j, &id, 1, log, err, err_sz);
        }
    }
    /* MAGAZINE STYLES: the store unlocks, on the save as written above */
    if (rc == 0 && any_unlock) {
        csave s3;
        cmp_ulists ul;
        char e2[96] = {0};
        int bad = 0;
        if (cs_open(&s3, j, e2, sizeof e2) < 0) bad = 1;
        else if (cmp_ul_read(&s3, &ul, e2, sizeof e2) < 0) { cs_close(&s3); bad = 1; }
        if (!bad) {
            cmp_ul_change chg[32];
            int nch = 0, layout_bad = 0;
            for (int g = 0; g < CMP_C_MSU_N; g++) {
                if (!unlock_groups[g]) continue;
                for (int q = 0; q < CMP_C_MSU[g].n; q++) {
                    const cmp_ul_ent *en = cmp_ul_find(&ul, CMP_C_MSU[g].ids[q]);
                    if (!en) { layout_bad = 1; break; }
                    if (!(en->state & 2) && nch < 32) {
                        chg[nch].id = CMP_C_MSU[g].ids[q];
                        chg[nch].old = en->state;
                        chg[nch].now = en->state | 15;
                        nch++;
                    }
                }
            }
            if (layout_bad) { snprintf(e2, sizeof e2, "unlock_layout"); bad = 1; }
            else if (nch) {
                if (cmp_ul_write(&s3, &ul, chg, (size_t)nch, err, err_sz) < 0 || cs_build(&s3, err, err_sz) < 0) rc = -1;
            }
            cmp_ul_free(&ul);
            cs_close(&s3);
        }
        if (bad) {
            /* the pick alone keeps its entries when the lists can't take the unlock; the repair is refused */
            if (rep[R_MS_UNLOCK] || strcmp(e2, "unlock_layout")) rc = cmp_fail(err, err_sz, e2[0] ? e2 : "unlock_layout");
        }
    }
    for (int c = 0; c < C_N; c++) { sel_free(&sels[c]); uni_free(&unis[c]); }
    ct_free(&coll_new);
    cmp_log(log, "completion.collectibles: done");
    return rc;
out:
    for (int c = 0; c < C_N; c++) { sel_free(&sels[c]); uni_free(&unis[c]); }
    ct_free(&coll_new);
    tabs_free(&T);
    cst_free(st);
    cs_close(&s);
    return rc;
}

/* ================================================================ stylescans.py ({'experimental': true, 'sets': [ids]})
 * A set's magazines (or posters) marked scanned in UniqueCollectibles (time, 5), its shop items unlocked for sale in the
 * unlock lists (state | 15), totalprogressmade.styles up by the magazines marked, and 69ed6abb at 50 for each finished
 * playlist. Port of Save Garage stylescans.py (GPL v3 with its NOTICE terms; see GTA6-NOTICE.txt). */
#define SS_PLAYLISTS 0x69ed6abbu
enum { SS_STYLE, SS_TATTOO, SS_PLAYLIST };
typedef struct {
    const char *id; int kind; const char *label;
    const char *group; int first, last;          /* magazines by name: group%03d, first..last (group NULL: keys below) */
    uint32_t keys[8]; int nkeys;
    const char *msu;                              /* items: magstyleunlocks.GROUP_ITEMS[msu] (NULL: items below) */
    uint32_t items[8]; int nitems;
} ss_set_t;
static const ss_set_t SS_SETS[] = {
    {"hairjason", SS_STYLE, "Jason\xe2\x80\x99s hairstyles", "hairstylemale", 1, 7, {0}, 0, "hairstylemale", {0}, 0},
    {"beards", SS_STYLE, "Jason\xe2\x80\x99s beards", NULL, 0, 0, {0x5e1fabd5u, 0x4e590c48u, 0xf288d4adu, 0xddc7ab2bu, 0xe219f40fu, 0xadbf8b5bu}, 6,
     NULL, {0x4f7220bcu, 0x7da27d1cu, 0xca300f9au, 0x699ad875u, 0x8bf319bdu, 0x9c1fba16u}, 6},
    {"hairlucia", SS_STYLE, "Lucia\xe2\x80\x99s hairstyles", "hairstylefemale", 1, 7, {0}, 0, "hairstylefemale", {0}, 0},
    {"makeup", SS_STYLE, "Lucia\xe2\x80\x99s make-up looks", "makeup", 1, 8, {0}, 0, "makeup", {0}, 0},
    {"tattoo001", SS_TATTOO, "Circles of Hell Skull (Port Gellhorn)", "tattoo", 1, 1, {0}, 0, NULL, {0x914a067eu, 0xb15da55du}, 2},
    {"tattoo002", SS_TATTOO, "The Tower Tarot & The High Priestess Tarot", "tattoo", 2, 2, {0}, 0, NULL, {0xd443bae2u, 0x44ad5a70u}, 2},
    {"tattoo003", SS_TATTOO, "Vice City Monster Sculpture (Washington Beach)", "tattoo", 3, 3, {0}, 0, NULL, {0xa57bcf66u, 0x64e9ce3fu}, 2},
    {"tattoo004", SS_TATTOO, "Zombie Deer (Grayson)", "tattoo", 4, 4, {0}, 0, NULL, {0x7c3bcebbu, 0x8b696d16u}, 2},
    {"tattoo005", SS_TATTOO, "The Bridge to Enlightenment (Kelly River)", "tattoo", 5, 5, {0}, 0, NULL, {0xd4444e29u, 0xde8a62b5u}, 2},
    {"tattoo006", SS_TATTOO, "Graffiti Point (Mount Kalaga National Park)", "tattoo", 6, 6, {0}, 0, NULL, {0xfe87a162u, 0xc0e7ad57u}, 2},
    {"tattoo007", SS_TATTOO, "Humanatee & Seductive Mermaid", "tattoo", 7, 7, {0}, 0, NULL, {0x10dd7bdbu, 0x555b89ffu}, 2},
    {"tattoo008", SS_TATTOO, "Home Street Home (Gellhorn)", "tattoo", 8, 8, {0}, 0, NULL, {0x83faae71u, 0xd74b5511u}, 2},
    {"tattoo009", SS_TATTOO, "Glide or Die Hovercraft (Sandbars)", "tattoo", 9, 9, {0}, 0, NULL, {0xf4fb41e2u, 0x3ec75579u}, 2},
    {"tattoo010", SS_TATTOO, "Backyard Wrestler Belt & Luchadora", "tattoo", 10, 10, {0}, 0, NULL, {0x4f94b655u, 0x9c3008dcu}, 2},
    {"tattoo011", SS_TATTOO, "Men From Mars & Women From Venus", "tattoo", 11, 11, {0}, 0, NULL, {0x9c22c26cu, 0x3d0f4686u}, 2},
    {"tattoo012", SS_TATTOO, "The Freedom Raft (Permit Keys)", "tattoo", 12, 12, {0}, 0, NULL, {0xc2c3ba76u, 0xb43b1d65u}, 2},
    {"tattoo013", SS_TATTOO, "Fairyland Forest Gnome (South West Lummox)", "tattoo", 13, 13, {0}, 0, NULL, {0x0de8325eu, 0xd60e4b04u}, 2},
    {"tattoo014", SS_TATTOO, "Even Death Can\xe2\x80\x99t Part Us & One Life, One Love", "tattoo", 14, 14, {0}, 0, NULL, {0xdcc5a958u, 0xcf4cfa33u}, 2},
    {"tattoo015", SS_TATTOO, "Tee\xe2\x80\x99""d Off Dino (Frogswater)", "tattoo", 15, 15, {0}, 0, NULL, {0xf95b8c2fu, 0xbf2b17c7u}, 2},
    {"tattoo016", SS_TATTOO, "Beached Cargo (Okchiloha Bay)", "tattoo", 16, 16, {0}, 0, NULL, {0x2b721dd4u, 0x97aff64eu}, 2},
    {"tattoo017", SS_TATTOO, "Wandering Cowboy & Wandering Cowgirl", "tattoo", 17, 17, {0}, 0, NULL, {0x8da6a7f3u, 0x7f7d4848u}, 2},
    {"playlist_sniper", SS_PLAYLIST, "The Sniper of La Perle", NULL, 0, 0, {0x6b0a8203u, 0x7d35264cu, 0x6b7782d1u, 0xe04d6c7bu}, 4, NULL, {0}, 0},
    {"playlist_vault", SS_PLAYLIST, "The Vault", NULL, 0, 0, {0x03b2ce68u, 0x0e91e426u, 0x9d1f8143u}, 3, NULL, {0}, 0},
};
#define SS_N ((int)(sizeof SS_SETS / sizeof SS_SETS[0]))
static const char *const SS_KIND[3] = {"style", "tattoo", "playlist"};

/* the set's keys and shop items, resolved from the magazine and unlock tables; -1 when a name is missing */
static int ss_keys(const ss_set_t *x, uint32_t *keys, int *nk, uint32_t *items, int *ni) {
    *nk = *ni = 0;
    if (x->group) {
        for (int q = x->first; q <= x->last; q++) {
            char nm[32];
            snprintf(nm, sizeof nm, "%s%03d", x->group, q);
            int f = -1;
            for (int m = 0; m < CMP_C_MAGSTYLES_N && f < 0; m++) if (!strcmp(CMP_C_MAGSTYLES[m].name, nm)) f = m;
            if (f < 0) return -1;
            keys[(*nk)++] = CMP_C_MAGSTYLES[f].hash;
        }
    } else {
        for (int q = 0; q < x->nkeys; q++) keys[(*nk)++] = x->keys[q];
    }
    if (x->msu) {
        int f = -1;
        for (int g = 0; g < CMP_C_MSU_N && f < 0; g++) if (!strcmp(CMP_C_MSU[g].group, x->msu)) f = g;
        if (f < 0) return -1;
        for (int q = 0; q < CMP_C_MSU[f].n; q++) items[(*ni)++] = CMP_C_MSU[f].ids[q];
    } else {
        for (int q = 0; q < x->nitems; q++) items[(*ni)++] = x->items[q];
    }
    return 0;
}

typedef struct { int ok, scanned, unlocked, nk, ni; uint32_t keys[8], items[8]; } ss_state_t;

/* _state: (available, scanned, items unlocked); ul NULL when the unlock lists didn't read (every item missing) */
static void ss_state(const ctabs *T, const cmp_ulists *ul, const cstats *st, const ss_set_t *x, ss_state_t *o) {
    memset(o, 0, sizeof *o);
    if (ss_keys(x, o->keys, &o->nk, o->items, &o->ni) < 0) return;
    const ctab *U = TU(T);
    int ok = 1;
    for (int q = 0; q < o->nk; q++) {
        int i = tab_first(U, o->keys[q]);
        if (i < 0) { ok = 0; continue; }
        long long e[4];
        tab_entry(U, i, 0, e);
        if (is_found(e[1])) o->scanned++;
        else if (entry_any(e)) ok = 0;
    }
    for (int q = 0; q < o->ni; q++) {
        const cmp_ul_ent *en = ul ? cmp_ul_find(ul, o->items[q]) : NULL;
        if (!en) { ok = 0; continue; }
        if (en->state & 2) o->unlocked++;
    }
    cval line = cst_value(st, TP, x->kind == SS_PLAYLIST ? SS_PLAYLISTS : J("styles"), ST);
    o->ok = ok && line.k != CV_NONE;
}

static double ss_lists_percent(const ctabs *T, const cmp_ulists *ul, const cstats *st, const int *also) {
    int k = 0;
    for (int i = 0; i < SS_N; i++) {
        if (SS_SETS[i].kind != SS_PLAYLIST) continue;
        ss_state_t o;
        ss_state(T, ul, st, &SS_SETS[i], &o);
        k += (also && also[i]) || o.scanned == o.nk;
    }
    return 50.0 * k;
}

static int ss_done(const cstats *st, const ss_set_t *x, const ss_state_t *o, double percent) {
    if (o->scanned != o->nk || o->unlocked != o->ni) return 0;
    if (x->kind != SS_PLAYLIST) return 1;
    cval v = cst_value(st, TP, SS_PLAYLISTS, ST);
    return v.k != CV_NONE && cv_num(v) == percent;
}

/* read(): done flags of every set (done[i]), and the inspect JSON when out */
static int ss_read(gjsav_t *j, gj_buf *out, int *done, char *err, size_t err_sz) {
    csave s;
    cstats *st = NULL;
    ctabs T;
    const uint8_t *ct;
    size_t cn;
    memset(&T, 0, sizeof T);
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0 || cs_text(&s, SEC_COLL, &ct, &cn, err, err_sz) < 0) { cst_free(st); cs_close(&s); return -1; }
    if (tabs_load(&T, ct, cn) < 0) { cst_free(st); cs_close(&s); return cmp_fail(err, err_sz, "layout_changed"); }
    cmp_ulists ul;
    int have_ul = cmp_ul_read(&s, &ul, NULL, 0) == 0;
    double percent = ss_lists_percent(&T, have_ul ? &ul : NULL, st, NULL);
    if (out) gj_buf_puts(out, "{\"sets\":[");
    for (int i = 0; i < SS_N; i++) {
        ss_state_t o;
        ss_state(&T, have_ul ? &ul : NULL, st, &SS_SETS[i], &o);
        int d = o.ok && ss_done(st, &SS_SETS[i], &o, percent);
        if (done) done[i] = d;
        if (!out) continue;
        gj_buf_printf(out, "%s{\"id\":\"%s\",\"kind\":\"%s\",\"label\":\"", i ? "," : "", SS_SETS[i].id, SS_KIND[SS_SETS[i].kind]);
        gj_buf_esc(out, SS_SETS[i].label);
        gj_buf_printf(out, "\",\"available\":%s,\"done\":%s,\"scanned\":%d,\"of\":%d,\"unlocked\":%d,\"items\":%d}",
                      o.ok ? "true" : "false", d ? "true" : "false", o.scanned, o.nk, o.unlocked, o.ni);
    }
    if (out) gj_buf_puts(out, "]}");
    if (have_ul) cmp_ul_free(&ul);
    tabs_free(&T);
    cst_free(st);
    cs_close(&s);
    return 0;
}

int cmp_read_stylescans(gjsav_t *j, gj_buf *o, char *err, size_t err_sz) { return ss_read(j, o, NULL, err, err_sz); }

int cmp_stylescans_apply(gjsav_t *j, jv ch, gj_buf *log, char *err, size_t err_sz) {
    jv ids = jv_kind(ch) == JV_OBJ ? jv_get(ch, "sets") : (jv){0};
    if (jv_kind(ch) != JV_OBJ || !jv_is_list(ids) || !jv_len(ids)) return cmp_fail(err, err_sz, "bad_request");
    for (size_t i = 0; i < jv_len(ch); i++) {
        char key[24];
        jv v;
        if (jv_member_at(ch, i, key, sizeof key, &v) < 0 || (strcmp(key, "sets") && strcmp(key, "experimental")))
            return cmp_fail(err, err_sz, "bad_request");
    }
    int want[SS_N] = {0}, order[SS_N], norder = 0;
    for (size_t i = 0; i < jv_len(ids); i++) {
        jv x = jv_at(ids, i);
        char b[40];
        int f = -1;
        if (jv_kind(x) == JV_STR && jv_str(x, b, sizeof b) == 0)
            for (int q = 0; q < SS_N && f < 0; q++) if (!strcmp(SS_SETS[q].id, b)) f = q;
        if (f < 0) return cmp_fail(err, err_sz, "bad_request");
        if (!want[f]) order[norder++] = f;
        want[f] = 1;
    }
    if (!jv_is_true(jv_get(ch, "experimental"))) return cmp_fail(err, err_sz, "unverified");
    csave s;
    cstats *st = NULL;
    ctabs T;
    ctext coll_new = {0};
    cmp_ulists ul;
    int have_ul = 0, rc = -1;
    const uint8_t *ct;
    size_t cn;
    long long now = 0;
    memset(&T, 0, sizeof T);
    if (cs_open(&s, j, err, err_sz) < 0) return -1;
    if (cst_open(&s, &st, err, err_sz) < 0 || cs_text(&s, SEC_COLL, &ct, &cn, err, err_sz) < 0) goto out;
    if (tabs_load(&T, ct, cn) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (cmp_ul_read(&s, &ul, err, err_sz) < 0) goto out;
    have_ul = 1;
    if (save_time(&s, &now) < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    double percent = ss_lists_percent(&T, &ul, st, want);
    int todo[SS_N], ntodo = 0, styles = 0, lists = 0;
    for (int q = 0; q < norder; q++) {
        const ss_set_t *x = &SS_SETS[order[q]];
        ss_state_t o;
        ss_state(&T, &ul, st, x, &o);
        if (!o.ok) { cmp_fail(err, err_sz, "not_offered"); goto out; }
        if (ss_done(st, x, &o, percent)) continue;
        selitem ks[8];
        for (int k = 0; k < o.nk; k++) { ks[k].label = x->id; ks[k].key = o.keys[k]; }
        const long long colv[4] = {now, DONE, 0, 0};
        const int colhas[4] = {1, 1, 0, 0};
        int nw = mark_keys(&T, 1, ks, o.nk, colv, colhas);
        if (nw < 0) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
        if (x->kind != SS_PLAYLIST) styles += nw;
        else lists = 1;
        todo[ntodo++] = order[q];
        cmp_log(log, "completion.styleScans: %s: %d -> %d of %d scanned", x->label, o.scanned, o.scanned + nw, o.nk);
    }
    if (!ntodo) { rc = 0; goto out; }
    int edits_any = 0;
    for (int k = 0; k < 2; k++) for (int c = 0; c < 4; c++) edits_any |= T.t[k].any[c];
    if (edits_any && tabs_write(ct, cn, &T, &coll_new) < 0) { cmp_fail(err, err_sz, "out of memory"); goto out; }
    if (styles) {
        long long val;
        int of;
        uint32_t qual;
        if (line_value(st, "styles", &val, &of, &qual) < 0 ||
            !cst_set(st, TP, qual, ST, cv_float(cmp_pct32(val + styles < of ? val + styles : of, of)))) {
            cmp_fail(err, err_sz, "layout_changed");
            goto out;
        }
    }
    if (lists && !cst_set(st, TP, SS_PLAYLISTS, ST, cv_float(percent))) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    if (cmp_refresh_overall(st)) { cmp_fail(err, err_sz, "layout_changed"); goto out; }
    {
        uint8_t *so = NULL;
        size_t sn = 0;
        int r = cst_apply(st, &so, &sn, err, err_sz);
        if (r < 0) goto out;
        if (edits_any && cs_set(&s, SEC_COLL, coll_new.p, coll_new.n, err, err_sz) < 0) { free(so); goto out; }
        if (r > 0) {
            int sr = cs_set(&s, SEC_STATS, so, sn, err, err_sz);
            free(so);
            if (sr < 0) goto out;
        }
        if (cs_build(&s, err, err_sz) < 0) goto out;
    }
    cmp_ul_free(&ul);
    have_ul = 0;
    tabs_free(&T);
    cst_free(st);
    st = NULL;
    cs_close(&s);
    /* magstyleunlocks.unlock with the sets' own items, on the save as written above */
    {
        csave s3;
        cmp_ulists u3;
        if (cs_open(&s3, j, err, err_sz) < 0) { ct_free(&coll_new); return -1; }
        if (cmp_ul_read(&s3, &u3, err, err_sz) < 0) { cs_close(&s3); ct_free(&coll_new); return -1; }
        cmp_ul_change chg[64];
        int nch = 0, bad = 0;
        for (int q = 0; q < ntodo && !bad; q++) {
            ss_state_t o;
            uint32_t keys[8];
            int nk;
            ss_keys(&SS_SETS[todo[q]], keys, &nk, o.items, &o.ni);
            for (int k = 0; k < o.ni; k++) {
                const cmp_ul_ent *en = cmp_ul_find(&u3, o.items[k]);
                if (!en) { bad = 1; break; }
                int dup = 0;
                for (int p = 0; p < nch; p++) dup |= chg[p].id == o.items[k];
                if (!(en->state & 2) && !dup && nch < 64) {
                    chg[nch].id = o.items[k];
                    chg[nch].old = en->state;
                    chg[nch].now = en->state | 15;
                    nch++;
                }
            }
        }
        int r2 = 0;
        if (bad) r2 = cmp_fail(err, err_sz, "unlock_layout");
        else if (nch && (cmp_ul_write(&s3, &u3, chg, (size_t)nch, err, err_sz) < 0 || cs_build(&s3, err, err_sz) < 0)) r2 = -1;
        cmp_ul_free(&u3);
        cs_close(&s3);
        if (r2 < 0) { ct_free(&coll_new); return -1; }
    }
    ct_free(&coll_new);
    /* read-back: every set asked for is done */
    {
        int done[SS_N];
        if (ss_read(j, NULL, done, err, err_sz) < 0) return -1;
        for (int q = 0; q < norder; q++) if (!done[order[q]]) return cmp_fail(err, err_sz, "verify_failed");
    }
    return 0;
out:
    if (have_ul) cmp_ul_free(&ul);
    ct_free(&coll_new);
    tabs_free(&T);
    cst_free(st);
    cs_close(&s);
    return rc;
}
