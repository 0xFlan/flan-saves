// Character looks browser (see looks_ui.hpp).
#include "looks_ui.hpp"

#include "../../ui/ps5ui_keyboard.hpp"

#include "backend.hpp"
#include "editor.hpp"
#include "util.hpp"

namespace se
{
namespace
{
#include "looks_catalog.inc"

using namespace ps5ui;

constexpr int kTabs = 4;
const char *const kTabNames[kTabs] = {"Featured", "Story Cast", "People", "All"};
constexpr int kMaxLooks = 1400;

// Grid (left) and details (right), on the 1080p Settings grid.
constexpr float kGridX = 97.0f;
constexpr float kGridTop = 268.0f;
constexpr float kGridBottom = 1010.0f;
constexpr int kCols = 7;
constexpr float kCellW = 154.0f;
constexpr float kCellH = 200.0f;
constexpr float kAvatarR = 56.0f;
constexpr float kPanelX = 1240.0f;
constexpr float kPanelW = 584.0f;
constexpr float kPanelTop = 172.0f;
constexpr float kPanelBottom = 962.0f;

struct Browser
{
    bool open = false;
    int who = 0;
    char now[64]{};
    void (*play)(Cue) = nullptr;
    int tab = 0;
    int idx[kMaxLooks]{};
    int count = 0;
    int focus = 0;
    float scroll = 0.0f, scroll_target = 0.0f;
    float pop = 0.0f;      // focused tile's grow-in
    float t = 0.0f;        // open animation
    float tab_x = 0.0f, tab_w = 0.0f, tab_x_target = 0.0f, tab_w_target = 0.0f;
    // the parts sheet
    bool sheet = false;
    float sheet_t = 0.0f;
    int sheet_rows[6]{};   // kPart* bits, or -1 for "keep own skin"
    int sheet_count = 0;
    int sheet_focus = 0;   // rows, then sheet_count = OK, sheet_count + 1 = Cancel
    int parts_on = 0;
    bool own_skin = false;
    float knob[6]{};
    // search
    Keyboard kb;
    char query[64]{};
};

Browser b;

const char *const kWho[2] = {"Lucia", "Jason"};

void play(Cue c)
{
    if (b.play)
    {
        b.play(c);
    }
}

int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int name_cmp(const char *x, const char *y)
{
    for (; *x && *y; ++x, ++y)
    {
        const int d = lower(static_cast<unsigned char>(*x)) - lower(static_cast<unsigned char>(*y));
        if (d)
        {
            return d;
        }
    }
    return lower(static_cast<unsigned char>(*x)) - lower(static_cast<unsigned char>(*y));
}

const LookInfo &look_at(int i)
{
    int n = 0;
    return look_catalog(b.who, &n)[b.idx[i]];
}

bool offered(const LookInfo &l) { return !(l.flags & kLookRecipe); }

bool in_tab(const LookInfo &l, int tab)
{
    if (!offered(l))
    {
        return false;
    }
    const bool gen = l.flags & kLookGen;
    switch (tab)
    {
    case 0: return !gen || (l.flags & (kLookTested | kLookPlayers));
    case 1: return gen && !(l.flags & kLookPeople);
    case 2: return gen && (l.flags & kLookPeople);
    default: return true;
    }
}

void build_tab()
{
    int n = 0;
    const LookInfo *all = look_catalog(b.who, &n);
    b.count = 0;
    // the own look first, then the rest (Featured keeps Save Garage's order: proven looks lead)
    for (int i = 0; i < n && b.count < kMaxLooks; ++i)
    {
        if (same_text(all[i].id, "own"))
        {
            b.idx[b.count++] = i;
        }
    }
    const int first = b.count;
    for (int i = 0; i < n && b.count < kMaxLooks; ++i)
    {
        if (!same_text(all[i].id, "own") && in_tab(all[i], b.tab))
        {
            b.idx[b.count++] = i;
        }
    }
    if (b.tab != 0)
    {
        // by name (insertion sort; a few hundred names)
        for (int i = first + 1; i < b.count; ++i)
        {
            const int v = b.idx[i];
            int j = i;
            while (j > first && name_cmp(all[b.idx[j - 1]].name, all[v].name) > 0)
            {
                b.idx[j] = b.idx[j - 1];
                --j;
            }
            b.idx[j] = v;
        }
    }
    if (b.query[0])
    {
        int w = 0;
        for (int i = 0; i < b.count; ++i)
        {
            const char *nm = all[b.idx[i]].name;
            bool hit = false;
            for (const char *t = nm; *t && !hit; ++t)
            {
                const char *x = t, *y = b.query;
                while (*x && *y && lower(static_cast<unsigned char>(*x)) == lower(static_cast<unsigned char>(*y)))
                {
                    ++x;
                    ++y;
                }
                hit = !*y;
            }
            if (hit)
            {
                b.idx[w++] = b.idx[i];
            }
        }
        b.count = w;
        b.focus = 0;
        b.scroll = b.scroll_target = 0.0f;
        return;
    }
    if (b.tab == 1 || b.tab == 2)
    {
        // the own look only leads Featured and All
        for (int i = 0; i + 1 < b.count; ++i)
        {
            b.idx[i] = b.idx[i + 1];
        }
        b.count = first ? b.count - first : b.count;
    }
    b.focus = 0;
    for (int i = 0; i < b.count; ++i)
    {
        if (same_text(look_at(i).id, b.now))
        {
            b.focus = i;
            break;
        }
    }
    b.scroll = b.scroll_target = 0.0f;
    b.pop = 0.0f;
}

// ---- portraits: faces.pak in the app's folder (tools/make_portraits.py), decoded on demand ----
constexpr int kFaceSize = 160;
constexpr int kFaceSlots = 40;
constexpr int kMaxFaces = 1600;
struct FacePak
{
    bool tried = false, ok = false;
    int count = 0;
    unsigned keys[kMaxFaces]{}, offs[kMaxFaces]{}, lens[kMaxFaces]{};
};
FacePak g_pak;
struct FaceSlot
{
    unsigned key;
    unsigned used;
    signed char state; // 0 empty, 1 decoded, -1 failed
    unsigned char rgb[kFaceSize * kFaceSize * 3];
};
FaceSlot g_slots[kFaceSlots];
unsigned g_tick = 0;
int g_decodes = 0; // this frame
unsigned char g_jpeg[65536];
unsigned char g_index[16 + 12 * kMaxFaces];

unsigned le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<unsigned>(p[3]) << 24); }

