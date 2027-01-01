// ps5ui - a small software UI toolkit that draws in the style of the PS5
// system Settings screens.
//
// Platform-agnostic: it draws into a linear 32-bit pixel buffer and never
// calls console APIs. The console build presents that buffer through
// VideoOut; the host build writes it to an image for side-by-side checks.
//
// Pixel format matches the console's RGBA8 surface: 0xAABBGGRR (R in the
// low byte). Coordinates are 1080p pixels (1920x1080).
//
// Measurements come from the console's own 4K Settings captures
// (Documents/PS5 UI Reference/NOTES.md), halved to 1080p.

#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5ui
{
using u8 = unsigned char;
using u32 = std::uint32_t;

// ---------------------------------------------------------------------------
// Colour and surfaces
// ---------------------------------------------------------------------------

struct Color
{
    u8 r, g, b, a;
};

constexpr Color rgb(int r, int g, int b) { return Color{u8(r), u8(g), u8(b), 255}; }
constexpr Color rgba(int r, int g, int b, int a) { return Color{u8(r), u8(g), u8(b), u8(a)}; }
Color with_alpha(Color c, float alpha);
Color mix(Color a, Color b, float t);

struct Surface
{
    u32 *pixels = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0; // in pixels
};

bool surface_alloc(Surface &surface, int width, int height);
void surface_free(Surface &surface);
void copy_surface(Surface &dst, const Surface &src);

// Clip rectangle for subsequent drawing (inclusive-exclusive).
void set_clip(int x0, int y0, int x1, int y1);
void reset_clip(const Surface &surface);

// ---------------------------------------------------------------------------
// Shapes (anti-aliased, alpha blended)
// ---------------------------------------------------------------------------

void fill_rect(Surface &s, float x, float y, float w, float h, Color c);
void fill_round_rect(Surface &s, float x, float y, float w, float h, float radius, Color c);
void stroke_round_rect(Surface &s, float x, float y, float w, float h, float radius,
                       float thickness, Color c);
// Focus border: thickness t, colour blends from `a` (left/bottom) to `b`
// (top-right), like the faint lavender-pink tint of the Settings focus ring.
void stroke_round_rect_tint(Surface &s, float x, float y, float w, float h, float radius,
                            float thickness, Color a, Color b);
void fill_circle(Surface &s, float cx, float cy, float radius, Color c);
// A circle drawn only inside another circle (avatar silhouettes), anti-aliased on both edges.
void fill_circle_in(Surface &s, float cx, float cy, float radius, float clip_cx, float clip_cy, float clip_r, Color c);
// A circle with a vertical gradient from top to bottom.
void fill_circle_vgrad(Surface &s, float cx, float cy, float radius, Color top, Color bottom);
// An RGB picture (w x h, 3 bytes a pixel) drawn into a circle, scaled with bilinear filtering, anti-aliased edge.
void draw_rgb_circle(Surface &s, const unsigned char *rgb, int w, int h, float cx, float cy, float radius, float alpha);
// Decodes a JPEG of exactly width x height into rgb (width * height * 3 bytes). Uses a fixed 1 MB arena.
bool decode_jpeg(const unsigned char *data, int length, unsigned char *rgb, int width, int height);
// A ring tinted from a (left) to b (right), like the focus frame.
void stroke_circle_tint(Surface &s, float cx, float cy, float radius, float thickness, Color a, Color b);
void stroke_circle(Surface &s, float cx, float cy, float radius, float thickness, Color c);
void draw_line(Surface &s, float x0, float y0, float x1, float y1, float thickness, Color c);
void draw_arc(Surface &s, float cx, float cy, float radius, float thickness, float start,
              float sweep, Color c);
void dim(Surface &s, float amount); // darken the whole clip region (0..1)

// ---------------------------------------------------------------------------
// Background
// ---------------------------------------------------------------------------

// The Settings backdrop: deep navy with a warm spotlight and light rays from
// the top-left and a grey haze along the bottom. Render once and copy.
void render_background(Surface &s);

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------

struct FontImpl;

struct Font
{
    FontImpl *impl = nullptr;
    bool ok() const { return impl != nullptr; }
};

// Takes ownership of `data` (allocated with malloc); returns false and frees
// it if the font cannot be parsed.
bool font_load(Font &font, unsigned char *data, std::size_t size);
// Built-in 5x7 bitmap face, used only when no font file can be read.
Font font_fallback();

enum class Weight
{
    Light,
    Roman,
    Medium,
    Bold
};

// The four SST weights (or fallbacks). Set by the platform layer.
struct FontSet
{
    Font light, roman, medium, bold;
    const Font &get(Weight w) const;
};
FontSet &fonts();

float text_width(Weight w, float size, const char *utf8);
float text_ascent(Weight w, float size);  // baseline to cap top, approx
// Draws `utf8` with its baseline at y. If max_width > 0 the text is cut with
// an ellipsis. Returns the advance width.
float draw_text(Surface &s, Weight w, float size, float x, float y, const char *utf8, Color c,
                float max_width = 0.0f);
float draw_text_right(Surface &s, Weight w, float size, float right, float y, const char *utf8,
                      Color c);
float draw_text_center(Surface &s, Weight w, float size, float cx, float y, const char *utf8,
                       Color c);
// Word-wraps into lines no wider than width; returns the number of lines.
int draw_text_wrapped(Surface &s, Weight w, float size, float x, float y, float width,
                      float line_height, const char *utf8, Color c, int max_lines = 8);
// How many lines draw_text_wrapped would use (words wider than a line break between characters).
int count_wrapped_lines(Weight w, float size, float width, const char *utf8, int max_lines = 8);
// Draws one line no wider than max_width: smaller (down to min_size) when it's too wide, then cut with an ellipsis.
// align: 0 from x, 1 centred on x, 2 ending at x. Returns the width drawn.
float draw_text_fit(Surface &s, Weight w, float size, float min_size, float x, float y, float max_width,
                    const char *utf8, Color c, int align = 0);

// ---------------------------------------------------------------------------
// Motion
// ---------------------------------------------------------------------------

// Exponential approach: moves `value` toward `target` with time constant
// `tau` seconds. Frame-rate independent.
float approach(float value, float target, float dt, float tau);
float ease_out_cubic(float t);
float clamp01(float t);

// ---------------------------------------------------------------------------
// Theme: measured 1080p metrics and colours
// ---------------------------------------------------------------------------

namespace theme
{
// Page title ("Settings", "Accessibility"): SST Roman ~43 px at x=97.
constexpr float kTitleX = 97.0f;
constexpr float kTitleBaseline = 118.0f;
constexpr float kTitleSize = 43.6f;
constexpr Weight kTitleWeight = Weight::Light;
constexpr Weight kLabelWeight = Weight::Light;
constexpr Weight kValueWeight = Weight::Light;
constexpr Weight kDescWeight = Weight::Light;

// Single-column list (Settings top level).
constexpr float kListTop = 184.0f;
constexpr float kListRowPitch = 98.0f;
constexpr float kListIconX = 345.0f;  // icon centre
constexpr float kListLabelX = 397.0f;
constexpr float kListRight = 1600.0f;
constexpr float kListFocusX = 300.0f;
constexpr float kListFocusRight = 1620.0f;

// Two-column page (Accessibility, Storage).
constexpr float kNavTop = 180.0f;
constexpr float kNavPitch = 104.0f;
constexpr float kNavLabelX = 198.0f;
constexpr float kNavFocusX = 166.0f;
constexpr float kNavFocusRight = 564.0f;
constexpr float kNavBaseline = 62.0f; // from row top

constexpr float kPaneTop = 184.0f;
constexpr float kPaneLabelX = 673.0f;
constexpr float kPaneRight = 1732.0f;
constexpr float kPaneFocusX = 650.0f;
constexpr float kPaneFocusRight = 1754.0f;
constexpr float kScrollbarX = 1762.0f;

constexpr float kRowPitch = 98.0f;
constexpr float kRowBaseline = 59.0f;     // label baseline from row top
constexpr float kRowDescExtra = 46.0f;    // extra height when a row shows its description
constexpr float kRowDescBaseline = 102.0f;

constexpr float kLabelSize = 29.6f;
constexpr float kValueSize = 23.5f;
constexpr float kDescSize = 24.0f;
constexpr float kSmallSize = 21.0f;

constexpr float kFocusRadius = 4.0f;
constexpr float kFocusThickness = 2.5f;
constexpr float kDividerThickness = 2.0f;

constexpr float kToggleW = 64.0f;
constexpr float kToggleH = 32.0f;

const Color kText = rgb(255, 255, 255);
const Color kValue = rgb(222, 218, 224);
const Color kDesc = rgb(226, 222, 230);
const Color kDim = rgba(255, 255, 255, 108);
const Color kDisabled = rgb(98, 98, 110);
const Color kDivider = rgba(255, 255, 255, 24);
const Color kFocusFill = rgba(255, 255, 255, 20);
const Color kFocusPressFill = rgba(255, 255, 255, 58);
const Color kFocusA = rgb(196, 198, 232);
const Color kFocusB = rgb(236, 206, 226);
const Color kPanel = rgba(30, 31, 40, 246);
const Color kScrollTrack = rgba(255, 255, 255, 30);
const Color kScrollThumb = rgba(255, 255, 255, 120);
} // namespace theme

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

// Focus ring + fill. `press` (0..1) brightens the fill like the Settings
// "selected" flash.
void focus_frame(Surface &s, float x, float y, float w, float h, float press = 0.0f,
                 float alpha = 1.0f);
void divider(Surface &s, float x0, float x1, float y);
// on: 0..1 animated knob position.
void toggle(Surface &s, float right, float center_y, float on, bool enabled = true);
void scrollbar(Surface &s, float x, float top, float height, float first, float visible,
               float total);
void check_mark(Surface &s, float x, float center_y, float size, Color c);
void chevron_right(Surface &s, float x, float center_y, float size, Color c);
// Primary button: white pill with dark text (focused) or outlined (not).
void button(Surface &s, float x, float y, float w, float h, const char *label, bool focused,
            bool enabled = true);
void spinner(Surface &s, float cx, float cy, float radius, float time);
// Pad glyphs drawn as shapes (no proprietary font needed).
enum class PadGlyph
{
    Cross,
    Circle,
    Square,
    Triangle,
    Options,
    L1,
    R1
};
void pad_glyph(Surface &s, PadGlyph g, float cx, float cy, float size, Color c);
// A D-pad code ("URDL...": U/D/L/R) drawn as small arrows from x; returns the width.
float dpad_sequence(Surface &s, float x, float center_y, const char *code, float size, Color c);
// A row of "glyph label" hints, right-aligned at `right`.
struct Hint
{
    PadGlyph glyph;
    const char *label;
};
void hint_bar(Surface &s, float right, float baseline, const Hint *hints, int count);

// ---------------------------------------------------------------------------
// Sound cues (stand-ins synthesised in code; the platform plays them)
// ---------------------------------------------------------------------------

enum class Cue
{
    Move,       // psfx_focus_move
    Enter,      // psfx_enter
    Back,       // psfx_cancel
    SwitchOn,   // psfx_switch_on
    SwitchOff,  // psfx_switch_off
    Error,      // psfx_error
    OpenMenu,   // psfx_open_option (dropdowns, pickers)
    CloseMenu,  // psfx_close_option
    OpenDialog, // psfx_open_dialog
    Yes,        // psfx_yes_in_dialog
    No,         // psfx_no_in_dialog
    ChangePane, // psfx_change_pane (L1/R1)
    CannotMove, // psfx_cannot_move (end of a list)
    Notify,     // psfx_informative (toast)
    Count
};
constexpr int kCueCount = static_cast<int>(Cue::Count);

// Name of the system sound for a cue as stored (16-byte, NUL-padded field)
// in the console's /system_ex/vsh_asset/Sce.PlayStation.PUI_UI3.rco.
const char *cue_system_name(Cue cue);

// Decodes one PlayStation VAG clip (starting at its "VAGp" header): classic
// PS-ADPCM or HE-VAG (Vita/PS4/PS5, mono or interleaved stereo). Writes
// interleaved stereo int16 and returns the frame count, trailing silence
// trimmed.
int decode_vag(const unsigned char *vag, std::size_t length, std::int16_t *out, int max_frames,
               int *sample_rate);

constexpr int kCueRate = 48000;
// Fallback when the system sounds can't be read: writes interleaved stereo
// int16 samples for `cue`; returns the frame count.
int synth_cue(Cue cue, std::int16_t *out, int max_frames);

} // namespace ps5ui
