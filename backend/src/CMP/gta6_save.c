/* In-place GTA VI save editor: file discovery, ASAV decode/rebuild, snapshots,
 * JSON request parsing, and inspect/apply/restore entry points.
 * Uses SaveGarage 1.63.1 format knowledge (GPL-3.0; see NOTICE). */
#include <pthread.h>
#include "gta6_save.h"
#include "gta6_internal.h"
#include "gta6_world_extra.h"
#include "gta6_money.h"
#include "gta6_wardrobe.h"
#include "gta6_garage.h"
#include "gta6_completion.h"
#include "gta6_raw.h"
#include "second_layer.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_FILE_BYTES (64 * 1024 * 1024)
#define MAX_MANUAL_ASAV (8 * 1024 * 1024)
#define MAX_AUTOSAVE_ASAV (2 * 1024 * 1024)
#define MAX_AUTOSAVE_JSAV 2080000

/* money.repad's length: the last section's end, the 4 tail bytes after it, then jsav_padding (2..17 zero bytes up to
 * a 16-byte boundary). The file itself when it can't be read that way (or is already that short). */
static size_t jsav_trimmed_len(const uint8_t *b, size_t len) {
    if (len < 16) return len;
    uint32_t a, c, off, sz;
    memcpy(&a, b + 8, 4);
    memcpy(&c, b + 12, 4);
    size_t n = (size_t)a + c;
    if (!n || 16 + 20 * n > len) return len;
    memcpy(&off, b + 16 + 20 * (n - 1) + 12, 4);
    memcpy(&sz, b + 16 + 20 * (n - 1) + 16, 4);
    size_t end = (size_t)off + sz;
    if (end > len) return len;
    end += len - end < 4 ? len - end : 4;
    size_t trimmed = end + 2 + ((size_t)(-(long long)(end + 2)) & 15);
    if (trimmed >= len) return len;
    for (size_t i = end; i < len; i++) if (b[i]) return len;
    return trimmed;
}
#define MAX_STORY_FILES 64
#define MAX_SNAPSHOTS 200

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static int valid_story_name(const char *name) {
    if (!strcmp(name, "memory.dat")) return 1;
    if (!name || strlen(name) != 8 || strncmp(name, "SARC", 4) != 0) return 0;
    for (int i = 4; i < 8; i++) if (name[i] < '0' || name[i] > '9') return 0;
    return 1;
}

int gta6_title_supported(const char *title_id) {
    if (!title_id) return 0;
    return !strcmp(title_id, "PPSA01547") || !strcmp(title_id, "PPSA29660") || !strcmp(title_id, "PPSA38500");
}

static int read_file_all(const char *path, uint8_t **out, size_t *out_len, size_t max, char *err, size_t err_sz) {
    *out = NULL;
    *out_len = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { snprintf(err, err_sz, "Cannot open %s (errno %d)", path, errno); return -1; }
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > max) {
        close(fd);
        return fail(err, err_sz, "File is not a regular file or is too large");
    }
    size_t size = (size_t)st.st_size;
    uint8_t *buf = malloc(size ? size : 1);
    if (!buf) { close(fd); return fail(err, err_sz, "out of memory"); }
    size_t got = 0;
    while (got < size) {
        ssize_t r = read(fd, buf + got, size - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { free(buf); close(fd); return fail(err, err_sz, "Incomplete file read"); }
        got += (size_t)r;
    }
    close(fd);
    *out = buf;
    *out_len = size;
    return 0;
}

static int write_file_all(const char *path, const uint8_t *data, size_t len, char *err, size_t err_sz) {
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0777);
    if (fd < 0) { snprintf(err, err_sz, "Cannot create %s (errno %d)", path, errno); return -1; }
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { close(fd); return fail(err, err_sz, "Write failed"); }
        off += (size_t)w;
    }
    if (fsync(fd) < 0) { /* some filesystems do not support fsync on the mount; keep going */ }
    if (close(fd) < 0) return fail(err, err_sz, "Close failed");
    return 0;
}

static int mkdir_ignore(const char *path) {
    if (mkdir(path, 0777) == 0) return 0;
    return errno == EEXIST ? 0 : -1;
}

static int write_atomic(const char *root, const char *name, const uint8_t *data, size_t len,
                        char *err, size_t err_sz) {
    char tmp[1024], final[1024];
    if (snprintf(tmp, sizeof(tmp), "%s/.%s.gta6tmp", root, name) >= (int)sizeof(tmp) ||
        snprintf(final, sizeof(final), "%s/%s", root, name) >= (int)sizeof(final))
        return fail(err, err_sz, "path is too long");
    if (write_file_all(tmp, data, len, err, err_sz) < 0) { unlink(tmp); return -1; }
    chmod(tmp, 0777);
    if (rename(tmp, final) < 0) {
        unlink(tmp);
        if (write_file_all(final, data, len, err, err_sz) < 0) return -1;
    }
    /* Read back */
    uint8_t *back = NULL;
    size_t back_len = 0;
    if (read_file_all(final, &back, &back_len, MAX_FILE_BYTES, err, err_sz) < 0) return -1;
    int same = (back_len == len && (len == 0 || memcmp(back, data, len) == 0));
    free(back);
    if (!same) return fail(err, err_sz, "verify_failed: written file read-back differs");
    sync();
    return 0;
}

/* ---- file discovery ---- */

typedef struct {
    char name[64];
    uint64_t file_size;
    int asav, header_ok, story;
    uint32_t version, kind, mode, flags, slot_no, stored_size;
    uint64_t saved_at;
    float completion;
    char slot[48];
    char title[160];
} g6_file_t;

