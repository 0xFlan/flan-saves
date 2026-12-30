/* Garage (port of Save Garage garage.py and its modules): internal definitions shared by the gta6_garage*.c files.
 * Save Garage - Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its
 * NOTICE; see GTA6-NOTICE.txt. */
#ifndef GARLIC_GTA6_GARAGE_INT_H
#define GARLIC_GTA6_GARAGE_INT_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_internal.h"
#include "gta6_garage.h"

#define GG_M32 0xffffffffu
#define GG_SEC_INV 0xd3f59a5eu
#define GG_SEC_VEH 0x7e56d644u
#define GG_SEC_TRACK 0x39f9d084u
#define GG_SEC_LEDGER 0x6296c122u
#define GG_SEC_STATS 0x0635cbd9u
#define GG_SEC_COMPENDIUM 0xdbf71c51u
#define GG_SEC_CHALLENGES 0x3000010du

/* vehicle-list columns after the six main ones (garage.py VEH_COLUMNS) */
enum { VC_IMPOUND, VC_PARK, VC_SERIAL, VC_B3, VC_A5, VC_KEY, VC_BITS, VC_OWNER, VC_PROP, VC_REPAIR, VC_PRESET, VC_X95,
       VC_RADIO, VC_N };

/* ---- generated tables (gta6_garage_data.inc) ---- */
typedef struct {
    uint32_t hash, item;
    const char *name, *label, *cls, *edition;
    int tag, trunk;
    unsigned flags;
    int src;                      /* the plain build's source: 0 none, 1 native, 2 gamedata, 3 other */
    int b_plain, b_police, b_armed, c_plain, c_police;
    uint32_t pspec, ckey, cq;
    int ccap;
    uint32_t tracker_slot;
    int corder;                   /* vehicles_compendium.ORDER index, -1 when not offered there */
} g6g_model_t;
enum { MF_SPECIAL = 1, MF_HELD = 2, MF_CALLABLE = 4, MF_CALLABLE_EXP = 8, MF_SLOT_CAR = 16, MF_EDITION_EXP = 32,
       MF_POLICE_PARTS = 64, MF_PSPEC_PS5 = 128, MF_D_UPGRADES = 256, MF_CYCLE = 512, MF_PAGE = 1024,
       MF_NOT_OFFERED = 2048, MF_CRASH = 4096, MF_CRASH_SPEC = 8192, MF_CRASH_CALL = 16384, MF_AIRCRAFT = 32768 };
enum { TAG_SEEN, TAG_UNSEEN, TAG_EDITION };
typedef struct {
    uint32_t model;
    const char *name, *edition;
    uint32_t slot, serial, garage, kit, kit_slot, registration;
    int trunk, bits;
    uint32_t preset;
    int build;
} g6g_edition_t;
typedef struct { uint32_t key, model; int build, child, exp, sig; const char *label; } g6g_variant_t;
typedef struct { uint32_t model, preset; int build, called; const char *name; } g6g_standout_t;
typedef struct { uint32_t cont, cslot; int coff; uint32_t gitem; int goff; } g6g_cont_t;
typedef struct {
    uint32_t id;
    int kind;
    uint32_t storage;
    int n_cont;
    g6g_cont_t cont[4];
    int state, counted, sold, story;
    const char *label, *unown;
} g6g_property_t;
enum { PK_GARAGE, PK_SAFEHOUSE, PK_STORY, PK_IMPOUND, PK_UNAVAILABLE, PK_EDITION, PK_PROPERTY };

extern const g6g_model_t *gg_models;
extern const g6g_edition_t *gg_editions;
extern const g6g_variant_t *gg_variants;
extern const g6g_standout_t *gg_standouts;
extern const g6g_property_t *gg_properties;
extern int gg_n_models, gg_n_editions, gg_n_variants, gg_n_standouts, gg_n_properties;

