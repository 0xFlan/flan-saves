/* Garage vehicle records (section 7e56d644): the packed record bytes, plates and words.
 * Port of Save Garage garage.py record_tlvs, record_plate, record_words, record_add_words, record_drop_words,
 * record_set_words, plate_text, plate_state, plate_halves, plate_layout, plate_bytes, _record_raw, _record_model,
 * _stock_record_raw, _donor_raw, _with_number, _with_spec and _record_raw_bytes (Copyright (C) 2026 NotHGM / Save
 * Garage contributors, GNU GPL v3 with the additional terms in its NOTICE; see GTA6-NOTICE.txt). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_garage_int.h"

#define K_RECORDS "$0x74b31be3"
#define K_REC_ID "$0x1b60404d"
#define K_REC_VER "$0x68c27e33"
#define K_REC_CRC "$0x5405a4f4"
#define K_REC_BYTES "$0x08ccb621"
#define PLATE_TAG 7
#define PLATE_LEN 8
#define PLATE_HALF 3

static uint32_t CRC_T[256];

uint32_t gg_crc32(const uint8_t *p, size_t n) {
    if (!CRC_T[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            CRC_T[i] = c;
        }
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) c = CRC_T[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

uint32_t gg_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
void gg_wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int gg_record_tlvs(const uint8_t *raw, size_t n, gg_tlv_t *tl, int max) {
    if (n < 54 || gg_rd32(raw) != n || gg_rd32(raw + 4) != 0 || gg_rd32(raw + 8) != 10 || gg_rd32(raw + 12) != 1) return -1;
    size_t pos = 42 + 4 * (size_t)rd16(raw + 38);
    int c = 0;
    while (pos + 12 <= n) {
        uint32_t tag = gg_rd32(raw + pos), len = gg_rd32(raw + pos + 4), flag = gg_rd32(raw + pos + 8);
        if (tag == 0xffffffffu) return pos + 12 == n && flag == 0 ? c : -1;
        if (tag < 1 || tag > 9 || pos + 12 + (size_t)len > n - 12) return -1;
        if (tl && c < max) { tl[c].tag = tag; tl[c].off = pos + 12; tl[c].len = len; tl[c].flag = flag; }
        c++;
        pos += 12 + (size_t)len;
    }
    return -1;
}

int gg_record_plate(const uint8_t *raw, size_t n, size_t *off) {
    gg_tlv_t tl[64];
    int c = gg_record_tlvs(raw, n, tl, 64);
    if (c < 0 || c > 64) return -1;
    int hits = 0;
    size_t at = 0;
    for (int i = 0; i < c; i++) {
        if (tl[i].tag != PLATE_TAG) continue;
        hits++;
        if (tl[i].len != PLATE_LEN || tl[i].flag != 0) return -1;
        at = tl[i].off;
    }
    if (hits != 1) return -1;
    if (off) *off = at;
    return c == 1 ? 0 : 1;
}

int gg_record_words(const uint8_t *raw, size_t n, const uint8_t **wp, size_t *wc) {
    if (gg_record_tlvs(raw, n, NULL, 0) < 0) return -1;
    uint32_t tag = gg_rd32(raw + 26), len = gg_rd32(raw + 30), flag = gg_rd32(raw + 34), c = gg_rd32(raw + 38);
    if (tag != 1 || flag != 0 || (uint64_t)len != 4ull * c + 4 || 42 + 4ull * c > n - 12) return -1;
    if (wp) *wp = raw + 42;
    if (wc) *wc = c;
    return 0;
}

int gg_record_model(const uint8_t *raw, size_t n, uint32_t *model) {
    if (!raw || n < 24 || gg_rd32(raw) != n || gg_rd32(raw + 4) != 0 || gg_rd32(raw + 8) != 10 || gg_rd32(raw + 12) != 1)
        return -1;
    *model = gg_rd32(raw + 20);
    return 0;
}

/* The record with its tag-1 words replaced, lengths fixed; every other byte as it was. */
static int set_words(const uint8_t *raw, size_t n, const uint32_t *words, size_t wc, uint8_t **out, size_t *out_n) {
    const uint8_t *wp;
    size_t old;
    gg_tlv_t t1[64], t2[64];
    int c1 = gg_record_tlvs(raw, n, t1, 64);
    if (gg_record_words(raw, n, &wp, &old) < 0 || c1 < 0 || c1 > 64 || wc > 0xffff) return -1;
    size_t nn = n - 4 * old + 4 * wc;
    uint8_t *o = malloc(nn);
    if (!o) return -1;
    memcpy(o, raw, 42);
    for (size_t i = 0; i < wc; i++) gg_wr32(o + 42 + 4 * i, words[i]);
    memcpy(o + 42 + 4 * wc, raw + 42 + 4 * old, n - 42 - 4 * old);
    gg_wr32(o, (uint32_t)nn);
    gg_wr32(o + 30, (uint32_t)(4 * wc + 4));
    o[38] = (uint8_t)wc;
    o[39] = (uint8_t)(wc >> 8);
    o[40] = 0;
    o[41] = 0;
    /* checks: words read back, header bytes 4-26 kept, TLVs moved unchanged, terminator kept */
    const uint8_t *wp2;
    size_t wc2;
    int c2 = gg_record_tlvs(o, nn, t2, 64);
    long shift = 4 * ((long)wc - (long)old);
    int bad = gg_record_words(o, nn, &wp2, &wc2) < 0 || wc2 != wc || memcmp(o + 4, raw + 4, 22) || c2 != c1 ||
              memcmp(o + nn - 12, raw + n - 12, 12);
    for (size_t i = 0; !bad && i < wc; i++) bad = gg_rd32(wp2 + 4 * i) != words[i];
    for (int i = 0; !bad && i < c1; i++)
        bad = t1[i].tag != t2[i].tag || t1[i].len != t2[i].len || t1[i].flag != t2[i].flag ||
              (long)t2[i].off != (long)t1[i].off + shift || memcmp(raw + t1[i].off, o + t2[i].off, t1[i].len);
    if (bad) { free(o); return -1; }
    *out = o;
    *out_n = nn;
    return 0;
}