void faces_load()
{
    g_pak.tried = true;
    if (file_read_at("faces.pak", 0, reinterpret_cast<char *>(g_index), 16) != 16 || g_index[0] != 'F' || g_index[1] != 'L' ||
        g_index[2] != 'F' || g_index[3] != 'P' || le32(g_index + 4) != 1 || le32(g_index + 12) != kFaceSize)
    {
        return;
    }
    const int count = static_cast<int>(le32(g_index + 8));
    if (count <= 0 || count > kMaxFaces ||
        file_read_at("faces.pak", 16, reinterpret_cast<char *>(g_index + 16), 12 * count) != 12 * count)
    {
        return;
    }
    for (int i = 0; i < count; ++i)
    {
        const unsigned char *e = g_index + 16 + 12 * i;
        g_pak.keys[i] = le32(e);
        g_pak.offs[i] = le32(e + 4);
        g_pak.lens[i] = le32(e + 8);
    }
    g_pak.count = count;
    g_pak.ok = true;
}

// The decoded portrait of a model, or null (not in the pack, or not decoded yet this frame).
const unsigned char *face_for(unsigned key)
{
    if (!g_pak.tried)
    {
        faces_load();
    }
    if (!g_pak.ok || !key)
    {
        return nullptr;
    }
    for (FaceSlot &slot : g_slots)
    {
        if (slot.state != 0 && slot.key == key)
        {
            slot.used = g_tick;
            return slot.state > 0 ? slot.rgb : nullptr;
        }
    }
    int lo = 0, hi = g_pak.count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (g_pak.keys[mid] < key)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo >= g_pak.count || g_pak.keys[lo] != key || g_decodes >= 3)
    {
        return nullptr;
    }
    ++g_decodes;
    FaceSlot *slot = &g_slots[0];
    for (FaceSlot &s2 : g_slots)
    {
        if (s2.state == 0)
        {
            slot = &s2;
            break;
        }
        if (s2.used < slot->used)
        {
            slot = &s2;
        }
    }
    slot->key = key;
    slot->used = g_tick;
    slot->state = -1;
    const int len = static_cast<int>(g_pak.lens[lo]);
    if (len > 0 && len <= static_cast<int>(sizeof g_jpeg) &&
        file_read_at("faces.pak", g_pak.offs[lo], reinterpret_cast<char *>(g_jpeg), len) == len &&
        decode_jpeg(g_jpeg, len, slot->rgb, kFaceSize, kFaceSize))
    {
        slot->state = 1;
        return slot->rgb;
    }
    return nullptr;
}

unsigned hash_mix(unsigned h)
{
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h;
}

