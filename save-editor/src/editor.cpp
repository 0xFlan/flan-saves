// Save Editor UI. Layout and styling follow the PS5 Settings screens via
// ps5ui; this file owns navigation, the editor model and the screens.

#include "editor.hpp"
#include "body3d.hpp"
#include "car3d.hpp"
#include "looks_ui.hpp"
#include "picker_ui.hpp"
#include "titles.hpp"
#include "../../ui/ps5ui_keyboard.hpp"
#include "util.hpp"
#include "tr.hpp"

using namespace ps5ui;

namespace se
{
namespace
{
// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

enum class Page
{
    Home,
    Editor
};

enum class Column
{
    Nav,
    Pane,
    Footer
};

enum class Modal
{
    None,
    Busy,
    Number,
    Choice,
    Dialog
};

enum class RowKind
{
    Info,    // text only, not focusable
    Open,    // opens something (save, retry)
    Toggle,  // on/off
    Number,  // opens the digit editor
    Choice,  // opens a dropdown
    Slider,  // Left / Right step through the amounts
    Backup,  // restore a snapshot
    Header   // section title (not focusable)
};

enum class RowId
{
    None,
    Save,       // index = position in game
    Retry,
    Money,      // index = money item
    Health,
    Armour,
    Time,
    Ammo,
    Consumables,
    MaxStats,
    StatPreset, // index = preset
    StoryFlag,
    Cheat,      // index = cheat
    Backup,     // index = snapshot
    NamedStat,  // index = stat * 4 + value slot
    Days,
    MapReveal,
    MapLeave,
    AmmoRow,    // index = GtaState::ammo row
    MissingAmmo,// index = GtaState::missing row
    Look,       // index = character: opens the looks browser
    LookOwn,    // index = character: put the own look back
    Shape,      // index = character * kSliders + slider: a body slider
    ShapeReset, // index = character: every body slider taken out
    MoneyStacks,// index = money item
    MoneyRepair,// index = money item
    GenField,   // index = GenericState field (other games)
    GunsPicker, // index 0 guns, 1 legendary finishes: opens the catalog browser
    GunsFinishes,
    GunsComplete,
    AttrSkills, // index = character
    AttrMeter,  // index = character
    AttrLevel,  // index = character * 3 + level (strength, cardio, focus)
    AttrCap,    // index = character * 4 + capacity (health, stamina, melee stamina, focus)
    WdBrowse,   // index = character: the garment browser
    WdAll,      // index = character: every catalogue garment
    WdOutfits,  // index = character: the saved outfits browser
    WdStory,
    WdWatches,
    WdSalon,    // Lucia's nail polish: keep one or none
    WdShop,     // index = character: the shop cosmetics to take out
    GarVehicles, // the cars the save has: switch off to take one out
    GarMods,     // a parked car's mods and paint finish (garage.py MODS, PAINT FINISH)
    GarAdd,      // the model catalogue
    GarProps,    // properties to give
    CmpPart,     // index = Completion part (model.hpp cmp_part_info)
    RadioMusic,
    RadioTalk,
    RadioVault,
    NewsRead,
    Contacts,    // the phone contacts browser
    Teleport,    // the load-in spots browser
    RawBrowse,   // the raw save browser
    RawValue     // a number in the raw save browser (the number dialog)
};

enum class Category
{
    Money,
    Health,
    Body,       // skills, the special ability meter, strength / cardio / focus and capacities
    Items,
    Looks,
    BodyShape,  // the body sliders (charlooks.py BODY SLIDERS)
    Wardrobe,
    Garage,
    Completion,
    SaveData,
    Group,      // other games: one of the module's value groups (category_group)
    Stats,
    Cheats,
    Time,
    Backups,
    About
};

struct Row
{
    RowKind kind;
    RowId id;
    int index;
    char label[96];
    char sublabel[96]; // dim text after the label (e.g. the game's own save subtitle)
    char code[16];     // D-pad code drawn after the description (cheats)
    char value[64];
    char desc[240];
    bool enabled;
    bool edited;
    bool on;
};

enum class DialogAction
{
    None,
    Discard,
    Restore,
    Dismiss,
    Transfer, // runs g_pending
    SaveLog,  // the support log
    RunJob,   // runs g_pending (g_pending_busy says what it's doing)
    PcCheck   // Back Up Everything to a Computer: look for connected computers again
};

constexpr int kMaxRows = 320;
constexpr float kPaneBottomHome = 1040.0f;
constexpr float kPaneBottomEditor = 962.0f;
constexpr float kFooterY = 988.0f;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

struct State
{
    Platform platform{};
    float time = 0.0f;

    // Home
    SaveList saves{};
    Game games[kMaxGames]{};
    int game_count = 0;
    bool loaded = false;
    bool offline = false;
    bool loading = false;
    float retry_timer = 0.0f;
    int home_nav = 0;
    int home_pane = 0;

    // Editor
    Page page = Page::Home;
    int open_game;
    int open_save; // index into Game::saves
    GtaState gta{};
    GtaEdits edits{};
    GenericState gen{};      // other games (Ready or Not, Dragon's Dogma 2, ...)
    GenericEdits gen_edits{};
    SnapshotList snapshots{};
    Category categories[24]{};
    int category_group[24]{};
    int category_count = 0;
    int editor_nav = 0;
    int editor_pane = 0;

    Column column = Column::Nav;

    // Rows of the current pane (rebuilt each frame)
    Row rows[kMaxRows]{};
    int row_count = 0;
    int pane_key; // identity of the pane content for animation resets

    // Animation
    float focus_x = 0, focus_y = 0, focus_w = 0, focus_h = 0;
    bool focus_valid = false;
    float press = 0.0f;
    float scroll = 0.0f;
    float scroll_target = 0.0f;
    float nav_scroll = 0.0f; // the category column scrolls when it holds more than fits
    float nav_scroll_target = 0.0f;
    float expand[kMaxRows]{};
    float knob[kMaxRows]{};
    float page_t;
    float modal_t = 0.0f;

    // Modals
    Modal modal = Modal::None;
    JobKind running = JobKind::None;
    char busy_text[96]{};

    // Number editor
    RowId number_id = RowId::None;
    int number_index = 0;
    char number_label[64]{};
    char number_unit[16]{};
    bool number_money = false;
    unsigned long long number_initial = 0;
    unsigned long long number_value = 0, number_min = 0, number_max = 0;
    int number_digit = 0; // power of ten under the cursor
    int number_digits = 1;
    float number_anchor_y;

    // Choice dropdown
    char choice_labels[16][48]{};
    int choice_count = 0;
    int choice_current = 0;
    int choice_focus = 0;
    float choice_anchor_y;

    // Dialog
    char dialog_title[96]{};
    char dialog_text[640]{}; // translated texts run longer
    char dialog_buttons[3][32]{};
    int dialog_button_count = 0;
    int dialog_focus = 0;
    DialogAction dialog_action = DialogAction::None;
    int dialog_index;

    // Toast
    char toast[96]{};
    float toast_t = 0.0f;

    // Hours played per save, learned when a save is opened (persisted).
    struct Hours
    {
        char title_id[16];
        char dir[96];
        long long mtime; // save time it belongs to; 0 = refresh on next list load
        long long play_ms;
    } hours[kMaxSaves];
    int hours_count;
    bool refresh_after; // reload the save list (new save times) once idle

    // The kept copy of each character's own look for the open save (exact put-back), from the save or the app folder.
    char kept[2][12288];
    int kept_len[2];
};

State g;

// ---- slot notes: the owner's own note on a save (notes.txt in the app folder: title \t save \t note) ----
struct SlotNote
{
    char title_id[16];
    char save[96];
    char note[96];
};
SlotNote g_notes[64];
int g_note_count = 0;
bool g_notes_loaded = false;
Keyboard g_note_kb;
Keyboard g_id_kb;           // an Account ID or Title ID typed in from Save Options
UserList g_users{};         // the console's users, from the last save list load
// a console user's name, from the user ID (hex) of a save
const char *user_name_of(const char *uid)
{
    for (int i = 0; i < g_users.count; ++i)
        if (same_text(g_users.items[i].id, uid) && g_users.items[i].name[0]) return g_users.items[i].name;
    return uid[0] ? uid : "Unknown user";
}
Job g_pending{};            // the Save Options job waiting for its confirm dialog
bool g_modal_reopened = false; // a choice opened another modal; keep it
enum class ChoiceMode { None, SaveOptions, UsbOptions, Account, Install, Region, HomeOptions, InstallAll, BringSource, TrashList, ReplacedList, BackupWhere, Computers, PcImportUser };
ChoiceMode g_choice_mode = ChoiceMode::None;
ChoiceMode g_id_mode = ChoiceMode::None;
int g_opt_save = -1;        // SaveList index of the save Save Options was opened on
char g_region_tids[16][16];
Keyboard g_text_kb;          // a text value: a generic string field, or a Save Data text
int g_text_field = -1;       // the generic field it edits
int g_text_raw = -1;         // or the Save Data item
int g_note_row = -1; // home pane row being noted

void notes_load()
{
    g_notes_loaded = true;
    g_note_count = 0;
    static char buf[64 * 220];
    const int n = file_read("notes.txt", buf, static_cast<int>(sizeof buf) - 1);
    if (n <= 0)
    {
        return;
    }
    buf[n] = '\0';
    char *line = buf;
    while (*line && g_note_count < 64)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            ++end;
        }
        const char next = *end;
        *end = '\0';
        char *t1 = line, *t2 = line;
        while (*t2 && *t2 != '\t') ++t2;
        if (*t2)
        {
            *t2++ = '\0';
            char *t3 = t2;
            while (*t3 && *t3 != '\t') ++t3;
            if (*t3)
            {
                *t3++ = '\0';
                SlotNote &sn = g_notes[g_note_count++];
                copy_text(sn.title_id, sizeof sn.title_id, t1);
                copy_text(sn.save, sizeof sn.save, t2);
                copy_text(sn.note, sizeof sn.note, t3);
            }
        }
        line = next ? end + 1 : end;
    }
}

// a note belongs to one user's save: "<user>/<save>" ("usb/<save>" on a USB drive); a note from before has the save
// name alone and shows on that save for every user until it is changed
void note_key(const SaveEntry &e, char *out, int cap)
{
    append_text(append_text(append_text(out, out + cap, e.usb ? "usb" : e.user_id), out + cap, "/"), out + cap, e.save_name);
}

int note_index(const SaveEntry &e)
{
    if (!g_notes_loaded)
    {
        notes_load();
    }
    char key[96];
    note_key(e, key, sizeof key);
    int legacy = -1;
    for (int i = 0; i < g_note_count; ++i)
    {
        if (!same_text(g_notes[i].title_id, e.title_id)) continue;
        if (same_text(g_notes[i].save, key)) return i;
        if (legacy < 0 && !e.usb && same_text(g_notes[i].save, e.save_name)) legacy = i;
    }
    return legacy;
}

const char *note_for(const SaveEntry &e)
{
    const int i = note_index(e);
    return i >= 0 ? g_notes[i].note : "";
}

void note_set(const SaveEntry &e, const char *text)
{
    int at = note_index(e);
    if (!text[0])
    {
        if (at >= 0)
        {
            g_notes[at] = g_notes[--g_note_count];
        }
    }
    else
    {
        if (at < 0 && g_note_count < 64)
        {
            at = g_note_count++;
        }
        if (at >= 0)
        {
            copy_text(g_notes[at].title_id, sizeof g_notes[at].title_id, e.title_id);
            note_key(e, g_notes[at].save, sizeof g_notes[at].save);
            char clean[96];
            int k = 0;
            for (const char *p = text; *p && k < 95; ++p)
            {
                clean[k++] = (*p == '\t' || *p == '\n') ? ' ' : *p;
            }
            clean[k] = '\0';
            copy_text(g_notes[at].note, sizeof g_notes[at].note, clean);
        }
    }
    static char buf[64 * 220];
    char *w = buf;
    for (int i = 0; i < g_note_count; ++i)
    {
        w = append_text(w, buf + sizeof buf, g_notes[i].title_id);
        w = append_text(w, buf + sizeof buf, "\t");
        w = append_text(w, buf + sizeof buf, g_notes[i].save);
        w = append_text(w, buf + sizeof buf, "\t");
        w = append_text(w, buf + sizeof buf, g_notes[i].note);
        w = append_text(w, buf + sizeof buf, "\n");
    }
    file_write("notes.txt", buf, static_cast<int>(w - buf));
}

// Drawing offsets for the page transition.
float g_dx = 0.0f;
float g_alpha = 1.0f;
inline float X(float x) { return x + g_dx; }
inline Color A(Color c) { return with_alpha(c, g_alpha); }

const char *const kTimeLabels[] = {"Morning", "Noon", "Evening", "Night", "Midnight"};
const int kTimeHours[] = {8, 12, 18, 21, 0};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

void play(Cue cue)
{
    if (g.platform.play)
    {
        g.platform.play(cue);
    }
}

// hint_bar with the labels in the console's language
void hint_bar_tr(Surface &s, float right, float baseline, const Hint *hints, int count)
{
    Hint t[8];
    if (count > 8) count = 8;
    for (int i = 0; i < count; ++i) t[i] = Hint{hints[i].glyph, tr(hints[i].label)};
    hint_bar(s, right, baseline, t, count);
}

void toast(const char *text)
{
    copy_text(g.toast, sizeof g.toast, tr(text));
    g.toast_t = 2.6f;
}

void fmt_days(char *out, int capacity, int days)
{
    if (days <= 0) { copy_text(out, capacity, "Same Day"); return; }
    char *at = append_uint(out, out + capacity, static_cast<unsigned long long>(days));
    append_text(at, out + capacity, days == 1 ? " Day Later" : " Days Later");
}

void fmt_time(char *out, int capacity, int hour, int minute)
{
    char *at = out;
    char *limit = out + capacity;
    if (hour < 10)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, static_cast<unsigned long long>(hour));
    at = append_text(at, limit, minute < 10 ? ":0" : ":");
    append_uint(at, limit, static_cast<unsigned long long>(minute));
}

void fmt_number(char *out, int capacity, unsigned long long value)
{
    append_comma_uint(out, out + capacity, value);
}

const char *const kStatSections[8] = {"Progress", "Skills", "Time and Travel", "Earnings",
                                      "Wanted Level", "Combat and Records", "Trophy Counters", "Gadgets"};

// A named stat value in its natural unit: 1,234 / 58.9% / 43 h 12 min / 1,234.5 km / $1,234.
void fmt_stat(char *out, int capacity, const char *unit, double v)
{
    char *at = out;
    char *limit = out + capacity;
    out[0] = '\0';
    if (v < 0)
    {
        v = 0;
    }
    if (same_text(unit, "percent"))
    {
        const long long tenths = static_cast<long long>(v * 10.0 + 0.5);
        at = append_uint(at, limit, static_cast<unsigned long long>(tenths / 10));
        at = append_text(at, limit, ".");
        at = append_uint(at, limit, static_cast<unsigned long long>(tenths % 10));
        append_text(at, limit, "%");
    }
    else if (same_text(unit, "ms"))
    {
        const long long minutes = static_cast<long long>(v / 60000.0 + 0.5);
        at = append_comma_uint(at, limit, static_cast<unsigned long long>(minutes / 60));
        at = append_text(at, limit, " h ");
        at = append_uint(at, limit, static_cast<unsigned long long>(minutes % 60));
        append_text(at, limit, " min");
    }
    else if (same_text(unit, "distance"))
    {
        const long long tenths = static_cast<long long>(v / 100.0 + 0.5);
        at = append_comma_uint(at, limit, static_cast<unsigned long long>(tenths / 10));
        at = append_text(at, limit, ".");
        at = append_uint(at, limit, static_cast<unsigned long long>(tenths % 10));
        append_text(at, limit, " km");
    }
    else if (same_text(unit, "money"))
    {
        at = append_text(at, limit, "$");
        append_comma_uint(at, limit, static_cast<unsigned long long>(v + 0.5));
    }
    else
    {
        append_comma_uint(at, limit, static_cast<unsigned long long>(v + 0.5));
    }
}

// Editor scale for a unit: the number editor works in hours, km, % or plain counts.
double stat_scale(const char *unit)
{
    if (same_text(unit, "ms"))
    {
        return 3600000.0;
    }
    if (same_text(unit, "distance"))
    {
        return 1000.0;
    }
    return 1.0;
}

double named_value(int i, int k)
{
    return g.edits.named_set[i][k] ? g.edits.named_value[i][k] : g.gta.named[i].v[k].value;
}

const char *strip_sdimg(const char *name)
{
    return (name[0] == 's' && name[1] == 'd' && name[2] == 'i' && name[3] == 'm' && name[4] == 'g' &&
            name[5] == '_') ? name + 6 : name;
}

// Short and long local date strings: "Dec 25, 6:27 PM" / "Dec 25, 2026 at 6:27 PM".
void fmt_date(char *out, int capacity, long long utc, bool with_year)
{
    out[0] = '\0';
    if (utc <= 0)
    {
        return;
    }
    const long long t = to_local_time(utc);
    static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const long long days = t / 86400;
    const int secs = static_cast<int>(t % 86400);
    const long long z = days + 719468;
    const long long era = z / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long year = yoe + era * 400;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const int day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    if (month <= 2)
    {
        ++year;
    }
    int hour = secs / 3600;
    const int minute = (secs % 3600) / 60;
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
    at = append_uint(at, limit, static_cast<unsigned long long>(day));
    if (with_year)
    {
        at = append_text(at, limit, ", ");
        at = append_uint(at, limit, static_cast<unsigned long long>(year));
        at = append_text(at, limit, " at ");
    }
    else
    {
        at = append_text(at, limit, ", ");
    }
    at = append_uint(at, limit, static_cast<unsigned long long>(hour));
    at = append_text(at, limit, minute < 10 ? ":0" : ":");
    at = append_uint(at, limit, static_cast<unsigned long long>(minute));
    append_text(at, limit, pm ? " PM" : " AM");
}

// "43.5 hours played"
void fmt_hours(char *out, int capacity, long long ms)
{
    const long long tenths = (ms + 180000) / 360000; // round to 0.1 h
    char *at = append_uint(out, out + capacity, static_cast<unsigned long long>(tenths / 10));
    at = append_text(at, out + capacity, ".");
    at = append_uint(at, out + capacity, static_cast<unsigned long long>(tenths % 10));
    append_text(at, out + capacity, tenths == 10 ? " hour played" : " hours played");
}

void hours_load()
{
    static char buffer[32768];
    const int n = cache_read(buffer, sizeof buffer - 1);
    g.hours_count = 0;
    if (n <= 0)
    {
        return;
    }
    buffer[n] = '\0';
    // lines: title_id|dir|mtime|play_ms
    char *line = buffer;
    while (*line && g.hours_count < kMaxSaves)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            ++end;
        }
        const char saved = *end;
        *end = '\0';
        char *f[4] = {line, nullptr, nullptr, nullptr};
        int k = 1;
        for (char *c = line; *c && k < 4; ++c)
        {
            if (*c == '|')
            {
                *c = '\0';
                f[k++] = c + 1;
            }
        }
        if (k == 4)
        {
            auto &h = g.hours[g.hours_count++];
            copy_text(h.title_id, sizeof h.title_id, f[0]);
            copy_text(h.dir, sizeof h.dir, f[1]);
            unsigned long long mt = 0, ms = 0;
            for (char *c = f[2]; *c >= '0' && *c <= '9'; ++c) mt = mt * 10 + static_cast<unsigned>(*c - '0');
            for (char *c = f[3]; *c >= '0' && *c <= '9'; ++c) ms = ms * 10 + static_cast<unsigned>(*c - '0');
            h.mtime = static_cast<long long>(mt);
            h.play_ms = static_cast<long long>(ms);
        }
        if (!saved)
        {
            break;
        }
        line = end + 1;
    }
}

void hours_save()
{
    static char buffer[32768];
    char *at = buffer;
    char *limit = buffer + sizeof buffer;
    for (int i = 0; i < g.hours_count; ++i)
    {
        const auto &h = g.hours[i];
        if (limit - at < 160) break; // whole lines only (title, dir, two numbers)
        at = append_text(at, limit, h.title_id);
        at = append_text(at, limit, "|");
        at = append_text(at, limit, h.dir);
        at = append_text(at, limit, "|");
        at = append_uint(at, limit, static_cast<unsigned long long>(h.mtime));
        at = append_text(at, limit, "|");
        at = append_uint(at, limit, static_cast<unsigned long long>(h.play_ms));
        at = append_text(at, limit, "\n");
    }
    cache_write(buffer, static_cast<int>(at - buffer));
}

// Hours belong to one user's save: "<user>/<dir>"; hours learned before have the dir alone.
int hours_slot(const SaveEntry &e)
{
    const char *dir = strip_sdimg(e.save_name);
    char key[96];
    append_text(append_text(append_text(key, key + sizeof key, e.usb ? "usb" : e.user_id), key + sizeof key, "/"),
                key + sizeof key, dir);
    int legacy = -1;
    for (int i = 0; i < g.hours_count; ++i)
    {
        if (!same_text(g.hours[i].title_id, e.title_id)) continue;
        if (same_text(g.hours[i].dir, key)) return i;
        if (legacy < 0 && !e.usb && same_text(g.hours[i].dir, dir)) legacy = i;
    }
    return legacy;
}

// Hours known for a save at its current save time (or -1).
long long hours_for(const SaveEntry &e)
{
    const int i = hours_slot(e);
    if (i >= 0 && (g.hours[i].mtime == e.mtime || g.hours[i].mtime == 0)) return g.hours[i].play_ms;
    return -1;
}

void hours_store(const SaveEntry &e, long long mtime, long long play_ms)
{
    int slot = hours_slot(e);
    if (slot < 0 && g.hours_count < kMaxSaves)
    {
        slot = g.hours_count++;
    }
    if (slot < 0)
    {
        return;
    }
    auto &h = g.hours[slot];
    copy_text(h.title_id, sizeof h.title_id, e.title_id);
    h.dir[0] = 0;
    append_text(append_text(append_text(h.dir, h.dir + sizeof h.dir, e.usb ? "usb" : e.user_id), h.dir + sizeof h.dir, "/"),
                h.dir + sizeof h.dir, strip_sdimg(e.save_name));
    h.mtime = mtime;
    h.play_ms = play_ms;
    hours_save();
}

Game *open_game()
{
    return g.open_game >= 0 && g.open_game < g.game_count ? &g.games[g.open_game] : nullptr;
}

const char *open_save_label()
{
    Game *game = open_game();
    return game && g.open_save >= 0 && g.open_save < game->count ? game->labels[g.open_save] : "";
}

int open_list_index()
{
    Game *game = open_game();
    if (!game || g.open_save < 0 || g.open_save >= game->count)
    {
        return -1;
    }
    return g.saves.items[game->saves[g.open_save]].list_index;
}

// the open save for a job: its place in the list, and "TITLE/save" so Save Manager can check it is still that save
void job_for_open_save(Job &job)
{
    job.list_index = open_list_index();
    job.expect[0] = 0;
    Game *game = open_game();
    if (job.list_index < 0 || !game) return;
    const SaveEntry &e = g.saves.items[game->saves[g.open_save]];
    append_text(append_text(append_text(job.expect, job.expect + sizeof job.expect, e.title_id), job.expect + sizeof job.expect, "/"),
                job.expect + sizeof job.expect, e.save_name);
}

int change_count()
{
    if (g.page != Page::Editor || !open_game())
    {
        return 0;
    }
    if (open_game()->kind != GameKind::Gta6)
    {
        return (g.gen.ok ? generic_count(g.gen, g.gen_edits) : 0) + g.edits.raw_count;
    }
    return gta_count_edits(g.gta, g.edits);
}

// ---- drafts: unsaved changes kept per save (until it is saved, discarded or changed in the game) ----
struct DraftHeader
{
    char magic[4];
    unsigned size;
    long long mtime;
    unsigned char restore[2];
};

bool save_file_key(const char *prefix, char *name, int capacity)
{
    Game *game = open_game();
    if (!game || g.open_save < 0)
    {
        return false;
    }
    const SaveEntry &e = g.saves.items[game->saves[g.open_save]];
    char *at = append_text(name, name + capacity, prefix);
    at = append_text(at, name + capacity, e.title_id);
    at = append_text(at, name + capacity, "-");
    for (const char *p = e.save_name; *p && at < name + capacity - 24; ++p)
    {
        const char c = *p;
        *at++ = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) ? c : '_';
    }
    *at = '\0';
    return true;
}

long long open_save_mtime()
{
    Game *game = open_game();
    return game && g.open_save >= 0 ? g.saves.items[game->saves[g.open_save]].mtime : 0;
}

void draft_clear()
{
    char name[160];
    if (save_file_key("draft-", name, sizeof name))
    {
        append_text(name + text_length(name), name + sizeof name, ".bin");
        file_write(name, "", 0);
    }
}

void draft_save()
{
    char name[160];
    if (!save_file_key("draft-", name, sizeof name))
    {
        return;
    }
    append_text(name + text_length(name), name + sizeof name, ".bin");
    static char buf[sizeof(DraftHeader) + sizeof(GtaEdits)];
    DraftHeader h{{'F', 'S', 'D', '1'}, static_cast<unsigned>(sizeof(GtaEdits)), open_save_mtime(),
                  {static_cast<unsigned char>(g.edits.look_restore[0] != nullptr),
                   static_cast<unsigned char>(g.edits.look_restore[1] != nullptr)}};
    GtaEdits e = g.edits;
    e.look_restore[0] = e.look_restore[1] = nullptr;
    const char *hp = reinterpret_cast<const char *>(&h);
    const char *ep = reinterpret_cast<const char *>(&e);
    for (unsigned i = 0; i < sizeof h; ++i) buf[i] = hp[i];
    for (unsigned i = 0; i < sizeof e; ++i) buf[sizeof h + i] = ep[i];
    if (file_write(name, buf, static_cast<int>(sizeof buf)))
    {
        toast("Draft saved");
    }
}

// After a save opens: its draft back, when the save hasn't changed in the game since.
void draft_restore()
{
    char name[160];
    if (!save_file_key("draft-", name, sizeof name))
    {
        return;
    }
    append_text(name + text_length(name), name + sizeof name, ".bin");
    static char buf[sizeof(DraftHeader) + sizeof(GtaEdits)];
    const int n = file_read(name, buf, static_cast<int>(sizeof buf));
    if (n != static_cast<int>(sizeof buf))
    {
        return;
    }
    DraftHeader h;
    char *hp = reinterpret_cast<char *>(&h);
    for (unsigned i = 0; i < sizeof h; ++i) hp[i] = buf[i];
    if (h.magic[0] != 'F' || h.magic[1] != 'S' || h.magic[2] != 'D' || h.magic[3] != '1' || h.size != sizeof(GtaEdits))
    {
        return;
    }
    if (h.mtime != open_save_mtime())
    {
        file_write(name, "", 0);   // the game saved again: the draft no longer fits it
        return;
    }
    char *ep = reinterpret_cast<char *>(&g.edits);
    for (unsigned i = 0; i < sizeof(GtaEdits); ++i) ep[i] = buf[sizeof h + i];
    for (int w = 0; w < 2; ++w)
    {
        g.edits.look_restore[w] = h.restore[w] && g.kept_len[w] > 0 ? g.kept[w] : nullptr;
    }
    if (change_count() > 0)
    {
        toast("Draft restored");
    }
}

// The kept copies of the open save's own looks: written whenever the save shows a character's own look (the newest
// one wins), read back when it shows another, so "Put Back" can restore the look exactly as Save Garage's does.
void looks_keep()
{
    Game *game = open_game();
    if (!game || g.open_save < 0)
    {
        return;
    }
    const SaveEntry &e = g.saves.items[game->saves[g.open_save]];
    const char *who_name[2] = {"lucia", "jason"};
    for (int who = 0; who < 2; ++who)
    {
        char name[160];
        char *at = append_text(name, name + sizeof name, "look-");
        at = append_text(at, name + sizeof name, e.title_id);
        at = append_text(at, name + sizeof name, "-");
        for (const char *p = e.save_name; *p && at < name + sizeof name - 24; ++p)
        {
            const char c = *p;
            *at++ = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) ? c : '_';
        }
        *at = '\0';
        at = append_text(at, name + sizeof name, "-");
        at = append_text(at, name + sizeof name, who_name[who]);
        append_text(at, name + sizeof name, ".json");
        g.kept_len[who] = 0;
        if (g.gta.own_copy_len[who] > 0)
        {
            file_write(name, g.gta.own_copy[who], g.gta.own_copy_len[who]);
            copy_text(g.kept[who], sizeof g.kept[who], g.gta.own_copy[who]);
            g.kept_len[who] = g.gta.own_copy_len[who];
        }
        else
        {
            const int n = file_read(name, g.kept[who], static_cast<int>(sizeof g.kept[who]) - 1);
            if (n > 2 && g.kept[who][0] == '{')
            {
                g.kept[who][n] = '\0';
                g.kept_len[who] = n;
            }
        }
    }
}

bool submit(JobKind kind, const char *busy_text)
{
    static Job job;
    job = Job{};
    job.kind = kind;
    job_for_open_save(job);
    Game *game = open_game();
    job.game = game ? game->kind : GameKind::Unknown;
    gar_cat_live(g.gta.gar_cat); // the worker reads the next mod catalogue into the other copy
    const bool ok = g.platform.submit && g.platform.submit(job);
    if (!ok)
    {
        return false;
    }
    g.running = kind;
    if (busy_text)
    {
        g.modal = Modal::Busy;
        copy_text(g.busy_text, sizeof g.busy_text, busy_text);
    }
    return true;
}

void open_dialog(const char *title, const char *text, const char *b0, const char *b1,
                 DialogAction action, int index = -1);

// Something failed: OK (focused) or Save a Log, for a report about it.
void fail_dialog(const char *title, const char *text)
{
    open_dialog(title, text, "Save a Log", "OK", DialogAction::SaveLog);
    g.dialog_focus = 1;
}

void open_dialog(const char *title, const char *text, const char *b0, const char *b1,
                 DialogAction action, int index)
{
    copy_text(g.dialog_title, sizeof g.dialog_title, tr(title));
    copy_text(g.dialog_text, sizeof g.dialog_text, tr(text));
    copy_text(g.dialog_buttons[0], sizeof g.dialog_buttons[0], tr(b0));
    g.dialog_button_count = 1;
    if (b1)
    {
        copy_text(g.dialog_buttons[1], sizeof g.dialog_buttons[1], tr(b1));
        g.dialog_button_count = 2;
    }
    // Destructive choices start on the safe button, like the system dialogs.
    g.dialog_focus = (b1 && (action == DialogAction::Discard || action == DialogAction::Restore)) ? 1 : 0;
    g.dialog_action = action;
    g.dialog_index = index;
    g.modal = Modal::Dialog;
    g.modal_t = 0.0f;
}

// Three buttons: the first and second each act, the last cancels (it starts focused, the safe choice).
void open_dialog3(const char *title, const char *text, const char *b0, const char *b1, const char *b2,
                  DialogAction action)
{
    open_dialog(title, text, b0, b1, action);
    copy_text(g.dialog_buttons[2], sizeof g.dialog_buttons[2], tr(b2));
    g.dialog_button_count = 3;
    g.dialog_focus = 2;
}

void reset_pane_anim()
{
    for (int i = 0; i < kMaxRows; ++i)
    {
        g.expand[i] = 0.0f;
        g.knob[i] = -1.0f; // snap on first draw
    }
    g.scroll = g.scroll_target = 0.0f;
}

// ---------------------------------------------------------------------------
// Row building
// ---------------------------------------------------------------------------

Row &add_row(RowKind kind, RowId id, int index, const char *label)
{
    static Row overflow;
    if (g.row_count >= kMaxRows)
    {
        return overflow;
    }
    Row &r = g.rows[g.row_count++];
    r = Row{};
    r.kind = kind;
    r.id = id;
    r.index = index;
    r.enabled = true;
    copy_text(r.label, sizeof r.label, label);
    return r;
}

void build_home_rows()
{
    if (!g.loaded)
    {
        return;
    }
    if (g.offline)
    {
        Row &r = add_row(RowKind::Open, RowId::Retry, 0, "Try Again");
        copy_text(r.desc, sizeof r.desc, "Load Flan Saves in Payload Manager, then try again.");
        return;
    }
    if (g.home_nav < 0 || g.home_nav >= g.game_count)
    {
        return;
    }
    const Game &game = g.games[g.home_nav];
    const bool editable = game_editable(game.kind);
    bool several_users = false;
    const char *first_user = nullptr;
    for (int i = 0; i < game.count && !several_users; ++i)
    {
        const SaveEntry &e = g.saves.items[game.saves[i]];
        if (e.usb) continue;
        if (!first_user) first_user = e.user_id;
        else several_users = !same_text(first_user, e.user_id);
    }
    for (int i = 0; i < game.count; ++i)
    {
        Row &r = add_row(RowKind::Open, RowId::Save, i, game.labels[i]);
        const SaveEntry &e = g.saves.items[game.saves[i]];
        // The game's own subtitle (mission name), without a redundant prefix.
        const char *sub = e.subtitle;
        if (sub[0] == '(' && find_text(sub, sub + 12, "(Autosave)") == sub)
        {
            sub += 10;
            while (*sub == ' ')
            {
                ++sub;
            }
        }
        if (!same_text(sub, game.labels[i]) && !same_text(sub, "Saved Data"))
        {
            copy_text(r.sublabel, sizeof r.sublabel, sub);
        }
        fmt_date(r.value, sizeof r.value, e.mtime, false);
        // whose save it is, when more than one user's saves are here (a shared console), or that it's on a USB drive
        if (e.usb || several_users)
        {
            char when[64];
            copy_text(when, sizeof when, r.value);
            char *v = append_text(r.value, r.value + sizeof r.value, e.usb ? "USB drive" : user_name_of(e.user_id));
            if (when[0]) append_text(append_text(v, r.value + sizeof r.value, "  \xC2\xB7  "), r.value + sizeof r.value, when);
        }
        char *at = r.desc;
        char *limit = r.desc + sizeof r.desc;
        const char *note = note_for(e);
        if (note[0])
        {
            at = append_text(at, limit, "\xE2\x80\x9C");
            at = append_text(at, limit, note);
            at = append_text(at, limit, "\xE2\x80\x9D  \xC2\xB7  ");
        }
        if (e.mtime > 0)
        {
            char when[48];
            fmt_date(when, sizeof when, e.mtime, true);
            at = append_text(at, limit, "Saved ");
            at = append_text(at, limit, when);
        }
        const long long ms = hours_for(e);
        if (ms >= 0)
        {
            char hrs[40];
            fmt_hours(hrs, sizeof hrs, ms);
            at = append_text(at, limit, at > r.desc ? "  \xC2\xB7  " : "");
            at = append_text(at, limit, hrs);
        }
        if (!editable)
        {
            at = append_text(at, limit, at > r.desc ? "  \xC2\xB7  " : "");
            append_text(at, limit, "Editing for this game is coming soon");
        }
        else if (at == r.desc)
        {
            copy_text(r.desc, sizeof r.desc, game.kind == GameKind::Gta6    ? "Change money, guns, looks, stats, cheats and more."
                                             : game.kind == GameKind::Unknown ? "Find a value the game shows in this save and change it."
                                                                               : "Change the values this save keeps.");
        }
    }
}

