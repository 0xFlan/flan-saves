/* Ready or Not (PPSA18605) profile editor.
 *
 * Port of ReadyOrNotDocument, ReadyMissionAccumulator, ReadyFText and the label helpers
 * from 0xFlan/ps5-save-editor (Sources/PS5SaveEditorCore/ReadyOrNotSave.swift). Same
 * fields, ids, options and edits; see ron_save.h. Differences from the app: edits are
 * applied in request order (the app iterates a dictionary), and every apply is verified
 * by re-parsing the written components. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gvas.h"
#include "ron_save.h"

enum { K_COMMANDER, K_META, K_LEVELSTATS, K_ACHIEVEMENTS, K_UNKNOWN };

typedef enum {
    T_NONE, T_LOADOUT_STRING, T_LOADOUT_ARRAY_STRING, T_COMMANDER_BOOL, T_META_BOOL, T_ROSTER_BOOL,
    T_ROSTER_CHARACTER, T_COMPLETED_LEVEL, T_GRADE, T_LEVEL_STAT, T_ACHIEVEMENT, T_UNLOCKED_TRAIT
} ron_tkind;

typedef struct {
    ron_tkind k;
    int index, element;
    const char *prop;   /* property / field name */
    const char *str;    /* mission id / prefix / key / achievement / trait */
} ron_target;

typedef struct {
    const char *key;
    gv_file f;
    int kind;
} ron_comp;

struct ron_doc {
    rd_arena *a;
    const rd_file *inputs;
    size_t n;
    ron_comp *comps;
    size_t *keys[4];
    size_t n_keys[4];
    gf_list fields;
    ron_target *targets;  /* parallel to fields.v */
    size_t targets_cap;
    /* Flan Saves: the game's catalog (object paths) and the shared option lists made from it */
    const char *const *catalog;
    size_t ncatalog;
    gf_listdef lists[40];
    size_t nlists;
};

/* ------------------------------------------------------------------ tables */

static const char *const ready_achievements[] = {
    "EAchievement::PINE_PAINBRINGER", "EAchievement::WALNUT_WARRIOR", "EAchievement::MAHOGANY_MASOCHIST",
    "EAchievement::ARREST_WARRANT", "EAchievement::POWERS_OF_ARREST", "EAchievement::REST_FOR_THE_WICKED",
    "EAchievement::HERES_JOHNNY", "EAchievement::PEEPING_TOM", "EAchievement::SAY_HELLO",
    "EAchievement::CLICK_FROM", "EAchievement::SILLY_STRING", "EAchievement::FIRST_ARREST",
    "EAchievement::THE_EXPLOITED", "EAchievement::THE_WAR", "EAchievement::THE_LEFT_BEHIND",
    "EAchievement::THE_DECAYING_CITY", "EAchievement::THE_ABDUCTED", "EAchievement::MEDAL_OF_VALOR",
    "EAchievement::THE_WORLD", "EAchievement::THE_HERMIT", "EAchievement::THE_FOOL",
    "EAchievement::THE_HANGED_MAN", "EAchievement::WAY_OUT_WEST", "EAchievement::THE_DEVIL",
    "EAchievement::THE_MAGICIAN", "EAchievement::DUE_PROCESS", "EAchievement::BACK_TO_SCHOOL",
    "EAchievement::PANIC_ROOM", "EAchievement::CUT_TO_PIECES", "EAchievement::BEAT_COP",
    "EAchievement::HIDDEN_AND_DANGEROUS", "EAchievement::MELDONIN", "EAchievement::AFTER_THE_STORM",
    "EAchievement::FROM_HOUSE_TO_HOME", "EAchievement::YOU_WERE_READY", "EAchievement::THE_DOG_HEADS",
    "EAchievement::THE_MEEK_AND_THE_EARTH", NULL
};

static const char *const ready_traits[] = {
    "Veteran", "Intimidator", "Paramedic", "Negotiator", "MoralOfficer", "Kicker", "SBAGS", "Breacher", NULL
};

static const char *const grade_order[] = {"S", "A+", "A", "B", "C", "D", "E", "F"};
static const char *const grade_suffixes[] = {"s", "aplus", "a", "b", "c", "d", "e", "f"};
#define N_GRADES 8

static const char *const seed_missions[][4] = {
    {"ron_gas_core", "ron_gas_barricadedsuspects_core", "Gas", "gas"},
    {"ron_streamer_core", "ron_streamer_barricadedsuspects_core", "Streamer", "streamer"},
    {"ron_meth_core", "ron_meth_barricadedsuspects_core", "Meth", "meth"},
    {"ron_agency_core", "ron_agency_barricadedsuspects_core", "Agency", "agency"},
    {"ron_ridgeline_core", "ron_ridgeline_barricadedsuspects_core", "Ridgeline", "ridgeline"},
    {"ron_penthouse_core", "ron_penthouse_barricadedsuspects_core", "Penthouse", "penthouse"},
    {"ron_datacenter_core", "ron_datacenter_barricadedsuspects_core", "Datacenter", "datacenter"},
    {"ron_beachfront_core", "ron_beachfront_barricadedsuspects_core", "Beachfront", "beachfront"},
    {"ron_importer_core", "ron_importer_barricadedsuspects_core", "Importer", "importer"},
    {"ron_valley_core", "ron_valley_barricadedsuspects_core", "Valley", "valley"},
    {"ron_campus_core", "ron_campus_barricadedsuspects_core", "Campus", "campus"},
    {"ron_coyote_core", "ron_coyote_barricadedsuspects_core", "Coyote", "coyote"},
    {"ron_sins_core", "ron_sins_barricadedsuspects_core", "Sins", "sins"},
    {"ron_club_core", "ron_club_barricadedsuspects_core", "Club", "club"},
    {"ron_dealer_core", "ron_dealer_barricadedsuspects_core", "Dealer", "dealer"},
    {"ron_farm_core", "ron_farm_barricadedsuspects_core", "Farm", "farm"},
    {"ron_hospital_core", "ron_hospital_barricadedsuspects_core", "Hospital", "hospital"},
    {"ron_port_core", "ron_port_barricadedsuspects_core", "Port", "port"},
    {"ron_dorms_core", "ron_dorms_barricadedsuspects_core", "Dorms", "dorms"},
    {"ron_narcos_core", "ron_narcos_barricadedsuspects_core", "Narcos", "narcos"},
    {"ron_lawmaker_core", "ron_lawmaker_barricadedsuspects_core", "Lawmaker", "lawmaker"},
    {"ron_boat_core", "ron_boat_barricadedsuspects_core", "Boat", "boat"},
    {"ron_rig_core", "ron_rig_barricadedsuspects_core", "Rig", "rig"},
};
#define N_SEEDS (sizeof(seed_missions) / sizeof(seed_missions[0]))

/* ------------------------------------------------------------------ string helpers */

typedef struct { const char **v; size_t n, cap; } svec;

static int sv_push(rd_arena *a, svec *s, const char *x) {
    if (s->n == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 16;
        const char **nv = rd_alloc(a, cap * sizeof(*nv));
        if (!nv) return -1;
        if (s->n) memcpy(nv, s->v, s->n * sizeof(*nv));
        s->v = nv;
        s->cap = cap;
    }
    s->v[s->n++] = x;
    return 0;
}

static int sv_has(const svec *s, const char *x) {
    for (size_t i = 0; i < s->n; i++) if (!strcmp(s->v[i], x)) return 1;
    return 0;
}

static int sv_has_lower(const svec *s, const char *x) {
    for (size_t i = 0; i < s->n; i++) if (rd_ascii_lower_eq(s->v[i], x)) return 1;
    return 0;
}

static int cmp_str(const void *x, const void *y) { return strcmp(*(const char *const *)x, *(const char *const *)y); }
static void sv_sort(svec *s) { if (s->n > 1) qsort(s->v, s->n, sizeof(*s->v), cmp_str); }

/* Swift split(separator:) (empty pieces dropped): last / first piece, NULL if none. */
static const char *split_last(rd_arena *a, const char *s, char sep) {
    size_t n = strlen(s);
    while (n && s[n - 1] == sep) n--;
    if (!n) return NULL;
    size_t st = n;
    while (st && s[st - 1] != sep) st--;
    return rd_strndup(a, s + st, n - st);
}

static const char *split_first(rd_arena *a, const char *s, char sep) {
    while (*s == sep) s++;
    if (!*s) return NULL;
    const char *e = strchr(s, sep);
    return e ? rd_strndup(a, s, (size_t)(e - s)) : rd_strdup(a, s);
}

static const char *strip_prefix(const char *s, const char *p) { return rd_has_prefix(s, p) ? s + strlen(p) : s; }

static const char *strip_suffix(rd_arena *a, const char *s, const char *suf) {
    return rd_has_suffix(s, suf) ? rd_strndup(a, s, strlen(s) - strlen(suf)) : s;
}

static const char *replace_char(rd_arena *a, const char *s, char from, char to) {
    char *q = rd_strdup(a, s);
    for (char *p = q; p && *p; p++) if (*p == from) *p = to;
    return q;
}

static int is_alpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80; }

/* Foundation String.capitalized for ASCII text: a letter after a non-letter (not an
 * apostrophe) starts a word and is upper-cased, every other letter is lower-cased. */
static const char *capitalized(rd_arena *a, const char *s) {
    char *q = rd_strdup(a, s);
    unsigned char prev = 0;
    for (char *p = q; p && *p; p++) {
        unsigned char c = (unsigned char)*p;
        int start = !(is_alpha(prev) || prev == '\'');
        if (c < 0x80) {
            if (start && c >= 'a' && c <= 'z') *p = (char)(c - 32);
            else if (!start && c >= 'A' && c <= 'Z') *p = (char)(c + 32);
        }
        prev = c;
    }
    return q;
}

/* split("_") (empty dropped) .map(capitalized) .joined(" ") */
static const char *words_capitalized(rd_arena *a, const char *s) {
    gj_buf b;
    gj_buf_init(&b);
    const char *p = s;
    int first = 1;
    while (*p) {
        while (*p == '_') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '_') e++;
        if (!first) gj_buf_putc(&b, ' ');
        first = 0;
        gj_buf_puts(&b, capitalized(a, rd_strndup(a, p, (size_t)(e - p))));
        p = e;
    }
    const char *r = rd_strdup(a, b.data ? b.data : "");
    gj_buf_free(&b);
    return r;
}

static const char *trim_ws(rd_arena *a, const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\v' || *s == '\f') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\v' ||
                 s[n - 1] == '\f'))
        n--;
    return rd_strndup(a, s, n);
}

static const char *asset_name(rd_arena *a, const char *path) {
    const char *comp = split_last(a, path, '/');
    if (!comp) comp = path;
    const char *before = split_first(a, comp, '.');
    return before ? before : comp;
}

static const char *pretty_name(rd_arena *a, const char *value) {
    if (!strcmp(value, "None") || !value[0]) return "None";
    const char *name = asset_name(a, value);
    if (rd_has_prefix(name, "Null_")) return "None";
    static const char *const p1[] = {"Primary_", "Secondary_", NULL};
    static const char *const p2[] = {"BP_", "Scope_", "Grenade_", "Device_", "Armor_", "AM_", NULL};
    for (int i = 0; p1[i]; i++) name = strip_prefix(name, p1[i]);
    for (int i = 0; p2[i]; i++) name = strip_prefix(name, p2[i]);
    name = replace_char(a, name, '_', ' ');
    name = strip_prefix(name, "Helmet ");
    name = strip_prefix(name, "Facewear ");
    name = strip_prefix(name, "HelmetMount ");
    return name;
}

static const char *pretty_enum(rd_arena *a, const char *value) {
    const char *r = strstr(value, "::");
    if (!r) return value;
    return replace_char(a, r + 2, '_', ' ');
}

static const char *pretty_trait(rd_arena *a, const char *path) {
    const char *comp = split_last(a, path, '/');
    if (!comp) comp = path;
    const char *name = split_first(a, comp, '.');
    if (!name) name = comp;
    return strip_prefix(name, "RT_");
}

static const char *pretty_achievement(rd_arena *a, const char *value) {
    const char *r = strstr(value, "::");
    return words_capitalized(a, r ? r + 2 : value);
}

static const char *pretty_trait_name(rd_arena *a, const char *value) {
    int all_upper = 1;
    for (const char *p = value; *p; p++) if (*p >= 'a' && *p <= 'z') { all_upper = 0; break; }
    if (all_upper) return value;
    gj_buf b;
    gj_buf_init(&b);
    for (const char *p = value; *p; p++) {
        if (p != value && *p >= 'A' && *p <= 'Z') gj_buf_putc(&b, ' ');
        gj_buf_putc(&b, *p);
    }
    const char *r = rd_strdup(a, b.data ? b.data : "");
    gj_buf_free(&b);
    return r;
}

static const char *mission_base(rd_arena *a, const char *value) {
    const char *name = rd_ascii_lower(a, value);
    name = strip_prefix(name, "ron_");
    static const char *const sufs[] = {"_barricadedsuspects_core", "_raid_core", "_bombthreat_core", "_activeshooter_core", "_core", NULL};
    for (int i = 0; sufs[i]; i++) if (rd_has_suffix(name, sufs[i])) { name = strip_suffix(a, name, sufs[i]); break; }
    return name;
}

static const char *mission_name_from_id(rd_arena *a, const char *id) {
    const char *name = strip_prefix(id, "ron_");
    name = strip_suffix(a, name, "_core");
    return words_capitalized(a, name);
}

