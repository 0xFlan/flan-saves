/* Ghost of Yotei save editor: see yotei_save.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yotei_save.h"

#define HEADER 16
#define RECORD 21
#define NAME_MAX_LEN 40
#define ITEMS_MAX 256
#define FIRST_ITEM "ArrowNormal"
#define STEP_RECORD 12
#define STEPS_MAX 92

typedef struct {
    const char *name;
    size_t amount;      /* where the amount is */
    uint32_t value, second;
    int owned;
} yt_item;

/* a list of things to learn, each locked, available or learned */
typedef struct {
    size_t at[STEPS_MAX];       /* where each state is */
    size_t n;                   /* 0 when the list isn't as it is understood */
    size_t available, learned;
} yt_steps;

typedef struct {
    yt_item v[ITEMS_MAX];
    size_t n;
    size_t used;
    yt_steps skills, growth;    /* growth: health and spirit, in one list */
} yt_save;

static const uint8_t LOCKED[2] = {0, 0}, AVAILABLE[2] = {1, 0x40}, LEARNED[2] = {2, 0xC0};

/* the items with a name here; any other the player has goes to Other Items under the save's own name */
typedef enum { YT_MONEY, YT_CURRENCY, YT_MATERIAL, YT_AMMO } yt_kind;
static const struct { const char *name, *label; yt_kind kind; } KNOWN[] = {
    {"Mon", "Mon", YT_MONEY},
    {"CVCurrency", "Oni Raider Mask Pieces", YT_CURRENCY},
    {"NVCurrency", "Shinobi Steel", YT_CURRENCY},
    {"GVCurrency", "Gun Parts", YT_CURRENCY},
    {"SVCurrency", "Viper Rations", YT_CURRENCY},
    {"IngredComMetal", "Metal (Common)", YT_MATERIAL},
    {"IngredRarMetal", "Metal (Rare)", YT_MATERIAL},
    {"IngredComWood", "Wood (Common)", YT_MATERIAL},
    {"IngredRarWood", "Wood (Rare)", YT_MATERIAL},
    {"IngredComCloth", "Cloth (Common)", YT_MATERIAL},
    {"IngredComPlant", "Plants (Common)", YT_MATERIAL},
    {"IngredUncPowder", "Black Powder", YT_MATERIAL},
    {"IngredComFood", "Food (Common)", YT_MATERIAL},
    {"IngredUncfood", "Food (Uncommon)", YT_MATERIAL},
    {"Flowers", "Flowers", YT_MATERIAL},
    {"ArrowNormal", "Arrows", YT_AMMO},
    {"ArrowHeavy", "Heavy Arrows", YT_AMMO},
    {"ArrowFire", "Fire Arrows", YT_AMMO},
    {"ArrowDisarm", "Disarming Arrows", YT_AMMO},
    {"AmmoMetsubushi", "Metsubushi", YT_AMMO},
    {"AmmoSake", "Sake", YT_AMMO},
};
#define N_KNOWN (sizeof KNOWN / sizeof KNOWN[0])

static uint32_t checksum(const uint8_t *d, size_t used) {
    uint32_t sum = rd_le32(d) + (uint32_t)used;
    for (size_t i = HEADER; i < used; i++) sum += d[i];
    return sum;
}

/* the name at p (its length first), copied; *next is what follows it. NULL when there is none */
static const char *read_name(rd_arena *a, const uint8_t *d, size_t end, size_t p, size_t *next) {
    if (end < 4 || p > end - 4) return NULL;
    uint32_t n = rd_le32(d + p);
    if (n < 2 || n > NAME_MAX_LEN || n > end - p - 4) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = d[p + 4 + i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')) return NULL;
    }
    *next = p + 4 + n;
    return rd_strndup(a, (const char *)d + p + 4, n);
}

/* the table whose count is at p: 1 read, 0 it isn't one */
static int read_table(rd_arena *a, const uint8_t *d, size_t p, yt_save *s) {
    uint32_t n = rd_le32(d + p);
    if (n < 2 || n > ITEMS_MAX) return 0;
    int mon = 0;
    p += 4;
    for (uint32_t i = 0; i < n; i++) {
        yt_item *it = &s->v[i];
        it->name = read_name(a, d, s->used, p, &p);
        if (!it->name || s->used - p < RECORD || d[p + 4] > 1) return 0;
        for (uint32_t k = 0; k < i; k++) if (!strcmp(s->v[k].name, it->name)) return 0;
        it->owned = d[p + 4];
        it->amount = p + 5;
        it->value = rd_le32(d + p + 5);
        it->second = rd_le32(d + p + 9);
        mon |= !strcmp(it->name, "Mon");
        p += RECORD;
    }
    s->n = n;
    return mon;
}

