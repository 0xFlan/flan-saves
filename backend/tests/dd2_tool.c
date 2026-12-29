/* Host test tool for the Dragon's Dogma 2 editor (dd2_save.c) against 0xFlan's Swift app (golden_dd2.py).
 *
 *   dd2_tool fields FILE                        -> Swift-shaped {"fields","notes"}
 *   dd2_tool apply OUT FILE -- ID=VALUE...       -> writes OUT when something changed ("changed" / "unchanged")
 *   dd2_tool payload FILE OUT                    -> the decrypted (inflated) RE Engine payload
 *   dd2_tool inspect FILE | apply-json OUT BODY FILE   (Flan Saves JSON) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dd2_save.h"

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
static void spit(const char *path, const uint8_t *d, size_t n) { FILE *o = fopen(path, "wb"); fwrite(d, 1, n, o); fclose(o); }
static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

int main(int argc, char **argv) {
    char err[512] = {0};
    gj_buf out;
    gj_buf_init(&out);
    if (argc < 3) return 2;
    int rc = 0;
    if (!strcmp(argv[1], "fields") || !strcmp(argv[1], "inspect")) {
        rd_file f = {base(argv[2]), NULL, 0};
        f.data = slurp(argv[2], &f.len);
        rc = !strcmp(argv[1], "fields") ? dd2_fields_json(&f, &out, err, sizeof err) : dd2_inspect_json(&f, base(argv[2]), &out, err, sizeof err);
    } else if (!strcmp(argv[1], "keys")) {
        rd_file f = {base(argv[2]), NULL, 0};
        f.data = slurp(argv[2], &f.len);
        rc = dd2_dump_keys(&f, argc > 3 ? argv[3] : NULL, &out, err, sizeof err);
    } else if (!strcmp(argv[1], "payload") && argc >= 4) {
        size_t n;
        uint8_t *d = slurp(argv[2], &n), *p;
        size_t pn;
        rc = dd2_payload(d, n, &p, &pn, err, sizeof err);
        if (!rc) spit(argv[3], p, pn);
    } else if (!strcmp(argv[1], "apply") && argc >= 4) {
        rd_file f = {base(argv[3]), NULL, 0};
        f.data = slurp(argv[3], &f.len);
        rd_edits ed = {0};
        ed.v = calloc((size_t)argc, sizeof *ed.v);
        for (int k = 5; k < argc; k++) {
            char *eq = strchr(argv[k], '=');
            if (!eq) return 2;
            *eq = 0;
            ed.v[ed.n].id = argv[k];
            ed.v[ed.n].text = eq + 1;
            ed.n++;
        }
        rd_file o;
        int changed = 0;
        rc = dd2_apply(&f, &ed, &o, &changed, err, sizeof err);
        if (!rc) { if (changed) spit(argv[2], o.data, o.len); puts(changed ? "changed" : "unchanged"); }
    } else if (!strcmp(argv[1], "apply-json") && argc >= 5) {
        rd_file f = {base(argv[4]), NULL, 0};
        f.data = slurp(argv[4], &f.len);
        size_t bl;
        char *body = (char *)slurp(argv[3], &bl);
        rd_file o;
        rc = dd2_apply_json(&f, body, bl, &o, &out, err, sizeof err);
        if (!rc) spit(argv[2], o.data, o.len);
    } else return 2;
    if (rc < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    if (out.len) fwrite(out.data, 1, out.len, stdout);
    return 0;
}