const g6g_model_t *gg_model(uint32_t hash);
const g6g_model_t *gg_model_by_item(uint32_t item);       /* the first model with that ItemId */
int gg_model_index(uint32_t hash);
const g6g_edition_t *gg_edition(uint32_t model);
const g6g_variant_t *gg_variant(uint32_t key);
const g6g_property_t *gg_property(uint32_t id);
const g6g_standout_t *gg_standout(uint32_t model, uint32_t preset);
int gg_plate_text_word(uint32_t w);
int gg_police_marker_all(const uint32_t *words, size_t n);
size_t gg_lines(const uint32_t **quals, const int **weights);
void gg_line(size_t i, uint32_t *qual, int *weight);
size_t gg_n_lines(void);

/* builds and child-row lists from the blob */
typedef struct {
    int kind;                     /* 0 stock (words), 1 donor (raw record bytes) */
    uint32_t model, spec, preset, flags;
    size_t n;                     /* words (stock) or bytes (donor) */
    uint32_t crc;
    int children;                 /* child list index or -1 */
    const uint32_t *words;        /* stock */
    const uint8_t *bytes;         /* donor */
} gg_build_t;
typedef struct { uint32_t item, slot; int eq; } gg_child_t;
int gg_build(int idx, gg_build_t *out);
int gg_list(int idx, const gg_child_t **rows, size_t *n);
int gg_data_ready(char *err, size_t err_sz);

/* ---- the inventory view (garage._view) ---- */
typedef struct {
    int list;
    size_t pos;
    long long guid, parent, parent_guid;
    uint32_t item, slot;
    long long qty;
    int eq;
    long long cols[VC_N];
} gg_row_t;

typedef struct {
    gj_span span;
    int ncols;
    char keys[24][16];
    gj_span val[24];
    gj_span data[24];             /* $data span of a typed column (s == e == 0 when the typed array has none) */
    int is_bool[24];
    size_t n;
} gg_list_t;

typedef struct { size_t row; int garage; int n_garages; } gg_cont_t;
typedef struct {
    uint32_t pid;
    size_t row;
    int n_cont;
    gg_cont_t cont[8];
    int shape_ok;
} gg_owned_t;

typedef struct {
    const uint8_t *t;
    size_t n;
    gj_span payload, invs, inv0;
    int n_invs;
    gg_list_t lists[5];
    long long *items; size_t n_items; gj_span items_val, items_data;
    long long *parents; size_t n_parents; gj_span parents_val, parents_data;
    gg_row_t *rows; size_t n_rows;
    size_t *by_guid;              /* row indices sorted by GUID */
    size_t *kids;                 /* row indices sorted by (parent GUID, row order) */
    size_t storage, impound, exclusive;
    gg_owned_t *owned; size_t n_owned;
    size_t *veh; size_t n_veh;
    uint32_t own_hi;
    /* every inventory (garage._context): GUIDs and ParentGuids, vehicle serials and keys */
    uint64_t *guids_all; size_t n_guids_all;
    uint32_t *serials_all; size_t n_serials_all;
    uint32_t *keys_all; size_t n_keys_all;   /* every SaveKey value of every inventory (with repeats, nonzero too) */
} gg_view_t;

int gg_view(const uint8_t *t, size_t n, gg_view_t *v, char *err, size_t err_sz);
void gg_view_free(gg_view_t *v);
long gg_find_guid(const gg_view_t *v, long long guid);          /* row index or -1 */
/* kids of a GUID: *first..*first+*count in v->kids */
void gg_kids(const gg_view_t *v, long long guid, size_t *first, size_t *count);
const gg_owned_t *gg_owned(const gg_view_t *v, uint32_t pid);

