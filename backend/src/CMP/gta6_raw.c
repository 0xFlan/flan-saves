/* GTA VI raw save browser: every section's JSON, and single numbers or true/false values changed in place.
 *
 * Port of Save Garage savebrowse.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the
 * additional terms in its NOTICE; see GTA6-NOTICE.txt): READ_ONLY sections, FIELD_RULES (the player's health, the
 * World tab's limits for the character section and the armour), and the token rules (a number stays a number in the
 * same style: whole, or with six decimals). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_raw.h"
#include "gta6_raw_names.inc"

int g6_attrs_rel_rule(const uint8_t *t, size_t n, double *lo, double *hi, const char **why);

static int rfail(char *err, size_t err_sz, const char *code) {
    if (err && err_sz) snprintf(err, err_sz, "%s", code);
    return -1;
}

static const struct { uint32_t h; const char *why; } READ_ONLY[] = {
    {0x029bbf82u, "the game version"},
    {0x7e56d644u, "vehicle records are protected by a checksum"},
    {0xd9851844u, "the story flow"},
    {0xc5c89169u, "script state"},
    {0xe9bcf3c7u, "heist state"},
    {0xd3f59a5eu, "use the Money and Ammo tabs"},
    {0x0635cbd9u, "use the Stats and All stats tabs"},
    {0x6296c122u, "the bank ledger is kept in step by the Money tab"},
    {0x46f14889u, "use the World tab"},
    {0x6ac593cau, "use the World tab"},   /* the map (fog.py) */
    {0x00000000u, NULL},
};
static const uint32_t RISKY[] = {0x6df5d2cfu, 0x7f587594u, 0xe4fcc5fau, 0xba7a26cau, 0x8496351du, 0x22a87829u, 0xdee848cau,
                                 0x3a4cbf5du, 0x9653b39du, 0x96f1a1c3u, 0x86572177u, 0x5299e475u};
#define CHAR_SEC 0x22a87829u
#define LOOKS_SEC 0x9653b39du
#define PED_SEC 0xe528fe31u

static const char *read_only(uint32_t h) {
    for (size_t i = 0; READ_ONLY[i].why; i++) if (READ_ONLY[i].h == h) return READ_ONLY[i].why;
    return NULL;
}
static int risky(uint32_t h) {
    for (size_t i = 0; i < sizeof RISKY / sizeof RISKY[0]; i++) if (RISKY[i] == h) return 1;
    return 0;
}
static const char *sec_name(uint32_t h) {
    for (size_t i = 0; i < sizeof RAW_SECTION_NAMES / sizeof RAW_SECTION_NAMES[0]; i++) if (RAW_SECTION_NAMES[i].h == h) return RAW_SECTION_NAMES[i].name;
    return NULL;
}
static const char *key_name(const char *key) {
    if (strlen(key) != 11 || strncmp(key, "$0x", 3)) return NULL;
    char *e;
    unsigned long h = strtoul(key + 3, &e, 16);
    if (*e) return NULL;
    for (size_t i = 0; i < sizeof RAW_KEY_NAMES / sizeof RAW_KEY_NAMES[0]; i++) if (RAW_KEY_NAMES[i].h == (uint32_t)h) return RAW_KEY_NAMES[i].name;
    return sec_name((uint32_t)h);
}

/* ---------------------------------------------------------------- paths (jsonedit.find) */
/* one step: an object key (as written in the file) or an array index */
typedef struct { int is_index; long long index; char key[64]; } rstep;
_Static_assert(sizeof(rstep) == sizeof(((g6_raw_edit *)0)->path[0]), "rstep matches g6_raw_edit's path");

