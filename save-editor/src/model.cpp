// Save Editor data model implementation.

#include "model.hpp"
#include "util.hpp"

namespace se
{
namespace
{
#include "../cheats_data.inc"
static_assert(kCheatCount == kGtaCheatCount, "cheat table size");

const StatPreset kStatPresets[kStatPresetCount] = {
    {"Health Overpowers", "Raise Lucia's and Jason's health overpowers to 999.", "overpowers_health", "health", 999},
    {"Stamina Overpowers", "Raise Lucia's and Jason's stamina overpowers to 999.", "overpowers_stamina", "stamina", 999},
    {"Health Buffs", "Raise Lucia's and Jason's health buffs to 9,999.", "buffs_health", "health", 9999},
    {"Stamina Buffs", "Raise Lucia's and Jason's stamina buffs to 9,999.", "buffs_stamina", "stamina", 9999},
};

bool starts_with(const char *text, const char *prefix)
{
    while (*prefix)
    {
        if (*text++ != *prefix++)
        {
            return false;
        }
    }
    return true;
}

bool ends_with(const char *text, const char *suffix)
{
    const unsigned a = text_length(text), b = text_length(suffix);
    return a >= b && same_text(text + a - b, suffix);
}

bool contains(const char *text, const char *needle)
{
    return find_text(text, text + text_length(text), needle) != nullptr;
}

int parse_trailing_number(const char *text)
{
    const unsigned n = text_length(text);
    unsigned i = n;
    while (i > 0 && text[i - 1] >= '0' && text[i - 1] <= '9')
    {
        --i;
    }
    int value = 0;
    for (unsigned k = i; k < n; ++k)
    {
        value = value * 10 + (text[k] - '0');
    }
    return i < n ? value : -1;
}

// "MetaGameProfile" -> "Meta Game Profile", "Mission_Presets" -> "Mission Presets".
void humanize(const char *in, char *out, int capacity)
{
    int o = 0;
    char prev = 0;
    for (const char *p = in; *p && o < capacity - 2; ++p)
    {
        char c = *p;
        if (c == '_' || c == '-')
        {
            c = ' ';
        }
        const bool upper = c >= 'A' && c <= 'Z';
        const bool lower_prev = prev >= 'a' && prev <= 'z';
        const bool digit = c >= '0' && c <= '9';
        const bool alpha_prev = (prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z');
        if (o > 0 && out[o - 1] != ' ' && ((upper && lower_prev) || (digit && alpha_prev)))
        {
            out[o++] = ' ';
        }
        if (c == ' ' && o > 0 && out[o - 1] == ' ')
        {
            prev = c;
            continue;
        }
        out[o++] = c;
        prev = c;
    }
    while (o > 0 && out[o - 1] == ' ')
    {
        --o;
    }
    out[o] = '\0';
}

void set_label(SaveLabel &l, const char *text, int order)
{
    l.visible = true;
    l.order = order;
    copy_text(l.label, sizeof l.label, text);
}

void numbered(SaveLabel &l, const char *prefix, int number, int order)
{
    char buffer[64];
    char *at = append_text(buffer, buffer + sizeof buffer, prefix);
    append_uint(at, buffer + sizeof buffer, static_cast<unsigned long long>(number));
    set_label(l, buffer, order);
}

float parse_float(const char *text)
{
    float sign = 1.0f, value = 0.0f, scale = 0.1f;
    const char *p = text;
    if (*p == '-')
    {
        sign = -1.0f;
        ++p;
    }
    while (*p >= '0' && *p <= '9')
    {
        value = value * 10.0f + static_cast<float>(*p - '0');
        ++p;
    }
    if (*p == '.')
    {
        ++p;
        while (*p >= '0' && *p <= '9')
        {
            value += scale * static_cast<float>(*p - '0');
            scale *= 0.1f;
            ++p;
        }
    }
    return sign * value;
}

unsigned long long parse_hex(const char *text)
{
    unsigned long long v = 0;
    for (const char *p = text; *p; ++p)
    {
        const char c = *p;
        const int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0)
        {
            break;
        }
        v = (v << 4) | static_cast<unsigned long long>(d);
    }
    return v;
}

const char *skip_space(const char *at, const char *limit)
{
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
    {
        ++at;
    }
    return at;
}
} // namespace

const Cheat &gta_cheat(int index) { return kCheats[index]; }
const StatPreset &gta_stat_preset(int index) { return kStatPresets[index]; }

// ---------------------------------------------------------------------------
// Catalog
// ---------------------------------------------------------------------------

GameKind game_kind(const char *title_id)
{
    if (same_text(title_id, "PPSA01547") || same_text(title_id, "PPSA29660") ||
        same_text(title_id, "PPSA38500"))
    {
        return GameKind::Gta6;
    }
    if (same_text(title_id, "PPSA18605"))
    {
        return GameKind::ReadyOrNot;
    }
    // US, Europe, Japan, Asia
    if (same_text(title_id, "PPSA09663") || same_text(title_id, "PPSA09664") || same_text(title_id, "PPSA09665") ||
        same_text(title_id, "PPSA18727"))
    {
        return GameKind::DragonsDogma2;
    }
    return GameKind::Unknown;
}

bool game_editable(GameKind kind)
{
    (void)kind;
    return true;   // GTA VI, Ready or Not and Dragon's Dogma 2 have editors; every other game gets the value finder
}

SaveLabel save_label(const char *title_id, const char *save_name)
{
    SaveLabel l{};
    const char *name = save_name;
    if (starts_with(name, "sdimg_"))
    {
        name += 6;
    }
    // GTA VI keeps its Autosave in the system-named sce_sdmemory image.
    if (game_kind(title_id) == GameKind::Gta6 && starts_with(name, "sce_sdmemory"))
    {
        set_label(l, "Autosave", 0);
        return l;
    }
    // The console's own automatic backups stay hidden.
    if (starts_with(name, "sce_bu_"))
    {
        return l;
    }
    // A game that keeps its data with the system's save memory has all of it in sce_sdmemory; games with their own
    // editor here keep only settings there.
    if (starts_with(name, "sce_"))
    {
        if (game_kind(title_id) == GameKind::Unknown && starts_with(name, "sce_sdmemory"))
        {
            set_label(l, "Game Data", 40);
        }
        return l;
    }

    switch (game_kind(title_id))
    {
    case GameKind::Gta6:
        if (contains(name, "SARC"))
        {
            const int n = parse_trailing_number(name);
            numbered(l, "Story Save ", n >= 0 ? n + 1 : 1, 10 + (n >= 0 ? n : 0));
        }
        return l; // profile/settings files are not useful to edit
    case GameKind::ReadyOrNot:
        if (contains(name, "CommanderSlot") && !ends_with(name, "LevelStats"))
        {
            const int n = parse_trailing_number(name);
            numbered(l, "Commander Mode \xE2\x80\x93 Slot ", n >= 0 ? n : 1, 10 + (n >= 0 ? n : 0));
        }
        else if (same_text(name, "MetaGameProfile"))
        {
            set_label(l, "Player Profile", 1);
        }
        else if (same_text(name, "LevelStats"))
        {
            set_label(l, "Mission Stats", 2);
        }
        else if (same_text(name, "MissionPresets"))
        {
            set_label(l, "Mission Presets", 3);
        }
        return l;
    case GameKind::DragonsDogma2:
        if (ends_with(name, "--1"))
        {
            return l; // system data
        }
        if (ends_with(name, "Slot"))
        {
            // SAVESERVICE-LINE-0-4Slot -> Save Slot 4
            char digits[8] = {0};
            int d = 0;
            const unsigned n = text_length(name);
            unsigned i = n - 4;
            while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9')
            {
                --i;
            }
            for (unsigned k = i; k < n - 4 && d < 7; ++k)
            {
                digits[d++] = name[k];
            }
            int number = 0;
            for (int k = 0; k < d; ++k)
            {
                number = number * 10 + (digits[k] - '0');
            }
            numbered(l, "Save Slot ", number, 10 + number);
        }
        else
        {
            set_label(l, "Main Save", 1);
        }
        return l;
    default:
        break;
    }
    char human[64];
    humanize(name, human, sizeof human);
    set_label(l, human[0] ? human : name, 50);
    return l;
}

int build_games(const SaveList &list, Game *games, int capacity)
{
    int count = 0;
    for (int i = 0; i < list.count; ++i)
    {
        const SaveEntry &save = list.items[i];
        if (save.backup)
        {
            continue;
        }
        const SaveLabel label = save_label(save.title_id, save.save_name);
        if (!label.visible)
        {
            continue;
        }
        int g = -1;
        for (int k = 0; k < count; ++k)
        {
            if (same_text(games[k].title_id, save.title_id))
            {
                g = k;
                break;
            }
        }
        if (g < 0)
        {
            if (count >= capacity)
            {
                continue;
            }
            g = count++;
            Game &game = games[g];
            copy_text(game.title_id, sizeof game.title_id, save.title_id);
            copy_text(game.title_name, sizeof game.title_name, save.title_name[0] ? save.title_name : save.title_id);
            game.kind = game_kind(save.title_id);
            game.count = 0;
        }
        Game &game = games[g];
        if (game.count >= kMaxGameSaves)
        {
            continue;
        }
        // Insert sorted by label order, then by label text.
        int at = game.count;
        while (at > 0)
        {
            const SaveLabel prev = save_label(list.items[game.saves[at - 1]].title_id,
                                              list.items[game.saves[at - 1]].save_name);
            if (prev.order <= label.order)
            {
                break;
            }
            game.saves[at] = game.saves[at - 1];
            copy_text(game.labels[at], sizeof game.labels[at], game.labels[at - 1]);
            --at;
        }
        game.saves[at] = i;
        copy_text(game.labels[at], sizeof game.labels[at], label.label);
        ++game.count;
    }
    // Editable games first, then alphabetical.
    for (int a = 1; a < count; ++a)
    {
        for (int b = a; b > 0; --b)
        {
            const bool ea = game_editable(games[b].kind), eb = game_editable(games[b - 1].kind);
            if (ea && !eb)
            {
                Game tmp = games[b];
                games[b] = games[b - 1];
                games[b - 1] = tmp;
            }
        }
    }
    return count;
}

// ---------------------------------------------------------------------------
// GTA VI
// ---------------------------------------------------------------------------

bool money_editable(const GtaMoney &item)
{
    return item.max > 0 && item.kind[0] && !same_text(item.kind, "other");
}

void money_label(const GtaState &state, int index, char *out, int capacity)
{
    const GtaMoney &item = state.money[index];
    if (same_text(item.kind, "cash"))
    {
        int ordinal = 0, total = 0;
        for (int i = 0; i < state.money_count; ++i)
        {
            if (money_editable(state.money[i]) && same_text(state.money[i].kind, "cash"))
            {
                ++total;
                if (i <= index)
                {
                    ++ordinal;
                }
            }
        }
        if (total <= 1)
        {
            copy_text(out, capacity, "Cash");
            return;
        }
        char buffer[32];
        char *at = append_text(buffer, buffer + sizeof buffer, "Cash ");
        append_uint(at, buffer + sizeof buffer, static_cast<unsigned long long>(ordinal));
        copy_text(out, capacity, buffer);
        return;
    }
    if (same_text(item.kind, "bank"))
    {
        copy_text(out, capacity, "Bank Account");
    }
    else if (same_text(item.kind, "savings"))
    {
        copy_text(out, capacity, "Savings");
    }
    else if (same_text(item.kind, "stash"))
    {
        copy_text(out, capacity, "Stash");
    }
    else
    {
        copy_text(out, capacity, "Money");
    }
}

void format_money(char *out, int capacity, unsigned long long value)
{
    char *at = append_text(out, out + capacity, "$");
    append_comma_uint(at, out + capacity, value);
}

// ---- Completion: the parts offered, the completion key and choice each writes, how the inspect shows progress
namespace
{
struct CmpPart
{
    CmpPartInfo info;
    const char *key, *choice; // completion.<key> = choice (Save Garage's own request)
    const char *section;      // the inspect part read for progress
    const char *done, *total; // count these needles in it (total null: read "of"/"candidates" ints instead)
};
const CmpPart kCmpPart[kCmpParts] = {
    {{"Animal Compendium", "Every animal the compendium lists, marked discovered.", false},
     "compendium", "{\"groups\":[\"animals\"]}", "\"compendium\":", "animals", nullptr},
    {{"Weapon Compendium", "Every weapon seen in real saves, marked discovered.", false},
     "compendium", "{\"groups\":[\"weapons\"]}", "\"compendium\":", "weapons", nullptr},
    {{"Vehicle Compendium", "Every vehicle the compendium lists. Experimental: never-seen entries included.", true},
     "compendium", "{\"groups\":[\"vehicles\"],\"unverified_ok\":true}", "\"compendium\":", "vehicles", nullptr},
    {{"Map Discovery", "Every place on the map marked found.", false},
     "discovery", "{\"categories\":\"all\"}", "\"discovery\":", "\"state\":\"complete\"", "\"locations\":"},
    {{"Challenges", "Every menu challenge marked complete.", false},
     "challenges", "{\"categories\":\"all\"}", "\"challenges\":", "\"done\":true", "\"done\":"},
    {{"Profile Awards", "Every profile award the Trophies page lists.", false},
     "awards", "{\"awards\":\"all\"}", nullptr, nullptr, nullptr},
    {{"Gyms", "Every gym owned and used.", false}, "gyms", "{\"gyms\":\"all\"}", "\"gyms\":", "\"usedGym\":true", "\"usedGym\":"},
    {{"Meditation Spots", "Every meditation spot done, by Lucia.", false},
     "activities", "{\"spots\":\"all\",\"character\":\"lucia\"}", "\"activities\":", "\"done\":true", "\"done\":"},
    {{"Robberies", "Bank jobs, payday loans, smash and grabs, stick-ups and vaults to their totals.", false},
     "robberies", "{\"lines\":\"all\"}", "\"robberies\":", "\"done\":true", "\"done\":"},
    {{"Fencing", "Each fencing line made up to its total with one sale, by Lucia.", false},
     "fencing", "{\"lines\":\"all\",\"character\":\"lucia\"}", "\"fencing\":", "\"done\":true", "\"done\":"},
    {{"Basketball Hoops", "Every hoop found and scored, county counters and map included.", false},
     "hoops", "{\"hoops\":\"all\"}", "\"hoops\":", "\"scored\":true", "\"scored\":"},
    {{"Vehicle Pages", "Every vehicle page of the compendium filled.", false},
     "vehicles", "{\"count\":\"all\"}", "\"vehicles\":{\"pages\"", "\"missing\":0,", "\"category\":"},
    {{"Optional Tasks", "The optional tasks line read as complete. Experimental: the tasks themselves stay open.", true},
     "tasks", "{\"counter_only\":true}", "\"tasks\":", nullptr, nullptr},
    {{"Mod Shop Intros Seen", "Every mod shop's first-visit tutorial recorded as seen, so it doesn't come up again.", true},
     "shopIntros", "{\"experimental\":true,\"mark\":\"all\"}", nullptr, nullptr, nullptr},
    {{"Bring Back Street Encounters", "The Dumpster Lawyer and the VR guy at Key Lento can come up again (their cooldowns reset).", true},
     "encounters", "{\"experimental\":true,\"families\":[\"3a4319f1\",\"8cb946ac\"]}", nullptr, nullptr, nullptr},
    {{"Style Magazines and Posters", "Every style and tattoo magazine and both playlist posters marked as scanned. Their looks and tattoos are unlocked in the shops for sale.", true},
     "styleScans", "{\"experimental\":true,\"sets\":[\"hairjason\",\"beards\",\"hairlucia\",\"makeup\",\"tattoo001\",\"tattoo002\",\"tattoo003\",\"tattoo004\",\"tattoo005\",\"tattoo006\",\"tattoo007\",\"tattoo008\",\"tattoo009\",\"tattoo010\",\"tattoo011\",\"tattoo012\",\"tattoo013\",\"tattoo014\",\"tattoo015\",\"tattoo016\",\"tattoo017\",\"playlist_sniper\",\"playlist_vault\"]}", nullptr, nullptr, nullptr},
    {{"Count Race Gold Medals Again", "The race challenge gold medal counter set back to the golds the challenges really hold, after it was set to 10 of 10 by hand.", true},
     "raceTrials", "{\"experimental\":true,\"recount\":true}", nullptr, nullptr, nullptr},
    {{"Win Every Track Race", "Every race of the tracks this save has raced at marked as won, with the counters and the map's results.", true},
     "trackRaces", nullptr, nullptr, nullptr, nullptr},
    {{"Restock Robbed Places", "Stores and places robbed in the last 14 days of game time fill up again. What was counted as robbed stays counted.", true},
     "restock", "{\"experimental\":true,\"all\":true}", nullptr, nullptr, nullptr},
    {{"Shooting Range Rewards", "The guns, finishes, wraps and tattoos won at the ranges. Courses below gold go to gold first.", true},
     "rangeRewards", "{\"experimental\":true,\"give\":\"all\"}", nullptr, nullptr, nullptr},
    {{"Rig Every Cell Tower", "Hidden Charges: all three cell towers recorded as rigged for The Cartel Heist's finale.", true},
     "heistPrep", "{\"towers\":3}", nullptr, nullptr, nullptr},
    {{"Add Monty's Intel", "The Missing Link: Monty's intel recorded, as when he gives it up (a Story fix).", true},
     "heistPrep", "{\"intel\":true}", nullptr, nullptr, nullptr},
    {{"Collectibles", "Magazines, cards, watches and the rest marked collected. Card and watch items themselves aren't given.", false},
     "collectibles", "{\"categories\":\"all\",\"card_items\":\"skip\",\"watch_items\":\"skip\"}", nullptr, nullptr, nullptr},
    {{"More Activities", "Races, shooting ranges, drones, pool, mini golf and more brought to their totals. Experimental: some lines aren't tested.", true},
     "activities2", "{\"lines\":\"all\",\"unverified_ok\":true}", nullptr, nullptr, nullptr},
    {{"Gang Hideouts Counter", "The gang hideouts line read as complete. Experimental: the hideouts themselves stay as they are.", true},
     "gangs", "{\"counter_only\":true}", nullptr, nullptr, nullptr},
};

int count_text(const char *at, const char *end, const char *needle)
{
    int n = 0;
    for (const char *p = find_text(at, end, needle); p; p = find_text(p + 1, end, needle)) ++n;
    return n;
}
} // namespace

const CmpPartInfo &cmp_part_info(int i) { return kCmpPart[i].info; }

// ---- the garage's mod catalogue (inspect garage.mods, garage.paintFinishes) ----
GarModCat g_cats[2];
int g_cat_live_index = -1;

void gar_cat_live(int index) { g_cat_live_index = index; }
const GarModCat *gar_cat(const GtaState &state) { return state.gar_ok && state.gar_cat >= 0 && state.gar_cat < 2 ? &g_cats[state.gar_cat] : nullptr; }

const char *gar_part_name(const GarModCat &c, unsigned word, bool group)
{
    for (int i = 0; i < c.name_count; ++i)
    {
        if (c.name_word[i] != word) continue;
        const int at = group ? c.group_at[i] : c.name_at[i];
        return at >= 0 ? c.pool + at : nullptr;
    }
    return nullptr;
}

namespace
{
unsigned long long parse_hex_n(const char *text, int n)
{
    unsigned long long v = 0;
    for (int i = 0; i < n; ++i)
    {
        const char c = text[i];
        const int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) break;
        v = (v << 4) | static_cast<unsigned long long>(d);
    }
    return v;
}

// a JSON string at p (its opening quote) into out, the escapes the engine writes undone; returns past the closing quote
const char *cat_string(const char *p, const char *end, char *out, int cap)
{
    int n = 0;
    if (p >= end || *p != '"') { if (cap) out[0] = '\0'; return nullptr; }
    for (++p; p < end && *p != '"'; ++p)
    {
        char c = *p;
        if (c == '\\' && p + 1 < end)
        {
            ++p;
            c = *p == 'n' ? ' ' : *p == 't' ? ' ' : *p;
            if (*p == 'u' && p + 4 < end)
            {
                const unsigned u = static_cast<unsigned>(parse_hex_n(p + 1, 4));
                p += 4;
                if (u < 0x80) c = static_cast<char>(u);
                else if (u < 0x800)
                {
                    if (n + 2 < cap) { out[n++] = static_cast<char>(0xC0 | (u >> 6)); out[n++] = static_cast<char>(0x80 | (u & 0x3F)); }
                    continue;
                }
                else
                {
                    if (n + 3 < cap)
                    {
                        out[n++] = static_cast<char>(0xE0 | (u >> 12));
                        out[n++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F));
                        out[n++] = static_cast<char>(0x80 | (u & 0x3F));
                    }
                    continue;
                }
            }
        }
        if (n + 1 < cap) out[n++] = c;
    }
    if (cap) out[n] = '\0';
    return p < end ? p + 1 : nullptr;
}

