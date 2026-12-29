/* Zstandard: see uv_zstd.h. Frames, raw / RLE / compressed blocks (Huffman literals, FSE sequences, repeat offsets). */
#include <stdlib.h>
#include <string.h>

#include "uv_zstd.h"

#define ZS_MAX_OUT (64u * 1024 * 1024)
#define ZS_BLOCK 131072u

static uint32_t ld32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t ld64(const uint8_t *p) { return (uint64_t)ld32(p) | (uint64_t)ld32(p + 4) << 32; }
static void st32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static int highbit(uint32_t v) { int b = 0; while (v >>= 1) b++; return b; }

/* ---------------------------------------------------------------- XXH64 */
static uint64_t rotl64(uint64_t x, int r) { return x << r | x >> (64 - r); }
static const uint64_t XP1 = 11400714785074694791ULL, XP2 = 14029467366897019727ULL, XP3 = 1609587929392839161ULL,
                      XP4 = 9650029242287828579ULL, XP5 = 2870177450012600261ULL;
static uint64_t xround(uint64_t acc, uint64_t in) { return rotl64(acc + in * XP2, 31) * XP1; }
static uint64_t xmerge(uint64_t h, uint64_t v) { return (h ^ xround(0, v)) * XP1 + XP4; }
static uint64_t xxh64(const uint8_t *p, size_t n) {
    size_t i = 0;
    uint64_t h;
    if (n >= 32) {
        uint64_t v1 = XP1 + XP2, v2 = XP2, v3 = 0, v4 = 0 - XP1;
        for (; i + 32 <= n; i += 32) {
            v1 = xround(v1, ld64(p + i));
            v2 = xround(v2, ld64(p + i + 8));
            v3 = xround(v3, ld64(p + i + 16));
            v4 = xround(v4, ld64(p + i + 24));
        }
        h = rotl64(v1, 1) + rotl64(v2, 7) + rotl64(v3, 12) + rotl64(v4, 18);
        h = xmerge(h, v1); h = xmerge(h, v2); h = xmerge(h, v3); h = xmerge(h, v4);
    } else h = XP5;
    h += (uint64_t)n;
    for (; i + 8 <= n; i += 8) h = rotl64(h ^ xround(0, ld64(p + i)), 27) * XP1 + XP4;
    if (i + 4 <= n) { h = rotl64(h ^ (uint64_t)ld32(p + i) * XP1, 23) * XP2 + XP3; i += 4; }
    for (; i < n; i++) h = rotl64(h ^ (uint64_t)p[i] * XP5, 11) * XP1;
    h ^= h >> 33; h *= XP2; h ^= h >> 29; h *= XP3; h ^= h >> 32;
    return h;
}

/* ---------------------------------------------------------------- bit readers */
/* backward: bits are read from the end of the stream (after its stop bit) towards the start; pos = bits left */
typedef struct { const uint8_t *d; size_t len; int64_t pos; } zbr;

static int zbr_init(zbr *b, const uint8_t *d, size_t n) {
    if (!n || !d[n - 1]) return -1;
    b->d = d;
    b->len = n;
    b->pos = (int64_t)(n - 1) * 8 + highbit(d[n - 1]);
    return 0;
}
static uint64_t zload(const zbr *b, size_t at) {
    if (at + 8 <= b->len) return ld64(b->d + at);
    uint64_t w = 0;
    for (size_t k = 0; k < 8 && at + k < b->len; k++) w |= (uint64_t)b->d[at + k] << (8 * k);
    return w;
}
/* n (0..32) bits; reading past the start gives zeros and leaves pos negative */
static uint32_t zbr_read(zbr *b, int n) {
    if (!n) return 0;
    b->pos -= n;
    uint64_t v = b->pos >= 0 ? zload(b, (size_t)(b->pos >> 3)) >> (b->pos & 7) : (b->pos > -64 ? zload(b, 0) << (-b->pos) : 0);
    return (uint32_t)(v & (n == 32 ? 0xffffffffu : (1u << n) - 1));
}
static uint32_t zbr_peek(zbr *b, int n) {
    int64_t save = b->pos;
    uint32_t v = zbr_read(b, n);
    b->pos = save;
    return v;
}

