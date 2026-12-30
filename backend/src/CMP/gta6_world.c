/* GTA VI world edits: time of day, health and armour.
 * Ported from SaveGarage 1.63.1 world.py (GPL-3.0; see GTA6-NOTICE.txt).
 * Time is written to three places the game keeps equal: the clock in
 * SimpleVariables, its copy in Persistence, and ScriptInitialSpawn's
 * LastTimeOfDay (UTC epoch seconds for the same date and new time, the date
 * itself unchanged). Health is PlayerPed's fHealth (1..250). "armour":"full"
 * raises every outfit armour part to its fMaxArmour. */
#include "gta6_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEC_SIMPLE 0x765fb4e3u
#define SEC_PERSIST 0x5399d3f4u
#define SEC_SPAWN 0xec2a7ce9u
#define SEC_PED 0xe528fe31u
#define SEC_LOOKS 0x9653b39du

#define WRAP_CODE "$0x7a47cb05"
#define WRAP_SCRIPT "$0x24d043f2"
#define K_HOUR 0xc8893d05u
#define K_MINUTE 0xfb8c5018u
#define K_SECOND 0xae65d6cbu
#define K_DAY 0xdbcb068bu
#define K_MONTH 0xbb64a995u
#define K_YEAR 0x9ebbbabfu
#define K_SPAWN_DATA 0xdee94c27u
#define K_LAST_TIME 0x98775f68u
#define K_PED_HEALTH 0x0834e1d0u
#define K_OUTFITS 0x32fe6867u
#define K_ARMOUR_PARTS 0x5e8a4ee1u
#define K_ARMOUR 0x45b925e3u
#define K_MAX_ARMOUR 0x9f8e2fa0u

typedef struct { long long hour, minute, second, day, month, year; } wclock_t;

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static int layout_fail(char *err, size_t err_sz, const char *what) {
    char msg[160];
    snprintf(msg, sizeof(msg), "layout_changed: world %s layout is not recognized", what);
    return fail(err, err_sz, msg);
}

static int world_section(gjsav_t *j, uint32_t sec, const char *wrapper,
                         const uint8_t **t, size_t *tn, size_t *idx, gj_span *payload,
                         char *err, size_t err_sz) {
    if (g6_section(j, sec, t, tn, idx, err, err_sz) < 0) return -1;
    const uint8_t *tx = *t;
    size_t n = *tn;
    gj_span w;
    if (n < 2 || tx[0] != '{' || gj_member(tx, n, 0, wrapper, &w) != 0 ||
        w.s >= n || tx[w.s] != '{')
        return layout_fail(err, err_sz, "section wrapper");
    char key[16];
    g6_hexkey(key, sizeof(key), sec);
    gj_span p;
    if (gj_member(tx, n, w.s, key, &p) != 0 || p.s >= n || tx[p.s] != '{')
        return layout_fail(err, err_sz, "section payload");
    *payload = p;
    return 0;
}

/* Iterate the i-th child of an object or array container. 0 found, 1 end, -1 bad. */
static int child_n(const uint8_t *t, size_t n, gj_span c, size_t i, gj_span *val) {
    if (c.s >= n) return -1;
    if (t[c.s] == '{') {
        gj_span key;
        return gj_member_n(t, n, c.s, i, &key, val);
    }
    if (t[c.s] == '[') return gj_array_n(t, n, c.s, i, val);
    return -1;
}

static int payload_member(const uint8_t *t, size_t n, gj_span payload, uint32_t key, gj_span *val) {
    char k[16];
    g6_hexkey(k, sizeof(k), key);
    return gj_member(t, n, payload.s, k, val);
}

