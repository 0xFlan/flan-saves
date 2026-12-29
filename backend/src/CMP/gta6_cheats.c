/* GTA VI story cheat unlock: challenges section 3000010d trackers + unlock lists.
 * Ported from SaveGarage 1.63.1 challenges.py / cheatdata.py (GPL-3.0; see NOTICE). */
#include "gta6_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_cheats.inc"

#define SEC_CHALLENGES 0x3000010du
#define CHEAT_SET 0xd6d53427u
#define STORY_MARKER 0xca39875fu
#define EMPTY_PARAM "{\"$type\":\"0x209f39e2\"}"
#define MARKER_SLOT G6_CHEAT_COUNT

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static const uint8_t *find_str(const uint8_t *hay, size_t n, const char *needle, size_t *count) {
    size_t nl = strlen(needle), c = 0;
    const uint8_t *first = NULL;
    if (nl && n >= nl) {
        for (size_t i = 0; i + nl <= n; i++) {
            if (hay[i] == (uint8_t)needle[0] && memcmp(hay + i, needle, nl) == 0) {
                if (!first) first = hay + i;
                c++;
                i += nl - 1;
            }
        }
    }
    if (count) *count = c;
    return first;
}

typedef struct {
    uint32_t tracker;
    int done;
    gj_span done_span;
    gj_span param;
} cheat_rec_t;

static int parse_cheat_records(const uint8_t *t, size_t n, cheat_rec_t recs[G6_CHEAT_COUNT],
                               char *err, size_t err_sz) {
    gj_span payload;
    if (g6_payload_span(t, n, SEC_CHALLENGES, &payload) < 0)
        return fail(err, err_sz, "GTA VI challenges section layout is not recognized");
    if (t[payload.s] != '{') return fail(err, err_sz, "challenges payload is not an object");
    gj_span sets;
    if (gj_member(t, n, payload.s, G6_SAVED_CHALLENGE_SETS_KEY, &sets) != 0)
        return fail(err, err_sz, "savedChallengeSets is missing");
    gj_span sets_c;
    if (gj_data_span(t, n, sets.s, &sets_c) < 0) return fail(err, err_sz, "savedChallengeSets is not an array");

    char k_setid[16], k_id[16], k_list[16], k_done[16], k_param[16];
    g6_hexkey(k_setid, sizeof(k_setid), G6K_CHALLENGE_SET_ID);
    g6_hexkey(k_id, sizeof(k_id), G6K_CHALLENGE_ID);
    g6_hexkey(k_list, sizeof(k_list), G6K_SAVED_CHALLENGES);
    g6_hexkey(k_done, sizeof(k_done), G6K_IS_COMPLETE);
    g6_hexkey(k_param, sizeof(k_param), G6K_P_SAVE_PARAM);

    size_t pos = sets_c.s, count = 0;
    gj_span stok;
    int r;
    while ((r = gj_next_token(t, n, &pos, sets_c.e, &stok)) == 1) {
        if (t[stok.s] != '{') return fail(err, err_sz, "challenge set is not an object");
        gj_span id_obj;
        if (gj_member(t, n, stok.s, k_setid, &id_obj) != 0)
            return fail(err, err_sz, "challengeSetId is missing");
        uint32_t set_id = 0;
        if (gj_u32_hex(t, n, id_obj.s, &set_id) != 0)
            return fail(err, err_sz, "challengeSetId is invalid");
        if (set_id != CHEAT_SET) continue;
        gj_span list;
        if (gj_member(t, n, stok.s, k_list, &list) != 0)
            return fail(err, err_sz, "savedChallenges is missing");
        gj_span list_c;
        if (gj_data_span(t, n, list.s, &list_c) < 0)
            return fail(err, err_sz, "savedChallenges is not an array");
        size_t p2 = list_c.s;
        gj_span rt;
        int r2;
        while ((r2 = gj_next_token(t, n, &p2, list_c.e, &rt)) == 1) {
            if (count >= G6_CHEAT_COUNT) return fail(err, err_sz, "cheat tracker set has too many records");
            if (t[rt.s] != '{') return fail(err, err_sz, "cheat tracker record is not an object");
            gj_span vo, dn, pm;
            if (gj_member(t, n, rt.s, k_id, &vo) != 0 || gj_member(t, n, rt.s, k_done, &dn) != 0 ||
                gj_member(t, n, rt.s, k_param, &pm) != 0)
                return fail(err, err_sz, "cheat tracker record layout is not recognized");
            uint32_t tracker = 0;
            if (gj_u32_hex(t, n, vo.s, &tracker) != 0)
                return fail(err, err_sz, "cheat tracker id is invalid");
            if (!gj_tok_raw_eq(t, dn, "true") && !gj_tok_raw_eq(t, dn, "false"))
                return fail(err, err_sz, "cheat tracker isComplete is not a boolean");
            if (t[pm.s] != '{') return fail(err, err_sz, "cheat tracker pSaveParam is not an object");
            recs[count].tracker = tracker;
            recs[count].done = gj_tok_raw_eq(t, dn, "true");
            recs[count].done_span = dn;
            recs[count].param = pm;
            count++;
        }
        if (r2 < 0) return fail(err, err_sz, "savedChallenges is malformed");
    }
    if (r < 0) return fail(err, err_sz, "savedChallengeSets is malformed");
    if (count != G6_CHEAT_COUNT) return fail(err, err_sz, "cheat tracker set does not have 62 records");
    int seen[G6_CHEAT_COUNT];
    memset(seen, 0, sizeof(seen));
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
        int found = 0;
        for (size_t k = 0; k < G6_CHEAT_COUNT; k++) {
            if (G6_CHEATS[k].tracker == recs[i].tracker) {
                if (seen[k]) return fail(err, err_sz, "duplicate cheat tracker id");
                seen[k] = 1;
                found = 1;
                break;
            }
        }
        if (!found) return fail(err, err_sz, "unknown cheat tracker id");
    }
    return 0;
}

