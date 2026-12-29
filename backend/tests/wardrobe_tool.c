/* Host test tool for the wardrobe port (gta6_wardrobe.c): applies one edit file to a decrypted JSAV.
 *
 *   wardrobe_tool apply IN.jsav EDITS.json OUT.jsav     keys: removeClothing, items, clothingAll, outfitEditor,
 *                                                       outfits, equip (savedit's order); prints the log
 *   wardrobe_tool inspect IN.jsav                       the Wardrobe inspect JSON
 *   wardrobe_tool equipinfo IN.jsav lucia|jason HASH    equip.inspect
 *
 * Build:
 *   cc -std=gnu11 -O2 -Wall -I backend/src -I backend/src/CMP -o /tmp/wardrobe_tool \
 *      backend/tests/wardrobe_tool.c backend/src/CMP/gta6_jsav.c backend/src/CMP/gta6_json.c \
 *      backend/src/CMP/gta6_common.c backend/src/CMP/gta6_wardrobe.c backend/src/miniz_tinfl.c
 * Exit 0 with OUT written, or 1 with "error: <code>[: detail]" on stderr (nothing written). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_wardrobe.h"

static uint8_t *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[n] = 0; *len = (size_t)n; }
    return b;
}

static int die(const char *e) {
    fprintf(stderr, "error: %s\n", e);
    return 1;
}

static int find_key(const uint8_t *t, size_t n, const char *key, gj_span *v) {
    for (size_t i = 0;; i++) {
        gj_span k, val;
        int r = gj_member_n(t, n, 0, i, &k, &val);
        if (r != 0) return 0;
        if ((size_t)(k.e - k.s) == strlen(key) && !memcmp(t + k.s, key, k.e - k.s)) { *v = val; return 1; }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: wardrobe_tool apply|inspect|equipinfo ...\n"); return 2; }
    size_t len = 0;
    uint8_t *b = slurp(argv[2], &len);
    if (!b) return die("cannot read the save");
    gjsav_t j;
    char err[512] = {0};
    if (gjsav_load(b, len, &j, err, sizeof err) < 0) return die(err);
    free(b);
    gj_buf out;
    gj_buf_init(&out);
    if (!strcmp(argv[1], "inspect")) {
        if (g6_wardrobe_inspect(&j, &out, err, sizeof err) < 0) return die(err);
        fwrite(out.data, 1, out.len, stdout);
        putchar('\n');
        return 0;
    }
    if (!strcmp(argv[1], "equipinfo") && argc >= 5) {
        int who = !strcmp(argv[3], "jason");
        if (g6_wd_equip_inspect(&j, who, (uint32_t)strtoul(argv[4], NULL, 16), &out, err, sizeof err) < 0) return die(err);
        fwrite(out.data, 1, out.len, stdout);
        putchar('\n');
        return 0;
    }
    if (strcmp(argv[1], "apply") || argc < 5) return die("usage");
    size_t el = 0;
    uint8_t *e = slurp(argv[3], &el);
    if (!e) return die("cannot read the edits");
    gj_span v;
    int rc = 0;
    /* optional: the Items entries each inventory had when the edit began (money.edit_start) */
    if (find_key(e, el, "editStart", &v)) {
        gj_span a, c;
        long long x = 0, y = 0;
        if (gj_array_n(e, el, v.s, 0, &a) == 0 && gj_array_n(e, el, v.s, 1, &c) == 0) {
            gj_i64(e, a, &x);
            gj_i64(e, c, &y);
            g6_wardrobe_edit_start((size_t)x, (size_t)y);
        }
    }
    uint8_t *looks0 = NULL;
    size_t looks0_len = 0;
    if (find_key(e, el, "removeClothing", &v)) {
        g6_wd_remove_t c;
        gjsav_begin_feature(&j);
        rc = g6_wd_remove_parse(e, el, v, &c, err, sizeof err);
        if (!rc) rc = g6_wd_remove_apply(&j, &c, &out, err, sizeof err);
        g6_wd_remove_free(&c);
    }
    if (!rc && (find_key(e, el, "items", &v) || find_key(e, el, "clothingAll", &v))) {
        g6_wd_items_t c;
        memset(&c, 0, sizeof c);
        gjsav_begin_feature(&j);
        if (find_key(e, el, "items", &v)) rc = g6_wd_items_parse(e, el, v, &c, err, sizeof err);
        if (!rc && find_key(e, el, "clothingAll", &v)) rc = g6_wd_clothing_parse(e, el, v, &c, err, sizeof err);
        if (!rc) rc = g6_wd_items_apply(&j, &c, &out, err, sizeof err);
        g6_wd_items_free(&c);
    }
    if (!rc) looks0 = g6_wd_looks_copy(&j, &looks0_len);
    g6_wd_outfits_t oc;
    memset(&oc, 0, sizeof oc);
    int have_outfits = !rc && find_key(e, el, "outfits", &v);
    if (have_outfits) rc = g6_wd_outfits_parse(e, el, v, &oc, err, sizeof err);
    if (!rc && find_key(e, el, "outfitEditor", &v)) {
        g6_wd_editor_t c;
        rc = g6_wd_editor_parse(e, el, v, &c, err, sizeof err);
        if (!rc && have_outfits && g6_wd_outfit_slot_twice(&oc, &c)) rc = -1, snprintf(err, sizeof err, "outfit_slot_twice");
        gjsav_begin_feature(&j);
        if (!rc) rc = g6_wd_editor_apply(&j, &c, &out, err, sizeof err);
        g6_wd_editor_free(&c);
    }
    if (!rc && have_outfits) {
        gjsav_begin_feature(&j);
        rc = g6_wd_outfits_apply(&j, &oc, &out, err, sizeof err);
    }
    g6_wd_outfits_free(&oc);
    if (!rc && find_key(e, el, "equip", &v)) {
        g6_wd_equip_t c;
        gjsav_begin_feature(&j);
        rc = g6_wd_equip_parse(e, el, v, &c, err, sizeof err);
        if (!rc) rc = g6_wd_equip_apply(&j, &c, looks0, looks0_len, &out, err, sizeof err);
    }
    free(looks0);
    if (rc) return die(err);
    uint8_t *nb = NULL;
    size_t nl = 0;
    if (gjsav_take(&j, &nb, &nl) < 0) return die("take");
    FILE *f = fopen(argv[4], "wb");
    if (!f || fwrite(nb, 1, nl, f) != nl) return die("cannot write");
    fclose(f);
    if (out.len) fwrite(out.data, 1, out.len, stdout);
    return 0;
}