/* the span of the value at path in the section text; 0 found, 1 missing, -1 bad JSON */
static int find_path(const uint8_t *t, size_t n, const rstep *path, int depth, gj_span *out) {
    gj_span v;
    if (gj_value(t, n, 0, &v) < 0) return -1;
    for (int d = 0; d < depth; d++) {
        if (t[v.s] == '{') {
            if (path[d].is_index) return 1;
            gj_span k, val;
            int found = 0;
            for (size_t m = 0;; m++) {
                int r = gj_member_n(t, n, v.s, m, &k, &val);
                if (r < 0) return -1;
                if (r == 1) break;
                if ((size_t)(k.e - k.s) == strlen(path[d].key) && !memcmp(t + k.s, path[d].key, (size_t)(k.e - k.s))) { v = val; found = 1; break; }
            }
            if (!found) return 1;
        } else if (t[v.s] == '[') {
            if (!path[d].is_index || path[d].index < 0) return 1;
            gj_span el;
            int r = gj_array_n(t, n, v.s, (size_t)path[d].index, &el);
            if (r < 0) return -1;
            if (r == 1) return 1;
            v = el;
        } else {
            return 1;
        }
    }
    *out = v;
    return 0;
}

static const char *kind_of(const uint8_t *t, gj_span v) {
    uint8_t c = t[v.s];
    if (c == '{') return "object";
    if (c == '[') return "array";
    if (c == '"') return "text";
    if (gj_tok_raw_eq(t, v, "true") || gj_tok_raw_eq(t, v, "false")) return "bool";
    if (gj_tok_raw_eq(t, v, "null")) return "null";
    for (size_t i = v.s; i < v.e; i++) if (t[i] == '.' || t[i] == 'e' || t[i] == 'E') return "float";
    return "int";
}

/* ---------------------------------------------------------------- FIELD_RULES */
enum { RULE_NONE, RULE_RO, RULE_RANGE };
typedef struct { int kind; const char *why; double lo, hi; } rrule;

static const int CAP_SLOTS[] = {0, 1, 2, 3, 30, 31, 32, 33}, BODY_SLOTS[] = {14, 29}, METER_SLOTS[] = {17, 23},
                 SKILL_SLOTS[] = {9, 10, 13, 15, 19, 20, 35};
static int in_set(long long x, const int *s, size_t n) { for (size_t i = 0; i < n; i++) if (s[i] == x) return 1; return 0; }

