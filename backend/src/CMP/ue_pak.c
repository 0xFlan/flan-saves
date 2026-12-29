/* Unreal Engine .pak files: see ue_pak.h. */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ue_pak.h"

#define PAK_MAGIC 0x5A6F12E1u
#define PAK_INDEX_MAX (96u * 1024 * 1024)   /* an index (or directory index) bigger than this isn't read */

typedef struct { const uint8_t *b; size_t n, p; int bad; } rd;

static uint32_t u32(rd *r) {
    if (r->p + 4 > r->n) { r->bad = 1; return 0; }
    uint32_t v = (uint32_t)r->b[r->p] | (uint32_t)r->b[r->p + 1] << 8 | (uint32_t)r->b[r->p + 2] << 16 | (uint32_t)r->b[r->p + 3] << 24;
    r->p += 4;
    return v;
}
static uint64_t u64(rd *r) { uint64_t lo = u32(r); return lo | (uint64_t)u32(r) << 32; }
static uint8_t u8(rd *r) { if (r->p + 1 > r->n) { r->bad = 1; return 0; } return r->b[r->p++]; }
static void skip(rd *r, size_t k) { if (r->p + k > r->n) r->bad = 1; else r->p += k; }

/* an FString as UTF-8 into out (cap); ASCII kept, UTF-16 reduced to '?' for anything not ASCII */
static int fstr(rd *r, char *out, size_t cap) {
    int32_t len = (int32_t)u32(r);
    if (r->bad) return -1;
    size_t w = 0;
    if (len > 0) {
        if ((size_t)len > r->n - r->p || len > 4096) { r->bad = 1; return -1; }
        for (int32_t i = 0; i < len - 1 && w + 1 < cap; i++) out[w++] = (char)r->b[r->p + (size_t)i];
        r->p += (size_t)len;
    } else if (len < 0) {
        size_t units = (size_t)(-(int64_t)len);
        if (units > 4096 || units * 2 > r->n - r->p) { r->bad = 1; return -1; }
        for (size_t i = 0; i + 1 < units && w + 1 < cap; i++) {
            uint16_t u = (uint16_t)(r->b[r->p + 2 * i] | r->b[r->p + 2 * i + 1] << 8);
            out[w++] = u < 0x80 ? (char)u : '?';
        }
        r->p += units * 2;
    }
    out[w] = 0;
    return 0;
}

/* the mount point as the start of a path: "../../../" -> "", "../../../Game/Content/" -> "Game/Content/" */
static void mount_rel(const char *mount, char *out, size_t cap) {
    const char *m = mount;
    while (!strncmp(m, "../", 3)) m += 3;
    while (*m == '/') m++;
    size_t l = strlen(m);
    snprintf(out, cap, "%s%s", m, l && m[l - 1] != '/' ? "/" : "");
}

static int read_at(int fd, uint64_t off, size_t len, uint8_t *buf) {
    size_t got = 0;
    while (got < len) {
        ssize_t k = pread(fd, buf + got, len - got, (off_t)(off + got));
        if (k <= 0) return -1;
        got += (size_t)k;
    }
    return 0;
}

/* FPakEntry as serialized in the index (versions 1-9) and in front of a file's data */
static int parse_entry(rd *r, int version, ue_entry *e) {
    memset(e, 0, sizeof *e);
    e->version = version;
    e->offset = u64(r);
    e->size = u64(r);
    e->usize = u64(r);
    uint32_t cm = u32(r);           /* the legacy method (flags) or the method index */
    if (version <= 1) skip(r, 8);   /* a timestamp */
    skip(r, 20);                    /* SHA-1 */
    if (version >= 3) {
        if (cm) {
            uint32_t nb = u32(r);
            if (nb > 1000000) { r->bad = 1; return -1; }
            skip(r, (size_t)nb * 16);
        }
        uint8_t flags = u8(r);
        skip(r, 4);                 /* block size */
        e->encrypted = flags & 1;
    }
    e->compressed = cm != 0;
    return r->bad ? -1 : 0;
}

/* the encoded entries of pak versions 10+ (FPakFile::DecodePakEntry) */
static int decode_entry(const uint8_t *enc, size_t n, size_t at, int version, ue_entry *e) {
    rd r = {enc, n, at, 0};
    memset(e, 0, sizeof *e);
    e->version = version;
    uint32_t v = u32(&r);
    if ((v & 0x3f) == 0x3f) skip(&r, 4);
    uint32_t cm = (v >> 23) & 0x3f;
    e->offset = (v & (1u << 31)) ? u32(&r) : u64(&r);
    e->usize = (v & (1u << 30)) ? u32(&r) : u64(&r);
    e->size = e->usize;
    if (cm) e->size = (v & (1u << 29)) ? u32(&r) : u64(&r);
    e->encrypted = (v >> 22) & 1;
    e->compressed = cm != 0;
    return r.bad ? -1 : 0;
}