typedef struct {
    size_t sec_idx;
    gj_span content;
    size_t ntokens;
} unlock_list_t;

#define MAX_UNLOCK_LISTS 8

/* Parse every section naming an unlock key. wanted[] = 62 unlock ids + marker.
 * found_sec[pos], found_tok[pos], found_state[pos] filled for each wanted id; missing = -1. */
static int parse_unlock_lists(gjsav_t *j, uint32_t wanted[MARKER_SLOT + 1],
                              int found_sec[MARKER_SLOT + 1], size_t found_tok[MARKER_SLOT + 1],
                              int found_state[MARKER_SLOT + 1],
                              unlock_list_t lists[MAX_UNLOCK_LISTS], size_t *n_lists,
                              char *err, size_t err_sz) {
    char k_ids[16], k_states[16], k_content[16], k_data[16];
    g6_hexkey(k_ids, sizeof(k_ids), G6K_UNLOCK_ITEM_HASH_ARRAY);
    g6_hexkey(k_states, sizeof(k_states), G6K_UNLOCK_ITEM_PACKED_DATA_ARRAY);
    g6_hexkey(k_content, sizeof(k_content), g6_joaat("$content"));
    g6_hexkey(k_data, sizeof(k_data), g6_joaat("$data"));
    /* "$content"/"$data" are literal keys with a '$', not $0x hashes. */
    snprintf(k_content, sizeof(k_content), "$content");
    snprintf(k_data, sizeof(k_data), "$data");
    size_t found_count[MARKER_SLOT + 1];
    memset(found_count, 0, sizeof(found_count));
    for (size_t i = 0; i <= MARKER_SLOT; i++) { found_sec[i] = -1; found_tok[i] = 0; found_state[i] = 0; }
    *n_lists = 0;

    for (uint32_t si = 0; si < j->n; si++) {
        const uint8_t *t = j->buf + j->off[si];
        size_t n = j->sz[si], c1 = 0, c2 = 0;
        find_str(t, n, k_ids, &c1);
        find_str(t, n, k_states, &c2);
        if (!c1 && !c2) continue;
        if (c1 != 1 || c2 != 1)
            return fail(err, err_sz, "unlock list section does not hold both arrays once");
        if (*n_lists >= MAX_UNLOCK_LISTS) return fail(err, err_sz, "too many unlock list sections");
        gj_span payload;
        if (g6_payload_span(t, n, j->hash[si], &payload) < 0 || t[payload.s] != '{')
            return fail(err, err_sz, "unlock list section layout is not recognized");
        gj_span ids_obj, states_obj;
        if (gj_member(t, n, payload.s, k_ids, &ids_obj) != 0 ||
            gj_member(t, n, payload.s, k_states, &states_obj) != 0)
            return fail(err, err_sz, "unlock list arrays are missing");
        gj_span content;
        if (gj_member(t, n, ids_obj.s, "$content", &content) != 0 ||
            !gj_tok_streq(t, content, "int_array"))
            return fail(err, err_sz, "UnlockItemHashArray is not an int_array");
        if (gj_member(t, n, states_obj.s, "$content", &content) != 0 ||
            !gj_tok_streq(t, content, "char_array"))
            return fail(err, err_sz, "UnlockItemPackedDataArray is not a char_array");
        gj_span ids_c, states_c;
        int rid = gj_data_span(t, n, ids_obj.s, &ids_c);
        int rst = gj_data_span(t, n, states_obj.s, &states_c);
        if (rid < 0 || rst < 0) return fail(err, err_sz, "unlock list arrays are malformed");
        if (rid == 1) ids_c.s = ids_c.e = 0;
        if (rst == 1) states_c.s = states_c.e = 0;

        /* Collect ids and states tokens in lockstep. */
        size_t pos_i = ids_c.s, pos_s = states_c.s, tokidx = 0;
        gj_span itok, stok;
        for (;;) {
            int ri = gj_next_token(t, n, &pos_i, ids_c.e, &itok);
            int rs = gj_next_token(t, n, &pos_s, states_c.e, &stok);
            if (ri < 0 || rs < 0) return fail(err, err_sz, "unlock list array is malformed");
            if (ri == 0 && rs == 0) break;
            if (ri != rs) return fail(err, err_sz, "unlock list arrays have different lengths");
            long long iv = 0, sv = 0;
            if (gj_i64(t, itok, &iv) < 0) return fail(err, err_sz, "unlock id is not an integer");
            if (gj_i64(t, stok, &sv) < 0 || sv < 0 || sv > 255)
                return fail(err, err_sz, "unlock state is not a byte");
            uint32_t u = (uint32_t)iv;
            for (size_t w = 0; w <= MARKER_SLOT; w++) {
                if (wanted[w] == u) {
                    if (found_count[w] || u == 0) {
                        /* ids are unique; a repeated wanted id is a layout error */
                        if (found_count[w]) return fail(err, err_sz, "unlock id appears more than once");
                    }
                    found_count[w] = 1;
                    found_sec[w] = (int)*n_lists;
                    found_tok[w] = tokidx;
                    found_state[w] = (int)sv;
                }
            }
            tokidx++;
        }
        lists[*n_lists].sec_idx = si;
        lists[*n_lists].content = states_c;
        lists[*n_lists].ntokens = tokidx;
        (*n_lists)++;
    }
    for (size_t w = 0; w <= MARKER_SLOT; w++)
        if (!found_count[w])
            return fail(err, err_sz, "one of the 62 cheats or the story marker is missing from the unlock lists");
    return 0;
}

