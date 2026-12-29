#include "gta6_jsav.h"
#include "gta6_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t BODY_MAGIC[] = "{\"CodeSaveBlocks\":[";

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static const uint8_t *find_bytes(const uint8_t *hay, size_t hay_n, const uint8_t *needle, size_t needle_n) {
    if (needle_n == 0 || hay_n < needle_n) return NULL;
    for (size_t i = 0; i + needle_n <= hay_n; i++)
        if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_n) == 0) return hay + i;
    return NULL;
}

/* Section JSON must be an object whose first member's value is an object
 * whose first member key is "$0x<section_hash>". */
static int check_section(const uint8_t *t, size_t n, uint32_t hash, char *err, size_t err_sz) {
    gj_span v;
    if (gj_value(t, n, 0, &v) < 0) return fail(err, err_sz, "JSAV section is not valid JSON");
    size_t end = v.e;
    while (end < n && (t[end] == ' ' || t[end] == '\t' || t[end] == '\r' || t[end] == '\n')) end++;
    if (end != n) return fail(err, err_sz, "JSAV section has trailing bytes");
    if (t[v.s] != '{') return fail(err, err_sz, "JSAV section is not a JSON object");
    gj_span k1, outer;
    if (gj_member_n(t, n, v.s, 0, &k1, &outer) != 0) return fail(err, err_sz, "JSAV section has no wrapper");
    if (t[outer.s] != '{') return fail(err, err_sz, "JSAV section wrapper is not an object");
    gj_span k2, payload;
    if (gj_member_n(t, n, outer.s, 0, &k2, &payload) != 0) return fail(err, err_sz, "JSAV section has no block");
    char want[16];
    snprintf(want, sizeof(want), "$0x%08x", hash);
    if (k2.e - k2.s != strlen(want) || memcmp(t + k2.s, want, strlen(want)) != 0)
        return fail(err, err_sz, "JSAV section does not hold its own block");
    return 0;
}

static int check_body(const uint8_t *bytes, size_t len, uint32_t n_code, uint32_t n_script,
                      char *err, size_t err_sz) {
    const uint8_t *at = find_bytes(bytes, len, BODY_MAGIC, sizeof(BODY_MAGIC) - 1);
    if (!at) return fail(err, err_sz, "JSAV has no JSON body");
    size_t pos = (size_t)(at - bytes), end = len;
    while (end > pos && bytes[end - 1] == 0) end--;
    if (end <= pos) return fail(err, err_sz, "JSAV body is empty");
    const uint8_t *doc = bytes + pos;
    size_t doc_len = end - pos;
    gj_span root;
    if (gj_value(doc, doc_len, 0, &root) < 0) return fail(err, err_sz, "JSAV body is not valid JSON");
    size_t after = root.e;
    while (after < doc_len && (doc[after] == ' ' || doc[after] == '\t' || doc[after] == '\r' || doc[after] == '\n')) after++;
    if (after != doc_len) return fail(err, err_sz, "JSAV body has trailing bytes");
    if (doc[root.s] != '{') return fail(err, err_sz, "JSAV body is not an object");
    gj_span code, script;
    size_t code_len = 0, script_len = 0;
    int rc = gj_member(doc, doc_len, root.s, "CodeSaveBlocks", &code);
    if (rc < 0) return fail(err, err_sz, "JSAV body malformed");
    if (rc == 0 && gj_array_len(doc, doc_len, code.s, &code_len) < 0)
        return fail(err, err_sz, "JSAV CodeSaveBlocks malformed");
    rc = gj_member(doc, doc_len, root.s, "ScriptSaveBlocks", &script);
    if (rc < 0) return fail(err, err_sz, "JSAV body malformed");
    if (rc == 0 && gj_array_len(doc, doc_len, script.s, &script_len) < 0)
        return fail(err, err_sz, "JSAV ScriptSaveBlocks malformed");
    if (code_len != n_code || script_len != n_script)
        return fail(err, err_sz, "JSAV body and index disagree");
    return 0;
}

void gjsav_free(gjsav_t *j) {
    if (!j) return;
    free(j->buf);
    free(j->hash); free(j->f1); free(j->f2); free(j->off); free(j->sz);
    memset(j, 0, sizeof(*j));
}

int gjsav_load(const uint8_t *bytes, size_t len, gjsav_t *j, char *err, size_t err_sz) {
    memset(j, 0, sizeof(*j));
    if (!bytes || len < 16 || memcmp(bytes, "JSAV", 4) != 0)
        return fail(err, err_sz, "not JSAV");
    uint32_t version = rd32(bytes + 4), n_code = rd32(bytes + 8), n_script = rd32(bytes + 12);
    if (version != 3) return fail(err, err_sz, "unsupported JSAV version");
    uint32_t n = n_code + n_script;
    if (n == 0 || n > 4096 || 16 + (size_t)20 * n > len)
        return fail(err, err_sz, "bad JSAV index");
    j->buf = malloc(len + 1);
    if (!j->buf) return fail(err, err_sz, "out of memory");
    memcpy(j->buf, bytes, len);
    j->buf[len] = 0;
    j->size = len;
    j->min_size = len;
    j->n = n;
    j->n_code = n_code;
    j->n_script = n_script;
    j->hash = calloc(n, sizeof(uint32_t));
    j->f1 = calloc(n, sizeof(uint32_t));
    j->f2 = calloc(n, sizeof(uint32_t));
    j->off = calloc(n, sizeof(uint32_t));
    j->sz = calloc(n, sizeof(uint32_t));
    if (!j->hash || !j->f1 || !j->f2 || !j->off || !j->sz) {
        gjsav_free(j);
        return fail(err, err_sz, "out of memory");
    }
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *e = bytes + 16 + (size_t)20 * k;
        j->hash[k] = rd32(e);
        j->f1[k] = rd32(e + 4);
        j->f2[k] = rd32(e + 8);
        j->off[k] = rd32(e + 12);
        j->sz[k] = rd32(e + 16);
        if (j->off[k] < 16 + 20 * n || (size_t)j->off[k] + j->sz[k] > len) {
            gjsav_free(j);
            return fail(err, err_sz, "JSAV index entry points outside the file");
        }
        if (check_section(bytes + j->off[k], j->sz[k], j->hash[k], err, err_sz) < 0) {
            gjsav_free(j);
            return -1;
        }
    }
    if (check_body(bytes, len, n_code, n_script, err, err_sz) < 0) {
        gjsav_free(j);
        return -1;
    }
    gjsav_begin_feature(j);
    return 0;
}