// ---- the guns catalog browser (guns.py): tabs Lucia / Jason; ctx 0 = guns, 1 = legendary finishes ----
int g_gun_picker = 0;
const char *gp_title(void *) { return g_gun_picker ? "Legendary Weapons" : "Add Guns"; }
int gp_tabs(void *) { return 2; }
const char *gp_tab(void *, int t) { return t ? "Jason" : "Lucia"; }
int gp_count(void *, int t) { return g_gun_picker ? g.gta.legend_count[t] : g.gta.gun_count[t]; }
const char *gp_label(void *, int t, int i) { return g_gun_picker ? g.gta.legend[t][i].label : g.gta.guns[t][i].label; }
bool gp_owned(int t, int i) { return g_gun_picker ? g.gta.legend[t][i].state == 2 : g.gta.guns[t][i].state != 0; }
bool gp_on(void *, int t, int i)
{
    return gp_owned(t, i) || (g_gun_picker ? g.edits.legend_add[t][i] : g.edits.gun_add[t][i]);
}
bool gp_enabled(void *, int t, int i) { return !gp_owned(t, i) && !g.edits.guns_complete; }
void gp_toggle(void *, int t, int i)
{
    bool &b = g_gun_picker ? g.edits.legend_add[t][i] : g.edits.gun_add[t][i];
    b = !b;
}
const char *gp_value(void *, int t, int i)
{
    if (g_gun_picker)
    {
        const GtaState::LegendEntry &l = g.gta.legend[t][i];
        return l.state == 2 ? "Owned" : l.state == 1 ? "Adds the gun too" : "";
    }
    const GtaState::GunEntry &gn = g.gta.guns[t][i];
    return gn.state == 1 ? "Owned" : gn.state == 2 ? "Has its ammo" : gn.experimental ? "Experimental" : "";
}
void gp_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    *nl = 0;
    if (g_gun_picker)
    {
        const GtaState::LegendEntry &l = g.gta.legend[t][i];
        copy_text(title, cap, l.label);
        char *at = append_text(lines[0], lines[0] + 96, "Gun|");
        append_text(at, lines[0] + 96, l.gun_label);
        *nl = 1;
        copy_text(note, ncap, l.state == 1 ? "A legendary finish. The character doesn't have this gun yet, so it is added too. Experimental."
                                           : "A legendary finish, put on the gun the character already has. Experimental.");
        return;
    }
    const GtaState::GunEntry &gn = g.gta.guns[t][i];
    copy_text(title, cap, gn.label);
    char type[40];
    copy_text(type, sizeof type, gn.kind[0] ? gn.kind : gn.type);
    for (char *p = type; *p; ++p)
    {
        if (*p == '_')
        {
            *p = ' ';
        }
    }
    if (type[0] >= 'a' && type[0] <= 'z')
    {
        type[0] = static_cast<char>(type[0] - 32);
    }
    char *at = append_text(lines[0], lines[0] + 96, "Type|");
    append_text(at, lines[0] + 96, type);
    *nl = type[0] ? 1 : 0;
    if (gn.state == 2)
    {
        copy_text(note, ncap, "The character carries this weapon's ammo but not the weapon itself, the way the game left it.");
    }
    else if (gn.experimental)
    {
        copy_text(note, ncap, gn.thrown ? "Experimental: added to the weapon wheel with a full load."
                                        : "Experimental: added with its standard parts, the way the game's shops sell it. Not every one has been tried on a PS5.");
    }
    else
    {
        copy_text(note, ncap, gn.thrown ? "Added to the weapon wheel with a full load." : "Added with its standard parts, as the shops sell it.");
    }
}
void gp_footer(void *, char *out, int cap)
{
    int n = 0;
    for (int w = 0; w < 2; ++w)
    {
        const int c = g_gun_picker ? g.gta.legend_count[w] : g.gta.gun_count[w];
        for (int i = 0; i < c; ++i)
        {
            n += !gp_owned(w, i) && (g_gun_picker ? g.edits.legend_add[w][i] : g.edits.gun_add[w][i]);
        }
    }
    char *at = append_uint(out, out + cap, static_cast<unsigned long long>(n));
    append_text(at, out + cap, " selected");
}

void open_gun_picker(int which)
{
    g_gun_picker = which;
    PickerProvider pv{};
    pv.title = gp_title;
    pv.tab_count = gp_tabs;
    pv.tab_name = gp_tab;
    pv.count = gp_count;
    pv.label = gp_label;
    pv.value = gp_value;
    pv.on = gp_on;
    pv.enabled = gp_enabled;
    pv.toggle = gp_toggle;
    pv.details = gp_details;
    pv.footer = gp_footer;
    picker_open(pv, nullptr, g.platform.play);
}

int gun_selected(int which)
{
    int n = 0;
    for (int w = 0; w < 2; ++w)
    {
        const int c = which ? g.gta.legend_count[w] : g.gta.gun_count[w];
        for (int i = 0; i < c; ++i)
        {
            n += !gp_owned(w, i) && (which ? g.edits.legend_add[w][i] : g.edits.gun_add[w][i]);
        }
    }
    return n;
}


// ---- the Wardrobe browsers (items.py / removeclothes.py / outfits.py): ctx = character ----
int g_wd_who = 0;
int g_wd_list[kWdMaxGarments];
int g_wd_tab_start[kWdCatCount + 1];
const char *wd_who_name(int who) { return who ? "Jason" : "Lucia"; }
bool wd_mine(int who, int i) { return wd_garment(i).who & (who ? 2 : 1); }
bool wd_in_all(int who, int i)
{
    const WdGarment &gm = wd_garment(i);
    return g.edits.wd_all[who] && !((gm.tags & kWdStory) && !g.edits.wd_story) && !((gm.tags & kWdWatch) && !g.edits.wd_watches);
}
int wdg(int t, int i) { return g_wd_list[g_wd_tab_start[t] + i]; }
const char *wd_title(void *) { return g_wd_who ? "Jason's Clothes" : "Lucia's Clothes"; }
int wd_tabs(void *) { return kWdCatCount; }
const char *wd_tab(void *, int t) { return wd_cat_name(t); }
int wd_count(void *, int t) { return g_wd_tab_start[t + 1] - g_wd_tab_start[t]; }
const char *wd_label(void *, int t, int i) { return wd_garment(wdg(t, i)).name; }
bool wd_on(void *, int t, int i)
{
    const int gi = wdg(t, i);
    const bool owned = g.gta.wd_have[g_wd_who][gi] & 1;
    const bool flip = g.edits.wd_flip[g_wd_who][gi];
    return owned ? !flip : (flip || wd_in_all(g_wd_who, gi));
}
bool wd_enabled(void *, int t, int i)
{
    const int gi = wdg(t, i);
    const unsigned char h = g.gta.wd_have[g_wd_who][gi];
    return (h & 1) ? (h & 2) != 0 : !wd_in_all(g_wd_who, gi);
}
void wd_toggle(void *, int t, int i)
{
    unsigned char &f = g.edits.wd_flip[g_wd_who][wdg(t, i)];
    f = f ? 0 : 1;
}
const char *wd_value(void *, int t, int i)
{
    const int gi = wdg(t, i);
    const unsigned char h = g.gta.wd_have[g_wd_who][gi];
    if (h & 1)
    {
        return g.edits.wd_flip[g_wd_who][gi] ? "Taking out" : (h & 2) ? "Owned" : "Kept";
    }
    const unsigned char tags = wd_garment(gi).tags;
    return (tags & kWdStory) ? "Story" : (tags & kWdWatch) ? "Watch" : "";
}
void wd_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const int gi = wdg(t, i);
    const WdGarment &gm = wd_garment(gi);
    const unsigned char h = g.gta.wd_have[g_wd_who][gi];
    copy_text(title, cap, gm.name);
    *nl = 0;
    char *at = append_text(lines[*nl], lines[*nl] + 96, "Type|");
    append_text(at, lines[*nl] + 96, wd_cat_name(gm.cat));
    ++*nl;
    if (gm.style || gm.colour)
    {
        at = append_text(lines[*nl], lines[*nl] + 96, "Style|");
        at = append_uint(at, lines[*nl] + 96, gm.style);
        at = append_text(at, lines[*nl] + 96, ", colour ");
        append_uint(at, lines[*nl] + 96, gm.colour);
        ++*nl;
    }
    at = append_text(lines[*nl], lines[*nl] + 96, "In the wardrobe|");
    append_text(at, lines[*nl] + 96, (h & 1) ? "Yes" : "No");
    ++*nl;
    if ((h & 1) && !(h & 2))
    {
        copy_text(note, ncap, "Kept: the story gave it, it is worn now or it is part of a saved outfit, so it stays.");
    }
    else if (gm.tags & kWdStory)
    {
        copy_text(note, ncap, "A story garment. Adding it before its mission may clash with the story.");
    }
    else if (gm.tags & kWdWatch)
    {
        copy_text(note, ncap, "A luxury watch. Gang hideouts hand these out; owning one first may stop a hideout watch counting.");
    }
    else if (gm.tags & (kWdItemDb | kWdGameData))
    {
        copy_text(note, ncap, "From the game's item data, never seen in a save. The game may drop it. Experimental.");
    }
    else if (gm.tags & kWdEdited)
    {
        copy_text(note, ncap, "Only seen in edited saves. The game may drop it.");
    }
    else
    {
        copy_text(note, ncap, (h & 1) ? "Switch off to take it back out of the wardrobe. Experimental."
                                      : "Added to the wardrobe, ready to wear.");
    }
}
void wd_footer(void *, char *out, int cap)
{
    int adds = 0, removes = 0;
    wd_selected(g.gta, g.edits, g_wd_who, &adds, &removes);
    char *at = append_uint(out, out + cap, static_cast<unsigned long long>(adds));
    at = append_text(at, out + cap, " to add  \xC2\xB7  ");
    at = append_uint(at, out + cap, static_cast<unsigned long long>(removes));
    at = append_text(at, out + cap, " to take out  \xC2\xB7  ");
    at = append_uint(at, out + cap, static_cast<unsigned long long>(g.gta.wd_items_free[g_wd_who] > 0 ? g.gta.wd_items_free[g_wd_who] : 0));
    append_text(at, out + cap, " item rows free");
}

void open_wd_picker(int who)
{
    g_wd_who = who;
    int n = 0;
    for (int t = 0; t < kWdCatCount; ++t)
    {
        g_wd_tab_start[t] = n;
        for (int i = 0; i < wd_garment_count(); ++i)
        {
            if (wd_garment(i).cat == t && wd_mine(who, i)) g_wd_list[n++] = i;
        }
    }
    g_wd_tab_start[kWdCatCount] = n;
    PickerProvider pv{};
    pv.title = wd_title;
    pv.tab_count = wd_tabs;
    pv.tab_name = wd_tab;
    pv.count = wd_count;
    pv.label = wd_label;
    pv.value = wd_value;
    pv.on = wd_on;
    pv.enabled = wd_enabled;
    pv.toggle = wd_toggle;
    pv.details = wd_details;
    pv.footer = wd_footer;
    picker_open(pv, nullptr, g.platform.play);
}

int g_of_list[2][kWdMaxOutfits];
int g_of_count[2];  // tab 0 outfits, tab 1 story outfits
int ofi(int t, int i) { return g_of_list[t][i]; }
const char *of_title(void *) { return g_wd_who ? "Jason's Saved Outfits" : "Lucia's Saved Outfits"; }
int of_tabs(void *) { return 2; }
const char *of_tab(void *, int t) { return t ? "Story Outfits" : "Outfits"; }
int of_count(void *, int t) { return g_of_count[t]; }
const char *of_label(void *, int t, int i) { return wd_outfit(ofi(t, i)).name; }
bool of_on(void *, int t, int i) { const int o = ofi(t, i); return g.gta.wd_outfit_in[o] || g.edits.wd_outfit_add[o]; }
bool of_enabled(void *, int t, int i)
{
    const int o = ofi(t, i);
    if (g.gta.wd_outfit_in[o]) return false;
    return g.edits.wd_outfit_add[o] || wd_outfits_selected(g.gta, g.edits, g_wd_who) < g.gta.wd_slots_free[g_wd_who];
}
void of_toggle(void *, int t, int i) { bool &b = g.edits.wd_outfit_add[ofi(t, i)]; b = !b; }
const char *of_value(void *, int t, int i)
{
    const int o = ofi(t, i);
    return g.gta.wd_outfit_in[o] ? "Saved" : wd_outfit(o).tested ? "" : "Untested";
}
void of_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const WdOutfit &o = wd_outfit(ofi(t, i));
    copy_text(title, cap, o.name);
    char *at = append_text(lines[0], lines[0] + 96, "Pieces|");
    append_uint(at, lines[0] + 96, o.pieces);
    at = append_text(lines[1], lines[1] + 96, "Tried on a PS5|");
    append_text(at, lines[1] + 96, o.tested ? "Yes" : "Not yet");
    *nl = 2;
    char *n = append_text(note, note + ncap, o.story ? "A story outfit, put into an empty saved-outfit slot with its pieces. "
                                                     : "Put into an empty saved-outfit slot, adding the pieces still missing. ");
    append_text(n, note + ncap, o.note && o.note[0] ? o.note : "Experimental.");
}
void of_footer(void *, char *out, int cap)
{
    const int sel = wd_outfits_selected(g.gta, g.edits, g_wd_who);
    char *at = append_uint(out, out + cap, static_cast<unsigned long long>(sel));
    at = append_text(at, out + cap, " selected  \xC2\xB7  ");
    at = append_uint(at, out + cap, static_cast<unsigned long long>(g.gta.wd_slots_free[g_wd_who]));
    append_text(at, out + cap, g.gta.wd_slots_free[g_wd_who] == 1 ? " empty slot" : " empty slots");
}

void open_outfit_picker(int who)
{
    g_wd_who = who;
    g_of_count[0] = g_of_count[1] = 0;
    for (int i = 0; i < wd_outfit_count(); ++i)
    {
        if (wd_outfit(i).who != who) continue;
        const int t = wd_outfit(i).story ? 1 : 0;
        g_of_list[t][g_of_count[t]++] = i;
    }
    PickerProvider pv{};
    pv.title = of_title;
    pv.tab_count = of_tabs;
    pv.tab_name = of_tab;
    pv.count = of_count;
    pv.label = of_label;
    pv.value = of_value;
    pv.on = of_on;
    pv.enabled = of_enabled;
    pv.toggle = of_toggle;
    pv.details = of_details;
    pv.footer = of_footer;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- the Garage browsers (garage.py): 0 the save's vehicles, 1 models to add, 2 properties ----
int g_gar = 0;
int g_gar_list[3][kGarMaxModels];
int g_gar_count[3];
const char *where_name(const char *w)
{
    return same_text(w, "garage") ? "In a garage" : same_text(w, "storage") ? "In storage" : same_text(w, "exclusive") ? "Edition garage"
         : same_text(w, "impound") ? "Impounded" : same_text(w, "street") ? "On the street" : w;
}
// a car's photo (cars.pak, shipped with the app; nothing when it isn't there), w wide: returns its height
float car_photo_art(unsigned model, Surface &s, float x, float y, float w, float a)
{
    int pw = 0, ph = 0;
    const unsigned char *rgb = model ? car_photo(model, &pw, &ph) : nullptr;
    if (!rgb) return 0.0f;
    const float h = w * static_cast<float>(ph) / static_cast<float>(pw);
    car_photo_draw(s, rgb, pw, ph, x, y, w, h, a);
    return h;
}
const char *gr_title(void *) { return g_gar == 0 ? "Your Vehicles" : g_gar == 1 ? "Add Vehicles" : "Properties"; }
int gr_tabs(void *) { return g_gar == 0 ? 1 : g_gar == 1 ? 3 : 2; }
const char *gr_tab(void *, int t)
{
    if (g_gar == 1) return t == 0 ? "Cars" : t == 1 ? "Experimental" : "Edition Cars";
    return t ? "Other Properties" : "Garages";
}
int gr_count(void *, int t) { return g_gar == 0 ? g.gta.gar_vehicle_count : g_gar_count[t]; }
int gri(int t, int i) { return g_gar_list[t][i]; }
float gr_art(void *, int t, int i, Surface &s, float x, float y, float w, float a)
{
    if (g_gar == 0) return g.gta.gar_vehicle[i].model >= 0 ? car_photo_art(gar_model(g.gta.gar_vehicle[i].model).model, s, x, y, w, a) : 0.0f;
    if (g_gar == 1) return car_photo_art(t == 2 ? gar_edition(gri(t, i)).model : gar_model(gri(t, i)).model, s, x, y, w, a);
    return 0.0f;
}
const char *gr_label(void *, int t, int i)
{
    if (g_gar == 0) return g.gta.gar_vehicle[i].label;
    if (g_gar == 1) return t == 2 ? gar_edition(gri(t, i)).label : gar_model(gri(t, i)).label;
    return gar_property(gri(t, i)).label;
}
bool gr_on(void *, int t, int i)
{
    if (g_gar == 0) return !g.edits.gar_remove[i];
    if (g_gar == 1)
    {
        const int k = gri(t, i);
        return t == 2 ? g.gta.gar_edition_owned[k] || g.edits.gar_edition_add[k] : g.edits.gar_add[k];
    }
    const int k = gri(t, i);
    return g.gta.gar_prop_owned[k] || g.edits.gar_give[k];
}
bool gr_enabled(void *, int t, int i)
{
    if (g_gar == 0) return g.gta.gar_vehicle[i].ident[0] != '\0';
    const int k = gri(t, i);
    if (g_gar == 1)
    {
        if (t == 2) return !g.gta.gar_edition_owned[k];
        return g.edits.gar_add[k] || gar_adds(g.gta, g.edits) < gar_spots(g.gta, g.edits);
    }
    return !g.gta.gar_prop_owned[k] && g.gta.gar_prop_known[k];
}
void gr_toggle(void *, int t, int i)
{
    if (g_gar == 0) { g.edits.gar_remove[i] = !g.edits.gar_remove[i]; return; }
    const int k = gri(t, i);
    bool &b = g_gar == 1 ? (t == 2 ? g.edits.gar_edition_add[k] : g.edits.gar_add[k]) : g.edits.gar_give[k];
    b = !b;
}
const char *gr_value(void *, int t, int i)
{
    static char v[40];
    if (g_gar == 0) return g.edits.gar_remove[i] ? "Taking out" : where_name(g.gta.gar_vehicle[i].where);
    const int k = gri(t, i);
    if (g_gar == 1)
    {
        if (t == 2) return g.gta.gar_edition_owned[k] ? "Owned" : gar_edition(k).edition;
        return (gar_model(k).flags & (kGarCrashWarn | kGarCrashCall)) ? "Crash reports" : gar_class_name(gar_model(k).cls);
    }
    if (g.gta.gar_prop_owned[k]) return "Owned";
    if (!g.gta.gar_prop_known[k]) return "Not in this save";
    v[0] = '\0';
    if (gar_property(k).spots)
    {
        char *at = append_uint(v, v + sizeof v, gar_property(k).spots);
        append_text(at, v + sizeof v, gar_property(k).spots == 1 ? " spot" : " spots");
    }
    return v;
}
void gr_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    *nl = 0;
    auto line = [&](const char *k, const char *v) {
        if (!v || !v[0] || *nl >= 6) return;
        char *at = append_text(lines[*nl], lines[*nl] + 96, k);
        at = append_text(at, lines[*nl] + 96, "|");
        append_text(at, lines[*nl] + 96, v);
        ++*nl;
    };
    if (g_gar == 0)
    {
        const GtaState::GarVehicle &gv = g.gta.gar_vehicle[i];
        copy_text(title, cap, gv.label);
        line("Where", where_name(gv.where));
        line("Owner", same_text(gv.owner, "lucia") ? "Lucia" : same_text(gv.owner, "jason") ? "Jason" : "");
        if (gv.model >= 0) line("Class", gar_class_name(gar_model(gv.model).cls));
        copy_text(note, ncap, gv.tracked ? "The game tracks this car (personal vehicle, last driven or on the map). It is taken out of that list too; if it is the only personal vehicle, Flan Saves refuses, so switch cars in the game first."
                                         : "Switch off to take this car out of the save. Experimental.");
        return;
    }
    const int k = gri(t, i);
    if (g_gar == 1 && t == 2)
    {
        const GarEdition &ed = gar_edition(k);
        copy_text(title, cap, ed.label);
        line("Edition", ed.edition);
        line("Garage", ed.garage);
        copy_text(note, ncap, "Paid edition content, added with its edition garage. Only for saves that own the edition.");
        return;
    }
    if (g_gar == 1)
    {
        const GarModel &m = gar_model(k);
        copy_text(title, cap, m.label);
        line("Class", gar_class_name(m.cls));
        line("Needs", (m.flags & kGarExperimental) ? "Experimental" : "");
        char *at = append_text(note, note + ncap, (m.flags & kGarExperimental)
                                   ? "Never seen parked in a garage in a game-written save. Experimental: not tried on a PS5. "
                                   : "Parked in a free garage spot, the way the game stores a bought car. ");
        if (m.flags & kGarCrashWarn) append_text(at, note + ncap, "Some players report crashes when it spawns. Keep a backup.");
        else if (m.flags & kGarCrashCall) append_text(at, note + ncap, "Get it from its garage instead of calling it: a delivery can crash the game.");
        return;
    }
    const GarProperty &p = gar_property(k);
    copy_text(title, cap, p.label);
    char kind[24];
    copy_text(kind, sizeof kind, p.kind);
    if (kind[0] >= 'a' && kind[0] <= 'z') kind[0] = static_cast<char>(kind[0] - 32);
    line("Kind", kind);
    char sp[16];
    append_uint(sp, sp + sizeof sp, p.spots);
    if (p.spots) line("Garage spots", sp);
    copy_text(note, ncap, p.experimental ? "Given as owned, the way the game records a purchase. Experimental."
                                         : "Given as owned, the way Vice City Real Estate records a purchase.");
}
void gr_footer(void *, char *out, int cap)
{
    if (g_gar == 0)
    {
        int n = 0;
        for (int i = 0; i < g.gta.gar_vehicle_count; ++i) n += g.edits.gar_remove[i];
        char *at = append_uint(out, out + cap, static_cast<unsigned long long>(n));
        append_text(at, out + cap, " to take out");
        return;
    }
    if (g_gar == 1)
    {
        char *at = append_uint(out, out + cap, static_cast<unsigned long long>(gar_adds(g.gta, g.edits)));
        at = append_text(at, out + cap, " of ");
        at = append_uint(at, out + cap, static_cast<unsigned long long>(gar_spots(g.gta, g.edits)));
        append_text(at, out + cap, " free garage spots used");
        return;
    }
    int n = 0, spots = 0;
    for (int i = 0; i < gar_property_count(); ++i)
    {
        if (g.edits.gar_give[i] && !g.gta.gar_prop_owned[i]) { ++n; spots += gar_property(i).spots; }
    }
    char *at = append_uint(out, out + cap, static_cast<unsigned long long>(n));
    at = append_text(at, out + cap, " to give  \xC2\xB7  ");
    at = append_uint(at, out + cap, static_cast<unsigned long long>(spots));
    append_text(at, out + cap, " more garage spots");
}

void open_garage_picker(int which)
{
    g_gar = which;
    g_gar_count[0] = g_gar_count[1] = g_gar_count[2] = 0;
    if (which == 1)
    {
        for (int i = 0; i < gar_model_count(); ++i)
        {
            const int t = (gar_model(i).flags & kGarExperimental) ? 1 : 0;
            g_gar_list[t][g_gar_count[t]++] = i;
        }
        for (int i = 0; i < gar_edition_count(); ++i) g_gar_list[2][g_gar_count[2]++] = i;
    }
    else if (which == 2)
    {
        for (int i = 0; i < gar_property_count(); ++i)
        {
            if (!g.gta.gar_prop_known[i]) continue;
            const int t = same_text(gar_property(i).kind, "garage") ? 0 : 1;
            g_gar_list[t][g_gar_count[t]++] = i;
        }
    }
    PickerProvider pv{};
    pv.title = gr_title;
    pv.tab_count = gr_tabs;
    pv.tab_name = gr_tab;
    pv.count = gr_count;
    pv.label = gr_label;
    pv.value = gr_value;
    pv.on = gr_on;
    pv.enabled = gr_enabled;
    pv.toggle = gr_toggle;
    pv.details = gr_details;
    pv.art = gr_art;
    pv.footer = gr_footer;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- Mod a Car: the parked cars (pick one), then that car's mods: Paint Finish and one tab per slot of its model ----
int g_mod_open = -1;            // the car the list picked, opened when the list closes
int g_mod_car = -1;             // the car the mods browser shows
int g_mc_list[kGarMaxVehicles];
int g_mc_count = 0;

const char *mod_why_text(const char *why)
{
    return same_text(why, "not_parked") ? "Park this car in a garage to change it."
         : same_text(why, "no_record") ? "The save keeps no record of this car's parts."
         : why && why[0] ? "Its record isn't laid out the way the game writes it, so it is left alone." : "";
}
const char *mc_title(void *) { return "Mod a Car"; }
int mc_count(void *, int) { return g_mc_count; }
const char *mc_label(void *, int, int i) { return g.gta.gar_vehicle[g_mc_list[i]].label; }
bool mc_enabled(void *, int, int i)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mc_list[i]];
    return gv.mod_edit || gv.fin_edit;
}
const char *mc_value(void *, int, int i)
{
    static char v[32];
    const int n = gar_mod_changes(g.gta, g.edits, g_mc_list[i]);
    if (n)
    {
        append_text(append_uint(v, v + sizeof v, static_cast<unsigned long long>(n)), v + sizeof v, n == 1 ? " change" : " changes");
        return v;
    }
    return where_name(g.gta.gar_vehicle[g_mc_list[i]].where);
}
bool mc_pick(void *, int, int i)
{
    if (!mc_enabled(nullptr, 0, i)) return false;
    g_mod_open = g_mc_list[i];
    return true;
}
void mc_details(void *, int, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mc_list[i]];
    copy_text(title, cap, gv.label);
    *nl = 0;
    char *at = append_text(lines[*nl], lines[*nl] + 96, "Where|");
    append_text(at, lines[*nl] + 96, where_name(gv.where));
    ++*nl;
    copy_text(note, ncap, gv.mod_edit || gv.fin_edit ? "Open to change its parts and paint finish." : mod_why_text(gv.mod_why));
}
float mc_art(void *, int, int i, Surface &s, float x, float y, float w, float a)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mc_list[i]];
    return gv.model >= 0 ? car_photo_art(gar_model(gv.model).model, s, x, y, w, a) : 0.0f;
}
void mc_footer(void *, char *out, int cap)
{
    int n = 0;
    for (int i = 0; i < g.gta.gar_vehicle_count; ++i) n += gar_mod_changes(g.gta, g.edits, i);
    append_text(append_uint(out, out + cap, static_cast<unsigned long long>(n)), out + cap, n == 1 ? " change" : " changes");
}

void open_car_list()
{
    const GarModCat *cat = gar_cat(g.gta);
    g_mc_count = 0;
    for (int i = 0; i < g.gta.gar_vehicle_count && cat; ++i)
        if (g.gta.gar_vehicle[i].key && g.gta.gar_vehicle[i].cat_model >= 0 && !g.edits.gar_remove[i]) g_mc_list[g_mc_count++] = i;
    PickerProvider pv{};
    pv.title = mc_title;
    pv.count = mc_count;
    pv.label = mc_label;
    pv.value = mc_value;
    pv.enabled = mc_enabled;
    pv.pick = mc_pick;
    pv.details = mc_details;
    pv.art = mc_art;
    pv.footer = mc_footer;
    picker_open(pv, nullptr, g.platform.play);
}

// the mods browser: tab 0 the paint finishes, tab t the model's slot t - 1 (its options, "None" first when it can be empty)
const GarModCat::ModelSlot &mp_slot(int t)
{
    const GarModCat &c = *gar_cat(g.gta);
    return c.ms[c.model_first[g.gta.gar_vehicle[g_mod_car].cat_model] + t - 1];
}
int mp_none(int t) { return t > 0 && mp_slot(t).nullable ? 1 : 0; }
// the part a row stands for: 0 with *none for the "None" row
unsigned mp_word(int t, int i, bool *none)
{
    *none = false;
    if (t == 0) return gar_cat(g.gta)->fin[i].item;
    if (i < mp_none(t)) { *none = true; return 0; }
    return gar_cat(g.gta)->word[mp_slot(t).first + i - mp_none(t)];
}
const char *mp_title(void *)
{
    static char t[72];
    char *at = append_text(t, t + sizeof t, g.gta.gar_vehicle[g_mod_car].label);
    append_text(at, t + sizeof t, " Mods");
    return t;
}
int mp_tabs(void *)
{
    const GarModCat &c = *gar_cat(g.gta);
    return 1 + c.model_slots[g.gta.gar_vehicle[g_mod_car].cat_model];
}
const char *mp_tab(void *, int t) { return t == 0 ? "Paint Finish" : gar_cat(g.gta)->slot_label[mp_slot(t).slot]; }
int mp_count(void *, int t) { return t == 0 ? gar_cat(g.gta)->fin_count : mp_none(t) + mp_slot(t).count; }
const char *mp_label(void *, int t, int i)
{
    static char ring[8][96];
    static int r = 0;
    char *out = ring[r++ & 7];
    bool none;
    const unsigned w = mp_word(t, i, &none);
    const GarModCat &c = *gar_cat(g.gta);
    if (none) { copy_text(out, 96, "None"); return out; }
    const char *nm = t == 0 ? c.fin[i].name : gar_part_name(c, w, false);
    if (nm && nm[0]) { copy_text(out, 96, nm); return out; }
    char *at = append_text(out, out + 96, t == 0 ? (c.fin[i].shift ? "Colour Shift " : "Finish ") : "Part ");
    append_hex8(at, out + 96, w);
    return out;
}
// what the car has (shown, save): -1 none fitted, 1 a part (word), 0 not read
int mp_state(int t, bool picked, unsigned *word)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mod_car];
    if (t == 0)
    {
        *word = picked && g.edits.fin_pick[g_mod_car] ? g.edits.fin_pick[g_mod_car] : gv.fin_item;
        return *word ? 1 : 0;
    }
    const int k = t - 1;
    if (picked && g.edits.mod_set[g_mod_car][k])
    {
        *word = g.edits.mod_pick[g_mod_car][k];
        return g.edits.mod_set[g_mod_car][k] == 1 ? -1 : 1;
    }
    *word = gv.mod_part[k];
    return gv.mod_has[k] == 2 ? 1 : gv.mod_has[k] == 1 ? -1 : 0;
}
bool mp_is(int t, int i, bool picked)
{
    bool none;
    const unsigned w = mp_word(t, i, &none);
    unsigned have;
    const int st = mp_state(t, picked, &have);
    return none ? st == -1 : st == 1 && have == w;
}
bool mp_on(void *, int t, int i) { return mp_is(t, i, true); }
bool mp_enabled(void *, int t, int)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mod_car];
    if (t == 0) return gv.fin_edit;
    return gv.mod_edit && gv.mod_has[t - 1] && !gv.mod_locked[t - 1];
}
void mp_toggle(void *, int t, int i)
{
    bool none;
    const unsigned w = mp_word(t, i, &none);
    const bool fitted = mp_is(t, i, false);
    if (t == 0)
    {
        g.edits.fin_pick[g_mod_car] = fitted ? 0 : w;
        return;
    }
    unsigned char &set = g.edits.mod_set[g_mod_car][t - 1];
    if (fitted || (mp_is(t, i, true) && set)) { set = 0; return; }   // back to what the car has
    set = none ? 1 : 2;
    g.edits.mod_pick[g_mod_car][t - 1] = w;
}
const char *mp_value(void *, int t, int i)
{
    if (mp_is(t, i, false)) return "Fitted";
    if (mp_is(t, i, true)) return "New";
    if (t > 0)
    {
        bool none;
        const unsigned w = mp_word(t, i, &none);
        const GarModCat &c = *gar_cat(g.gta);
        const GarModCat::ModelSlot &ms = mp_slot(t);
        for (int z = 0; z < ms.stock_count && !none; ++z) if (c.word[ms.stock_first + z] == w) return "Stock";
    }
    return "";
}
void mp_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const GarModCat &c = *gar_cat(g.gta);
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mod_car];
    copy_text(title, cap, mp_label(nullptr, t, i));
    *nl = 0;
    auto line = [&](const char *k, const char *v) {
        if (!v || !v[0] || *nl >= 6) return;
        char *at = append_text(lines[*nl], lines[*nl] + 96, k);
        at = append_text(at, lines[*nl] + 96, "|");
        append_text(at, lines[*nl] + 96, v);
        ++*nl;
    };
    bool none;
    const unsigned w = mp_word(t, i, &none);
    line("Slot", mp_tab(nullptr, t));
    if (t == 0) line("Kind", c.fin[i].shift ? "Colour shift" : "Paint finish");
    else if (!none)
    {
        const char *grp = gar_part_name(c, w, true);
        char cap_g[40];
        copy_text(cap_g, sizeof cap_g, grp ? grp : "");
        if (cap_g[0] >= 'a' && cap_g[0] <= 'z') cap_g[0] = static_cast<char>(cap_g[0] - 32);
        line("Group", cap_g);
    }
    if (!mp_enabled(nullptr, t, i))
    {
        copy_text(note, ncap, t == 0 ? (gv.fin_why[0] ? mod_why_text(gv.fin_why) : "This car's paint can't be changed here.")
                         : gv.mod_locked[t - 1] ? "The game keeps this part fixed on this car." : mod_why_text(gv.mod_why));
        return;
    }
    char *at = append_text(note, note + ncap, t == 0 ? "Written the way the game writes a paint shop purchase. "
                                                     : "Written the way the game writes a mod shop purchase. ");
    if (t > 0 && c.slot_new[mp_slot(t).slot]) at = append_text(at, note + ncap, "This slot is new in this version. ");
    append_text(at, note + ncap, "Experimental: not tested on a PS5. Keep a backup of your save.");
}
// the mods screen's car: our own drawing of its kind of car in its photo's colour, carrying what it has (with the
// picks), the focused row tried on and its part lit up; the photo for a kind the drawing hasn't got (bikes, boats)
bool name_has(const char *name, const char *word) { return name && find_text(name, name + text_length(name), word); }
bool starts_with_text(const char *text, const char *prefix)
{
    while (*prefix && *text == *prefix) ++text, ++prefix;
    return !*prefix;
}
int first_number(const char *name)
{
    const char *p = name ? name : "";
    while (*p && (*p < '0' || *p > '9')) ++p;
    int v = 0;
    for (; *p >= '0' && *p <= '9'; ++p) v = v * 10 + (*p - '0');
    return v;
}
void mp_finish_look(const GarModCat &c, unsigned item, CarLook &look)
{
    for (int f = 0; f < c.fin_count; ++f)
    {
        if (c.fin[f].item != item) continue;
        const GarModCat::Finish &fin = c.fin[f];
        const char *n = fin.name;
        look.finish = name_has(n, "Chrome") ? 4 : name_has(n, "Brushed") ? 5 : name_has(n, "Matte") ? 2 : name_has(n, "Satin") ? 3
                    : name_has(n, "Metallic") || name_has(n, "Pearl") || fin.flakes ? 1 : 0;
        look.flakes = !fin.flakes ? 0.0f : name_has(n, "Fine") ? 0.3f : name_has(n, "Medium") ? 0.6f : name_has(n, "Large") ? 1.0f : 0.4f;
        look.shift = fin.shift ? (fin.film > 0.2f ? (fin.film < 2.0f ? fin.film * 0.5f : 1.0f) : 0.25f) : 0.0f;
        return;
    }
}
void mp_part_look(const GarModCat &c, const char *slot, int part, unsigned word, int index, CarLook &look)
{
    const char *n = gar_part_name(c, word, false);
    Color col;
    const bool coloured = car_colour_of_name(n, &col);
    if (same_text(slot, "rims"))
    {
        look.rim_style = 1 + index % 250;
        if (coloured) look.rim = col;
    }
    else if (same_text(slot, "wheel_rim_size"))
    {
        const int size = first_number(n);
        if (size) look.rim_size = static_cast<float>(size - 14) / 13.0f;
    }
    else if (same_text(slot, "tyres_sidewall_sticker")) look.tyre_letters = true;
    else if (same_text(slot, "respray_wheel_brake_caliper")) { if (coloured) look.caliper = col; }
    else if (same_text(slot, "light_tint_front") || same_text(slot, "light_tint_rear"))
    {
        Color &light = slot[11] == 'f' ? look.light_front : look.light_rear;
        const int pct = first_number(n);
        if (name_has(n, "No Tint")) return;
        if (name_has(n, "Black")) light = mix(light, rgb(10, 10, 12), static_cast<float>(pct ? pct : 50) / 110.0f);
        else if (coloured) light = mix(light, col, 0.7f);
    }
    else if (part >= 0 && (starts_with_text(slot, "respray_") || starts_with_text(slot, "plate_")))
    {
        if (!coloured || name_has(n, "Painted") || name_has(n, "Body Color")) return;
        look.tint_set[part] = true;
        look.tint[part] = col;
        if (!look.part[part] && part != kCarPlate) look.part[part] = 1;
    }
    else if (part >= 0)
    {
        look.part[part] = static_cast<unsigned char>(car_part_style(part, n, index));
        if (part == kCarLivery)
            look.livery = coloured ? col : (look.paint.r + look.paint.g + look.paint.b > 384 ? rgb(24, 24, 28) : rgb(240, 240, 240));
    }
}
float mp_art(void *, int t, int i, Surface &s, float x, float y, float w, float a)
{
    const GtaState::GarVehicle &gv = g.gta.gar_vehicle[g_mod_car];
    if (gv.model < 0) return 0.0f;
    const unsigned model = gar_model(gv.model).model;
    const int shape = car_shape_of_class(gar_class_name(gar_model(gv.model).cls));
    bool photo_only = false;
    const bool drawn = car_model_known(model, &photo_only);
    if (photo_only || (shape < 0 && !drawn)) return car_photo_art(model, s, x, y, w, a);
    const GarModCat &c = *gar_cat(g.gta);
    CarLook look;
    look.shape = shape < 0 ? 7 : shape;
    look.model = model;
    int pw = 0, ph = 0;
    const unsigned char *photo = car_photo(model, &pw, &ph);
    if (photo) look.paint = car_photo_colour(photo, pw, ph);
    unsigned fin = 0;
    mp_state(0, true, &fin);
    if (t == 0) fin = c.fin[i].item;   // try the focused finish on
    mp_finish_look(c, fin, look);
    // resprays after the parts they colour
    const int slots = c.model_slots[gv.cat_model];
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < slots; ++k)
        {
            const int tt = k + 1;
            const GarModCat::ModelSlot &ms = mp_slot(tt);
            const char *slot = c.slot_name[ms.slot];
            if (starts_with_text(slot, "respray_") != (pass == 1)) continue;
            int part = -1, hl = kViewNone;
            bool rear = false;
            const bool shows = car_slot_view(slot, &part, &hl, &rear);
            unsigned word = 0;
            int st;
            if (tt == t)
            {
                bool none;
                word = mp_word(t, i, &none);
                st = none ? -1 : 1;
                look.highlight = shows ? hl : kViewNone;
                // a winch is the one towing part on the front
                look.yaw = rear ? 3.14159265f + 0.6f : 0.6f;
            }
            else st = mp_state(tt, true, &word);
            if (!shows || st != 1) continue;
            int index = 0;
            for (int z = 0; z < ms.count; ++z)
                if (c.word[ms.first + z] == word) { index = z; break; }
            mp_part_look(c, slot, part, word, index, look);
        }
    const float h = w * 0.54f;
    car_draw(s, static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), look, a);
    return h;
}
void mp_footer(void *, char *out, int cap)
{
    const int n = gar_mod_changes(g.gta, g.edits, g_mod_car);
    append_text(append_uint(out, out + cap, static_cast<unsigned long long>(n)), out + cap, n == 1 ? " change to this car" : " changes to this car");
}
int mp_initial(void *, int *tab)
{
    *tab = 0;
    return -1;
}

