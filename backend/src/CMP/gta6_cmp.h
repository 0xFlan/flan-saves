/* Completion port: shared internals (featurelib, stats, checklist, challenge trackers, discovery, unlock lists,
 * inventory rows, request JSON helpers) for gta6_cmp_*.c.
 *
 * Port of Save Garage featurelib.py, savedit.py (stats), checklist.py, challenges.py, discovery.py,
 * weaponunlocks.py (_lists) and money.py (_inventory, _add_row) (Copyright (C) 2026 NotHGM / Save Garage
 * contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#ifndef GARLIC_GTA6_CMP_H
#define GARLIC_GTA6_CMP_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_internal.h"
#include "gta6_completion.h"

/* ---------------------------------------------------------------- generated table rows */
typedef struct { const char *key; uint32_t qual; const char *label, *section; int of, weight, has_counter;
                 uint32_t cbase, cqual, cowner; const char *grade, *module, *unit; } cmp_line_t;
typedef struct { int type; uint32_t hash; int counts; int seen; const char *name, *label; } cmp_cand_t;
typedef struct { uint32_t hash; const char *name; int bits; const char *label; int kind; int unconfirmed; } cmp_dcat_t;
typedef struct { uint32_t hash; const char *name; const char *label; } cmp_named_t;
typedef struct { const char *id; uint32_t item, used; const char *label, *area; int confirmed; } cmp_gym_t;
typedef struct { const char *key; uint32_t qual, line_qual; const char *label; int writable, job; } cmp_rtype_t;
typedef struct { uint32_t hash; int type; const char *label; int large, vault_known; } cmp_rloc_t;
typedef struct { const char *key, *label; int total; uint32_t base, qual, pq; unsigned types; } cmp_rline_t;
typedef struct { const char *key, *qname; uint32_t qual; int total; const char *label; const char *buyers[5]; } cmp_fline_t;
typedef struct { uint32_t hash; const char *name, *label; int size; } cmp_rgroup_t;
typedef struct { uint32_t pool; const char *name, *label; int first, n; uint32_t places[4]; int nplaces; } cmp_pool_t;
typedef struct { uint32_t hash; const char *name, *label; uint32_t medal_int; } cmp_rchal_t;
typedef struct { const char *venue; uint32_t venue_h; const char *range; uint32_t range_h; const char *tier;
                 uint32_t tier_h; const char *label; } cmp_course_t;
typedef struct { const char *key, *label; uint32_t cbase, cqual, cowner, pq; int total, conf; } cmp_a2line_t;
typedef struct { uint32_t award; const char *name, *kind; uint32_t ids[4]; int n; } cmp_reward_t;
typedef struct { uint32_t hash; const char *qual, *label; uint32_t category; int total; } cmp_county_t;
typedef struct { const char *cat; uint32_t qual; int cap, extra; } cmp_vpage_t;
typedef struct { const char *model; uint32_t key; int page, held, likely; } cmp_vmodel_t;
typedef struct { const char *key; uint32_t qual; const char *name; uint32_t category; int total; } cmp_gang_t;
typedef struct { uint32_t owner; const char *name; int gang; const char *kind, *operation; int counted, order;
                 const char *map_name; } cmp_gloc_t;
typedef struct { uint32_t key, item; const char *team, *player, *label; } cmp_card_t;
typedef struct { const char *group, *who; uint32_t ids[8]; int n; } cmp_msu_t;
typedef struct { const char *key, *line; int state; const char *code; } cmp_ccat_t;
typedef struct { uint32_t id; const char *title; int type, objective, map, chapter, players; } cmp_smtask_t;
typedef struct { const char *key, *name; uint32_t flow; int chapter; uint32_t after, until; int act, trig;
                 const char *status; } cmp_fix_t;
typedef struct { const char *key; uint32_t unlock; int required; } cmp_hstep_t;

