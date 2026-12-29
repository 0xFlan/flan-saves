/* GTA VI stats reader/editor and money-mirror updates.
 * Ported from SaveGarage 1.63.1 savedit.py / money.py (GPL-3.0; see NOTICE). */
#include "gta6_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEC_STATS 0x0635cbd9u

enum { T_INT32, T_FLOAT, T_BOOL, T_U8, T_INT16, T_U32, T_INT64 };

static const struct { const char *key; int type; const char *name; } G6_GROUPS[] = {
    {"$0x085ee24c", T_INT32, "int32"}, {"$0x0d49085d", T_FLOAT, "float"},
    {"$0x77096582", T_BOOL, "bool"}, {"$0x21b27639", T_BOOL, "bool"},
    {"$0x456ae73c", T_U8, "u8"}, {"$0xa17a2c2b", T_INT16, "int16"},
    {"$0x40ee3695", T_U32, "u32"}, {"$0x97232209", T_INT64, "int64"},
    {"$0x35e4daa8", T_INT64, "int64"},
};
#define N_GROUPS ((int)(sizeof(G6_GROUPS) / sizeof(G6_GROUPS[0])))
#define MONEY_GROUP 7

/* SaveGarage "Max all stats" plan (savedit.featured + SPEC_MAX/DEFAULT_MAX, progress lines excluded). */
typedef struct { uint32_t base, qual; uint8_t owners; long long cap; } g6_feat_spec_t;
static const g6_feat_spec_t G6_FEATURED[] = {
#include "gta6_featured.inc"
};
#define N_FEATURED ((size_t)(sizeof(G6_FEATURED) / sizeof(G6_FEATURED[0])))
#define G6_LIFETIME_EARNED 0xd5188146u

typedef struct {
    int present;
    int type;
    size_t count;
    gj_span value_content;
    long long *base, *qual, *owner;
    gj_span *vtok;
} sgroup_t;

typedef struct {
    const uint8_t *t;
    size_t n;
    gj_span payload;
    int has_bt, has_qt, has_ot;
    size_t n_bt, n_qt, n_ot;
    uint32_t *bt, *qt, *ot;
    sgroup_t g[N_GROUPS];
} stats_t;

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static const char *type_name(int type) {
    switch (type) {
        case T_INT32: return "int32";
        case T_FLOAT: return "float";
        case T_BOOL: return "bool";
        case T_U8: return "u8";
        case T_INT16: return "int16";
        case T_U32: return "u32";
        case T_INT64: return "int64";
    }
    return "int64";
}

static void stats_free(stats_t *s) {
    if (!s) return;
    free(s->bt); free(s->qt); free(s->ot);
    for (int i = 0; i < N_GROUPS; i++) {
        free(s->g[i].base); free(s->g[i].qual); free(s->g[i].owner); free(s->g[i].vtok);
    }
    memset(s, 0, sizeof(*s));
}

static int parse_i64_list(const uint8_t *t, size_t n, gj_span content, long long **out, size_t *count,
                          char *err, size_t err_sz) {
    size_t c = 0;
    *out = NULL;
    *count = 0;
    if (content.e <= content.s) return 0;
    size_t pos = content.s, cap = 0;
    gj_span tok;
    long long *arr = NULL;
    int r;
    while ((r = gj_next_token(t, n, &pos, content.e, &tok)) == 1) {
        long long v;
        if (gj_i64(t, tok, &v) < 0) { free(arr); return fail(err, err_sz, "stats integer list is malformed"); }
        if (c == cap) {
            cap = cap ? cap * 2 : 16;
            long long *p = realloc(arr, cap * sizeof(*p));
            if (!p) { free(arr); return fail(err, err_sz, "out of memory"); }
            arr = p;
        }
        arr[c++] = v;
    }
    if (r < 0) { free(arr); return fail(err, err_sz, "stats integer list is malformed"); }
    *out = arr;
    *count = c;
    return 0;
}

static int parse_u32_list(const uint8_t *t, size_t n, gj_span content, uint32_t **out, size_t *count,
                          char *err, size_t err_sz) {
    long long *tmp = NULL;
    size_t c = 0;
    *out = NULL;
    *count = 0;
    if (parse_i64_list(t, n, content, &tmp, &c, err, err_sz) < 0) return -1;
    if (!c) { free(tmp); return 0; }
    uint32_t *arr = malloc(c * sizeof(*arr));
    if (!arr) { free(tmp); return fail(err, err_sz, "out of memory"); }
    for (size_t i = 0; i < c; i++) arr[i] = (uint32_t)tmp[i];
    free(tmp);
    *out = arr;
    *count = c;
    return 0;
}

static int load_table(const uint8_t *t, size_t n, gj_span payload, const char *key,
                      int *has, uint32_t **arr, size_t *count, char *err, size_t err_sz) {
    *has = 0; *arr = NULL; *count = 0;
    gj_span v;
    int r = gj_member(t, n, payload.s, key, &v);
    if (r == 1) return 0;
    if (r < 0) return fail(err, err_sz, "stats name table is malformed");
    gj_span c;
    if (gj_data_span(t, n, v.s, &c) < 0) return fail(err, err_sz, "stats name table is not an array");
    if (parse_u32_list(t, n, c, arr, count, err, err_sz) < 0) return -1;
    *has = 1;
    return 0;
}

