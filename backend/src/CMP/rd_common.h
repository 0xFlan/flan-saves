/* Shared helpers for the Ready or Not / Dragon's Dogma 2 editors and the value finder.
 *
 * Arena allocator (documents are short-lived: everything is freed at once), a string
 * map, Swift-compatible number parsing, a UTF-8 aware JSON string reader, and the
 * GameField model the owner's macOS app (0xFlan/ps5-save-editor, GameSaveEditor.swift)
 * exposes, written out as JSON for Flan Saves. */
#ifndef GARLIC_RD_COMMON_H
#define GARLIC_RD_COMMON_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"

/* ---- arena ---- */
typedef struct rd_arena_chunk rd_arena_chunk;
typedef struct { rd_arena_chunk *head; size_t used_total; } rd_arena;
void rd_arena_init(rd_arena *a);
void rd_arena_free(rd_arena *a);
void *rd_alloc(rd_arena *a, size_t n);             /* zeroed, 16-byte aligned, NULL on OOM */
void *rd_memdup(rd_arena *a, const void *p, size_t n);
char *rd_strdup(rd_arena *a, const char *s);
char *rd_strndup(rd_arena *a, const char *s, size_t n);
char *rd_printf(rd_arena *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* ---- growable pointer list (arena backed) ---- */
typedef struct { void **v; size_t n, cap; } rd_vec;
int rd_vec_push(rd_arena *a, rd_vec *v, void *p);

/* ---- string -> size_t map (open addressing, arena backed, last insert wins) ---- */
typedef struct { const char **keys; size_t *vals; size_t cap, n; } rd_map;
int rd_map_put(rd_arena *a, rd_map *m, const char *key, size_t val);
int rd_map_get(const rd_map *m, const char *key, size_t *val); /* 1 found, 0 missing */

/* ---- bytes ---- */
static inline uint32_t rd_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint64_t rd_le64(const uint8_t *p) { return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32); }
static inline void rd_put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void rd_put64(uint8_t *p, uint64_t v) { rd_put32(p, (uint32_t)v); rd_put32(p + 4, (uint32_t)(v >> 32)); }

/* ---- Swift-compatible parsing ---- */
int rd_parse_int(const char *s, long long *out);   /* Swift Int(text): [+-]digits, no spaces. 0 ok */
int rd_parse_double(const char *s, double *out);   /* Swift Double(text) (strtod, whole string). 0 ok */
long long rd_round_half_away(double v);            /* Swift .rounded() then Int() */
int rd_has_prefix(const char *s, const char *p);
int rd_has_suffix(const char *s, const char *suf);
size_t rd_utf8_count(const char *s);               /* characters (code points) */
int rd_ascii_lower_eq(const char *a, const char *b);
char *rd_ascii_lower(rd_arena *a, const char *s);

/* JSON string token -> UTF-8 (handles \uXXXX and surrogate pairs). NULL on error. */
char *rd_json_str(rd_arena *a, const uint8_t *t, gj_span tok);
/* Any scalar JSON token as edit text: strings decoded, true/false/numbers verbatim. */
char *rd_json_text(rd_arena *a, const uint8_t *t, gj_span tok);

/* ---- one save file (input or output) ---- */
typedef struct { const char *key; uint8_t *data; size_t len; } rd_file;
void rd_files_free(rd_file *files, size_t n);   /* frees data + key of malloc'ed outputs */

/* ---- edits from a request body ----
 * {"edits":{"id":"value",...}} or {"edits":[{"id":..,"value":..},...]}; order kept. */
typedef struct { const char *id; const char *text; } rd_edit;
typedef struct { rd_edit *v; size_t n; } rd_edits;
int rd_parse_edits(rd_arena *a, const char *body, size_t len, rd_edits *out, char *err, size_t err_sz);
const char *rd_edit_get(const rd_edits *e, const char *id); /* last value for id */