/* ---------------------------------------------------------------- errors */
int cmp_fail(char *err, size_t err_sz, const char *code);
int cmp_failf(char *err, size_t err_sz, const char *fmt, ...);
#define CMP_TRY(x) do { if ((x) < 0) goto fail; } while (0)

/* ---------------------------------------------------------------- growable text */
typedef struct { uint8_t *p; size_t n, cap; } ctext;
int ct_set(ctext *t, const uint8_t *src, size_t n);
void ct_free(ctext *t);
int ct_splice(ctext *t, size_t s, size_t e, const void *rep, size_t len);
int ct_put(ctext *t, const void *s, size_t n);
int ct_puts(ctext *t, const char *s);
int ct_printf(ctext *t, const char *fmt, ...);

/* ---------------------------------------------------------------- strict compact JSON scanner (featurelib) */
typedef struct { size_t ks, ke, vs, ve; } sj_mem;   /* key without quotes, value span */
int sj_value_end(const uint8_t *t, size_t n, size_t i, size_t *end);
typedef struct { const uint8_t *t; size_t n, p; int state; } sj_it;
int sj_obj(sj_it *it, const uint8_t *t, size_t n, size_t obj);   /* -1 when t[obj] isn't '{' */
int sj_obj_next(sj_it *it, sj_mem *m);                           /* 1 member, 0 end, -1 layout */
int sj_arr(sj_it *it, const uint8_t *t, size_t n, size_t arr);
int sj_arr_next(sj_it *it, gj_span *v);
int sj_key_is(const uint8_t *t, const sj_mem *m, const char *key);
/* (start, end) of key in the object at obj: 0 found, -1 missing or bad (featurelib.member raises layout_changed) */
int sj_member(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *v);
/* Follow keys from the document root (featurelib.walk); keys NULL-terminated. */
int sj_walk(const uint8_t *t, size_t n, gj_span *v, ...);
/* Elements of the array at arr into a malloc'ed list. */
int sj_elements(const uint8_t *t, size_t n, size_t arr, gj_span **out, size_t *cnt);
/* featurelib.typed_values: has_data 0 when the object has no "$data"; toks malloc'ed (split on ','). */
int sj_typed(const uint8_t *t, size_t n, size_t obj, int *has_data, gj_span *inner, gj_span **toks, size_t *ntok);
/* Value of {"$data":"0x...."} at obj (challenges._hexval, Python int(x, 16)). */
int sj_hexval(const uint8_t *t, size_t n, size_t obj, uint32_t *out);
int sj_tok_ll(const uint8_t *t, gj_span s, long long *v);        /* Python int(tok) for a plain decimal token */
int sj_tok_eq(const uint8_t *t, gj_span s, const char *lit);
const char *cmp_key(char buf[16], uint32_t h);                    /* "$0x%08x" */
#define CMP_CODE "$0x7a47cb05"
#define CMP_SCRIPT "$0x24d043f2"
#define CMP_INNER "$0x45a134ec"

/* ---------------------------------------------------------------- the save as one module sees it (fl.Save) */
typedef struct { gjsav_t *j; uint32_t n; uint8_t **txt; size_t *len; } csave;
/* fl.Save(b): marks the rebuild base (gjsav_begin_feature), as each Save Garage module rebuilds from what it found. */
int cs_open(csave *s, gjsav_t *j, char *err, size_t err_sz);
void cs_close(csave *s);
int cs_has(const csave *s, uint32_t hash);
int cs_text(const csave *s, uint32_t hash, const uint8_t **t, size_t *n, char *err, size_t err_sz);
int cs_text_i(const csave *s, uint32_t idx, const uint8_t **t, size_t *n);
int cs_set(csave *s, uint32_t hash, const uint8_t *t, size_t n, char *err, size_t err_sz);   /* copies */
int cs_set_i(csave *s, uint32_t idx, const uint8_t *t, size_t n, char *err, size_t err_sz);
int cs_changed(const csave *s);
/* s.build(): every set text in, one rebuild even when nothing was set. The session stays open (empty). */
int cs_build(csave *s, char *err, size_t err_sz);

