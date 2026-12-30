/* Character looks for GTA VI story saves: another character's face, hair, body and clothes on Lucia or Jason, and
 * their own look back.
 *
 * Port of Save Garage charlooks.py (records, reskin, worn_for, cache_for, extras, plan, now, apply), with the parts of
 * barber.py it uses (Copyright (C) 2026 NotHGM / Save Garage contributors, GNU GPL v3 with the additional terms in its
 * NOTICE; see GTA6-NOTICE.txt). Every look's kits, its worn pieces, its render-cache entries and the classification of
 * every kit come from Save Garage's own tables and functions, evaluated by tools/gen_looks.py into gta6_looks_blob.inc;
 * this file is the part that reads and writes the save.
 *
 * Section 9653b39d (PlayerSavedOutfits): one entry per character ($key joaat player_lucia / player_jason) with its
 * records ($0x05d6ce7c: {"$key":"0x<slot>","$0xfb5bb20d":[kit,...]}), the worn record 9d26590d, the render cache
 * $0xcabbe057 and the two outfit pointers. Records are rewritten as kit lists; nothing else is re-serialised. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gta6_internal.h"
#include "miniz_tinfl.h"
#include "gta6_looks_blob.inc"
#include "gta6_bodysliders.inc"

#define SEC_LOOKS 0x9653b39dU
#define SEC_INV 0xd3f59a5eU
#define K_OUTFITS "$0x32fe6867"
#define K_SAVED "$0x05d6ce7c"
#define K_KITS "$0xfb5bb20d"
#define K_ACTIVE "$0x6a7e136d"
#define K_LAST "$0x8272bc03"
#define K_CACHE "$0xcabbe057"
#define WORN 0x9d26590dU
#define BASE 0x44e21c90U
#define CACHE_A 12
#define CACHE_B 10
#define CACHE_N 23
#define NONE_IDX 0xffffffffU

static const uint32_t OUTFIT_KEY[2] = {3495461279U, 120274932U};
static const uint32_t OUTFIT_SLOTS[11] = {0x563e915aU, 0x6d89bedcU, 0x880274e1U, 0x9c0b9d3bU, 0x9dc7a0b3U, 0xa1205245U,
                                          0xb8a05664U, 0xca6379eaU, 0xe251a9c6U, 0xfd375f91U, 0xfefd631dU};
static const char *const WHO[2] = {"lucia", "jason"};
static const char EMPTY_ENTRY[] =
    "{\"$0x65121749\":{\"$data\":\"0x00000000\"},\"$0x080eec39\":{\"$data\":\"0x00000000\"},\"$0xebacf18c\":[],"
    "\"$0xb53667be\":{\"$data\":\"0x00000000\"},\"$0x5ecf9331\":{\"$data\":\"0x00000000\"},\"$0xc4d75d79\":255,"
    "\"$0xf4fb3dec\":255,\"$0xab5d2a85\":255,\"$0xa41d353b\":15,\"$0xe13ebaf8\":{\"$data\":\"0x00000000\"},"
    "\"$0x12f85293\":[],\"$0x9a289423\":[]}";

/* roles (gen_looks.py ROLE_NAMES) */
enum { R_NONE, R_HEAD, R_EYES, R_EYECAPS, R_TEETH, R_BROWS, R_LASHES, R_OVERLAY, R_COMPLEXION, R_DECAL, R_HAIR,
       R_HAIRCOLOUR, R_HANDS, R_FEET, R_BUILD, R_SHAPE, R_TATTOO, R_BODYDECAL, R_SKINSET };
enum { G_NONE, G_FACE, G_HAIR, G_BODY, G_OUTFIT };
enum { K_NONE, K_STYLE, K_COLOUR, K_BEARD, K_BEARDCOLOUR, K_SHADE, K_BROWS, K_LASHES, K_OTHERCOLOUR };
enum { S_GAME, S_GEN, S_SAVE, S_STORY, S_OWN, S_COMMUNITY, S_PICK };
#define F_GEN 1u
#define F_CW 2u
#define F_CONFIRMED 4u
#define F_COMMUNITY 8u
#define F_FACEONLY 16u
#define F_SKINUNSURE 32u
#define F_TESTED 64u
#define F_PLAYERS 128u
#define F_RECIPE 256u
#define F_SAVE 512u
#define F_PEOPLE 1024u
/* look lists */
enum { L_FACE, L_HAIR, L_BODY, L_OUTFIT, L_WORN, L_LOOKED, L_ZONE, L_AFTER, L_PIECES, L_COUNT };

#define RB(r) (1u << (r))
#define SKIN_ROLES (RB(R_HANDS) | RB(R_FEET) | RB(R_COMPLEXION) | RB(R_OVERLAY) | RB(R_SKINSET))
#define KEEP_ROLES (RB(R_OVERLAY) | RB(R_EYECAPS) | RB(R_TEETH) | RB(R_DECAL) | RB(R_TATTOO))
#define OWN_ONE (RB(R_EYECAPS) | RB(R_TEETH))
#define KB(k) (1u << (k))
#define DOUBLED (KB(K_STYLE) | KB(K_COLOUR) | KB(K_BEARD))
static const uint32_t OWN_BARBER[2] = {0, KB(K_COLOUR) | KB(K_BEARDCOLOUR) | KB(K_SHADE)};
static const int GROOM_ROLE[4] = {R_NONE, R_BROWS, R_LASHES, R_OVERLAY};
static const int WORN_ROLES[2][13] = {
    {R_HEAD, R_EYES, R_HANDS, R_FEET, R_LASHES, R_HAIR, R_EYECAPS, R_TEETH, R_OVERLAY, R_DECAL, R_TATTOO, -1, -1},
    {R_HAIR, R_BROWS, R_FEET, R_HANDS, R_HEAD, R_EYES, R_BODYDECAL, R_LASHES, R_EYECAPS, R_TEETH, R_OVERLAY, R_DECAL, R_TATTOO}};
static const int ZONE_ROLES[2][10] = {
    {R_HEAD, R_EYES, R_HAIR, R_HANDS, R_FEET, R_LASHES, R_EYECAPS, R_TEETH, -1, -1},
    {R_HAIR, R_BROWS, R_HEAD, R_EYES, R_FEET, R_HANDS, R_BODYDECAL, R_LASHES, R_EYECAPS, R_TEETH}};

/* ---------------------------------------------------------------- the generated data */

typedef struct {
    uint32_t who, flags, src, id, name, about, model;
    uint32_t list[L_COUNT][2];
    uint32_t cc[2];
} preset_raw_t;

static struct {
    int ok;
    uint8_t *raw;
    uint32_t n_kits, n_cache, n_states, n_pairs, n_presets, n_cw, n_extra;
    const uint32_t *kits, *attr[2], *cidx, *coff, *ekit, *eoff, *states, *pkit, *cw;
    const uint16_t *pstate;
    const preset_raw_t *presets;
    const uint8_t *cblob, *eblob;
    const char *strings;
} LK;

static int looks_load(char *err, size_t err_sz) {
    if (LK.ok) return 0;
    uint8_t *raw = malloc(G6_LOOKS_RAW_LEN);
    if (!raw) { snprintf(err, err_sz, "out of memory"); return -1; }
    size_t got = tinfl_decompress_mem_to_mem(raw, G6_LOOKS_RAW_LEN, G6_LOOKS_Z, G6_LOOKS_Z_LEN, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (got != G6_LOOKS_RAW_LEN || memcmp(raw, "G6LK", 4)) {
        free(raw);
        snprintf(err, err_sz, "looks data damaged");
        return -1;
    }
    const uint32_t *u = (const uint32_t *)(raw + 4);
    if (u[0] != 1) { free(raw); snprintf(err, err_sz, "looks data version"); return -1; }
    LK.n_kits = u[1]; LK.n_cache = u[2]; LK.n_states = u[3]; LK.n_pairs = u[4];
    LK.n_presets = u[5]; LK.n_cw = u[6]; LK.n_extra = u[7];
    const uint32_t *p = u + 8;
    LK.kits = p; p += LK.n_kits;
    LK.attr[0] = p; p += LK.n_kits;
    LK.attr[1] = p; p += LK.n_kits;
    LK.cidx = p; p += LK.n_kits;
    LK.coff = p; p += LK.n_cache + 1;
    LK.ekit = p; p += LK.n_extra;
    LK.eoff = p; p += LK.n_extra + 1;
    LK.states = p; p += LK.n_states;
    LK.pkit = p; p += LK.n_pairs;
    LK.pstate = (const uint16_t *)p;
    p = (const uint32_t *)((const uint8_t *)p + ((LK.n_pairs * 2 + 3) & ~3u));
    LK.presets = (const preset_raw_t *)p; p += LK.n_presets * (sizeof(preset_raw_t) / 4);
    LK.cw = p; p += LK.n_cw * 4;
    uint32_t cblen = p[0], eblen = p[1], slen = p[2];
    p += 3;
    LK.cblob = (const uint8_t *)p;
    LK.eblob = LK.cblob + ((cblen + 3) & ~3u);
    LK.strings = (const char *)(LK.eblob + ((eblen + 3) & ~3u));
    if ((const uint8_t *)LK.strings + slen > raw + G6_LOOKS_RAW_LEN) {
        free(raw);
        snprintf(err, err_sz, "looks data damaged");
        return -1;
    }
    LK.raw = raw;
    LK.ok = 1;
    return 0;
}

static int kit_index(uint32_t kit) {
    size_t lo = 0, hi = LK.n_kits;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (LK.kits[mid] < kit) lo = mid + 1;
        else hi = mid;
    }
    return lo < LK.n_kits && LK.kits[lo] == kit ? (int)lo : -1;
}

static uint32_t ka(int who, uint32_t kit) {
    int i = kit_index(kit);
    return i < 0 ? 0 : LK.attr[who][i];
}

#define A_OWNROLE(a) ((a) & 31u)
#define A_ROLE(a) (((a) >> 5) & 31u)
#define A_GROUP(a) (((a) >> 10) & 3u)
#define A_GROOM(a) (((a) >> 12) & 3u)
#define A_BKIND(a) (((a) >> 14) & 15u)
#define A_SHOPPIERCE(a) (((a) >> 18) & 1u)
#define A_STYLEKIT(a) (((a) >> 19) & 1u)
#define A_SHSTYLE(a) (((a) >> 20) & 1u)
#define A_PRESETGROUP(a) (((a) >> 21) & 3u)
#define A_WORNKITS(a) (((a) >> 23) & 1u)
#define A_PIECEKITS(a) (((a) >> 24) & 1u)
#define A_CWCACHE(a) (((a) >> 25) & 1u)
#define A_KEEPKITS(a) (((a) >> 26) & 1u)
#define A_OWNKEEP(a) (((a) >> 27) & 1u)
#define A_THEIRS(a) (((a) >> 28) & 1u)
#define A_LOOKTATTOO(a) (((a) >> 29) & 1u)

static uint32_t anyrole(uint32_t a) { return A_OWNROLE(a) ? A_OWNROLE(a) : A_ROLE(a); }
static int is_head(int who, uint32_t kit) {
    uint32_t r = anyrole(ka(who, kit));
    return r == R_HEAD || r == R_EYES;
}
static int in_cache(uint32_t kit) {
    int i = kit_index(kit);
    return i >= 0 && LK.cidx[i] != NONE_IDX;
}

typedef struct { const uint8_t *p; size_t n; } bytes_t;

static bytes_t cache_entry(uint32_t kit) {
    int i = kit_index(kit);
    bytes_t b = {NULL, 0};
    if (i >= 0 && LK.cidx[i] != NONE_IDX) {
        uint32_t c = LK.cidx[i];
        b.p = LK.cblob + LK.coff[c];
        b.n = LK.coff[c + 1] - LK.coff[c];
    }
    return b;
}

/* ---------------------------------------------------------------- kit lists */

typedef struct { uint32_t k, s; } kp_t;
typedef struct { kp_t *v; size_t n, cap; } kv_t;

static int kv_push(kv_t *a, uint32_t k, uint32_t s) {
    if (a->n == a->cap) {
        size_t c = a->cap ? a->cap * 2 : 32;
        kp_t *v = realloc(a->v, sizeof(kp_t) * c);
        if (!v) return -1;
        a->v = v;
        a->cap = c;
    }
    a->v[a->n++] = (kp_t){k, s};
    return 0;
}
static void kv_free(kv_t *a) { free(a->v); memset(a, 0, sizeof *a); }
static int kv_has(const kv_t *a, uint32_t k) {
    for (size_t i = 0; i < a->n; i++) if (a->v[i].k == k) return 1;
    return 0;
}
static int kv_eq(const kv_t *a, const kv_t *b) {
    return a->n == b->n && (!a->n || !memcmp(a->v, b->v, sizeof(kp_t) * a->n));
}
static int kv_copy(kv_t *dst, const kv_t *src) {
    for (size_t i = 0; i < src->n; i++) if (kv_push(dst, src->v[i].k, src->v[i].s) < 0) return -1;
    return 0;
}

static void kits_text(gj_buf *b, const kv_t *a) {
    gj_buf_putc(b, '[');
    for (size_t i = 0; i < a->n; i++)
        gj_buf_printf(b, "%s{\"$0x65121749\":{\"$data\":\"0x%08x\"},\"$0x3eaddcd7\":{\"$data\":\"0x%08x\"}}",
                      i ? "," : "", a->v[i].k, a->v[i].s);
    gj_buf_putc(b, ']');
}

/* ---------------------------------------------------------------- looks */

typedef struct {
    int who, src, own_skin, is_own, idx;
    uint32_t flags;
    const char *id, *name;
    kv_t l[L_COUNT];
    uint32_t cc_start, cc_n;
    /* _brings: kits, roles (as bits, bit 0 = a kit with no role) and barber kinds the look puts into the records */
    uint32_t roles_mask, kinds_mask;
} look_t;

