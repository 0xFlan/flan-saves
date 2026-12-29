/* Host driver for the attributes / world extras / raw tools ports (golden tests against Save Garage).
 *   statsworld_tool apply   IN_JSAV EDITS_JSON OUT_JSAV   apply {"<feature>": choice, ...} in the given order,
 *                                                         one Save Garage module call (begin_feature) per key
 *   statsworld_tool inspect IN_JSAV KEY [ARG]             print a read() JSON
 *   statsworld_tool copy    SRC_JSAV DST_JSAV STATS_JSON  copyedits._stats translation
 * Features: player, levels, levelsRepair, growth, stats, radio, news, contacts, teleport, raw.
 * Inspect keys: player, levels, growth, statsTable, statsPage (ARG: query JSON), radio, news, contacts, teleport,
 *   ground (ARG: {"x","y","level"}), sections, node (ARG: {"section","path","offset","limit"}), missions,
 *   progressStory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/CMP/gta6_attrs.h"
/* gta6_browse.h: not written yet */
#include "../src/CMP/gta6_sw.h"
/* worldx not written yet */

static unsigned char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; *len = (size_t)n; }
    return b;
}

static int load(const char *path, gjsav_t *j, char *err, size_t esz) {
    size_t n = 0;
    unsigned char *b = slurp(path, &n);
    if (!b) { snprintf(err, esz, "cannot read %s", path); return -1; }
    int r = gjsav_load(b, n, j, err, esz);
    free(b);
    return r;
}

static int apply_one(gjsav_t *j, const uint8_t *t, size_t n, gj_span k, gj_span v, gj_buf *log, char *err, size_t esz) {
    char key[32];
    size_t kl = k.e - k.s;
    if (kl >= sizeof key) kl = sizeof key - 1;
    memcpy(key, t + k.s, kl);
    key[kl] = 0;
    gjsav_begin_feature(j);
    if (!strcmp(key, "player")) {
        g6_player_choice_t c;
        if (g6_player_parse(t, n, v, &c, err, esz) < 0) return -1;
        return g6_player_apply(j, &c, log, err, esz);
    }
    if (!strcmp(key, "levels")) {
        g6_levels_choice_t c;
        if (g6_levels_parse(t, n, v, &c, err, esz) < 0) return -1;
        return g6_levels_apply(j, &c, log, err, esz);
    }
    if (!strcmp(key, "levelsRepair")) return g6_levels_repair(j, log, err, esz);
    if (!strcmp(key, "growth")) {
        g6_growth_choice_t c;
        if (g6_growth_parse(t, n, v, &c, err, esz) < 0) return -1;
        return g6_growth_apply(j, &c, log, err, esz);
    }
    if (!strcmp(key, "stats")) {
        g6_allstats_choice_t c;
        if (g6_allstats_parse(t, n, v, &c, err, esz) < 0) return -1;
        int r = g6_allstats_apply(j, &c, log, err, esz);
        g6_allstats_free(&c);
        return r;
    }
    snprintf(err, esz, "bad_request: unknown feature %s", key);
    return -1;
}

int main(int argc, char **argv) {
    char err[512] = {0};
    int rc = -1;
    gj_buf out;
    gj_buf_init(&out);
    if (argc >= 5 && !strcmp(argv[1], "apply")) {
        gjsav_t j;
        size_t en = 0;
        unsigned char *ed = slurp(argv[3], &en);
        if (!ed || load(argv[2], &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", ed ? err : "cannot read edits"); return 2; }
        sw_kv *m;
        size_t c;
        gj_span root;
        if (gj_value(ed, en, 0, &root) < 0 || sw_members(ed, en, root.s, &m, &c) < 0) { fprintf(stderr, "error: bad edits\n"); return 2; }
        gj_buf log;
        gj_buf_init(&log);
        rc = 0;
        for (size_t i = 0; i < c && rc == 0; i++) rc = apply_one(&j, ed, en, m[i].k, m[i].v, &log, err, sizeof err);
        free(m);
        if (rc == 0) {
            uint8_t *b;
            size_t bl;
            gjsav_take(&j, &b, &bl);
            FILE *o = fopen(argv[4], "wb");
            fwrite(b, 1, bl, o);
            fclose(o);
            free(b);
        } else gjsav_free(&j);
        if (log.len) fwrite(log.data, 1, log.len, stdout);
        gj_buf_free(&log);
        free(ed);
    } else if (argc >= 4 && !strcmp(argv[1], "inspect")) {
        gjsav_t j;
        if (load(argv[2], &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 2; }
        const char *k = argv[3], *arg = argc > 4 ? argv[4] : "{}";
        if (!strcmp(k, "player")) rc = g6_player_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "levels")) rc = g6_levels_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "growth")) rc = g6_growth_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "statsTable")) rc = g6_allstats_table(&j, &out, err, sizeof err);
        else if (!strcmp(k, "statsPage")) rc = g6_allstats_page(&j, arg, &out, err, sizeof err);
        else snprintf(err, sizeof err, "unknown inspect key");
        gjsav_free(&j);
    } else if (argc >= 5 && !strcmp(argv[1], "copy")) {
        gjsav_t a, b;
        size_t en = 0;
        unsigned char *ed = slurp(argv[4], &en);
        if (!ed || load(argv[2], &a, err, sizeof err) < 0 || load(argv[3], &b, err, sizeof err) < 0) {
            fprintf(stderr, "error: %s\n", err);
            return 2;
        }
        gj_span root;
        g6_allstats_choice_t c;
        if (gj_value(ed, en, 0, &root) < 0 || g6_allstats_parse(ed, en, root, &c, err, sizeof err) < 0) rc = -1;
        else {
            rc = g6_allstats_copy(&a, &b, &c, &out, err, sizeof err);
            g6_allstats_free(&c);
        }
        gjsav_free(&a);
        gjsav_free(&b);
        free(ed);
    } else {
        fprintf(stderr, "usage: statsworld_tool apply|inspect|copy ...\n");
        return 2;
    }
    if (out.len) { fwrite(out.data, 1, out.len, stdout); putchar('\n'); }
    gj_buf_free(&out);
    if (rc != 0) fprintf(stderr, "error: %s\n", err);
    return rc == 0 ? 0 : 1;
}
