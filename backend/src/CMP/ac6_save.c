/* Armored Core VI save editor: see ac6_save.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ac6_save.h"
#include "ac6_names.inc"

#define FS_BEGIN "---- begin ----"
#define FS_END "----  end  ----"
#define AC6_SECS 256

typedef struct {
    const char *name;
    size_t data, size;
    uint32_t ver;
} fs_sec;

/* a section name: printable ASCII, 2-15 characters, the rest of its 16 bytes 0 */
static int fs_name_ok(const uint8_t *p) {
    size_t l = 0;
    while (l < 16 && p[l]) {
        if (p[l] < 0x21 || p[l] > 0x7e) return 0;
        l++;
    }
    if (l < 2 || l == 16) return 0;
    for (size_t k = l; k < 16; k++) if (p[k]) return 0;
    return 1;
}

static const uint8_t *find_mark(const uint8_t *d, size_t n, const char *mark) {
    for (size_t i = 0; i + 16 <= n; i++) if (d[i] == '-' && !memcmp(d + i, mark, 16)) return d + i;
    return NULL;
}

/* every section in [p, end), nested blocks inside a section's data too */
static void fs_walk(const uint8_t *d, size_t p, size_t end, int depth, fs_sec *out, size_t *n) {
    if (depth > 8) return;
    while (p + 32 <= end) {
        if (!memcmp(d + p, FS_BEGIN, 16) || !memcmp(d + p, FS_END, 16)) { p += 32; continue; }
        if (!fs_name_ok(d + p)) return;
        uint32_t size = rd_le32(d + p + 16), ver = rd_le32(d + p + 20);
        size_t data = p + 32;
        if (size > end - data) return;
        if (*n < AC6_SECS) out[(*n)++] = (fs_sec){(const char *)d + p, data, size, ver};
        const uint8_t *b = find_mark(d + data, size, FS_BEGIN);
        if (b) fs_walk(d, (size_t)(b - d), data + size, depth + 1, out, n);
        p = data + size;
    }
}

static const fs_sec *fs_find(const fs_sec *s, size_t n, const char *name, size_t min_size) {
    for (size_t i = 0; i < n; i++) if (!strcmp(s[i].name, name) && s[i].size >= min_size) return &s[i];
    return NULL;
}

static int fs_has(const uint8_t *d, size_t n, const char *name) {
    if (n < 64 || memcmp(d, FS_BEGIN, 16)) return 0;
    fs_sec *s = malloc(AC6_SECS * sizeof *s);
    if (!s) return 0;
    size_t k = 0;
    fs_walk(d, 0, n, 0, s, &k);
    int has = fs_find(s, k, name, 0) != NULL;
    free(s);
    return has;
}

int ac6_is_game_file(const uint8_t *d, size_t n) { return fs_has(d, n, "PlayerBasicInfo"); }
int ac6_is_system_file(const uint8_t *d, size_t n) { return fs_has(d, n, "ProfileSummary"); }

/* ---------------------------------------------------------------- what the save holds */
/* OS tuning (OsReinforce): offset, id, label, the highest level (1: on or off) */
static const struct { int off; const char *id, *label; int max; } AC6_OS[] = {
    {0x00, "kinetic", "Kinetic Weapons: Fire Control Tuning", 5},
    {0x04, "energy", "Energy Weapons: Output Control Tuning", 5},
    {0x08, "explosive", "Explosive Weapons: Fuse Control Tuning", 5},
    {0x0C, "melee", "Melee Weapons: Drive Control Tuning", 3},
    {0x10, "direct", "Direct Hit Modifier: Damage Tuning", 3},
    {0x14, "acs", "ACS: Dynamic Deflection Control Tuning", 5},
    {0x24, "repair", "Repair Kits: Optimization", 4},
    {0x28, "access", "Access Speed: Optimization", 2},
    {0x2C, "weight", "Weight Control", 1},
    {0x30, "assault", "Assault Armor", 3},
    {0x34, "pulsearmor", "Pulse Armor", 2},
    {0x38, "pulseprot", "Pulse Protection", 3},
    {0x3C, "terminal", "Terminal Armor", 1},
    {0x40, "boostkick", "Boost Kick", 1},
    {0x44, "manualaim", "Manual Aiming", 1},
    {0x48, "weaponbay", "Weapon Bay", 1},
    {0x4C, "quickturn", "Quick Turn", 1},
};

