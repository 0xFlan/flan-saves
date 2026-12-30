/* Internal shared definitions for the GTA VI JSAV editor modules. */
#ifndef GARLIC_GTA6_INTERNAL_H
#define GARLIC_GTA6_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"
#include "gta6_keys.h"
#include "gta6_weapons.h"

/* Character looks (gta6_looks.c): a preset with its parts, per character. */
struct g6_look_restore;           /* the kept copy of the own look (gta6_looks.c) */
typedef struct {
    int set, own_skin, parts_given;
    unsigned parts;            /* bits 1 face, 2 hair, 3 body, 4 outfit */
    char preset[64];
    struct g6_look_restore *restore;
    /* body sliders (charlooks.py BODY SLIDERS): {"shape": {layer: kit | ""}} alone or with a look, {"resetShape": true} */
    int shape_n, reset;
    uint32_t shape_layer[40], shape_kit[40];   /* sorted by layer; a kit of 0 takes that control's kit out */
    long long size;                            /* a shape alone: the length of the file the own look's copy was kept from */
} g6_look_pick_t;
typedef struct g6_look_choice { g6_look_pick_t pick[2]; } g6_look_choice_t;

typedef struct {
    long long inv, idx, oldv, newv;
    char kind[16];
} g6_change_t;

typedef struct {
    char base[96];
    char qual[96];
    char owner[32];
    char value[48];
} g6_stat_change_t;

typedef struct {
    int has_cheats, cheats_all, story_flag;
    uint32_t *cheat_ids;
    size_t n_cheat_ids;
    int has_ammo, ammo_refill;
    g6_change_t *ammo;
    size_t n_ammo;
    int has_cons, cons_all;
    g6_change_t *cons;
    size_t n_cons;
    int has_stats;
    g6_stat_change_t *stats;
    size_t n_stats;
    int has_money;
    g6_change_t *money;
    size_t n_money;
    int has_max_stats;
    int has_world, world_has_time, world_hour, world_minute, world_second, world_days;
    int world_has_health;
    double world_health;
    int world_has_armour;
    int has_map;
    char map_leave[48];
    int has_missing_ammo;
    int missing_ammo[2][32];
    int has_looks;
    struct g6_look_choice looks;
    int has_guns;
    g6_guns_choice_t *guns;      /* guns.apply (gta6_weapons.c) */
    struct g6_world_extra *wx;   /* world: player, levels, growth (gta6_world_extra.h) */
    void *money2;                /* money.patch's changes: a g6_money_choice_t (gta6_money.h) */
    void *raw;                   /* savebrowse.py's edits: a g6_raw_t (gta6_raw.h) */
    void *completion;            /* the Completion parts: a g6_completion_choice_t (gta6_completion.h) */
    void *garage;                /* garage.py's choice: a g6_garage_choice_t (gta6_garage.h) */
    void *wd_remove, *wd_items, *wd_outfits;
    void *wd_shop, *nails;
    void *cons2;                 /* consumables.py's choice: a g6_cons2_t (gta6_wardrobe.h) */       /* removeItems (items.remove) and the nail salon (nails.py): gta6_wardrobe.h */   /* the Wardrobe (gta6_wardrobe.h): removeClothing, items + clothingAll, outfits */
} g6_edits_t;

uint32_t g6_joaat(const char *s);
/* Parse a JSON number token as a double; is_int is set when the token has no fraction/exponent. */
int g6_tok_num(const uint8_t *t, gj_span v, double *dv, int *is_int, long long *iv);
int g6_parse_u32_ref(const char *s, uint32_t *out);
void g6_hexkey(char *buf, size_t sz, uint32_t hash);
/* Payload span inside a CodeSaveBlocks section: {"$0x7a47cb05":{"$0x<hash>":payload}}. */
int g6_payload_span(const uint8_t *t, size_t n, uint32_t sec_hash, gj_span *payload);
int g6_section(gjsav_t *j, uint32_t hash, const uint8_t **text, size_t *len,
               size_t *idx, char *err, size_t err_sz);