void open_car_mods(int v)
{
    if (!gar_cat(g.gta) || v < 0 || v >= g.gta.gar_vehicle_count || g.gta.gar_vehicle[v].cat_model < 0) return;
    g_mod_car = v;
    PickerProvider pv{};
    pv.title = mp_title;
    pv.tab_count = mp_tabs;
    pv.tab_name = mp_tab;
    pv.count = mp_count;
    pv.label = mp_label;
    pv.value = mp_value;
    pv.on = mp_on;
    pv.enabled = mp_enabled;
    pv.toggle = mp_toggle;
    pv.details = mp_details;
    pv.art = mp_art;
    pv.footer = mp_footer;
    pv.initial = mp_initial;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- the nail salon (nails.py: keep one polish or none) and the shop items (items.remove), from the Wardrobe ----
int g_salon_who = 0;
int g_salon_rows[2][48];      // tab 0 manicure, 1 pedicure: index into wd_shop[0], -1 for "Natural"
int g_salon_count[2];
const char *cosmetic_label(const GtaState::WdShopRow &r)
{
    static char b[64];
    const char *n = wd_cosmetic_name(r.id);
    if (n) return n;
    char *at = append_text(b, b + sizeof b, wd_cosmetic_kind(r.kind));
    at = append_text(at, b + sizeof b, " ");
    append_hex8(at, b + sizeof b, r.id);
    return b;
}
const char *sl_title(void *) { return "Nail Salon"; }
int sl_tabs(void *) { return 2; }
const char *sl_tab(void *, int t) { return t ? "Toenails" : "Fingernails"; }
int sl_count(void *, int t) { return g_salon_count[t]; }
const char *sl_label(void *, int t, int i)
{
    const int k = g_salon_rows[t][i];
    return k < 0 ? "Natural (no polish)" : cosmetic_label(g.gta.wd_shop[0][k]);
}
bool sl_on(void *, int t, int i)
{
    const int k = g_salon_rows[t][i];
    const int keep = g.edits.nail_keep[t];
    if (keep == 0) return k >= 0 && g_salon_count[t] == 2;   // unchanged: one polish owned reads as kept
    return keep == -1 ? k < 0 : keep == k + 1;
}
void sl_toggle(void *, int t, int i)
{
    const int k = g_salon_rows[t][i];
    const int want = k < 0 ? -1 : k + 1;
    g.edits.nail_keep[t] = g.edits.nail_keep[t] == want ? 0 : want;
}
const char *sl_value(void *, int t, int i) { return sl_on(nullptr, t, i) ? "Keep" : ""; }
void sl_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    *nl = 0;
    copy_text(title, cap, sl_label(nullptr, t, i));
    (void)lines;
    copy_text(note, ncap, g_salon_rows[t][i] < 0
                              ? "Take every polish off: natural, unpolished nails, as a save that never bought a manicure. Experimental."
                              : "Keep only this polish and take the others out, so the salon isn't stuck on many. Experimental.");
}
void open_salon_picker(int)
{
    for (int t = 0; t < 2; ++t)
    {
        g_salon_count[t] = 0;
        g_salon_rows[t][g_salon_count[t]++] = -1;
        const unsigned slot = t ? 0x6d815602u : 0x908ce235u;
        for (int i = 0; i < g.gta.wd_shop_count[0]; ++i)
            if (g.gta.wd_shop[0][i].slot == slot && g_salon_count[t] < 48) g_salon_rows[t][g_salon_count[t]++] = i;
    }
    PickerProvider pv{};
    pv.title = sl_title;
    pv.tab_count = sl_tabs;
    pv.tab_name = sl_tab;
    pv.count = sl_count;
    pv.label = sl_label;
    pv.value = sl_value;
    pv.on = sl_on;
    pv.toggle = sl_toggle;
    pv.details = sl_details;
    picker_open(pv, nullptr, g.platform.play);
}

const char *sh_title(void *) { return "Shop Items"; }
int sh_tabs(void *) { return 2; }
const char *sh_tab(void *, int t) { return t ? "Jason" : "Lucia"; }
int sh_count(void *, int t) { return g.gta.wd_shop_count[t]; }
const char *sh_label(void *, int t, int i) { return cosmetic_label(g.gta.wd_shop[t][i]); }
bool sh_on(void *, int t, int i) { return !g.edits.wd_shop_remove[t][i]; }
void sh_toggle(void *, int t, int i) { g.edits.wd_shop_remove[t][i] = !g.edits.wd_shop_remove[t][i]; }
const char *sh_value(void *, int t, int i)
{
    return g.edits.wd_shop_remove[t][i] ? "Taking out" : wd_cosmetic_kind(g.gta.wd_shop[t][i].kind);
}
void sh_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    copy_text(title, cap, sh_label(nullptr, t, i));
    char *at = append_text(lines[0], lines[0] + 96, "Kind|");
    append_text(at, lines[0] + 96, wd_cosmetic_kind(g.gta.wd_shop[t][i].kind));
    *nl = 1;
    copy_text(note, ncap, "Switch off to take it out, the way the Remove button does: for a shop stuck on items an earlier edit gave.");
}
void open_shop_picker(int)
{
    PickerProvider pv{};
    pv.title = sh_title;
    pv.tab_count = sh_tabs;
    pv.tab_name = sh_tab;
    pv.count = sh_count;
    pv.label = sh_label;
    pv.value = sh_value;
    pv.on = sh_on;
    pv.toggle = sh_toggle;
    pv.details = sh_details;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- phone contacts (phonecontacts.py: put back / add) and the load-in spots (teleport.py), from the World ----
const char *phones_text(const char *code)
{
    static char b[40];
    b[0] = '\0';
    char *at = b;
    for (const char *c = code; *c; ++c)
    {
        if (c != code) at = append_text(at, b + sizeof b, *(c + 1) ? ", " : " and ");
        at = append_text(at, b + sizeof b, *c == 'j' ? "Jason" : *c == 'l' ? "Lucia" : "Nate");
    }
    return b;
}
const char *ct_title(void *) { return "Phone Contacts"; }
int ct_tabs(void *) { return 2; }
const char *ct_tab(void *, int t) { return t ? "Add" : "Put Back"; }
int ct_count(void *, int t) { return t ? g.gta.contact_add_count : g.gta.contact_restore_count; }
const char *ct_label(void *, int t, int i) { return t ? g.gta.contact_add[i].name : g.gta.contact_restore[i].name; }
bool ct_on(void *, int t, int i) { return t ? g.edits.contact_add[i] : g.edits.contact_restore[i]; }
void ct_toggle(void *, int t, int i) { bool &b = t ? g.edits.contact_add[i] : g.edits.contact_restore[i]; b = !b; }
const char *ct_value(void *, int t, int i) { return phones_text(t ? g.gta.contact_add[i].phones : g.gta.contact_restore[i].phones); }
void ct_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const GtaState::Contact &c = t ? g.gta.contact_add[i] : g.gta.contact_restore[i];
    copy_text(title, cap, c.name);
    char *at = append_text(lines[0], lines[0] + 96, "Phones|");
    append_text(at, lines[0] + 96, phones_text(c.phones));
    *nl = 1;
    copy_text(note, ncap, t ? "Not on the phones yet. Added the way the game adds one. It may call about something that hasn't started yet. Experimental."
                            : "The story took this contact off the phones. Put back on the phones the game shows it on. Experimental.");
}
void open_contacts_picker()
{
    PickerProvider pv{};
    pv.title = ct_title;
    pv.tab_count = ct_tabs;
    pv.tab_name = ct_tab;
    pv.count = ct_count;
    pv.label = ct_label;
    pv.value = ct_value;
    pv.on = ct_on;
    pv.toggle = ct_toggle;
    pv.details = ct_details;
    picker_open(pv, nullptr, g.platform.play);
}

