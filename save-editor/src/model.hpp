// Save Editor data model: saves, per-game catalog and the GTA VI editor state.
#pragma once

#include "garage.hpp"
#include "wardrobe.hpp"

namespace se
{
constexpr int kMaxSaves = 1024;    // every save on the console, all users, backups included
constexpr int kMaxGameSaves = 256; // the saves of one game
constexpr int kMaxGames = 128;
constexpr int kMaxMoney = 10;
constexpr int kMaxSnapshots = 32;
constexpr int kGtaCheatCount = 62;
constexpr int kStatPresetCount = 4;
constexpr int kMaxNamedStats = 100;
constexpr int kCmpParts = 25; // model.cpp kCmpPart: the Completion parts the app offers
constexpr int kSliders = 40, kSliderOpts = 24;
constexpr int kCarSlots = 48; // the mod slots one car model has (garage.mods.models[model]); the most seen is 33 // body sliders (inspect looks.sliders) and the amounts of one

struct Cheat
{
    const char *name;
    unsigned int unlock_id;
    unsigned int tracker_id;
};
const Cheat &gta_cheat(int index);

// One save folder reported by SaveMgr's /api/saves.
struct SaveEntry
{
    char title_id[16];
    char user_id[16]; // the console user whose save it is (hex)
    char title_name[96];
    char save_name[96];
    bool backup;
    bool usb;       // on a USB drive (PS5/FLAN-SAVES or PS5/SAVEDATA/GARLIC), not installed
    int list_index; // SaveMgr idx for /api/mount
    // From the system's savedata.db (via /api/save_meta), when available.
    char subtitle[96];
    char detail[96];
    char path[256];  // where Save Manager has it: tells apart exports of the same save on a USB drive
    char owner[16];  // a USB export: the user it was exported from, "" when not known
    long long mtime; // Unix seconds (UTC), 0 if unknown
};

struct SaveList
{
    bool online;
    SaveEntry items[kMaxSaves];
    int count;
};

enum class GameKind
{
    Unknown,
    Gta6,
    ReadyOrNot,
    DragonsDogma2
};

GameKind game_kind(const char *title_id);
bool game_editable(GameKind kind);

// Friendly presentation of a save folder name, e.g. SARC0000 -> Story Save 1.
struct SaveLabel
{
    bool visible;
    int order;
    char label[64];
};
SaveLabel save_label(const char *title_id, const char *save_name);

// A game with its visible saves, built from a SaveList.
struct Game
{
    char title_id[16];
    char title_name[96];
    GameKind kind;
    int saves[kMaxGameSaves]; // indices into SaveList::items
    char labels[kMaxGameSaves][64];
    int count;
};

int build_games(const SaveList &list, Game *games, int capacity);

// ---------------------------------------------------------------------------
// GTA VI
// ---------------------------------------------------------------------------

struct GtaMoney
{
    unsigned int inv;
    unsigned long long idx;
    char kind[16];
    unsigned long long value;
    unsigned long long max;
    unsigned long long max_stacks; // the bank's limit with extra 85,000 stacks, or pending's larger chunks (0 = none)
    unsigned long long spendable;  // the bank's money BuckMe can spend
    unsigned long long stuck;      // bank money in boxes the game can't spend (an old edit's)
    unsigned long long chunk;      // pending: the chunk size it is paid out in
    unsigned long long extra_limit;// bank: limit added by foreign boxes (repair takes them out)
    char tier[12];                 // bank: standard, silver, gold, black
};

struct StatPreset
{
    const char *label;
    const char *description;
    const char *base;
    const char *qualifier;
    unsigned int value;
};
const StatPreset &gta_stat_preset(int index);

struct GtaState
{
    bool ok;
    char error[160];
    char file[32]; // selected ASAV file reported by inspect, e.g. SARC0000

    GtaMoney money[kMaxMoney];
    int money_count;

    bool cheat_unlocked[kGtaCheatCount];
    char cheat_buttons[kGtaCheatCount][16]; // "URDLULDR": the phone code (Up opens the phone, hold L1+R1)