static void look_free(look_t *p) { for (int i = 0; i < L_COUNT; i++) kv_free(&p->l[i]); }

static int group_has(const look_t *p, int g) { return g >= G_FACE && g <= G_BODY && p->l[g - 1].n; }

static int brings_kit(const look_t *p, uint32_t k) {
    return kv_has(&p->l[L_FACE], k) || kv_has(&p->l[L_HAIR], k) || kv_has(&p->l[L_BODY], k);
}

static void look_brings(look_t *p) {
    p->roles_mask = p->kinds_mask = 0;
    for (int g = L_FACE; g <= L_BODY; g++)
        for (size_t i = 0; i < p->l[g].n; i++) {
            uint32_t a = ka(p->who, p->l[g].v[i].k);
            p->roles_mask |= RB(anyrole(a));
            if (A_BKIND(a)) p->kinds_mask |= KB(A_BKIND(a));
        }
    if (p->kinds_mask & (KB(K_BEARDCOLOUR) | KB(K_SHADE))) p->kinds_mask |= KB(K_BEARDCOLOUR) | KB(K_SHADE);
}

static int find_preset(int who, const char *id) {
    for (uint32_t i = 0; i < LK.n_presets; i++)
        if (LK.presets[i].who == (uint32_t)who && !strcmp(LK.strings + LK.presets[i].id, id)) return (int)i;
    return -1;
}

static int look_make(int idx, look_t *p) {
    memset(p, 0, sizeof *p);
    const preset_raw_t *r = &LK.presets[idx];
    p->idx = idx;
    p->who = (int)r->who;
    p->flags = r->flags;
    p->src = (int)r->src;
    p->id = LK.strings + r->id;
    p->name = LK.strings + r->name;
    p->is_own = !strcmp(p->id, "own");
    for (int l = 0; l < L_COUNT; l++)
        for (uint32_t i = 0; i < r->list[l][1]; i++) {
            uint32_t at = r->list[l][0] + i;
            if (kv_push(&p->l[l], LK.pkit[at], LK.states[LK.pstate[at]]) < 0) return -1;
        }
    p->cc_start = r->cc[0];
    p->cc_n = r->cc[1];
    look_brings(p);
    return 0;
}

/* own_skin(): the look less its skin kits (hands, feet, complexion, overlays, skin sets), with 'ownSkin'. */
static void look_own_skin(look_t *p) {
    int lists[4] = {L_FACE, L_HAIR, L_BODY, L_WORN};
    for (int q = 0; q < 4; q++) {
        kv_t *a = &p->l[lists[q]];
        size_t w = 0;
        for (size_t i = 0; i < a->n; i++)
            if (!(RB(anyrole(ka(p->who, a->v[i].k))) & SKIN_ROLES)) a->v[w++] = a->v[i];
        a->n = w;
    }
    p->own_skin = 1;
    look_brings(p);
}

/* the community look's own entry of a kit, else the built one */
static bytes_t look_entry(const look_t *p, uint32_t kit) {
    if (p && (p->flags & F_COMMUNITY))
        for (uint32_t i = 0; i < p->cc_n; i++)
            if (LK.ekit[p->cc_start + i] == kit) {
                uint32_t c = p->cc_start + i;
                return (bytes_t){LK.eblob + LK.eoff[c], LK.eoff[c + 1] - LK.eoff[c]};
            }
    return cache_entry(kit);
}

/* {k: g for g in GROUPS for k in p[g]}: the last group listing a kit wins */
static int mine_group(const look_t *p, uint32_t k) {
    if (kv_has(&p->l[L_BODY], k)) return G_BODY;
    if (kv_has(&p->l[L_HAIR], k)) return G_HAIR;
    if (kv_has(&p->l[L_FACE], k)) return G_FACE;
    return G_NONE;
}

/* ---------------------------------------------------------------- per-kit rules */

static int keeps_own(int who, uint32_t kit, const look_t *p) {
    if (brings_kit(p, kit)) return 0;
    uint32_t a = ka(who, kit);
    uint32_t r = A_OWNROLE(a);
    if (r && (RB(r) & SKIN_ROLES) && p->own_skin) return 1;
    if (r && (RB(r) & OWN_ONE)) return !(p->roles_mask & RB(r));
    if ((r && (RB(r) & KEEP_ROLES)) || A_OWNKEEP(a)) return 1;
    uint32_t k = A_BKIND(a);
    return k && (OWN_BARBER[who] & KB(k)) && !(p->kinds_mask & KB(k));
}

static int look_group(int who, uint32_t kit, const look_t *p) {
    uint32_t a = ka(who, kit);
    if (p->flags & F_CONFIRMED) {
        if (A_KEEPKITS(a) || (A_OWNROLE(a) && (RB(A_OWNROLE(a)) & KEEP_ROLES))) return G_NONE;
        return (int)A_GROUP(a);
    }
    int g = (int)A_GROUP(a);
    if (g == G_NONE || p->is_own || p->src == S_OWN || p->src == S_STORY) return g;
    return keeps_own(who, kit, p) ? G_NONE : g;
}

static int takes_piercings(const look_t *p, unsigned groups) {
    return (groups & (1u << G_FACE)) && !p->is_own && p->src != S_OWN && p->src != S_STORY;
}

static int is_look_style(int who, uint32_t k) {
    uint32_t a = ka(who, k);
    uint32_t r = A_ROLE(a) ? A_ROLE(a) : A_OWNROLE(a);
    return r == R_HAIR || A_SHSTYLE(a);
}

static int look_styles(const look_t *p, uint32_t *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < p->l[L_HAIR].n; i++)
        if (is_look_style(p->who, p->l[L_HAIR].v[i].k)) {
            int dup = 0;
            for (size_t q = 0; q < n; q++) dup |= out[q] == p->l[L_HAIR].v[i].k;
            if (!dup && n < cap) out[n++] = p->l[L_HAIR].v[i].k;
        }
    return (int)n;
}

/* ---------------------------------------------------------------- reskin (the look records) */

static int reskin(int who, const kv_t *kits, const look_t *p, unsigned groups, const look_t *own, kv_t *out) {
    char done[4] = {0};
    char *put = NULL;
    size_t put_cap = 0;
    int mine = p->own_skin;
    uint32_t has = 0;                                /* own roles of the record's kits (bit 0: a kit not her own) */
    if (mine)
        for (size_t i = 0; i < kits->n; i++) {
            uint32_t a = ka(who, kits->v[i].k);
            if (!A_OWNKEEP(a)) has |= RB(A_OWNROLE(a));
        }
    int pierce = takes_piercings(p, groups);
    int rc = 0;
#define MARK_PUT(from, to) do { \
        if ((to) > put_cap) { size_t nc = (to) * 2 + 16; char *np = realloc(put, nc); if (!np) { rc = -1; break; } \
            memset(np + put_cap, 0, nc - put_cap); put = np; put_cap = nc; } \
        for (size_t z = (from); z < (to); z++) put[z] = 1; } while (0)
    for (size_t i = 0; i < kits->n && !rc; i++) {
        uint32_t k = kits->v[i].k, s = kits->v[i].s;
        uint32_t a = ka(who, k);
        if (pierce && A_SHOPPIERCE(a)) continue;
        int g = look_group(who, k, p);
        int mark = g == G_NONE && mine && A_OWNROLE(a) && (RB(A_OWNROLE(a)) & (SKIN_ROLES & ~KEEP_ROLES)) &&
                   !A_OWNKEEP(a) && (groups & (1u << A_GROUP(a)));
        if ((g != G_NONE && (groups & (1u << g))) || mark) {
            int gg = mark ? (int)A_GROUP(a) : g;
            if (!done[gg]) {
                done[gg] = 1;
                const kv_t *pg = &p->l[gg - 1];
                MARK_PUT(out->n, out->n + pg->n);
                if (rc) break;
                if (kv_copy(out, pg) < 0) { rc = -1; break; }
                if (mine) {
                    /* skin_fill(): the game's own skin kits of that group, by role in first-seen order */
                    const kv_t *og = &own->l[gg - 1];
                    uint32_t seen_roles[32];
                    int nr = 0;
                    for (size_t q = 0; q < og->n; q++) {
                        uint32_t oa = ka(who, og->v[q].k), r = A_OWNROLE(oa);
                        if (!r || !(RB(r) & SKIN_ROLES) || (RB(r) & KEEP_ROLES) || A_OWNKEEP(oa)) continue;
                        int dup = 0;
                        for (int z = 0; z < nr; z++) dup |= seen_roles[z] == r;
                        if (!dup && nr < 32) seen_roles[nr++] = r;
                    }
                    for (int z = 0; z < nr; z++) {
                        if (has & RB(seen_roles[z])) continue;
                        for (size_t q = 0; q < og->n; q++)
                            if (A_OWNROLE(ka(who, og->v[q].k)) == seen_roles[z] && !A_OWNKEEP(ka(who, og->v[q].k)) &&
                                kv_push(out, og->v[q].k, BASE) < 0) rc = -1;
                    }
                }
            }
            if (!mark) continue;
        }
        if (kv_push(out, k, s) < 0) rc = -1;
    }
#undef MARK_PUT
    if (!rc) {
        uint32_t brought = 0;
        for (size_t i = 0; i < out->n && i < put_cap; i++)
            if (put[i]) {
                uint32_t kind = A_BKIND(ka(who, out->v[i].k));
                if (kind && (DOUBLED & KB(kind))) brought |= KB(kind);
            }
        if (brought) {
            size_t w = 0;
            for (size_t i = 0; i < out->n; i++) {
                uint32_t a = ka(who, out->v[i].k);
                int in_put = i < put_cap && put[i];
                if (in_put || !A_BKIND(a) || !(brought & KB(A_BKIND(a))) || A_GROUP(a) == G_NONE) out->v[w++] = out->v[i];
            }
            out->n = w;
        }
    }
    free(put);
    return rc;
}

/* ---------------------------------------------------------------- body sliders */

/* BODY SLIDERS (charlooks.py; experimental): the game's body-shape table gives every body control one kit per amount on a
 * control layer of its own (tools/gen_bodysliders.py). A pick is {layer: kit, or 0 to take that control's kit out}. */
typedef struct { int n; const uint32_t *layer, *kit; } shape_t;

static uint32_t shape_layer_of(uint32_t kit) {          /* SHAPE_LAYER.get(kit), 0 for none */
    size_t lo = 0, hi = sizeof G6_SL_LAYERS / sizeof G6_SL_LAYERS[0];
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (G6_SL_LAYERS[mid][0] < kit) lo = mid + 1;
        else hi = mid;
    }
    return lo < sizeof G6_SL_LAYERS / sizeof G6_SL_LAYERS[0] && G6_SL_LAYERS[lo][0] == kit ? G6_SL_LAYERS[lo][1] : 0;
}

static int slider_index(uint32_t layer) {               /* the slider of a layer id, or -1 */
    for (int i = 0; i < G6_SL_N; i++) if (G6_SL_IDS[i] == layer) return i;
    return -1;
}

static int slider_of_kit(uint32_t kit) {                /* SLIDER_KITS.get(kit): the slider a kit is an amount of, or -1 */
    size_t lo = 0, hi = sizeof G6_SL_OPTS / sizeof G6_SL_OPTS[0];
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (G6_SL_OPTS[mid][0] < kit) lo = mid + 1;
        else hi = mid;
    }
    return lo < sizeof G6_SL_OPTS / sizeof G6_SL_OPTS[0] && G6_SL_OPTS[lo][0] == kit ? (int)G6_SL_OPTS[lo][1] : -1;
}

static int in_pick(const shape_t *sh, uint32_t layer) {
    for (int i = 0; layer && i < sh->n; i++) if (sh->layer[i] == layer) return 1;
    return 0;
}

/* body_shape(): a record's kits with a slider pick put in: after the last body-shape kit, but before the first hair or
 * facial hair kit the barber writes (GROOM_FIRST). */
static int body_shape(int who, const kv_t *kits, const shape_t *sh, kv_t *out) {
    if (!sh || !sh->n) return kv_copy(out, kits);
    size_t n = kits->n;
    long shaped = -1, lastbody = -1, groom = -1;
    for (size_t i = 0; i < n; i++) {
        uint32_t k = kits->v[i].k, a = ka(who, k), bk = A_BKIND(a);
        if (shape_layer_of(k)) shaped = (long)i;
        if (A_GROUP(a) == G_BODY) lastbody = (long)i;
        if (groom < 0 && bk >= K_STYLE && bk <= K_SHADE) groom = (long)i;
    }
    size_t at;
    if (shaped >= 0) at = (size_t)shaped + 1;
    else {
        if (lastbody < 0) return kv_copy(out, kits);   /* a body with no control of its own and no body kit */
        at = (size_t)lastbody + 1;
    }
    if (groom >= 0 && (size_t)groom < at) at = (size_t)groom;
    int rc = 0;
    for (size_t i = 0; i < n && i < at && !rc; i++)
        if (!in_pick(sh, shape_layer_of(kits->v[i].k))) rc = kv_push(out, kits->v[i].k, kits->v[i].s);
    for (size_t i = at; i < n && !rc; i++) {            /* an earlier version's slider kits, after them: ahead of the new ones */
        uint32_t l = shape_layer_of(kits->v[i].k);
        if (!in_pick(sh, l) && slider_index(l) >= 0) rc = kv_push(out, kits->v[i].k, kits->v[i].s);
    }
    for (int i = 0; i < sh->n && !rc; i++)
        if (sh->kit[i]) rc = kv_push(out, sh->kit[i], BASE);
    for (size_t i = at; i < n && !rc; i++) {
        uint32_t l = shape_layer_of(kits->v[i].k);
        if (!in_pick(sh, l) && slider_index(l) < 0) rc = kv_push(out, kits->v[i].k, kits->v[i].s);
    }
    return rc;
}