static const char *mission_name_from_stat(rd_arena *a, const char *key) {
    const char *name = strip_prefix(key, "ron_");
    static const char *const sufs[] = {"_barricadedsuspects_core", "_raid_core", "_bombthreat_core", "_activeShooter_core", "_core", NULL};
    for (int i = 0; sufs[i]; i++) if (rd_has_suffix(name, sufs[i])) { name = strip_suffix(a, name, sufs[i]); break; }
    return words_capitalized(a, name);
}

static const char *grade_prefix_from_id(rd_arena *a, const char *id) {
    return strip_suffix(a, strip_prefix(id, "ron_"), "_core");
}

static const char *grade_prefix_from_tag(rd_arena *a, const char *tag) {
    const char *lower = rd_ascii_lower(a, tag);
    const char *r = strstr(lower, "_grade_");
    if (!r || r == lower) return NULL;
    return rd_strndup(a, lower, (size_t)(r - lower));
}

static const char *current_grade(rd_arena *a, const char *prefix, const svec *tags) {
    const char *lp = rd_printf(a, "%s_grade_", rd_ascii_lower(a, prefix));
    int best = N_GRADES;
    for (size_t i = 0; i < tags->n; i++) {
        const char *lower = rd_ascii_lower(a, tags->v[i]);
        if (!rd_has_prefix(lower, lp)) continue;
        const char *suffix = lower + strlen(lp);
        for (int g = 0; g < N_GRADES; g++) if (!strcmp(grade_suffixes[g], suffix) && g < best) best = g;
    }
    return best < N_GRADES ? grade_order[best] : "None";
}

/* ------------------------------------------------------------------ mission accumulator */

typedef struct { const char *id, *stat, *name, *grade; } mission;
typedef struct { rd_arena *a; mission *v; size_t n, cap, seeds; } catalog;

enum { F_ID, F_STAT, F_GRADE };

static const char *mfield(const mission *m, int f) { return f == F_ID ? m->id : f == F_STAT ? m->stat : m->grade; }

static int cat_push(catalog *c, mission m) {
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 64;
        mission *nv = rd_alloc(c->a, cap * sizeof(*nv));
        if (!nv) return -1;
        if (c->n) memcpy(nv, c->v, c->n * sizeof(*nv));
        c->v = nv;
        c->cap = cap;
    }
    c->v[c->n++] = m;
    return 0;
}

static int cat_can_set(const catalog *c, size_t i, int f, const char *value) {
    const char *cur = mfield(&c->v[i], f);
    if (rd_ascii_lower_eq(cur, value)) return 1;
    if (!cur[0]) return 1;
    if (f == F_GRADE && i >= c->seeds) return 1;
    return 0;
}

static int base_keys(rd_arena *a, const mission *m, const char *out[3]) {
    int n = 0;
    const char *src[3] = {m->id, m->stat, m->grade};
    for (int i = 0; i < 3; i++) {
        const char *b = mission_base(a, src[i]);
        if (b[0]) out[n++] = b;
    }
    return n;
}

static long cat_find(catalog *c, const char *value, int f) {
    rd_arena *a = c->a;
    const char *lower = rd_ascii_lower(a, value);
    const char *base = mission_base(a, value);
    for (size_t i = 0; i < c->n; i++) if (rd_ascii_lower_eq(mfield(&c->v[i], f), lower)) return (long)i;
    for (size_t i = 0; i < c->n; i++) {
        if (!cat_can_set(c, i, f, value)) continue;
        const mission *m = &c->v[i];
        const char *al[3] = {m->id, m->stat, m->grade};
        for (int k = 0; k < 3; k++) if (al[k][0] && rd_ascii_lower_eq(al[k], lower)) return (long)i;
        if (base[0]) {
            const char *bk[3];
            int nb = base_keys(a, m, bk);
            for (int k = 0; k < nb; k++) if (!strcmp(bk[k], base)) return (long)i;
        }
    }
    if (rd_utf8_count(base) < 2) return -1;
    long best = -1;
    size_t best_len = 0;
    size_t bl = rd_utf8_count(base);
    for (size_t i = 0; i < c->n; i++) {
        if (!cat_can_set(c, i, f, value)) continue;
        const char *bk[3];
        int nb = base_keys(a, &c->v[i], bk);
        for (int k = 0; k < nb; k++) {
            const char *key = bk[k];
            size_t kl = rd_utf8_count(key);
            if (kl < 2) continue;
            const char *bu = rd_printf(a, "%s_", base), *ku = rd_printf(a, "%s_", key);
            if (!strcmp(key, base) || rd_has_prefix(key, bu) || rd_has_prefix(base, ku)) {
                size_t len = kl < bl ? kl : bl;
                if (len > best_len) { best_len = len; best = (long)i; }
            }
        }
    }
    return best;
}

static void cat_set_name(catalog *c, size_t i, const char *name) {
    if (!name[0]) return;
    if (!c->v[i].name[0] || (i >= c->seeds && rd_utf8_count(name) > rd_utf8_count(c->v[i].name))) c->v[i].name = name;
}

static int cat_add_completed(catalog *c, const char *id) {
    const char *clean = trim_ws(c->a, id);
    if (!clean[0]) return 0;
    long i = cat_find(c, clean, F_ID);
    if (i >= 0) {
        if (!c->v[i].id[0]) c->v[i].id = clean;
        if (!c->v[i].grade[0]) c->v[i].grade = grade_prefix_from_id(c->a, clean);
        cat_set_name(c, (size_t)i, mission_name_from_id(c->a, clean));
        return 0;
    }
    mission m = {clean, "", mission_name_from_id(c->a, clean), grade_prefix_from_id(c->a, clean)};
    return cat_push(c, m);
}

static int cat_add_stat(catalog *c, const char *key) {
    const char *clean = trim_ws(c->a, key);
    if (!clean[0]) return 0;
    long i = cat_find(c, clean, F_STAT);
    if (i >= 0) {
        if (!c->v[i].stat[0]) c->v[i].stat = clean;
        cat_set_name(c, (size_t)i, mission_name_from_stat(c->a, clean));
        return 0;
    }
    mission m = {"", clean, mission_name_from_stat(c->a, clean), ""};
    return cat_push(c, m);
}

static int cat_add_grade(catalog *c, const char *prefix) {
    const char *clean = rd_ascii_lower(c->a, trim_ws(c->a, prefix));
    if (!clean[0]) return 0;
    long i = cat_find(c, clean, F_GRADE);
    if (i >= 0) {
        c->v[i].grade = clean;
        if (!c->v[i].name[0]) c->v[i].name = words_capitalized(c->a, clean);
        return 0;
    }
    mission m = {"", "", words_capitalized(c->a, clean), clean};
    return cat_push(c, m);
}

/* ------------------------------------------------------------------ FText */

typedef struct { const uint8_t *raw; size_t len; const char *source; size_t src_s, src_e; } ftext;

static int ftext_fstring(rd_arena *a, const uint8_t *b, size_t n, size_t *pos, const char **out, size_t *s, size_t *e) {
    if (*pos + 4 > n) return -1;
    int32_t count = (int32_t)rd_le32(b + *pos);
    *s = *pos;
    *pos += 4;
    if (count == 0) { *out = ""; *e = *pos; return 0; }
    /* reuse the GVAS reader for the text itself */
    gv_node **nodes;
    (void)nodes;
    if (count > 0) {
        if ((size_t)count > n - *pos) return -1;
        size_t len = (size_t)count;
        const uint8_t *raw = b + *pos;
        *pos += len;
        while (len && raw[len - 1] == 0) len--;
        *out = rd_strndup(a, (const char *)raw, len);
    } else {
        size_t units = (size_t)(-(int64_t)count);
        if (units > (n - *pos) / 2) return -1;
        /* decode via a tiny fake FString parse: build a gv list is overkill, do it inline */
        char *o = rd_alloc(a, units * 3 + 1);
        size_t w = 0;
        const uint8_t *p = b + *pos;
        for (size_t i = 0; i < units; i++) {
            uint32_t u = (uint32_t)p[2 * i] | ((uint32_t)p[2 * i + 1] << 8);
            if (u >= 0xD800 && u < 0xDC00 && i + 1 < units) {
                uint32_t lo = (uint32_t)p[2 * i + 2] | ((uint32_t)p[2 * i + 3] << 8);
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            }
            if (u < 0x80) o[w++] = (char)u;
            else if (u < 0x800) { o[w++] = (char)(0xC0 | (u >> 6)); o[w++] = (char)(0x80 | (u & 0x3F)); }
            else if (u < 0x10000) { o[w++] = (char)(0xE0 | (u >> 12)); o[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); o[w++] = (char)(0x80 | (u & 0x3F)); }
            else { o[w++] = (char)(0xF0 | (u >> 18)); o[w++] = (char)(0x80 | ((u >> 12) & 0x3F)); o[w++] = (char)(0x80 | ((u >> 6) & 0x3F)); o[w++] = (char)(0x80 | (u & 0x3F)); }
        }
        o[w] = 0;
        *pos += units * 2;
        *out = o;
    }
    *e = *pos;
    return 0;
}

static int ftext_parse(rd_arena *a, const uint8_t *raw, size_t len, ftext *out) {
    size_t pos = 0, s, e;
    const char *x;
    if (len < 5) return -1;
    pos = 4;
    uint8_t history = raw[pos++];
    out->raw = raw;
    out->len = len;
    if (history == 0) {
        if (ftext_fstring(a, raw, len, &pos, &x, &s, &e) < 0 || ftext_fstring(a, raw, len, &pos, &x, &s, &e) < 0 ||
            ftext_fstring(a, raw, len, &pos, &out->source, &out->src_s, &out->src_e) < 0)
            return -1;
        return 0;
    }
    if (history == 0xFF) return ftext_fstring(a, raw, len, &pos, &out->source, &out->src_s, &out->src_e);
    return -1;
}

static int ftext_replace(rd_arena *a, const ftext *t, const char *src, gv_value *v) {
    gj_buf b;
    gj_buf_init(&b);
    int r = gj_buf_put(&b, t->raw, t->src_s);
    if (!r) r = gv_write_fstring(&b, src);
    if (!r && t->len > t->src_e) r = gj_buf_put(&b, t->raw + t->src_e, t->len - t->src_e);
    if (!r) { v->data = rd_memdup(a, b.data, b.len); v->len = b.len; r = v->data ? 0 : -1; }
    gj_buf_free(&b);
    return r;
}

static int ftext_make(rd_arena *a, const char *src, gv_value *v) {
    gj_buf b;
    gj_buf_init(&b);
    uint8_t z[5] = {0, 0, 0, 0, 0};
    int r = gj_buf_put(&b, z, 5);
    if (!r) r = gv_write_fstring(&b, "");
    if (!r) r = gv_write_fstring(&b, "");
    if (!r) r = gv_write_fstring(&b, src);
    if (!r) {
        memset(v, 0, sizeof(*v));
        v->k = GVK_RAW;
        v->off = -1;
        v->data = rd_memdup(a, b.data, b.len);
        v->len = b.len;
        r = v->data ? 0 : -1;
    }
    gj_buf_free(&b);
    return r;
}

/* ------------------------------------------------------------------ tree queries */

static int nodes_named(rd_arena *a, const gv_file *f, const char *name, rd_vec *out) {
    rd_vec all;
    memset(out, 0, sizeof(*out));
    if (gv_all_nodes(a, f->props, f->n_props, &all) < 0) return -1;
    for (size_t i = 0; i < all.n; i++) {
        gv_node *nd = all.v[i];
        if (!strcmp(nd->name.s, name) && rd_vec_push(a, out, nd) < 0) return -1;
    }
    return 0;
}

static int is_archival(rd_arena *a, const char *name) {
    const char *lower = rd_ascii_lower(a, name);
    static const char *const w[] = {"previous", "history", "past", "former", "archived", "removed", NULL};
    for (int i = 0; w[i]; i++) if (strstr(lower, w[i])) return 1;
    return 0;
}

static int path_archival(rd_arena *a, const svec *path) {
    for (size_t i = 0; i < path->n; i++) if (is_archival(a, path->v[i])) return 1;
    return 0;
}

static int looks_like_roster(gv_node *const *nodes, size_t n) {
    static const char *const markers[] = {"FirstName", "LastName", "Position", "MissionsPlayed", "Trait",
                                          "bTraitUnlocked", "YearsInSWAT", "StressLevel", "SerialNumber", NULL};
    int count = 0;
    for (int m = 0; markers[m]; m++) if (gv_first_named(nodes, n, markers[m])) count++;
    if (count < 2) return 0;
    return gv_first_named(nodes, n, "FirstName") || gv_first_named(nodes, n, "LastName") ||
           gv_first_named(nodes, n, "Trait") || gv_first_named(nodes, n, "Position");
}

static int bytes_look_like_roster(rd_arena *a, const gv_value *v) {
    gv_node **nodes;
    size_t n;
    const uint8_t *tr;
    size_t trl;
    if (v->k != GVK_BYTES) return 0;
    if (gv_parse_list(a, v->data, v->len, v->off, &nodes, &n, &tr, &trl) < 0) return 0;
    return looks_like_roster(nodes, n);
}

typedef struct { svec path; const char *name; rd_vec nodes; } roster_cand;

static svec path_plus(rd_arena *a, const svec *p, const char *name) {
    svec r = {0};
    for (size_t i = 0; i < p->n; i++) sv_push(a, &r, p->v[i]);
    sv_push(a, &r, name);
    return r;
}