    struct AmmoRow
    {
        int inv;          // 0 Lucia, 1 Jason
        int idx;          // inventory row
        char type[24];
        long long value;
        long long full;   // known full load, or 9999 when not known
        long long max;
    } ammo[48];
    int ammo_count;

    bool world_ok;
    int hour, minute, second, day, month, year;
    float health, health_max;
    float armour, armour_max;

    // stat_present[preset][0]=Lucia, [1]=Jason
    bool stat_present[kStatPresetCount][2];

    // Time played (Lucia + Jason), milliseconds.
    bool play_known;
    long long play_ms;

    // Save Garage's named stats (via /api/gta6/named_stats).
    struct NamedStat
    {
        char id[32];
        int cat;          // progress, skills, time, earnings, wanted, records, trophies, gadgets
        char label[64];
        char unit[12];    // count, percent, ms, distance, money, flag
        long long cap;
        bool tested;
        char base[12];
        char qual[12];
        int nvals;
        struct
        {
            int owner;    // 0 game-wide, 1 Lucia, 2 Jason
            double value;
            bool is_bool;
            bool is_float;
            bool prot;    // money mirrors: changed through Money, not here
        } v[3];
    } named[kMaxNamedStats];
    int named_count;
    bool named_ok;

    // Map (inspect "map": fog of war + Region visited flags)
    bool map_ok;
    int map_regions, map_missing, map_visited, map_named_total;
    int leave_count;
    char leave_key[16][32];   // regions that can be left for the trophy
    char leave_name[16][48];
    int leave_default;        // index into leave_key, -1 none

    // Ammo types a character carries no row for (inspect "missingAmmo", Save Garage ammo.py).
    bool missing_ok;
    char missing_problem[2][32];
    int items_free[2];
    struct MissingAmmo
    {
        int who;          // 0 Lucia, 1 Jason
        char id[12];      // 8 hex digits
        char type[24];
        char label[48];
        int full;         // what it is added with
        bool special;     // full load not known; the most a save holds
        bool nonlethal;
    } missing[40];
    int missing_count;