/* forward: an FSE table's description */
static uint32_t fpeek(const uint8_t *d, size_t n, size_t bp, int k) {
    uint32_t v = 0;
    for (int i = 0; i < k; i++) {
        size_t q = bp + (size_t)i;
        if ((q >> 3) < n) v |= (uint32_t)((d[q >> 3] >> (q & 7)) & 1) << i;
    }
    return v;
}

/* ---------------------------------------------------------------- FSE */
typedef struct { int al; uint8_t sym[512], nb[512]; uint16_t base[512]; } zfse;

static int zfse_build(zfse *t, const int16_t *norm, int nsym, int al) {
    uint16_t next[256];
    int size = 1 << al, mask = size - 1, high = size - 1;
    t->al = al;
    for (int s = 0; s < nsym; s++) {
        if (norm[s] == -1) { if (high < 0) return -1; t->sym[high--] = (uint8_t)s; next[s] = 1; }
        else next[s] = (uint16_t)norm[s];
    }
    int step = (size >> 1) + (size >> 3) + 3, pos = 0;
    for (int s = 0; s < nsym; s++)
        for (int i = 0; i < norm[s]; i++) {
            t->sym[pos] = (uint8_t)s;
            do pos = (pos + step) & mask; while (pos > high);
        }
    if (pos) return -1;
    for (int u = 0; u < size; u++) {
        int s = t->sym[u];
        uint32_t ns = next[s]++;
        int nb = al - highbit(ns);
        if (nb < 0) return -1;
        t->nb[u] = (uint8_t)nb;
        t->base[u] = (uint16_t)((ns << nb) - (uint32_t)size);
    }
    return 0;
}

static void zfse_rle(zfse *t, int sym) { t->al = 0; t->sym[0] = (uint8_t)sym; t->nb[0] = 0; t->base[0] = 0; }

/* a table's normalized counts from the stream; *used: bytes read */
static int zfse_ncount(const uint8_t *d, size_t n, int maxsym, int maxal, int16_t *norm, int *nsym, int *al, size_t *used) {
    size_t bp = 0, total = n * 8;
    if (total < 4) return -1;
    int a = 5 + (int)fpeek(d, n, 0, 4);
    bp = 4;
    if (a > maxal) return -1;
    int remaining = (1 << a) + 1, threshold = 1 << a, nb = a + 1, sym = 0, prev0 = 0;
    while (remaining > 1 && sym <= maxsym) {
        if (prev0) {
            for (;;) {
                if (bp + 2 > total) return -1;
                int r = (int)fpeek(d, n, bp, 2);
                bp += 2;
                for (int i = 0; i < r; i++) { if (sym > maxsym) return -1; norm[sym++] = 0; }
                if (r != 3) break;
            }
            if (sym > maxsym) return -1;
        }
        int max = (2 * threshold - 1) - remaining, count, use;
        uint32_t pk = fpeek(d, n, bp, nb);
        if ((int)(pk & (uint32_t)(threshold - 1)) < max) { count = (int)(pk & (uint32_t)(threshold - 1)); use = nb - 1; }
        else { count = (int)(pk & (uint32_t)(2 * threshold - 1)); if (count >= threshold) count -= max; use = nb; }
        bp += (size_t)use;
        if (bp > total) return -1;
        count--;
        remaining -= count < 0 ? -count : count;
        if (remaining < 1) return -1;
        norm[sym++] = (int16_t)count;
        prev0 = !count;
        while (remaining < threshold) { nb--; threshold >>= 1; }
    }
    if (remaining != 1) return -1;
    *nsym = sym;
    *al = a;
    *used = (bp + 7) / 8;
    return 0;
}

/* ---------------------------------------------------------------- Huffman literals */
typedef struct { int bits; uint8_t sym[2048], nb[2048]; } zhuf;

