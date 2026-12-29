/* Host (macOS/Linux) driver for the GTA VI save engine, for golden tests.
 *   g6tool jsav    IN_ASAV OUT_JSAV          decode the ASAV container to JSAV
 *   g6tool inspect DIR [FILE]                inspect JSON (like /api/gta6/inspect)
 *   g6tool stat    DIR BASE QUAL OWNER       one stat
 *   g6tool apply   DIR BODY_JSON_FILE        apply edits in place (like /api/gta6/apply)
 *   g6tool japply  IN_JSAV EDITS_JSON OUT    apply an edits object to a JSAV (golden tests; no snapshot)
 *   g6tool jinspect IN_JSAV                  the inspect of a JSAV (selected_info only)
 * DIR holds the decrypted save folder (e.g. SARC0003 or memory.dat). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/CMP/gta6_save.h"
#include "../src/CMP/second_layer.h"
#include "../src/CMP/gta6_raw.h"
int gta6_inspect_jsav(const uint8_t *in, size_t in_len, char **out_json, char *err, size_t err_sz);
int gta6_apply_jsav(const uint8_t *in, size_t in_len, const char *edits, uint8_t **out, size_t *out_len, char **log_out,
                    char *err, size_t err_sz);

static unsigned char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; *len = (size_t)n; }
    return b;
}

int main(int argc, char **argv) {
    char err[512] = {0};
    char *json = NULL;
    int rc = -1;
    if (argc >= 4 && !strcmp(argv[1], "jsav")) {
        size_t n = 0; unsigned char *in = slurp(argv[2], &n);
        if (!in) { fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
        uint8_t *plain = NULL; size_t plen = 0; uint32_t flags = 0, stored = 0;
        rc = second_layer_decode_buffer(in, n, &plain, &plen, &flags, &stored, err, sizeof err);
        if (rc == 0) { FILE *o = fopen(argv[3], "wb"); fwrite(plain, 1, plen, o); fclose(o); printf("jsav %zu bytes\n", plen); }
    } else if (argc >= 3 && !strcmp(argv[1], "inspect")) {
        rc = gta6_inspect_json(argv[2], argc > 3 ? argv[3] : "", "PPSA01547", "host", &json, err, sizeof err);
    } else if (argc >= 6 && !strcmp(argv[1], "stat")) {
        rc = gta6_stat_json(argv[2], "", argv[3], argv[4], argv[5], &json, err, sizeof err);
    } else if (argc >= 3 && !strcmp(argv[1], "named")) {
        rc = gta6_named_stats_json(argv[2], argc > 3 ? argv[3] : "", &json, err, sizeof err);
    } else if (argc >= 4 && !strcmp(argv[1], "apply")) {
        size_t n = 0; char *body = (char *)slurp(argv[3], &n);
        if (!body) { fprintf(stderr, "cannot read %s\n", argv[3]); return 2; }
        rc = gta6_apply_json(argv[2], "PPSA01547", "/tmp/g6tool_snapshots", "host", body, &json, err, sizeof err);
    } else if (argc >= 3 && !strcmp(argv[1], "jraw")) {
        /* jraw IN_JSAV [SECTION [PATH_JSON [OFFSET]]]: the raw browser's sections, or one node */
        size_t n = 0; unsigned char *in = slurp(argv[2], &n);
        gjsav_t j;
        if (!in || gjsav_load(in, n, &j, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        gj_buf o; gj_buf_init(&o);
        if (argc == 3) rc = g6_raw_sections(&j, &o);
        else rc = g6_raw_node(&j, (uint32_t)strtoul(argv[3], NULL, 16), (const uint8_t *)(argc > 4 ? argv[4] : ""), argc > 4 ? strlen(argv[4]) : 0,
                              argc > 5 ? (size_t)strtoul(argv[5], NULL, 10) : 0, 200, &o, err, sizeof err);
        if (rc == 0) json = gj_buf_take(&o);
    } else if (argc >= 3 && !strcmp(argv[1], "jinspect")) {
        size_t n = 0; unsigned char *in = slurp(argv[2], &n);
        if (!in) { fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
        rc = gta6_inspect_jsav(in, n, &json, err, sizeof err);
    } else if (argc >= 5 && !strcmp(argv[1], "japply")) {
        size_t n = 0, en = 0; unsigned char *in = slurp(argv[2], &n); char *ed = (char *)slurp(argv[3], &en);
        if (!in || !ed) { fprintf(stderr, "cannot read input\n"); return 2; }
        uint8_t *out = NULL; size_t ol = 0; char *log = NULL;
        rc = gta6_apply_jsav(in, n, ed, &out, &ol, &log, err, sizeof err);
        if (rc == 0) { FILE *o = fopen(argv[4], "wb"); fwrite(out, 1, ol, o); fclose(o); }
        if (log) { fputs(log, stdout); free(log); }
        free(out);
    } else {
        fprintf(stderr, "usage: g6tool jsav|inspect|stat|apply ...\n");
        return 2;
    }
    if (json) { puts(json); free(json); }
    if (rc != 0) fprintf(stderr, "error: %s\n", err);
    return rc == 0 ? 0 : 1;
}
