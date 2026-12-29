/* Wardrobe for GTA VI story saves (Flan Saves): catalogue adds, unlock all clothing, remove clothes, saved outfits,
 * the outfit editor and equip/unequip by hash.
 *
 * Port of Save Garage items.py (the Wardrobe's own adds), weaponunlocks.py (after_edit), removeclothes.py, outfits.py,
 * outfiteditor.py and equip.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional
 * terms in its NOTICE; see GTA6-NOTICE.txt).
 *
 * Every apply verifies by reading back, as Save Garage does, and errors use Save Garage's codes ("code" or
 * "code: detail"). Every *_parse reads Save Garage's own request shape from the edit JSON (the value of the key). */
#ifndef GARLIC_GTA6_WARDROBE_H
#define GARLIC_GTA6_WARDROBE_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"

/* The most Items entries each inventory held when the whole edit began (money.edit_start: an edit may leave an
 * inventory with as many as it had then). The dispatcher sets it once per request before any wardrobe apply;
 * {0, 0} (the default) means no floor. */
void g6_wardrobe_edit_start(size_t lucia, size_t jason);

/* ---- 'items' (the Wardrobe's catalogue adds, items.apply(..., worn_guard=True)) ----
 * {"add": [{"owner": "lucia"|"jason", "item": "<8 hex>"}]}. Gear (weapons, kits, parts, camos, finishes) is the guns
 * module's: an entry of a gear kind is refused here with "not_ported".
 * Also 'clothingAll' (Flan Saves' "Unlock all clothing", items.clothing_choice):
 * {"who": "lucia"|"jason"|"both", "story": bool, "watches": bool}, parsed into the same choice. */
typedef struct { int who; uint32_t item; } g6_wd_add_t;
typedef struct {
    g6_wd_add_t *add;
    size_t n, cap;
    int worn_guard;      /* 1 for the Wardrobe's own adds (savedit), 0 for the adds outfits/equip make */
} g6_wd_items_t;
int g6_wd_items_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_items_t *out, char *err, size_t err_sz);
int g6_wd_clothing_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_items_t *out, char *err, size_t err_sz);
/* items.clothing_choice(who, story, watches): who 0 Lucia, 1 Jason, -1 both. Appends to out. */
int g6_wd_clothing_choice(g6_wd_items_t *out, int who, int story, int watches);
void g6_wd_items_free(g6_wd_items_t *c);
int g6_wd_items_apply(gjsav_t *j, const g6_wd_items_t *c, gj_buf *log, char *err, size_t err_sz);

/* ---- 'removeClothing' (removeclothes.apply) ----
 * {"remove": [{"owner", "item"}], "all": ["lucia", "jason"], "wornFix": ["lucia", "jason"]} */
typedef struct {
    g6_wd_add_t *remove;
    size_t n;
    int all[2], worn_fix[2];
} g6_wd_remove_t;
int g6_wd_remove_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_remove_t *out, char *err, size_t err_sz);
void g6_wd_remove_free(g6_wd_remove_t *c);
int g6_wd_remove_apply(gjsav_t *j, const g6_wd_remove_t *c, gj_buf *log, char *err, size_t err_sz);

/* ---- 'outfits' (outfits.apply, the Saved outfits) ----
 * per character: [ids] | "all" | {"add": [ids] | "all", "clear": [slot hex], "place": {id: slot hex}} */
typedef struct {
    int given;
    int *add;            /* outfit indices (outfitdata order) */
    size_t n_add;
    uint32_t clear[11];
    size_t n_clear;
    int place_id[11];
    uint32_t place_slot[11];
    size_t n_place;
} g6_wd_outfit_pick_t;
typedef struct { g6_wd_outfit_pick_t who[2]; } g6_wd_outfits_t;
int g6_wd_outfits_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_outfits_t *out, char *err, size_t err_sz);
void g6_wd_outfits_free(g6_wd_outfits_t *c);
int g6_wd_outfits_apply(gjsav_t *j, const g6_wd_outfits_t *c, gj_buf *log, char *err, size_t err_sz);

/* ---- 'outfitEditor' (outfiteditor.apply) ----
 * {"lucia": {"slots": {"<slot hex>": {"kits": [[garment, state]], "label": hex, "flag": n, "allowUnwritten": bool}
 *                                    | null}, "acknowledgeUnverified": bool, "allowUntested": bool}, "jason": ...} */