/* the kinds of parts, by the inventory ID's type bits and the part ID's millions */
typedef struct { const char *key, *label; int type, lo, hi, lo2, hi2; } ac6_slot;
static const ac6_slot AC6_SLOTS[] = {
    {"rarm", "R-Arm Unit", 0, 10, 15, 0, 0},  {"larm", "L-Arm Unit", 0, 15, 25, 0, 0},
    {"rback", "R-Back Unit", 0, 30, 35, 0, 0}, {"lback", "L-Back Unit", 0, 35, 40, 25, 30},
    {"head", "Head", 1, 50, 51, 0, 0},         {"core", "Core", 1, 51, 52, 0, 0},
    {"arms", "Arms", 1, 52, 53, 0, 0},         {"legs", "Legs", 1, 53, 54, 0, 0},
    {"booster", "Booster", 6, 60, 65, 0, 0},   {"generator", "Generator", 7, 65, 70, 0, 0},
    {"fcs", "FCS", 5, 70, 75, 0, 0},           {"expansion", "Core Expansion", 0, 75, 80, 0, 0},
};
#define AC6_NSLOTS (sizeof AC6_SLOTS / sizeof AC6_SLOTS[0])

static int slot_of(uint32_t full) {
    int type = (int)(full >> 28), m = (int)((full & 0x0FFFFFFFu) / 1000000u);
    for (size_t i = 0; i < AC6_NSLOTS; i++) {
        const ac6_slot *s = &AC6_SLOTS[i];
        if (s->type == type && ((m >= s->lo && m < s->hi) || (m >= s->lo2 && m < s->hi2))) return (int)i;
    }
    return -1;
}

static const char *part_name(uint32_t base) {
    size_t lo = 0, hi = sizeof AC6_PARTS / sizeof AC6_PARTS[0];
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (AC6_PARTS[mid].id < base) lo = mid + 1; else hi = mid;
    }
    return lo < sizeof AC6_PARTS / sizeof AC6_PARTS[0] && AC6_PARTS[lo].id == base ? AC6_PARTS[lo].name : NULL;
}

typedef struct {
    rd_arena *a;
    const uint8_t *g, *s;      /* the game file, the system file (may be NULL) */
    size_t gn, sn;
    fs_sec gsec[AC6_SECS], ssec[AC6_SECS];
    size_t ngsec, nssec;
    long basic, osr, summary;  /* data offsets, -1 none */
    long counters[4];
    long misc;                 /* GameData_Misc's data (+0x24 the play time in seconds), -1 none */
    long inv;                  /* the first inventory record, -1 none */
    int ninv;
    gf_list fields;
    gf_listdef lists[AC6_NSLOTS * 2];
    size_t nlists;
} ac6_doc;

static const char *const COUNTER_SECS[4] = {"NpcArena", "Contribution", "PartsToken", "ClearInfo"};
static const char *const COUNTER_LABELS[4] = {"NPC Arena", "Contribution", "Parts Token", "Clear Info"};

/* UTF-16LE (at most units, up to a 0) -> UTF-8 */
static char *u16_text(rd_arena *a, const uint8_t *p, int units) {
    char *o = rd_alloc(a, (size_t)units * 4 + 1);
    if (!o) return NULL;
    size_t w = 0;
    for (int i = 0; i < units; i++) {
        uint32_t c = (uint32_t)(p[2 * i] | p[2 * i + 1] << 8);
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
            uint32_t c2 = (uint32_t)(p[2 * i + 2] | p[2 * i + 3] << 8);
            if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i++; }
        }
        if (c < 0x80) o[w++] = (char)c;
        else if (c < 0x800) { o[w++] = (char)(0xC0 | c >> 6); o[w++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { o[w++] = (char)(0xE0 | c >> 12); o[w++] = (char)(0x80 | ((c >> 6) & 0x3F)); o[w++] = (char)(0x80 | (c & 0x3F)); }
        else { o[w++] = (char)(0xF0 | c >> 18); o[w++] = (char)(0x80 | ((c >> 12) & 0x3F)); o[w++] = (char)(0x80 | ((c >> 6) & 0x3F)); o[w++] = (char)(0x80 | (c & 0x3F)); }
    }
    o[w] = 0;
    return o;
}