static int clock_fields(const uint8_t *t, size_t n, gj_span payload, wclock_t *c) {
    static const uint32_t keys[6] = {K_HOUR, K_MINUTE, K_SECOND, K_DAY, K_MONTH, K_YEAR};
    long long *dst[6] = {&c->hour, &c->minute, &c->second, &c->day, &c->month, &c->year};
    for (int i = 0; i < 6; i++) {
        gj_span v;
        if (payload_member(t, n, payload, keys[i], &v) != 0) return -1;
        if (gj_i64(t, v, dst[i]) < 0) return -1;
    }
    return 0;
}

static int apply_section_edits(gjsav_t *j, size_t idx, const uint8_t *t, size_t tn,
                               gj_edits *ed, char *err, size_t err_sz) {
    uint8_t *nt = NULL;
    size_t nl = 0;
    if (gj_edits_apply(ed, t, tn, &nt, &nl) < 0) {
        nt = NULL;
    }
    if (!nt) return fail(err, err_sz, "world edit failed to apply");
    int r = gjsav_replace(j, idx, nt, nl, err, err_sz);
    free(nt);
    return r;
}

/* Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's algorithm). */
static long long days_from_civil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

static long long epoch_utc(const wclock_t *c, int h, int m, int s) {
    return days_from_civil(c->year, (unsigned)(c->month + 1), (unsigned)c->day) * 86400LL +
           (long long)h * 3600 + (long long)m * 60 + s;
}

/* The date of a day count since 1970-01-01 (Howard Hinnant's civil_from_days); month 1-12. */
static void civil_from_days(long long z, long long *y, unsigned *m, unsigned *d) {
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (long long)yoe + era * 400 + (*m <= 2);
}

static int payload_member_n(const uint8_t *t, size_t n, gj_span payload, uint32_t key, gj_span *val) {
    return payload_member(t, n, payload, key, val);
}

