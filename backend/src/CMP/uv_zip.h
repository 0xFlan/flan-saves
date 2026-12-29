/* Zip archives for the universal editor: the entries' files, and the archive made again with some of them replaced
 * (every other entry's bytes kept as they were). Stored and deflated entries; encrypted ones and other methods are
 * kept untouched. No ZIP64. */
#ifndef GARLIC_UV_ZIP_H
#define GARLIC_UV_ZIP_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *name;            /* in the archive */
    size_t name_len;
    uint16_t flags, method;
    uint32_t crc, csize, usize, loff;
    size_t cd_off, cd_len;          /* its central directory record */
    size_t lh_len;                  /* its local header (with name and extra) */
    size_t span_off, span_len;      /* local header to the next entry, kept whole when it isn't replaced */
    int dir;                        /* a folder */
    int plain;                      /* stored or deflated, not encrypted: readable */
} uv_zip_ent;

typedef struct {
    const uint8_t *d;
    size_t n;
    uv_zip_ent *e;
    size_t ne;
    size_t cd_off, cd_len, eocd_off;
} uv_zip;

/* d starts like a zip file */
int uv_zip_sig(const uint8_t *d, size_t n);
/* 0 ok (free with uv_zip_close), -1 not a zip this reads. The archive's bytes must outlive z. */
int uv_zip_open(uv_zip *z, const uint8_t *d, size_t n);
void uv_zip_close(uv_zip *z);
/* an entry's file (malloc'ed, at least 1 byte; *out_n bytes), NULL when it isn't readable or its checksum is wrong */
uint8_t *uv_zip_extract(const uv_zip *z, size_t i, size_t *out_n);
/* the archive with entry i's file replaced by newdata[i] / newlen[i] where newdata[i] isn't NULL; 0 ok */
int uv_zip_rebuild(const uv_zip *z, const uint8_t *const *newdata, const size_t *newlen, uint8_t **out, size_t *out_n);

#endif
