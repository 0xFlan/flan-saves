/* Host test for the Ghost of Yotei editor (yotei_save.c). From backend/tests:
 *
 *   cc -std=gnu11 -Wall -fsanitize=address,undefined -I../src -I../src/CMP -o /tmp/yotei_test yotei_test.c \
 *      ../src/CMP/yotei_save.c ../src/CMP/rd_*.c ../src/CMP/gta6_json.c && /tmp/yotei_test [SAVE ...]
 *
 * The save it edits is made up here: no game or personal data. SAVEs are real dis.dat / memory.dat files: each is read,
 * its money changed in memory, and read again. Nothing is written to them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yotei_save.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed++; } } while (0)

#define SIZE 8192
static uint8_t F[SIZE];
static size_t at_mon, at_arrow, at_steel, at_second_table, at_growth, at_skills;
#define GROWTH_COUNT 26
#define SKILL_COUNT 92

static void fix(uint8_t *d) {
    uint32_t used = rd_le32(d + 8), sum = rd_le32(d) + used;
    for (uint32_t i = 16; i < used && i < SIZE; i++) sum += d[i];
    rd_put32(d + 12, sum);
}

static size_t put_item(size_t p, const char *name, int owned, uint32_t amount, uint32_t second, size_t record) {
    size_t n = strlen(name);
    rd_put32(F + p, (uint32_t)n);
    memcpy(F + p + 4, name, n);
    p += 4 + n;
    if (record == 21) {
        rd_put32(F + p, owned ? 1 : 0);
        F[p + 4] = (uint8_t)owned;
        rd_put32(F + p + 5, amount);
        rd_put32(F + p + 9, second);
        rd_put32(F + p + 17, owned ? 0x30 : 0);         /* not understood, must stay */
    }
    return p + record;
}

static void make_save(void) {
    static const struct { const char *name; int owned; uint32_t amount, second; } IT[] = {
        {"ArrowNormal", 1, 10, 10}, {"ArrowFire", 1, 5, 5}, {"ArrowPoison", 0, 0, 0}, {"AmmoMetsubushi", 1, 0, 0},
        {"AmmoSake", 1, 2, 7 /* not as understood */}, {"IngredComMetal", 1, 107, 0}, {"IngredRarMetal", 0, 0, 0},
        {"Mon", 1, 6571, 0}, {"CVCurrency", 1, 17, 0}, {"NVCurrency", 0, 0, 0}, {"AinuArtifact", 1, 3, 0},
    };
    const uint32_t n = sizeof IT / sizeof IT[0];
    memset(F, 0, SIZE);
    rd_put32(F, 0x150);
    rd_put32(F + 4, 4);
    size_t p = 16;
    for (; p < 1003; p++) F[p] = (uint8_t)(p * 29);
    /* the first item's name where there is no table */
    rd_put32(F + p, 3); p = put_item(p + 4, "ArrowNormal", 0, 0, 0, 2);
    for (int pass = 0; pass < 2; pass++) {
        if (pass) at_second_table = p;
        rd_put32(F + p, n);
        p += 4;
        for (uint32_t i = 0; i < n; i++) {
            size_t rec = pass ? 16 : 21;
            p = put_item(p, IT[i].name, IT[i].owned, IT[i].amount, IT[i].second, rec);
            if (!pass && !strcmp(IT[i].name, "Mon")) at_mon = p - 16;
            if (!pass && !strcmp(IT[i].name, "ArrowNormal")) at_arrow = p - 16;
            if (!pass && !strcmp(IT[i].name, "NVCurrency")) at_steel = p - 16;
        }
        for (int i = 0; i < 77; i++) F[p++] = (uint8_t)(i * 3);
    }
    /* health and spirit: the first eight done, the next two open, the rest locked */
    at_growth = p;
    for (int i = 0; i < GROWTH_COUNT; i++, p += 12) {
        uint8_t *r = F + p;
        r[0] = 2; r[1] = 0xA9; r[2] = 0x2B; r[3] = (uint8_t)(i + 0x13);
        if (i < 8) { r[5] = 2; r[6] = 0xC0; } else if (i < 10) { r[5] = 1; r[6] = 0x40; }
    }
    /* the skills: every third learned, every third available, the rest locked; another list's record between them */
    at_skills = p;
    for (int i = 0; i < SKILL_COUNT; i++) {
        static const uint8_t ST[3][2] = {{2, 0xC0}, {1, 0x40}, {0, 0}};
        uint8_t *r = F + p;
        r[0] = 2; r[1] = 0xAA; r[2] = 0x2B; r[3] = (uint8_t)(i + 0x2D);
        memcpy(r + 5, ST[i % 3], 2);
        p += 12;
        if (i == 16) { static const uint8_t OTHER[12] = {2, 0xAE, 0x2B, 0xBB, 0, 1, 0x40}; memcpy(F + p, OTHER, 12); p += 12; }
    }
    rd_put32(F + 8, (uint32_t)p);
    fix(F);
}

