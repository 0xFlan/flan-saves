#include "gta6_internal.h"
#include "gta6_world_extra.h"
#include "gta6_money.h"
#include "gta6_wardrobe.h"
#include "gta6_garage.h"
#include "gta6_cmp.h"
#include "gta6_raw.h"

#include <stdio.h>
#include <string.h>


/* savedit's completion.cheats step (challenges.apply_cheats): the edit's own 'cheats', or completion's
 * {"cheats": "all" | [ids], "story_flag": bool}; both at once is a bad_request. */
static int completion_cheats(gjsav_t *j, const void *cc, void *ctx, gj_buf *log, char *err, size_t err_sz) {
    const g6_edits_t *e = (const g6_edits_t *)ctx;
    if (cc && e->has_cheats) return cmp_fail(err, err_sz, "bad_request: cheats named twice");
    if (!cc) {
        if (!e->has_cheats) return 0;
        gjsav_begin_feature(j);
        return g6_cheats_apply(j, e->cheats_all, e->cheat_ids, e->n_cheat_ids, e->story_flag, log, err, err_sz);
    }
    jv ch = *(const jv *)cc;
    jv list = jv_get(ch, "cheats");
    int all = jv_str_eq(list, "all");
    int story = jv_is_true(jv_get(ch, "story_flag"));
    uint32_t ids[128];
    size_t n = 0;
    if (!all && list.ok) {
        if (!jv_is_list(list)) return cmp_fail(err, err_sz, "bad_request");
        for (size_t i = 0; i < jv_len(list) && n < 128; i++) {
            if (jv_hexid(jv_at(list, i), &ids[n]) < 0) return cmp_fail(err, err_sz, "bad_request");
            n++;
        }
    }
    gjsav_begin_feature(j);
    return g6_cheats_apply(j, all, ids, n, story, log, err, err_sz);
}