static int scan_one(const char *pak, int (*cb)(void *, const char *, const char *, const ue_entry *), void *ctx, int *skipped) {
    int fd = open(pak, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size < 256) { close(fd); return 0; }
    uint8_t foot[512];
    size_t fl = st.st_size < 512 ? (size_t)st.st_size : 512;
    if (read_at(fd, (uint64_t)st.st_size - fl, fl, foot) < 0) { close(fd); return 0; }
    /* the footer: ... [encrypted index flag] magic version index-offset index-size hash ... */
    long m = -1;
    for (long i = (long)fl - 44; i >= 0; i--) {
        uint32_t w = (uint32_t)foot[i] | (uint32_t)foot[i + 1] << 8 | (uint32_t)foot[i + 2] << 16 | (uint32_t)foot[i + 3] << 24;
        if (w == PAK_MAGIC) { m = i; break; }
    }
    if (m < 1) { close(fd); return 0; }
    rd fr = {foot, fl, (size_t)m + 4, 0};
    int version = (int)u32(&fr);
    uint64_t ioff = u64(&fr), isz = u64(&fr);
    int enc_index = version >= 4 ? foot[m - 1] : 0;
    if (fr.bad || version < 1 || version > 12 || isz == 0 || isz > PAK_INDEX_MAX || ioff + isz > (uint64_t)st.st_size) { close(fd); return 0; }
    if (enc_index) { if (skipped) (*skipped)++; close(fd); return 0; }
    uint8_t *idx = malloc((size_t)isz);
    if (!idx || read_at(fd, ioff, (size_t)isz, idx) < 0) { free(idx); close(fd); return 0; }
    rd r = {idx, (size_t)isz, 0, 0};
    char mount[512], mrel[512], dir[1024], file[512], path[1600];
    fstr(&r, mount, sizeof mount);
    mount_rel(mount, mrel, sizeof mrel);
    int32_t nentries = (int32_t)u32(&r);
    int stop = 0;
    if (version < 10) {
        for (int32_t i = 0; i < nentries && !r.bad && !stop; i++) {
            ue_entry e;
            if (fstr(&r, file, sizeof file) < 0 || parse_entry(&r, version, &e) < 0) break;
            snprintf(path, sizeof path, "%s%s", mrel, file[0] == '/' ? file + 1 : file);
            stop = cb(ctx, pak, path, &e);
        }
    } else {
        skip(&r, 8);                                 /* the path hash seed */
        if (u32(&r)) skip(&r, 8 + 8 + 20);           /* the path hash index */
        uint64_t fdoff = 0, fdsz = 0;
        int has_fd = (int)u32(&r);
        if (has_fd) { fdoff = u64(&r); fdsz = u64(&r); skip(&r, 20); }
        uint32_t nenc = u32(&r);
        const uint8_t *enc = r.bad || nenc > r.n - r.p ? NULL : idx + r.p;
        skip(&r, nenc);
        /* the entries that couldn't be encoded */
        int32_t nfiles = (int32_t)u32(&r);
        ue_entry *plain = NULL;
        if (!r.bad && nfiles > 0 && nfiles < 10000000) {
            plain = calloc((size_t)nfiles, sizeof *plain);
            for (int32_t i = 0; plain && i < nfiles && !r.bad; i++) parse_entry(&r, version, &plain[i]);
        }
        if (has_fd && enc && fdsz && fdsz <= PAK_INDEX_MAX && fdoff + fdsz <= (uint64_t)st.st_size) {
            uint8_t *fdb = malloc((size_t)fdsz);
            if (fdb && read_at(fd, fdoff, (size_t)fdsz, fdb) == 0) {
                rd d = {fdb, (size_t)fdsz, 0, 0};
                int32_t ndirs = (int32_t)u32(&d);
                for (int32_t i = 0; i < ndirs && !d.bad && !stop; i++) {
                    if (fstr(&d, dir, sizeof dir) < 0) break;
                    int32_t nf = (int32_t)u32(&d);
                    for (int32_t k = 0; k < nf && !d.bad && !stop; k++) {
                        if (fstr(&d, file, sizeof file) < 0) break;
                        int32_t ei = (int32_t)u32(&d);
                        ue_entry e;
                        int ok;
                        if (ei >= 0) ok = decode_entry(enc, nenc, (size_t)ei, version, &e) == 0;
                        else ok = plain && -(int64_t)ei - 1 < nfiles && (e = plain[-(int64_t)ei - 1], 1);
                        if (!ok) continue;
                        const char *dn = dir[0] == '/' ? dir + 1 : dir;
                        snprintf(path, sizeof path, "%s%s%s", mrel, dn, file);
                        stop = cb(ctx, pak, path, &e);
                    }
                }
            }
            free(fdb);
        }
        free(plain);
    }
    free(idx);
    close(fd);
    return stop;
}