int g_tp_list[2][128];
int g_tp_count[2];
const char *tp_title(void *) { return "Load-in Position"; }
int tp_tabs(void *) { return 2; }
const char *tp_tab(void *, int t) { return t ? "Other Places" : "Save Spots"; }
int tp_count(void *, int t) { return g_tp_count[t]; }
const char *tp_label(void *, int t, int i) { return g.gta.tp_spot[g_tp_list[t][i]].label; }
bool tp_on(void *, int t, int i) { return g.edits.tp_spot == g_tp_list[t][i] + 1; }
void tp_toggle(void *, int t, int i)
{
    const int k = g_tp_list[t][i] + 1;
    g.edits.tp_spot = g.edits.tp_spot == k ? 0 : k;
}
const char *tp_value(void *, int t, int i) { return g.gta.tp_spot[g_tp_list[t][i]].area; }
void tp_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const GtaState::TpSpot &sp = g.gta.tp_spot[g_tp_list[t][i]];
    copy_text(title, cap, sp.label);
    char *at = append_text(lines[0], lines[0] + 96, "Area|");
    append_text(at, lines[0] + 96, sp.area);
    *nl = 1;
    copy_text(note, ncap, sp.save ? "Where the game itself loaded a player in. Only the character the save was made as moves. Experimental."
                                  : "Ground at a place the game recorded a crime at. Only the character the save was made as moves. Experimental.");
}
void open_teleport_picker()
{
    g_tp_count[0] = g_tp_count[1] = 0;
    for (int i = 0; i < g.gta.tp_spot_count; ++i)
    {
        const int tb = g.gta.tp_spot[i].save ? 0 : 1;
        g_tp_list[tb][g_tp_count[tb]++] = i;
    }
    PickerProvider pv{};
    pv.title = tp_title;
    pv.tab_count = tp_tabs;
    pv.tab_name = tp_tab;
    pv.count = tp_count;
    pv.label = tp_label;
    pv.value = tp_value;
    pv.on = tp_on;
    pv.toggle = tp_toggle;
    pv.details = tp_details;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- the raw save browser (savebrowse.py): sections, then objects and arrays, numbers and true/false values ----
struct RawItem
{
    char key[64];      // an object key, or an array index as text
    bool is_index;
    char label[64];
    char kind[8];      // object, array, text, bool, int, float, null
    char raw[72];
    int count;
    char ro[96];       // why it is read-only ("" when it can change)
    bool range;
    double lo, hi;
    char id[24];       // other games: the value's id (an edit is sent with it)
    // a search result: where it is (its file, its parent's path, its place there)
    char fsec[12];
    char ffile[48];
    char fpath[320];
    int findex;
    char where[64];
};
struct RawStep
{
    char key[64];
    bool is_index;
};
struct RawBrowser
{
    bool sections;     // the section list
    char section[12];
    char section_name[48];
    RawStep path[24];
    int depth;
    RawItem items[200];
    int count, total;
    char ro[96];       // the section's read-only reason
    bool reopen;
    int pending_item;  // the item the number dialog edits
    bool found;        // the list is search results
    bool found_more;   // more matched than are listed
    char query[48];
    int focus;         // the item the list opens at, or -1
} g_rb;
bool g_text_search = false;   // the keyboard is for the Save Data search

// number text for the raw browser without libc: parse a JSON number, write one with up to two decimals
double rb_atof(const char *s)
{
    double v = 0.0, sign = 1.0;
    if (*s == '-') { sign = -1.0; ++s; }
    while (*s >= '0' && *s <= '9') v = v * 10.0 + (*s++ - '0');
    if (*s == '.')
    {
        ++s;
        double f = 0.1;
        while (*s >= '0' && *s <= '9') { v += (*s++ - '0') * f; f *= 0.1; }
    }
    if (*s == 'e' || *s == 'E')
    {
        ++s;
        int es = 1, ex = 0;
        if (*s == '-') { es = -1; ++s; } else if (*s == '+') ++s;
        while (*s >= '0' && *s <= '9') ex = ex * 10 + (*s++ - '0');
        while (ex-- > 0) v = es > 0 ? v * 10.0 : v / 10.0;
    }
    return v * sign;
}
char *rb_fmt(char *at, char *limit, double v, bool two)
{
    if (v < 0) { at = append_text(at, limit, "-"); v = -v; }
    const unsigned long long cents = static_cast<unsigned long long>(v * 100.0 + 0.5);
    at = append_uint(at, limit, cents / 100);
    const unsigned long long c = cents % 100;
    if (two || c)
    {
        at = append_text(at, limit, ".");
        at = append_uint(at, limit, c / 10);
        if (two || c % 10) at = append_uint(at, limit, c % 10);
    }
    return at;
}

void open_number(const Row &r, float anchor_y);
const char *rb_ws(const char *p, const char *limit)
{
    while (p < limit && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    return p;
}

bool submit_raw(const char *section, const char *path, int offset)
{
    static Job job;
    job = Job{};
    job.kind = JobKind::RawNode;
    job_for_open_save(job);
    Game *game = open_game();
    job.game = game ? game->kind : GameKind::Unknown;
    copy_text(job.raw_section, sizeof job.raw_section, section);
    copy_text(job.raw_path, sizeof job.raw_path, path);
    job.raw_offset = offset;
    gar_cat_live(g.gta.gar_cat); // the worker reads the next mod catalogue into the other copy
    const bool ok = g.platform.submit && g.platform.submit(job);
    if (!ok) return false;
    g.running = JobKind::RawNode;
    g.modal = Modal::Busy;
    copy_text(g.busy_text, sizeof g.busy_text, "Reading save data\xE2\x80\xA6");
    return true;
}

void raw_path_json(char *out, int cap, int depth, const RawItem *extra)
{
    char *at = append_text(out, out + cap, "[");
    for (int i = 0; i < depth + (extra ? 1 : 0); ++i)
    {
        const bool idx = i < depth ? g_rb.path[i].is_index : extra->is_index;
        const char *k = i < depth ? g_rb.path[i].key : extra->key;
        if (i) at = append_text(at, out + cap, ",");
        if (idx) at = append_text(at, out + cap, k);
        else
        {
            at = append_text(at, out + cap, "\"");
            at = append_text(at, out + cap, k);
            at = append_text(at, out + cap, "\"");
        }
    }
    append_text(at, out + cap, "]");
}

// the edit staged for an item, or -1
int raw_edit_of(const RawItem &it)
{
    char path[1024];
    raw_path_json(path, sizeof path, g_rb.depth, &it);
    for (int i = 0; i < g.edits.raw_count; ++i)
        if (same_text(g.edits.raw[i].section, g_rb.section) && same_text(g.edits.raw[i].path, path)) return i;
    return -1;
}

void raw_stage(const RawItem &it, const char *value)
{
    int i = raw_edit_of(it);
    if (i < 0)
    {
        if (g.edits.raw_count >= 24) { play(Cue::Error); return; }
        i = g.edits.raw_count++;
        GtaEdits::RawEdit &r = g.edits.raw[i];
        r = GtaEdits::RawEdit{};
        copy_text(r.section, sizeof r.section, g_rb.section);
        raw_path_json(r.path, sizeof r.path, g_rb.depth, &it);
        copy_text(r.old, sizeof r.old, it.raw);
        copy_text(r.label, sizeof r.label, it.label[0] ? it.label : it.key);
        copy_text(r.id, sizeof r.id, it.id);
    }
    GtaEdits::RawEdit &r = g.edits.raw[i];
    if (same_text(value, r.old) || (same_text(value, "true") && same_text(r.old, "true")) || (same_text(value, "false") && same_text(r.old, "false")))
    {
        for (int k = i; k + 1 < g.edits.raw_count; ++k) g.edits.raw[k] = g.edits.raw[k + 1];   // back to what it was
        --g.edits.raw_count;
        return;
    }
    copy_text(r.value, sizeof r.value, value);
}

// parse the node / section JSON into g_rb
void raw_parse(const char *body, int n)
{
    const char *limit = body + n;
    g_rb.count = 0;
    g_rb.total = 0;
    g_rb.ro[0] = '\0';
    if (g_rb.sections)
    {
        const char *p = find_array(body, limit, "\"sections\"");
        while (p && p < limit && g_rb.count < 200)
        {
            p = rb_ws(p, limit);
            if (p < limit && *p == ',') p = rb_ws(p + 1, limit);
            if (p >= limit || *p != '{') break;
            const char *close = find_text(p + 1, limit, "}");
            if (!close) break;
            RawItem &it = g_rb.items[g_rb.count++];
            it = RawItem{};
            read_string(p, close + 1, "\"hash\":", it.key, sizeof it.key);
            if (!read_string(p, close + 1, "\"name\":", it.label, sizeof it.label)) it.label[0] = '\0';
            read_string(p, close + 1, "\"readOnly\":", it.ro, sizeof it.ro);
            copy_text(it.kind, sizeof it.kind, "object");
            read_int_value(p, close + 1, "\"bytes\":", &it.count);
            p = close + 1;
        }
        g_rb.total = g_rb.count;
        return;
    }
    if (g_rb.found)
    {
        g_rb.found_more = read_bool(body, limit, "\"more\":");
        const char *p = find_array(body, limit, "\"found\"");
        while (p && p < limit && g_rb.count < 100)
        {
            p = rb_ws(p, limit);
            if (p < limit && *p == ',') p = rb_ws(p + 1, limit);
            if (p >= limit || *p != '{') break;
            // the item's own closing brace, past its path array and any quoted text
            const char *q = p + 1;
            bool in = false;
            int depth = 0;
            for (; q < limit; ++q)
            {
                if (in) { if (*q == '\\') ++q; else if (*q == '"') in = false; continue; }
                if (*q == '"') in = true;
                else if (*q == '[') ++depth;
                else if (*q == ']') --depth;
                else if (*q == '}' && depth == 0) break;
            }
            if (q >= limit) break;
            RawItem &it = g_rb.items[g_rb.count];
            it = RawItem{};
            read_string(p, q + 1, "\"section\":", it.fsec, sizeof it.fsec);
            read_string(p, q + 1, "\"file\":", it.ffile, sizeof it.ffile);
            read_int_value(p, q + 1, "\"index\":", &it.findex);
            read_string(p, q + 1, "\"label\":", it.label, sizeof it.label);
            read_string(p, q + 1, "\"where\":", it.where, sizeof it.where);
            read_string(p, q + 1, "\"kind\":", it.kind, sizeof it.kind);
            read_string(p, q + 1, "\"raw\":", it.raw, sizeof it.raw);
            read_int_value(p, q + 1, "\"count\":", &it.count);
            // the path array as it was sent (it goes back as the browse path)
            const char *pa = find_text(p, q + 1, "\"path\":[");
            bool fits = false;
            if (pa)
            {
                pa += 7;   // at the '['
                const char *pe = pa + 1;
                bool ins = false;
                for (; pe < q; ++pe)
                {
                    if (ins) { if (*pe == '\\') ++pe; else if (*pe == '"') ins = false; continue; }
                    if (*pe == '"') ins = true;
                    else if (*pe == ']') break;
                }
                const int plen = static_cast<int>(pe - pa) + 1;
                if (pe < q && plen < static_cast<int>(sizeof it.fpath))
                {
                    for (int k = 0; k < plen; ++k) it.fpath[k] = pa[k];
                    it.fpath[plen] = '\0';
                    fits = true;
                }
            }
            if (fits && it.fsec[0]) ++g_rb.count;   // one too deep to go to is left out
            p = q + 1;
        }
        g_rb.total = g_rb.count;
        return;
    }
    read_int_value(body, limit, "\"total\":", &g_rb.total);
    const char *items = find_text(body, limit, "\"items\":[");
    const char *hdr_end = items ? items : limit;
    read_string(body, hdr_end, "\"readOnly\":", g_rb.ro, sizeof g_rb.ro);
    const char *p = items ? items + 9 : nullptr;
    while (p && p < limit && g_rb.count < 200)
    {
        p = rb_ws(p, limit);
        if (p < limit && *p == ',') p = rb_ws(p + 1, limit);
        if (p >= limit || *p != '{') break;
        // the item ends at its own closing brace (raw strings are escaped, no nesting)
        const char *q = p + 1;
        bool in = false;
        for (; q < limit; ++q)
        {
            if (in) { if (*q == '\\') ++q; else if (*q == '"') in = false; continue; }
            if (*q == '"') in = true;
            else if (*q == '}') break;
        }
        if (q >= limit) break;
        RawItem &it = g_rb.items[g_rb.count++];
        it = RawItem{};
        if (!read_string(p, q + 1, "\"key\":", it.key, sizeof it.key))
        {
            int k = 0;
            read_int_value(p, q + 1, "\"key\":", &k);
            char *at = append_uint(it.key, it.key + sizeof it.key, static_cast<unsigned long long>(k));
            (void)at;
            it.is_index = true;
        }
        read_string(p, q + 1, "\"label\":", it.label, sizeof it.label);
        read_string(p, q + 1, "\"kind\":", it.kind, sizeof it.kind);
        read_string(p, q + 1, "\"raw\":", it.raw, sizeof it.raw);
        read_int_value(p, q + 1, "\"count\":", &it.count);
        read_string(p, q + 1, "\"readOnly\":", it.ro, sizeof it.ro);
        read_string(p, q + 1, "\"id\":", it.id, sizeof it.id);
        const char *mn = find_text(p, q + 1, "\"min\":"), *mx = find_text(p, q + 1, "\"max\":");
        if (mn && mx)
        {
            it.range = true;
            it.lo = rb_atof(mn + 6);
            it.hi = rb_atof(mx + 6);
        }
        p = q + 1;
    }
}

bool raw_container(const RawItem &it) { return same_text(it.kind, "object") || same_text(it.kind, "array"); }
bool raw_editable(const RawItem &it)
{
    return !g_rb.ro[0] && !it.ro[0] &&
           (same_text(it.kind, "int") || same_text(it.kind, "float") || same_text(it.kind, "bool") || (same_text(it.kind, "text") && it.id[0]));
}
bool rb_can_find() { return open_game() && open_game()->kind != GameKind::Gta6; }
// the top row: Search (the file list of a game but GTA VI), All Files (search results), Back (in a file)
int rb_up() { return g_rb.sections ? (rb_can_find() ? 1 : 0) : 1; }
const char *rb_top_label()
{
    if (g_rb.sections) return "Search All Files";
    if (g_rb.found) return "All Files";
    return g_rb.depth ? "Back" : (rb_can_find() ? "All Files" : "All Sections");
}
const char *rb_title(void *)
{
    if (g_rb.found)
    {
        static char t[96];
        char *at = append_text(t, t + sizeof t, g_rb.count ? "Found: " : "Nothing Found: ");
        at = append_text(at, t + sizeof t, "\xE2\x80\x9C");
        at = append_text(at, t + sizeof t, g_rb.query);
        append_text(at, t + sizeof t, "\xE2\x80\x9D");
        return t;
    }
    return g_rb.sections ? (rb_can_find() ? "Save Files" : "Save Data") : (g_rb.section_name[0] ? g_rb.section_name : g_rb.section);
}
int rb_initial(void *, int *tab)
{
    *tab = 0;
    return g_rb.focus >= 0 && g_rb.focus < g_rb.count ? g_rb.focus + rb_up() : -1;
}
// a search result's parent path (the JSON array sent with it) as the browser's steps; false when it doesn't fit
bool rb_steps_of(const char *pj)
{
    int depth = 0;
    const char *p = pj;
    if (*p++ != '[') return false;
    while (*p && *p != ']')
    {
        while (*p == ' ' || *p == ',') ++p;
        if (*p == ']') break;
        if (depth >= 24) return false;
        RawStep &st = g_rb.path[depth];
        int k = 0;
        if (*p == '"')
        {
            ++p;
            while (*p && *p != '"')
            {
                if (*p == '\\' && p[1]) ++p;
                if (k + 1 >= static_cast<int>(sizeof st.key)) return false;
                st.key[k++] = *p++;
            }
            if (*p != '"') return false;
            ++p;
            st.is_index = false;
        }
        else
        {
            while ((*p >= '0' && *p <= '9') || *p == '-')
            {
                if (k + 1 >= static_cast<int>(sizeof st.key)) return false;
                st.key[k++] = *p++;
            }
            if (!k) return false;
            st.is_index = true;
        }
        st.key[k] = '\0';
        ++depth;
    }
    g_rb.depth = depth;
    return true;
}
int rb_count(void *, int) { return g_rb.count + rb_up(); }
const char *rb_label(void *, int, int i)
{
    if (rb_up() && i == 0) return rb_top_label();
    const RawItem &it = g_rb.items[i - rb_up()];
    return it.label[0] ? it.label : it.key;
}
const char *rb_value(void *, int, int i)
{
    static char v[80];
    if (rb_up() && i == 0) return "";
    const RawItem &it = g_rb.items[i - rb_up()];
    if (g_rb.found) return raw_container(it) ? "" : it.raw;
    if (g_rb.sections)
    {
        if (it.ro[0]) return "Read only";
        char *at = append_uint(v, v + sizeof v, static_cast<unsigned long long>(it.count / 1024 + 1));
        append_text(at, v + sizeof v, " KB");
        return v;
    }
    if (raw_container(it))
    {
        char *at = append_uint(v, v + sizeof v, static_cast<unsigned long long>(it.count));
        append_text(at, v + sizeof v, it.count == 1 ? " item" : " items");
        return v;
    }
    const int e = raw_edit_of(it);
    if (e >= 0)
    {
        char *at = append_text(v, v + sizeof v, "\xE2\x97\x8F ");
        append_text(at, v + sizeof v, g.edits.raw[e].value);
        return v;
    }
    return it.raw;
}
void rb_details(void *, int, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    *nl = 0;
    if (rb_up() && i == 0)
    {
        copy_text(title, cap, rb_top_label());
        copy_text(note, ncap, g_rb.sections ? "Find a value or a group by its name or its value, in every file of the save. Triangle searches only the list on screen."
                              : g_rb.found ? (g_rb.found_more ? "The first 100 found are listed. Search again with more of the name to find fewer."
                                                              : "Back to the save's files.")
                                           : "Go up one level.");
        return;
    }
    const RawItem &it = g_rb.items[i - rb_up()];
    copy_text(title, cap, it.label[0] ? it.label : it.key);
    if (g_rb.found)
    {
        char *fa = append_text(lines[0], lines[0] + 96, "File|");
        append_text(fa, lines[0] + 96, it.ffile);
        *nl = 1;
        if (it.where[0])
        {
            char *wa = append_text(lines[1], lines[1] + 96, "In|");
            append_text(wa, lines[1] + 96, it.where);
            *nl = 2;
        }
        char *ka = append_text(lines[*nl], lines[*nl] + 96, "Kind|");
        append_text(ka, lines[*nl] + 96, it.kind);
        ++*nl;
        copy_text(note, ncap, "Press X to go to it.");
        return;
    }
    char *at = append_text(lines[0], lines[0] + 96, "Key|");
    append_text(at, lines[0] + 96, it.key);
    at = append_text(lines[1], lines[1] + 96, "Kind|");
    append_text(at, lines[1] + 96, it.kind);
    *nl = 2;
    if (it.range)
    {
        char *ra = append_text(lines[2], lines[2] + 96, "Range|");
        ra = rb_fmt(ra, lines[2] + 96, it.lo, false);
        ra = append_text(ra, lines[2] + 96, " to ");
        rb_fmt(ra, lines[2] + 96, it.hi, false);
        *nl = 3;
    }
    const char *ro = it.ro[0] ? it.ro : g_rb.ro;
    if (ro[0])
    {
        char *n2 = append_text(note, note + ncap, "Read only: ");
        append_text(n2, note + ncap, ro);
    }
    else if (raw_editable(it))
    {
        copy_text(note, ncap, same_text(it.kind, "bool") ? "Press X to switch it. Changed in place, the way the game wrote it. Expert."
                                                         : "Press X to change it. Changed in place, the way the game wrote it. Expert.");
    }
    else if (raw_container(it))
    {
        copy_text(note, ncap, "Press X to open.");
    }
}
bool rb_pick(void *, int, int i)
{
    g_rb.focus = -1;
    if (rb_up() && i == 0 && g_rb.sections)
    {
        // the search text, then the results
        g_text_search = true;
        g_text_raw = g_text_field = -1;
        keyboard_open(g_text_kb, "Search All Files", g_rb.query, false, 40);
        play(Cue::OpenDialog);
        return true;
    }
    if (rb_up() && i == 0 && g_rb.found)
    {
        g_rb.found = false;
        g_rb.sections = true;
        submit_raw("", "", 0);
        return true;
    }
    if (g_rb.found)
    {
        // go to it: its file, its parent, the page it is on, with it chosen
        const RawItem it = g_rb.items[i - rb_up()];
        if (!rb_steps_of(it.fpath)) { play(Cue::Error); return false; }
        g_rb.found = false;
        g_rb.sections = false;
        copy_text(g_rb.section, sizeof g_rb.section, it.fsec);
        copy_text(g_rb.section_name, sizeof g_rb.section_name, it.ffile);
        const int offset = it.findex / 200 * 200;
        g_rb.focus = it.findex - offset;
        submit_raw(g_rb.section, it.fpath, offset);
        return true;
    }
    if (rb_up() && i == 0)
    {
        char path[1024];
        if (g_rb.depth == 0) { g_rb.sections = true; submit_raw("", "", 0); return true; }
        --g_rb.depth;
        raw_path_json(path, sizeof path, g_rb.depth, nullptr);
        submit_raw(g_rb.section, path, 0);
        return true;
    }
    RawItem &it = g_rb.items[i - rb_up()];
    if (g_rb.sections)
    {
        g_rb.sections = false;
        copy_text(g_rb.section, sizeof g_rb.section, it.key);
        copy_text(g_rb.section_name, sizeof g_rb.section_name, it.label);
        g_rb.depth = 0;
        submit_raw(g_rb.section, "[]", 0);
        return true;
    }
    if (raw_container(it))
    {
        if (g_rb.depth >= 24) { play(Cue::Error); return false; }
        RawStep &st = g_rb.path[g_rb.depth++];
        copy_text(st.key, sizeof st.key, it.key);
        st.is_index = it.is_index;
        char path[1024];
        raw_path_json(path, sizeof path, g_rb.depth, nullptr);
        submit_raw(g_rb.section, path, 0);
        return true;
    }
    if (!raw_editable(it)) { play(Cue::Error); return false; }
    if (same_text(it.kind, "text"))
    {
        // the keyboard, then back to the browser
        g_text_raw = i - rb_up();
        g_text_field = -1;
        g_rb.focus = g_text_raw;
        const int e = raw_edit_of(it);
        char cur[128];
        if (e >= 0)
        {
            // the staged value is JSON: its text without the quotes and escapes
            const char *v = g.edits.raw[e].value;
            int k = 0;
            for (const char *q = v + 1; *q && q[1] && k < 126; ++q) { if (*q == '\\' && q[1]) ++q; cur[k++] = *q; }
            cur[k] = '\0';
        }
        else copy_text(cur, sizeof cur, it.raw);
        keyboard_open(g_text_kb, it.label[0] ? it.label : it.key, cur, false, 64);
        play(Cue::OpenDialog);
        return true;
    }
    if (same_text(it.kind, "bool"))
    {
        const int e = raw_edit_of(it);
        const bool cur = e >= 0 ? same_text(g.edits.raw[e].value, "true") : same_text(it.raw, "true");
        raw_stage(it, cur ? "false" : "true");
        return false;
    }
    // a number: the number dialog, then back to the browser
    g_rb.pending_item = i - rb_up();
    g_rb.focus = g_rb.pending_item;
    g_rb.reopen = true;
    Row r{};
    r.id = RowId::RawValue;
    r.index = g_rb.pending_item;
    copy_text(r.label, sizeof r.label, it.label[0] ? it.label : it.key);
    open_number(r, 540.0f);
    return true;
}

void open_raw_picker()
{
    PickerProvider pv{};
    pv.title = rb_title;
    pv.count = rb_count;
    pv.label = rb_label;
    pv.value = rb_value;
    pv.details = rb_details;
    pv.pick = rb_pick;
    pv.initial = rb_initial;
    picker_open(pv, nullptr, g.platform.play);
}

// ---- body sliders (charlooks.py BODY SLIDERS): Left / Right step through the amounts, with "Off" (no kit on that
// control) where 0 falls; what each slider does, from Save Garage's own help ----
constexpr float kSliderTrackW = 220.0f;

const char *slider_help(const char *name)
{
    static const char *const kHelp[][2] = {
        {"Belly: roundness", "Rounds the belly, from a light change (0.2) to the strongest (1.0)."},
        {"Breasts: plastic", "Makes the breasts larger, rounder and higher, from the base look (0) to the strongest (1.0)."},
        {"Breasts: spacing", "Sets how far apart the breasts sit, from -1.0 at one end to +1.0 at the other."},
        {"Butt: shape", "Changes the shape of the butt, from a light change (0.1) to the strongest (1.0)."},
        {"Chest: height", "Sets the chest lower (-1.0) or higher (+1.0) on the body."},
        {"Chest: lift", "Makes the chest sag more (-1.0) or sit more lifted (+1.0)."},
        {"Chest: volume", "Makes the chest smaller (-1.0) or bigger (+1.0)."},
        {"Hip: height", "Sets the hips lower (-1.0) or higher (+1.0) on the body."},
        {"Muscle: belly", "0 is the base look, 1.0 the most muscle on the stomach (abs)."},
        {"Muscle: biceps", "0 is the base look, 1.0 the most muscle on the front of the upper arms."},
        {"Muscle: obliques", "0 is the base look, 1.0 the most muscle on the sides of the waist."},
        {"Muscle: triceps", "0 is the base look, 1.0 the most muscle on the back of the upper arms."},
        {"Thigh: upper width", "Widens the tops of the thighs, from the base look (0) to the widest (1.0)."},
        {"Weight: belly", "Makes the stomach slimmer (-1.0) or rounder (+1.0)."},
        {"Weight: hip", "Makes the hips narrower (-1.0) or fuller (+1.0)."},
        {"Weight: obliques", "Makes the sides of the waist slimmer (-1.0) or fuller (+1.0)."},
    };
    for (const auto &h : kHelp)
        if (same_text(name, h[0])) return h[1];
    static char buf[160];
    // the rest follow the same pattern: "Muscle: <part>" 0 to 1.0, "Weight: <part>" thinner to fuller
    const char *colon = find_text(name, name + text_length(name), ": ");
    const char *part = colon ? colon + 2 : name;
    char *at = buf;
    char *const lim = buf + sizeof buf;
    if (find_text(name, name + 8, "Muscle: ") == name)
    {
        at = append_text(at, lim, "0 is the base look, 1.0 the most muscle on the ");
        at = append_text(at, lim, part);
        append_text(at, lim, ".");
    }
    else if (find_text(name, name + 8, "Weight: ") == name)
    {
        at = append_text(at, lim, "Makes the ");
        at = append_text(at, lim, part);
        append_text(at, lim, " thinner (-1.0) or fuller (+1.0).");
    }
    else
    {
        copy_text(buf, sizeof buf, "A body control the game doesn't name. Try small steps and check in the game.");
    }
    return buf;
}

void fmt_amount(char *out, int cap, int tenths, bool off)
{
    if (off)
    {
        copy_text(out, cap, "Off");
        return;
    }
    char *at = append_text(out, out + cap, tenths > 0 ? "+" : tenths < 0 ? "-" : "");
    const int a = tenths < 0 ? -tenths : tenths;
    at = append_uint(at, out + cap, static_cast<unsigned long long>(a / 10));
    at = append_text(at, out + cap, ".");
    append_uint(at, out + cap, static_cast<unsigned long long>(a % 10));
}

// the slider's stops: its amounts in order, "Off" before the first amount at 0 or above. A stop is an amount index or -1.
int slider_off_stop(const GtaState::BodySlider &b)
{
    int z = 0;
    while (z < b.count && b.amount[z] < 0) ++z;
    return z;
}
int slider_stop_of(const GtaState::BodySlider &b, int amount_index)
{
    const int z = slider_off_stop(b);
    return amount_index < 0 ? z : amount_index < z ? amount_index : amount_index + 1;
}
int slider_amount_of(const GtaState::BodySlider &b, int stop)
{
    const int z = slider_off_stop(b);
    return stop == z ? -1 : stop < z ? stop : stop - 1;
}

int slider_shown(const GtaState &s, const GtaEdits &e, int who, int k)
{
    const int pick = e.shape_pick[who][k];
    return pick ? pick - 2 : s.shape_now[who][k];
}

void step_slider(const Row &r, int dir)
{
    if (r.id != RowId::Shape || !r.enabled)
    {
        play(Cue::CannotMove);
        return;
    }
    const int who = r.index / kSliders, k = r.index % kSliders;
    const GtaState::BodySlider &b = g.gta.sliders[k];
    const int stop = slider_stop_of(b, slider_shown(g.gta, g.edits, who, k)) + dir;
    if (stop < 0 || stop > b.count)
    {
        play(Cue::CannotMove);
        return;
    }
    const int a = slider_amount_of(b, stop);
    g.edits.shape_pick[who][k] = a == g.gta.shape_now[who][k] ? 0 : static_cast<signed char>(a + 2);
    play(Cue::Move);
}

void slider_track(Surface &s, const Row &r, float right, float cy, bool focused)
{
    const int who = r.index / kSliders, k = r.index % kSliders;
    const GtaState::BodySlider &b = g.gta.sliders[k];
    const float x0 = right - kSliderTrackW, w = kSliderTrackW;
    const float t = b.count ? static_cast<float>(slider_stop_of(b, slider_shown(g.gta, g.edits, who, k))) / b.count : 0.0f;
    const float t0 = b.count ? static_cast<float>(slider_off_stop(b)) / b.count : 0.0f;
    const float alpha = r.enabled ? 1.0f : 0.4f;
    fill_round_rect(s, x0, cy - 2.0f, w, 4.0f, 2.0f, A(with_alpha(rgb(255, 255, 255), 0.22f * alpha)));
    const float a = x0 + w * (t < t0 ? t : t0), z = x0 + w * (t < t0 ? t0 : t);
    if (z - a > 0.5f)
    {
        fill_round_rect(s, a, cy - 2.0f, z - a, 4.0f, 2.0f, A(with_alpha(rgb(255, 255, 255), 0.85f * alpha)));
    }
    fill_rect(s, x0 + w * t0 - 1.0f, cy - 7.0f, 2.0f, 14.0f, A(with_alpha(rgb(255, 255, 255), 0.35f * alpha)));
    fill_circle(s, x0 + w * t, cy, focused ? 11.0f : 9.0f, A(with_alpha(rgb(255, 255, 255), alpha)));
    const Color vc = !r.enabled ? theme::kDisabled : r.edited ? theme::kText : theme::kValue;
    const float vw = draw_text_right(s, theme::kValueWeight, theme::kValueSize, x0 - 28.0f, cy + 9.0f, r.value, A(vc));
    if (r.edited)
    {
        fill_circle(s, x0 - 28.0f - vw - 16.0f, cy, 4.0f, A(rgb(120, 180, 255)));
    }
}

void build_editor_rows()
{
    Game *game = open_game();
    if (!game || g.editor_nav < 0 || g.editor_nav >= g.category_count)
    {
        return;
    }
    const Category cat = g.categories[g.editor_nav];
    GtaState &s = g.gta;
    GtaEdits &e = g.edits;
    char buffer[96];

    switch (cat)
    {
    case Category::About:
        return; // drawn as a centred message
    case Category::Money:
    {
        // Lucia's and Jason's cash, then the shared BuckMe account, Family Savings, the safehouse stash and pending.
        int shown = 0;
        const char *kOrder[] = {"cash", "bank", "savings", "stash", "pending"};
        bool header_shared = false;
        for (const char *kind : kOrder)
        {
            for (int i = 0; i < s.money_count; ++i)
            {
                const GtaMoney &m = s.money[i];
                if (!money_editable(m) || !same_text(m.kind, kind))
                {
                    continue;
                }
                const bool cash = same_text(kind, "cash");
                if (!cash && !header_shared)
                {
                    add_row(RowKind::Header, RowId::None, 0, "Accounts").enabled = false;
                    header_shared = true;
                }
                const char *label = cash ? (m.inv == 0 ? "Lucia's Cash" : "Jason's Cash")
                                    : same_text(kind, "bank") ? "BuckMe Balance"
                                    : same_text(kind, "savings") ? "Family Savings"
                                    : same_text(kind, "stash") ? "Safehouse Stash"
                                                               : "BuckMe Pending";
                Row &r = add_row(RowKind::Number, RowId::Money, i, label);
                const unsigned long long value = e.money_set[i] ? e.money[i] : m.value;
                r.edited = e.money_set[i] && e.money[i] != m.value;
                format_money(r.value, sizeof r.value, value);
                const bool stacks = e.money_stacks[i] && m.max_stacks > m.max;
                char max[40];
                format_money(max, sizeof max, stacks ? m.max_stacks : m.max);
                char *at = r.desc;
                char *end = r.desc + sizeof r.desc;
                if (same_text(kind, "bank") && m.tier[0])
                {
                    char tier[16];
                    copy_text(tier, sizeof tier, m.tier);
                    if (tier[0] >= 'a' && tier[0] <= 'z')
                    {
                        tier[0] = static_cast<char>(tier[0] - 32);
                    }
                    at = append_text(at, end, tier);
                    at = append_text(at, end, " tier. ");
                }
                at = append_text(at, end, "Up to ");
                at = append_text(at, end, max);
                at = append_text(at, end, same_text(kind, "pending") ? ", paid into BuckMe in chunks." : ".");
                if (r.edited)
                {
                    char was[40];
                    format_money(was, sizeof was, m.value);
                    at = append_text(at, end, " Currently ");
                    at = append_text(at, end, was);
                    append_text(at, end, ".");
                }
                ++shown;
                if (m.max_stacks > m.max && (same_text(kind, "bank") || same_text(kind, "pending")))
                {
                    Row &t = add_row(RowKind::Toggle, RowId::MoneyStacks, i,
                                     same_text(kind, "bank") ? "Allow Extra Stacks" : "Allow Larger Chunks");
                    t.on = t.edited = e.money_stacks[i];
                    char top[40];
                    format_money(top, sizeof top, m.max_stacks);
                    char *q = append_text(t.desc, t.desc + sizeof t.desc, "Experimental: raises the limit to ");
                    q = append_text(q, t.desc + sizeof t.desc, top);
                    append_text(q, t.desc + sizeof t.desc,
                                same_text(kind, "bank") ? ". BuckMe shows the extra $85,000 stacks, but the game may not let you spend them."
                                                        : ". BuckMe pays it out in fewer, larger payments.");
                }
                if (same_text(kind, "bank") && (m.extra_limit > 0 || m.stuck > 0))
                {
                    Row &t = add_row(RowKind::Toggle, RowId::MoneyRepair, i, "Fix the BuckMe Limit");
                    t.on = t.edited = e.money_repair[i];
                    copy_text(t.desc, sizeof t.desc,
                              "An older edit made BuckMe money that can't be spent. "
                              "This puts the game's own limit back.");
                }
            }
        }
        if (shown == 0)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "No money found in this save");
            r.enabled = false;
        }
        return;
    }
    case Category::Health:
    {
        if (!s.world_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Health and armour aren't available for this save");
            r.enabled = false;
            return;
        }
        Row &h = add_row(RowKind::Number, RowId::Health, 0, "Health");
        const int current = static_cast<int>(s.health + 0.5f);
        const int value = e.health_set ? e.health : current;
        h.edited = e.health_set && e.health != current;
        char *at = h.value;
        at = append_uint(at, h.value + sizeof h.value, static_cast<unsigned long long>(value));
        at = append_text(at, h.value + sizeof h.value, " / ");
        append_uint(at, h.value + sizeof h.value, static_cast<unsigned long long>(s.health_max + 0.5f));
        copy_text(h.desc, sizeof h.desc, "Set your health from 1 to 250.");

        Row &a = add_row(RowKind::Toggle, RowId::Armour, 0, "Refill Armour");
        a.on = e.armour_full;
        a.edited = e.armour_full;
        at = append_text(a.desc, a.desc + sizeof a.desc, "Armour is at ");
        at = append_uint(at, a.desc + sizeof a.desc, static_cast<unsigned long long>(s.armour + 0.5f));
        at = append_text(at, a.desc + sizeof a.desc, " of ");
        at = append_uint(at, a.desc + sizeof a.desc, static_cast<unsigned long long>(s.armour_max + 0.5f));
        append_text(at, a.desc + sizeof a.desc, ". Turn on to fill every armour piece.");
        return;
    }
    case Category::Items:
    {
        Row &a = add_row(RowKind::Toggle, RowId::Ammo, 0, "Refill All Ammo");
        a.on = a.edited = e.ammo_refill;
        copy_text(a.desc, sizeof a.desc, "Fill every weapon you carry to a full load of ammo.");
        Row &c = add_row(RowKind::Toggle, RowId::Consumables, 0, "Fill All Consumables");
        c.on = c.edited = e.consumables_all;
        copy_text(c.desc, sizeof c.desc, "Adrenaline, Zombix, cigarettes and the rest, for both, to the most the game lets a character carry.");
        if (s.guns_ok)
        {
            add_row(RowKind::Header, RowId::None, 0, "Guns").enabled = false;
            for (int which = 0; which < 2; ++which)
            {
                int can = 0;
                for (int w = 0; w < 2; ++w)
                {
                    const int cn = which ? s.legend_count[w] : s.gun_count[w];
                    for (int i = 0; i < cn; ++i) can += !gp_owned(w, i);
                }
                Row &r = add_row(RowKind::Open, RowId::GunsPicker, which, which ? "Legendary Weapons" : "Add Guns");
                const int sel = gun_selected(which);
                r.edited = sel > 0;
                if (sel)
                {
                    char *at = append_uint(r.value, r.value + sizeof r.value, static_cast<unsigned long long>(sel));
                    append_text(at, r.value + sizeof r.value, " selected");
                }
                char *at = append_uint(r.desc, r.desc + sizeof r.desc, static_cast<unsigned long long>(can));
                append_text(at, r.desc + sizeof r.desc,
                            which ? " legendary finishes Lucia and Jason can still get, with the gun where it's missing."
                                  : " guns Lucia and Jason don't have yet. Each comes with its standard parts.");
                r.enabled = !e.guns_complete;
            }
            Row &f = add_row(RowKind::Toggle, RowId::GunsFinishes, 0, "Add Every Finish and Part");
            f.on = f.edited = e.guns_finishes || e.guns_complete;
            f.enabled = !e.guns_complete;
            copy_text(f.desc, sizeof f.desc, "Every finish and extra part for the guns Lucia and Jason have. Experimental.");
            Row &x = add_row(RowKind::Toggle, RowId::GunsComplete, 0, "Complete Arsenal");
            x.on = x.edited = e.guns_complete;
            copy_text(x.desc, sizeof x.desc,
                      "Every gun, finish and part for both, all marked discovered. Experimental: a large change.");
        }
        static const char *const kAmmoNames[][2] = {
            {"pistol", "Pistol Ammo"}, {"revolver", "Revolver Ammo"}, {"shotgun", "Shotgun Shells"},
            {"smg", "SMG Ammo"}, {"rifle", "Assault Rifle Ammo"}, {"marksman", "Marksman Rifle Ammo"},
            {"sniper", "Sniper Rifle Ammo"}, {"mg", "Machine Gun Ammo"}, {"minigun", "Minigun Ammo"},
            {"sporting", "Sporting Rifle Ammo"}, {"special_stun", "Stun Gun Charges"}, {"special_flare", "Flare Gun Flares"},
            {"launched_grenade", "Grenade Launcher Rounds"}, {"launched_rpg", "RPG Rockets"},
            {"speargun", "Speargun Spears"}, {"pistol_rubber", "Rubber Pistol Ammo"},
            {"rifle_rubber", "Rubber Rifle Ammo"}, {"sniper_non_lethal", "Non-Lethal Sniper Ammo"}};
        auto ammo_name = [&](const char *type, const char *fallback, char *out, int capacity) {
            out[0] = '\0';
            for (const auto &nm : kAmmoNames)
            {
                if (same_text(nm[0], type))
                {
                    copy_text(out, capacity, nm[1]);
                }
            }
            if (!out[0])
            {
                copy_text(out, capacity, fallback && fallback[0] ? fallback : type);
            }
        };
        for (int who = 0; who < 2; ++who)
        {
            bool header = false;
            for (int i = 0; i < s.ammo_count; ++i)
            {
                const GtaState::AmmoRow &am = s.ammo[i];
                if (am.inv != who)
                {
                    continue;
                }
                if (!header)
                {
                    add_row(RowKind::Header, RowId::None, 0, who == 0 ? "Lucia's Ammo" : "Jason's Ammo").enabled = false;
                    header = true;
                }
                char label[64];
                label[0] = '\0';
                for (const auto &nm : kAmmoNames)
                {
                    if (same_text(nm[0], am.type))
                    {
                        copy_text(label, sizeof label, nm[1]);
                    }
                }
                if (!label[0])
                {
                    copy_text(label, sizeof label, am.type);
                }
                Row &r = add_row(RowKind::Number, RowId::AmmoRow, i, label);
                const long long v = e.ammo_set[i] ? e.ammo_value[i] : am.value;
                r.edited = e.ammo_set[i] && e.ammo_value[i] != am.value && !e.ammo_refill;
                r.enabled = !e.ammo_refill;
                char *at = append_comma_uint(r.value, r.value + sizeof r.value, static_cast<unsigned long long>(v));
                if (am.full && am.full != 9999)
                {
                    at = append_text(at, r.value + sizeof r.value, " / ");
                    append_comma_uint(at, r.value + sizeof r.value, static_cast<unsigned long long>(am.full));
                }
                copy_text(r.desc, sizeof r.desc,
                          e.ammo_refill ? "Refill All Ammo is on."
                          : (am.full && am.full != 9999)
                              ? "A full load. The game keeps at most this much."
                              : "Up to 9,999. The game may lower this to its own limit when the save loads.");
            }
            // Ammo types this character has no row for at all: the game shows 0 and never refills them.
            for (int i = 0; i < s.missing_count; ++i)
            {
                const GtaState::MissingAmmo &m = s.missing[i];
                if (m.who != who)
                {
                    continue;
                }
                if (!header)
                {
                    add_row(RowKind::Header, RowId::None, 0, who == 0 ? "Lucia's Ammo" : "Jason's Ammo").enabled = false;
                    header = true;
                }
                char name[64];
                ammo_name(m.type, m.label, name, sizeof name);
                char label[80];
                append_text(append_text(label, label + sizeof label, "Add "), label + sizeof label, name);
                Row &r = add_row(RowKind::Toggle, RowId::MissingAmmo, i, label);
                r.on = r.edited = e.missing_add[i];
                char *at = append_text(r.desc, r.desc + sizeof r.desc,
                                       who == 0 ? "Lucia has none, so refills skip it. Adds "
                                                : "Jason has none, so refills skip it. Adds ");
                at = append_comma_uint(at, r.desc + sizeof r.desc, static_cast<unsigned long long>(m.full));
                append_text(at, r.desc + sizeof r.desc,
                            m.special     ? ", the most a save holds. Experimental."
                            : m.nonlethal ? " non-lethal rounds. Experimental."
                                          : ", a full load. Experimental.");
            }
            if (s.missing_ok && s.missing_problem[who][0])
            {
                if (!header)
                {
                    add_row(RowKind::Header, RowId::None, 0, who == 0 ? "Lucia's Ammo" : "Jason's Ammo").enabled = false;
                    header = true;
                }
                Row &r = add_row(RowKind::Info, RowId::None, 0, "Missing ammo types can't be added");
                copy_text(r.desc, sizeof r.desc,
                          same_text(s.missing_problem[who], "inventory_damaged")
                              ? "This inventory doesn't look the way the game writes it, so it is left alone."
                              : "This inventory has a layout Flan Saves doesn't know, so it is left alone.");
                r.enabled = false;
            }
        }
        return;
    }
    case Category::Body:
    {
        if (!s.attrs_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Skills and body need the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to change skills, strength, cardio and focus.");
            r.enabled = false;
            return;
        }
        const char *names[2] = {"Lucia", "Jason"};
        const char *level_names[3] = {"Strength", "Cardio", "Focus"};
        const char *level_desc[3] = {"How strong the character is. Each level is earned at the gym.",
                                     "How long the character can run and swim.",
                                     "How long the character's focus ability lasts."};
        const char *cap_names[4] = {"Health Capacity", "Stamina Capacity", "Melee Stamina Capacity", "Focus Capacity"};
        for (int w = 0; w < 2; ++w)
        {
            const GtaState::Attr &a = s.attr[w];
            add_row(RowKind::Header, RowId::None, 0, names[w]).enabled = false;
            Row &sk = add_row(RowKind::Number, RowId::AttrSkills, w, "Skills");
            const int sv = e.skills_set[w] ? e.skills[w] : a.skills;
            sk.edited = e.skills_set[w] && e.skills[w] != a.skills;
            append_uint(sk.value, sk.value + sizeof sk.value, static_cast<unsigned long long>(sv));
            char *at = append_text(sk.desc, sk.desc + sizeof sk.desc, "Shooting, driving, flying, stealth and the rest, all at once, up to ");
            at = append_uint(at, sk.desc + sizeof sk.desc, static_cast<unsigned long long>(s.skill_max));
            append_text(at, sk.desc + sizeof sk.desc, ". Experimental.");
            if (a.meter < 100)
            {
                Row &m = add_row(RowKind::Toggle, RowId::AttrMeter, w, "Fill the Special Ability Meter");
                m.on = m.edited = e.meter_full[w];
                char *q = append_text(m.desc, m.desc + sizeof m.desc, "It is at ");
                q = append_uint(q, m.desc + sizeof m.desc, static_cast<unsigned long long>(a.meter));
                append_text(q, m.desc + sizeof m.desc, " of 100.");
            }
            for (int k = 0; k < 3; ++k)
            {
                if (a.level[k] < 0)
                {
                    continue;
                }
                Row &r = add_row(RowKind::Number, RowId::AttrLevel, w * 3 + k, level_names[k]);
                const int v = e.level_set[w][k] ? e.level[w][k] : a.level[k];
                r.edited = e.level_set[w][k] && e.level[w][k] != a.level[k];
                char *q = append_text(r.value, r.value + sizeof r.value, "Level ");
                q = append_uint(q, r.value + sizeof r.value, static_cast<unsigned long long>(v));
                q = append_text(q, r.value + sizeof r.value, " of ");
                append_uint(q, r.value + sizeof r.value, static_cast<unsigned long long>(a.level_max[k]));
                copy_text(r.desc, sizeof r.desc, level_desc[k]);
            }
            for (int k = 0; k < 4; ++k)
            {
                if (a.cap[k] < 0)
                {
                    continue;
                }
                Row &r = add_row(RowKind::Number, RowId::AttrCap, w * 4 + k, cap_names[k]);
                const int v = e.cap_set[w][k] ? e.cap[w][k] : a.cap[k];
                r.edited = e.cap_set[w][k] && e.cap[w][k] != a.cap[k];
                char *q = append_uint(r.value, r.value + sizeof r.value, static_cast<unsigned long long>(v));
                q = append_text(q, r.value + sizeof r.value, " / ");
                append_uint(q, r.value + sizeof r.value, static_cast<unsigned long long>(a.cap_max[k]));
                copy_text(r.desc, sizeof r.desc, "The bar's length. All four copies the save keeps are set together.");
            }
        }
        return;
    }
    case Category::Group:
    {
        const int gi = g.category_group[g.editor_nav];
        const GenericState &gs = g.gen;
        for (int i = 0; i < gs.field_count; ++i)
        {
            const GenField &f = gs.fields[i];
            if (f.group != gi)
            {
                continue;
            }
            const GenericEdits &ge = g.gen_edits;
            const double v = ge.set[i] ? ge.value[i] : f.value;
            Row *r = nullptr;
            if (f.type == GenType::String && !f.readonly)
            {
                r = &add_row(RowKind::Choice, RowId::GenField, i, f.label);
                copy_text(r->value, sizeof r->value, ge.set[i] ? ge.text[i] : f.text);
                r->edited = ge.set[i] && !same_text(ge.text[i], f.text);
            }
            else if (f.readonly || f.type == GenType::Info || f.type == GenType::String)
            {
                r = &add_row(RowKind::Info, RowId::None, i, f.label);
                copy_text(r->value, sizeof r->value, f.text[0] ? f.text : "");
                if (!f.text[0] && f.type != GenType::String)
                {
                    char *at = append_uint(r->value, r->value + sizeof r->value, static_cast<unsigned long long>(v < 0 ? 0 : v));
                    (void)at;
                }
                r->enabled = false;
            }
            else if (f.type == GenType::Bool)
            {
                r = &add_row(RowKind::Toggle, RowId::GenField, i, f.label);
                r->on = v != 0.0;
                r->edited = ge.set[i] && ge.value[i] != f.value;
            }
            else if (f.type == GenType::Enum)
            {
                r = &add_row(RowKind::Choice, RowId::GenField, i, f.label);
                const char *cur = ge.set[i] ? ge.text[i] : f.text;
                const char *lab = generic_option_label(gs, f, cur);
                copy_text(r->value, sizeof r->value, lab[0] ? lab : cur);
                r->edited = ge.set[i] && !same_text(ge.text[i], f.text);
            }
            else
            {
                r = &add_row(RowKind::Number, RowId::GenField, i, f.label);
                if (same_text(f.unit, "money"))
                {
                    format_money(r->value, sizeof r->value, static_cast<unsigned long long>(v < 0 ? 0 : v + 0.5));
                }
                else if (f.type == GenType::Int)
                {
                    fmt_number(r->value, sizeof r->value, static_cast<unsigned long long>(v < 0 ? 0 : v + 0.5));
                }
                else
                {
                    fmt_stat(r->value, sizeof r->value, "", v);
                }
                r->edited = ge.set[i] && ge.value[i] != f.value;
            }
            char *at = append_text(r->desc, r->desc + sizeof r->desc, f.desc);
            if (f.experimental)
            {
                append_text(at, r->desc + sizeof r->desc, f.desc[0] ? " Experimental." : "Experimental.");
            }
        }
        if (gs.problem[0])
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Some values can't be changed");
            copy_text(r.desc, sizeof r.desc, gs.problem);
            r.enabled = false;
        }
        return;
    }
    case Category::SaveData:
    {
        Row &b = add_row(RowKind::Open, RowId::RawBrowse, 0, "Browse Save Data");
        copy_text(b.desc, sizeof b.desc, game && game->kind != GameKind::Gta6
                                             ? "Every file of the save and every value in it. Change numbers or on/off values in place. Expert."
                                             : "Every section of the save. Change single numbers or on/off values in place. Expert.");
        if (e.raw_count)
        {
            char *at = append_uint(b.value, b.value + sizeof b.value, static_cast<unsigned long long>(e.raw_count));
            append_text(at, b.value + sizeof b.value, e.raw_count == 1 ? " change" : " changes");
            b.edited = true;
        }
        for (int i = 0; i < e.raw_count; ++i)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, e.raw[i].label);
            char *at = append_text(r.value, r.value + sizeof r.value, e.raw[i].old);
            at = append_text(at, r.value + sizeof r.value, " \xE2\x80\xBA ");
            append_text(at, r.value + sizeof r.value, e.raw[i].value);
            r.edited = true;
            r.enabled = false;
        }
        add_row(RowKind::Header, RowId::None, 0, "Expert").enabled = false;
        Row &n = add_row(RowKind::Info, RowId::None, 0, "Values are changed exactly where the game wrote them");
        copy_text(n.desc, sizeof n.desc, game && game->kind == GameKind::Gta6
                                             ? "The story, money, inventory and vehicle sections are read-only here: use their own pages."
                                             : "Every file of the save, every value it holds. Each file is read back before it is written.");
        n.enabled = false;
        return;
    }
    case Category::Completion:
    {
        if (!s.cmp_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Completion needs the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to complete compendium pages, challenges, gyms and more.");
            r.enabled = false;
            return;
        }
        Row &o = add_row(RowKind::Info, RowId::None, 0, "100% Completion");
        {
            const int tenths = static_cast<int>(s.cmp_overall * 10.0 + 0.5);
            char *at = append_uint(o.value, o.value + sizeof o.value, static_cast<unsigned long long>(tenths / 10));
            at = append_text(at, o.value + sizeof o.value, ".");
            at = append_uint(at, o.value + sizeof o.value, static_cast<unsigned long long>(tenths % 10));
            append_text(at, o.value + sizeof o.value, "%");
        }
        copy_text(o.desc, sizeof o.desc, "The figure the game shows, worked out again after the parts below as the game does.");
        o.enabled = false;
        // two passes: the tested parts, then the experimental ones
        for (int pass = 0; pass < 2; ++pass)
        {
            bool first = true;
            for (int i = 0; i < kCmpParts; ++i)
            {
                const CmpPartInfo &pi = cmp_part_info(i);
                if (pi.experimental != (pass == 1) || s.cmp_done[i] == -2) continue;
                if (first)
                {
                    add_row(RowKind::Header, RowId::None, 0, pass ? "Experimental" : "Complete").enabled = false;
                    first = false;
                }
                Row &r = add_row(RowKind::Toggle, RowId::CmpPart, i, pi.label);
                r.on = r.edited = e.cmp_part[i];
                copy_text(r.desc, sizeof r.desc, pi.desc);
                if (s.cmp_done[i] >= 0 && s.cmp_total[i] > 0)
                {
                    char *at = r.desc;
                    while (*at) ++at;
                    at = append_text(at, r.desc + sizeof r.desc, "  Now ");
                    at = append_uint(at, r.desc + sizeof r.desc, static_cast<unsigned long long>(s.cmp_done[i]));
                    at = append_text(at, r.desc + sizeof r.desc, " of ");
                    at = append_uint(at, r.desc + sizeof r.desc, static_cast<unsigned long long>(s.cmp_total[i]));
                    append_text(at, r.desc + sizeof r.desc, ".");
                }
            }
        }
        return;
    }
    case Category::Garage:
    {
        if (!s.gar_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "The Garage needs the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to add cars and properties.");
            r.enabled = false;
            return;
        }
        if (s.gar_problem[0])
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "This garage can't be read");
            char *at = append_text(r.desc, r.desc + sizeof r.desc, "Flan Saves reported: ");
            append_text(at, r.desc + sizeof r.desc, s.gar_problem);
            r.enabled = false;
            return;
        }
        int rem = 0, gives = 0, eds = 0;
        for (int i = 0; i < s.gar_vehicle_count; ++i) rem += e.gar_remove[i];
        for (int i = 0; i < gar_property_count(); ++i) gives += e.gar_give[i] && !s.gar_prop_owned[i];
        for (int i = 0; i < gar_edition_count(); ++i) eds += e.gar_edition_add[i] && !s.gar_edition_owned[i];
        const int adds = gar_adds(s, e) + eds;
        auto count_value = [](Row &r, int n, const char *what) {
            if (!n) return;
            char *at = append_uint(r.value, r.value + sizeof r.value, static_cast<unsigned long long>(n));
            append_text(at, r.value + sizeof r.value, what);
        };
        Row &p = add_row(RowKind::Open, RowId::GarProps, 0, "Properties");
        p.edited = gives > 0;
        count_value(p, gives, " to give");
        int owned = 0;
        for (int i = 0; i < gar_property_count(); ++i) owned += s.gar_prop_owned[i];
        char *at = append_uint(p.desc, p.desc + sizeof p.desc, static_cast<unsigned long long>(owned));
        append_text(at, p.desc + sizeof p.desc, " owned. Give garages and other properties, as if bought.");
        Row &a = add_row(RowKind::Open, RowId::GarAdd, 0, "Add Vehicles");
        a.edited = adds > 0;
        count_value(a, adds, " selected");
        at = append_uint(a.desc, a.desc + sizeof a.desc, static_cast<unsigned long long>(s.gar_free_spots));
        append_text(at, a.desc + sizeof a.desc, s.gar_free_spots == 1 ? " free garage spot. Give a property for more."
                                                                      : " free garage spots. Give a property for more.");
        Row &v = add_row(RowKind::Open, RowId::GarVehicles, 0, "Your Vehicles");
        v.edited = rem > 0;
        count_value(v, rem, " to take out");
        at = append_uint(v.desc, v.desc + sizeof v.desc, static_cast<unsigned long long>(s.gar_vehicle_count));
        append_text(at, v.desc + sizeof v.desc, " vehicles in this save. Switch one off to take it out. Experimental.");
        if (gar_cat(s))
        {
            int mods = 0;
            for (int i = 0; i < s.gar_vehicle_count; ++i) mods += gar_mod_changes(s, e, i);
            Row &m = add_row(RowKind::Open, RowId::GarMods, 0, "Mod a Car");
            m.edited = mods > 0;
            count_value(m, mods, mods == 1 ? " change" : " changes");
            copy_text(m.desc, sizeof m.desc, "Change a parked car's parts and paint finish, the way the mod shop does. Experimental.");
        }
        add_row(RowKind::Header, RowId::None, 0, "Experimental").enabled = false;
        Row &n = add_row(RowKind::Info, RowId::None, 0, "Load the edited save from Load Game");
        copy_text(n.desc, sizeof n.desc, "Cars and properties follow the game's own records, but not every car has been tried on a PS5.");
        n.enabled = false;
        return;
    }
    case Category::Wardrobe:
    {
        if (!s.wd_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "The Wardrobe needs the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to add clothes and saved outfits.");
            r.enabled = false;
            return;
        }
        bool any_all = false;
        for (int who = 0; who < 2; ++who)
        {
            add_row(RowKind::Header, RowId::None, 0, who ? "Jason" : "Lucia").enabled = false;
            if (s.wd_problem[who][0])
            {
                Row &r = add_row(RowKind::Info, RowId::None, 0, "This wardrobe can't be read");
                char *at = append_text(r.desc, r.desc + sizeof r.desc, "Flan Saves reported: ");
                append_text(at, r.desc + sizeof r.desc, s.wd_problem[who]);
                r.enabled = false;
                continue;
            }
            int owned = 0;
            const unsigned char bit = static_cast<unsigned char>(who ? 2 : 1);
            for (int i = 0; i < wd_garment_count(); ++i) owned += (wd_garment(i).who & bit) && (s.wd_have[who][i] & 1);
            int adds = 0, removes = 0;
            wd_selected(s, e, who, &adds, &removes);
            Row &b = add_row(RowKind::Open, RowId::WdBrowse, who, "Clothes");
            b.edited = adds + removes > 0;
            char *at = b.value;
            if (adds + removes)
            {
                at = append_uint(at, b.value + sizeof b.value, static_cast<unsigned long long>(adds + removes));
                append_text(at, b.value + sizeof b.value, " changes");
            }
            at = append_uint(b.desc, b.desc + sizeof b.desc, static_cast<unsigned long long>(owned));
            append_text(at, b.desc + sizeof b.desc, " garments owned. Pick clothes to add, or switch owned ones off to take them out.");
            Row &a = add_row(RowKind::Toggle, RowId::WdAll, who, "Add Every Garment");
            a.on = a.edited = e.wd_all[who];
            any_all |= e.wd_all[who];
            copy_text(a.desc, sizeof a.desc, who ? "Every garment in the catalogue Jason doesn't have yet." : "Every garment in the catalogue Lucia doesn't have yet.");
            Row &o = add_row(RowKind::Open, RowId::WdOutfits, who, "Saved Outfits");
            const int os = wd_outfits_selected(s, e, who);
            o.edited = os > 0;
            at = o.value;
            if (os)
            {
                at = append_uint(at, o.value + sizeof o.value, static_cast<unsigned long long>(os));
                append_text(at, o.value + sizeof o.value, " selected");
            }
            at = append_uint(o.desc, o.desc + sizeof o.desc, static_cast<unsigned long long>(s.wd_slots_free[who]));
            append_text(at, o.desc + sizeof o.desc, " empty outfit slots. Fill them with ready-made outfits, pieces included. Experimental.");
            o.enabled = s.wd_slots_free[who] > 0;
        }
        add_row(RowKind::Header, RowId::None, 0, "Salon and Shop Items").enabled = false;
        {
            int nails = 0, shop = 0;
            for (int i = 0; i < s.wd_shop_count[0]; ++i) nails += s.wd_shop[0][i].kind == 2 || s.wd_shop[0][i].kind == 8;
            for (int w = 0; w < 2; ++w) for (int i = 0; i < s.wd_shop_count[w]; ++i) shop += e.wd_shop_remove[w][i];
            Row &n = add_row(RowKind::Open, RowId::WdSalon, 0, "Nail Salon");
            n.edited = nail_changed(s, e, 0) || nail_changed(s, e, 1);
            if (n.edited) copy_text(n.value, sizeof n.value, "Changed");
            char *at = append_uint(n.desc, n.desc + sizeof n.desc, static_cast<unsigned long long>(nails));
            append_text(at, n.desc + sizeof n.desc, nails == 1 ? " nail polish Lucia owns. Keep one, or go back to natural nails. Experimental."
                                                               : " nail polishes Lucia owns. Keep one, or go back to natural nails. Experimental.");
            Row &sp = add_row(RowKind::Open, RowId::WdShop, 0, "Shop Items");
            sp.edited = shop > 0;
            if (shop)
            {
                at = append_uint(sp.value, sp.value + sizeof sp.value, static_cast<unsigned long long>(shop));
                append_text(at, sp.value + sizeof sp.value, " to take out");
            }
            copy_text(sp.desc, sizeof sp.desc, "Take out hairstyles, make-up, nail polish or grillz an earlier edit gave.");
        }
        add_row(RowKind::Header, RowId::None, 0, "Add Every Garment Options").enabled = false;
        Row &st = add_row(RowKind::Toggle, RowId::WdStory, 0, "Include Story Garments");
        st.on = e.wd_story;
        st.edited = e.wd_story && any_all;
        st.enabled = any_all;
        copy_text(st.desc, sizeof st.desc, "Story garments too. Adding one before its mission may clash with the story.");
        Row &wt = add_row(RowKind::Toggle, RowId::WdWatches, 0, "Include Luxury Watches");
        wt.on = e.wd_watches;
        wt.edited = e.wd_watches && any_all;
        wt.enabled = any_all;
        copy_text(wt.desc, sizeof wt.desc, "Watches the gang hideouts hand out. Owning one first may stop a hideout watch counting.");
        return;
    }
    case Category::Looks:
    {
        if (!s.looks_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Character looks need the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to change Lucia's and Jason's looks.");
            r.enabled = false;
            return;
        }
        const char *names[2] = {"Lucia", "Jason"};
        for (int who = 0; who < 2; ++who)
        {
            const GtaState::LookNow &l = s.looks[who];
            add_row(RowKind::Header, RowId::None, 0, names[who]).enabled = false;
            if (!l.known || l.problem[0])
            {
                Row &r = add_row(RowKind::Info, RowId::None, who, "Looks can't be changed in this save");
                copy_text(r.desc, sizeof r.desc,
                          same_text(l.problem, "no_look") ? "No look record holds a face for this character yet."
                                                         : "Its look records aren't laid out the way the game writes them, so they are left alone.");
                r.enabled = false;
                continue;
            }
            // what the character wears now, or the look that will be written
            const char *shown_id = e.look_restore[who] ? "own" : (e.look_set[who] ? e.look_id[who] : l.now);
            const LookInfo *info = look_find(who, shown_id);
            Row &r = add_row(RowKind::Open, RowId::Look, who, "Look");
            if (info)
            {
                look_title(who, *info, r.value, sizeof r.value);
            }
            else
            {
                copy_text(r.value, sizeof r.value, same_text(shown_id, "mixed") ? "Mixed" : "Unknown");
            }
            r.edited = e.look_set[who] || e.look_restore[who];
            if (e.look_restore[who])
            {
                copy_text(r.desc, sizeof r.desc, who == 0 ? "Will put back the exact look Lucia had before."
                                                          : "Will put back the exact look Jason had before.");
            }
            else if (e.look_set[who] && info)
            {
                char parts[64];
                look_parts_text(e.look_parts[who], parts, sizeof parts);
                char *at = append_text(r.desc, r.desc + sizeof r.desc, "Will change: ");
                at = append_text(at, r.desc + sizeof r.desc, parts);
                at = append_text(at, r.desc + sizeof r.desc,
                                 !e.look_own_skin[who] ? ". " : (who == 0 ? ", keeping her own skin. " : ", keeping his own skin. "));
                append_text(at, r.desc + sizeof r.desc,
                            (info->flags & kLookTested) ? "Proven on PS5."
                            : (info->flags & kLookPlayers) ? "Confirmed by players."
                            : same_text(info->id, "own") ? "" : "Experimental: not tested yet.");
            }
            else
            {
                copy_text(r.desc, sizeof r.desc,
                          who == 0 ? "Choose another character's face, hair, body and clothes for Lucia."
                                   : "Choose another character's face, hair, body and clothes for Jason.");
            }
            if (!same_text(l.now, "own") || (e.look_set[who] && !same_text(e.look_id[who], "own")))
            {
                Row &o = add_row(RowKind::Toggle, RowId::LookOwn, who,
                                 who == 0 ? "Put Back Lucia's Own Look" : "Put Back Jason's Own Look");
                o.on = o.edited = e.look_restore[who] || (e.look_set[who] && same_text(e.look_id[who], "own"));
                const bool exact = g.kept_len[who] > 0 && !same_text(l.now, "own");
                copy_text(o.desc, sizeof o.desc,
                          exact ? "Exactly the look from before, kept when Flan Saves last saw it. If the game changed "
                                  "it since, restore a backup instead."
                                : "The face, hair and body the game gives the character. For the exact look from "
                                  "before, restore a backup instead.");
            }
            if (l.cache_missing && !e.look_set[who])
            {
                Row &w = add_row(RowKind::Info, RowId::None, who, "This look may not show in the game");
                copy_text(w.desc, sizeof w.desc,
                          "It was written without the game's drawing data. Choosing it again here writes that data.");
                w.enabled = false;
            }
        }
        Row &n = add_row(RowKind::Info, RowId::None, 0, "Experimental");
        copy_text(n.desc, sizeof n.desc,
                  "Most looks haven't been tried on a PS5. Load the edited save from Load Game.");
        n.enabled = false;
        return;
    }
    case Category::BodyShape:
    {
        if (!s.looks_ok || !s.slider_count)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Body shape needs the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to change Lucia's and Jason's bodies.");
            r.enabled = false;
            return;
        }
        const char *names[2] = {"Lucia", "Jason"};
        for (int who = 0; who < 2; ++who)
        {
            const GtaState::LookNow &l = s.looks[who];
            add_row(RowKind::Header, RowId::None, 0, names[who]).enabled = false;
            if (!l.known || l.problem[0])
            {
                Row &r = add_row(RowKind::Info, RowId::None, who, "The body can't be changed in this save");
                copy_text(r.desc, sizeof r.desc,
                          same_text(l.problem, "no_look") ? "No look record holds a face for this character yet."
                                                         : "Its look records aren't laid out the way the game writes them, so they are left alone.");
                r.enabled = false;
                continue;
            }
            if (e.look_restore[who])
            {
                Row &r = add_row(RowKind::Info, RowId::None, who, "The own look goes back first");
                copy_text(r.desc, sizeof r.desc, "Save the look put back under Character Looks, then change the body here.");
                r.enabled = false;
                continue;
            }
            const bool reset = e.shape_reset[who] && !e.look_set[who];
            if ((s.shape_any[who] || e.shape_reset[who]) && !e.look_set[who])
            {
                Row &o = add_row(RowKind::Toggle, RowId::ShapeReset, who, "Take Out Every Slider");
                o.on = o.edited = reset;
                copy_text(o.desc, sizeof o.desc, "The body goes back to the build the game gives the character. Everything else stays.");
            }
            // the waist comes first, under its plain name: it is the game's "Weight: obliques" control
            int waist = -1;
            for (int k = 0; k < s.slider_count; ++k)
                if (same_text(s.sliders[k].name, "Weight: obliques")) waist = k;
            auto slider_row = [&](int k, const char *label, const char *help) {
                const GtaState::BodySlider &b = s.sliders[k];
                Row &r = add_row(RowKind::Slider, RowId::Shape, who * kSliders + k, label);
                const int at = reset ? -1 : slider_shown(s, e, who, k);
                fmt_amount(r.value, sizeof r.value, at < 0 ? 0 : b.amount[at], at < 0);
                r.edited = !reset && shape_changes(s, e, who, k);
                r.enabled = !reset;
                copy_text(r.desc, sizeof r.desc, help);
            };
            if (waist >= 0)
                slider_row(waist, "Waist",
                           "Makes the waist slimmer and smaller (-1.0) or fuller (+1.0). The game keeps it as Weight: obliques.");
            for (int k = 0; k < s.slider_count; ++k)
                if (k != waist) slider_row(k, s.sliders[k].name, slider_help(s.sliders[k].name));
        }
        Row &n = add_row(RowKind::Info, RowId::None, 0, "Experimental");
        copy_text(n.desc, sizeof n.desc,
                  "Tested on PS5 by players. Each amount adds to the character's own build. Keep a backup of your save.");
        n.enabled = false;
        return;
    }
    case Category::Stats:
    {
        Row &m = add_row(RowKind::Toggle, RowId::MaxStats, 0, "Max All Stats");
        m.on = m.edited = e.max_stats;
        copy_text(m.desc, sizeof m.desc, "Raise every stat below to its limit. Stats are never lowered.");
        if (!s.named_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "Individual stats need the latest Flan Saves payload");
            copy_text(r.desc, sizeof r.desc, "Load the latest Flan Saves payload to edit each stat on its own.");
            r.enabled = false;
            return;
        }
        static const char *const kWho[3] = {"", "Lucia", "Jason"};
        for (int cat = 0; cat < 8; ++cat)
        {
            bool header_done = false;
            for (int i = 0; i < s.named_count; ++i)
            {
                const GtaState::NamedStat &ns = s.named[i];
                if (ns.cat != cat)
                {
                    continue;
                }
                bool per_character = false;
                int total_k = -1;
                for (int k = 0; k < ns.nvals; ++k)
                {
                    per_character |= ns.v[k].owner != 0;
                    if (ns.v[k].owner == 0)
                    {
                        total_k = k;
                    }
                }
                for (int k = 0; k < ns.nvals; ++k)
                {
                    if (per_character && ns.v[k].owner == 0)
                    {
                        continue; // the game-wide total follows Lucia + Jason
                    }
                    if (!header_done)
                    {
                        add_row(RowKind::Header, RowId::None, 0, kStatSections[cat]).enabled = false;
                        header_done = true;
                    }
                    const bool flag = same_text(ns.unit, "flag") || ns.v[k].is_bool;
                    Row &r = add_row(flag ? RowKind::Toggle : RowKind::Number, RowId::NamedStat, i * 4 + k, ns.label);
                    copy_text(r.sublabel, sizeof r.sublabel, kWho[ns.v[k].owner]);
                    const double v = named_value(i, k);
                    const bool changed = e.named_set[i][k] &&
                        (e.named_value[i][k] - ns.v[k].value > 0.0005 || ns.v[k].value - e.named_value[i][k] > 0.0005);
                    r.edited = changed;
                    if (flag)
                    {
                        r.on = v >= 0.5;
                    }
                    else
                    {
                        fmt_stat(r.value, sizeof r.value, ns.unit, v);
                    }
                    char *at = r.desc;
                    char *limit = r.desc + sizeof r.desc;
                    if (ns.v[k].prot)
                    {
                        r.enabled = false;
                        append_text(at, limit, "This record follows your money; it changes with the Money section.");
                        continue;
                    }
                    if (!flag)
                    {
                        char cap[48];
                        fmt_stat(cap, sizeof cap, ns.unit, static_cast<double>(ns.cap));
                        at = append_text(at, limit, "Up to ");
                        at = append_text(at, limit, cap);
                        at = append_text(at, limit, ".");
                    }
                    if (per_character && total_k >= 0)
                    {
                        char tot[48];
                        fmt_stat(tot, sizeof tot, ns.unit, named_value(i, total_k));
                        at = append_text(at, limit, " Game-wide total ");
                        at = append_text(at, limit, tot);
                        at = append_text(at, limit, ".");
                    }
                    if (ns.tested)
                    {
                        append_text(at, limit, " Tested on PS5.");
                    }
                }
            }
        }
        return;
    }
    case Category::Cheats:
    {
        Row &f = add_row(RowKind::Toggle, RowId::StoryFlag, 0, "Allow Cheats Before the Ending");
        f.on = f.edited = e.story_flag;
        copy_text(f.desc, sizeof f.desc, "Lets you use cheats before finishing the story.");
        for (int c = 0; c < kGtaCheatCount; ++c)
        {
            const Cheat &cheat = gta_cheat(c);
            char name[64];
            copy_text(name, sizeof name, cheat.name);
            bool untested = false;
            unsigned n = text_length(name);
            if (n >= 2 && name[n - 1] == '*')
            {
                name[n - 1] = '\0';
                if (name[n - 2] == ' ')
                {
                    name[n - 2] = '\0';
                }
                untested = true;
            }
            Row &r = add_row(RowKind::Toggle, RowId::Cheat, c, name);
            copy_text(r.code, sizeof r.code, s.cheat_buttons[c]);
            if (s.cheat_unlocked[c])
            {
                r.on = true;
                r.enabled = false;
                copy_text(r.desc, sizeof r.desc, r.code[0] ? "Unlocked. Phone (Up), hold L1 + R1:" : "Already unlocked.");
            }
            else
            {
                r.on = r.edited = e.cheat[c];
                copy_text(r.desc, sizeof r.desc,
                          untested ? "Not yet tested on PS5. Once unlocked, phone (Up), hold L1 + R1:"
                                   : (r.code[0] ? "Once unlocked: phone (Up), hold L1 + R1:" : "Unlock this cheat."));
            }
        }
        return;
    }
    case Category::Time:
    {
        if (!s.world_ok)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "The time of day isn't available for this save");
            r.enabled = false;
            return;
        }
        Row &t = add_row(RowKind::Choice, RowId::Time, 0, "Time of Day");
        const int hour = e.time_set ? e.hour : s.hour;
        const int minute = e.time_set ? e.minute : s.minute;
        t.edited = e.time_set && (e.hour != s.hour || e.minute != s.minute);
        fmt_time(t.value, sizeof t.value, hour, minute);
        copy_text(t.desc, sizeof t.desc, "Change the in-game clock.");
        Row &dl = add_row(RowKind::Choice, RowId::Days, 0, "Days Later");
        dl.edited = e.days > 0;
        fmt_days(dl.value, sizeof dl.value, e.days);
        copy_text(dl.desc, sizeof dl.desc, "Move the date forward, as when a character sleeps. Cooldowns and store restocks run out.");
        if (s.map_ok)
        {
            add_row(RowKind::Header, RowId::None, 0, "Map").enabled = false;
            Row &m = add_row(RowKind::Toggle, RowId::MapReveal, 0, "Reveal the Whole Map");
            m.on = m.edited = e.map_reveal;
            char *at = m.desc;
            char *limit = m.desc + sizeof m.desc;
            if (s.map_missing == 0 && s.map_visited == s.map_named_total)
            {
                append_text(at, limit, "The whole map is already revealed.");
                m.enabled = false;
            }
            else
            {
                at = append_uint(at, limit, static_cast<unsigned long long>(s.map_regions));
                at = append_text(at, limit, " of 889 areas revealed");
                if (s.map_visited >= 0)
                {
                    at = append_text(at, limit, ", ");
                    at = append_uint(at, limit, static_cast<unsigned long long>(s.map_visited));
                    at = append_text(at, limit, " of ");
                    at = append_uint(at, limit, static_cast<unsigned long long>(s.map_named_total));
                    at = append_text(at, limit, " regions visited");
                }
                append_text(at, limit, ". Clears the fog of war. Tested on PS5.");
            }
            if (s.leave_count > 0)
            {
                Row &l = add_row(RowKind::Choice, RowId::MapLeave, 0, "Leave One Region for the Trophy");
                l.enabled = e.map_reveal;
                copy_text(l.value, sizeof l.value, e.map_leave1 > 0 ? s.leave_name[e.map_leave1 - 1] : "None");
                l.edited = e.map_reveal && e.map_leave1 > 0;
                copy_text(l.desc, sizeof l.desc,
                          "Keep one region unrevealed so entering it in the game pops the map trophy.");
            }
        }
        if (s.radio_ok || s.news_ok)
        {
            add_row(RowKind::Header, RowId::None, 0, "Radio and Phone").enabled = false;
        }
        if (s.radio_ok)
        {
            Row &m = add_row(RowKind::Toggle, RowId::RadioMusic, 0, "Unlock Story Songs");
            m.on = m.edited = e.radio_unlock > 0;
            m.enabled = s.radio_music + s.radio_talk > 0;
            char *at = append_uint(m.desc, m.desc + sizeof m.desc, static_cast<unsigned long long>(s.radio_music));
            append_text(at, m.desc + sizeof m.desc, " story-gated songs this save lists as locked. Experimental.");
            Row &tk = add_row(RowKind::Toggle, RowId::RadioTalk, 0, "Include VCRR Talk Shows");
            tk.on = tk.edited = e.radio_unlock == 2;
            tk.enabled = s.radio_talk > 0;
            copy_text(tk.desc, sizeof tk.desc, "The game locks talk episodes again after they air, so they may lock again.");
            if (s.radio_vault)
            {
                Row &v = add_row(RowKind::Toggle, RowId::RadioVault, 0, "Unlock The Vault Radio");
                v.on = s.radio_vault == 2 || e.radio_vault;
                v.edited = e.radio_vault && s.radio_vault == 1;
                v.enabled = s.radio_vault == 1;
                copy_text(v.desc, sizeof v.desc, s.radio_vault == 2 ? "Already unlocked." : "The station the game unlocks with its playlist poster. Experimental.");
            }
        }
        if (s.news_ok)
        {
            Row &n = add_row(RowKind::Toggle, RowId::NewsRead, 0, "Mark All News Read");
            n.on = n.edited = e.news_read && s.news_unread > 0;
            n.enabled = s.news_unread > 0;
            char *at = append_uint(n.desc, n.desc + sizeof n.desc, static_cast<unsigned long long>(s.news_unread));
            at = append_text(at, n.desc + sizeof n.desc, " of ");
            at = append_uint(at, n.desc + sizeof n.desc, static_cast<unsigned long long>(s.news_articles));
            append_text(at, n.desc + sizeof n.desc, " news articles unread. Experimental.");
        }
        if (s.contacts_ok)
        {
            int sel = 0;
            for (int i = 0; i < s.contact_restore_count; ++i) sel += e.contact_restore[i];
            for (int i = 0; i < s.contact_add_count; ++i) sel += e.contact_add[i];
            Row &c = add_row(RowKind::Open, RowId::Contacts, 0, "Phone Contacts");
            c.edited = sel > 0;
            if (sel)
            {
                char *at = append_uint(c.value, c.value + sizeof c.value, static_cast<unsigned long long>(sel));
                append_text(at, c.value + sizeof c.value, " selected");
            }
            char *at = append_uint(c.desc, c.desc + sizeof c.desc, static_cast<unsigned long long>(s.contact_restore_count));
            at = append_text(at, c.desc + sizeof c.desc, " to put back, ");
            at = append_uint(at, c.desc + sizeof c.desc, static_cast<unsigned long long>(s.contact_add_count));
            append_text(at, c.desc + sizeof c.desc, " to add. Experimental.");
            c.enabled = s.contact_restore_count + s.contact_add_count > 0;
        }
        if (s.tp_ok)
        {
            add_row(RowKind::Header, RowId::None, 0, "Load-in Position").enabled = false;
            Row &tp = add_row(RowKind::Open, RowId::Teleport, 0, "Teleport");
            tp.edited = e.tp_spot > 0;
            if (e.tp_spot > 0) copy_text(tp.value, sizeof tp.value, s.tp_spot[e.tp_spot - 1].label);
            if (s.tp_problem[0])
            {
                copy_text(tp.desc, sizeof tp.desc, same_text(s.tp_problem, "teleport_no_player") ? "This save has no player position to move."
                                                                                                    : "This save's position can't be changed.");
                tp.enabled = false;
            }
            else
            {
                char *at = append_text(tp.desc, tp.desc + sizeof tp.desc, "Pick where ");
                at = append_text(at, tp.desc + sizeof tp.desc, same_text(s.tp_character, "jason") ? "Jason" : "Lucia");
                append_text(at, tp.desc + sizeof tp.desc, " loads in: a spot the game itself used. Experimental.");
            }
        }
        return;
    }
    case Category::Backups:
    {
        if (!g.snapshots.ok || g.snapshots.count == 0)
        {
            Row &r = add_row(RowKind::Info, RowId::None, 0, "No backups yet");
            copy_text(r.desc, sizeof r.desc, "A backup is made automatically every time you save.");
            r.enabled = false;
            return;
        }
        for (int i = 0; i < g.snapshots.count; ++i)
        {
            format_when(buffer, sizeof buffer, g.snapshots.items[i].created);
            Row &r = add_row(RowKind::Backup, RowId::Backup, i, buffer);
            const char *label = g.snapshots.items[i].label;
            if (same_text(label, "auto-before-restore"))
            {
                copy_text(r.value, sizeof r.value, "Before restore");
            }
            else if (label[0] && !same_text(label, "save-editor"))
            {
                copy_text(r.value, sizeof r.value, label);
            }
            copy_text(r.desc, sizeof r.desc, "Put the save back the way it was at this time.");
        }
        return;
    }
    }
}

