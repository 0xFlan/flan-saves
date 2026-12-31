/* Back Up Everything to a Computer: the .zip stream (see pc_backup.h). */
#include "pc_backup.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PCZ_BIG
#define PCZ_BIG 0xFFFFFFFFull   /* the host test sets it low to try the zip64 fields */
#endif
#define PCZ_CHUNK (256 * 1024)

static uint32_t pcz_table[256];
static pthread_once_t pcz_once = PTHREAD_ONCE_INIT;
static void pcz_table_init(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
        pcz_table[i] = c;
    }
}
static uint32_t pcz_crc(uint32_t crc, const uint8_t *p, size_t n) {
    crc = ~crc;
    while (n--) crc = pcz_table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
    return ~crc;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

/* the zip64 extra field a header needs: the local one has both sizes when the file is big; the central one has the
 * big sizes and a big offset */
static size_t local_extra(uint64_t size) { return size >= PCZ_BIG ? 20 : 0; }
static size_t central_extra(uint64_t size, uint64_t off) {
    size_t k = (size >= PCZ_BIG ? 16 : 0) + (off >= PCZ_BIG ? 8 : 0);
    return k ? 4 + k : 0;
}

/* the offsets every header lands at, and the central directory's start and size */
typedef struct { uint64_t cd_off, cd_size, end; int zip64_end; } pcz_layout;
static void layout(const pcz_entry *e, size_t n, uint64_t *offs, pcz_layout *L) {
    uint64_t at = 0;
    for (size_t i = 0; i < n; i++) {
        if (offs) offs[i] = at;
        at += 30 + strlen(e[i].name) + local_extra(e[i].size) + e[i].size;
    }
    uint64_t cd = 0, off = 0;
    for (size_t i = 0; i < n; i++) {
        cd += 46 + strlen(e[i].name) + central_extra(e[i].size, off);
        off += 30 + strlen(e[i].name) + local_extra(e[i].size) + e[i].size;
    }
    L->cd_off = at;
    L->cd_size = cd;
    L->zip64_end = n >= 0xFFFF || at >= PCZ_BIG || cd >= PCZ_BIG;
    L->end = at + cd + (L->zip64_end ? 56 + 20 : 0) + 22;
}

uint64_t pcz_total(const pcz_entry *e, size_t n) {
    pcz_layout L;
    layout(e, n, NULL, &L);
    return L.end;
}

/* one pass over a file's first size bytes: its CRC (pad: what's missing counted as zeros); -1 when it can't be read */
static int file_crc(const char *path, uint64_t size, uint8_t *buf, uint32_t *crc, int *odd) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    uint64_t done = 0;
    uint32_t c = 0;
    while (done < size) {
        size_t want = size - done < PCZ_CHUNK ? (size_t)(size - done) : PCZ_CHUNK;
        ssize_t r = read(fd, buf, want);
        if (r <= 0) break;
        c = pcz_crc(c, buf, (size_t)r);
        done += (uint64_t)r;
    }
    if (done < size) {
        *odd = 1;
        memset(buf, 0, PCZ_CHUNK);
        while (done < size) {
            size_t k = size - done < PCZ_CHUNK ? (size_t)(size - done) : PCZ_CHUNK;
            c = pcz_crc(c, buf, k);
            done += k;
        }
    } else {
        uint8_t extra;
        if (read(fd, &extra, 1) == 1) *odd = 1;      /* it grew: the first size bytes are sent */
    }
    close(fd);
    *crc = c;
    return 0;
}

