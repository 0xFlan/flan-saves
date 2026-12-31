/* Host test tool for the universal save editor (universal.c).
 *   uv_tool inspect FILE...                          -> {"groups":[...],"about":{...},"lists":{...}} (the friendly
 *                                                       groups, About; UV_CATALOG=FILE: a game's asset list for choices)
 *   uv_tool catalog PAKSDIR OUT                      -> ue_catalog_build_all: every asset of a game's paks / IoStore
 *   uv_tool paks PAKSDIR                             -> every file path in the paks and IoStore containers
 *   uv_tool browse SECTION PATH OFFSET FILE...       -> the Save Data browser ("" section for the file list)
 *   uv_tool find TEXT FILE...                        -> the Save Data search
 *   uv_tool apply OUTDIR BODY.json FILE...           -> writes the changed files to OUTDIR, prints "changed"
 *   uv_tool fuzz SEED ROUNDS FILE...                 -> mutates the files and reads / browses / applies each */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "universal.h"
#include "ue_catalog.h"
#include "ue_pak.h"

static uint8_t *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (n && fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    b[n] = 0;
    *len = (size_t)n;
    return b;
}
static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

/* every reply must be one JSON value */
static void must_json(const char *what, const char *s, size_t n) {
    if (!s || !n) return;
    gj_span v;
    if (gj_value((const uint8_t *)s, n, 0, &v) < 0 || v.e != n) {
        fprintf(stderr, "INVALID JSON from %s: %.300s\n", what, s);
        abort();
    }
}

static uint64_t rng;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

static int print_path(void *ctx, const char *pak, const char *path, const ue_entry *e) {
    (void)ctx;
    const char *b = strrchr(pak, '/');
    printf("%s\t%s\t%s\n", b ? b + 1 : pak, path, e ? (e->compressed ? "compressed" : "stored") : "iostore");
    return 0;
}

