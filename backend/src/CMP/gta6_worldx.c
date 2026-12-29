/* GTA VI World extras: radio track unlocks and The Vault Radio (radio.py), news articles read (newsapp.py).
 *
 * Port of Save Garage radio.py and newsapp.py (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with
 * the additional terms in its NOTICE; see GTA6-NOTICE.txt). Each flips a game-written value in place, the same length
 * or one byte shorter per row ("false" -> "true"), and every other byte of the section stays. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "gta6_worldx.h"

#define SCRIPT "$0x24d043f2"
#define INNER "$0x45a134ec"
#define RADIO_SEC 0x1ed95b5eu
#define NEWS_SEC 0x94038a79u
#define VCRR 0xa7e557a1u

static int wfail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

/* the member of the section's inner object: {SCRIPT: {"$0x<sec>": {INNER: {key: <value>}}}} */
static int inner_member(const uint8_t *t, size_t n, uint32_t sec, const char *key, gj_span *out) {
    gj_span a, b, c;
    char sk[16];
    snprintf(sk, sizeof sk, "$0x%08x", sec);
    if (gj_member(t, n, 0, SCRIPT, &a) != 0 || t[a.s] != '{') return -1;
    if (gj_member(t, n, a.s, sk, &b) != 0 || t[b.s] != '{') return -1;
    if (gj_member(t, n, b.s, INNER, &c) != 0 || t[c.s] != '{') return -1;
    return gj_member(t, n, c.s, key, out) == 0 ? 0 : -1;
}

/* ---------------------------------------------------------------- radio.py */
#define K_TRACKS "$0xbc15b440"
#define K_STATION "$0x3a1b32bb"
#define K_TRACK "$0x30712217"
#define K_ON "$0xfc48fc80"
#define K_STATIONS "$0x9628c93b"
static const char NO_STATION[] = "[{\"$0x3a1b32bb\":{\"$data\":\"0x00000000\"}}]";
static const char VAULT_ON[] = "[{\"$0x3a1b32bb\":{\"$data\":\"0x914c61b6\"}}]";

typedef struct { uint32_t station; int on; gj_span v; } track_t;

static int radio_rows(const uint8_t *t, size_t n, track_t **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    gj_span lst;
    if (inner_member(t, n, RADIO_SEC, K_TRACKS, &lst) < 0 || t[lst.s] != '[') return -1;
    size_t k = 0;
    if (gj_array_len(t, n, lst.s, &k) < 0) return -1;
    track_t *r = calloc(k + 1, sizeof *r);
    if (!r) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span el, st, tr, on, key;
        if (gj_array_n(t, n, lst.s, i, &el) != 0 || t[el.s] != '{') { free(r); return -1; }
        size_t m = 0;
        while (gj_member_n(t, n, el.s, m, &key, &on) == 0) m++;
        if (m != 3 || gj_member(t, n, el.s, K_STATION, &st) != 0 || gj_member(t, n, el.s, K_TRACK, &tr) != 0 ||
            gj_member(t, n, el.s, K_ON, &on) != 0) { free(r); return -1; }
        if (gj_tok_raw_eq(t, on, "true")) r[i].on = 1;
        else if (!gj_tok_raw_eq(t, on, "false")) { free(r); return -1; }
        if (gj_u32_hex(t, n, st.s, &r[i].station) != 0) { free(r); return -1; }
        uint32_t tid;
        if (gj_u32_hex(t, n, tr.s, &tid) != 0) { free(r); return -1; }
        r[i].v = on;
    }
    *out = r;
    *cnt = k;
    return 0;
}

int g6_radio_parse(const uint8_t *t, size_t n, gj_span obj, g6_radio_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '{') return wfail(err, err_sz, "bad_request");
    gj_span key, v;
    for (size_t m = 0; gj_member_n(t, n, obj.s, m, &key, &v) == 0; m++) {
        size_t kl = key.e - key.s;
        if (kl == 6 && !memcmp(t + key.s, "unlock", 6)) {
            if (gj_tok_streq(t, v, "music")) out->unlock = 1;
            else if (gj_tok_streq(t, v, "all")) out->unlock = 2;
            else if (!gj_tok_raw_eq(t, v, "null")) return wfail(err, err_sz, "bad_request");
        } else if (kl == 5 && !memcmp(t + key.s, "vault", 5)) {
            if (gj_tok_raw_eq(t, v, "true")) out->vault = 1;
            else if (!gj_tok_raw_eq(t, v, "false") && !gj_tok_raw_eq(t, v, "null")) return wfail(err, err_sz, "bad_request");
        } else {
            return wfail(err, err_sz, "bad_request");
        }
    }
    return 0;
}

int g6_radio_apply(gjsav_t *j, const g6_radio_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c->unlock && !c->vault) return 0;
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, RADIO_SEC, &t, &n, &idx, e2, sizeof e2) < 0) return wfail(err, err_sz, "layout_changed");
    track_t *rows;
    size_t nr;
    if (radio_rows(t, n, &rows, &nr) < 0) return wfail(err, err_sz, "layout_changed");
    int vault = 0;
    gj_span sv = {0, 0};
    if (c->vault) {
        if (inner_member(t, n, RADIO_SEC, K_STATIONS, &sv) < 0) { free(rows); return wfail(err, err_sz, "layout_changed"); }
        size_t len = sv.e - sv.s;
        if (len == sizeof NO_STATION - 1 && !memcmp(t + sv.s, NO_STATION, len)) vault = 1;
        else if (!(len == sizeof VAULT_ON - 1 && !memcmp(t + sv.s, VAULT_ON, len))) { free(rows); return wfail(err, err_sz, "layout_changed"); }
    }
    gj_edits ed;
    gj_edits_init(&ed);
    size_t picked = 0, talk = 0;
    for (size_t i = 0; c->unlock && i < nr; i++) {
        if (rows[i].on || (c->unlock == 1 && rows[i].station == VCRR)) continue;
        gj_edits_add(&ed, rows[i].v.s, rows[i].v.e, "true", 4);
        picked++;
        talk += rows[i].station == VCRR;
    }
    if (vault) gj_edits_add(&ed, sv.s, sv.e, VAULT_ON, sizeof VAULT_ON - 1);
    int rc = 0;
    if (picked || vault) {
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        if (gj_edits_apply(&ed, t, n, &t2, &n2) < 0) rc = wfail(err, err_sz, "verify_failed");
        if (!rc) {                                   /* read back: the same rows, exactly those now on */
            track_t *r2;
            size_t n2r;
            if (radio_rows(t2, n2, &r2, &n2r) < 0 || n2r != nr || n2 != n - picked) rc = wfail(err, err_sz, "verify_failed");
            for (size_t i = 0; !rc && i < nr; i++) {
                int want = rows[i].on || (c->unlock && !(c->unlock == 1 && rows[i].station == VCRR));
                if (r2[i].station != rows[i].station || r2[i].on != want) rc = wfail(err, err_sz, "verify_failed");
            }
            free(r2);
        }
        if (!rc) rc = gjsav_replace(j, idx, t2, n2, err, err_sz);
        free(t2);
        if (!rc && log) {
            if (picked) gj_buf_printf(log, "radio: Locked radio tracks unlocked: %zu (%zu talk)\n", picked - talk, talk);
            if (vault) gj_buf_puts(log, "radio: Radio station The Vault Radio unlocked\n");
        }
    }
    gj_edits_free(&ed);
    free(rows);
    return rc;
}