static void wanted_ids(uint32_t wanted[MARKER_SLOT + 1]) {
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++) wanted[i] = G6_CHEATS[i].unlock;
    wanted[MARKER_SLOT] = STORY_MARKER;
}

int g6_cheats_apply(gjsav_t *j, int all, const uint32_t *ids, size_t n_ids,
                    int story_flag, gj_buf *log, char *err, size_t err_sz) {
    if (!all && n_ids == 0 && !story_flag) return fail(err, err_sz, "cheats edit names no cheats");
    int chosen[G6_CHEAT_COUNT];
    memset(chosen, 0, sizeof(chosen));
    if (all) {
        for (size_t i = 0; i < G6_CHEAT_COUNT; i++) chosen[i] = 1;
    } else {
        for (size_t a = 0; a < n_ids; a++) {
            int found = 0;
            for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
                if (G6_CHEATS[i].unlock == ids[a] || G6_CHEATS[i].tracker == ids[a]) {
                    chosen[i] = 1;
                    found = 1;
                    break;
                }
            }
            if (!found) return fail(err, err_sz, "unknown_challenge: not one of the 62 story cheats");
        }
    }

    const uint8_t *t = NULL;
    size_t n = 0, sec_idx = 0;
    if (g6_section(j, SEC_CHALLENGES, &t, &n, &sec_idx, err, err_sz) < 0) return -1;
    cheat_rec_t recs[G6_CHEAT_COUNT];
    if (parse_cheat_records(t, n, recs, err, err_sz) < 0) return -1;

    int trackers_to_complete = 0;
    gj_edits ed;
    gj_edits_init(&ed);
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
        if (!chosen[i]) continue;
        for (size_t k = 0; k < G6_CHEAT_COUNT; k++) {
            if (G6_CHEATS[i].tracker != recs[k].tracker) continue;
            if (!recs[k].done) {
                if (gj_edits_add(&ed, recs[k].done_span.s, recs[k].done_span.e, "true", 4) < 0 ||
                    gj_edits_add(&ed, recs[k].param.s, recs[k].param.e, EMPTY_PARAM, strlen(EMPTY_PARAM)) < 0) {
                    gj_edits_free(&ed);
                    return fail(err, err_sz, "out of memory");
                }
                trackers_to_complete++;
            }
            break;
        }
    }
    if (ed.n) {
        uint8_t *nt = NULL;
        size_t nl = 0;
        if (gj_edits_apply(&ed, t, n, &nt, &nl) < 0) {
            gj_edits_free(&ed);
            return fail(err, err_sz, "challenges edit failed");
        }
        gj_edits_free(&ed);
        int rr = gjsav_replace(j, sec_idx, nt, nl, err, err_sz);
        free(nt);
        if (rr < 0) return -1;
    } else {
        gj_edits_free(&ed);
    }

    /* Unlock lists */
    uint32_t wanted[MARKER_SLOT + 1];
    wanted_ids(wanted);
    int found_sec[MARKER_SLOT + 1], found_state[MARKER_SLOT + 1];
    size_t found_tok[MARKER_SLOT + 1];
    unlock_list_t lists[MAX_UNLOCK_LISTS];
    size_t n_lists = 0;
    if (parse_unlock_lists(j, wanted, found_sec, found_tok, found_state, lists, &n_lists, err, err_sz) < 0)
        return -1;

    int old_state[MARKER_SLOT + 1];
    memcpy(old_state, found_state, sizeof(old_state));
    int set_state[MARKER_SLOT + 1];
    memset(set_state, 0, sizeof(set_state));
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++)
        if (chosen[i] && !(found_state[i] & 2)) set_state[i] = found_state[i] | 2;
    if (story_flag && !(found_state[MARKER_SLOT] & 2)) set_state[MARKER_SLOT] = found_state[MARKER_SLOT] | 2;

    /* Apply per list section. */
    for (size_t li = 0; li < n_lists; li++) {
        int dirty = 0;
        for (size_t w = 0; w <= MARKER_SLOT; w++)
            if (set_state[w] && found_sec[w] == (int)li) dirty = 1;
        if (!dirty) continue;
        const uint8_t *lt = j->buf + j->off[lists[li].sec_idx];
        size_t ln = j->sz[lists[li].sec_idx];
        gj_span content = lists[li].content;
        gj_buf joined;
        gj_buf_init(&joined);
        size_t pos = content.s, tokidx = 0;
        gj_span stok;
        int rr;
        while ((rr = gj_next_token(lt, ln, &pos, content.e, &stok)) == 1) {
            int newval = -1;
            for (size_t w = 0; w <= MARKER_SLOT; w++) {
                if (set_state[w] && found_sec[w] == (int)li && found_tok[w] == tokidx) {
                    newval = set_state[w];
                    break;
                }
            }
            if (tokidx) gj_buf_putc(&joined, ',');
            if (newval >= 0) gj_buf_printf(&joined, "%d", newval);
            else gj_buf_put(&joined, lt + stok.s, stok.e - stok.s);
            tokidx++;
        }
        if (rr < 0) {
            gj_buf_free(&joined);
            return fail(err, err_sz, "unlock list array became malformed");
        }
        if (content.e < content.s || (content.e == content.s && joined.len == 0)) {
            gj_buf_free(&joined);
            continue;
        }
        gj_edits le;
        gj_edits_init(&le);
        gj_edits_add(&le, content.s, content.e, joined.data ? joined.data : "", joined.len);
        gj_buf_free(&joined);
        uint8_t *nt = NULL;
        size_t nl = 0;
        int ra = gj_edits_apply(&le, lt, ln, &nt, &nl);
        gj_edits_free(&le);
        if (ra < 0) return fail(err, err_sz, "unlock list edit failed");
        int rw = gjsav_replace(j, lists[li].sec_idx, nt, nl, err, err_sz);
        free(nt);
        if (rw < 0) return -1;
    }

    /* Read back: chosen cheats unlocked + trackers done, marker as requested. */
    if (g6_section(j, SEC_CHALLENGES, &t, &n, &sec_idx, err, err_sz) < 0) return -1;
    if (parse_cheat_records(t, n, recs, err, err_sz) < 0) return -1;
    if (parse_unlock_lists(j, wanted, found_sec, found_tok, found_state, lists, &n_lists, err, err_sz) < 0)
        return -1;
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
        if (!chosen[i]) continue;
        if (!(found_state[i] & 2)) return fail(err, err_sz, "verify_failed: cheat state was not set");
        int done = 0;
        for (size_t k = 0; k < G6_CHEAT_COUNT; k++)
            if (recs[k].tracker == G6_CHEATS[i].tracker) done = recs[k].done;
        if (!done) return fail(err, err_sz, "verify_failed: cheat tracker was not completed");
    }
    int marker_set = (found_state[MARKER_SLOT] & 2) != 0;
    int marker_expected = ((old_state[MARKER_SLOT] & 2) != 0) || story_flag;
    if (marker_set != marker_expected)
        return fail(err, err_sz, "verify_failed: story marker state is wrong");

    int unlocked_count = 0;
    for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
        if (!chosen[i]) continue;
        if (set_state[i]) unlocked_count++;
    }
    if (log && (unlocked_count || trackers_to_complete || set_state[MARKER_SLOT]))
        gj_buf_printf(log, "cheats: %d unlocked, %d trackers completed%s\n",
                      unlocked_count, trackers_to_complete,
                      set_state[MARKER_SLOT] ? ", story flag set" : "");
    return 0;
}