static int apply(const uint8_t *d, size_t n, const char *body, rd_file *o, gj_buf *j, char *err) {
    rd_file f = {"dis.dat", (uint8_t *)d, n};
    err[0] = 0;
    gj_buf_init(j);
    return yotei_apply_json(&f, body, strlen(body), o, j, err, 256);
}
static void done(rd_file *o, gj_buf *j) { free((void *)o->key); free(o->data); gj_buf_free(j); }

static void refused(const char *body, const char *why) {
    rd_file o;
    gj_buf j;
    char err[256];
    int rc = apply(F, SIZE, body, &o, &j, err);
    if (rc == 0 || o.data || strncmp(err, why, strlen(why))) { printf("FAIL %s: wanted %s, got %d %s\n", body, why, rc, err); failed++; }
    done(&o, &j);
}

static void test_inspect(void) {
    rd_file f = {"dis.dat", F, SIZE};
    gj_buf j;
    char err[256] = {0};
    gj_buf_init(&j);
    CHECK(yotei_is_save(F, SIZE));
    CHECK(yotei_inspect_json(&f, &j, err, sizeof err) == 0);
    gj_span v;
    CHECK(j.data && gj_value((const uint8_t *)j.data, j.len, 0, &v) == 0 && v.e == j.len);
    /* the app shows at most 127 bytes of a description */
    for (const char *p = j.data; p && (p = strstr(p, "\"desc\":\"")); p += 8) CHECK(strcspn(p + 8, "\"") <= 127);
    if (j.data) {
        CHECK(strstr(j.data, "\"yotei.item.Mon\"") && strstr(j.data, "6571"));
        CHECK(strstr(j.data, "\"yotei.item.IngredComMetal\"") && strstr(j.data, "\"yotei.item.ArrowNormal\""));
        CHECK(strstr(j.data, "\"yotei.item.AmmoMetsubushi\""));     /* had before, none left */
        CHECK(strstr(j.data, "\"yotei.item.AinuArtifact\"") && strstr(j.data, "\"Other Items\""));
        CHECK(!strstr(j.data, "ArrowPoison") && !strstr(j.data, "IngredRarMetal"));
        CHECK(strstr(j.data, "\"yotei.item.NVCurrency\"") && strstr(j.data, "Shinobi Steel"));    /* offered before the first one */
        CHECK(!strstr(j.data, "yotei.item.AmmoSake"));              /* its second number isn't the amount */
    }
    gj_buf_free(&j);
}

static void test_apply(void) {
    rd_file o;
    gj_buf j;
    char err[256];
    CHECK(apply(F, SIZE, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"old\":6571,\"value\":9999},{\"id\":\"yotei.item.ArrowNormal\",\"value\":42}]}", &o, &j, err) == 0);
    if (o.data) {
        CHECK(o.len == SIZE && !strcmp(o.key, "dis.dat") && yotei_is_save(o.data, o.len));
        uint8_t want[SIZE];
        memcpy(want, F, SIZE);
        rd_put32(want + at_mon, 9999);
        rd_put32(want + at_arrow, 42);
        rd_put32(want + at_arrow + 4, 42);
        fix(want);
        CHECK(!memcmp(want, o.data, SIZE));
        CHECK(j.data && strstr(j.data, "\"ok\":true") && strstr(j.data, "Mon") && strstr(j.data, "Arrows"));
    } else printf("  %s\n", err);
    done(&o, &j);
    /* the first of a currency: the player has it from now on */
    CHECK(apply(F, SIZE, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.NVCurrency\",\"old\":0,\"value\":11}]}", &o, &j, err) == 0);
    if (o.data) {
        uint8_t want[SIZE];
        memcpy(want, F, SIZE);
        want[at_steel - 1] = 1;
        rd_put32(want + at_steel, 11);
        fix(want);
        CHECK(!memcmp(want, o.data, SIZE));
    } else printf("  %s\n", err);
    done(&o, &j);
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.NVCurrency\",\"value\":0}]}", "no_change");
    refused("{\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1}]}", "confirm_required");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"old\":5,\"value\":1}]}", "stale_value");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":6571}]}", "no_change");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":-1}]}", "out_of_range");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1000000}]}", "out_of_range");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":\"lots\"}]}", "out_of_range");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.IngredRarMetal\",\"value\":5}]}", "unknown_field");
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.AmmoSake\",\"value\":5}]}", "unknown_field");
    /* one bad value: nothing is written */
    refused("{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1},{\"id\":\"yotei.item.ArrowNormal\",\"value\":5000}]}", "out_of_range");
}