int g6_radio_inspect(const gjsav_t *jc, gj_buf *out) {
    gjsav_t *j = (gjsav_t *)jc;
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    track_t *rows = NULL;
    size_t nr = 0;
    if (g6_section(j, RADIO_SEC, &t, &n, &idx, e2, sizeof e2) < 0 || radio_rows(t, n, &rows, &nr) < 0) {
        gj_buf_puts(out, "{\"problem\":\"layout_changed\"}");
        return 0;
    }
    size_t music = 0, talk = 0;
    for (size_t i = 0; i < nr; i++) if (!rows[i].on) { if (rows[i].station == VCRR) talk++; else music++; }
    free(rows);
    gj_span sv;
    const char *state = "null";
    if (inner_member(t, n, RADIO_SEC, K_STATIONS, &sv) == 0) {
        size_t len = sv.e - sv.s;
        if (len == sizeof NO_STATION - 1 && !memcmp(t + sv.s, NO_STATION, len)) state = "\"off\"";
        else if (len == sizeof VAULT_ON - 1 && !memcmp(t + sv.s, VAULT_ON, len)) state = "\"on\"";
    }
    gj_buf_printf(out, "{\"problem\":null,\"rows\":%zu,\"lockedMusic\":%zu,\"lockedTalk\":%zu,\"vault\":%s}", nr, music, talk, state);
    return 0;
}

/* ---------------------------------------------------------------- newsapp.py */
#define K_ARTICLES "$0xfd98f03c"
#define K_ID "$0x4e58752b"
#define K_FLAGS "$0x6fe7bcc4"

/* the postFlags tokens of NewsArticleSaveData; -1 layout_changed */
static int news_rows(const uint8_t *t, size_t n, gj_span **out, int **flags, size_t *cnt) {
    *out = NULL;
    *flags = NULL;
    *cnt = 0;
    gj_span lst;
    if (inner_member(t, n, NEWS_SEC, K_ARTICLES, &lst) < 0 || t[lst.s] != '[') return -1;
    size_t k = 0;
    if (gj_array_len(t, n, lst.s, &k) < 0) return -1;
    gj_span *r = calloc(k + 1, sizeof *r);
    int *f = calloc(k + 1, sizeof *f);
    if (!r || !f) { free(r); free(f); return -1; }
    for (size_t i = 0; i < k; i++) {
        gj_span el, k0, v0, k1, v1, k2, v2;
        if (gj_array_n(t, n, lst.s, i, &el) != 0 || t[el.s] != '{' || gj_member_n(t, n, el.s, 0, &k0, &v0) != 0 ||
            gj_member_n(t, n, el.s, 1, &k1, &v1) != 0 || gj_member_n(t, n, el.s, 2, &k2, &v2) != 1 ||
            k0.e - k0.s != strlen(K_ID) || memcmp(t + k0.s, K_ID, strlen(K_ID)) ||
            k1.e - k1.s != strlen(K_FLAGS) || memcmp(t + k1.s, K_FLAGS, strlen(K_FLAGS))) {
            free(r); free(f);
            return -1;
        }
        if (gj_tok_raw_eq(t, v1, "0")) f[i] = 0;
        else if (gj_tok_raw_eq(t, v1, "1")) f[i] = 1;
        else { free(r); free(f); return -1; }
        r[i] = v1;
    }
    *out = r;
    *flags = f;
    *cnt = k;
    return 0;
}

int g6_news_parse(const uint8_t *t, size_t n, gj_span obj, g6_news_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '{') return wfail(err, err_sz, "bad_request");
    gj_span key, v;
    for (size_t m = 0; gj_member_n(t, n, obj.s, m, &key, &v) == 0; m++) {
        if (key.e - key.s == 4 && !memcmp(t + key.s, "read", 4)) {
            if (gj_tok_streq(t, v, "all")) out->read_all = 1;
            else if (!gj_tok_raw_eq(t, v, "null")) return wfail(err, err_sz, "bad_request");
        } else {
            return wfail(err, err_sz, "bad_request");
        }
    }
    return 0;
}

