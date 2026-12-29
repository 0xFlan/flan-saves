#ifndef GARLIC_SECOND_LAYER_H
#define GARLIC_SECOND_LAYER_H

#include <stddef.h>
#include <stdint.h>

int second_layer_pack_mount(const char *root, const char *title_id,
                            char *err, size_t err_sz);

/* Exported ASAV helpers for the in-place GTA VI editor. */
int second_layer_decode_buffer(const uint8_t *file, size_t file_size,
                               uint8_t **plain, size_t *plain_size,
                               uint32_t *flags, uint32_t *stored_size,
                               char *err, size_t err_sz);
int second_layer_rebuild_buffer(const uint8_t *original, size_t original_size,
                                const uint8_t *plaintext, size_t plaintext_size,
                                uint8_t **out, size_t *out_size, int *changed,
                                char *err, size_t err_sz);
int second_layer_header_ok(const uint8_t *file, size_t file_size);

#endif
