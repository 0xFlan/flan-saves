/* Host driver for the GTA VI money port (gta6_inventory.c / gta6_money.h), for backend/tests/golden_money.py.
 *   money_tool scan  IN_JSAV                      money.scan as JSON (g6_money_scan)
 *   money_tool patch IN_JSAV CHANGES_JSON OUT     money.patch(b, changes) (g6_money_parse + g6_money_patch)
 *   money_tool apply IN_JSAV CHANGES_JSON OUT     the older entry point (g6_money_apply: no stacks / repair)
 * CHANGES_JSON holds the change list, e.g. [{"inv":0,"idx":1154,"value":1998491,"newValue":2000000}].
 * Port of Save Garage money.py (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_money.h"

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
    if (argc < 3) {
        fprintf(stderr, "usage: money_tool scan IN | patch IN CHANGES OUT | apply IN CHANGES OUT\n");
        return 2;
    }
    size_t n = 0;
    unsigned char *in = slurp(argv[2], &n);
    if (!in) { fprintf(stderr, "error: cannot read %s\n", argv[2]); return 2; }
    gjsav_t j;
    if (gjsav_load(in, n, &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    free(in);
    int rc = -1;
    gj_buf out, log;
    gj_buf_init(&out);
    gj_buf_init(&log);
    if (!strcmp(argv[1], "scan")) {
        rc = g6_money_scan(&j, &out, err, sizeof err);
        if (rc == 0) puts(out.data ? out.data : "");
    } else if (argc >= 5 && (!strcmp(argv[1], "patch") || !strcmp(argv[1], "apply"))) {
        size_t en = 0;
        unsigned char *ed = slurp(argv[3], &en);
        if (!ed) { fprintf(stderr, "error: cannot read %s\n", argv[3]); return 2; }
        gj_span arr;
        if (gj_value(ed, en, 0, &arr) < 0) { fprintf(stderr, "error: bad_request: changes are not JSON\n"); return 1; }
        g6_money_choice_t c;
        if (g6_money_parse(ed, en, arr, &c, err, sizeof err) == 0) {
            if (!strcmp(argv[1], "patch")) {
                rc = g6_money_patch(&j, &c, &log, err, sizeof err);
            } else {
                g6_change_t *old = calloc(c.n ? c.n : 1, sizeof(*old));
                for (size_t i = 0; i < c.n; i++) {
                    old[i].inv = c.v[i].inv.i; old[i].idx = c.v[i].idx.i;
                    old[i].oldv = c.v[i].value.i; old[i].newv = c.v[i].new_value.i;
                }
                rc = g6_money_apply(&j, old, c.n, &log, err, sizeof err);
                free(old);
            }
            g6_money_free(&c);
        }
        free(ed);
        if (rc == 0) {
            uint8_t *b = NULL;
            size_t bl = 0;
            gjsav_take(&j, &b, &bl);
            FILE *o = fopen(argv[4], "wb");
            if (!o || fwrite(b, 1, bl, o) != bl) { fprintf(stderr, "error: cannot write %s\n", argv[4]); rc = -1; }
            if (o) fclose(o);
            free(b);
            if (log.data) fputs(log.data, stdout);
        }
    } else {
        fprintf(stderr, "usage: money_tool scan IN | patch IN CHANGES OUT | apply IN CHANGES OUT\n");
        return 2;
    }
    if (rc != 0) { fprintf(stderr, "error: %s\n", err); gjsav_free(&j); }
    gj_buf_free(&out);
    gj_buf_free(&log);
    return rc == 0 ? 0 : 1;
}
