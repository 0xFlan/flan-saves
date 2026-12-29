/* The universal editor's save tree: every format a save file can be read as (Unreal GVAS, JSON, INI / key=value,
 * XML and plist, ...) becomes the same tree of named values with the bytes each one occupies, so naming, grouping,
 * browsing, writing and checking are written once (universal.c).
 *
 * A node's id is a hash of its path (keys and indexes from the file's root), so the same value has the same id every
 * time the file is read, whatever else changes. Values are written where they are: binary numbers in place at their
 * width, text tokens replaced in the style they were written. */
#ifndef GARLIC_UV_TREE_H
#define GARLIC_UV_TREE_H

#include <stddef.h>
#include <stdint.h>

#include "rd_common.h"

typedef enum { UN_OBJ, UN_ARR, UN_INT, UN_FLOAT, UN_BOOL, UN_STR, UN_NULL, UN_OPAQUE } un_kind;
/* how a value is stored */
typedef enum {
    UE_NONE,      /* not writable */
    UE_LE,        /* little-endian binary at off, width bytes (ints signed/unsigned, floats 4/8) */
    UE_BOOLBYTE,  /* one byte, 0 or 1 */
    UE_BITFLAG,   /* a bit (mask) of the byte at off */
    UE_TEXT,      /* a text token [off, end) */
    UE_JSTR,      /* a JSON string token [off, end) including the quotes */
    UE_FSTR,      /* an Unreal FString [off, end) (length prefix + text): a new length changes every size around it */
    UE_SOFT,      /* an Unreal soft object path [off, end) with an empty sub path: width 2 (UE4: path, sub path) or 3
                   * (UE5: package, asset, sub path) strings; decimals = the sub path's bytes, kept as they are */
    UE_MPACK,     /* a MessagePack value [off, end), written again in its own type family at any length (maps and
                   * arrays count elements, not bytes, so nothing around it changes) */
    UE_NRSTR,     /* a .NET BinaryFormatter string [off, end): 7-bit length prefix and UTF-8, written at any length */
    UE_BE,        /* big-endian binary at off, width bytes (ints, floats 4/8): binary plists */
    UE_PAD4,      /* a Godot string [off, end): u32 length + UTF-8 + zeros to 4 bytes, written at any length (store_var frames: size_at) */
    UE_REBUILD,   /* a protobuf varint / string or a GameMaker ds real / string: the file is written again from its tree (uv_rebuild) */
    UE_SQL        /* a SQLite cell: its column is the key, its row (parent) holds the rowid in inum, the table is the
                   * row's parent's key (uv_sql.c writes it) */
} un_enc;

typedef struct unode unode;
struct unode {
    const char *key;        /* member / property / element name; NULL for an array element */
    const char *type;       /* format detail (property type, struct type, xml tag), may be NULL */
    unode *parent;
    unode **kids;
    uint32_t nkids, kcap;
    int32_t index;          /* array element index, -1 otherwise */
    uint32_t hash;          /* the path's hash: the id */
    uint8_t kind, enc, width, is_signed, bit;
    uint8_t decimals, expf, quoted;   /* text style: decimals written, exponent form, a quoted text value */
    uint8_t bool_style;     /* text booleans: 0 true/false, 1 True/False, 2 TRUE/FALSE, 3 1/0, 4 yes/no, 5 on/off */
    uint8_t readonly;       /* known but not safe to write (an Unreal string, a key) */
    size_t off, end;        /* the value's bytes in the file's content */
    int64_t size_at;        /* Unreal: where this property's size (int32) is, -1 none */
    int64_t size2_at;       /* Unreal: a second size that holds it (an array of structs' element tag), -1 none */
    int64_t count_at;       /* Unreal: a byte array's count, when the bytes hold an object, -1 none */
    double num;             /* numbers and booleans */
    long long inum;
    unsigned long long unum; /* unsigned 64-bit values */
    const char *str;        /* strings (decoded), opaque: what it is */
};

typedef struct {
    rd_arena *a;
    unode *root;
    size_t count, limit;    /* nodes made, the most allowed (a huge save stops being read, not the console) */
    int truncated;
    const char *engine;     /* "Unreal Engine 4.27", ... (may be NULL) */
    const char *detail;     /* the save's class or kind ("/Script/Game.MySave"), may be NULL */
} utree;

unode *un_new(utree *t, unode *parent, const char *key, int32_t index, un_kind kind);
void un_hash_all(unode *root, uint32_t seed);     /* ids for the whole tree */
uint32_t un_hash_step(uint32_t h, const char *key, int32_t index);

/* the readers: 0 ok (t->root set), -1 not this format */
int uv_read_gvas(utree *t, const uint8_t *d, size_t n);
int uv_read_json(utree *t, const uint8_t *d, size_t n);
int uv_read_kv(utree *t, const uint8_t *d, size_t n);
int uv_read_xml(utree *t, const uint8_t *d, size_t n);
int uv_read_msgpack(utree *t, const uint8_t *d, size_t n);   /* uv_bin.c */
int uv_read_nrbf(utree *t, const uint8_t *d, size_t n);
int uv_looks_msgpack(const uint8_t *d, size_t n);
int uv_read_bplist(utree *t, const uint8_t *d, size_t n);
/* the new bytes of a MessagePack / BinaryFormatter value (UE_MPACK, UE_NRSTR): 0 ok */
int uv_bin_encode(gj_buf *o, const unode *n, int is_bool, double nv, int nb, const char *ns);
int uv_read_godotvar(utree *t, const uint8_t *d, size_t n);   /* uv_godot.c: var_to_bytes / store_var, Godot 3 and 4 */
int uv_read_gmds(utree *t, const uint8_t *d, size_t n);       /* uv_gm.c: ds_map_write / ds_list_write bytes */
int uv_read_pb(utree *t, const uint8_t *d, size_t n);         /* uv_pb.c: protobuf wire format, schema-less (strict) */
/* GameMaker: a hex text that decodes to a ds_map / ds_list (malloc'ed bytes, *upper: written A-F); 0 ok */
int uv_gm_unhex(const uint8_t *s, size_t n, uint8_t **bin, size_t *bn, int *upper);
int uv_gm_hex(gj_buf *o, const uint8_t *bin, size_t n, int upper);
void uv_gm_nest(utree *t, unode *n, int depth);               /* hex values of a text tree become trees of their own (type "gmhex") */
/* an edit of a UE_REBUILD value: the number, or the text (str) */
typedef struct { unode *n; double num; const char *str; } uv_redit;
/* the file's bytes written again with the edits (each tree's own format); the tree's offsets refer to src; 0 ok */
int uv_pb_rebuild(unode *root, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *out);
int uv_gm_rebuild(unode *root, const uint8_t *src, size_t len, const uv_redit *e, size_t ne, gj_buf *out);
/* text checks used by detection */
int uv_looks_json(const uint8_t *d, size_t n);
int uv_looks_xml(const uint8_t *d, size_t n);
int uv_kv_count(const uint8_t *d, size_t n);

#endif