static size_t skill_at(int i) { return at_skills + (size_t)i * 12 + (i > 16 ? 12 : 0); }

static int offers(uint8_t *d, const char *id) {
    rd_file f = {"dis.dat", d, SIZE};
    gj_buf j;
    char err[256];
    gj_buf_init(&j);
    int has = yotei_inspect_json(&f, &j, err, sizeof err) == 0 && strstr(j.data, id);
    gj_buf_free(&j);
    return has;
}
static int offers_skills(uint8_t *d) { return offers(d, "\"yotei.skills.learn\""); }
static int offers_growth(uint8_t *d) { return offers(d, "\"yotei.growth.max\""); }

static void test_skills(void) {
    static const char LEARN[] = "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.skills.learn\",\"value\":true},{\"id\":\"yotei.item.Mon\",\"value\":5}]}";
    rd_file o;
    gj_buf j;
    char err[256];
    uint8_t d[SIZE], want[SIZE];
    CHECK(offers_skills(F));
    CHECK(apply(F, SIZE, LEARN, &o, &j, err) == 0);
    memcpy(want, F, SIZE);
    for (int i = 1; i < SKILL_COUNT; i += 3) { want[skill_at(i) + 5] = 2; want[skill_at(i) + 6] = 0xC0; }
    rd_put32(want + at_mon, 5);
    fix(want);
    if (o.data) {
        CHECK(!memcmp(want, o.data, SIZE));         /* locked ones and the other list are as they were */
        CHECK(!offers_skills(o.data));              /* none left to learn */
    } else printf("  %s\n", err);
    done(&o, &j);
    /* a list that isn't as it is understood is left alone, and the rest of the save can still be edited */
    for (int k = 0; k < 4; k++) {
        memcpy(d, F, SIZE);
        if (k == 0) d[skill_at(40) + 1] = 0xAB;     /* one missing */
        if (k == 1) d[skill_at(40) + 5] = 3;        /* a state never seen */
        if (k == 2) d[skill_at(40) + 9] = 1;        /* more in the record than a state */
        if (k == 3) d[skill_at(40) + 3] = d[skill_at(41) + 3];      /* one twice */
        fix(d);
        CHECK(yotei_is_save(d, SIZE) && !offers_skills(d));
        CHECK(apply(d, SIZE, LEARN, &o, &j, err) != 0 && !strncmp(err, "unknown_field", 13));
        done(&o, &j);
    }
}

static void test_growth(void) {
    static const char MAX[] = "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.growth.max\",\"value\":true}]}";
    rd_file o;
    gj_buf j;
    char err[256];
    uint8_t d[SIZE], want[SIZE];
    CHECK(offers_growth(F));
    CHECK(apply(F, SIZE, MAX, &o, &j, err) == 0);
    memcpy(want, F, SIZE);
    for (int i = 0; i < GROWTH_COUNT; i++) { want[at_growth + (size_t)i * 12 + 5] = 2; want[at_growth + (size_t)i * 12 + 6] = 0xC0; }
    fix(want);
    if (o.data) {
        CHECK(!memcmp(want, o.data, SIZE));         /* locked steps too, and no skill with them */
        CHECK(!offers_growth(o.data) && offers_skills(o.data));
    } else printf("  %s\n", err);
    done(&o, &j);
    memcpy(d, F, SIZE);
    d[at_growth + 1] = 0xAB;                        /* one missing: this list is left alone, the skills aren't */
    fix(d);
    CHECK(!offers_growth(d) && offers_skills(d));
    CHECK(apply(d, SIZE, MAX, &o, &j, err) != 0 && !strncmp(err, "unknown_field", 13));
    done(&o, &j);
}