static rrule rule_for(uint32_t sec, const uint8_t *t, size_t n, const rstep *path, int depth) {
    rrule r = {RULE_NONE, NULL, 0, 0};
    if (!depth) return r;
    const rstep *last = &path[depth - 1];
    const char *key = last->is_index ? NULL : last->key;
    /* a typed array's element: the rule of its array's key */
    const char *akey = depth >= 3 && !path[depth - 2].is_index && !strcmp(path[depth - 2].key, "$data") && !path[depth - 3].is_index
                       ? path[depth - 3].key : NULL;
    if (sec == PED_SEC && key && !strcmp(key, "$0x4802abf7")) { r.kind = RULE_RO; r.why = "the game keeps maximum health at 100 in every save"; return r; }
    if (sec == PED_SEC && key && !strcmp(key, "$0x0834e1d0")) { r.kind = RULE_RANGE; r.lo = 1.0; r.hi = 250.0; return r; }
    if (sec == CHAR_SEC) {
        const char *k = key ? key : akey;
        if (k && !strcmp(k, "$0x177caa16")) { r.kind = RULE_RANGE; r.lo = -100.0; r.hi = 4.0; return r; }
        if (k && !strcmp(k, "$0x5a5b3473")) { r.kind = RULE_RO; r.why = "the criminal profile's breaking points (3: Irredeemable): use the World tab"; return r; }
        if (k && (!strcmp(k, "$0x41319109") || !strcmp(k, "$0xe32a3fbf") || !strcmp(k, "$0x5a51aa09") || !strcmp(k, "$0xa166f47a"))) {
            r.kind = RULE_RO;
            r.why = "set by the story to limit the relationship";
            return r;
        }
        if (k && !strcmp(k, "$0xab1347a3")) {
            double lo, hi;
            const char *why;
            if (g6_attrs_rel_rule(t, n, &lo, &hi, &why)) { r.kind = RULE_RO; r.why = why; }
            else { r.kind = RULE_RANGE; r.lo = lo; r.hi = hi; }
            return r;
        }
        if (k && !strcmp(k, "$0x749dbb9e")) {      /* attribute_rule: an element of the attributes */
            if (depth < 2 || path[depth - 2].is_index || strcmp(path[depth - 2].key, "$data") || !last->is_index) return r;
            long long i = last->index;
            if (in_set(i, CAP_SLOTS, 8) || in_set(i, BODY_SLOTS, 2)) { r.kind = RULE_RO; r.why = "use the World tab"; return r; }
            if (in_set(i, METER_SLOTS, 2)) { r.kind = RULE_RO; r.why = "the game updates this as you play"; return r; }
            if (i == 24) { r.kind = RULE_RANGE; r.lo = 0; r.hi = 100; return r; }
            if (in_set(i, SKILL_SLOTS, 7)) { r.kind = RULE_RANGE; r.lo = 0; r.hi = 99; return r; }
            return r;
        }
    }
    if (sec == LOOKS_SEC) {
        const char *k = key ? key : akey;
        if (k && !strcmp(k, "$0x9f8e2fa0")) { r.kind = RULE_RANGE; r.lo = 0.0; r.hi = 150.0; return r; }
        if (k && !strcmp(k, "$0x45b925e3")) {      /* armour_rule: up to the part's fMaxArmour */
            rstep p2[32];
            if (depth > 32) return r;
            memcpy(p2, path, sizeof(rstep) * (size_t)depth);
            p2[depth - 1].is_index = 0;
            snprintf(p2[depth - 1].key, sizeof p2[0].key, "%s", "$0x9f8e2fa0");
            gj_span mv;
            if (find_path(t, n, p2, depth, &mv) != 0) return r;
            char buf[64];
            size_t l = mv.e - mv.s < sizeof buf - 1 ? mv.e - mv.s : sizeof buf - 1;
            memcpy(buf, t + mv.s, l);
            buf[l] = 0;
            char *e;
            double hi = strtod(buf, &e);
            if (*e || e == buf) return r;
            r.kind = RULE_RANGE;
            r.lo = 0.0;
            r.hi = hi;
            return r;
        }
    }
    return r;
}

/* ---------------------------------------------------------------- the edits */
static int parse_path(const uint8_t *t, size_t n, gj_span arr, rstep *out, int *depth) {
    *depth = 0;
    if (t[arr.s] != '[') return -1;
    size_t k = 0;
    gj_array_len(t, n, arr.s, &k);
    if (k > 32) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span el;
        if (gj_array_n(t, n, arr.s, i, &el) != 0) return -1;
        rstep *s = &out[(*depth)++];
        memset(s, 0, sizeof *s);
        if (gj_tok_is_string(t, el)) {
            if (gj_tok_str(t, el, s->key, sizeof s->key) < 0) return -1;
        } else {
            long long x;
            if (gj_i64(t, el, &x) != 0) return -1;
            s->is_index = 1;
            s->index = x;
        }
    }
    return 0;
}