// the "xxxxxxxx" words of the array at p (its '['), appended to word[]; returns the count (-1 when the pool is full)
int cat_words(GarModCat &c, const char *p, const char *end)
{
    int n = 0;
    for (++p; p < end && *p != ']'; ++p)
    {
        if (*p != '"') continue;
        if (c.word_count >= kCatWords) return -1;
        c.word[c.word_count++] = static_cast<unsigned>(parse_hex(p + 1));
        ++n;
        p += 9;
    }
    return n;
}

int cat_pool(GarModCat &c, const char *p, const char *end)
{
    if (c.pool_used >= static_cast<int>(sizeof c.pool) - 64) return -1;
    const int at = c.pool_used;
    char tmp[256];
    if (!cat_string(p, end, tmp, sizeof tmp)) return -1;
    const int len = static_cast<int>(text_length(tmp));
    for (int i = 0; i <= len; ++i) c.pool[at + i] = tmp[i];
    c.pool_used += len + 1;
    return at;
}

void parse_mod_catalogue(const char *gar, const char *gend, GarModCat &c)
{
    c.slot_count = c.model_count = c.ms_count = c.word_count = c.name_count = c.pool_used = c.fin_count = 0;
    const char *mc = find_text(gar, gend, "\"mods\":{\"experimental\"");
    if (!mc) return;
    const char *mo = find_text(mc, gend, "],\"models\":{");
    const char *na = mo ? find_text(mo, gend, "},\"names\":{") : nullptr;
    const char *gr = na ? find_text(na, gend, "},\"groups\":{") : nullptr;
    const char *pf = gr ? find_text(gr, gend, "\"paintFinishes\":{") : nullptr;
    if (!pf) return;
    for (const char *p = find_text(mc, mo, "{\"slot\":\""); p && c.slot_count < kCatSlots; p = find_text(p + 1, mo, "{\"slot\":\""))
    {
        cat_string(p + 8, mo, c.slot_name[c.slot_count], sizeof c.slot_name[0]);
        const char *close = find_text(p, mo + 1, "}");
        if (!close) break;
        read_string(p, close, "\"label\":", c.slot_label[c.slot_count], sizeof c.slot_label[0]);
        c.slot_new[c.slot_count] = find_text(p, close, "\"new\":true") != nullptr;
        ++c.slot_count;
    }
    // models: {"<model>":[{"slot","hash","label","stock":[..],"options":[..],"nullable","new","model3d"},..],..}
    for (const char *p = mo + 12; p && p < na && c.model_count < kCatModels;)
    {
        p = find_text(p, na, "\"");
        if (!p || p + 11 > na || p[9] != '"' || p[10] != ':') break;
        const char *list_end = find_text(p, na + 1, "}]");
        if (!list_end) break;
        const int m = c.model_count;
        c.model[m] = static_cast<unsigned>(parse_hex(p + 1));
        c.model_first[m] = c.ms_count;
        c.model_slots[m] = 0;
        for (const char *o = find_text(p, list_end + 1, "{\"slot\":\""); o && o < list_end && c.ms_count < kCatModelSlots;
             o = find_text(o + 1, list_end + 1, "{\"slot\":\""))
        {
            const char *close = find_text(o, list_end + 2, "\"model3d\":");
            close = close ? find_text(close, list_end + 2, "}") : nullptr;
            if (!close) break;
            char name[32];
            cat_string(o + 8, close, name, sizeof name);
            int si = -1;
            for (int k = 0; k < c.slot_count && si < 0; ++k) if (same_text(c.slot_name[k], name)) si = k;
            const char *st = find_text(o, close, "\"stock\":[");
            const char *op = find_text(o, close, "\"options\":[");
            if (si < 0 || !st || !op || c.model_slots[m] >= kCarSlots) { o = close; continue; }
            GarModCat::ModelSlot &ms = c.ms[c.ms_count];
            ms.slot = static_cast<short>(si);
            ms.nullable = find_text(o, close, "\"nullable\":true") != nullptr;
            ms.stock_first = c.word_count;
            ms.stock_count = cat_words(c, st + 8, close);
            ms.first = c.word_count;
            ms.count = cat_words(c, op + 10, close);
            if (ms.stock_count < 0 || ms.count < 0) return;
            ++c.ms_count;
            ++c.model_slots[m];
            o = close;
        }
        ++c.model_count;
        p = list_end + 2;
    }
    // names and groups: {"<word>":"text",..}
    for (const char *p = find_text(na + 11, gr, "\""); p && p < gr && c.name_count < kCatNames; p = find_text(p, gr, "\""))
    {
        if (p + 11 > gr || p[9] != '"' || p[10] != ':') break;
        c.name_word[c.name_count] = static_cast<unsigned>(parse_hex(p + 1));
        c.group_at[c.name_count] = -1;
        c.name_at[c.name_count] = cat_pool(c, p + 11, gr);
        if (c.name_at[c.name_count] < 0) break;
        ++c.name_count;
        p = find_text(p + 12, gr, "\",\"");
        if (!p) break;
        ++p;
    }
    for (const char *p = find_text(gr + 12, pf, "\""); p && p < pf; p = find_text(p, pf, "\""))
    {
        if (p + 11 > pf || p[9] != '"' || p[10] != ':') break;
        const unsigned w = static_cast<unsigned>(parse_hex(p + 1));
        for (int i = 0; i < c.name_count; ++i)
            if (c.name_word[i] == w) { c.group_at[i] = cat_pool(c, p + 11, pf); break; }
        p = find_text(p + 12, pf, "\",\"");
        if (!p) break;
        ++p;
    }
    const char *pe = find_text(pf, gend, "]}]}");      // the last finish's parts, then the items list
    for (const char *p = find_text(pf, pe, "{\"item\":\""); p && pe && c.fin_count < 64; p = find_text(p + 1, pe, "{\"item\":\""))
    {
        GarModCat::Finish &f = c.fin[c.fin_count];
        f.item = static_cast<unsigned>(parse_hex(p + 9));
        f.name[0] = '\0';
        const char *nm = find_text(p, p + 40, "\"name\":\"");
        if (nm) cat_string(nm + 7, pe, f.name, sizeof f.name);
        const char *close = find_text(p, pe, "\"parts\":");
        f.shift = close && find_text(p, close, "\"shift\":true") != nullptr;
        f.flakes = close && find_text(p, close, "\"flakes\":true") != nullptr;
        const char *film = close ? find_text(p, close, "\"film\":") : nullptr;
        f.film = film ? parse_float(film + 7) : 0.0f;
        ++c.fin_count;
    }
}
} // namespace