/* the list's count records, all of them or none */
static void read_steps(const uint8_t *d, size_t used, uint16_t list, size_t count, yt_steps *s) {
    static const uint8_t NOTHING[5];
    size_t n = 0, available = 0, learned = 0;
    for (size_t p = HEADER; p + STEP_RECORD <= used; p++) {
        const uint8_t *r = d + p;
        if (r[0] != 2 || r[1] != (uint8_t)list || r[2] != (uint8_t)(list >> 8)) continue;
        /* the same three bytes in other data aren't a record. A record of the list that reads like this is missed by the count */
        int open = !memcmp(r + 5, AVAILABLE, 2), done = !memcmp(r + 5, LEARNED, 2);
        if (memcmp(r + 7, NOTHING, 5) || (!open && !done && memcmp(r + 5, LOCKED, 2))) continue;
        if (n == count) return;
        available += (size_t)open;
        learned += (size_t)done;
        for (size_t k = 0; k < n; k++) if (!memcmp(d + s->at[k] - 2, r + 3, 2)) return;
        s->at[n++] = p + 5;
        p += STEP_RECORD - 1;
    }
    if (n != count) return;
    s->n = n;
    s->available = available;
    s->learned = learned;
}

static int load(rd_arena *a, const uint8_t *d, size_t len, yt_save *s, char *err, size_t err_sz) {
    memset(s, 0, sizeof *s);
    if (len < HEADER) return rd_fail(err, err_sz, "not_yotei: this isn't a Ghost of Yotei save");
    uint32_t used = rd_le32(d + 8);
    if (used <= HEADER || used > len) return rd_fail(err, err_sz, "not_yotei: this save is empty or isn't a Ghost of Yotei save");
    s->used = used;
    if (rd_le32(d + 12) != checksum(d, used)) return rd_fail(err, err_sz, "not_yotei: the save's checksum is wrong");
    /* the count, then the first item's name; the later table with 16-byte records doesn't read as this one */
    const size_t nl = sizeof FIRST_ITEM - 1;
    int found = 0;
    size_t at = 0;
    for (size_t p = HEADER; p + 8 + nl <= used; p++) {
        if (rd_le32(d + p + 4) != nl || memcmp(d + p + 8, FIRST_ITEM, nl)) continue;
        if (read_table(a, d, p, s)) { found++; at = p; }
    }
    if (found != 1) return rd_fail(err, err_sz, "not_yotei: the save's item table wasn't found");
    read_table(a, d, at, s);        /* a later place that wasn't a table may have written over it */
    read_steps(d, used, 0x2BAA, 92, &s->skills);
    read_steps(d, used, 0x2BA9, 26, &s->growth);
    return 0;
}

int yotei_is_save(const uint8_t *d, size_t n) {
    rd_arena a;
    rd_arena_init(&a);
    char err[128];
    yt_save *s = malloc(sizeof *s);
    int ok = s && load(&a, d, n, s, err, sizeof err) == 0;
    free(s);
    rd_arena_free(&a);
    return ok;
}

/* ---------------------------------------------------------------- fields */
static const yt_item *item_named(const yt_save *s, const char *name) {
    for (size_t i = 0; i < s->n; i++) if (!strcmp(s->v[i].name, name)) return &s->v[i];
    return NULL;
}

static int is_ammo(const char *name) { return rd_has_prefix(name, "Arrow") || rd_has_prefix(name, "Ammo") || rd_has_prefix(name, "Bullet"); }

static int add_item(rd_arena *a, gf_list *l, const yt_item *it, const char *label, const char *group, long long max,
                    const char *unit, const char *desc, int experimental) {
    gf_field *f = gf_add(a, l, rd_printf(a, "yotei.item.%s", it->name), group, label, NULL);
    if (!f) return -1;
    f->kind = GF_INTEGER;
    f->vkind = GV_INTEGER;
    f->ival = it->value;
    f->min = 0;
    f->max = it->value > max ? it->value : max;
    f->unit = unit;
    f->desc = desc;
    f->experimental = experimental;
    return 0;
}

