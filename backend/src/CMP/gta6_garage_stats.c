/* Garage stats: Save Garage featurelib.Stats and savedit._apply_stats for the game-wide (story000) rows the garage
 * keeps in step (propertiesowned, ownednow.<model>_base_spec, the vehicle compendium counters, the 100% figure).
 * Port of Save Garage featurelib.py / savedit.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3
 * with the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

enum { ST_INT = 1, ST_FLOAT = 2, ST_BOOL = 3 };
static const struct { const char *key; int type; } GROUPS[] = {
    {"$0x085ee24c", ST_INT}, {"$0x0d49085d", ST_FLOAT}, {"$0x77096582", ST_BOOL}, {"$0x21b27639", ST_BOOL},
    {"$0x456ae73c", ST_INT}, {"$0xa17a2c2b", ST_INT}, {"$0x40ee3695", ST_INT}, {"$0x97232209", ST_INT},
    {"$0x35e4daa8", ST_INT},
};
#define NG ((int)(sizeof GROUPS / sizeof GROUPS[0]))

typedef struct {
    int present;
    size_t count;
    long long *base, *qual, *owner;
    gj_span *tok;
} grp_t;

typedef struct { int g; size_t r; int type; double dv; long long iv; } change_t;

struct gg_stats {
    uint8_t *own;                 /* a copy of the section text: the JSAV buffer moves on every rebuild */
    const uint8_t *t;
    size_t n;
    uint32_t *bt, *qt, *ot;
    size_t nbt, nqt, not_;
    grp_t g[NG];
    change_t *ch;
    size_t nch, cap;
};

void gg_stats_close(gg_stats_t *s) {
    if (!s) return;
    free(s->bt); free(s->qt); free(s->ot);
    for (int i = 0; i < NG; i++) { free(s->g[i].base); free(s->g[i].qual); free(s->g[i].owner); free(s->g[i].tok); }
    free(s->ch);
    free(s->own);
    free(s);
}

static int table(const uint8_t *t, size_t n, size_t obj, const char *key, uint32_t **out, size_t *cnt) {
    gj_span v, c;
    *out = NULL;
    *cnt = 0;
    int r = gj_member(t, n, obj, key, &v);
    if (r == 1) return 0;
    if (r < 0 || gj_data_span(t, n, v.s, &c) < 0) return -1;
    long long *vals = NULL;
    size_t nv = 0;
    if (c.e > c.s && gg_ints(t, n, c, &vals, &nv) < 0) return -1;
    *out = malloc(sizeof(uint32_t) * (nv + 1));
    for (size_t i = 0; i < nv; i++) (*out)[i] = (uint32_t)vals[i];
    *cnt = nv;
    free(vals);
    return 0;
}

static int col(const uint8_t *t, size_t n, size_t obj, const char *key, long long **out, size_t *cnt) {
    gj_span v, c;
    *out = NULL;
    *cnt = 0;
    if (gj_member(t, n, obj, key, &v) != 0 || gj_data_span(t, n, v.s, &c) < 0) return -1;
    if (c.e <= c.s) return 0;
    return gg_ints(t, n, c, out, cnt);
}

gg_stats_t *gg_stats_open(const uint8_t *t, size_t n, char *err, size_t err_sz) {
    gg_stats_t *s = calloc(1, sizeof *s);
    gj_span pl;
    if (!s) { gg_fail(err, err_sz, "out of memory"); return NULL; }
    s->own = malloc(n + 1);
    if (!s->own) { free(s); gg_fail(err, err_sz, "out of memory"); return NULL; }
    memcpy(s->own, t, n);
    t = s->own;
    s->t = t;
    s->n = n;
    if (g6_payload_span(t, n, GG_SEC_STATS, &pl) < 0 || t[pl.s] != '{' ||
        table(t, n, pl.s, G6_STAT_BASE_TABLE, &s->bt, &s->nbt) < 0 ||
        table(t, n, pl.s, G6_STAT_QUAL_TABLE, &s->qt, &s->nqt) < 0 ||
        table(t, n, pl.s, G6_STAT_OWNER_TABLE, &s->ot, &s->not_) < 0)
        goto bad;
    for (int gi = 0; gi < NG; gi++) {
        gj_span gv, vv, vc;
        int r = gj_member(t, n, pl.s, GROUPS[gi].key, &gv);
        if (r == 1) continue;
        if (r < 0 || t[gv.s] != '{') goto bad;
        grp_t *g = &s->g[gi];
        size_t nb, nq, no;
        if (col(t, n, gv.s, G6_STAT_BASE, &g->base, &nb) < 0 || col(t, n, gv.s, G6_STAT_QUAL, &g->qual, &nq) < 0 ||
            col(t, n, gv.s, G6_STAT_OWNER, &g->owner, &no) < 0)
            goto bad;
        if (gj_member(t, n, gv.s, G6_STAT_VALUE, &vv) != 0 || gj_data_span(t, n, vv.s, &vc) < 0) goto bad;
        size_t pos = vc.s, cap = 0, nv = 0;
        gj_span tok;
        int rr;
        while ((rr = gj_next_token(t, n, &pos, vc.e, &tok)) == 1) {
            if (nv == cap) {
                cap = cap ? cap * 2 : 64;
                gj_span *p = realloc(g->tok, cap * sizeof *p);
                if (!p) goto bad;
                g->tok = p;
            }
            g->tok[nv++] = tok;
        }
        if (rr < 0 || nb != nq || nb != no || nb != nv) goto bad;
        g->present = 1;
        g->count = nv;
    }
    return s;
bad:
    gg_stats_close(s);
    gg_fail(err, err_sz, "layout_changed");
    return NULL;
}