/* UTF-8 -> UTF-16LE units in out (cap units); -1 when it doesn't fit or isn't UTF-8 */
static int u16_from(const char *s, uint16_t *out, int cap) {
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p;) {
        uint32_t c = *p;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (c >= 0x80 && !extra) return -1;
        if (extra) c &= 0x3Fu >> extra;
        p++;
        for (int x = 0; x < extra; x++, p++) {
            if ((*p & 0xC0) != 0x80) return -1;
            c = c << 6 | (*p & 0x3F);
        }
        if (c < 0x20) return -1;
        if (c >= 0x10000) {
            if (n + 2 > cap) return -1;
            c -= 0x10000;
            out[n++] = (uint16_t)(0xD800 + (c >> 10));
            out[n++] = (uint16_t)(0xDC00 + (c & 0x3FF));
        } else {
            if (n + 1 > cap) return -1;
            out[n++] = (uint16_t)c;
        }
    }
    return n;
}

#define NAME_UNITS 16      /* the pilot's name: 16 characters and a 0 in 34 bytes */
#define NAME_BYTES 34

/* a used inventory record: handle type byte 0x?8 with the part ID's type bits, last word 0 */
static int inv_record(const uint8_t *r) {
    uint32_t h = rd_le32(r), id = rd_le32(r + 4);
    return ((h >> 24) & 0x0F) == 0x08 && (h >> 28) == (id >> 28) && id != 0xFFFFFFFFu && rd_le32(r + 12) == 0;
}

static int ac6_load(rd_arena *a, const rd_file *game, const rd_file *sys, ac6_doc *d, char *err, size_t err_sz) {
    memset(d, 0, sizeof *d);
    d->a = a;
    d->g = game->data;
    d->gn = game->len;
    d->s = sys ? sys->data : NULL;
    d->sn = sys ? sys->len : 0;
    d->basic = d->osr = d->summary = d->inv = d->misc = -1;
    for (int i = 0; i < 4; i++) d->counters[i] = -1;
    if (d->gn < 64 || memcmp(d->g, FS_BEGIN, 16)) return rd_fail(err, err_sz, "not_ac6: %s isn't an Armored Core VI save", game->key);
    fs_walk(d->g, 0, d->gn, 0, d->gsec, &d->ngsec);
    if (d->s && d->sn >= 64 && !memcmp(d->s, FS_BEGIN, 16)) fs_walk(d->s, 0, d->sn, 0, d->ssec, &d->nssec);
    const fs_sec *b = fs_find(d->gsec, d->ngsec, "PlayerBasicInfo", 0xA2);
    if (!b) return rd_fail(err, err_sz, "not_ac6: no pilot in %s", game->key);
    d->basic = (long)b->data;
    const fs_sec *o = fs_find(d->gsec, d->ngsec, "OsReinforce", 0x50);
    if (o) d->osr = (long)o->data;
    for (int i = 0; i < 4; i++) {
        const fs_sec *c = fs_find(d->gsec, d->ngsec, COUNTER_SECS[i], 4);
        if (c && c->size == 4) d->counters[i] = (long)c->data;
    }
    const fs_sec *mi = fs_find(d->gsec, d->ngsec, "GameData_Misc", 0x28);
    if (mi) d->misc = (long)mi->data;
    const fs_sec *ps = d->nssec ? fs_find(d->ssec, d->nssec, "ProfileSummary", 0x10 + NAME_BYTES) : NULL;
    if (ps) d->summary = (long)ps->data;
    /* the inventory: PlayerGameData's own data before its nested block, records of 16 bytes {handle, (type << 28) |
     * part ID, count, 0} where the handle's type byte is 0x?8 with the part ID's type bits. Where the table starts moves
     * as the pilot owns more (empty slots are 0xFF), so the first record decides it; whole records up to the block. */
    const fs_sec *pg = fs_find(d->gsec, d->ngsec, "PlayerGameData", 32);
    if (pg) {
        const uint8_t *nb = find_mark(d->g + pg->data, pg->size, FS_BEGIN);
        size_t end = nb ? (size_t)(nb - d->g) : 0;
        for (size_t q = pg->data; end && q + 16 <= end; q += 4) {
            if (!inv_record(d->g + q)) continue;
            if ((end - q) % 16) break;                 /* not a table that ends at the block */
            d->inv = (long)q;
            d->ninv = (int)((end - q) / 16);
            break;
        }
    }
    return 0;
}

