// On-screen keyboard (see ps5ui_keyboard.hpp).
#include "ps5ui_keyboard.hpp"

#include <cstring>

namespace ps5ui
{
namespace
{
// The pad bits Flan Saves and the harness use (editor.hpp kBtn*).
constexpr unsigned kUp = 0x0010, kRight = 0x0020, kDown = 0x0040, kLeft = 0x0080, kL2 = 0x0100, kR2 = 0x0200;
constexpr unsigned kTriangle = 0x1000, kCircle = 0x2000, kCross = 0x4000, kSquare = 0x8000, kOptions = 0x0008;

const char *const kAlpha[4] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm,.-"};
const char *const kDigits[4] = {"123", "456", "789", "-0."};
// the bottom row: special keys
enum Special
{
    Caps,
    Space,
    Delete,
    Done,
    SpecialCount
};
const char *const kSpecialLabel[SpecialCount] = {"Caps", "Space", "Delete", "Done"};

int cols_in(const Keyboard &k, int row)
{
    if (row == 4)
    {
        return k.numeric ? 2 : SpecialCount; // numeric: Delete, Done
    }
    return static_cast<int>(std::strlen(k.numeric ? kDigits[row] : kAlpha[row]));
}

Special special_at(const Keyboard &k, int col)
{
    if (k.numeric)
    {
        return col == 0 ? Delete : Done;
    }
    return static_cast<Special>(col);
}

void type_char(Keyboard &k, char c)
{
    if (k.length >= k.max_length || k.length + 1 >= static_cast<int>(sizeof k.text))
    {
        return;
    }
    if (k.caps && c >= 'a' && c <= 'z')
    {
        c = static_cast<char>(c - 32);
    }
    k.text[k.length++] = c;
    k.text[k.length] = '\0';
}

void delete_char(Keyboard &k)
{
    if (k.length > 0)
    {
        k.text[--k.length] = '\0';
    }
}
} // namespace

void keyboard_open(Keyboard &k, const char *title, const char *initial, bool numeric, int max_length)
{
    k = Keyboard{};
    k.open = true;
    k.numeric = numeric;
    k.max_length = max_length > 0 && max_length < static_cast<int>(sizeof k.text) ? max_length : static_cast<int>(sizeof k.text) - 1;
    std::strncpy(k.title, title ? title : "", sizeof k.title - 1);
    if (initial)
    {
        std::strncpy(k.text, initial, sizeof k.text - 1);
        k.length = static_cast<int>(std::strlen(k.text));
    }
    k.row = numeric ? 0 : 1;
}

int keyboard_input(Keyboard &k, unsigned p, Cue &cue)
{
    cue = Cue::Count;
    if (!k.open)
    {
        return 0;
    }
    if (p & kCircle)
    {
        k.open = false;
        cue = Cue::Back;
        return -1;
    }
    if (p & (kR2 | kOptions))
    {
        k.open = false;
        cue = Cue::Yes;
        return 1;
    }
    if (p & kSquare)
    {
        delete_char(k);
        cue = Cue::Move;
        return 0;
    }
    if ((p & kTriangle) && !k.numeric)
    {
        type_char(k, ' ');
        cue = Cue::Move;
        return 0;
    }
    if ((p & kL2) && !k.numeric)
    {
        k.caps = !k.caps;
        cue = k.caps ? Cue::SwitchOn : Cue::SwitchOff;
        return 0;
    }
    const int rows = 5;
    if (p & (kUp | kDown | kLeft | kRight))
    {
        int r = k.row, c = k.col;
        if (p & kUp)
        {
            r = (r + rows - 1) % rows;
        }
        else if (p & kDown)
        {
            r = (r + 1) % rows;
        }
        else if (p & kLeft)
        {
            c = (c + cols_in(k, r) - 1) % cols_in(k, r);
        }
        else
        {
            c = (c + 1) % cols_in(k, r);
        }
        if (r != k.row)
        {
            // keep roughly the same horizontal place between rows of different widths
            const float frac = (k.col + 0.5f) / cols_in(k, k.row);
            c = static_cast<int>(frac * cols_in(k, r));
            if (c >= cols_in(k, r))
            {
                c = cols_in(k, r) - 1;
            }
        }
        k.row = r;
        k.col = c;
        cue = Cue::Move;
        return 0;
    }
    if (p & kCross)
    {
        if (k.row < 4)
        {
            type_char(k, (k.numeric ? kDigits[k.row] : kAlpha[k.row])[k.col]);
            cue = Cue::Enter;
            return 0;
        }
        switch (special_at(k, k.col))
        {
        case Caps:
            k.caps = !k.caps;
            cue = k.caps ? Cue::SwitchOn : Cue::SwitchOff;
            return 0;
        case Space:
            type_char(k, ' ');
            cue = Cue::Enter;
            return 0;
        case Delete:
            delete_char(k);
            cue = Cue::Enter;
            return 0;
        default:
            k.open = false;
            cue = Cue::Yes;
            return 1;
        }
    }
    return 0;
}

void keyboard_update(Keyboard &k, float dt)
{
    k.t = k.open ? clamp01(k.t + dt / 0.18f) : 0.0f;
}

void keyboard_draw(Surface &s, const Keyboard &k)
{
    using namespace theme;
    if (!k.open)
    {
        return;
    }
    const float a = ease_out_cubic(k.t);
    reset_clip(s);
    dim(s, 0.45f * a);
    const float key = k.numeric ? 120.0f : 96.0f, gap = 12.0f, kh = 74.0f;
    const int widest = k.numeric ? 3 : 10;
    const float kw_total = widest * key + (widest - 1) * gap;
    const float pw = kw_total + 96.0f;
    const float ph = 150.0f + 5 * (kh + gap) + 70.0f;
    const float px = 960.0f - pw * 0.5f, py = 1080.0f - ph - 40.0f + (1.0f - a) * 40.0f;
    fill_round_rect(s, px, py, pw, ph, 24.0f, with_alpha(kPanel, a));
    draw_text(s, Weight::Light, 24.0f, px + 48.0f, py + 50.0f, k.title, with_alpha(kDim, a));
    // the text field, with a caret
    fill_round_rect(s, px + 48.0f, py + 66.0f, pw - 96.0f, 60.0f, 8.0f, with_alpha(rgba(255, 255, 255, 18), a));
    const float tx = px + 66.0f;
    // Longer than the field: show the end, where the caret is, after an ellipsis.
    const float room = pw - 140.0f;
    const char *shown = k.text;
    float w = 0.0f;
    if (text_width(Weight::Light, 30.0f, shown) > room)
    {
        const float dots = text_width(Weight::Light, 30.0f, "\xE2\x80\xA6");
        while (*shown && text_width(Weight::Light, 30.0f, shown) > room - dots)
        {
            ++shown;
            while ((static_cast<unsigned char>(*shown) & 0xC0) == 0x80) ++shown;
        }
        draw_text(s, Weight::Light, 30.0f, tx, py + 107.0f, "\xE2\x80\xA6", with_alpha(kText, a));
        w = dots + draw_text(s, Weight::Light, 30.0f, tx + dots, py + 107.0f, shown, with_alpha(kText, a), room - dots);
    }
    else
    {
        w = draw_text(s, Weight::Light, 30.0f, tx, py + 107.0f, shown, with_alpha(kText, a), room);
    }
    fill_rect(s, tx + w + 3.0f, py + 80.0f, 2.0f, 34.0f, with_alpha(kText, a));
    float y = py + 150.0f;
    for (int r = 0; r < 5; ++r)
    {
        const int n = cols_in(k, r);
        float x;
        if (r < 4)
        {
            x = 960.0f - (n * key + (n - 1) * gap) * 0.5f;
            for (int c = 0; c < n; ++c)
            {
                const bool f = r == k.row && c == k.col;
                fill_round_rect(s, x, y, key, kh, 10.0f, with_alpha(f ? rgb(238, 236, 240) : rgba(255, 255, 255, 26), a));
                char label[2] = {(k.numeric ? kDigits[r] : kAlpha[r])[c], 0};
                if (k.caps && label[0] >= 'a' && label[0] <= 'z')
                {
                    label[0] = static_cast<char>(label[0] - 32);
                }
                draw_text_center(s, Weight::Roman, 30.0f, x + key * 0.5f, y + kh * 0.5f + 11.0f, label,
                                 with_alpha(f ? rgb(20, 20, 28) : kText, a));
                x += key + gap;
            }
        }
        else
        {
            // specials share the row: Space takes the room left over
            const float total = kw_total;
            const float small = k.numeric ? (total - gap) * 0.5f : 1.6f * key;
            const float space = total - 3.0f * small - 3.0f * gap;
            x = 960.0f - total * 0.5f;
            for (int c = 0; c < n; ++c)
            {
                const Special sp = special_at(k, c);
                const float wk = (!k.numeric && sp == Space) ? space : small;
                const bool f = r == k.row && c == k.col;
                const bool lit = sp == Caps && k.caps;
                fill_round_rect(s, x, y, wk, kh, 10.0f,
                                with_alpha(f ? rgb(238, 236, 240) : (lit ? rgba(255, 255, 255, 70) : rgba(255, 255, 255, 26)), a));
                draw_text_center(s, Weight::Roman, 24.0f, x + wk * 0.5f, y + kh * 0.5f + 9.0f, kSpecialLabel[sp],
                                 with_alpha(f ? rgb(20, 20, 28) : kText, a));
                x += wk + gap;
            }
        }
        y += kh + gap;
    }
    const Hint hints[] = {{PadGlyph::Square, "Delete"}, {PadGlyph::Triangle, "Space"}, {PadGlyph::Circle, "Cancel"}};
    hint_bar(s, px + pw - 48.0f, py + ph - 26.0f, k.numeric ? hints + 0 : hints, k.numeric ? 1 : 3);
    draw_text(s, Weight::Roman, 21.0f, px + 48.0f, py + ph - 26.0f, "R2  Done", with_alpha(kValue, a));
}
} // namespace ps5ui