/* ---------------------------------------------------------------- stats (fl.Stats / savedit._apply_stats) */
enum { CV_NONE, CV_BOOL, CV_INT, CV_FLOAT };
typedef struct { int k; long long i; double f; } cval;
cval cv_bool(int b);
cval cv_int(long long i);
cval cv_float(double f);
double cv_num(cval v);
int cv_truthy(cval v);
int cv_eq_typed(cval a, cval b);                 /* old == new and type(old) is type(new) */
int cv_cmp(cval a, cval b);                      /* Python <, ==, > on numbers (bool as int) */
enum { ST_INT32, ST_FLOAT, ST_BOOL, ST_U8, ST_INT16, ST_U32, ST_INT64 };
typedef struct cstats cstats;
int cst_load(cstats **out, const uint8_t *t, size_t n, char *err, size_t err_sz);
void cst_free(cstats *s);
#define CST_STORY 0x5b5eeffeu                  /* joaat story000 */
/* row lookup by hashes (qual 0 = none); 1 found */
int cst_row(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner, int *g, size_t *r, int *type);
cval cst_value(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner);
cval cst_value_or(const cstats *s, uint32_t base, uint32_t qual, uint32_t owner, cval dflt);
/* Stats.set: 0 when the row doesn't exist; floats go through float32; a value the same as the save's drops the change */
int cst_set(cstats *s, uint32_t base, uint32_t qual, uint32_t owner, cval v);
int cst_nchanges(const cstats *s);
/* Stats.apply: (new text, changed?) -> *out malloc'ed (NULL when no change). Error codes as savedit. */
int cst_apply(cstats *s, uint8_t **out, size_t *out_n, char *err, size_t err_sz);
/* every row: iterate (base, qual, owner hashes, group, row) for readers */
size_t cst_rows(const cstats *s);
int cst_row_at(const cstats *s, size_t i, uint32_t *base, uint32_t *qual, uint32_t *owner, cval *v);
/* (base, qual, owner) of a pending change, for verifying writers */
float cmp_f32(double x);
double cmp_pct32(long long count, long long total);
/* Write the stats changes (if any) into the session; 1 written, 0 none. */
int cst_commit(cstats *st, csave *s, char *err, size_t err_sz);
int cst_open(csave *s, cstats **st, char *err, size_t err_sz);

/* ---------------------------------------------------------------- checklist */
#define CMP_TP 0xd3526971u                     /* joaat totalprogressmade */
double cmp_overall(const cstats *st);
/* checklist.refresh_overall: 0 done, 1 the overall row is missing */
int cmp_refresh_overall(cstats *st);
double cmp_tasks_percent(long long n);

/* ---------------------------------------------------------------- challenges records (challenges._records/_scores) */
#define CMP_SEC_CHALLENGES 0x3000010du
typedef struct { uint32_t set, id; int index, done; gj_span rec, param, done_span; } cmp_chrec_t;
int cmp_ch_records(const uint8_t *t, size_t n, cmp_chrec_t **out, size_t *cnt, char *err, size_t err_sz);
typedef struct { gj_span score; uint32_t base, item, scope; } cmp_score_t;
int cmp_ch_scores(const uint8_t *t, size_t n, gj_span param, cmp_score_t **out, size_t *cnt, size_t *cap,
                  char *err, size_t err_sz);
/* moved row for activities2.mirror_trackers: (base, qual, owner) hashes -> (old, new) */
typedef struct { uint32_t base, qual, owner; cval old, now; } cmp_moved_t;
typedef struct { cmp_moved_t *v; size_t n, cap; } cmp_moves;
int cmp_moves_put(cmp_moves *m, uint32_t base, uint32_t qual, uint32_t owner, cval old, cval now);
void cmp_moves_free(cmp_moves *m);
/* activities2.mirror_trackers on the challenges text: new text (malloc) or NULL when unchanged */
int cmp_mirror_trackers(const uint8_t *t, size_t n, const cmp_moves *moved, uint8_t **out, size_t *out_n,
                        char *err, size_t err_sz);