// A portrait: the look's face when one is on the console, else a drawn avatar in the PS5's default style, tinted by
// what kind of look it is.
void avatar(Surface &s, float cx, float cy, float r, const LookInfo &l, int who, float alpha)
{
    if (const unsigned char *face = face_for(l.model))
    {
        draw_rgb_circle(s, face, kFaceSize, kFaceSize, cx, cy, r, alpha);
        return;
    }
    static const Color kTints[] = {rgb(118, 96, 128), rgb(92, 102, 140), rgb(78, 104, 118), rgb(122, 108, 94),
                                   rgb(104, 92, 132), rgb(86, 112, 132)};
    Color base;
    if (same_text(l.id, "own"))
    {
        base = rgb(132, 112, 98);
    }
    else if (!(l.flags & kLookGen))
    {
        base = rgb(124, 94, 126);
    }
    else if (l.flags & kLookPeople)
    {
        base = rgb(74, 98, 114);
    }
    else
    {
        base = rgb(90, 100, 140);
    }
    base = mix(base, kTints[hash_mix(l.model ^ (unsigned)who) % 6], 0.35f);
    fill_circle_vgrad(s, cx, cy, r, with_alpha(mix(base, rgb(255, 255, 255), 0.16f), alpha),
                      with_alpha(mix(base, rgb(0, 0, 0), 0.35f), alpha));
    const Color sil = with_alpha(rgb(236, 232, 240), 0.62f * alpha);
    fill_circle_in(s, cx, cy - r * 0.17f, r * 0.33f, cx, cy, r, sil);
    fill_circle_in(s, cx, cy + r * 0.96f, r * 0.70f, cx, cy, r, sil);
}

void fit_text(const char *text, Weight w, float size, float width, char *out, int capacity)
{
    copy_text(out, capacity, text);
    if (text_width(w, size, out) <= width)
    {
        return;
    }
    int n = text_length(out);
    while (n > 1)
    {
        --n;
        // back up to a UTF-8 boundary
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80)
        {
            --n;
        }
        out[n] = '\0';
        char trial[160];
        append_text(append_text(trial, trial + sizeof trial, out), trial + sizeof trial, "\xE2\x80\xA6");
        if (text_width(w, size, trial) <= width)
        {
            copy_text(out, capacity, trial);
            return;
        }
    }
}

float tab_label_x(int i)
{
    float x = kGridX;
    for (int k = 0; k < i; ++k)
    {
        x += text_width(Weight::Light, 27.0f, kTabNames[k]) + 54.0f;
    }
    return x + 64.0f; // after the L1 glyph
}

void set_tab_target()
{
    b.tab_x_target = tab_label_x(b.tab);
    b.tab_w_target = text_width(Weight::Light, 27.0f, kTabNames[b.tab]);
}

// Right stick: move the grid by px; the focus keeps its column and moves only when its row leaves the view.
void scroll_grid(float px)
{
    const int rows = (b.count + kCols - 1) / kCols;
    const float view = kGridBottom - kGridTop;
    const float max = rows * kCellH - view;
    if (b.count <= 0 || max <= 0.0f) return;
    float t = b.scroll_target + px;
    t = t < 0.0f ? 0.0f : (t > max ? max : t);
    b.scroll_target = t;
    const int row = b.focus / kCols, col = b.focus % kCols;
    const float y = row * kCellH;
    if (y >= t - 0.5f && y + kCellH <= t + view + 0.5f) return;
    int r = px > 0.0f ? static_cast<int>((t + kCellH - 0.5f) / kCellH) : static_cast<int>((t + view + 0.5f) / kCellH) - 1;
    r = r < 0 ? 0 : (r >= rows ? rows - 1 : r);
    int f = r * kCols + col;
    b.focus = f >= b.count ? b.count - 1 : f;
}

void focus_visible()
{
    const int row = b.focus / kCols;
    const float view = kGridBottom - kGridTop;
    const float y = row * kCellH;
    if (y - b.scroll_target < 0.0f)
    {
        b.scroll_target = y;
    }
    else if (y + kCellH - b.scroll_target > view)
    {
        b.scroll_target = y + kCellH - view;
    }
}

void open_sheet()
{
    const LookInfo &l = look_at(b.focus);
    b.sheet_count = 0;
    const int order[4] = {kPartFace, kPartHair, kPartBody, kPartOutfit};
    for (int bit : order)
    {
        if (l.parts & bit)
        {
            b.sheet_rows[b.sheet_count++] = bit;
        }
    }
    if (l.flags & kLookSkinUnsure)
    {
        b.sheet_rows[b.sheet_count++] = -1;
    }
    b.parts_on = l.parts;
    b.own_skin = false;
    b.sheet_focus = b.sheet_count; // OK
    for (int i = 0; i < 6; ++i)
    {
        b.knob[i] = (i < b.sheet_count && (b.sheet_rows[i] < 0 ? b.own_skin : (b.parts_on & b.sheet_rows[i]))) ? 1.0f : 0.0f;
    }
    b.sheet = true;
    b.sheet_t = 0.0f;
    play(Cue::OpenDialog);
}