static int stats_parse(const uint8_t *t, size_t n, stats_t *s, char *err, size_t err_sz) {
    memset(s, 0, sizeof(*s));
    s->t = t;
    s->n = n;
    if (g6_payload_span(t, n, SEC_STATS, &s->payload) < 0 || s->payload.s >= n || t[s->payload.s] != '{') {
        stats_free(s);
        return fail(err, err_sz, "GTA VI stats section layout is not recognized");
    }
    if (load_table(t, n, s->payload, G6_STAT_BASE_TABLE, &s->has_bt, &s->bt, &s->n_bt, err, err_sz) < 0 ||
        load_table(t, n, s->payload, G6_STAT_QUAL_TABLE, &s->has_qt, &s->qt, &s->n_qt, err, err_sz) < 0 ||
        load_table(t, n, s->payload, G6_STAT_OWNER_TABLE, &s->has_ot, &s->ot, &s->n_ot, err, err_sz) < 0) {
        stats_free(s);
        return -1;
    }
    for (int gi = 0; gi < N_GROUPS; gi++) {
        gj_span gv;
        int r = gj_member(t, n, s->payload.s, G6_GROUPS[gi].key, &gv);
        if (r == 1) continue;
        if (r < 0 || t[gv.s] != '{') { stats_free(s); return fail(err, err_sz, "stats group is malformed"); }
        sgroup_t *g = &s->g[gi];
        g->present = 1;
        g->type = G6_GROUPS[gi].type;
        gj_span bv, qv, ov, vv, bc, qc, oc, vc;
        if (gj_member(t, n, gv.s, G6_STAT_BASE, &bv) != 0 ||
            gj_member(t, n, gv.s, G6_STAT_QUAL, &qv) != 0 ||
            gj_member(t, n, gv.s, G6_STAT_OWNER, &ov) != 0 ||
            gj_member(t, n, gv.s, G6_STAT_VALUE, &vv) != 0) {
            stats_free(s);
            return fail(err, err_sz, "stats group columns are missing");
        }
        if (gj_data_span(t, n, bv.s, &bc) < 0 || gj_data_span(t, n, qv.s, &qc) < 0 ||
            gj_data_span(t, n, ov.s, &oc) < 0 || gj_data_span(t, n, vv.s, &vc) < 0) {
            stats_free(s);
            return fail(err, err_sz, "stats group columns are malformed");
        }
        size_t nb = 0, nq = 0, no = 0, nv = 0;
        if (parse_i64_list(t, n, bc, &g->base, &nb, err, err_sz) < 0 ||
            parse_i64_list(t, n, qc, &g->qual, &nq, err, err_sz) < 0 ||
            parse_i64_list(t, n, oc, &g->owner, &no, err, err_sz) < 0) {
            stats_free(s);
            return -1;
        }
        /* value tokens */
        gj_span *vt = NULL;
        size_t vcap = 0, pos = vc.s;
        gj_span tok;
        int rr;
        while ((rr = gj_next_token(t, n, &pos, vc.e, &tok)) == 1) {
            if (nv == vcap) {
                vcap = vcap ? vcap * 2 : 16;
                gj_span *p = realloc(vt, vcap * sizeof(*p));
                if (!p) { free(vt); stats_free(s); return fail(err, err_sz, "out of memory"); }
                vt = p;
            }
            vt[nv++] = tok;
        }
        if (rr < 0 || nb != nq || nb != no || nb != nv) {
            free(vt);
            stats_free(s);
            return fail(err, err_sz, "stats group columns have different lengths");
        }
        g->vtok = vt;
        g->count = nv;
        g->value_content = vc;
    }
    return 0;
}

typedef struct {
    int use_index;
    long long index;
    uint32_t hashes[3];
    int n_hashes;
    int story_fallback;
} owner_spec_t;

static int parse_hash_ref(const char *s, uint32_t *out) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return g6_parse_u32_ref(s, out);
    /* bare 8 hex digits count as a hash only when they include a-f; otherwise it's a name */
    size_t len = strlen(s);
    int has_alpha = 0, all_hex = 1;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'f') has_alpha = 1;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) all_hex = 0;
    }
    if (len == 8 && all_hex && has_alpha) return g6_parse_u32_ref(s, out);
    *out = g6_joaat(s);
    return 0;
}

static int parse_owner_spec(const char *spec, owner_spec_t *o, char *err, size_t err_sz) {
    memset(o, 0, sizeof(*o));
    if (!spec || !spec[0] || !strcmp(spec, "story000") || !strcmp(spec, "total")) {
        o->hashes[o->n_hashes++] = G6K_STORY000;
        o->hashes[o->n_hashes++] = 0;
        o->use_index = 1;
        o->index = 0;
        o->story_fallback = 1;
        return 0;
    }
    if (!strcmp(spec, "lucia") || !strcmp(spec, "charlucia")) {
        o->hashes[o->n_hashes++] = G6K_CHARLUCIA;
        if (!strcmp(spec, "lucia")) o->hashes[o->n_hashes++] = g6_joaat("lucia");
        return 0;
    }
    if (!strcmp(spec, "jason") || !strcmp(spec, "charjason")) {
        o->hashes[o->n_hashes++] = G6K_CHARJASON;
        if (!strcmp(spec, "jason")) o->hashes[o->n_hashes++] = g6_joaat("jason");
        return 0;
    }
    int numeric = 1;
    for (const char *p = spec; *p; p++) if (*p < '0' || *p > '9') { numeric = 0; break; }
    if (numeric && strlen(spec) < 10) {
        o->use_index = 1;
        o->index = strtoll(spec, NULL, 10);
        return 0;
    }
    uint32_t h = 0;
    if (parse_hash_ref(spec, &h) < 0) return fail(err, err_sz, "bad owner name");
    o->hashes[o->n_hashes++] = h;
    return 0;
}