/* ---- vehicle records (section 7e56d644) ---- */
typedef struct {
    gj_span el;                   /* the record object */
    int ok_shape;                 /* {id, version 1, crc, bytes} as the game writes it (_record_raw's shape checks) */
    long long id, ver, crc;
    int has_id;
    int crc_signed;
    gj_span crc_tok, bytes_obj, bytes_data;
    uint8_t *raw; size_t raw_n;   /* the bytes when _record_raw accepts the record (right CRC), else NULL */
    uint8_t *data; size_t data_n; /* the bytes as listed (any CRC), for the read-back of an edit */
    int data_ok;
} gg_rec_t;
typedef struct {
    const uint8_t *t;
    size_t n;
    gj_span payload, list;
    gg_rec_t *r;
    size_t count;
    int all_dicts_with_id;        /* every record a dict with an int id (else _context's garage_layout) */
} gg_recs_t;
int gg_recs(const uint8_t *t, size_t n, gg_recs_t *rs, char *err, size_t err_sz);
void gg_recs_free(gg_recs_t *rs);
/* record indices with that id (rec_by_id lists) */
size_t gg_recs_by_id(const gg_recs_t *rs, uint32_t id, size_t *idx, size_t max);
long gg_recs_last_by_id(const gg_recs_t *rs, uint32_t id);

/* record bytes helpers (garage.py record_* and the record builders) */
uint32_t gg_crc32(const uint8_t *p, size_t n);
typedef struct { uint32_t tag; size_t off, len; uint32_t flag; } gg_tlv_t;
int gg_record_tlvs(const uint8_t *raw, size_t n, gg_tlv_t *tl, int max);       /* count or -1 */
/* form 0 garage, 1 street; -1 none */
int gg_record_plate(const uint8_t *raw, size_t n, size_t *off);
int gg_record_words(const uint8_t *raw, size_t n, const uint8_t **wp, size_t *wc);
uint32_t gg_rd32(const uint8_t *p);
void gg_wr32(uint8_t *p, uint32_t v);
int gg_record_set_words(const uint8_t *raw, size_t n, const uint32_t *words, size_t wc, uint8_t **out, size_t *out_n);
int gg_record_drop_words(const uint8_t *raw, size_t n, int (*drop)(uint32_t), uint8_t **out, size_t *out_n);
int gg_record_add_words(const uint8_t *raw, size_t n, const uint32_t *add, size_t na, uint8_t **out, size_t *out_n);
int gg_record_model(const uint8_t *raw, size_t n, uint32_t *model);
int gg_plate_text(const uint8_t b8[8], char out[12]);          /* 1 a plate, 0 none (placeholder, not a plate) */
const char *gg_plate_state(const uint8_t b8[8]);               /* "set", "placeholder" or NULL */
int gg_plate_bytes(const char *text, int blank, uint8_t out[8], char *err, size_t err_sz);
extern const uint8_t GG_DONOR_BYTES[8];
/* a build as written: (bytes, crc) */
int gg_build_record(const gg_build_t *b, uint32_t spec_override, const uint8_t *plate, uint32_t footer, uint32_t key,
                    int number, uint8_t **out, size_t *out_n, uint32_t *crc, char *err, size_t err_sz);

/* ---- small helpers ---- */
int gg_fail(char *err, size_t err_sz, const char *code);
int gg_failf(char *err, size_t err_sz, const char *fmt, ...);
uint32_t gg_joaatf(const char *fmt, ...);
int gg_key_is(const uint8_t *t, gj_span k, const char *lit);
int gg_member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val);
int gg_ints(const uint8_t *t, size_t n, gj_span data, long long **out, size_t *count);
void gg_hex(char out[9], uint32_t v);