/* Cheats (gta6_cheats.c). */
int g6_cheats_apply(gjsav_t *j, int all, const uint32_t *ids, size_t n_ids,
                    int story_flag, gj_buf *log, char *err, size_t err_sz);
int g6_cheats_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* Stats (gta6_stats.c). */
int g6_stats_apply(gjsav_t *j, const g6_stat_change_t *changes, size_t n,
                   gj_buf *log, char *err, size_t err_sz);
/* SaveGarage "Max all stats": raise every editable featured stat below its limit to the limit. */
int g6_stats_max(gjsav_t *j, gj_buf *log, char *err, size_t err_sz);
int g6_stats_named(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
int g6_stat_get(const gjsav_t *j, const char *base, const char *qual,
                const char *owner, gj_buf *out, char *err, size_t err_sz);
/* Money mirror update after an inventory change. kind: 0 cash, 1 bank, 2 savings, 3 stash. */
int g6_stats_money_update(gjsav_t *j, int kind, int inv, long long old_value,
                          long long new_value, long long old_spend, int *moved,
                          char *err, size_t err_sz);

/* Inventory features (gta6_inventory.c). */
int g6_ammo_apply(gjsav_t *j, int refill, const g6_change_t *changes, size_t n,
                  gj_buf *log, char *err, size_t err_sz);
int g6_cons_apply(gjsav_t *j, int all, const g6_change_t *changes, size_t n,
                  gj_buf *log, char *err, size_t err_sz);
int g6_money_apply(gjsav_t *j, const g6_change_t *changes, size_t n,
                   gj_buf *log, char *err, size_t err_sz);
int g6_ammo_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
int g6_cons_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
int g6_money_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* World edits: time of day, health, armour (gta6_world.c). */
int g6_world_apply(gjsav_t *j, const g6_edits_t *e, gj_buf *log, char *err, size_t err_sz);
int g6_world_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* Map reveal (gta6_map.c). */
int g6_map_apply(gjsav_t *j, const char *leave_key, gj_buf *log, char *err, size_t err_sz);
int g6_map_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* Missing ammo rows (gta6_rows.c, port of Save Garage ammo.py + items.py row engine). */
int g6_missing_ammo_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
int g6_missing_ammo_apply(gjsav_t *j, const int choices[2][32], gj_buf *log, char *err, size_t err_sz);
int g6_looks_parse(const uint8_t *t, size_t n, gj_span obj, g6_look_choice_t *out, char *err, size_t err_sz);
void g6_looks_free(g6_look_choice_t *c);
int g6_looks_apply(gjsav_t *j, const g6_look_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_looks_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* The barber hairstyle row (gta6_rows.c, barber.py style_row/cut_style). */
typedef struct {
    int ok, several;
    size_t pos, at, n, items;
    char row[16][32];
    int ncols;
    char entry[32];
    uint32_t item;
    char guid[24];
    uint32_t items_list[16];
    int n_items_list;
} g6_style_copy_t;
int g6_style_cut(const uint8_t *t, size_t n, int who, const uint32_t *keep, size_t nkeep,
                 uint8_t **out, size_t *out_len, g6_style_copy_t *copy, char *why, size_t why_sz);
int g6_style_put(const uint8_t *t, size_t n, int who, const g6_style_copy_t *copy, uint8_t **out, size_t *out_len,
                 char *err, size_t err_sz);
int g6_style_row(const uint8_t *t, size_t n, int who, g6_style_copy_t *copy, char *why, size_t why_sz);
int g6_missing_ammo_parse(const uint8_t *t, size_t n, gj_span obj, int choices[2][32], char *err, size_t err_sz);
/* Bool stats for owner story000 with one base and many qualifiers, in one pass:
 * vals[i] = 1/0, or -1 when the save has no such row. */
int g6_stats_story_bools(const gjsav_t *j, uint32_t base, const uint32_t *quals, int n, int *vals,
                         char *err, size_t err_sz);

/* Dispatcher (gta6_fields.c). */
int g6_apply_edits(gjsav_t *j, const g6_edits_t *e, gj_buf *log, char *err, size_t err_sz);
int g6_fields_inspect_json(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

#endif