int gg_record_set_words(const uint8_t *raw, size_t n, const uint32_t *words, size_t wc, uint8_t **out, size_t *out_n) {
    const uint8_t *wp;
    size_t old;
    if (gg_record_words(raw, n, &wp, &old) < 0) return -1;
    if (old == wc) {
        size_t i = 0;
        while (i < wc && gg_rd32(wp + 4 * i) == words[i]) i++;
        if (i == wc) {
            *out = malloc(n ? n : 1);
            if (!*out) return -1;
            memcpy(*out, raw, n);
            *out_n = n;
            return 0;
        }
    }
    return set_words(raw, n, words, wc, out, out_n);
}

int gg_record_drop_words(const uint8_t *raw, size_t n, int (*drop)(uint32_t), uint8_t **out, size_t *out_n) {
    const uint8_t *wp;
    size_t wc;
    if (gg_record_words(raw, n, &wp, &wc) < 0) return -1;
    uint32_t *keep = malloc(sizeof(uint32_t) * (wc + 1));
    if (!keep) return -1;
    size_t k = 0;
    for (size_t i = 0; i < wc; i++) {
        uint32_t w = gg_rd32(wp + 4 * i);
        if (!drop(w)) keep[k++] = w;
    }
    int r = gg_record_set_words(raw, n, keep, k, out, out_n);
    free(keep);
    return r;
}

int gg_record_add_words(const uint8_t *raw, size_t n, const uint32_t *add, size_t na, uint8_t **out, size_t *out_n) {
    const uint8_t *wp;
    size_t wc;
    if (gg_record_words(raw, n, &wp, &wc) < 0 || gg_record_plate(raw, n, NULL) < 0) return -1;
    uint32_t *w = malloc(sizeof(uint32_t) * (wc + na + 1));
    if (!w) return -1;
    for (size_t i = 0; i < wc; i++) w[i] = gg_rd32(wp + 4 * i);
    size_t k = wc;
    for (size_t i = 0; i < na; i++) {
        int have = 0;
        for (size_t j = 0; j < wc && !have; j++) have = w[j] == add[i];   /* not in the record's own words */
        if (!have) w[k++] = add[i];
    }
    int r = gg_record_set_words(raw, n, w, k, out, out_n);
    free(w);
    return r;
}