int g6_raw_parse(const uint8_t *t, size_t n, gj_span obj, g6_raw_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '[') return rfail(err, err_sz, "bad_request: raw is not a list");
    size_t k = 0;
    gj_array_len(t, n, obj.s, &k);
    out->e = calloc(k + 1, sizeof *out->e);
    if (!out->e) return rfail(err, err_sz, "out of memory");
    for (size_t i = 0; i < k; i++) {
        gj_span el, sv, pv, ov, nv;
        g6_raw_edit *e = &out->e[out->n];
        if (gj_array_n(t, n, obj.s, i, &el) != 0 || t[el.s] != '{' || gj_member(t, n, el.s, "section", &sv) != 0 ||
            gj_member(t, n, el.s, "path", &pv) != 0 || gj_member(t, n, el.s, "value", &ov) != 0 ||
            gj_member(t, n, el.s, "newValue", &nv) != 0)
            return rfail(err, err_sz, "bad_request: raw");
        char hex[16];
        if (!gj_tok_is_string(t, sv) || gj_tok_str(t, sv, hex, sizeof hex) < 0) return rfail(err, err_sz, "bad_request: raw");
        char *endp;
        e->sec = (uint32_t)strtoul(hex, &endp, 16);
        if (*endp || !hex[0]) return rfail(err, err_sz, "bad_request: raw");
        if (parse_path(t, n, pv, (rstep *)e->path, &e->depth) < 0) return rfail(err, err_sz, "bad_request: raw");
        /* value: the old raw text (str(value) in savedit) */
        if (gj_tok_is_string(t, ov)) {
            if (gj_tok_str(t, ov, e->old, sizeof e->old) < 0) return rfail(err, err_sz, "bad_request: raw");
        } else {
            size_t l = ov.e - ov.s < sizeof e->old - 1 ? ov.e - ov.s : sizeof e->old - 1;
            memcpy(e->old, t + ov.s, l);
            e->old[l] = 0;
            if (!strcmp(e->old, "true")) strcpy(e->old, "True");
            else if (!strcmp(e->old, "false")) strcpy(e->old, "False");
        }
        if (gj_tok_raw_eq(t, nv, "true") || gj_tok_raw_eq(t, nv, "false")) { e->nv_bool = 1; e->b = gj_tok_raw_eq(t, nv, "true"); }
        else {
            char buf[64];
            size_t l = nv.e - nv.s < sizeof buf - 1 ? nv.e - nv.s : sizeof buf - 1;
            memcpy(buf, t + nv.s, l);
            buf[l] = 0;
            if (gj_tok_is_string(t, nv) || !l) { e->nv_bad = 1; }
            else {
                int frac = 0;
                for (size_t q = 0; q < l; q++) frac |= buf[q] == '.' || buf[q] == 'e' || buf[q] == 'E';
                e->nv_float = frac;
                e->d = strtod(buf, NULL);
                if (!frac) {
                    if (buf[0] == '-') e->i = strtoll(buf, NULL, 10);
                    else { e->u = strtoull(buf, NULL, 10); e->is_unsigned_big = e->u > (unsigned long long)9223372036854775807ULL; e->i = (long long)e->u; }
                    e->d = (double)(buf[0] == '-' ? (double)e->i : (double)e->u);
                }
            }
        }
        out->n++;
    }
    return 0;
}

void g6_raw_free(g6_raw_t *c) { free(c->e); c->e = NULL; c->n = 0; }

/* savebrowse._token */
static int raw_token(const char *kind, const g6_raw_edit *e, char *tok, size_t sz, const char **code) {
    if (!strcmp(kind, "bool")) {
        if (!e->nv_bool) { *code = "bad_value"; return -1; }
        snprintf(tok, sz, "%s", e->b ? "true" : "false");
        return 0;
    }
    if (!strcmp(kind, "int")) {
        if (e->nv_bool || e->nv_bad) { *code = "bad_value"; return -1; }
        if (e->nv_float) {
            if (!isfinite(e->d) || e->d != floor(e->d)) { *code = "bad_value"; return -1; }
            if (!(e->d >= -9223372036854775808.0 && e->d < 18446744073709551616.0)) { *code = "out_of_range"; return -1; }
            if (e->d >= 9223372036854775808.0) snprintf(tok, sz, "%llu", (unsigned long long)e->d);
            else snprintf(tok, sz, "%lld", (long long)e->d);
            return 0;
        }
        if (e->is_unsigned_big) snprintf(tok, sz, "%llu", e->u);
        else snprintf(tok, sz, "%lld", e->i);
        return 0;
    }
    if (!strcmp(kind, "float")) {
        if (e->nv_bool || e->nv_bad || !isfinite(e->d) || fabs(e->d) > 1e12) { *code = "bad_value"; return -1; }
        snprintf(tok, sz, "%.6f", e->d);
        return 0;
    }
    *code = "not_editable";
    return -1;
}