void build_rows()
{
    g.row_count = 0;
    if (g.page == Page::Home)
    {
        build_home_rows();
    }
    else
    {
        build_editor_rows();
    }
}

int pane_key()
{
    return g.page == Page::Home ? g.home_nav : 1000 + g.editor_nav;
}

int &pane_index() { return g.page == Page::Home ? g.home_pane : g.editor_pane; }
int &nav_index() { return g.page == Page::Home ? g.home_nav : g.editor_nav; }
int nav_count() { return g.page == Page::Home ? g.game_count : g.category_count; }

bool row_focusable(const Row &r) { return r.kind != RowKind::Info && r.kind != RowKind::Header; }

int first_focusable()
{
    for (int i = 0; i < g.row_count; ++i)
    {
        if (row_focusable(g.rows[i]))
        {
            return i;
        }
    }
    return -1;
}

const char *category_name(Category c)
{
    switch (c)
    {
    case Category::Money: return "Money";
    case Category::Health: return "Health and Armour";
    case Category::Body: return "Skills and Body";
    case Category::Items: return "Weapons and Items";
    case Category::Looks: return "Character Looks";
    case Category::BodyShape: return "Body Shape";
    case Category::Wardrobe: return "Wardrobe";
    case Category::Garage: return "Garage";
    case Category::Completion: return "Completion";
    case Category::SaveData: return "Save Data";
    case Category::Stats: return "Stats";
    case Category::Cheats: return "Cheats";
    case Category::Time: return "World";
    case Category::Backups: return "Backups";
    default: return "About";
    }
}

const char *nav_label(int i)
{
    if (g.page == Page::Home)
    {
        return g.games[i].title_name;
    }
    if (g.categories[i] == Category::Group)
    {
        return g.gen.group_name[g.category_group[i]];
    }
    return category_name(g.categories[i]);
}

// ---------------------------------------------------------------------------
// Page changes
// ---------------------------------------------------------------------------

void enter_page(Page page)
{
    g.page = page;
    g.page_t = 0.0f;
    g.focus_valid = false;
    g.pane_key = -1;
}

void open_editor(bool editable)
{
    Game *game = open_game();
    g.category_count = 0;
    if (editable && game && game->kind == GameKind::Gta6)
    {
        const Category cats[] = {Category::Money, Category::Health, Category::Body, Category::Items, Category::Looks, Category::BodyShape, Category::Wardrobe, Category::Garage,
                                 Category::Completion, Category::Stats, Category::Cheats, Category::Time, Category::SaveData, Category::Backups};
        for (Category c : cats)
        {
            g.categories[g.category_count++] = c;
        }
    }
    else if (editable && game && g.gen.ok && g.gen.group_count > 0)
    {
        for (int i = 0; i < g.gen.group_count && g.category_count < 22; ++i)
        {
            g.category_group[g.category_count] = i;
            g.categories[g.category_count++] = Category::Group;
        }
        g.categories[g.category_count++] = Category::SaveData;   // every value of every file
    }
    else
    {
        g.categories[g.category_count++] = Category::About;
    }
    g.gen_edits = GenericEdits{};
    g.editor_nav = 0;
    g.editor_pane = 0;
    g.edits = GtaEdits{};
    g.column = Column::Nav;
    enter_page(Page::Editor);
}

void leave_editor()
{
    g.column = Column::Pane;
    enter_page(Page::Home);
}

void request_load()
{
    if (g.running != JobKind::None)
    {
        return;
    }
    if (submit(JobKind::LoadSaves, nullptr))
    {
        g.loading = true;
    }
}

// other games: the editor's edits and the Save Data browser's, one body
bool generic_apply_body(char *out, int capacity)
{
    const bool any_gen = generic_build_apply(g.gen, g.gen_edits, out, capacity);
    if (!g.edits.raw_count)
    {
        return any_gen;
    }
    char *at;
    if (any_gen)
    {
        at = out + text_length(out);
        while (at > out && at[-1] != ']') --at;      // back over "]}" to add to the edits
        if (at > out) --at;
    }
    else
    {
        at = append_text(out, out + capacity, "{\"confirm\":true,\"file\":\"");
        at = append_text(at, out + capacity, g.gen.file);
        at = append_text(at, out + capacity, "\",\"edits\":[");
    }
    char *limit = out + capacity;
    bool first = !any_gen;
    for (int i = 0; i < g.edits.raw_count; ++i)
    {
        const GtaEdits::RawEdit &r = g.edits.raw[i];
        if (!r.id[0]) continue;
        at = append_text(at, limit, first ? "{\"id\":\"" : ",{\"id\":\"");
        first = false;
        at = append_text(at, limit, r.id);
        at = append_text(at, limit, "\"");
        const bool text = r.value[0] == '"';
        const int ol = text_length(r.old);
        const bool cut = text && ol >= 3 && same_text(r.old + ol - 3, "...");   // a long text shown cut: not checked
        if (!cut)
        {
            at = append_text(at, limit, ",\"old\":");
            if (text) at = append_json_string(at, limit, r.old);
            else at = append_text(at, limit, r.old);
        }
        at = append_text(at, limit, ",\"value\":");
        at = append_text(at, limit, r.value);
        at = append_text(at, limit, "}");
    }
    at = append_text(at, limit, "]}");
    return !first && at < limit - 1;
}

void start_save()
{
    const int changes = change_count();
    if (changes == 0)
    {
        play(Cue::Error);
        toast("There are no changes to save");
        return;
    }
    static Job job;
    job = Job{};
    job.kind = JobKind::SaveChanges;
    job_for_open_save(job);
    job.game = open_game() ? open_game()->kind : GameKind::Gta6;
    const bool built = job.game == GameKind::Gta6 ? gta_build_apply(g.gta, g.edits, job.body, sizeof job.body)
                                                  : generic_apply_body(job.body, sizeof job.body);
    if (!built)
    {
            play(Cue::Error);
        open_dialog("Can't Save", "This save didn't report which file to edit. Close it and open it again.",
                    "OK", nullptr, DialogAction::Dismiss);
        return;
    }
    gar_cat_live(g.gta.gar_cat); // the worker reads the next mod catalogue into the other copy
    const bool ok = g.platform.submit && g.platform.submit(job);
    if (ok)
    {
        play(Cue::Enter);
        g.running = JobKind::SaveChanges;
        g.modal = Modal::Busy;
        copy_text(g.busy_text, sizeof g.busy_text, "Saving changes\xE2\x80\xA6");
    }
}

void start_restore(int index)
{
    if (index < 0 || index >= g.snapshots.count)
    {
        return;
    }
    static Job job;
    job = Job{};
    job.kind = JobKind::Restore;
    job_for_open_save(job);
    job.game = GameKind::Gta6;
    copy_text(job.snapshot_id, sizeof job.snapshot_id, g.snapshots.items[index].id);
    gar_cat_live(g.gta.gar_cat); // the worker reads the next mod catalogue into the other copy
    const bool ok = g.platform.submit && g.platform.submit(job);
    if (ok)
    {
        g.running = JobKind::Restore;
        g.modal = Modal::Busy;
        copy_text(g.busy_text, sizeof g.busy_text, "Restoring backup\xE2\x80\xA6");
    }
}

void try_leave_editor()
{
    const int changes = change_count();
    if (changes > 0)
    {
        char text[160];
        char *at = append_text(text, text + sizeof text, "You have ");
        at = append_uint(at, text + sizeof text, static_cast<unsigned long long>(changes));
        append_text(at, text + sizeof text,
                    changes == 1 ? " unsaved change. If you leave now, it will be lost."
                                 : " unsaved changes. If you leave now, they will be lost.");
        play(Cue::OpenDialog);
        append_text(text + text_length(text), text + sizeof text, " Save a draft to pick them up next time.");
        open_dialog3("Leave Without Saving?", text, "Save Draft", "Discard", "Keep Editing", DialogAction::Discard);
        return;
    }
    play(Cue::Back);
    leave_editor();
}

// ---------------------------------------------------------------------------
// Row actions
// ---------------------------------------------------------------------------

void open_number(const Row &r, float anchor_y)
{
    g.number_id = r.id;
    g.number_index = r.index;
    copy_text(g.number_label, sizeof g.number_label, r.label);
    g.number_unit[0] = '\0';
    g.number_anchor_y = anchor_y;
    if (r.id == RowId::Money)
    {
        const GtaMoney &m = g.gta.money[r.index];
        g.number_money = true;
        g.number_value = g.edits.money_set[r.index] ? g.edits.money[r.index] : m.value;
        g.number_min = 0;
        g.number_max = g.edits.money_stacks[r.index] && m.max_stacks > m.max ? m.max_stacks : m.max;
    }
    else if (r.id == RowId::AttrSkills || r.id == RowId::AttrLevel || r.id == RowId::AttrCap)
    {
        g.number_money = false;
        g.number_min = 0;
        if (r.id == RowId::AttrSkills)
        {
            const int w = r.index;
            g.number_value = static_cast<unsigned long long>(g.edits.skills_set[w] ? g.edits.skills[w] : g.gta.attr[w].skills);
            g.number_min = 1;
            g.number_max = static_cast<unsigned long long>(g.gta.skill_max);
        }
        else if (r.id == RowId::AttrLevel)
        {
            const int w = r.index / 3, k = r.index % 3;
            g.number_value = static_cast<unsigned long long>(g.edits.level_set[w][k] ? g.edits.level[w][k] : g.gta.attr[w].level[k]);
            g.number_max = static_cast<unsigned long long>(g.gta.attr[w].level_max[k]);
        }
        else
        {
            const int w = r.index / 4, k = r.index % 4;
            g.number_value = static_cast<unsigned long long>(g.edits.cap_set[w][k] ? g.edits.cap[w][k] : g.gta.attr[w].cap[k]);
            g.number_max = static_cast<unsigned long long>(g.gta.attr[w].cap_max[k]);
        }
    }
    else if (r.id == RowId::RawValue)
    {
        const RawItem &it = g_rb.items[r.index];
        const int ei = raw_edit_of(it);
        const double v = rb_atof(ei >= 0 ? g.edits.raw[ei].value : it.raw);
        const bool flt = same_text(it.kind, "float");
        const double step = flt ? 0.01 : 1.0;
        g.number_money = false;
        g.number_value = static_cast<unsigned long long>(v / step < 0 ? 0 : v / step + 0.5);
        g.number_min = static_cast<unsigned long long>(it.range && it.lo > 0 ? it.lo / step + 0.5 : 0);
        g.number_max = static_cast<unsigned long long>(it.range ? (it.hi / step < 0 ? 0 : it.hi / step + 0.5) : (flt ? 100000000000.0 : 4294967295.0));
    }
    else if (r.id == RowId::GenField)
    {
        const GenField &f = g.gen.fields[r.index];
        const double v = g.gen_edits.set[r.index] ? g.gen_edits.value[r.index] : f.value;
        const double step = f.type == GenType::Float ? (f.step > 0.0 ? f.step : 0.01) : 1.0;
        g.number_money = same_text(f.unit, "money");
        g.number_value = static_cast<unsigned long long>(v / step < 0 ? 0 : v / step + 0.5);
        g.number_min = static_cast<unsigned long long>(f.min / step < 0 ? 0 : f.min / step + 0.5);
        g.number_max = static_cast<unsigned long long>(f.max / step < 0 ? 0 : f.max / step + 0.5);
    }
    else if (r.id == RowId::AmmoRow)
    {
        const GtaState::AmmoRow &am = g.gta.ammo[r.index];
        g.number_money = false;
        g.number_value = static_cast<unsigned long long>(g.edits.ammo_set[r.index] ? g.edits.ammo_value[r.index] : am.value);
        g.number_min = 1;
        g.number_max = static_cast<unsigned long long>(am.max > 0 ? am.max : 9999);
    }
    else if (r.id == RowId::NamedStat)
    {
        const int i = r.index / 4, k = r.index % 4;
        const GtaState::NamedStat &ns = g.gta.named[i];
        const double scale = stat_scale(ns.unit);
        g.number_money = same_text(ns.unit, "money");
        copy_text(g.number_label, sizeof g.number_label, ns.label);
        if (r.sublabel[0])
        {
            char *at = g.number_label + text_length(g.number_label);
            at = append_text(at, g.number_label + sizeof g.number_label, " \xC2\xB7 ");
            append_text(at, g.number_label + sizeof g.number_label, r.sublabel);
        }
        copy_text(g.number_unit, sizeof g.number_unit,
                  same_text(ns.unit, "ms") ? "hours" : same_text(ns.unit, "distance") ? "km" : same_text(ns.unit, "percent") ? "%" : "");
        const double v = named_value(i, k) / scale;
        g.number_value = static_cast<unsigned long long>(v + 0.5);
        g.number_min = 0;
        g.number_max = static_cast<unsigned long long>(static_cast<double>(ns.cap) / scale + 0.5);
        if (g.number_value > g.number_max)
        {
            g.number_max = g.number_value; // never force a value down just by opening it
        }
    }
    else
    {
        g.number_money = false;
        g.number_value = static_cast<unsigned long long>(g.edits.health_set ? g.edits.health : static_cast<int>(g.gta.health + 0.5f));
        g.number_min = 1;
        g.number_max = 250;
    }
    g.number_initial = g.number_value;
    if (g.number_value > g.number_max)
    {
        g.number_value = g.number_max;
    }
    int digits = 1;
    for (unsigned long long v = g.number_max; v >= 10; v /= 10)
    {
        ++digits;
    }
    g.number_digits = digits;
    g.number_digit = digits - 1;
    g.modal = Modal::Number;
    g.modal_t = 0.0f;
    play(Cue::OpenMenu);
}

void commit_number()
{
    if (g.number_id == RowId::RawValue)
    {
        const RawItem &it = g_rb.items[g.number_index];
        char v[40];
        if (same_text(it.kind, "float")) rb_fmt(v, v + sizeof v, static_cast<double>(g.number_value) / 100.0, true);
        else
        {
            char *at = append_uint(v, v + sizeof v, g.number_value);
            (void)at;
        }
        raw_stage(it, v);
        return;
    }
    if (g.number_id == RowId::Money)
    {
        g.edits.money_set[g.number_index] = true;
        g.edits.money[g.number_index] = g.number_value;
    }
    else if (g.number_id == RowId::Health)
    {
        g.edits.health_set = true;
        g.edits.health = static_cast<int>(g.number_value);
    }
    else if (g.number_id == RowId::AmmoRow)
    {
        g.edits.ammo_set[g.number_index] = true;
        g.edits.ammo_value[g.number_index] = static_cast<long long>(g.number_value);
    }
    else if (g.number_id == RowId::AttrSkills)
    {
        g.edits.skills_set[g.number_index] = true;
        g.edits.skills[g.number_index] = static_cast<int>(g.number_value);
    }
    else if (g.number_id == RowId::AttrLevel)
    {
        g.edits.level_set[g.number_index / 3][g.number_index % 3] = true;
        g.edits.level[g.number_index / 3][g.number_index % 3] = static_cast<int>(g.number_value);
    }
    else if (g.number_id == RowId::AttrCap)
    {
        g.edits.cap_set[g.number_index / 4][g.number_index % 4] = true;
        g.edits.cap[g.number_index / 4][g.number_index % 4] = static_cast<int>(g.number_value);
    }
    else if (g.number_id == RowId::GenField)
    {
        const GenField &f = g.gen.fields[g.number_index];
        const double step = f.type == GenType::Float ? (f.step > 0.0 ? f.step : 0.01) : 1.0;
        g.gen_edits.set[g.number_index] = true;
        g.gen_edits.value[g.number_index] = static_cast<double>(g.number_value) * step;
    }
    else if (g.number_id == RowId::NamedStat && g.number_value != g.number_initial)
    {
        const int i = g.number_index / 4, k = g.number_index % 4;
        g.edits.named_set[i][k] = true;
        g.edits.named_value[i][k] = static_cast<double>(g.number_value) * stat_scale(g.gta.named[i].unit);
    }
}

extern bool g_choice_leave;
int g_choice_days = 0; // 1: the dropdown is Days Later's
const int kDayChoices[] = {0, 1, 2, 3, 5, 7, 14, 30};

void open_days_choice(float anchor_y)
{
    g_choice_leave = false;
    g_choice_days = 1;
    g.choice_count = 0;
    g.choice_current = 0;
    for (int i = 0; i < static_cast<int>(sizeof kDayChoices / sizeof kDayChoices[0]); ++i)
    {
        fmt_days(g.choice_labels[g.choice_count], sizeof g.choice_labels[g.choice_count], kDayChoices[i]);
        if (kDayChoices[i] == g.edits.days) g.choice_current = g.choice_count;
        ++g.choice_count;
    }
    g.choice_focus = g.choice_current;
    g.choice_anchor_y = anchor_y;
    g.modal = Modal::Choice;
    g.modal_t = 0.0f;
    play(Cue::OpenMenu);
}

void open_time_choice(float anchor_y)
{
    g_choice_leave = false;
    g_choice_days = 0;
    const int hour = g.edits.time_set ? g.edits.hour : g.gta.hour;
    const int minute = g.edits.time_set ? g.edits.minute : g.gta.minute;
    g.choice_count = 0;
    // First entry keeps the save's own time.
    char current[32];
    char hm[16];
    fmt_time(hm, sizeof hm, g.gta.hour, g.gta.minute);
    char *at = append_text(current, current + sizeof current, "As Saved (");
    at = append_text(at, current + sizeof current, hm);
    append_text(at, current + sizeof current, ")");
    copy_text(g.choice_labels[g.choice_count++], 32, current);
    g.choice_current = 0;
    for (int i = 0; i < 5; ++i)
    {
        char label[32];
        char t[16];
        fmt_time(t, sizeof t, kTimeHours[i], 0);
        at = append_text(label, label + sizeof label, kTimeLabels[i]);
        at = append_text(at, label + sizeof label, "  ");
        append_text(at, label + sizeof label, t);
        copy_text(g.choice_labels[g.choice_count], 32, label);
        if (g.edits.time_set && hour == kTimeHours[i] && minute == 0)
        {
            g.choice_current = g.choice_count;
        }
        ++g.choice_count;
    }
    g.choice_focus = g.choice_current;
    g.choice_anchor_y = anchor_y;
    g.modal = Modal::Choice;
    g.modal_t = 0.0f;
    play(Cue::OpenMenu);
}

bool g_choice_leave = false;
int g_choice_field = -1; // a generic enum field the dropdown is for

void open_leave_choice(float anchor_y)
{
    g_choice_leave = true;
    g.choice_count = 0;
    copy_text(g.choice_labels[g.choice_count++], 32, "None");
    g.choice_current = g.edits.map_leave1;
    for (int i = 0; i < g.gta.leave_count && g.choice_count < 8; ++i)
    {
        char label[32];
        copy_text(label, sizeof label, g.gta.leave_name[i]);
        copy_text(g.choice_labels[g.choice_count++], 32, label);
    }
    if (g.choice_current >= g.choice_count)
    {
        g.choice_current = 0;
    }
    g.choice_focus = g.choice_current > 0 ? g.choice_current : (g.gta.leave_default >= 0 && g.gta.leave_default + 1 < g.choice_count ? g.gta.leave_default + 1 : 0);
    g.choice_anchor_y = anchor_y;
    g.modal = Modal::Choice;
    g.modal_t = 0.0f;
    play(Cue::OpenMenu);
}

