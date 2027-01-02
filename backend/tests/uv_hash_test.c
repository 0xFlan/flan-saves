/* Host test for the checksums the value finder makes again (uv_hash.c).
 *
 *   cc -Wall -I../src/CMP -o /tmp/uv_hash_test uv_hash_test.c ../src/CMP/uv_hash.c && /tmp/uv_hash_test [SAVE ...]
 *
 * Without arguments it runs on made-up files. SAVEs are real files that carry a checksum: each must be recognised, and
 * recognised again after a changed byte. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uv_hash.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed++; } } while (0)

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* version, slot, used length, checksum; data up to the used length; zeros after it */
static void sucker_punch_file(uint8_t *d, size_t n, uint32_t used) {
    memset(d, 0, n);
    uint32_t sum = 0x150 + used;
    for (uint32_t i = 16; i < used; i++) { d[i] = (uint8_t)(i * 37 + (i >> 5)); sum += d[i]; }
    put32(d, 0x150);
    put32(d + 4, 12);
    put32(d + 8, used);
    put32(d + 12, sum);
}

static void test_byte_sum(void) {
    uint8_t d[4096];
    uv_csum c;
    char name[48];
    sucker_punch_file(d, sizeof d, 3001);
    CHECK(uv_checksum_find(d, sizeof d, &c) == 1);
    CHECK(c.kind == UVH_BYTESUM && c.pos == 12 && c.size == 4 && c.start == 16 && c.end == 3001);
    CHECK(!strcmp(uv_checksum_name(&c, name, sizeof name), "byte sum after the header"));

    /* a change, and the checksum made again: only its own bytes move, by as much as the data did */
    uint32_t was = get32(d + 12);
    d[500] = (uint8_t)(d[500] + 9);
    uint32_t moved = (uint32_t)d[500] - (uint32_t)(uint8_t)(d[500] - 9);
    CHECK(uv_checksum_find(d, sizeof d, &(uv_csum){0}) == 0);
    uv_checksum_fix(d, sizeof d, &c);
    CHECK(get32(d + 12) == was + moved);
    CHECK(uv_checksum_find(d, sizeof d, &(uv_csum){0}) == 1);

    /* the slot isn't covered: the same save in another slot has the same checksum */
    put32(d + 4, 3);
    CHECK(uv_checksum_find(d, sizeof d, &(uv_csum){0}) == 1);

    /* the data may fill the file */
    sucker_punch_file(d, sizeof d, sizeof d);
    CHECK(uv_checksum_find(d, sizeof d, &c) == 1 && c.end == sizeof d);

    /* lengths that can't be right are refused, without reading past the file */
    static const uint32_t BAD[] = {0, 15, 16, 4097, 0x7fffffff, 0xffffffff};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        put32(d + 8, BAD[i]);
        CHECK(uv_checksum_find(d, sizeof d, &(uv_csum){0}) == 0);
    }
    /* another game's small file, where the numbers add up by chance (2 + 64 + 90 + 5 + 1), isn't one of these */
    static const uint32_t CHANCE[] = {2, 1, 64, 162, 90, 5, 1};
    memset(d, 0, sizeof d);
    for (size_t i = 0; i < sizeof CHANCE / sizeof CHANCE[0]; i++) put32(d + 4 * i, CHANCE[i]);
    CHECK(uv_checksum_find(d, 64, &(uv_csum){0}) == 0);
    memset(d, 0, sizeof d);                 /* an empty slot */
    CHECK(uv_checksum_find(d, sizeof d, &(uv_csum){0}) == 0);
}

/* the checksums that were there before are still found first */
static void test_crc32(void) {
    uint8_t d[1024];
    uv_csum c;
    for (size_t i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i * 11 + 3);
    put32(d + sizeof d - 4, uv_crc32(d, sizeof d - 4));
    CHECK(uv_checksum_find(d, sizeof d, &c) == 1 && c.kind == UVH_CRC32 && c.pos == sizeof d - 4);
    put32(d, uv_crc32(d + 4, sizeof d - 4));
    CHECK(uv_checksum_find(d, sizeof d, &c) == 1 && c.kind == UVH_CRC32 && c.pos == 0);
}

static void test_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL can't open %s\n", path); failed++; return; }
    static uint8_t d[8 << 20];
    size_t n = fread(d, 1, sizeof d, f);
    fclose(f);
    uv_csum c;
    int was = failed;
    CHECK(uv_checksum_find(d, n, &c) == 1);
    if (failed == was) {
        size_t at = c.start + (c.end - c.start) / 2;
        d[at] ^= 0x5a;
        CHECK(uv_checksum_find(d, n, &(uv_csum){0}) == 0);
        uv_checksum_fix(d, n, &c);
        CHECK(uv_checksum_find(d, n, &(uv_csum){0}) == 1);
    }
    if (failed != was) printf("  in %s\n", path);
}

int main(int argc, char **argv) {
    test_byte_sum();
    test_crc32();
    for (int i = 1; i < argc; i++) test_file(argv[i]);
    if (failed) { printf("%d failed\n", failed); return 1; }
    printf("uv_hash: ok (%d files)\n", argc - 1);
    return 0;
}