/* bytes in other data that begin like a record of the lists don't hide them */
static void test_stray(void) {
    static const uint8_t SKILL[12] = {2, 0xAA, 0x2B, 7, 7, 7, 7, 7, 7, 7, 7, 7}, GROWTH[12] = {2, 0xA9, 0x2B, 1, 0, 3, 0};
    uint8_t d[SIZE];
    memcpy(d, F, SIZE);
    memcpy(d + 100, SKILL, 12);
    memcpy(d + 200, GROWTH, 12);
    fix(d);
    CHECK(offers_skills(d) && offers_growth(d));
}

/* every used length, each file exactly as long as it says: read from the end of the table on, and never past the file */
static void test_cut(void) {
    const size_t table_end = at_second_table - 77;
    for (size_t used = 17; used <= rd_le32(F + 8); used++) {
        uint8_t *d = malloc(used);
        memcpy(d, F, used);
        rd_put32(d + 8, (uint32_t)used);
        fix(d);
        rd_file f = {"dis.dat", d, used};
        gj_buf j;
        char err[256];
        gj_buf_init(&j);
        int ok = yotei_is_save(d, used), rc = yotei_inspect_json(&f, &j, err, sizeof err);
        if (ok != (used >= table_end) || (rc == 0) != ok) { printf("FAIL cut at %zu: %d %d\n", used, ok, rc); failed++; }
        gj_buf_free(&j);
        free(d);
    }
}

static void test_not_a_save(void) {
    uint8_t d[SIZE];
    memset(d, 0, SIZE);
    CHECK(!yotei_is_save(d, SIZE));                                 /* an empty slot */
    CHECK(!yotei_is_save(d, 0) && !yotei_is_save(F, 15) && !yotei_is_save(F, 16));
    memcpy(d, F, SIZE);
    d[700] ^= 1;
    CHECK(!yotei_is_save(d, SIZE));                                 /* a damaged file */
    memcpy(d, F, SIZE);
    d[at_second_table + 9] ^= 0x20;
    fix(d);
    CHECK(yotei_is_save(d, SIZE));                                  /* only the first table counts */
    memcpy(d, F, SIZE);
    d[at_mon - 6] = '!';
    fix(d);
    CHECK(!yotei_is_save(d, SIZE));                                 /* no readable table */
    memcpy(d, F, SIZE);
    d[at_mon - 6] = 'm';
    fix(d);
    CHECK(!yotei_is_save(d, SIZE));                                 /* a table without Mon */
    memcpy(d, F, SIZE);
    d[at_steel - 15] = 'C';
    fix(d);
    CHECK(!yotei_is_save(d, SIZE));                                 /* CVCurrency twice */
    const size_t table = at_arrow - 24, size = at_second_table - 77 - table, used = rd_le32(F + 8);
    CHECK(used + size <= SIZE);
    memcpy(d, F, SIZE);
    memcpy(d + used, F + table, size);
    rd_put32(d + 8, (uint32_t)(used + size));
    fix(d);
    CHECK(!yotei_is_save(d, SIZE));                                 /* two tables: which one counts isn't known */
}