static int owner_match_hash(const stats_t *s, long long owner_idx, const owner_spec_t *o) {
    if (!o->n_hashes) return 0;
    if (!s->has_ot || owner_idx < 0 || (size_t)owner_idx >= s->n_ot) return 0;
    uint32_t v = s->ot[owner_idx];
    for (int i = 0; i < o->n_hashes; i++) if (o->hashes[i] == v) return 1;
    return 0;
}

static int owner_match_index(long long owner_idx, const owner_spec_t *o) {
    return o->use_index && owner_idx == o->index;
}

typedef struct {
    int gi;
    size_t row;
    int type;
    long long base_idx, qual_idx, owner_idx;
    uint32_t base_hash, qual_hash;
    gj_span tok;
} stat_loc_t;

/* Find one stats row. qual: NULL/""/"0"/"none" -> zero qualifier (table hash 0).
 * Pass 0 prefers hash matches; pass 1 allows the index fallback for story000/numeric specs. */
static int stat_find(const stats_t *s, const char *base, const char *qual, const char *owner,
                     stat_loc_t *out, char *err, size_t err_sz) {
    if (!base || !base[0]) return fail(err, err_sz, "Stat base name is required");
    uint32_t base_hash = 0;
    if (parse_hash_ref(base, &base_hash) < 0) return fail(err, err_sz, "bad stat base name");
    int qual_zero = (!qual || !qual[0] || !strcmp(qual, "0") || !strcmp(qual, "none") || !strcmp(qual, "null"));
    uint32_t qual_hash = 0;
    if (!qual_zero && parse_hash_ref(qual, &qual_hash) < 0) return fail(err, err_sz, "bad stat qualifier");
    owner_spec_t os;
    if (parse_owner_spec(owner, &os, err, err_sz) < 0) return -1;

    for (int pass = 0; pass < 2; pass++) {
        for (int gi = 0; gi < N_GROUPS; gi++) {
            const sgroup_t *g = &s->g[gi];
            if (!g->present) continue;
            for (size_t r = 0; r < g->count; r++) {
                long long bi = g->base[r], qi = g->qual[r], oi = g->owner[r];
                if (bi < 0 || qi < 0 || oi < 0) continue;
                if (s->has_bt) {
                    if ((size_t)bi >= s->n_bt || s->bt[bi] != base_hash) continue;
                } else continue;
                uint32_t qh = 0;
                int have_q = s->has_qt && (size_t)qi < s->n_qt;
                if (have_q) qh = s->qt[qi];
                if (qual_zero) { if (have_q ? qh != 0 : qi != 0) continue; }
                else if (!have_q || qh != qual_hash) continue;
                int om;
                if (pass == 0) {
                    if (os.n_hashes) om = owner_match_hash(s, oi, &os);
                    else om = owner_match_index(oi, &os);
                    if (!os.n_hashes && os.use_index && !owner_match_index(oi, &os)) om = 0;
                } else {
                    if (!os.story_fallback) continue;
                    om = owner_match_index(oi, &os);
                }
                if (!om) continue;
                out->gi = gi;
                out->row = r;
                out->type = g->type;
                out->base_idx = bi;
                out->qual_idx = qi;
                out->owner_idx = oi;
                out->base_hash = base_hash;
                out->qual_hash = qh;
                out->tok = g->vtok[r];
                return 0;
            }
        }
    }
    return fail(err, err_sz, "Stat not found");
}

static int parse_float_tok(const uint8_t *t, gj_span s, double *out) {
    if (s.e <= s.s || s.e - s.s >= 48) return -1;
    char b[48];
    memcpy(b, t + s.s, s.e - s.s);
    b[s.e - s.s] = 0;
    char *end = NULL;
    double v = strtod(b, &end);
    if (end == b || *end != 0) return -1;
    if (v != v) return -1;
    *out = v;
    return 0;
}

static int stat_old_value(const stats_t *s, const stat_loc_t *loc, long long *iv, double *fv, int *bv) {
    if (loc->type == T_BOOL) {
        if (gj_tok_raw_eq(s->t, loc->tok, "true")) { *bv = 1; return 0; }
        if (gj_tok_raw_eq(s->t, loc->tok, "false")) { *bv = 0; return 0; }
        return -1;
    }
    if (loc->type == T_FLOAT) return parse_float_tok(s->t, loc->tok, fv);
    return gj_i64(s->t, loc->tok, iv);
}