int pcz_stream(const pcz_entry *e, size_t n, uint16_t dos_time, uint16_t dos_date, pcz_write_fn write_fn,
               pcz_step_fn step_fn, void *ctx, int *changed) {
    pthread_once(&pcz_once, pcz_table_init);
    if (changed) *changed = 0;
    uint64_t *offs = calloc(n ? n : 1, sizeof *offs);
    uint32_t *crcs = calloc(n ? n : 1, sizeof *crcs);
    uint8_t *buf = malloc(PCZ_CHUNK);
    int rc = 0;
    if (!offs || !crcs || !buf) { free(offs); free(crcs); free(buf); return -1; }
    pcz_layout L;
    layout(e, n, offs, &L);
    uint64_t sent = 0;
    for (size_t i = 0; i < n && rc == 0; i++) {
        if (step_fn && step_fn(ctx, i, sent)) { rc = -2; break; }
        size_t nl = strlen(e[i].name);
        int odd = 0;
        uint32_t crc = 0;
        if (e[i].path) {
            if (file_crc(e[i].path, e[i].size, buf, &crc, &odd) < 0) {
                /* unreadable now: zeros of the promised length */
                odd = 1;
                uint32_t c = 0;
                memset(buf, 0, PCZ_CHUNK);
                for (uint64_t d = 0; d < e[i].size;) { size_t k = e[i].size - d < PCZ_CHUNK ? (size_t)(e[i].size - d) : PCZ_CHUNK; c = pcz_crc(c, buf, k); d += k; }
                crc = c;
            }
        } else crc = pcz_crc(0, (const uint8_t *)e[i].text, (size_t)e[i].size);
        crcs[i] = crc;
        int big = e[i].size >= PCZ_BIG;
        uint8_t h[30 + 20];
        memset(h, 0, sizeof h);
        put32(h, 0x04034b50);
        put16(h + 4, big ? 45 : 20);   /* version needed */
        put16(h + 6, 0x0800);                 /* UTF-8 names */
        put16(h + 8, 0);                      /* stored */
        put16(h + 10, dos_time);
        put16(h + 12, dos_date);
        put32(h + 14, crc);
        put32(h + 18, big ? 0xFFFFFFFFu : (uint32_t)e[i].size);
        put32(h + 22, big ? 0xFFFFFFFFu : (uint32_t)e[i].size);
        put16(h + 26, (uint32_t)nl);
        put16(h + 28, (uint32_t)local_extra(e[i].size));
        if (write_fn(ctx, h, 30) || write_fn(ctx, e[i].name, nl)) { rc = -1; break; }
        if (big) {
            uint8_t x[20];
            put16(x, 0x0001); put16(x + 2, 16); put64(x + 4, e[i].size); put64(x + 12, e[i].size);
            if (write_fn(ctx, x, 20)) { rc = -1; break; }
        }
        sent += 30 + nl + local_extra(e[i].size);
        /* the data: exactly size bytes */
        if (!e[i].path) {
            if (write_fn(ctx, e[i].text, (size_t)e[i].size)) { rc = -1; break; }
            sent += e[i].size;
            continue;
        }
        int fd = open(e[i].path, O_RDONLY);
        uint64_t done = 0;
        uint32_t c2 = 0;
        while (done < e[i].size && rc == 0) {
            size_t want = e[i].size - done < PCZ_CHUNK ? (size_t)(e[i].size - done) : PCZ_CHUNK;
            ssize_t r = fd >= 0 ? read(fd, buf, want) : 0;
            if (r <= 0) { memset(buf, 0, want); r = (ssize_t)want; odd = 1; if (fd >= 0) { close(fd); fd = -1; } }
            c2 = pcz_crc(c2, buf, (size_t)r);
            if (write_fn(ctx, buf, (size_t)r)) rc = -1;
            done += (uint64_t)r;
            sent += (uint64_t)r;
            if (step_fn && done < e[i].size && (done & ((uint64_t)8 * PCZ_CHUNK - 1)) == 0 && step_fn(ctx, i, sent)) rc = -2;
        }
        if (fd >= 0) close(fd);
        if (c2 != crc) odd = 1;                /* it changed between the two reads */
        if (odd && changed) (*changed)++;
    }
    /* the central directory */
    for (size_t i = 0; i < n && rc == 0; i++) {
        size_t nl = strlen(e[i].name), xl = central_extra(e[i].size, offs[i]);
        int big = e[i].size >= PCZ_BIG, far = offs[i] >= PCZ_BIG;
        uint8_t h[46];
        memset(h, 0, sizeof h);
        put32(h, 0x02014b50);
        put16(h + 4, 45);
        put16(h + 6, (big || far) ? 45 : 20);
        put16(h + 8, 0x0800);
        put16(h + 10, 0);
        put16(h + 12, dos_time);
        put16(h + 14, dos_date);
        put32(h + 16, crcs[i]);
        put32(h + 20, big ? 0xFFFFFFFFu : (uint32_t)e[i].size);
        put32(h + 24, big ? 0xFFFFFFFFu : (uint32_t)e[i].size);
        put16(h + 28, (uint32_t)nl);
        put16(h + 30, (uint32_t)xl);
        put32(h + 42, far ? 0xFFFFFFFFu : (uint32_t)offs[i]);
        if (write_fn(ctx, h, 46) || write_fn(ctx, e[i].name, nl)) { rc = -1; break; }
        if (xl) {
            uint8_t x[28];
            size_t k = 4;
            if (big) { put64(x + k, e[i].size); k += 8; put64(x + k, e[i].size); k += 8; }
            if (far) { put64(x + k, offs[i]); k += 8; }
            put16(x, 0x0001);
            put16(x + 2, (uint32_t)(k - 4));
            if (write_fn(ctx, x, k)) { rc = -1; break; }
        }
    }
    if (rc == 0 && L.zip64_end) {
        uint8_t z[56 + 20];
        memset(z, 0, sizeof z);
        put32(z, 0x06064b50);
        put64(z + 4, 44);
        put16(z + 12, 45);
        put16(z + 14, 45);
        put64(z + 24, n);
        put64(z + 32, n);
        put64(z + 40, L.cd_size);
        put64(z + 48, L.cd_off);
        put32(z + 56, 0x07064b50);
        put64(z + 64, L.cd_off + L.cd_size);
        put32(z + 72, 1);
        if (write_fn(ctx, z, sizeof z)) rc = -1;
    }
    if (rc == 0) {
        uint8_t z[22];
        memset(z, 0, sizeof z);
        put32(z, 0x06054b50);
        put16(z + 8, L.zip64_end ? 0xFFFF : (uint32_t)n);
        put16(z + 10, L.zip64_end ? 0xFFFF : (uint32_t)n);
        put32(z + 12, L.zip64_end ? 0xFFFFFFFFu : (uint32_t)L.cd_size);
        put32(z + 16, L.zip64_end ? 0xFFFFFFFFu : (uint32_t)L.cd_off);
        if (write_fn(ctx, z, 22)) rc = -1;
    }
    if (rc == 0 && step_fn) step_fn(ctx, n, L.end);
    free(offs);
    free(crcs);
    free(buf);
    return rc;
}