bool gta_parse_inspect(const char *body, int length, GtaState &g)
{
    GtaState empty{};
    // Keep stat presence (filled separately) across re-parses.
    for (int p = 0; p < kStatPresetCount; ++p)
    {
        empty.stat_present[p][0] = g.stat_present[p][0];
        empty.stat_present[p][1] = g.stat_present[p][1];
    }
    g = empty;
    g.leave_default = -1;
    const char *limit = body + length;
    if (read_string(body, limit, "\"error\":", g.error, sizeof g.error))
    {
        return false;
    }
    if (!read_string(body, limit, "\"selected\":", g.file, sizeof g.file))
    {
        g.file[0] = '\0';
    }

    // money: {"items":[{"inv":0,"idx":N,"kind":"cash","value":N,"max":N},...]}
    const char *money_at = find_text(body, limit, "\"money\":");
    if (money_at)
    {
        const char *at = find_array(money_at, limit, "\"items\"");
        while (at && at < limit && g.money_count < kMaxMoney)
        {
            at = skip_space(at, limit);
            if (at >= limit || *at != '{')
            {
                break;
            }
            // the item's own closing brace: a bank item holds a "tiers" list of objects, so skip nested ones
            const char *close = nullptr;
            int depth = 0;
            for (const char *c = at; c < limit; ++c)
            {
                if (*c == '{')
                {
                    ++depth;
                }
                else if (*c == '}' && --depth == 0)
                {
                    close = c;
                    break;
                }
            }
            if (!close)
            {
                break;
            }
            GtaMoney item{};
            unsigned long long inv = 0, idx = 0, value = 0, max = 0;
            read_uint(at, close + 1, "\"inv\":", &inv);
            read_uint(at, close + 1, "\"idx\":", &idx);
            read_uint(at, close + 1, "\"value\":", &value);
            read_uint(at, close + 1, "\"max\":", &max);
            read_uint(at, close + 1, "\"maxStacks\":", &item.max_stacks);
            read_uint(at, close + 1, "\"spendable\":", &item.spendable);
            read_uint(at, close + 1, "\"stuck\":", &item.stuck);
            read_uint(at, close + 1, "\"chunkSize\":", &item.chunk);
            read_uint(at, close + 1, "\"extraLimit\":", &item.extra_limit);
            read_string(at, close + 1, "\"tier\":", item.tier, sizeof item.tier);
            if (read_string(at, close + 1, "\"kind\":", item.kind, sizeof item.kind))
            {
                item.inv = static_cast<unsigned int>(inv);
                item.idx = idx;
                item.value = value;
                item.max = max;
                g.money[g.money_count++] = item;
            }
            at = close + 1;
        }
    }

    // cheats: {"list":[{"unlock":"7f287fc1","unlocked":true},...]} or [{"id":N,...}]
    const char *at = find_array(body, limit, "\"cheats\"");
    if (!at)
    {
        const char *obj = find_text(body, limit, "\"cheats\":");
        if (obj)
        {
            at = find_array(obj, limit, "\"list\"");
        }
    }
    while (at && at < limit)
    {
        at = skip_space(at, limit);
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *close = find_text(at + 1, limit, "}");
        if (!close)
        {
            break;
        }
        unsigned long long id = 0;
        bool have = read_uint(at, close + 1, "\"id\":", &id);
        if (!have)
        {
            unsigned int hex = 0;
            if (read_hex_ident(at, close + 1, "\"unlock\":", &hex))
            {
                id = hex;
                have = true;
            }
        }
        if (have)
        {
            for (int i = 0; i < kGtaCheatCount; ++i)
            {
                if (kCheats[i].unlock_id == static_cast<unsigned int>(id))
                {
                    g.cheat_unlocked[i] = read_bool(at, close + 1, "\"unlocked\":");
                    char buttons[96] = {0};
                    if (read_string(at, close + 1, "\"buttons\":", buttons, sizeof buttons))
                    {
                        // "UP RIGHT DOWN LEFT" -> "URDL"
                        int k = 0;
                        bool word = false;
                        for (const char *c = buttons; *c && k < 15; ++c)
                        {
                            if (*c == ' ')
                            {
                                word = false;
                            }
                            else if (!word)
                            {
                                word = true;
                                g.cheat_buttons[i][k++] = *c;
                            }
                        }
                        g.cheat_buttons[i][k] = '\0';
                    }
                    break;
                }
            }
        }
        at = close + 1;
    }

    // world: {"clock":{hour,minute,second,day,month,year},"health":N,"healthMax":N,...}
    const char *world = find_text(body, limit, "\"world\":");
    if (world)
    {
        world += text_length("\"world\":");
        world = skip_space(world, limit);
        const char *wl = limit - world > 900 ? world + 900 : limit;
        const char *clock = find_text(world, wl, "\"clock\":");
        int second = 0;
        char health[24] = {0}, health_max[24] = {0}, armour[24] = {0}, armour_max[24] = {0};
        if (world < limit && *world == '{' && clock &&
            read_int_value(clock, wl, "\"hour\":", &g.hour) &&
            read_int_value(clock, wl, "\"minute\":", &g.minute) &&
            read_int_value(clock, wl, "\"second\":", &second) &&
            read_int_value(clock, wl, "\"day\":", &g.day) &&
            read_int_value(clock, wl, "\"month\":", &g.month) &&
            read_int_value(clock, wl, "\"year\":", &g.year) &&
            read_number_text(world, wl, "\"health\":", health, sizeof health) &&
            read_number_text(world, wl, "\"healthMax\":", health_max, sizeof health_max) &&
            read_number_text(world, wl, "\"armour\":", armour, sizeof armour) &&
            read_number_text(world, wl, "\"armourMax\":", armour_max, sizeof armour_max))
        {
            g.world_ok = true;
            g.second = second;
            g.health = parse_float(health);
            g.health_max = parse_float(health_max);
            g.armour = parse_float(armour);
            g.armour_max = parse_float(armour_max);
        }
    }
    // ammo: [{"inv":0,"idx":N,"type":"pistol","value":N,"full":N,"max":N},...]
    const char *ammo = find_array(body, limit, "\"ammo\"");
    while (ammo && ammo < limit && g.ammo_count < 48)
    {
        ammo = skip_space(ammo, limit);
        if (ammo >= limit || *ammo != '{')
        {
            break;
        }
        const char *close = find_text(ammo + 1, limit, "}");
        if (!close)
        {
            break;
        }
        GtaState::AmmoRow &a = g.ammo[g.ammo_count];
        a = GtaState::AmmoRow{};
        int inv = 0, idx = 0;
        unsigned long long value = 0, full = 0, max = 0;
        if (read_int_value(ammo, close + 1, "\"inv\":", &inv) && read_int_value(ammo, close + 1, "\"idx\":", &idx) &&
            read_uint(ammo, close + 1, "\"value\":", &value) && read_uint(ammo, close + 1, "\"max\":", &max))
        {
            read_uint(ammo, close + 1, "\"full\":", &full);
            read_string(ammo, close + 1, "\"type\":", a.type, sizeof a.type);
            a.inv = inv;
            a.idx = idx;
            a.value = static_cast<long long>(value);
            a.full = static_cast<long long>(full);
            a.max = static_cast<long long>(max);
            ++g.ammo_count;
        }
        ammo = close + 1;
    }
    // missingAmmo: {"characters":[{"key":"lucia","problem":null|"..","items":N,"itemsFree":N,"missing":[{..}]},..]}
    const char *miss = find_text(body, limit, "\"missingAmmo\":");
    if (miss)
    {
        const char *chars = find_array(miss, limit, "\"characters\"");
        const char *at = chars;
        for (int who = 0; at && who < 2; ++who)
        {
            const char *key = find_text(at, limit, "\"key\":");
            if (!key)
            {
                break;
            }
            const char *list = find_array(key, limit, "\"missing\"");
            if (!list)
            {
                break;
            }
            char problem[32] = {0};
            const char *prob = find_text(key, list, "\"problem\":\"");
            if (prob)
            {
                read_string(prob, list, "\"problem\":", problem, sizeof problem);
            }
            copy_text(g.missing_problem[who], sizeof g.missing_problem[who], problem);
            int free_slots = 0;
            g.items_free[who] = read_int_value(key, list, "\"itemsFree\":", &free_slots) ? free_slots : 0;
            g.missing_ok = true;
            at = list;
            while (at < limit && g.missing_count < 40)
            {
                at = skip_space(at, limit);
                if (at < limit && *at == ',')
                {
                    at = skip_space(at + 1, limit);
                }
                if (at >= limit || *at != '{')
                {
                    break;
                }
                const char *close = find_text(at + 1, limit, "}");
                if (!close)
                {
                    break;
                }
                GtaState::MissingAmmo &m = g.missing[g.missing_count];
                m = GtaState::MissingAmmo{};
                m.who = who;
                int full = 0;
                if (read_string(at, close + 1, "\"id\":", m.id, sizeof m.id) &&
                    read_int_value(at, close + 1, "\"full\":", &full))
                {
                    read_string(at, close + 1, "\"type\":", m.type, sizeof m.type);
                    read_string(at, close + 1, "\"label\":", m.label, sizeof m.label);
                    m.full = full;
                    m.special = find_text(at, close + 1, "\"special\":true") != nullptr;
                    m.nonlethal = find_text(at, close + 1, "\"nonLethal\":true") != nullptr;
                    ++g.missing_count;
                }
                at = close + 1;
            }
            at = find_text(at, limit, "]");
        }
    }
    // player / levels / growth (the World edit's character parts)
    {
        const char *pl = find_text(body, limit, "\"player\":{\"feature\":\"player\"");
        const char *lv = find_text(body, limit, "\"levels\":{\"feature\":\"levels\"");
        const char *gr = find_text(body, limit, "\"growth\":{\"max\"");
        g.attrs_ok = pl != nullptr;
        const char *who_keys[2] = {"\"key\":\"lucia\"", "\"key\":\"jason\""};
        const char *level_keys[3] = {"\"muscle\":", "\"cardio\":", "\"focus\":"};
        const char *cap_keys[4] = {"\"healthmax\":", "\"staminamax\":", "\"meleestaminamax\":", "\"specialabilitymax\":"};
        for (int w = 0; w < 2; ++w)
        {
            GtaState::Attr &a = g.attr[w];
            a = GtaState::Attr{};
            for (int k = 0; k < 3; ++k) a.level[k] = a.level_max[k] = -1;
            for (int k = 0; k < 4; ++k) a.cap[k] = a.cap_max[k] = -1;
            if (pl)
            {
                const char *at = find_text(pl, limit, who_keys[w]);
                const char *end = at ? find_text(at, limit, "\"vest\"") : nullptr;
                if (at && end)
                {
                    read_int_value(at, end, "\"meter\":", &a.meter);
                    const char *sk = find_array(at, end, "\"skills\"");
                    a.skills = 1000;
                    while (sk && sk < end && *sk != ']')
                    {
                        int v = 0;
                        const char *q = sk;
                        while (q < end && *q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
                        if (q > sk && v < a.skills) a.skills = v;
                        sk = q < end ? q + 1 : end;
                        if (q < end && *q == ']') break;
                    }
                    if (a.skills == 1000) a.skills = 0;
                    char num[32] = {0};
                    read_number_text(at, end, "\"profile\":", num, sizeof num);
                    a.profile = parse_float(num);
                    read_string(at, end, "\"profileTier\":", a.tier, sizeof a.tier);
                }
            }
            if (lv)
            {
                const char *at = find_text(lv, limit, who_keys[w]);
                const char *end = at ? find_text(at, limit, "\"weight\":") : nullptr;
                for (int k = 0; at && end && k < 3; ++k)
                {
                    const char *e = find_text(at, end, level_keys[k]);
                    if (!e) continue;
                    const char *close = find_text(e, end, "}");
                    read_int_value(e, close ? close : end, "\"value\":", &a.level[k]);
                    read_int_value(e, close ? close : end, "\"max\":", &a.level_max[k]);
                }
            }
            if (gr)
            {
                const char *at = find_text(gr, limit, who_keys[w]);
                const char *end = at ? (w == 0 ? find_text(at, limit, who_keys[1]) : find_text(at, limit, "]}")) : nullptr;
                for (int k = 0; at && end && k < 4; ++k)
                {
                    const char *e = find_text(at, end, cap_keys[k]);
                    if (!e) continue;
                    const char *close = find_text(e, end, "}");
                    read_int_value(e, close ? close : end, "\"value\":", &a.cap[k]);
                    read_int_value(e, close ? close : end, "\"max\":", &a.cap_max[k]);
                }
            }
        }
        g.skill_max = 99;
        if (pl)
        {
            read_int_value(pl, limit, "\"skillMax\":", &g.skill_max);
            const char *rel = find_text(pl, limit, "\"relationship\":{");
            if (rel)
            {
                read_int_value(rel, limit, "\"value\":", &g.relationship);
                read_int_value(rel, limit, "\"cap\":", &g.relationship_cap);
            }
        }
    }
    // guns: {"characters":[{"key","problem","items","itemsFree","guns":[{id,label,kind,type,state,experimental,thrown,new}],
    //         "legendary":[{id,gun,label,gunLabel,state}]}]}
    const char *guns = find_text(body, limit, "\"guns\":{\"characters\"");
    if (guns)
    {
        g.guns_ok = true;
        const char *who_keys[2] = {"\"key\":\"lucia\"", "\"key\":\"jason\""};
        for (int who = 0; who < 2; ++who)
        {
            g.gun_count[who] = g.legend_count[who] = 0;
            g.guns_problem[who][0] = '\0';
            const char *at = find_text(guns, limit, who_keys[who]);
            if (!at)
            {
                continue;
            }
            const char *end = who == 0 ? find_text(at + 1, limit, who_keys[1]) : nullptr;
            if (!end)
            {
                end = find_text(at, limit, "],\"risk\"");
            }
            if (!end)
            {
                end = limit;
            }
            const char *prob = find_text(at, end, "\"problem\":\"");
            if (prob && prob < find_text(at, end, "\"guns\":["))
            {
                read_string(prob, end, "\"problem\":", g.guns_problem[who], sizeof g.guns_problem[who]);
            }
            const char *list = find_array(at, end, "\"guns\"");
            while (list && list < end && g.gun_count[who] < 96)
            {
                list = skip_space(list, end);
                if (list < end && *list == ',')
                {
                    list = skip_space(list + 1, end);
                }
                if (list >= end || *list != '{')
                {
                    break;
                }
                const char *close = find_text(list + 1, end, "}");
                if (!close)
                {
                    break;
                }
                GtaState::GunEntry &e = g.guns[who][g.gun_count[who]];
                e = GtaState::GunEntry{};
                char hex[12] = {0}, state[16] = {0};
                read_string(list, close + 1, "\"id\":", hex, sizeof hex);
                read_string(list, close + 1, "\"label\":", e.label, sizeof e.label);
                read_string(list, close + 1, "\"kind\":", e.kind, sizeof e.kind);
                read_string(list, close + 1, "\"type\":", e.type, sizeof e.type);
                read_string(list, close + 1, "\"state\":", state, sizeof state);
                e.id = static_cast<unsigned>(parse_hex(hex));
                e.state = same_text(state, "owned") ? 1 : same_text(state, "ammo_only") ? 2 : 0;
                e.experimental = find_text(list, close + 1, "\"experimental\":true") != nullptr;
                e.thrown = find_text(list, close + 1, "\"thrown\":true") != nullptr;
                e.is_new = find_text(list, close + 1, "\"new\":true") != nullptr;
                if (e.id)
                {
                    ++g.gun_count[who];
                }
                list = close + 1;
            }
            const char *leg = find_array(at, end, "\"legendary\"");
            while (leg && leg < end && g.legend_count[who] < 64)
            {
                leg = skip_space(leg, end);
                if (leg < end && *leg == ',')
                {
                    leg = skip_space(leg + 1, end);
                }
                if (leg >= end || *leg != '{')
                {
                    break;
                }
                const char *close = find_text(leg + 1, end, "}");
                if (!close)
                {
                    break;
                }
                GtaState::LegendEntry &e = g.legend[who][g.legend_count[who]];
                e = GtaState::LegendEntry{};
                char hex[12] = {0}, ghex[12] = {0}, state[16] = {0};
                read_string(leg, close + 1, "\"id\":", hex, sizeof hex);
                read_string(leg, close + 1, "\"gun\":", ghex, sizeof ghex);
                read_string(leg, close + 1, "\"label\":", e.label, sizeof e.label);
                read_string(leg, close + 1, "\"gunLabel\":", e.gun_label, sizeof e.gun_label);
                read_string(leg, close + 1, "\"state\":", state, sizeof state);
                e.id = static_cast<unsigned>(parse_hex(hex));
                e.gun = static_cast<unsigned>(parse_hex(ghex));
                e.state = same_text(state, "owned") ? 2 : same_text(state, "with_gun") ? 1 : 0;
                if (e.id)
                {
                    ++g.legend_count[who];
                }
                leg = close + 1;
            }
        }
    }
    // looks: {"characters":[{"key":"lucia","records":[..],"problem":null|"..","now":"own"|id|"mixed",...},..]}
    const char *looks = find_text(body, limit, "\"looks\":{\"characters\"");
    g.slider_count = 0;
    if (looks)
    {
        g.looks_ok = true;
        // sliders: [{"id":"<layer>","name":"..","opts":[[amount,"<kit>"],..]},..]
        const char *sl = find_text(looks, limit, "\"sliders\":[{");
        for (const char *p = sl ? find_text(sl, limit, "{\"id\":\"") : nullptr; p && g.slider_count < kSliders;
             p = find_text(p + 1, limit, "{\"id\":\""))
        {
            const char *close = find_text(p, limit, "]]}");
            if (!close) break;
            GtaState::BodySlider &b = g.sliders[g.slider_count];
            b = GtaState::BodySlider{};
            b.id = static_cast<unsigned>(parse_hex(p + 7));
            read_string(p, close, "\"name\":", b.name, sizeof b.name);
            const char *o = find_text(p, close, "\"opts\":[");
            for (const char *q = o ? find_text(o + 8, close + 2, "[") : nullptr; q && b.count < kSliderOpts; q = find_text(q + 1, close + 2, "["))
            {
                const char *k = find_text(q, close + 2, ",\"");
                if (!k) break;
                const float a = parse_float(q + 1);
                b.amount[b.count] = static_cast<signed char>(a < 0 ? a * 10.0f - 0.5f : a * 10.0f + 0.5f);
                b.kit[b.count] = static_cast<unsigned>(parse_hex(k + 2));
                ++b.count;
            }
            if (b.id && b.count) ++g.slider_count;
            p = close;
        }
        const char *who_keys[2] = {"\"key\":\"lucia\"", "\"key\":\"jason\""};
        for (int who = 0; who < 2; ++who)
        {
            GtaState::LookNow &l = g.looks[who];
            l = GtaState::LookNow{};
            const char *at = find_text(looks, limit, who_keys[who]);
            if (!at)
            {
                continue;
            }
            const char *end = find_text(at + 1, limit, "\"key\":\"");
            if (!end)
            {
                end = limit;
            }
            l.known = true;
            const char *prob = find_text(at, end, "\"problem\":\"");
            if (prob)
            {
                read_string(prob, end, "\"problem\":", l.problem, sizeof l.problem);
            }
            read_string(at, end, "\"now\":", l.now, sizeof l.now);
            l.cache_missing = find_text(at, end, "\"cacheMissing\":true") != nullptr;
            // shape: {"<layer>":"<kit>",..} the save holds now, shapeAny
            for (int k = 0; k < kSliders; ++k) g.shape_now[who][k] = -1;
            g.shape_any[who] = find_text(at, end, "\"shapeAny\":true") != nullptr;
            const char *sh = find_text(at, end, "\"shape\":{");
            const char *she = sh ? find_text(sh, end, "}") : nullptr;
            for (const char *q = sh ? find_text(sh + 8, she, "\"") : nullptr; q && she && q + 21 <= she; q = find_text(q + 21, she, "\""))
            {
                const unsigned layer = static_cast<unsigned>(parse_hex(q + 1)), kit = static_cast<unsigned>(parse_hex(q + 12));
                for (int k = 0; k < g.slider_count; ++k)
                {
                    if (g.sliders[k].id != layer) continue;
                    for (int a = 0; a < g.sliders[k].count; ++a)
                        if (g.sliders[k].kit[a] == kit) g.shape_now[who][k] = static_cast<signed char>(a);
                }
            }
            g.own_copy_len[who] = 0;
            const char *own = find_text(at, end, "\"own\":{");
            if (own)
            {
                own += 6;
                int depth = 0;
                const char *q = own;
                for (; q < end; ++q)
                {
                    depth += *q == '{' ? 1 : (*q == '}' ? -1 : 0);
                    if (depth == 0)
                    {
                        break;
                    }
                }
                const int len = static_cast<int>(q + 1 - own);
                if (q < end && len < static_cast<int>(sizeof g.own_copy[who]))
                {
                    for (int i = 0; i < len; ++i)
                    {
                        g.own_copy[who][i] = own[i];
                    }
                    g.own_copy[who][len] = '\0';
                    g.own_copy_len[who] = len;
                }
            }
            const char *tat = find_array(at, end, "\"lookTattoos\"");
            if (tat)
            {
                for (const char *q = tat; q < end && *q != ']'; ++q)
                {
                    l.tattoos += *q == ',' || (q == tat && *q == '"');
                }
            }
        }
    }
    // map: {"regions":N,"missing":N,"visited":N,"namedRegions":[{key,name,revealed,visited}],"leaveDefault":k}
    const char *map = find_text(body, limit, "\"map\":");
    if (map)
    {
        int regions = 0, missing = 0, visited = 0;
        if (read_int_value(map, limit, "\"regions\":", &regions) && read_int_value(map, limit, "\"missing\":", &missing))
        {
            g.map_ok = true;
            g.map_regions = regions;
            g.map_missing = missing;
            g.map_visited = read_int_value(map, limit, "\"visited\":", &visited) ? visited : -1;
            g.map_named_total = 0;
            char def[32] = {0};
            read_string(map, limit, "\"leaveDefault\":", def, sizeof def);
            const char *at = find_array(map, limit, "\"namedRegions\"");
            while (at && at < limit)
            {
                at = skip_space(at, limit);
                if (at >= limit || *at != '{')
                {
                    break;
                }
                const char *close = find_text(at + 1, limit, "}");
                if (!close)
                {
                    break;
                }
                ++g.map_named_total;
                char key[32] = {0}, name[48] = {0}, vis[8] = {0};
                read_string(at, close + 1, "\"key\":", key, sizeof key);
                read_string(at, close + 1, "\"name\":", name, sizeof name);
                const bool revealed = read_bool(at, close + 1, "\"revealed\":");
                const char *v = find_text(at, close + 1, "\"visited\":");
                if (v)
                {
                    v += 10;
                    copy_text(vis, sizeof vis, v[0] == 'f' ? "false" : (v[0] == 't' ? "true" : "null"));
                }
                // fog.py: a region can be left only if it isn't visited and isn't on the map yet
                if (!revealed && same_text(vis, "false") && g.leave_count < 16)
                {
                    copy_text(g.leave_key[g.leave_count], 32, key);
                    copy_text(g.leave_name[g.leave_count], 48, name);
                    if (same_text(key, def))
                    {
                        g.leave_default = g.leave_count;
                    }
                    ++g.leave_count;
                }
                at = close + 1;
            }
        }
    }
    // world extras: "radio":{"problem","rows","lockedMusic","lockedTalk","vault"}, "contacts":{"restore":[..],"add":[..]},
    // "teleport":{"problem","character","position","spots":[..]}, "news":{"problem","articles","unread"}
    {
        g.radio_ok = g.news_ok = g.contacts_ok = g.tp_ok = false;
        g.contact_restore_count = g.contact_add_count = g.tp_spot_count = 0;
        g.radio_vault = 0;
        const char *ra = find_text(body, limit, "\"radio\":{\"problem\":null");
        if (ra)
        {
            const char *re = find_text(ra, limit, "}");
            g.radio_ok = true;
            read_int_value(ra, re, "\"lockedMusic\":", &g.radio_music);
            read_int_value(ra, re, "\"lockedTalk\":", &g.radio_talk);
            g.radio_vault = find_text(ra, re, "\"vault\":\"off\"") ? 1 : find_text(ra, re, "\"vault\":\"on\"") ? 2 : 0;
        }
        const char *nw = find_text(body, limit, "\"news\":{\"problem\":null");
        if (nw)
        {
            const char *ne = find_text(nw, limit, "}");
            g.news_ok = true;
            read_int_value(nw, ne, "\"articles\":", &g.news_articles);
            read_int_value(nw, ne, "\"unread\":", &g.news_unread);
        }
        const char *ct = find_text(body, limit, "\"contacts\":{\"problem\":null");
        if (ct)
        {
            g.contacts_ok = true;
            const char *cend = find_text(ct, limit, "]}");
            for (int kind = 0; kind < 2; ++kind)
            {
                const char *p = find_array(ct, cend ? cend + 2 : limit, kind ? "\"add\"" : "\"restore\"");
                const char *pend = cend ? cend + 2 : limit;
                while (p && p < pend)
                {
                    p = skip_space(p, pend);
                    if (p < pend && *p == ',') p = skip_space(p + 1, pend);
                    if (p >= pend || *p != '{') break;
                    const char *close = find_text(p + 1, pend, "}");
                    if (!close) break;
                    int &cnt = kind ? g.contact_add_count : g.contact_restore_count;
                    if (cnt < (kind ? 64 : 32))
                    {
                        GtaState::Contact &c = kind ? g.contact_add[cnt] : g.contact_restore[cnt];
                        read_string(p, close + 1, "\"id\":", c.id, sizeof c.id);
                        read_string(p, close + 1, "\"name\":", c.name, sizeof c.name);
                        read_string(p, close + 1, "\"phones\":", c.phones, sizeof c.phones);
                        ++cnt;
                    }
                    p = close + 1;
                }
            }
        }
        const char *tp = find_text(body, limit, "\"teleport\":{\"problem\":");
        if (tp)
        {
            const char *tend = find_text(tp, limit, "]}");
            if (!tend) tend = limit;
            g.tp_problem[0] = g.tp_character[0] = '\0';
            if (!find_text(tp, tp + 30, "\"problem\":null")) read_string(tp, tend, "\"problem\":", g.tp_problem, sizeof g.tp_problem);
            read_string(tp, tend, "\"character\":", g.tp_character, sizeof g.tp_character);
            g.tp_ok = true;
            const char *p = find_array(tp, tend + 2, "\"spots\"");
            while (p && p < tend && g.tp_spot_count < 128)
            {
                p = skip_space(p, tend);
                if (p < tend && *p == ',') p = skip_space(p + 1, tend);
                if (p >= tend || *p != '{') break;
                const char *close = find_text(p + 1, tend + 1, "}");
                if (!close) break;
                GtaState::TpSpot &sp = g.tp_spot[g.tp_spot_count++];
                char kind[8] = {0};
                read_string(p, close + 1, "\"id\":", sp.id, sizeof sp.id);
                read_string(p, close + 1, "\"area\":", sp.area, sizeof sp.area);
                read_string(p, close + 1, "\"label\":", sp.label, sizeof sp.label);
                read_string(p, close + 1, "\"kind\":", kind, sizeof kind);
                sp.save = same_text(kind, "save");
                p = close + 1;
            }
        }
    }
    // completion: {"overall","overallNow","compendium":{"groups":[..]},"discovery":..,...}
    g.cmp_ok = false;
    const char *cmp = find_text(body, limit, "\"completion\":{\"overall\":");
    if (cmp)
    {
        const char *cend = find_text(cmp, limit, "\"garage\":");
        if (!cend) cend = limit;
        g.cmp_ok = true;
        g.cmp_overall = 0.0;
        char num[24] = {0};
        const char *ov = cmp + sizeof("\"completion\":{\"overall\":") - 1;
        int k = 0;
        while (ov < cend && k < 23 && ((*ov >= '0' && *ov <= '9') || *ov == '.')) num[k++] = *ov++;
        for (int i = 0, frac = 0; num[i]; ++i)
        {
            if (num[i] == '.') { frac = 1; continue; }
            if (!frac) g.cmp_overall = g.cmp_overall * 10.0 + (num[i] - '0');
            else { double f = 1.0; for (int q = 0; q < frac; ++q) f /= 10.0; g.cmp_overall += (num[i] - '0') * f; ++frac; }
        }
        const char *hp = find_text(cmp, cend, "\"heistPrep\":{");
        const bool can_raise = hp && find_text(hp, cend, "\"canRaise\":true") && find_text(hp, cend, "\"canRaise\":true") < find_text(hp, cend, "}");
        const bool can_intel = hp && find_text(hp, cend, "\"canAdd\":true") && find_text(hp, cend, "\"canAdd\":true") < find_text(hp, cend, "}");
        for (int i = 0; i < kCmpParts; ++i)
        {
            const CmpPart &cp = kCmpPart[i];
            g.cmp_done[i] = g.cmp_total[i] = -1;
            if (same_text(cp.key, "trackRaces"))
            {
                // the tracks trackRaces reads as available and not done; hidden when there are none
                g.cmp_tracks[0] = '\0';
                const char *tr = find_text(cmp, cend, "\"trackRaces\":{");
                const char *te = tr ? find_text(tr, cend, "]}]}") : nullptr;
                char *at = g.cmp_tracks;
                char *const lim = g.cmp_tracks + sizeof g.cmp_tracks;
                for (const char *p = tr ? find_text(tr, te, "{\"id\":\"") : nullptr; p && te; p = find_text(p + 1, te, "{\"id\":\""))
                {
                    const char *id = p + sizeof("{\"id\":\"") - 1;
                    const char *q = find_text(id, te, "\"");
                    const char *av = find_text(id, te, "\"available\":true,\"done\":false");
                    const char *nx = find_text(id, te, "{\"id\":\"");
                    if (!q || !av || (nx && av > nx) || q - id > 40) continue;
                    if (at + (q - id) + 4 >= lim) break;
                    at = append_text(at, lim, at == g.cmp_tracks ? "\"" : ",\"");
                    for (const char *c = id; c < q; ++c) *at++ = *c;
                    *at = '\0';
                    at = append_text(at, lim, "\"");
                }
                if (!g.cmp_tracks[0]) g.cmp_done[i] = -2;
                continue;
            }
            if (same_text(cp.key, "raceTrials"))
            {
                // offered while the counter reads more golds than the challenges hold: raceTrials' counted > golds
                const char *rt = find_text(cmp, cend, "\"raceTrials\":{");
                int counted = -1, golds = -1;
                if (!rt || !read_int_value(rt, cend, "\"counted\":", &counted) || !read_int_value(rt, cend, "\"golds\":", &golds) ||
                    counted <= golds)
                    g.cmp_done[i] = -2;
                continue;
            }
            if (same_text(cp.key, "styleScans"))
            {
                // offered when every set can be written and one is still left: styleScans' "sets"
                const char *ss = find_text(cmp, cend, "\"styleScans\":{\"sets\":[");
                const char *se = ss ? find_text(ss, cend, "]}") : nullptr;
                const char *na = ss ? find_text(ss, cend, "\"available\":false") : nullptr;
                const char *nd = ss ? find_text(ss, cend, "\"done\":false") : nullptr;
                if (!se || (na && na < se) || !nd || nd > se) g.cmp_done[i] = -2;
                continue;
            }
            if (same_text(cp.key, "restock"))
            {
                // offered while a place robbed recently is still empty: restock's "recent" count
                const char *rs = find_text(cmp, cend, "\"restock\":{");
                const char *rn = rs ? find_text(rs, cend, "\"recent\":") : nullptr;
                if (!rn || rn > find_text(rs, cend, "}") || rn[sizeof("\"recent\":") - 1] == '0') g.cmp_done[i] = -2;
                continue;
            }
            if (same_text(cp.key, "rangeRewards"))
            {
                // offered while a reward is missing and the save can take them: rangeRewards' "missing" and "problem"
                const char *rr = find_text(cmp, cend, "\"rangeRewards\":{");
                const char *re = rr ? find_text(rr, cend, "\"problem\":") : nullptr;
                int missing = 0, gold = 0;
                if (!re || !read_int_value(rr, re, "\"missing\":", &missing) || !read_int_value(rr, re, "\"gold\":", &gold) ||
                    missing <= 0 || !starts_with(re + sizeof("\"problem\":") - 1, "null"))
                    g.cmp_done[i] = -2;
                g.cmp_rr_gold = gold >= 42;
                continue;
            }
            if (same_text(cp.key, "heistPrep"))
            {
                const bool towers = same_text(cp.choice, "{\"towers\":3}");
                if (!(towers ? can_raise : can_intel)) g.cmp_done[i] = -2;
                continue;
            }
            if (!cp.section) continue;
            const char *sec = find_text(cmp, cend, cp.section);
            if (!sec) continue;
            // the part's object ends where the next top-level part starts: the next ',"<key>":' after it
            const char *send = cend;
            for (int q = 0; q < kCmpParts; ++q)
            {
                if (!kCmpPart[q].section || same_text(kCmpPart[q].section, cp.section)) continue;
                const char *o = find_text(sec + 1, cend, kCmpPart[q].section);
                if (o && o < send) send = o;
            }
            if (same_text(cp.key, "compendium"))
            {
                char tag[32];
                char *t = append_text(tag, tag + sizeof tag, "\"group\":\"");
                t = append_text(t, tag + sizeof tag, cp.done);
                append_text(t, tag + sizeof tag, "\"");
                const char *gp = find_text(sec, send, tag);
                if (gp)
                {
                    const char *ge = find_text(gp, send, "}");
                    read_int_value(gp, ge ? ge : send, "\"discovered\":", &g.cmp_done[i]);
                    read_int_value(gp, ge ? ge : send, "\"candidates\":", &g.cmp_total[i]);
                }
            }
            else if (same_text(cp.key, "tasks"))
            {
                read_int_value(sec, send, "\"value\":", &g.cmp_done[i]);
                read_int_value(sec, send, "\"of\":", &g.cmp_total[i]);
            }
            else if (cp.total)
            {
                g.cmp_done[i] = count_text(sec, send, cp.done);
                g.cmp_total[i] = same_text(cp.key, "discovery") ? count_text(sec, send, "\"state\":") : count_text(sec, send, cp.total);
            }
        }
    }
    // garage: {"feature","problem","freeSpots","maxVehicles","vehicles":[{model,label,where,guid,tracked,owner,spotId,key}],
    //          "spots":[..],"properties":[{id,kind,label,owned,..}],"editionCars":[{model,owned}]}
    g.gar_ok = false;
    g.gar_vehicle_count = 0;
    g.gar_cat = -1;
    g.gar_problem[0] = '\0';
    for (int i = 0; i < kGarMaxProps; ++i) g.gar_prop_owned[i] = g.gar_prop_known[i] = false;
    for (int i = 0; i < kGarMaxEditions; ++i) g.gar_edition_owned[i] = false;
    const char *gar = find_text(body, limit, "\"garage\":{\"feature\"");
    if (gar)
    {
        const char *gend = find_text(gar, limit, "\"wardrobe\":");
        if (!gend) gend = limit;
        g.gar_ok = true;
        {
            // the screen's copy stays as it is; this read fills the other one
            const int target = g_cat_live_index == 0 ? 1 : 0;
            parse_mod_catalogue(gar, gend, g_cats[target]);
            if (g_cats[target].model_count) g.gar_cat = target;
        }
        const GarModCat *cat = gar_cat(g);
        const char *pr = find_text(gar, gend, "\"problem\":\"");
        const char *vh = find_text(gar, gend, "\"vehicles\":");
        if (pr && (!vh || pr < vh)) read_string(pr, gend, "\"problem\":", g.gar_problem, sizeof g.gar_problem);
        read_int_value(gar, gend, "\"freeSpots\":", &g.gar_free_spots);
        read_int_value(gar, gend, "\"maxVehicles\":", &g.gar_max_vehicles);
        const char *spots_at = find_text(gar, gend, "\"spots\":");
        const char *v = find_array(gar, spots_at ? spots_at : gend, "\"vehicles\"");
        // each vehicle object holds nested objects (trunk, upgrades): find its end by brace depth
        while (v && v < gend && g.gar_vehicle_count < kGarMaxVehicles)
        {
            v = skip_space(v, gend);
            if (v < gend && *v == ',') v = skip_space(v + 1, gend);
            if (v >= gend || *v != '{') break;
            const char *q = v;
            int depth = 0;
            bool in_str = false;
            for (; q < gend; ++q)
            {
                if (in_str) { if (*q == '\\') ++q; else if (*q == '"') in_str = false; continue; }
                if (*q == '"') in_str = true;
                else if (*q == '{' || *q == '[') ++depth;
                else if ((*q == '}' || *q == ']') && --depth == 0) break;
            }
            if (q >= gend) break;
            GtaState::GarVehicle &gv = g.gar_vehicle[g.gar_vehicle_count];
            gv = GtaState::GarVehicle{};
            char model[12] = {0}, key[12] = {0}, guid[20] = {0};
            read_string(v, q + 1, "\"model\":", model, sizeof model);
            read_string(v, q + 1, "\"label\":", gv.label, sizeof gv.label);
            read_string(v, q + 1, "\"where\":", gv.where, sizeof gv.where);
            read_string(v, q + 1, "\"spotId\":", gv.spot, sizeof gv.spot);
            read_string(v, q + 1, "\"owner\":", gv.owner, sizeof gv.owner);
            read_string(v, q + 1, "\"key\":", key, sizeof key);
            read_string(v, q + 1, "\"guid\":", guid, sizeof guid);
            gv.tracked = find_text(v, q + 1, "\"tracked\":true") != nullptr;
            gv.model = model[0] ? gar_find_model(static_cast<unsigned>(parse_hex(model))) : -1;
            gv.key = key[0] ? static_cast<unsigned>(parse_hex(key)) : 0;
            gv.cat_model = -1;
            gv.mod_edit = find_text(v, q + 1, "\"modEdit\":true") != nullptr;
            read_string(v, q + 1, "\"modWhy\":", gv.mod_why, sizeof gv.mod_why);
            const char *pf = find_text(v, q + 1, "\"paintFinish\":{");
            if (pf)
            {
                const char *pe = find_text(pf, q + 1, "}");
                const char *it = find_text(pf, pe, "\"item\":\"");
                gv.fin_item = it ? static_cast<unsigned>(parse_hex(it + 8)) : 0;
                gv.fin_edit = find_text(pf, pe, "\"edit\":true") != nullptr;
                read_string(pf, pe, "\"why\":", gv.fin_why, sizeof gv.fin_why);
            }
            if (cat && model[0])
            {
                const unsigned mh = static_cast<unsigned>(parse_hex(model));
                for (int m = 0; m < cat->model_count && gv.cat_model < 0; ++m) if (cat->model[m] == mh) gv.cat_model = m;
            }
            const char *sl = find_text(v, q + 1, "\"slots\":{");
            if (gv.cat_model >= 0 && sl && gv.mod_edit)
            {
                for (int k = 0; k < cat->model_slots[gv.cat_model]; ++k)
                {
                    const GarModCat::ModelSlot &ms = cat->ms[cat->model_first[gv.cat_model] + k];
                    char needle[48];
                    char *at = append_text(needle, needle + sizeof needle, "\"");
                    at = append_text(at, needle + sizeof needle, cat->slot_name[ms.slot]);
                    append_text(at, needle + sizeof needle, "\":{\"part\":");
                    const char *ps = find_text(sl, q + 1, needle);
                    if (!ps) continue;
                    const char *pv = ps + text_length(needle);
                    const char *pe = find_text(pv, q + 1, "}");
                    gv.mod_has[k] = *pv == '"' ? 2 : 1;
                    gv.mod_part[k] = *pv == '"' ? static_cast<unsigned>(parse_hex(pv + 1)) : 0;
                    gv.mod_locked[k] = pe && find_text(pv, pe, "\"locked\":true") != nullptr;
                }
            }
            if (key[0]) copy_text(gv.ident, sizeof gv.ident, key);
            else if (guid[0])
            {
                char *at = append_text(gv.ident, gv.ident + sizeof gv.ident, "guid:");
                append_text(at, gv.ident + sizeof gv.ident, guid);
            }
            ++g.gar_vehicle_count;
            v = q + 1;
        }
        const char *pl = find_array(gar, gend, "\"properties\"");
        while (pl && pl < gend)
        {
            pl = skip_space(pl, gend);
            if (pl < gend && *pl == ',') pl = skip_space(pl + 1, gend);
            if (pl >= gend || *pl != '{') break;
            const char *close = find_text(pl + 1, gend, "}");
            if (!close) break;
            char id[12] = {0};
            read_string(pl, close + 1, "\"id\":", id, sizeof id);
            const int pi = gar_find_property(static_cast<unsigned>(parse_hex(id)));
            if (pi >= 0)
            {
                g.gar_prop_known[pi] = true;
                g.gar_prop_owned[pi] = find_text(pl, close + 1, "\"owned\":true") != nullptr;
            }
            pl = close + 1;
        }
        const char *ec = find_array(gar, gend, "\"editionCars\"");
        while (ec && ec < gend)
        {
            ec = skip_space(ec, gend);
            if (ec < gend && *ec == ',') ec = skip_space(ec + 1, gend);
            if (ec >= gend || *ec != '{') break;
            const char *close = find_text(ec + 1, gend, "}");
            if (!close) break;
            char m[12] = {0};
            read_string(ec, close + 1, "\"model\":", m, sizeof m);
            const unsigned mh = static_cast<unsigned>(parse_hex(m));
            for (int i = 0; i < gar_edition_count(); ++i)
            {
                if (gar_edition(i).model == mh) g.gar_edition_owned[i] = find_text(ec, close + 1, "\"owned\":true") != nullptr;
            }
            ec = close + 1;
        }
    }
    // wardrobe: {"characters":[{"key","problem","items","itemsFree","have":[hex],"removeProblem","removable":[hex],
    //            "activeSlot","slots":[{"slot","listed","state","outfit"}]}],"risk"}
    const char *wd = find_text(body, limit, "\"wardrobe\":{\"characters\"");
    g.wd_ok = false;
    for (int who = 0; who < 2; ++who)
    {
        for (int i = 0; i < kWdMaxGarments; ++i) g.wd_have[who][i] = 0;
        g.wd_problem[who][0] = '\0';
        g.wd_items_free[who] = g.wd_slots_free[who] = 0;
        g.wd_shop_count[who] = 0;
    }
    for (int i = 0; i < kWdMaxOutfits; ++i) g.wd_outfit_in[i] = false;
    if (wd)
    {
        g.wd_ok = true;
        const char *wd_end = find_text(wd, limit, "],\"risk\"");
        if (!wd_end) wd_end = limit;
        const char *who_keys[2] = {"\"key\":\"lucia\"", "\"key\":\"jason\""};
        for (int who = 0; who < 2; ++who)
        {
            const char *at = find_text(wd, wd_end, who_keys[who]);
            if (!at)
            {
                copy_text(g.wd_problem[who], sizeof g.wd_problem[who], "missing");
                continue;
            }
            const char *end = who == 0 ? find_text(at + 1, wd_end, who_keys[1]) : nullptr;
            if (!end) end = wd_end;
            if (find_text(at, end, "\"problem\":\""))
            {
                const char *pr = find_text(at, end, "\"problem\":\"");
                const char *hv = find_text(at, end, "\"have\":");
                if (pr && (!hv || pr < hv)) read_string(pr, end, "\"problem\":", g.wd_problem[who], sizeof g.wd_problem[who]);
            }
            read_int_value(at, end, "\"itemsFree\":", &g.wd_items_free[who]);
            // the two id lists: "have" (bit 1) and "removable" (bit 2)
            const char *lists[2] = {"\"have\"", "\"removable\""};
            for (int L = 0; L < 2; ++L)
            {
                const char *p = find_array(at, end, lists[L]);
                while (p && p < end)
                {
                    p = skip_space(p, end);
                    if (p < end && *p == ',') p = skip_space(p + 1, end);
                    if (p >= end || *p != '"') break;
                    const unsigned id = static_cast<unsigned>(parse_hex(p + 1));
                    const int gi = wd_find_garment(id);
                    if (gi >= 0) g.wd_have[who][gi] |= static_cast<unsigned char>(L ? 2 : 1);
                    const char *q = p + 1;
                    while (q < end && *q != '"') ++q;
                    p = q + 1;
                }
            }
            const char *sh = find_array(at, end, "\"shop\"");
            while (sh && sh < end && g.wd_shop_count[who] < 48)
            {
                sh = skip_space(sh, end);
                if (sh < end && *sh == ',') sh = skip_space(sh + 1, end);
                if (sh >= end || *sh != '{') break;
                const char *close = find_text(sh + 1, end, "}");
                if (!close) break;
                GtaState::WdShopRow &r = g.wd_shop[who][g.wd_shop_count[who]++];
                char id[12] = {0}, slot[12] = {0};
                read_string(sh, close + 1, "\"id\":", id, sizeof id);
                read_string(sh, close + 1, "\"slot\":", slot, sizeof slot);
                r.id = static_cast<unsigned>(parse_hex(id));
                r.slot = static_cast<unsigned>(parse_hex(slot));
                r.kind = 0;
                read_int_value(sh, close + 1, "\"kind\":", &r.kind);
                sh = close + 1;
            }
            const char *sl = find_array(at, end, "\"slots\"");
            while (sl && sl < end)
            {
                sl = skip_space(sl, end);
                if (sl < end && *sl == ',') sl = skip_space(sl + 1, end);
                if (sl >= end || *sl != '{') break;
                const char *close = find_text(sl + 1, end, "}");
                if (!close) break;
                char state[12] = {0}, oid[24] = {0};
                read_string(sl, close + 1, "\"state\":", state, sizeof state);
                const bool listed = find_text(sl, close + 1, "\"listed\":false") == nullptr;
                if (same_text(state, "empty") && listed) ++g.wd_slots_free[who];
                if (same_text(state, "outfit") && read_string(sl, close + 1, "\"outfit\":", oid, sizeof oid))
                {
                    int n = 0;
                    while (oid[n]) ++n;
                    const int oi = wd_find_outfit(oid, n);
                    if (oi >= 0) g.wd_outfit_in[oi] = true;
                }
                sl = close + 1;
            }
        }
    }
    g.ok = true;
    return true;
}


int world_extra_count(const GtaState &state, const GtaEdits &e)
{
    int n = 0;
    n += state.radio_ok && ((e.radio_unlock == 1 && state.radio_music > 0) || (e.radio_unlock == 2 && state.radio_music + state.radio_talk > 0));
    n += state.radio_ok && e.radio_vault && state.radio_vault == 1;
    n += state.news_ok && e.news_read && state.news_unread > 0;
    for (int i = 0; i < state.contact_restore_count; ++i) n += e.contact_restore[i];
    for (int i = 0; i < state.contact_add_count; ++i) n += e.contact_add[i];
    n += state.tp_ok && !state.tp_problem[0] && e.tp_spot > 0 && e.tp_spot <= state.tp_spot_count;
    return n;
}

int gar_adds(const GtaState &state, const GtaEdits &e)
{
    int n = 0;
    for (int i = 0; i < gar_model_count() && state.gar_ok; ++i) n += e.gar_add[i];
    return n;
}

int gar_spots(const GtaState &state, const GtaEdits &e)
{
    int n = state.gar_free_spots;
    for (int i = 0; i < gar_property_count(); ++i)
    {
        n += e.gar_give[i] && !state.gar_prop_owned[i] ? gar_property(i).spots : 0;
    }
    for (int i = 0; i < state.gar_vehicle_count; ++i)
    {
        n += e.gar_remove[i] && state.gar_vehicle[i].spot[0] ? 1 : 0;   // a car taken out of a spot frees it
    }
    return n;
}

bool gar_experimental(const GtaState &state, const GtaEdits &e)
{
    for (int v = 0; v < state.gar_vehicle_count; ++v)
    {
        if (gar_mod_changes(state, e, v)) return true;   // mods and paint finishes are experimental only
    }
    for (int i = 0; i < gar_model_count(); ++i)
    {
        if (e.gar_add[i] && (gar_model(i).flags & kGarExperimental)) return true;
    }
    for (int i = 0; i < gar_edition_count(); ++i)
    {
        if (e.gar_edition_add[i] && !state.gar_edition_owned[i] && gar_edition(i).experimental) return true;
    }
    for (int i = 0; i < gar_property_count(); ++i)
    {
        if (e.gar_give[i] && !state.gar_prop_owned[i] && gar_property(i).experimental) return true;
    }
    return false;
}

int wd_selected(const GtaState &state, const GtaEdits &e, int who, int *adds, int *removes)
{
    int a = 0, r = 0;
    const unsigned char bit = static_cast<unsigned char>(who ? 2 : 1);
    for (int i = 0; i < wd_garment_count(); ++i)
    {
        if (!e.wd_flip[who][i] || !(wd_garment(i).who & bit)) continue;
        if (state.wd_have[who][i] & 1)
        {
            r += (state.wd_have[who][i] & 2) ? 1 : 0;
        }
        else
        {
            ++a;
        }
    }
    if (adds) *adds = a;
    if (removes) *removes = r;
    return a + r;
}

bool nail_changed(const GtaState &state, const GtaEdits &e, int kind)
{
    if (!state.wd_ok || e.nail_keep[kind] == 0) return false;
    const unsigned slot = kind ? 0x6d815602u : 0x908ce235u;
    int rows = 0;
    for (int i = 0; i < state.wd_shop_count[0]; ++i) rows += state.wd_shop[0][i].slot == slot;
    return e.nail_keep[kind] == -1 ? rows > 0 : rows > 1;
}

int wd_outfits_selected(const GtaState &state, const GtaEdits &e, int who)
{
    int n = 0;
    for (int i = 0; i < wd_outfit_count(); ++i)
    {
        n += e.wd_outfit_add[i] && wd_outfit(i).who == who && !state.wd_outfit_in[i];
    }
    return n;
}

bool parse_named_stats(const char *body, int length, GtaState &g)
{
    g.named_count = 0;
    g.named_ok = false;
    const char *limit = body + length;
    const char *at = find_array(body, limit, "\"stats\"");
    while (at && at < limit && g.named_count < kMaxNamedStats)
    {
        at = skip_space(at, limit);
        if (at >= limit || *at != '{')
        {
            break;
        }
        // The object holds a nested values array; find its end by bracket depth.
        const char *p = at;
        int depth = 0;
        bool in_str = false;
        for (; p < limit; ++p)
        {
            if (in_str)
            {
                if (*p == '\\')
                {
                    ++p;
                }
                else if (*p == '"')
                {
                    in_str = false;
                }
                continue;
            }
            if (*p == '"')
            {
                in_str = true;
            }
            else if (*p == '{' || *p == '[')
            {
                ++depth;
            }
            else if (*p == '}' || *p == ']')
            {
                if (--depth == 0)
                {
                    break;
                }
            }
        }
        if (p >= limit)
        {
            break;
        }
        const char *close = p + 1;
        GtaState::NamedStat &ns = g.named[g.named_count];
        ns = GtaState::NamedStat{};
        read_string(at, close, "\"id\":", ns.id, sizeof ns.id);
        read_string(at, close, "\"label\":", ns.label, sizeof ns.label);
        read_string(at, close, "\"unit\":", ns.unit, sizeof ns.unit);
        read_string(at, close, "\"base\":", ns.base, sizeof ns.base);
        read_string(at, close, "\"qual\":", ns.qual, sizeof ns.qual);
        int cat = 0;
        read_int_value(at, close, "\"cat\":", &cat);
        ns.cat = cat;
        unsigned long long cap = 0;
        read_uint(at, close, "\"cap\":", &cap);
        ns.cap = static_cast<long long>(cap);
        ns.tested = read_bool(at, close, "\"tested\":");
        const char *vals = find_array(at, close, "\"values\"");
        while (vals && vals < close && ns.nvals < 3)
        {
            vals = skip_space(vals, close);
            if (vals >= close || *vals != '{')
            {
                break;
            }
            const char *vend = find_text(vals + 1, close, "}");
            if (!vend)
            {
                break;
            }
            char owner[16] = {0}, type[16] = {0}, num[48] = {0};
            read_string(vals, vend + 1, "\"owner\":", owner, sizeof owner);
            read_string(vals, vend + 1, "\"type\":", type, sizeof type);
            auto &v = ns.v[ns.nvals];
            v.owner = same_text(owner, "lucia") ? 1 : (same_text(owner, "jason") ? 2 : 0);
            v.prot = read_bool(vals, vend + 1, "\"protected\":");
            v.is_bool = same_text(type, "bool");
            v.is_float = same_text(type, "float") || same_text(type, "f32") || same_text(type, "double");
            if (v.is_bool)
            {
                v.value = read_bool(vals, vend + 1, "\"value\":") ? 1.0 : 0.0;
            }
            else if (read_number_text(vals, vend + 1, "\"value\":", num, sizeof num))
            {
                v.value = static_cast<double>(parse_float(num));
                // parse_float is single precision; recover large integers exactly
                if (!v.is_float)
                {
                    long long iv = 0;
                    bool neg = num[0] == '-';
                    for (const char *c = num + (neg ? 1 : 0); *c >= '0' && *c <= '9'; ++c)
                    {
                        iv = iv * 10 + (*c - '0');
                    }
                    v.value = static_cast<double>(neg ? -iv : iv);
                }
            }
            ++ns.nvals;
            vals = vend + 1;
        }
        if (ns.id[0] && ns.nvals > 0)
        {
            ++g.named_count;
        }
        at = close;
    }
    g.named_ok = g.named_count > 0;
    return g.named_ok;
}

static bool named_changed(const GtaState &state, const GtaEdits &e, int i, int k)
{
    if (!e.named_set[i][k])
    {
        return false;
    }
    const double a = e.named_value[i][k], b = state.named[i].v[k].value;
    const double d = a > b ? a - b : b - a;
    return d > (state.named[i].v[k].is_float ? 0.0005 : 0.5);
}

// a body-slider pick that changes what the save holds (pick 1: the control's kit out, k + 2: amount k)
bool shape_changes(const GtaState &state, const GtaEdits &e, int who, int k)
{
    const int p = e.shape_pick[who][k];
    return p != 0 && p - 2 != state.shape_now[who][k];
}

int shape_edit_count(const GtaState &state, const GtaEdits &e, int who)
{
    if (e.look_restore[who]) return 0;
    if (e.shape_reset[who]) return e.look_set[who] ? 0 : 1;
    int n = 0;
    for (int k = 0; k < state.slider_count; ++k) n += shape_changes(state, e, who, k);
    return n;
}

char *append_shape(char *at, char *limit, const GtaState &state, const GtaEdits &e, int who)
{
    at = append_text(at, limit, "\"shape\":{");
    bool first = true;
    for (int k = 0; k < state.slider_count; ++k)
    {
        if (!shape_changes(state, e, who, k)) continue;
        at = append_text(at, limit, first ? "\"" : ",\"");
        first = false;
        at = append_hex8(at, limit, state.sliders[k].id);
        at = append_text(at, limit, "\":\"");
        const int p = e.shape_pick[who][k];
        if (p >= 2) at = append_hex8(at, limit, state.sliders[k].kit[p - 2]);
        at = append_text(at, limit, "\"");
    }
    return append_text(at, limit, "}");
}

// a car's slot pick that changes what it has fitted
bool mod_slot_changes(const GtaState &state, const GtaEdits &e, int v, int k)
{
    const GtaState::GarVehicle &gv = state.gar_vehicle[v];
    const int set = e.mod_set[v][k];
    if (!set || !gv.mod_edit || gv.cat_model < 0 || !gv.mod_has[k] || gv.mod_locked[k]) return false;
    return set == 1 ? gv.mod_has[k] != 1 : !(gv.mod_has[k] == 2 && gv.mod_part[k] == e.mod_pick[v][k]);
}

bool fin_changes(const GtaState &state, const GtaEdits &e, int v)
{
    const GtaState::GarVehicle &gv = state.gar_vehicle[v];
    return e.fin_pick[v] && gv.fin_edit && gv.key && e.fin_pick[v] != gv.fin_item;
}

int gar_mod_changes(const GtaState &state, const GtaEdits &e, int v)
{
    if (!state.gar_vehicle[v].key || e.gar_remove[v]) return 0;
    int n = fin_changes(state, e, v);
    for (int k = 0; k < kCarSlots; ++k) n += mod_slot_changes(state, e, v, k);
    return n;
}

int gta_count_edits(const GtaState &state, const GtaEdits &e)
{
    int n = 0;
    for (int i = 0; i < state.money_count; ++i)
    {
        n += (e.money_set[i] && e.money[i] != state.money[i].value) || e.money_repair[i];
    }
    n += e.health_set && state.world_ok && e.health != static_cast<int>(state.health + 0.5f);
    n += e.armour_full;
    n += state.world_ok && ((e.time_set && (e.hour != state.hour || e.minute != state.minute)) || e.days > 0);
    n += e.ammo_refill;
    for (int i = 0; i < state.ammo_count && !e.ammo_refill; ++i)
    {
        n += e.ammo_set[i] && e.ammo_value[i] != state.ammo[i].value;
    }
    n += e.consumables_all;
    n += (e.look_set[0] || e.look_restore[0]) + (e.look_set[1] || e.look_restore[1]);
    n += shape_edit_count(state, e, 0) + shape_edit_count(state, e, 1);
    for (int v = 0; v < state.gar_vehicle_count; ++v) n += gar_mod_changes(state, e, v);
    n += e.guns_finishes + e.guns_complete;
    for (int i = 0; i < kCmpParts && state.cmp_ok; ++i) n += e.cmp_part[i] && state.cmp_done[i] != -2;
    n += e.raw_count;
    n += world_extra_count(state, e);
    if (state.gar_ok)
    {
        n += gar_adds(state, e);
        for (int i = 0; i < gar_edition_count(); ++i) n += e.gar_edition_add[i] && !state.gar_edition_owned[i];
        for (int i = 0; i < gar_property_count(); ++i) n += e.gar_give[i] && !state.gar_prop_owned[i];
        for (int i = 0; i < state.gar_vehicle_count; ++i) n += e.gar_remove[i];
    }
    for (int w = 0; w < 2 && state.wd_ok; ++w)
    {
        n += e.wd_all[w] + wd_selected(state, e, w, nullptr, nullptr) + wd_outfits_selected(state, e, w);
        for (int i = 0; i < state.wd_shop_count[w]; ++i) n += e.wd_shop_remove[w][i];
        n += nail_changed(state, e, w);  // w doubles as the nail kind: 0 manicure, 1 pedicure
    }
    for (int w = 0; w < 2; ++w)
    {
        n += e.meter_full[w] && state.attr[w].meter < 100;
        n += e.skills_set[w] && e.skills[w] != state.attr[w].skills;
        for (int k = 0; k < 3; ++k) n += e.level_set[w][k] && e.level[w][k] != state.attr[w].level[k];
        for (int k = 0; k < 4; ++k) n += e.cap_set[w][k] && e.cap[w][k] != state.attr[w].cap[k];
    }
    for (int w = 0; w < 2; ++w)
    {
        for (int i = 0; i < state.gun_count[w]; ++i)
        {
            n += e.gun_add[w][i] && state.guns[w][i].state == 0;
        }
        for (int i = 0; i < state.legend_count[w]; ++i)
        {
            n += e.legend_add[w][i] && state.legend[w][i].state != 2;
        }
    }
    for (int i = 0; i < state.missing_count; ++i)
    {
        n += e.missing_add[i];
    }
    n += e.max_stats;
    for (int p = 0; p < kStatPresetCount; ++p)
    {
        n += e.stat_preset[p];
    }
    for (int c = 0; c < kGtaCheatCount; ++c)
    {
        n += e.cheat[c] && !state.cheat_unlocked[c];
    }
    n += e.story_flag;
    n += e.map_reveal && state.map_ok;
    for (int i = 0; i < state.named_count; ++i)
    {
        for (int k = 0; k < state.named[i].nvals; ++k)
        {
            n += named_changed(state, e, i, k);
        }
    }
    return n;
}

bool gta_build_apply(const GtaState &state, const GtaEdits &e, char *out, int capacity)
{
    if (gta_count_edits(state, e) == 0 || !state.file[0])
    {
        return false;
    }
    char *at = out;
    char *limit = out + capacity;
    bool first_key = true;
    auto key = [&](const char *name) {
        if (!first_key)
        {
            at = append_text(at, limit, ",");
        }
        first_key = false;
        at = append_text(at, limit, "\"");
        at = append_text(at, limit, name);
        at = append_text(at, limit, "\":");
    };
    at = append_text(at, limit, "{\"confirm\":true,\"label\":\"save-editor\",\"file\":\"");
    at = append_text(at, limit, state.file);
    at = append_text(at, limit, "\",\"edits\":{");

    // cheats
    int cheats = 0;
    for (int c = 0; c < kGtaCheatCount; ++c)
    {
        cheats += e.cheat[c] && !state.cheat_unlocked[c];
    }
    if (cheats > 0 || e.story_flag)
    {
        key("cheats");
        at = append_text(at, limit, "{\"ids\":[");
        bool first = true;
        for (int c = 0; c < kGtaCheatCount; ++c)
        {
            if (!e.cheat[c] || state.cheat_unlocked[c])
            {
                continue;
            }
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            first = false;
            at = append_text(at, limit, "\"");
            at = append_hex8(at, limit, kCheats[c].unlock_id);
            at = append_text(at, limit, "\"");
        }
        at = append_text(at, limit, "],\"story_flag\":");
        at = append_text(at, limit, e.story_flag ? "true}" : "false}");
    }
    bool any_ammo_row = false;
    for (int i = 0; i < state.ammo_count; ++i)
    {
        any_ammo_row |= e.ammo_set[i] && e.ammo_value[i] != state.ammo[i].value;
    }
    if (e.ammo_refill)
    {
        key("ammo");
        at = append_text(at, limit, "{\"refill\":true}");
    }
    else if (any_ammo_row)
    {
        key("ammo");
        at = append_text(at, limit, "{\"items\":[");
        bool first = true;
        for (int i = 0; i < state.ammo_count; ++i)
        {
            const GtaState::AmmoRow &a = state.ammo[i];
            if (!e.ammo_set[i] || e.ammo_value[i] == a.value)
            {
                continue;
            }
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            first = false;
            at = append_text(at, limit, "{\"inv\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(a.inv));
            at = append_text(at, limit, ",\"idx\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(a.idx));
            at = append_text(at, limit, ",\"value\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(a.value));
            at = append_text(at, limit, ",\"newValue\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(e.ammo_value[i]));
            at = append_text(at, limit, "}");
        }
        at = append_text(at, limit, "]}");
    }
    if (e.consumables_all)
    {
        key("consumables");                 // consumables.py: each character's to the most the game writes
        at = append_text(at, limit, "{\"lucia\":\"all\",\"jason\":\"all\"}");
    }
    // guns (guns.py): {"lucia":[ids],"experimental":{"lucia":[ids]},"legendary":{"lucia":[kits]},"variants":..,"mods":..}
    {
        const char *names[2] = {"lucia", "jason"};
        bool any = e.guns_finishes || e.guns_complete;
        for (int w = 0; w < 2 && !any; ++w)
        {
            for (int i = 0; i < state.gun_count[w]; ++i) any |= e.gun_add[w][i] && state.guns[w][i].state == 0;
            for (int i = 0; i < state.legend_count[w]; ++i) any |= e.legend_add[w][i] && state.legend[w][i].state != 2;
        }
        if (any)
        {
            key("guns");
            at = append_text(at, limit, "{");
            bool first_key = true;
            auto open_key = [&](const char *k) {
                at = append_text(at, limit, first_key ? "\"" : ",\"");
                at = append_text(at, limit, k);
                at = append_text(at, limit, "\":");
                first_key = false;
            };
            // ids of a bucket for one character as a JSON list, or nothing when empty
            auto list_of = [&](int w, int bucket) -> bool {
                bool has = false;
                if (bucket < 2)
                {
                    for (int i = 0; i < state.gun_count[w]; ++i)
                    {
                        has |= e.gun_add[w][i] && state.guns[w][i].state == 0 && state.guns[w][i].experimental == (bucket == 1);
                    }
                }
                else
                {
                    for (int i = 0; i < state.legend_count[w]; ++i) has |= e.legend_add[w][i] && state.legend[w][i].state != 2;
                }
                return has;
            };
            auto write_list = [&](int w, int bucket) {
                at = append_text(at, limit, "[");
                bool f = true;
                const int n = bucket < 2 ? state.gun_count[w] : state.legend_count[w];
                for (int i = 0; i < n; ++i)
                {
                    unsigned id;
                    if (bucket < 2)
                    {
                        const GtaState::GunEntry &gn = state.guns[w][i];
                        if (!e.gun_add[w][i] || gn.state != 0 || gn.experimental != (bucket == 1)) continue;
                        id = gn.id;
                    }
                    else
                    {
                        if (!e.legend_add[w][i] || state.legend[w][i].state == 2) continue;
                        id = state.legend[w][i].id;
                    }
                    at = append_text(at, limit, f ? "\"" : ",\"");
                    at = append_hex8(at, limit, id);
                    at = append_text(at, limit, "\"");
                    f = false;
                }
                at = append_text(at, limit, "]");
            };
            if (e.guns_complete)
            {
                open_key("complete");
                at = append_text(at, limit, "true");
            }
            for (int w = 0; w < 2; ++w)
            {
                if (list_of(w, 0))
                {
                    open_key(names[w]);
                    write_list(w, 0);
                }
            }
            const char *subs[2] = {"experimental", "legendary"};
            for (int sb = 0; sb < 2; ++sb)
            {
                const int bucket = sb == 0 ? 1 : 2;
                if (!list_of(0, bucket) && !list_of(1, bucket))
                {
                    continue;
                }
                open_key(subs[sb]);
                at = append_text(at, limit, "{");
                bool f = true;
                for (int w = 0; w < 2; ++w)
                {
                    if (!list_of(w, bucket)) continue;
                    at = append_text(at, limit, f ? "\"" : ",\"");
                    at = append_text(at, limit, names[w]);
                    at = append_text(at, limit, "\":");
                    write_list(w, bucket);
                    f = false;
                }
                at = append_text(at, limit, "}");
            }
            if (e.guns_finishes && !e.guns_complete)
            {
                open_key("variants");
                at = append_text(at, limit, "{\"lucia\":\"all\",\"jason\":\"all\"}");
                open_key("mods");
                at = append_text(at, limit, "{\"lucia\":\"all\",\"jason\":\"all\"}");
            }
            at = append_text(at, limit, "}");
        }
    }
    // the raw browser (savebrowse.py): [{"section","path","value","newValue"}]
    if (e.raw_count)
    {
        key("raw");
        at = append_text(at, limit, "[");
        for (int i = 0; i < e.raw_count; ++i)
        {
            const GtaEdits::RawEdit &r = e.raw[i];
            at = append_text(at, limit, i ? ",{\"section\":\"" : "{\"section\":\"");
            at = append_text(at, limit, r.section);
            at = append_text(at, limit, "\",\"path\":");
            at = append_text(at, limit, r.path);
            at = append_text(at, limit, ",\"value\":\"");
            for (const char *q = r.old; *q && at < limit - 2; ++q)
            {
                if (*q == '"' || *q == '\\') *at++ = '\\';
                *at++ = *q;
            }
            *at = '\0';
            at = append_text(at, limit, "\",\"newValue\":");
            at = append_text(at, limit, r.value);
            at = append_text(at, limit, "}");
        }
        at = append_text(at, limit, "]");
    }
    // Completion (savedit's completion step): {"<part>": Save Garage's choice, ...}; the compendium groups merged
    if (state.cmp_ok)
    {
        bool any = false;
        for (int i = 0; i < kCmpParts; ++i) any |= e.cmp_part[i];
        if (any)
        {
            key("completion");
            at = append_text(at, limit, "{");
            bool f = true;
            const bool comp[3] = {e.cmp_part[0], e.cmp_part[1], e.cmp_part[2]};
            if (comp[0] || comp[1] || comp[2])
            {
                at = append_text(at, limit, "\"compendium\":{\"groups\":[");
                const char *gn[3] = {"\"animals\"", "\"weapons\"", "\"vehicles\""};
                bool fg = true;
                for (int q = 0; q < 3; ++q)
                {
                    if (!comp[q]) continue;
                    at = append_text(at, limit, fg ? "" : ",");
                    at = append_text(at, limit, gn[q]);
                    fg = false;
                }
                at = append_text(at, limit, comp[2] ? "],\"unverified_ok\":true}" : "]}");
                f = false;
            }
            bool heist_done = false;
            for (int i = 3; i < kCmpParts; ++i)
            {
                if (!e.cmp_part[i] || state.cmp_done[i] == -2) continue;
                if (same_text(kCmpPart[i].key, "heistPrep"))
                {
                    if (heist_done) continue;
                    heist_done = true;
                    bool tw = false, in = false;
                    for (int q = 0; q < kCmpParts; ++q)
                    {
                        if (!e.cmp_part[q] || state.cmp_done[q] == -2 || !same_text(kCmpPart[q].key, "heistPrep")) continue;
                        if (same_text(kCmpPart[q].choice, "{\"towers\":3}")) tw = true; else in = true;
                    }
                    at = append_text(at, limit, f ? "\"heistPrep\":{" : ",\"heistPrep\":{");
                    f = false;
                    at = append_text(at, limit, tw ? (in ? "\"towers\":3,\"intel\":true}" : "\"towers\":3}") : "\"intel\":true}");
                    continue;
                }
                if (same_text(kCmpPart[i].key, "rangeRewards") && !state.cmp_rr_gold)
                {
                    // the rewards need every course at gold: the shooting ranges line first, unless More Activities runs
                    bool more = false;
                    for (int q = 0; q < kCmpParts; ++q)
                        more |= e.cmp_part[q] && state.cmp_done[q] != -2 && same_text(kCmpPart[q].key, "activities2");
                    if (!more)
                    {
                        at = append_text(at, limit, f ? "" : ",");
                        at = append_text(at, limit, "\"activities2\":{\"lines\":[\"shootingranges\"],\"unverified_ok\":true}");
                        f = false;
                    }
                }
                at = append_text(at, limit, f ? "\"" : ",\"");
                f = false;
                at = append_text(at, limit, kCmpPart[i].key);
                at = append_text(at, limit, "\":");
                if (!kCmpPart[i].choice)
                {
                    // trackRaces: the tracks the save can take, read from the inspect
                    at = append_text(at, limit, "{\"experimental\":true,\"tracks\":[");
                    at = append_text(at, limit, state.cmp_tracks);
                    at = append_text(at, limit, "]}");
                    continue;
                }
                at = append_text(at, limit, kCmpPart[i].choice);
            }
            at = append_text(at, limit, "}");
        }
    }
    // the Garage (garage.py): {"properties":{"give":[id]},"add":[{"model"}|{"model","edition":true}],"remove":[key],
    // "experimental":true}
    if (state.gar_ok)
    {
        int gives = 0, eds = 0, rems = 0;
        for (int i = 0; i < gar_property_count(); ++i) gives += e.gar_give[i] && !state.gar_prop_owned[i];
        for (int i = 0; i < gar_edition_count(); ++i) eds += e.gar_edition_add[i] && !state.gar_edition_owned[i];
        for (int i = 0; i < state.gar_vehicle_count; ++i) rems += e.gar_remove[i] && state.gar_vehicle[i].ident[0];
        const int adds = gar_adds(state, e);
        int modded = 0, finished = 0;
        for (int v = 0; v < state.gar_vehicle_count; ++v)
        {
            if (!state.gar_vehicle[v].key || e.gar_remove[v]) continue;
            finished += fin_changes(state, e, v);
            bool any = false;
            for (int k = 0; k < kCarSlots; ++k) any |= mod_slot_changes(state, e, v, k);
            modded += any;
        }
        if (gives || eds || rems || adds || modded || finished)
        {
            key("garage");
            at = append_text(at, limit, "{");
            bool fk = true;
            auto open_key = [&](const char *k) {
                at = append_text(at, limit, fk ? "\"" : ",\"");
                at = append_text(at, limit, k);
                at = append_text(at, limit, "\":");
                fk = false;
            };
            if (gives)
            {
                open_key("properties");
                at = append_text(at, limit, "{\"give\":[");
                bool f = true;
                for (int i = 0; i < gar_property_count(); ++i)
                {
                    if (!e.gar_give[i] || state.gar_prop_owned[i]) continue;
                    at = append_text(at, limit, f ? "\"" : ",\"");
                    f = false;
                    at = append_hex8(at, limit, gar_property(i).id);
                    at = append_text(at, limit, "\"");
                }
                at = append_text(at, limit, "]}");
            }
            if (adds || eds)
            {
                open_key("add");
                at = append_text(at, limit, "[");
                bool f = true;
                for (int i = 0; i < gar_model_count(); ++i)
                {
                    if (!e.gar_add[i]) continue;
                    at = append_text(at, limit, f ? "{\"model\":\"" : ",{\"model\":\"");
                    f = false;
                    at = append_hex8(at, limit, gar_model(i).model);
                    at = append_text(at, limit, "\"}");
                }
                for (int i = 0; i < gar_edition_count(); ++i)
                {
                    if (!e.gar_edition_add[i] || state.gar_edition_owned[i]) continue;
                    at = append_text(at, limit, f ? "{\"model\":\"" : ",{\"model\":\"");
                    f = false;
                    at = append_hex8(at, limit, gar_edition(i).model);
                    at = append_text(at, limit, "\",\"edition\":true}");
                }
                at = append_text(at, limit, "]");
            }
            if (rems)
            {
                open_key("remove");
                at = append_text(at, limit, "[");
                bool f = true;
                for (int i = 0; i < state.gar_vehicle_count; ++i)
                {
                    if (!e.gar_remove[i] || !state.gar_vehicle[i].ident[0]) continue;
                    at = append_text(at, limit, f ? "\"" : ",\"");
                    f = false;
                    at = append_text(at, limit, state.gar_vehicle[i].ident);
                    at = append_text(at, limit, "\"");
                }
                at = append_text(at, limit, "]");
            }
            const GarModCat *cat = gar_cat(state);
            if (modded && cat)
            {
                // mods: [{"key":"<SaveKey>","set":{"<slot>":"<part>" or null}}]
                open_key("mods");
                at = append_text(at, limit, "[");
                bool f = true;
                for (int v = 0; v < state.gar_vehicle_count; ++v)
                {
                    const GtaState::GarVehicle &gv = state.gar_vehicle[v];
                    if (!gv.key || e.gar_remove[v] || gv.cat_model < 0) continue;
                    bool fs = true;
                    for (int k = 0; k < cat->model_slots[gv.cat_model]; ++k)
                    {
                        if (!mod_slot_changes(state, e, v, k)) continue;
                        if (fs)
                        {
                            at = append_text(at, limit, f ? "{\"key\":\"" : ",{\"key\":\"");
                            at = append_hex8(at, limit, gv.key);
                            at = append_text(at, limit, "\",\"set\":{");
                            f = false;
                        }
                        at = append_text(at, limit, fs ? "\"" : ",\"");
                        fs = false;
                        at = append_text(at, limit, cat->slot_name[cat->ms[cat->model_first[gv.cat_model] + k].slot]);
                        at = append_text(at, limit, "\":");
                        if (e.mod_set[v][k] == 1) at = append_text(at, limit, "null");
                        else
                        {
                            at = append_text(at, limit, "\"");
                            at = append_hex8(at, limit, e.mod_pick[v][k]);
                            at = append_text(at, limit, "\"");
                        }
                    }
                    if (!fs) at = append_text(at, limit, "}}");
                }
                at = append_text(at, limit, "]");
            }
            if (finished)
            {
                // finishes: [{"key":"<SaveKey>","finish":"<item>"}]
                open_key("finishes");
                at = append_text(at, limit, "[");
                bool f = true;
                for (int v = 0; v < state.gar_vehicle_count; ++v)
                {
                    if (e.gar_remove[v] || !fin_changes(state, e, v)) continue;
                    at = append_text(at, limit, f ? "{\"key\":\"" : ",{\"key\":\"");
                    f = false;
                    at = append_hex8(at, limit, state.gar_vehicle[v].key);
                    at = append_text(at, limit, "\",\"finish\":\"");
                    at = append_hex8(at, limit, e.fin_pick[v]);
                    at = append_text(at, limit, "\"}");
                }
                at = append_text(at, limit, "]");
            }
            if (gar_experimental(state, e))
            {
                open_key("experimental");
                at = append_text(at, limit, "true");
            }
            at = append_text(at, limit, "}");
        }
    }
    // the Wardrobe: removeClothing {"remove":[{owner,item}]}, items {"add":[{owner,item}]}, clothingAll {who,story,watches},
    // outfits {"lucia":[ids],"jason":[ids]}
    if (state.wd_ok)
    {
        const char *names[2] = {"lucia", "jason"};
        int adds[2] = {0, 0}, removes[2] = {0, 0};
        for (int w = 0; w < 2; ++w) wd_selected(state, e, w, &adds[w], &removes[w]);
        for (int pass = 0; pass < 2; ++pass)        // 0 the removals, 1 the adds
        {
            if (pass == 0 ? !(removes[0] || removes[1]) : !(adds[0] || adds[1]))
            {
                continue;
            }
            key(pass == 0 ? "removeClothing" : "items");
            at = append_text(at, limit, pass == 0 ? "{\"remove\":[" : "{\"add\":[");
            bool f = true;
            for (int w = 0; w < 2; ++w)
            {
                const unsigned char bit = static_cast<unsigned char>(w ? 2 : 1);
                for (int i = 0; i < wd_garment_count(); ++i)
                {
                    if (!e.wd_flip[w][i] || !(wd_garment(i).who & bit)) continue;
                    const bool owned = state.wd_have[w][i] & 1;
                    if (pass == 0 ? !(owned && (state.wd_have[w][i] & 2)) : (owned || e.wd_all[w])) continue;
                    at = append_text(at, limit, f ? "{\"owner\":\"" : ",{\"owner\":\"");
                    f = false;
                    at = append_text(at, limit, names[w]);
                    at = append_text(at, limit, "\",\"item\":\"");
                    at = append_hex8(at, limit, wd_garment(i).id);
                    at = append_text(at, limit, "\"}");
                }
            }
            at = append_text(at, limit, "]}");
        }
        bool shop_any = false;
        for (int w = 0; w < 2; ++w)
            for (int i = 0; i < state.wd_shop_count[w]; ++i) shop_any |= e.wd_shop_remove[w][i];
        if (shop_any)
        {
            key("removeItems");
            at = append_text(at, limit, "{\"remove\":[");
            bool f = true;
            for (int w = 0; w < 2; ++w)
            {
                for (int i = 0; i < state.wd_shop_count[w]; ++i)
                {
                    if (!e.wd_shop_remove[w][i]) continue;
                    at = append_text(at, limit, f ? "{\"owner\":\"" : ",{\"owner\":\"");
                    f = false;
                    at = append_text(at, limit, names[w]);
                    at = append_text(at, limit, "\",\"item\":\"");
                    at = append_hex8(at, limit, state.wd_shop[w][i].id);
                    at = append_text(at, limit, "\"}");
                }
            }
            at = append_text(at, limit, "]}");
        }
        if (nail_changed(state, e, 0) || nail_changed(state, e, 1))
        {
            key("nails");
            at = append_text(at, limit, "{\"lucia\":{");
            const char *kn[2] = {"manicure", "pedicure"};
            bool f = true;
            for (int k = 0; k < 2; ++k)
            {
                if (!nail_changed(state, e, k)) continue;
                at = append_text(at, limit, f ? "\"" : ",\"");
                f = false;
                at = append_text(at, limit, kn[k]);
                at = append_text(at, limit, "\":\"");
                if (e.nail_keep[k] < 0) at = append_text(at, limit, "none");
                else at = append_hex8(at, limit, state.wd_shop[0][e.nail_keep[k] - 1].id);
                at = append_text(at, limit, "\"");
            }
            at = append_text(at, limit, "}}");
        }
        if (e.wd_all[0] || e.wd_all[1])
        {
            key("clothingAll");
            at = append_text(at, limit, "{\"who\":\"");
            at = append_text(at, limit, e.wd_all[0] && e.wd_all[1] ? "both" : e.wd_all[0] ? "lucia" : "jason");
            at = append_text(at, limit, e.wd_story ? "\",\"story\":true" : "\",\"story\":false");
            at = append_text(at, limit, e.wd_watches ? ",\"watches\":true}" : ",\"watches\":false}");
        }
        const int oc[2] = {wd_outfits_selected(state, e, 0), wd_outfits_selected(state, e, 1)};
        if (oc[0] || oc[1])
        {
            key("outfits");
            at = append_text(at, limit, "{");
            bool fw = true;
            for (int w = 0; w < 2; ++w)
            {
                if (!oc[w]) continue;
                at = append_text(at, limit, fw ? "\"" : ",\"");
                fw = false;
                at = append_text(at, limit, names[w]);
                at = append_text(at, limit, "\":[");
                bool f = true;
                for (int i = 0; i < wd_outfit_count(); ++i)
                {
                    if (!e.wd_outfit_add[i] || wd_outfit(i).who != w || state.wd_outfit_in[i]) continue;
                    at = append_text(at, limit, f ? "\"" : ",\"");
                    f = false;
                    at = append_text(at, limit, wd_outfit(i).id);
                    at = append_text(at, limit, "\"");
                }
                at = append_text(at, limit, "]");
            }
            at = append_text(at, limit, "}");
        }
    }
    // looks (charlooks.py): {"experimental":true,"lucia":{"preset":"<id>","parts":[..],"ownSkin":bool},..}
    // body sliders (charlooks.py BODY SLIDERS): "shape":{"<layer>":"<kit>" or ""} with the look or alone, or
    // {"resetShape":true} alone
    if (e.look_set[0] || e.look_set[1] || e.look_restore[0] || e.look_restore[1] || shape_edit_count(state, e, 0) ||
        shape_edit_count(state, e, 1))
    {
        key("looks");
        at = append_text(at, limit, "{\"experimental\":true");
        const char *names[2] = {"lucia", "jason"};
        for (int who = 0; who < 2; ++who)
        {
            if (e.look_restore[who])
            {
                at = append_text(at, limit, ",\"");
                at = append_text(at, limit, names[who]);
                at = append_text(at, limit, "\":{\"restore\":");
                at = append_text(at, limit, e.look_restore[who]);
                at = append_text(at, limit, "}");
                continue;
            }
            const int shapes = shape_edit_count(state, e, who);
            if (!e.look_set[who])
            {
                if (!shapes) continue;
                at = append_text(at, limit, ",\"");
                at = append_text(at, limit, names[who]);
                at = append_text(at, limit, "\":{");
                at = e.shape_reset[who] ? append_text(at, limit, "\"resetShape\":true") : append_shape(at, limit, state, e, who);
                at = append_text(at, limit, "}");
                continue;
            }
            at = append_text(at, limit, ",\"");
            at = append_text(at, limit, names[who]);
            at = append_text(at, limit, "\":{\"preset\":\"");
            at = append_text(at, limit, e.look_id[who]);
            at = append_text(at, limit, "\",\"parts\":[");
            const char *parts[4] = {"face", "hair", "body", "outfit"};
            bool first = true;
            for (int b = 0; b < 4; ++b)
            {
                if (e.look_parts[who] & (1 << b))
                {
                    at = append_text(at, limit, first ? "\"" : ",\"");
                    at = append_text(at, limit, parts[b]);
                    at = append_text(at, limit, "\"");
                    first = false;
                }
            }
            at = append_text(at, limit, "]");
            if (e.look_own_skin[who])
            {
                at = append_text(at, limit, ",\"ownSkin\":true");
            }
            if (shapes && !e.shape_reset[who])
            {
                at = append_text(at, limit, ",");
                at = append_shape(at, limit, state, e, who);
            }
            at = append_text(at, limit, "}");
        }
        at = append_text(at, limit, "}");
    }
    // missingAmmo (ammo.py): {"lucia":["<id>",..],"jason":[..]}
    bool any_missing = false;
    for (int i = 0; i < state.missing_count; ++i)
    {
        any_missing |= e.missing_add[i];
    }
    if (any_missing)
    {
        key("missingAmmo");
        at = append_text(at, limit, "{");
        bool first_who = true;
        for (int who = 0; who < 2; ++who)
        {
            bool first = true;
            for (int i = 0; i < state.missing_count; ++i)
            {
                if (!e.missing_add[i] || state.missing[i].who != who)
                {
                    continue;
                }
                if (first)
                {
                    at = append_text(at, limit, first_who ? "\"" : ",\"");
                    at = append_text(at, limit, who ? "jason" : "lucia");
                    at = append_text(at, limit, "\":[");
                    first_who = false;
                }
                else
                {
                    at = append_text(at, limit, ",");
                }
                first = false;
                at = append_text(at, limit, "\"");
                at = append_text(at, limit, state.missing[i].id);
                at = append_text(at, limit, "\"");
            }
            if (!first)
            {
                at = append_text(at, limit, "]");
            }
        }
        at = append_text(at, limit, "}");
    }
    // money
    bool any_money = false;
    for (int i = 0; i < state.money_count; ++i)
    {
        any_money |= (e.money_set[i] && e.money[i] != state.money[i].value) || e.money_repair[i];
    }
    if (any_money)
    {
        key("money");
        at = append_text(at, limit, "[");
        bool first = true;
        for (int i = 0; i < state.money_count; ++i)
        {
            const GtaMoney &m = state.money[i];
            const bool changed = e.money_set[i] && e.money[i] != m.value;
            if (!changed && !e.money_repair[i])
            {
                continue;
            }
            unsigned long long value = changed ? e.money[i] : m.value;
            const unsigned long long cap = e.money_stacks[i] && m.max_stacks > m.max ? m.max_stacks : m.max;
            if (value > cap)
            {
                value = cap;
            }
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            first = false;
            at = append_text(at, limit, "{\"inv\":");
            at = append_uint(at, limit, m.inv);
            at = append_text(at, limit, ",\"idx\":");
            at = append_uint(at, limit, m.idx);
            at = append_text(at, limit, ",\"kind\":\"");
            at = append_text(at, limit, m.kind);
            at = append_text(at, limit, "\",\"value\":");
            at = append_uint(at, limit, m.value);
            at = append_text(at, limit, ",\"newValue\":");
            at = append_uint(at, limit, value);
            if (e.money_stacks[i])
            {
                at = append_text(at, limit, ",\"stacks\":true");
            }
            if (e.money_repair[i])
            {
                at = append_text(at, limit, ",\"repair\":true");
            }
            at = append_text(at, limit, "}");
        }
        at = append_text(at, limit, "]");
    }
    // stats
    bool any_preset = false;
    for (int p = 0; p < kStatPresetCount; ++p)
    {
        any_preset |= e.stat_preset[p] && (state.stat_present[p][0] || state.stat_present[p][1]);
    }
    bool any_named = false;
    for (int i = 0; i < state.named_count && !any_named; ++i)
    {
        for (int k = 0; k < state.named[i].nvals; ++k)
        {
            any_named |= named_changed(state, e, i, k);
        }
    }
    if ((any_preset && !e.max_stats) || any_named)
    {
        key("stats");
        at = append_text(at, limit, "[");
        bool first = true;
        static const char *const kOwners[3] = {"story000", "lucia", "jason"};
        for (int i = 0; i < state.named_count; ++i)
        {
            const GtaState::NamedStat &ns = state.named[i];
            for (int k = 0; k < ns.nvals; ++k)
            {
                if (!named_changed(state, e, i, k))
                {
                    continue;
                }
                if (!first)
                {
                    at = append_text(at, limit, ",");
                }
                first = false;
                at = append_text(at, limit, "{\"base\":\"");
                at = append_text(at, limit, ns.base);
                at = append_text(at, limit, "\",\"qualifier\":\"");
                at = append_text(at, limit, ns.qual);
                at = append_text(at, limit, "\",\"owner\":\"");
                at = append_text(at, limit, kOwners[ns.v[k].owner]);
                at = append_text(at, limit, "\",\"value\":");
                const double v = e.named_value[i][k];
                if (ns.v[k].is_bool)
                {
                    at = append_text(at, limit, v >= 0.5 ? "true" : "false");
                }
                else
                {
                    const long long whole = static_cast<long long>(v + (v >= 0 ? 0.5 : -0.5));
                    at = append_int(at, limit, static_cast<int>(whole > 2147483647LL ? 2147483647LL : whole));
                }
                at = append_text(at, limit, "}");
            }
        }
        const char *owners[2] = {"lucia", "jason"};
        for (int p = 0; p < kStatPresetCount && !e.max_stats; ++p)
        {
            if (!e.stat_preset[p])
            {
                continue;
            }
            for (int o = 0; o < 2; ++o)
            {
                if (!state.stat_present[p][o])
                {
                    continue;
                }
                if (!first)
                {
                    at = append_text(at, limit, ",");
                }
                first = false;
                at = append_text(at, limit, "{\"base\":\"");
                at = append_text(at, limit, kStatPresets[p].base);
                at = append_text(at, limit, "\",\"qualifier\":\"");
                at = append_text(at, limit, kStatPresets[p].qualifier);
                at = append_text(at, limit, "\",\"owner\":\"");
                at = append_text(at, limit, owners[o]);
                at = append_text(at, limit, "\",\"value\":");
                at = append_uint(at, limit, kStatPresets[p].value);
                at = append_text(at, limit, "}");
            }
        }
        at = append_text(at, limit, "]");
    }
    if (e.max_stats)
    {
        key("max_stats");
        at = append_text(at, limit, "true");
    }
    // map (fog.py): every known region, or all but one left for the trophy
    if (e.map_reveal && state.map_ok)
    {
        key("map");
        if (e.map_leave1 > 0 && e.map_leave1 <= state.leave_count)
        {
            at = append_text(at, limit, "{\"leave\":\"");
            at = append_text(at, limit, state.leave_key[e.map_leave1 - 1]);
            at = append_text(at, limit, "\"}");
        }
        else
        {
            at = append_text(at, limit, "{\"reveal\":true}");
        }
    }
    // world
    const bool health = e.health_set && state.world_ok && e.health != static_cast<int>(state.health + 0.5f);
    const bool time = state.world_ok && ((e.time_set && (e.hour != state.hour || e.minute != state.minute)) || e.days > 0);
    // the World edit's character parts: {"lucia":{"meter":"full","skills":N},"levels":{who:{a:N}},"growth":{who:{c:N}}}
    const char *wnames[2] = {"lucia", "jason"};
    const char *lnames[3] = {"muscle", "cardio", "focus"};
    const char *cnames[4] = {"healthmax", "staminamax", "meleestaminamax", "specialabilitymax"};
    bool pl[2], lv[2], gr[2];
    for (int w = 0; w < 2; ++w)
    {
        pl[w] = (e.meter_full[w] && state.attr[w].meter < 100) || (e.skills_set[w] && e.skills[w] != state.attr[w].skills);
        lv[w] = gr[w] = false;
        for (int k = 0; k < 3; ++k) lv[w] |= e.level_set[w][k] && e.level[w][k] != state.attr[w].level[k];
        for (int k = 0; k < 4; ++k) gr[w] |= e.cap_set[w][k] && e.cap[w][k] != state.attr[w].cap[k];
    }
    const int wx = world_extra_count(state, e);
    if (health || time || e.armour_full || pl[0] || pl[1] || lv[0] || lv[1] || gr[0] || gr[1] || wx)
    {
        key("world");
        at = append_text(at, limit, "{");
        bool first = true;
        auto comma = [&]() {
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            first = false;
        };
        // the World extras (radio.py, newsapp.py, phonecontacts.py, teleport.py)
        if (state.radio_ok && (e.radio_unlock || (e.radio_vault && state.radio_vault == 1)))
        {
            const bool unlock = (e.radio_unlock == 1 && state.radio_music > 0) || (e.radio_unlock == 2 && state.radio_music + state.radio_talk > 0);
            const bool vault = e.radio_vault && state.radio_vault == 1;
            if (unlock || vault)
            {
                comma();
                at = append_text(at, limit, "\"radio\":{");
                if (unlock) at = append_text(at, limit, e.radio_unlock == 2 ? "\"unlock\":\"all\"" : "\"unlock\":\"music\"");
                if (vault) at = append_text(at, limit, unlock ? ",\"vault\":true" : "\"vault\":true");
                at = append_text(at, limit, "}");
            }
        }
        if (state.news_ok && e.news_read && state.news_unread > 0)
        {
            comma();
            at = append_text(at, limit, "\"news\":{\"read\":\"all\"}");
        }
        {
            int nr = 0, na = 0;
            for (int i = 0; i < state.contact_restore_count; ++i) nr += e.contact_restore[i];
            for (int i = 0; i < state.contact_add_count; ++i) na += e.contact_add[i];
            if (nr || na)
            {
                comma();
                at = append_text(at, limit, "\"contacts\":{");
                for (int kind = 0; kind < 2; ++kind)
                {
                    if (!(kind ? na : nr)) continue;
                    at = append_text(at, limit, kind ? (nr ? ",\"add\":[" : "\"add\":[") : "\"restore\":[");
                    bool f = true;
                    const int cnt = kind ? state.contact_add_count : state.contact_restore_count;
                    for (int i = 0; i < cnt; ++i)
                    {
                        if (!(kind ? e.contact_add[i] : e.contact_restore[i])) continue;
                        at = append_text(at, limit, f ? "\"" : ",\"");
                        f = false;
                        at = append_text(at, limit, kind ? state.contact_add[i].id : state.contact_restore[i].id);
                        at = append_text(at, limit, "\"");
                    }
                    at = append_text(at, limit, "]");
                }
                at = append_text(at, limit, "}");
            }
        }
        if (state.tp_ok && !state.tp_problem[0] && e.tp_spot > 0 && e.tp_spot <= state.tp_spot_count)
        {
            comma();
            at = append_text(at, limit, "\"teleport\":{\"spot\":\"");
            at = append_text(at, limit, state.tp_spot[e.tp_spot - 1].id);
            at = append_text(at, limit, "\"}");
        }
        if (time)
        {
            comma();
            // days alone keeps the save's time of day (and its seconds)
            at = append_text(at, limit, "\"time\":{\"hour\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(e.time_set ? e.hour : state.hour));
            at = append_text(at, limit, ",\"minute\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(e.time_set ? e.minute : state.minute));
            if (!e.time_set)
            {
                at = append_text(at, limit, ",\"second\":");
                at = append_uint(at, limit, static_cast<unsigned long long>(state.second));
            }
            if (e.days > 0)
            {
                at = append_text(at, limit, ",\"days\":");
                at = append_uint(at, limit, static_cast<unsigned long long>(e.days));
            }
            at = append_text(at, limit, "}");
        }
        if (health)
        {
            comma();
            at = append_text(at, limit, "\"health\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(e.health));
        }
        if (e.armour_full)
        {
            comma();
            at = append_text(at, limit, "\"armour\":\"full\"");
        }
        for (int w = 0; w < 2; ++w)
        {
            if (!pl[w])
            {
                continue;
            }
            comma();
            at = append_text(at, limit, "\"");
            at = append_text(at, limit, wnames[w]);
            at = append_text(at, limit, "\":{");
            bool f2 = true;
            if (e.meter_full[w] && state.attr[w].meter < 100)
            {
                at = append_text(at, limit, "\"meter\":\"full\"");
                f2 = false;
            }
            if (e.skills_set[w] && e.skills[w] != state.attr[w].skills)
            {
                at = append_text(at, limit, f2 ? "\"skills\":" : ",\"skills\":");
                at = append_uint(at, limit, static_cast<unsigned long long>(e.skills[w]));
            }
            at = append_text(at, limit, "}");
        }
        const char *group_key[2] = {"levels", "growth"};
        for (int gk = 0; gk < 2; ++gk)
        {
            const bool *has = gk ? gr : lv;
            if (!has[0] && !has[1])
            {
                continue;
            }
            comma();
            at = append_text(at, limit, "\"");
            at = append_text(at, limit, group_key[gk]);
            at = append_text(at, limit, "\":{");
            bool fw = true;
            for (int w = 0; w < 2; ++w)
            {
                if (!has[w])
                {
                    continue;
                }
                at = append_text(at, limit, fw ? "\"" : ",\"");
                fw = false;
                at = append_text(at, limit, wnames[w]);
                at = append_text(at, limit, "\":{");
                bool fk = true;
                const int nk = gk ? 4 : 3;
                for (int k = 0; k < nk; ++k)
                {
                    const bool set = gk ? e.cap_set[w][k] && e.cap[w][k] != state.attr[w].cap[k]
                                        : e.level_set[w][k] && e.level[w][k] != state.attr[w].level[k];
                    if (!set)
                    {
                        continue;
                    }
                    at = append_text(at, limit, fk ? "\"" : ",\"");
                    fk = false;
                    at = append_text(at, limit, gk ? cnames[k] : lnames[k]);
                    at = append_text(at, limit, "\":");
                    at = append_uint(at, limit, static_cast<unsigned long long>(gk ? e.cap[w][k] : e.level[w][k]));
                }
                at = append_text(at, limit, "}");
            }
            at = append_text(at, limit, "}");
        }
        at = append_text(at, limit, "}");
    }
    at = append_text(at, limit, "}}");
    return at < limit - 1;
}

void gta_commit(GtaState &state, GtaEdits &e)
{
    for (int w = 0; w < 2; ++w)
    {
        // body sliders: the picks are what the save holds now (a reset: nothing)
        if (e.look_restore[w] || (e.shape_reset[w] && !e.look_set[w]))
        {
            for (int k = 0; k < kSliders; ++k) state.shape_now[w][k] = -1;
            state.shape_any[w] = e.look_restore[w] ? state.shape_any[w] : false;
            continue;
        }
        for (int k = 0; k < state.slider_count; ++k)
            if (e.shape_pick[w][k]) state.shape_now[w][k] = static_cast<signed char>(e.shape_pick[w][k] - 2);
    }
    for (int w = 0; w < 2; ++w)
    {
        const unsigned char bit = static_cast<unsigned char>(w ? 2 : 1);
        for (int i = 0; i < wd_garment_count(); ++i)
        {
            const bool mine = wd_garment(i).who & bit;
            if (mine && (e.wd_all[w] || (e.wd_flip[w][i] && !(state.wd_have[w][i] & 1))))
            {
                // added: owned; e.wd_all skips story garments and watches unless asked, as the engine does
                if (!e.wd_flip[w][i] && e.wd_all[w] &&
                    (((wd_garment(i).tags & kWdStory) && !e.wd_story) || ((wd_garment(i).tags & kWdWatch) && !e.wd_watches)))
                {
                    continue;
                }
                state.wd_have[w][i] |= 1;
            }
            else if (mine && e.wd_flip[w][i] && (state.wd_have[w][i] & 2))
            {
                state.wd_have[w][i] = 0;
            }
        }
    }
    for (int i = 0; i < wd_outfit_count(); ++i)
    {
        if (e.wd_outfit_add[i] && !state.wd_outfit_in[i])
        {
            state.wd_outfit_in[i] = true;
            --state.wd_slots_free[wd_outfit(i).who];
        }
    }
    for (int i = 0; i < state.money_count; ++i)
    {
        if (e.money_set[i])
        {
            state.money[i].value = e.money[i] > state.money[i].max ? state.money[i].max : e.money[i];
        }
    }
    if (e.health_set)
    {
        state.health = static_cast<float>(e.health);
    }
    if (e.armour_full)
    {
        state.armour = state.armour_max;
    }
    if (e.time_set)
    {
        state.hour = e.hour;
        state.minute = e.minute;
    }
    if (e.days > 0)
    {
        // the date the backend wrote: day + days, through the months (the save's month counts from 1 here)
        static const int kMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        for (int d = 0; d < e.days; ++d)
        {
            const bool leap = (state.year % 4 == 0 && state.year % 100 != 0) || state.year % 400 == 0;
            const int last = state.month == 2 && leap ? 29 : kMonthDays[(state.month + 11) % 12];
            if (++state.day > last)
            {
                state.day = 1;
                if (++state.month > 12) { state.month = 1; ++state.year; }
            }
        }
    }
    for (int c = 0; c < kGtaCheatCount; ++c)
    {
        if (e.cheat[c])
        {
            state.cheat_unlocked[c] = true;
        }
    }
    for (int i = 0; i < state.named_count; ++i)
    {
        for (int k = 0; k < state.named[i].nvals; ++k)
        {
            if (e.named_set[i][k])
            {
                state.named[i].v[k].value = e.named_value[i][k];
            }
        }
    }
    e = GtaEdits{};
}

// ---------------------------------------------------------------------------
// Snapshots
// ---------------------------------------------------------------------------

bool parse_snapshots(const char *body, int length, SnapshotList &out)
{
    out = SnapshotList{};
    const char *limit = body + length;
    if (find_text(body, limit, "\"error\":") || !read_bool(body, limit, "\"ok\":"))
    {
        return false;
    }
    out.ok = true;
    const char *at = find_array(body, limit, "\"snapshots\"");
    while (at && at < limit && out.count < kMaxSnapshots)
    {
        at = skip_space(at, limit);
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *close = find_text(at + 1, limit, "}");
        if (!close)
        {
            break;
        }
        Snapshot s{};
        read_string(at, close + 1, "\"label\":", s.label, sizeof s.label);
        read_uint(at, close + 1, "\"bytes\":", &s.bytes);
        read_uint(at, close + 1, "\"created\":", &s.created);
        if (read_string(at, close + 1, "\"id\":", s.id, sizeof s.id) && s.id[0])
        {
            out.items[out.count++] = s;
        }
        at = close + 1;
    }
    // Newest first.
    for (int a = 1; a < out.count; ++a)
    {
        for (int b = a; b > 0 && out.items[b].created > out.items[b - 1].created; --b)
        {
            Snapshot tmp = out.items[b];
            out.items[b] = out.items[b - 1];
            out.items[b - 1] = tmp;
        }
    }
    return true;
}

long long parse_iso_utc(const char *t)
{
    // YYYY-MM-DDTHH:MM:SS
    auto num = [&](int at, int len) {
        int v = 0;
        for (int i = 0; i < len; ++i)
        {
            const char c = t[at + i];
            if (c < '0' || c > '9')
            {
                return -1;
            }
            v = v * 10 + (c - '0');
        }
        return v;
    };
    if (text_length(t) < 19)
    {
        return 0;
    }
    const int y = num(0, 4), mo = num(5, 2), d = num(8, 2), h = num(11, 2), mi = num(14, 2), se = num(17, 2);
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || h < 0 || mi < 0 || se < 0)
    {
        return 0;
    }
    // days from civil (Howard Hinnant)
    const int yy = y - (mo <= 2);
    const int era = yy / 400;
    const int yoe = yy - era * 400;
    const int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long long days = static_cast<long long>(era) * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + se;
}

void merge_save_meta(SaveList &list, const char *body, int length, const char *uid)
{
    const char *limit = body + length;
    const char *at = find_array(body, limit, "\"saves\"");
    while (at && at < limit)
    {
        at = skip_space(at, limit);
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *close = find_text(at + 1, limit, "}");
        if (!close)
        {
            break;
        }
        char tid[16] = {0}, dir[96] = {0}, sub[96] = {0}, detail[96] = {0}, mtime[40] = {0};
        read_string(at, close + 1, "\"title_id\":", tid, sizeof tid);
        read_string(at, close + 1, "\"dir\":", dir, sizeof dir);
        read_string(at, close + 1, "\"subtitle\":", sub, sizeof sub);
        read_string(at, close + 1, "\"detail\":", detail, sizeof detail);
        read_string(at, close + 1, "\"mtime\":", mtime, sizeof mtime);
        for (int i = 0; i < list.count; ++i)
        {
            SaveEntry &e = list.items[i];
            const char *name = e.save_name;
            if (name[0] == 's' && name[1] == 'd' && name[2] == 'i' && name[3] == 'm' && name[4] == 'g' && name[5] == '_')
            {
                name += 6;
            }
            if (same_text(e.user_id, uid) && same_text(e.title_id, tid) && same_text(name, dir))
            {
                copy_text(e.subtitle, sizeof e.subtitle, sub);
                copy_text(e.detail, sizeof e.detail, detail);
                e.mtime = parse_iso_utc(mtime);
            }
        }
        at = close + 1;
    }
}

void format_when(char *out, int capacity, unsigned long long epoch)
{
    if (epoch == 0)
    {
        copy_text(out, capacity, "Unknown time");
        return;
    }
    static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const unsigned long long days = epoch / 86400ull;
    const unsigned seconds = static_cast<unsigned>(epoch % 86400ull);
    const unsigned long long z = days + 719468ull;
    const unsigned long long era = z / 146097ull;
    const unsigned long long doe = z - era * 146097ull;
    const unsigned long long yoe = (doe - doe / 1460ull + doe / 36524ull - doe / 146096ull) / 365ull;
    unsigned long long year = yoe + era * 400ull;
    const unsigned long long doy = doe - (365ull * yoe + yoe / 4ull - yoe / 100ull);
    const unsigned long long mp = (5ull * doy + 2ull) / 153ull;
    const unsigned day = static_cast<unsigned>(doy - (153ull * mp + 2ull) / 5ull + 1ull);
    const unsigned month = static_cast<unsigned>(mp < 10ull ? mp + 3ull : mp - 9ull);
    if (month <= 2u)
    {
        ++year;
    }
    unsigned hour = seconds / 3600u;
    const unsigned minute = (seconds % 3600u) / 60u;
    const bool pm = hour >= 12;
    hour %= 12;
    if (hour == 0)
    {
        hour = 12;
    }
    char *at = out;
    char *limit = out + capacity;
    at = append_text(at, limit, kMonths[(month - 1) % 12]);
    at = append_text(at, limit, " ");
    at = append_uint(at, limit, day);
    at = append_text(at, limit, ", ");
    at = append_uint(at, limit, year);
    at = append_text(at, limit, "  ");
    at = append_uint(at, limit, hour);
    at = append_text(at, limit, minute < 10 ? ":0" : ":");
    at = append_uint(at, limit, minute);
    append_text(at, limit, pm ? " PM UTC" : " AM UTC");
}

} // namespace se