/* reset_shape(): every slider-layer kit out (the build and the layers the sliders don't govern stay) */
static int reset_shape(const kv_t *kits, kv_t *out) {
    for (size_t i = 0; i < kits->n; i++)
        if (slider_index(shape_layer_of(kits->v[i].k)) < 0 && kv_push(out, kits->v[i].k, kits->v[i].s) < 0) return -1;
    return 0;
}

static int cmp_kp(const void *a, const void *b) {
    const kp_t *x = a, *y = b;
    return x->k != y->k ? (x->k < y->k ? -1 : 1) : (x->s < y->s ? -1 : (x->s > y->s));
}

static int same_kits_any_order(const kv_t *a, const kv_t *b) {
    if (a->n != b->n) return 0;
    if (!a->n) return 1;
    kp_t *x = malloc(sizeof(kp_t) * a->n), *y = malloc(sizeof(kp_t) * b->n);
    int same = 0;
    if (x && y) {
        memcpy(x, a->v, sizeof(kp_t) * a->n);
        memcpy(y, b->v, sizeof(kp_t) * b->n);
        qsort(x, a->n, sizeof(kp_t), cmp_kp);
        qsort(y, b->n, sizeof(kp_t), cmp_kp);
        same = !memcmp(x, y, sizeof(kp_t) * a->n);
    }
    free(x);
    free(y);
    return same;
}

/* ---------------------------------------------------------------- the save: entry, records, worn state */

typedef struct { uint32_t slot; gj_span span; kv_t kits; int odd; } rec_t;
typedef struct { rec_t *v; size_t n; } recs_t;

static void recs_free(recs_t *r) {
    for (size_t i = 0; i < r->n; i++) kv_free(&r->v[i].kits);
    free(r->v);
    memset(r, 0, sizeof *r);
}

static int fail(char *err, size_t err_sz, const char *code, const char *detail) {
    if (err && err_sz) {
        if (detail && detail[0]) snprintf(err, err_sz, "%s: %s", code, detail);
        else snprintf(err, err_sz, "%s", code);
    }
    return -1;
}

static int key_eq(const uint8_t *t, gj_span k, const char *lit) {
    size_t n = strlen(lit);
    return (size_t)(k.e - k.s) == n && !memcmp(t + k.s, lit, n);
}

/* last member of that name (a Python dict of members keeps the last) */
static int member_last(const uint8_t *t, size_t n, size_t obj, const char *key, gj_span *val) {
    int found = 0;
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj, i, &k, &v);
        if (r < 0) return -1;
        if (r == 1) break;
        if (key_eq(t, k, key)) { *val = v; found = 1; }
    }
    return found ? 0 : 1;
}

/* elements of the array at arr */
static int elements(const uint8_t *t, size_t n, size_t arr, gj_span **out, size_t *count) {
    *out = NULL;
    *count = 0;
    if (arr >= n || t[arr] != '[') return -1;
    size_t cap = 16, i = arr + 1;
    gj_span *v = malloc(sizeof(gj_span) * cap);
    if (!v) return -1;
    gj_ws(t, n, i, &i);
    if (i < n && t[i] == ']') { *out = v; return 0; }
    for (;;) {
        gj_span e;
        if (gj_value(t, n, i, &e) < 0) { free(v); return -1; }
        if (*count == cap) {
            cap *= 2;
            gj_span *w = realloc(v, sizeof(gj_span) * cap);
            if (!w) { free(v); return -1; }
            v = w;
        }
        v[(*count)++] = e;
        gj_ws(t, n, e.e, &i);
        if (i < n && t[i] == ',') { i++; continue; }
        if (i < n && t[i] == ']') break;
        free(v);
        return -1;
    }
    *out = v;
    return 0;
}

static int hex8(const uint8_t *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t c = p[i];
        if (c >= '0' && c <= '9') v = (v << 4) | (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (v << 4) | (uint32_t)(c - 'a' + 10);
        else return -1;
    }
    *out = v;
    return 0;
}

/* "0x<8 lowercase hex>" exactly (a quoted $key) */
static int quoted_hex(const uint8_t *t, gj_span s, uint32_t *out) {
    if (s.e - s.s != 12 || t[s.s] != '"' || t[s.s + 1] != '0' || t[s.s + 2] != 'x' || t[s.e - 1] != '"') return -1;
    return hex8(t + s.s + 3, out);
}

/* storyhair.KIT, matched exactly */
static int parse_kit(const uint8_t *t, gj_span s, uint32_t *k, uint32_t *st) {
    static const char A[] = "{\"$0x65121749\":{\"$data\":\"0x";
    static const char B[] = "\"},\"$0x3eaddcd7\":{\"$data\":\"0x";
    static const char C[] = "\"}}";
    size_t la = sizeof A - 1, lb = sizeof B - 1, lc = sizeof C - 1;
    if (s.e - s.s != la + 8 + lb + 8 + lc) return -1;
    const uint8_t *p = t + s.s;
    if (memcmp(p, A, la) || hex8(p + la, k) < 0 || memcmp(p + la + 8, B, lb) || hex8(p + la + 8 + lb, st) < 0 ||
        memcmp(p + la + 8 + lb + 8, C, lc))
        return -1;
    return 0;
}

/* the first "0x<8 hex>" in a span (a head written another way still counts) */
static uint32_t search_hex(const uint8_t *t, gj_span s) {
    for (size_t i = s.s; i + 12 <= s.e; i++) {
        uint32_t v;
        if (t[i] == '"' && t[i + 1] == '0' && t[i + 2] == 'x' && t[i + 11] == '"' && hex8(t + i + 3, &v) == 0) return v;
    }
    return 0;
}

static int is_outfit_slot(uint32_t s) {
    for (int i = 0; i < 11; i++) if (OUTFIT_SLOTS[i] == s) return 1;
    return 0;
}

/* charlooks._entry: the character's entry (its member object start) */
static int entry_obj(const uint8_t *t, size_t n, int who, size_t *obj, gj_span *saved, char *err, size_t err_sz) {
    gj_span payload, outfits;
    if (g6_payload_span(t, n, SEC_LOOKS, &payload) < 0 || member_last(t, n, payload.s, K_OUTFITS, &outfits) != 0)
        return fail(err, err_sz, "looks_layout", "entry");
    gj_span *els = NULL;
    size_t ne = 0;
    if (elements(t, n, outfits.s, &els, &ne) < 0) return fail(err, err_sz, "looks_layout", "entry");
    char want[16];
    snprintf(want, sizeof want, "\"0x%08x\"", OUTFIT_KEY[who]);
    int found = 0;
    for (size_t i = 0; i < ne; i++) {
        if (t[els[i].s] != '{') continue;
        gj_span k;
        int r = member_last(t, n, els[i].s, "$key", &k);
        if (r < 0) { free(els); return fail(err, err_sz, "looks_layout", "entry"); }
        if (r == 0 && (size_t)(k.e - k.s) == strlen(want) && !memcmp(t + k.s, want, strlen(want))) {
            found++;
            *obj = els[i].s;
        }
    }
    free(els);
    if (found != 1) return fail(err, err_sz, "looks_layout", found ? "entry_twice" : "entry_missing");
    if (member_last(t, n, *obj, K_SAVED, saved) != 0 || t[saved->s] != '[') return fail(err, err_sz, "looks_layout", "records");
    return 0;
}

/* charlooks.records: every record that holds a head (saved-outfit slots and the worn record left out) */
static int records(const uint8_t *t, size_t n, int who, recs_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    size_t obj;
    gj_span saved;
    if (entry_obj(t, n, who, &obj, &saved, err, err_sz) < 0) return -1;
    gj_span *els = NULL;
    size_t ne = 0;
    if (elements(t, n, saved.s, &els, &ne) < 0) return fail(err, err_sz, "looks_layout", "records");
    out->v = calloc(ne + 1, sizeof(rec_t));
    if (!out->v) { free(els); return fail(err, err_sz, "out of memory", NULL); }
    for (size_t i = 0; i < ne; i++) {
        if (t[els[i].s] != '{') continue;
        gj_span key = {0, 0}, kl;
        uint32_t slot;
        if (member_last(t, n, els[i].s, "$key", &key) != 0 || quoted_hex(t, key, &slot) < 0) continue;
        if (member_last(t, n, els[i].s, K_KITS, &kl) != 0 || t[kl.s] != '[') continue;
        if (is_outfit_slot(slot) || slot == WORN) continue;
        gj_span *ks = NULL;
        size_t nk = 0;
        if (elements(t, n, kl.s, &ks, &nk) < 0) { free(els); recs_free(out); return fail(err, err_sz, "looks_layout", "records"); }
        rec_t r;
        memset(&r, 0, sizeof r);
        r.slot = slot;
        r.span = kl;
        int head = 0;
        for (size_t q = 0; q < nk; q++) {
            uint32_t k, s;
            if (parse_kit(t, ks[q], &k, &s) < 0) {
                r.odd = 1;
                k = search_hex(t, ks[q]);
                s = 0;
            }
            if (k && is_head(who, k)) head = 1;
            kv_push(&r.kits, k, s);
        }
        free(ks);
        if (head) out->v[out->n++] = r;
        else kv_free(&r.kits);
    }
    free(els);
    return 0;
}

typedef struct {
    int has_kits, kits_odd;
    gj_span kits_span;
    kv_t kits;
    int has_cache;
    gj_span cache_span;
    gj_span *cache;
    size_t n_cache;
    int has_ptr[2];
    gj_span ptr_span[2];
    uint32_t ptr[2];
} worn_t;

static void worn_free(worn_t *w) { kv_free(&w->kits); free(w->cache); memset(w, 0, sizeof *w); }

static int worn_state(const uint8_t *t, size_t n, int who, worn_t *w, char *err, size_t err_sz) {
    memset(w, 0, sizeof *w);
    size_t obj;
    gj_span saved;
    if (entry_obj(t, n, who, &obj, &saved, err, err_sz) < 0) return -1;
    gj_span *els = NULL;
    size_t ne = 0;
    if (elements(t, n, saved.s, &els, &ne) < 0) return fail(err, err_sz, "looks_layout", "records");
    char want[16];
    snprintf(want, sizeof want, "\"0x%08x\"", WORN);
    for (size_t i = 0; i < ne; i++) {
        if (t[els[i].s] != '{') continue;
        gj_span key = {0, 0}, kl;
        if (member_last(t, n, els[i].s, "$key", &key) != 0 || !key_eq(t, key, want)) continue;
        if (member_last(t, n, els[i].s, K_KITS, &kl) != 0 || t[kl.s] != '[') continue;
        gj_span *ks = NULL;
        size_t nk = 0;
        if (elements(t, n, kl.s, &ks, &nk) < 0) { free(els); return fail(err, err_sz, "looks_layout", "records"); }
        kv_free(&w->kits);
        w->has_kits = 1;
        w->kits_odd = 0;
        w->kits_span = kl;
        for (size_t q = 0; q < nk; q++) {
            uint32_t k, s;
            if (parse_kit(t, ks[q], &k, &s) < 0) { w->kits_odd = 1; break; }
            kv_push(&w->kits, k, s);
        }
        if (w->kits_odd) kv_free(&w->kits);
        free(ks);
    }
    free(els);
    gj_span c;
    if (member_last(t, n, obj, K_CACHE, &c) == 0 && t[c.s] == '[') {
        if (elements(t, n, c.s, &w->cache, &w->n_cache) < 0) return fail(err, err_sz, "looks_layout", "cache");
        w->has_cache = 1;
        w->cache_span = c;
    }
    const char *pk[2] = {K_ACTIVE, K_LAST};
    for (int q = 0; q < 2; q++) {
        gj_span v;
        static const char A[] = "{\"$data\":\"0x";
        if (member_last(t, n, obj, pk[q], &v) == 0 && v.e - v.s == sizeof A - 1 + 8 + 2 &&
            !memcmp(t + v.s, A, sizeof A - 1) && hex8(t + v.s + sizeof A - 1, &w->ptr[q]) == 0 &&
            t[v.e - 2] == '"' && t[v.e - 1] == '}') {
            w->has_ptr[q] = 1;
            w->ptr_span[q] = v;
        }
    }
    return 0;
}

/* _kitid: the entry's KitName, or -1 when it isn't written the game's way */
static int kitid(const uint8_t *p, size_t n, uint32_t *k) {
    static const char A[] = "{\"$0x65121749\":{\"$data\":\"0x";
    size_t la = sizeof A - 1;
    if (n < la + 10 || memcmp(p, A, la) || hex8(p + la, k) < 0 || p[la + 8] != '"' || p[la + 9] != '}') return -1;
    return 0;
}

/* ---------------------------------------------------------------- the render cache */

typedef struct { bytes_t *v; size_t n, cap; } ents_t;
static int ents_push(ents_t *a, bytes_t b) {
    if (a->n == a->cap) {
        size_t c = a->cap ? a->cap * 2 : 32;
        bytes_t *v = realloc(a->v, sizeof(bytes_t) * c);
        if (!v) return -1;
        a->v = v;
        a->cap = c;
    }
    a->v[a->n++] = b;
    return 0;
}
static void ents_free(ents_t *a) { free(a->v); memset(a, 0, sizeof *a); }
static int ents_eq(const ents_t *a, const ents_t *b) {
    if (a->n != b->n) return 0;
    for (size_t i = 0; i < a->n; i++)
        if (a->v[i].n != b->v[i].n || memcmp(a->v[i].p, b->v[i].p, a->v[i].n)) return 0;
    return 1;
}

static int u32_in(const uint32_t *v, size_t n, uint32_t x) {
    for (size_t i = 0; i < n; i++) if (v[i] == x) return 1;
    return 0;
}