static int roster_candidates(rd_arena *a, gv_node *const *nodes, size_t n, const svec *path, rd_vec *result) {
    for (size_t i = 0; i < n; i++) {
        gv_node *nd = nodes[i];
        svec np = path_plus(a, path, nd->name.s);
        if (nd->v.k == GVK_ARRAY) {
            rd_vec found = {0};
            for (size_t e = 0; e < nd->v.n_elems; e++) {
                gv_value *el = &nd->v.elems[e];
                if (el->k != GVK_STRUCT) continue;
                gv_node *ob = gv_first_named(el->nodes, el->n_nodes, "ObjectBytes");
                if (!ob || ob->v.k != GVK_BYTES || !bytes_look_like_roster(a, &ob->v)) continue;
                rd_vec_push(a, &found, ob);
            }
            if (found.n) {
                roster_cand *c = rd_alloc(a, sizeof(*c));
                c->path = np;
                c->name = nd->name.s;
                c->nodes = found;
                rd_vec_push(a, result, c);
            }
        }
        gv_value *v = &nd->v;
        if (v->k == GVK_STRUCT) roster_candidates(a, v->nodes, v->n_nodes, &np, result);
        else if (v->k == GVK_ARRAY || v->k == GVK_MAP || v->k == GVK_SET)
            for (size_t e = 0; e < v->n_elems; e++)
                if (v->elems[e].k == GVK_STRUCT) roster_candidates(a, v->elems[e].nodes, v->elems[e].n_nodes, &np, result);
    }
    return 0;
}

static int collect_roster_bytes(rd_arena *a, gv_node *const *nodes, size_t n, const svec *path, rd_vec *result) {
    for (size_t i = 0; i < n; i++) {
        gv_node *nd = nodes[i];
        svec np = path_plus(a, path, nd->name.s);
        if (!path_archival(a, &np) && nd->v.k == GVK_BYTES && bytes_look_like_roster(a, &nd->v)) {
            int dup = 0;
            for (size_t k = 0; k < result->n; k++) if (result->v[k] == nd) dup = 1;
            if (!dup) rd_vec_push(a, result, nd);
        }
        gv_value *v = &nd->v;
        if (v->k == GVK_STRUCT) collect_roster_bytes(a, v->nodes, v->n_nodes, &np, result);
        else if (v->k == GVK_ARRAY || v->k == GVK_MAP || v->k == GVK_SET)
            for (size_t e = 0; e < v->n_elems; e++)
                if (v->elems[e].k == GVK_STRUCT) collect_roster_bytes(a, v->elems[e].nodes, v->elems[e].n_nodes, &np, result);
    }
    return 0;
}

/* rosterObjectNodes: the ObjectBytes nodes of the squad roster. */
static rd_vec roster_object_nodes(rd_arena *a, const gv_file *f) {
    rd_vec out = {0}, all;
    if (gv_all_nodes(a, f->props, f->n_props, &all) < 0) return out;
    for (size_t i = 0; i < all.n; i++) {
        gv_node *roster = all.v[i];
        if (strcmp(roster->name.s, "RosterSaveData") || roster->v.k != GVK_STRUCT) continue;
        gv_node *chars = gv_first_named(roster->v.nodes, roster->v.n_nodes, "Characters");
        if (!chars || chars->v.k != GVK_ARRAY) continue;
        rd_vec nodes = {0};
        for (size_t e = 0; e < chars->v.n_elems; e++) {
            gv_value *el = &chars->v.elems[e];
            if (el->k != GVK_STRUCT) continue;
            gv_node *ob = gv_first_named(el->nodes, el->n_nodes, "ObjectBytes");
            if (!ob || ob->v.k != GVK_BYTES) continue;
            rd_vec_push(a, &nodes, ob);
        }
        if (nodes.n) return nodes;
    }
    rd_vec arrays = {0};
    svec root = {0};
    roster_candidates(a, f->props, f->n_props, &root, &arrays);
    rd_vec keep = {0};
    for (size_t i = 0; i < arrays.n; i++) {
        roster_cand *c = arrays.v[i];
        if (!path_archival(a, &c->path)) rd_vec_push(a, &keep, c);
    }
    for (size_t i = 0; i < keep.n; i++) {
        roster_cand *c = keep.v[i];
        if (rd_ascii_lower_eq(c->name, "characters")) return c->nodes;
    }
    static const char *const hints[] = {"character", "roster", "squad", "member", NULL};
    for (size_t i = 0; i < keep.n; i++) {
        roster_cand *c = keep.v[i];
        const char *lower = rd_ascii_lower(a, c->name);
        for (int h = 0; hints[h]; h++) if (strstr(lower, hints[h])) return c->nodes;
    }
    if (keep.n) return ((roster_cand *)keep.v[0])->nodes;
    collect_roster_bytes(a, f->props, f->n_props, &root, &out);
    return out;
}

typedef struct { int index; gv_node **nodes; size_t n; } roster_char;

static size_t roster_characters(rd_arena *a, const gv_file *f, roster_char **out) {
    rd_vec nodes = roster_object_nodes(a, f);
    roster_char *r = rd_alloc(a, (nodes.n ? nodes.n : 1) * sizeof(*r));
    size_t n = 0;
    for (size_t i = 0; i < nodes.n; i++) {
        gv_node *nd = nodes.v[i];
        const uint8_t *tr;
        size_t trl;
        if (nd->v.k != GVK_BYTES) continue;
        if (gv_parse_list(a, nd->v.data, nd->v.len, nd->v.off, &r[n].nodes, &r[n].n, &tr, &trl) < 0) continue;
        r[n].index = (int)i;
        n++;
    }
    *out = r;
    return n;
}

static gv_node **loadout_properties(rd_arena *a, const gv_file *f, int index, size_t *n) {
    gv_node *lo = gv_first_named(f->props, f->n_props, "Loadouts");
    if (!lo) {
        rd_vec named;
        nodes_named(a, f, "Loadouts", &named);
        for (size_t i = 0; i < named.n; i++) {
            gv_node *x = named.v[i];
            if (x->v.k == GVK_ARRAY) { lo = x; break; }
        }
    }
    if (!lo || lo->v.k != GVK_ARRAY || index < 0 || (size_t)index >= lo->v.n_elems) return NULL;
    gv_value *el = &lo->v.elems[index];
    if (el->k != GVK_STRUCT) return NULL;
    *n = el->n_nodes;
    return el->nodes ? el->nodes : (gv_node **)rd_alloc(a, sizeof(gv_node *));
}

static const char *string_value(gv_node *const *props, size_t n, const char *name) {
    gv_node *nd = gv_first_named(props, n, name);
    if (!nd) return NULL;
    if (nd->v.k == GVK_STRING || nd->v.k == GVK_ENUM) return nd->v.s.s;
    return NULL;
}

static int int_value(gv_node *const *props, size_t n, const char *name, long long *out) {
    gv_node *nd = gv_first_named(props, n, name);
    if (!nd || nd->v.k != GVK_INT) return 0;
    *out = nd->v.i32;
    return 1;
}

static int bool_value(gv_node *const *props, size_t n, const char *name, int *out) {
    gv_node *nd = gv_first_named(props, n, name);
    if (!nd || nd->v.k != GVK_BOOL) return 0;
    *out = nd->v.b;
    return 1;
}

static int float_value(gv_node *const *props, size_t n, const char *name, double *out) {
    gv_node *nd = gv_first_named(props, n, name);
    if (!nd) return 0;
    if (nd->v.k == GVK_FLOAT) { *out = (double)nd->v.f; return 1; }
    if (nd->v.k == GVK_DOUBLE) { *out = nd->v.d; return 1; }
    if (nd->v.k == GVK_INT) { *out = (double)nd->v.i32; return 1; }
    return 0;
}

static const char *text_source(rd_arena *a, gv_node *const *props, size_t n, const char *name) {
    gv_node *nd = gv_first_named(props, n, name);
    if (!nd) return NULL;
    ftext t;
    if (nd->v.k == GVK_RAW && ftext_parse(a, nd->v.data, nd->v.len, &t) == 0) return t.source;
    if (nd->v.k == GVK_STRING || nd->v.k == GVK_ENUM) return nd->v.s.s;
    return NULL;
}

static int bool_in_file(rd_arena *a, const gv_file *f, const char *name, int *out) {
    rd_vec named;
    nodes_named(a, f, name, &named);
    for (size_t i = 0; i < named.n; i++) {
        gv_node *nd = named.v[i];
        if (nd->v.k == GVK_BOOL) { *out = nd->v.b; return 1; }
    }
    return 0;
}

static void collection_strings(rd_arena *a, const gv_file *f, const char *name, svec *result) {
    rd_vec named;
    nodes_named(a, f, name, &named);
    for (size_t i = 0; i < named.n; i++) {
        gv_node *nd = named.v[i];
        if (nd->v.k != GVK_ARRAY && nd->v.k != GVK_SET) continue;
        for (size_t e = 0; e < nd->v.n_elems; e++) {
            gv_value *el = &nd->v.elems[e];
            if (el->k == GVK_STRING && !sv_has(result, el->s.s)) sv_push(a, result, el->s.s);
        }
    }
}

typedef struct { const char *key; gv_node **nodes; size_t n; } stat_entry;

static size_t map_entries(rd_arena *a, const gv_file *f, const char *name, stat_entry **out) {
    rd_vec named;
    nodes_named(a, f, name, &named);
    for (size_t i = 0; i < named.n; i++) {
        gv_node *nd = named.v[i];
        if (nd->v.k != GVK_MAP) continue;
        stat_entry *r = rd_alloc(a, (nd->v.n_elems ? nd->v.n_elems : 1) * sizeof(*r));
        size_t n = 0;
        for (size_t e = 0; e < nd->v.n_elems; e++) {
            if (nd->v.keys[e].k != GVK_STRING || nd->v.elems[e].k != GVK_STRUCT) continue;
            r[n].key = nd->v.keys[e].s.s;
            r[n].nodes = nd->v.elems[e].nodes;
            r[n].n = nd->v.elems[e].n_nodes;
            n++;
        }
        if (n || !nd->v.n_elems) { *out = r; return n; }
    }
    *out = NULL;
    return 0;
}

/* ------------------------------------------------------------------ classification */

static int component_kind(const gv_file *f) {
    const char *cn = f->class_name.s;
    if (rd_has_suffix(cn, "MetaGameProfile")) return K_META;
    if (rd_has_suffix(cn, "CommanderProfile")) return K_COMMANDER;
    if (rd_has_suffix(cn, "LocalAchievements")) return K_ACHIEVEMENTS;
    if (rd_has_suffix(cn, "ReadyOrNotMultiplayerProfile") || rd_has_suffix(cn, "MultiplayerProfile")) return K_LEVELSTATS;
#define HAS(nm) (gv_first_named(f->props, f->n_props, nm) != NULL)
    if (HAS("RosterSaveData") || (HAS("Loadouts") && !HAS("bHasCompletedTutorial"))) return K_COMMANDER;
    if (HAS("Achievements") || HAS("UnlockedTraits")) return K_ACHIEVEMENTS;
    if (HAS("LevelStats")) return K_LEVELSTATS;
    if (HAS("bHasCompletedTutorial") || HAS("bHasShownCommanderPopup") || HAS("LoadoutPresetMap") ||
        HAS("CustomizationPresetMap"))
        return K_META;
#undef HAS
    return K_UNKNOWN;
}

static long commander_score(rd_arena *a, const gv_file *f) {
    long score = (long)f->n_props;
    gv_node *lo = gv_first_named(f->props, f->n_props, "Loadouts");
    if (lo && lo->v.k == GVK_ARRAY) score += (long)lo->v.n_elems * 20;
    rd_vec r = roster_object_nodes(a, f);
    score += (long)r.n * 30;
    rd_vec named;
    nodes_named(a, f, "ProgressionTags", &named);
    if (named.n) score += 5;
    nodes_named(a, f, "CompletedLevels", &named);
    if (named.n) score += 5;
    return score;
}

/* ------------------------------------------------------------------ fields */

static gf_field *add_field(ron_doc *d, const char *id, const char *section, const char *label, const char *detail,
                           ron_target t) {
    gf_field *f = gf_add(d->a, &d->fields, id, section, label, detail);
    if (!f) return NULL;
    if (d->fields.n > d->targets_cap) {
        size_t cap = d->fields.cap;
        ron_target *nt = rd_alloc(d->a, cap * sizeof(*nt));
        if (!nt) return NULL;
        if (d->targets_cap) memcpy(nt, d->targets, (d->fields.n - 1) * sizeof(*nt));
        d->targets = nt;
        d->targets_cap = cap;
    }
    d->targets[d->fields.n - 1] = t;
    return f;
}

static ron_target tg(ron_tkind k) { ron_target t; memset(&t, 0, sizeof(t)); t.k = k; return t; }

static void set_toggle(gf_field *f, int v) { if (f) { f->kind = GF_TOGGLE; f->vkind = GV_TOGGLE; f->bval = v; } }
static void set_int(gf_field *f, long long lo, long long hi, long long v) {
    if (f) { f->kind = GF_INTEGER; f->min = lo; f->max = hi; f->vkind = GV_INTEGER; f->ival = v; }
}

static gf_option *opts_from(rd_arena *a, const svec *values, const char *(*pretty)(rd_arena *, const char *), size_t *n) {
    gf_option *o = rd_alloc(a, (values->n ? values->n : 1) * sizeof(*o));
    for (size_t i = 0; i < values->n; i++) { o[i].value = values->v[i]; o[i].label = pretty(a, values->v[i]); }
    *n = values->n;
    return o;
}

static void set_choice(gf_field *f, gf_option *o, size_t n, const char *v) {
    if (f) { f->kind = GF_CHOICE; f->opts = o; f->n_opts = n; f->vkind = GV_CHOICE; f->sval = v; }
}

