/* Host driver for the weapons port (golden tests against Save Garage).
 *   weapons_tool apply   IN_JSAV EDITS_JSON OUT_JSAV   apply {"gunGear"|"guns"|"items"|"fixVariants"|"consumables": choice}
 *                                                      in Save Garage's order (savedit.apply), one feature each
 *   weapons_tool inspect IN_JSAV guns|items|gunGear|consumables|fixVariants
 * Exit 0 ok, 1 refused (stderr "error: <code>[: detail]"), 2 usage. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/CMP/gta6_internal.h"
#include "../src/CMP/gta6_weapons.h"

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

int main(int argc, char **argv) {
    char err[512] = {0};
    if (argc < 4) { fprintf(stderr, "usage: weapons_tool apply|inspect ...\n"); return 2; }
    size_t n = 0;
    unsigned char *in = slurp(argv[2], &n);
    if (!in) { fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    gjsav_t j;
    if (gjsav_load(in, n, &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    int rc = 0;
    gj_buf log;
    gj_buf_init(&log);
    if (!strcmp(argv[1], "inspect")) {
        gj_buf out;
        gj_buf_init(&out);
        const char *k = argv[3];
        if (!strcmp(k, "guns")) rc = g6_guns_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "items")) rc = g6_items_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "gunGear")) rc = g6_gungear_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "consumables")) rc = g6_consumables_inspect(&j, &out, err, sizeof err);
        else if (!strcmp(k, "fixVariants")) rc = g6_fix_variants_inspect(&j, &out, err, sizeof err);
        else { fprintf(stderr, "unknown inspect key\n"); return 2; }
        if (rc == 0) { gj_buf_putc(&out, 0); puts(out.data); }
        gj_buf_free(&out);
    } else if (!strcmp(argv[1], "apply") && argc >= 5) {
        size_t en = 0;
        char *ed = (char *)slurp(argv[3], &en);
        if (!ed) { fprintf(stderr, "cannot read %s\n", argv[3]); return 2; }
        const uint8_t *t = (const uint8_t *)ed;
        gj_span root;
        if (gj_value(t, en, 0, &root) < 0 || t[root.s] != '{') { fprintf(stderr, "error: bad_request\n"); return 1; }
        static const char *const ORDER[] = {"gunGear", "guns", "items", "fixVariants", "consumables"};
        for (int k = 0; k < 5 && rc == 0; k++) {
            gj_span v;
            if (gj_member(t, en, root.s, ORDER[k], &v) != 0) continue;
            gjsav_begin_feature(&j);
            if (!strcmp(ORDER[k], "guns")) {
                g6_guns_choice_t *c = NULL;
                rc = g6_guns_parse(t, en, v, &c, err, sizeof err);
                if (rc == 0) rc = g6_guns_apply(&j, c, &log, err, sizeof err);
                g6_guns_free(c);
            } else if (!strcmp(ORDER[k], "items")) {
                g6_items_choice_t *c = NULL;
                rc = g6_items_parse(t, en, v, &c, err, sizeof err);
                if (rc == 0) rc = g6_items_apply(&j, c, &log, err, sizeof err);
                g6_items_free(c);
            } else if (!strcmp(ORDER[k], "gunGear")) {
                g6_gungear_choice_t *c = NULL;
                rc = g6_gungear_parse(t, en, v, &c, err, sizeof err);
                if (rc == 0) rc = g6_gungear_apply(&j, c, &log, err, sizeof err);
                g6_gungear_free(c);
            } else if (!strcmp(ORDER[k], "consumables")) {
                g6_cons_choice_t *c = NULL;
                rc = g6_consumables_parse(t, en, v, &c, err, sizeof err);
                if (rc == 0) rc = g6_consumables_apply(&j, c, &log, err, sizeof err);
                g6_consumables_free(c);
            } else {
                int on = 0;
                rc = g6_fix_variants_parse(t, en, v, &on, err, sizeof err);
                if (rc == 0 && on) rc = g6_fix_variants_apply(&j, &log, err, sizeof err);
            }
        }
        if (rc == 0) {
            uint8_t *ob = NULL;
            size_t ol = 0;
            gjsav_take(&j, &ob, &ol);
            FILE *o = fopen(argv[4], "wb");
            fwrite(ob, 1, ol, o);
            fclose(o);
            free(ob);
            if (log.len) fwrite(log.data, 1, log.len, stdout);
        }
        free(ed);
    } else {
        fprintf(stderr, "usage\n");
        return 2;
    }
    gj_buf_free(&log);
    if (rc != 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    return 0;
}