static gf_field *add_int(ac6_doc *d, const char *id, const char *group, const char *label, long long v, long long lo,
                         long long hi, const char *unit, const char *desc) {
    gf_field *f = gf_add(d->a, &d->fields, id, group, label, NULL);
    if (!f) return NULL;
    f->kind = GF_INTEGER;
    f->vkind = GV_INTEGER;
    f->ival = v;
    f->min = lo;
    f->max = hi;
    f->unit = unit;
    f->desc = desc;
    return f;
}

static int build_fields(ac6_doc *d) {
    rd_arena *a = d->a;
    const uint8_t *g = d->g;
    /* the pilot */
    gf_field *f = gf_add(a, &d->fields, "ac6.pilot", "Pilot", "Pilot Name", NULL);
    if (!f) return -1;
    f->kind = GF_TEXT;
    f->vkind = GV_TEXT;
    f->max_len = NAME_UNITS;
    f->sval = u16_text(a, g + d->basic + 0x80, NAME_UNITS + 1);
    f->desc = "Shown in the game and on the load screen (both are changed).";
    if (!add_int(d, "ac6.coam", "Pilot", "COAM", rd_le32(g + d->basic + 0x6C), 0, 999999999, "money", "Money for parts, repairs and ammunition.")) return -1;
    if (!add_int(d, "ac6.coam_total", "Pilot", "COAM Earned in Total", rd_le32(g + d->basic + 0x70), 0, 999999999, "money", "What the pilot has earned so far.")) return -1;
    f = gf_add(a, &d->fields, "ac6.ap", "Pilot", "AP", NULL);
    if (!f) return -1;
    f->kind = GF_READONLY;
    f->vkind = GV_TEXT;
    f->sval = rd_printf(a, "%u", rd_le32(g + d->basic + 0x0C));
    f->desc = "The AC's armour points, from its parts.";
    if (d->misc >= 0 && !add_int(d, "ac6.playtime", "Pilot", "Play Time (seconds)", rd_le32(g + d->misc + 0x24), 0, 999999999, NULL,
                                 "The play time the save shows, in seconds (3,600 an hour).")) return -1;
    /* OS tuning */
    for (size_t i = 0; d->osr >= 0 && i < sizeof AC6_OS / sizeof AC6_OS[0]; i++) {
        uint32_t v = rd_le32(g + d->osr + AC6_OS[i].off);
        const char *id = rd_printf(a, "ac6.os.%s", AC6_OS[i].id);
        f = gf_add(a, &d->fields, id, "OS Tuning", AC6_OS[i].label, NULL);
        if (!f) return -1;
        if (AC6_OS[i].max == 1 && v <= 1) {
            f->kind = GF_TOGGLE;
            f->vkind = GV_TOGGLE;
            f->bval = v != 0;
            f->desc = "Unlocked with OS tuning.";
            continue;
        }
        int n = AC6_OS[i].max + 1 + (v > (uint32_t)AC6_OS[i].max);
        gf_option *opt = rd_alloc(a, (size_t)n * sizeof *opt);
        if (!opt) return -1;
        for (int k = 0; k <= AC6_OS[i].max; k++) {
            opt[k].value = rd_printf(a, "%d", k);
            opt[k].label = k ? rd_printf(a, "Level %d", k) : "Off";
        }
        if (v > (uint32_t)AC6_OS[i].max) { opt[n - 1].value = rd_printf(a, "%u", v); opt[n - 1].label = rd_printf(a, "%u (as saved)", v); }
        f->kind = GF_CHOICE;
        f->vkind = GV_CHOICE;
        f->opts = opt;
        f->n_opts = (size_t)n;
        f->sval = rd_printf(a, "%u", v);
        f->desc = rd_printf(a, "Levels 1 to %d, bought with OST chips.", AC6_OS[i].max);
    }
    /* the parts the pilot owns, each a choice of the parts of its kind */
    int per_slot[AC6_NSLOTS] = {0};
    for (int r = 0; d->inv >= 0 && r < d->ninv; r++) {
        const uint8_t *rec = g + d->inv + (size_t)r * 16;
        uint32_t h = rd_le32(rec), full = rd_le32(rec + 4);
        if (h == 0xFFFFFFFFu || full == 0xFFFFFFFFu || !full || !inv_record(rec)) continue;
        int s = slot_of(full);
        const char *nm = part_name(full & 0x0FFFFFFFu);
        const char *id = rd_printf(a, "ac6.part.%d", r);
        if (s < 0 || !nm) {
            f = gf_add(a, &d->fields, id, "Parts", "Other Part", NULL);
            if (!f) return -1;
            f->kind = GF_READONLY;
            f->vkind = GV_TEXT;
            f->sval = rd_printf(a, "%u", full & 0x0FFFFFFFu);
            f->desc = "A part this editor doesn't know by name.";
            continue;
        }
        per_slot[s]++;
        f = gf_add(a, &d->fields, id, "Parts", rd_printf(a, "%s %d", AC6_SLOTS[s].label, per_slot[s]), NULL);
        if (!f) return -1;
        f->kind = GF_CHOICE;
        f->vkind = GV_CHOICE;
        f->sval = rd_printf(a, "%u", full);
        f->list = rd_printf(a, "ac6.%s", AC6_SLOTS[s].key);
        f->desc = "Swaps this part for another of its kind (the AC keeps using this slot of the inventory).";
        f->experimental = 1;
    }
    /* the shared lists of the kinds the pilot owns */
    for (size_t s = 0; s < AC6_NSLOTS; s++) {
        if (!per_slot[s]) continue;
        const ac6_slot *sl = &AC6_SLOTS[s];
        size_t n = 0;
        for (size_t i = 0; i < sizeof AC6_PARTS / sizeof AC6_PARTS[0]; i++) if (slot_of(((uint32_t)sl->type << 28) | AC6_PARTS[i].id) == (int)s) n++;
        gf_option *opt = rd_alloc(a, (n + 1) * sizeof *opt);
        if (!opt) return -1;
        size_t k = 0;
        for (size_t i = 0; i < sizeof AC6_PARTS / sizeof AC6_PARTS[0]; i++) {
            uint32_t full = ((uint32_t)sl->type << 28) | AC6_PARTS[i].id;
            if (slot_of(full) != (int)s) continue;
            opt[k].value = rd_printf(a, "%u", full);
            opt[k].label = AC6_PARTS[i].name;
            k++;
        }
        d->lists[d->nlists++] = (gf_listdef){rd_printf(a, "ac6.%s", sl->key), opt, k};
        /* labels for the fields that use it */
        for (size_t fi = 0; fi < d->fields.n; fi++) {
            gf_field *ff = &d->fields.v[fi];
            if (ff->list && !strcmp(ff->list, d->lists[d->nlists - 1].id)) { ff->opts = opt; ff->n_opts = k; }
        }
    }
    /* parts to add: every weapon and frame part of each kind, and all of them at once */
    for (size_t s = 0; d->inv >= 0 && s < AC6_NSLOTS; s++) {
        const ac6_slot *sl = &AC6_SLOTS[s];
        if (sl->type > 1 || !strcmp(sl->key, "expansion")) continue;
        size_t n = 0;
        for (size_t i = 0; i < sizeof AC6_PARTS / sizeof AC6_PARTS[0]; i++) if (slot_of(((uint32_t)sl->type << 28) | AC6_PARTS[i].id) == (int)s) n++;
        gf_option *opt = rd_alloc(a, (n + 2) * sizeof *opt);
        if (!opt) return -1;
        size_t k = 0;
        opt[k++] = (gf_option){"0", "Choose a part to add", NULL};
        for (size_t i = 0; i < sizeof AC6_PARTS / sizeof AC6_PARTS[0]; i++) {
            uint32_t full = ((uint32_t)sl->type << 28) | AC6_PARTS[i].id;
            if (slot_of(full) != (int)s) continue;
            opt[k++] = (gf_option){rd_printf(a, "%u", full), AC6_PARTS[i].name, NULL};
        }
        const char *lid = rd_printf(a, "ac6.add.%s", sl->key);
        d->lists[d->nlists++] = (gf_listdef){lid, opt, k};
        f = gf_add(a, &d->fields, lid, "Add Parts", rd_printf(a, "Add %s", sl->label), NULL);
        if (!f) return -1;
        f->kind = GF_CHOICE;
        f->vkind = GV_CHOICE;
        f->sval = "0";
        f->list = lid;
        f->opts = opt;
        f->n_opts = k;
        f->desc = "Puts one more of this part in the pilot's parts, ready in the garage.";
        f->experimental = 1;
    }
    if (d->inv >= 0) {
        f = gf_add(a, &d->fields, "ac6.addall", "Add Parts", "Add Every Part", NULL);
        if (!f) return -1;
        f->kind = GF_ACTION;
        f->vkind = GV_ACTION;
        f->desc = "Every weapon and frame part the pilot doesn't own yet, one of each.";
        f->experimental = 1;
    }
    /* counters whose meaning isn't confirmed */
    for (int i = 0; i < 4; i++) {
        if (d->counters[i] < 0) continue;
        gf_field *c = add_int(d, rd_printf(a, "ac6.count.%s", COUNTER_SECS[i]), "Other Counters", COUNTER_LABELS[i],
                              rd_le32(g + d->counters[i]), 0, 999999, NULL,
                              rd_printf(a, "The save's %s value. What the game does with it isn't confirmed yet.", COUNTER_SECS[i]));
        if (!c) return -1;
        c->experimental = 1;
    }
    return 0;
}