/* ── Install Everything from a Computer: the .zip unpacked ─────────────────────────────────────────────────────── */
#include "miniz_tinfl.h"
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return get16(p) | get16(p + 2) << 16; }
static uint64_t get64(const uint8_t *p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }

static int pread_all(int fd, void *buf, size_t n, uint64_t off) {
    uint8_t *b = buf;
    while (n) {
        ssize_t r = pread(fd, b, n, (off_t)off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        b += r; n -= (size_t)r; off += (uint64_t)r;
    }
    return 0;
}
static int write_all(int fd, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n) {
        ssize_t w = write(fd, b, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        b += w; n -= (size_t)w;
    }
    return 0;
}
/* 4 capital letters, 5 digits and '_' (PPSA01547_..., CUSA00001_...) */
static int pcz_folder_name(const char *c, size_t len) {
    if (len < 11 || len > 200) return 0;
    for (int i = 0; i < 9; i++) if (i < 4 ? (c[i] < 'A' || c[i] > 'Z') : (c[i] < '0' || c[i] > '9')) return 0;
    return c[9] == '_';
}
static int pcz_part_ok(const char *c, size_t len) {
    if (!len || len > 200 || (len == 1 && c[0] == '.') || (len == 2 && c[0] == '.' && c[1] == '.')) return 0;
    for (size_t i = 0; i < len; i++) if ((unsigned char)c[i] < 0x20 || strchr(":*?\"<>|", c[i])) return 0;
    return 1;
}
/* the entry's name -> "<folder>/<rest>" to write, or "" to skip it; -1 = an unsafe name */
static int pcz_map_name(char *name, char *out, size_t cap) {
    out[0] = 0;
    if (!name[0]) return 0;
    for (char *c = name; *c; c++) if (*c == '\\') *c = '/';
    if (name[0] == '/') return -1;
    const char *part[64];
    size_t plen[64];
    int np = 0;
    for (const char *c = name; *c;) {
        const char *s = strchr(c, '/');
        size_t l = s ? (size_t)(s - c) : strlen(c);
        if (np == 64) return -1;
        part[np] = c; plen[np] = l; np++;
        c += l + (s ? 1 : 0);
        if (s && !*c) break;              /* "dir/": a folder entry */
    }
    for (int i = 0; i < np; i++) {
        if (plen[i] == 2 && part[i][0] == '.' && part[i][1] == '.') return -1;
        if (plen[i] >= 8 && !strncmp(part[i], "__MACOSX", 8)) return 0;
    }
    if (name[strlen(name) - 1] == '/') return 0;
    int k = -1;
    for (int i = 0; i < np - 1 && k < 0; i++) if (pcz_folder_name(part[i], plen[i])) k = i;
    if (k < 0) return 0;
    int rest = np - k - 1;
    int keep = (rest == 1 && plen[k + 1] == 8 && !strncmp(part[k + 1], "info.txt", 8)) ||
               (rest == 1 && plen[k + 1] > 6 && !strncmp(part[k + 1], "sdimg_", 6)) ||
               (rest == 2 && plen[k + 1] == 9 && !strncmp(part[k + 1], "encrypted", 9));
    if (!keep) return 0;
    size_t at = 0;
    for (int i = k; i < np; i++) {
        if (!pcz_part_ok(part[i], plen[i]) || at + plen[i] + 2 > cap) return -1;
        if (i > k) out[at++] = '/';
        memcpy(out + at, part[i], plen[i]);
        at += plen[i];
    }
    out[at] = 0;
    return 1;
}

typedef struct { char **names; int n, cap; } pcz_set;
static int pcz_set_add(pcz_set *s, const char *name, size_t len) {
    for (int i = 0; i < s->n; i++) if (strlen(s->names[i]) == len && !memcmp(s->names[i], name, len)) return 0;
    if (s->n == s->cap) {
        int nc = s->cap ? s->cap * 2 : 32;
        char **nn = realloc(s->names, (size_t)nc * sizeof *nn);
        if (!nn) return -1;
        s->names = nn; s->cap = nc;
    }
    char *c = malloc(len + 1);
    if (!c) return -1;
    memcpy(c, name, len); c[len] = 0;
    s->names[s->n++] = c;
    return 1;
}

#define PCZ_FAIL(...) do { snprintf(err, err_cap, __VA_ARGS__); rc = -1; goto done; } while (0)

int pcz_unpack(const char *zip_path, const char *dest, uint64_t max_out, pcz_progress_fn progress, void *ctx, int *folders,
               char *err, size_t err_cap) {
    pthread_once(&pcz_once, pcz_table_init);
    *folders = 0;
    err[0] = 0;
    int rc = 0, fd = open(zip_path, O_RDONLY), of = -1;
    uint8_t *tail = NULL, *cd = NULL, *in = NULL, *outb = NULL;
    tinfl_decompressor *inf = NULL;
    pcz_set imgs = {0};
    if (fd < 0) PCZ_FAIL("the file that came in can't be read (errno %d)", errno);
    struct stat zs;
    if (fstat(fd, &zs) < 0 || zs.st_size < 22) PCZ_FAIL("this isn't a .zip file");
    uint64_t zsize = (uint64_t)zs.st_size;
    size_t tl = zsize < 65557 + 20 ? (size_t)zsize : 65557 + 20;
    tail = malloc(tl);
    if (!tail || pread_all(fd, tail, tl, zsize - tl) < 0) PCZ_FAIL("the file that came in can't be read");
    long eo = -1;
    for (long i = (long)tl - 22; i >= 0 && eo < 0; i--) if (get32(tail + i) == 0x06054b50) eo = i;
    if (eo < 0) PCZ_FAIL("this isn't a .zip file, or it's cut short");
    uint64_t count = get16(tail + eo + 10), cd_size = get32(tail + eo + 12), cd_off = get32(tail + eo + 16);
    if (count == 0xFFFF || cd_size == 0xFFFFFFFFu || cd_off == 0xFFFFFFFFu) {
        /* zip64: the locator just before the record points at the zip64 end record */
        if (eo < 20 || get32(tail + eo - 20) != 0x07064b50) PCZ_FAIL("this .zip is damaged (no zip64 record)");
        uint64_t z64 = get64(tail + eo - 20 + 8);
        uint8_t r[56];
        if (z64 + 56 > zsize || pread_all(fd, r, 56, z64) < 0 || get32(r) != 0x06064b50) PCZ_FAIL("this .zip is damaged (zip64 record)");
        count = get64(r + 32); cd_size = get64(r + 40); cd_off = get64(r + 48);
    }
    if (!count || count > 200000 || cd_size > 64u * 1024 * 1024 || cd_off + cd_size > zsize) PCZ_FAIL("this .zip is empty or damaged");
    cd = malloc(cd_size ? cd_size : 1);
    if (!cd || pread_all(fd, cd, cd_size, cd_off) < 0) PCZ_FAIL("this .zip is damaged (its list of files)");
    /* first pass: how much there is to read, and to write */
    uint64_t total = 0, done_bytes = 0, out_total = 0;
    for (uint64_t i = 0, p = 0; i < count; i++) {
        if (p + 46 > cd_size || get32(cd + p) != 0x02014b50) PCZ_FAIL("this .zip is damaged (its list of files)");
        uint32_t nl = get16(cd + p + 28), xl = get16(cd + p + 30), cl = get16(cd + p + 32);
        uint64_t csz = get32(cd + p + 20), usz = get32(cd + p + 24);
        if (p + 46 + nl + xl + cl > cd_size) PCZ_FAIL("this .zip is damaged (its list of files)");
        const uint8_t *x = cd + p + 46 + nl, *xe = x + xl;
        while (x + 4 <= xe) {
            uint32_t id = get16(x), sz = get16(x + 2);
            if (x + 4 + sz > xe) break;
            if (id == 1) {
                const uint8_t *f = x + 4, *fe = f + sz;
                if (usz == 0xFFFFFFFFu && f + 8 <= fe) { usz = get64(f); f += 8; }
                if (csz == 0xFFFFFFFFu && f + 8 <= fe) { csz = get64(f); f += 8; }
            }
            x += 4 + sz;
        }
        char nm[1024], rel1[700];
        if (nl < sizeof nm) {
            memcpy(nm, cd + p + 46, nl);
            nm[nl] = 0;
            if (pcz_map_name(nm, rel1, sizeof rel1) > 0) {
                if (usz > max_out || out_total + usz > max_out) PCZ_FAIL("this backup unpacks to more than the room on the console");
                out_total += usz;
            }
        }
        total += csz;
        p += 46 + nl + xl + cl;
    }
    in = malloc(PCZ_CHUNK);
    outb = malloc(TINFL_LZ_DICT_SIZE);
    inf = tinfl_decompressor_alloc();
    if (!in || !outb || !inf) PCZ_FAIL("out of memory");
    mkdir(dest, 0777);
    for (uint64_t i = 0, p = 0; i < count; i++) {
        uint32_t flags = get16(cd + p + 8), method = get16(cd + p + 10), crc = get32(cd + p + 16);
        uint64_t csz = get32(cd + p + 20), usz = get32(cd + p + 24), lho = get32(cd + p + 42);
        uint32_t nl = get16(cd + p + 28), xl = get16(cd + p + 30), cl = get16(cd + p + 32);
        char name[1024], rel[700];
        if (nl >= sizeof name) PCZ_FAIL("a name in this .zip is too long");
        memcpy(name, cd + p + 46, nl);
        name[nl] = 0;
        /* zip64 extra: the sizes and offset that didn't fit, in this order */
        const uint8_t *x = cd + p + 46 + nl, *xe = x + xl;
        while (x + 4 <= xe) {
            uint32_t id = get16(x), sz = get16(x + 2);
            if (x + 4 + sz > xe) break;
            if (id == 1) {
                const uint8_t *f = x + 4, *fe = f + sz;
                if (usz == 0xFFFFFFFFu && f + 8 <= fe) { usz = get64(f); f += 8; }
                if (csz == 0xFFFFFFFFu && f + 8 <= fe) { csz = get64(f); f += 8; }
                if (lho == 0xFFFFFFFFu && f + 8 <= fe) { lho = get64(f); f += 8; }
            }
            x += 4 + sz;
        }
        p += 46 + nl + xl + cl;
        int m = pcz_map_name(name, rel, sizeof rel);
        if (m < 0) PCZ_FAIL("this .zip has an unsafe name in it: %.120s", name);
        if (m == 0) { done_bytes += csz; continue; }
        if (flags & 1) PCZ_FAIL("this .zip has a password; make one without a password");
        if (method != 0 && method != 8) PCZ_FAIL("this .zip uses a kind of compression that can't be read (%u); make it again with the computer's own zip tool", method);
        uint8_t lh[30];
        if (lho + 30 > zsize || pread_all(fd, lh, 30, lho) < 0 || get32(lh) != 0x04034b50) PCZ_FAIL("this .zip is damaged (%.120s)", name);
        uint64_t data = lho + 30 + get16(lh + 26) + get16(lh + 28);
        if (data + csz > zsize || (method == 0 && csz != usz)) PCZ_FAIL("this .zip is damaged (%.120s)", name);
        char out[2048];
        if (snprintf(out, sizeof out, "%s/%s", dest, rel) >= (int)sizeof out) PCZ_FAIL("a name in this .zip is too long");
        for (char *c = out + strlen(dest) + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(out, 0777); *c = '/'; }
        of = open(out, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (of < 0) PCZ_FAIL("couldn't write %s (errno %d)", rel, errno);
        uint32_t c2 = 0;
        uint64_t wrote = 0, left = csz, at = data;
        if (method == 0) {
            while (left) {
                size_t k = left < PCZ_CHUNK ? (size_t)left : PCZ_CHUNK;
                if (pread_all(fd, in, k, at) < 0) PCZ_FAIL("this .zip is cut short (%s)", rel);
                c2 = pcz_crc(c2, in, k);
                if (write_all(of, in, k) < 0) PCZ_FAIL("couldn't write %s: the console's storage may be full (errno %d)", rel, errno);
                at += k; left -= k; wrote += k; done_bytes += k;
                if (progress && progress(ctx, done_bytes, total)) { rc = -2; goto done; }
            }
        } else {
            tinfl_init(inf);
            size_t have = 0, pos = 0, ofs = 0;
            for (;;) {
                if (pos == have && left) {
                    size_t k = left < PCZ_CHUNK ? (size_t)left : PCZ_CHUNK;
                    if (pread_all(fd, in, k, at) < 0) PCZ_FAIL("this .zip is cut short (%s)", rel);
                    at += k; left -= k; have = k; pos = 0; done_bytes += k;
                    if (progress && progress(ctx, done_bytes, total)) { rc = -2; goto done; }
                }
                size_t isz = have - pos, osz = TINFL_LZ_DICT_SIZE - ofs;
                tinfl_status st = tinfl_decompress(inf, in + pos, &isz, outb, outb + ofs, &osz, left ? TINFL_FLAG_HAS_MORE_INPUT : 0);
                pos += isz;
                if (osz) {
                    if (wrote + osz > usz) PCZ_FAIL("this .zip is damaged: %s is bigger than it says", rel);
                    c2 = pcz_crc(c2, outb + ofs, osz);
                    if (write_all(of, outb + ofs, osz) < 0) PCZ_FAIL("couldn't write %s: the console's storage may be full (errno %d)", rel, errno);
                    wrote += osz;
                    ofs = (ofs + osz) & (TINFL_LZ_DICT_SIZE - 1);
                }
                if (st == TINFL_STATUS_DONE) break;
                if (st < 0 || (st == TINFL_STATUS_NEEDS_MORE_INPUT && !left && pos == have)) PCZ_FAIL("this .zip is damaged (%s)", rel);
            }
        }
        if (close(of) < 0) { of = -1; PCZ_FAIL("couldn't write %s (errno %d)", rel, errno); }
        of = -1;
        if (wrote != usz || c2 != crc) PCZ_FAIL("this .zip is damaged: %s doesn't match its checksum", rel);
        const char *slash = strchr(rel, '/');
        const char *leaf = strrchr(rel, '/') + 1;
        if (!strncmp(leaf, "sdimg_", 6) && pcz_set_add(&imgs, rel, (size_t)(slash - rel)) < 0) PCZ_FAIL("out of memory");
    }
    if (!imgs.n) PCZ_FAIL("there are no saves in this .zip; pick a backup Flan Saves made");
    *folders = imgs.n;
done:
    if (of >= 0) close(of);
    if (fd >= 0) close(fd);
    for (int i = 0; i < imgs.n; i++) free(imgs.names[i]);
    free(imgs.names);
    free(tail); free(cd); free(in); free(outb);
    if (inf) tinfl_decompressor_free(inf);
    return rc;
}