/* Parse a requested value token (decimal text) for this stat type; writes the formatted token. */
static int stat_format_request(int type, const char *vstr, char out[64], char *err, size_t err_sz) {
    if (!vstr) return fail(err, err_sz, "bad_value: stats need a value");
    while (*vstr == ' ' || *vstr == '\t') vstr++;
    if (type == T_BOOL) {
        if (!strcmp(vstr, "true") || !strcmp(vstr, "1")) { snprintf(out, 64, "true"); return 0; }
        if (!strcmp(vstr, "false") || !strcmp(vstr, "0")) { snprintf(out, 64, "false"); return 0; }
        return fail(err, err_sz, "bad_value: boolean stat needs true/false or 0/1");
    }
    if (type == T_FLOAT) {
        char *end = NULL;
        errno = 0;
        double v = strtod(vstr, &end);
        if (end == vstr || *end != 0 || v != v || v < 0.0 || v > 1e12)
            return fail(err, err_sz, "out_of_range: float stat must be between 0 and 1e12");
        snprintf(out, 64, "%.6f", v);
        return 0;
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(vstr, &end, 10);
    if (end == vstr || *end != 0 || errno == ERANGE)
        return fail(err, err_sz, "bad_value: integer stat needs a whole number");
    long long hi = 2147483647LL;
    if (type == T_U8) hi = 255;
    else if (type == T_INT16) hi = 32767;
    else if (type == T_U32) hi = 4294967295LL;
    else if (type == T_INT64) hi = 9223372036854775807LL;
    if (v < 0 || v > hi) return fail(err, err_sz, "out_of_range: stat value is outside its type range");
    snprintf(out, 64, "%lld", v);
    return 0;
}

static int is_protected_group(int gi, uint32_t base_hash) {
    if (gi != MONEY_GROUP) return 0;
    return base_hash == G6K_MONEYOWNEDNOWBANK || base_hash == G6K_MONEYOWNEDNOW ||
           base_hash == G6K_MONEYOWNEDNOWSAVINGS || base_hash == G6K_MONEYOWNEDNOWPOCKET ||
           base_hash == G6K_MONEYOWNEDNOWSTASH;
}

/* Money-earned sources whose lifetime totals SaveGarage keeps in step (savedit.EARN_SOURCES). */
static int is_earn_source(uint32_t h) {
    return h == g6_joaat("tasks") || h == g6_joaat("robberies") || h == g6_joaat("safe") ||
           h == g6_joaat("till") || h == g6_joaat("pickups");
}

typedef struct { int gi; size_t row; char tok[64]; } spending_t;

static int pending_set(spending_t **list, size_t *n, size_t *cap, int gi, size_t row, const char *tok) {
    for (size_t i = 0; i < *n; i++) {
        if ((*list)[i].gi == gi && (*list)[i].row == row) {
            snprintf((*list)[i].tok, sizeof((*list)[i].tok), "%s", tok);
            return 0;
        }
    }
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 16;
        spending_t *p = realloc(*list, nc * sizeof(*p));
        if (!p) return -1;
        *list = p;
        *cap = nc;
    }
    (*list)[*n].gi = gi;
    (*list)[*n].row = row;
    snprintf((*list)[*n].tok, sizeof((*list)[*n].tok), "%s", tok);
    (*n)++;
    return 0;
}

static int pending_has(const spending_t *list, size_t n, int gi, size_t row) {
    for (size_t i = 0; i < n; i++) if (list[i].gi == gi && list[i].row == row) return 1;
    return 0;
}

static int stats_apply_pending(gjsav_t *j, size_t sec_idx, const stats_t *s, const spending_t *list, size_t n,
                               char *err, size_t err_sz) {
    gj_edits ed;
    gj_edits_init(&ed);
    for (size_t i = 0; i < n; i++) {
        const sgroup_t *g = &s->g[list[i].gi];
        gj_span tok = g->vtok[list[i].row];
        if (gj_edits_add(&ed, tok.s, tok.e, list[i].tok, strlen(list[i].tok)) < 0) {
            gj_edits_free(&ed);
            return fail(err, err_sz, "out of memory");
        }
    }
    uint8_t *nt = NULL;
    size_t nl = 0;
    int ra = gj_edits_apply(&ed, s->t, s->n, &nt, &nl);
    gj_edits_free(&ed);
    if (ra < 0) return fail(err, err_sz, "stats edit failed");
    int rr = gjsav_replace(j, sec_idx, nt, nl, err, err_sz);
    free(nt);
    return rr;
}

