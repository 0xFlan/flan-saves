/* Zip archives: see uv_zip.h. */
#include <stdlib.h>
#include <string.h>

#include "miniz_tinfl.h"
#include "rd_common.h"
#include "uv_zip.h"

#define ZIP_MAX_ENTRIES 4096
#define ZIP_MAX_FILE (64u * 1024 * 1024)

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static uint32_t zcrc(const uint8_t *d, size_t n) {
    static uint32_t tab[256];
    static int init;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
            tab[i] = c;
        }
        init = 1;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ d[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

int uv_zip_sig(const uint8_t *d, size_t n) { return n >= 22 && !memcmp(d, "PK\x03\x04", 4); }

void uv_zip_close(uv_zip *z) { free(z->e); z->e = NULL; z->ne = 0; }

static int by_loff(const void *a, const void *b) {
    uint32_t x = (*(const uv_zip_ent *const *)a)->loff, y = (*(const uv_zip_ent *const *)b)->loff;
    return x < y ? -1 : x > y;
}

int uv_zip_open(uv_zip *z, const uint8_t *d, size_t n) {
    memset(z, 0, sizeof *z);
    if (!uv_zip_sig(d, n)) return -1;
    /* the end record: the last "PK\5\6" whose comment runs to the end of the file */
    size_t eo = 0;
    int found = 0;
    for (size_t k = 0; k <= 65535 + 22 && k + 22 <= n && !found; k++) {
        size_t at = n - 22 - k;
        if (!memcmp(d + at, "PK\x05\x06", 4) && at + 22 + le16(d + at + 20) == n) { eo = at; found = 1; }
    }
    if (!found) return -1;
    if (le16(d + eo + 4) || le16(d + eo + 6) || le16(d + eo + 8) != le16(d + eo + 10)) return -1;
    size_t ne = le16(d + eo + 10);
    uint32_t cd_size = rd_le32(d + eo + 12), cd_off = rd_le32(d + eo + 16);
    if (ne == 0xFFFF || cd_size == 0xFFFFFFFFu || cd_off == 0xFFFFFFFFu) return -1;           /* ZIP64 */
    if (eo >= 20 && !memcmp(d + eo - 20, "PK\x06\x07", 4)) return -1;
    if (!ne || ne > ZIP_MAX_ENTRIES || (size_t)cd_off + cd_size > eo) return -1;
    z->d = d;
    z->n = n;
    z->eocd_off = eo;
    z->cd_off = cd_off;
    z->cd_len = cd_size;
    z->e = calloc(ne, sizeof *z->e);
    const uv_zip_ent **ord = malloc(ne * sizeof *ord);
    if (!z->e || !ord) { free(ord); uv_zip_close(z); return -1; }
    z->ne = ne;
    size_t q = cd_off, end = (size_t)cd_off + cd_size;
    for (size_t i = 0; i < ne; i++) {
        uv_zip_ent *e = &z->e[i];
        if (q + 46 > end || memcmp(d + q, "PK\x01\x02", 4)) goto bad;
        size_t nl = le16(d + q + 28), xl = le16(d + q + 30), cl = le16(d + q + 32);
        if (q + 46 + nl + xl + cl > end || le16(d + q + 34)) goto bad;
        e->flags = le16(d + q + 8);
        e->method = le16(d + q + 10);
        e->crc = rd_le32(d + q + 16);
        e->csize = rd_le32(d + q + 20);
        e->usize = rd_le32(d + q + 24);
        e->loff = rd_le32(d + q + 42);
        if (e->csize == 0xFFFFFFFFu || e->usize == 0xFFFFFFFFu || e->loff == 0xFFFFFFFFu) goto bad;
        e->name = d + q + 46;
        e->name_len = nl;
        e->cd_off = q;
        e->cd_len = 46 + nl + xl + cl;
        q += e->cd_len;
        if ((size_t)e->loff + 30 > cd_off || memcmp(d + e->loff, "PK\x03\x04", 4)) goto bad;
        e->lh_len = 30 + (size_t)le16(d + e->loff + 26) + le16(d + e->loff + 28);
        if ((size_t)e->loff + e->lh_len + e->csize > cd_off) goto bad;
        e->dir = nl && e->name[nl - 1] == '/' && !e->usize;
        e->plain = !(e->flags & 0x2041) && (e->method == 0 ? e->csize == e->usize : e->method == 8);
        ord[i] = e;
    }
    if (q != end) goto bad;
    /* each entry runs to the next one's local header (the last, to the central directory); the first starts the file */
    qsort(ord, ne, sizeof *ord, by_loff);
    if (ord[0]->loff) goto bad;
    for (size_t i = 0; i < ne; i++) {
        size_t next = i + 1 < ne ? ord[i + 1]->loff : cd_off;
        uv_zip_ent *e = (uv_zip_ent *)ord[i];
        if (next <= e->loff || next < (size_t)e->loff + e->lh_len + e->csize) goto bad;
        e->span_off = e->loff;
        e->span_len = next - e->loff;
    }
    free(ord);
    return 0;
bad:
    free(ord);
    uv_zip_close(z);
    return -1;
}

uint8_t *uv_zip_extract(const uv_zip *z, size_t i, size_t *out_n) {
    const uv_zip_ent *e = &z->e[i];
    if (!e->plain || e->usize > ZIP_MAX_FILE) return NULL;
    const uint8_t *src = z->d + e->loff + e->lh_len;
    uint8_t *o = malloc((size_t)e->usize + 1);
    if (!o) return NULL;
    if (e->method == 0) memcpy(o, src, e->usize);
    else {
        /* deflate expands at most about 1,032 times */
        if (e->usize > (uint64_t)e->csize * 1040 + 4096) { free(o); return NULL; }
        size_t got = e->usize ? tinfl_decompress_mem_to_mem(o, e->usize, src, e->csize, 0) : 0;
        if (e->usize ? got != e->usize : e->csize > 2) { free(o); return NULL; }
    }
    if (zcrc(o, e->usize) != e->crc) { free(o); return NULL; }
    *out_n = e->usize;
    return o;
}

int uv_zip_rebuild(const uv_zip *z, const uint8_t *const *newdata, const size_t *newlen, uint8_t **out, size_t *out_n) {
    size_t ne = z->ne;
    uint8_t **cdat = calloc(ne, sizeof *cdat);
    size_t *clen = calloc(ne, sizeof *clen);
    uint16_t *meth = calloc(ne, sizeof *meth);
    uint32_t *crc = calloc(ne, sizeof *crc);
    size_t *noff = calloc(ne, sizeof *noff);
    const uv_zip_ent **ord = malloc(ne * sizeof *ord);
    uint8_t *o = NULL;
    int rc = -1;
    if (!cdat || !clen || !meth || !crc || !noff || !ord) goto done;
    /* the replaced entries' data: deflated, or stored when that is smaller */
    size_t total = 22 + (z->n - z->eocd_off - 22);
    for (size_t i = 0; i < ne; i++) {
        ord[i] = &z->e[i];
        if (!newdata[i]) { total += z->e[i].span_len + z->e[i].cd_len; continue; }
        if (newlen[i] > ZIP_MAX_FILE) goto done;
        uint8_t *dz = NULL;
        size_t dn = 0;
        if (newlen[i] && rd_deflate_raw(newdata[i], newlen[i], &dz, &dn) < 0) goto done;
        crc[i] = zcrc(newdata[i], newlen[i]);
        if (newlen[i] && dn < newlen[i]) { cdat[i] = dz; clen[i] = dn; meth[i] = 8; }
        else {
            free(dz);
            cdat[i] = malloc(newlen[i] + 1);
            if (!cdat[i]) goto done;
            memcpy(cdat[i], newdata[i], newlen[i]);
            clen[i] = newlen[i];
            meth[i] = 0;
        }
        total += z->e[i].lh_len + clen[i] + z->e[i].cd_len;
    }
    if (total >= 0xFFFFFFF0u) goto done;
    o = malloc(total + 1);
    if (!o) goto done;
    qsort(ord, ne, sizeof *ord, by_loff);
    size_t p = 0;
    for (size_t k = 0; k < ne; k++) {
        const uv_zip_ent *e = ord[k];
        size_t i = (size_t)(e - z->e);
        noff[i] = p;
        if (!newdata[i]) { memcpy(o + p, z->d + e->span_off, e->span_len); p += e->span_len; continue; }
        uint8_t *lh = o + p;
        memcpy(lh, z->d + e->loff, e->lh_len);
        if (meth[i] == 8 && le16(lh + 4) < 20) put16(lh + 4, 20);
        put16(lh + 6, le16(lh + 6) & ~8u);                    /* sizes are in the header now: no data descriptor */
        put16(lh + 8, meth[i]);
        rd_put32(lh + 14, crc[i]);
        rd_put32(lh + 18, (uint32_t)clen[i]);
        rd_put32(lh + 22, (uint32_t)newlen[i]);
        p += e->lh_len;
        memcpy(o + p, cdat[i], clen[i]);
        p += clen[i];
    }
    size_t cd_at = p;
    for (size_t i = 0; i < ne; i++) {
        const uv_zip_ent *e = &z->e[i];
        uint8_t *c = o + p;
        memcpy(c, z->d + e->cd_off, e->cd_len);
        rd_put32(c + 42, (uint32_t)noff[i]);
        if (newdata[i]) {
            if (meth[i] == 8 && le16(c + 6) < 20) put16(c + 6, 20);
            put16(c + 8, le16(c + 8) & ~8u);
            put16(c + 10, meth[i]);
            rd_put32(c + 16, crc[i]);
            rd_put32(c + 20, (uint32_t)clen[i]);
            rd_put32(c + 24, (uint32_t)newlen[i]);
        }
        p += e->cd_len;
    }
    memcpy(o + p, z->d + z->eocd_off, z->n - z->eocd_off);
    rd_put32(o + p + 12, (uint32_t)(p - cd_at));
    rd_put32(o + p + 16, (uint32_t)cd_at);
    p += z->n - z->eocd_off;
    *out = o;
    *out_n = p;
    o = NULL;
    rc = 0;
done:
    free(o);
    for (size_t i = 0; cdat && i < ne; i++) free(cdat[i]);
    free(cdat);
    free(clen);
    free(meth);
    free(crc);
    free(noff);
    free(ord);
    return rc;
}