static int cmp_s(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int main(int argc, char **argv) {
    char err[256] = {0};
    if (argc < 3) return 2;
    const char *cmd = argv[1];
    if (!strcmp(cmd, "catalog") && argc == 4) {
        int n = ue_catalog_build_all(argv[2], argv[3], err, sizeof err);
        if (n < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("%d assets\n", n);
        return 0;
    }
    if (!strcmp(cmd, "paks")) {
        int skipped = 0;
        if (ue_pak_scan(argv[2], print_path, NULL, &skipped, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("skipped %d\n", skipped);
        return 0;
    }
    int first = !strcmp(cmd, "apply") ? 4 : !strcmp(cmd, "vfind") ? 5 : !strcmp(cmd, "browse") ? 5 : !strcmp(cmd, "fuzz") ? 4 : !strcmp(cmd, "find") ? 3 : 2;
    rd_file files[64];
    size_t nf = 0;
    for (int i = first; i < argc && nf < 64; i++) {
        files[nf].key = base(argv[i]);
        files[nf].data = slurp(argv[i], &files[nf].len);
        nf++;
    }
    uv_meta meta = {"Test Game", "PPSA00000", "PS5", "SAVE0", NULL, NULL, NULL, 0, NULL};
    char **cat = NULL;
    int ncat = -1;
    if (getenv("UV_CATALOG")) {
        ncat = ue_catalog_load(getenv("UV_CATALOG"), &cat);
        /* as Save Manager does: package paths ("...Name.Name_C" -> "...Name"), sorted, each once */
        for (int i = 0; i < ncat; i++) { char *sl = strrchr(cat[i], '/'), *dot = sl ? strchr(sl, '.') : NULL; if (dot) *dot = 0; }
        if (ncat > 0) qsort(cat, (size_t)ncat, sizeof *cat, cmp_s);
        int w = 0;
        for (int i = 0; i < ncat; i++) { if (w && !strcmp(cat[i], cat[w - 1])) { free(cat[i]); continue; } cat[w++] = cat[i]; }
        if (ncat > 0) ncat = w;
        meta.assets = (const char *const *)cat;
        meta.nassets = ncat > 0 ? (size_t)ncat : 0;
        meta.catalog_note = ncat > 0 ? "read from the game's files" : "not read yet";
    } else if (!strcmp(cmd, "fuzz")) {
        /* a small game list, so fuzzing goes through the choices too */
        static const char *const FAKE[] = {"/Game/Blueprints/Items/Weapons/BP_Rifle_AK", "/Game/Blueprints/Items/Weapons/BP_Rifle_M4",
                                           "/Game/Blueprints/Items/Weapons/BP_Shotgun_870", "/Game/Characters/Outfits/DA_Outfit_Desert",
                                           "/Game/Characters/Outfits/DA_Outfit_Urban", "/Game/Maps/Harbor", "/Game/Maps/Mall"};
        meta.assets = FAKE;
        meta.nassets = sizeof FAKE / sizeof FAKE[0];
    }
    if (!strcmp(cmd, "inspect")) {
        gj_buf g, a, l;
        gj_buf_init(&g);
        gj_buf_init(&a);
        gj_buf_init(&l);
        int nfields = 0;
        if (uv_inspect_lists(files, nf, &meta, &g, &a, &l, &nfields, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("{\"fields\":%d,\"groups\":[%s],\"about\":%s,\"lists\":{%s}}\n", nfields, g.data ? g.data : "", a.data ? a.data : "{}", l.data ? l.data : "");
        return 0;
    }
    if (!strcmp(cmd, "browse")) {
        gj_buf o;
        gj_buf_init(&o);
        if (uv_browse(files, nf, argv[2], argv[3], (size_t)atol(argv[4]), &o, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("%s\n", o.data ? o.data : "");
        return 0;
    }
    if (!strcmp(cmd, "vfind")) {
        /* vfind OLD NEW OUTDIR FILES...: the value finder on each file's unpacked bytes (u32), every hit set to NEW */
        uint32_t ov = (uint32_t)strtoul(argv[2], NULL, 10), nv = (uint32_t)strtoul(argv[3], NULL, 10);
        for (size_t k = 0; k < nf; k++) {
            uint8_t *pl = NULL;
            size_t pn = 0;
            int un = uv_unwrap_file(&files[k], &pl, &pn);
            const uint8_t *d = un == 1 ? pl : files[k].data;
            size_t dn = un == 1 ? pn : files[k].len;
            uint8_t *w = malloc(dn ? dn : 1);
            memcpy(w, d, dn);
            int hits = 0;
            for (size_t o = 0; o + 4 <= dn; o++) if (!memcmp(w + o, &ov, 4)) { memcpy(w + o, &nv, 4); hits++; }
            uint8_t *out = w;
            size_t on = dn;
            if (un == 1 && uv_rewrap_file(&files[k], w, dn, &out, &on) < 0) { printf("%s: packed=%d hits=%d rewrap FAILED\n", files[k].key, un, hits); continue; }
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", argv[4], files[k].key);
            FILE *o = fopen(path, "wb");
            if (o) { fwrite(out, 1, on, o); fclose(o); }
            printf("%s: packed=%d plain=%zu hits=%d\n", files[k].key, un, dn, hits);
            if (out != w) free(out);
            free(w);
            free(pl);
        }
        return 0;
    }
    if (!strcmp(cmd, "find")) {
        gj_buf o;
        gj_buf_init(&o);
        if (uv_find(files, nf, argv[2], &o, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        printf("%s\n", o.data ? o.data : "");
        gj_buf_free(&o);
        return 0;
    }
    if (!strcmp(cmd, "apply")) {
        size_t bl;
        char *body = (char *)slurp(argv[3], &bl);
        rd_file *outs = NULL;
        size_t no = 0;
        int ne = 0;
        gj_buf changed;
        gj_buf_init(&changed);
        if (uv_apply(files, nf, body, bl, &outs, &no, &changed, &ne, err, sizeof err) < 0) { fprintf(stderr, "error: %s\n", err); return 1; }
        for (size_t k = 0; k < no; k++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", argv[2], outs[k].key);
            FILE *o = fopen(path, "wb");
            if (!o) return 3;
            fwrite(outs[k].data, 1, outs[k].len, o);
            fclose(o);
        }
        printf("{\"edits\":%d,\"files\":%zu,\"changed\":[%s]}\n", ne, no, changed.data ? changed.data : "");
        return 0;
    }
    if (!strcmp(cmd, "fuzz")) {
        rng = strtoull(argv[2], NULL, 10) * 2654435761ULL + 1;
        long rounds = atol(argv[3]);
        for (long r = 0; r < rounds; r++) {
            size_t fi = rnd() % nf;
            rd_file m = files[fi];
            size_t len = m.len;
            uint8_t *d = malloc(len + 64);
            memcpy(d, m.data, len);
            int kind = (int)(rnd() % 5);
            int muts = 1 + (int)(rnd() % 8);
            for (int q = 0; q < muts && len; q++) {
                size_t at = rnd() % len;
                if (kind == 0) d[at] ^= (uint8_t)(1u << (rnd() % 8));
                else if (kind == 1) d[at] = (uint8_t)rnd();
                else if (kind == 2) { len = at; }                              /* cut */
                else if (kind == 3 && at + 4 <= len) { uint32_t v = rnd() % 3 == 0 ? 0xffffffffu : rnd(); memcpy(d + at, &v, 4); }
                else if (kind == 4 && len + 8 < m.len + 64) { memmove(d + at + 4, d + at, len - at); memcpy(d + at, "\x7f\x00\x00\x00", 4); len += 4; }
            }
            if (getenv("UV_FUZZ_DUMP")) {                       /* the input of this round, for finding a bad one */
                FILE *df = fopen(getenv("UV_FUZZ_DUMP"), "wb");
                if (df) { fwrite(d, 1, len, df); fclose(df); }
                fprintf(stderr, "round %ld file %s\n", r, m.key);
            }
            rd_file one = {m.key, d, len};
            gj_buf g, a, b, l;
            gj_buf_init(&g);
            gj_buf_init(&a);
            gj_buf_init(&b);
            gj_buf_init(&l);
            int nfields;
            uv_inspect_lists(&one, 1, &meta, &g, &a, &l, &nfields, err, sizeof err);
            {
                gj_buf fo;
                gj_buf_init(&fo);
                static const char *const Q[] = {"a", "e", "1", "true", "Name"};
                if (uv_find(&one, 1, Q[r % 5], &fo, err, sizeof err) == 0) must_json("find", fo.data, fo.len);
                gj_buf_free(&fo);
            }
            {
                gj_buf all;
                gj_buf_init(&all);
                gj_buf_printf(&all, "[%s]", g.data ? g.data : "");
                must_json("inspect groups", all.data, all.len);
                gj_buf_free(&all);
                must_json("about", a.data, a.len);
                gj_buf_init(&all);
                gj_buf_printf(&all, "{%s}", l.data ? l.data : "");
                must_json("lists", all.data, all.len);
                gj_buf_free(&all);
            }
            /* the value finder's unpack / pack again: a changed byte must come back through the layers */
            if (r % 4 == 0) {
                uint8_t *pl = NULL, *pk = NULL;
                size_t pn = 0, kn = 0;
                if (uv_unwrap_file(&one, &pl, &pn) == 1 && pn) {
                    pl[rnd() % pn] ^= (uint8_t)(1 + rnd() % 255);
                    if (uv_rewrap_file(&one, pl, pn, &pk, &kn) == 0) {
                        rd_file back = {m.key, pk, kn};
                        uint8_t *p2 = NULL;
                        size_t n2 = 0;
                        if (uv_unwrap_file(&back, &p2, &n2) != 1 || n2 != pn || memcmp(p2, pl, pn)) { fprintf(stderr, "repack mismatch %s round %ld\n", m.key, r); abort(); }
                        free(p2);
                        free(pk);
                    }
                }
                free(pl);
            }
            /* pick another game item for the first choice the groups offer */
            const char *lf = g.data ? strstr(g.data, "\"list\":\"uvc.") : NULL;
            if (lf && l.data) {
                const char *idp = lf;
                while (idp > g.data && strncmp(idp, "{\"id\":\"u.", 9)) idp--;
                char idb[48] = {0}, lid[24] = {0};
                sscanf(idp + 7, "%47[^\"]", idb);
                sscanf(lf + 8, "%23[^\"]", lid);
                char key[40];
                snprintf(key, sizeof key, "\"%s\":[", lid);
                const char *lv = strstr(l.data, key);
                const char *v2 = lv ? strstr(lv, "},{\"value\":\"") : NULL;
                if (idb[0] && v2) {
                    char val[220] = {0};
                    sscanf(v2 + 12, "%219[^\"]", val);
                    char body[400];
                    snprintf(body, sizeof body, "{\"edits\":[{\"id\":\"%s\",\"value\":\"%s\"}]}", idb, val);
                    rd_file *outs = NULL;
                    size_t no = 0;
                    int ne;
                    gj_buf ch;
                    gj_buf_init(&ch);
                    if (uv_apply(&one, 1, body, strlen(body), &outs, &no, &ch, &ne, err, sizeof err) == 0) rd_files_free(outs, no);
                    gj_buf_free(&ch);
                }
            }
            gj_buf_free(&l);
            uv_browse(&one, 1, "", "", 0, &b, err, sizeof err);
            must_json("browse files", b.data, b.len);
            gj_buf_free(&b);
            gj_buf_init(&b);
            uv_browse(&one, 1, "0", "[]", 0, &b, err, sizeof err);
            must_json("browse root", b.data, b.len);
            {
                static const char *const roots[] = {"RosterSaveData/Characters", "Loadouts", "Inventory", "Squad", "items"};
                static const char *const skip[] = {"FirstName", "Index"};
                gj_buf dg;
                gj_buf_init(&dg);
                int dn;
                uv_detail_group(&one, 1, "Details", roots, 5, skip, 2, NULL, 0, &dg, &dn, err, sizeof err);
                must_json("detail group", dg.data, dg.len);
                gj_buf_free(&dg);
            }
            /* change the first field the groups offer */
            const char *id = g.data ? strstr(g.data, "\"id\":\"u.") : NULL;
            if (id) {
                char idb[48] = {0};
                sscanf(id + 6, "%47[^\"]", idb);
                char body[160];
                snprintf(body, sizeof body, "{\"edits\":[{\"id\":\"%s\",\"value\":1}]}", idb);
                rd_file *outs = NULL;
                size_t no = 0;
                int ne;
                gj_buf ch;
                gj_buf_init(&ch);
                if (uv_apply(&one, 1, body, strlen(body), &outs, &no, &ch, &ne, err, sizeof err) == 0) rd_files_free(outs, no);
                gj_buf_free(&ch);
            }
            /* and a field picked at random, as a number and as longer text (strings written again, lengths fixed) */
            if (g.data) {
                size_t nids = 0;
                for (const char *q = g.data; (q = strstr(q, "\"id\":\"u.")) != NULL; q += 8) nids++;
                for (int pass = 0; pass < 2 && nids; pass++) {
                    size_t pick = rnd() % nids, k = 0;
                    const char *q = g.data;
                    while ((q = strstr(q, "\"id\":\"u.")) != NULL && k++ < pick) q += 8;
                    char idb[48] = {0};
                    if (!q) break;
                    sscanf(q + 6, "%47[^\"]", idb);
                    char body[200];
                    if (pass) snprintf(body, sizeof body, "{\"edits\":[{\"id\":\"%s\",\"value\":\"fuzzed text, longer than before\"}]}", idb);
                    else snprintf(body, sizeof body, "{\"edits\":[{\"id\":\"%s\",\"value\":%u}]}", idb, rnd() % 100000);
                    rd_file *outs = NULL;
                    size_t no = 0;
                    int ne;
                    gj_buf ch;
                    gj_buf_init(&ch);
                    if (uv_apply(&one, 1, body, strlen(body), &outs, &no, &ch, &ne, err, sizeof err) == 0) rd_files_free(outs, no);
                    gj_buf_free(&ch);
                }
            }
            gj_buf_free(&g);
            gj_buf_free(&a);
            gj_buf_free(&b);
            free(d);
        }
        printf("fuzz: %ld rounds ok\n", rounds);
        return 0;
    }
    return 2;
}