/* the same, applied to the session's challenges section (s.set_text when it changed) */
int cmp_mirror_into(csave *s, const cmp_moves *moved, char *err, size_t err_sz);
/* (old, new) score mirrors with the challenges.py / activities.py / fencing.py rule: no digit check, exact token */
typedef struct { uint32_t base, item, scope; long long old, now; } cmp_track_t;
int cmp_track_scores(const uint8_t *t, size_t n, const cmp_track_t *tr, size_t ntr, uint8_t **out, size_t *out_n,
                     char *err, size_t err_sz);

/* ---------------------------------------------------------------- discovery */
#define CMP_SEC_DISCOVERY 0x940e954du
typedef struct { uint32_t hash; int index, bits, found, nwords; gj_span span, bits_obj; } cmp_drec_t;
typedef struct { uint32_t *names; size_t nnames; cmp_drec_t *recs; size_t nrecs; } cmp_dstate_t;
int cmp_disc_state(const uint8_t *t, size_t n, cmp_dstate_t *ds, char *err, size_t err_sz);
void cmp_disc_free(cmp_dstate_t *ds);
const cmp_drec_t *cmp_disc_rec(const cmp_dstate_t *ds, uint32_t h);
int cmp_disc_named(const cmp_dstate_t *ds, uint32_t h);
const cmp_dcat_t *cmp_dcat(uint32_t h);
/* discovery.apply with explicit ids (choice already resolved): mode 0 move, 1 bits */
int cmp_disc_apply_ids(gjsav_t *j, const uint32_t *ids, size_t nids, int mode, int include_new, gj_buf *log,
                       char *err, size_t err_sz);
/* discovery.complete_collectible */
int cmp_disc_complete_collectible(gjsav_t *j, const uint32_t *ids, size_t n, gj_buf *log, char *err, size_t err_sz);
/* collectible_state: 0 complete, 1 not_started, 2 partial (found/bits), -1 no section */
int cmp_disc_collectible_state(gjsav_t *j, uint32_t h, int *found, int *bits);
int cmp_disc_writable(int state, uint32_t h);

/* ---------------------------------------------------------------- unlock lists (weaponunlocks._lists) */
typedef struct { uint32_t id; int sec, pos, state; } cmp_ul_ent;
typedef struct { int sec; int has; gj_span inner; gj_span *toks; size_t ntok; } cmp_ul_list;
typedef struct { cmp_ul_ent *e; size_t n, cap; cmp_ul_list *l; size_t nl; } cmp_ulists;
/* 0 ok, -1 with err "unlock_layout" */
int cmp_ul_read(const csave *s, cmp_ulists *ul, char *err, size_t err_sz);
void cmp_ul_free(cmp_ulists *ul);
const cmp_ul_ent *cmp_ul_find(const cmp_ulists *ul, uint32_t id);
/* state | bits for ids (already checked), each list re-joined; sets texts in s */
typedef struct { uint32_t id; int old, now; } cmp_ul_change;
int cmp_ul_write(csave *s, const cmp_ulists *ul, const cmp_ul_change *ch, size_t n, char *err, size_t err_sz);

/* ---------------------------------------------------------------- inventory rows (money._inventory/_add_row) */
#define CMP_SEC_INVENTORY 0xd3f59a5eu
typedef struct { long long *guid, *parent, *item, *slot, *qty, *parents, *used; size_t n, nparents, nused, items_n; } cmp_inv_t;
int cmp_inv_read(const uint8_t *t, size_t n, int nth, cmp_inv_t *v, char *err, size_t err_sz);
void cmp_inv_free(cmp_inv_t *v);
int cmp_inv_count(const uint8_t *t, size_t n, int *count);
int cmp_inv_parent_index(ctext *t, int nth, long long guid, long long *idx, char *err, size_t err_sz);
int cmp_inv_add_row(ctext *t, int nth, long long parent_idx, long long item, long long slot, long long qty,
                    int equipped, long long *row, char *err, size_t err_sz);