/* (group, row) of the row Stats.where gives (the last row with those hashes, in group order). */
static int locate(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, int *gout, size_t *rout) {
    int found = 0;
    for (int gi = 0; gi < NG; gi++) {
        grp_t *g = &s->g[gi];
        if (!g->present) continue;
        for (size_t r = 0; r < g->count; r++) {
            long long b = g->base[r], q = g->qual[r], o = g->owner[r];
            if (b < 0 || q < 0 || o < 0 || (size_t)b >= s->nbt || (size_t)q >= s->nqt || (size_t)o >= s->not_) continue;
            if (s->bt[b] == base && s->qt[q] == qual && s->ot[o] == owner) { *gout = gi; *rout = r; found = 1; }
        }
    }
    return found;
}

static int orig(gg_stats_t *s, int gi, size_t r, double *dv, long long *iv) {
    gj_span tok = s->g[gi].tok[r];
    int type = GROUPS[gi].type;
    if (type == ST_BOOL) {
        if (gj_tok_raw_eq(s->t, tok, "true")) *iv = 1;
        else if (gj_tok_raw_eq(s->t, tok, "false")) *iv = 0;
        else return -1;
        *dv = (double)*iv;
        return 0;
    }
    int isint;
    if (g6_tok_num(s->t, tok, dv, &isint, iv) < 0) return -1;
    if (type == ST_INT && !isint) return -1;
    if (type == ST_FLOAT && isint) *dv = (double)*iv;
    return 0;
}

int gg_stats_row_type(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner) {
    int gi;
    size_t r;
    return locate(s, base, qual, owner, &gi, &r) ? GROUPS[gi].type : 0;
}

int gg_stats_get(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, double *dv, long long *iv, int *type) {
    int gi;
    size_t r;
    *type = 0;
    if (!locate(s, base, qual, owner, &gi, &r)) return 0;
    *type = GROUPS[gi].type;
    for (size_t i = 0; i < s->nch; i++)
        if (s->ch[i].g == gi && s->ch[i].r == r) { *dv = s->ch[i].dv; *iv = s->ch[i].iv; return 1; }
    if (orig(s, gi, r, dv, iv) < 0) return -1;
    return 1;
}

static int same(int type, double a, long long ai, double b, long long bi) {
    if (type == ST_BOOL) return (ai != 0) == (bi != 0);
    if (type == ST_FLOAT) {
        double m = fabs(b) * 1e-6;
        return fabs(a - b) <= (m > 1e-6 ? m : 1e-6);
    }
    return ai == bi;
}

static int set_any(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, double dv, long long iv) {
    int gi;
    size_t r;
    if (!locate(s, base, qual, owner, &gi, &r)) return 0;
    int type = GROUPS[gi].type;
    if (type == ST_FLOAT) dv = (double)(float)dv;
    double od;
    long long oi;
    if (orig(s, gi, r, &od, &oi) < 0) return -1;
    size_t at = s->nch;
    for (size_t i = 0; i < s->nch; i++) if (s->ch[i].g == gi && s->ch[i].r == r) at = i;
    if (same(type, od, oi, dv, iv)) {
        if (at < s->nch) s->ch[at] = s->ch[--s->nch];
        return 1;
    }
    if (at == s->nch) {
        if (s->nch == s->cap) {
            s->cap = s->cap ? s->cap * 2 : 16;
            change_t *p = realloc(s->ch, s->cap * sizeof *p);
            if (!p) return -1;
            s->ch = p;
        }
        s->nch++;
    }
    s->ch[at].g = gi;
    s->ch[at].r = r;
    s->ch[at].type = type;
    s->ch[at].dv = dv;
    s->ch[at].iv = iv;
    return 1;
}

int gg_stats_set_int(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, long long v) {
    return set_any(s, base, qual, owner, (double)v, v);
}
int gg_stats_set_float(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, double v) {
    return set_any(s, base, qual, owner, v, (long long)v);
}
int gg_stats_set_bool(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, int v) {
    return set_any(s, base, qual, owner, v ? 1.0 : 0.0, v ? 1 : 0);
}

int gg_stats_write(gg_stats_t *s, uint8_t **out, size_t *out_n, char *err, size_t err_sz) {
    if (!s->nch) return 0;
    gj_edits ed;
    gj_edits_init(&ed);
    for (size_t i = 0; i < s->nch; i++) {
        change_t *c = &s->ch[i];
        char b[64];
        if (c->type == ST_BOOL) snprintf(b, sizeof b, "%s", c->iv ? "true" : "false");
        else if (c->type == ST_FLOAT) snprintf(b, sizeof b, "%.6f", c->dv);
        else snprintf(b, sizeof b, "%lld", c->iv);
        gj_span tok = s->g[c->g].tok[c->r];
        if (gj_edits_add(&ed, tok.s, tok.e, b, strlen(b)) < 0) { gj_edits_free(&ed); return gg_fail(err, err_sz, "out of memory"); }
    }
    int r = gj_edits_apply(&ed, s->t, s->n, out, out_n);
    gj_edits_free(&ed);
    if (r < 0) return gg_fail(err, err_sz, "verify_failed");
    return 1;
}