int g6_news_apply(gjsav_t *j, const g6_news_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c->read_all) return 0;
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    if (g6_section(j, NEWS_SEC, &t, &n, &idx, e2, sizeof e2) < 0) return wfail(err, err_sz, "layout_changed");
    gj_span *rows;
    int *flags;
    size_t nr;
    if (news_rows(t, n, &rows, &flags, &nr) < 0) return wfail(err, err_sz, "layout_changed");
    gj_edits ed;
    gj_edits_init(&ed);
    size_t picked = 0;
    for (size_t i = 0; i < nr; i++) if (!flags[i]) { gj_edits_add(&ed, rows[i].s, rows[i].e, "1", 1); picked++; }
    int rc = 0;
    if (picked) {
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        if (gj_edits_apply(&ed, t, n, &t2, &n2) < 0 || n2 != n) rc = wfail(err, err_sz, "verify_failed");
        if (!rc) {
            gj_span *r2;
            int *f2;
            size_t k2;
            if (news_rows(t2, n2, &r2, &f2, &k2) < 0 || k2 != nr) rc = wfail(err, err_sz, "verify_failed");
            else {
                for (size_t i = 0; i < k2 && !rc; i++) if (!f2[i]) rc = wfail(err, err_sz, "verify_failed");
                free(r2);
                free(f2);
            }
        }
        if (!rc) rc = gjsav_replace(j, idx, t2, n2, err, err_sz);
        free(t2);
        if (!rc && log) gj_buf_printf(log, "news: Unread news articles marked read: %zu\n", picked);
    }
    gj_edits_free(&ed);
    free(rows);
    free(flags);
    return rc;
}

int g6_news_inspect(const gjsav_t *jc, gj_buf *out) {
    gjsav_t *j = (gjsav_t *)jc;
    const uint8_t *t;
    size_t n, idx;
    char e2[96];
    gj_span *rows;
    int *flags;
    size_t nr;
    if (g6_section(j, NEWS_SEC, &t, &n, &idx, e2, sizeof e2) < 0 || news_rows(t, n, &rows, &flags, &nr) < 0) {
        gj_buf_puts(out, "{\"problem\":\"layout_changed\"}");
        return 0;
    }
    size_t unread = 0;
    for (size_t i = 0; i < nr; i++) unread += !flags[i];
    free(rows);
    free(flags);
    gj_buf_printf(out, "{\"problem\":null,\"articles\":%zu,\"unread\":%zu}", nr, unread);
    return 0;
}

/* ---------------------------------------------------------------- phonecontacts.py */
#define CON_SEC 0x96f1a1c3u                        /* ScriptCellphoneSim */
#define CON_SEC_E 0xe576e2f2u                      /* the contact and place list (CodeSaveBlock) */
#define CODE "$0x7a47cb05"
#define K_SIMS "$0x30aa3b16"
#define K_CONTACTS "$0x3c6eac0e"
#define K_SIMID "$0xdba48883"
#define K_CID "$0xd9cd190c"
#define K_TARGETS "$0x6c35465f"
#define K_SUGGESTED "$0x26ca8c5c"
#define K_E "$0xb75e2e50"
#define K_FLAGS_E "$0x67d26872"
#define K_OWNER_E "$0x8c060170"
static const uint32_t SIM_J = 0x87435872u, SIM_L = 0x1786051bu, SIM_N = 0x26a2b782u;
/* contact id, name, phones in the order game-written saves list them, an e576e2f2 row in game-written saves */
static const struct { uint32_t id; const char *name, *code; int erow; } CONTACTS[] = {
    {0x86199a43u, "Andrea", "jl", 1}, {0x7deb89e3u, "Andres", "jl", 1}, {0x3389fae9u, "Andy", "lj", 0},
    {0x961db1f5u, "Annabelle", "lj", 0}, {0x2068e5a2u, "Baelux", "lj", 1}, {0x6f1bac7bu, "Bailey", "l", 0},
    {0x518c336eu, "Beau Carson", "jl", 0}, {0x6daf447eu, "Billy", "jl", 0}, {0xe72af09fu, "Boobie", "lj", 1},
    {0x2913c629u, "Brian", "jl", 1}, {0x90f35b2fu, "Busybody neighbour", "j", 0}, {0xf7550e55u, "Cal", "jl", 1},
    {0x71075c50u, "Cesar Navarro", "jl", 0}, {0x3207d50cu, "Chester Fuller", "jl", 0}, {0xc0ba40aeu, "Dardan", "jl", 1},
    {0x715d2c95u, "Donnie", "j", 1}, {0xfdae3c8au, "Dook", "lj", 0}, {0x1fef187bu, "Drequan", "jl", 1},
    {0x7031448eu, "Dunk", "lj", 1}, {0xfe9b1ce8u, "Felipe", "jl", 0}, {0xf2280a84u, "Fleeca bank manager", "j", 0},
    {0x95087e36u, "Floyd Martin", "jl", 0}, {0x5e956827u, "Freddie", "jl", 0}, {0x0f450ed3u, "Giorgio", "jl", 1},
    {0x5adb2543u, "Gun store clerk", "j", 0}, {0xcf27ffc6u, "Gustavo Herrera", "jl", 0}, {0xdfa7f6e3u, "Joey", "j", 0},
    {0xdb158746u, "Karim", "lj", 1}, {0x1a9a4962u, "Kat", "jl", 1}, {0x77619651u, "Kenton", "j", 1},
    {0x246b6400u, "Kirk", "jl", 0}, {0x2b393413u, "Linda", "jl", 1}, {0x95fb24e0u, "Liz", "lj", 0},
    {0x4dc02cf9u, "Lucretia Law Group", "lj", 0}, {0x03a885e6u, "Mandy", "j", 0}, {0xb9c89aacu, "Mattia", "jl", 1},
    {0x0c5b75fbu, "Nate", "l", 1}, {0xd3d89735u, "Nicole", "jl", 0}, {0x7e6cb4b2u, "Petra Navarro", "jl", 0},
    {0xc43a13c2u, "RB Shaw", "lj", 1}, {0x24fb352au, "Raina", "n", 1}, {0xc71dbe0eu, "Randy", "lj", 1},
    {0x8576521bu, "Raul", "lj", 1}, {0x4840ca37u, "Roxy", "jl", 1}, {0xdbb4d5e2u, "Santino", "jl", 0},
    {0x6953fe3cu, "Smoke shop clerk", "lj", 0}, {0xf41887f3u, "Sparky", "jl", 0}, {0x909572ccu, "Tyrone", "lj", 1},
    {0x58197a18u, "Valentina", "lj", 1}, {0xe71c90bbu, "Vicki", "lj", 1}, {0x82e5b023u, "Wade Howard", "jl", 0},
    {0x01d27a98u, "Wyman", "jl", 1}, {0x3ef528feu, "Yolanda", "l", 0},
};
#define N_CONTACTS (sizeof CONTACTS / sizeof CONTACTS[0])
static int contact_index(uint32_t id) {
    for (size_t i = 0; i < N_CONTACTS; i++) if (CONTACTS[i].id == id) return (int)i;
    return -1;
}
static uint32_t sim_of(char c) { return c == 'j' ? SIM_J : c == 'l' ? SIM_L : SIM_N; }