static const char *ident(rd_arena *a, const char *s) { (void)a; return s; }

static gv_file *comp_file(ron_doc *d, int kind, size_t i) { return &d->comps[d->keys[kind][i]].f; }

static int build_fields(ron_doc *d, const gv_file *commander) {
    rd_arena *a = d->a;
    size_t nc = d->n_keys[K_COMMANDER], nm = d->n_keys[K_META], nl = d->n_keys[K_LEVELSTATS], na = d->n_keys[K_ACHIEVEMENTS];

    /* commander loadouts */
    rd_vec loadouts = {0};
    rd_vec loadout_counts = {0};
    for (int i = 0;; i++) {
        size_t n;
        gv_node **p = loadout_properties(a, commander, i, &n);
        if (!p) break;
        rd_vec_push(a, &loadouts, p);
        size_t *cnt = rd_alloc(a, sizeof(size_t));
        *cnt = n;
        rd_vec_push(a, &loadout_counts, cnt);
    }

    int b;
    for (size_t i = 0; i < nm; i++) {
        if (bool_in_file(a, comp_file(d, K_META, i), "bHasCompletedTutorial", &b)) {
            ron_target t = tg(T_META_BOOL);
            t.prop = "bHasCompletedTutorial";
            set_toggle(add_field(d, "ready.profile.tutorial", "Profile", "Tutorial completed", NULL, t), b);
            break;
        }
    }
    for (size_t i = 0; i < nm; i++) {
        if (bool_in_file(a, comp_file(d, K_META, i), "bHasShownCommanderPopup", &b)) {
            ron_target t = tg(T_META_BOOL);
            t.prop = "bHasShownCommanderPopup";
            set_toggle(add_field(d, "ready.profile.commanderPopup", "Profile", "Commander popup shown", NULL, t), b);
            break;
        }
    }
    for (size_t i = 0; i < nc; i++) {
        if (bool_in_file(a, comp_file(d, K_COMMANDER, i), "bHasUpgradedForDLC3", &b)) {
            ron_target t = tg(T_COMMANDER_BOOL);
            t.prop = "bHasUpgradedForDLC3";
            set_toggle(add_field(d, "ready.profile.dlc3", "Profile", "DLC 3 upgrade flag", NULL, t), b);
            break;
        }
    }
    for (size_t i = 0; i < nc; i++) {
        if (bool_in_file(a, comp_file(d, K_COMMANDER, i), "bGenerateRoster", &b)) {
            ron_target t = tg(T_ROSTER_BOOL);
            t.prop = "bGenerateRoster";
            set_toggle(add_field(d, "ready.profile.generateRoster", "Profile", "Generate roster",
                                 "Lets the game create a new squad roster on the next load.", t), b);
            break;
        }
    }

    roster_char *roster = NULL;
    size_t n_roster = 0;
    for (size_t i = 0; i < nc && !n_roster; i++) n_roster = roster_characters(a, comp_file(d, K_COMMANDER, i), &roster);

    svec unlocked_traits = {0};
    for (size_t i = 0; i < na; i++) collection_strings(a, comp_file(d, K_ACHIEVEMENTS, i), "UnlockedTraits", &unlocked_traits);
    svec trait_names = {0};
    for (int i = 0; ready_traits[i]; i++) sv_push(a, &trait_names, ready_traits[i]);
    {
        svec sorted = {0};
        for (size_t i = 0; i < unlocked_traits.n; i++) sv_push(a, &sorted, unlocked_traits.v[i]);
        sv_sort(&sorted);
        for (size_t i = 0; i < sorted.n; i++) if (!sv_has(&trait_names, sorted.v[i])) sv_push(a, &trait_names, sorted.v[i]);
    }
    for (size_t r = 0; r < n_roster; r++) {
        const char *path = string_value(roster[r].nodes, roster[r].n, "Trait");
        if (path) {
            const char *name = pretty_trait(a, path);
            if (!sv_has(&trait_names, name)) sv_push(a, &trait_names, name);
        }
    }

    if (!n_roster) {
        gf_field *f = add_field(d, "ready.profile.rosterStatus", "Profile", "Squad roster", NULL, tg(T_NONE));
        if (f) {
            f->kind = GF_READONLY;
            f->vkind = GV_TEXT;
            f->sval = "No squad roster in this save yet. Turn on Generate roster and load the save in the game.";
        }
    } else {
        svec trait_paths = {0};
        for (size_t i = 0; i < trait_names.n; i++)
            sv_push(a, &trait_paths, rd_printf(a, "/Game/Blueprints/Commander/Traits/RT_%s.RT_%s", trait_names.v[i], trait_names.v[i]));
        for (size_t r = 0; r < n_roster; r++) {
            const char *t = string_value(roster[r].nodes, roster[r].n, "Trait");
            if (t && !sv_has(&trait_paths, t)) sv_push(a, &trait_paths, t);
        }
        svec pos_vals = {0}, pos_labels = {0};
        static const char *const base_pos[][2] = {
            {"Reserve", "Reserve"}, {"ERosterSquadPosition::RedOne", "Red One"}, {"ERosterSquadPosition::RedTwo", "Red Two"},
            {"ERosterSquadPosition::BlueOne", "Blue One"}, {"ERosterSquadPosition::BlueTwo", "Blue Two"}};
        for (int i = 0; i < 5; i++) { sv_push(a, &pos_vals, base_pos[i][0]); sv_push(a, &pos_labels, base_pos[i][1]); }
        for (size_t r = 0; r < n_roster; r++) {
            const char *p = string_value(roster[r].nodes, roster[r].n, "Position");
            if (p && !sv_has(&pos_vals, p)) { sv_push(a, &pos_vals, p); sv_push(a, &pos_labels, pretty_enum(a, p)); }
        }
        size_t n_trait_opts;
        gf_option *trait_opts = opts_from(a, &trait_paths, pretty_trait, &n_trait_opts);

        for (size_t r = 0; r < n_roster; r++) {
            gv_node **cn = roster[r].nodes;
            size_t cnn = roster[r].n;
            int index = roster[r].index;
            const char *first = text_source(a, cn, cnn, "FirstName");
            const char *last = text_source(a, cn, cnn, "LastName");
            if (!first) first = "";
            if (!last) last = "";
            const char *position = string_value(cn, cnn, "Position");
            const char *display = first[0] && last[0] ? rd_printf(a, "%s %s", first, last) : (first[0] ? first : last);
            const char *section = rd_printf(a, "%s %d%s%s", position ? "Squad mate" : "Reserve", index + 1,
                                            display[0] ? " \xE2\x80\x94 " : "", display);
            const char *idp = rd_printf(a, "ready.roster.%d", index);
            ron_target t = tg(T_ROSTER_CHARACTER);
            t.index = index;

            gf_field *f;
            t.prop = "FirstName";
            f = add_field(d, rd_printf(a, "%s.firstName", idp), section, "First name", NULL, t);
            if (f) { f->kind = GF_TEXT; f->max_len = 32; f->vkind = GV_TEXT; f->sval = first; }
            t.prop = "LastName";
            f = add_field(d, rd_printf(a, "%s.lastName", idp), section, "Last name", NULL, t);
            if (f) { f->kind = GF_TEXT; f->max_len = 32; f->vkind = GV_TEXT; f->sval = last; }

            const char *current = position ? position : "Reserve";
            size_t np = pos_vals.n + (sv_has(&pos_vals, current) ? 0 : 1);
            gf_option *po = rd_alloc(a, np * sizeof(*po));
            for (size_t k = 0; k < pos_vals.n; k++) { po[k].value = pos_vals.v[k]; po[k].label = pos_labels.v[k]; }
            if (np > pos_vals.n) { po[pos_vals.n].value = current; po[pos_vals.n].label = pretty_enum(a, current); }
            t.prop = "Position";
            set_choice(add_field(d, rd_printf(a, "%s.position", idp), section, "Squad position", NULL, t), po, np, current);

            long long iv = 0;
            if (!int_value(cn, cnn, "MissionsPlayed", &iv)) iv = 0;
            t.prop = "MissionsPlayed";
            set_int(add_field(d, rd_printf(a, "%s.missionsPlayed", idp), section, "Missions played", NULL, t), 0, 9999, iv);

            const char *trait = string_value(cn, cnn, "Trait");
            if (trait) {
                int have = 0;
                for (size_t k = 0; k < n_trait_opts; k++) if (!strcmp(trait_opts[k].value, trait)) have = 1;
                size_t nt = n_trait_opts + (have ? 0 : 1);
                gf_option *to = rd_alloc(a, nt * sizeof(*to));
                memcpy(to, trait_opts, n_trait_opts * sizeof(*to));
                if (!have) { to[n_trait_opts].value = trait; to[n_trait_opts].label = pretty_trait(a, trait); }
                t.prop = "Trait";
                set_choice(add_field(d, rd_printf(a, "%s.trait", idp), section, "Trait", NULL, t), to, nt, trait);
            }
            int unlocked = 0;
            if (!bool_value(cn, cnn, "bTraitUnlocked", &unlocked)) unlocked = 0;
            t.prop = "bTraitUnlocked";
            set_toggle(add_field(d, rd_printf(a, "%s.traitUnlocked", idp), section, "Trait unlocked", NULL, t), unlocked);
            iv = 0;
            if (!int_value(cn, cnn, "YearsInSWAT", &iv)) iv = 0;
            t.prop = "YearsInSWAT";
            set_int(add_field(d, rd_printf(a, "%s.yearsInSWAT", idp), section, "Years in SWAT", NULL, t), 0, 99, iv);
            double stress;
            if (float_value(cn, cnn, "StressLevel", &stress)) {
                t.prop = "StressLevel";
                set_int(add_field(d, rd_printf(a, "%s.stress", idp), section, "Stress level", NULL, t), 0, 100,
                        rd_round_half_away(stress));
            }
            const char *state = string_value(cn, cnn, "State");
            if (state) {
                f = add_field(d, rd_printf(a, "%s.state", idp), section, "State", NULL, tg(T_NONE));
                if (f) { f->kind = GF_READONLY; f->vkind = GV_TEXT; f->sval = pretty_enum(a, state); }
            }
            const char *reason = string_value(cn, cnn, "RemovalReason");
            if (reason) {
                f = add_field(d, rd_printf(a, "%s.removalReason", idp), section, "Removal reason", NULL, tg(T_NONE));
                if (f) { f->kind = GF_READONLY; f->vkind = GV_TEXT; f->sval = pretty_enum(a, reason); }
            }
        }
    }

    /* mission catalog */
    svec completed = {0}, grade_tags = {0}, grade_prefixes = {0};
    for (int kind = K_COMMANDER; kind <= K_META; kind++)
        for (size_t i = 0; i < d->n_keys[kind]; i++) collection_strings(a, comp_file(d, kind, i), "CompletedLevels", &completed);
    for (int kind = K_COMMANDER; kind <= K_META; kind++)
        for (size_t i = 0; i < d->n_keys[kind]; i++) {
            svec tags = {0};
            collection_strings(a, comp_file(d, kind, i), "ProgressionTags", &tags);
            for (size_t k = 0; k < tags.n; k++) if (!sv_has_lower(&grade_tags, tags.v[k])) sv_push(a, &grade_tags, tags.v[k]);
        }
    for (size_t i = 0; i < grade_tags.n; i++) {
        const char *p = grade_prefix_from_tag(a, grade_tags.v[i]);
        if (p && !sv_has_lower(&grade_prefixes, p)) sv_push(a, &grade_prefixes, p);
    }
    svec stat_keys = {0};
    rd_vec stat_nodes = {0};
    for (size_t i = 0; i < nl; i++) {
        stat_entry *e;
        size_t n = map_entries(a, comp_file(d, K_LEVELSTATS, i), "LevelStats", &e);
        for (size_t k = 0; k < n; k++) {
            if (sv_has(&stat_keys, e[k].key)) continue;
            sv_push(a, &stat_keys, e[k].key);
            rd_vec_push(a, &stat_nodes, &e[k]);
        }
    }

    catalog cat = {a, NULL, 0, 0, N_SEEDS};
    for (size_t i = 0; i < N_SEEDS; i++) {
        mission m = {seed_missions[i][0], seed_missions[i][1], seed_missions[i][2], seed_missions[i][3]};
        cat_push(&cat, m);
    }
    {
        svec s = {0};
        for (size_t i = 0; i < completed.n; i++) sv_push(a, &s, completed.v[i]);
        sv_sort(&s);
        for (size_t i = 0; i < s.n; i++) cat_add_completed(&cat, s.v[i]);
        svec k = {0};
        for (size_t i = 0; i < stat_keys.n; i++) sv_push(a, &k, stat_keys.v[i]);
        sv_sort(&k);
        for (size_t i = 0; i < k.n; i++) cat_add_stat(&cat, k.v[i]);
        svec g = {0};
        for (size_t i = 0; i < grade_prefixes.n; i++) sv_push(a, &g, grade_prefixes.v[i]);
        sv_sort(&g);
        for (size_t i = 0; i < g.n; i++) cat_add_grade(&cat, g.v[i]);
    }

    for (size_t i = 0; i < cat.n; i++) {
        mission *m = &cat.v[i];
        if (!m->id[0]) continue;
        ron_target t = tg(T_COMPLETED_LEVEL);
        t.str = m->id;
        set_toggle(add_field(d, rd_printf(a, "ready.completed.%s", m->id), "Completed levels", m->name, NULL, t),
                   sv_has(&completed, m->id));
    }
    static const char *const grade_opts[] = {"None", "S", "A+", "A", "B", "C", "D", "E", "F"};
    gf_option *go = rd_alloc(a, 9 * sizeof(*go));
    for (int i = 0; i < 9; i++) { go[i].value = grade_opts[i]; go[i].label = grade_opts[i]; }
    for (size_t i = 0; i < cat.n; i++) {
        mission *m = &cat.v[i];
        if (!m->grade[0]) continue;
        ron_target t = tg(T_GRADE);
        t.str = m->grade;
        set_choice(add_field(d, rd_printf(a, "ready.grade.%s", rd_ascii_lower(a, m->grade)), "Mission grades", m->name,
                             "Updates the mission grade tags used for unlocks.", t),
                   go, 9, current_grade(a, m->grade, &grade_tags));
    }
    for (size_t i = 0; i < cat.n; i++) {
        mission *m = &cat.v[i];
        if (!m->stat[0]) continue;
        gv_node **vals = NULL;
        size_t nv = 0;
        for (size_t k = 0; k < stat_keys.n; k++)
            if (!strcmp(stat_keys.v[k], m->stat)) { stat_entry *e = stat_nodes.v[k]; vals = e->nodes; nv = e->n; }
        double rating = 0, time = 0;
        long long clears = 0;
        if (!float_value(vals, nv, "BestRating", &rating)) rating = 0;
        if (!float_value(vals, nv, "BestTime", &time)) time = 0;
        if (!int_value(vals, nv, "TimesCompleted", &clears)) clears = 0;
        ron_target t = tg(T_LEVEL_STAT);
        t.str = m->stat;
        t.prop = "BestRating";
        set_int(add_field(d, rd_printf(a, "ready.levelstat.%s.rating", m->stat), "Mission stats",
                          rd_printf(a, "%s \xE2\x80\x94 Best rating", m->name), "0\xE2\x80\x93" "100. Stored as 0.0\xE2\x80\x93" "1.0.", t),
                0, 100, rd_round_half_away(rating * 100));
        t.prop = "BestTime";
        set_int(add_field(d, rd_printf(a, "ready.levelstat.%s.time", m->stat), "Mission stats",
                          rd_printf(a, "%s \xE2\x80\x94 Best time (seconds)", m->name), NULL, t),
                0, 999999, rd_round_half_away(time));
        t.prop = "TimesCompleted";
        set_int(add_field(d, rd_printf(a, "ready.levelstat.%s.clears", m->stat), "Mission stats",
                          rd_printf(a, "%s \xE2\x80\x94 Times completed", m->name), NULL, t),
                0, 9999, clears);
    }

    /* achievements */
    svec ach_ids = {0}, unlocked_ach = {0};
    for (int i = 0; ready_achievements[i]; i++) sv_push(a, &ach_ids, ready_achievements[i]);
    for (size_t i = 0; i < na; i++) {
        svec ids = {0};
        collection_strings(a, comp_file(d, K_ACHIEVEMENTS, i), "Achievements", &ids);
        for (size_t k = 0; k < ids.n; k++) {
            if (!sv_has(&unlocked_ach, ids.v[k])) sv_push(a, &unlocked_ach, ids.v[k]);
            if (!sv_has(&ach_ids, ids.v[k])) sv_push(a, &ach_ids, ids.v[k]);
        }
    }
    for (size_t i = 0; i < ach_ids.n; i++) {
        ron_target t = tg(T_ACHIEVEMENT);
        t.str = ach_ids.v[i];
        set_toggle(add_field(d, rd_printf(a, "ready.achievement.%s", ach_ids.v[i]), "Achievements",
                             pretty_achievement(a, ach_ids.v[i]), NULL, t),
                   sv_has(&unlocked_ach, ach_ids.v[i]));
    }
    for (size_t i = 0; i < trait_names.n; i++) {
        ron_target t = tg(T_UNLOCKED_TRAIT);
        t.str = trait_names.v[i];
        set_toggle(add_field(d, rd_printf(a, "ready.trait.%s", trait_names.v[i]), "Traits",
                             pretty_trait_name(a, trait_names.v[i]), NULL, t),
                   sv_has(&unlocked_traits, trait_names.v[i]));
    }

    /* loadouts */
    static const struct { const char *prop, *label; int is_enum, is_array; } lo_fields[] = {
        {"CharacterType", "Operator", 0, 0}, {"Primary", "Primary weapon", 0, 0}, {"Secondary", "Secondary weapon", 0, 0},
        {"LongTactical", "Long tactical", 0, 0}, {"Armor", "Armor", 0, 0}, {"Helmet", "Helmet", 0, 0},
        {"Facewear", "Facewear", 0, 0}, {"HelmetMount", "Helmet mount", 0, 0}, {"ArmorMaterial", "Armor material", 0, 0},
        {"ArmourCoverage", "Armor coverage", 1, 0}, {"NvgStyle", "NVG style", 1, 0}, {"PrimaryScope", "Primary scope", 0, 0},
        {"PrimaryMuzzle", "Primary muzzle", 0, 0}, {"PrimaryUnderbarrel", "Primary underbarrel", 0, 0},
        {"PrimaryOverbarrel", "Primary overbarrel", 0, 0}, {"PrimaryStock", "Primary stock", 0, 0},
        {"PrimaryGrip", "Primary grip", 0, 0}, {"PrimaryIlluminator", "Primary illuminator", 0, 0},
        {"PrimaryAmmunition", "Primary ammunition", 0, 0}, {"GrenadeSlots", "Grenade slot", 0, 1},
        {"TacticalSlots", "Tactical slot", 0, 1}};
    size_t n_lo_fields = sizeof(lo_fields) / sizeof(lo_fields[0]);
    svec *choices = rd_alloc(a, n_lo_fields * sizeof(svec));
    for (size_t fi = 0; fi < n_lo_fields; fi++) {
        for (size_t l = 0; l < loadouts.n; l++) {
            gv_node **p = loadouts.v[l];
            size_t pn = *(size_t *)loadout_counts.v[l];
            if (lo_fields[fi].is_array) {
                gv_node *nd = gv_first_named(p, pn, lo_fields[fi].prop);
                if (!nd || nd->v.k != GVK_ARRAY) continue;
                for (size_t e = 0; e < nd->v.n_elems; e++) {
                    gv_value *el = &nd->v.elems[e];
                    if (el->k == GVK_STRING && el->s.s[0] && !sv_has(&choices[fi], el->s.s)) sv_push(a, &choices[fi], el->s.s);
                }
            } else {
                const char *t = string_value(p, pn, lo_fields[fi].prop);
                if (t && t[0] && !sv_has(&choices[fi], t)) sv_push(a, &choices[fi], t);
            }
        }
    }
    for (size_t l = 0; l < loadouts.n; l++) {
        gv_node **p = loadouts.v[l];
        size_t pn = *(size_t *)loadout_counts.v[l];
        const char *name = string_value(p, pn, "Name");
        if (!name) name = "";
        const char *section = rd_printf(a, "Loadout %zu%s%s", l + 1, name[0] ? " \xE2\x80\x94 " : "", name);
        for (size_t fi = 0; fi < n_lo_fields; fi++) {
            const char *(*pretty)(rd_arena *, const char *) = lo_fields[fi].is_enum ? pretty_enum : pretty_name;
            if (!lo_fields[fi].is_array) {
                const char *current = string_value(p, pn, lo_fields[fi].prop);
                if (!current) continue;
                svec all = choices[fi];
                svec copy = {0};
                for (size_t k = 0; k < all.n; k++) sv_push(a, &copy, all.v[k]);
                if (!sv_has(&copy, current)) sv_push(a, &copy, current);
                size_t no;
                gf_option *o = opts_from(a, &copy, pretty, &no);
                ron_target t = tg(T_LOADOUT_STRING);
                t.index = (int)l;
                t.prop = lo_fields[fi].prop;
                set_choice(add_field(d, rd_printf(a, "ready.loadout.%zu.%s", l, lo_fields[fi].prop), section,
                                     lo_fields[fi].label, NULL, t),
                           o, no, current);
            } else {
                gv_node *nd = gv_first_named(p, pn, lo_fields[fi].prop);
                if (!nd || nd->v.k != GVK_ARRAY) continue;
                long long limit = (long long)nd->v.n_elems;
                long long lim2;
                if (int_value(p, pn, rd_printf(a, "%sCount", lo_fields[fi].prop), &lim2)) limit = lim2;
                long long upper = limit < 0 ? 0 : limit;
                if (upper > (long long)nd->v.n_elems) upper = (long long)nd->v.n_elems;
                for (long long e = 0; e < upper; e++) {
                    gv_value *el = &nd->v.elems[e];
                    if (el->k != GVK_STRING) continue;
                    const char *current = el->s.s;
                    svec copy = {0};
                    for (size_t k = 0; k < choices[fi].n; k++) sv_push(a, &copy, choices[fi].v[k]);
                    if (!sv_has(&copy, current)) sv_push(a, &copy, current);
                    size_t no;
                    gf_option *o = opts_from(a, &copy, pretty, &no);
                    ron_target t = tg(T_LOADOUT_ARRAY_STRING);
                    t.index = (int)l;
                    t.prop = lo_fields[fi].prop;
                    t.element = (int)e;
                    set_choice(add_field(d, rd_printf(a, "ready.loadout.%zu.%s.%lld", l, lo_fields[fi].prop, e), section,
                                         rd_printf(a, "%s %lld", lo_fields[fi].label, e + 1), NULL, t),
                               o, no, current);
                }
            }
        }
    }
    (void)ident;
    return 0;
}