int g6_raw_apply(gjsav_t *j, const g6_raw_t *c, gj_buf *log, char *err, size_t err_sz) {
    for (size_t i = 0; i < c->n; i++) {
        const g6_raw_edit *e = &c->e[i];
        if (read_only(e->sec)) return rfail(err, err_sz, "read_only");
        const uint8_t *t;
        size_t n, idx;
        char e2[96];
        if (g6_section(j, e->sec, &t, &n, &idx, e2, sizeof e2) < 0) return rfail(err, err_sz, "bad_request: raw section");
        gj_span cur;
        int fr = find_path(t, n, (const rstep *)e->path, e->depth, &cur);
        if (fr != 0) return rfail(err, err_sz, "stale_item");
        if ((size_t)(cur.e - cur.s) != strlen(e->old) || memcmp(t + cur.s, e->old, strlen(e->old))) return rfail(err, err_sz, "stale_item");
        rrule rule = rule_for(e->sec, t, n, (const rstep *)e->path, e->depth);
        if (rule.kind == RULE_RO) return rfail(err, err_sz, "read_only");
        if (rule.kind == RULE_RANGE && (e->nv_bool || e->nv_bad || !(e->d >= rule.lo && e->d <= rule.hi))) return rfail(err, err_sz, "out_of_range");
        char tok[64];
        const char *code = NULL;
        if (raw_token(kind_of(t, cur), e, tok, sizeof tok, &code) < 0) return rfail(err, err_sz, code);
        if ((size_t)(cur.e - cur.s) == strlen(tok) && !memcmp(t + cur.s, tok, strlen(tok))) continue;
        gj_edits ed;
        gj_edits_init(&ed);
        gj_edits_add(&ed, cur.s, cur.e, tok, strlen(tok));
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        int r = gj_edits_apply(&ed, t, n, &t2, &n2);
        gj_edits_free(&ed);
        if (r < 0 || gjsav_replace(j, idx, t2, n2, err, err_sz) < 0) { free(t2); return r < 0 ? rfail(err, err_sz, "verify_failed") : -1; }
        free(t2);
        if (log) gj_buf_printf(log, "raw: %08x %s -> %s\n", e->sec, e->old, tok);
    }
    return 0;
}

/* ---------------------------------------------------------------- browsing (savebrowse.sections / node) */
int g6_raw_sections(const gjsav_t *j, gj_buf *out) {
    gj_buf_puts(out, "{\"sections\":[");
    for (uint32_t i = 0; i < j->n; i++) {
        uint32_t h = j->hash[i];
        const char *nm = sec_name(h), *ro = read_only(h);
        gj_buf_printf(out, "%s{\"hash\":\"%08x\",\"name\":", i ? "," : "", h);
        if (nm) { gj_buf_putc(out, '"'); gj_buf_esc(out, nm); gj_buf_putc(out, '"'); } else gj_buf_puts(out, "null");
        gj_buf_printf(out, ",\"bytes\":%u,\"readOnly\":", j->sz[i]);
        if (ro) { gj_buf_putc(out, '"'); gj_buf_esc(out, ro); gj_buf_putc(out, '"'); } else gj_buf_puts(out, "null");
        gj_buf_printf(out, ",\"risky\":%s}", risky(h) ? "true" : "false");
    }
    gj_buf_puts(out, "]}");
    return 0;
}