typedef struct { uint32_t id; uint32_t sims[4]; int nsims, sug; gj_span row, targets; char keys[3][16]; } crow_t;
typedef struct { uint32_t key; long long flags, owner; gj_span row; char keys[3][16]; } erow_t;

static int int_tok(const uint8_t *t, gj_span v, long long *out) {
    size_t q = v.s;
    if (q < v.e && t[q] == '-') q++;
    if (q >= v.e) return -1;
    for (size_t z = q; z < v.e; z++) if (t[z] < '0' || t[z] > '9') return -1;
    return gj_i64(t, v, out);
}
/* {"$data":"0x%08x"} exactly: heistprep._id */
static int id_val(const uint8_t *t, size_t n, size_t s, uint32_t *out) {
    gj_span k, v, k2, v2;
    if (t[s] != '{' || gj_member_n(t, n, s, 0, &k, &v) != 0 || gj_member_n(t, n, s, 1, &k2, &v2) != 1) return -1;
    if (k.e - k.s != 5 || memcmp(t + k.s, "$data", 5) || v.e - v.s != 12 || memcmp(t + v.s, "\"0x", 3) || t[v.e - 1] != '"') return -1;
    uint32_t x = 0;
    for (size_t z = v.s + 3; z < v.e - 1; z++) {
        uint8_t c = t[z];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        x = x << 4 | (uint32_t)d;
    }
    *out = x;
    return 0;
}

/* three members, each key once among the expected ones; keys[] gets their order */
static int three_keys(const uint8_t *t, size_t n, size_t obj, const char *a, const char *b, const char *c, gj_span vals[3],
                      char keys[3][16]) {
    const char *want[3] = {a, b, c};
    int seen[3] = {0, 0, 0};
    gj_span k, v;
    size_t m = 0;
    for (; gj_member_n(t, n, obj, m, &k, &v) == 0; m++) {
        if (m >= 3) return -1;
        int w = -1;
        for (int q = 0; q < 3; q++) if ((size_t)(k.e - k.s) == strlen(want[q]) && !memcmp(t + k.s, want[q], strlen(want[q]))) w = q;
        if (w < 0 || seen[w]) return -1;
        seen[w] = 1;
        vals[w] = v;
        snprintf(keys[m], 16, "%s", want[w]);
    }
    return m == 3 ? 0 : -1;
}

static int contacts_read(const uint8_t *t, size_t n, gj_span *lst, crow_t **out, size_t *cnt, uint32_t phones[8], int *nph) {
    *out = NULL;
    *cnt = 0;
    *nph = 0;
    if (inner_member(t, n, CON_SEC, K_CONTACTS, lst) < 0 || t[lst->s] != '[') return -1;
    size_t k = 0;
    if (gj_array_len(t, n, lst->s, &k) < 0) return -1;
    crow_t *r = calloc(k + 1, sizeof *r);
    if (!r) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span el, vals[3];
        if (gj_array_n(t, n, lst->s, i, &el) != 0 || t[el.s] != '{' ||
            three_keys(t, n, el.s, K_CID, K_TARGETS, K_SUGGESTED, vals, r[i].keys) < 0) { free(r); return -1; }
        long long cid;
        if (int_tok(t, vals[0], &cid) < 0 || t[vals[1].s] != '[') { free(r); return -1; }
        r[i].id = (uint32_t)((unsigned long long)cid & 0xffffffffULL);
        size_t ns = 0;
        gj_array_len(t, n, vals[1].s, &ns);
        for (size_t q = 0; q < ns; q++) {
            gj_span sv;
            uint32_t x;
            if (gj_array_n(t, n, vals[1].s, q, &sv) != 0 || id_val(t, n, sv.s, &x) < 0) { free(r); return -1; }
            if (r[i].nsims < 4) r[i].sims[r[i].nsims] = x;
            r[i].nsims++;
        }
        if (gj_tok_raw_eq(t, vals[2], "true")) r[i].sug = 1;
        else if (!gj_tok_raw_eq(t, vals[2], "false")) { free(r); return -1; }
        r[i].row = el;
        r[i].targets = vals[1];
    }
    gj_span sims;
    if (inner_member(t, n, CON_SEC, K_SIMS, &sims) < 0 || t[sims.s] != '[') { free(r); return -1; }
    size_t ns = 0;
    gj_array_len(t, n, sims.s, &ns);
    for (size_t q = 0; q < ns; q++) {
        gj_span el, sid;
        uint32_t x;
        if (gj_array_n(t, n, sims.s, q, &el) != 0 || gj_member(t, n, el.s, K_SIMID, &sid) != 0 || id_val(t, n, sid.s, &x) < 0) { free(r); return -1; }
        if (*nph < 8) phones[(*nph)++] = x;
    }
    *out = r;
    *cnt = k;
    return 0;
}

static int erows_read(const uint8_t *t, size_t n, gj_span *lst, erow_t **out, size_t *cnt) {
    *out = NULL;
    *cnt = 0;
    gj_span a, b;
    char sk[16];
    snprintf(sk, sizeof sk, "$0x%08x", CON_SEC_E);
    if (gj_member(t, n, 0, CODE, &a) != 0 || t[a.s] != '{' || gj_member(t, n, a.s, sk, &b) != 0 || t[b.s] != '{' ||
        gj_member(t, n, b.s, K_E, lst) != 0 || t[lst->s] != '[') return -1;
    size_t k = 0;
    if (gj_array_len(t, n, lst->s, &k) < 0) return -1;
    erow_t *r = calloc(k + 1, sizeof *r);
    if (!r) return -1;
    for (size_t i = 0; i < k; i++) {
        gj_span el, vals[3];
        if (gj_array_n(t, n, lst->s, i, &el) != 0 || t[el.s] != '{' ||
            three_keys(t, n, el.s, "$key", K_FLAGS_E, K_OWNER_E, vals, r[i].keys) < 0) { free(r); return -1; }
        gj_span kv = vals[0];
        if (kv.e - kv.s != 12 || memcmp(t + kv.s, "\"0x", 3)) { free(r); return -1; }
        uint32_t x = 0;
        for (size_t z = kv.s + 3; z < kv.e - 1; z++) {
            uint8_t c = t[z];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) { free(r); return -1; }
            x = x << 4 | (uint32_t)d;
        }
        r[i].key = x;
        if (int_tok(t, vals[1], &r[i].flags) < 0 || int_tok(t, vals[2], &r[i].owner) < 0) { free(r); return -1; }
        r[i].row = el;
    }
    *out = r;
    *cnt = k;
    return 0;
}