/* ---------------------------------------------------------------- request JSON (the choice, Python semantics) */
enum { JV_MISSING, JV_NULL, JV_BOOL, JV_INT, JV_FLOAT, JV_STR, JV_ARR, JV_OBJ, JV_BAD };
typedef struct { const uint8_t *t; size_t n; gj_span v; int ok; } jv;
jv jv_root(const uint8_t *t, size_t n, gj_span v);
jv jv_get(jv o, const char *key);                /* missing when not an object or no such key */
int jv_kind(jv v);
int jv_truthy(jv v);                             /* Python bool(x) */
int jv_is_true(jv v);                            /* x is True */
int jv_is_false(jv v);
int jv_str_eq(jv v, const char *lit);
int jv_str(jv v, char *out, size_t sz);          /* 0 ok */
size_t jv_len(jv v);                             /* array or object length */
jv jv_at(jv a, size_t i);
int jv_member_at(jv o, size_t i, char *key, size_t key_sz, jv *val);
int jv_ll(jv v, long long *out);                 /* Python int() of an int or integral number (not bool) */
int jv_is_list(jv v);
/* a hex id as the modules take it: an int, or 'xxxxxxxx' / '0x...' (fl.h with the '0x' prefix logic) */
int jv_hexid(jv v, uint32_t *out);

/* ---------------------------------------------------------------- logs */
void cmp_log(gj_buf *log, const char *fmt, ...);

/* ---------------------------------------------------------------- module entry points (gta6_cmp_*.c) */
int cmp_checklist_apply(gjsav_t *j, gj_buf *log, char *err, size_t err_sz);
int cmp_compendium_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_discovery_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_challenges_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_awards_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_cheats_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_gyms_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_activities_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_robberies_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_fencing_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_activities2_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_rangerewards_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_hoops_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_vehicles_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_gangs_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_collectibles_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_tasks_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_sidemissions_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_socialposts_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_storyfixes_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_hideoutwatches_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_heistprep_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_shopintros_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_storyblock_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_encounters_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_restock_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
/* gta6_weapons.c, for rangeRewards */
int g6_wpn_awards_held(gjsav_t *j, const uint32_t *ids, int n, int *who, char *err, size_t err_sz);
int g6_wpn_give_awards(gjsav_t *j, const uint32_t *awards, int n, int *who_out, char *err, size_t err_sz);
int cmp_stylescans_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_read_stylescans(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_racetrials_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_read_racetrials(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_trackraces_apply(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_read_trackraces(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_stunts_edits(gjsav_t *j, jv c, gj_buf *log, char *err, size_t err_sz);
int cmp_stuntdiscovery_apply(gjsav_t *j, jv groups, gj_buf *log, char *err, size_t err_sz);

/* readers for the inspect JSON */
int cmp_read_checklist(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_compendium(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_discovery(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_challenges(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_gyms(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_activities(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_robberies(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_fencing(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_activities2(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_hoops(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_vehicles(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_gangs(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_collectibles(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_tasks(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_sidemissions(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_socialposts(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_storyfixes(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_heistprep(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_shopintros(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_encounters(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_stunts(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);
int cmp_read_rangerewards(gjsav_t *j, gj_buf *o, char *err, size_t err_sz);

/* shared readers used across modules */
int cmp_chapter(const csave *s, int *cur, int *done);           /* socialposts.chapter: 0 known, 1 unknown */
int cmp_completion_records(const csave *s, uint32_t **ids, int **types, size_t *n);   /* tasks.records, 0 ok */

#endif