const char *part_label(int who, int row, char *buf, int cap)
{
    switch (row)
    {
    case kPartFace: return "Face and Make-up";
    case kPartHair: return "Hair";
    case kPartBody: return "Body";
    case kPartOutfit: return "Outfit";
    default:
        append_text(append_text(buf, buf + cap, "Keep "), buf + cap, who ? "Jason's Own Skin" : "Lucia's Own Skin");
        return buf;
    }
}
} // namespace

// ---------------------------------------------------------------------------
// Catalog
// ---------------------------------------------------------------------------

const LookInfo *look_catalog(int who, int *count)
{
    if (who == 0)
    {
        *count = static_cast<int>(sizeof kLooks_lucia / sizeof kLooks_lucia[0]);
        return kLooks_lucia;
    }
    *count = static_cast<int>(sizeof kLooks_jason / sizeof kLooks_jason[0]);
    return kLooks_jason;
}

const LookInfo *look_find(int who, const char *id)
{
    int n = 0;
    const LookInfo *all = look_catalog(who, &n);
    for (int i = 0; i < n; ++i)
    {
        if (same_text(all[i].id, id))
        {
            return &all[i];
        }
    }
    return nullptr;
}

void look_title(int who, const LookInfo &look, char *out, int capacity)
{
    if (same_text(look.id, "own"))
    {
        append_text(append_text(out, out + capacity, kWho[who]), out + capacity, "'s Own Look");
        return;
    }
    copy_text(out, capacity, look.name);
}

void look_parts_text(int parts, char *out, int capacity)
{
    const char *names[4] = {"Face", "Hair", "Body", "Outfit"};
    const int bits[4] = {kPartFace, kPartHair, kPartBody, kPartOutfit};
    int n = 0, total = 0;
    for (int i = 0; i < 4; ++i)
    {
        total += (parts & bits[i]) != 0;
    }
    out[0] = '\0';
    char *at = out;
    for (int i = 0; i < 4; ++i)
    {
        if (!(parts & bits[i]))
        {
            continue;
        }
        if (n)
        {
            at = append_text(at, out + capacity, n == total - 1 ? " and " : ", ");
        }
        at = append_text(at, out + capacity, names[i]);
        ++n;
    }
}

// ---------------------------------------------------------------------------
// Browser
// ---------------------------------------------------------------------------

void looks_open(int who, const char *now_id, void (*play_fn)(Cue))
{
    b.open = true;
    b.who = who;
    copy_text(b.now, sizeof b.now, now_id ? now_id : "");
    b.play = play_fn;
    b.tab = 0;
    // a look that isn't featured opens on All, focused on it
    const LookInfo *l = look_find(who, b.now);
    if (l && !in_tab(*l, 0))
    {
        b.tab = 3;
    }
    build_tab();
    focus_visible();
    b.scroll = b.scroll_target;
    set_tab_target();
    b.tab_x = b.tab_x_target;
    b.tab_w = b.tab_w_target;
    b.sheet = false;
    b.t = 0.0f;
}

bool looks_is_open() { return b.open; }
void looks_scroll(float px)
{
    if (b.open && !b.kb.open && !b.sheet) scroll_grid(px);
}

