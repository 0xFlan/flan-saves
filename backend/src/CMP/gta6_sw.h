/* Shared helpers for the attributes, world extras and raw tools ports (gta6_attrs.c, gta6_worldx.c, gta6_browse.c).
 *
 * Port of parts of Save Garage featurelib.py (members/elements/walk/typed arrays, Stats), savedit.py (stat_rows,
 * coerce, _same, _apply_stats) and heistprep._id (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with
 * the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#ifndef GARLIC_GTA6_SW_H
#define GARLIC_GTA6_SW_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_internal.h"

/* ---- error helper: copies a Save Garage code (optionally "code: detail") ---- */
int sw_fail(char *err, size_t err_sz, const char *code);
int sw_failf(char *err, size_t err_sz, const char *fmt, ...);

/* ---- in-place scanner (compact JSON as the game writes it) ---- */
typedef struct { gj_span k, v; } sw_kv;      /* k: key without its quotes */

/* All members of the object at obj (t[obj] == '{'). 0 ok, -1 not an object / bad JSON. *out is malloc'd. */
int sw_members(const uint8_t *t, size_t n, size_t obj, sw_kv **out, size_t *cnt);
/* All elements of the array at arr (t[arr] == '['). */
int sw_elements(const uint8_t *t, size_t n, size_t arr, gj_span **out, size_t *cnt);
int sw_key_is(const uint8_t *t, gj_span k, const char *lit);
/* Index of the first member named key, or -1. */
long sw_find(const uint8_t *t, const sw_kv *m, size_t cnt, const char *key);
/* 1 when two members share a key (player._spans' layout_changed). */
int sw_dup_keys(const uint8_t *t, const sw_kv *m, size_t cnt);
/* featurelib.walk: follow object keys from the document root (NULL-terminated). 0 ok, -1 missing / not an object. */
int sw_walk(const uint8_t *t, size_t n, gj_span *out, ...);
/* player._hash_of: a typed hash {"$data":"0x2fe5af54"} or a "0x..." string -> 0 and *out; 1 for anything else. */
int sw_hash_of(const uint8_t *t, size_t n, gj_span v, uint32_t *out);
/* heistprep._id: {"$data":"0x%08x"} exactly -> 0, else -1 (layout_changed). */
int sw_id(const uint8_t *t, size_t n, size_t vs, uint32_t *out);
/* featurelib.typed_values: the "$data" array of a typed array object; *has_data 0 when it has none. */
int sw_typed_values(const uint8_t *t, size_t n, size_t obj, int *has_data, gj_span *data_inner,
                    gj_span **toks, size_t *ntok);
/* Token classes of player._INT (-?(0|[1-9][0-9]*)) and player._FLOAT (-?[0-9]+\.[0-9]+). */
int sw_is_int(const uint8_t *t, gj_span s);
int sw_is_float(const uint8_t *t, gj_span s);
long long sw_tok_ll(const uint8_t *t, gj_span s);
double sw_tok_d(const uint8_t *t, gj_span s);
double sw_f32(double v);
/* A double as Python's json.dumps writes it (shortest repr, '.0' on whole numbers). */
int sw_buf_double(gj_buf *b, double v);
/* Python floor division / modulo. */
long long sw_floordiv(long long a, long long b);
long long sw_mod(long long a, long long b);
uint32_t sw_joaat(const char *s);

/* ---- JSON request values (Python json semantics: a number with . e E is a float) ---- */
enum { SW_NONE = 0, SW_INT, SW_FLOAT, SW_BOOL, SW_STR, SW_OTHER };
typedef struct { int kind; long long i; double f; int big; } sw_num;   /* big: an int too large for long long */
/* Classify a JSON token. null and a missing member are SW_NONE. */
int sw_jval(const uint8_t *t, gj_span v, sw_num *out);
/* Member of a request object; 0 found, 1 missing, -1 bad. */
int sw_jget(const uint8_t *t, size_t n, gj_span obj, const char *key, gj_span *v);
/* 1 when every member key of obj is in the NULL-terminated list. */
int sw_jkeys_in(const uint8_t *t, size_t n, gj_span obj, const char *const *allowed);
/* 1 when obj is a JSON object. */
int sw_jis_obj(const uint8_t *t, gj_span v);

/* ---- Stats (featurelib.Stats + savedit.stat_rows/_apply_stats, Save Garage's semantics) ---- */
enum { SWT_INT32, SWT_FLOAT, SWT_BOOL, SWT_U8, SWT_INT16, SWT_U32, SWT_INT64 };
#define SW_NGROUPS 9
extern const char *const SW_GROUP_KEY[SW_NGROUPS];
extern const int SW_GROUP_TYPE[SW_NGROUPS];
const char *sw_type_name(int type);

typedef struct {
    int present, type;
    size_t count;
    long long *b, *q, *o;       /* indexes into the name tables */
    sw_num *v;                  /* parsed values */
    gj_span *tok;               /* value tokens in the section text */
} sw_group_t;

