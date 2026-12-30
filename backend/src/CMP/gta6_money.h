/* Money for GTA VI story saves: checking (BuckMe) with its own boxes, tiers and extra 85,000 stacks, the bank repair
 * that takes foreign Family Savings boxes out of checking, Family Savings, cash per character, the property-storage
 * stash, the BuckMe pending account with its ledger queue, the stats mirrors (262/265/266/274/275) and the checking /
 * savings ledgers.
 *
 * Port of Save Garage money.py (scan, patch and everything they call; Copyright (C) 2026 CoreyLyu76 (gta6-save-editor)
 * and NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt).
 * Implemented in gta6_inventory.c. */
#ifndef GARLIC_GTA6_MONEY_H
#define GARLIC_GTA6_MONEY_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_internal.h"

/* A JSON value of the request as Save Garage's Python would see it. */
typedef struct {
    int t;          /* 0 missing, 1 integer, 2 float, 3 true/false (i = 1 / 0), 4 anything else */
    long long i;
    double d;
} g6_money_num_t;

/* One change of money.patch: {inv, idx, value (old), newValue, stacks?, repair?, tier?, src?}. */
typedef struct {
    int not_object;         /* the change is not a JSON object (bad_request) */
    int src_ok;             /* 'src' missing or "inv" (otherwise it names no item: stale_item) */
    g6_money_num_t inv, idx, value, new_value;
    int stacks, repair;     /* 0 / 1, or -1 when present but not true/false (bad_request) */
    int tier;               /* BuckMe tier index (0..3 for standard..black), -1 absent or null, -2 present but not a tier name (bad_request) */
} g6_money_change_t;

typedef struct {
    g6_money_change_t *v;
    size_t n;
    /* money.edit_start: Items entries per character (0 Lucia, 1 Jason) when the whole edit began, the item cap's floor
     * when larger than the cap (savedit.apply sets it for every part). -1 = not set (money.patch called on its own). */
    long long item_start[2];
} g6_money_choice_t;

/* Parse the "money" edit: a JSON array of changes (Save Garage's request shape). An empty array gives n == 0, which
 * the dispatcher must skip (savedit.apply skips a falsy 'money'). */
int g6_money_parse(const uint8_t *t, size_t n, gj_span arr, g6_money_choice_t *out, char *err, size_t err_sz);
void g6_money_free(g6_money_choice_t *c);

/* money.patch: every change in one feature (one rebuild, like Save Garage). Errors use Save Garage's codes:
 * stale_item, bad_request, out_of_range, verify_failed, layout_changed, ledger_not_found, item_limit. */
int g6_money_patch(gjsav_t *j, const g6_money_choice_t *c, gj_buf *log, char *err, size_t err_sz);

/* money.scan as JSON: {"items":[...], "statBases":{...}, "statStashBase":n|null, "statCash":[a|null,b|null],
 * "ledgerLast":{...}|null, "savingsLedger":{...}|null, "pendingLedger":{...}|null}. Each item has exactly the keys
 * money.scan gives it (inv, idx, type, kind, value, max, maxStacks, spendable, stuck, boxMax, stacks, stackCap, tier,
 * extraRows, foreignBoxes, extraLimit, chunkSize, maxEntries, entries, boxes, empty, experimental, tested). */
int g6_money_scan(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz);

/* money.item_counts for inventories 0 and 1 (-1 where unreadable): the value for g6_money_choice_t.item_start. */
void g6_money_item_counts(const gjsav_t *j, long long counts[2]);

#endif