static void test_split(void) {
    gj_buf a, b;
    size_t na, nb;
    char err[128];
    const char *body = "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1},{\"id\":\"finder.find\",\"value\":\"2,]}\"},{\"id\":\"yotei.item.Flowers\",\"value\":3}]}";
    gj_buf_init(&a); gj_buf_init(&b);
    CHECK(rd_split_edits(body, strlen(body), "yotei.", &a, &na, &b, &nb, err, sizeof err) == 0 && na == 2 && nb == 1);
    CHECK(!strcmp(a.data, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1},{\"id\":\"yotei.item.Flowers\",\"value\":3}]}"));
    CHECK(!strcmp(b.data, "{\"confirm\":true,\"edits\":[{\"id\":\"finder.find\",\"value\":\"2,]}\"}]}"));
    gj_buf_free(&a); gj_buf_free(&b);
    gj_buf_init(&a); gj_buf_init(&b);
    body = "{\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":1}]}";
    CHECK(rd_split_edits(body, strlen(body), "yotei.", &a, &na, &b, &nb, err, sizeof err) == 0 && na == 1 && nb == 0);
    CHECK(strstr(a.data, "\"confirm\":false"));                     /* never confirmed on the user's behalf */
    gj_buf_free(&a); gj_buf_free(&b);
    static const char *const BAD[] = {"", "[]", "{}", "{\"edits\":5}", "{\"edits\":[5]}", "{\"edits\":[{\"value\":1}]}"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        gj_buf_init(&a); gj_buf_init(&b);
        CHECK(rd_split_edits(BAD[i], strlen(BAD[i]), "yotei.", &a, &na, &b, &nb, err, sizeof err) < 0);
        gj_buf_free(&a); gj_buf_free(&b);
    }
}

static uint64_t rng = 88172645463325252ULL;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

/* damaged files, most with a right checksum so the table is read: no crash, and what is written reads back */
static void test_fuzz(int rounds) {
    int read = 0;
    for (int r = 0; r < rounds; r++) {
        size_t n = rnd() % 8 ? SIZE : rnd() % SIZE;
        uint8_t *d = malloc(n ? n : 1);                             /* its own size, so a read past it is seen */
        memcpy(d, F, n);
        for (int k = 1 + (int)(rnd() % 4); k > 0 && n > 16; k--) {
            size_t at = rnd() % 3 ? 1000 + rnd() % 600 : rnd() % 2 ? at_growth + rnd() % 1400 : rnd() % n;
            if (at + 4 > n) continue;
            if (rnd() % 2) d[at] = (uint8_t)rnd(); else rd_put32(d + at, rnd() % 2 ? 0xffffffffu : rnd() % 64);
        }
        if (n >= 16 && rnd() % 8 && rd_le32(d + 8) <= n) fix(d);
        rd_file f = {"dis.dat", d, n}, o;
        gj_buf j;
        char err[256];
        gj_buf_init(&j);
        if (yotei_inspect_json(&f, &j, err, sizeof err) == 0) {
            gj_span v;
            read++;
            CHECK(gj_value((const uint8_t *)j.data, j.len, 0, &v) == 0 && v.e == j.len);
        }
        gj_buf_free(&j);
        if (apply(d, n, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":77},{\"id\":\"yotei.item.ArrowFire\",\"value\":9}]}", &o, &j, err) == 0)
            CHECK(yotei_is_save(o.data, o.len));
        done(&o, &j);
        if (apply(d, n, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.skills.learn\",\"value\":true},{\"id\":\"yotei.growth.max\",\"value\":true}]}", &o, &j, err) == 0)
            CHECK(yotei_is_save(o.data, o.len));
        done(&o, &j);
        free(d);
    }
    printf("fuzz: %d rounds, %d still readable\n", rounds, read);
}

static void test_real(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL can't open %s\n", path); failed++; return; }
    size_t cap = 4u << 20;
    uint8_t *d = malloc(cap);
    size_t n = fread(d, 1, cap, f);
    fclose(f);
    int was = failed;
    CHECK(yotei_is_save(d, n));
    rd_file o;
    gj_buf j;
    char err[256];
    CHECK(apply(d, n, "{\"confirm\":true,\"edits\":[{\"id\":\"yotei.item.Mon\",\"value\":4321}]}", &o, &j, err) == 0);
    if (o.data) {
        size_t diff = 0;
        for (size_t i = 0; i < n; i++) diff += o.data[i] != d[i];
        CHECK(yotei_is_save(o.data, o.len) && diff >= 1 && diff <= 8);
    }
    done(&o, &j);
    free(d);
    if (failed != was) printf("  in %s: %s\n", path, err);
}

int main(int argc, char **argv) {
    make_save();
    test_inspect();
    test_apply();
    test_skills();
    test_growth();
    test_stray();
    test_cut();
    test_not_a_save();
    test_split();
    test_fuzz(20000);
    for (int i = 1; i < argc; i++) test_real(argv[i]);
    if (failed) { printf("%d failed\n", failed); return 1; }
    printf("yotei: ok (%d real saves)\n", argc - 1);
    return 0;
}
