/* Host test tool for the Armored Core VI editor (ac6_save.c).
 *   ac6_tool inspect GAME [SYSTEM]                 -> the generic-editor JSON
 *   ac6_tool apply OUTDIR BODY.json GAME [SYSTEM]  -> writes the changed files to OUTDIR, prints the reply
 *   ac6_tool fuzz SEED ROUNDS GAME [SYSTEM]        -> mutated files through inspect and an apply */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ac6_save.h"

static uint8_t *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (n && fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *len = (size_t)n;
    return b;
}
static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

static void put(const char *dir, const rd_file *f) {
    if (!f->data) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, f->key);
    FILE *o = fopen(path, "wb");
    if (!o) exit(3);
    fwrite(f->data, 1, f->len, o);
    fclose(o);
}

static uint64_t rng;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

static void mutate(uint8_t *d, size_t *len) {
    int kind = (int)(rnd() % 4), muts = 1 + (int)(rnd() % 6);
    for (int q = 0; q < muts && *len; q++) {
        /* mostly near the sections that are read */
        size_t at = rnd() % 3 ? (rnd() % (*len < 0x12000 ? *len : 0x12000)) : rnd() % *len;
        if (kind == 0) d[at] ^= (uint8_t)(1u << (rnd() % 8));
        else if (kind == 1) d[at] = (uint8_t)rnd();
        else if (kind == 2 && at + 4 <= *len) { uint32_t v = rnd() % 2 ? 0xffffffffu : rnd() % 0x20000; memcpy(d + at, &v, 4); }
        else *len = at;
    }
}

int main(int argc, char **argv) {
    char err[256] = {0};
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "fuzz") && argc >= 5) {
        rng = strtoull(argv[2], NULL, 10) * 2654435761ULL + 1;
        long rounds = atol(argv[3]);
        size_t gl, sl = 0;
        uint8_t *g0 = slurp(argv[4], &gl), *s0 = argc > 5 ? slurp(argv[5], &sl) : NULL;
        static const char *const BODIES[] = {
            "{\"confirm\":true,\"edits\":[{\"id\":\"ac6.coam\",\"value\":5000000}]}",
            "{\"confirm\":true,\"edits\":[{\"id\":\"ac6.pilot\",\"value\":\"RAVEN\"},{\"id\":\"ac6.os.kinetic\",\"value\":\"5\"}]}",
            "{\"confirm\":true,\"edits\":[{\"id\":\"ac6.part.1\",\"value\":\"10000000\"},{\"id\":\"ac6.os.boostkick\",\"value\":true}]}",
            "{\"confirm\":true,\"edits\":[{\"id\":\"ac6.addall\",\"value\":true},{\"id\":\"ac6.add.head\",\"value\":\"318435456\"}]}",
        };
        for (long r = 0; r < rounds; r++) {
            size_t g2l = gl, s2l = sl;
            uint8_t *g2 = malloc(gl), *s2 = s0 ? malloc(sl) : NULL;
            memcpy(g2, g0, gl);
            if (s0) memcpy(s2, s0, sl);
            if (rnd() % 4 || !s0) mutate(g2, &g2l); else mutate(s2, &s2l);
            rd_file g = {"userdata0000", g2, g2l}, s = {"userdata0009", s2, s2l};
            gj_buf o;
            gj_buf_init(&o);
            if (ac6_inspect_json(&g, s0 ? &s : NULL, &o, err, sizeof err) == 0) {
                gj_span v;
                if (gj_value((const uint8_t *)o.data, o.len, 0, &v) < 0 || v.e != o.len) { fprintf(stderr, "INVALID JSON\n"); abort(); }
            }
            gj_buf_free(&o);
            gj_buf_init(&o);
            const char *b = BODIES[rnd() % 4];
            rd_file go, so;
            if (ac6_apply_json(&g, s0 ? &s : NULL, b, strlen(b), &go, &so, &o, err, sizeof err) == 0) {
                free((void *)go.key); free(go.data); free((void *)so.key); free(so.data);
            }
            gj_buf_free(&o);
            free(g2);
            free(s2);
        }
        printf("fuzz: %ld rounds ok\n", rounds);
        return 0;
    }
    int apply = !strcmp(argv[1], "apply");
    int at = apply ? 4 : 2;
    if (argc <= at) return 2;
    rd_file g = {base(argv[at]), NULL, 0}, s = {NULL, NULL, 0};
    g.data = slurp(argv[at], &g.len);
    if (argc > at + 1) { s.key = base(argv[at + 1]); s.data = slurp(argv[at + 1], &s.len); }
    gj_buf out;
    gj_buf_init(&out);
    if (!apply) {
        if (ac6_inspect_json(&g, s.data ? &s : NULL, &out, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("%s\n", out.data);
        return 0;
    }
    size_t bl;
    char *body = (char *)slurp(argv[3], &bl);
    rd_file go, so;
    if (ac6_apply_json(&g, s.data ? &s : NULL, body, bl, &go, &so, &out, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
    put(argv[2], &go);
    put(argv[2], &so);
    printf("%s\n", out.data);
    return 0;
}