bool looks_input(unsigned p, LookPick &pick, bool &has_pick)
{
    has_pick = false;
    if (!b.open)
    {
        return true;
    }
    if (b.sheet)
    {
        const int buttons = b.sheet_count; // index of OK
        if (p & kBtnCircle)
        {
            b.sheet = false;
            play(Cue::Back);
        }
        else if (p & kBtnUp)
        {
            if (b.sheet_focus >= buttons)
            {
                if (b.sheet_count)
                {
                    b.sheet_focus = b.sheet_count - 1;
                    play(Cue::Move);
                }
            }
            else if (b.sheet_focus > 0)
            {
                --b.sheet_focus;
                play(Cue::Move);
            }
            else
            {
                play(Cue::CannotMove);
            }
        }
        else if (p & kBtnDown)
        {
            if (b.sheet_focus < buttons)
            {
                b.sheet_focus = b.sheet_focus + 1 >= buttons ? buttons : b.sheet_focus + 1;
                play(Cue::Move);
            }
            else
            {
                play(Cue::CannotMove);
            }
        }
        else if ((p & (kBtnLeft | kBtnRight)) && b.sheet_focus >= buttons)
        {
            const int nf = (p & kBtnLeft) ? buttons : buttons + 1;
            if (nf != b.sheet_focus)
            {
                b.sheet_focus = nf;
                play(Cue::Move);
            }
        }
        else if (p & kBtnCross)
        {
            if (b.sheet_focus < buttons)
            {
                const int row = b.sheet_rows[b.sheet_focus];
                bool on;
                if (row < 0)
                {
                    b.own_skin = !b.own_skin;
                    on = b.own_skin;
                }
                else
                {
                    b.parts_on ^= row;
                    on = (b.parts_on & row) != 0;
                }
                play(on ? Cue::SwitchOn : Cue::SwitchOff);
            }
            else if (b.sheet_focus == buttons)
            {
                if (!(b.parts_on & (kPartFace | kPartHair | kPartBody | kPartOutfit)))
                {
                    play(Cue::Error);
                    return false;
                }
                const LookInfo &l = look_at(b.focus);
                pick.who = b.who;
                copy_text(pick.id, sizeof pick.id, l.id);
                pick.parts = b.parts_on;
                pick.own_skin = b.own_skin;
                has_pick = true;
                b.sheet = false;
                b.open = false;
                play(Cue::Yes);
                return true;
            }
            else
            {
                b.sheet = false;
                play(Cue::No);
            }
        }
        return false;
    }
    if (b.kb.open)
    {
        Cue cue = Cue::Count;
        const int r = keyboard_input(b.kb, p, cue);
        if (cue != Cue::Count)
        {
            play(cue);
        }
        if (r == 1)
        {
            copy_text(b.query, sizeof b.query, b.kb.text);
            build_tab();
        }
        return false;
    }
    if (p & kBtnTriangle)
    {
        keyboard_open(b.kb, "Search looks", b.query, false, 40);
        play(Cue::OpenDialog);
        return false;
    }
    if ((p & kBtnCircle) && b.query[0])
    {
        b.query[0] = '\0';
        build_tab();
        play(Cue::Back);
        return false;
    }
    if (p & kBtnCircle)
    {
        b.open = false;
        play(Cue::CloseMenu);
        return true;
    }
    if (p & (kBtnL1 | kBtnR1))
    {
        b.tab = (p & kBtnL1) ? (b.tab + kTabs - 1) % kTabs : (b.tab + 1) % kTabs;
        build_tab();
        focus_visible();
        set_tab_target();
        play(Cue::ChangePane);
        return false;
    }
    if (!b.count)
    {
        return false;
    }
    int f = b.focus;
    if (p & kBtnLeft)
    {
        f = f % kCols ? f - 1 : f;
    }
    else if (p & kBtnRight)
    {
        f = (f % kCols != kCols - 1 && f + 1 < b.count) ? f + 1 : f;
    }
    else if (p & kBtnUp)
    {
        f = f - kCols >= 0 ? f - kCols : f;
    }
    else if (p & kBtnDown)
    {
        if (f + kCols < b.count)
        {
            f += kCols;
        }
        else if (f / kCols < (b.count - 1) / kCols)
        {
            f = b.count - 1; // the last row is short: land on its last look
        }
    }
    else if (p & kBtnCross)
    {
        open_sheet();
        return false;
    }
    else if ((p & kBtnSquare) && b.tab != 0)
    {
        // the first look of the next letter (the sorted tabs), wrapping to the start
        const int c0 = lower(static_cast<unsigned char>(look_at(b.focus).name[0]));
        int to = -1;
        for (int i = b.focus + 1; i < b.count && to < 0; ++i)
        {
            if (lower(static_cast<unsigned char>(look_at(i).name[0])) != c0)
            {
                to = i;
            }
        }
        f = to < 0 ? 0 : to;
        if (f != b.focus)
        {
            b.focus = f;
            b.pop = 0.0f;
            focus_visible();
            play(Cue::ChangePane);
        }
        return false;
    }
    if ((p & (kBtnLeft | kBtnRight | kBtnUp | kBtnDown)))
    {
        if (f != b.focus)
        {
            b.focus = f;
            b.pop = 0.0f;
            focus_visible();
            play(Cue::Move);
        }
        else
        {
            play(Cue::CannotMove);
        }
    }
    return false;
}

void looks_update(float dt)
{
    if (!b.open)
    {
        return;
    }
    b.t = clamp01(b.t + dt / 0.22f);
    ++g_tick;
    g_decodes = 0;
    b.scroll = approach(b.scroll, b.scroll_target, dt, 0.07f);
    b.pop = approach(b.pop, 1.0f, dt, 0.06f);
    b.tab_x = approach(b.tab_x, b.tab_x_target, dt, 0.06f);
    b.tab_w = approach(b.tab_w, b.tab_w_target, dt, 0.06f);
    keyboard_update(b.kb, dt);
    b.sheet_t = b.sheet ? clamp01(b.sheet_t + dt / 0.16f) : 0.0f;
    for (int i = 0; i < b.sheet_count; ++i)
    {
        const int row = b.sheet_rows[i];
        const float want = (row < 0 ? b.own_skin : (b.parts_on & row) != 0) ? 1.0f : 0.0f;
        b.knob[i] = approach(b.knob[i], want, dt, 0.05f);
    }
}