/* the tree description at d: its weights (FSE-packed or 4 bits each) as a decoding table; *used: bytes */
static int zhuf_read(zhuf *h, const uint8_t *d, size_t n, size_t *used) {
    uint8_t w[257];
    int nw = 0;
    if (!n) return -1;
    int hb = d[0];
    if (hb >= 128) {
        nw = hb - 127;
        size_t nbytes = (size_t)(nw + 1) / 2;
        if (1 + nbytes > n) return -1;
        for (int i = 0; i < nw; i++) w[i] = i & 1 ? d[1 + i / 2] & 15 : d[1 + i / 2] >> 4;
        *used = 1 + nbytes;
    } else {
        if (!hb || (size_t)hb + 1 > n) return -1;
        int16_t norm[256];
        int ns, al;
        size_t u;
        zfse t;
        if (zfse_ncount(d + 1, (size_t)hb, 255, 6, norm, &ns, &al, &u) < 0 || zfse_build(&t, norm, ns, al) < 0 || u >= (size_t)hb) return -1;
        zbr b;
        if (zbr_init(&b, d + 1 + u, (size_t)hb - u) < 0) return -1;
        uint32_t s1 = zbr_read(&b, al), s2 = zbr_read(&b, al);
        if (b.pos < 0) return -1;
        for (;;) {
            if (nw >= 255) return -1;
            w[nw++] = t.sym[s1];
            s1 = t.base[s1] + zbr_read(&b, t.nb[s1]);
            if (b.pos < 0) { w[nw++] = t.sym[s2]; break; }
            if (nw >= 255) return -1;
            w[nw++] = t.sym[s2];
            s2 = t.base[s2] + zbr_read(&b, t.nb[s2]);
            if (b.pos < 0) { w[nw++] = t.sym[s1]; break; }
        }
        *used = 1 + (size_t)hb;
    }
    uint32_t sum = 0, cnt[13] = {0};
    for (int i = 0; i < nw; i++) { if (w[i] > 11) return -1; if (w[i]) sum += 1u << (w[i] - 1); cnt[w[i]]++; }
    if (!sum) return -1;
    int bits = highbit(sum) + 1;
    uint32_t rest = (1u << bits) - sum;
    if (bits > 11 || rest & (rest - 1)) return -1;
    w[nw] = (uint8_t)(highbit(rest) + 1);
    cnt[w[nw]]++;
    nw++;
    uint32_t start[13], next = 0;
    for (int wt = 1; wt <= bits; wt++) { start[wt] = next; next += cnt[wt] << (wt - 1); }
    if (next != 1u << bits) return -1;
    for (int s = 0; s < nw; s++) {
        int wt = w[s];
        if (!wt) continue;
        uint32_t len = 1u << (wt - 1);
        for (uint32_t k = 0; k < len; k++) { h->sym[start[wt] + k] = (uint8_t)s; h->nb[start[wt] + k] = (uint8_t)(bits + 1 - wt); }
        start[wt] += len;
    }
    h->bits = bits;
    return 0;
}

static int zhuf_stream(const zhuf *h, const uint8_t *d, size_t n, uint8_t *out, size_t cnt) {
    zbr b;
    if (zbr_init(&b, d, n) < 0) return -1;
    for (size_t i = 0; i < cnt; i++) {
        uint32_t v = zbr_peek(&b, h->bits);
        out[i] = h->sym[v];
        b.pos -= h->nb[v];
    }
    return b.pos == 0 ? 0 : -1;
}

/* ---------------------------------------------------------------- blocks */
typedef struct {
    zfse ll, of, ml;
    int have_ll, have_of, have_ml, have_huf;
    zhuf huf;
    uint32_t rep[3];
    uint8_t lit[ZS_BLOCK + 16];
} zstate;