/* ---- plates ---- */
const uint8_t GG_DONOR_BYTES[8] = {'S', 'A', 'V', ' ', ' ', 'G', 'A', 'R'};

static int is_placeholder(const uint8_t b8[8]) {
    int e = 8;
    while (e > 0 && (b8[e - 1] == ' ' || b8[e - 1] == 0)) e--;
    return e == 7 && !memcmp(b8, "BOB  RU", 7);
}

int gg_plate_text(const uint8_t b8[8], char out[12]) {
    out[0] = 0;
    if (is_placeholder(b8)) return 0;
    int e = 8;
    while (e > 0 && b8[e - 1] == 0) e--;
    char p[9];
    for (int i = 0; i < 8; i++) p[i] = i < e ? (char)b8[i] : ' ';
    p[8] = 0;
    for (int i = 0; i < 8; i++)
        if (!((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9') || p[i] == ' ')) return 0;
    if (!strcmp(p, "        ") && b8[7] != 0) { strcpy(out, "        "); return 1; }
    int l = 8;
    while (l > 0 && p[l - 1] == ' ') l--;
    if (!l) return 0;
    memcpy(out, p, l);
    out[l] = 0;
    return 1;
}

const char *gg_plate_state(const uint8_t b8[8]) {
    char t[12];
    if (is_placeholder(b8)) return "placeholder";
    return gg_plate_text(b8, t) ? "set" : NULL;
}

static int plate_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* plate_halves + plate_layout */
static int plate_layout(const char *text, uint8_t out[8], char *err, size_t err_sz) {
    char buf[64];
    size_t L = strlen(text);
    for (size_t i = 0; i < L; i++) if (!plate_char(text[i]) && text[i] != ' ') return gg_fail(err, err_sz, "plate_characters");
    if (L >= sizeof buf) return gg_fail(err, err_sz, "plate_too_long");
    strcpy(buf, text);
    if (L == 8 && buf[0] == ' ' && !strchr(buf + 1, ' ')) memmove(buf, buf + 1, 8);
    /* ([A-Z0-9]+)(?: +([A-Z0-9]+))? */
    char *s = buf;
    size_t a = 0;
    while (plate_char(s[a])) a++;
    if (!a) return gg_fail(err, err_sz, "bad_plate");
    char left[64], right[64];
    memcpy(left, s, a);
    left[a] = 0;
    right[0] = 0;
    int has_right = 0;
    if (s[a]) {
        size_t b = a;
        while (s[b] == ' ') b++;
        size_t c = b;
        while (plate_char(s[c])) c++;
        if (b == a || c == b || s[c]) return gg_fail(err, err_sz, "bad_plate");
        memcpy(right, s + b, c - b);
        right[c - b] = 0;
        has_right = 1;
    }
    if (!has_right) {
        size_t l = strlen(left);
        if (l > 8) return gg_fail(err, err_sz, "plate_too_long");
        if (l > 6) {
            memcpy(right, left + 3, l - 3);
            right[l - 3] = 0;
            left[3] = 0;
        } else {
            size_t cut = l > 3 ? l - 3 : 0;
            strcpy(right, left + cut);
            left[cut] = 0;
        }
        /* lengths checked below as plate_halves does */
        if (strlen(left) > 3 || strlen(right) > 3) {
            if (l > 6) goto layout;          /* PLATE BLOCK: returned before the length checks */
            return gg_fail(err, err_sz, "plate_too_long");
        }
    } else if (strlen(left) > 3 || strlen(right) > 3) {
        return gg_fail(err, err_sz, "plate_too_long");
    }
    if (!left[0] || (!strcmp(left, "BOB") && !strcmp(right, "RU"))) return gg_fail(err, err_sz, "bad_plate");
layout:
    if (strlen(right) > 3) {
        char cat[16];
        snprintf(cat, sizeof cat, "%s%s", left, right);
        size_t cl = strlen(cat);
        memset(out, ' ', 8);
        memcpy(out + 8 - cl, cat, cl);
    } else {
        memset(out, ' ', 8);
        memcpy(out, left, strlen(left));
        size_t rl = strlen(right);
        memcpy(out + 8 - rl, right, rl);
    }
    return 0;
}

int gg_plate_bytes(const char *text, int blank, uint8_t out[8], char *err, size_t err_sz) {
    if (!text) return gg_fail(err, err_sz, "bad_plate");
    size_t L = strlen(text);
    int spaces = L > 0;
    for (size_t i = 0; i < L; i++) if (text[i] != ' ') spaces = 0;
    if (spaces) {
        if (!blank) return gg_fail(err, err_sz, "experimental_only");
        memset(out, ' ', 8);
        return 0;
    }
    if (L == 8) {
        for (size_t i = 0; i < 8; i++) if (!plate_char(text[i]) && text[i] != ' ') return gg_fail(err, err_sz, "plate_characters");
        if (text[7] == ' ') return gg_fail(err, err_sz, "plate_ends_blank");
        /* text.split() == ['BOB', 'RU'] */
        char w1[9] = {0}, w2[9] = {0}, w3[9] = {0};
        if (sscanf(text, "%8s %8s %8s", w1, w2, w3) == 2 && !strcmp(w1, "BOB") && !strcmp(w2, "RU"))
            return gg_fail(err, err_sz, "bad_plate");
        memcpy(out, text, 8);
    } else if (plate_layout(text, out, err, err_sz) < 0) {
        return -1;
    }
    if (is_placeholder(out)) return gg_fail(err, err_sz, "bad_plate");
    return 0;
}

/* ---- builds as written (_record_raw_bytes) ---- */
static int drop_plate_word(uint32_t w) { return gg_plate_text_word(w); }
static int is_tracker_word(uint32_t w) { return w == 0xbcd8a25fu || w == 0x3a402c7eu; }

int gg_build_record(const gg_build_t *b, uint32_t spec_override, const uint8_t *plate, uint32_t footer, uint32_t key,
                    int number, uint8_t **out, size_t *out_n, uint32_t *crc, char *err, size_t err_sz) {
    uint8_t *raw = NULL;
    size_t n = 0;
    const uint8_t *pl = plate ? plate : GG_DONOR_BYTES;
    if (b->kind == 0) {
        size_t wc = b->n;
        if (!wc || wc > 0xffff) return gg_fail(err, err_sz, "verify_failed");
        n = 42 + 4 * wc + 12 + PLATE_LEN + 12;
        raw = calloc(1, n);
        if (!raw) return gg_fail(err, err_sz, "out of memory");
        gg_wr32(raw, (uint32_t)n);
        gg_wr32(raw + 8, 10);
        gg_wr32(raw + 12, 1);
        gg_wr32(raw + 16, spec_override ? spec_override : b->spec);
        gg_wr32(raw + 20, b->model);
        uint16_t num = 0;
        if (key) { num = (uint16_t)(((key >> 16) ^ key) & 0xffff); if (!num) num = 1; }
        raw[24] = (uint8_t)num;
        raw[25] = (uint8_t)(num >> 8);
        gg_wr32(raw + 26, 1);
        gg_wr32(raw + 30, (uint32_t)(4 * wc + 4));
        gg_wr32(raw + 34, 0);
        gg_wr32(raw + 38, (uint32_t)wc);
        for (size_t i = 0; i < wc; i++) gg_wr32(raw + 42 + 4 * i, b->words[i]);
        size_t p = 42 + 4 * wc;
        gg_wr32(raw + p, PLATE_TAG);
        gg_wr32(raw + p + 4, PLATE_LEN);
        gg_wr32(raw + p + 8, 0);
        memcpy(raw + p + 12, pl, PLATE_LEN);
        gg_wr32(raw + p + 20, 0xffffffffu);
        gg_wr32(raw + p + 24, footer);
        gg_wr32(raw + p + 28, 0);
        size_t off;
        const uint8_t *wp;
        size_t wcc;
        if (gg_record_plate(raw, n, &off) != 0 || memcmp(raw + off, pl, 8) || gg_record_words(raw, n, &wp, &wcc) < 0 ||
            wcc != wc) {
            free(raw);
            return gg_fail(err, err_sz, "verify_failed");
        }
    } else {
        n = b->n;
        if (gg_crc32(b->bytes, n) != b->crc || n < 4 || gg_rd32(b->bytes) != n) return gg_fail(err, err_sz, "verify_failed");
        raw = malloc(n);
        if (!raw) return gg_fail(err, err_sz, "out of memory");
        memcpy(raw, b->bytes, n);
        if (spec_override) gg_wr32(raw + 16, spec_override);      /* _with_spec */
        size_t off;
        if (gg_record_plate(raw, n, &off) != 0) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
        memcpy(raw + off, pl, 8);
    }
    if (number >= 0) { raw[24] = (uint8_t)number; raw[25] = (uint8_t)(number >> 8); }
    if (plate && !(b->flags & 1)) {
        uint8_t *o;
        size_t on;
        if (gg_record_drop_words(raw, n, drop_plate_word, &o, &on) < 0) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
        free(raw);
        raw = o;
        n = on;
        size_t off;
        const uint8_t *wp;
        size_t wc;
        if (gg_record_plate(raw, n, &off) != 0 || memcmp(raw + off, plate, 8) || gg_record_words(raw, n, &wp, &wc) < 0) {
            free(raw);
            return gg_fail(err, err_sz, "verify_failed");
        }
        for (size_t i = 0; i < wc; i++)
            if (gg_plate_text_word(gg_rd32(wp + 4 * i))) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
    }
    const uint8_t *wp;
    size_t wc;
    if (gg_record_words(raw, n, &wp, &wc) == 0)
        for (size_t i = 0; i < wc; i++)
            if (is_tracker_word(gg_rd32(wp + 4 * i))) { free(raw); return gg_fail(err, err_sz, "verify_failed"); }
    *out = raw;
    *out_n = n;
    *crc = gg_crc32(raw, n);
    return 0;
}

/* ---- the record list ---- */
void gg_recs_free(gg_recs_t *rs) {
    for (size_t i = 0; i < rs->count; i++) { free(rs->r[i].raw); free(rs->r[i].data); }
    free(rs->r);
    memset(rs, 0, sizeof *rs);
}

int gg_recs(const uint8_t *t, size_t n, gg_recs_t *rs, char *err, size_t err_sz) {
    memset(rs, 0, sizeof *rs);
    rs->t = t;
    rs->n = n;
    if (g6_payload_span(t, n, GG_SEC_VEH, &rs->payload) < 0 || t[rs->payload.s] != '{' ||
        gj_member(t, n, rs->payload.s, K_RECORDS, &rs->list) != 0 || t[rs->list.s] != '[')
        return gg_fail(err, err_sz, "garage_layout");
    size_t cnt = 0;
    if (gj_array_len(t, n, rs->list.s, &cnt) < 0) return gg_fail(err, err_sz, "garage_layout");
    rs->r = calloc(cnt + 1, sizeof *rs->r);
    if (!rs->r) return gg_fail(err, err_sz, "out of memory");
    rs->count = cnt;
    rs->all_dicts_with_id = 1;
    size_t pos = rs->list.s + 1;
    for (size_t i = 0; i < cnt; i++) {
        gg_rec_t *r = &rs->r[i];
        if (gj_value(t, n, pos, &r->el) < 0) { gg_recs_free(rs); return gg_fail(err, err_sz, "garage_layout"); }
        gj_ws(t, n, r->el.e, &pos);
        pos++;                                   /* the comma or the closing bracket */
        if (t[r->el.s] != '{') { rs->all_dicts_with_id = 0; continue; }
        int nm = 0, have_id = 0, have_ver = 0, have_crc = 0, have_bytes = 0, other = 0;
        for (size_t m = 0;; m++) {
            gj_span k, val;
            int q = gj_member_n(t, n, r->el.s, m, &k, &val);
            if (q < 0) { gg_recs_free(rs); return gg_fail(err, err_sz, "garage_layout"); }
            if (q == 1) break;
            nm++;
            double dv;
            int isint;
            long long iv;
            if (k.e - k.s == 11 && !memcmp(t + k.s, K_REC_ID, 11)) {
                if (g6_tok_num(t, val, &dv, &isint, &iv) == 0 && isint && t[val.s] != '"') { r->id = iv; have_id = 1; }
                else have_id = -1;
            } else if (k.e - k.s == 11 && !memcmp(t + k.s, K_REC_VER, 11)) {
                if (g6_tok_num(t, val, &dv, &isint, &iv) == 0 && isint) { r->ver = iv; have_ver = 1; }
                else have_ver = -1;
            } else if (k.e - k.s == 11 && !memcmp(t + k.s, K_REC_CRC, 11)) {
                if (g6_tok_num(t, val, &dv, &isint, &iv) == 0 && isint) { r->crc = iv; have_crc = 1; r->crc_tok = val; }
                else have_crc = -1;
            } else if (k.e - k.s == 11 && !memcmp(t + k.s, K_REC_BYTES, 11)) {
                r->bytes_obj = val;
                have_bytes = 1;
            } else {
                other = 1;
            }
        }
        if (have_id != 1) rs->all_dicts_with_id = 0;
        r->has_id = have_id == 1;
        r->crc_signed = have_crc == 1 && r->crc < 0;
        /* the bytes as listed */
        if (have_bytes && t[r->bytes_obj.s] == '{') {
            gj_span ct, dt;
            int content_ok = gj_member(t, n, r->bytes_obj.s, "$content", &ct) == 0 && gj_tok_streq(t, ct, "char_array");
            if (gj_member(t, n, r->bytes_obj.s, "$data", &dt) == 0 && t[dt.s] == '[') {
                gj_span inner = {dt.s + 1, dt.e - 1};
                r->bytes_data = inner;
                long long *vals = NULL;
                size_t nv = 0;
                if (gg_ints(t, n, inner, &vals, &nv) == 0) {
                    int ok = 1;
                    r->data = malloc(nv + 1);
                    for (size_t b = 0; b < nv; b++) {
                        if (vals[b] < 0 || vals[b] > 255) ok = 0;
                        else r->data[b] = (uint8_t)vals[b];
                    }
                    r->data_n = nv;
                    r->data_ok = ok && content_ok;
                    free(vals);
                }
            }
        }
        r->ok_shape = nm == 4 && !other && have_id == 1 && have_ver == 1 && have_crc == 1 && have_bytes && r->ver == 1 &&
                      r->data_ok;
        if (r->ok_shape && gg_crc32(r->data, r->data_n) == ((uint32_t)r->crc & GG_M32)) {
            r->raw = malloc(r->data_n + 1);
            memcpy(r->raw, r->data, r->data_n);
            r->raw_n = r->data_n;
        }
    }
    return 0;
}

size_t gg_recs_by_id(const gg_recs_t *rs, uint32_t id, size_t *idx, size_t max) {
    size_t c = 0;
    for (size_t i = 0; i < rs->count; i++) {
        const gg_rec_t *r = &rs->r[i];
        if (r->has_id && ((uint32_t)r->id & GG_M32) == id) {
            if (c < max && idx) idx[c] = i;
            c++;
        }
    }
    return c;
}

long gg_recs_last_by_id(const gg_recs_t *rs, uint32_t id) {
    long last = -1;
    for (size_t i = 0; i < rs->count; i++)
        if (rs->r[i].has_id && ((uint32_t)rs->r[i].id & GG_M32) == id) last = (long)i;
    return last;
}