int g6_stats_apply(gjsav_t *j, const g6_stat_change_t *changes, size_t n,
                   gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section(j, SEC_STATS, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, tn, &s, err, err_sz) < 0) return -1;

    spending_t *pend = NULL;
    size_t np = 0, cap = 0;
    /* First apply all explicit requests, in order. */
    for (size_t i = 0; i < n; i++) {
        stat_loc_t loc;
        if (stat_find(&s, changes[i].base, changes[i].qual, changes[i].owner, &loc, err, err_sz) < 0) {
            free(pend);
            stats_free(&s);
            return -1;
        }
        if (is_protected_group(loc.gi, loc.base_hash)) {
            free(pend);
            stats_free(&s);
            return fail(err, err_sz, "protected_stat: money stats are kept in step by money edits only");
        }
        char tok[64];
        if (stat_format_request(loc.type, changes[i].value, tok, err, err_sz) < 0) {
            free(pend);
            stats_free(&s);
            return -1;
        }
        long long iv = 0;
        double fv = 0;
        int bv = 0;
        if (stat_old_value(&s, &loc, &iv, &fv, &bv) < 0) {
            free(pend);
            stats_free(&s);
            return fail(err, err_sz, "verify_failed: existing stat value is unreadable");
        }
        int same = 0;
        if (loc.type == T_BOOL) same = (bv == (!strcmp(tok, "true")));
        else if (loc.type == T_FLOAT) {
            double nv = strtod(tok, NULL);
            same = (fv - nv <= 1e-6 && nv - fv <= 1e-6);
        } else {
            long long nv = strtoll(tok, NULL, 10);
            same = (iv == nv);
        }
        if (same) continue;
        if (pending_set(&pend, &np, &cap, loc.gi, loc.row, tok) < 0) {
            free(pend);
            stats_free(&s);
            return fail(err, err_sz, "out of memory");
        }
    }

    /* Keep owner-0 totals equal to Lucia + Jason where they were equal before the edit. */
    size_t explicit_n = np;
    for (size_t pi = 0; pi < explicit_n; pi++) {
        int gi = pend[pi].gi;
        sgroup_t *g = &s.g[gi];
        if (!g->present || g->type == T_BOOL) continue;
        size_t row = pend[pi].row;
        if (row >= g->count) continue;
        long long bi = g->base[row], qi = g->qual[row], oi = g->owner[row];
        if (oi != 1 && oi != 2) continue;
        long long found[3] = {-1, -1, -1};
        for (size_t r = 0; r < g->count; r++) {
            if (g->base[r] != bi || g->qual[r] != qi) continue;
            long long o = g->owner[r];
            if (o >= 0 && o <= 2 && found[o] < 0) found[o] = (long long)r;
        }
        if (found[0] < 0 || found[1] < 0 || found[2] < 0) continue;
        if (pending_has(pend, np, gi, (size_t)found[0])) continue;
        stat_loc_t l0 = {.gi = gi, .row = (size_t)found[0], .type = g->type, .tok = g->vtok[found[0]]};
        stat_loc_t l1 = {.gi = gi, .row = (size_t)found[1], .type = g->type, .tok = g->vtok[found[1]]};
        stat_loc_t l2 = {.gi = gi, .row = (size_t)found[2], .type = g->type, .tok = g->vtok[found[2]]};
        long long i0 = 0, i1 = 0, i2 = 0;
        double f0 = 0, f1 = 0, f2 = 0;
        int b0 = 0, b1 = 0, b2 = 0;
        if (stat_old_value(&s, &l0, &i0, &f0, &b0) < 0 || stat_old_value(&s, &l1, &i1, &f1, &b1) < 0 ||
            stat_old_value(&s, &l2, &i2, &f2, &b2) < 0) continue;
        int was_equal = 0;
        if (g->type == T_FLOAT) was_equal = (f0 - (f1 + f2) <= 1e-4 && (f1 + f2) - f0 <= 1e-4);
        else was_equal = (i0 == i1 + i2);
        if (!was_equal) continue;
        long long n1 = i1, n2 = i2;
        double nf1 = f1, nf2 = f2;
        for (size_t k = 0; k < np; k++) {
            if (pend[k].gi != gi) continue;
            if (pend[k].row == (size_t)found[1]) {
                if (g->type == T_FLOAT) nf1 = strtod(pend[k].tok, NULL);
                else n1 = strtoll(pend[k].tok, NULL, 10);
            } else if (pend[k].row == (size_t)found[2]) {
                if (g->type == T_FLOAT) nf2 = strtod(pend[k].tok, NULL);
                else n2 = strtoll(pend[k].tok, NULL, 10);
            }
        }
        char nt[64];
        if (g->type == T_FLOAT) {
            double v = nf1 + nf2;
            if (!(v >= 0.0 && v <= 1e12)) continue;
            snprintf(nt, sizeof(nt), "%.6f", v);
        } else {
            if (n1 < 0 || n2 < 0 || n1 > 9223372036854775807LL - n2) continue;
            snprintf(nt, sizeof(nt), "%lld", n1 + n2);
        }
        if (pending_set(&pend, &np, &cap, gi, (size_t)found[0], nt) < 0) {
            free(pend);
            stats_free(&s);
            return fail(err, err_sz, "out of memory");
        }
    }

    /* Keep lifetime-earned totals in step with the earned sources edited above
     * (savedit._apply_stats EARN_SOURCES rule; totals already edited are left alone). */
    long long edelta[2] = {0, 0};
    double fdelta[2] = {0.0, 0.0};
    for (size_t k = 0; k < np; k++) {
        int gi = pend[k].gi;
        sgroup_t *g = &s.g[gi];
        size_t row = pend[k].row;
        if (!g->present || row >= g->count) continue;
        long long bi = g->base[row], qi = g->qual[row], oi = g->owner[row];
        if (oi != 1 && oi != 2) continue;
        if (!s.has_bt || bi < 0 || (size_t)bi >= s.n_bt || s.bt[bi] != G6_LIFETIME_EARNED) continue;
        if (!s.has_qt || qi < 0 || (size_t)qi >= s.n_qt || !is_earn_source(s.qt[qi])) continue;
        stat_loc_t l = {.gi = gi, .row = row, .type = g->type, .tok = g->vtok[row]};
        long long iv = 0;
        double fv = 0;
        int bv = 0;
        if (stat_old_value(&s, &l, &iv, &fv, &bv) < 0) continue;
        if (g->type == T_FLOAT) fdelta[oi - 1] += strtod(pend[k].tok, NULL) - fv;
        else edelta[oi - 1] += strtoll(pend[k].tok, NULL, 10) - iv;
    }
    if (edelta[0] || edelta[1] || fdelta[0] != 0.0 || fdelta[1] != 0.0) {
        for (int gi = 0; gi < N_GROUPS; gi++) {
            sgroup_t *g = &s.g[gi];
            if (!g->present) continue;
            for (size_t r = 0; r < g->count; r++) {
                long long bi = g->base[r], qi = g->qual[r], oi = g->owner[r];
                if (!s.has_bt || bi < 0 || (size_t)bi >= s.n_bt || s.bt[bi] != G6_LIFETIME_EARNED) continue;
                uint32_t qh = (s.has_qt && qi >= 0 && (size_t)qi < s.n_qt) ? s.qt[qi] : 0;
                if (qh != 0 || g->type == T_BOOL) continue;
                if (pending_has(pend, np, gi, r)) continue;
                stat_loc_t l = {.gi = gi, .row = r, .type = g->type, .tok = g->vtok[r]};
                long long iv = 0;
                double fv = 0;
                int bv = 0;
                if (stat_old_value(&s, &l, &iv, &fv, &bv) < 0) continue;
                char raw[64], tok[64];
                if (g->type == T_FLOAT) {
                    double add = oi == 0 ? fdelta[0] + fdelta[1] : oi == 1 ? fdelta[0] : oi == 2 ? fdelta[1] : 0.0;
                    if (add == 0.0) continue;
                    double nv = fv + add;
                    if (nv < 0.0) nv = 0.0;
                    snprintf(raw, sizeof(raw), "%.6f", nv);
                } else {
                    long long add = oi == 0 ? edelta[0] + edelta[1] : oi == 1 ? edelta[0] : oi == 2 ? edelta[1] : 0;
                    if (add == 0) continue;
                    long long nv = iv + add;
                    if (nv < 0) nv = 0;
                    snprintf(raw, sizeof(raw), "%lld", nv);
                }
                if (stat_format_request(g->type, raw, tok, err, err_sz) < 0) {
                    free(pend);
                    stats_free(&s);
                    return -1;
                }
                if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) {
                    free(pend);
                    stats_free(&s);
                    return fail(err, err_sz, "out of memory");
                }
            }
        }
    }

    if (np == 0) {
        free(pend);
        stats_free(&s);
        return 0;
    }
    int rr = stats_apply_pending(j, sec_idx, &s, pend, np, err, err_sz);
    if (rr < 0) { free(pend); stats_free(&s); return -1; }

    /* Verify the new tokens in the rebuilt stats section. */
    if (g6_section(j, SEC_STATS, &t, &tn, &sec_idx, err, err_sz) < 0) { free(pend); stats_free(&s); return -1; }
    stats_t v;
    if (stats_parse(t, tn, &v, err, err_sz) < 0) { free(pend); stats_free(&s); return -1; }
    int bad = 0;
    for (size_t i = 0; i < np; i++) {
        const sgroup_t *g = &v.g[pend[i].gi];
        if (!g->present || pend[i].row >= g->count ||
            g->vtok[pend[i].row].e - g->vtok[pend[i].row].s != strlen(pend[i].tok) ||
            memcmp(t + g->vtok[pend[i].row].s, pend[i].tok, strlen(pend[i].tok)) != 0) {
            bad = 1;
            break;
        }
    }
    stats_free(&v);
    if (bad) { free(pend); stats_free(&s); return fail(err, err_sz, "verify_failed: stats read-back differs"); }
    if (log) gj_buf_printf(log, "stats: %zu changed\n", np);
    free(pend);
    stats_free(&s);
    return 0;
}