bool save_options_choice(); // Save Options menus, defined with them below

void commit_choice()
{
    if (g_choice_mode != ChoiceMode::None)
    {
        save_options_choice();
        return;
    }
    if (g_choice_field >= 0)
    {
        const GenField &f = g.gen.fields[g_choice_field];
        if (g.choice_focus >= 0 && g.choice_focus < f.option_count)
        {
            g.gen_edits.set[g_choice_field] = true;
            copy_text(g.gen_edits.text[g_choice_field], sizeof g.gen_edits.text[g_choice_field], generic_option(g.gen, f, g.choice_focus).value);
        }
        g_choice_field = -1;
        return;
    }
    if (g_choice_leave)
    {
        g_choice_leave = false;
        g_choice_days = 0;
        g.edits.map_leave1 = g.choice_focus;
        return;
    }
    if (g_choice_days)
    {
        g_choice_days = 0;
        if (g.choice_focus >= 0 && g.choice_focus < static_cast<int>(sizeof kDayChoices / sizeof kDayChoices[0]))
            g.edits.days = kDayChoices[g.choice_focus];
        return;
    }
    if (g.choice_focus == 0)
    {
        g.edits.time_set = false;
    }
    else
    {
        g.edits.time_set = true;
        g.edits.hour = kTimeHours[g.choice_focus - 1];
        g.edits.minute = 0;
    }
}

// ---- a generic enum with a long option list (skills, augments, weapons, attachments): the full-screen picker, one
// tab per option group ----
int g_ep_field = -1;
int g_ep_tabs = 0;
char g_ep_tab[16][24];

int ep_option(int tab, int i)
{
    const GenField &f = g.gen.fields[g_ep_field];
    int seen = 0;
    for (int k = 0; k < f.option_count; ++k)
    {
        const GenOption &o = generic_option(g.gen, f, k);
        if (g_ep_tabs > 1 && !same_text(o.group, g_ep_tab[tab]))
        {
            continue;
        }
        if (seen++ == i)
        {
            return k;
        }
    }
    return -1;
}
const char *ep_current()
{
    const GenField &f = g.gen.fields[g_ep_field];
    return g.gen_edits.set[g_ep_field] ? g.gen_edits.text[g_ep_field] : f.text;
}
const char *ep_title(void *) { return g.gen.fields[g_ep_field].label; }
int ep_tabs(void *) { return g_ep_tabs; }
const char *ep_tab(void *, int t) { return g_ep_tab[t]; }
int ep_count(void *, int t)
{
    const GenField &f = g.gen.fields[g_ep_field];
    int n = 0;
    for (int k = 0; k < f.option_count; ++k)
    {
        n += g_ep_tabs <= 1 || same_text(generic_option(g.gen, f, k).group, g_ep_tab[t]);
    }
    return n;
}
const char *ep_label(void *, int t, int i)
{
    const int k = ep_option(t, i);
    return k < 0 ? "" : generic_option(g.gen, g.gen.fields[g_ep_field], k).label;
}
const char *ep_value(void *, int t, int i)
{
    const int k = ep_option(t, i);
    if (k < 0)
    {
        return "";
    }
    const GenField &f = g.gen.fields[g_ep_field];
    const GenOption &o = generic_option(g.gen, f, k);
    if (same_text(o.value, ep_current()))
    {
        return g.gen_edits.set[g_ep_field] && !same_text(ep_current(), f.text) ? "Chosen" : "Current";
    }
    return "";
}
bool ep_pick(void *, int t, int i)
{
    const int k = ep_option(t, i);
    if (k < 0)
    {
        return false;
    }
    const GenField &f = g.gen.fields[g_ep_field];
    g.gen_edits.set[g_ep_field] = true;
    copy_text(g.gen_edits.text[g_ep_field], sizeof g.gen_edits.text[g_ep_field], generic_option(g.gen, f, k).value);
    return true;
}
void ep_details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    const int k = ep_option(t, i);
    *nl = 0;
    if (k < 0)
    {
        return;
    }
    const GenField &f = g.gen.fields[g_ep_field];
    const GenOption &o = generic_option(g.gen, f, k);
    copy_text(title, cap, o.label);
    if (o.group[0])
    {
        char *at = append_text(lines[*nl], lines[*nl] + 96, "Kind|");
        append_text(at, lines[*nl] + 96, o.group);
        ++*nl;
    }
    const char *cur = ep_current();
    const char *cl = generic_option_label(g.gen, f, cur);
    char *at = append_text(lines[*nl], lines[*nl] + 96, "Now|");
    append_text(at, lines[*nl] + 96, cl[0] ? cl : cur);
    ++*nl;
    copy_text(note, ncap, f.desc[0] ? f.desc : "Press X to choose it.");
}
int ep_initial(void *, int *tab)
{
    for (int t = 0; t < g_ep_tabs; ++t)
    {
        const int n = ep_count(nullptr, t);
        for (int i = 0; i < n; ++i)
        {
            const int k = ep_option(t, i);
            if (k >= 0 && same_text(generic_option(g.gen, g.gen.fields[g_ep_field], k).value, ep_current()))
            {
                *tab = t;
                return i;
            }
        }
    }
    return -1;
}
void ep_footer(void *, char *out, int cap)
{
    const GenField &f = g.gen.fields[g_ep_field];
    char *at = append_uint(out, out + cap, static_cast<unsigned long long>(f.option_count));
    append_text(at, out + cap, f.option_count == 1 ? " choice" : " choices");
}
void open_enum_picker(int field)
{
    g_ep_field = field;
    g_ep_tabs = 0;
    const GenField &f = g.gen.fields[field];
    for (int k = 0; k < f.option_count; ++k)
    {
        const char *grp = generic_option(g.gen, f, k).group;
        if (!grp[0])
        {
            continue;
        }
        bool have = false;
        for (int t = 0; t < g_ep_tabs && !have; ++t)
        {
            have = same_text(g_ep_tab[t], grp);
        }
        if (!have && g_ep_tabs < 16)
        {
            copy_text(g_ep_tab[g_ep_tabs++], sizeof g_ep_tab[0], grp);
        }
    }
    if (g_ep_tabs <= 1)
    {
        g_ep_tabs = 1;
        copy_text(g_ep_tab[0], sizeof g_ep_tab[0], "All");
    }
    PickerProvider pv{};
    pv.title = ep_title;
    pv.tab_count = ep_tabs;
    pv.tab_name = ep_tab;
    pv.count = ep_count;
    pv.label = ep_label;
    pv.value = ep_value;
    pv.pick = ep_pick;
    pv.details = ep_details;
    pv.footer = ep_footer;
    pv.initial = ep_initial;
    picker_open(pv, nullptr, g.platform.play);
}

float row_center_y(int index); // defined with layout below

void activate_row(int index)
{
    if (index < 0 || index >= g.row_count)
    {
        return;
    }
    Row &r = g.rows[index];
    if (!r.enabled && r.kind != RowKind::Open)
    {
        play(Cue::Error);
        return;
    }
    g.press = 1.0f;
    const bool was_on = r.on;
    switch (r.id)
    {
    case RowId::Retry:
        play(Cue::Enter);
        g.offline = false;
        g.loaded = false;
        request_load();
        return;
    case RowId::Save:
    {
        Game &game = g.games[g.home_nav];
        g.open_game = g.home_nav;
        g.open_save = r.index;
        if (game_editable(game.kind))
        {
            play(Cue::Enter);
            submit(JobKind::OpenSave, "Opening save\xE2\x80\xA6");
        }
        else
        {
            play(Cue::Enter);
            g.gta = GtaState{};
            g.snapshots = SnapshotList{};
            open_editor(false);
        }
        return;
    }
    case RowId::Money:
    case RowId::Health:
    case RowId::AmmoRow:
        open_number(r, row_center_y(index));
        return;
    case RowId::NamedStat:
        if (r.kind == RowKind::Number)
        {
            open_number(r, row_center_y(index));
            return;
        }
        {
            const int i = r.index / 4, k = r.index % 4;
            g.edits.named_set[i][k] = true;
            g.edits.named_value[i][k] = r.on ? 0.0 : 1.0;
        }
        break;
    case RowId::Time:
        open_time_choice(row_center_y(index));
        return;
    case RowId::Days:
        open_days_choice(row_center_y(index));
        return;
    case RowId::MapReveal:
        g.edits.map_reveal = !g.edits.map_reveal;
        if (g.edits.map_reveal && g.edits.map_leave1 == 0 && g.gta.leave_default >= 0)
        {
            g.edits.map_leave1 = 0; // reveal everything unless a region is picked
        }
        break;
    case RowId::MapLeave:
        open_leave_choice(row_center_y(index));
        return;
    case RowId::Armour:
        g.edits.armour_full = !g.edits.armour_full;
        break;
    case RowId::Ammo:
        g.edits.ammo_refill = !g.edits.ammo_refill;
        break;
    case RowId::Consumables:
        g.edits.consumables_all = !g.edits.consumables_all;
        break;
    case RowId::MissingAmmo:
        g.edits.missing_add[r.index] = !g.edits.missing_add[r.index];
        break;
    case RowId::MoneyStacks:
        g.edits.money_stacks[r.index] = !g.edits.money_stacks[r.index];
        if (!g.edits.money_stacks[r.index] && g.edits.money_set[r.index] && g.edits.money[r.index] > g.gta.money[r.index].max)
        {
            g.edits.money[r.index] = g.gta.money[r.index].max; // back within the plain limit
        }
        break;
    case RowId::MoneyRepair:
        g.edits.money_repair[r.index] = !g.edits.money_repair[r.index];
        break;
    case RowId::AttrSkills:
    case RowId::AttrLevel:
    case RowId::AttrCap:
        open_number(r, row_center_y(index));
        return;
    case RowId::AttrMeter:
        g.edits.meter_full[r.index] = !g.edits.meter_full[r.index];
        break;
    case RowId::GunsPicker:
        play(Cue::OpenMenu);
        open_gun_picker(r.index);
        return;
    case RowId::WdBrowse:
        play(Cue::OpenMenu);
        open_wd_picker(r.index);
        return;
    case RowId::WdOutfits:
        play(Cue::OpenMenu);
        open_outfit_picker(r.index);
        return;
    case RowId::RadioMusic:
        g.edits.radio_unlock = g.edits.radio_unlock ? 0 : 1;
        break;
    case RowId::RadioTalk:
        g.edits.radio_unlock = g.edits.radio_unlock == 2 ? 1 : 2;
        break;
    case RowId::RadioVault:
        g.edits.radio_vault = !g.edits.radio_vault;
        break;
    case RowId::NewsRead:
        g.edits.news_read = !g.edits.news_read;
        break;
    case RowId::Contacts:
        play(Cue::OpenMenu);
        open_contacts_picker();
        return;
    case RowId::Teleport:
        play(Cue::OpenMenu);
        open_teleport_picker();
        return;
    case RowId::RawBrowse:
        play(Cue::OpenMenu);
        g_rb.sections = true;
        g_rb.found = false;
        g_rb.focus = -1;
        g_rb.depth = 0;
        submit_raw("", "", 0);
        return;
    case RowId::CmpPart:
        g.edits.cmp_part[r.index] = !g.edits.cmp_part[r.index];
        break;
    case RowId::GarMods:
        play(Cue::OpenMenu);
        open_car_list();
        return;
    case RowId::GarVehicles:
    case RowId::GarAdd:
    case RowId::GarProps:
        play(Cue::OpenMenu);
        open_garage_picker(r.id == RowId::GarVehicles ? 0 : r.id == RowId::GarAdd ? 1 : 2);
        return;
    case RowId::WdSalon:
        play(Cue::OpenMenu);
        open_salon_picker(r.index);
        return;
    case RowId::WdShop:
        play(Cue::OpenMenu);
        open_shop_picker(r.index);
        return;
    case RowId::WdAll:
        g.edits.wd_all[r.index] = !g.edits.wd_all[r.index];
        break;
    case RowId::WdStory:
        g.edits.wd_story = !g.edits.wd_story;
        break;
    case RowId::WdWatches:
        g.edits.wd_watches = !g.edits.wd_watches;
        break;
    case RowId::GunsFinishes:
        g.edits.guns_finishes = !g.edits.guns_finishes;
        break;
    case RowId::GunsComplete:
        g.edits.guns_complete = !g.edits.guns_complete;
        break;
    case RowId::GenField:
    {
        const GenField &f = g.gen.fields[r.index];
        if (f.type == GenType::Bool)
        {
            const double cur = g.gen_edits.set[r.index] ? g.gen_edits.value[r.index] : f.value;
            g.gen_edits.set[r.index] = true;
            g.gen_edits.value[r.index] = cur != 0.0 ? 0.0 : 1.0;
            break;
        }
        if (f.type == GenType::Enum && generic_needs_picker(g.gen, f))
        {
            open_enum_picker(r.index);
            return;
        }
        if (f.type == GenType::String && !f.readonly)
        {
            g_text_field = r.index;
            g_text_raw = -1;
            const int ml = f.max_length > 0 && f.max_length < 95 ? f.max_length : 64;
            keyboard_open(g_text_kb, f.label, g.gen_edits.set[r.index] ? g.gen_edits.text[r.index] : f.text, false, ml);
            play(Cue::OpenDialog);
            return;
        }
        if (f.type == GenType::Enum)
        {
            g_choice_leave = false;
            g_choice_days = 0;
            g_choice_field = r.index;
            g.choice_count = f.option_count < 8 ? f.option_count : 8;
            const char *cur = g.gen_edits.set[r.index] ? g.gen_edits.text[r.index] : f.text;
            g.choice_current = 0;
            for (int o = 0; o < g.choice_count; ++o)
            {
                const GenOption &opt = generic_option(g.gen, f, o);
                copy_text(g.choice_labels[o], sizeof g.choice_labels[o], opt.label);
                if (same_text(opt.value, cur))
                {
                    g.choice_current = o;
                }
            }
            g.choice_focus = g.choice_current;
            g.choice_anchor_y = row_center_y(index);
            g.modal = Modal::Choice;
            g.modal_t = 0.0f;
            play(Cue::OpenMenu);
            return;
        }
        open_number(r, row_center_y(index));
        return;
    }
    case RowId::Look:
        play(Cue::OpenMenu);
        looks_open(r.index, g.edits.look_set[r.index] ? g.edits.look_id[r.index] : g.gta.looks[r.index].now, g.platform.play);
        return;
    case RowId::LookOwn:
    {
        const int who = r.index;
        if (g.edits.look_restore[who] || (g.edits.look_set[who] && same_text(g.edits.look_id[who], "own")))
        {
            g.edits.look_set[who] = false;
            g.edits.look_restore[who] = nullptr;
        }
        else if (g.kept_len[who] > 0 && !same_text(g.gta.looks[who].now, "own"))
        {
            g.edits.look_set[who] = false;
            g.edits.look_restore[who] = g.kept[who];
        }
        else
        {
            g.edits.look_set[who] = true;
            copy_text(g.edits.look_id[who], sizeof g.edits.look_id[who], "own");
            g.edits.look_parts[who] = kPartFace | kPartHair | kPartBody;
            g.edits.look_own_skin[who] = false;
        }
        break;
    }
    case RowId::ShapeReset:
        g.edits.shape_reset[r.index] = !g.edits.shape_reset[r.index];
        break;
    case RowId::Shape:
        if (!g.edits.shape_pick[r.index / kSliders][r.index % kSliders])
        {
            play(Cue::CannotMove);
            return;
        }
        g.edits.shape_pick[r.index / kSliders][r.index % kSliders] = 0;
        play(Cue::Back);
        return;
    case RowId::MaxStats:
        g.edits.max_stats = !g.edits.max_stats;
        break;
    case RowId::StatPreset:
        g.edits.stat_preset[r.index] = !g.edits.stat_preset[r.index];
        break;
    case RowId::StoryFlag:
        g.edits.story_flag = !g.edits.story_flag;
        break;
    case RowId::Cheat:
        g.edits.cheat[r.index] = !g.edits.cheat[r.index];
        break;
    case RowId::Backup:
    {
        char when[64];
        format_when(when, sizeof when, g.snapshots.items[r.index].created);
        char text[300];
        char *at = append_text(text, text + sizeof text, "Your save will go back to how it was on ");
        at = append_text(at, text + sizeof text, when);
        at = append_text(at, text + sizeof text, ". A backup of the current save is made first.");
        if (change_count() > 0)
        {
            append_text(at, text + sizeof text, " Your unsaved changes will be lost.");
        }
        play(Cue::OpenDialog);
        open_dialog("Restore This Backup?", text, "Restore", "Cancel", DialogAction::Restore, r.index);
        return;
    }
    default:
        return;
    }
    play(was_on ? Cue::SwitchOff : Cue::SwitchOn);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void move_pane(int delta)
{
    int &sel = pane_index();
    int next = sel;
    for (int step = 0; step < g.row_count; ++step)
    {
        next += delta;
        if (next < 0 || next >= g.row_count)
        {
            if (delta > 0 && g.page == Page::Editor && change_count() > 0)
            {
                g.column = Column::Footer;
                play(Cue::Move);
            }
            else
            {
                play(Cue::CannotMove);
            }
            return;
        }
        if (row_focusable(g.rows[next]))
        {
            sel = next;
            play(Cue::Move);
            return;
        }
    }
}

void input_number(unsigned p)
{
    unsigned long long step = 1;
    for (int i = 0; i < g.number_digit; ++i)
    {
        step *= 10;
    }
    if (p & kBtnUp)
    {
        g.number_value = g.number_max - g.number_value < step ? g.number_max : g.number_value + step;
        play(Cue::Move);
    }
    if (p & kBtnDown)
    {
        g.number_value = g.number_value < g.number_min + step ? g.number_min : g.number_value - step;
        play(Cue::Move);
    }
    if (p & kBtnLeft)
    {
        if (g.number_digit < g.number_digits - 1)
        {
            ++g.number_digit;
            play(Cue::Move);
        }
    }
    if (p & kBtnRight)
    {
        if (g.number_digit > 0)
        {
            --g.number_digit;
            play(Cue::Move);
        }
    }
    if (p & kBtnTriangle)
    {
        g.number_value = g.number_max;
        play(Cue::SwitchOn);
    }
    if (p & kBtnSquare)
    {
        g.number_value = g.number_min;
        play(Cue::SwitchOff);
    }
    if (p & kBtnCross)
    {
        commit_number();
        g.modal = Modal::None;
        play(Cue::Enter);
    }
    else if (p & kBtnCircle)
    {
        g.modal = Modal::None;
        play(Cue::CloseMenu);
    }
}

void input_choice(unsigned p)
{
    if (p & kBtnCircle)
    {
        g_choice_leave = false;
        g_choice_days = 0;
    }
    if ((p & kBtnUp) && g.choice_focus > 0)
    {
        --g.choice_focus;
        play(Cue::Move);
    }
    if ((p & kBtnDown) && g.choice_focus < g.choice_count - 1)
    {
        ++g.choice_focus;
        play(Cue::Move);
    }
    if (p & kBtnCross)
    {
        g_modal_reopened = false;
        commit_choice();
        if (!g_modal_reopened)
        {
            g.modal = Modal::None;
        }
        g_modal_reopened = false;
        play(Cue::Enter);
    }
    else if (p & kBtnCircle)
    {
        g_choice_mode = ChoiceMode::None;
        g.modal = Modal::None;
        play(Cue::CloseMenu);
    }
}

// ---------------------------------------------------------------------------
// Save Options (Options on a save): export to USB, copy for another account, change region
// ---------------------------------------------------------------------------

const SaveEntry *selected_save()
{
    if (g.page != Page::Home || g.column != Column::Pane || g.home_pane < 0 || g.home_pane >= g.row_count ||
        g.rows[g.home_pane].id != RowId::Save || g.home_nav < 0 || g.home_nav >= g.game_count)
        return nullptr;
    const Game &game = g.games[g.home_nav];
    const int row = g.rows[g.home_pane].index;
    return row >= 0 && row < game.count ? &g.saves.items[game.saves[row]] : nullptr;
}

const SaveEntry *options_save()
{
    return g_opt_save >= 0 && g_opt_save < g.saves.count ? &g.saves.items[g_opt_save] : nullptr;
}

void run_pending(const char *busy)
{
    if (!g.platform.submit || !g.platform.submit(g_pending))
    {
        play(Cue::Error);
        return;
    }
    g.running = g_pending.kind;
    g.modal = Modal::Busy;
    copy_text(g.busy_text, sizeof g.busy_text, busy);
}

void start_save_log()
{
    g_pending = Job{};
    g_pending.kind = JobKind::SaveLog;
    run_pending("Saving a log\xE2\x80\xA6");
}

// the home screen's Options away from a save: everything at once, and the support log
void options_menu(ChoiceMode mode);
const char *g_pending_busy = "";
// Bring In Files: the sources Flan Saves offered, in the menu's order
char g_bring_ids[15][2200];
int g_bring_count = 0;
// the Trash and the replaced saves: the list Flan Saves sent, in the menu's order
enum class ListFor { None, Trash, Replaced, Computers };
ListFor g_list_for = ListFor::None;
char g_list_ids[16][700];
char g_list_text[16][240];     // the save, its user and when, for the confirm dialog
int g_list_count = 0;
bool g_act_delete = false;     // the job deletes the save on screen: the home screen goes back to the games
const char *g_act_done = "";   // the result dialog's title and default text, and its failure title
const char *g_act_text = "";
const char *g_act_fail = "";

char *append_hex_text(char *at, char *limit, const char *text)
{
    static const char kHex[] = "0123456789abcdef";
    for (const unsigned char *c = reinterpret_cast<const unsigned char *>(text); *c && limit - at > 3; ++c)
    {
        *at++ = kHex[*c >> 4];
        *at++ = kHex[*c & 15];
    }
    *at = 0;
    return at;
}

void start_fetch(ListFor which)
{
    g_list_for = which;
    g_pending = Job{};
    g_pending.kind = JobKind::Fetch;
    copy_text(g_pending.body, sizeof g_pending.body,
              which == ListFor::Trash ? "/api/trash" : which == ListFor::Computers ? "/api/pc/computers" : "/api/replaced");
    run_pending(which == ListFor::Computers ? "Looking for computers\xE2\x80\xA6" : "Loading\xE2\x80\xA6");
    g_modal_reopened = true;
}

// an Act job waiting for its confirm dialog: path is the Flan Saves request, hex_id goes on its end
void pending_act(const char *path, const char *hex_id, const char *busy, const char *done, const char *text, const char *fail)
{
    g_pending = Job{};
    g_pending.kind = JobKind::Act;
    char *at = append_text(g_pending.body, g_pending.body + sizeof g_pending.body, path);
    if (hex_id) append_hex_text(at, g_pending.body + sizeof g_pending.body, hex_id);
    g_pending_busy = busy;
    g_act_done = done;
    g_act_text = text;
    g_act_fail = fail;
    g_act_delete = false;
}
int usb_save_count()
{
    int n = 0;
    for (int i = 0; i < g.saves.count; ++i) n += g.saves.items[i].usb;
    return n;
}

// Back Up Everything to a Computer: the page's address Flan Saves sent, and the steps to open it on a computer
char g_pc_address[80] = "";
// the computer list is for Install Everything from a Computer (for this user) rather than a backup
bool g_pc_import = false;
int g_pc_import_user = -1;
void pc_setup_dialog()
{
    char text[600];
    if (!g_pc_address[0])
    {
        open_dialog("Connect to Your Network", "Connect this PS5 to your home network with Wi-Fi or a LAN cable, then choose "
                    "Check Again. Your computer needs to be on the same network.", "Check Again", "Cancel", DialogAction::PcCheck);
        g_modal_reopened = true;
        return;
    }
    tr_fill(text, sizeof text, "1. On a computer on the same network as this PS5, open a web browser (Chrome, Edge, Safari or "
                               "Firefox).\n2. Type this whole address, with /pc at the end, and press Enter:\n{address}\n3. Give the computer a name, choose "
                               "Connect and leave the page open.\n\nThen choose Check Again. Next time, just open that page.",
            "{address}", g_pc_address);
    open_dialog("Set Up a Computer", text, "Check Again", "Cancel", DialogAction::PcCheck);
    g_modal_reopened = true;
}
// the reply of /api/pc/computers: the connected computers to pick from, or the steps to connect one
void pc_computers_result(const JobResult &r)
{
    const char *limit = r.raw + r.raw_len;
    if (!read_string(r.raw, limit, "\"address\":", g_pc_address, sizeof g_pc_address)) g_pc_address[0] = 0;
    g_list_count = 0;
    g.choice_count = 0;
    const char *at = find_array(r.raw, limit, "\"computers\"");
    while (at && at < limit && g_list_count < 8)
    {
        while (at < limit && (*at == ' ' || *at == ',' || *at == '\n')) ++at;
        if (at >= limit || *at != '{') break;
        const char *close = nullptr;
        bool in_str = false;
        for (const char *c = at + 1; c < limit && !close; ++c)
        {
            if (in_str) { if (*c == '\\') ++c; else if (*c == '"') in_str = false; }
            else if (*c == '"') in_str = true;
            else if (*c == '}') close = c;
        }
        if (!close) break;
        char id[32], name[64];
        if (read_string(at, close + 1, "\"id\":", id, sizeof id) && read_string(at, close + 1, "\"name\":", name, sizeof name))
        {
            copy_text(g_list_ids[g_list_count], sizeof g_list_ids[0], id);
            copy_text(g_list_text[g_list_count], sizeof g_list_text[0], name);
            copy_text(g.choice_labels[g.choice_count++], 48, name);
            ++g_list_count;
        }
        at = close + 1;
    }
    if (!g_list_count)
    {
        play(Cue::OpenDialog);
        pc_setup_dialog();
        return;
    }
    copy_text(g.choice_labels[g.choice_count++], 48, "Set Up Another Computer");
    g_opt_save = -1;
    options_menu(ChoiceMode::Computers);
}

void open_home_options()
{
    g_opt_save = -1;
    g.choice_count = 0;
    copy_text(g.choice_labels[g.choice_count++], 48, "Back Up Everything");
    if (usb_save_count()) copy_text(g.choice_labels[g.choice_count++], 48, "Install Everything from USB");
    copy_text(g.choice_labels[g.choice_count++], 48, "Install Everything from a Computer");
    copy_text(g.choice_labels[g.choice_count++], 48, "Trash");
    copy_text(g.choice_labels[g.choice_count++], 48, "Bring Back a Replaced Save");
    copy_text(g.choice_labels[g.choice_count++], 48, "Save a Log for Support");
    options_menu(ChoiceMode::HomeOptions);
}

void ask_save_log()
{
    open_dialog("Save a Log?",
                "The log lists the saves on this console and what Flan Saves did, to help find a problem. User names, "
                "Account IDs and IP addresses are left out. With a USB drive connected, it's saved there.",
                "Save a Log", "Cancel", DialogAction::SaveLog);
    play(Cue::OpenDialog);
}

void options_menu(ChoiceMode mode)
{
    g_choice_mode = mode;
    g_choice_field = -1;
    g_choice_leave = false;
    g_choice_days = 0;
    g.choice_current = -1;
    g.choice_focus = 0;
    g.choice_anchor_y = g.home_pane >= 0 ? row_center_y(g.home_pane) : 400.0f;
    if (g.choice_anchor_y > 700.0f) g.choice_anchor_y = 700.0f;
    g.modal = Modal::Choice;
    g.modal_t = 0.0f;
    g_modal_reopened = true;
    play(Cue::OpenMenu);
}

void open_save_options()
{
    const SaveEntry *e = selected_save();
    if (!e) return;
    g_opt_save = static_cast<int>(e - g.saves.items);
    g.choice_count = 0;
    if (e->usb)
    {
        // a save on a USB drive (Export to USB, a copy for this account, or PS5/SAVEDATA/GARLIC): install it here
        copy_text(g.choice_labels[g.choice_count++], 48, "Install on This Console");
        copy_text(g.choice_labels[g.choice_count++], 48, "Save a Log for Support");
        options_menu(ChoiceMode::UsbOptions);
        return;
    }
    copy_text(g.choice_labels[g.choice_count++], 48, "Export to USB");
    copy_text(g.choice_labels[g.choice_count++], 48, "Share as One File");
    copy_text(g.choice_labels[g.choice_count++], 48, "Bring In Files (Experimental)");
    copy_text(g.choice_labels[g.choice_count++], 48, "Copy to Another Account");
    copy_text(g.choice_labels[g.choice_count++], 48, "Change Region");
    copy_text(g.choice_labels[g.choice_count++], 48, "Delete");
    copy_text(g.choice_labels[g.choice_count++], 48, "Save a Log for Support");
    options_menu(ChoiceMode::SaveOptions);
}

void pending_for(const SaveEntry &e, JobKind kind)
{
    g_pending = Job{};
    g_pending.kind = kind;
    g_pending.list_index = e.list_index;
    g_pending.game = game_kind(e.title_id);
    copy_text(g_pending.uid, sizeof g_pending.uid, e.user_id);
    append_text(append_text(append_text(g_pending.expect, g_pending.expect + sizeof g_pending.expect, e.title_id),
                            g_pending.expect + sizeof g_pending.expect, "/"),
                g_pending.expect + sizeof g_pending.expect, e.save_name);
}

// Install on This Console: the users of this console, each signs the copy for their own account
void open_install_menu()
{
    g.choice_count = 0;
    for (int i = 0; i < g_users.count && g.choice_count < 12; ++i)
        copy_text(g.choice_labels[g.choice_count++], 48, g_users.items[i].name);
    if (!g.choice_count)
    {
        play(Cue::Error);
        open_dialog("No Users", "No users were found on this console.", "OK", nullptr, DialogAction::Dismiss);
        return;
    }
    options_menu(ChoiceMode::Install);
}

void open_account_menu()
{
    g.choice_count = 0;
    for (int i = 0; i < g_users.count && g.choice_count < 12; ++i)
    {
        char label[48];
        char *at = append_text(label, label + sizeof label, g_users.items[i].name);
        if (g_users.items[i].account_id[0])
            append_text(append_text(at, label + sizeof label, "  \xC2\xB7  0x"), label + sizeof label, g_users.items[i].account_id);
        copy_text(g.choice_labels[g.choice_count++], 48, label);
    }
    copy_text(g.choice_labels[g.choice_count++], 48, "Enter an Account ID\xE2\x80\xA6");
    options_menu(ChoiceMode::Account);
}

// the store region of a Title ID from titles.pak, 0 when the list hasn't got it
char region_of(const char *tid)
{
    TitleInfo t;
    return title_info(tid, &t) ? t.region : 0;
}

// Change Region: every other region's copy of the game (titles.pak), by region; the Title ID only where two copies
// share a region or the list doesn't know it
void open_region_menu(const SaveEntry &e)
{
    static const char *const kGta[] = {"PPSA01547", "PPSA29660", "PPSA38500"};
    char reg[16] = {0};
    int n = 0;
    auto add = [&](const char *tid) {
        if (n >= 15 || same_text(tid, e.title_id)) return;
        for (int k = 0; k < n; ++k) if (same_text(g_region_tids[k], tid)) return;
        copy_text(g_region_tids[n], 16, tid);
        reg[n++] = region_of(tid);
    };
    TitleInfo copies[15];
    const int nc = title_copies(e.title_id, copies, 15);
    for (int i = 0; i < nc; ++i) add(copies[i].tid);
    if (game_kind(e.title_id) == GameKind::Gta6)
        for (const char *t : kGta) add(t);
    // other Title IDs on the console with the same game name
    for (int i = 0; i < g.saves.count; ++i)
        if (e.title_name[0] && same_text(g.saves.items[i].title_name, e.title_name)) add(g.saves.items[i].title_id);
    // by region, the Americas first
    static const char kOrder[] = "WUEAJHK";
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0; --j)
        {
            auto rank = [&](char r) { for (int q = 0; kOrder[q]; ++q) if (kOrder[q] == r) return q; return 9; };
            if (rank(reg[j]) >= rank(reg[j - 1])) break;
            char t[16];
            copy_text(t, 16, g_region_tids[j]);
            copy_text(g_region_tids[j], 16, g_region_tids[j - 1]);
            copy_text(g_region_tids[j - 1], 16, t);
            const char r = reg[j];
            reg[j] = reg[j - 1];
            reg[j - 1] = r;
        }
    g.choice_count = 0;
    for (int k = 0; k < n; ++k)
    {
        char *label = g.choice_labels[g.choice_count++];
        if (!reg[k])
        {
            copy_text(label, 48, g_region_tids[k]);
            continue;
        }
        bool shared = reg[k] == region_of(e.title_id);     // the save's own copy is from there too
        for (int q = 0; q < n; ++q) shared = shared || (q != k && reg[q] == reg[k]);
        char *at = append_text(label, label + 48, region_label(reg[k]));
        if (shared) append_text(append_text(at, label + 48, "  \xC2\xB7  "), label + 48, g_region_tids[k]);
    }
    copy_text(g.choice_labels[g.choice_count++], 48, "Enter a Title ID\xE2\x80\xA6");
    options_menu(ChoiceMode::Region);
}

void confirm_transfer(const SaveEntry &e)
{
    char text[320];
    char *at = text;
    char *end = text + sizeof text;
    if (g_pending.tid[0])
    {
        const char r = region_of(g_pending.tid);
        at = append_text(at, end, "A copy of this save is installed for the ");
        if (r) at = append_text(append_text(at, end, region_label(r)), end, " copy of the game (");
        else at = append_text(at, end, "copy of the game with Title ID ");
        at = append_text(at, end, g_pending.tid);
        at = append_text(at, end, r ? "), for the same user. Play that copy of the game to load it."
                                    : ", for the same user. Play that copy of the game to load it.");
    }
    else
    {
        if (g_pending.aid[0])
        {
            // not a user on this console: the copy goes to the USB drive (PS5/FLAN-SAVES)
            at = append_text(append_text(at, end, "A copy of this save signed for Account ID 0x"), end, g_pending.aid);
            at = append_text(at, end, " is written to the USB drive, in PS5/FLAN-SAVES. Install it on that account's console. "
                                      "This save stays as it is.");
            open_dialog("Copy to Account?", text, "Copy", "Cancel", DialogAction::Transfer);
            g_modal_reopened = true;
            return;
        }
        at = append_text(at, end, e.usb ? "This save from the USB drive is signed for " : "A copy of this save is signed for ");
        at = append_text(at, end, user_name_of(g_pending.uid));
        at = append_text(at, end, " and installed for that user.");
    }
    append_text(at, end, e.usb ? " A save already there with the same name is kept as a backup first. The USB drive stays as it is."
                               : " A save already there with the same name is kept as a backup first.");
    open_dialog(g_pending.tid[0] ? "Change Region?" : e.usb ? "Install Save?" : "Copy to Account?", text,
                e.usb ? "Install" : "Copy", "Cancel", DialogAction::Transfer);
    g_modal_reopened = true;
}

