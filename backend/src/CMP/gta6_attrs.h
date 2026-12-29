/* Attributes for Flan Saves: Lucia's and Jason's attributes, criminal profile, relationship and vest (player.py),
 * strength/cardio/focus/weight levels (levels.py), capacity bars (growth.py), and the All stats browser/editor
 * (savedit.stats_table / _apply_stats, copyedits._stats).
 *
 * Port of Save Garage player.py, levels.py, growth.py, savedit.py and copyedits.py (Copyright (C) 2026 NotHGM / Save
 * Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt).
 *
 * Every apply mirrors one Save Garage module call: the caller runs gjsav_begin_feature(j) before it (savedit's
 * dispatcher order). Errors are Save Garage's codes. */
#ifndef GARLIC_GTA6_ATTRS_H
#define GARLIC_GTA6_ATTRS_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_internal.h"

/* ---- player.py: world keys 'lucia', 'jason', 'relationship', 'relationshipForce' ---- */
typedef struct {
    int set;
    int meter;                   /* 'meter': 'full' */
    int has_skills;
    long long skills;            /* 1..99 */
    int has_profile;
    double profile;              /* -100..4 */
    int has_level;
    long long level;             /* profileLevel 0..3 */
    int force;                   /* profileForce */
    int vest, wear_vest, remove_vest;
} g6_player_char_t;
typedef struct {
    int set;                     /* the edit names a player key */
    g6_player_char_t c[2];       /* 0 lucia, 1 jason */
    int has_rel;
    long long rel;
    int rel_force;
} g6_player_choice_t;
/* obj: an object holding only the player keys {'lucia', 'jason', 'relationship', 'relationshipForce'} (the dispatcher
 * passes those keys of the 'world' edit, as savedit does). */
int g6_player_parse(const uint8_t *t, size_t n, gj_span obj, g6_player_choice_t *out, char *err, size_t err_sz);
int g6_player_apply(gjsav_t *j, const g6_player_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_player_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* ---- levels.py: world key 'levels' ---- */
typedef struct {
    int has[5];                  /* muscle, cardio, focus, weight, body */
    long long v[5];
} g6_levels_char_t;
typedef struct {
    int set;
    int order[2], n;             /* characters in request order (0 lucia, 1 jason) */
    int present[2];
    g6_levels_char_t c[2];
} g6_levels_choice_t;
int g6_levels_parse(const uint8_t *t, size_t n, gj_span obj, g6_levels_choice_t *out, char *err, size_t err_sz);
int g6_levels_apply(gjsav_t *j, const g6_levels_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_levels_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
/* levels.repair: read()['repair'] applied (nothing to repair: no change). */
int g6_levels_repair(gjsav_t *j, gj_buf *log, char *err, size_t err_sz);

/* ---- growth.py: world key 'growth' ---- */
typedef struct {
    int set;
    int present[2];
    int has[2][4];               /* healthmax, staminamax, meleestaminamax, specialabilitymax */
    long long v[2][4];
} g6_growth_choice_t;
int g6_growth_parse(const uint8_t *t, size_t n, gj_span obj, g6_growth_choice_t *out, char *err, size_t err_sz);
int g6_growth_apply(gjsav_t *j, const g6_growth_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_growth_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* ---- All stats (savedit 'stats' edit key: [{group, row, base, qual, owner, value, newValue}]) ---- */
typedef struct {
    int set;
    size_t n;
    void *req;                   /* sw_stat_req_t[n] (gta6_sw.h) */
} g6_allstats_choice_t;
int g6_allstats_parse(const uint8_t *t, size_t n, gj_span arr, g6_allstats_choice_t *out, char *err, size_t err_sz);
void g6_allstats_free(g6_allstats_choice_t *c);
int g6_allstats_apply(gjsav_t *j, const g6_allstats_choice_t *c, gj_buf *log, char *err, size_t err_sz);
/* savedit.stats_table: every stat row with names, labels, meanings and IDs (Save Garage's full JSON; large). */
int g6_allstats_table(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);
/* PS5 browser: one page of rows. Query (JSON object, every key optional):
 *   {"view": "all"|"named"|"total"|"lucia"|"jason"|"places"|"changed", "letter": "A".."Z"|"#", "q": "search text",
 *    "page": 0, "per": 20}
 * -> {"total", "page", "pages", "per", "letters": {...counts}, "views": {...counts}, "rows": [{group, row, base, qual,
 *    owner, type, value, label, name, owner_name, editable, min, max, means}]} */
int g6_allstats_page(const gjsav_t *j, const char *query, gj_buf *out, char *err, size_t err_sz);
/* copyedits._stats: the stat edits made on src translated for dst -> {"stats": [...], "skipped": [...]}. */
int g6_allstats_copy(const gjsav_t *src, const gjsav_t *dst, const g6_allstats_choice_t *c, gj_buf *out,
                     char *err, size_t err_sz);

#endif
