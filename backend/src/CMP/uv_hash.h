/* Checksums a save file may carry over the rest of itself, for the value finder: when a game keeps a CRC32 / Adler-32 /
 * MD5 / SHA-1 / SHA-256 of its save at the start or the end (or after a 4 or 8 byte header), a changed number makes
 * the game refuse the file unless the checksum is made again. Found on the original bytes, fixed on the new ones.
 *
 * Sucker Punch's games (Ghost of Yotei) keep a plain sum instead, in a 16-byte header: version, slot, used length,
 * checksum (little-endian uint32), where the checksum is the version + the used length + every byte after the header
 * up to the used length. The slot isn't covered. */
#ifndef GARLIC_UV_HASH_H
#define GARLIC_UV_HASH_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int kind;           /* UVH_* */
    int big_endian;     /* CRC32 / Adler-32 stored big-endian */
    int zeroed;         /* computed over the whole file with the checksum's own bytes set to 0 */
    size_t pos, size;   /* where the checksum is */
    size_t start, end;  /* the bytes it covers (unless zeroed) */
} uv_csum;

enum { UVH_NONE, UVH_CRC32, UVH_ADLER32, UVH_MD5, UVH_SHA1, UVH_SHA256, UVH_BYTESUM };

/* 1 when d carries one of the checksums (the first that matches), 0 otherwise */
int uv_checksum_find(const uint8_t *d, size_t n, uv_csum *out);
/* writes the checksum c describes for d's current bytes */
void uv_checksum_fix(uint8_t *d, size_t n, const uv_csum *c);
/* "CRC32 at the end", for About This Save */
const char *uv_checksum_name(const uv_csum *c, char *buf, size_t cap);

uint32_t uv_crc32(const uint8_t *d, size_t n);
void uv_sha1(const uint8_t *d, size_t n, uint8_t out[20]);

#endif