int g6_stat_get(const gjsav_t *j, const char *base, const char *qual,
                const char *owner, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    if (g6_section((gjsav_t *)j, SEC_STATS, &t, &n, &si, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, n, &s, err, err_sz) < 0) return -1;
    stat_loc_t loc;
    int r = stat_find(&s, base, qual, owner, &loc, err, err_sz);
    if (r < 0) { stats_free(&s); return -1; }
    gj_buf_puts(out, "{\"base\":\"");
    gj_buf_esc(out, base);
    gj_buf_puts(out, "\",\"qualifier\":\"");
    gj_buf_esc(out, qual ? qual : "0");
    gj_buf_puts(out, "\",\"owner\":\"");
    gj_buf_esc(out, owner && owner[0] ? owner : "story000");
    gj_buf_printf(out, "\",\"group\":\"%s\",\"type\":\"%s\",\"value\":", G6_GROUPS[loc.gi].key, type_name(loc.type));
    gj_buf_put(out, t + loc.tok.s, loc.tok.e - loc.tok.s);
    gj_buf_printf(out, ",\"protected\":%s}", is_protected_group(loc.gi, loc.base_hash) ? "true" : "false");
    stats_free(&s);
    return 0;
}

/* Named stats (Save Garage's FEATURED list) read in one pass, for the Flan Saves Stats
 * screen. Output: {"stats":[{"id","cat","label","unit","cap","tested","base","qual",
 * "values":[{"owner","value","type","protected"}]}]}. Rows the save lacks are omitted. */
typedef struct {
    const char *id;
    int cat;
    const char *label;
    const char *unit;
    uint32_t base, qual;
    unsigned owner_mask;
    long long cap;
    int tested;
} g6_named_stat_t;

static const g6_named_stat_t G6_NAMED_STATS[] = {
#include "gta6_named_stats.inc"
};

int g6_stats_named(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    if (g6_section((gjsav_t *)j, SEC_STATS, &t, &n, &si, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, n, &s, err, err_sz) < 0) return -1;
    static const char *const owners[3] = {"story000", "lucia", "jason"};
    gj_buf_puts(out, "{\"stats\":[");
    int first = 1;
    for (size_t k = 0; k < sizeof G6_NAMED_STATS / sizeof G6_NAMED_STATS[0]; k++) {
        const g6_named_stat_t *ns = &G6_NAMED_STATS[k];
        char base[16], qual[16];
        snprintf(base, sizeof base, "0x%08x", ns->base);
        if (ns->qual) snprintf(qual, sizeof qual, "0x%08x", ns->qual); else snprintf(qual, sizeof qual, "0");
        int any = 0;
        for (int o = 0; o < 3; o++) {
            if (!(ns->owner_mask & (1u << o))) continue;
            stat_loc_t loc;
            char e2[64];
            if (stat_find(&s, base, qual, owners[o], &loc, e2, sizeof e2) < 0) continue;
            if (!any) {
                if (!first) gj_buf_putc(out, ',');
                first = 0;
                gj_buf_puts(out, "{\"id\":\"");
                gj_buf_esc(out, ns->id);
                gj_buf_printf(out, "\",\"cat\":%d,\"label\":\"", ns->cat);
                gj_buf_esc(out, ns->label);
                gj_buf_puts(out, "\",\"unit\":\"");
                gj_buf_esc(out, ns->unit);
                gj_buf_printf(out, "\",\"cap\":%lld,\"tested\":%s,\"base\":\"%s\",\"qual\":\"%s\",\"values\":[",
                              ns->cap, ns->tested ? "true" : "false", base, qual);
                any = 1;
            } else {
                gj_buf_putc(out, ',');
            }
            gj_buf_printf(out, "{\"owner\":\"%s\",\"type\":\"%s\",\"value\":", owners[o], type_name(loc.type));
            gj_buf_put(out, t + loc.tok.s, loc.tok.e - loc.tok.s);
            gj_buf_printf(out, ",\"protected\":%s}", is_protected_group(loc.gi, loc.base_hash) ? "true" : "false");
        }
        if (any) gj_buf_puts(out, "]}");
    }
    gj_buf_puts(out, "]}");
    stats_free(&s);
    return 0;
}

