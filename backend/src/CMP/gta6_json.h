/* In-place JSON span scanner and text edit helpers for the GTA VI JSAV editor.
 * Nothing here re-serialises JSON: every change is a splice into the original bytes. */
#ifndef GARLIC_GTA6_JSON_H
#define GARLIC_GTA6_JSON_H

#include <stddef.h>
#include <stdint.h>

typedef struct { size_t s, e; } gj_span;

/* Skip JSON whitespace and return the next position (never fails). */
void gj_ws(const uint8_t *t, size_t n, size_t i, size_t *out);
/* Span of the JSON value starting at or after i (leading whitespace allowed). 0 ok, -1 bad. */
int gj_value(const uint8_t *t, size_t n, size_t i, gj_span *out);
/* Find key in object at obj. 0 found, 1 missing, -1 bad JSON. */
int gj_member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val);
/* 0 = member idx returned, 1 = no more members, -1 = bad JSON. key_inner excludes quotes. */
int gj_member_n(const uint8_t *t, size_t n, size_t obj, size_t idx, gj_span *key_inner, gj_span *val);
/* 0 = element idx returned, 1 = out of range, -1 = bad JSON. */
int gj_array_n(const uint8_t *t, size_t n, size_t arr, size_t idx, gj_span *val);
int gj_array_len(const uint8_t *t, size_t n, size_t arr, size_t *count);

/* Comma-list inside a plain array or a typed {"$content":...,"$data":[...]} object.
 * 0 = content span (possibly empty), 1 = typed object without "$data" (empty list), -1 = bad. */
int gj_data_span(const uint8_t *t, size_t n, size_t start, gj_span *content);
/* One token of a comma list. 1 = token, 0 = done, -1 = bad. *pos starts at content.s. */
int gj_next_token(const uint8_t *t, size_t n, size_t *pos, size_t end, gj_span *tok);

int gj_i64(const uint8_t *t, gj_span s, long long *out);
/* Parse {"$data":"0x........"}; 0 ok, 1 not that shape, -1 bad value. */
int gj_u32_hex(const uint8_t *t, size_t n, size_t obj, uint32_t *out);
int gj_tok_is_string(const uint8_t *t, gj_span s);
int gj_tok_raw_eq(const uint8_t *t, gj_span s, const char *lit);
int gj_tok_streq(const uint8_t *t, gj_span s, const char *lit);
int gj_tok_str(const uint8_t *t, gj_span s, char *out, size_t out_sz);

/* Growable output buffer. */
typedef struct { char *data; size_t len, cap; } gj_buf;
void gj_buf_init(gj_buf *b);
void gj_buf_free(gj_buf *b);
int gj_buf_put(gj_buf *b, const void *data, size_t len);
int gj_buf_puts(gj_buf *b, const char *s);
int gj_buf_putc(gj_buf *b, char c);
int gj_buf_printf(gj_buf *b, const char *fmt, ...);
int gj_buf_esc(gj_buf *b, const char *s);
int gj_buf_esc_n(gj_buf *b, const uint8_t *s, size_t n);
char *gj_buf_take(gj_buf *b);

/* Deferred text splices, applied from the end so earlier offsets stay valid. */
typedef struct { size_t s, e; uint8_t *rep; size_t len; } gj_edit;
typedef struct { gj_edit *v; size_t n, cap; } gj_edits;
void gj_edits_init(gj_edits *e);
void gj_edits_free(gj_edits *e);
int gj_edits_add(gj_edits *e, size_t s, size_t end, const void *rep, size_t len);
int gj_edits_addf(gj_edits *e, size_t s, size_t end, const char *fmt, ...);
/* Allocates a new text buffer; fails on overlapping or out-of-range splices. */
int gj_edits_apply(gj_edits *e, const uint8_t *t, size_t t_len, uint8_t **out, size_t *out_len);

#endif