int g6_cheats_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    if (g6_section((gjsav_t *)j, SEC_CHALLENGES, &t, &n, &si, err, err_sz) < 0) return -1;
    cheat_rec_t recs[G6_CHEAT_COUNT];
    char problem[160] = {0};
    int have_recs = parse_cheat_records(t, n, recs, problem, sizeof(problem)) == 0;
    uint32_t wanted[MARKER_SLOT + 1];
    wanted_ids(wanted);
    int found_sec[MARKER_SLOT + 1], found_state[MARKER_SLOT + 1];
    size_t found_tok[MARKER_SLOT + 1];
    unlock_list_t lists[MAX_UNLOCK_LISTS];
    size_t n_lists = 0;
    char perr[160] = {0};
    int have_lists = parse_unlock_lists((gjsav_t *)j, wanted, found_sec, found_tok, found_state,
                                        lists, &n_lists, perr, sizeof(perr)) == 0;
    if (!have_recs) snprintf(problem, sizeof(problem), "%s", have_lists ? "challenges" : "challenges");
    if (!have_lists) snprintf(problem, sizeof(problem), "%s", "unlock lists");
    int ok = have_recs && have_lists;
    int unlocked = 0, done = 0;
    if (ok) {
        for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
            if (found_state[i] & 2) unlocked++;
            for (size_t k = 0; k < G6_CHEAT_COUNT; k++)
                if (recs[k].tracker == G6_CHEATS[i].tracker && recs[k].done) done++;
        }
    }
    gj_buf_puts(out, "{\"problem\":");
    if (ok) gj_buf_puts(out, "null");
    else { gj_buf_putc(out, '"'); gj_buf_puts(out, have_recs ? "unlock lists" : "challenges"); gj_buf_putc(out, '"'); }
    gj_buf_printf(out, ",\"total\":%d,\"unlocked\":%d,\"trackers_done\":%d,\"story_flag\":%s,\"list\":[",
                  G6_CHEAT_COUNT, unlocked, done,
                  ok && (found_state[MARKER_SLOT] & 2) ? "true" : "false");
    if (ok) {
        for (size_t i = 0; i < G6_CHEAT_COUNT; i++) {
            int tdone = 0;
            for (size_t k = 0; k < G6_CHEAT_COUNT; k++)
                if (recs[k].tracker == G6_CHEATS[i].tracker) tdone = recs[k].done;
            if (i) gj_buf_putc(out, ',');
            gj_buf_puts(out, "{\"name\":\"");
            gj_buf_esc(out, G6_CHEATS[i].name);
            gj_buf_printf(out, "\",\"unlock\":\"%08x\",\"tracker\":\"%08x\",\"buttons\":\"",
                          G6_CHEATS[i].unlock, G6_CHEATS[i].tracker);
            gj_buf_esc(out, G6_CHEATS[i].buttons);
            gj_buf_printf(out, "\",\"state\":%d,\"unlocked\":%s,\"tracker_done\":%s}",
                          found_state[i], (found_state[i] & 2) ? "true" : "false",
                          tdone ? "true" : "false");
        }
    }
    gj_buf_puts(out, "]}");
    return 0;
}
