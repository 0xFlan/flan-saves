/* Garage for GTA VI story saves: vehicles, properties, plates, upgrades, trunks, tracker and the car editor.
 * Port of Save Garage garage.py and its modules (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3
 * with the additional terms in its NOTICE; see GTA6-NOTICE.txt).
 *
 * Edit key "garage": the same request garage.apply takes. Inspect key
 * "garage": the save-dependent half of garage.read() (vehicles, spots, properties); the catalogue is generated
 * (backend/tools/out/garage_catalog.json). */
#ifndef GARLIC_GTA6_GARAGE_H
#define GARLIC_GTA6_GARAGE_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"

enum { G6G_REC_AUTO, G6G_REC_DONOR, G6G_REC_NONE };

typedef struct {
    int set;                      /* 1 when the request named a spot */
    uint32_t pid;
    int ambient;
    int k;                        /* -1: any spot of that garage */
} g6_garage_spot_t;

typedef struct {
    uint32_t model;
    int edition, record;
    g6_garage_spot_t spot;
    int spot_auto;
    int has_plate;
    uint8_t plate[8];
    int police, has_variant;
    uint32_t variant;
    int has_standout;
    uint32_t standout;
    uint32_t owner;               /* OWNERS: 0, player_jason or player_lucia */
    int has_slot_model;
    uint32_t slot_model;
    int armed, police_spec;
    /* internal (planning): from a replace */
    int from_replace;
} g6_garage_add_t;

enum { G6G_T_KEY, G6G_T_SPOT, G6G_T_GUID };
typedef struct {
    int kind;
    uint32_t key;
    g6_garage_spot_t spot;
    uint64_t guid;
    char tid[32];
} g6_garage_target_t;

typedef struct {
    g6_garage_target_t target;
    uint32_t model;
    int record;
    int has_plate;
    uint8_t plate[8];
    int police, has_variant;
    uint32_t variant;
    int has_standout;
    uint32_t standout;
    int police_spec;
} g6_garage_replace_t;

typedef struct { uint32_t key; char from[24]; uint8_t to_bytes[8]; char to[12]; } g6_garage_plate_t;
typedef struct { uint32_t key; int add[3]; int n_add; } g6_garage_upgrade_t;   /* 0 turbo, 1 transmission, 2 nitrous */
typedef struct { int is_guid; uint32_t key; uint64_t guid; uint32_t owner; } g6_garage_owner_t;

/* the car editor (garage.py MODS / PAINT FINISH; experimental): {"key", "set": {slot: part | null}} and {"key", "finish"} */
#define G6G_MOD_MAX 80
typedef struct {
    uint32_t key;
    int n;
    int slot[G6G_MOD_MAX];        /* index into the editor's slots (gm_slot_name) */
    uint32_t word[G6G_MOD_MAX];
    int has_word[G6G_MOD_MAX];    /* 0: the stock (null) */
    uint32_t finish;              /* a finish: its item */
} g6_garage_mod_t;

typedef struct {
    g6_garage_add_t *add; size_t n_add;
    uint32_t *give; size_t n_give;
    int ledger;
    uint32_t *unown; size_t n_unown;
    int experimental;
    int autosave;                 /* -1 not given */
    g6_garage_plate_t *plates; size_t n_plates;
    g6_garage_upgrade_t *upgrades; size_t n_upgrades;
    g6_garage_target_t *remove; size_t n_remove;
    g6_garage_replace_t *replace; size_t n_replace;
    int untag_all;
    uint32_t *untag; size_t n_untag;
    uint32_t *untrack; size_t n_untrack;
    int tracker;
    g6_garage_owner_t *owners; size_t n_owners;
    int renumber_all;
    uint32_t *renumber; size_t n_renumber;
    g6_garage_mod_t *mods; size_t n_mods;
    g6_garage_mod_t *finishes; size_t n_finishes;
} g6_garage_choice_t;

int g6_garage_parse(const uint8_t *t, size_t n, gj_span obj, g6_garage_choice_t *out, char *err, size_t err_sz);
void g6_garage_free(g6_garage_choice_t *c);
int g6_garage_apply(gjsav_t *j, const g6_garage_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_garage_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

#endif