static int apply_time(gjsav_t *j, const g6_edits_t *e, gj_buf *log, char *err, size_t err_sz) {
    if (e->world_hour < 0 || e->world_hour > 23 || e->world_minute < 0 || e->world_minute > 59 ||
        e->world_second < 0 || e->world_second > 59)
        return fail(err, err_sz, "bad_time: time must be hour 0-23, minute 0-59, second 0-59");

    const uint8_t *t = NULL;
    size_t tn = 0, idx = 0;
    gj_span payload;
    wclock_t old;
    if (world_section(j, SEC_SIMPLE, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    if (clock_fields(t, tn, payload, &old) < 0) return layout_fail(err, err_sz, "clock");
    if (old.month < 0 || old.month > 11 || old.day < 1 || old.day > 31 || old.year < 1970 || old.year > 2199)
        return layout_fail(err, err_sz, "clock date");
    if (e->world_days < 0 || e->world_days > 30) return fail(err, err_sz, "bad_time: days must be from 0 to 30");
    long long epoch = epoch_utc(&old, e->world_hour, e->world_minute, e->world_second) + e->world_days * 86400LL;
    /* days later: the date moves with the clock (world.py writes day, month from 0 and year only then) */
    long long ny = old.year;
    unsigned nm = 0, nd = 0;
    civil_from_days(epoch >= 0 ? epoch / 86400 : (epoch - 86399) / 86400, &ny, &nm, &nd);

    for (int which = 0; which < 2; which++) {
        uint32_t sec = which == 0 ? SEC_SIMPLE : SEC_PERSIST;
        if (world_section(j, sec, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
        wclock_t cur;
        if (clock_fields(t, tn, payload, &cur) < 0) return layout_fail(err, err_sz, "clock");
        gj_span sv, mv, sev;
        if (payload_member_n(t, tn, payload, K_HOUR, &sv) != 0 ||
            payload_member_n(t, tn, payload, K_MINUTE, &mv) != 0 ||
            payload_member_n(t, tn, payload, K_SECOND, &sev) != 0)
            return layout_fail(err, err_sz, "clock");
        gj_span dv, mov, yv;
        if (e->world_days && (payload_member_n(t, tn, payload, K_DAY, &dv) != 0 || payload_member_n(t, tn, payload, K_MONTH, &mov) != 0 ||
                              payload_member_n(t, tn, payload, K_YEAR, &yv) != 0))
            return layout_fail(err, err_sz, "clock");
        gj_edits ed;
        gj_edits_init(&ed);
        char tok[32];
        snprintf(tok, sizeof(tok), "%d", e->world_hour);
        int a = gj_edits_add(&ed, sv.s, sv.e, tok, strlen(tok));
        snprintf(tok, sizeof(tok), "%d", e->world_minute);
        int b = a == 0 ? gj_edits_add(&ed, mv.s, mv.e, tok, strlen(tok)) : a;
        snprintf(tok, sizeof(tok), "%d", e->world_second);
        int c = b == 0 ? gj_edits_add(&ed, sev.s, sev.e, tok, strlen(tok)) : b;
        if (c == 0 && e->world_days) {
            snprintf(tok, sizeof(tok), "%u", nd);
            c = gj_edits_add(&ed, dv.s, dv.e, tok, strlen(tok));
            snprintf(tok, sizeof(tok), "%u", nm - 1);
            if (c == 0) c = gj_edits_add(&ed, mov.s, mov.e, tok, strlen(tok));
            snprintf(tok, sizeof(tok), "%lld", ny);
            if (c == 0) c = gj_edits_add(&ed, yv.s, yv.e, tok, strlen(tok));
        }
        if (c < 0) { gj_edits_free(&ed); return fail(err, err_sz, "out of memory"); }
        int r = apply_section_edits(j, idx, t, tn, &ed, err, err_sz);
        gj_edits_free(&ed);
        if (r < 0) return -1;
    }

    if (world_section(j, SEC_SPAWN, WRAP_SCRIPT, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    gj_span spawn_data, spawn_obj, last;
    if (gj_member(t, tn, payload.s, "$0x45a134ec", &spawn_data) != 0 || spawn_data.s >= tn ||
        t[spawn_data.s] != '{' || gj_member(t, tn, spawn_data.s, "$0xdee94c27", &spawn_obj) != 0 ||
        spawn_obj.s >= tn || t[spawn_obj.s] != '{' ||
        gj_member(t, tn, spawn_obj.s, "$0x98775f68", &last) != 0)
        return layout_fail(err, err_sz, "spawn time");
    double dummy = 0;
    int dummy_i = 0;
    long long dummy_l = 0;
    if (g6_tok_num(t, last, &dummy, &dummy_i, &dummy_l) < 0) return layout_fail(err, err_sz, "spawn time");
    char tok[32];
    snprintf(tok, sizeof(tok), "%lld", epoch);
    gj_edits ed;
    gj_edits_init(&ed);
    if (gj_edits_add(&ed, last.s, last.e, tok, strlen(tok)) < 0) {
        gj_edits_free(&ed);
        return fail(err, err_sz, "out of memory");
    }
    int r = apply_section_edits(j, idx, t, tn, &ed, err, err_sz);
    gj_edits_free(&ed);
    if (r < 0) return -1;

    (void)K_SPAWN_DATA;
    (void)K_LAST_TIME;
    if (log)
        gj_buf_printf(log, "world: time %02lld:%02lld -> %02d:%02d\n", old.hour, old.minute,
                      e->world_hour, e->world_minute);
    if (log && e->world_days) gj_buf_printf(log, "world: days later 0 -> %d\n", e->world_days);
    return 0;
}

static int apply_health(gjsav_t *j, double health, gj_buf *log, char *err, size_t err_sz) {
    if (!(health >= 1.0 && health <= 250.0))
        return fail(err, err_sz, "out_of_range: health must be between 1 and 250");
    const uint8_t *t = NULL;
    size_t tn = 0, idx = 0;
    gj_span payload, hv;
    if (world_section(j, SEC_PED, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    if (payload_member_n(t, tn, payload, K_PED_HEALTH, &hv) != 0) return layout_fail(err, err_sz, "health");
    double old = 0;
    int is_int = 0;
    long long iv = 0;
    if (g6_tok_num(t, hv, &old, &is_int, &iv) < 0) return layout_fail(err, err_sz, "health");
    char tok[64];
    snprintf(tok, sizeof(tok), "%.6f", health);
    gj_edits ed;
    gj_edits_init(&ed);
    if (gj_edits_add(&ed, hv.s, hv.e, tok, strlen(tok)) < 0) {
        gj_edits_free(&ed);
        return fail(err, err_sz, "out of memory");
    }
    int r = apply_section_edits(j, idx, t, tn, &ed, err, err_sz);
    gj_edits_free(&ed);
    if (r < 0) return -1;
    if (log) gj_buf_printf(log, "world: health %.2f -> %.2f\n", old, health);
    return 0;
}

static int apply_armour(gjsav_t *j, gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, idx = 0;
    gj_span payload, outfits;
    if (world_section(j, SEC_LOOKS, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    if (gj_member(t, tn, payload.s, "$0x32fe6867", &outfits) != 0 ||
        outfits.s >= tn || (t[outfits.s] != '{' && t[outfits.s] != '['))
        return layout_fail(err, err_sz, "outfits");
    gj_edits ed;
    gj_edits_init(&ed);
    double before = 0, after = 0;
    size_t parts = 0, changed = 0;
    for (size_t oi = 0;; oi++) {
        gj_span outfit;
        int r = child_n(t, tn, outfits, oi, &outfit);
        if (r < 0) goto bad;
        if (r == 1) break;
        if (outfit.s >= tn || t[outfit.s] != '{') goto bad;
        gj_span apar;
        if (gj_member(t, tn, outfit.s, "$0x5e8a4ee1", &apar) != 0 || apar.s >= tn ||
            (t[apar.s] != '{' && t[apar.s] != '['))
            goto bad;
        for (size_t pi = 0;; pi++) {
            gj_span part;
            r = child_n(t, tn, apar, pi, &part);
            if (r < 0) goto bad;
            if (r == 1) break;
            if (part.s >= tn || t[part.s] != '{') goto bad;
            gj_span av, mv;
            if (gj_member(t, tn, part.s, "$0x45b925e3", &av) != 0 ||
                gj_member(t, tn, part.s, "$0x9f8e2fa0", &mv) != 0)
                goto bad;
            double cur = 0, mx = 0;
            int ci = 0, mi = 0;
            long long cl = 0, ml = 0;
            if (g6_tok_num(t, av, &cur, &ci, &cl) < 0 || g6_tok_num(t, mv, &mx, &mi, &ml) < 0)
                goto bad;
            parts++;
            before += cur;
            after += mx > cur ? mx : cur;
            if (mx > cur) {
                char tok[64];
                snprintf(tok, sizeof(tok), "%.6f", mx);
                if (gj_edits_add(&ed, av.s, av.e, tok, strlen(tok)) < 0) {
                    gj_edits_free(&ed);
                    return fail(err, err_sz, "out of memory");
                }
                changed++;
            }
        }
    }
    if (parts == 0) {
        gj_edits_free(&ed);
        return layout_fail(err, err_sz, "armour");
    }
    if (changed == 0) {
        gj_edits_free(&ed);
        return 0;
    }
    int rr = apply_section_edits(j, idx, t, tn, &ed, err, err_sz);
    gj_edits_free(&ed);
    if (rr < 0) return -1;
    if (log) gj_buf_printf(log, "world: armour %.2f -> %.2f\n", before, after);
    return 0;
bad:
    gj_edits_free(&ed);
    return layout_fail(err, err_sz, "armour");
}

int g6_world_apply(gjsav_t *j, const g6_edits_t *e, gj_buf *log, char *err, size_t err_sz) {
    if (e->world_has_time && apply_time(j, e, log, err, err_sz) < 0) return -1;
    if (e->world_has_health && apply_health(j, e->world_health, log, err, err_sz) < 0) return -1;
    if (e->world_has_armour && apply_armour(j, log, err, err_sz) < 0) return -1;
    return 0;
}

int g6_world_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    gjsav_t *jw = (gjsav_t *)j;
    const uint8_t *t = NULL;
    size_t tn = 0, idx = 0;
    gj_span payload;
    wclock_t c;
    if (world_section(jw, SEC_SIMPLE, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    if (clock_fields(t, tn, payload, &c) < 0) return layout_fail(err, err_sz, "clock");

    if (world_section(jw, SEC_PED, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) < 0) return -1;
    gj_span hv;
    if (payload_member_n(t, tn, payload, K_PED_HEALTH, &hv) != 0) return layout_fail(err, err_sz, "health");
    double health = 0;
    int hi = 0;
    long long hl = 0;
    if (g6_tok_num(t, hv, &health, &hi, &hl) < 0) return layout_fail(err, err_sz, "health");

    double armour = 0, armour_max = 0;
    int armour_int = 1;
    if (world_section(jw, SEC_LOOKS, WRAP_CODE, &t, &tn, &idx, &payload, err, err_sz) == 0) {
        gj_span outfits;
        if (gj_member(t, tn, payload.s, "$0x32fe6867", &outfits) == 0 &&
            outfits.s < tn && (t[outfits.s] == '{' || t[outfits.s] == '[')) {
            for (size_t oi = 0;; oi++) {
                gj_span outfit;
                int r = child_n(t, tn, outfits, oi, &outfit);
                if (r != 0) break;
                if (outfit.s >= tn || t[outfit.s] != '{') { armour = 0; armour_max = 0; break; }
                gj_span apar;
                if (gj_member(t, tn, outfit.s, "$0x5e8a4ee1", &apar) != 0 ||
                    apar.s >= tn || (t[apar.s] != '{' && t[apar.s] != '[')) continue;
                for (size_t pi = 0;; pi++) {
                    gj_span part;
                    r = child_n(t, tn, apar, pi, &part);
                    if (r != 0) break;
                    if (part.s >= tn || t[part.s] != '{') continue;
                    gj_span av, mv;
                    if (gj_member(t, tn, part.s, "$0x45b925e3", &av) != 0 ||
                        gj_member(t, tn, part.s, "$0x9f8e2fa0", &mv) != 0) continue;
                    double a = 0, m = 0;
                    int ai = 0, mi = 0;
                    long long al = 0, ml = 0;
                    if (g6_tok_num(t, av, &a, &ai, &al) < 0 || g6_tok_num(t, mv, &m, &mi, &ml) < 0) continue;
                    if (!ai || !mi) armour_int = 0;
                    armour += a;
                    armour_max += m;
                }
            }
        }
    }

    gj_buf_printf(out, "{\"clock\":{\"hour\":%lld,\"minute\":%lld,\"second\":%lld,\"day\":%lld,"
                  "\"month\":%lld,\"year\":%lld},\"daysMax\":30,\"health\":", c.hour, c.minute, c.second, c.day,
                  c.month + 1, c.year);
    if (hi) gj_buf_printf(out, "%lld", hl);
    else gj_buf_printf(out, "%.6f", health);
    gj_buf_puts(out, ",\"healthMax\":250.0,\"armour\":");
    if (armour_int) gj_buf_printf(out, "%lld", (long long)(armour + 0.5));
    else gj_buf_printf(out, "%.6f", armour);
    gj_buf_puts(out, ",\"armourMax\":");
    if (armour_int) gj_buf_printf(out, "%lld", (long long)(armour_max + 0.5));
    else gj_buf_printf(out, "%.6f", armour_max);
    gj_buf_puts(out, "}");
    return 0;
}