typedef struct { uint32_t a, q, o; int g; size_t r; } sw_where_t;
typedef struct { int g; size_t r; sw_num nv; } sw_change_t;

typedef struct {
    const uint8_t *t;
    size_t n;
    sw_group_t g[SW_NGROUPS];
    uint32_t *A, *Q, *O;
    size_t nA, nQ, nO;
    sw_where_t *w;
    size_t nw;
    sw_change_t *ch;            /* queued changes (Stats.set), in insertion order */
    size_t nch, cap;
} sw_stats_t;

/* Parse the stats section text (0635cbd9). 0 ok, -1 layout_changed. */
int sw_stats_load(const uint8_t *t, size_t n, sw_stats_t *s, char *err, size_t err_sz);
void sw_stats_free(sw_stats_t *s);
/* Stats.row: the row with these hashes (qual 0 = no qualifier); 0 found, -1 missing. */
int sw_stats_row(const sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, int *g, size_t *r);
/* Stats.value: the queued value or the save's; 0 found (*v set), -1 missing. */
int sw_stats_value(const sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, sw_num *v);
/* Stats.set: queue a change (float rounded to float32); 0 queued/no-op, 1 row missing. */
int sw_stats_set(sw_stats_t *s, uint32_t a, uint32_t q, uint32_t o, sw_num nv);
int sw_same(int type, sw_num a, sw_num b);
/* savedit.coerce: 0 ok, -1 bad_value / out_of_range. */
int sw_coerce(int type, sw_num v, sw_num *out, char *err, size_t err_sz);
/* savedit.TYPE_RANGE of a type (bool: 0..1). */
void sw_type_range(int type, double *lo, double *hi);

/* One change as savedit._apply_stats takes it (the All stats request shape). */
typedef struct {
    int g;                      /* group index, -1 unknown group key */
    long long row, base, qual, owner;
    sw_num value, newValue;
} sw_stat_req_t;
/* savedit._apply_stats on the section text; *out is a new malloc'd text (NULL and *changed 0 when nothing changed). */
int sw_apply_stats(const sw_stats_t *s, const sw_stat_req_t *req, size_t n, uint8_t **out, size_t *out_len,
                   size_t *changed, char *err, size_t err_sz);
/* Stats.apply: the queued changes through _apply_stats. */
int sw_stats_commit(const sw_stats_t *s, uint8_t **out, size_t *out_len, size_t *changed, char *err, size_t err_sz);
/* savedit.money_bases(tables['base']) as base indexes; returns the count (<= 5). */
int sw_money_bases(const sw_stats_t *s, long long out[5]);
int sw_is_protected(const sw_stats_t *s, int g, long long base_index);

/* ---- section helpers ---- */
/* Replace a section's text in the JSAV (0 ok). */
int sw_set_section(gjsav_t *j, uint32_t hash, const uint8_t *text, size_t len, char *err, size_t err_sz);
/* Copy of a section's text (malloc'd, NUL-terminated); -1 missing. */
int sw_section_copy(const gjsav_t *j, uint32_t hash, uint8_t **text, size_t *len);

/* ---- splice list over one text ---- */
typedef struct { size_t s, e; char *rep; size_t len; } sw_splice_t;
typedef struct { sw_splice_t *v; size_t n, cap; } sw_splices_t;
int sw_sp_add(sw_splices_t *sp, size_t s, size_t e, const char *rep, size_t len);
int sw_sp_addf(sw_splices_t *sp, size_t s, size_t e, const char *fmt, ...);
/* Apply from the end (sorted by start, descending); -1 on overlap. */
int sw_sp_apply(sw_splices_t *sp, const uint8_t *t, size_t n, uint8_t **out, size_t *out_len);
void sw_sp_free(sw_splices_t *sp);

/* ---- names blob (gta6_names_blob.inc, generated by tools/gen_names.py) ---- */
enum {
    SWN_BASE, SWN_INFERRED_BASE, SWN_QUAL, SWN_INFERRED_QUAL, SWN_OWNER,
    SWN_QUAL_LABEL, SWN_OWNER_LABEL, SWN_MEAN_BASE, SWN_MEAN_QUAL, SWN_MEAN_OWNER,
    SWN_KEY_NAME, SWN_SECTION_NAME, SWN_HASHNAME, SWN_NTABLES
};
/* Text for a hash in a names table, or NULL. For SWN_HASHNAME *kind gets the kind word. */
const char *sw_name(int table, uint32_t h);
const char *sw_hashname(uint32_t h, const char **kind);
/* gamelabels.GAME_LABELS[(base, qual, owner)] or NULL. */
const char *sw_game_label(uint32_t a, uint32_t q, uint32_t o);
/* hashnames.lookup(v): 0 and kind/text when v is a known ID, else -1. */
int sw_lookup(long long v, const char **kind, const char **text);

#endif
