#include "gta6_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g6_tok_num(const uint8_t *t, gj_span v, double *dv, int *is_int, long long *iv) {
    if (v.e <= v.s || v.e - v.s >= 64) return -1;
    char b[64];
    memcpy(b, t + v.s, v.e - v.s);
    b[v.e - v.s] = 0;
    char *end = NULL;
    double d = strtod(b, &end);
    if (end == b || *end != 0 || d != d) return -1;
    int whole = 1;
    for (const char *p = b; *p; p++) {
        if (*p == '.' || *p == 'e' || *p == 'E') { whole = 0; break; }
    }
    long long li = (long long)d;
    if (whole) {
        char *iend = NULL;
        li = strtoll(b, &iend, 10);
        if (iend == b || *iend != 0) whole = 0;
    }
    if (dv) *dv = d;
    if (is_int) *is_int = whole;
    if (iv) *iv = li;
    return 0;
}

uint32_t g6_joaat(const char *s) {
    uint32_t h = 0;
    for (; *s; s++) {
        h += (uint8_t)*s;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}

int g6_parse_u32_ref(const char *s, uint32_t *out) {
    if (!s) return -1;
    while (*s == ' ' || *s == '\t') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return -1;
    uint64_t v = 0;
    int digits = 0;
    for (; *s; s++) {
        unsigned d;
        if (*s >= '0' && *s <= '9') d = (unsigned)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (unsigned)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (unsigned)(*s - 'A' + 10);
        else return -1;
        if (++digits > 8) return -1;
        v = (v << 4) | d;
    }
    if (out) *out = (uint32_t)v;
    return 0;
}

void g6_hexkey(char *buf, size_t sz, uint32_t hash) {
    snprintf(buf, sz, "$0x%08x", hash);
}

int g6_payload_span(const uint8_t *t, size_t n, uint32_t sec_hash, gj_span *payload) {
    if (n < 2 || t[0] != '{') return -1;
    gj_span code;
    if (gj_member(t, n, 0, G6_CODE_KEY, &code) != 0) return -1;
    if (code.s >= n || t[code.s] != '{') return -1;
    char key[16];
    g6_hexkey(key, sizeof(key), sec_hash);
    if (gj_member(t, n, code.s, key, payload) != 0) return -1;
    return 0;
}

int g6_section(gjsav_t *j, uint32_t hash, const uint8_t **text, size_t *len,
               size_t *idx_out, char *err, size_t err_sz) {
    int idx = gjsav_find(j, hash);
    if (idx < 0) {
        if (err && err_sz) snprintf(err, err_sz, "GTA VI section %08x is missing", hash);
        return -1;
    }
    if (text) *text = j->buf + j->off[idx];
    if (len) *len = j->sz[idx];
    if (idx_out) *idx_out = (size_t)idx;
    return 0;
}