int g6_stats_story_bools(const gjsav_t *j, uint32_t base, const uint32_t *quals, int n, int *vals,
                         char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, si = 0;
    if (g6_section((gjsav_t *)j, SEC_STATS, &t, &tn, &si, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, tn, &s, err, err_sz) < 0) return -1;
    char bs[16];
    snprintf(bs, sizeof bs, "0x%08x", base);
    for (int i = 0; i < n; i++) {
        char qs[16], e2[64];
        snprintf(qs, sizeof qs, "0x%08x", quals[i]);
        stat_loc_t loc;
        vals[i] = -1;
        if (stat_find(&s, bs, qs, "story000", &loc, e2, sizeof e2) < 0) continue;
        vals[i] = gj_tok_raw_eq(t, loc.tok, "true") ? 1 : 0;
    }
    stats_free(&s);
    return 0;
}

/* ---- money mirror updates ---- */

static int money_base_index(const stats_t *s, const char *name, long long usual) {
    uint32_t h = g6_joaat(name);
    if (s->has_bt) {
        for (size_t i = 0; i < s->n_bt; i++) if (s->bt[i] == h) return (int)i;
        if (usual >= (long long)s->n_bt) return (int)usual;
        return -1;
    }
    return (int)usual;
}

int g6_stats_money_update(gjsav_t *j, int kind, int inv, long long old_value,
                          long long new_value, long long old_spend, int *moved,
                          char *err, size_t err_sz) {
    if (moved) *moved = 0;
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section(j, SEC_STATS, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, tn, &s, err, err_sz) < 0) return -1;
    const int gi = MONEY_GROUP;
    if (!s.g[gi].present) { stats_free(&s); return 0; }
    const sgroup_t *g = &s.g[gi];
    long long b_cash = money_base_index(&s, "moneyownednowpocket", 265);
    long long b_bank = money_base_index(&s, "moneyownednowbank", 262);
    long long b_both = money_base_index(&s, "moneyownednow", 274);
    long long b_sav = money_base_index(&s, "moneyownednowsavings", 275);
    long long b_stash = money_base_index(&s, "moneyownednowstash", 266);
    spending_t *pend = NULL;
    size_t np = 0, cap = 0;
    long long owner = inv + 1;

    if (kind == 1) { /* bank */
        long long bank_basis = 0;
        int have_basis = 0;
        long long exp_check[2] = {old_spend, old_value};
        for (size_t r = 0; r < g->count; r++) {
            if (g->base[r] != b_bank || g->owner[r] != owner) continue;
            long long cur = 0;
            if (gj_i64(s.t, g->vtok[r], &cur) < 0) continue;
            long long basis = 0;
            int ok = 0;
            if (cur == old_spend && cur == old_value) { basis = cur; ok = 1; }
            else if (cur == old_spend) { basis = old_spend; ok = 1; }
            else if (cur == old_value) { basis = old_value; ok = 1; }
            if (!ok) continue;
            long long nv = cur - basis + new_value;
            if (nv < 0) nv = 0;
            char tok[64]; snprintf(tok, sizeof(tok), "%lld", nv);
            if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
            if (!have_basis) { bank_basis = basis; have_basis = 1; }
        }
        for (size_t r = 0; r < g->count; r++) {
            if (g->base[r] != b_both || g->owner[r] != owner) continue;
            long long cur = 0;
            if (gj_i64(s.t, g->vtok[r], &cur) < 0) continue;
            if (cur < old_spend) continue;
            long long basis = have_basis ? bank_basis : (cur >= old_value ? old_value : old_spend);
            if (cur < basis) continue;
            long long nv = cur - basis + new_value;
            if (nv < 0) nv = 0;
            char tok[64]; snprintf(tok, sizeof(tok), "%lld", nv);
            if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
        }
        (void)exp_check;
    } else if (kind == 0) { /* cash */
        int did = 0;
        for (size_t r = 0; r < g->count; r++) {
            if (g->base[r] != b_cash || g->owner[r] != owner) continue;
            long long cur = 0;
            if (gj_i64(s.t, g->vtok[r], &cur) < 0 || cur != old_value) continue;
            char tok[64]; snprintf(tok, sizeof(tok), "%lld", new_value);
            if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
            did = 1;
        }
        if (did) {
            for (size_t r = 0; r < g->count; r++) {
                if (g->base[r] != b_both || g->owner[r] != owner) continue;
                long long cur = 0;
                if (gj_i64(s.t, g->vtok[r], &cur) < 0 || cur < old_value) continue;
                long long nv = cur - old_value + new_value;
                if (nv < 0) nv = 0;
                char tok[64]; snprintf(tok, sizeof(tok), "%lld", nv);
                if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
            }
        }
    } else if (kind == 2) { /* savings */
        for (size_t r = 0; r < g->count; r++) {
            if (g->base[r] != b_sav) continue;
            long long cur = 0;
            if (gj_i64(s.t, g->vtok[r], &cur) < 0 || cur != old_value) continue;
            char tok[64]; snprintf(tok, sizeof(tok), "%lld", new_value);
            if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
        }
    } else if (kind == 3) { /* stash */
        for (int ii = 0; ii < 2; ii++) {
            int did = 0;
            for (size_t r = 0; r < g->count; r++) {
                if (g->base[r] != b_stash || g->owner[r] != ii + 1) continue;
                long long cur = 0;
                if (gj_i64(s.t, g->vtok[r], &cur) < 0 || cur != old_value) continue;
                char tok[64]; snprintf(tok, sizeof(tok), "%lld", new_value);
                if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
                did = 1;
            }
            if (!did) continue;
            for (size_t r = 0; r < g->count; r++) {
                if (g->base[r] != b_both || g->owner[r] != ii + 1) continue;
                long long cur = 0;
                if (gj_i64(s.t, g->vtok[r], &cur) < 0 || cur < old_value) continue;
                long long nv = cur - old_value + new_value;
                if (nv < 0) nv = 0;
                char tok[64]; snprintf(tok, sizeof(tok), "%lld", nv);
                if (pending_set(&pend, &np, &cap, gi, r, tok) < 0) goto oom;
            }
        }
    }

    if (np == 0) {
        free(pend);
        stats_free(&s);
        return 0;
    }
    int rr = stats_apply_pending(j, sec_idx, &s, pend, np, err, err_sz);
    if (moved) *moved = rr == 0;
    free(pend);
    stats_free(&s);
    return rr;