static int add_action(rd_arena *a, gf_list *l, const char *id, const char *group, const char *label, const char *desc) {
    gf_field *f = gf_add(a, l, id, group, label, NULL);
    if (!f) return -1;
    f->kind = GF_ACTION;
    f->vkind = GV_ACTION;
    f->desc = desc;
    f->experimental = 1;
    return 0;
}

/* whether the action changes the state at p: the skills' only what is available, the growth's everything */
static int action_changes(const char *id, const uint8_t *d, size_t p) {
    return !strcmp(id, "yotei.growth.max") ? memcmp(d + p, LEARNED, 2) != 0 : !memcmp(d + p, AVAILABLE, 2);
}
static const yt_steps *action_steps(const yt_save *s, const char *id) {
    return !strcmp(id, "yotei.growth.max") ? &s->growth : !strcmp(id, "yotei.skills.learn") ? &s->skills : NULL;
}

static int build_fields(rd_arena *a, const yt_save *s, gf_list *l) {
    static const struct { yt_kind kind; const char *group; } GROUPS[] = {
        {YT_MONEY, "Money"}, {YT_CURRENCY, "Upgrade Materials"}, {YT_MATERIAL, "Materials"}, {YT_AMMO, "Ammunition"}};
    for (size_t g = 0; g < sizeof GROUPS / sizeof GROUPS[0]; g++)
        for (size_t i = 0; i < N_KNOWN; i++) {
            const yt_item *it = item_named(s, KNOWN[i].name);
            /* a currency can be given before the player has found the first; anything else only once they have had it */
            if (KNOWN[i].kind != GROUPS[g].kind || !it || (!it->owned && KNOWN[i].kind != YT_CURRENCY)) continue;
            int rc;
            if (!strcmp(it->name, "Mon")) rc = add_item(a, l, it, KNOWN[i].label, GROUPS[g].group, 999999, "money", "The money the player carries. To see a change, open this save from Load Game: autosaves are saves of their own.", 0);
            else if (KNOWN[i].kind == YT_AMMO) {
                if (it->second != it->value) continue;      /* not as it is understood: left alone */
                rc = add_item(a, l, it, KNOWN[i].label, GROUPS[g].group, 99, "count",
                              "The game keeps more than the player can usually carry.", 0);
            } else rc = add_item(a, l, it, KNOWN[i].label, GROUPS[g].group, 999, "count", rd_printf(a, "The save calls it %s.", it->name), 0);
            if (rc < 0) return -1;
        }
    if (s->growth.n > s->growth.learned &&
        add_action(a, l, "yotei.growth.max", "Health and Spirit", "Max Out Health and Spirit",
                   "Every upgrade of both. Hot springs and bamboo strikes still on the map may give nothing more.") < 0) return -1;
    if (s->skills.available &&
        add_action(a, l, "yotei.skills.learn", "Skills", "Learn Every Available Skill",
                   rd_printf(a, "Learns the %zu skill%s an altar could teach now. Load it and save in the game to open the next ones.",
                             s->skills.available, s->skills.available == 1 ? "" : "s")) < 0) return -1;
    /* what the player has that isn't named above */
    for (size_t i = 0; i < s->n; i++) {
        const yt_item *it = &s->v[i];
        int known = 0;
        for (size_t k = 0; k < N_KNOWN; k++) known |= !strcmp(KNOWN[k].name, it->name);
        if (known || !it->owned || it->second != (is_ammo(it->name) ? it->value : 0)) continue;
        if (add_item(a, l, it, it->name, "Other Items", is_ammo(it->name) ? 99 : 999, "count", "Shown under the save's own name for it.", 1) < 0) return -1;
    }
    return 0;
}

static const char *const NOTES[] = {
    "To see a change, open this save from the game's Load Game menu: an autosave is a save of its own and isn't changed with it.",
    "Items the player hasn't had yet are left out, upgrade materials aside. Amounts are changed in place and the save's checksum is made again, with a backup first.",
};