/* ---- GameField model ---- */
typedef enum { GF_INTEGER, GF_TEXT, GF_TOGGLE, GF_CHOICE, GF_ACTION, GF_READONLY } gf_kind;
typedef enum { GV_INTEGER, GV_TOGGLE, GV_CHOICE, GV_ACTION, GV_TEXT } gf_vkind;
typedef struct { const char *value, *label, *group; } gf_option;   /* group: the picker tab (may be NULL) */
typedef struct {
    const char *id, *section, *label, *detail;  /* detail may be NULL */
    gf_kind kind;
    long long min, max;                         /* GF_INTEGER */
    int max_len;                                /* GF_TEXT */
    gf_option *opts; size_t n_opts;             /* GF_CHOICE */
    gf_vkind vkind;
    long long ival; int bval; const char *sval;
    /* Flan Saves presentation only (never part of the Swift-shaped JSON) */
    const char *unit;      /* "money" | "count" | "percent" | NULL */
    const char *desc;      /* overrides detail as the row description */
    const char *group;     /* overrides section as the group name */
    const char *list;      /* GF_CHOICE: send "list":<id> (a shared list given to rd_generic_inspect_lists) instead of
                              inline options; opts still point at the list's options for labels */
    int experimental, hidden;
} gf_field;
typedef struct { gf_field *v; size_t n, cap; } gf_list;
gf_field *gf_add(rd_arena *a, gf_list *l, const char *id, const char *section, const char *label, const char *detail);
const gf_field *gf_find(const gf_list *l, const char *id);
int gf_write_json(gj_buf *b, const gf_list *l);          /* "fields":[...] array only */
int gf_write_value(gj_buf *b, const gf_field *f);

/* ---- generic Flan Saves editor schema ----
 * Inspect: {"ok":true,"game":..,"title":..,"file":..,"groups":[{"name":..,"fields":[FIELD..]}],
 *           "notes":[..],"problem":null}
 * FIELD:   {"id","label","type":"int|float|bool|enum|string|info","value","min","max","step","unit",
 *           "options":[{"value","label"}],"desc","experimental","readonly"(,"maxLength")}
 * Actions (GF_ACTION) are bool rows: value false, set true to run. */
int rd_generic_inspect(gj_buf *out, const char *game, const char *title, const char *file,
                       const gf_list *fields, const char *const *notes, size_t n_notes, const char *problem);
/* the same with shared option lists: "lists":{"<id>":[{"value","label","group"}...]} before the groups */
typedef struct { const char *id; const gf_option *opts; size_t n; } gf_listdef;
int rd_generic_inspect_lists(gj_buf *out, const char *game, const char *title, const char *file, const gf_list *fields,
                             const char *const *notes, size_t n_notes, const char *problem, const gf_listdef *lists,
                             size_t n_lists);
/* Lead apply body -> Swift edit texts. Requires "confirm":true, known editable ids, and "old"
 * (when given) equal to the current value ("stale_value" otherwise). Action rows with value
 * false are dropped. */
int rd_generic_edits(rd_arena *a, const char *body, size_t len, const gf_list *fields, rd_edits *out,
                     char *err, size_t err_sz);
/* An apply body split in two by what its edits' ids start with: *mine gets the edits with prefix, *rest the others, each a
 * body of its own with "confirm":true (gj_buf_init'ed by the caller). n_mine / n_rest: how many edits each has. 0 ok */
int rd_split_edits(const char *body, size_t len, const char *prefix, gj_buf *mine, size_t *n_mine, gj_buf *rest,
                   size_t *n_rest, char *err, size_t err_sz);
/* Every edit's field in the re-parsed document must show the requested value. Writes
 * "changed":["Label old -> new",...] entries (without the key) to out. */
int rd_generic_verify(const gf_list *before, const gf_list *after, const rd_edits *edits, gj_buf *changed,
                      char *err, size_t err_sz);
int rd_format_value(gj_buf *b, const gf_field *f, const char *text); /* human text for "changed" */

int rd_fail(char *err, size_t err_sz, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* raw deflate (fixed Huffman, greedy LZ77; dd2_save.c): any inflater reads it. *out malloc'ed. */
int rd_deflate_raw(const uint8_t *in, size_t n, uint8_t **out, size_t *out_len);

#endif