    // Character looks (inspect "looks", Save Garage charlooks.py): what each character wears now.
    bool looks_ok;
    struct LookNow
    {
        bool known;
        char problem[64];  // "" when the look can be changed
        char now[64];      // a look id, "own" or "mixed"
        bool cache_missing;
        int tattoos;       // a look's tattoos on the character
    } looks[2];
    // Body sliders (inspect looks.sliders, Save Garage charlooks.py BODY SLIDERS): the game's body controls, one kit per amount
    struct BodySlider
    {
        unsigned id;                       // the control's layer
        char name[40];                     // "Weight: belly"
        int count;
        signed char amount[kSliderOpts];   // tenths: -10 .. 10
        unsigned kit[kSliderOpts];
    } sliders[kSliders];
    int slider_count;
    signed char shape_now[2][kSliders];    // the amount the save holds: an index into amount[], -1 none
    bool shape_any[2];                     // any body-control kit in the look records (Take Out Every Slider offered)
    // Guns (inspect "guns", Save Garage guns.py): what each character can add, owns, and the legendary finishes.
    struct GunEntry
    {
        unsigned id;
        char label[40];
        char kind[40];
        char type[20];
        unsigned char state; // 0 can add, 1 owned, 2 has its ammo only
        bool experimental, thrown, is_new;
    };
    struct LegendEntry
    {
        unsigned id, gun;
        char label[40];
        char gun_label[40];
        unsigned char state; // 0 add, 1 with its gun, 2 owned
    };
    // Character attributes (inspect player / levels / growth: player.py, levels.py, growth.py)
    bool attrs_ok;
    struct Attr
    {
        int meter;                // special ability meter, 0..100
        int skills;               // the lowest of the seven skill slots
        double profile;
        char tier[16];
        int level[3], level_max[3]; // muscle (strength), cardio, focus; -1 unknown
        int cap[4], cap_max[4];     // healthmax, staminamax, meleestaminamax, specialabilitymax; -1 unknown
    } attr[2];
    int skill_max;
    int relationship, relationship_cap;
    bool guns_ok;
    char guns_problem[2][32];
    GunEntry guns[2][96];
    int gun_count[2];
    LegendEntry legend[2][64];
    int legend_count[2];
    // World extras (inspect radio / news / contacts / teleport: radio.py, newsapp.py, phonecontacts.py, teleport.py)
    bool radio_ok, news_ok, contacts_ok, tp_ok;
    int radio_music, radio_talk, radio_vault;    // locked tracks; The Vault Radio 0 unknown, 1 locked, 2 unlocked
    int news_articles, news_unread;
    struct Contact
    {
        char id[12];
        char name[32];
        char phones[4];                          // j, l, n
    } contact_restore[32], contact_add[64];
    int contact_restore_count, contact_add_count;
    struct TpSpot
    {
        char id[24];
        char area[24];
        char label[56];
        bool save;                               // a save spot (else ground at a crime record)
    } tp_spot[128];
    int tp_spot_count;
    char tp_problem[32];
    char tp_character[8];
    // Completion (inspect "completion"): the 100% figure and each part's progress, done / total (-1 unknown)
    bool cmp_ok;
    double cmp_overall;
    int cmp_done[kCmpParts], cmp_total[kCmpParts]; // cmp_done -2: the part isn't offered for this save (hidden)
    bool cmp_rr_gold;     // rangeRewards: every shooting range course already reads gold
    char cmp_tracks[160]; // trackRaces: the ids of the tracks it can still write, quoted and comma-separated
    // Garage (inspect "garage", garage.py): the cars the save has, its garage spots and properties
    bool gar_ok;
    char gar_problem[48];
    int gar_free_spots, gar_max_vehicles;
    struct GarVehicle
    {
        char label[48];
        char ident[24];     // "<SaveKey hex>" or "guid:<16 hex>": garage.py's remove target
        char where[12];     // garage, storage, exclusive, impound, street, ...
        char spot[24];
        char owner[8];
        bool tracked;
        int model;          // garage.hpp model index, or -1
        // mods (garage._mods_view / _finish_view, EXPERIMENTAL): against the catalogue's model (gar_cat)
        unsigned key;               // SaveKey, 0 for a car without one
        int cat_model;              // index into the catalogue's models, or -1
        bool mod_edit;              // the mods can be changed (a parked car)
        char mod_why[24];
        unsigned char mod_has[kCarSlots]; // per slot of the model: 0 not read, 1 nothing fitted, 2 mod_part fitted
        unsigned char mod_locked[kCarSlots];
        unsigned mod_part[kCarSlots];
        bool fin_edit;              // the paint finish can be changed
        char fin_why[24];
        unsigned fin_item;          // the finish it has, 0 for none read
    } gar_vehicle[kGarMaxVehicles];
    int gar_vehicle_count;
    int gar_cat;                        // the mod catalogue this state was read with (gar_cat()), -1 none
    bool gar_prop_owned[kGarMaxProps];  // garage.hpp property index
    bool gar_prop_known[kGarMaxProps];  // listed by the save's inspect
    bool gar_edition_owned[kGarMaxEditions];
    // Wardrobe (inspect "wardrobe": items.py / removeclothes.py / outfits.py), against the wardrobe.hpp catalogue
    bool wd_ok;
    char wd_problem[2][32];
    unsigned char wd_have[2][kWdMaxGarments]; // bit 1 owned, bit 2 can be taken back out
    int wd_items_free[2];
    int wd_slots_free[2];                     // empty saved-outfit slots the Wardrobe lists
    bool wd_outfit_in[kWdMaxOutfits];         // a bundled outfit already in one of the character's slots
    struct WdShopRow
    {
        unsigned id, slot;
        int kind;                             // wardrobe.hpp WdCosmetic kinds
    } wd_shop[2][48];                         // the shop cosmetics each character owns (items.remove can take out)
    int wd_shop_count[2];
    // the kept copy of each character's own look (inspect looks.characters[].own), when they wear it now
    char own_copy[2][12288];
    int own_copy_len[2];
};
bool parse_named_stats(const char *body, int length, GtaState &out);

bool gta_parse_inspect(const char *body, int length, GtaState &out);

// What the user changed, applied in one /api/gta6/apply request.
struct GtaEdits
{
    unsigned long long money[kMaxMoney]; // new value per money item
    bool money_set[kMaxMoney];
    bool money_stacks[kMaxMoney];         // allow the extra stacks / larger chunks (experimental)
    bool money_repair[kMaxMoney];         // bank: fix the BuckMe limit (take foreign boxes out)
    bool health_set;
    int health;
    bool armour_full;
    bool time_set;
    int hour, minute;
    int days; // World: the clock moved this many days forward (0 to 30)
    bool ammo_refill;
    bool consumables_all;
    bool max_stats;
    bool stat_preset[kStatPresetCount];
    bool cheat[kGtaCheatCount];
    bool story_flag;
    bool named_set[kMaxNamedStats][3];
    double named_value[kMaxNamedStats][3];
    bool ammo_set[48];
    long long ammo_value[48];
    bool map_reveal;
    int map_leave1; // 0 = reveal everything; k = leave GtaState::leave_key[k - 1] for the trophy
    bool missing_add[40]; // add GtaState::missing[i]
    // a look to write per character (looks_ui.hpp LookInfo ids; parts are kPart* bits)
    bool look_set[2];
    char look_id[2][64];
    int look_parts[2];
    bool look_own_skin[2];
    const char *look_restore[2]; // the kept copy to put back exactly (overrides look_id), or null
    signed char shape_pick[2][kSliders]; // body sliders: 0 untouched, 1 take the control's kit out, k + 2 amount k
    bool shape_reset[2];                 // every body-slider kit taken out (alone, without a look)
    bool gun_add[2][96];          // GtaState::guns[who][i] to add
    bool legend_add[2][64];       // GtaState::legend[who][i] to add
    bool meter_full[2];
    bool skills_set[2];
    int skills[2];
    bool level_set[2][3];
    int level[2][3];
    bool cap_set[2][4];
    int cap[2][4];
    bool guns_finishes;           // every finish and extra part under the guns they have (variants + mods, both)
    bool guns_complete;           // everything: every gun, finish, part, discovered (guns.py 'complete')
    unsigned char wd_flip[2][kWdMaxGarments]; // 1: add a garment the character doesn't own, or take an owned one out
    bool wd_all[2];               // every catalogue garment (items.clothing_choice)
    bool wd_story, wd_watches;    // ... with the story garments / the luxury watches too
    bool wd_outfit_add[kWdMaxOutfits];
    bool wd_shop_remove[2][48];
    int nail_keep[2];             // Lucia's manicure / pedicure: 0 unchanged, -1 natural (none), k + 1 keep GtaState::wd_shop[0][k]
    bool cmp_part[kCmpParts];
    struct RawEdit
    {
        char section[12];
        char path[1024];      // a JSON array of keys and indexes
        char old[72];         // the value's raw text when it was read
        char value[136];      // the new value as JSON: a number, true or false, or "text"
        char label[64];
        char id[24];          // other games: the universal editor's id of the value
    } raw[24];
    int raw_count;
    int radio_unlock;             // 0 no, 1 music, 2 music and talk
    bool radio_vault, news_read;
    bool contact_restore[32], contact_add[64];
    int tp_spot;                  // 0 none, k + 1: GtaState::tp_spot[k]
    bool gar_add[kGarMaxModels];
    bool gar_edition_add[kGarMaxEditions];
    bool gar_give[kGarMaxProps];
    bool gar_remove[kGarMaxVehicles];
    unsigned char mod_set[kGarMaxVehicles][kCarSlots]; // 0 untouched, 1 nothing fitted, 2 mod_pick fitted
    unsigned mod_pick[kGarMaxVehicles][kCarSlots];
    unsigned fin_pick[kGarMaxVehicles];               // a paint finish item, 0 untouched
};
// Garage: cars picked to add, spots they may still use (free + the given properties'), and whether experimental is needed
// The Completion parts: label, description and whether Save Garage marks it experimental
struct CmpPartInfo
{
    const char *label, *desc;
    bool experimental;
};
const CmpPartInfo &cmp_part_info(int i);
int gar_adds(const GtaState &state, const GtaEdits &edits);
int world_extra_count(const GtaState &state, const GtaEdits &edits); // radio, news, contacts, teleport changes
int gar_spots(const GtaState &state, const GtaEdits &edits);
bool gar_experimental(const GtaState &state, const GtaEdits &edits);
int wd_selected(const GtaState &state, const GtaEdits &edits, int who, int *adds, int *removes);
int wd_outfits_selected(const GtaState &state, const GtaEdits &edits, int who);
bool nail_changed(const GtaState &state, const GtaEdits &edits, int kind); // 0 manicure, 1 pedicure

int gta_count_edits(const GtaState &state, const GtaEdits &edits);
// Builds the apply body; returns false if nothing to apply.
bool gta_build_apply(const GtaState &state, const GtaEdits &edits, char *out, int capacity);
// After a successful apply, fold the edits into the state and clear them.
void gta_commit(GtaState &state, GtaEdits &edits);
bool shape_changes(const GtaState &state, const GtaEdits &e, int who, int k); // a body-slider pick that changes the save

bool money_editable(const GtaMoney &item);
void money_label(const GtaState &state, int index, char *out, int capacity);
void format_money(char *out, int capacity, unsigned long long value);

// ---------------------------------------------------------------------------
// Backups (SaveMgr GTA VI snapshots)
// ---------------------------------------------------------------------------

struct Snapshot
{
    char id[64];
    char label[64];
    unsigned long long created;
    unsigned long long bytes;
};

struct SnapshotList
{
    bool ok;
    Snapshot items[kMaxSnapshots];
    int count;
};

bool parse_snapshots(const char *body, int length, SnapshotList &out);
// "2026-12-25T18:27:28.00Z" -> Unix seconds (0 on failure).
long long parse_iso_utc(const char *text);
// Fills a SaveList's subtitle/detail/mtime from a /api/save_meta body.
// uid: the console user the metadata belongs to (only that user's saves take it)
void merge_save_meta(SaveList &list, const char *body, int length, const char *uid);
void format_when(char *out, int capacity, unsigned long long epoch);

// The mod shop's catalogue for the save's own car models (inspect garage.mods + paintFinishes). Too big for GtaState
// (the worker parses on a 512 KB stack), so two copies live outside it: the worker fills the one the screen isn't using.
constexpr int kCatSlots = 96, kCatModels = 64, kCatModelSlots = 2048, kCatWords = 131072, kCatNames = 16384;
struct GarModCat
{
    int slot_count;
    char slot_name[kCatSlots][32];
    char slot_label[kCatSlots][40];
    bool slot_new[kCatSlots];
    int model_count;
    unsigned model[kCatModels];
    int model_first[kCatModels], model_slots[kCatModels]; // into ms[]
    struct ModelSlot
    {
        short slot;                 // into slot_name[]
        bool nullable;
        int first, count;           // options, in word[]
        int stock_first, stock_count;
    } ms[kCatModelSlots];
    int ms_count;
    unsigned word[kCatWords];
    int word_count;
    unsigned name_word[kCatNames];
    int name_at[kCatNames], group_at[kCatNames]; // into pool, -1 none
    int name_count;
    char pool[393216];
    int pool_used;
    struct Finish
    {
        unsigned item;
        char name[48];
        bool shift;
        bool flakes;   // metal flakes in the paint
        float film;    // a colour shift's strength (0 none)
    } fin[64];
    int fin_count;
};
const GarModCat *gar_cat(const GtaState &state); // null when the save's inspect had no catalogue
void gar_cat_live(int index);                     // the copy the screen uses (call before starting a job)
const char *gar_part_name(const GarModCat &c, unsigned word, bool group); // null when the catalogue doesn't name it
int gar_mod_changes(const GtaState &state, const GtaEdits &e, int vehicle); // slots and finish that change
} // namespace se