oom:
    free(pend);
    stats_free(&s);
    return fail(err, err_sz, "out of memory");
}

/* SaveGarage "Max all stats" (ui_src/app.js boostPlan): raise every non-boolean
 * entry of the featured stats that has a limit and sits below it. Owner-0 rows
 * are skipped when the stat has per-character rows (the game-wide total updates
 * itself); Progress percentages are not in the table. */
int g6_stats_max(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section(j, SEC_STATS, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    stats_t s;
    if (stats_parse(t, tn, &s, err, err_sz) < 0) return -1;
    g6_stat_change_t *changes = NULL;
    size_t n = 0, cap = 0;
    for (size_t fi = 0; fi < N_FEATURED; fi++) {
        const g6_feat_spec_t *sp = &G6_FEATURED[fi];
        int have[3] = {0, 0, 0}, egi[3] = {0, 0, 0};
        size_t erow[3] = {0, 0, 0};
        for (int gi = 0; gi < N_GROUPS; gi++) {
            sgroup_t *g = &s.g[gi];
            if (!g->present) continue;
            for (size_t r = 0; r < g->count; r++) {
                long long bi = g->base[r], qi = g->qual[r], oi = g->owner[r];
                if (!s.has_bt || bi < 0 || (size_t)bi >= s.n_bt || s.bt[bi] != sp->base) continue;
                uint32_t qh = (s.has_qt && qi >= 0 && (size_t)qi < s.n_qt) ? s.qt[qi] : 0;
                if (qh != sp->qual) continue;
                if (oi < 0 || oi > 2 || !(sp->owners & (1u << oi))) continue;
                if (is_protected_group(gi, sp->base)) continue;
                have[oi] = 1;
                egi[oi] = gi;
                erow[oi] = r;
            }
        }
        int has_other = have[1] || have[2];
        for (int o = 0; o < 3; o++) {
            if (!have[o] || (o == 0 && has_other)) continue;
            int gi = egi[o];
            size_t r = erow[o];
            sgroup_t *g = &s.g[gi];
            if (g->type == T_BOOL) continue;
            stat_loc_t loc = {.gi = gi, .row = r, .type = g->type, .tok = g->vtok[r]};
            long long iv = 0;
            int bv = 0;
            double fv = 0;
            if (stat_old_value(&s, &loc, &iv, &fv, &bv) < 0) {
                free(changes);
                stats_free(&s);
                return fail(err, err_sz, "verify_failed: existing stat value is unreadable");
            }
            if ((g->type == T_FLOAT ? fv : (double)iv) >= (double)sp->cap) continue;
            if (n == cap) {
                size_t nc = cap ? cap * 2 : 32;
                g6_stat_change_t *q = realloc(changes, nc * sizeof(*q));
                if (!q) {
                    free(changes);
                    stats_free(&s);
                    return fail(err, err_sz, "out of memory");
                }
                changes = q;
                cap = nc;
            }
            g6_stat_change_t *c = &changes[n++];
            memset(c, 0, sizeof(*c));
            uint32_t bh = s.bt[g->base[r]];
            uint32_t qh = (s.has_qt && g->qual[r] >= 0 && (size_t)g->qual[r] < s.n_qt) ? s.qt[g->qual[r]] : 0;
            snprintf(c->base, sizeof(c->base), "0x%08x", bh);
            snprintf(c->qual, sizeof(c->qual), "0x%08x", qh);
            if (s.has_ot && g->owner[r] >= 0 && (size_t)g->owner[r] < s.n_ot)
                snprintf(c->owner, sizeof(c->owner), "0x%08x", s.ot[g->owner[r]]);
            else
                snprintf(c->owner, sizeof(c->owner), "%lld", g->owner[r]);
            if (g->type == T_FLOAT) snprintf(c->value, sizeof(c->value), "%.6f", (double)sp->cap);
            else snprintf(c->value, sizeof(c->value), "%lld", sp->cap);
        }
    }
    stats_free(&s);
    if (n == 0) {
        free(changes);
        return 0;
    }
    size_t wanted = n;
    gj_buf tmp;
    gj_buf_init(&tmp);
    int r = g6_stats_apply(j, changes, n, &tmp, err, err_sz);
    free(changes);
    gj_buf_free(&tmp);
    if (r == 0 && log) gj_buf_printf(log, "max_stats: %zu values raised to SaveGarage limits\n", wanted);
    return r;
}
