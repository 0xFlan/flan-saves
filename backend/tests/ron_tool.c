/* Host test tool for the Ready or Not editor (ron_save.c) against 0xFlan's Swift app (golden_ron.py).
 *
 *   ron_tool fields KEY=PATH...                       -> Swift-shaped {"fields","notes"}
 *   ron_tool apply OUTDIR KEY=PATH... -- ID=VALUE...  -> the changed component keys, files written to OUTDIR
 *   ron_tool inspect KEY=PATH...                      -> Flan Saves inspect JSON
 *   ron_tool apply-json OUTDIR BODY.json KEY=PATH...  -> Flan Saves apply JSON
 *   ron_tool rt FILE                                   -> GVAS round trip: identical | differs
 * RON_CATALOG=FILE (a ue_catalog.h catalog) makes inspect / apply-json offer the game's catalog. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gvas.h"
#include "ron_save.h"
#include "ue_catalog.h"

static uint8_t *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    b[n] = 0;
    *len = (size_t)n;
    return b;
}

int main(int argc, char **argv) {
    char err[512] = {0};
    gj_buf out;
    gj_buf_init(&out);
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "rt")) {
        size_t n;
        uint8_t *d = slurp(argv[2], &n);
        rd_arena a;
        rd_arena_init(&a);
        gv_file f;
        if (gv_parse_file(&a, d, n, &f, err, sizeof err) < 0) { printf("ERR %s\n", err); return 1; }
        gv_write_file(&f, &out);
        printf("%s\n", out.len == n && !memcmp(out.data, d, n) ? "identical" : "differs");
        return 0;
    }
    int first = !strcmp(argv[1], "apply") ? 3 : !strcmp(argv[1], "apply-json") ? 4 : 2;
    rd_file files[16];
    size_t nf = 0;
    int i = first;
    for (; i < argc && strcmp(argv[i], "--"); i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) return 2;
        *eq = 0;
        files[nf].key = argv[i];
        files[nf].data = slurp(eq + 1, &files[nf].len);
        nf++;
    }
    int rc = 0;
    if (!strcmp(argv[1], "fields")) rc = ron_fields_json(files, nf, &out, err, sizeof err);
    else if (!strcmp(argv[1], "inspect")) {
        char **cat = NULL;
        int nc = getenv("RON_CATALOG") ? ue_catalog_load(getenv("RON_CATALOG"), &cat) : -1;
        rc = ron_inspect_json_cat(files, nf, "profile", (const char *const *)cat, nc > 0 ? (size_t)nc : 0, &out, err, sizeof err);
    }
    else if (!strcmp(argv[1], "apply")) {
        rd_arena a;
        rd_arena_init(&a);
        ron_doc *d;
        rc = ron_doc_load(&a, files, nf, &d, err, sizeof err);
        rd_edits ed = {0};
        ed.v = calloc((size_t)argc, sizeof *ed.v);
        for (int k = i + 1; k < argc; k++) {
            char *eq = strchr(argv[k], '=');
            if (!eq) return 2;
            *eq = 0;
            ed.v[ed.n].id = argv[k];
            ed.v[ed.n].text = eq + 1;
            ed.n++;
        }
        rd_file *outs = NULL;
        size_t no = 0;
        if (rc == 0) rc = ron_doc_apply(d, &ed, &outs, &no, err, sizeof err);
        for (size_t k = 0; rc == 0 && k < no; k++) {
            char p[1024];
            snprintf(p, sizeof p, "%s/%s", argv[2], outs[k].key);
            FILE *o = fopen(p, "wb");
            fwrite(outs[k].data, 1, outs[k].len, o);
            fclose(o);
            printf("%s\n", outs[k].key);
        }
    } else if (!strcmp(argv[1], "apply-json")) {
        size_t bl;
        char *body = (char *)slurp(argv[3], &bl);
        rd_file *outs = NULL;
        size_t no = 0;
        {
            char **cat = NULL;
            int nc = getenv("RON_CATALOG") ? ue_catalog_load(getenv("RON_CATALOG"), &cat) : -1;
            rc = ron_apply_json_cat(files, nf, (const char *const *)cat, nc > 0 ? (size_t)nc : 0, body, bl, &outs, &no, &out, err, sizeof err);
        }
        for (size_t k = 0; rc == 0 && k < no; k++) {
            char p[1024];
            snprintf(p, sizeof p, "%s/%s", argv[2], outs[k].key);
            FILE *o = fopen(p, "wb");
            fwrite(outs[k].data, 1, outs[k].len, o);
            fclose(o);
        }
    }
    if (rc < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    if (out.len) fwrite(out.data, 1, out.len, stdout);
    return 0;
}