/* ---- stats (fl.Stats + savedit._apply_stats, for story000 rows) ---- */
typedef struct gg_stats gg_stats_t;
gg_stats_t *gg_stats_open(const uint8_t *t, size_t n, char *err, size_t err_sz);
void gg_stats_close(gg_stats_t *s);
/* type: 0 none, 1 int, 2 float, 3 bool. value of the row (pending change included) */
int gg_stats_get(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, double *dv, long long *iv, int *type);
int gg_stats_set_int(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, long long v);
int gg_stats_set_float(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, double v);
int gg_stats_set_bool(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner, int v);
int gg_stats_row_type(gg_stats_t *s, uint32_t base, uint32_t qual, uint32_t owner);  /* 0 missing */
/* writes the pending changes: 1 changed (out allocated), 0 nothing to write, -1 error */
int gg_stats_write(gg_stats_t *s, uint8_t **out, size_t *out_n, char *err, size_t err_sz);

/* ---- the mod shop (gta6_garage_mods.c; garagemods.py, garagepaint.py, garage._check_mods; EXPERIMENTAL) ---- */
typedef struct {
    int slot;                     /* index into the editor's slots */
    int nullable, union_sorted;   /* a configuration of the model has no word there; the options are the sorted union with lists */
    const uint32_t *own; uint32_t n_own;
    const uint32_t *refs; uint32_t n_refs;
    const uint32_t *stock; uint32_t n_stock;
} gm_slot_t;
typedef struct { uint32_t hash, n_slots; gm_slot_t *slots; } gm_model_t;
typedef struct {
    uint32_t item, word, parts[3];
    const char *name, *film, *flake_size;
    int has_name, flakes, shift, shop;
    uint32_t n_seen; const uint32_t *seen;
} gm_finish_t;

int gm_load(char *err, size_t err_sz);
int gm_n_slots(void);
const char *gm_slot_name(int i);
const char *gm_slot_label(int i);
unsigned gm_slot_flags(int i);                      /* 1 new, 2 no 3D part, 4 a slot parts from other cars may fill */
int gm_slot_index(const char *name);                /* -1 unknown */
const gm_model_t *gm_model(uint32_t hash);
const gm_slot_t *gm_model_slot(const gm_model_t *m, int slot);
int gm_has_option(const gm_slot_t *s, uint32_t w);
uint32_t *gm_options(const gm_slot_t *s, size_t *n);   /* words() of the options, malloc'd, in Python's order */
int gm_item(uint32_t word, uint32_t *item);         /* the mod-shop item of a part (1 when it has one) */
int gm_loose_slot(uint32_t word);                   /* LOOSE_SLOT, -1 none */
int gm_swap_slot(uint32_t word);                    /* garage._swap_slot_of, -1 none */
const char *gm_name(uint32_t word);
const char *gm_group(uint32_t word);
int gm_livery(uint32_t model, uint32_t word, const char **name);
const uint32_t *gm_liveries(uint32_t model, size_t *n, const char ***names);
int gm_is_tracker_word(uint32_t w);
int gm_is_tracker_item(uint32_t i);
int gm_is_omitted(uint32_t w);
int gm_boost_crash(uint32_t model);
int gm_is_in_swap_never(uint32_t w);
uint32_t gm_swap_donor(uint32_t w);
const char *gm_str(uint32_t idx);
const char *gm_plate_name(uint32_t word);
uint32_t gm_rear_tint_none(void);
int gm_n_finishes(void);
const gm_finish_t *gm_finish_at(int i);             /* sorted by item */
const gm_finish_t *gm_finish(uint32_t item);
const gm_finish_t *gm_finish_of_part(uint32_t part);   /* PART_ITEM */
int gm_n_offer(void);
uint32_t gm_offer_at(int i);
/* garage._slot_words: the record's words that belong to a slot of the model */
size_t gm_slot_words(const gm_model_t *m, const gm_slot_t *s, const uint32_t *w, size_t n, uint32_t *out);
/* garage._check_mods: {slot: (word or none, item or 0)}; returns 0 or a refusal code in *code */
typedef struct { int slot, has_word; uint32_t word, item; } gm_want_t;
int gm_check(uint32_t model, const int *slots, const uint32_t *words, const int *has_word, size_t n, int force,
             gm_want_t *out, const char **code);

#endif