static int cmp_key_idx(const void *x, const void *y, void *ctx) {
    const ron_comp *c = ctx;
    return strcmp(c[*(const size_t *)x].key, c[*(const size_t *)y].key);
}

static void sort_keys(size_t *v, size_t n, const ron_comp *c) {
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp_key_idx(&v[j - 1], &v[j], (void *)c) > 0; j--) {
            size_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t;
        }
}

int ron_doc_load(rd_arena *a, const rd_file *files, size_t n, ron_doc **out, char *err, size_t err_sz) {
    ron_doc *d = rd_alloc(a, sizeof(*d));
    if (!d) return rd_fail(err, err_sz, "out_of_memory");
    d->a = a;
    d->inputs = files;
    d->n = n;
    d->comps = rd_alloc(a, (n ? n : 1) * sizeof(ron_comp));
    for (int k = 0; k < 4; k++) d->keys[k] = rd_alloc(a, (n ? n : 1) * sizeof(size_t));
    if (!d->comps) return rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; i < n; i++) {
        char e2[160];
        d->comps[i].key = files[i].key;
        if (gv_parse_file(a, files[i].data, files[i].len, &d->comps[i].f, e2, sizeof(e2)) < 0)
            return rd_fail(err, err_sz, "%s (%s)", e2, files[i].key);
        int k = component_kind(&d->comps[i].f);
        d->comps[i].kind = k;
        if (k != K_UNKNOWN) d->keys[k][d->n_keys[k]++] = i;
    }
    for (int k = 0; k < 4; k++) sort_keys(d->keys[k], d->n_keys[k], d->comps);
    if (!d->n_keys[K_COMMANDER])
        return rd_fail(err, err_sz, "ron_no_commander: The ReadyOrNot profile save has no CommanderProfile component.");
    const gv_file *commander = NULL;
    long best = 0;
    for (size_t i = 0; i < d->n_keys[K_COMMANDER]; i++) {
        const gv_file *f = comp_file(d, K_COMMANDER, i);
        long s = commander_score(a, f);
        if (!commander || s > best) { commander = f; best = s; }
    }
    if (build_fields(d, commander) < 0) return rd_fail(err, err_sz, "out_of_memory");
    *out = d;
    return 0;
}

const gf_list *ron_doc_fields(const ron_doc *d) { return &d->fields; }

const char *ron_doc_kind(const ron_doc *d, const char *key) {
    static const char *const names[] = {"commander", "meta", "levelStats", "achievements", "unknown"};
    for (size_t i = 0; i < d->n; i++) if (!strcmp(d->comps[i].key, key)) return names[d->comps[i].kind];
    return NULL;
}

/* ------------------------------------------------------------------ apply */

typedef struct {
    ron_doc *d;          /* original document (fields, targets, key lists) */
    rd_arena *a;
    gv_file *copies;     /* re-parsed components, index = component index */
    char *changed;
    char *err;
    size_t err_sz;
} ron_apply;

static const gf_field *first_field(const ron_doc *d, const char *id) { return gf_find(&d->fields, id); }

static const ron_target *last_target(const ron_doc *d, const char *id) {
    const ron_target *t = NULL;
    for (size_t i = 0; i < d->fields.n; i++)
        if (!strcmp(d->fields.v[i].id, id) && d->targets[i].k != T_NONE) t = &d->targets[i];
    return t;
}

static int v_int(ron_apply *ap, const char *id, const char *text, long long *out) {
    const gf_field *f = first_field(ap->d, id);
    if (!f) return rd_fail(ap->err, ap->err_sz, "bad_request: The save no longer contains the expected field.");
    if (rd_parse_int(text, out) < 0) return rd_fail(ap->err, ap->err_sz, "bad_request: Enter a whole number for %s.", f->label);
    if (f->kind == GF_INTEGER && (*out < f->min || *out > f->max))
        return rd_fail(ap->err, ap->err_sz, "bad_request: %s must be between %lld and %lld.", f->label, f->min, f->max);
    return 0;
}