// Cross in a Save Options menu.
bool save_options_choice()
{
    const ChoiceMode mode = g_choice_mode;
    g_choice_mode = ChoiceMode::None;
    const int pick = g.choice_focus;
    if (mode == ChoiceMode::HomeOptions)
    {
        const bool has_usb = usb_save_count() > 0;
        if (pick == 0)
        {
            g.choice_count = 0;
            copy_text(g.choice_labels[g.choice_count++], 48, "To a Computer");
            copy_text(g.choice_labels[g.choice_count++], 48, "To a USB Drive");
            options_menu(ChoiceMode::BackupWhere);
        }
        else if (pick >= 0 && pick < g.choice_count && same_text(g.choice_labels[pick], "Install Everything from a Computer"))
        {
            g.choice_count = 0;
            for (int i = 0; i < g_users.count && g.choice_count < 12; ++i)
                copy_text(g.choice_labels[g.choice_count++], 48, g_users.items[i].name);
            if (!g.choice_count)
            {
                play(Cue::Error);
                open_dialog("No Users", "No users were found on this console.", "OK", nullptr, DialogAction::Dismiss);
                return true;
            }
            options_menu(ChoiceMode::PcImportUser);
        }
        else if (pick >= 0 && pick < g.choice_count && same_text(g.choice_labels[pick], "Trash"))
        {
            start_fetch(ListFor::Trash);
        }
        else if (pick >= 0 && pick < g.choice_count && same_text(g.choice_labels[pick], "Bring Back a Replaced Save"))
        {
            start_fetch(ListFor::Replaced);
        }
        else if (pick == 1 && has_usb)
        {
            g.choice_count = 0;
            for (int i = 0; i < g_users.count && g.choice_count < 12; ++i)
                copy_text(g.choice_labels[g.choice_count++], 48, g_users.items[i].name);
            if (!g.choice_count)
            {
                play(Cue::Error);
                open_dialog("No Users", "No users were found on this console.", "OK", nullptr, DialogAction::Dismiss);
                return true;
            }
            options_menu(ChoiceMode::InstallAll);
        }
        else
        {
            start_save_log();
        }
        return true;
    }
    if (mode == ChoiceMode::BackupWhere)
    {
        if (pick == 0)
        {
            g_pc_import = false;
            start_fetch(ListFor::Computers);
        }
        else if (pick == 1)
        {
            int n = 0;
            for (int i = 0; i < g.saves.count; ++i) n += !g.saves.items[i].usb && !g.saves.items[i].backup;
            char text[400], num[16];
            append_uint(num, num + sizeof num, static_cast<unsigned long long>(n));
            tr_fill(text, sizeof text, "Each of the {n} saves on this console, for every user, is copied to the USB drive in "
                                       "PS5/FLAN-SAVES the way Export to USB copies one. The console's own backups are left out. "
                                       "This can take a while.", "{n}", num);
            g_pending = Job{};
            g_pending.kind = JobKind::ExportAll;
            g_pending_busy = "Backing up\xE2\x80\xA6";
            open_dialog("Back Up Everything?", text, "Back Up", "Cancel", DialogAction::RunJob);
            g_modal_reopened = true;
        }
        else return false;
        return true;
    }
    if (mode == ChoiceMode::PcImportUser)
    {
        if (pick < 0 || pick >= g_users.count) return false;
        g_pc_import = true;
        g_pc_import_user = pick;
        start_fetch(ListFor::Computers);
        return true;
    }
    if (mode == ChoiceMode::Computers)
    {
        if (pick >= 0 && pick < g_list_count && g_pc_import && g_pc_import_user >= 0 && g_pc_import_user < g_users.count)
        {
            g_pending = Job{};
            g_pending.kind = JobKind::PcImport;
            copy_text(g_pending.body, sizeof g_pending.body, g_list_ids[pick]);
            copy_text(g_pending.uid, sizeof g_pending.uid, g_users.items[g_pc_import_user].id);
            g_pending_busy = "Asking the computer\xE2\x80\xA6";
            char text[520];
            tr_fill(text, sizeof text, "On {name}, choose the backup .zip on the Flan Saves page. Every save in it is installed for "
                                       "{user}, signed for their account. A save already there with the same name is kept as a "
                                       "backup first.", "{name}", g_list_text[pick], "{user}", g_users.items[g_pc_import_user].name);
            open_dialog("Install from This Computer?", text, "Continue", "Cancel", DialogAction::RunJob);
            g_modal_reopened = true;
            return true;
        }
        if (pick >= 0 && pick < g_list_count)
        {
            g_pending = Job{};
            g_pending.kind = JobKind::PcBackup;
            copy_text(g_pending.body, sizeof g_pending.body, g_list_ids[pick]);
            g_pending_busy = "Starting the backup\xE2\x80\xA6";
            char text[480];
            tr_fill(text, sizeof text, "Every save on this console, for every user, is sent to {name} as one .zip file. Keep the Flan "
                                       "Saves page open on it until the backup is done. Saves of a game that's running are left out.",
                    "{name}", g_list_text[pick]);
            open_dialog("Back Up to This Computer?", text, "Back Up", "Cancel", DialogAction::RunJob);
            g_modal_reopened = true;
            return true;
        }
        if (pick == g_list_count)
        {
            pc_setup_dialog();
            return true;
        }
        return false;
    }
    if (mode == ChoiceMode::InstallAll)
    {
        if (pick < 0 || pick >= g_users.count) return false;
        g_pending = Job{};
        g_pending.kind = JobKind::InstallAll;
        copy_text(g_pending.uid, sizeof g_pending.uid, g_users.items[pick].id);
        g_pending_busy = "Installing\xE2\x80\xA6";
        char text[480];
        tr_fill(text, sizeof text, "Every save on the USB drive is installed for {name}, signed for their account. When a save was "
                                   "exported more than once, the newest copy is used. A save already there with the same name is kept "
                                   "as a backup first. The USB drive stays as it is.", "{name}", g_users.items[pick].name);
        open_dialog("Install Everything?", text, "Install", "Cancel", DialogAction::RunJob);
        g_modal_reopened = true;
        return true;
    }
    if (mode == ChoiceMode::TrashList || mode == ChoiceMode::ReplacedList)
    {
        if (pick < 0 || pick >= g.choice_count) return false;
        if (mode == ChoiceMode::TrashList && pick == g_list_count)
        {
            pending_act("/api/trash_delete?id=616c6c", nullptr, "Emptying the Trash\xE2\x80\xA6", "The Trash Is Empty",
                        "The saves in the Trash are deleted for good.", "Couldn't Empty the Trash");
            open_dialog("Empty the Trash?", "Every save in the Trash is deleted for good. This can't be undone.", "Empty", "Cancel",
                        DialogAction::RunJob);
            g_modal_reopened = true;
            return true;
        }
        if (pick >= g_list_count) return false;
        char text[520];
        if (mode == ChoiceMode::TrashList)
        {
            pending_act("/api/trash_restore?id=", g_list_ids[pick], "Putting the save back\xE2\x80\xA6", "Put Back",
                        "The save is back on the home screen with the other saves of that game.", "Couldn't Put It Back");
            tr_fill(text, sizeof text, "{save}\n\nThe save goes back where it was. A save there now with the same name is kept the way "
                                       "an install keeps one, so Bring Back a Replaced Save can swap it back.", "{save}", g_list_text[pick]);
            open_dialog("Put Back?", text, "Put Back", "Cancel", DialogAction::RunJob);
        }
        else
        {
            pending_act("/api/replaced_restore?id=", g_list_ids[pick], "Bringing the save back\xE2\x80\xA6", "Brought Back",
                        "The save is back the way it was before it was replaced.", "Couldn't Bring It Back");
            tr_fill(text, sizeof text, "{save}\n\nThis copy replaces the save there now. The save there now is kept the same way, so it can "
                                       "be swapped back again.", "{save}", g_list_text[pick]);
            open_dialog("Bring Back?", text, "Bring Back", "Cancel", DialogAction::RunJob);
        }
        g_modal_reopened = true;
        return true;
    }
    const SaveEntry *e = options_save();
    if (!e) return false;
    if (mode == ChoiceMode::BringSource)
    {
        if (pick < 0 || pick >= g_bring_count) return false;
        pending_for(*e, JobKind::BringPlan);
        copy_text(g_pending.body, sizeof g_pending.body, g_bring_ids[pick]);
        run_pending("Matching the files\xE2\x80\xA6");
        g_modal_reopened = true;
        return true;
    }
    if (mode == ChoiceMode::UsbOptions)
    {
        if (pick == 1) start_save_log();
        else open_install_menu();
        return true;
    }
    if (mode == ChoiceMode::Install)
    {
        if (pick < 0 || pick >= g_users.count) return false;
        pending_for(*e, JobKind::Transfer);
        copy_text(g_pending.uid, sizeof g_pending.uid, g_users.items[pick].id);
        confirm_transfer(*e);
        return true;
    }
    if (mode == ChoiceMode::SaveOptions)
    {
        if (pick == 0 || pick == 1)
        {
            pending_for(*e, pick == 0 ? JobKind::ExportUsb : JobKind::ShareUsb);
            run_pending("Copying the save to the USB drive\xE2\x80\xA6");
            g_modal_reopened = true;
        }
        else if (pick == 2)
        {
            pending_for(*e, JobKind::BringSources);
            run_pending("Looking for files\xE2\x80\xA6");
            g_modal_reopened = true;
        }
        else if (pick == 3)
        {
            open_account_menu();
        }
        else if (pick == 4)
        {
            open_region_menu(*e);
        }
        else if (pick < g.choice_count && same_text(g.choice_labels[pick], "Delete"))
        {
            char path[300];
            char *at = append_uint(append_text(path, path + sizeof path, "/api/delete_save?idx="), path + sizeof path,
                                   static_cast<unsigned long long>(e->list_index));
            at = append_text(at, path + sizeof path, "&expect=");
            char ex[128];
            append_text(append_text(append_text(ex, ex + sizeof ex, e->title_id), ex + sizeof ex, "/"), ex + sizeof ex, e->save_name);
            append_hex_text(at, path + sizeof path, ex);
            pending_act(path, nullptr, "Deleting\xE2\x80\xA6", "Deleted",
                        "The save is in the Trash. Options on the home screen, then Trash, puts it back.", "Couldn't Delete");
            g_act_delete = true;
            open_dialog("Delete This Save?",
                        "The save goes to the Trash for 30 days, or until 40 newer saves are there. Options on the home screen, then "
                        "Trash, puts it back.",
                        "Delete", "Cancel", DialogAction::RunJob);
            g_modal_reopened = true;
        }
        else
        {
            start_save_log();
        }
        return true;
    }
    if (pick == g.choice_count - 1) // "Enter ..."
    {
        g_id_mode = mode;
        keyboard_open(g_id_kb, mode == ChoiceMode::Account ? "Account ID (16 hex digits)" : "Title ID (like PPSA01234)", "", false,
                      mode == ChoiceMode::Account ? 18 : 9);
        return true;
    }
    pending_for(*e, JobKind::Transfer);
    if (mode == ChoiceMode::Account)
    {
        if (pick < 0 || pick >= g_users.count) return false;
        copy_text(g_pending.uid, sizeof g_pending.uid, g_users.items[pick].id);
    }
    else
    {
        copy_text(g_pending.tid, sizeof g_pending.tid, g_region_tids[pick]);
    }
    confirm_transfer(*e);
    return true;
}

// The ID keyboard finished with text: check it and ask to confirm.
void id_entered(const char *text)
{
    const SaveEntry *e = options_save();
    if (!e) return;
    char v[24] = {0};
    int n = 0;
    const char *p = text;
    if (g_id_mode == ChoiceMode::Account && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    for (; *p && n < 23; ++p)
    {
        char c = *p;
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        v[n++] = c;
    }
    bool ok;
    if (g_id_mode == ChoiceMode::Account)
    {
        ok = n == 16;
        for (int i = 0; ok && i < 16; ++i) ok = (v[i] >= '0' && v[i] <= '9') || (v[i] >= 'A' && v[i] <= 'F');
    }
    else
    {
        ok = n == 9;
        for (int i = 0; ok && i < 9; ++i) ok = i < 4 ? (v[i] >= 'A' && v[i] <= 'Z') : (v[i] >= '0' && v[i] <= '9');
    }
    if (!ok)
    {
        play(Cue::Error);
        open_dialog(g_id_mode == ChoiceMode::Account ? "Not an Account ID" : "Not a Title ID",
                    g_id_mode == ChoiceMode::Account ? "An Account ID has 16 hex digits (0-9, A-F), like 0123456789ABCDEF."
                                                     : "A Title ID has 4 letters and 5 digits, like PPSA01547.",
                    "OK", nullptr, DialogAction::Dismiss);
        return;
    }
    pending_for(*e, JobKind::Transfer);
    copy_text(g_id_mode == ChoiceMode::Account ? g_pending.aid : g_pending.tid, 20, v);
    confirm_transfer(*e);
}

void input_dialog(unsigned p)
{
    if ((p & kBtnLeft) && g.dialog_focus > 0)
    {
        --g.dialog_focus;
        play(Cue::Move);
    }
    if ((p & kBtnRight) && g.dialog_focus < g.dialog_button_count - 1)
    {
        ++g.dialog_focus;
        play(Cue::Move);
    }
    const int last = g.dialog_button_count - 1;
    const bool confirm = (p & kBtnCross) && g.dialog_focus == 0;
    const bool second = (p & kBtnCross) && g.dialog_button_count == 3 && g.dialog_focus == 1;
    const bool cancel = (p & kBtnCircle) || ((p & kBtnCross) && last > 0 && g.dialog_focus == last);
    if (!confirm && !cancel && !second)
    {
        return;
    }
    const DialogAction action = g.dialog_action;
    g.modal = Modal::None;
    if (second && action == DialogAction::Discard)
    {
        play(Cue::Yes);
        g.edits = GtaEdits{};
        draft_clear();
        leave_editor();
        return;
    }
    if (cancel || action == DialogAction::Dismiss || action == DialogAction::None)
    {
        // Cross on an "OK" button (a failure's message) is an answer, not a cancel.
        const bool ok_button = (p & kBtnCross) && same_text(g.dialog_buttons[g.dialog_focus], "OK");
        play(cancel && !ok_button ? Cue::No : Cue::Yes);
        return;
    }
    if (action == DialogAction::Discard)
    {
        // the first button keeps the changes as a draft for this save
        play(Cue::Yes);
        draft_save();
        g.edits = GtaEdits{};
        leave_editor();
    }
    else if (action == DialogAction::Restore)
    {
        play(Cue::Yes);
        start_restore(g.dialog_index);
    }
    else if (action == DialogAction::Transfer)
    {
        play(Cue::Yes);
        run_pending("Copying the save\xE2\x80\xA6");
    }
    else if (action == DialogAction::SaveLog)
    {
        play(Cue::Yes);
        start_save_log();
    }
    else if (action == DialogAction::RunJob)
    {
        play(Cue::Yes);
        run_pending(g_pending_busy);
    }
    else if (action == DialogAction::PcCheck)
    {
        play(Cue::Yes);
        start_fetch(ListFor::Computers);
    }
}

void input_main(unsigned p)
{
    const bool editor = g.page == Page::Editor;
    if (g_text_kb.open)
    {
        Cue cue = Cue::Count;
        const int r = keyboard_input(g_text_kb, p, cue);
        if (cue != Cue::Count)
        {
            play(cue);
        }
        if (r == 1 && g_text_field >= 0 && g_text_field < g.gen.field_count)
        {
            g.gen_edits.set[g_text_field] = true;
            copy_text(g.gen_edits.text[g_text_field], sizeof g.gen_edits.text[g_text_field], g_text_kb.text);
        }
        else if (r == 1 && g_text_raw >= 0 && g_text_raw < g_rb.count)
        {
            char v[136];
            append_json_string(v, v + sizeof v, g_text_kb.text);
            raw_stage(g_rb.items[g_text_raw], v);
        }
        if (r != 0 && g_text_search)
        {
            g_text_search = false;
            if (r == 1 && g_text_kb.text[0])
            {
                copy_text(g_rb.query, sizeof g_rb.query, g_text_kb.text);
                g_rb.found = true;
                g_rb.sections = false;
                g_rb.focus = -1;
                if (!submit_raw("?find", g_rb.query, 0)) { g_rb.found = false; g_rb.sections = true; g_rb.reopen = true; }
            }
            else g_rb.reopen = true;   // back to the file list
            return;
        }
        if (r != 0)
        {
            if (g_text_raw >= 0) g_rb.reopen = true;     // back to Save Data
            g_text_field = g_text_raw = -1;
        }
        return;
    }
    if (g_id_kb.open)
    {
        Cue cue = Cue::Count;
        const int r = keyboard_input(g_id_kb, p, cue);
        if (cue != Cue::Count)
        {
            play(cue);
        }
        if (r == 1)
        {
            id_entered(g_id_kb.text);
        }
        return;
    }
    if (g_note_kb.open)
    {
        Cue cue = Cue::Count;
        const int r = keyboard_input(g_note_kb, p, cue);
        if (cue != Cue::Count)
        {
            play(cue);
        }
        Game *game = (g.home_nav >= 0 && g.home_nav < g.game_count) ? &g.games[g.home_nav] : nullptr;
        if (r == 1 && game && g_note_row >= 0 && g_note_row < game->count)
        {
            note_set(g.saves.items[game->saves[g_note_row]], g_note_kb.text);
            toast(g_note_kb.text[0] ? "Note saved" : "Note removed");
        }
        return;
    }
    if (!editor && (p & kBtnOptions) && selected_save())
    {
        open_save_options();
        return;
    }
    if (!editor && (p & kBtnOptions) && g.loaded && !g.offline)
    {
        open_home_options();
        return;
    }
    if (!editor && (p & kBtnTriangle) && g.column == Column::Pane && g.home_pane >= 0 && g.home_pane < g.row_count &&
        g.rows[g.home_pane].id == RowId::Save && g.home_nav >= 0 && g.home_nav < g.game_count)
    {
        Game &game = g.games[g.home_nav];
        g_note_row = g.rows[g.home_pane].index;
        const SaveEntry &e = g.saves.items[game.saves[g_note_row]];
        char title[64];
        append_text(append_text(title, title + sizeof title, "Note for "), title + sizeof title, game.labels[g_note_row]);
        keyboard_open(g_note_kb, title, note_for(e), false, 80);
        play(Cue::OpenDialog);
        return;
    }

    if (editor && (p & kBtnTriangle))
    {
        start_save();
        return;
    }
    if (editor && (p & (kBtnL1 | kBtnR1)) && g.category_count > 1)
    {
        int &nav = g.editor_nav;
        nav = (p & kBtnL1) ? (nav + g.category_count - 1) % g.category_count : (nav + 1) % g.category_count;
        g.editor_pane = 0;
        play(Cue::ChangePane);
        return;
    }
    if (!editor && (p & kBtnSquare))
    {
        play(Cue::Enter);
        request_load();
        return;
    }

    switch (g.column)
    {
    case Column::Nav:
    {
        int &nav = nav_index();
        if (p & kBtnUp)
        {
            if (nav > 0)
            {
                --nav;
                pane_index() = 0;
                play(Cue::Move);
            }
            else
            {
                play(Cue::CannotMove);
            }
        }
        if (p & kBtnDown)
        {
            if (nav < nav_count() - 1)
            {
                ++nav;
                pane_index() = 0;
                play(Cue::Move);
            }
            else
            {
                play(Cue::CannotMove);
            }
        }
        if (p & (kBtnRight | kBtnCross))
        {
            build_rows();
            const int first = first_focusable();
            if (first >= 0)
            {
                pane_index() = first;
                g.column = Column::Pane;
                play((p & kBtnCross) ? Cue::Enter : Cue::Move);
            }
            else if (p & kBtnCross)
            {
                play(Cue::Error);
            }
        }
        if ((p & kBtnCircle) && editor)
        {
            try_leave_editor();
        }
        break;
    }
    case Column::Pane:
        if (p & kBtnUp)
        {
            move_pane(-1);
        }
        if (p & kBtnDown)
        {
            move_pane(1);
        }
        if (p & kBtnCross)
        {
            activate_row(pane_index());
        }
        if ((p & (kBtnLeft | kBtnRight)) && pane_index() >= 0 && pane_index() < g.row_count &&
            g.rows[pane_index()].kind == RowKind::Slider)
        {
            step_slider(g.rows[pane_index()], (p & kBtnRight) ? 1 : -1);
            p &= ~(kBtnLeft | kBtnRight);
        }
        if ((p & (kBtnLeft | kBtnCircle)) && nav_count() > 0)
        {
            g.column = Column::Nav;
            play((p & kBtnCircle) ? Cue::Back : Cue::Move);
        }
        break;
    case Column::Footer:
        if (p & (kBtnUp | kBtnCircle))
        {
            g.column = Column::Pane;
            play(Cue::Back);
        }
        if (p & kBtnLeft)
        {
            g.column = Column::Nav;
            play(Cue::Move);
        }
        if (p & kBtnCross)
        {
            g.press = 1.0f;
            start_save();
        }
        break;
    }
}

// ---------------------------------------------------------------------------
// Job results
// ---------------------------------------------------------------------------

// For the support log: what the save list hides (the console's own backups, and per title the saves without a label
// here), written when it differs from the last list.
void log_list_summary()
{
    static unsigned long long last = 0;
    unsigned long long sig = static_cast<unsigned long long>(g.saves.count) * 1000003ull + static_cast<unsigned>(g.game_count);
    int backups = 0, hidden = 0;
    for (int i = 0; i < g.saves.count; ++i)
    {
        const SaveEntry &e = g.saves.items[i];
        if (e.backup) ++backups;
        else if (!save_label(e.title_id, e.save_name).visible) { ++hidden; sig = sig * 31 + static_cast<unsigned>(i); }
    }
    if (sig == last) return;
    last = sig;
    char line[480];
    char *end = line + sizeof line;
    char *at = append_text(line, end, "save list: ");
    at = append_int(at, end, g.saves.count);
    at = append_text(at, end, " saves, ");
    at = append_int(at, end, g.game_count);
    at = append_text(at, end, " games shown; not shown: ");
    at = append_int(at, end, backups);
    at = append_text(at, end, " system backups, ");
    at = append_int(at, end, hidden);
    append_text(at, end, " others");
    app_log(line);
    // per title, the saves it hides by name
    for (int i = 0; i < g.saves.count; ++i)
    {
        const SaveEntry &e = g.saves.items[i];
        if (e.backup || save_label(e.title_id, e.save_name).visible) continue;
        bool first = true;
        for (int k = 0; k < i && first; ++k)
        {
            const SaveEntry &o = g.saves.items[k];
            first = !(same_text(o.title_id, e.title_id) && !o.backup && !save_label(o.title_id, o.save_name).visible);
        }
        if (!first) continue;
        bool shown = false;
        for (int k = 0; k < g.game_count && !shown; ++k) shown = same_text(g.games[k].title_id, e.title_id);
        at = append_text(line, end, e.title_id);
        at = append_text(at, end, shown ? " hides: " : " (no save of it shown) hides: ");
        int n = 0;
        for (int k = i; k < g.saves.count; ++k)
        {
            const SaveEntry &o = g.saves.items[k];
            if (!same_text(o.title_id, e.title_id) || o.backup || save_label(o.title_id, o.save_name).visible) continue;
            if (n < 8)
            {
                if (n) at = append_text(at, end, ", ");
                at = append_text(at, end, o.save_name);
            }
            ++n;
        }
        if (n > 8)
        {
            at = append_text(at, end, " and ");
            at = append_int(at, end, n - 8);
            append_text(at, end, " more");
        }
        app_log(line);
    }
}

void handle_result(JobResult &r)
{
    const JobKind kind = g.running;
    g.running = JobKind::None;
    if (g.modal == Modal::Busy)
    {
        g.modal = Modal::None;
    }
    switch (kind)
    {
    case JobKind::SaveLog:
        if (!r.ok)
        {
            play(Cue::Error);
            open_dialog("Couldn't Save a Log", r.message, "OK", nullptr, DialogAction::Dismiss);
            return;
        }
        play(Cue::Yes);
        open_dialog("Log Saved", r.message, "OK", nullptr, DialogAction::Dismiss);
        return;
    case JobKind::ExportUsb:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Export", r.message);
            return;
        }
        {
            char text[320];
            tr_fill(text, sizeof text, "The save is on the USB drive in {path}", "{path}", r.message[0] ? r.message : "PS5/FLAN-SAVES");
            play(Cue::Yes);
            open_dialog("Exported to USB", text, "OK", nullptr, DialogAction::Dismiss);
        }
        return;
    case JobKind::ExportAll:
    case JobKind::InstallAll:
    case JobKind::PcImport:
        if (r.saves.online && r.saves.count > 0)
        {
            g.saves = r.saves;
            g.game_count = build_games(g.saves, g.games, kMaxGames);
            if (r.users.count) g_users = r.users;
            g_opt_save = -1;
        }
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog(r.kind == JobKind::ExportAll ? "Couldn't Back Up" : "Couldn't Install", r.message);
            return;
        }
        play(Cue::Yes);
        open_dialog(r.kind == JobKind::ExportAll ? "Backed Up" : "Installed", r.message, "OK", nullptr, DialogAction::Dismiss);
        return;
    case JobKind::ShareUsb:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Share", r.message);
            return;
        }
        {
            char text[480];
            tr_fill(text, sizeof text, "The save is one file on the USB drive: {path}. To install it on another PS5, copy the file into "
                                       "PS5/FLAN-SAVES on a USB drive and refresh the list there.", "{path}",
                    r.message[0] ? r.message : "PS5/FLAN-SAVES/Shared");
            play(Cue::Yes);
            open_dialog("Shared as One File", text, "OK", nullptr, DialogAction::Dismiss);
        }
        return;
    case JobKind::BringSources:
    {
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Bring In", r.message);
            return;
        }
        // lines "id<TAB>label"
        g_bring_count = 0;
        g.choice_count = 0;
        for (const char *at = r.raw; *at && g_bring_count < 15;)
        {
            const char *tab = at, *nl;
            while (*tab && *tab != '\t' && *tab != '\n') ++tab;
            nl = tab;
            while (*nl && *nl != '\n') ++nl;
            if (*tab == '\t' && tab - at < 2200)
            {
                char *id = g_bring_ids[g_bring_count];
                int k = 0;
                for (const char *c = at; c < tab; ++c) id[k++] = *c;
                id[k] = 0;
                char *label = g.choice_labels[g.choice_count];
                k = 0;
                for (const char *c = tab + 1; c < nl && k < 47; ++c) label[k++] = *c;
                label[k] = 0;
                ++g_bring_count;
                ++g.choice_count;
            }
            at = *nl ? nl + 1 : nl;
        }
        if (!g_bring_count)
        {
            play(Cue::Error);
            open_dialog("Nothing to Bring In",
                        "Put the files in PS5/FLAN-SAVES/Bring In on a USB drive (a folder of a PC save's files, or the files "
                        "themselves) and try again, or use Bring In Files in the web UI. A PS4 save on this console or a USB drive "
                        "can be brought in too.",
                        "OK", nullptr, DialogAction::Dismiss);
            return;
        }
        options_menu(ChoiceMode::BringSource);
        return;
    }
    case JobKind::BringPlan:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Bring In", r.message);
            return;
        }
        g_pending.kind = JobKind::BringIn;
        g_pending_busy = "Bringing the files in\xE2\x80\xA6";
        play(Cue::OpenDialog);
        open_dialog("Bring In Files?", r.raw, "Bring In", "Cancel", DialogAction::RunJob);
        return;
    case JobKind::BringIn:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Bring In", r.message);
            return;
        }
        play(Cue::Yes);
        open_dialog("Brought In", r.raw, "OK", nullptr, DialogAction::Dismiss);
        return;
    case JobKind::Fetch:
    {
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Load the List", r.message);
            return;
        }
        if (g_list_for == ListFor::Computers)
        {
            pc_computers_result(r);
            return;
        }
        const bool trash = g_list_for == ListFor::Trash;
        g_list_count = 0;
        g.choice_count = 0;
        const char *limit = r.raw + r.raw_len;
        const char *at = find_array(r.raw, limit, "\"items\"");
        while (at && at < limit && g_list_count < (trash ? 15 : 16))
        {
            while (at < limit && (*at == ' ' || *at == ',' || *at == '\n')) ++at;
            if (at >= limit || *at != '{') break;
            // the object's own closing brace: a '}' inside a name (in quotes) doesn't end it
            const char *close = nullptr;
            bool in_str = false;
            for (const char *c = at + 1; c < limit && !close; ++c)
            {
                if (in_str) { if (*c == '\\') ++c; else if (*c == '"') in_str = false; }
                else if (*c == '"') in_str = true;
                else if (*c == '}') close = c;
            }
            if (!close) break;
            char id[700], title[120], save[160], uid[40];
            unsigned long long when = 0;
            if (read_string(at, close + 1, "\"id\":", id, sizeof id) && read_string(at, close + 1, "\"save\":", save, sizeof save))
            {
                if (!read_string(at, close + 1, "\"title_name\":", title, sizeof title)) title[0] = 0;
                if (!read_string(at, close + 1, "\"uid\":", uid, sizeof uid)) uid[0] = 0;
                read_uint(at, close + 1, "\"time\":", &when);
                char date[48], datey[48];
                fmt_date(date, sizeof date, static_cast<long long>(when), false);
                fmt_date(datey, sizeof datey, static_cast<long long>(when), true);
                copy_text(g_list_ids[g_list_count], sizeof g_list_ids[0], id);
                // "Game · save · date", shortened at a whole character to fit the menu
                char line[200];
                char *w = line;
                if (title[0]) w = append_text(append_text(w, line + sizeof line, title), line + sizeof line, "  \xC2\xB7  ");
                w = append_text(append_text(append_text(w, line + sizeof line, save), line + sizeof line, "  \xC2\xB7  "), line + sizeof line, date);
                int keep = text_length(line);
                if (keep > 47)
                {
                    keep = 47;
                    while (keep > 0 && (static_cast<unsigned char>(line[keep]) & 0xC0) == 0x80) --keep;
                }
                char *label = g.choice_labels[g.choice_count];
                for (int k = 0; k < keep; ++k) label[k] = line[k];
                label[keep] = 0;
                char *t = g_list_text[g_list_count];
                char *te = t + sizeof g_list_text[0];
                // "save · game · user · date": the same in every language
                char *q = append_text(t, te, save);
                if (title[0]) q = append_text(append_text(q, te, "  \xC2\xB7  "), te, title);
                for (int u = 0; u < g_users.count; ++u)
                    if (same_text(g_users.items[u].id, uid) && g_users.items[u].name[0])
                        q = append_text(append_text(q, te, "  \xC2\xB7  "), te, g_users.items[u].name);
                q = append_text(append_text(q, te, "  \xC2\xB7  "), te, datey);
                ++g_list_count;
                ++g.choice_count;
            }
            at = close + 1;
        }
        if (!g_list_count)
        {
            play(Cue::Error);
            if (trash)
                open_dialog("The Trash Is Empty", "A save deleted from this console stays in the Trash for 30 days, so it can be put back.",
                            "OK", nullptr, DialogAction::Dismiss);
            else
                open_dialog("No Replaced Saves",
                            "When an install, a copy or Bring In Files replaces a save, the old one is kept here so it can be swapped back.",
                            "OK", nullptr, DialogAction::Dismiss);
            return;
        }
        if (trash) copy_text(g.choice_labels[g.choice_count++], 48, "Empty the Trash");
        g_opt_save = -1;
        options_menu(trash ? ChoiceMode::TrashList : ChoiceMode::ReplacedList);
        return;
    }
    case JobKind::PcBackup:
        if (r.ok)
        {
            play(Cue::Yes);
            open_dialog("Backed Up", r.message, "OK", nullptr, DialogAction::Dismiss);
        }
        else if (same_text(r.message, "The backup was stopped."))
        {
            play(Cue::No);
            open_dialog("Backup Stopped", "The backup was stopped. The file on the computer isn't complete: delete it.", "OK",
                        nullptr, DialogAction::Dismiss);
        }
        else
        {
            play(Cue::Error);
            fail_dialog("Couldn't Back Up", r.message);
        }
        return;
    case JobKind::Act:
        if (r.saves.online && r.saves.count >= 0 && (r.saves.count > 0 || g_act_delete))
        {
            g.saves = r.saves;
            g.game_count = build_games(g.saves, g.games, kMaxGames);
            if (r.users.count) g_users = r.users;
            g_opt_save = -1;
            if (g_act_delete)
            {
                g.column = Column::Nav;
                g.home_pane = 0;
            }
            if (g.home_nav >= g.game_count) g.home_nav = g.game_count > 0 ? g.game_count - 1 : 0;
            if (g.game_count == 0) g.column = Column::Nav;
            build_rows();
        }
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog(g_act_fail, r.message);
            return;
        }
        play(Cue::Yes);
        open_dialog(g_act_done, r.message[0] ? r.message : g_act_text, "OK", nullptr, DialogAction::Dismiss);
        return;
    case JobKind::Transfer:
        if (r.saves.online && r.saves.count > 0)
        {
            g.saves = r.saves;
            g.game_count = build_games(g.saves, g.games, kMaxGames);
            if (r.users.count) g_users = r.users;
            g_opt_save = -1;
        }
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Couldn't Copy", r.message);
            return;
        }
        play(Cue::Yes);
        open_dialog("Save Copied", r.message[0] ? r.message : "The copy is on the home screen with the other saves of that game.",
                    "OK", nullptr, DialogAction::Dismiss);
        return;
    case JobKind::LoadSaves:
        g.loading = false;
        g.loaded = true;
        g.offline = !r.ok;
        if (r.ok)
        {
            g.saves = r.saves;
            g_users = r.users;
            g_opt_save = -1;
            g.game_count = build_games(g.saves, g.games, kMaxGames);
            log_list_summary();
            bool changed = false;
            for (int i = 0; i < g.saves.count; ++i)
            {
                const SaveEntry &e = g.saves.items[i];
                const int h = e.mtime > 0 ? hours_slot(e) : -1;
                if (h >= 0 && g.hours[h].mtime == 0)
                {
                    g.hours[h].mtime = e.mtime;
                    changed = true;
                }
            }
            if (changed)
            {
                hours_save();
            }
            if (g.home_nav >= g.game_count)
            {
                g.home_nav = 0;
            }
            if (g.game_count == 0)
            {
                g.column = Column::Nav;
            }
        }
        else
        {
            g.game_count = 0;
            g.column = Column::Pane;
            g.home_pane = 0;
            g.retry_timer = 4.0f;
        }
        return;
    case JobKind::RawNode:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Can't Read the Save Data", r.message);
            return;
        }
        raw_parse(r.raw, r.raw_len);
        open_raw_picker();
        return;
    case JobKind::OpenSave:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog("Can't Open This Save", r.message);
            return;
        }
        g.gta = r.gta;
        g.gen = r.generic;
        g.snapshots = r.snapshots;
        if (r.gta.play_known && open_game() && g.open_save >= 0)
        {
            const SaveEntry &e = g.saves.items[open_game()->saves[g.open_save]];
            hours_store(e, e.mtime, r.gta.play_ms);
        }
        open_editor(true);
        looks_keep();
        draft_restore();
        return;
    case JobKind::SaveChanges:
    case JobKind::Restore:
        if (!r.ok)
        {
            play(Cue::Error);
            fail_dialog(kind == JobKind::Restore ? "Couldn't Restore" : "Couldn't Save", r.message);
            return;
        }
        if (r.generic.ok)
        {
            g.gen = r.generic;
            g.gen_edits = GenericEdits{};
            g.edits.raw_count = 0;        // the Save Data edits were part of it
        }
        if (r.gta.ok)
        {
            g.gta = r.gta;
            g.edits = GtaEdits{};
            looks_keep();
            draft_clear();
            if (r.gta.play_known && open_game() && g.open_save >= 0)
            {
                // The save time changes when the save is re-sealed; mark the
                // entry to adopt the new time on the next list refresh.
                hours_store(g.saves.items[open_game()->saves[g.open_save]], 0, r.gta.play_ms);
            }
        }
        else
        {
            gta_commit(g.gta, g.edits);
        }
        if (r.snapshots.ok)
        {
            g.snapshots = r.snapshots;
        }
        if (g.column == Column::Footer)
        {
            g.column = Column::Pane;
        }
        g.refresh_after = true;
        play(Cue::Notify);
        toast(kind == JobKind::Restore ? "Backup restored" : (r.message[0] ? r.message : "Saved"));
        return;
    default:
        return;
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

float pane_bottom() { return g.page == Page::Editor ? kPaneBottomEditor : kPaneBottomHome; }

// Body Shape shows the figure to the right of its rows, so its rows stop short
constexpr float kBodyPaneRight = 1400.0f;
bool body_pane()
{
    return g.page == Page::Editor && g.category_count > 0 && g.editor_nav >= 0 && g.editor_nav < g.category_count &&
           g.categories[g.editor_nav] == Category::BodyShape && g.gta.looks_ok && g.gta.slider_count > 0;
}
float pane_right() { return body_pane() ? kBodyPaneRight : theme::kPaneRight; }

constexpr float kHeaderHeight = 66.0f;

float row_height(int i)
{
    if (g.rows[i].kind == RowKind::Header)
    {
        return kHeaderHeight;
    }
    return theme::kRowPitch + theme::kRowDescExtra * g.expand[i];
}

// Top of row i in content coordinates (before scrolling).
float row_top(int i)
{
    float y = theme::kPaneTop;
    for (int k = 0; k < i && k < g.row_count; ++k)
    {
        y += row_height(k);
    }
    return y;
}

float row_center_y(int index)
{
    return row_top(index) - g.scroll + theme::kRowPitch * 0.5f;
}

float content_height()
{
    return row_top(g.row_count) - theme::kPaneTop;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void draw_title(Surface &s, const char *title, const char *caption)
{
    const float w = draw_text(s, theme::kTitleWeight, theme::kTitleSize, X(theme::kTitleX),
                              theme::kTitleBaseline, title, A(theme::kText));
    if (caption && caption[0])
    {
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, X(theme::kTitleX) + w + 26.0f,
                  theme::kTitleBaseline - 1.0f, caption, A(theme::kDim));
    }
}

constexpr float kNavBottom = 1000.0f;