/* a stable sort of kits by a key */
static void sort_by(uint32_t *k, long *key, size_t n) {
    for (size_t i = 1; i < n; i++) {
        uint32_t kk = k[i];
        long kv = key[i];
        size_t j = i;
        while (j > 0 && key[j - 1] > kv) { k[j] = k[j - 1]; key[j] = key[j - 1]; j--; }
        k[j] = kk;
        key[j] = kv;
    }
}

/* {k: i for i, k in enumerate(list)}: the last place of a kit */
static int pos_in_list(const uint32_t *list, uint32_t n, uint32_t k) {
    int at = -1;
    for (uint32_t i = 0; i < n; i++) if (LK.pkit[list[0] + i] == k) at = (int)i;
    return at;
}

/* setdefault over a list: the first place of a kit */
static int first_in_list(const uint32_t *list, uint32_t n, uint32_t k) {
    for (uint32_t i = 0; i < n; i++) if (LK.pkit[list[0] + i] == k) return (int)i;
    return -1;
}

static int role_rank(const int *roles, int nroles, uint32_t r) {
    for (int i = 0; i < nroles; i++) if (roles[i] >= 0 && (uint32_t)roles[i] == r) return i;
    return -1;
}

static int cache_seq(const ents_t *entries, const uint32_t *zone, size_t nz, const uint32_t *after, size_t na,
                     const look_t *src, const uint32_t *gone, size_t ngone, ents_t *out) {
    ents_t seq = {0};
    for (size_t i = 0; i < nz; i++) ents_push(&seq, look_entry(src, zone[i]));
    for (size_t i = CACHE_A; i < entries->n; i++) {
        if (i == CACHE_A + CACHE_B) continue;
        uint32_t k;
        if (kitid(entries->v[i].p, entries->v[i].n, &k) < 0) { ents_free(&seq); return -1; }
        if (k && !in_cache(k) && !u32_in(gone, ngone, k)) ents_push(&seq, entries->v[i]);
    }
    for (size_t i = 0; i < na; i++) ents_push(&seq, look_entry(src, after[i]));
    for (size_t i = 0; i < CACHE_A; i++) ents_push(out, entries->v[i]);
    for (size_t i = 0; i < CACHE_B; i++)
        ents_push(out, i < seq.n ? seq.v[i] : (bytes_t){(const uint8_t *)EMPTY_ENTRY, sizeof EMPTY_ENTRY - 1});
    ents_push(out, entries->v[CACHE_A + CACHE_B]);
    for (size_t i = CACHE_B; i < seq.n; i++) ents_push(out, seq.v[i]);
    ents_free(&seq);
    return 0;
}

static int cache_for(const ents_t *entries, const kv_t *worn, int who, const look_t *look, const uint32_t *gone,
                     size_t ngone, ents_t *out) {
    if (entries->n < CACHE_N) return -1;
    size_t n = worn->n;
    uint32_t *ours = malloc(sizeof(uint32_t) * (n + 1)), *zone = malloc(sizeof(uint32_t) * (n + 1)),
             *after = malloc(sizeof(uint32_t) * (n + 1));
    long *kz = malloc(sizeof(long) * (n + 1)), *kaf = malloc(sizeof(long) * (n + 1));
    size_t no = 0, nz = 0, na = 0;
    int rc = 0;
    if (!ours || !zone || !after || !kz || !kaf) rc = -1;
    for (size_t i = 0; i < n && !rc; i++)
        if (in_cache(worn->v[i].k) && !u32_in(ours, no, worn->v[i].k)) ours[no++] = worn->v[i].k;
    if (!rc && look && (look->flags & F_COMMUNITY)) {
        const kv_t *z = &look->l[L_ZONE], *af = &look->l[L_AFTER], *lk = &look->l[L_LOOKED];
        for (size_t i = 0; i < no; i++) {
            long zi = -1;
            for (size_t q = 0; q < z->n; q++) if (z->v[q].k == ours[i]) zi = (long)q;
            if (zi >= 0) { zone[nz] = ours[i]; kz[nz++] = zi; continue; }
            long ai = -1;
            for (size_t q = 0; q < af->n + lk->n; q++) {
                uint32_t kk = q < af->n ? af->v[q].k : lk->v[q - af->n].k;
                if (kk == ours[i]) ai = (long)q;
            }
            if (ai < 0) ai = (long)(af->n + lk->n);
            after[na] = ours[i];
            kaf[na++] = ai;
        }
    } else if (!rc) {
        /* the working save these kits come from: the most of them in its zone + after (the first such) */
        int best = -1;
        size_t best_n = 0;
        for (uint32_t c = 0; c < LK.n_cw; c++) {
            const uint32_t *cw = LK.cw + c * 4;
            size_t cnt = 0;
            for (size_t i = 0; i < no; i++)
                if (pos_in_list(cw, cw[1], ours[i]) >= 0 || pos_in_list(cw + 2, cw[3], ours[i]) >= 0) cnt++;
            if (best < 0 || cnt > best_n) { best = (int)c; best_n = cnt; }
        }
        int all_cw = 1;
        for (size_t i = 0; i < no; i++) if (!A_CWCACHE(ka(who, ours[i])) && !A_CWCACHE(ka(0, ours[i]))) all_cw = 0;
        if (best >= 0 && all_cw) {
            const uint32_t *d = LK.cw + best * 4;
            for (size_t i = 0; i < no; i++) {
                uint32_t k = ours[i];
                int zr = pos_in_list(d, d[1], k), ar = pos_in_list(d + 2, d[3], k);
                /* _ZRANK / _ARANK: the first place of the kit in any working save's zone / after */
                int zrank = -1, arank = -1;
                for (uint32_t c = 0; c < LK.n_cw && (zrank < 0 || arank < 0); c++) {
                    const uint32_t *e = LK.cw + c * 4;
                    if (zrank < 0) zrank = first_in_list(e, e[1], k);
                    if (arank < 0) arank = first_in_list(e + 2, e[3], k);
                }
                int inzone = (zr >= 0 || ar >= 0) ? zr >= 0 : zrank >= 0;
                if (inzone) { zone[nz] = k; kz[nz++] = (long)(zr >= 0 ? zr : 99) * 1000 + (zrank >= 0 ? zrank : 99); }
                else { after[na] = k; kaf[na++] = (long)(ar >= 0 ? ar : 99) * 1000 + (arank >= 0 ? arank : 99); }
            }
        } else {
            const int *wr = WORN_ROLES[who], *zr = ZONE_ROLES[who];
            for (size_t i = 0; i < no; i++) {
                uint32_t r = A_ROLE(ka(who, ours[i]));
                int zi = r ? role_rank(zr, 10, r) : -1;
                if (zi >= 0) { zone[nz] = ours[i]; kz[nz++] = zi; }
                else {
                    int wi = r ? role_rank(wr, 13, r) : -1;
                    after[na] = ours[i];
                    kaf[na++] = wi >= 0 ? wi : 99;
                }
            }
        }
    }
    if (!rc) {
        sort_by(zone, kz, nz);
        sort_by(after, kaf, na);
        rc = cache_seq(entries, zone, nz, after, na, look, gone, ngone, out);
    }
    free(ours); free(zone); free(after); free(kz); free(kaf);
    return rc;
}

/* ---------------------------------------------------------------- the worn record */

static int own_grooming_keep(int who, uint32_t k, const look_t *p) {
    if (kv_has(&p->l[L_WORN], k)) return 1;
    uint32_t gr = A_GROOM(ka(who, k));
    if (!gr) return 1;
    if (who == 1) return 0;
    for (size_t i = 0; i < p->l[L_FACE].n; i++) {
        uint32_t a = ka(who, p->l[L_FACE].v[i].k);
        if (!A_OWNROLE(a) && A_ROLE(a) == (uint32_t)GROOM_ROLE[gr]) return 0;
    }
    return 1;
}

/* pieces_out(): less every look's pieces, and with on the player's own catalogue pieces on the slots they take */
static void pieces_out(int who, kv_t *kits, int on) {
    size_t w = 0;
    for (size_t i = 0; i < kits->n; i++) {
        uint32_t a = ka(who, kits->v[i].k);
        if (A_PIECEKITS(a) || (on && A_THEIRS(a))) continue;
        kits->v[w++] = kits->v[i];
    }
    kits->n = w;
}

static int worn_for(int who, const kv_t *kits, const look_t *p, unsigned parts, const look_t *own, kv_t *out) {
    unsigned groups = parts & ((1u << G_FACE) | (1u << G_HAIR) | (1u << G_BODY));
    int rc = 0;
    if (!(p->flags & F_CW)) {
        kv_t worn = {0};
        for (size_t i = 0; i < p->l[L_WORN].n; i++) {
            int g = mine_group(p, p->l[L_WORN].v[i].k);
            if (g && (groups & (1u << g))) kv_push(&worn, p->l[L_WORN].v[i].k, p->l[L_WORN].v[i].s);
        }
        int pieces_on = (parts & (1u << G_OUTFIT)) && p->l[L_PIECES].n;
        int face_kept = 0;
        for (size_t i = 0; i < kits->n; i++)
            if (is_head(who, kits->v[i].k) && !A_WORNKITS(ka(who, kits->v[i].k))) face_kept = 1;
        if (face_kept) {
            kv_t rest = {0};
            rc = reskin(who, kits, p, groups, own, &rest);
            pieces_out(who, &rest, pieces_on);
            for (size_t i = 0; i < rest.n && !rc; i++)
                if (!kv_has(&worn, rest.v[i].k)) rc = kv_push(out, rest.v[i].k, rest.v[i].s);
            kv_free(&rest);
        } else {
            for (size_t i = 0; i < kits->n && !rc; i++) {
                uint32_t k = kits->v[i].k, a = ka(who, k);
                int pg = (int)A_PRESETGROUP(a);
                int drop = (A_WORNKITS(a) || (pg && !A_OWNROLE(a))) && pg && (groups & (1u << pg)) &&
                           (kv_has(&worn, k) || !mine_group(p, k));
                if (drop) continue;
                if ((groups & (1u << G_FACE)) && !p->is_own && !own_grooming_keep(who, k, p)) continue;
                if (takes_piercings(p, groups) && A_SHOPPIERCE(a)) continue;
                rc = kv_push(out, k, kits->v[i].s);
            }
            uint32_t styles[64];
            int ns = look_styles(p, styles, 64);
            if (!rc && (groups & (1u << G_HAIR)) && ns) {            /* worn_styles_out */
                size_t w = 0;
                for (size_t i = 0; i < out->n; i++)
                    if (u32_in(styles, (size_t)ns, out->v[i].k) || !A_STYLEKIT(ka(who, out->v[i].k))) out->v[w++] = out->v[i];
                out->n = w;
            }
            kv_t have = {0};
            kv_copy(&have, out);
            pieces_out(who, out, pieces_on);
            for (size_t i = 0; i < worn.n && !rc; i++)
                if (!kv_has(&have, worn.v[i].k)) rc = kv_push(out, worn.v[i].k, worn.v[i].s);
            kv_free(&have);
            kv_free(&worn);
            worn = (kv_t){0};
        }
        if (!rc && face_kept)
            for (size_t i = 0; i < worn.n && !rc; i++) rc = kv_push(out, worn.v[i].k, worn.v[i].s);
        if (!rc && pieces_on)
            for (size_t i = 0; i < p->l[L_PIECES].n && !rc; i++) rc = kv_push(out, p->l[L_PIECES].v[i].k, p->l[L_PIECES].v[i].s);
        kv_free(&worn);
        return rc;
    }
    /* a look confirmed by a working save */
    int pierce = takes_piercings(p, groups);
    for (size_t i = 0; i < kits->n && !rc; i++) {
        uint32_t k = kits->v[i].k, a = ka(who, k);
        int g = look_group(who, k, p);
        int drop = (g && (groups & (1u << g))) || A_PIECEKITS(a) || (pierce && A_SHOPPIERCE(a)) ||
                   ((parts & (1u << G_OUTFIT)) && g == G_NONE);
        if (!drop) rc = kv_push(out, k, kits->v[i].s);
    }
    kv_t have = {0};
    kv_copy(&have, out);
    for (size_t i = 0; i < p->l[L_WORN].n && !rc; i++) {
        uint32_t k = p->l[L_WORN].v[i].k;
        if (kv_has(&have, k)) continue;
        int ok;
        if (kv_has(&p->l[L_OUTFIT], k)) ok = (parts & (1u << G_OUTFIT)) != 0;
        else {
            int g = (p->flags & F_COMMUNITY) ? mine_group(p, k) : (int)A_PRESETGROUP(ka(who, k));
            ok = g && (groups & (1u << g));
        }
        if (ok) rc = kv_push(out, k, p->l[L_WORN].v[i].s);
    }
    kv_free(&have);
    return rc;
}

/* ---------------------------------------------------------------- one character's write */

typedef struct { size_t s, e; gj_buf text; } cut_t;
typedef struct { cut_t *v; size_t n, cap; } cuts_t;

static int cuts_add(cuts_t *c, size_t s, size_t e, gj_buf *text) {
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 8;
        cut_t *v = realloc(c->v, sizeof(cut_t) * cap);
        if (!v) return -1;
        c->v = v;
        c->cap = cap;
    }
    c->v[c->n++] = (cut_t){s, e, *text};
    return 0;
}
static void cuts_free(cuts_t *c) {
    for (size_t i = 0; i < c->n; i++) gj_buf_free(&c->v[i].text);
    free(c->v);
    memset(c, 0, sizeof *c);
}

typedef struct {
    int worn_set, cache_set, ptr_set[2];
    kv_t worn;
    ents_t cache;
    char cache_skipped[16];
    int changed_records;
} info_t;

static void info_free(info_t *i) { kv_free(&i->worn); ents_free(&i->cache); memset(i, 0, sizeof *i); }