static int v_bool(ron_apply *ap, const char *id, const char *text, int *out) {
    const gf_field *f = first_field(ap->d, id);
    if (!f) return rd_fail(ap->err, ap->err_sz, "bad_request: The save no longer contains the expected field.");
    if (strcmp(text, "true") && strcmp(text, "false")) return rd_fail(ap->err, ap->err_sz, "bad_request: %s must be on or off.", f->label);
    *out = !strcmp(text, "true");
    return 0;
}

static int v_choice(ron_apply *ap, const char *id, const char *text) {
    const gf_field *f = first_field(ap->d, id);
    if (!f) return rd_fail(ap->err, ap->err_sz, "bad_request: The save no longer contains the expected field.");
    if (f->kind == GF_CHOICE) {
        for (size_t k = 0; k < f->n_opts; k++) if (!strcmp(f->opts[k].value, text)) return 0;
        return rd_fail(ap->err, ap->err_sz, "bad_request: Choose a listed value for %s.", f->label);
    }
    return 0;
}

static int v_text(ron_apply *ap, const char *id, const char *text) {
    const gf_field *f = first_field(ap->d, id);
    if (!f) return rd_fail(ap->err, ap->err_sz, "bad_request: The save no longer contains the expected field.");
    if (f->kind == GF_TEXT && rd_utf8_count(text) > (size_t)f->max_len)
        return rd_fail(ap->err, ap->err_sz, "bad_request: %s must be %d characters or fewer.", f->label, f->max_len);
    return 0;
}

static void set_string_value(rd_arena *a, gv_node *nd, const char *text) {
    memset(&nd->v, 0, sizeof(nd->v));
    nd->v.k = GVK_STRING;
    nd->v.off = -1;
    nd->v.s = gv_mkstr(a, text);
}

static void set_bool_node(gv_node *nd, int v) {
    nd->tk = GT_BOOL;
    nd->tbool = v;
    memset(&nd->v, 0, sizeof(nd->v));
    nd->v.k = GVK_BOOL;
    nd->v.b = v;
    nd->v.off = -1;
}

static void set_bool_in_file(rd_arena *a, gv_file *f, const char *name, int v) {
    rd_vec named;
    nodes_named(a, f, name, &named);
    for (size_t i = 0; i < named.n; i++) {
        gv_node *nd = named.v[i];
        if (nd->v.k == GVK_BOOL) { set_bool_node(nd, v); return; }
    }
    gv_node *nd = gv_first_named(f->props, f->n_props, name);
    if (nd) set_bool_node(nd, v);
}

static gv_value str_elem(rd_arena *a, const char *s) {
    gv_value v;
    memset(&v, 0, sizeof(v));
    v.k = GVK_STRING;
    v.off = -1;
    v.s = gv_mkstr(a, s);
    return v;
}

static int elem_eq(const gv_value *e, const char *s) { return e->k == GVK_STRING && !strcmp(e->s.s, s); }

/* updated(elements) for membership edits */
static void membership(rd_arena *a, gv_value *coll, const char *value, int enabled) {
    if (enabled) {
        for (size_t i = 0; i < coll->n_elems; i++) if (elem_eq(&coll->elems[i], value)) return;
        gv_value *nv = rd_alloc(a, (coll->n_elems + 1) * sizeof(gv_value));
        if (coll->n_elems) memcpy(nv, coll->elems, coll->n_elems * sizeof(gv_value));
        nv[coll->n_elems] = str_elem(a, value);
        coll->elems = nv;
        coll->n_elems++;
    } else {
        size_t w = 0;
        for (size_t i = 0; i < coll->n_elems; i++) if (!elem_eq(&coll->elems[i], value)) coll->elems[w++] = coll->elems[i];
        coll->n_elems = w;
    }
}

static gv_node *first_collection(rd_arena *a, gv_file *f, const char *name) {
    rd_vec named;
    nodes_named(a, f, name, &named);
    for (size_t i = 0; i < named.n; i++) {
        gv_node *nd = named.v[i];
        if (nd->v.k == GVK_ARRAY || nd->v.k == GVK_SET) return nd;
    }
    return NULL;
}

static gv_node *new_collection(rd_arena *a, gv_file *f, const char *name, const char *type, const char *inner) {
    gv_node *nd = gv_new_node(a, name, type);
    nd->tk = !strcmp(type, "SetProperty") ? GT_SET : GT_ARRAY;
    nd->t1 = gv_mkstr(a, inner);
    nd->v.k = nd->tk == GT_SET ? GVK_SET : GVK_ARRAY;
    nd->v.inner = nd->t1;
    gv_append_node(a, &f->props, &f->n_props, nd);
    return nd;
}

static void apply_membership(rd_arena *a, gv_file *f, const char *prop, const char *inner, const char *value, int enabled) {
    gv_node *nd = first_collection(a, f, prop);
    if (!nd) nd = new_collection(a, f, prop, "ArrayProperty", inner);
    membership(a, &nd->v, value, enabled);
}

static void apply_grade(rd_arena *a, gv_file *f, const char *prefix, const char *grade) {
    gv_node *nd = first_collection(a, f, "ProgressionTags");
    if (!nd) nd = new_collection(a, f, "ProgressionTags", "SetProperty", "NameProperty");
    gv_value *c = &nd->v;
    const char *lp = rd_printf(a, "%s_grade_", rd_ascii_lower(a, prefix));
    size_t w = 0;
    for (size_t i = 0; i < c->n_elems; i++) {
        gv_value *e = &c->elems[i];
        if (e->k == GVK_STRING && rd_has_prefix(rd_ascii_lower(a, e->s.s), lp)) continue;
        c->elems[w++] = *e;
    }
    c->n_elems = w;
    int gi = -1;
    for (int g = 0; g < N_GRADES; g++) if (!strcmp(grade_order[g], grade)) gi = g;
    if (gi < 0) return;
    for (int g = gi; g < N_GRADES; g++) {
        const char *tag = rd_printf(a, "%s%s", lp, grade_suffixes[g]);
        int have = 0;
        for (size_t i = 0; i < c->n_elems; i++)
            if (c->elems[i].k == GVK_STRING && rd_ascii_lower_eq(c->elems[i].s.s, tag)) have = 1;
        if (!have) {
            gv_value *nv = rd_alloc(a, (c->n_elems + 1) * sizeof(gv_value));
            if (c->n_elems) memcpy(nv, c->elems, c->n_elems * sizeof(gv_value));
            nv[c->n_elems] = str_elem(a, tag);
            c->elems = nv;
            c->n_elems++;
        }
    }
}

static gv_node *scalar_node(rd_arena *a, const char *name, const char *type) {
    gv_node *nd = gv_new_node(a, name, type);
    nd->tk = GT_NONE;
    return nd;
}

static void apply_level_stat(rd_arena *a, gv_file *f, const char *key, const char *prop, long long value) {
    gv_node *node = NULL;
    rd_vec named;
    nodes_named(a, f, "LevelStats", &named);
    for (size_t i = 0; i < named.n && !node; i++) if (((gv_node *)named.v[i])->v.k == GVK_MAP) node = named.v[i];
    if (!node) {
        node = gv_new_node(a, "LevelStats", "MapProperty");
        node->tk = GT_MAP;
        node->t1 = gv_mkstr(a, "StrProperty");
        node->t2 = gv_mkstr(a, "StructProperty");
        node->v.k = GVK_MAP;
        gv_append_node(a, &f->props, &f->n_props, node);
    }
    gv_value *m = &node->v;
    long idx = -1;
    for (size_t i = 0; i < m->n_elems; i++) if (elem_eq(&m->keys[i], key)) { idx = (long)i; break; }
    if (idx < 0) {
        gv_value *nk = rd_alloc(a, (m->n_elems + 1) * sizeof(gv_value));
        gv_value *nv = rd_alloc(a, (m->n_elems + 1) * sizeof(gv_value));
        if (m->n_elems) { memcpy(nk, m->keys, m->n_elems * sizeof(gv_value)); memcpy(nv, m->elems, m->n_elems * sizeof(gv_value)); }
        nk[m->n_elems] = str_elem(a, key);
        gv_value sv;
        memset(&sv, 0, sizeof(sv));
        sv.k = GVK_STRUCT;
        sv.off = -1;
        gv_node *r = scalar_node(a, "BestRating", "FloatProperty");
        r->v.k = GVK_FLOAT;
        gv_node *t = scalar_node(a, "BestTime", "FloatProperty");
        t->v.k = GVK_FLOAT;
        gv_node *c = scalar_node(a, "TimesCompleted", "IntProperty");
        c->v.k = GVK_INT;
        gv_append_node(a, &sv.nodes, &sv.n_nodes, r);
        gv_append_node(a, &sv.nodes, &sv.n_nodes, t);
        gv_append_node(a, &sv.nodes, &sv.n_nodes, c);
        nv[m->n_elems] = sv;
        m->keys = nk;
        m->elems = nv;
        idx = (long)m->n_elems++;
    }
    gv_value *st = &m->elems[idx];
    if (st->k != GVK_STRUCT) return;
    gv_value nvv;
    memset(&nvv, 0, sizeof(nvv));
    nvv.off = -1;
    if (!strcmp(prop, "BestRating")) { nvv.k = GVK_FLOAT; nvv.f = (float)value / 100.0f; }
    else if (!strcmp(prop, "BestTime")) { nvv.k = GVK_FLOAT; nvv.f = (float)value; }
    else if (!strcmp(prop, "TimesCompleted")) { nvv.k = GVK_INT; nvv.i32 = (int32_t)value; }
    else return;
    gv_node *ex = gv_first_named(st->nodes, st->n_nodes, prop);
    if (ex) { ex->v = nvv; return; }
    gv_node *nd = scalar_node(a, prop, !strcmp(prop, "TimesCompleted") ? "IntProperty" : "FloatProperty");
    nd->v = nvv;
    gv_append_node(a, &st->nodes, &st->n_nodes, nd);
}

static gv_node *set_or_add(rd_arena *a, gv_node ***nodes, size_t *n, const char *name, gv_node *(*make)(rd_arena *, const char *)) {
    gv_node *ex = gv_first_named(*nodes, *n, name);
    if (ex) return ex;
    gv_node *nd = make(a, name);
    gv_append_node(a, nodes, n, nd);
    return nd;
}

static gv_node *mk_text(rd_arena *a, const char *name) { gv_node *n = scalar_node(a, name, "TextProperty"); n->v.k = GVK_RAW; return n; }
static gv_node *mk_enum(rd_arena *a, const char *name) { gv_node *n = gv_new_node(a, name, "EnumProperty"); n->tk = GT_ENUM; n->v.k = GVK_ENUM; return n; }
static gv_node *mk_int(rd_arena *a, const char *name) { gv_node *n = scalar_node(a, name, "IntProperty"); n->v.k = GVK_INT; return n; }
static gv_node *mk_float(rd_arena *a, const char *name) { gv_node *n = scalar_node(a, name, "FloatProperty"); n->v.k = GVK_FLOAT; return n; }
static gv_node *mk_object(rd_arena *a, const char *name) { gv_node *n = scalar_node(a, name, "ObjectProperty"); n->v.k = GVK_STRING; n->v.s = gv_mkstr(a, ""); return n; }
static gv_node *mk_bool(rd_arena *a, const char *name) { gv_node *n = gv_new_node(a, name, "BoolProperty"); set_bool_node(n, 0); return n; }

/* 1 changed, 0 untouched, -1 error */
static int apply_roster_character(ron_apply *ap, gv_file *f, int index, const char *field, const char *id, const char *text) {
    rd_arena *a = ap->a;
    rd_vec nodes = roster_object_nodes(a, f);
    if (index < 0 || (size_t)index >= nodes.n) return 0;
    gv_node *ob = nodes.v[index];
    if (ob->v.k != GVK_BYTES) return 0;
    gv_node **cn;
    size_t cnn;
    const uint8_t *tr;
    size_t trl;
    if (gv_parse_list(a, ob->v.data, ob->v.len, -1, &cn, &cnn, &tr, &trl) < 0) return 0;
    if (!strcmp(field, "FirstName") || !strcmp(field, "LastName")) {
        if (v_text(ap, id, text) < 0) return -1;
        gv_node *nd = gv_first_named(cn, cnn, field);
        ftext t;
        if (nd) {
            if (nd->v.k == GVK_RAW && ftext_parse(a, nd->v.data, nd->v.len, &t) == 0) {
                if (ftext_replace(a, &t, text, &nd->v) < 0) return rd_fail(ap->err, ap->err_sz, "out_of_memory");
            } else if (nd->v.k == GVK_STRING) {
                set_string_value(a, nd, text);
            } else {
                nd->type = gv_mkstr(a, "TextProperty");
                nd->tk = GT_NONE;
                if (ftext_make(a, text, &nd->v) < 0) return rd_fail(ap->err, ap->err_sz, "out_of_memory");
            }
        } else {
            nd = set_or_add(a, &cn, &cnn, field, mk_text);
            if (ftext_make(a, text, &nd->v) < 0) return rd_fail(ap->err, ap->err_sz, "out_of_memory");
        }
    } else if (!strcmp(field, "Position")) {
        if (v_choice(ap, id, text) < 0) return -1;
        if (!strcmp(text, "Reserve")) {
            gv_remove_named(cn, &cnn, "Position");
        } else {
            gv_node *nd = set_or_add(a, &cn, &cnn, "Position", mk_enum);
            nd->tk = GT_ENUM;
            nd->t1 = gv_mkstr(a, "ERosterSquadPosition");
            memset(&nd->v, 0, sizeof(nd->v));
            nd->v.k = GVK_ENUM;
            nd->v.off = -1;
            nd->v.s = gv_mkstr(a, text);
        }
    } else if (!strcmp(field, "MissionsPlayed") || !strcmp(field, "YearsInSWAT")) {
        long long v;
        if (v_int(ap, id, text, &v) < 0) return -1;
        gv_node *nd = set_or_add(a, &cn, &cnn, field, mk_int);
        memset(&nd->v, 0, sizeof(nd->v));
        nd->v.k = GVK_INT;
        nd->v.off = -1;
        nd->v.i32 = (int32_t)v;
    } else if (!strcmp(field, "Trait")) {
        if (v_choice(ap, id, text) < 0) return -1;
        gv_node *nd = set_or_add(a, &cn, &cnn, "Trait", mk_object);
        set_string_value(a, nd, text);
    } else if (!strcmp(field, "bTraitUnlocked")) {
        int v;
        if (v_bool(ap, id, text, &v) < 0) return -1;
        gv_node *nd = set_or_add(a, &cn, &cnn, "bTraitUnlocked", mk_bool);
        set_bool_node(nd, v);
    } else if (!strcmp(field, "StressLevel")) {
        long long v;
        if (v_int(ap, id, text, &v) < 0) return -1;
        gv_node *nd = set_or_add(a, &cn, &cnn, "StressLevel", mk_float);
        memset(&nd->v, 0, sizeof(nd->v));
        nd->v.k = GVK_FLOAT;
        nd->v.off = -1;
        nd->v.f = (float)v;
    } else {
        return 0;
    }
    gj_buf b;
    gj_buf_init(&b);
    if (gv_write_list(cn, cnn, tr, trl, &b) < 0) {
        gj_buf_free(&b);
        return rd_fail(ap->err, ap->err_sz, "gvas_write: roster character could not be written");
    }
    ob->v.data = rd_memdup(a, b.data, b.len);
    ob->v.len = b.len;
    gj_buf_free(&b);
    return 1;
}

