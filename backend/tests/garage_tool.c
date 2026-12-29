/* Host driver for the garage port (golden tests against Save Garage's garage.py).
 *   garage_tool apply   IN_JSAV CHOICE_JSON OUT_JSAV   garage.apply(choice) -> OUT (exit 1 and "error: code" on refusal)
 *   garage_tool inspect IN_JSAV                        the inspect JSON
 * Builds standalone with the JSAV/JSON core and the gta6_garage*.c files (see backend/tests/golden_garage.py). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_garage.h"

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
        fprintf(stderr, "usage: garage_tool apply IN CHOICE OUT | inspect IN\n");
        return 2;
    }
    size_t n = 0;
    unsigned char *in = slurp(argv[2], &n);
    if (!in) { fprintf(stderr, "error: cannot read %s\n", argv[2]); return 2; }
    gjsav_t j;
    if (gjsav_load(in, n, &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 2; }
    gjsav_begin_feature(&j);
    if (!strcmp(argv[1], "inspect")) {
        gj_buf out;
        gj_buf_init(&out);
        if (g6_garage_inspect(&j, &out, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        fwrite(out.data, 1, out.len, stdout);
        putchar('\n');
        return 0;
    }
    if (!strcmp(argv[1], "apply") && argc >= 5) {
        size_t cn = 0;
        unsigned char *cj = slurp(argv[3], &cn);
        if (!cj) { fprintf(stderr, "error: cannot read %s\n", argv[3]); return 2; }
        gj_span obj;
        if (gj_value(cj, cn, 0, &obj) < 0) { fprintf(stderr, "error: bad_request\n"); return 1; }
        g6_garage_choice_t c;
        if (g6_garage_parse(cj, cn, obj, &c, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        gj_buf log;
        gj_buf_init(&log);
        if (g6_garage_apply(&j, &c, &log, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        uint8_t *outb;
        size_t on;
        gjsav_take(&j, &outb, &on);
        FILE *f = fopen(argv[4], "wb");
        fwrite(outb, 1, on, f);
        fclose(f);
        printf("[%.*s]\n", (int)log.len, log.data ? log.data : "");
        g6_garage_free(&c);
        return 0;
    }
    fprintf(stderr, "usage\n");
    return 2;
}