int g6_apply_edits(gjsav_t *j, const g6_edits_t *e, gj_buf *log, char *err, size_t err_sz) {
    /* Save Garage's order (savedit._apply): ammo, money, stats (they name rows as the save was read), the parts that
     * add rows (guns, consumables, missing ammo), the looks, Completion (cheats) and World last (time, health, map).
     * Each feature rebuilds from the file as the previous one left it (gjsav_begin_feature), as each SG module does. */
    long long items0[2];                     /* money.edit_start: each inventory's Items entries when the edit began */
    g6_money_item_counts(j, items0);
    g6_wardrobe_edit_start((size_t)(items0[0] < 0 ? 0 : items0[0]), (size_t)(items0[1] < 0 ? 0 : items0[1]));
    if (e->has_ammo) {
        gjsav_begin_feature(j);
        if (g6_ammo_apply(j, e->ammo_refill, e->ammo, e->n_ammo, log, err, err_sz) < 0) return -1;
    }
    if (e->has_money) {
        gjsav_begin_feature(j);
        g6_money_choice_t *mc = (g6_money_choice_t *)e->money2;
        mc->item_start[0] = items0[0];
        mc->item_start[1] = items0[1];
        if (g6_money_patch(j, mc, log, err, err_sz) < 0) return -1;
    }
    if (e->has_stats) {
        gjsav_begin_feature(j);
        if (g6_stats_apply(j, e->stats, e->n_stats, log, err, err_sz) < 0) return -1;
    }
    if (e->has_max_stats) {
        gjsav_begin_feature(j);
        if (g6_stats_max(j, log, err, err_sz) < 0) return -1;
    }
    if (e->raw) {                            /* savedit: the raw edits after ammo, money and stats, before the removals */
        gjsav_begin_feature(j);
        if (g6_raw_apply(j, (const g6_raw_t *)e->raw, log, err, err_sz) < 0) return -1;
    }
    if (e->wd_shop) {                        /* removeItems, then removeClothing (savedit 1.57.1: removals first) */
        gjsav_begin_feature(j);
        if (g6_wd_shop_remove_apply(j, (g6_wd_shop_t *)e->wd_shop, log, err, err_sz) < 0) return -1;
    }
    if (e->wd_remove) {                      /* the parts that take rows out go before those that add (savedit 1.57.1) */
        gjsav_begin_feature(j);
        if (g6_wd_remove_apply(j, (const g6_wd_remove_t *)e->wd_remove, log, err, err_sz) < 0) return -1;
    }
    if (e->garage) {                         /* after the removals, before the guns and Completion (savedit order) */
        gjsav_begin_feature(j);
        if (g6_garage_apply(j, (const g6_garage_choice_t *)e->garage, log, err, err_sz) < 0) return -1;
    }
    if (e->has_guns) {
        gjsav_begin_feature(j);
        if (g6_guns_apply(j, e->guns, log, err, err_sz) < 0) return -1;
    }
    if (e->wd_items) {                       /* after the guns, before consumables (savedit order) */
        gjsav_begin_feature(j);
        if (g6_wd_items_apply(j, (const g6_wd_items_t *)e->wd_items, log, err, err_sz) < 0) return -1;
    }
    if (e->nails) {                          /* after the Wardrobe's items, before fixVariants and consumables */
        gjsav_begin_feature(j);
        if (g6_nails_apply(j, (const g6_nails_t *)e->nails, log, err, err_sz) < 0) return -1;
    }
    if (e->cons2) {                          /* consumables.py, after the items and nails */
        gjsav_begin_feature(j);
        if (g6_consumables2_apply(j, (const g6_cons2_t *)e->cons2, log, err, err_sz) < 0) return -1;
    }
    if (e->has_missing_ammo) {
        gjsav_begin_feature(j);
        if (g6_missing_ammo_apply(j, (const int (*)[32])e->missing_ammo, log, err, err_sz) < 0) return -1;
    }
    if (e->wd_outfits) {
        gjsav_begin_feature(j);
        if (g6_wd_outfits_apply(j, (const g6_wd_outfits_t *)e->wd_outfits, log, err, err_sz) < 0) return -1;
    }
    if (e->has_looks) {
        gjsav_begin_feature(j);
        if (g6_looks_apply(j, &e->looks, log, err, err_sz) < 0) return -1;
    }
    if (e->completion) {                     /* the Completion parts, the cheats in their place among them */
        if (g6_completion_apply_cb(j, (const g6_completion_choice_t *)e->completion, 1, completion_cheats, (void *)e, log, err,
                                   err_sz) < 0)
            return -1;
    } else if (e->has_cheats) {
        gjsav_begin_feature(j);
        if (g6_cheats_apply(j, e->cheats_all, e->cheat_ids, e->n_cheat_ids, e->story_flag, log, err, err_sz) < 0)
            return -1;
    }
    if (e->has_world) {
        gjsav_begin_feature(j);
        if (g6_world_apply(j, e, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_player) {        /* savedit: world.<player keys>, levels, growth, then the map (fog) */
        gjsav_begin_feature(j);
        if (g6_player_apply(j, &e->wx->player, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_levels) {
        gjsav_begin_feature(j);
        if (g6_levels_apply(j, &e->wx->levels, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_growth) {
        gjsav_begin_feature(j);
        if (g6_growth_apply(j, &e->wx->growth, log, err, err_sz) < 0) return -1;
    }
    if (e->has_map) {
        gjsav_begin_feature(j);
        if (g6_map_apply(j, e->map_leave, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_radio) {         /* savedit: world.fog, radio, contacts, news, teleport */
        gjsav_begin_feature(j);
        if (g6_radio_apply(j, &e->wx->radio, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_contacts) {
        gjsav_begin_feature(j);
        if (g6_contacts_apply(j, &e->wx->contacts, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_news) {
        gjsav_begin_feature(j);
        if (g6_news_apply(j, &e->wx->news, log, err, err_sz) < 0) return -1;
    }
    if (e->wx && e->wx->has_teleport) {
        gjsav_begin_feature(j);
        if (g6_teleport_apply(j, &e->wx->teleport, log, err, err_sz) < 0) return -1;
    }
    return 0;
}

static void append_problem(gj_buf *out, const char *what, const char *msg) {
    gj_buf_printf(out, "{\"problem\":\"");
    gj_buf_esc(out, what);
    gj_buf_puts(out, ": ");
    gj_buf_esc(out, msg && msg[0] ? msg : "unavailable");
    gj_buf_puts(out, "\"}");
}

int g6_fields_inspect_json(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    char local[256];
    gj_buf_puts(out, "{\"cheats\":");
    local[0] = 0;
    if (g6_cheats_inspect(j, out, local, sizeof(local)) < 0) append_problem(out, "cheats", local);
    gj_buf_puts(out, ",\"money\":");
    local[0] = 0;
    gj_buf tmp;
    gj_buf_init(&tmp);
    if (g6_money_scan(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "money", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"ammo\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_ammo_inspect(j, &tmp, local, sizeof(local)) < 0) {
        gj_buf_puts(out, "[],\"ammo_problem\":\"");
        gj_buf_esc(out, local);
        gj_buf_puts(out, "\"");
    } else {
        gj_buf_put(out, tmp.data ? tmp.data : "[]", tmp.len);
        gj_buf_puts(out, ",\"ammo_problem\":null");
    }
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"world\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_world_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "world", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"map\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_map_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "map", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"missingAmmo\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_missing_ammo_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "missingAmmo", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    const char *akeys[3] = {"player", "levels", "growth"};
    for (int a = 0; a < 3; a++) {
        gj_buf_printf(out, ",\"%s\":", akeys[a]);
        local[0] = 0;
        gj_buf_init(&tmp);
        int ar = a == 0 ? g6_player_inspect(j, &tmp, local, sizeof(local))
               : a == 1 ? g6_levels_inspect(j, &tmp, local, sizeof(local)) : g6_growth_inspect(j, &tmp, local, sizeof(local));
        if (ar < 0) append_problem(out, akeys[a], local);
        else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
        gj_buf_free(&tmp);
    }
    gj_buf_puts(out, ",\"radio\":");
    g6_radio_inspect(j, out);
    gj_buf_puts(out, ",\"contacts\":");
    g6_contacts_inspect(j, out);
    gj_buf_puts(out, ",\"teleport\":");
    g6_teleport_inspect(j, out);
    gj_buf_puts(out, ",\"news\":");
    g6_news_inspect(j, out);
    gj_buf_puts(out, ",\"completion\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_completion_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "completion", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"garage\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_garage_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "garage", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"consumables\":");
    gj_buf_init(&tmp);
    g6_consumables2_inspect(j, &tmp, local, sizeof(local));
    gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"wardrobe\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_wardrobe_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "wardrobe", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"guns\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_guns_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "guns", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, ",\"looks\":");
    local[0] = 0;
    gj_buf_init(&tmp);
    if (g6_looks_inspect(j, &tmp, local, sizeof(local)) < 0) append_problem(out, "looks", local);
    else gj_buf_put(out, tmp.data ? tmp.data : "{}", tmp.len);
    gj_buf_free(&tmp);
    gj_buf_puts(out, "}");
    return 0;
}