/* ---------------------------------------------------------------- IoStore (.utoc) */
/* An IoStore table of contents (UE 4.26+, most UE5 games): FIoStoreTocHeader (144 bytes), then chunk ids, offsets,
 * perfect-hash seeds, compression blocks, method names, signatures, and the directory index (when the container is
 * indexed and not encrypted): mount point, directories {name, first child, next sibling, first file}, files {name,
 * next file, toc entry}, and the names' string table. */
#define UTOC_HEADER 144
#define UTOC_NONE 0xFFFFFFFFu

typedef struct {
    const uint8_t *dirs, *files;
    uint32_t ndirs, nfiles;
    char **str;
    uint32_t nstr;
    size_t visits;
} utoc_dir;

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static const char *utoc_name(const utoc_dir *d, uint32_t i) { return i < d->nstr ? d->str[i] : NULL; }

static int utoc_walk(utoc_dir *d, uint32_t dir, char *path, size_t plen, size_t cap, int depth, const char *toc,
                     int (*cb)(void *, const char *, const char *, const ue_entry *), void *ctx) {
    if (depth > 48 || dir >= d->ndirs) return 0;
    const uint8_t *de = d->dirs + (size_t)dir * 16;
    for (uint32_t f = le32(de + 12); f != UTOC_NONE && f < d->nfiles; f = le32(d->files + (size_t)f * 12 + 4)) {
        if (++d->visits > (size_t)d->nfiles + d->ndirs) return 1;            /* a loop: stop */
        const char *nm = utoc_name(d, le32(d->files + (size_t)f * 12));
        if (!nm || plen + strlen(nm) + 1 > cap) continue;
        memcpy(path + plen, nm, strlen(nm) + 1);
        if (cb(ctx, toc, path, NULL)) return 1;
    }
    for (uint32_t c = le32(de + 4); c != UTOC_NONE && c < d->ndirs; c = le32(d->dirs + (size_t)c * 16 + 8)) {
        if (++d->visits > (size_t)d->nfiles + d->ndirs) return 1;
        const char *nm = utoc_name(d, le32(d->dirs + (size_t)c * 16));
        size_t nl = nm ? strlen(nm) : 0;
        if (!nm || plen + nl + 2 > cap) continue;
        memcpy(path + plen, nm, nl);
        path[plen + nl] = '/';
        path[plen + nl + 1] = 0;
        if (utoc_walk(d, c, path, plen + nl + 1, cap, depth + 1, toc, cb, ctx)) return 1;
        path[plen] = 0;
    }
    return 0;
}