static const uint16_t LL_BITS[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint32_t LL_BASE[36] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
static const uint16_t ML_BITS[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint32_t ML_BASE[53] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
static const int16_t LL_DEF[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
static const int16_t ML_DEF[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
static const int16_t OF_DEF[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

static int out_reserve(uint8_t **out, size_t *cap, size_t need) {
    if (need > ZS_MAX_OUT) return -1;
    if (need <= *cap) return 0;
    size_t nc = *cap ? *cap : 65536;
    while (nc < need) nc *= 2;
    if (nc > ZS_MAX_OUT) nc = ZS_MAX_OUT;
    uint8_t *nb = realloc(*out, nc);
    if (!nb) return -1;
    *out = nb;
    *cap = nc;
    return 0;
}

/* one symbol table of the sequences section: its mode, then (FSE) its description; *p moves past what it read */
static int seq_table(zfse *t, int *have, int mode, const uint8_t *b, size_t bn, size_t *p, const int16_t *def, int ndef, int defal, int maxsym, int maxal) {
    if (mode == 0) { if (zfse_build(t, def, ndef, defal) < 0) return -1; }
    else if (mode == 1) { if (*p >= bn || b[*p] > maxsym) return -1; zfse_rle(t, b[*p]); (*p)++; }
    else if (mode == 2) {
        int16_t norm[256];
        int ns, al;
        size_t u;
        if (zfse_ncount(b + *p, bn - *p, maxsym, maxal, norm, &ns, &al, &u) < 0 || zfse_build(t, norm, ns, al) < 0) return -1;
        *p += u;
    } else if (!*have) return -1;
    *have = 1;
    return 0;
}

static int decode_block(zstate *st, const uint8_t *b, size_t bn, uint8_t **out, size_t *on, size_t *cap, size_t fstart) {
    size_t bstart = *on, p = 0;
    /* literals */
    if (!bn) return -1;
    int ltype = b[0] & 3, sf = (b[0] >> 2) & 3;
    const uint8_t *lit = st->lit;
    size_t litn;
    if (ltype <= 1) {
        size_t hdr = sf == 1 ? 2 : sf == 3 ? 3 : 1;
        if (hdr > bn) return -1;
        litn = hdr == 1 ? (size_t)(b[0] >> 3) : hdr == 2 ? (size_t)(b[0] >> 4) | (size_t)b[1] << 4 : (size_t)(b[0] >> 4) | (size_t)b[1] << 4 | (size_t)b[2] << 12;
        if (litn > ZS_BLOCK) return -1;
        if (ltype == 0) { if (hdr + litn > bn) return -1; lit = b + hdr; p = hdr + litn; }
        else { if (hdr + 1 > bn) return -1; memset(st->lit, b[hdr], litn); p = hdr + 1; }
    } else {
        int streams = sf == 0 ? 1 : 4;
        size_t hdr = sf <= 1 ? 3 : sf == 2 ? 4 : 5, cs;
        if (hdr > bn) return -1;
        if (sf <= 1) { litn = (size_t)(b[0] >> 4) | (size_t)(b[1] & 0x3F) << 4; cs = (size_t)(b[1] >> 6) | (size_t)b[2] << 2; }
        else if (sf == 2) { litn = (size_t)(b[0] >> 4) | (size_t)b[1] << 4 | (size_t)(b[2] & 3) << 12; cs = (size_t)(b[2] >> 2) | (size_t)b[3] << 6; }
        else { litn = (size_t)(b[0] >> 4) | (size_t)b[1] << 4 | (size_t)(b[2] & 0x3F) << 12; cs = (size_t)(b[2] >> 6) | (size_t)b[3] << 2 | (size_t)b[4] << 10; }
        if (litn > ZS_BLOCK || hdr + cs > bn) return -1;
        const uint8_t *d = b + hdr;
        size_t dn = cs;
        if (ltype == 2) {
            size_t used;
            if (zhuf_read(&st->huf, d, dn, &used) < 0) return -1;
            st->have_huf = 1;
            d += used;
            dn -= used;
        } else if (!st->have_huf) return -1;
        if (streams == 1) { if (zhuf_stream(&st->huf, d, dn, st->lit, litn) < 0) return -1; }
        else {
            if (dn < 6) return -1;
            size_t s1 = (size_t)d[0] | (size_t)d[1] << 8, s2 = (size_t)d[2] | (size_t)d[3] << 8, s3 = (size_t)d[4] | (size_t)d[5] << 8;
            if (s1 + s2 + s3 + 6 >= dn) return -1;
            size_t s4 = dn - 6 - s1 - s2 - s3, seg = (litn + 3) / 4;
            if (litn < 3 * seg) return -1;
            const uint8_t *q = d + 6;
            if (zhuf_stream(&st->huf, q, s1, st->lit, seg) < 0 || zhuf_stream(&st->huf, q + s1, s2, st->lit + seg, seg) < 0 ||
                zhuf_stream(&st->huf, q + s1 + s2, s3, st->lit + 2 * seg, seg) < 0 ||
                zhuf_stream(&st->huf, q + s1 + s2 + s3, s4, st->lit + 3 * seg, litn - 3 * seg) < 0) return -1;
        }
        p = hdr + cs;
    }
    /* sequences */
    if (p >= bn) return -1;
    size_t nseq = b[p++];
    if (nseq >= 128) {
        if (nseq == 255) { if (p + 2 > bn) return -1; nseq = (size_t)b[p] + ((size_t)b[p + 1] << 8) + 0x7F00; p += 2; }
        else { if (p >= bn) return -1; nseq = ((nseq - 128) << 8) + b[p++]; }
    }
    size_t lp = 0;
    if (nseq) {
        if (p >= bn) return -1;
        int modes = b[p++];
        if (modes & 3) return -1;
        if (seq_table(&st->ll, &st->have_ll, modes >> 6, b, bn, &p, LL_DEF, 36, 6, 35, 9) < 0 ||
            seq_table(&st->of, &st->have_of, (modes >> 4) & 3, b, bn, &p, OF_DEF, 29, 5, 31, 8) < 0 ||
            seq_table(&st->ml, &st->have_ml, (modes >> 2) & 3, b, bn, &p, ML_DEF, 53, 6, 52, 9) < 0) return -1;
        zbr r;
        if (p >= bn || zbr_init(&r, b + p, bn - p) < 0) return -1;
        uint32_t sl = zbr_read(&r, st->ll.al), so = zbr_read(&r, st->of.al), sm = zbr_read(&r, st->ml.al);
        if (r.pos < 0) return -1;
        for (size_t i = 0; i < nseq; i++) {
            int lc = st->ll.sym[sl], oc = st->of.sym[so], mc = st->ml.sym[sm];
            uint32_t ofv = (1u << oc) + zbr_read(&r, oc);
            uint32_t ml = ML_BASE[mc] + zbr_read(&r, ML_BITS[mc]);
            uint32_t ll = LL_BASE[lc] + zbr_read(&r, LL_BITS[lc]);
            if (i + 1 < nseq) {
                sl = st->ll.base[sl] + zbr_read(&r, st->ll.nb[sl]);
                sm = st->ml.base[sm] + zbr_read(&r, st->ml.nb[sm]);
                so = st->of.base[so] + zbr_read(&r, st->of.nb[so]);
            }
            if (r.pos < 0) return -1;
            uint32_t off;
            if (ofv > 3) { off = ofv - 3; st->rep[2] = st->rep[1]; st->rep[1] = st->rep[0]; st->rep[0] = off; }
            else {
                uint32_t idx = ofv - 1 + (ll == 0);
                off = idx == 3 ? st->rep[0] - 1 : st->rep[idx];
                if (!off) return -1;
                if (idx) { if (idx != 1) st->rep[2] = st->rep[1]; st->rep[1] = st->rep[0]; st->rep[0] = off; }
            }
            if (ll > litn - lp || (size_t)ll + ml > ZS_BLOCK || *on - bstart + ll + ml > ZS_BLOCK) return -1;
            if (out_reserve(out, cap, *on + ll + ml) < 0) return -1;
            memcpy(*out + *on, lit + lp, ll);
            lp += ll;
            *on += ll;
            if (off > *on - fstart) return -1;
            for (uint32_t k = 0; k < ml; k++, (*on)++) (*out)[*on] = (*out)[*on - off];
        }
        if (r.pos != 0) return -1;
    } else if (p != bn) return -1;
    if (litn - lp + (*on - bstart) > ZS_BLOCK) return -1;
    if (out_reserve(out, cap, *on + litn - lp) < 0) return -1;
    memcpy(*out + *on, lit + lp, litn - lp);
    *on += litn - lp;
    return 0;
}

/* ---------------------------------------------------------------- frames */
uint8_t *uv_zstd_decode(const uint8_t *d, size_t n, size_t *out_n, int *checksum) {
    uint8_t *out = NULL;
    size_t on = 0, cap = 0, p = 0;
    int frames = 0;
    zstate *st = malloc(sizeof *st);
    if (!st) return NULL;
    *checksum = 0;
    while (p < n) {
        if (p + 4 > n) goto bad;
        uint32_t magic = ld32(d + p);
        if ((magic & 0xFFFFFFF0u) == 0x184D2A50u) {
            if (p + 8 > n) goto bad;
            uint32_t sz = ld32(d + p + 4);
            if (sz > n - p - 8) goto bad;
            p += 8 + (size_t)sz;
            continue;
        }
        if (magic != 0xFD2FB528u) goto bad;
        p += 4;
        if (p >= n) goto bad;
        int fhd = d[p++];
        int fcs_flag = fhd >> 6, single = (fhd >> 5) & 1, cks = (fhd >> 2) & 1, did = fhd & 3;
        if (fhd & 8) goto bad;
        if (!single) { if (p >= n) goto bad; p++; }
        size_t dsz = did == 0 ? 0 : did == 1 ? 1 : did == 2 ? 2 : 4;
        if (p + dsz > n) goto bad;
        for (size_t i = 0; i < dsz; i++) if (d[p + i]) goto bad;      /* a dictionary: not here */
        p += dsz;
        size_t fsz = fcs_flag == 0 ? (single ? 1 : 0) : fcs_flag == 1 ? 2 : fcs_flag == 2 ? 4 : 8;
        uint64_t fcs = 0;
        if (p + fsz > n) goto bad;
        for (size_t i = 0; i < fsz; i++) fcs |= (uint64_t)d[p + i] << (8 * i);
        if (fcs_flag == 1) fcs += 256;
        p += fsz;
        if (fsz && fcs > ZS_MAX_OUT) goto bad;
        size_t fstart = on;
        st->have_ll = st->have_of = st->have_ml = st->have_huf = 0;
        st->rep[0] = 1; st->rep[1] = 4; st->rep[2] = 8;
        for (int last = 0; !last;) {
            if (p + 3 > n) goto bad;
            uint32_t h = (uint32_t)d[p] | (uint32_t)d[p + 1] << 8 | (uint32_t)d[p + 2] << 16;
            p += 3;
            last = h & 1;
            int type = (h >> 1) & 3;
            size_t sz = h >> 3;
            if (type == 3 || sz > ZS_BLOCK) goto bad;
            if (type == 0) {
                if (sz > n - p || out_reserve(&out, &cap, on + sz) < 0) goto bad;
                memcpy(out + on, d + p, sz);
                on += sz;
                p += sz;
            } else if (type == 1) {
                if (p >= n || out_reserve(&out, &cap, on + sz) < 0) goto bad;
                memset(out + on, d[p], sz);
                on += sz;
                p++;
            } else {
                if (sz > n - p || decode_block(st, d + p, sz, &out, &on, &cap, fstart) < 0) goto bad;
                p += sz;
            }
        }
        if (fsz && fcs != on - fstart) goto bad;
        if (cks) {
            if (p + 4 > n || ld32(d + p) != (uint32_t)xxh64(out ? out + fstart : (const uint8_t *)"", on - fstart)) goto bad;
            p += 4;
        }
        if (!frames) *checksum = cks;
        frames++;
    }
    if (!frames || !on) goto bad;
    {
        uint8_t *small = realloc(out, on);
        *out_n = on;
        free(st);
        return small ? small : out;
    }
bad:
    free(out);
    free(st);
    return NULL;
}

int uv_zstd_encode(const uint8_t *c, size_t n, int checksum, uint8_t **out, size_t *out_n) {
    size_t nb = n / ZS_BLOCK + 1;
    uint8_t *o = malloc(10 + nb * 3 + n + 4);
    if (!o) return -1;
    size_t p = 0;
    st32(o, 0xFD2FB528u);
    o[4] = (uint8_t)(0x80 | (checksum ? 4 : 0));       /* a 4-byte content size, a window of its own */
    o[5] = 0x38;                                       /* 128 KB */
    st32(o + 6, (uint32_t)n);
    p = 10;
    size_t i = 0;
    do {
        size_t k = n - i < ZS_BLOCK ? n - i : ZS_BLOCK;
        uint32_t h = (uint32_t)(k << 3) | (i + k >= n ? 1u : 0u);
        o[p] = (uint8_t)h; o[p + 1] = (uint8_t)(h >> 8); o[p + 2] = (uint8_t)(h >> 16);
        p += 3;
        if (k) memcpy(o + p, c + i, k);
        p += k;
        i += k;
    } while (i < n);
    if (checksum) { st32(o + p, (uint32_t)xxh64(c, n)); p += 4; }
    *out = o;
    *out_n = p;
    return 0;
}