static gv_node *ensure_roster(rd_arena *a, gv_file *f) {
    gv_node *r = gv_first_named(f->props, f->n_props, "RosterSaveData");
    if (r) return r;
    r = gv_new_node(a, "RosterSaveData", "StructProperty");
    r->tk = GT_STRUCT;
    r->t1 = gv_mkstr(a, "RosterSaveData");
    r->v.k = GVK_STRUCT;
    gv_append_node(a, &f->props, &f->n_props, r);
    return r;
}

static int apply_one(ron_apply *ap, const char *id, const char *text) {
    ron_doc *d = ap->d;
    rd_arena *a = ap->a;
    const ron_target *t = last_target(d, id);
    if (!t) return 0;
    size_t *ck = d->keys[K_COMMANDER], nck = d->n_keys[K_COMMANDER];
    size_t *mk = d->keys[K_META], nmk = d->n_keys[K_META];
    int b;
    long long iv;
    switch (t->k) {
    case T_LOADOUT_STRING:
    case T_LOADOUT_ARRAY_STRING:
        for (int pass = 0; pass < 2; pass++) {
            size_t *keys = pass ? mk : ck, nk = pass ? nmk : nck;
            if (pass && t->index != 0) break;
            for (size_t i = 0; i < nk; i++) {
                gv_file *f = &ap->copies[keys[i]];
                size_t pn;
                gv_node **p = loadout_properties(a, f, pass ? 0 : t->index, &pn);
                if (!p) continue;
                gv_node *nd = gv_first_named(p, pn, t->prop);
                if (pass && !nd) continue;
                if (nd) {
                    if (t->k == T_LOADOUT_STRING) set_string_value(a, nd, text);
                    else if (nd->v.k == GVK_ARRAY && t->element >= 0 && (size_t)t->element < nd->v.n_elems)
                        nd->v.elems[t->element] = str_elem(a, text);
                }
                ap->changed[keys[i]] = 1;
            }
        }
        return 0;
    case T_COMMANDER_BOOL:
        if (v_bool(ap, id, text, &b) < 0) return -1;
        for (size_t i = 0; i < nck; i++) { set_bool_in_file(a, &ap->copies[ck[i]], t->prop, b); ap->changed[ck[i]] = 1; }
        return 0;
    case T_META_BOOL:
        if (v_bool(ap, id, text, &b) < 0) return -1;
        for (size_t i = 0; i < nmk; i++) { set_bool_in_file(a, &ap->copies[mk[i]], t->prop, b); ap->changed[mk[i]] = 1; }
        return 0;
    case T_ROSTER_BOOL:
        if (v_bool(ap, id, text, &b) < 0) return -1;
        for (size_t i = 0; i < nck; i++) {
            gv_file *f = &ap->copies[ck[i]];
            rd_vec named;
            nodes_named(a, f, t->prop, &named);
            gv_node *ex = NULL;
            for (size_t k = 0; k < named.n && !ex; k++) if (((gv_node *)named.v[k])->v.k == GVK_BOOL) ex = named.v[k];
            if (ex) {
                set_bool_node(ex, b);
            } else {
                gv_node *roster = ensure_roster(a, f);
                gv_node *nd;
                if (roster->v.k != GVK_STRUCT) {
                    nd = mk_bool(a, t->prop);
                    memset(&roster->v, 0, sizeof(roster->v));
                    roster->v.k = GVK_STRUCT;
                    roster->v.off = -1;
                    gv_append_node(a, &roster->v.nodes, &roster->v.n_nodes, nd);
                } else {
                    nd = gv_first_named(roster->v.nodes, roster->v.n_nodes, t->prop);
                    if (!nd) { nd = mk_bool(a, t->prop); gv_append_node(a, &roster->v.nodes, &roster->v.n_nodes, nd); }
                }
                set_bool_node(nd, b);
            }
            ap->changed[ck[i]] = 1;
        }
        return 0;
    case T_ROSTER_CHARACTER:
        for (size_t i = 0; i < nck; i++) {
            int r = apply_roster_character(ap, &ap->copies[ck[i]], t->index, t->prop, id, text);
            if (r < 0) return -1;
            if (r) ap->changed[ck[i]] = 1;
        }
        return 0;
    case T_COMPLETED_LEVEL:
    case T_GRADE:
        if (t->k == T_COMPLETED_LEVEL) { if (v_bool(ap, id, text, &b) < 0) return -1; }
        else if (v_choice(ap, id, text) < 0) return -1;
        for (int pass = 0; pass < 2; pass++) {
            size_t *keys = pass ? mk : ck, nk = pass ? nmk : nck;
            for (size_t i = 0; i < nk; i++) {
                gv_file *f = &ap->copies[keys[i]];
                if (t->k == T_COMPLETED_LEVEL) {
                    gv_node *nd = first_collection(a, f, "CompletedLevels");
                    if (!nd) nd = new_collection(a, f, "CompletedLevels", "ArrayProperty", "StrProperty");
                    membership(a, &nd->v, t->str, b);
                } else {
                    apply_grade(a, f, t->str, text);
                }
                ap->changed[keys[i]] = 1;
            }
        }
        return 0;
    case T_LEVEL_STAT:
        if (v_int(ap, id, text, &iv) < 0) return -1;
        for (size_t i = 0; i < d->n_keys[K_LEVELSTATS]; i++) {
            size_t k = d->keys[K_LEVELSTATS][i];
            apply_level_stat(a, &ap->copies[k], t->str, t->prop, iv);
            ap->changed[k] = 1;
        }
        return 0;
    case T_ACHIEVEMENT:
    case T_UNLOCKED_TRAIT:
        if (v_bool(ap, id, text, &b) < 0) return -1;
        for (size_t i = 0; i < d->n_keys[K_ACHIEVEMENTS]; i++) {
            size_t k = d->keys[K_ACHIEVEMENTS][i];
            if (t->k == T_ACHIEVEMENT) apply_membership(a, &ap->copies[k], "Achievements", "EnumProperty", t->str, b);
            else apply_membership(a, &ap->copies[k], "UnlockedTraits", "NameProperty", t->str, b);
            ap->changed[k] = 1;
        }
        return 0;
    default:
        return 0;
    }
}

int ron_doc_apply(ron_doc *d, const rd_edits *edits, rd_file **outs, size_t *n_out, char *err, size_t err_sz) {
    *outs = NULL;
    *n_out = 0;
    ron_apply ap = {d, d->a, NULL, NULL, err, err_sz};
    ap.copies = rd_alloc(d->a, (d->n ? d->n : 1) * sizeof(gv_file));
    ap.changed = rd_alloc(d->a, d->n ? d->n : 1);
    if (!ap.copies || !ap.changed) return rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; i < d->n; i++)
        if (gv_parse_file(d->a, d->inputs[i].data, d->inputs[i].len, &ap.copies[i], err, err_sz) < 0) return -1;
    for (size_t e = 0; e < edits->n; e++)
        if (apply_one(&ap, edits->v[e].id, edits->v[e].text) < 0) return -1;
    size_t nchg = 0;
    for (size_t i = 0; i < d->n; i++) nchg += ap.changed[i] ? 1 : 0;
    if (!nchg) return 0;
    size_t *order = rd_alloc(d->a, nchg * sizeof(size_t)), w = 0;
    for (size_t i = 0; i < d->n; i++) if (ap.changed[i]) order[w++] = i;
    sort_keys(order, nchg, d->comps);
    rd_file *o = calloc(nchg, sizeof(rd_file));
    if (!o) return rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; i < nchg; i++) {
        gj_buf b;
        gj_buf_init(&b);
        if (gv_write_file(&ap.copies[order[i]], &b) < 0) {
            gj_buf_free(&b);
            rd_files_free(o, nchg);
            return rd_fail(err, err_sz, "gvas_write: %s could not be written", d->comps[order[i]].key);
        }
        o[i].key = strdup(d->comps[order[i]].key);
        o[i].data = (uint8_t *)b.data;
        o[i].len = b.len;
        if (!o[i].key) { gj_buf_free(&b); rd_files_free(o, nchg); return rd_fail(err, err_sz, "out_of_memory"); }
    }
    *outs = o;
    *n_out = nchg;
    return 0;
}

/* ------------------------------------------------------------------ JSON */

static const char *const ron_notes[] = {
    "Changes are written to the decrypted workspace components. Encrypt and verify the save before export.",
    "PS5 system trophies are not stored in the save. In-game achievements are editable."
};

int ron_fields_json(const rd_file *files, size_t n, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    ron_doc *d;
    int rc = ron_doc_load(&a, files, n, &d, err, err_sz);
    if (rc == 0) {
        rc = gj_buf_puts(out, "{\"fields\":");
        if (!rc) rc = gf_write_json(out, &d->fields);
        if (!rc) rc = gj_buf_printf(out, ",\"notes\":[\"%s\",\"%s\"]}", ron_notes[0], ron_notes[1]);
        if (rc) rc = rd_fail(err, err_sz, "out_of_memory");
    }
    rd_arena_free(&a);
    return rc;
}

/* Presentation for Flan Saves: groups, units, short descriptions; rows whose edits would
 * have no component to land in are hidden. */
/* ---- Flan Saves: every value the profile holds, as options ----
 * The Swift-faithful loadout choices list the values the loadouts use. Flan Saves adds every value of the same kind
 * found anywhere in the profile's parts (presets, unlocks, other loadouts, squad members): any scope seen anywhere is
 * a choice for every scope slot, any primary weapon for every primary, and so on. */
typedef struct { svec all; svec names; svec vals; } ron_pool;   /* every string; (property name, string) pairs */

static void pool_add(rd_arena *a, ron_pool *pl, const char *name, const char *v) {
    if (!v || !v[0] || strlen(v) > 200) return;
    if (!sv_has(&pl->all, v)) sv_push(a, &pl->all, v);
    if (name && name[0]) { sv_push(a, &pl->names, name); sv_push(a, &pl->vals, v); }
}

static void pool_value(rd_arena *a, ron_pool *pl, const char *name, const gv_value *v, int depth);

static void pool_nodes(rd_arena *a, ron_pool *pl, gv_node *const *nodes, size_t n, int depth) {
    for (size_t i = 0; i < n && depth < 24; i++) pool_value(a, pl, nodes[i]->name.s, &nodes[i]->v, depth + 1);
}

static void pool_value(rd_arena *a, ron_pool *pl, const char *name, const gv_value *v, int depth) {
    if (depth > 24 || pl->all.n > 20000) return;
    switch (v->k) {
    case GVK_STRING:
    case GVK_ENUM: pool_add(a, pl, name, v->s.s); break;
    case GVK_SOFTOBJ: pool_add(a, pl, name, v->s.s); break;
    case GVK_STRUCT: pool_nodes(a, pl, v->nodes, v->n_nodes, depth); break;
    case GVK_ARRAY:
    case GVK_SET: for (size_t i = 0; i < v->n_elems; i++) pool_value(a, pl, name, &v->elems[i], depth + 1); break;
    case GVK_MAP:
        for (size_t i = 0; i < v->n_elems; i++) { if (v->keys) pool_value(a, pl, name, &v->keys[i], depth + 1); pool_value(a, pl, name, &v->elems[i], depth + 1); }
        break;
    case GVK_BYTES: {
        gv_node **cn;
        size_t cnn;
        const uint8_t *tr;
        size_t trl;
        if (v->len > 16 && gv_parse_list(a, v->data, v->len, -1, &cn, &cnn, &tr, &trl) == 0) pool_nodes(a, pl, cn, cnn, depth);
        break;
    }
    default: break;
    }
}

static int has_any(const char *v, const char *const *words) {
    for (int i = 0; words[i]; i++) if (strstr(v, words[i])) return 1;
    return 0;
}