int yotei_inspect_json(const rd_file *f, gj_buf *out, char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    gf_list l = {0};
    yt_save *s = malloc(sizeof *s);
    int rc = s ? load(&a, f->data, f->len, s, err, err_sz) : rd_fail(err, err_sz, "out_of_memory");
    if (!rc && build_fields(&a, s, &l) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
    if (!rc && rd_generic_inspect(out, "yotei", "Ghost of Y\xC5\x8Dtei", f->key, &l, NOTES, sizeof NOTES / sizeof NOTES[0], NULL) < 0)
        rc = rd_fail(err, err_sz, "out_of_memory");
    free(s);
    rd_arena_free(&a);
    return rc;
}

int yotei_apply_json(const rd_file *f, const char *body, size_t body_len, rd_file *out_file, gj_buf *json, char *err,
                     size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    memset(out_file, 0, sizeof *out_file);
    gf_list before = {0}, after = {0};
    rd_edits ed = {0};
    yt_save *s = calloc(2, sizeof *s), *s2 = s ? s + 1 : NULL;
    uint8_t *d = NULL;
    gj_buf changed;
    gj_buf_init(&changed);
    int rc = s ? load(&a, f->data, f->len, s, err, err_sz) : rd_fail(err, err_sz, "out_of_memory");
    if (!rc && build_fields(&a, s, &before) < 0) rc = rd_fail(err, err_sz, "out_of_memory");
    if (!rc) rc = rd_generic_edits(&a, body, body_len, &before, &ed, err, err_sz);
    if (!rc && !(d = malloc(f->len))) rc = rd_fail(err, err_sz, "out_of_memory");
    if (!rc) memcpy(d, f->data, f->len);
    for (size_t i = 0; !rc && i < ed.n; i++) {
        const yt_steps *st = action_steps(s, ed.v[i].id);
        if (st) {
            for (size_t k = 0; k < st->n; k++)
                if (action_changes(ed.v[i].id, f->data, st->at[k])) memcpy(d + st->at[k], LEARNED, 2);
            continue;
        }
        const gf_field *fd = gf_find(&before, ed.v[i].id);
        const yt_item *it = item_named(s, ed.v[i].id + strlen("yotei.item."));
        long long v;
        if (!fd || !it) { rc = rd_fail(err, err_sz, "unknown_field: %s", ed.v[i].id); break; }
        if (rd_parse_int(ed.v[i].text, &v) < 0 || v < fd->min || v > fd->max) {
            rc = rd_fail(err, err_sz, "out_of_range: %s must be %lld to %lld", fd->label, fd->min, fd->max);
            break;
        }
        rd_put32(d + it->amount, (uint32_t)v);
        if (v) d[it->amount - 1] = 1;       /* the player has it */
        if (is_ammo(it->name)) rd_put32(d + it->amount + 4, (uint32_t)v);
    }
    if (!rc && !memcmp(d, f->data, f->len)) rc = rd_fail(err, err_sz, "no_change: nothing to write");
    if (!rc) {
        rd_put32(d + 12, checksum(d, s->used));
        /* read again: the values asked for show, and nothing else is different */
        char why[160] = "";
        if (load(&a, d, f->len, s2, why, sizeof why) < 0 || build_fields(&a, s2, &after) < 0) rc = rd_fail(err, err_sz, "verify_failed: %s", why);
        if (!rc) rc = rd_generic_verify(&before, &after, &ed, &changed, err, err_sz);
        for (size_t i = 0; !rc && i < f->len; i++) {
            if (d[i] == f->data[i] || (i >= 12 && i < 16)) continue;
            int asked = 0;
            for (size_t k = 0; k < ed.n && !asked; k++) {
                const yt_steps *st = action_steps(s, ed.v[k].id);
                if (st) {
                    for (size_t q = 0; q < st->n && !asked; q++)
                        asked = i >= st->at[q] && i < st->at[q] + 2 && action_changes(ed.v[k].id, f->data, st->at[q]);
                    continue;
                }
                const yt_item *it = item_named(s, ed.v[k].id + strlen("yotei.item."));
                asked = i >= it->amount - !it->owned && i < it->amount + (is_ammo(it->name) ? 8 : 4);
            }
            if (!asked) rc = rd_fail(err, err_sz, "verify_failed: a byte outside the changed values is different");
        }
    }
    if (!rc) {
        gj_buf_puts(json, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
        if (changed.len) gj_buf_put(json, changed.data, changed.len);
        if (gj_buf_puts(json, "]}") < 0 || !(out_file->key = strdup(f->key))) rc = rd_fail(err, err_sz, "out_of_memory");
        else { out_file->data = d; out_file->len = f->len; d = NULL; }
    }
    gj_buf_free(&changed);
    free(d);
    free(s);
    rd_arena_free(&a);
    return rc;
}
