/* Zstandard (RFC 8878) for the universal editor: a decoder for whole files (any number of frames, skippable frames
 * dropped) and an encoder that writes one frame of raw blocks, so an edited file is valid zstd any decoder reads. */
#ifndef GARLIC_UV_ZSTD_H
#define GARLIC_UV_ZSTD_H

#include <stddef.h>
#include <stdint.h>

/* the data of every frame in d (malloc'ed, at most 64 MB), NULL when it isn't a well-formed zstd file with no
 * dictionary. *checksum: 1 when the first frame carried a content checksum. */
uint8_t *uv_zstd_decode(const uint8_t *d, size_t n, size_t *out_n, int *checksum);
/* c as one frame (content size present, raw blocks of at most 128 KB, a checksum when asked): 0 ok */
int uv_zstd_encode(const uint8_t *c, size_t n, int checksum, uint8_t **out, size_t *out_n);

#endif