static void fill_header(const uint8_t *h, uint64_t file_size, g6_file_t *f) {
    memset(f->slot, 0, sizeof(f->slot));
    memset(f->title, 0, sizeof(f->title));
    f->version = rd32(h + 4);
    f->kind = rd32(h + 8);
    f->mode = rd32(h + 12);
    f->flags = rd32(h + 16);
    f->saved_at = rd64(h + 0x20);
    size_t ti = 0;
    for (int i = 0; i < 128 && ti + 1 < sizeof(f->title); i++) {
        uint16_t cu = (uint16_t)(h[0x28 + i * 2] | (h[0x28 + i * 2 + 1] << 8));
        if (!cu) break;
        f->title[ti++] = (cu >= 0x20 && cu < 0x7f) ? (char)cu : '?';
    }
    f->title[ti] = 0;
    size_t si = 0;
    for (int i = 0; i < 40 && h[0x128 + i] && si + 1 < sizeof(f->slot); i++) {
        uint8_t c = h[0x128 + i];
        f->slot[si++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    f->slot[si] = 0;
    uint32_t cb = rd32(h + 0x158);
    memcpy(&f->completion, &cb, sizeof(float));
    f->slot_no = rd32(h + 0x15c);
    f->stored_size = rd32(h + 0x168);
    f->header_ok = second_layer_header_ok(h, (size_t)file_size);
    f->story = f->header_ok && f->version == 1 && f->kind == 1 && f->mode == 3 && f->flags == 0x180 &&
               valid_story_name(f->name);
}

static int file_cmp(const void *a, const void *b) {
    return strcmp(((const g6_file_t *)a)->name, ((const g6_file_t *)b)->name);
}

static int scan_files(const char *root, g6_file_t *files, int max, int *count, char *err, size_t err_sz) {
    *count = 0;
    DIR *d = opendir(root);
    if (!d) { snprintf(err, err_sz, "Cannot open mounted save folder (errno %d)", errno); return -1; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *count < max) {
        const char *name = de->d_name;
        if (!valid_story_name(name)) continue;
        char path[1024];
        if (snprintf(path, sizeof(path), "%s/%s", root, name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) continue;
        g6_file_t f;
        memset(&f, 0, sizeof(f));
        snprintf(f.name, sizeof(f.name), "%s", name);
        f.file_size = (uint64_t)st.st_size;
        uint8_t h[0x170];
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        ssize_t got = pread(fd, h, sizeof(h), 0);
        close(fd);
        if (got == (ssize_t)sizeof(h) && memcmp(h, "ASAV", 4) == 0) {
            f.asav = 1;
            fill_header(h, f.file_size, &f);
        }
        files[(*count)++] = f;
    }
    closedir(d);
    qsort(files, (size_t)*count, sizeof(files[0]), file_cmp);
    return 0;
}

static int choose_file(const g6_file_t *files, int count, const char *requested,
                       const g6_file_t **out, char *err, size_t err_sz) {
    *out = NULL;
    if (requested && requested[0]) {
        for (int i = 0; i < count; i++)
            if (!strcmp(files[i].name, requested)) { *out = &files[i]; return 0; }
        return fail(err, err_sz, "Requested save file was not found in the mounted save");
    }
    int best = -1;
    for (int i = 0; i < count; i++) {
        if (!files[i].story) continue;
        if (best < 0 || files[i].saved_at > files[best].saved_at ||
            (files[i].saved_at == files[best].saved_at && strcmp(files[i].name, files[best].name) < 0))
            best = i;
    }
    if (best < 0) return fail(err, err_sz, "No GTA VI story save found in the mounted save");
    *out = &files[best];
    return 0;
}

static int decode_file(const char *root, const char *name, gjsav_t *j,
                       uint8_t **orig_out, size_t *orig_len_out,
                       uint8_t **plain_out, size_t *plain_len_out,
                       char *err, size_t err_sz) {
    char path[1024];
    if (snprintf(path, sizeof(path), "%s/%s", root, name) >= (int)sizeof(path))
        return fail(err, err_sz, "path is too long");
    uint8_t *orig = NULL;
    size_t orig_len = 0;
    if (read_file_all(path, &orig, &orig_len, MAX_FILE_BYTES, err, err_sz) < 0) return -1;
    if (orig_len < 0x170 || memcmp(orig, "ASAV", 4) != 0) { free(orig); return fail(err, err_sz, "file is not an ASAV container"); }
    uint8_t *plain = NULL;
    size_t plain_len = 0;
    uint32_t flags = 0, stored = 0;
    /* One opened save is read by a dozen requests in a row; decrypt and inflate it once (keyed by path, size, hash). */
    static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;
    static char cache_path[1024];
    static size_t cache_len;
    static uint64_t cache_hash;
    static uint8_t *cache_plain;
    static size_t cache_plain_len;
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < orig_len; i++) h = (h ^ orig[i]) * 1099511628211ULL;
    pthread_mutex_lock(&cache_lock);
    if (cache_plain && cache_len == orig_len && cache_hash == h && !strcmp(cache_path, path)) {
        plain = malloc(cache_plain_len ? cache_plain_len : 1);
        if (plain) { memcpy(plain, cache_plain, cache_plain_len); plain_len = cache_plain_len; }
    }
    pthread_mutex_unlock(&cache_lock);
    if (!plain) {
        if (second_layer_decode_buffer(orig, orig_len, &plain, &plain_len, &flags, &stored, err, err_sz) < 0) {
            free(orig);
            return -1;
        }
        uint8_t *copy = malloc(plain_len ? plain_len : 1);
        pthread_mutex_lock(&cache_lock);
        free(cache_plain);
        cache_plain = copy;
        if (copy) {
            memcpy(copy, plain, plain_len);
            cache_plain_len = plain_len;
            cache_len = orig_len;
            cache_hash = h;
            snprintf(cache_path, sizeof(cache_path), "%s", path);
        }
        pthread_mutex_unlock(&cache_lock);
    }
    if (gjsav_load(plain, plain_len, j, err, err_sz) < 0) {
        free(orig); free(plain);
        return -1;
    }
    if (orig_out) *orig_out = orig; else free(orig);
    if (orig_len_out) *orig_len_out = orig_len;
    if (plain_out) *plain_out = plain; else free(plain);
    if (plain_len_out) *plain_len_out = plain_len;
    return 0;
}

/* ---- snapshots ---- */

static void sanitize_key(const char *in, char *out, size_t out_sz) {
    size_t w = 0;
    for (const char *p = in ? in : ""; *p && w + 1 < out_sz; p++) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')
            out[w++] = c;
        else
            out[w++] = '_';
    }
    if (!w && out_sz > 1) out[w++] = 's';
    out[w] = 0;
}

static int snapshot_create_internal(const char *root, const char *file, const char *snap_base,
                                    const char *snap_key, const char *label,
                                    char *id_out, size_t id_sz, char *err, size_t err_sz) {
    char key[96], basekey[1024], path[1024];
    sanitize_key(snap_key, key, sizeof(key));
    if (snprintf(basekey, sizeof(basekey), "%s/%s", snap_base, key) >= (int)sizeof(basekey))
        return fail(err, err_sz, "snapshot path is too long");
    if (mkdir_ignore(snap_base) < 0 || mkdir_ignore(basekey) < 0)
        return fail(err, err_sz, "cannot create the snapshot folder");
    if (snprintf(path, sizeof(path), "%s/%s", root, file) >= (int)sizeof(path))
        return fail(err, err_sz, "save path is too long");
    uint8_t *data = NULL;
    size_t len = 0;
    if (read_file_all(path, &data, &len, MAX_FILE_BYTES, err, err_sz) < 0) return -1;
    time_t now = time(NULL);
    char id[64] = {0}, dir[1200] = {0};
    int made = 0;
    for (int attempt = 0; attempt < 50; attempt++) {
        snprintf(id, sizeof(id), "%llu-%d", (unsigned long long)now, attempt);
        if (snprintf(dir, sizeof(dir), "%s/%s", basekey, id) >= (int)sizeof(dir)) break;
        if (mkdir(dir, 0777) == 0) { made = 1; break; }
        if (errno != EEXIST) break;
    }
    if (!made) { free(data); return fail(err, err_sz, "cannot create a unique snapshot folder"); }
    char fpath[1300], mpath[1300];
    if (snprintf(fpath, sizeof(fpath), "%s/%s", dir, file) >= (int)sizeof(fpath) ||
        snprintf(mpath, sizeof(mpath), "%s/meta.json", dir) >= (int)sizeof(mpath)) {
        free(data);
        return fail(err, err_sz, "snapshot path is too long");
    }
    if (write_file_all(fpath, data, len, err, err_sz) < 0) {
        unlink(fpath); rmdir(dir); free(data);
        return -1;
    }
    gj_buf meta;
    gj_buf_init(&meta);
    gj_buf_printf(&meta, "{\"id\":\"%s\",\"file\":\"%s\",\"bytes\":%zu,\"created\":%llu,\"label\":\"",
                  id, file, len, (unsigned long long)now);
    gj_buf_esc(&meta, label ? label : "");
    gj_buf_puts(&meta, "\"}");
    int mr = write_file_all(mpath, (const uint8_t *)(meta.data ? meta.data : ""), meta.len, err, err_sz);
    gj_buf_free(&meta);
    free(data);
    if (mr < 0) { unlink(fpath); rmdir(dir); return -1; }
    if (id_out && id_sz) snprintf(id_out, id_sz, "%s", id);
    return 0;
}

/* ---- JSON request helpers ---- */

static int jget_span(const uint8_t *t, size_t n, gj_span obj, const char *key, gj_span *val, int *present) {
    *present = 0;
    if (obj.s >= n || t[obj.s] != '{') return -1;
    int r = gj_member(t, n, obj.s, key, val);
    if (r < 0) return -1;
    if (r == 1) return 0;
    *present = 1;
    return 0;
}

static int jget_i64(const uint8_t *t, size_t n, gj_span obj, const char *key, long long *out, int required,
                    char *err, size_t err_sz) {
    gj_span v;
    int p = 0;
    if (jget_span(t, n, obj, key, &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (!p) return required ? fail(err, err_sz, "bad_request: a required number is missing") : 0;
    if (gj_i64(t, v, out) < 0) return fail(err, err_sz, "bad_request: a value is not an integer");
    return 0;
}

static int jget_str(const uint8_t *t, size_t n, gj_span obj, const char *key, char *out, size_t out_sz,
                    int required, char *err, size_t err_sz) {
    gj_span v;
    int p = 0;
    if (out && out_sz) out[0] = 0;
    if (jget_span(t, n, obj, key, &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (!p) return required ? fail(err, err_sz, "bad_request: a required string is missing") : 0;
    if (gj_tok_str(t, v, out, out_sz) < 0) return fail(err, err_sz, "bad_request: a value is not a string");
    return 0;
}

static int jget_bool(const uint8_t *t, size_t n, gj_span obj, const char *key, int *out, int defaultv,
                     char *err, size_t err_sz) {
    gj_span v;
    int p = 0;
    if (jget_span(t, n, obj, key, &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (!p) { *out = defaultv; return 0; }
    if (gj_tok_raw_eq(t, v, "true")) { *out = 1; return 0; }
    if (gj_tok_raw_eq(t, v, "false")) { *out = 0; return 0; }
    if (gj_tok_raw_eq(t, v, "1")) { *out = 1; return 0; }
    if (gj_tok_raw_eq(t, v, "0")) { *out = 0; return 0; }
    return fail(err, err_sz, "bad_request: a value is not a boolean");
}

static int parse_changes(const uint8_t *t, size_t n, gj_span arr, g6_change_t **out, size_t *count,
                         int allow_kind, char *err, size_t err_sz) {
    *out = NULL;
    *count = 0;
    if (arr.s >= n || t[arr.s] != '[') return fail(err, err_sz, "bad_request: change list is not an array");
    gj_span c;
    if (gj_data_span(t, n, arr.s, &c) < 0) return fail(err, err_sz, "bad_request: change list is malformed");
    size_t pos = c.s, cap = 0, cnt = 0;
    g6_change_t *list = NULL;
    gj_span tok;
    int r;
    while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
        if (t[tok.s] != '{') { free(list); return fail(err, err_sz, "bad_request: change is not an object"); }
        g6_change_t ch;
        memset(&ch, 0, sizeof(ch));
        long long inv = 0, idx = -1, oldv = 0, newv = 0;
        if (jget_i64(t, n, tok, "inv", &inv, 1, err, err_sz) < 0 ||
            jget_i64(t, n, tok, "idx", &idx, 1, err, err_sz) < 0 ||
            jget_i64(t, n, tok, "value", &oldv, 1, err, err_sz) < 0 ||
            jget_i64(t, n, tok, "newValue", &newv, 1, err, err_sz) < 0) {
            free(list);
            return -1;
        }
        ch.inv = inv;
        ch.idx = idx;
        ch.oldv = oldv;
        ch.newv = newv;
        if (allow_kind) {
            if (jget_str(t, n, tok, "kind", ch.kind, sizeof(ch.kind), 0, err, err_sz) < 0) { free(list); return -1; }
        }
        if (cnt == cap) {
            cap = cap ? cap * 2 : 8;
            g6_change_t *p = realloc(list, cap * sizeof(*p));
            if (!p) { free(list); return fail(err, err_sz, "out of memory"); }
            list = p;
        }
        list[cnt++] = ch;
    }
    if (r < 0) { free(list); return fail(err, err_sz, "bad_request: change list is malformed"); }
    *out = list;
    *count = cnt;
    return 0;
}

static int parse_stat_changes(const uint8_t *t, size_t n, gj_span arr, g6_stat_change_t **out, size_t *count,
                              char *err, size_t err_sz) {
    *out = NULL;
    *count = 0;
    if (arr.s >= n || t[arr.s] != '[') return fail(err, err_sz, "bad_request: stats edit is not an array");
    gj_span c;
    if (gj_data_span(t, n, arr.s, &c) < 0) return fail(err, err_sz, "bad_request: stats edit is malformed");
    size_t pos = c.s, cap = 0, cnt = 0;
    g6_stat_change_t *list = NULL;
    gj_span tok;
    int r;
    while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
        if (t[tok.s] != '{') { free(list); return fail(err, err_sz, "bad_request: stat change is not an object"); }
        g6_stat_change_t sc;
        memset(&sc, 0, sizeof(sc));
        if (jget_str(t, n, tok, "base", sc.base, sizeof(sc.base), 1, err, err_sz) < 0 ||
            jget_str(t, n, tok, "qualifier", sc.qual, sizeof(sc.qual), 0, err, err_sz) < 0 ||
            jget_str(t, n, tok, "owner", sc.owner, sizeof(sc.owner), 0, err, err_sz) < 0) {
            free(list);
            return -1;
        }
        if (!sc.qual[0]) snprintf(sc.qual, sizeof(sc.qual), "0");
        if (!sc.owner[0]) snprintf(sc.owner, sizeof(sc.owner), "story000");
        gj_span vv;
        int p = 0;
        if (jget_span(t, n, tok, "value", &vv, &p) < 0 || !p) {
            free(list);
            return fail(err, err_sz, "bad_request: stat value is missing");
        }
        if (vv.e - vv.s >= sizeof(sc.value)) { free(list); return fail(err, err_sz, "bad_request: stat value is too long"); }
        if (gj_tok_is_string(t, vv)) {
            if (gj_tok_str(t, vv, sc.value, sizeof(sc.value)) < 0) { free(list); return fail(err, err_sz, "bad_request: bad stat value"); }
        } else {
            memcpy(sc.value, t + vv.s, vv.e - vv.s);
            sc.value[vv.e - vv.s] = 0;
        }
        if (cnt == cap) {
            cap = cap ? cap * 2 : 8;
            g6_stat_change_t *q = realloc(list, cap * sizeof(*q));
            if (!q) { free(list); return fail(err, err_sz, "out of memory"); }
            list = q;
        }
        list[cnt++] = sc;
    }
    if (r < 0) { free(list); return fail(err, err_sz, "bad_request: stats edit is malformed"); }
    *out = list;
    *count = cnt;
    return 0;
}

static int parse_cheats_obj(const uint8_t *t, size_t n, gj_span obj, g6_edits_t *e, char *err, size_t err_sz) {
    if (t[obj.s] != '{') return fail(err, err_sz, "bad_request: cheats edit is not an object");
    e->has_cheats = 1;
    e->cheats_all = 0;
    e->story_flag = 0;
    if (jget_bool(t, n, obj, "all", &e->cheats_all, 0, err, err_sz) < 0) return -1;
    if (jget_bool(t, n, obj, "story_flag", &e->story_flag, 0, err, err_sz) < 0) return -1;
    gj_span ids;
    int p = 0;
    if (jget_span(t, n, obj, "ids", &ids, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        if (ids.s >= n || t[ids.s] != '[') return fail(err, err_sz, "bad_request: cheat ids is not an array");
        gj_span c;
        if (gj_data_span(t, n, ids.s, &c) < 0) return fail(err, err_sz, "bad_request: cheat ids is malformed");
        size_t pos = c.s, cap = 0, cnt = 0;
        uint32_t *list = NULL;
        gj_span tok;
        int r;
        while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
            char sid[32];
            uint32_t id = 0;
            if (gj_tok_str(t, tok, sid, sizeof(sid)) < 0 || g6_parse_u32_ref(sid, &id) < 0) {
                free(list);
                return fail(err, err_sz, "bad_request: cheat id must be 8 hex digits");
            }
            if (cnt == cap) {
                cap = cap ? cap * 2 : 8;
                uint32_t *q = realloc(list, cap * sizeof(*q));
                if (!q) { free(list); return fail(err, err_sz, "out of memory"); }
                list = q;
            }
            list[cnt++] = id;
        }
        if (r < 0) { free(list); return fail(err, err_sz, "bad_request: cheat ids is malformed"); }
        e->cheat_ids = list;
        e->n_cheat_ids = cnt;
    }
    if (!e->cheats_all && e->n_cheat_ids == 0 && !e->story_flag)
        return fail(err, err_sz, "bad_request: cheats edit needs all:true, a non-empty ids array, or story_flag:true");
    return 0;
}

/* World edit: {"time":{"hour":H,"minute":M,"second":S},"health":N,"armour":"full"}.
 * Only the three world.py features are supported; any other world key is refused
 * instead of silently ignored. */
static int parse_world_obj(const uint8_t *t, size_t n, gj_span obj, g6_edits_t *e, char *err, size_t err_sz) {
    if (obj.s >= n || t[obj.s] != '{') return fail(err, err_sz, "bad_request: world edit is not an object");
    int any = 0;
    gj_buf pk;                       /* the player keys, as their own object (savedit passes them to player.apply) */
    gj_buf_init(&pk);
    gj_buf_putc(&pk, '{');
    for (size_t i = 0;; i++) {
        gj_span key, val;
        int r = gj_member_n(t, n, obj.s, i, &key, &val);
        if (r < 0) return fail(err, err_sz, "bad_request: world edit is malformed");
        if (r == 1) break;
        char name[48];
        if (key.e - key.s >= sizeof(name)) {
            name[0] = 0;
        } else {
            memcpy(name, t + key.s, key.e - key.s);
            name[key.e - key.s] = 0;
        }
        if (!strcmp(name, "time")) {
            if (val.s >= n || t[val.s] != '{') return fail(err, err_sz, "bad_request: world.time is not an object");
            long long hh = 0, mm = 0, ss = 0;
            if (jget_i64(t, n, val, "hour", &hh, 1, err, err_sz) < 0) return -1;
            if (jget_i64(t, n, val, "minute", &mm, 1, err, err_sz) < 0) return -1;
            if (jget_i64(t, n, val, "second", &ss, 0, err, err_sz) < 0) return -1;
            if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59)
                return fail(err, err_sz, "bad_time: time must be hour 0-23, minute 0-59, second 0-59");
            /* days: 0 to 30 days later (world.py DAYS_MAX), a plain integer; missing is 0 */
            long long dd = 0;
            {
                gj_span dv;
                int dp = 0;
                if (jget_span(t, n, val, "days", &dv, &dp) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
                if (dp && (gj_i64(t, dv, &dd) < 0 || dd < 0 || dd > 30))
                    return fail(err, err_sz, "bad_time: days must be a whole number from 0 to 30");
            }
            e->world_has_time = 1;
            e->has_world = 1;
            e->world_hour = (int)hh;
            e->world_minute = (int)mm;
            e->world_second = (int)ss;
            e->world_days = (int)dd;
        } else if (!strcmp(name, "health")) {
            double hv = 0;
            int is_int = 0;
            long long iv = 0;
            if (g6_tok_num(t, val, &hv, &is_int, &iv) < 0 || gj_tok_is_string(t, val))
                return fail(err, err_sz, "bad_request: world.health is not a number");
            if (!(hv >= 1.0 && hv <= 250.0))
                return fail(err, err_sz, "out_of_range: health must be between 1 and 250");
            e->world_has_health = 1;
            e->has_world = 1;
            e->world_health = hv;
        } else if (!strcmp(name, "armour")) {
            if (!gj_tok_streq(t, val, "full"))
                return fail(err, err_sz, "bad_request: world.armour supports only \"full\"");
            e->world_has_armour = 1;
            e->has_world = 1;
        } else if (!strcmp(name, "lucia") || !strcmp(name, "jason") || !strcmp(name, "relationship") ||
                   !strcmp(name, "relationshipForce")) {
            if (gj_tok_raw_eq(t, val, "null")) continue;
            if (pk.len > 1) gj_buf_putc(&pk, ',');
            gj_buf_printf(&pk, "\"%s\":", name);
            gj_buf_put(&pk, t + val.s, val.e - val.s);
        } else if (!strcmp(name, "levels") || !strcmp(name, "growth")) {
            if (gj_tok_raw_eq(t, val, "null") || (val.e - val.s == 2 && t[val.s] == '{')) continue;   /* falsy: skipped */
            if (!e->wx && !(e->wx = calloc(1, sizeof *e->wx))) { gj_buf_free(&pk); return fail(err, err_sz, "out of memory"); }
            int r2 = !strcmp(name, "levels") ? g6_levels_parse(t, n, val, &e->wx->levels, err, err_sz)
                                             : g6_growth_parse(t, n, val, &e->wx->growth, err, err_sz);
            if (r2 < 0) { gj_buf_free(&pk); return -1; }
            if (!strcmp(name, "levels")) e->wx->has_levels = 1;
            else e->wx->has_growth = 1;
        } else if (!strcmp(name, "teleport")) {
            if (gj_tok_raw_eq(t, val, "null")) continue;                 /* savedit: 'is not None' */
            if (!e->wx && !(e->wx = calloc(1, sizeof *e->wx))) { gj_buf_free(&pk); return fail(err, err_sz, "out of memory"); }
            if (g6_teleport_parse(t, n, val, &e->wx->teleport, err, err_sz) < 0) { gj_buf_free(&pk); return -1; }
            e->wx->has_teleport = 1;
        } else if (!strcmp(name, "contacts")) {
            if (gj_tok_raw_eq(t, val, "null") || (val.e - val.s == 2 && t[val.s] == '{')) continue;
            if (!e->wx && !(e->wx = calloc(1, sizeof *e->wx))) { gj_buf_free(&pk); return fail(err, err_sz, "out of memory"); }
            if (g6_contacts_parse(t, n, val, &e->wx->contacts, err, err_sz) < 0) { gj_buf_free(&pk); return -1; }
            e->wx->has_contacts = 1;
        } else if (!strcmp(name, "radio") || !strcmp(name, "news")) {
            if (gj_tok_raw_eq(t, val, "null") || (val.e - val.s == 2 && t[val.s] == '{')) continue;   /* falsy: skipped */
            if (!e->wx && !(e->wx = calloc(1, sizeof *e->wx))) { gj_buf_free(&pk); return fail(err, err_sz, "out of memory"); }
            int r2 = !strcmp(name, "radio") ? g6_radio_parse(t, n, val, &e->wx->radio, err, err_sz)
                                            : g6_news_parse(t, n, val, &e->wx->news, err, err_sz);
            if (r2 < 0) { gj_buf_free(&pk); return -1; }
            if (!strcmp(name, "radio")) e->wx->has_radio = 1;
            else e->wx->has_news = 1;
        } else {
            char msg[160];
            snprintf(msg, sizeof(msg), "unsupported_world: world.%s is not supported yet", name[0] ? name : "(unknown)");
            gj_buf_free(&pk);
            return fail(err, err_sz, msg);
        }
        any = 1;
    }
    gj_buf_putc(&pk, '}');
    if (pk.len > 2) {
        if (!e->wx && !(e->wx = calloc(1, sizeof *e->wx))) { gj_buf_free(&pk); return fail(err, err_sz, "out of memory"); }
        gj_span ps = {0, pk.len};
        if (g6_player_parse((const uint8_t *)pk.data, pk.len, ps, &e->wx->player, err, err_sz) < 0) { gj_buf_free(&pk); return -1; }
        e->wx->has_player = 1;
    }
    gj_buf_free(&pk);
    if (!any) return fail(err, err_sz, "bad_request: world edit is empty");
    return 0;
}

static int parse_edits_obj(const uint8_t *t, size_t n, gj_span obj, g6_edits_t *e, char *err, size_t err_sz) {
    memset(e, 0, sizeof(*e));
    if (obj.s >= n || t[obj.s] != '{') return fail(err, err_sz, "bad_request: edits is not an object");
    int any = 0;
    gj_span v;
    int p = 0;
    if (jget_span(t, n, obj, "cheats", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) { any = 1; if (parse_cheats_obj(t, n, v, e, err, err_sz) < 0) return -1; }
    if (jget_span(t, n, obj, "ammo", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        any = 1;
        if (v.s >= n || t[v.s] != '{') return fail(err, err_sz, "bad_request: ammo edit is not an object");
        e->has_ammo = 1;
        if (jget_bool(t, n, v, "refill", &e->ammo_refill, 0, err, err_sz) < 0) return -1;
        gj_span items;
        int ip = 0;
        if (jget_span(t, n, v, "items", &items, &ip) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
        if (ip && parse_changes(t, n, items, &e->ammo, &e->n_ammo, 0, err, err_sz) < 0) return -1;
        if (!e->ammo_refill && e->n_ammo == 0) return fail(err, err_sz, "bad_request: ammo edit needs refill:true or items");
    }
    if (jget_span(t, n, obj, "consumables", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {          /* consumables.py: {"lucia": "all" | [ids] | {id: count}} */
        g6_cons2_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->cons2 = c;
        if (g6_consumables2_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "missingAmmo", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        /* "missingAmmo":{"lucia":"all" | ["<8 hex>",...], "jason":...} (ammo.py choices) */
        any = 1;
        if (v.s >= n) return fail(err, err_sz, "bad_request: malformed JSON");
        if (g6_missing_ammo_parse(t, n, v, e->missing_ammo, err, err_sz) < 0) return -1;
        e->has_missing_ammo = 1;
    }
    /* the Wardrobe: removeClothing (removeclothes.py), items / clothingAll (items.py's catalogue), outfits (outfits.py).
     * An empty object is skipped, as savedit skips a falsy part. */
    if (jget_span(t, n, obj, "removeItems", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {
        g6_wd_shop_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->wd_shop = c;
        if (g6_wd_shop_remove_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "nails", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {
        g6_nails_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->nails = c;
        if (g6_nails_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "removeClothing", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {
        g6_wd_remove_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->wd_remove = c;
        if (g6_wd_remove_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    {
        gj_span iv, cv;
        int ip = 0, cp = 0;
        if (jget_span(t, n, obj, "items", &iv, &ip) < 0 || jget_span(t, n, obj, "clothingAll", &cv, &cp) < 0)
            return fail(err, err_sz, "bad_request: malformed JSON");
        if (ip && iv.e - iv.s == 2 && t[iv.s] == '{') ip = 0;
        if (cp && cv.e - cv.s == 2 && t[cv.s] == '{') cp = 0;
        if (ip || cp) {
            g6_wd_items_t *c = calloc(1, sizeof *c);
            if (!c) return fail(err, err_sz, "out of memory");
            e->wd_items = c;
            if (ip && g6_wd_items_parse(t, n, iv, c, err, err_sz) < 0) return -1;
            if (cp && g6_wd_clothing_parse(t, n, cv, c, err, err_sz) < 0) return -1;
            any = 1;
        }
    }
    if (jget_span(t, n, obj, "raw", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '[')) {          /* the raw browser's edits (savebrowse.py) */
        g6_raw_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->raw = c;
        if (g6_raw_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "completion", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {          /* the Completion parts (savedit's completion step) */
        g6_completion_choice_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->completion = c;
        if (g6_completion_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "garage", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {          /* vehicles and properties (garage.py) */
        g6_garage_choice_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->garage = c;
        if (g6_garage_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "outfits", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p && !(v.e - v.s == 2 && t[v.s] == '{')) {
        g6_wd_outfits_t *c = calloc(1, sizeof *c);
        if (!c) return fail(err, err_sz, "out of memory");
        e->wd_outfits = c;
        if (g6_wd_outfits_parse(t, n, v, c, err, err_sz) < 0) return -1;
        any = 1;
    }
    if (jget_span(t, n, obj, "guns", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        /* "guns": guns.apply's choice (add guns, experimental, variants, mods, legendary, standout, copy, complete) */
        any = 1;
        if (v.s >= n) return fail(err, err_sz, "bad_request: malformed JSON");
        if (g6_guns_parse(t, n, v, &e->guns, err, err_sz) < 0) return -1;
        e->has_guns = 1;
    }
    if (jget_span(t, n, obj, "looks", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        /* "looks":{"experimental":true,"lucia":{"preset":"<id>","parts":[..],"ownSkin":bool},"jason":{..}} (charlooks.py) */
        any = 1;
        if (v.s >= n) return fail(err, err_sz, "bad_request: malformed JSON");
        if (g6_looks_parse(t, n, v, &e->looks, err, err_sz) < 0) return -1;
        e->has_looks = 1;
    }
    if (jget_span(t, n, obj, "money", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        /* money.patch's changes (Save Garage's shape): [{inv, idx, value, newValue, stacks?, repair?}], or {"items": [...]} */
        gj_span list = v;
        gj_span items_v;
        int items_p = 0;
        if (v.s < n && t[v.s] == '{') {
            if (jget_span(t, n, v, "items", &items_v, &items_p) < 0 || !items_p)
                return fail(err, err_sz, "bad_request: money edit needs items");
            list = items_v;
        }
        g6_money_choice_t *mc = calloc(1, sizeof *mc);
        if (!mc) return fail(err, err_sz, "out of memory");
        e->money2 = mc;
        if (g6_money_parse(t, n, list, mc, err, err_sz) < 0) return -1;
        if (mc->n) {                         /* savedit skips a falsy 'money' (an empty list) */
            any = 1;
            e->has_money = 1;
        } else {
            any = any || 0;
        }
    }
    if (jget_span(t, n, obj, "stats", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        any = 1;
        e->has_stats = 1;
        if (parse_stat_changes(t, n, v, &e->stats, &e->n_stats, err, err_sz) < 0) return -1;
        if (e->n_stats == 0) return fail(err, err_sz, "bad_request: stats edit has no changes");
    }
    if (jget_span(t, n, obj, "max_stats", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        any = 1;
        int ms = 0;
        if (jget_bool(t, n, obj, "max_stats", &ms, 0, err, err_sz) < 0) return -1;
        if (!ms) return fail(err, err_sz, "bad_request: max_stats must be true");
        e->has_max_stats = 1;
    }
    if (jget_span(t, n, obj, "map", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        /* "map":{"reveal":true} (every known region) or {"leave":"<region key>"} (fog.py choices) */
        any = 1;
        if (v.s >= n || t[v.s] != '{') return fail(err, err_sz, "bad_request: map edit is not an object");
        int reveal = 0;
        if (jget_bool(t, n, v, "reveal", &reveal, 0, err, err_sz) < 0) return -1;
        if (jget_str(t, n, v, "leave", e->map_leave, sizeof(e->map_leave), 0, err, err_sz) < 0) return -1;
        if (!reveal && !e->map_leave[0]) return fail(err, err_sz, "bad_request: map edit needs reveal or leave");
        e->has_map = 1;
    }
    if (jget_span(t, n, obj, "world", &v, &p) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (p) {
        any = 1;
        if (parse_world_obj(t, n, v, e, err, err_sz) < 0) return -1;
    }
    if (!any) return fail(err, err_sz, "bad_request: edits names no feature");
    return 0;
}

static void free_edits(g6_edits_t *e) {
    if (e->raw) { g6_raw_free((g6_raw_t *)e->raw); free(e->raw); }
    if (e->completion) { g6_completion_free((g6_completion_choice_t *)e->completion); free(e->completion); }
    if (e->garage) { g6_garage_free((g6_garage_choice_t *)e->garage); free(e->garage); }
    if (e->wd_shop) { g6_wd_shop_free((g6_wd_shop_t *)e->wd_shop); free(e->wd_shop); }
    free(e->nails);
    free(e->cons2);
    if (e->wd_remove) { g6_wd_remove_free((g6_wd_remove_t *)e->wd_remove); free(e->wd_remove); }
    if (e->wd_items) { g6_wd_items_free((g6_wd_items_t *)e->wd_items); free(e->wd_items); }
    if (e->wd_outfits) { g6_wd_outfits_free((g6_wd_outfits_t *)e->wd_outfits); free(e->wd_outfits); }
    if (e->money2) { g6_money_free((g6_money_choice_t *)e->money2); free(e->money2); }
    g6_looks_free(&e->looks);
    free(e->wx);
    if (e->guns) g6_guns_free(e->guns);
    free(e->cheat_ids); free(e->ammo); free(e->cons); free(e->money); free(e->stats);
    memset(e, 0, sizeof(*e));
}

/* ---- status / inspect ---- */

int gta6_status_json(const char *title_id, const char *save_name, int mounted,
                     char **out_json, char *err, size_t err_sz) {
    (void)err; (void)err_sz;
    int supported = mounted && gta6_title_supported(title_id);
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_printf(&b, "{\"mounted\":%s,\"title_id\":\"", mounted ? "true" : "false");
    gj_buf_esc(&b, title_id ? title_id : "");
    gj_buf_puts(&b, "\",\"save_name\":\"");
    gj_buf_esc(&b, save_name ? save_name : "");
    gj_buf_printf(&b, "\",\"supported\":%s,\"editable\":%s,\"snapshot_base\":\"%s\"}",
                  supported ? "true" : "false", supported ? "true" : "false", GTA6_SNAPSHOT_BASE);
    *out_json = gj_buf_take(&b);
    return *out_json ? 0 : fail(err, err_sz, "out of memory");
}

static void append_file_json(gj_buf *b, const g6_file_t *f) {
    gj_buf_puts(b, "{\"name\":\"");
    gj_buf_esc(b, f->name);
    gj_buf_puts(b, "\",\"size\":");
    gj_buf_printf(b, "%llu", (unsigned long long)f->file_size);
    gj_buf_puts(b, ",\"asav\":");
    gj_buf_puts(b, f->asav ? "true" : "false");
    gj_buf_puts(b, ",\"story\":");
    gj_buf_puts(b, f->story ? "true" : "false");
    gj_buf_puts(b, ",\"slot\":\"");
    gj_buf_esc(b, f->slot);
    gj_buf_puts(b, "\",\"title\":\"");
    gj_buf_esc(b, f->title);
    gj_buf_printf(b, "\",\"saved_at\":%llu,\"completion\":%.6f,\"slot_number\":%u",
                  (unsigned long long)f->saved_at, (double)f->completion, f->slot_no);
    if (f->asav)
        gj_buf_printf(b, ",\"version\":%u,\"kind\":%u,\"mode\":%u,\"flags\":%u,\"stored_size\":%u,\"header_ok\":%s",
                      f->version, f->kind, f->mode, f->flags, f->stored_size, f->header_ok ? "true" : "false");
    gj_buf_putc(b, '}');
}

int gta6_inspect_json(const char *root, const char *file, const char *title_id,
                      const char *save_name, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) return -1;
    const g6_file_t *sel = NULL;
    if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) return -1;

    gj_buf info;
    gj_buf_init(&info);
    int is_story = sel->story;
    size_t jsav_size = 0;
    if (is_story) {
        gjsav_t j;
        if (decode_file(root, sel->name, &j, NULL, NULL, NULL, NULL, err, err_sz) < 0) {
            gj_buf_free(&info);
            return -1;
        }
        jsav_size = j.size;
        if (g6_fields_inspect_json(&j, &info, err, err_sz) < 0) {
            gjsav_free(&j);
            gj_buf_free(&info);
            return -1;
        }
        gjsav_free(&j);
    }

    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"title_id\":\"");
    gj_buf_esc(&b, title_id ? title_id : "");
    gj_buf_puts(&b, "\",\"save_name\":\"");
    gj_buf_esc(&b, save_name ? save_name : "");
    gj_buf_puts(&b, "\",\"selected\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_puts(&b, "\",\"files\":[");
    for (int i = 0; i < nfiles; i++) {
        if (i) gj_buf_putc(&b, ',');
        append_file_json(&b, &files[i]);
    }
    gj_buf_puts(&b, "],\"selected_info\":{\"name\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_printf(&b, "\",\"story\":%s,\"jsav_size\":%zu", is_story ? "true" : "false", jsav_size);
    if (is_story) {
        gj_buf_putc(&b, ',');
        const char *p = info.data ? info.data : "{}";
        size_t len = info.data ? info.len : 2;
        if (len >= 2 && p[0] == '{' && p[len - 1] == '}') {
            p++;
            len -= 2;
        }
        gj_buf_put(&b, p, len);
    } else {
        gj_buf_puts(&b, ",\"problem\":\"not a GTA VI story save\"");
    }
    gj_buf_puts(&b, "}}");
    gj_buf_free(&info);
    *out_json = gj_buf_take(&b);
    if (!*out_json) return fail(err, err_sz, "out of memory");
    return 0;
}

int gta6_stat_json(const char *root, const char *file, const char *base, const char *qual,
                   const char *owner, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) return -1;
    const g6_file_t *sel = NULL;
    if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) return -1;
    if (!sel->story) return fail(err, err_sz, "selected file is not a GTA VI story save");
    gjsav_t j;
    if (decode_file(root, sel->name, &j, NULL, NULL, NULL, NULL, err, err_sz) < 0) return -1;
    gj_buf stat;
    gj_buf_init(&stat);
    int r = g6_stat_get(&j, base, qual, owner, &stat, err, err_sz);
    gjsav_free(&j);
    if (r < 0) { gj_buf_free(&stat); return -1; }
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"file\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_puts(&b, "\",\"stat\":");
    gj_buf_put(&b, stat.data ? stat.data : "{}", stat.len);
    gj_buf_putc(&b, '}');
    gj_buf_free(&stat);
    *out_json = gj_buf_take(&b);
    if (!*out_json) return fail(err, err_sz, "out of memory");
    return 0;
}

int gta6_named_stats_json(const char *root, const char *file, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) return -1;
    const g6_file_t *sel = NULL;
    if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) return -1;
    if (!sel->story) return fail(err, err_sz, "selected file is not a GTA VI story save");
    gjsav_t j;
    if (decode_file(root, sel->name, &j, NULL, NULL, NULL, NULL, err, err_sz) < 0) return -1;
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"file\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_puts(&b, "\",\"named\":");
    int r = g6_stats_named(&j, &b, err, err_sz);
    gjsav_free(&j);
    if (r < 0) { gj_buf_free(&b); return -1; }
    gj_buf_putc(&b, '}');
    *out_json = gj_buf_take(&b);
    if (!*out_json) return fail(err, err_sz, "out of memory");
    return 0;
}

/* ---- apply ---- */

static int add_log_array(gj_buf *b, const gj_buf *log) {
    gj_buf_puts(b, "[");
    if (log && log->len) {
        const char *p = log->data, *end = log->data + log->len;
        int first = 1;
        while (p < end) {
            const char *nl = memchr(p, '\n', (size_t)(end - p));
            size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
            if (len) {
                if (!first) gj_buf_putc(b, ',');
                first = 0;
                gj_buf_putc(b, '"');
                gj_buf_esc_n(b, (const uint8_t *)p, len);
                gj_buf_putc(b, '"');
            }
            p = nl ? nl + 1 : end;
        }
    }
    gj_buf_puts(b, "]");
    return 0;
}

int gta6_apply_json(const char *root, const char *title_id, const char *snap_base,
                    const char *snap_key, const char *body, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    (void)title_id;
    if (!body) return fail(err, err_sz, "bad_request: empty request body");
    size_t bn = strlen(body);
    gj_span top;
    if (gj_value((const uint8_t *)body, bn, 0, &top) < 0 || top.s >= bn || body[top.s] != '{')
        return fail(err, err_sz, "bad_request: request is not a JSON object");
    const uint8_t *t = (const uint8_t *)body;

    int confirm = 0;
    char file[64] = {0}, label[96] = {0};
    if (jget_bool(t, bn, top, "confirm", &confirm, 0, err, err_sz) < 0) return -1;
    if (!confirm) return fail(err, err_sz, "confirm_required: send confirm:true to change a save");
    if (jget_str(t, bn, top, "file", file, sizeof(file), 1, err, err_sz) < 0) return -1;
    if (jget_str(t, bn, top, "label", label, sizeof(label), 0, err, err_sz) < 0) return -1;
    gj_span edits;
    int has_edits = 0;
    if (jget_span(t, bn, top, "edits", &edits, &has_edits) < 0) return fail(err, err_sz, "bad_request: malformed JSON");
    if (!has_edits) return fail(err, err_sz, "bad_request: edits is missing");
    g6_edits_t e;
    if (parse_edits_obj(t, bn, edits, &e, err, err_sz) < 0) { free_edits(&e); return -1; }

    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    const g6_file_t *sel = NULL;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) { free_edits(&e); return -1; }
    if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) { free_edits(&e); return -1; }
    if (!sel->story) { free_edits(&e); return fail(err, err_sz, "selected file is not a GTA VI story save"); }
    int is_autosave = !strcmp(sel->name, "memory.dat");

    gjsav_t j;
    uint8_t *orig = NULL;
    size_t orig_len = 0;
    if (decode_file(root, sel->name, &j, &orig, &orig_len, NULL, NULL, err, err_sz) < 0) { free_edits(&e); return -1; }
    gj_buf log;
    gj_buf_init(&log);
    int ar = g6_apply_edits(&j, &e, &log, err, err_sz);
    free_edits(&e);
    if (ar < 0) { gj_buf_free(&log); gjsav_free(&j); free(orig); return -1; }

    if (log.len == 0) {
        gj_buf b;
        gj_buf_init(&b);
        gj_buf_puts(&b, "{\"ok\":true,\"file\":\"");
        gj_buf_esc(&b, sel->name);
        gj_buf_puts(&b, "\",\"no_change\":true,\"changed\":[]}");
        gj_buf_free(&log); gjsav_free(&j); free(orig);
        *out_json = gj_buf_take(&b);
        return *out_json ? 0 : fail(err, err_sz, "out of memory");
    }

    uint8_t *new_jsav = NULL;
    size_t new_jsav_len = 0;
    gjsav_take(&j, &new_jsav, &new_jsav_len);
    if (is_autosave && new_jsav_len > MAX_AUTOSAVE_JSAV) {
        /* savedit.autosave_trim (Save Garage 1.60): only the JSON and the zero bytes the game writes after it count;
         * an Autosave over the limit is written without the rest of the zero fill */
        new_jsav_len = jsav_trimmed_len(new_jsav, new_jsav_len);
    }
    if (is_autosave && new_jsav_len > MAX_AUTOSAVE_JSAV) {
        free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "autosave_too_big: the edited Autosave JSAV would pass 2,080,000 bytes");
    }
    uint8_t *asav = NULL;
    size_t asav_len = 0;
    int changed = 0;
    if (second_layer_rebuild_buffer(orig, orig_len, new_jsav, new_jsav_len, &asav, &asav_len, &changed, err, err_sz) < 0) {
        free(new_jsav); free(orig); gj_buf_free(&log);
        return -1;
    }
    if (!changed || !asav) {
        free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "verify_failed: ASAV rebuild reported no change");
    }
    if (is_autosave && (asav_len > MAX_AUTOSAVE_ASAV || asav_len != orig_len)) {
        free(asav); free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "autosave_too_big: the edited Autosave container does not fit its 2 MiB file");
    }
    if (!is_autosave && asav_len > MAX_MANUAL_ASAV) {
        free(asav); free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "too_big: the edited save container would pass 8 MiB");
    }
    if (!second_layer_header_ok(asav, asav_len)) {
        free(asav); free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "verify_failed: rebuilt ASAV header is invalid");
    }
    uint8_t *verify_plain = NULL;
    size_t verify_len = 0;
    if (second_layer_decode_buffer(asav, asav_len, &verify_plain, &verify_len, NULL, NULL, err, err_sz) < 0 ||
        verify_len != new_jsav_len || (new_jsav_len && memcmp(verify_plain, new_jsav, new_jsav_len) != 0)) {
        free(verify_plain); free(asav); free(new_jsav); free(orig); gj_buf_free(&log);
        return fail(err, err_sz, "verify_failed: rebuilt ASAV does not decode to the edited JSAV");
    }
    free(verify_plain);
    free(new_jsav);

    char snap_id[64] = {0};
    char snap_label[120];
    snprintf(snap_label, sizeof(snap_label), "%s", label[0] ? label : "auto-before-edit");
    if (snapshot_create_internal(root, sel->name, snap_base, snap_key, snap_label, snap_id, sizeof(snap_id), err, err_sz) < 0) {
        free(asav); free(orig); gj_buf_free(&log);
        return -1;
    }
    if (write_atomic(root, sel->name, asav, asav_len, err, err_sz) < 0) {
        free(asav); free(orig); gj_buf_free(&log);
        return -1;
    }
    free(asav);
    free(orig);

    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"file\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_puts(&b, "\",\"snapshot\":\"");
    gj_buf_esc(&b, snap_id);
    gj_buf_printf(&b, "\",\"no_change\":false,\"wrote\":%zu,\"changed\":", asav_len);
    add_log_array(&b, &log);
    gj_buf_puts(&b, "}");
    gj_buf_free(&log);
    *out_json = gj_buf_take(&b);
    if (!*out_json) return fail(err, err_sz, "out of memory");
    return 0;
}

/* ---- snapshot API ---- */

int gta6_snapshot_json(const char *root, const char *snap_base, const char *snap_key,
                       const char *body, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    if (!body) return fail(err, err_sz, "bad_request: empty request body");
    size_t bn = strlen(body);
    const uint8_t *t = (const uint8_t *)body;
    gj_span top;
    if (gj_value(t, bn, 0, &top) < 0 || top.s >= bn || body[top.s] != '{')
        return fail(err, err_sz, "bad_request: request is not a JSON object");
    char file[64] = {0}, label[96] = {0};
    if (jget_str(t, bn, top, "file", file, sizeof(file), 0, err, err_sz) < 0 ||
        jget_str(t, bn, top, "label", label, sizeof(label), 0, err, err_sz) < 0) return -1;
    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    const g6_file_t *sel = NULL;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) return -1;
    if (file[0]) {
        if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) return -1;
    } else {
        if (choose_file(files, nfiles, NULL, &sel, err, err_sz) < 0) return -1;
    }
    char id[64] = {0};
    if (snapshot_create_internal(root, sel->name, snap_base, snap_key, label[0] ? label : "manual",
                                 id, sizeof(id), err, err_sz) < 0) return -1;
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"id\":\"");
    gj_buf_esc(&b, id);
    gj_buf_puts(&b, "\",\"file\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_printf(&b, "\",\"bytes\":%llu}", (unsigned long long)sel->file_size);
    *out_json = gj_buf_take(&b);
    return *out_json ? 0 : fail(err, err_sz, "out of memory");
}

int gta6_snapshots_json(const char *snap_base, const char *snap_key,
                        char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    char key[96], basekey[1024];
    sanitize_key(snap_key, key, sizeof(key));
    if (snprintf(basekey, sizeof(basekey), "%s/%s", snap_base, key) >= (int)sizeof(basekey))
        return fail(err, err_sz, "snapshot path is too long");
    DIR *d = opendir(basekey);
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"save_name\":\"");
    gj_buf_esc(&b, snap_key ? snap_key : "");
    gj_buf_puts(&b, "\",\"snapshots\":[");
    int first = 1, n = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && n < MAX_SNAPSHOTS) {
            if (de->d_name[0] == '.') continue;
            char mpath[1400];
            if (snprintf(mpath, sizeof(mpath), "%s/%s/meta.json", basekey, de->d_name) >= (int)sizeof(mpath)) continue;
            uint8_t *m = NULL;
            size_t ml = 0;
            char le[64];
            if (read_file_all(mpath, &m, &ml, 64 * 1024, le, sizeof(le)) < 0) continue;
            size_t mn = ml;
            const char *ms = (const char *)m;
            gj_span mt;
            if (gj_value(m, mn, 0, &mt) < 0 || m[mt.s] != '{') { free(m); continue; }
            char mfile[64] = {0}, mlabel[120] = {0}, mid[80] = {0};
            long long mbytes = 0, mcreated = 0;
            if (jget_str((const uint8_t *)ms, mn, mt, "id", mid, sizeof(mid), 0, le, sizeof(le)) < 0 ||
                jget_str((const uint8_t *)ms, mn, mt, "file", mfile, sizeof(mfile), 0, le, sizeof(le)) < 0 ||
                jget_str((const uint8_t *)ms, mn, mt, "label", mlabel, sizeof(mlabel), 0, le, sizeof(le)) < 0 ||
                jget_i64((const uint8_t *)ms, mn, mt, "bytes", &mbytes, 0, le, sizeof(le)) < 0 ||
                jget_i64((const uint8_t *)ms, mn, mt, "created", &mcreated, 0, le, sizeof(le)) < 0) {
                free(m); continue;
            }
            free(m);
            if (!first) gj_buf_putc(&b, ',');
            first = 0;
            gj_buf_puts(&b, "{\"id\":\"");
            gj_buf_esc(&b, mid[0] ? mid : de->d_name);
            gj_buf_puts(&b, "\",\"file\":\"");
            gj_buf_esc(&b, mfile);
            gj_buf_puts(&b, "\",\"label\":\"");
            gj_buf_esc(&b, mlabel);
            gj_buf_printf(&b, "\",\"bytes\":%lld,\"created\":%lld}", mbytes, mcreated);
            n++;
        }
        closedir(d);
    }
    gj_buf_puts(&b, "]}");
    *out_json = gj_buf_take(&b);
    return *out_json ? 0 : fail(err, err_sz, "out of memory");
}

static int valid_snap_id(const char *s) {
    if (!s || !s[0] || strlen(s) > 80) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '.' || *s == '_' || *s == '-'))
            return 0;
    return strstr(s, "..") == NULL;
}

int gta6_restore_json(const char *root, const char *snap_base, const char *snap_key,
                      const char *body, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    if (!body) return fail(err, err_sz, "bad_request: empty request body");
    size_t bn = strlen(body);
    const uint8_t *t = (const uint8_t *)body;
    gj_span top;
    if (gj_value(t, bn, 0, &top) < 0 || top.s >= bn || body[top.s] != '{')
        return fail(err, err_sz, "bad_request: request is not a JSON object");
    int confirm = 0;
    char id[96] = {0}, file[64] = {0};
    if (jget_bool(t, bn, top, "confirm", &confirm, 0, err, err_sz) < 0) return -1;
    if (!confirm) return fail(err, err_sz, "confirm_required: send confirm:true to restore a snapshot");
    if (jget_str(t, bn, top, "id", id, sizeof(id), 1, err, err_sz) < 0 ||
        jget_str(t, bn, top, "file", file, sizeof(file), 0, err, err_sz) < 0) return -1;
    if (!valid_snap_id(id)) return fail(err, err_sz, "bad_request: invalid snapshot id");
    char key[96], basekey[1024], dir[1200], mpath[1400];
    sanitize_key(snap_key, key, sizeof(key));
    if (snprintf(basekey, sizeof(basekey), "%s/%s", snap_base, key) >= (int)sizeof(basekey) ||
        snprintf(dir, sizeof(dir), "%s/%s", basekey, id) >= (int)sizeof(dir) ||
        snprintf(mpath, sizeof(mpath), "%s/meta.json", dir) >= (int)sizeof(mpath))
        return fail(err, err_sz, "snapshot path is too long");
    /* A snapshot directory holds one save file, and meta.json names it. Use the
     * recorded file whenever it is readable: the native app sends the currently
     * inspected file in `file`, which differs when a save folder has more than
     * one story file. Restoring the snapshot's own file is the only safe choice.
     * Without readable metadata, fall back to the caller's `file`. */
    char meta_file[64] = {0};
    int have_meta = 0;
    {
        uint8_t *m = NULL;
        size_t ml = 0;
        char le[64];
        if (read_file_all(mpath, &m, &ml, 64 * 1024, le, sizeof(le)) == 0) {
            gj_span mt;
            if (gj_value(m, ml, 0, &mt) == 0 && mt.s < ml && m[mt.s] == '{' &&
                jget_str(m, ml, mt, "file", meta_file, sizeof(meta_file), 1, le, sizeof(le)) == 0 &&
                valid_story_name(meta_file)) {
                have_meta = 1;
            }
            free(m);
        }
    }
    if (have_meta) snprintf(file, sizeof(file), "%s", meta_file);
    if (!file[0]) return fail(err, err_sz, "Snapshot metadata was not found");
    if (!valid_story_name(file)) return fail(err, err_sz, "bad_request: invalid save file name");
    char spath[1400];
    if (snprintf(spath, sizeof(spath), "%s/%s", dir, file) >= (int)sizeof(spath))
        return fail(err, err_sz, "snapshot path is too long");
    uint8_t *data = NULL;
    size_t len = 0;
    if (read_file_all(spath, &data, &len, MAX_FILE_BYTES, err, err_sz) < 0) return -1;
    if (!second_layer_header_ok(data, len)) { free(data); return fail(err, err_sz, "snapshot is not a valid ASAV file"); }
    uint8_t *plain = NULL;
    size_t plain_len = 0;
    if (second_layer_decode_buffer(data, len, &plain, &plain_len, NULL, NULL, err, err_sz) < 0) { free(data); return -1; }
    free(plain);
    int is_autosave = !strcmp(file, "memory.dat");
    if (is_autosave && len > MAX_AUTOSAVE_ASAV) { free(data); return fail(err, err_sz, "autosave_too_big: snapshot is too large for Autosave"); }
    if (!is_autosave && len > MAX_MANUAL_ASAV) { free(data); return fail(err, err_sz, "too_big: snapshot is too large for a manual save"); }

    /* Snapshot the current file first so the restore itself can be undone. */
    char pre_id[64] = {0};
    if (snapshot_create_internal(root, file, snap_base, snap_key, "auto-before-restore", pre_id, sizeof(pre_id), err, err_sz) < 0) {
        free(data);
        return -1;
    }
    if (write_atomic(root, file, data, len, err, err_sz) < 0) { free(data); return -1; }
    free(data);
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"restored\":true,\"file\":\"");
    gj_buf_esc(&b, file);
    gj_buf_puts(&b, "\",\"snapshot\":\"");
    gj_buf_esc(&b, id);
    gj_buf_puts(&b, "\",\"previous_snapshot\":\"");
    gj_buf_esc(&b, pre_id);
    gj_buf_puts(&b, "\"}");
    *out_json = gj_buf_take(&b);
    return *out_json ? 0 : fail(err, err_sz, "out of memory");
}

/* Host tests: apply an edits object to a JSAV buffer (no files, no snapshot). */
int gta6_apply_jsav(const uint8_t *in, size_t in_len, const char *edits, uint8_t **out, size_t *out_len, char **log_out,
                    char *err, size_t err_sz) {
    g6_edits_t e;
    memset(&e, 0, sizeof e);
    const uint8_t *t = (const uint8_t *)edits;
    size_t n = strlen(edits);
    gj_span obj;
    if (gj_value(t, n, 0, &obj) < 0 || t[obj.s] != '{') return fail(err, err_sz, "bad_request: edits");
    if (parse_edits_obj(t, n, obj, &e, err, err_sz) < 0) { free_edits(&e); return -1; }
    gjsav_t j;
    if (gjsav_load(in, in_len, &j, err, err_sz) < 0) { free_edits(&e); return -1; }
    gj_buf log;
    gj_buf_init(&log);
    int rc = g6_apply_edits(&j, &e, &log, err, err_sz);
    if (rc == 0) rc = gjsav_take(&j, out, out_len);
    else gjsav_free(&j);
    free_edits(&e);
    if (log_out) *log_out = gj_buf_take(&log);
    else gj_buf_free(&log);
    return rc;
}

/* host helper for tests: the inspect's selected_info of a JSAV, as {"ok":true,"selected_info":{...}} */
int gta6_inspect_jsav(const uint8_t *in, size_t in_len, char **out_json, char *err, size_t err_sz) {
    *out_json = NULL;
    gjsav_t j;
    if (gjsav_load(in, in_len, &j, err, err_sz) < 0) return -1;
    gj_buf info, b;
    gj_buf_init(&info);
    int rc = g6_fields_inspect_json(&j, &info, err, err_sz);
    gjsav_free(&j);
    if (rc < 0) { gj_buf_free(&info); return -1; }
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"selected\":\"jsav\",\"selected_info\":{\"name\":\"jsav\",\"story\":true,");
    const char *p = info.data ? info.data : "{}";
    size_t len = info.data ? info.len : 2;
    if (len >= 2 && p[0] == '{' && p[len - 1] == '}') { p++; len -= 2; }
    gj_buf_put(&b, p, len);
    gj_buf_puts(&b, "}}");
    gj_buf_free(&info);
    *out_json = gj_buf_take(&b);
    return 0;
}

/* the raw browser (savebrowse.sections / node): section "" lists the sections */
int gta6_raw_json(const char *root, const char *file, const char *section, const char *path, size_t offset, char **out_json,
                  char *err, size_t err_sz) {
    *out_json = NULL;
    g6_file_t files[MAX_STORY_FILES];
    int nfiles = 0;
    if (scan_files(root, files, MAX_STORY_FILES, &nfiles, err, err_sz) < 0) return -1;
    const g6_file_t *sel = NULL;
    if (choose_file(files, nfiles, file, &sel, err, err_sz) < 0) return -1;
    if (!sel->story) return fail(err, err_sz, "selected file is not a GTA VI story save");
    gjsav_t j;
    if (decode_file(root, sel->name, &j, NULL, NULL, NULL, NULL, err, err_sz) < 0) return -1;
    gj_buf b;
    gj_buf_init(&b);
    gj_buf_puts(&b, "{\"ok\":true,\"file\":\"");
    gj_buf_esc(&b, sel->name);
    gj_buf_puts(&b, "\",\"raw\":");
    int r = section && section[0]
                ? g6_raw_node(&j, (uint32_t)strtoul(section, NULL, 16), (const uint8_t *)(path ? path : ""), path ? strlen(path) : 0,
                              offset, 200, &b, err, err_sz)
                : g6_raw_sections(&j, &b);
    gjsav_free(&j);
    if (r < 0) { gj_buf_free(&b); return -1; }
    gj_buf_putc(&b, '}');
    *out_json = gj_buf_take(&b);
    if (!*out_json) return fail(err, err_sz, "out of memory");
    return 0;
}
