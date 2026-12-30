// Catalog browser (see picker_ui.hpp).
#include "picker_ui.hpp"

#include "../../ui/ps5ui_keyboard.hpp"

#include "editor.hpp"
#include "util.hpp"

namespace se
{
namespace
{
using namespace ps5ui;

constexpr float kListX = 97.0f;
constexpr float kListRight = 1180.0f;
constexpr float kListTop = 262.0f;
constexpr float kListBottom = 984.0f;
constexpr float kPitch = 84.0f;
constexpr float kPanelX = 1240.0f;
constexpr float kPanelW = 584.0f;
constexpr float kPanelTop = 172.0f;
constexpr float kPanelBottom = 962.0f;

struct Picker
{
    bool open = false;
    PickerProvider p{};
    void *ctx = nullptr;
    void (*play)(Cue) = nullptr;
    int tab = 0;
    int focus = 0;
    float scroll = 0.0f, scroll_target = 0.0f;
    float t = 0.0f;
    float press = 0.0f;
    float tab_x = 0.0f, tab_w = 0.0f;
    float tab_off = 0.0f, tab_off_target = 0.0f; // the tab strip scrolls when its tabs run past the list
    // Search: the items of the tab whose name holds the query
    Keyboard kb;
    char query[96];
    int map[4096];
    int mapped;
};

Picker k;

void play(Cue c)
{
    if (k.play)
    {
        k.play(c);
    }
}

int tabs() { return k.p.tab_count ? k.p.tab_count(k.ctx) : 1; }
int raw_count() { return k.p.count ? k.p.count(k.ctx, k.tab) : 0; }
int count() { return k.query[0] ? k.mapped : raw_count(); }
// the provider's index of display row i
int src(int i) { return k.query[0] ? k.map[i] : i; }

int lower_c(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool holds(const char *text, const char *q)
{
    for (const char *t = text; *t; ++t)
    {
        const char *a = t, *b = q;
        while (*a && *b && lower_c(static_cast<unsigned char>(*a)) == lower_c(static_cast<unsigned char>(*b)))
        {
            ++a;
            ++b;
        }
        if (!*b)
        {
            return true;
        }
    }
    return false;
}

void refilter()
{
    k.mapped = 0;
    if (!k.query[0])
    {
        return;
    }
    const int n = raw_count();
    for (int i = 0; i < n && k.mapped < static_cast<int>(sizeof k.map / sizeof k.map[0]); ++i)
    {
        if (holds(k.p.label(k.ctx, k.tab, i), k.query))
        {
            k.map[k.mapped++] = i;
        }
    }
}
bool multi() { return k.p.toggle != nullptr; }

int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

float tab_label_x(int i)
{
    float x = kListX + 64.0f;
    for (int q = 0; q < i; ++q)
    {
        x += text_width(Weight::Light, 27.0f, k.p.tab_name(k.ctx, q)) + 54.0f;
    }
    return x;
}

// Keep the focused tab inside the list's width (a long strip, the Wardrobe's nine categories, scrolls).
void follow_tab()
{
    const float x0 = tab_label_x(k.tab);
    const float x1 = x0 + text_width(Weight::Light, 27.0f, k.p.tab_name(k.ctx, k.tab));
    const float lo = kListX + 64.0f, hi = kListRight - 70.0f;
    if (x1 - k.tab_off_target > hi) k.tab_off_target = x1 - hi;
    if (x0 - k.tab_off_target < lo) k.tab_off_target = x0 - lo;
    if (k.tab == 0) k.tab_off_target = 0.0f;
}

// Right stick: move the view by px; the focus stays unless it leaves the view, then takes the nearest visible row.
void scroll_by(float px)
{
    const int n = count();
    const float view = kListBottom - kListTop;
    const float max = n * kPitch - view;
    if (n <= 0 || max <= 0.0f) return;
    float t = k.scroll_target + px;
    t = t < 0.0f ? 0.0f : (t > max ? max : t);
    k.scroll_target = t;
    const float y = k.focus * kPitch;
    if (y >= t - 0.5f && y + kPitch <= t + view + 0.5f) return;
    int f = px > 0.0f ? static_cast<int>((t + kPitch - 0.5f) / kPitch) : static_cast<int>((t + view + 0.5f) / kPitch) - 1;
    k.focus = f < 0 ? 0 : (f >= n ? n - 1 : f);
}

void follow()
{
    const float view = kListBottom - kListTop;
    const float y = k.focus * kPitch;
    if (y < k.scroll_target)
    {
        k.scroll_target = y;
    }
    else if (y + kPitch > k.scroll_target + view)
    {
        k.scroll_target = y + kPitch - view;
    }
}

void fit(const char *text, Weight w, float size, float width, char *out, int cap)
{
    copy_text(out, cap, text ? text : "");
    if (text_width(w, size, out) <= width)
    {
        return;
    }
    int n = static_cast<int>(text_length(out));
    while (n > 1)
    {
        --n;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80)
        {
            --n;
        }
        out[n] = '\0';
        char trial[256];
        append_text(append_text(trial, trial + sizeof trial, out), trial + sizeof trial, "\xE2\x80\xA6");
        if (text_width(w, size, trial) <= width)
        {
            copy_text(out, cap, trial);
            return;
        }
    }
}
} // namespace

void picker_open(const PickerProvider &provider, void *ctx, void (*play_fn)(Cue))
{
    k = Picker{};
    k.open = true;
    k.p = provider;
    k.ctx = ctx;
    k.play = play_fn;
    if (k.p.initial)
    {
        int tab = 0;
        const int at = k.p.initial(k.ctx, &tab);
        if (at >= 0 && tab >= 0 && tab < tabs())
        {
            k.tab = tab;
            k.focus = at < raw_count() ? at : 0;
            follow();
            k.scroll = k.scroll_target;
        }
    }
    if (tabs() > 1)
    {
        k.tab_x = tab_label_x(k.tab);
        k.tab_off = k.tab_off_target = 0.0f;
        k.tab_w = text_width(Weight::Light, 27.0f, k.p.tab_name(k.ctx, k.tab));
        follow_tab();
        k.tab_off = k.tab_off_target;
    }
}

bool picker_is_open() { return k.open; }

void picker_scroll(float px)
{
    if (k.open && !k.kb.open) scroll_by(px);
}

bool picker_input(unsigned p)
{
    if (!k.open)
    {
        return true;
    }
    if (k.kb.open)
    {
        Cue cue = Cue::Count;
        const int r = keyboard_input(k.kb, p, cue);
        if (cue != Cue::Count)
        {
            play(cue);
        }
        if (r == 1)
        {
            copy_text(k.query, sizeof k.query, k.kb.text);
            refilter();
            k.focus = 0;
            k.scroll = k.scroll_target = 0.0f;
        }
        return false;
    }
    if (p & kBtnTriangle)
    {
        keyboard_open(k.kb, "Search", k.query, false, 40);
        play(Cue::OpenDialog);
        return false;
    }
    if ((p & kBtnCircle) && k.query[0])
    {
        k.query[0] = '\0';          // Circle first clears the search, then leaves
        k.focus = 0;
        k.scroll = k.scroll_target = 0.0f;
        play(Cue::Back);
        return false;
    }
    if (p & kBtnCircle)
    {
        k.open = false;
        play(Cue::CloseMenu);
        return true;
    }
    if ((p & (kBtnL1 | kBtnR1)) && tabs() > 1)
    {
        k.tab = (p & kBtnL1) ? (k.tab + tabs() - 1) % tabs() : (k.tab + 1) % tabs();
        follow_tab();
        refilter();
        k.focus = 0;
        k.scroll = k.scroll_target = 0.0f;
        play(Cue::ChangePane);
        return false;
    }
    const int n = count();
    if (!n)
    {
        return false;
    }
    int f = k.focus;
    if (p & kBtnUp)
    {
        f = f > 0 ? f - 1 : f;
    }
    else if (p & kBtnDown)
    {
        f = f + 1 < n ? f + 1 : f;
    }
    else if (p & kBtnLeft)
    {
        f = f - 8 > 0 ? f - 8 : 0;   // a page up
    }
    else if (p & kBtnRight)
    {
        f = f + 8 < n ? f + 8 : n - 1;
    }
    else if (p & kBtnSquare)
    {
        const int c0 = lower(static_cast<unsigned char>(k.p.label(k.ctx, k.tab, src(k.focus))[0]));
        f = 0;
        for (int i = k.focus + 1; i < n; ++i)
        {
            if (lower(static_cast<unsigned char>(k.p.label(k.ctx, k.tab, src(i))[0])) != c0)
            {
                f = i;
                break;
            }
        }
        k.focus = f;
        follow();
        play(Cue::ChangePane);
        return false;
    }
    else if (p & kBtnCross)
    {
        k.press = 1.0f;
        if (multi())
        {
            if (k.p.enabled && !k.p.enabled(k.ctx, k.tab, src(k.focus)))
            {
                play(Cue::Error);
                return false;
            }
            k.p.toggle(k.ctx, k.tab, src(k.focus));
            play(k.p.on(k.ctx, k.tab, src(k.focus)) ? Cue::SwitchOn : Cue::SwitchOff);
            return false;
        }
        if (k.p.pick && k.p.pick(k.ctx, k.tab, src(k.focus)))
        {
            k.open = false;
            play(Cue::Enter);
            return true;
        }
        play(Cue::Enter);
        return false;
    }
    if (p & (kBtnUp | kBtnDown | kBtnLeft | kBtnRight))
    {
        if (f != k.focus)
        {
            k.focus = f;
            follow();
            play(Cue::Move);
        }
        else
        {
            play(Cue::CannotMove);
        }
    }
    return false;
}

void picker_update(float dt)
{
    if (!k.open)
    {
        return;
    }
    k.t = clamp01(k.t + dt / 0.22f);
    k.scroll = approach(k.scroll, k.scroll_target, dt, 0.07f);
    k.press = approach(k.press, 0.0f, dt, 0.12f);
    keyboard_update(k.kb, dt);
    if (tabs() > 1)
    {
        k.tab_off = approach(k.tab_off, k.tab_off_target, dt, 0.06f);
        k.tab_x = approach(k.tab_x, tab_label_x(k.tab), dt, 0.06f);
        k.tab_w = approach(k.tab_w, text_width(Weight::Light, 27.0f, k.p.tab_name(k.ctx, k.tab)), dt, 0.06f);
    }
}

void picker_draw(Surface &s)
{
    using namespace theme;
    if (!k.open)
    {
        return;
    }
    const float a = ease_out_cubic(k.t);
    const int n = count();
    const float tw = draw_text(s, kTitleWeight, kTitleSize, kTitleX, kTitleBaseline, k.p.title(k.ctx), with_alpha(kText, a));
    char cap[160];
    char *at = append_uint(cap, cap + sizeof cap, static_cast<unsigned long long>(n));
    at = append_text(at, cap + sizeof cap, n == 1 ? " item" : " items");
    if (k.query[0])
    {
        at = append_text(at, cap + sizeof cap, " matching \u201c");
        at = append_text(at, cap + sizeof cap, k.query);
        append_text(at, cap + sizeof cap, "\u201d");
    }
    draw_text(s, Weight::Light, 30.0f, kTitleX + tw + 26.0f, kTitleBaseline, cap, with_alpha(kDim, a));

    float list_top = kListTop;
    if (tabs() > 1)
    {
        const float base = 214.0f;
        pad_glyph(s, PadGlyph::L1, kListX + 20.0f, base - 9.0f, 26.0f, with_alpha(kValue, a * 0.9f));
        const float off = k.tab_off;
        const float strip_end = tab_label_x(tabs()) - 54.0f - off;
        const bool scrolls = tab_label_x(tabs()) - 54.0f > kListRight - 70.0f;
        set_clip(static_cast<int>(kListX + 56.0f), 0, static_cast<int>(kListRight - 56.0f), s.height);
        for (int i = 0; i < tabs(); ++i)
        {
            draw_text(s, Weight::Light, 27.0f, tab_label_x(i) - off, base, k.p.tab_name(k.ctx, i), with_alpha(i == k.tab ? kText : kDim, a));
        }
        fill_round_rect(s, k.tab_x - off, base + 14.0f, k.tab_w, 3.0f, 1.5f, with_alpha(kText, a));
        reset_clip(s);
        pad_glyph(s, PadGlyph::R1, scrolls ? kListRight - 44.0f : strip_end + 46.0f, base - 9.0f, 26.0f, with_alpha(kValue, a * 0.9f));
        divider(s, kListX, kListRight, base + 30.0f);
    }
    else
    {
        list_top = 184.0f;
    }

    // rows
    set_clip(0, static_cast<int>(list_top - 4.0f), 1920, static_cast<int>(kListBottom + 4.0f));
    const int first = static_cast<int>(k.scroll / kPitch);
    const int shown = static_cast<int>((kListBottom - list_top) / kPitch) + 2;
    for (int i = first; i < n && i < first + shown; ++i)
    {
        const float top = list_top + i * kPitch - k.scroll;
        const bool focused = i == k.focus;
        const bool en = !k.p.enabled || k.p.enabled(k.ctx, k.tab, src(i));
        if (focused)
        {
            focus_frame(s, kListX - 23.0f, top, kListRight - kListX + 46.0f, kPitch - 4.0f, k.press, a);
        }
        char label[160];
        const float right = multi() ? kListRight - 90.0f : kListRight;
        const char *val = k.p.value ? k.p.value(k.ctx, k.tab, src(i)) : "";
        const float vw = val && val[0] ? text_width(Weight::Light, 22.0f, val) + 30.0f : 0.0f;
        fit(k.p.label(k.ctx, k.tab, src(i)), Weight::Light, 27.0f, right - kListX - vw, label, sizeof label);
        draw_text(s, Weight::Light, 27.0f, kListX, top + 52.0f, label, with_alpha(en ? kText : kDisabled, a));
        if (val && val[0])
        {
            draw_text_right(s, Weight::Light, 22.0f, right, top + 52.0f, val, with_alpha(en ? kValue : kDisabled, a));
        }
        if (multi())
        {
            toggle(s, kListRight, top + 40.0f, k.p.on(k.ctx, k.tab, src(i)) ? 1.0f : 0.0f, en);
        }
        if (!focused && i + 1 != k.focus && i + 1 < n)
        {
            divider(s, kListX, kListRight, top + kPitch - 2.0f);
        }
    }
    reset_clip(s);
    if (n * kPitch > kListBottom - list_top)
    {
        scrollbar(s, kListRight + 34.0f, list_top, kListBottom - list_top, k.scroll / kPitch, (kListBottom - list_top) / kPitch,
                  static_cast<float>(n));
    }
    if (!n)
    {
        draw_text(s, Weight::Light, 27.0f, kListX, list_top + 60.0f, "Nothing here.", with_alpha(kDim, a));
    }

    // details
    if (n && k.p.details)
    {
        char title[128] = {0};
        char lines[6][96] = {{0}};
        int nl = 0;
        char note[320] = {0};
        k.p.details(k.ctx, k.tab, src(k.focus), title, sizeof title, lines, &nl, note, sizeof note);
        fill_round_rect(s, kPanelX, kPanelTop, kPanelW, kPanelBottom - kPanelTop, 18.0f, with_alpha(rgba(255, 255, 255, 12), a));
        float y = kPanelTop + 70.0f;
        int pw = 0, ph = 0;
        const float art = k.p.art ? k.p.art(k.ctx, k.tab, src(k.focus), s, kPanelX + 12.0f, kPanelTop + 12.0f, kPanelW - 24.0f, a) : 0.0f;
        const unsigned char *pic = !art && k.p.picture ? k.p.picture(k.ctx, k.tab, src(k.focus), &pw, &ph) : nullptr;
        if (art > 0.0f)
        {
            y = kPanelTop + 12.0f + art + 48.0f;
        }
        else if (pic)
        {
            draw_rgb_circle(s, pic, pw, ph, kPanelX + kPanelW * 0.5f, kPanelTop + 150.0f, 112.0f, a);
            y = kPanelTop + 322.0f;
        }
        char shown[128];
        fit(title, Weight::Light, 34.0f, kPanelW - 60.0f, shown, sizeof shown);
        draw_text_center(s, Weight::Light, 34.0f, kPanelX + kPanelW * 0.5f, y, shown, with_alpha(kText, a));
        y += 40.0f;
        const float lx = kPanelX + 36.0f, rx = kPanelX + kPanelW - 36.0f;
        for (int i = 0; i < nl && i < 6; ++i)
        {
            char label[96];
            copy_text(label, sizeof label, lines[i]);
            char *bar = label;
            while (*bar && *bar != '|')
            {
                ++bar;
            }
            const char *value = "";
            if (*bar)
            {
                *bar = '\0';
                value = bar + 1;
            }
            draw_text(s, Weight::Light, 24.0f, lx, y + 34.0f, label, with_alpha(kText, a));
            char v[96];
            fit(value, Weight::Light, 21.0f, 280.0f, v, sizeof v);
            draw_text_right(s, Weight::Light, 21.0f, rx, y + 34.0f, v, with_alpha(kValue, a));
            y += 54.0f;
            if (i + 1 < nl)
            {
                divider(s, lx, rx, y);
            }
        }
        if (note[0])
        {
            draw_text_wrapped(s, Weight::Light, 21.0f, lx, y + 40.0f, rx - lx, 30.0f, note, with_alpha(kDim, a), 6);
        }
    }

    // footer and hints
    char foot[128] = {0};
    if (k.p.footer)
    {
        k.p.footer(k.ctx, foot, sizeof foot);
    }
    if (foot[0])
    {
        draw_text(s, Weight::Light, 22.0f, kListX, 1018.0f, foot, with_alpha(kValue, a));
    }
    const Hint many[] = {{PadGlyph::Triangle, "Search"}, {PadGlyph::Square, "Next Letter"},
                         {PadGlyph::Cross, multi() ? "Select" : "Choose"}, {PadGlyph::Circle, k.query[0] ? "Clear Search" : "Back"}};
    const bool long_list = n > 30;
    if (long_list)
    {
        hint_bar(s, kPanelX + kPanelW, 1018.0f, many, 4);
    }
    else
    {
        const Hint short_hints[] = {many[0], many[2], many[3]};
        hint_bar(s, kPanelX + kPanelW, 1018.0f, short_hints, 3);
    }
    keyboard_draw(s, k.kb);
}
} // namespace se
