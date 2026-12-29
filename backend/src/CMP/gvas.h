/* Unreal Engine GVAS save files: property tree read / write.
 *
 * Port of the GVAS parser and writer in 0xFlan/ps5-save-editor
 * (Sources/PS5SaveEditorCore/ReadyOrNotSave.swift: GVASParser, GVASNode.serialized,
 * GVASFile, gvasFString). Same tree, same fallbacks (structs / arrays / maps / sets that
 * do not parse are kept as raw bytes), same output bytes. One deliberate difference:
 * every FString remembers its original bytes and is written back verbatim unless it was
 * changed, so files with non-canonical strings still round-trip byte for byte (the Swift
 * writer re-encodes every string; for canonical files the output is identical).
 *
 * Everything is allocated from an rd_arena owned by the caller. */
#ifndef GARLIC_GVAS_H
#define GARLIC_GVAS_H

#include <stddef.h>
#include <stdint.h>

#include "rd_common.h"

typedef struct gv_node gv_node;
typedef struct gv_value gv_value;

/* s: decoded UTF-8 (trailing NULs stripped, "" for undecodable text, as Swift does).
 * raw: original FString bytes including the length prefix, NULL once changed/created. */
typedef struct { const char *s; const uint8_t *raw; uint32_t raw_len; } gv_str;

typedef enum {
    GVK_INT, GVK_INT64, GVK_FLOAT, GVK_DOUBLE, GVK_BOOL, GVK_STRING, GVK_ENUM, GVK_SOFTOBJ,
    GVK_BYTE, GVK_BYTES, GVK_STRUCT, GVK_ARRAY, GVK_MAP, GVK_SET, GVK_RAW
} gv_kind;

typedef struct {
    gv_str name, type;
    int64_t declared;
    gv_str struct_type;
    uint8_t guid[16];
    int has_pguid;
    uint8_t pguid[16];
} gv_inner_tag;

struct gv_value {
    gv_kind k;
    int32_t i32; int64_t i64; float f; double d; int b; uint8_t byte;
    gv_str s, s2, s3;              /* STRING / ENUM: s.  SOFTOBJ: path, object name, sub path */
    const uint8_t *data; size_t len; /* BYTES / RAW */
    gv_node **nodes; size_t n_nodes; /* STRUCT */
    gv_str inner;                  /* ARRAY inner type */
    gv_inner_tag *itag;            /* ARRAY of StructProperty with elements */
    gv_value *elems; size_t n_elems; /* ARRAY / SET elements, MAP values */
    gv_value *keys;                /* MAP keys (n_elems of them) */
    int32_t keys_to_remove;        /* MAP / SET */
    int64_t off;                   /* absolute source offset of a scalar / bytes payload, -1 if none */
};

typedef enum { GT_NONE, GT_BOOL, GT_STRUCT, GT_ARRAY, GT_ENUM, GT_BYTE, GT_MAP, GT_SET } gv_tkind;

struct gv_node {
    gv_str name, type;
    gv_tkind tk;
    int tbool;                     /* GT_BOOL */
    int64_t tbool_off;             /* GT_BOOL: absolute offset of the value byte in the tag, -1 if none */
    gv_str t1, t2;                 /* struct type / array inner / enum type / byte enum / map key+value / set inner */
    uint8_t tguid[16];             /* GT_STRUCT */
    gv_value v;
    int has_pguid;
    uint8_t pguid[16];
};

typedef struct {
    const uint8_t *header; size_t header_len;
    gv_str class_name;
    gv_node **props; size_t n_props;
    const uint8_t *term; size_t term_len;
    const uint8_t *trailer; size_t trailer_len;
} gv_file;

/* Whole file (GVAS magic, 38-byte header + custom versions + class name). 0 ok. */
int gv_parse_file(rd_arena *a, const uint8_t *data, size_t len, gv_file *out, char *err, size_t err_sz);
/* Bare property list (roster ObjectBytes): nodes up to "None", then the rest as trailer.
 * base = absolute offset of data[0] in the outer file (for value offsets). */
int gv_parse_list(rd_arena *a, const uint8_t *data, size_t len, int64_t base,
                  gv_node ***nodes, size_t *n_nodes, const uint8_t **trailer, size_t *trailer_len);

int gv_write_file(const gv_file *f, gj_buf *out);
int gv_write_node(const gv_node *nd, gj_buf *out);
/* nodes + "None" + trailer (withCharacterNode). */
int gv_write_list(gv_node *const *nodes, size_t n, const uint8_t *trailer, size_t trailer_len, gj_buf *out);
int gv_write_fstring(gj_buf *out, const char *s);   /* gvasFString */
int gv_write_str(gj_buf *out, const gv_str *s);     /* raw if unchanged */

/* ---- tree helpers ---- */
gv_str gv_mkstr(rd_arena *a, const char *s);
gv_node *gv_new_node(rd_arena *a, const char *name, const char *type);
int gv_type_is(const gv_node *nd, const char *type);
int gv_name_is(const gv_node *nd, const char *name);
/* allNodesInTree preorder (node, then struct children / array + set struct elements / map values). */
int gv_all_nodes(rd_arena *a, gv_node *const *props, size_t n, rd_vec *out);
gv_node *gv_first_named(gv_node *const *props, size_t n, const char *name); /* direct children only */
int gv_append_node(rd_arena *a, gv_node ***arr, size_t *n, gv_node *nd);
int gv_remove_named(gv_node **arr, size_t *n, const char *name);  /* removes all with name */

/* Deep copy of a parsed file is done by re-parsing; no copy helpers are needed. */

#endif