void gjsav_begin_feature(gjsav_t *j) {
    size_t last_end = j->n ? (size_t)j->off[j->n - 1] + j->sz[j->n - 1] : 0;
    size_t t = j->size > last_end ? j->size - last_end : 0;
    if (t > 4) t = 4;
    if (t) memcpy(j->base_tail, j->buf + last_end, t);
    j->base_tail_len = t;
    j->base_min = j->size;
}

int gjsav_find(const gjsav_t *j, uint32_t hash) {
    for (uint32_t i = 0; i < j->n; i++)
        if (j->hash[i] == hash) return (int)i;
    return -1;
}

int gjsav_take(gjsav_t *j, uint8_t **bytes, size_t *len) {
    if (bytes) *bytes = j->buf;
    if (len) *len = j->size;
    j->buf = NULL;
    gjsav_free(j);
    return 0;
}

int gjsav_replace(gjsav_t *j, size_t idx, const uint8_t *new_text, size_t new_len, char *err, size_t err_sz) {
    if (!j || idx >= j->n || !new_text) return fail(err, err_sz, "bad JSAV section index");
    if (check_section(new_text, new_len, j->hash[idx], err, err_sz) < 0) return -1;

    size_t old_size = j->size;
    size_t new_size = old_size + new_len - j->sz[idx];
    size_t limit = new_size > old_size ? new_size + 64 : old_size + 64;
    uint8_t *out = calloc(limit, 1);
    if (!out) return fail(err, err_sz, "out of memory");

    size_t head_len = j->off[0];
    if (head_len > old_size) { free(out); return fail(err, err_sz, "bad JSAV head"); }
    memcpy(out, j->buf, head_len);
    size_t w = head_len;
    for (uint32_t i = 0; i < j->n; i++) {
        const uint8_t *text = (i == idx) ? new_text : j->buf + j->off[i];
        size_t len = (i == idx) ? new_len : j->sz[i];
        if (w + len > limit) { free(out); return fail(err, err_sz, "JSAV rebuild overflow"); }
        size_t offset = w;
        memcpy(out + w, text, len);
        w += len;
        if (i + 1 < j->n) {
            size_t gap_start = (size_t)j->off[i] + j->sz[i];
            size_t gap_end = j->off[i + 1];
            if (gap_end < gap_start || gap_end > old_size || w + (gap_end - gap_start) > limit) {
                free(out);
                return fail(err, err_sz, "bad JSAV gap");
            }
            memcpy(out + w, j->buf + gap_start, gap_end - gap_start);
            w += gap_end - gap_start;
        }
        wr32(out + 16 + (size_t)20 * i, j->hash[i]);
        wr32(out + 16 + (size_t)20 * i + 4, j->f1[i]);
        wr32(out + 16 + (size_t)20 * i + 8, j->f2[i]);
        wr32(out + 16 + (size_t)20 * i + 12, (uint32_t)offset);
        wr32(out + 16 + (size_t)20 * i + 16, (uint32_t)len);
    }
    /* Tail and minimum length from the feature's starting file (Save Garage builds
     * once per feature from a fresh Save(b)), so several replaces inside one
     * feature give the same bytes as one rebuild. */
    size_t tail_len = j->base_tail_len;
    if (w + tail_len > limit) { free(out); return fail(err, err_sz, "JSAV rebuild overflow"); }
    if (tail_len) memcpy(out + w, j->base_tail, tail_len);
    w += tail_len;
    size_t pad = 2 + ((16 - ((w + 2) % 16)) % 16);
    if (w + pad > limit) { free(out); return fail(err, err_sz, "JSAV rebuild overflow"); }
    w += pad;
    size_t min_size = j->base_min > w ? j->base_min : w;
    if (min_size > limit) { free(out); return fail(err, err_sz, "JSAV rebuild overflow"); }
    w = min_size;

    gjsav_t nj;
    if (gjsav_load(out, w, &nj, err, err_sz) < 0) {
        free(out);
        return -1;
    }
    free(out);
    nj.min_size = j->min_size > old_size ? j->min_size : old_size;
    /* keep the feature's rebuild base (gjsav_load reset it from the new buffer) */
    memcpy(nj.base_tail, j->base_tail, sizeof nj.base_tail);
    nj.base_tail_len = j->base_tail_len;
    nj.base_min = j->base_min;
    gjsav_free(j);
    *j = nj;
    return 0;
}