void nav_follow()
{
    const float view = kNavBottom - theme::kNavTop;
    const float y = nav_index() * theme::kNavPitch;
    const float max_scroll = nav_count() * theme::kNavPitch - view;
    if (max_scroll <= 0.0f)
    {
        g.nav_scroll_target = 0.0f;
        return;
    }
    if (y - g.nav_scroll_target < theme::kNavPitch * 0.5f)
    {
        g.nav_scroll_target = y - theme::kNavPitch * 0.5f;
    }
    else if (y + theme::kNavPitch * 1.5f - g.nav_scroll_target > view)
    {
        g.nav_scroll_target = y + theme::kNavPitch * 1.5f - view;
    }
    g.nav_scroll_target = g.nav_scroll_target < 0.0f ? 0.0f : (g.nav_scroll_target > max_scroll ? max_scroll : g.nav_scroll_target);
}

void draw_nav(Surface &s)
{
    const int count = nav_count();
    const int sel = nav_index();
    set_clip(0, static_cast<int>(theme::kNavTop - 8.0f), static_cast<int>(theme::kNavFocusRight + 8.0f), static_cast<int>(kNavBottom));
    for (int i = 0; i < count; ++i)
    {
        const float top = theme::kNavTop + i * theme::kNavPitch - g.nav_scroll;
        if (top > kNavBottom || top + theme::kNavPitch < theme::kNavTop - 8.0f)
        {
            continue;
        }
        const bool active_column = g.column == Column::Nav;
        Color c = theme::kText;
        if (!active_column && i != sel)
        {
            c = theme::kDim;
        }
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, X(theme::kNavLabelX), top + theme::kNavBaseline,
                  nav_label(i), A(c), theme::kNavFocusRight - theme::kNavLabelX - 24.0f);
    }
    reset_clip(s);
}

void draw_pane_message(Surface &s, const char *title, const char *text, bool spinner_on)
{
    title = tr(title);
    text = text ? tr(text) : text;
    const float cx = (theme::kPaneLabelX + theme::kPaneRight) * 0.5f;
    float y = 470.0f;
    if (spinner_on)
    {
        spinner(s, X(cx), y - 40.0f, 26.0f, g.time);
        y += 30.0f;
    }
    draw_text_center(s, theme::kLabelWeight, 32.0f, X(cx), y, title, A(theme::kText));
    if (text && text[0])
    {
        const float w = 760.0f;
        draw_text_wrapped(s, theme::kDescWeight, theme::kDescSize, X(cx - w * 0.5f), y + 48.0f, w, 34.0f, text,
                          A(theme::kDesc), 3);
    }
}

void draw_rows(Surface &s)
{
    const float top_clip = theme::kPaneTop - 4.0f;
    const float bottom_clip = pane_bottom();
    set_clip(0, static_cast<int>(top_clip), s.width, static_cast<int>(bottom_clip));
    const bool pane_active = g.column == Column::Pane && g.modal != Modal::Busy;
    const int sel = pane_index();

    for (int i = 0; i < g.row_count; ++i)
    {
        const Row &r = g.rows[i];
        const float top = row_top(i) - g.scroll;
        const float h = row_height(i);
        if (top > bottom_clip || top + h < top_clip)
        {
            continue;
        }
        const bool focused = pane_active && i == sel;
        const bool prev_focused = pane_active && i == sel + 1;
        if (r.kind == RowKind::Header)
        {
            draw_text(s, Weight::Roman, 22.0f, X(theme::kPaneLabelX), top + kHeaderHeight - 16.0f, r.label,
                      A(theme::kDim));
            continue;
        }
        const bool after_header = i > 0 && g.rows[i - 1].kind == RowKind::Header;
        if (i > 0 && !focused && !prev_focused && !after_header)
        {
            divider(s, X(theme::kPaneLabelX), X(pane_right()), top - 1.0f);
        }
        const Color label_color = r.enabled || r.kind == RowKind::Open ? theme::kText : theme::kDisabled;
        const float value_right = X(pane_right()) - 4.0f;
        float label_room = pane_right() - theme::kPaneLabelX - 40.0f;
        if (r.kind == RowKind::Toggle)
        {
            label_room -= theme::kToggleW + 20.0f;
        }
        if (r.kind == RowKind::Slider)
        {
            label_room -= kSliderTrackW + 40.0f;
        }
        if (r.value[0])
        {
            label_room -= text_width(theme::kValueWeight, theme::kValueSize, r.value) + 40.0f;
        }
        const float label_w = draw_text(s, theme::kLabelWeight, theme::kLabelSize, X(theme::kPaneLabelX),
                                        top + theme::kRowBaseline, r.label, A(label_color), label_room);
        if (r.sublabel[0] && label_room - label_w > 60.0f)
        {
            draw_text(s, theme::kLabelWeight, theme::kLabelSize, X(theme::kPaneLabelX) + label_w + 18.0f,
                      top + theme::kRowBaseline, r.sublabel, A(theme::kDim), label_room - label_w - 18.0f);
        }

        if (g.expand[i] > 0.02f && r.desc[0])
        {
            const Color dc = A(with_alpha(theme::kDesc, clamp01(g.expand[i] * 1.6f - 0.4f)));
            const float dw = draw_text_fit(s, theme::kDescWeight, theme::kDescSize, theme::kDescSize * 0.82f,
                                           X(theme::kPaneLabelX), top + theme::kRowDescBaseline,
                                           pane_right() - theme::kPaneLabelX - 30.0f, r.desc, dc);
            if (r.code[0])
            {
                dpad_sequence(s, X(theme::kPaneLabelX) + dw + 14.0f, top + theme::kRowDescBaseline - 8.0f, r.code, 17.0f, dc);
            }
        }

        const float control_y = top + theme::kRowPitch * 0.5f;
        if (r.kind == RowKind::Toggle)
        {
            toggle(s, X(pane_right()) - 2.0f, control_y, g.knob[i] < 0 ? (r.on ? 1.0f : 0.0f) : g.knob[i], r.enabled);
        }
        else if (r.kind == RowKind::Slider)
        {
            slider_track(s, r, X(pane_right()) - 2.0f, top + theme::kRowBaseline - 9.0f, focused);
        }
        else if (r.value[0])
        {
            Color vc = r.edited ? theme::kText : theme::kValue;
            if (!r.enabled && r.kind != RowKind::Open)
            {
                vc = theme::kDisabled;
            }
            const float vw = draw_text_right(s, theme::kValueWeight, theme::kValueSize, value_right,
                                             top + theme::kRowBaseline - 2.0f, r.value, A(vc));
            if (r.edited)
            {
                // Small dot marks a value you changed but haven't saved yet.
                fill_circle(s, value_right - vw - 16.0f, top + theme::kRowBaseline - 9.0f, 4.0f,
                            A(rgb(120, 180, 255)));
            }
        }
        if (r.kind == RowKind::Toggle && r.edited)
        {
            fill_circle(s, X(pane_right()) - theme::kToggleW - 18.0f, control_y, 4.0f, A(rgb(120, 180, 255)));
        }
    }
    reset_clip(s);

    const float visible = bottom_clip - theme::kPaneTop;
    scrollbar(s, X(pane_right() + (theme::kScrollbarX - theme::kPaneRight)), theme::kPaneTop + 2.0f, visible - 4.0f, g.scroll, visible,
              content_height());
}

// The Body Shape figure: the character whose rows are focused, built from the amounts shown, the focused slider's part lit
void draw_body_figure(Surface &s)
{
    const GtaState &st = g.gta;
    const GtaEdits &e = g.edits;
    const int sel = pane_index();
    int who = 0, highlight = -1;
    for (int i = 0; i < g.row_count && i <= (sel < 0 ? 0 : sel); ++i)
    {
        const Row &r = g.rows[i];
        if (r.kind == RowKind::Header) who = same_text(r.label, "Jason") ? 1 : 0;
    }
    if (sel >= 0 && sel < g.row_count && g.rows[sel].id == RowId::Shape && g.column == Column::Pane)
    {
        who = g.rows[sel].index / kSliders;
        highlight = body_control(st.sliders[g.rows[sel].index % kSliders].name);
    }
    BodyLook look;
    look.female = who == 0;
    if (!look.female)
    {
        look.skin = rgb(200, 150, 118);
        look.hair = rgb(62, 46, 34);
    }
    const bool reset = e.shape_reset[who] && !e.look_set[who];
    for (int k = 0; k < st.slider_count; ++k)
    {
        const int c = body_control(st.sliders[k].name);
        const int at = reset ? -1 : slider_shown(st, e, who, k);
        if (c >= 0 && at >= 0) look.amount[c] = st.sliders[k].amount[at] / 10.0f;
    }
    look.highlight = highlight;
    // a little turned; round to the back for the parts seen from behind
    look.yaw = highlight >= 0 && body_control_at_back(highlight) ? 3.14159265f - 0.35f : 0.35f;
    const float top = theme::kPaneTop, bottom = kPaneBottomEditor;
    const float h = bottom - top, w = h * 0.58f;
    const float cx = (kBodyPaneRight + 60.0f + 1890.0f) * 0.5f;
    body_draw(s, static_cast<int>(X(cx - w * 0.5f)), static_cast<int>(top), static_cast<int>(w), static_cast<int>(h), look, g_alpha);
}

void draw_focus(Surface &s)
{
    if (g.modal == Modal::Busy)
    {
        return;
    }
    if (g.focus_valid)
    {
        if (g.column == Column::Pane)
        {
            set_clip(0, static_cast<int>(theme::kPaneTop - 6.0f), s.width, static_cast<int>(pane_bottom() + 4.0f));
        }
        focus_frame(s, X(g.focus_x), g.focus_y, g.focus_w, g.focus_h, g.press, g_alpha);
        reset_clip(s);
    }
}

void draw_footer(Surface &s)
{
    const int changes = change_count();
    divider(s, X(theme::kPaneLabelX), X(theme::kPaneRight), kFooterY - 22.0f);
    char text[64];
    if (changes == 0)
    {
        copy_text(text, sizeof text, "No changes yet");
    }
    else
    {
        char *at = append_uint(text, text + sizeof text, static_cast<unsigned long long>(changes));
        append_text(at, text + sizeof text, changes == 1 ? " change ready to save" : " changes ready to save");
    }
    const float baseline = kFooterY + 37.0f;
    if (changes > 0)
    {
        fill_circle(s, X(theme::kPaneLabelX) + 5.0f, baseline - 9.0f, 4.0f, A(rgb(120, 180, 255)));
    }
    draw_text(s, theme::kValueWeight, theme::kValueSize, X(theme::kPaneLabelX) + (changes > 0 ? 22.0f : 0.0f),
              baseline, text, A(changes > 0 ? theme::kText : theme::kDim));
    const float bw = 230.0f, bh = 58.0f;
    const float bx = theme::kPaneRight - bw;
    button(s, X(bx), kFooterY, bw, bh, "Save", g.column == Column::Footer, changes > 0);
    const Hint hints[] = {{PadGlyph::Triangle, "Save"}, {PadGlyph::Circle, "Back"}};
    hint_bar_tr(s, X(bx) - 36.0f, baseline, hints, 2);
}

// the open-source credits at the foot of the home screen (Save Garage's line as its licence asks: whole)
void draw_home_credits(Surface &s)
{
    const Color c = with_alpha(theme::kDim, 0.85f);
    draw_text(s, Weight::Light, 19.0f, X(theme::kNavLabelX), 1024.0f,
              "Based on Save Garage by NotHGM (https://github.com/NotHGM/save-garage), modified  \xC2\xB7  GPL-3.0", c);
    draw_text(s, Weight::Light, 19.0f, X(theme::kNavLabelX), 1052.0f,
              "Includes open-source software: garlic-savemgr by earthonion  \xC2\xB7  Support Save Garage: savegarage.dev/support", c);
}

void draw_home_hints(Surface &s)
{
    if (!g.loaded || g.offline)
    {
        return;
    }
    const Hint hints[] = {{PadGlyph::Options, "Options"}, {PadGlyph::Triangle, "Note"}, {PadGlyph::Cross, "Open"}, {PadGlyph::Square, "Refresh"}};
    const bool on_save = g.column == Column::Pane && g.home_pane >= 0 && g.home_pane < g.row_count &&
                         g.rows[g.home_pane].id == RowId::Save;
    const Hint off_save[] = {{PadGlyph::Options, "Options"}, {PadGlyph::Cross, "Open"}, {PadGlyph::Square, "Refresh"}};
    hint_bar_tr(s, X(theme::kPaneRight), 1048.0f, on_save ? hints : off_save, on_save ? 4 : 3);
    keyboard_draw(s, g_note_kb);
    keyboard_draw(s, g_id_kb);
    keyboard_draw(s, g_text_kb);
}

// --- Modals ---

void draw_panel(Surface &s, float x, float y, float w, float h, float alpha)
{
    fill_round_rect(s, x, y, w, h, 10.0f, with_alpha(theme::kPanel, alpha));
    stroke_round_rect(s, x, y, w, h, 10.0f, 1.5f, rgba(255, 255, 255, static_cast<int>(26 * alpha)));
}

void draw_number_modal(Surface &s)
{
    const float a = ease_out_cubic(g.modal_t);
    dim(s, 0.5f * a);
    const float w = 600.0f, h = 330.0f;
    const float x = theme::kPaneRight - w + 10.0f;
    float y = g.number_anchor_y - h * 0.5f;
    y = y < 150.0f ? 150.0f : (y + h > 1040.0f ? 1040.0f - h : y);
    const float yo = (1.0f - a) * 14.0f;
    draw_panel(s, x, y + yo, w, h, a);
    draw_text_fit(s, theme::kLabelWeight, 27.0f, 21.0f, x + 36.0f, y + yo + 58.0f, w - 72.0f, g.number_label,
                  with_alpha(theme::kValue, a));

    // Digits, most significant first, grouped with thin commas.
    const float size = 62.0f;
    const float slot = text_width(Weight::Light, size, "0") + 6.0f;
    const float comma = text_width(Weight::Light, size, ",") + 2.0f;
    float total = 0.0f;
    for (int d = g.number_digits - 1; d >= 0; --d)
    {
        total += slot;
        if (d > 0 && d % 3 == 0)
        {
            total += comma;
        }
    }
    const float dollar = g.number_money ? text_width(Weight::Light, size, "$") + 8.0f : 0.0f;
    float pen = x + (w - total - dollar) * 0.5f;
    const float base = y + yo + 172.0f;
    if (g.number_money)
    {
        draw_text(s, Weight::Light, size, pen, base, "$", with_alpha(theme::kValue, a));
        pen += dollar;
    }
    unsigned long long power = 1;
    for (int d = 0; d < g.number_digits - 1; ++d)
    {
        power *= 10;
    }
    bool leading = true;
    for (int d = g.number_digits - 1; d >= 0; --d)
    {
        const int digit = static_cast<int>((g.number_value / power) % 10);
        power /= 10;
        if (digit != 0 || d == 0 || d <= g.number_digit)
        {
            leading = false;
        }
        char text[2] = {static_cast<char>('0' + digit), '\0'};
        const bool cursor = d == g.number_digit;
        if (cursor)
        {
            focus_frame(s, pen - 2.0f, base - 62.0f, slot, 82.0f, 0.0f, a);
        }
        const Color dc = leading ? theme::kDisabled : theme::kText;
        draw_text_center(s, Weight::Light, size, pen + slot * 0.5f - 2.0f, base, text, with_alpha(dc, a));
        pen += slot;
        if (d > 0 && d % 3 == 0)
        {
            draw_text(s, Weight::Light, size, pen - 2.0f, base, ",", with_alpha(leading ? theme::kDisabled : theme::kValue, a));
            pen += comma;
        }
    }

    if (g.number_unit[0])
    {
        draw_text(s, Weight::Light, 30.0f, pen + 12.0f, base, g.number_unit, with_alpha(theme::kValue, a));
    }
    char range[64];
    char *at = append_text(range, range + sizeof range, "Maximum ");
    if (g.number_money)
    {
        format_money(at, static_cast<int>(range + sizeof range - at), g.number_max);
    }
    else
    {
        fmt_number(at, static_cast<int>(range + sizeof range - at), g.number_max);
    }
    draw_text_center(s, theme::kDescWeight, theme::kDescSize, x + w * 0.5f, base + 50.0f, range, with_alpha(theme::kDesc, a));
    const Hint hints[] = {{PadGlyph::Triangle, "Max"}, {PadGlyph::Square, g.number_min == 0 ? "Zero" : "Min"},
                          {PadGlyph::Cross, "OK"}, {PadGlyph::Circle, "Cancel"}};
    hint_bar_tr(s, x + w - 32.0f, y + yo + h - 30.0f, hints, 4);
}

// the computers to back up to (or install from): a dialog of its own in the middle, like the steps before it
void draw_computer_list(Surface &s)
{
    const float a = ease_out_cubic(g.modal_t);
    dim(s, 0.62f * a);
    const float w = 900.0f, pitch = 72.0f;
    const float x = (1920.0f - w) * 0.5f;
    const float h = 220.0f + pitch * g.choice_count;
    const float y = (1080.0f - h) * 0.5f + (1.0f - a) * 16.0f;
    draw_panel(s, x, y, w, h, a);
    draw_text(s, theme::kTitleWeight, 36.0f, x + 60.0f, y + 78.0f,
              tr(g_pc_import ? "Install from Which Computer?" : "Back Up to Which Computer?"), with_alpha(theme::kText, a));
    draw_text(s, theme::kDescWeight, 26.0f, x + 60.0f, y + 128.0f, tr("Keep the Flan Saves page open on the computer."),
              with_alpha(theme::kDesc, a));
    for (int i = 0; i < g.choice_count; ++i)
    {
        const float top = y + 164.0f + i * pitch;
        if (i == g.choice_focus) focus_frame(s, x + 40.0f, top, w - 80.0f, pitch, 0.0f, a);
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, x + 70.0f, top + pitch * 0.5f + 10.0f, tr(g.choice_labels[i]),
                  with_alpha(theme::kText, a));
    }
}

void draw_choice_modal(Surface &s)
{
    if (g_choice_mode == ChoiceMode::Computers)
    {
        draw_computer_list(s);
        return;
    }
    const float a = ease_out_cubic(g.modal_t);
    dim(s, 0.5f * a);
    const float pitch = 72.0f;
    float widest = 0.0f;
    for (int i = 0; i < g.choice_count; ++i)
    {
        const float tw = text_width(theme::kLabelWeight, theme::kLabelSize, tr(g.choice_labels[i]));
        widest = tw > widest ? tw : widest;
    }
    const float w = widest + 120.0f;
    const float h = pitch * g.choice_count + 16.0f;
    const float x = theme::kPaneRight - w;
    float y = g.choice_anchor_y - 8.0f - pitch * g.choice_current - pitch * 0.5f;
    y = y < 120.0f ? 120.0f : (y + h > 1050.0f ? 1050.0f - h : y);
    draw_panel(s, x, y, w, h, a);
    for (int i = 0; i < g.choice_count; ++i)
    {
        const float top = y + 8.0f + i * pitch;
        if (i == g.choice_focus)
        {
            focus_frame(s, x + 4.0f, top, w - 8.0f, pitch, 0.0f, a);
        }
        if (i == g.choice_current)
        {
            check_mark(s, x + 28.0f, top + pitch * 0.5f, 18.0f, with_alpha(theme::kText, a));
        }
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, x + 70.0f, top + pitch * 0.5f + 10.0f,
                  tr(g.choice_labels[i]), with_alpha(theme::kText, a));
    }
}

void draw_dialog(Surface &s)
{
    const float a = ease_out_cubic(g.modal_t);
    dim(s, 0.62f * a);
    const float w = 900.0f;
    const float x = (1920.0f - w) * 0.5f;
    const float text_w = w - 120.0f;
    const int lines = count_wrapped_lines(theme::kDescWeight, 26.0f, text_w, g.dialog_text, 16);
    const float h = 250.0f + lines * 38.0f;
    const float y = (1080.0f - h) * 0.5f + (1.0f - a) * 16.0f;
    draw_panel(s, x, y, w, h, a);
    draw_text_fit(s, theme::kTitleWeight, 36.0f, 28.0f, x + 60.0f, y + 78.0f, text_w, g.dialog_title,
                  with_alpha(theme::kText, a));
    draw_text_wrapped(s, theme::kDescWeight, 26.0f, x + 60.0f, y + 132.0f, text_w, 38.0f, g.dialog_text,
                      with_alpha(theme::kDesc, a), 16);
    const float bw = g.dialog_button_count == 3 ? 236.0f : 300.0f, bh = 62.0f, gap = 24.0f;
    const float total = g.dialog_button_count * bw + (g.dialog_button_count - 1) * gap;
    float bx = x + w - 60.0f - total;
    const float by = y + h - bh - 44.0f;
    for (int i = 0; i < g.dialog_button_count; ++i)
    {
        button(s, bx, by, bw, bh, g.dialog_buttons[i], i == g.dialog_focus, true);
        bx += bw + gap;
    }
}

void draw_busy(Surface &s)
{
    dim(s, 0.55f);
    char text[96];
    copy_text(text, sizeof text, tr(g.busy_text));
    if (g.platform.progress)
    {
        char live[96] = {0};
        g.platform.progress(live, sizeof live);
        if (live[0])
        {
            copy_text(text, sizeof text, tr(live));
        }
    }
    spinner(s, 960.0f, 500.0f, 30.0f, g.time);
    draw_text_fit(s, theme::kLabelWeight, 30.0f, 22.0f, 960.0f, 585.0f, 1700.0f, text, theme::kText, 1);
    if (g.running == JobKind::PcBackup || (g.running == JobKind::PcImport && pc_backup_can_stop()))
        draw_text_center(s, theme::kLabelWeight, 24.0f, 960.0f, 640.0f, tr("Press Circle to stop."), theme::kDim);
}

void draw_toast(Surface &s)
{
    if (g.toast_t <= 0.0f || !g.toast[0])
    {
        return;
    }
    const float a = clamp01(g.toast_t / 0.35f) * clamp01((2.6f - g.toast_t) / 0.2f + 0.0f);
    float ts = 27.0f, tw = text_width(theme::kLabelWeight, ts, g.toast);
    while (tw > 1690.0f && ts > 21.0f)
    {
        ts -= 1.0f;
        tw = text_width(theme::kLabelWeight, ts, g.toast);
    }
    if (tw > 1690.0f) tw = 1690.0f;
    const float w = tw + 110.0f, h = 66.0f;
    const float x = (1920.0f - w) * 0.5f;
    const float y = 870.0f + (1.0f - a) * 20.0f;
    fill_round_rect(s, x, y, w, h, h * 0.5f, with_alpha(rgba(38, 39, 50, 250), a));
    stroke_round_rect(s, x, y, w, h, h * 0.5f, 1.5f, rgba(255, 255, 255, static_cast<int>(40 * a)));
    check_mark(s, x + 34.0f, y + h * 0.5f, 20.0f, with_alpha(rgb(140, 220, 160), a));
    draw_text_fit(s, theme::kLabelWeight, ts, ts, x + 72.0f, y + h * 0.5f + ts / 3.0f, tw, g.toast, with_alpha(theme::kText, a));
}

// ---------------------------------------------------------------------------
// Focus target
// ---------------------------------------------------------------------------

bool m_abs_jump(float a, float b) { return a - b > 600.0f || b - a > 600.0f; }

void focus_target(float &x, float &y, float &w, float &h, bool &valid)
{
    valid = false;
    if (g.column == Column::Nav)
    {
        if (nav_count() == 0)
        {
            return;
        }
        x = theme::kNavFocusX;
        y = theme::kNavTop + nav_index() * theme::kNavPitch - g.nav_scroll;
        w = theme::kNavFocusRight - theme::kNavFocusX;
        h = theme::kNavPitch;
        valid = true;
    }
    else if (g.column == Column::Pane)
    {
        const int sel = pane_index();
        if (sel < 0 || sel >= g.row_count || !row_focusable(g.rows[sel]))
        {
            return;
        }
        x = theme::kPaneFocusX;
        y = row_top(sel) - g.scroll;
        w = pane_right() + (theme::kPaneFocusRight - theme::kPaneRight) - theme::kPaneFocusX;
        h = row_height(sel);
        valid = true;
    }
    else
    {
        // Footer: the button draws its own focused state.
        return;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public entry points
// ---------------------------------------------------------------------------

void editor_init(const Platform &platform)
{
    // State starts zeroed (it lives in .bss); set the non-zero defaults here.
    g.platform = platform;
    g.open_game = -1;
    g.open_save = -1;
    g.pane_key = -1;
    g.page_t = 1.0f;
    g.number_anchor_y = 540.0f;
    g.choice_anchor_y = 540.0f;
    g.dialog_index = -1;
    hours_load();
    reset_pane_anim();
    request_load();
}

// Right stick: move the pane by px. The selection stays unless it would leave the view; then it takes the first
// row in view (scrolling down) or the last (scrolling up).
void editor_scroll(float px)
{
    if (px == 0.0f || g.modal != Modal::None || g_note_kb.open || g_text_kb.open || g_id_kb.open) return;
    if (picker_is_open()) { picker_scroll(px); return; }
    if (looks_is_open()) { looks_scroll(px); return; }
    if (g.row_count <= 0) return;
    const float visible = pane_bottom() - theme::kPaneTop;
    const float max_scroll = content_height() + theme::kRowDescExtra - visible;
    if (max_scroll <= 0.0f) return;
    float t = g.scroll_target + px;
    t = t < 0.0f ? 0.0f : (t > max_scroll ? max_scroll : t);
    g.scroll_target = t;
    // in view = the keep-in-view rule in editor_update would leave the scroll where it is
    auto in_view = [&](int i) {
        const float top = row_top(i) - theme::kPaneTop;
        const float bottom = top + theme::kRowPitch + theme::kRowDescExtra;
        float n = t;
        if (top - n < theme::kRowPitch * 0.5f) n = top - theme::kRowPitch * 0.5f;
        if (bottom - n > visible - theme::kRowPitch * 0.5f) n = bottom - visible + theme::kRowPitch * 0.5f;
        n = n < 0.0f ? 0.0f : (n > max_scroll ? max_scroll : n);
        return n - t < 0.5f && t - n < 0.5f;
    };
    int &sel = pane_index();
    if (sel < g.row_count && in_view(sel)) return;
    if (px > 0.0f)
    {
        for (int i = 0; i < g.row_count; ++i)
            if (row_focusable(g.rows[i]) && in_view(i)) { sel = i; return; }
    }
    else
    {
        for (int i = g.row_count - 1; i >= 0; --i)
            if (row_focusable(g.rows[i]) && in_view(i)) { sel = i; return; }
    }
}

void editor_input(unsigned pressed)
{
    if (!pressed)
    {
        return;
    }
    switch (g.modal)
    {
    case Modal::Busy:
        if ((pressed & kBtnCircle) && (g.running == JobKind::PcBackup || (g.running == JobKind::PcImport && pc_backup_can_stop())))
        {
            pc_backup_stop();
            play(Cue::No);
        }
        return;
    case Modal::Number:
        input_number(pressed);
        return;
    case Modal::Choice:
        input_choice(pressed);
        return;
    case Modal::Dialog:
        input_dialog(pressed);
        return;
    case Modal::None:
        if (picker_is_open())
        {
            if (picker_input(pressed) && g_mod_open >= 0)
            {
                const int v = g_mod_open;
                g_mod_open = -1;
                open_car_mods(v);
            }
            return;
        }
        if (looks_is_open())
        {
            LookPick pick{};
            bool has = false;
            if (looks_input(pressed, pick, has) && has)
            {
                const GtaState::LookNow &now = g.gta.looks[pick.who];
                const bool same = same_text(pick.id, now.now) && !same_text(pick.id, "own") && !now.cache_missing &&
                                  pick.parts == look_find(pick.who, pick.id)->parts && !pick.own_skin;
                g.edits.look_restore[pick.who] = nullptr;
                if (same)
                {
                    g.edits.look_set[pick.who] = false; // already wears it
                }
                else
                {
                    g.edits.look_set[pick.who] = true;
                    copy_text(g.edits.look_id[pick.who], sizeof g.edits.look_id[pick.who], pick.id);
                    g.edits.look_parts[pick.who] = pick.parts;
                    g.edits.look_own_skin[pick.who] = pick.own_skin;
                }
            }
            return;
        }
        input_main(pressed);
        return;
    }
}

void editor_update(float dt)
{
    g.time += dt;
    if (g.toast_t > 0.0f)
    {
        g.toast_t -= dt;
    }

    // Jobs
    if (g.running != JobKind::None && g.platform.poll)
    {
        static JobResult result;
        if (g.platform.poll(result))
        {
            handle_result(result);
        }
    }
    if (g_rb.reopen && g.modal == Modal::None && !picker_is_open() && !g_text_kb.open && g.running == JobKind::None)
    {
        g_rb.reopen = false;      // back to the raw browser after its number dialog
        open_raw_picker();
    }
    if (g.refresh_after && g.running == JobKind::None)
    {
        g.refresh_after = false;
        request_load();
    }
    if (g.offline && g.running == JobKind::None)
    {
        g.retry_timer -= dt;
        if (g.retry_timer <= 0.0f)
        {
            g.retry_timer = 4.0f;
            request_load();
        }
    }

    build_rows();
    const int key = pane_key();
    if (key != g.pane_key)
    {
        g.pane_key = key;
        reset_pane_anim();
    }
    int &sel = pane_index();
    if (sel >= g.row_count)
    {
        sel = g.row_count > 0 ? g.row_count - 1 : 0;
    }
    if (g.column == Column::Pane && (g.row_count == 0 || first_focusable() < 0))
    {
        g.column = nav_count() > 0 ? Column::Nav : Column::Pane;
    }
    if (g.column == Column::Footer && change_count() == 0)
    {
        g.column = Column::Pane;
    }
    if (g.column == Column::Nav && nav_count() == 0 && g.row_count > 0)
    {
        g.column = Column::Pane;
    }

    // Row animations
    const bool pane_active = g.column == Column::Pane;
    for (int i = 0; i < g.row_count; ++i)
    {
        const bool info = g.rows[i].kind == RowKind::Info && g.rows[i].desc[0];
        const bool expand = info || (pane_active && i == sel && g.rows[i].desc[0] && row_focusable(g.rows[i]));
        g.expand[i] = approach(g.expand[i], expand ? 1.0f : 0.0f, dt, 0.07f);
        const float on = g.rows[i].on ? 1.0f : 0.0f;
        g.knob[i] = g.knob[i] < 0.0f ? on : approach(g.knob[i], on, dt, 0.05f);
    }

    // Keep the focused row in view.
    if (pane_active && sel < g.row_count)
    {
        const float visible = pane_bottom() - theme::kPaneTop;
        const float top = row_top(sel) - theme::kPaneTop;
        const float bottom = top + theme::kRowPitch + theme::kRowDescExtra;
        if (top - g.scroll_target < theme::kRowPitch * 0.5f)
        {
            g.scroll_target = top - theme::kRowPitch * 0.5f;
        }
        if (bottom - g.scroll_target > visible - theme::kRowPitch * 0.5f)
        {
            g.scroll_target = bottom - visible + theme::kRowPitch * 0.5f;
        }
        const float max_scroll = content_height() + theme::kRowDescExtra - visible;
        if (g.scroll_target > max_scroll)
        {
            g.scroll_target = max_scroll;
        }
        if (g.scroll_target < 0.0f)
        {
            g.scroll_target = 0.0f;
        }
    }
    g.scroll = approach(g.scroll, g.scroll_target, dt, 0.08f);

    // Focus frame
    float fx = 0, fy = 0, fw = 0, fh = 0;
    bool valid = false;
    focus_target(fx, fy, fw, fh, valid);
    if (valid)
    {
        if (!g.focus_valid || m_abs_jump(fx, g.focus_x))
        {
            g.focus_x = fx;
            g.focus_y = fy;
            g.focus_w = fw;
            g.focus_h = fh;
        }
        else
        {
            g.focus_x = approach(g.focus_x, fx, dt, 0.045f);
            g.focus_y = approach(g.focus_y, fy, dt, 0.045f);
            g.focus_w = approach(g.focus_w, fw, dt, 0.045f);
            g.focus_h = approach(g.focus_h, fh, dt, 0.045f);
        }
    }
    g.focus_valid = valid;
    g.press = approach(g.press, 0.0f, dt, 0.12f);
    g.page_t = approach(g.page_t, 1.0f, dt, 0.08f);
    g.modal_t = approach(g.modal_t, 1.0f, dt, 0.06f);
    looks_update(dt);
    picker_update(dt);
    keyboard_update(g_note_kb, dt);
    keyboard_update(g_text_kb, dt);
    keyboard_update(g_id_kb, dt);
    nav_follow();
    g.nav_scroll = approach(g.nav_scroll, g.nav_scroll_target, dt, 0.07f);
}

void editor_draw(Surface &s, const Surface &background)
{
    copy_surface(s, background);
    reset_clip(s);
    const float t = ease_out_cubic(g.page_t);
    g_dx = (1.0f - t) * 48.0f;
    g_alpha = 0.25f + 0.75f * t;

    if (picker_is_open() && g.page == Page::Editor)
    {
        picker_draw(s);
    }
    else if (looks_is_open() && g.page == Page::Editor)
    {
        looks_draw(s, 0.0f, 1.0f);
    }
    else if (g.page == Page::Home)
    {
        draw_title(s, "Flan Saves", nullptr);
        if (!g.loaded)
        {
            char live[96] = {0};
            if (g.platform.progress)
            {
                g.platform.progress(live, sizeof live);
            }
            draw_pane_message(s, live[0] ? live : "Loading your saves\xE2\x80\xA6", nullptr, true);
        }
        else if (g.offline)
        {
            draw_pane_message(s, "Load the Flan Saves payload",
                              "Start Flan Saves in Payload Manager. "
                              "This screen checks again every few seconds.",
                              false);
            // The retry row sits below the message.
        }
        else if (g.game_count == 0)
        {
            draw_pane_message(s, "No saves found", "Play a game to create a save, then press Square to refresh. If saves are missing, press Options and save a log.", false);
        }
        draw_nav(s);
        if (g.loaded && (g.offline || g.game_count > 0))
        {
            if (g.offline)
            {
                // Retry button row placed under the message.
                const float bw = 300.0f;
                const float cx = (theme::kPaneLabelX + theme::kPaneRight) * 0.5f;
                button(s, X(cx - bw * 0.5f), 640.0f, bw, 62.0f, "Try Again", g.column == Column::Pane, true);
            }
            else
            {
                draw_rows(s);
                draw_focus(s);
            }
        }
        if (g.column == Column::Nav)
        {
            draw_focus(s);
        }
        draw_home_credits(s);
        draw_home_hints(s);
    }
    else
    {
        Game *game = open_game();
        char caption[128];
        copy_text(caption, sizeof caption, open_save_label());
        if (game && game->kind == GameKind::Gta6 && g.gta.play_known)
        {
            char hrs[40];
            fmt_hours(hrs, sizeof hrs, g.gta.play_ms);
            char *at = caption + text_length(caption);
            at = append_text(at, caption + sizeof caption, "  \xC2\xB7  ");
            append_text(at, caption + sizeof caption, hrs);
        }
        draw_title(s, game ? game->title_name : "", caption);
        draw_nav(s);
        if (g.category_count > 0 && g.categories[g.editor_nav] == Category::About)
        {
            draw_pane_message(s, "Editing isn't available for this game yet",
                              "Your save is safe and hasn't been changed.", false);
        }
        draw_rows(s);
        draw_focus(s);
        if (body_pane())
        {
            draw_body_figure(s);
        }
        if (game)
        {
            draw_footer(s); // the change count, Save, and Triangle to save: every game's editor
        }
        // a text value's keyboard (a name field, a Save Data text, the Save Data search) is opened from the editor too
        keyboard_draw(s, g_id_kb);
        keyboard_draw(s, g_text_kb);
    }
    g_dx = 0.0f;
    g_alpha = 1.0f;

    switch (g.modal)
    {
    case Modal::Number:
        draw_number_modal(s);
        break;
    case Modal::Choice:
        draw_choice_modal(s);
        break;
    case Modal::Dialog:
        draw_dialog(s);
        break;
    case Modal::Busy:
        draw_busy(s);
        break;
    default:
        break;
    }
    draw_toast(s);
}

EditorStatus editor_status()
{
    EditorStatus st{};
    if (g.modal == Modal::Busy)
    {
        st.screen = "busy";
    }
    else if (g.modal == Modal::Dialog)
    {
        st.screen = "dialog";
    }
    else if (g.modal == Modal::Number)
    {
        st.screen = "number";
    }
    else if (g.modal == Modal::Choice)
    {
        st.screen = "choice";
    }
    else if (looks_is_open())
    {
        st.screen = "looks";
    }
    else if (picker_is_open())
    {
        st.screen = "picker";
    }
    else
    {
        st.screen = g.page == Page::Home ? "saves" : "editor";
    }
    st.backend_online = g.loaded && !g.offline;
    st.games = g.game_count;
    st.saves = g.saves.count;
    st.changes = change_count();
    st.busy = g.running != JobKind::None;
    return st;
}

} // namespace se
