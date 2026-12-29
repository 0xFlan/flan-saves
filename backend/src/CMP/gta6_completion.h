/* GTA VI Completion tab (Save Garage's Completion parts), native port.
 *
 * Port of Save Garage checklist.py, compendium.py, discovery.py, challenges.py (menu challenges, profile awards),
 * gyms.py, activities.py, robberies.py, fencing.py, activities2.py, rangerewards.py, hoops.py,
 * vehicles_compendium.py, gangs.py, collectibles2.py, tasks.py, sidemissions.py, socialposts.py, storyfixes.py,
 * hideoutwatches.py, heistprep.py, shopintros.py, storyblock.py, encounters.py and savedit.py's stunt edits
 * (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see
 * GTA6-NOTICE.txt). */
#ifndef GARLIC_GTA6_COMPLETION_H
#define GARLIC_GTA6_COMPLETION_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"

/* The 'completion' edit key: Save Garage's own request object, kept as JSON text and read by each part as Save
 * Garage reads its choice. Keys: stunts (the /api/stunt-edits body: {groups, options, stunts}), compendium,
 * discovery, challenges, cheats, awards, gyms, activities, robberies, fencing, activities2, rangeRewards, hoops,
 * vehicles, gangs, collectibles, tasks, sidemissions, missedEvents, storyFixes, hideoutWatches, heistPrep,
 * shopIntros, storyBlock, encounters, stuntDiscovery. */
typedef struct g6_completion_choice { char *json; size_t len; } g6_completion_choice_t;

int g6_completion_parse(const uint8_t *t, size_t n, gj_span obj, g6_completion_choice_t *out, char *err, size_t err_sz);
void g6_completion_free(g6_completion_choice_t *c);
/* Every part in savedit.apply's order, then the 100% figure recomputed when a Completion part ran (savedit
 * COMPLETION_PARTS + stuntDiscovery). The 'stunts' stat edits run first (Save Garage sends them as 'stats', which
 * savedit applies before every other part); g6_completion_apply_stunts runs them alone for a dispatcher that puts
 * them at its stats step, and g6_completion_apply then skips them when skip_stunts is set. */
int g6_completion_apply(gjsav_t *j, const g6_completion_choice_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_completion_apply_ex(gjsav_t *j, const g6_completion_choice_t *c, int skip_stunts, gj_buf *log,
                           char *err, size_t err_sz);
/* The 'cheats' step: savedit runs challenges.apply_cheats between challenges and awards. The dispatcher passes its own
 * cheats edit here (choice NULL when completion holds no 'cheats'); called at that place, or not at all when NULL. */
typedef int (*g6_completion_cheats_fn)(gjsav_t *j, const void *completion_cheats, void *ctx, gj_buf *log, char *err,
                                       size_t err_sz);
int g6_completion_apply_cb(gjsav_t *j, const g6_completion_choice_t *c, int skip_stunts, g6_completion_cheats_fn cheats,
                           void *ctx, gj_buf *log, char *err, size_t err_sz);
int g6_completion_apply_stunts(gjsav_t *j, const g6_completion_choice_t *c, gj_buf *log, char *err, size_t err_sz);
/* {"checklist":..., "stunts":..., "compendium":..., ...}: what the Completion page reads (see the integration doc). */
int g6_completion_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* ---------------------------------------------------------------- API for other features (guns, items, garage)
 * Each call is one Save Garage module call: it starts its own rebuild (gjsav_begin_feature), as compendium.apply and
 * checklist.apply do when guns.py / items.py call them. */
/* compendium.apply({'groups': [group], 'ids': [...], 'flag': flag, 'unverified_ok': ...}); group is "animals",
 * "weapons" or "vehicles" (vehicles needs unverified_ok). *added gets how many entries were appended. */
int g6_compendium_add(gjsav_t *j, const char *group, const uint32_t *ids, size_t n, int flag, int unverified_ok,
                      int *added, gj_buf *log, char *err, size_t err_sz);
/* The hashes the save lists for a DiscoverableType (1 animals, 3 vehicles, 5 weapons, 6 equipment); malloc'ed. */
int g6_compendium_listed(const gjsav_t *j, int type, uint32_t **ids, size_t *n, char *err, size_t err_sz);
/* Whether hash is one of compendium.CANDIDATES[type]; *seen gets 1 for grade 'seen'; *name may be NULL. */
int g6_compendium_candidate(int type, uint32_t hash, int *seen, const char **name);
/* checklist.apply({'overall': 'recompute'}): the 100% figure from the cached line percentages. */
int g6_checklist_recompute(gjsav_t *j, gj_buf *log, char *err, size_t err_sz);

#endif
