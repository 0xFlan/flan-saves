/* Host-only fixture tool: wraps a JSAV file into a valid PS5 ASAV container
 * using the same inner keys/crypto as second_layer.c. Not part of the ELF. */
#include "../src/CMP/second_layer.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s <jsav_in> <asav_out> <slot SARCnnnn|memory.dat> <unix_saved_at> [autosave]\n", argv[0]);
        return 2;
    }
    const char *in = argv[1], *out = argv[2], *slot = argv[3];
    uint64_t when = strtoull(argv[4], NULL, 10);
    int autosave = argc > 5 && !strcmp(argv[5], "autosave");
    buffer_t jsav = {0};
    if (read_file(in, &jsav) < 0) { fprintf(stderr, "cannot read %s\n", in); return 1; }
    buffer_t comp = {0};
    if (encode_lz4(jsav.data, jsav.size, &comp) < 0) { fprintf(stderr, "lz4 failed\n"); return 1; }
    uint32_t clear_size = (uint32_t)(HEADER_SIZE + comp.size);
    uint8_t pad = (uint8_t)(16 - comp.size % 16);
    if (buffer_resize(&comp, comp.size + pad, pad) < 0) return 1;
    inner_crypt(comp.data, comp.size);

    uint8_t header[HEADER_SIZE];
    memset(header, 0, sizeof(header));
    memcpy(header, "ASAV", 4);
    put32(header + 4, 1);            /* PS5 version */
    put32(header + 8, 1);            /* story kind */
    put32(header + 12, 3);           /* story mode */
    put32(header + 16, 0x180);       /* encrypted + integrity */
    put32(header + 20, HEADER_SIZE);
    put32(header + 24, clear_size);
    put32(header + 28, (uint32_t)(HEADER_SIZE + jsav.size));
    put64(header + 0x20, when);
    const char *title = "(Test) GTA VI Fixture";
    for (size_t i = 0; title[i] && i < 128; i++) { header[0x28 + i * 2] = (uint8_t)title[i]; }
    const char *slotname = autosave ? "SARC0015" : slot;
    snprintf((char *)header + 0x128, 40, "%s", slotname);
    put32(header + 0x150, autosave ? 0x10000 : 0);
    put32(header + 0x154, 0x001ca430);
    float pct = 32.67f;
    memcpy(header + 0x158, &pct, 4);
    put32(header + 0x15C, autosave ? 15 : (uint32_t)atoi(slot + 4));

    buffer_t sealed = {0};
    if (buffer_append(&sealed, header, HEADER_SIZE) < 0 || buffer_append(&sealed, comp.data, comp.size) < 0) return 1;
    put32(sealed.data + 0x168, (uint32_t)(HEADER_SIZE + comp.size + TRAILER_SIZE));
    put32(sealed.data + 0x160, header_checksum(sealed.data));
    uint8_t tag[32];
    authentication_tag(&sealed, tag);
    if (buffer_append(&sealed, tag, TRAILER_SIZE) < 0) return 1;
    if (autosave) {
        if (sealed.size > 2 * 1024 * 1024 || buffer_resize(&sealed, 2 * 1024 * 1024, 0) < 0) return 1;
    }
    int fd = open(out, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) { fprintf(stderr, "cannot create %s\n", out); return 1; }
    size_t off = 0;
    while (off < sealed.size) {
        ssize_t w = write(fd, sealed.data + off, sealed.size - off);
        if (w <= 0) { close(fd); fprintf(stderr, "write failed\n"); return 1; }
        off += (size_t)w;
    }
    close(fd);
    printf("%s: jsav=%zu asav=%zu stored=%u\n", out, jsav.size, sealed.size, read32(sealed.data + 0x168));
    return 0;
}