/* is v a value of the kind a loadout property takes */
static int base_class(const char *v) {
    const char *n = strrchr(v, '/');
    n = n ? n + 1 : v;
    return !strncmp(n, "Base", 4) || !strncmp(n, "BP_Base", 7) || strstr(n, "_Temp") || strstr(n, "Test");
}

static int same_kind(const char *prop, const char *v) {
    static const char *const SCOPE[] = {"Scope", "Optic", "Sight", NULL}, *const MUZ[] = {"Muzzle", "Suppressor", "Compensator", NULL},
                             *const UND[] = {"Underbarrel", "UnderBarrel", "Underbarrell", NULL},
                             *const OVR[] = {"Overbarrel", "OverBarrel", "Flashlight", "Laser", NULL}, *const STK[] = {"Stock", NULL},
                             *const GRP[] = {"Grip", NULL}, *const ILL[] = {"Illuminator", NULL}, *const AMM[] = {"Ammunition", "Ammo", NULL};
    static const char *const LONG[] = {"/Launcher_", "/Mirrorgun", "Breach", "Shield", "Ram", "Battering", NULL};
    if (base_class(v)) return 0;
    int att = strstr(v, "/Attachments/") != NULL;
    size_t pl = strlen(prop);
#define ENDS(x) (pl >= strlen(x) && !strcmp(prop + pl - strlen(x), x))
    if (ENDS("Scope")) return att && has_any(v, SCOPE);
    if (ENDS("Muzzle")) return att && has_any(v, MUZ);
    if (ENDS("Underbarrel")) return att && has_any(v, UND);
    if (ENDS("Overbarrel")) return att && has_any(v, OVR);
    if (ENDS("Stock")) return att && has_any(v, STK);
    if (ENDS("Grip")) return att && has_any(v, GRP);
    if (ENDS("Illuminator")) return att && has_any(v, ILL);
    if (ENDS("Ammunition")) return att && has_any(v, AMM);
#undef ENDS
    int weap = strstr(v, "/Items/WeaponsRevised/") != NULL || strstr(v, "/WeaponsRevised/") != NULL;
    if (!strcmp(prop, "Primary")) return weap && strstr(v, "/Primary_") != NULL;
    if (!strcmp(prop, "Secondary")) return weap && strstr(v, "/Secondary_") != NULL;
    if (!strcmp(prop, "LongTactical")) return weap && has_any(v, LONG);
    if (!strcmp(prop, "GrenadeSlots")) return weap && strstr(v, "/Grenade_") != NULL;
    if (!strcmp(prop, "TacticalSlots")) return weap && strstr(v, "/Device_") != NULL && !has_any(v, LONG) && !strstr(v, "Detonator");
    if (!strcmp(prop, "Armor")) return strstr(v, "/Items/ArmorRevised/") && strstr(v, "Armor_") && !strstr(v, "/Helmets/") && !strstr(v, "Legacy_");
    if (!strcmp(prop, "Helmet")) return strstr(v, "/Items/ArmorRevised/Helmets/") != NULL;
    if (!strcmp(prop, "Facewear")) return strstr(v, "/Items/ArmorRevised/Facewear/") != NULL;
    if (!strcmp(prop, "HelmetMount")) return strstr(v, "/Items/ArmorRevised/HelmetMounts/") != NULL;
    if (!strcmp(prop, "ArmorMaterial")) return strstr(v, "/ArmorMaterials/") != NULL;
    if (!strcmp(prop, "ArmourCoverage")) return rd_has_prefix(v, "EArmourCoverage::");
    if (!strcmp(prop, "NvgStyle")) return rd_has_prefix(v, "ENVGStyle::");
    return 0;
}

static void widen_loadout_options(ron_doc *d) {
    rd_arena *a = d->a;
    ron_pool pl;
    memset(&pl, 0, sizeof pl);
    for (size_t i = 0; i < d->n; i++) pool_nodes(a, &pl, d->comps[i].f.props, d->comps[i].f.n_props, 0);
    for (size_t k = 0; k < d->ncatalog; k++) pool_add(a, &pl, NULL, d->catalog[k]);     /* the game's own list */
    /* one shared list per property: every field of it offers the same choices (a 47-gun list is sent once) */
    for (size_t i = 0; i < d->fields.n; i++) {
        gf_field *f = &d->fields.v[i];
        const ron_target *t = &d->targets[i];
        if ((t->k != T_LOADOUT_STRING && t->k != T_LOADOUT_ARRAY_STRING) || f->kind != GF_CHOICE || !t->prop) continue;
        const char *lid = rd_printf(a, "ron.%s", t->prop);
        size_t li = 0;
        while (li < d->nlists && strcmp(d->lists[li].id, lid)) li++;
        if (li == d->nlists) {
            if (d->nlists >= sizeof d->lists / sizeof d->lists[0]) continue;
            /* every value of this property in any field, any part of the profile, and the catalog */
            svec vals = {0};
            for (size_t j = 0; j < d->fields.n; j++) {
                const ron_target *t2 = &d->targets[j];
                if ((t2->k != T_LOADOUT_STRING && t2->k != T_LOADOUT_ARRAY_STRING) || !t2->prop || strcmp(t2->prop, t->prop)) continue;
                for (size_t q = 0; q < d->fields.v[j].n_opts; q++) if (!sv_has(&vals, d->fields.v[j].opts[q].value)) sv_push(a, &vals, d->fields.v[j].opts[q].value);
            }
            for (size_t q = 0; q < pl.names.n; q++)            /* the same property elsewhere (not cosmetics, not a bare None) */
                if (!strcmp(pl.names.v[q], t->prop) && strcmp(pl.vals.v[q], "None") && !strstr(pl.vals.v[q], "/Customization/") &&
                    !sv_has(&vals, pl.vals.v[q]))
                    sv_push(a, &vals, pl.vals.v[q]);
            for (size_t q = 0; q < pl.all.n; q++)
                if (same_kind(t->prop, pl.all.v[q]) && !sv_has(&vals, pl.all.v[q])) sv_push(a, &vals, pl.all.v[q]);
            int is_enum = !strcmp(t->prop, "ArmourCoverage") || !strcmp(t->prop, "NvgStyle") || !strcmp(t->prop, "CharacterType");
            size_t no;
            gf_option *o = opts_from(a, &vals, is_enum ? pretty_enum : pretty_name, &no);
            d->lists[d->nlists++] = (gf_listdef){lid, o, no};
        }
        /* the field uses the list when its current value is one of them */
        const gf_listdef *L = &d->lists[li];
        int have = 0;
        for (size_t q = 0; q < L->n && !have; q++) have = f->sval && !strcmp(L->opts[q].value, f->sval);
        if (!have) continue;
        f->opts = (gf_option *)L->opts;
        f->n_opts = L->n;
        f->list = L->id;
    }
}

static int focus_kind(const ron_doc *d, const char *key) {
    const char *k = ron_doc_kind(d, key);
    if (!k) return K_UNKNOWN;
    return !strcmp(k, "commander") ? K_COMMANDER : !strcmp(k, "meta") ? K_META : !strcmp(k, "levelStats") ? K_LEVELSTATS
         : !strcmp(k, "achievements") ? K_ACHIEVEMENTS : K_UNKNOWN;
}

/* Which rows a component shows when it is the save opened in Flan Saves: the Player Profile its profile flags,
 * achievements and traits; a Commander slot its squad, loadouts and missions; Mission Stats the stats. */
static int shown_for(int focus, ron_tkind k, const char *id) {
    switch (focus) {
    case K_META:
    case K_ACHIEVEMENTS:
        return k == T_META_BOOL || k == T_ACHIEVEMENT || k == T_UNLOCKED_TRAIT;
    case K_COMMANDER:
        return !(k == T_META_BOOL || k == T_ACHIEVEMENT || k == T_UNLOCKED_TRAIT || k == T_LEVEL_STAT) ||
               (id && !strncmp(id, "ready.profile.roster", 20));
    case K_LEVELSTATS:
        return k == T_LEVEL_STAT;
    default:
        return 1;
    }
}

static void decorate(ron_doc *d, int focus) {
    widen_loadout_options(d);
    for (size_t i = 0; i < d->fields.n; i++) {
        gf_field *f = &d->fields.v[i];
        const ron_target *t = &d->targets[i];
        if (!shown_for(focus, t->k, f->id)) f->hidden = 1;
        if (t->k == T_LEVEL_STAT && !d->n_keys[K_LEVELSTATS]) f->hidden = 1;
        if ((t->k == T_ACHIEVEMENT || t->k == T_UNLOCKED_TRAIT) && !d->n_keys[K_ACHIEVEMENTS]) f->hidden = 1;
        if (t->k == T_META_BOOL && !d->n_keys[K_META]) f->hidden = 1;
        if (t->k == T_LEVEL_STAT) {
            if (!strcmp(t->prop, "BestRating")) { f->unit = "percent"; f->desc = "Best mission score, 0 to 100."; }
            else if (!strcmp(t->prop, "BestTime")) { f->unit = ""; f->desc = "Fastest clear in seconds."; }
            else { f->unit = "count"; f->desc = "How many times the mission was completed."; }
        }
        if (t->k == T_ROSTER_CHARACTER && !strcmp(t->prop, "MissionsPlayed")) f->unit = "count";
        if (t->k == T_COMPLETED_LEVEL) f->desc = "Marks the mission as completed in the commander campaign.";
        if (t->k == T_ACHIEVEMENT) f->desc = "In-game achievement flag (not a PS5 trophy).";
        if (t->k == T_UNLOCKED_TRAIT) f->desc = "Trait available to new squad members.";
        if (t->k == T_ROSTER_BOOL) f->experimental = 1;
        if (t->k == T_COMMANDER_BOOL) {
            f->experimental = 1;
            f->desc = "Internal flag the game sets after the DLC 3 profile upgrade.";
        }
        if (t->k == T_ROSTER_CHARACTER && !strcmp(t->prop, "StressLevel")) f->unit = "percent";
    }
}

int ron_inspect_json(const rd_file *files, size_t n, const char *file_label, gj_buf *out, char *err, size_t err_sz) {
    return ron_inspect_json_cat(files, n, file_label, NULL, 0, out, err, err_sz);
}

int ron_inspect_json_cat(const rd_file *files, size_t n, const char *file_label, const char *const *catalog, size_t ncatalog,
                         gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    ron_doc *d;
    int rc = ron_doc_load(&a, files, n, &d, err, err_sz);
    if (rc == 0) {
        d->catalog = catalog;
        d->ncatalog = ncatalog;
        decorate(d, n ? focus_kind(d, files[0].key) : K_UNKNOWN);
        if (rd_generic_inspect_lists(out, "ron", "Ready or Not", file_label, &d->fields, ron_notes, 2, NULL, d->lists, d->nlists) < 0)
            rc = rd_fail(err, err_sz, "out_of_memory");
    }
    rd_arena_free(&a);
    return rc;
}

int ron_apply_json(const rd_file *files, size_t n, const char *body, size_t body_len,
                   rd_file **outs, size_t *n_out, gj_buf *out, char *err, size_t err_sz) {
    return ron_apply_json_cat(files, n, NULL, 0, body, body_len, outs, n_out, out, err, err_sz);
}

int ron_apply_json_cat(const rd_file *files, size_t n, const char *const *catalog, size_t ncatalog, const char *body,
                       size_t body_len, rd_file **outs, size_t *n_out, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    *outs = NULL;
    *n_out = 0;
    ron_doc *d, *d2;
    rd_edits edits;
    rd_file *o = NULL;
    size_t no = 0;
    int rc = ron_doc_load(&a, files, n, &d, err, err_sz);
    if (!rc) {
        d->catalog = catalog;
        d->ncatalog = ncatalog;
        decorate(d, n ? focus_kind(d, files[0].key) : K_UNKNOWN);
        rc = rd_generic_edits(&a, body, body_len, &d->fields, &edits, err, err_sz);
    }
    if (!rc) rc = ron_doc_apply(d, &edits, &o, &no, err, err_sz);
    if (!rc && !no) rc = rd_fail(err, err_sz, "no_change: nothing to write");
    rd_file *merged = NULL;
    if (!rc) {
        /* verify: re-parse the new component set */
        merged = rd_alloc(&a, n * sizeof(rd_file));
        for (size_t i = 0; i < n; i++) {
            merged[i] = files[i];
            for (size_t k = 0; k < no; k++) if (!strcmp(o[k].key, files[i].key)) merged[i] = o[k];
        }
        char e2[256];
        if (ron_doc_load(&a, merged, n, &d2, e2, sizeof(e2)) < 0) rc = rd_fail(err, err_sz, "verify_failed: %s", e2);
    }
    if (!rc) {
        gj_buf changed;
        gj_buf_init(&changed);
        rc = rd_generic_verify(&d->fields, &d2->fields, &edits, &changed, err, err_sz);
        if (!rc) {
            gj_buf_puts(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
            if (changed.len) gj_buf_put(out, changed.data, changed.len);
            gj_buf_puts(out, "],\"files\":[");
            for (size_t k = 0; k < no; k++) {
                if (k) gj_buf_putc(out, ',');
                gj_buf_puts(out, "{\"key\":\"");
                gj_buf_esc(out, o[k].key);
                gj_buf_printf(out, "\",\"kind\":\"%s\",\"bytes\":%zu}", ron_doc_kind(d, o[k].key), o[k].len);
            }
            gj_buf_puts(out, "]}");
        }
        gj_buf_free(&changed);
    }
    if (rc) rd_files_free(o, no);
    else { *outs = o; *n_out = no; }
    rd_arena_free(&a);
    return rc;
}