static int phones_have(const char *code, const uint32_t *ph, int nph) {
    for (const char *c = code; *c; c++) {
        int ok = 0;
        for (int q = 0; q < nph; q++) ok |= ph[q] == sim_of(*c);
        if (!ok) return 0;
    }
    return 1;
}

/* 1 restore, 2 add, 0 not offered */
static int contact_offer(size_t ci, const crow_t *rows, size_t nr, const uint32_t *ph, int nph) {
    if (!phones_have(CONTACTS[ci].code, ph, nph)) return 0;
    for (size_t i = 0; i < nr; i++) if (rows[i].id == CONTACTS[ci].id) return rows[i].nsims ? 0 : 1;
    return 2;
}

static int hex_list(const uint8_t *t, size_t n, gj_span v, uint32_t *out, size_t cap, size_t *cnt) {
    *cnt = 0;
    if (gj_tok_raw_eq(t, v, "null")) return 0;
    if (t[v.s] != '[') return -1;
    size_t k = 0;
    gj_array_len(t, n, v.s, &k);
    for (size_t i = 0; i < k; i++) {
        gj_span e;
        char buf[24];
        if (gj_array_n(t, n, v.s, i, &e) != 0 || !gj_tok_is_string(t, e) || gj_tok_str(t, e, buf, sizeof buf) < 0) return -1;
        char *end;
        const char *p = buf;
        if (!*p) return -1;
        unsigned long long x = strtoull(p, &end, 16);
        if (*end || x > 0xffffffffULL) return -1;
        for (size_t q = 0; q < *cnt; q++) if (out[q] == (uint32_t)x) return -1;
        if (*cnt >= cap) return -1;
        out[(*cnt)++] = (uint32_t)x;
    }
    return 0;
}

int g6_contacts_parse(const uint8_t *t, size_t n, gj_span obj, g6_contacts_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '{') return wfail(err, err_sz, "bad_request");
    gj_span key, v;
    for (size_t m = 0; gj_member_n(t, n, obj.s, m, &key, &v) == 0; m++) {
        size_t kl = key.e - key.s;
        if (kl == 7 && !memcmp(t + key.s, "restore", 7)) {
            if (hex_list(t, n, v, out->restore, 64, &out->n_restore) < 0) return wfail(err, err_sz, "bad_request");
        } else if (kl == 3 && !memcmp(t + key.s, "add", 3)) {
            if (hex_list(t, n, v, out->add, 64, &out->n_add) < 0) return wfail(err, err_sz, "bad_request");
        } else {
            return wfail(err, err_sz, "bad_request");
        }
    }
    for (size_t i = 0; i < out->n_restore; i++)
        for (size_t q = 0; q < out->n_add; q++) if (out->restore[i] == out->add[q]) return wfail(err, err_sz, "bad_request");
    for (size_t i = 0; i < out->n_restore + out->n_add; i++) {
        uint32_t id = i < out->n_restore ? out->restore[i] : out->add[i - out->n_restore];
        if (contact_index(id) < 0) {
            if (err && err_sz) snprintf(err, err_sz, "unknown_contact: %08x", id);
            return -1;
        }
    }
    return 0;
}

static void targets_txt(gj_buf *b, const char *code) {
    gj_buf_putc(b, '[');
    for (const char *c = code; *c; c++) gj_buf_printf(b, "%s{\"$data\":\"0x%08x\"}", c == code ? "" : ",", sim_of(*c));
    gj_buf_putc(b, ']');
}