typedef struct {
    uint32_t slot;
    uint32_t (*kits)[2];
    size_t n_kits;
    uint32_t label;
    int flag, allow;
} g6_wd_slot_target_t;
typedef struct {
    int given, ack, untested;
    g6_wd_slot_target_t slots[11];
    size_t n_slots;
} g6_wd_editor_who_t;
typedef struct { g6_wd_editor_who_t who[2]; } g6_wd_editor_t;
int g6_wd_editor_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_editor_t *out, char *err, size_t err_sz);
void g6_wd_editor_free(g6_wd_editor_t *c);
int g6_wd_editor_apply(gjsav_t *j, const g6_wd_editor_t *c, gj_buf *log, char *err, size_t err_sz);
/* savedit: an outfit editor slot can't also be cleared or replaced by 'outfits' in the same edit (outfit_slot_twice) */
int g6_wd_outfit_slot_twice(const g6_wd_outfits_t *o, const g6_wd_editor_t *e);

/* ---- 'equip' (equip.apply) ----
 * {"lucia": {"equip": [hash], "unequip": [hash], "addIfMissing": bool, "acknowledgeUnverified": bool,
 *            "takeOffKept": bool}, "jason": ...}
 * evidence: the PlayerAppearance section text as it was before the outfit parts of the same edit (savedit's looks0),
 * or NULL for the save as it is now. */
typedef struct {
    int given, add, ack, kept;
    uint32_t equip[8], unequip[8];
    size_t n_equip, n_unequip;
} g6_wd_equip_who_t;
typedef struct { g6_wd_equip_who_t who[2]; } g6_wd_equip_t;
int g6_wd_equip_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_equip_t *out, char *err, size_t err_sz);
int g6_wd_equip_apply(gjsav_t *j, const g6_wd_equip_t *c, const uint8_t *evidence, size_t evidence_len,
                      gj_buf *log, char *err, size_t err_sz);
/* A copy of the PlayerAppearance text (for equip's evidence); free() it. NULL when the section is missing. */
uint8_t *g6_wd_looks_copy(const gjsav_t *j, size_t *len);

/* ---- inspect: what the Wardrobe page reads (JSON, see the integration doc) ---- */
/* a sorted set of u32 (the port's sets) */
typedef struct { uint32_t *v; size_t n, cap; int sorted; } g6_u32set_t;
/* items.remove ('removeItems'): {"remove":[{"owner","item"}]}, the shop cosmetics (hair, make-up, nails, grillz) */
typedef struct { g6_u32set_t targets[2]; } g6_wd_shop_t;
int g6_wd_shop_remove_parse(const uint8_t *t, size_t n, gj_span obj, g6_wd_shop_t *out, char *err, size_t err_sz);
void g6_wd_shop_free(g6_wd_shop_t *c);
int g6_wd_shop_remove_apply(gjsav_t *j, g6_wd_shop_t *c, gj_buf *log, char *err, size_t err_sz);
/* nails.py: {"lucia": {"manicure": id | "none", "pedicure": id | "none"}, "jason": {...}}; pick 1 none, 2 keep */
typedef struct { int pick[2][2]; uint32_t keep[2][2]; } g6_nails_t;
int g6_nails_parse(const uint8_t *t, size_t n, gj_span obj, g6_nails_t *out, char *err, size_t err_sz);
int g6_nails_apply(gjsav_t *j, const g6_nails_t *c, gj_buf *log, char *err, size_t err_sz);
/* consumables.py: {"lucia": "all" | [ids] | {id: "max" | count}, "jason": ...}; want -1 not named, -2 max, else a count */
typedef struct { int any[2]; int want[2][16]; } g6_cons2_t;
int g6_consumables2_parse(const uint8_t *t, size_t n, gj_span obj, g6_cons2_t *out, char *err, size_t err_sz);
int g6_consumables2_apply(gjsav_t *j, const g6_cons2_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_consumables2_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
int g6_wardrobe_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
/* equip.inspect for one character and hash (the "Equip item by hash" lookup) */
int g6_wd_equip_inspect(const gjsav_t *j, int who, uint32_t hash, gj_buf *out, char *err, size_t err_sz);

#endif