int g6_raw_node(const gjsav_t *jc, uint32_t sec, const uint8_t *pt, size_t pn, size_t offset, size_t limit, gj_buf *out,
                char *err, size_t err_sz) {
    gjsav_t *j = (gjsav_t *)jc;
    rstep path[32];
    int depth = 0;
    gj_span ps;
    if (pn && (gj_value(pt, pn, 0, &ps) < 0 || parse_path(pt, pn, ps, path, &depth) < 0)) return rfail(err, err_sz, "bad_request: path");
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, sec, &t, &n, &idx, e2, sizeof e2) < 0) return rfail(err, err_sz, "bad_request: section");
    gj_span node;
    if (find_path(t, n, path, depth, &node) != 0 || (t[node.s] != '{' && t[node.s] != '[')) return rfail(err, err_sz, "stale_item");
    int is_obj = t[node.s] == '{';
    size_t total = 0;
    if (is_obj) { gj_span k, v; while (gj_member_n(t, n, node.s, total, &k, &v) == 0) total++; }
    else gj_array_len(t, n, node.s, &total);
    const char *ro = read_only(sec);
    gj_buf_printf(out, "{\"section\":\"%08x\",\"total\":%zu,\"offset\":%zu,\"readOnly\":", sec, total, offset);
    if (ro) { gj_buf_putc(out, '"'); gj_buf_esc(out, ro); gj_buf_putc(out, '"'); } else gj_buf_puts(out, "null");
    gj_buf_printf(out, ",\"risky\":%s,\"items\":[", risky(sec) ? "true" : "false");
    for (size_t m = offset; m < total && m < offset + limit; m++) {
        gj_span k = {0, 0}, v;
        char key[64] = {0};
        if (is_obj) {
            gj_member_n(t, n, node.s, m, &k, &v);
            size_t l = k.e - k.s < sizeof key - 1 ? k.e - k.s : sizeof key - 1;
            memcpy(key, t + k.s, l);
        } else {
            gj_array_n(t, n, node.s, m, &v);
        }
        const char *kind = kind_of(t, v);
        if (m > offset) gj_buf_putc(out, ',');
        if (is_obj) { gj_buf_puts(out, "{\"key\":\""); gj_buf_esc(out, key); gj_buf_puts(out, "\""); }
        else gj_buf_printf(out, "{\"key\":%zu", m);
        const char *lab = is_obj ? key_name(key) : NULL;
        if (lab) { gj_buf_puts(out, ",\"label\":\""); gj_buf_esc(out, lab); gj_buf_puts(out, "\""); }
        gj_buf_printf(out, ",\"kind\":\"%s\"", kind);
        if (!strcmp(kind, "object") || !strcmp(kind, "array")) {
            size_t c2 = 0;
            if (t[v.s] == '{') { gj_span a, b; while (gj_member_n(t, n, v.s, c2, &a, &b) == 0) c2++; }
            else gj_array_len(t, n, v.s, &c2);
            gj_buf_printf(out, ",\"count\":%zu}", c2);
            continue;
        }
        gj_buf_puts(out, ",\"raw\":\"");
        gj_buf_esc_n(out, t + v.s, v.e - v.s < 200 ? v.e - v.s : 200);
        gj_buf_puts(out, "\"");
        rstep p2[33];
        memcpy(p2, path, sizeof(rstep) * (size_t)depth);
        memset(&p2[depth], 0, sizeof p2[0]);
        if (is_obj) snprintf(p2[depth].key, sizeof p2[0].key, "%s", key);
        else { p2[depth].is_index = 1; p2[depth].index = (long long)m; }
        rrule rule = rule_for(sec, t, n, p2, depth + 1);
        if (rule.kind == RULE_RO) { gj_buf_puts(out, ",\"readOnly\":\""); gj_buf_esc(out, rule.why); gj_buf_puts(out, "\""); }
        else if (rule.kind == RULE_RANGE) gj_buf_printf(out, ",\"min\":%.17g,\"max\":%.17g", rule.lo, rule.hi);
        gj_buf_puts(out, "}");
    }
    gj_buf_puts(out, "]}");
    return 0;
}