static const char *const NOTES[] = {
    "Read from the save's own data (userdata0000; the pilot's name also in userdata0009). Values are changed in place and each file is read back before it is written, with a backup of each first.",
    "Field offsets and part names: The Grand Archives' ARMORED CORE VI table (GPL-3.0). Experimental: start the game offline the first time after editing.",
};

int ac6_inspect_json(const rd_file *game, const rd_file *sys, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    ac6_doc *d = malloc(sizeof *d);
    int rc = d ? ac6_load(&a, game, sys, d, err, err_sz) : rd_fail(err, err_sz, "out_of_memory");
    if (!rc && build_fields(d) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
    if (!rc && rd_generic_inspect_lists(out, "ac6", "Armored Core VI", game->key, &d->fields, NOTES, 2, NULL, d->lists, d->nlists) < 0)
        rc = rd_fail(err, err_sz, "out_of_memory");
    free(d);
    rd_arena_free(&a);
    return rc;
}

static int choice_ok(const gf_field *f, const char *v) {
    for (size_t i = 0; i < f->n_opts; i++) if (!strcmp(f->opts[i].value, v)) return 1;
    return 0;
}

static int put_name(uint8_t *p, const uint16_t *u, int n) {
    memset(p, 0, NAME_BYTES);
    for (int i = 0; i < n; i++) { p[2 * i] = (uint8_t)u[i]; p[2 * i + 1] = (uint8_t)(u[i] >> 8); }
    return 0;
}

int ac6_apply_json(const rd_file *game, const rd_file *sys, const char *body, size_t body_len, rd_file *game_out,
                   rd_file *sys_out, gj_buf *json, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    memset(game_out, 0, sizeof *game_out);
    memset(sys_out, 0, sizeof *sys_out);
    ac6_doc *d = calloc(2, sizeof *d), *d2 = d ? d + 1 : NULL;
    uint8_t *g2 = NULL, *s2 = NULL;
    int gch = 0, sch = 0;
    rd_edits ed;
    int rc = d ? ac6_load(&a, game, sys, d, err, err_sz) : rd_fail(err, err_sz, "out_of_memory");
    if (!rc && build_fields(d) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
    if (!rc) rc = rd_generic_edits(&a, body, body_len, &d->fields, &ed, err, err_sz);
    if (!rc) {
        g2 = malloc(game->len);
        s2 = sys ? malloc(sys->len ? sys->len : 1) : NULL;
        if (!g2 || (sys && !s2)) rc = rd_fail(err, err_sz, "out_of_memory");
        else { memcpy(g2, game->data, game->len); if (sys) memcpy(s2, sys->data, sys->len); }
    }
    uint32_t *adds = calloc(1024, sizeof *adds);
    size_t nadd = 0;
    if (!adds && !rc) rc = rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; !rc && i < ed.n; i++) {
        const char *id = ed.v[i].id, *t = ed.v[i].text;
        const gf_field *f = gf_find(&d->fields, id);
        long long v;
        if (!strcmp(id, "ac6.pilot")) {
            uint16_t u[NAME_UNITS + 2];
            int n = u16_from(t, u, NAME_UNITS);
            if (n <= 0) { rc = rd_fail(err, err_sz, "bad_value: the pilot's name is 1 to %d characters", NAME_UNITS); break; }
            /* the load screen's copy too, when it is the same name */
            if (d->summary >= 0 && s2 && !memcmp(d->s + d->summary + 0x10, d->g + d->basic + 0x80, NAME_BYTES)) { put_name(s2 + d->summary + 0x10, u, n); sch = 1; }
            put_name(g2 + d->basic + 0x80, u, n);
            gch = 1;
        } else if (!strcmp(id, "ac6.coam") || !strcmp(id, "ac6.coam_total") || !strncmp(id, "ac6.count.", 10)) {
            if (rd_parse_int(t, &v) < 0 || v < f->min || v > f->max) { rc = rd_fail(err, err_sz, "out_of_range: %s must be %lld to %lld", f->label, f->min, f->max); break; }
            long off = !strcmp(id, "ac6.coam") ? d->basic + 0x6C : !strcmp(id, "ac6.coam_total") ? d->basic + 0x70 : -1;
            for (int k = 0; off < 0 && k < 4; k++) if (!strcmp(id + 10, COUNTER_SECS[k])) off = d->counters[k];
            if (off < 0) { rc = rd_fail(err, err_sz, "unknown_field: %s", id); break; }
            rd_put32(g2 + off, (uint32_t)v);
            gch = 1;
        } else if (!strncmp(id, "ac6.os.", 7)) {
            size_t k = 0;
            while (k < sizeof AC6_OS / sizeof AC6_OS[0] && strcmp(id + 7, AC6_OS[k].id)) k++;
            if (k == sizeof AC6_OS / sizeof AC6_OS[0] || d->osr < 0) { rc = rd_fail(err, err_sz, "unknown_field: %s", id); break; }
            if (f->kind == GF_TOGGLE) v = !strcmp(t, "true");
            else if (!choice_ok(f, t) || rd_parse_int(t, &v) < 0) { rc = rd_fail(err, err_sz, "bad_value: %s", f->label); break; }
            rd_put32(g2 + d->osr + AC6_OS[k].off, (uint32_t)v);
            gch = 1;
        } else if (!strcmp(id, "ac6.playtime")) {
            if (d->misc < 0 || rd_parse_int(t, &v) < 0 || v < f->min || v > f->max) { rc = rd_fail(err, err_sz, "out_of_range: %s", f->label); break; }
            rd_put32(g2 + d->misc + 0x24, (uint32_t)v);
            gch = 1;
        } else if (!strncmp(id, "ac6.add.", 8)) {
            if (!strcmp(t, "0")) continue;
            if (!choice_ok(f, t) || rd_parse_int(t, &v) < 0) { rc = rd_fail(err, err_sz, "bad_value: %s", f->label); break; }
            if (nadd < 1024) adds[nadd++] = (uint32_t)v;
        } else if (!strcmp(id, "ac6.addall")) {
            /* every weapon and frame part not owned */
            for (size_t q = 0; q < sizeof AC6_PARTS / sizeof AC6_PARTS[0] && nadd < 1024; q++) {
                for (uint32_t ty = 0; ty < 2; ty++) {
                    uint32_t full = ty << 28 | AC6_PARTS[q].id;
                    int sl = slot_of(full);
                    if (sl < 0 || AC6_SLOTS[sl].type != (int)ty || !strcmp(AC6_SLOTS[sl].key, "expansion")) continue;
                    int owned = 0;
                    for (int r = 0; r < d->ninv && !owned; r++) owned = inv_record(d->g + d->inv + (size_t)r * 16) && rd_le32(d->g + d->inv + (size_t)r * 16 + 4) == full;
                    for (size_t z = 0; z < nadd && !owned; z++) owned = adds[z] == full;
                    if (!owned) adds[nadd++] = full;
                }
            }
        } else if (!strncmp(id, "ac6.part.", 9)) {
            int r = atoi(id + 9);
            if (f->kind != GF_CHOICE || r < 0 || r >= d->ninv || !choice_ok(f, t) || rd_parse_int(t, &v) < 0) { rc = rd_fail(err, err_sz, "bad_value: %s", f->label); break; }
            uint32_t cur = rd_le32(d->g + d->inv + (size_t)r * 16 + 4);
            if (slot_of((uint32_t)v) != slot_of(cur)) { rc = rd_fail(err, err_sz, "bad_value: %s takes a part of the same kind", f->label); break; }
            rd_put32(g2 + d->inv + (size_t)r * 16 + 4, (uint32_t)v);
            gch = 1;
        } else {
            rc = rd_fail(err, err_sz, "read_only: %s can't be changed", f ? f->label : id);
        }
    }
    /* the added parts: records after the last one, each with the next handle (the game numbers them again when it
     * saves), the count 100 the game writes */
    int used = 0;
    if (!rc && nadd) {
        if (d->inv < 0) rc = rd_fail(err, err_sz, "read_only: this save has no parts list");
        int last = -1;
        uint32_t top = 0;
        for (int r = 0; !rc && r < d->ninv; r++) {
            const uint8_t *rec = d->g + d->inv + (size_t)r * 16;
            if (!inv_record(rec)) continue;
            used++;
            last = r;
            if ((rd_le32(rec) & 0xFFFFFFu) > top) top = rd_le32(rec) & 0xFFFFFFu;
        }
        int at = last + 1;
        for (size_t k = 0; !rc && k < nadd; k++) {
            while (at < d->ninv && rd_le32(g2 + d->inv + (size_t)at * 16) != 0xFFFFFFFFu) at++;
            if (at >= d->ninv) { rc = rd_fail(err, err_sz, "out_of_range: the parts list is full"); break; }
            uint8_t *rec = g2 + d->inv + (size_t)at * 16;
            rd_put32(rec, ((adds[k] >> 28) << 28) | 0x08000000u | (++top & 0xFFFFFFu));
            rd_put32(rec + 4, adds[k]);
            rd_put32(rec + 8, 100);
            rd_put32(rec + 12, 0);
            at++;
            gch = 1;
        }
    }
    if (!rc && !gch && !sch) rc = rd_fail(err, err_sz, "no_change: nothing to write");
    /* read the new files again: every edit must show */
    if (!rc) {
        rd_file ng = {game->key, g2, game->len}, ns = {sys ? sys->key : NULL, s2, sys ? sys->len : 0};
        char e2[200];
        if (ac6_load(&a, &ng, sys ? &ns : NULL, d2, e2, sizeof e2) < 0 || build_fields(d2) < 0) rc = rd_fail(err, err_sz, "verify_failed: %s", e2);
        /* the same sections in the same places, so nothing else moved */
        if (!rc && (d2->ngsec != d->ngsec || d2->basic != d->basic || d2->osr != d->osr || d2->inv != d->inv)) rc = rd_fail(err, err_sz, "verify_failed: the save's layout changed");
        if (!rc && sch && d2->summary >= 0 && memcmp(s2 + d2->summary + 0x10, g2 + d2->basic + 0x80, NAME_BYTES)) rc = rd_fail(err, err_sz, "verify_failed: the load screen's name");
        gj_buf ch;
        gj_buf_init(&ch);
        /* the adds are checked by the records they made, the rest by the values read back */
        rd_edits rest = ed;
        rest.v = rd_alloc(&a, (ed.n + 1) * sizeof *rest.v);
        rest.n = 0;
        for (size_t i = 0; rest.v && i < ed.n; i++)
            if (strncmp(ed.v[i].id, "ac6.add.", 8) && strcmp(ed.v[i].id, "ac6.addall")) rest.v[rest.n++] = ed.v[i];
        if (!rc && nadd) {
            int now = 0;
            for (int r = 0; r < d2->ninv; r++) now += inv_record(d2->g + d2->inv + (size_t)r * 16);
            if (now != used + (int)nadd) rc = rd_fail(err, err_sz, "verify_failed: the added parts didn't read back");
        }
        if (!rc && rest.n) rc = rd_generic_verify(&d->fields, &d2->fields, &rest, &ch, err, err_sz);
        if (!rc && nadd) gj_buf_printf(&ch, "%s\"%zu part%s added\"", ch.len ? "," : "", nadd, nadd == 1 ? "" : "s");
        if (!rc) {
            gj_buf_puts(json, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
            if (ch.len) gj_buf_put(json, ch.data, ch.len);
            gj_buf_puts(json, "]}");
        }
        gj_buf_free(&ch);
    }
    if (!rc && gch) { game_out->key = strdup(game->key); game_out->data = g2; game_out->len = game->len; g2 = NULL; }
    if (!rc && sch) { sys_out->key = strdup(sys->key); sys_out->data = s2; sys_out->len = sys->len; s2 = NULL; }
    free(adds);
    free(g2);
    free(s2);
    free(d);
    rd_arena_free(&a);
    return rc;
}
