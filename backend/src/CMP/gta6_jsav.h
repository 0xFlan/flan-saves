/* JSAV (GTA VI decrypted story save) container validation and splice rebuild. */
#ifndef GARLIC_GTA6_JSAV_H
#define GARLIC_GTA6_JSAV_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    size_t size;
    size_t min_size;      /* file length kept as zero fill after every rebuild */
    /* Rebuild base, as Save Garage's per-feature Save(b)...build(): the tail bytes
     * after the last section and the minimum length come from the file as it was
     * when the current feature began (see gjsav_begin_feature). */
    uint8_t base_tail[4];
    size_t base_tail_len;
    size_t base_min;
    uint32_t n, n_code, n_script;
    uint32_t *hash, *f1, *f2, *off, *sz;
} gjsav_t;

int gjsav_load(const uint8_t *bytes, size_t len, gjsav_t *j, char *err, size_t err_sz);
void gjsav_free(gjsav_t *j);
int gjsav_find(const gjsav_t *j, uint32_t hash);
/* Replace one section's text and rebuild the JSAV (headers, offsets, padding, zero fill).
 * The result is validated again before it replaces the old buffer. */
int gjsav_replace(gjsav_t *j, size_t idx, const uint8_t *new_text, size_t new_len, char *err, size_t err_sz);
int gjsav_take(gjsav_t *j, uint8_t **bytes, size_t *len);
/* Start a new feature: later replaces rebuild from the file as it is now. */
void gjsav_begin_feature(gjsav_t *j);

#endif