void looks_draw(Surface &s, float dx, float alpha)
{
    using namespace theme;
    if (!b.open)
    {
        return;
    }
    const float a = alpha * ease_out_cubic(b.t);
    char buf[256];

    // Title: "Lucia's Look" with the count as its caption
    char title[64];
    append_text(append_text(title, title + sizeof title, kWho[b.who]), title + sizeof title, "'s Look");
    const float tw = draw_text(s, kTitleWeight, kTitleSize, kTitleX + dx, kTitleBaseline, title, with_alpha(kText, a));
    char cap[160];
    char *at = append_uint(cap, cap + sizeof cap, static_cast<unsigned long long>(b.count));
    at = append_text(at, cap + sizeof cap, b.count == 1 ? " look" : " looks");
    if (b.query[0])
    {
        at = append_text(at, cap + sizeof cap, " matching \u201c");
        at = append_text(at, cap + sizeof cap, b.query);
        append_text(at, cap + sizeof cap, "\u201d");
    }
    draw_text(s, Weight::Light, 30.0f, kTitleX + dx + tw + 26.0f, kTitleBaseline, cap, with_alpha(kDim, a));

    // Tabs, switched with L1 / R1 as the system's own tab rows are
    const float tab_base = 214.0f;
    pad_glyph(s, PadGlyph::L1, kGridX + dx + 20.0f, tab_base - 9.0f, 26.0f, with_alpha(kValue, a * 0.9f));
    for (int i = 0; i < kTabs; ++i)
    {
        draw_text(s, Weight::Light, 27.0f, tab_label_x(i) + dx, tab_base, kTabNames[i],
                  with_alpha(i == b.tab ? kText : kDim, a));
    }
    const float tabs_end = tab_label_x(kTabs) - 54.0f + 26.0f;
    pad_glyph(s, PadGlyph::R1, tabs_end + dx + 20.0f, tab_base - 9.0f, 26.0f, with_alpha(kValue, a * 0.9f));
    fill_round_rect(s, b.tab_x + dx, tab_base + 14.0f, b.tab_w, 3.0f, 1.5f, with_alpha(kText, a));
    divider(s, kGridX + dx, kGridX + kCols * kCellW + dx, tab_base + 30.0f);

    // Grid
    int n = 0;
    look_catalog(b.who, &n);
    set_clip(0, static_cast<int>(kGridTop - 24.0f), 1920, static_cast<int>(kGridBottom));
    const int first_row = static_cast<int>(b.scroll / kCellH);
    const int rows_shown = static_cast<int>((kGridBottom - kGridTop) / kCellH) + 2;
    for (int row = first_row; row < first_row + rows_shown; ++row)
    {
        for (int col = 0; col < kCols; ++col)
        {
            const int i = row * kCols + col;
            if (i >= b.count)
            {
                break;
            }
            const LookInfo &l = look_at(i);
            const float cx = kGridX + col * kCellW + kCellW * 0.5f + dx;
            const float top = kGridTop + row * kCellH - b.scroll;
            const float cy = top + kAvatarR + 14.0f;
            const bool focused = i == b.focus && !b.sheet;
            const float grow = focused ? 1.0f + 0.10f * ease_out_cubic(b.pop) : 1.0f;
            const float r = kAvatarR * grow;
            avatar(s, cx, cy, r, l, b.who, a);
            if (focused)
            {
                stroke_circle_tint(s, cx, cy, r + 9.0f, 3.0f, with_alpha(kFocusA, a), with_alpha(kFocusB, a));
            }
            if (same_text(l.id, b.now))
            {
                // the look the save has now: a check badge
                const float bx = cx + r * 0.72f, by = cy + r * 0.72f;
                fill_circle(s, bx, by, 15.0f, with_alpha(rgb(238, 236, 240), a));
                check_mark(s, bx - 7.0f, by, 14.0f, with_alpha(rgb(24, 24, 34), a));
            }
            char name[96];
            char full[96];
            look_title(b.who, l, full, sizeof full);
            if (same_text(l.id, "own"))
            {
                copy_text(full, sizeof full, kWho[b.who]);
            }
            fit_text(full, Weight::Light, 21.0f, kCellW - 12.0f, name, sizeof name);
            draw_text_center(s, focused ? Weight::Roman : Weight::Light, 21.0f, cx, top + 2.0f * kAvatarR + 66.0f, name,
                             with_alpha(focused ? kText : kValue, a));
        }
    }
    reset_clip(s);
    if (b.count > 0)
    {
        const int total_rows = (b.count + kCols - 1) / kCols;
        const float visible = (kGridBottom - kGridTop) / kCellH;
        if (total_rows > visible)
        {
            scrollbar(s, kGridX + kCols * kCellW + 18.0f + dx, kGridTop, kGridBottom - kGridTop, b.scroll / kCellH,
                      visible, static_cast<float>(total_rows));
        }
    }

    // Details of the focused look
    if (b.count > 0)
    {
        const LookInfo &l = look_at(b.focus);
        const float px = kPanelX + dx;
        fill_round_rect(s, px, kPanelTop, kPanelW, kPanelBottom - kPanelTop, 18.0f, with_alpha(rgba(255, 255, 255, 12), a));
        const float pcx = px + kPanelW * 0.5f;
        avatar(s, pcx, kPanelTop + 150.0f, 112.0f, l, b.who, a);
        char name[96];
        look_title(b.who, l, name, sizeof name);
        char shown[96];
        fit_text(name, Weight::Light, 38.0f, kPanelW - 60.0f, shown, sizeof shown);
        draw_text_center(s, Weight::Light, 38.0f, pcx, kPanelTop + 322.0f, shown, with_alpha(kText, a));

        // status: how far this look is known to work
        const char *status;
        Color dot;
        if (same_text(l.id, "own"))
        {
            status = "The look the game gives her";
            dot = rgb(200, 200, 210);
            if (b.who == 1)
            {
                status = "The look the game gives him";
            }
        }
        else if (l.flags & kLookTested)
        {
            status = "Proven on PS5";
            dot = rgb(122, 204, 144);
        }
        else if (l.flags & kLookPlayers)
        {
            status = "Confirmed by players";
            dot = rgb(122, 172, 232);
        }
        else if (l.flags & kLookConfirmed)
        {
            status = "Matches a working save";
            dot = rgb(122, 204, 144);
        }
        else
        {
            status = "Not tested yet";
            dot = rgb(232, 184, 96);
        }
        const float sw = text_width(Weight::Roman, 21.0f, status);
        fill_circle(s, pcx - sw * 0.5f - 14.0f, kPanelTop + 362.0f - 7.0f, 6.0f, with_alpha(dot, a));
        draw_text(s, Weight::Roman, 21.0f, pcx - sw * 0.5f + 2.0f, kPanelTop + 362.0f, status, with_alpha(kValue, a));

        // what it changes
        float y = kPanelTop + 410.0f;
        const float lx = px + 36.0f, rx = px + kPanelW - 36.0f;
        struct Line
        {
            const char *label;
            char value[96];
            bool on;
        } lines[4];
        int nl = 0;
        lines[nl] = {"Face and Make-up", "", (l.parts & kPartFace) != 0};
        if (lines[nl].on)
        {
            at = append_uint(lines[nl].value, lines[nl].value + 96, static_cast<unsigned long long>(l.face));
            append_text(at, lines[nl].value + 96, l.face == 1 ? " piece" : " pieces");
        }
        ++nl;
        lines[nl] = {"Hair", "", (l.parts & kPartHair) != 0};
        if (lines[nl].on)
        {
            copy_text(lines[nl].value, 96, l.hair[0] ? l.hair : "Included");
        }
        ++nl;
        lines[nl] = {"Body", "", (l.parts & kPartBody) != 0};
        if (lines[nl].on)
        {
            copy_text(lines[nl].value, 96, (l.flags & kLookFaceOnly) ? "Shape only" : "Hands, feet and build");
        }
        ++nl;
        lines[nl] = {"Outfit", "", (l.parts & kPartOutfit) != 0};
        if (lines[nl].on)
        {
            at = append_uint(lines[nl].value, lines[nl].value + 96, static_cast<unsigned long long>(l.outfit));
            append_text(at, lines[nl].value + 96, l.outfit == 1 ? " piece" : " pieces");
        }
        ++nl;
        for (int i = 0; i < nl; ++i)
        {
            const Color lc = lines[i].on ? kText : kDisabled;
            draw_text(s, Weight::Light, 24.0f, lx, y + 34.0f, lines[i].label, with_alpha(lc, a));
            char v[96];
            fit_text(lines[i].on ? lines[i].value : "Not included", Weight::Light, 21.0f, 250.0f, v, sizeof v);
            draw_text_right(s, Weight::Light, 21.0f, rx, y + 34.0f, v, with_alpha(lines[i].on ? kValue : kDisabled, a));
            y += 54.0f;
            if (i + 1 < nl)
            {
                divider(s, lx, rx, y);
            }
        }

        // the note: what to expect in the game
        buf[0] = '\0';
        if (same_text(l.id, "own"))
        {
            copy_text(buf, sizeof buf, b.who ? "Puts Jason's own face, hair and body back."
                                             : "Puts Lucia's own face, hair and body back.");
        }
        else if (l.note[0])
        {
            copy_text(buf, sizeof buf, l.note);
        }
        else if (l.players[0])
        {
            copy_text(buf, sizeof buf, l.players);
        }
        else if (l.flags & kLookPeople)
        {
            copy_text(buf, sizeof buf, "One face of the game's people of this kind: only the face and hair change.");
        }
        else if (l.flags & kLookFaceOnly)
        {
            copy_text(buf, sizeof buf, "Only the head, face and hair change: this character's skin is the player's own.");
        }
        else if (l.flags & kLookSkinUnsure)
        {
            copy_text(buf, sizeof buf, "The skin may not match this character in the game. You can keep your own skin.");
        }
        else if (l.about[0])
        {
            copy_text(buf, sizeof buf, l.about);
        }
        if (l.npc_only && (l.parts & kPartOutfit))
        {
            char extra[96];
            at = append_uint(extra, extra + sizeof extra, static_cast<unsigned long long>(l.npc_only));
            append_text(at, extra + sizeof extra, l.npc_only == 1 ? " outfit piece is one only NPCs wear." : " outfit pieces are ones only NPCs wear.");
            at = append_text(buf + text_length(buf), buf + sizeof buf, buf[0] ? " " : "");
            append_text(at, buf + sizeof buf, extra);
        }
        if (buf[0])
        {
            draw_text_wrapped(s, Weight::Light, 21.0f, lx, y + 40.0f, rx - lx, 30.0f, buf, with_alpha(kDim, a), 4);
        }
    }

    // Hints
    const Hint hints[] = {{PadGlyph::Triangle, "Search"}, {PadGlyph::Square, "Next Letter"}, {PadGlyph::Cross, "Choose"},
                          {PadGlyph::Circle, b.query[0] ? "Clear Search" : "Back"}};
    if (b.tab != 0)
    {
        hint_bar(s, kPanelX + kPanelW + dx, 1018.0f, hints, 4);
    }
    else
    {
        const Hint h3[] = {hints[0], hints[2], hints[3]};
        hint_bar(s, kPanelX + kPanelW + dx, 1018.0f, h3, 3);
    }

    // The parts sheet
    if (b.sheet && b.count > 0)
    {
        const float st = ease_out_cubic(b.sheet_t);
        set_clip(0, 0, 1920, 1080);
        dim(s, 0.55f * st * alpha);
        const float w = 760.0f;
        const float rows_h = b.sheet_count * 86.0f;
        const float h = 196.0f + rows_h + 110.0f;
        const float x = 960.0f - w * 0.5f, y = 540.0f - h * 0.5f + (1.0f - st) * 24.0f;
        fill_round_rect(s, x, y, w, h, 22.0f, with_alpha(kPanel, st * alpha));
        const LookInfo &l = look_at(b.focus);
        char name[96];
        look_title(b.who, l, name, sizeof name);
        char head[160];
        if (same_text(l.id, "own"))
        {
            copy_text(head, sizeof head, name);
        }
        else
        {
            append_text(append_text(append_text(head, head + sizeof head, name), head + sizeof head, " for "),
                        head + sizeof head, kWho[b.who]);
        }
        draw_text(s, Weight::Light, 34.0f, x + 44.0f, y + 70.0f, head, with_alpha(kText, st * alpha));
        draw_text_wrapped(s, Weight::Light, 21.0f, x + 44.0f, y + 112.0f, w - 88.0f, 28.0f,
                          "Choose what changes. Flan Saves keeps a backup before it saves.", with_alpha(kDim, st * alpha), 2);
        float ry = y + 168.0f;
        for (int i = 0; i < b.sheet_count; ++i)
        {
            char lb[64];
            const char *label = part_label(b.who, b.sheet_rows[i], lb, sizeof lb);
            if (i == b.sheet_focus)
            {
                focus_frame(s, x + 22.0f, ry, w - 44.0f, 78.0f, 0.0f, st * alpha);
            }
            draw_text(s, Weight::Light, 27.0f, x + 46.0f, ry + 49.0f, label, with_alpha(kText, st * alpha));
            toggle(s, x + w - 46.0f, ry + 39.0f, b.knob[i]);
            ry += 86.0f;
            if (i + 1 < b.sheet_count && i != b.sheet_focus && i + 1 != b.sheet_focus)
            {
                divider(s, x + 46.0f, x + w - 46.0f, ry - 4.0f);
            }
        }
        const float bw = 220.0f, bh = 58.0f, by = y + h - 92.0f;
        button(s, x + w - 46.0f - bw * 2.0f - 20.0f, by, bw, bh, "OK", b.sheet_focus == b.sheet_count);
        button(s, x + w - 46.0f - bw, by, bw, bh, "Cancel", b.sheet_focus == b.sheet_count + 1);
        reset_clip(s);
    }
    keyboard_draw(s, b.kb);
}
} // namespace se