static int cmp_u32_(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

int g6_contacts_apply(gjsav_t *j, const g6_contacts_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (!c->n_restore && !c->n_add) return 0;
    const uint8_t *t, *e;
    size_t n, ne, ti, ei;
    char e2[96];
    if (g6_section(j, CON_SEC, &t, &n, &ti, e2, sizeof e2) < 0 || g6_section(j, CON_SEC_E, &e, &ne, &ei, e2, sizeof e2) < 0)
        return wfail(err, err_sz, "layout_changed");
    gj_span lst, elst;
    crow_t *rows = NULL;
    erow_t *erows = NULL;
    size_t nr = 0, nre = 0;
    uint32_t ph[8];
    int nph = 0, rc = 0;
    if (contacts_read(t, n, &lst, &rows, &nr, ph, &nph) < 0) return wfail(err, err_sz, "layout_changed");
    /* read(): offered only when the save shows every phone, and restore / add by the row's state */
    if (erows_read(e, ne, &elst, &erows, &nre) < 0) { free(rows); return wfail(err, err_sz, "layout_changed"); }
    for (size_t i = 0; i < c->n_restore && !rc; i++)
        if (contact_offer((size_t)contact_index(c->restore[i]), rows, nr, ph, nph) != 1) {
            snprintf(err, err_sz, "contact_not_offered: %08x", c->restore[i]);
            rc = -1;
        }
    for (size_t i = 0; i < c->n_add && !rc; i++)
        if (contact_offer((size_t)contact_index(c->add[i]), rows, nr, ph, nph) != 2) {
            snprintf(err, err_sz, "contact_not_offered: %08x", c->add[i]);
            rc = -1;
        }
    for (size_t i = 1; i < nr && !rc; i++)
        for (int q = 0; q < 3; q++) if (strcmp(rows[i].keys[q], rows[0].keys[q])) { rc = wfail(err, err_sz, "layout_changed"); break; }
    if (!rc && !nr) rc = wfail(err, err_sz, "layout_changed");   /* the key order comes from the rows */
    gj_edits ed;
    gj_edits_init(&ed);
    gj_buf b;
    gj_buf_init(&b);
    if (!rc && c->n_add) {                                         /* new rows at the end, in the save's key order */
        for (size_t i = 0; i < c->n_add; i++) {
            const char *code = CONTACTS[contact_index(c->add[i])].code;
            gj_buf_putc(&b, ',');
            gj_buf_putc(&b, '{');
            for (int q = 0; q < 3; q++) {
                gj_buf_printf(&b, "%s\"%s\":", q ? "," : "", rows[0].keys[q]);
                if (!strcmp(rows[0].keys[q], K_CID)) gj_buf_printf(&b, "%d", (int32_t)c->add[i]);
                else if (!strcmp(rows[0].keys[q], K_TARGETS)) targets_txt(&b, code);
                else gj_buf_puts(&b, "false");
            }
            gj_buf_putc(&b, '}');
        }
        size_t end = rows[nr - 1].row.e;
        gj_edits_add(&ed, end, end, b.data, b.len);
    }
    for (size_t i = 0; i < c->n_restore && !rc; i++) {
        const crow_t *r = NULL;
        for (size_t q = 0; q < nr; q++) if (rows[q].id == c->restore[i]) r = &rows[q];
        if (!r || r->targets.e - r->targets.s != 2) { rc = wfail(err, err_sz, "layout_changed"); break; }
        gj_buf tb;
        gj_buf_init(&tb);
        targets_txt(&tb, CONTACTS[contact_index(c->restore[i])].code);
        gj_edits_add(&ed, r->targets.s, r->targets.e, tb.data, tb.len);
        gj_buf_free(&tb);
    }
    uint8_t *t2 = NULL, *e3 = NULL;
    size_t n2 = 0, n3 = 0;
    if (!rc && gj_edits_apply(&ed, t, n, &t2, &n2) < 0) rc = wfail(err, err_sz, "verify_failed");
    gj_edits_free(&ed);
    gj_buf_free(&b);
    /* e576e2f2: a row for each added contact that has one in game-written saves, at its sorted place */
    if (!rc) {
        for (size_t i = 1; i < nre && !rc; i++) if (erows[i].key <= erows[i - 1].key) rc = wfail(err, err_sz, "layout_changed");
        for (size_t i = 1; i < nre && !rc; i++)
            for (int q = 0; q < 3; q++) if (strcmp(erows[i].keys[q], erows[0].keys[q])) { rc = wfail(err, err_sz, "layout_changed"); break; }
    }
    uint32_t newe[64];
    size_t nnew = 0;
    for (size_t i = 0; i < c->n_add && !rc; i++) {
        int ci = contact_index(c->add[i]);
        if (!CONTACTS[ci].erow) continue;
        int have = 0;
        for (size_t q = 0; q < nre; q++) have |= erows[q].key == c->add[i];
        if (!have) newe[nnew++] = c->add[i];
    }
    qsort(newe, nnew, sizeof newe[0], cmp_u32_);
    gj_edits ee;
    gj_edits_init(&ee);
    for (size_t i = 0; i < nnew && !rc; i++) {
        gj_buf rb;
        gj_buf_init(&rb);
        const char *ko[3] = {"$key", K_FLAGS_E, K_OWNER_E};
        gj_buf_putc(&rb, '{');
        for (int q = 0; q < 3; q++) {
            const char *k = nre ? erows[0].keys[q] : ko[q];
            gj_buf_printf(&rb, "%s\"%s\":", q ? "," : "", k);
            if (!strcmp(k, "$key")) gj_buf_printf(&rb, "\"0x%08x\"", newe[i]);
            else if (!strcmp(k, K_FLAGS_E)) gj_buf_puts(&rb, "1");
            else gj_buf_puts(&rb, "2");
        }
        gj_buf_putc(&rb, '}');
        size_t at = 0;
        while (at < nre && erows[at].key < newe[i]) at++;
        if (!nre) gj_edits_add(&ee, elst.s + 1, elst.s + 1, rb.data, rb.len);
        else if (at < nre) { gj_buf_putc(&rb, ','); gj_edits_add(&ee, erows[at].row.s, erows[at].row.s, rb.data, rb.len); }
        else {
            gj_buf nb2;
            gj_buf_init(&nb2);
            gj_buf_putc(&nb2, ',');
            gj_buf_put(&nb2, rb.data, rb.len);
            gj_edits_add(&ee, erows[nre - 1].row.e, erows[nre - 1].row.e, nb2.data, nb2.len);
            gj_buf_free(&nb2);
        }
        gj_buf_free(&rb);
    }
    if (!rc && gj_edits_apply(&ee, e, ne, &e3, &n3) < 0) rc = wfail(err, err_sz, "verify_failed");
    gj_edits_free(&ee);
    /* read back: the contacts as planned, the e576e2f2 rows sorted with the new ones */
    if (!rc) {
        gj_span l2;
        crow_t *r2 = NULL;
        size_t k2 = 0;
        uint32_t ph2[8];
        int np2;
        if (contacts_read(t2, n2, &l2, &r2, &k2, ph2, &np2) < 0 || k2 != nr + c->n_add) rc = wfail(err, err_sz, "verify_failed");
        for (size_t i = 0; !rc && i < k2; i++) {
            uint32_t want = i < nr ? rows[i].id : c->add[i - nr];
            if (r2[i].id != want) rc = wfail(err, err_sz, "verify_failed");
        }
        free(r2);
        gj_span el2;
        erow_t *er2 = NULL;
        size_t ke = 0;
        if (!rc && (erows_read(e3, n3, &el2, &er2, &ke) < 0 || ke != nre + nnew)) rc = wfail(err, err_sz, "verify_failed");
        for (size_t i = 1; !rc && i < ke; i++) if (er2[i].key <= er2[i - 1].key) rc = wfail(err, err_sz, "verify_failed");
        free(er2);
    }
    if (!rc) rc = gjsav_replace(j, ti, t2, n2, err, err_sz);
    if (!rc && nnew) rc = gjsav_replace(j, ei, e3, n3, err, err_sz);
    if (!rc && log) {
        for (size_t i = 0; i < c->n_restore; i++) gj_buf_printf(log, "contacts: %s put back on the phones\n", CONTACTS[contact_index(c->restore[i])].name);
        for (size_t i = 0; i < c->n_add; i++) gj_buf_printf(log, "contacts: %s added\n", CONTACTS[contact_index(c->add[i])].name);
    }
    free(t2);
    free(e3);
    free(rows);
    free(erows);
    return rc;
}

int g6_contacts_inspect(const gjsav_t *jc, gj_buf *out) {
    gjsav_t *j = (gjsav_t *)jc;
    const uint8_t *t;
    size_t n, ti;
    char e2[96];
    gj_span lst;
    crow_t *rows = NULL;
    size_t nr = 0;
    uint32_t ph[8];
    int nph = 0;
    if (g6_section(j, CON_SEC, &t, &n, &ti, e2, sizeof e2) < 0 || contacts_read(t, n, &lst, &rows, &nr, ph, &nph) < 0) {
        gj_buf_puts(out, "{\"problem\":\"layout_changed\",\"restore\":[],\"add\":[]}");
        return 0;
    }
    gj_buf_puts(out, "{\"problem\":null");
    for (int kind = 1; kind <= 2; kind++) {
        gj_buf_puts(out, kind == 1 ? ",\"restore\":[" : ",\"add\":[");
        int f = 1;
        for (size_t ci = 0; ci < N_CONTACTS; ci++) {
            if (contact_offer(ci, rows, nr, ph, nph) != kind) continue;
            gj_buf_printf(out, "%s{\"id\":\"%08x\",\"name\":\"%s\",\"phones\":\"%s\"}", f ? "" : ",", CONTACTS[ci].id, CONTACTS[ci].name,
                          CONTACTS[ci].code);
            f = 0;
        }
        gj_buf_puts(out, "]");
    }
    gj_buf_puts(out, "}");
    free(rows);
    return 0;
}

/* ---------------------------------------------------------------- teleport.py ({'spot': id})
 * Where the player loads in: PlayerPed (code block e528fe31) Position and ScriptInitialSpawn (ec2a7ce9)
 * LastSavePosition, both set to a spot's x/y/z ('%.6f', in place). The map marker and custom positions need the ground
 * grid (ui/map/ground.bin.gz, 20 MB unpacked): not ported, refused. */
typedef struct { const char *id, *area, *label, *kind; double x, y, z; } tp_spot_t;
#include "gta6_teleport_data.inc"
#define TP_PED 0xe528fe31u
#define TP_SPAWN 0xec2a7ce9u
#define K_MODEL "$0x4e97df33"
#define K_POS "$0x0c928991"
#define K_SPAWN_DATA "$0xdee94c27"
#define K_LAST_POS "$0x2118c848"
#define K_LAST_CHAR "$0x72f469e2"

/* the {$x,$y,$z} object's three value spans (exactly those keys) */
static int xyz(const uint8_t *t, size_t n, size_t obj, gj_span v[3]) {
    gj_span vals[3];
    char keys[3][16];
    if (t[obj] != '{' || three_keys(t, n, obj, "$x", "$y", "$z", vals, keys) < 0) return -1;
    for (int q = 0; q < 3; q++) v[q] = vals[q];
    return 0;
}

static int tp_state(gjsav_t *j, const uint8_t **pt, size_t *pn, size_t *pi, gj_span pv[3], const uint8_t **st, size_t *sn,
                    size_t *si, gj_span sv[3], uint32_t *who, char *err, size_t err_sz) {
    char e2[96];
    if (g6_section(j, TP_PED, pt, pn, pi, e2, sizeof e2) < 0 || g6_section(j, TP_SPAWN, st, sn, si, e2, sizeof e2) < 0)
        return wfail(err, err_sz, "layout_changed");
    gj_span a, b, m, pos, c, d, e, f, lc, lp;
    char pk[16], sk[16];
    snprintf(pk, sizeof pk, "$0x%08x", TP_PED);
    snprintf(sk, sizeof sk, "$0x%08x", TP_SPAWN);
    const uint8_t *t = *pt, *u = *st;
    size_t n = *pn, un = *sn;
    if (gj_member(t, n, 0, CODE, &a) != 0 || gj_member(t, n, a.s, pk, &b) != 0 || gj_member(t, n, b.s, K_MODEL, &m) != 0 ||
        gj_member(t, n, b.s, K_POS, &pos) != 0 || xyz(t, n, pos.s, pv) < 0)
        return wfail(err, err_sz, "layout_changed");
    if (gj_member(u, un, 0, SCRIPT, &c) != 0 || gj_member(u, un, c.s, sk, &d) != 0 || gj_member(u, un, d.s, INNER, &e) != 0 ||
        gj_member(u, un, e.s, K_SPAWN_DATA, &f) != 0 || gj_member(u, un, f.s, K_LAST_CHAR, &lc) != 0 ||
        gj_member(u, un, f.s, K_LAST_POS, &lp) != 0 || xyz(u, un, lp.s, sv) < 0)
        return wfail(err, err_sz, "layout_changed");
    long long model, last;
    if (int_tok(t, m, &model) < 0 || int_tok(u, lc, &last) < 0) return wfail(err, err_sz, "layout_changed");
    uint32_t mo = (uint32_t)((unsigned long long)model & 0xffffffffULL), la = (uint32_t)((unsigned long long)last & 0xffffffffULL);
    double px[3];
    for (int q = 0; q < 3; q++) {
        char buf[48];
        size_t l = pv[q].e - pv[q].s;
        if (l >= sizeof buf) return wfail(err, err_sz, "layout_changed");
        memcpy(buf, t + pv[q].s, l);
        buf[l] = 0;
        char *end;
        px[q] = strtod(buf, &end);
        if (*end) return wfail(err, err_sz, "layout_changed");
    }
    if (!mo || (px[0] == 0 && px[1] == 0 && px[2] == 0)) return wfail(err, err_sz, "teleport_no_player");
    if ((mo != g6_joaat("player_lucia") && mo != g6_joaat("player_jason")) || mo != la) return wfail(err, err_sz, "teleport_character");
    *who = mo;
    return 0;
}

int g6_teleport_parse(const uint8_t *t, size_t n, gj_span obj, g6_teleport_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    out->spot = -1;
    if (t[obj.s] != '{') return wfail(err, err_sz, "bad_request");
    gj_span key, v, k2, v2;
    if (gj_member_n(t, n, obj.s, 0, &key, &v) != 0 || gj_member_n(t, n, obj.s, 1, &k2, &v2) != 1) return wfail(err, err_sz, "bad_request");
    size_t kl = key.e - key.s;
    if (kl == 4 && !memcmp(t + key.s, "spot", 4)) {
        char id[48];
        if (!gj_tok_is_string(t, v) || gj_tok_str(t, v, id, sizeof id) < 0) return wfail(err, err_sz, "bad_request");
        for (size_t i = 0; i < sizeof TP_SPOTS / sizeof TP_SPOTS[0]; i++) if (!strcmp(TP_SPOTS[i].id, id)) out->spot = (int)i;
        if (out->spot < 0) return wfail(err, err_sz, "bad_request");
        return 0;
    }
    if ((kl == 6 && !memcmp(t + key.s, "marker", 6)) || (kl == 6 && !memcmp(t + key.s, "custom", 6)))
        return wfail(err, err_sz, "not_offered: a map marker or custom position needs the ground grid, not ported yet");
    return wfail(err, err_sz, "bad_request");
}

int g6_teleport_apply(gjsav_t *j, const g6_teleport_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (c->spot < 0) return 0;
    const tp_spot_t *sp = &TP_SPOTS[c->spot];
    const uint8_t *pt, *st;
    size_t pn, pi, sn, si;
    gj_span pv[3], sv[3];
    uint32_t who;
    if (tp_state(j, &pt, &pn, &pi, pv, &st, &sn, &si, sv, &who, err, err_sz) < 0) return -1;
    char tok[3][48];
    snprintf(tok[0], sizeof tok[0], "%.6f", sp->x + 0.0);
    snprintf(tok[1], sizeof tok[1], "%.6f", sp->y + 0.0);
    snprintf(tok[2], sizeof tok[2], "%.6f", sp->z + 0.0);
    int same = 1;
    for (int q = 0; q < 3; q++) {
        size_t l = strlen(tok[q]);
        same &= (size_t)(pv[q].e - pv[q].s) == l && !memcmp(pt + pv[q].s, tok[q], l);
        same &= (size_t)(sv[q].e - sv[q].s) == l && !memcmp(st + sv[q].s, tok[q], l);
    }
    if (same) return 0;
    for (int which = 0; which < 2; which++) {
        const uint8_t *t = which ? st : pt;
        size_t n = which ? sn : pn, idx = which ? si : pi;
        gj_span *v = which ? sv : pv;
        gj_edits ed;
        gj_edits_init(&ed);
        for (int q = 0; q < 3; q++) gj_edits_add(&ed, v[q].s, v[q].e, tok[q], strlen(tok[q]));
        uint8_t *t2 = NULL;
        size_t n2 = 0;
        int r = gj_edits_apply(&ed, t, n, &t2, &n2);
        gj_edits_free(&ed);
        if (r < 0 || gjsav_replace(j, idx, t2, n2, err, err_sz) < 0) { free(t2); return r < 0 ? wfail(err, err_sz, "verify_failed") : -1; }
        free(t2);
        if (!which) {                                 /* the spawn section's spans hold: it is another section */
            if (g6_section(j, TP_SPAWN, &st, &sn, &si, NULL, 0) < 0) return wfail(err, err_sz, "verify_failed");
        }
    }
    uint32_t who2;
    if (tp_state(j, &pt, &pn, &pi, pv, &st, &sn, &si, sv, &who2, err, err_sz) < 0 || who2 != who) return wfail(err, err_sz, "verify_failed");
    for (int q = 0; q < 3; q++) {
        size_t l = strlen(tok[q]);
        if ((size_t)(pv[q].e - pv[q].s) != l || memcmp(pt + pv[q].s, tok[q], l) || (size_t)(sv[q].e - sv[q].s) != l ||
            memcmp(st + sv[q].s, tok[q], l))
            return wfail(err, err_sz, "verify_failed");
    }
    if (log) gj_buf_printf(log, "teleport: Load-in position: %s, %s (%.1f, %.1f, %.1f)\n", sp->area, sp->label, sp->x, sp->y, sp->z);
    return 0;
}

/* the spots, and where the save loads in */
int g6_teleport_inspect(const gjsav_t *jc, gj_buf *out) {
    gjsav_t *j = (gjsav_t *)jc;
    const uint8_t *pt, *st;
    size_t pn, pi, sn, si;
    gj_span pv[3], sv[3];
    uint32_t who;
    char e2[96];
    gj_buf_puts(out, "{\"problem\":");
    if (tp_state(j, &pt, &pn, &pi, pv, &st, &sn, &si, sv, &who, e2, sizeof e2) < 0) {
        gj_buf_putc(out, '"');
        gj_buf_esc(out, e2);
        gj_buf_puts(out, "\"");
    } else {
        gj_buf_printf(out, "null,\"character\":\"%s\",\"position\":[", who == g6_joaat("player_lucia") ? "lucia" : "jason");
        for (int q = 0; q < 3; q++) {
            if (q) gj_buf_putc(out, ',');
            gj_buf_put(out, st + sv[q].s, sv[q].e - sv[q].s);
        }
        gj_buf_puts(out, "]");
    }
    gj_buf_puts(out, ",\"spots\":[");
    for (size_t i = 0; i < sizeof TP_SPOTS / sizeof TP_SPOTS[0]; i++)
        gj_buf_printf(out, "%s{\"id\":\"%s\",\"area\":\"%s\",\"label\":\"%s\",\"kind\":\"%s\",\"z\":%.1f}", i ? "," : "", TP_SPOTS[i].id,
                      TP_SPOTS[i].area, TP_SPOTS[i].label, TP_SPOTS[i].kind, TP_SPOTS[i].z);
    gj_buf_puts(out, "]}");
    return 0;
}