/* plan(): the records that change, as cuts (and, with want, as the kit lists they become). kind: a look (with a slider
 * pick, or none), a slider pick alone, or the sliders reset */
enum { PK_PRESET, PK_SHAPE, PK_RESET };

static int plan(const uint8_t *t, size_t n, int who, int kind, const look_t *p, unsigned parts, const look_t *own,
                const shape_t *sh, cuts_t *cuts, int *changed, recs_t *want, char *err, size_t err_sz) {
    recs_t recs;
    *changed = 0;
    if (want) memset(want, 0, sizeof *want);
    if (records(t, n, who, &recs, err, err_sz) < 0) return -1;
    if (!recs.n && kind != PK_RESET) { recs_free(&recs); return fail(err, err_sz, "no_look", NULL); }
    unsigned groups = p ? parts & ((1u << G_FACE) | (1u << G_HAIR) | (1u << G_BODY)) : 0;
    int rc = 0;
    if (want && recs.n && !(want->v = calloc(recs.n, sizeof(rec_t)))) { recs_free(&recs); return fail(err, err_sz, "out of memory", NULL); }
    for (size_t i = 0; i < recs.n && !rc; i++) {
        rec_t *r = &recs.v[i];
        if (r->odd) {
            char d[12];
            snprintf(d, sizeof d, "%08x", r->slot);
            rc = fail(err, err_sz, "looks_layout", d);
            break;
        }
        kv_t nw = {0};
        int bad = 0;
        if (kind == PK_RESET) bad = reset_shape(&r->kits, &nw);
        else if (kind == PK_SHAPE) bad = body_shape(who, &r->kits, sh, &nw);
        else {
            kv_t a = {0};
            bad = reskin(who, &r->kits, p, groups, own, &a);
            if (!bad) bad = body_shape(who, &a, sh, &nw);
            kv_free(&a);
            /* look_shape(): the next write of a look puts its body where the record's first body kit is, which is then a
             * slider kit; the order the second write gives is the one that stays (same kits, another order) */
            for (int again = 0; !bad && sh && sh->n && again < 3; again++) {
                kv_t a2 = {0}, nx = {0};
                bad = reskin(who, &nw, p, groups, own, &a2);
                if (!bad) bad = body_shape(who, &a2, sh, &nx);
                kv_free(&a2);
                if (bad || kv_eq(&nx, &nw) || !same_kits_any_order(&nx, &nw)) { kv_free(&nx); break; }
                kv_free(&nw);
                nw = nx;
            }
        }
        if (bad) { kv_free(&nw); rc = fail(err, err_sz, "out of memory", NULL); break; }
        if (!kv_eq(&nw, &r->kits)) {
            gj_buf b;
            gj_buf_init(&b);
            kits_text(&b, &nw);
            if (cuts) cuts_add(cuts, r->span.s, r->span.e, &b);
            else gj_buf_free(&b);
            if (want) {
                want->v[want->n].slot = r->slot;
                want->v[want->n].kits = nw;
                want->n++;
                memset(&nw, 0, sizeof nw);
            }
            (*changed)++;
        }
        kv_free(&nw);
    }
    recs_free(&recs);
    if (rc && want) recs_free(want);
    return rc;
}

/* the read-back of a write: the section holds exactly the planned kit lists in the records that changed */
static int want_holds(const uint8_t *t, size_t n, int who, const recs_t *want) {
    if (!want || !want->n) return 1;
    recs_t now;
    char e[64];
    if (records(t, n, who, &now, e, sizeof e) < 0) return 0;
    int ok = 1;
    for (size_t i = 0; i < want->n && ok; i++) {
        int hit = 0;
        for (size_t q = 0; q < now.n && !hit; q++)
            if (now.v[q].slot == want->v[i].slot) hit = kv_eq(&now.v[q].kits, &want->v[i].kits);
        ok = hit;
    }
    recs_free(&now);
    return ok;
}

/* _cache_extras: the render cache's new text, or why it is left as the game wrote it */
static void cache_extras(const uint8_t *t, int who, const worn_t *stp, const kv_t *nwp, const kv_t *drawnp, int drawn_cached,
                         const kv_t *lookedp, const look_t *p, const uint32_t *gone, size_t ngone, cuts_t *cuts, info_t *info) {
    const worn_t st = *stp;
    const kv_t nw = *nwp, drawn = *drawnp, looked = *lookedp;
    if (st.has_cache) {
        ents_t entries = {0};
        for (size_t i = 0; i < st.n_cache; i++) ents_push(&entries, (bytes_t){t + st.cache[i].s, st.cache[i].e - st.cache[i].s});
        int ours_ok = 1, ours_cached = 0;
        for (size_t i = 0; i < entries.n; i++) {
            uint32_t k;
            if (kitid(entries.v[i].p, entries.v[i].n, &k) < 0) { ours_ok = 0; break; }
            if (in_cache(k)) ours_cached = 1;
        }
        if (!ours_ok) {
            if (drawn_cached) snprintf(info->cache_skipped, sizeof info->cache_skipped, "entry");
        } else if (drawn_cached || ours_cached) {
            const char *why = NULL;
            ents_t got = {0};
            kv_t dl = {0};
            kv_copy(&dl, &drawn);
            kv_copy(&dl, &looked);
            if (entries.n < CACHE_N) why = "short";
            else {
                cache_for(&entries, &dl, who, p, gone, ngone, &got);
                if (!ours_cached) {                         /* first write: the way back must be exact */
                    kv_t back = {0};
                    for (size_t i = 0; i < nw.n; i++) if (!in_cache(nw.v[i].k)) kv_push(&back, nw.v[i].k, nw.v[i].s);
                    ents_t again = {0};
                    cache_for(&got, &back, who, NULL, NULL, 0, &again);
                    if (ngone && !ents_eq(&again, &entries)) {
                        ents_free(&got);
                        cache_for(&entries, &dl, who, p, NULL, 0, &got);
                        ents_free(&again);
                        cache_for(&got, &back, who, NULL, NULL, 0, &again);
                    }
                    if (!ents_eq(&again, &entries)) why = "layout";
                    ents_free(&again);
                    kv_free(&back);
                }
            }
            if (why) {
                if (drawn_cached) snprintf(info->cache_skipped, sizeof info->cache_skipped, "%s", why);
                ents_free(&got);
            } else if (!ents_eq(&got, &entries)) {
                gj_buf b;
                gj_buf_init(&b);
                gj_buf_putc(&b, '[');
                for (size_t i = 0; i < got.n; i++) {
                    if (i) gj_buf_putc(&b, ',');
                    gj_buf_put(&b, got.v[i].p, got.v[i].n);
                }
                gj_buf_putc(&b, ']');
                if (cuts) cuts_add(cuts, st.cache_span.s, st.cache_span.e, &b);
                else gj_buf_free(&b);
                info->cache_set = 1;
                info->cache = got;
            } else {
                ents_free(&got);
            }
            kv_free(&dl);
        }
        ents_free(&entries);
    } else if (drawn_cached) {
        snprintf(info->cache_skipped, sizeof info->cache_skipped, "missing");
    }
}

static int extras(const uint8_t *t, size_t n, int who, const look_t *p, unsigned parts, const look_t *own, cuts_t *cuts,
                  info_t *info, char *err, size_t err_sz) {
    memset(info, 0, sizeof *info);
    worn_t st;
    if (worn_state(t, n, who, &st, err, err_sz) < 0) return -1;
    char wd[12];
    snprintf(wd, sizeof wd, "%08x", WORN);
    if (!st.has_kits) {
        worn_free(&st);
        if ((p->flags & F_CW) || p->l[L_WORN].n) return fail(err, err_sz, "looks_layout", wd);
        return 0;
    }
    if (st.kits_odd) { worn_free(&st); return fail(err, err_sz, "looks_layout", wd); }
    kv_t nw = {0};
    int rc = worn_for(who, &st.kits, p, parts, own, &nw);
    if (rc) { worn_free(&st); kv_free(&nw); return fail(err, err_sz, "out of memory", NULL); }
    if (!kv_eq(&nw, &st.kits)) {
        gj_buf b;
        gj_buf_init(&b);
        kits_text(&b, &nw);
        if (cuts) cuts_add(cuts, st.kits_span.s, st.kits_span.e, &b);
        else gj_buf_free(&b);
        info->worn_set = 1;
        kv_copy(&info->worn, &nw);
    }
    /* drawn: the worn pieces that take an entry (never the player's own facial hair) */
    kv_t drawn = {0};
    int drawn_cached = 0;
    for (size_t i = 0; i < nw.n; i++) {
        uint32_t k = nw.v[i].k;
        if (kv_has(&p->l[L_WORN], k) || !A_GROOM(ka(who, k))) {
            kv_push(&drawn, k, nw.v[i].s);
            if (in_cache(k)) drawn_cached = 1;
        }
    }
    kv_t looked = {0};
    if (p->flags & F_CW)
        for (size_t i = 0; i < p->l[L_LOOKED].n; i++) {
            int g = mine_group(p, p->l[L_LOOKED].v[i].k);
            if (g && (parts & (1u << g))) kv_push(&looked, p->l[L_LOOKED].v[i].k, BASE);
        }
    uint32_t *gone = malloc(sizeof(uint32_t) * (st.kits.n + 1));
    size_t ngone = 0;
    if (gone && (parts & (1u << G_HAIR)))
        for (size_t i = 0; i < st.kits.n; i++) {
            uint32_t k = st.kits.v[i].k;
            if (A_STYLEKIT(ka(who, k)) && !kv_has(&nw, k) && !u32_in(gone, ngone, k)) gone[ngone++] = k;
        }
    cache_extras(t, who, &st, &nw, &drawn, drawn_cached, &looked, p, gone, ngone, cuts, info);
    /* both outfit pointers on the worn record when the look's pieces are drawn from it */
    if ((p->flags & F_CW) || drawn_cached)
        for (int q = 0; q < 2; q++)
            if (st.has_ptr[q] && st.ptr[q] != WORN) {
                gj_buf b;
                gj_buf_init(&b);
                gj_buf_printf(&b, "{\"$data\":\"0x%08x\"}", WORN);
                if (cuts) cuts_add(cuts, st.ptr_span[q].s, st.ptr_span[q].e, &b);
                else gj_buf_free(&b);
                info->ptr_set[q] = 1;
            }
    free(gone);
    kv_free(&drawn);
    kv_free(&looked);
    kv_free(&nw);
    worn_free(&st);
    return 0;
}

static int cmp_cut_desc(const void *a, const void *b) {
    const cut_t *x = a, *y = b;
    return x->s < y->s ? 1 : (x->s > y->s ? -1 : 0);
}

static int apply_cuts(const uint8_t *t, size_t n, cuts_t *c, uint8_t **out, size_t *out_len) {
    gj_edits ed;
    gj_edits_init(&ed);
    qsort(c->v, c->n, sizeof(cut_t), cmp_cut_desc);
    int rc = 0;
    for (size_t i = 0; i < c->n && !rc; i++)
        if (gj_edits_add(&ed, c->v[i].s, c->v[i].e, c->v[i].text.data ? c->v[i].text.data : "", c->v[i].text.len) < 0) rc = -1;
    if (!rc && gj_edits_apply(&ed, t, n, out, out_len) < 0) rc = -1;
    gj_edits_free(&ed);
    return rc;
}