static int scan_utoc(const char *toc, int (*cb)(void *, const char *, const char *, const ue_entry *), void *ctx, int *skipped) {
    int fd = open(toc, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    uint8_t h[UTOC_HEADER];
    if (fstat(fd, &st) < 0 || st.st_size < UTOC_HEADER || read_at(fd, 0, UTOC_HEADER, h) < 0 || memcmp(h, "-==--==--==--==-", 16)) { close(fd); return 0; }
    int version = h[16];
    uint32_t hsize = le32(h + 20), entries = le32(h + 24), blocks = le32(h + 28), bsize = le32(h + 32);
    uint32_t nmeth = le32(h + 36), lmeth = le32(h + 40), dsize = le32(h + 48), seeds = le32(h + 84), nophash = le32(h + 96);
    uint8_t flags = h[80];
    /* no directory index: before version 2 (DirectoryIndex), not indexed (flag 8), or empty (the global container) */
    if (version < 2 || version > 32 || !(flags & 8) || !dsize || hsize < UTOC_HEADER || bsize != 12 || lmeth > 1024 || nmeth > 64) { close(fd); return 0; }
    if (flags & 2) { if (skipped) (*skipped)++; close(fd); return 0; }  /* encrypted: so is its directory index */
    uint64_t off = hsize + (uint64_t)entries * (12 + 10);
    if (version >= 5) off += ((uint64_t)seeds + nophash) * 4;          /* PerfectHashWithOverflow */
    else if (version >= 4) off += (uint64_t)seeds * 4;                 /* PerfectHash */
    off += (uint64_t)blocks * bsize + (uint64_t)nmeth * lmeth;
    if (flags & 4) {                                                    /* signed: hash size, two hashes, block hashes */
        uint8_t hs[4];
        if (off + 4 > (uint64_t)st.st_size || read_at(fd, off, 4, hs) < 0) { close(fd); return 0; }
        uint32_t hl = le32(hs);
        if (hl > 4096) { close(fd); return 0; }
        off += 4 + 2ull * hl + (uint64_t)blocks * 20;
    }
    if (dsize > PAK_INDEX_MAX || off + dsize > (uint64_t)st.st_size) { close(fd); return 0; }
    uint8_t *buf = malloc(dsize);
    if (!buf || read_at(fd, off, dsize, buf) < 0) { free(buf); close(fd); return 0; }
    close(fd);
    rd r = {buf, dsize, 0, 0};
    char mount[512], mrel[512];
    utoc_dir d = {0};
    int stop = 0;
    if (fstr(&r, mount, sizeof mount) == 0) {
        mount_rel(mount, mrel, sizeof mrel);
        d.ndirs = u32(&r);
        if (!r.bad && (uint64_t)d.ndirs * 16 <= r.n - r.p) { d.dirs = buf + r.p; r.p += (size_t)d.ndirs * 16; } else r.bad = 1;
        d.nfiles = u32(&r);
        if (!r.bad && (uint64_t)d.nfiles * 12 <= r.n - r.p) { d.files = buf + r.p; r.p += (size_t)d.nfiles * 12; } else r.bad = 1;
        d.nstr = u32(&r);
        if (!r.bad && d.nstr <= (r.n - r.p) / 4 && d.ndirs) {
            d.str = calloc((size_t)d.nstr + 1, sizeof *d.str);
            char name[512];
            for (uint32_t i = 0; d.str && i < d.nstr && !r.bad; i++) {
                if (fstr(&r, name, sizeof name) < 0) break;
                d.str[i] = strdup(name);
            }
            if (d.str && !r.bad) {
                char path[1600];
                snprintf(path, sizeof path, "%s", mrel);
                stop = utoc_walk(&d, 0, path, strlen(path), sizeof path, 0, toc, cb, ctx);
                if (d.visits > (size_t)d.nfiles + d.ndirs) stop = 0;          /* a broken index stops only itself */
            }
            for (uint32_t i = 0; d.str && i < d.nstr; i++) free(d.str[i]);
            free(d.str);
        }
    }
    free(buf);
    return stop;
}

static int is_pak(const char *n) {
    size_t l = strlen(n);
    return l > 4 && (!strcmp(n + l - 4, ".pak") || !strcmp(n + l - 4, ".PAK"));
}
static int is_utoc(const char *n) {
    size_t l = strlen(n);
    return l > 5 && (!strcmp(n + l - 5, ".utoc") || !strcmp(n + l - 5, ".UTOC"));
}

int ue_pak_scan(const char *dir, int (*cb)(void *ctx, const char *pak, const char *path, const ue_entry *e), void *ctx,
                int *skipped, char *err, size_t err_sz) {
    if (skipped) *skipped = 0;
    DIR *d = opendir(dir);
    if (!d) { snprintf(err, err_sz, "can't read %s", dir); return -1; }
    struct dirent *de;
    char path[1024];
    while ((de = readdir(d)) != NULL) {
        int pak = is_pak(de->d_name), toc = !pak && is_utoc(de->d_name);
        if (!pak && !toc) continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (pak ? scan_one(path, cb, ctx, skipped) : scan_utoc(path, cb, ctx, skipped)) break;
    }
    closedir(d);
    return 0;
}

int ue_pak_read(const char *pak, const ue_entry *e, size_t max, uint8_t **out, size_t *len) {
    *out = NULL;
    *len = 0;
    if (e->compressed || e->encrypted) return -1;
    int fd = open(pak, O_RDONLY);
    if (fd < 0) return -1;
    /* the record header in front of the data */
    uint8_t hdr[128];
    if (read_at(fd, e->offset, sizeof hdr, hdr) < 0) { close(fd); return -1; }
    rd r = {hdr, sizeof hdr, 0, 0};
    ue_entry h;
    if (parse_entry(&r, e->version, &h) < 0 || h.usize != e->usize) { close(fd); return -1; }
    size_t n = (size_t)(e->usize < max ? e->usize : max);
    uint8_t *b = malloc(n + 1);
    if (!b || read_at(fd, e->offset + r.p, n, b) < 0) { free(b); close(fd); return -1; }
    close(fd);
    b[n] = 0;
    *out = b;
    *len = n;
    return 0;
}
