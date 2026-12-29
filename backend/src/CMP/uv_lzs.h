/* LZString (pieroxy's lz-string, as RPG Maker MV's .rpgsave files and many HTML5/JS game ports keep their saves):
 * decompressFromBase64 / compressToBase64, on the UTF-16 code units JavaScript strings are made of; the text in and out
 * here is UTF-8. */
#ifndef GARLIC_UV_LZS_H
#define GARLIC_UV_LZS_H

#include <stddef.h>
#include <stdint.h>

/* the text an LZString base64 string holds (malloc'ed UTF-8), NULL when it isn't one */
uint8_t *uv_lzs_decode_b64(const uint8_t *in, size_t n, size_t *out_n);
/* text (UTF-8) as LZString base64, the way lz-string's compressToBase64 writes it: 0 ok */
int uv_lzs_encode_b64(const uint8_t *text, size_t n, uint8_t **out, size_t *out_n);

#endif