/* cuts_style(): whether this look takes the character's hairstyle row out */
static int cuts_style(int who, const look_t *p, unsigned parts) {
    if (!(parts & (1u << G_HAIR)) || p->is_own) return 0;
    uint32_t st[64];
    if (who == 0) return look_styles(p, st, 64) > 0;
    if ((p->flags & F_CW) || p->src == S_OWN || p->src == S_STORY) return 0;
    for (size_t i = 0; i < p->l[L_HAIR].n; i++) {
        uint32_t a = ka(who, p->l[L_HAIR].v[i].k);
        if (A_ROLE(a) == R_HAIR && !A_OWNROLE(a)) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- the kept copy (restore) */

#define MAX_COPY_RECS 16
struct g6_look_restore {
    int n;
    uint32_t slot[MAX_COPY_RECS];
    kv_t kits[MAX_COPY_RECS];
    int has_ptr;
    uint32_t ptr[2];
    int has_barber;
    g6_style_copy_t barber;
    long long size;
};

void g6_looks_free(g6_look_choice_t *c) {
    for (int w = 0; w < 2; w++) {
        struct g6_look_restore *r = c->pick[w].restore;
        if (!r) continue;
        for (int i = 0; i < r->n; i++) kv_free(&r->kits[i]);
        free(r);
        c->pick[w].restore = NULL;
    }
}

static const kv_t *copy_rec(const struct g6_look_restore *r, uint32_t slot) {
    const kv_t *at = NULL;
    for (int i = 0; i < r->n; i++) if (r->slot[i] == slot) at = &r->kits[i];   /* a dict: the last wins */
    return at;
}

/* kept(): the kits no look changes, in order */
static int kept_eq(int who, const kv_t *a, const kv_t *b) {
    size_t i = 0, j = 0;
    for (;;) {
        while (i < a->n && (A_GROUP(ka(who, a->v[i].k)) != G_NONE || A_SHOPPIERCE(ka(who, a->v[i].k)))) i++;
        while (j < b->n && (A_GROUP(ka(who, b->v[j].k)) != G_NONE || A_SHOPPIERCE(ka(who, b->v[j].k)))) j++;
        if (i >= a->n || j >= b->n) return i >= a->n && j >= b->n;
        if (a->v[i].k != b->v[j].k || a->v[i].s != b->v[j].s) return 0;
        i++;
        j++;
    }
}

static int plan_restore(const uint8_t *t, size_t n, int who, const struct g6_look_restore *r, cuts_t *cuts, int *changed,
                        char *err, size_t err_sz) {
    recs_t recs;
    *changed = 0;
    if (records(t, n, who, &recs, err, err_sz) < 0) return -1;
    int rc = 0;
    char d[12];
    for (int i = 0; i < r->n && !rc; i++) {
        if (r->slot[i] == WORN) continue;          /* extras() puts the worn record back */
        if (copy_rec(r, r->slot[i]) != &r->kits[i]) continue;
        rec_t *rec = NULL;
        for (size_t q = 0; q < recs.n; q++) if (recs.v[q].slot == r->slot[i]) rec = &recs.v[q];
        snprintf(d, sizeof d, "%08x", r->slot[i]);
        if (!rec) { rc = fail(err, err_sz, "restore_mismatch", d); break; }
        if (rec->odd) { rc = fail(err, err_sz, "looks_layout", d); break; }
        if (!kept_eq(who, &rec->kits, &r->kits[i])) { rc = fail(err, err_sz, "restore_mismatch", d); break; }
        int head = 0;
        for (size_t q = 0; q < r->kits[i].n; q++) head |= is_head(who, r->kits[i].v[q].k);
        if (!head) { rc = fail(err, err_sz, "restore_mismatch", d); break; }
        if (!kv_eq(&rec->kits, &r->kits[i])) {
            gj_buf b;
            gj_buf_init(&b);
            kits_text(&b, &r->kits[i]);
            if (cuts) cuts_add(cuts, rec->span.s, rec->span.e, &b);
            else gj_buf_free(&b);
            (*changed)++;
        }
    }
    recs_free(&recs);
    return rc;
}

static int extras_restore(const uint8_t *t, size_t n, int who, const struct g6_look_restore *r, cuts_t *cuts,
                          info_t *info, char *err, size_t err_sz) {
    memset(info, 0, sizeof *info);
    worn_t st;
    if (worn_state(t, n, who, &st, err, err_sz) < 0) return -1;
    if (!st.has_kits) { worn_free(&st); return 0; }
    char wd[12];
    snprintf(wd, sizeof wd, "%08x", WORN);
    if (st.kits_odd) { worn_free(&st); return fail(err, err_sz, "looks_layout", wd); }
    kv_t nw = {0};
    const kv_t *back = copy_rec(r, WORN);
    if (back) kv_copy(&nw, back);
    else
        for (size_t i = 0; i < st.kits.n; i++)
            if (!A_WORNKITS(ka(who, st.kits.v[i].k))) kv_push(&nw, st.kits.v[i].k, st.kits.v[i].s);
    if (!kv_eq(&nw, &st.kits)) {
        gj_buf b;
        gj_buf_init(&b);
        kits_text(&b, &nw);
        if (cuts) cuts_add(cuts, st.kits_span.s, st.kits_span.e, &b);
        else gj_buf_free(&b);
        info->worn_set = 1;
        kv_copy(&info->worn, &nw);
    }
    kv_t drawn = {0}, looked = {0};
    int drawn_cached = 0;
    for (size_t i = 0; i < nw.n; i++)
        if (!A_GROOM(ka(who, nw.v[i].k))) {
            kv_push(&drawn, nw.v[i].k, nw.v[i].s);
            if (in_cache(nw.v[i].k)) drawn_cached = 1;
        }
    cache_extras(t, who, &st, &nw, &drawn, drawn_cached, &looked, NULL, NULL, 0, cuts, info);
    if (r->has_ptr)
        for (int q = 0; q < 2; q++)
            if (st.has_ptr[q] && st.ptr[q] != r->ptr[q]) {
                gj_buf b;
                gj_buf_init(&b);
                gj_buf_printf(&b, "{\"$data\":\"0x%08x\"}", r->ptr[q]);
                if (cuts) cuts_add(cuts, st.ptr_span[q].s, st.ptr_span[q].e, &b);
                else gj_buf_free(&b);
                info->ptr_set[q] = 1;
            }
    kv_free(&drawn);
    kv_free(&nw);
    worn_free(&st);
    return 0;
}

/* wears_row: the copy wears the kept row's hairstyle, or no hairstyle at all */
static int wears_row(int who, const struct g6_look_restore *r, uint32_t item) {
    int styles = 0;
    for (int i = 0; i < r->n; i++)
        for (size_t q = 0; q < r->kits[i].n; q++) {
            uint32_t k = r->kits[i].v[q].k;
            if (is_look_style(who, k)) {
                styles = 1;
                if (k == item) return 1;
            }
        }
    return !styles;
}

/* money.repad with the kept copy's length: only the zero padding at the end moves */
static int looks_resize(gjsav_t *j, size_t size) {
    if (!size || j->size < 16) return 0;
    const uint8_t *b = j->buf;
    uint32_t n = 0, a, c;
    memcpy(&a, b + 8, 4);
    memcpy(&c, b + 12, 4);
    n = a + c;
    if (!n || 16 + 20 * (size_t)n > j->size) return 0;
    uint32_t off, len;
    memcpy(&off, b + 16 + 20 * (n - 1) + 12, 4);
    memcpy(&len, b + 16 + 20 * (n - 1) + 16, 4);
    size_t end = (size_t)off + len;
    if (end > j->size) return 0;
    size_t tail = j->size - end < 4 ? j->size - end : 4;
    size_t content = end + tail;
    size_t bare = content + 2 + ((size_t)(-(long long)(content + 2)) & 15);
    size_t keep;
    if (bare <= size) keep = content;
    else {
        if (content >= size) return 0;
        for (size_t i = content; i < j->size; i++) if (b[i]) return 0;
        keep = content;
    }
    uint8_t *nb = realloc(j->buf, size);
    if (!nb) return -1;
    if (size > keep) memset(nb + keep, 0, size - keep);
    j->buf = nb;
    j->size = size;
    return 0;
}

/* ---------------------------------------------------------------- choices */

int g6_looks_parse(const uint8_t *t, size_t n, gj_span obj, g6_look_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof *out);
    if (t[obj.s] != '{') return fail(err, err_sz, "bad_request", "looks is not an object");
    int experimental = 0;
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj.s, i, &k, &v);
        if (r < 0) return fail(err, err_sz, "bad_request", "looks is malformed");
        if (r == 1) break;
        if (key_eq(t, k, "experimental")) {
            experimental = gj_tok_raw_eq(t, v, "true");
            continue;
        }
        int who = key_eq(t, k, "lucia") ? 0 : (key_eq(t, k, "jason") ? 1 : -1);
        if (who < 0 || t[v.s] != '{') return fail(err, err_sz, "bad_request", "looks names lucia or jason");
        g6_look_pick_t *pk = &out->pick[who];
        pk->set = 1;
        pk->parts = 0;
        int has_size = 0, nkeys = 0;
        for (size_t q = 0;; q++) {
            gj_span ck, cv;
            int rr = gj_member_n(t, n, v.s, q, &ck, &cv);
            if (rr < 0) return fail(err, err_sz, "bad_request", WHO[who]);
            if (rr == 1) break;
            nkeys++;
            if (key_eq(t, ck, "preset")) {
                if (gj_tok_str(t, cv, pk->preset, sizeof pk->preset) < 0) return fail(err, err_sz, "bad_request", WHO[who]);
            } else if (key_eq(t, ck, "ownSkin")) {
                if (gj_tok_raw_eq(t, cv, "true")) pk->own_skin = 1;
                else if (!gj_tok_raw_eq(t, cv, "false")) return fail(err, err_sz, "bad_request", WHO[who]);
            } else if (key_eq(t, ck, "restore")) {
                if (t[cv.s] != '{') return fail(err, err_sz, "bad_request", WHO[who]);
                struct g6_look_restore *r = calloc(1, sizeof *r);
                if (!r) return fail(err, err_sz, "out of memory", NULL);
                pk->restore = r;
                for (size_t z = 0;; z++) {
                    gj_span rk, rv;
                    int r3 = gj_member_n(t, n, cv.s, z, &rk, &rv);
                    if (r3 < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                    if (r3 == 1) break;
                    if (key_eq(t, rk, "records")) {
                        if (t[rv.s] != '{') return fail(err, err_sz, "bad_request", WHO[who]);
                        for (size_t y = 0;; y++) {
                            gj_span sk, sv;
                            int r4 = gj_member_n(t, n, rv.s, y, &sk, &sv);
                            if (r4 < 0 || r->n >= MAX_COPY_RECS) return fail(err, err_sz, "bad_request", WHO[who]);
                            if (r4 == 1) break;
                            uint32_t slot;
                            if (sk.e - sk.s != 8 || hex8(t + sk.s, &slot) < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                            gj_span *els = NULL;
                            size_t ne = 0;
                            if (elements(t, n, sv.s, &els, &ne) < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                            r->slot[r->n] = slot;
                            for (size_t x = 0; x < ne; x++) {
                                gj_span *pr = NULL;
                                size_t np = 0;
                                char h1[12], h2[12];
                                uint32_t k1, k2;
                                if (elements(t, n, els[x].s, &pr, &np) < 0 || np != 2 || gj_tok_str(t, pr[0], h1, sizeof h1) < 0 ||
                                    gj_tok_str(t, pr[1], h2, sizeof h2) < 0 || strlen(h1) != 8 || strlen(h2) != 8 ||
                                    hex8((const uint8_t *)h1, &k1) < 0 || hex8((const uint8_t *)h2, &k2) < 0) {
                                    free(pr);
                                    free(els);
                                    return fail(err, err_sz, "bad_request", WHO[who]);
                                }
                                kv_push(&r->kits[r->n], k1, k2);
                                free(pr);
                            }
                            free(els);
                            r->n++;
                        }
                    } else if (key_eq(t, rk, "size")) {
                        if (gj_i64(t, rv, &r->size) < 0 || r->size <= 0 || r->size >= (1LL << 31))
                            return fail(err, err_sz, "bad_request", WHO[who]);
                    } else if (key_eq(t, rk, "worn")) {
                        gj_span av, lv;
                        char h1[12], h2[12];
                        if (member_last(t, n, rv.s, "active", &av) != 0 || member_last(t, n, rv.s, "last", &lv) != 0 ||
                            gj_tok_str(t, av, h1, sizeof h1) < 0 || gj_tok_str(t, lv, h2, sizeof h2) < 0 || strlen(h1) != 8 ||
                            strlen(h2) != 8 || hex8((const uint8_t *)h1, &r->ptr[0]) < 0 || hex8((const uint8_t *)h2, &r->ptr[1]) < 0)
                            return fail(err, err_sz, "bad_request", WHO[who]);
                        r->has_ptr = 1;
                    } else if (key_eq(t, rk, "barber")) {
                        g6_style_copy_t *bc = &r->barber;
                        gj_span v1;
                        long long x;
                        char hx[16];
                        if (member_last(t, n, rv.s, "pos", &v1) || gj_i64(t, v1, &x) < 0 || x < 0) return fail(err, err_sz, "bad_request", "barber");
                        bc->pos = (size_t)x;
                        if (member_last(t, n, rv.s, "at", &v1) || gj_i64(t, v1, &x) < 0 || x < 0) return fail(err, err_sz, "bad_request", "barber");
                        bc->at = (size_t)x;
                        if (member_last(t, n, rv.s, "n", &v1) || gj_i64(t, v1, &x) < 0 || x < 1) return fail(err, err_sz, "bad_request", "barber");
                        bc->n = (size_t)x;
                        if (member_last(t, n, rv.s, "items", &v1) || gj_i64(t, v1, &x) < 0 || x < 1) return fail(err, err_sz, "bad_request", "barber");
                        bc->items = (size_t)x;
                        if (member_last(t, n, rv.s, "entry", &v1) || gj_tok_str(t, v1, bc->entry, sizeof bc->entry) < 0 ||
                            member_last(t, n, rv.s, "guid", &v1) || gj_tok_str(t, v1, bc->guid, sizeof bc->guid) < 0 ||
                            member_last(t, n, rv.s, "item", &v1) || gj_tok_str(t, v1, hx, sizeof hx) < 0 || strlen(hx) != 8 ||
                            hex8((const uint8_t *)hx, &bc->item) < 0)
                            return fail(err, err_sz, "bad_request", "barber");
                        gj_span *els = NULL;
                        size_t ne = 0;
                        if (member_last(t, n, rv.s, "row", &v1) || elements(t, n, v1.s, &els, &ne) < 0 || ne > 16) {
                            free(els);
                            return fail(err, err_sz, "bad_request", "barber");
                        }
                        for (size_t q = 0; q < ne; q++)
                            if (gj_tok_str(t, els[q], bc->row[q], sizeof bc->row[q]) < 0) { free(els); return fail(err, err_sz, "bad_request", "barber"); }
                        bc->ncols = (int)ne;
                        free(els);
                        r->has_barber = 1;
                    } else {
                        return fail(err, err_sz, "bad_request", "unsupported restore copy");
                    }
                }
                if (!r->n) return fail(err, err_sz, "bad_request", WHO[who]);
            } else if (key_eq(t, ck, "shape")) {
                /* _sliders(): {layer: kit, or "" to take that control's kit out}, every layer one of the sliders, every kit
                 * an amount of that layer's slider */
                if (t[cv.s] != '{') return fail(err, err_sz, "bad_request", WHO[who]);
                pk->shape_n = 0;
                for (size_t z = 0;; z++) {
                    gj_span sk, sv;
                    int r3 = gj_member_n(t, n, cv.s, z, &sk, &sv);
                    if (r3 < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                    if (r3 == 1) break;
                    uint32_t layer, kit = 0;
                    char hx[16], chk[12];
                    if (sk.e - sk.s != 8 || hex8(t + sk.s, &layer) < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                    snprintf(chk, sizeof chk, "%08x", layer);
                    int si = memcmp(chk, t + sk.s, 8) ? -1 : slider_index(layer);
                    if (si < 0 || t[sv.s] != '"' || gj_tok_str(t, sv, hx, sizeof hx) < 0)
                        return fail(err, err_sz, "bad_request", WHO[who]);
                    if (hx[0]) {
                        if (strlen(hx) != 8 || hex8((const uint8_t *)hx, &kit) < 0) return fail(err, err_sz, "bad_request", WHO[who]);
                        snprintf(chk, sizeof chk, "%08x", kit);
                        if (strcmp(chk, hx) || slider_of_kit(kit) != si) return fail(err, err_sz, "bad_request", WHO[who]);
                    }
                    int at = -1;
                    for (int q = 0; q < pk->shape_n; q++) if (pk->shape_layer[q] == layer) at = q;
                    if (at < 0) {
                        if (pk->shape_n >= G6_SL_N) return fail(err, err_sz, "bad_request", WHO[who]);
                        at = pk->shape_n++;
                    }
                    pk->shape_layer[at] = layer;
                    pk->shape_kit[at] = kit;
                }
                if (!pk->shape_n) return fail(err, err_sz, "bad_request", WHO[who]);
                /* sorted by layer (sorted(pick.items())) */
                for (int a = 1; a < pk->shape_n; a++)
                    for (int q = a; q > 0 && pk->shape_layer[q - 1] > pk->shape_layer[q]; q--) {
                        uint32_t x = pk->shape_layer[q], y = pk->shape_kit[q];
                        pk->shape_layer[q] = pk->shape_layer[q - 1]; pk->shape_kit[q] = pk->shape_kit[q - 1];
                        pk->shape_layer[q - 1] = x; pk->shape_kit[q - 1] = y;
                    }
            } else if (key_eq(t, ck, "resetShape")) {
                if (!gj_tok_raw_eq(t, cv, "true")) return fail(err, err_sz, "bad_request", WHO[who]);
                pk->reset = 1;
            } else if (key_eq(t, ck, "size")) {
                /* a shape alone: the length of the file the own look's copy was kept from (a take-out gives that file back) */
                long long v;
                for (size_t z = cv.s; z < cv.e; z++)
                    if (t[z] < '0' || t[z] > '9') return fail(err, err_sz, "bad_request", WHO[who]);
                if (gj_i64(t, cv, &v) < 0 || v <= 0 || v >= (1LL << 31)) return fail(err, err_sz, "bad_request", WHO[who]);
                pk->size = v;
                has_size = 1;
            } else if (key_eq(t, ck, "parts")) {
                gj_span *els = NULL;
                size_t ne = 0;
                if (elements(t, n, cv.s, &els, &ne) < 0 || !ne) { free(els); return fail(err, err_sz, "bad_request", WHO[who]); }
                for (size_t z = 0; z < ne; z++) {
                    if (gj_tok_streq(t, els[z], "face")) pk->parts |= 1u << G_FACE;
                    else if (gj_tok_streq(t, els[z], "hair")) pk->parts |= 1u << G_HAIR;
                    else if (gj_tok_streq(t, els[z], "body")) pk->parts |= 1u << G_BODY;
                    else if (gj_tok_streq(t, els[z], "outfit")) pk->parts |= 1u << G_OUTFIT;
                    else { free(els); return fail(err, err_sz, "bad_request", WHO[who]); }
                }
                free(els);
                pk->parts_given = 1;
            } else {
                return fail(err, err_sz, "bad_request", "unsupported look choice");
            }
        }
        if (pk->reset) {                             /* resetShape: take every slider kit out, alone */
            if (nkeys != 1) return fail(err, err_sz, "bad_request", WHO[who]);
        } else if (!pk->preset[0] && !pk->restore) {   /* body sliders alone */
            if (!pk->shape_n || pk->parts_given || pk->own_skin) return fail(err, err_sz, "bad_request", WHO[who]);
        } else {
            if (!pk->preset[0] == !pk->restore || has_size || (pk->restore && pk->shape_n))
                return fail(err, err_sz, "bad_request", WHO[who]);
        }
    }
    if (!experimental) return fail(err, err_sz, "experimental_off", NULL);
    if (!out->pick[0].set && !out->pick[1].set) return fail(err, err_sz, "bad_request", "looks names no character");
    return 0;
}

/* _choice for a preset: the look (with ownSkin) and the parts it writes */
static int choose(int who, const g6_look_pick_t *pk, look_t *p, unsigned *parts, char *err, size_t err_sz) {
    int idx = find_preset(who, pk->preset);
    if (idx < 0) return fail(err, err_sz, "not_offered", find_preset(!who, pk->preset) >= 0 ? WHO[!who] : NULL);
    if (look_make(idx, p) < 0) return fail(err, err_sz, "out of memory", NULL);
    if (p->flags & F_RECIPE) { look_free(p); return fail(err, err_sz, "not_offered", "recipe looks aren't written yet"); }
    unsigned want = pk->parts_given ? pk->parts
                                    : ((p->flags & F_CW) ? 0x1eu : ((1u << G_FACE) | (1u << G_HAIR) | (1u << G_BODY)));
    unsigned got = 0;
    for (int g = G_FACE; g <= G_OUTFIT; g++) {
        if (!(want & (1u << g))) continue;
        int has = g == G_OUTFIT ? p->l[L_OUTFIT].n > 0 : group_has(p, g);
        if (has && (g != G_OUTFIT || (p->flags & F_CW) || p->l[L_PIECES].n)) got |= 1u << g;
    }
    if (!got) { look_free(p); return fail(err, err_sz, "bad_request", WHO[who]); }
    if (pk->own_skin) {
        if (!(p->flags & F_SKINUNSURE)) { look_free(p); return fail(err, err_sz, "bad_request", WHO[who]); }
        look_own_skin(p);
    }
    *parts = got;
    return 0;
}

int g6_looks_apply(gjsav_t *j, const g6_look_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    if (looks_load(err, err_sz) < 0) return -1;
    const uint8_t *t0 = NULL;
    size_t n0 = 0, si = 0;
    if (g6_section(j, SEC_LOOKS, &t0, &n0, &si, err, err_sz) < 0) return fail(err, err_sz, "looks_layout", "section");
    uint8_t *t = malloc(n0 + 1);
    if (!t) return fail(err, err_sz, "out of memory", NULL);
    memcpy(t, t0, n0);
    size_t n = n0;
    uint8_t *inv = NULL;
    size_t inv_n = 0, inv_si = 0;
    int inv_changed = 0, any = 0, rc = 0;
    long long size = 0;
    for (int who = 0; who < 2 && !rc; who++) {
        if (!c->pick[who].set) continue;
        const struct g6_look_restore *R = c->pick[who].restore;
        if (R) {
            cuts_t cuts = {0};
            info_t info;
            int changed = 0;
            if (plan_restore(t, n, who, R, &cuts, &changed, err, err_sz) < 0 ||
                extras_restore(t, n, who, R, &cuts, &info, err, err_sz) < 0) {
                cuts_free(&cuts);
                rc = -1;
                break;
            }
            const char *row_done = NULL, *row_left = NULL;
            if (R->has_barber) {
                if (!inv) {
                    const uint8_t *it = NULL;
                    if (g6_section(j, SEC_INV, &it, &inv_n, &inv_si, err, err_sz) < 0) { cuts_free(&cuts); info_free(&info); rc = -1; break; }
                    inv = malloc(inv_n + 1);
                    if (inv) memcpy(inv, it, inv_n);
                }
                if (!wears_row(who, R, R->barber.item)) row_left = "left";
                else {
                    uint8_t *ni = NULL;
                    size_t nl = 0;
                    if (g6_style_put(inv, inv_n, who, &R->barber, &ni, &nl, err, err_sz) < 0) { cuts_free(&cuts); info_free(&info); rc = -1; break; }
                    if (ni) {
                        uint8_t *again = NULL;
                        size_t al = 0;
                        char e2[64];
                        if (g6_style_put(ni, nl, who, &R->barber, &again, &al, e2, sizeof e2) < 0 || again) {
                            free(again);
                            free(ni);
                            cuts_free(&cuts);
                            info_free(&info);
                            rc = fail(err, err_sz, "verify_failed", "hairstyle row");
                            break;
                        }
                        free(inv);
                        inv = ni;
                        inv_n = nl;
                        inv_changed = 1;
                        row_done = "back";
                    }
                }
            }
            if (cuts.n || row_done) {
                uint8_t *t2 = NULL;
                size_t n2 = 0;
                if (apply_cuts(t, n, &cuts, &t2, &n2) < 0) rc = fail(err, err_sz, "verify_failed", "edit");
                if (!rc) {
                    gj_span whole;
                    info_t again;
                    int ch2 = 0;
                    cuts_t c2 = {0};
                    char e2[128];
                    if (gj_value(t2, n2, 0, &whole) < 0 || whole.e != n2 ||
                        plan_restore(t2, n2, who, R, NULL, &ch2, e2, sizeof e2) < 0 || ch2 ||
                        extras_restore(t2, n2, who, R, &c2, &again, e2, sizeof e2) < 0 || c2.n)
                        rc = fail(err, err_sz, "verify_failed", WHO[who]);
                    else info_free(&again);
                    cuts_free(&c2);
                }
                if (!rc) {
                    free(t);
                    t = t2;
                    n = n2;
                    any = 1;
                    if (R->size) size = R->size;
                    if (log) gj_buf_printf(log, "look: own look put back (%s)%s%s\n", who ? "Jason" : "Lucia",
                                           row_done ? ", hairstyle row back" : "", row_left ? ", hairstyle row left out" : "");
                } else {
                    free(t2);
                }
            }
            cuts_free(&cuts);
            info_free(&info);
            continue;
        }
        const g6_look_pick_t *pk = &c->pick[who];
        shape_t sh = {pk->shape_n, pk->shape_layer, pk->shape_kit};
        if (pk->reset || !pk->preset[0]) {              /* body sliders alone, or reset: the look records only */
            int kind = pk->reset ? PK_RESET : PK_SHAPE;
            cuts_t cuts = {0};
            recs_t want;
            int changed = 0;
            if (plan(t, n, who, kind, NULL, 0, NULL, &sh, &cuts, &changed, &want, err, err_sz) < 0) {
                cuts_free(&cuts);
                rc = -1;
                break;
            }
            if (cuts.n) {
                uint8_t *t2 = NULL;
                size_t n2 = 0;
                if (apply_cuts(t, n, &cuts, &t2, &n2) < 0) rc = fail(err, err_sz, "verify_failed", "edit");
                if (!rc) {
                    /* the read-back: valid JSON, exactly the planned kit lists, and the same edit again changes nothing */
                    gj_span whole;
                    int ch2 = 0;
                    char e2[128];
                    if (gj_value(t2, n2, 0, &whole) < 0 || whole.e != n2 ||
                        plan(t2, n2, who, kind, NULL, 0, NULL, &sh, NULL, &ch2, NULL, e2, sizeof e2) < 0 || ch2 ||
                        !want_holds(t2, n2, who, &want))
                        rc = fail(err, err_sz, "verify_failed", WHO[who]);
                }
                if (!rc) {
                    free(t);
                    t = t2;
                    n = n2;
                    any = 1;
                    if (pk->size) size = pk->size;
                    if (log) gj_buf_printf(log, "look: body sliders%s (%s)\n", pk->reset ? " reset" : "", who ? "Jason" : "Lucia");
                } else {
                    free(t2);
                }
            }
            recs_free(&want);
            cuts_free(&cuts);
            continue;
        }
        look_t p, own;
        unsigned parts = 0;
        if (choose(who, &c->pick[who], &p, &parts, err, err_sz) < 0) { rc = -1; break; }
        if (look_make(find_preset(who, "own"), &own) < 0) { look_free(&p); rc = fail(err, err_sz, "out of memory", NULL); break; }
        cuts_t cuts = {0};
        info_t info;
        int changed = 0;
        recs_t want = {0};
        if (plan(t, n, who, PK_PRESET, &p, parts, &own, &sh, &cuts, &changed, &want, err, err_sz) < 0 ||
            extras(t, n, who, &p, parts, &own, &cuts, &info, err, err_sz) < 0) {
            rc = -1;
            recs_free(&want);
            cuts_free(&cuts);
            look_free(&p);
            look_free(&own);
            break;
        }
        /* the barber hairstyle row */
        const char *row_done = NULL, *row_why = NULL;
        g6_style_copy_t copy;
        if (cuts_style(who, &p, parts)) {
            if (!inv) {
                const uint8_t *it = NULL;
                char e2[64];
                if (g6_section(j, SEC_INV, &it, &inv_n, &inv_si, e2, sizeof e2) == 0) {
                    inv = malloc(inv_n + 1);
                    if (inv) memcpy(inv, it, inv_n);
                }
            }
            if (!inv) row_why = "layout";
            else {
                uint32_t keep[64];
                int nk = look_styles(&p, keep, 64);
                uint8_t *ni = NULL;
                size_t nl = 0;
                char why[32] = {0};
                if (g6_style_cut(inv, inv_n, who, keep, (size_t)nk, &ni, &nl, &copy, why, sizeof why) < 0) {
                    rc = fail(err, err_sz, "verify_failed", "hairstyle row");
                } else if (ni) {
                    free(inv);
                    inv = ni;
                    inv_n = nl;
                    inv_changed = 1;
                    row_done = "out";
                } else {
                    row_why = why[0] ? "kept" : NULL;
                }
            }
        }
        if (!rc && (cuts.n || row_done)) {
            uint8_t *t2 = NULL;
            size_t n2 = 0;
            if (apply_cuts(t, n, &cuts, &t2, &n2) < 0) rc = fail(err, err_sz, "verify_failed", "edit");
            if (!rc) {
                /* the read-back: valid JSON, the planned records, worn record, cache and pointers, and the same edit
                 * again changes nothing */
                gj_span whole;
                info_t again;
                int ch2 = 0;
                cuts_t c2 = {0};
                char e2[128];
                if (gj_value(t2, n2, 0, &whole) < 0 || whole.e != n2 ||
                    plan(t2, n2, who, PK_PRESET, &p, parts, &own, &sh, NULL, &ch2, NULL, e2, sizeof e2) < 0 || ch2 ||
                    !want_holds(t2, n2, who, &want) ||
                    extras(t2, n2, who, &p, parts, &own, &c2, &again, e2, sizeof e2) < 0 || c2.n)
                    rc = fail(err, err_sz, "verify_failed", WHO[who]);
                else {
                    worn_t st;
                    if (worn_state(t2, n2, who, &st, e2, sizeof e2) < 0) rc = fail(err, err_sz, "verify_failed", WHO[who]);
                    else {
                        if (info.worn_set && !kv_eq(&st.kits, &info.worn)) rc = fail(err, err_sz, "verify_failed", "worn");
                        if (!rc && info.cache_set) {
                            ents_t now_c = {0};
                            for (size_t q = 0; q < st.n_cache; q++)
                                ents_push(&now_c, (bytes_t){t2 + st.cache[q].s, st.cache[q].e - st.cache[q].s});
                            if (!ents_eq(&now_c, &info.cache)) rc = fail(err, err_sz, "verify_failed", "cache");
                            ents_free(&now_c);
                        }
                        worn_free(&st);
                    }
                    info_free(&again);
                }
                cuts_free(&c2);
            }
            if (!rc) {
                free(t);
                t = t2;
                n = n2;
                any = 1;
                if (log) {
                    gj_buf_printf(log, "look: %s (%s)%s%s%s%s%s%s\n", p.name, who ? "Jason" : "Lucia",
                                  sh.n ? ", body sliders" : "", info.worn_set ? ", worn" : "", info.cache_set ? ", render cache" : "",
                                  (info.ptr_set[0] || info.ptr_set[1]) ? ", pointers" : "",
                                  row_done ? ", hairstyle row out" : "", row_why ? ", hairstyle row kept" : "");
                    if (info.cache_skipped[0]) gj_buf_printf(log, "look: render cache left as the game wrote it (%s)\n", info.cache_skipped);
                }
            } else {
                free(t2);
            }
        }
        info_free(&info);
        recs_free(&want);
        cuts_free(&cuts);
        look_free(&p);
        look_free(&own);
    }
    if (!rc && any) rc = gjsav_replace(j, si, t, n, err, err_sz);
    if (!rc && inv_changed) rc = gjsav_replace(j, inv_si, inv, inv_n, err, err_sz);   /* the same build as the looks */
    if (!rc && size && (any || inv_changed)) rc = looks_resize(j, (size_t)size) < 0 ? fail(err, err_sz, "out of memory", NULL) : 0;
    free(t);
    free(inv);
    return rc;
}

/* ---------------------------------------------------------------- read */

/* now(): which look the records hold (a preset id, or NULL with *mixed) */
static const char *look_now(int who, const recs_t *recs, int *none) {
    *none = 0;
    uint32_t heads[64];
    size_t nh = 0;
    for (size_t i = 0; i < recs->n; i++)
        if (!recs->v[i].odd)
            for (size_t q = 0; q < recs->v[i].kits.n; q++) {
                uint32_t k = recs->v[i].kits.v[q].k;
                if (is_head(who, k) && !u32_in(heads, nh, k) && nh < 64) heads[nh++] = k;
            }
    if (!nh) { *none = 1; return NULL; }
    int found[64];
    double share[64];
    int nf = 0;
    for (uint32_t i = 0; i < LK.n_presets && nf < 64; i++) {
        const preset_raw_t *r = &LK.presets[i];
        if (r->who != (uint32_t)who) continue;
        int hit = 0;
        for (uint32_t q = 0; q < r->list[L_FACE][1] && !hit; q++) {
            uint32_t k = LK.pkit[r->list[L_FACE][0] + q];
            if (anyrole(ka(who, k)) == R_HEAD && u32_in(heads, nh, k)) hit = 1;
        }
        if (!hit) continue;
        /* its look kits of another character, and the share of them the records hold */
        size_t total = 0, have = 0;
        uint32_t seen[512];
        size_t ns = 0;
        for (int l = L_FACE; l <= L_BODY; l++)
            for (uint32_t q = 0; q < r->list[l][1]; q++) {
                uint32_t k = LK.pkit[r->list[l][0] + q];
                if (A_OWNROLE(ka(who, k)) || u32_in(seen, ns, k) || ns >= 512) continue;
                seen[ns++] = k;
                total++;
                int in = 0;
                for (size_t a = 0; a < recs->n && !in; a++) in = kv_has(&recs->v[a].kits, k);
                have += in;
            }
        found[nf] = (int)i;
        share[nf++] = total ? (double)have / (double)total : 0.0;
    }
    if (nf == 1) return LK.strings + LK.presets[found[0]].id;
    if (nf > 1) {
        double top = -1;
        for (int i = 0; i < nf; i++) if (share[i] > top) top = share[i];
        int best = -1, nb = 0;
        for (int i = 0; i < nf; i++) if (share[i] == top) { best = found[i]; nb++; }
        if (nb == 1) return LK.strings + LK.presets[best].id;
        return "mixed";
    }
    return NULL;
}

int g6_looks_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    if (looks_load(err, err_sz) < 0) return -1;
    const uint8_t *t = NULL;
    size_t n = 0, si = 0;
    int have = g6_section((gjsav_t *)j, SEC_LOOKS, &t, &n, &si, err, err_sz) == 0;
    const uint8_t *inv = NULL;
    size_t inv_n = 0, inv_si = 0;
    char e2[64];
    int have_inv = g6_section((gjsav_t *)j, SEC_INV, &inv, &inv_n, &inv_si, e2, sizeof e2) == 0;
    gj_buf_puts(out, "{\"characters\":[");
    for (int who = 0; who < 2; who++) {
        gj_buf_printf(out, "%s{\"key\":\"%s\",", who ? "," : "", WHO[who]);
        recs_t recs;
        char e[160] = {0};
        if (!have || records(t, n, who, &recs, e, sizeof e) < 0) {
            gj_buf_puts(out, "\"problem\":\"");
            gj_buf_esc(out, have ? e : "looks_layout: section");
            gj_buf_puts(out, "\",\"shape\":{},\"now\":null}");
            continue;
        }
        int odd = 0;
        for (size_t i = 0; i < recs.n; i++) odd |= recs.v[i].odd;
        gj_buf_puts(out, "\"records\":[");
        for (size_t i = 0; i < recs.n; i++) gj_buf_printf(out, "%s\"%08x\"", i ? "," : "", recs.v[i].slot);
        gj_buf_puts(out, "],");
        if (odd) {
            gj_buf_puts(out, "\"problem\":\"looks_layout\",\"shape\":{},\"now\":null}");
            recs_free(&recs);
            continue;
        }
        if (!recs.n) {
            gj_buf_puts(out, "\"problem\":\"no_look\",\"shape\":{},\"now\":null}");
            recs_free(&recs);
            continue;
        }
        int none = 0;
        const char *now = look_now(who, &recs, &none);
        int own = 0;
        if (!now) {
            int other = 0;
            for (size_t i = 0; i < recs.n && !other; i++)
                for (size_t q = 0; q < recs.v[i].kits.n; q++) {
                    uint32_t a = ka(who, recs.v[i].kits.v[q].k);
                    if (A_PRESETGROUP(a) && !A_OWNROLE(a)) { other = 1; break; }
                }
            now = other ? "mixed" : "own";
        }
        own = !strcmp(now, "own");
        gj_buf_puts(out, "\"problem\":null,\"now\":\"");
        gj_buf_esc(out, now);
        /* shape_now(): {layer: kit} of the slider kits the first look record that holds any kits has; shapeAny: any body-slider
         * control kit in any record (the opt kits and the body-shape kits a slider layer holds that the sliders don't offer),
         * so an app can offer Reset */
        gj_buf_puts(out, "\",\"shape\":{");
        {
            uint32_t lay[G6_SL_N], kit[G6_SL_N];
            int nl = 0, any_ctl = 0;
            for (size_t i = 0; i < recs.n; i++)
                for (size_t q = 0; q < recs.v[i].kits.n; q++)
                    if (slider_index(shape_layer_of(recs.v[i].kits.v[q].k)) >= 0) any_ctl = 1;
            for (size_t i = 0; i < recs.n; i++) {
                if (!recs.v[i].kits.n) continue;
                for (size_t q = 0; q < recs.v[i].kits.n; q++) {
                    uint32_t k = recs.v[i].kits.v[q].k;
                    int si = slider_of_kit(k);
                    if (si < 0) continue;
                    int at = -1;
                    for (int z = 0; z < nl; z++) if (lay[z] == G6_SL_IDS[si]) at = z;
                    if (at < 0) { at = nl++; lay[at] = G6_SL_IDS[si]; }
                    kit[at] = k;
                }
                break;
            }
            for (int z = 0; z < nl; z++) gj_buf_printf(out, "%s\"%08x\":\"%08x\"", z ? "," : "", lay[z], kit[z]);
            gj_buf_printf(out, "},\"shapeAny\":%s", any_ctl ? "true" : "false");
        }
        gj_buf_puts(out, ",\"lookTattoos\":[");
        int first = 1;
        uint32_t tat[64];
        size_t nt = 0;
        for (size_t i = 0; i < recs.n; i++)
            for (size_t q = 0; q < recs.v[i].kits.n; q++) {
                uint32_t k = recs.v[i].kits.v[q].k, a = ka(who, k);
                if ((A_ROLE(a) == R_TATTOO || A_LOOKTATTOO(a)) && !A_OWNROLE(a) && !u32_in(tat, nt, k) && nt < 64) tat[nt++] = k;
            }
        for (size_t i = 1; i < nt; i++)
            for (size_t q = i; q > 0 && tat[q - 1] > tat[q]; q--) { uint32_t x = tat[q]; tat[q] = tat[q - 1]; tat[q - 1] = x; }
        for (size_t i = 0; i < nt; i++) { gj_buf_printf(out, "%s\"%08x\"", first ? "" : ",", tat[i]); first = 0; }
        gj_buf_puts(out, "]");
        worn_t st;
        char e3[64];
        int have_st = worn_state(t, n, who, &st, e3, sizeof e3) == 0;
        if (!own && have_st) {
            /* cache_missing: the worn record holds another character's pieces with an entry and the cache none */
            int worn_any = 0, hit = 0;
            for (size_t i = 0; st.has_kits && i < st.kits.n; i++) {
                uint32_t k = st.kits.v[i].k;
                if (!in_cache(k) || A_OWNROLE(ka(who, k))) continue;
                worn_any = 1;
                for (size_t q = 0; q < st.n_cache; q++) {
                    uint32_t ck;
                    if (kitid(t + st.cache[q].s, st.cache[q].e - st.cache[q].s, &ck) == 0 && ck == k) hit = 1;
                }
            }
            gj_buf_printf(out, ",\"cacheMissing\":%s", worn_any && !hit ? "true" : "false");
        }
        if (own) {
            /* the kept copy: what putting the own look back needs (Save Garage keeps it in the page) */
            gj_buf_puts(out, ",\"own\":{\"records\":{");
            for (size_t i = 0; i < recs.n; i++) {
                gj_buf_printf(out, "%s\"%08x\":[", i ? "," : "", recs.v[i].slot);
                for (size_t q = 0; q < recs.v[i].kits.n; q++)
                    gj_buf_printf(out, "%s[\"%08x\",\"%08x\"]", q ? "," : "", recs.v[i].kits.v[q].k, recs.v[i].kits.v[q].s);
                gj_buf_puts(out, "]");
            }
            if (have_st && st.has_kits && !st.kits_odd) {
                int lookish = 0;
                for (size_t i = 0; i < st.kits.n; i++) {
                    uint32_t a = ka(who, st.kits.v[i].k);
                    if (A_WORNKITS(a) && !A_GROOM(a)) lookish = 1;
                }
                if (!lookish) {
                    gj_buf_printf(out, ",\"%08x\":[", WORN);
                    for (size_t q = 0; q < st.kits.n; q++)
                        gj_buf_printf(out, "%s[\"%08x\",\"%08x\"]", q ? "," : "", st.kits.v[q].k, st.kits.v[q].s);
                    gj_buf_puts(out, "]");
                }
            }
            gj_buf_printf(out, "},\"size\":%zu", j->size);
            if (have_st && st.has_ptr[0] && st.has_ptr[1])
                gj_buf_printf(out, ",\"worn\":{\"active\":\"%08x\",\"last\":\"%08x\"}", st.ptr[0], st.ptr[1]);
            g6_style_copy_t copy;
            char why[32];
            if (have_inv && g6_style_row(inv, inv_n, who, &copy, why, sizeof why) == 0 && copy.ok) {
                gj_buf_printf(out, ",\"barber\":{\"pos\":%zu,\"row\":[", copy.pos);
                for (int c = 0; c < copy.ncols; c++) gj_buf_printf(out, "%s\"%s\"", c ? "," : "", copy.row[c]);
                gj_buf_printf(out, "],\"at\":%zu,\"entry\":\"%s\",\"n\":%zu,\"items\":%zu,\"item\":\"%08x\",\"guid\":\"%s\"}",
                              copy.at, copy.entry, copy.n, copy.items, copy.item, copy.guid);
            }
            gj_buf_puts(out, "}");
        }
        if (have_st) worn_free(&st);
        gj_buf_puts(out, "}");
        recs_free(&recs);
    }
    gj_buf_puts(out, "],\"sliders\":");
    gj_buf_puts(out, G6_SL_JSON);
    gj_buf_puts(out, ",\"risk\":\"experimental\"}");
    return 0;
}
