// ps5ui implementation. See ps5ui.hpp.
//
// Freestanding on purpose: the console app links only malloc/free from its
// libc module, so this file carries its own small math and string helpers.

#include "ps5ui.hpp"

extern "C"
{
    void *malloc(std::size_t size);
    void free(void *address);
}

// ---------------------------------------------------------------------------
// Small math library
// ---------------------------------------------------------------------------

namespace ps5ui
{
namespace m
{
constexpr float kPi = 3.14159265358979f;

inline float sqrt(float x)
{
    if (x <= 0.0f)
    {
        return 0.0f;
    }
#if defined(__x86_64__)
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
#else
    return __builtin_sqrtf(x);
#endif
}

inline float abs(float x) { return x < 0.0f ? -x : x; }
inline float min(float a, float b) { return a < b ? a : b; }
inline float max(float a, float b) { return a > b ? a : b; }
inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline float clamp(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline int clampi(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }

inline float floor(float x)
{
    const int i = static_cast<int>(x);
    return static_cast<float>(x < static_cast<float>(i) ? i - 1 : i);
}

inline float ceil(float x)
{
    const int i = static_cast<int>(x);
    return static_cast<float>(x > static_cast<float>(i) ? i + 1 : i);
}

// sin on [-pi, pi] with a 7th-order odd polynomial; good to ~1e-4.
inline float sin(float x)
{
    const float two_pi = 2.0f * kPi;
    x = x - two_pi * floor((x + kPi) / two_pi);
    // fold to [-pi/2, pi/2]
    if (x > kPi * 0.5f)
    {
        x = kPi - x;
    }
    else if (x < -kPi * 0.5f)
    {
        x = -kPi - x;
    }
    const float x2 = x * x;
    return x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f)));
}

inline float cos(float x) { return sin(x + kPi * 0.5f); }

inline float atan(float x)
{
    // atan for |x| <= 1, extended by symmetry.
    bool invert = false;
    if (abs(x) > 1.0f)
    {
        x = 1.0f / x;
        invert = true;
    }
    const float x2 = x * x;
    float r = x * (0.99997726f + x2 * (-0.33262347f + x2 * (0.19354346f +
              x2 * (-0.11643287f + x2 * (0.05265332f + x2 * -0.01172120f)))));
    if (invert)
    {
        r = (x > 0.0f ? kPi * 0.5f : -kPi * 0.5f) - r;
    }
    return r;
}

inline float atan2(float y, float x)
{
    if (x > 0.0f)
    {
        return atan(y / x);
    }
    if (x < 0.0f)
    {
        return atan(y / x) + (y >= 0.0f ? kPi : -kPi);
    }
    return y > 0.0f ? kPi * 0.5f : (y < 0.0f ? -kPi * 0.5f : 0.0f);
}

// 2^x via integer/fraction split.
inline float exp2(float x)
{
    if (x < -126.0f)
    {
        return 0.0f;
    }
    if (x > 127.0f)
    {
        x = 127.0f;
    }
    const float fi = floor(x);
    const float f = x - fi;
    const float p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * 0.0096181f)));
    union
    {
        std::uint32_t u;
        float f;
    } bits;
    bits.u = static_cast<std::uint32_t>(static_cast<int>(fi) + 127) << 23;
    return bits.f * p;
}

inline float exp(float x) { return exp2(x * 1.44269504f); }

inline float log2(float x)
{
    if (x <= 0.0f)
    {
        return -126.0f;
    }
    union
    {
        float f;
        std::uint32_t u;
    } bits;
    bits.f = x;
    const float e = static_cast<float>(static_cast<int>((bits.u >> 23) & 0xff) - 127);
    bits.u = (bits.u & 0x007fffffu) | 0x3f800000u;
    const float m1 = bits.f - 1.0f; // [0,1)
    return e + m1 * (1.4425449f + m1 * (-0.7181452f + m1 * (0.4575485f + m1 * -0.1836529f)));
}

inline float pow(float x, float y) { return x <= 0.0f ? 0.0f : exp2(y * log2(x)); }

inline float fmod(float x, float y) { return y == 0.0f ? 0.0f : x - y * floor(x / y); }

inline float acos(float x)
{
    x = clamp(x, -1.0f, 1.0f);
    return kPi * 0.5f - atan(x / sqrt(m::max(1e-12f, 1.0f - x * x)));
}

void *memcpy_impl(void *dst, const void *src, std::size_t n)
{
    auto *d = static_cast<unsigned char *>(dst);
    const auto *s = static_cast<const unsigned char *>(src);
    for (std::size_t i = 0; i < n; ++i)
    {
        d[i] = s[i];
    }
    return dst;
}

void *memset_impl(void *dst, int value, std::size_t n)
{
    auto *d = static_cast<unsigned char *>(dst);
    for (std::size_t i = 0; i < n; ++i)
    {
        d[i] = static_cast<unsigned char>(value);
    }
    return dst;
}

std::size_t strlen_impl(const char *s)
{
    std::size_t n = 0;
    while (s[n])
    {
        ++n;
    }
    return n;
}
} // namespace m
} // namespace ps5ui

// ---------------------------------------------------------------------------
// stb_truetype (public domain / MIT), configured to use the helpers above.
// ---------------------------------------------------------------------------

#define STBTT_ifloor(x) (static_cast<int>(ps5ui::m::floor(static_cast<float>(x))))
#define STBTT_iceil(x) (static_cast<int>(ps5ui::m::ceil(static_cast<float>(x))))
#define STBTT_sqrt(x) (ps5ui::m::sqrt(static_cast<float>(x)))
#define STBTT_pow(x, y) (ps5ui::m::pow(static_cast<float>(x), static_cast<float>(y)))
#define STBTT_fmod(x, y) (ps5ui::m::fmod(static_cast<float>(x), static_cast<float>(y)))
#define STBTT_cos(x) (ps5ui::m::cos(static_cast<float>(x)))
#define STBTT_acos(x) (ps5ui::m::acos(static_cast<float>(x)))
#define STBTT_fabs(x) (ps5ui::m::abs(static_cast<float>(x)))
#define STBTT_malloc(x, u) ((void)(u), malloc(x))
#define STBTT_free(x, u) ((void)(u), free(x))
#define STBTT_assert(x) ((void)0)
#define STBTT_strlen(x) (ps5ui::m::strlen_impl(x))
#define STBTT_memcpy ps5ui::m::memcpy_impl
#define STBTT_memset ps5ui::m::memset_impl
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wcast-qual"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "third_party/stb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace ps5ui
{
// ---------------------------------------------------------------------------
// Colour and surfaces
// ---------------------------------------------------------------------------

namespace
{
int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = 1920, g_clip_y1 = 1080;

inline u32 pack(Color c) { return u32(c.r) | (u32(c.g) << 8) | (u32(c.b) << 16) | (u32(c.a) << 24); }

// Blend colour c with coverage cov (0..255) into pixel p.
inline void blend(u32 &p, Color c, unsigned cov)
{
    const unsigned a = (unsigned(c.a) * cov + 127u) / 255u;
    if (a == 0)
    {
        return;
    }
    if (a >= 255)
    {
        p = u32(c.r) | (u32(c.g) << 8) | (u32(c.b) << 16) | 0xff000000u;
        return;
    }
    const unsigned ia = 255u - a;
    const unsigned r = (unsigned(c.r) * a + (p & 0xffu) * ia + 127u) / 255u;
    const unsigned g = (unsigned(c.g) * a + ((p >> 8) & 0xffu) * ia + 127u) / 255u;
    const unsigned b = (unsigned(c.b) * a + ((p >> 16) & 0xffu) * ia + 127u) / 255u;
    p = r | (g << 8) | (b << 16) | 0xff000000u;
}

[[maybe_unused]] inline void plot(Surface &s, int x, int y, Color c, unsigned cov)
{
    if (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1 || x >= s.width ||
        y >= s.height || x < 0 || y < 0)
    {
        return;
    }
    blend(s.pixels[y * s.stride + x], c, cov);
}

inline unsigned cov_from(float coverage)
{
    if (coverage <= 0.0f)
    {
        return 0;
    }
    if (coverage >= 1.0f)
    {
        return 255;
    }
    return static_cast<unsigned>(coverage * 255.0f + 0.5f);
}

struct Box
{
    int x0, y0, x1, y1;
};

Box clip_box(const Surface &s, float x0, float y0, float x1, float y1)
{
    Box b{static_cast<int>(m::floor(x0)), static_cast<int>(m::floor(y0)),
          static_cast<int>(m::ceil(x1)), static_cast<int>(m::ceil(y1))};
    b.x0 = m::imax(b.x0, m::imax(g_clip_x0, 0));
    b.y0 = m::imax(b.y0, m::imax(g_clip_y0, 0));
    b.x1 = m::imin(b.x1, m::imin(g_clip_x1, s.width));
    b.y1 = m::imin(b.y1, m::imin(g_clip_y1, s.height));
    return b;
}

// Signed distance from (px,py) to a rounded rectangle centred at (cx,cy).
inline float round_rect_sdf(float px, float py, float cx, float cy, float hw, float hh, float r)
{
    const float qx = m::abs(px - cx) - (hw - r);
    const float qy = m::abs(py - cy) - (hh - r);
    if (qx <= 0.0f && qy <= 0.0f)
    {
        return m::max(qx, qy) - r;
    }
    if (qx <= 0.0f)
    {
        return qy - r;
    }
    if (qy <= 0.0f)
    {
        return qx - r;
    }
    return m::sqrt(qx * qx + qy * qy) - r;
}
} // namespace

Color with_alpha(Color c, float alpha)
{
    c.a = static_cast<u8>(m::clamp(static_cast<float>(c.a) * alpha, 0.0f, 255.0f));
    return c;
}

Color mix(Color a, Color b, float t)
{
    t = m::clamp(t, 0.0f, 1.0f);
    auto lerp = [t](u8 x, u8 y) { return static_cast<u8>(x + (static_cast<float>(y) - x) * t + 0.5f); };
    return Color{lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lerp(a.a, b.a)};
}

bool surface_alloc(Surface &surface, int width, int height)
{
    surface.pixels = static_cast<u32 *>(malloc(static_cast<std::size_t>(width) * height * 4));
    if (!surface.pixels)
    {
        return false;
    }
    surface.width = width;
    surface.height = height;
    surface.stride = width;
    return true;
}

void surface_free(Surface &surface)
{
    free(surface.pixels);
    surface.pixels = nullptr;
}

#ifdef PS5UI_CHECK
// host-only layout check: every frame records the filled panels and each run of text, so a screenshot can report text that
// runs outside the box it starts in, off the screen, or gets cut short
namespace check
{
struct Rect { float x0, y0, x1, y1; int order; };
struct Run { float x0, y0, x1, y1; int order, kind; char text[120]; };   // kind: 0 drawn, 1 cut with an ellipsis, 2 a wrapped
                                                                          // paragraph cut short
Rect g_rects[8192];
Run g_runs[8192];
int g_nr = 0, g_nrun = 0, g_order = 0, g_in_wrap = 0;
void begin() { g_nr = g_nrun = g_order = 0; }
// prints the runs of text that leave the panel they start in (or the screen), and the ones cut short; returns their count
int report(const char *label)
{
    int bad = 0;
    for (int i = 0; i < g_nrun; ++i)
    {
        const Run &t = g_runs[i];
        bool dup = false;
        for (int j = 0; j < i && !dup; ++j) dup = g_runs[j].kind == t.kind && __builtin_strcmp(g_runs[j].text, t.text) == 0;
        if (dup) continue;
        const float px = t.x0 + 2.0f, py = (t.y0 + t.y1) * 0.5f;
        const Rect *in = nullptr;
        for (int k = 0; k < g_nr; ++k)
        {
            const Rect &r = g_rects[k];
            if (r.order > t.order || px < r.x0 || px > r.x1 || py < r.y0 || py > r.y1) continue;
            if (!in || (r.x1 - r.x0) * (r.y1 - r.y0) < (in->x1 - in->x0) * (in->y1 - in->y0)) in = &r;
        }
        const float bx0 = in ? in->x0 : 0.0f, bx1 = in ? in->x1 : 1920.0f, by0 = in ? in->y0 : 0.0f, by1 = in ? in->y1 : 1080.0f;
        const bool out = t.x1 > bx1 + 1.0f || t.x0 < bx0 - 1.0f || t.y0 < by0 - 3.0f || t.y1 > by1 + 3.0f;
        if (!out && t.kind == 0) continue;
        __builtin_printf("%s\t%s\t%.0f,%.0f-%.0f,%.0f\tbox %.0f,%.0f-%.0f,%.0f\t%s\n", label,
                    out ? "OUTSIDE" : t.kind == 2 ? "PARAGRAPH-CUT" : "CUT", t.x0, t.y0, t.x1, t.y1, bx0, by0, bx1, by1, t.text);
        ++bad;
    }
    return bad;
}
void rect(float x, float y, float w, float h, Color c)
{
    if (c.a < 200 || w < 60.0f || h < 40.0f || g_nr >= 8192) return;
    g_rects[g_nr++] = Rect{x, y, x + w, y + h, g_order++};
}
void run(float x0, float y0, float x1, float y1, const char *t, int kind)
{
    if (g_nrun >= 8192) return;
    Run &r = g_runs[g_nrun++];
    r = Run{x0, y0, x1, y1, g_order++, kind, {0}};
    int i = 0;
    for (; t && t[i] && i < 119; ++i) r.text[i] = t[i];
    r.text[i] = 0;
}
}
#endif

void copy_surface(Surface &dst, const Surface &src)
{
#ifdef PS5UI_CHECK
    if (dst.width >= 1920) check::begin();
#endif
    const int h = m::imin(dst.height, src.height);
    const int w = m::imin(dst.width, src.width);
    for (int y = 0; y < h; ++y)
    {
        u32 *d = dst.pixels + y * dst.stride;
        const u32 *s = src.pixels + y * src.stride;
        for (int x = 0; x < w; ++x)
        {
            d[x] = s[x];
        }
    }
}

void set_clip(int x0, int y0, int x1, int y1)
{
    g_clip_x0 = x0;
    g_clip_y0 = y0;
    g_clip_x1 = x1;
    g_clip_y1 = y1;
}

void reset_clip(const Surface &surface) { set_clip(0, 0, surface.width, surface.height); }

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------

void fill_rect(Surface &s, float x, float y, float w, float h, Color c)
{
    if (w <= 0.0f || h <= 0.0f)
    {
        return;
    }
    const Box b = clip_box(s, x, y, x + w, y + h);
    for (int py = b.y0; py < b.y1; ++py)
    {
        const float cy = m::clamp(m::min(py + 1.0f, y + h) - m::max(static_cast<float>(py), y), 0.0f, 1.0f);
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float cx = m::clamp(m::min(px + 1.0f, x + w) - m::max(static_cast<float>(px), x), 0.0f, 1.0f);
            blend(row[px], c, cov_from(cx * cy));
        }
    }
}

void fill_round_rect(Surface &s, float x, float y, float w, float h, float radius, Color c)
{
#ifdef PS5UI_CHECK
    check::rect(x, y, w, h, c);
#endif
    if (w <= 0.0f || h <= 0.0f)
    {
        return;
    }
    radius = m::min(radius, m::min(w, h) * 0.5f);
    const float cx = x + w * 0.5f, cy = y + h * 0.5f, hw = w * 0.5f, hh = h * 0.5f;
    const Box b = clip_box(s, x - 1, y - 1, x + w + 1, y + h + 1);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float d = round_rect_sdf(px + 0.5f, py + 0.5f, cx, cy, hw, hh, radius);
            blend(row[px], c, cov_from(0.5f - d));
        }
    }
}

void stroke_round_rect(Surface &s, float x, float y, float w, float h, float radius,
                       float thickness, Color c)
{
    stroke_round_rect_tint(s, x, y, w, h, radius, thickness, c, c);
}

void stroke_round_rect_tint(Surface &s, float x, float y, float w, float h, float radius,
                            float thickness, Color a, Color b)
{
    if (w <= 0.0f || h <= 0.0f)
    {
        return;
    }
    radius = m::min(radius, m::min(w, h) * 0.5f);
    const float cx = x + w * 0.5f, cy = y + h * 0.5f, hw = w * 0.5f, hh = h * 0.5f;
    const float half = thickness * 0.5f;
    const bool tinted = pack(a) != pack(b);
    const Box bx = clip_box(s, x - 1, y - 1, x + w + 1, y + h + 1);
    for (int py = bx.y0; py < bx.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        // Interior rows only touch the two vertical edges.
        const bool interior_row = py > y + radius + thickness + 1 && py < y + h - radius - thickness - 1;
        for (int px = bx.x0; px < bx.x1; ++px)
        {
            if (interior_row && px > x + thickness + 1 && px < x + w - thickness - 2)
            {
                px = static_cast<int>(x + w - thickness - 2);
                continue;
            }
            // Stroke sits inside the rect edge.
            const float d = round_rect_sdf(px + 0.5f, py + 0.5f, cx, cy, hw - half, hh - half, m::max(radius - half, 0.0f));
            const float cov = 0.5f - (m::abs(d) - half);
            if (cov <= 0.0f)
            {
                continue;
            }
            Color c = a;
            if (tinted)
            {
                // Diagonal tint: bottom-left -> top-right.
                const float t = ((px - x) / w) * 0.6f + (1.0f - (py - y) / h) * 0.4f;
                c = mix(a, b, t);
            }
            blend(row[px], c, cov_from(cov));
        }
    }
}

void fill_circle(Surface &s, float cx, float cy, float radius, Color c)
{
    const Box b = clip_box(s, cx - radius - 1, cy - radius - 1, cx + radius + 1, cy + radius + 1);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float d = m::sqrt(dx * dx + dy * dy) - radius;
            blend(row[px], c, cov_from(0.5f - d));
        }
    }
}

void fill_circle_in(Surface &s, float cx, float cy, float radius, float clip_cx, float clip_cy, float clip_r, Color c)
{
    const float x0 = m::max(cx - radius, clip_cx - clip_r), x1 = m::min(cx + radius, clip_cx + clip_r);
    const float y0 = m::max(cy - radius, clip_cy - clip_r), y1 = m::min(cy + radius, clip_cy + clip_r);
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    const Box b = clip_box(s, x0 - 1, y0 - 1, x1 + 1, y1 + 1);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float fx = px + 0.5f, fy = py + 0.5f;
            const float d0 = m::sqrt((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy)) - radius;
            const float d1 = m::sqrt((fx - clip_cx) * (fx - clip_cx) + (fy - clip_cy) * (fy - clip_cy)) - clip_r;
            const float cov = m::min(cov_from(0.5f - d0), cov_from(0.5f - d1));
            if (cov > 0.0f)
            {
                blend(row[px], c, cov);
            }
        }
    }
}

void fill_circle_vgrad(Surface &s, float cx, float cy, float radius, Color top, Color bottom)
{
    const Box b = clip_box(s, cx - radius - 1, cy - radius - 1, cx + radius + 1, cy + radius + 1);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        const Color c = mix(top, bottom, clamp01((py + 0.5f - (cy - radius)) / (2.0f * radius)));
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float d = m::sqrt(dx * dx + dy * dy) - radius;
            const float cov = cov_from(0.5f - d);
            if (cov > 0.0f)
            {
                blend(row[px], c, cov);
            }
        }
    }
}

void draw_rgb_circle(Surface &s, const unsigned char *rgb, int w, int h, float cx, float cy, float radius, float alpha)
{
    const Box b = clip_box(s, cx - radius - 1, cy - radius - 1, cx + radius + 1, cy + radius + 1);
    const float scale_x = w / (2.0f * radius), scale_y = h / (2.0f * radius);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        const float fy = (py + 0.5f - (cy - radius)) * scale_y - 0.5f;
        const int y0 = m::clampi(static_cast<int>(fy), 0, h - 1), y1 = m::min(y0 + 1, h - 1);
        const float ty = m::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float cov = cov_from(0.5f - (m::sqrt(dx * dx + dy * dy) - radius)) * alpha;
            if (cov <= 0.0f)
            {
                continue;
            }
            const float fx = (px + 0.5f - (cx - radius)) * scale_x - 0.5f;
            const int x0 = m::clampi(static_cast<int>(fx), 0, w - 1), x1 = m::min(x0 + 1, w - 1);
            const float tx = m::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);
            const unsigned char *a = rgb + (y0 * w + x0) * 3, *bb = rgb + (y0 * w + x1) * 3;
            const unsigned char *c = rgb + (y1 * w + x0) * 3, *d = rgb + (y1 * w + x1) * 3;
            int ch[3];
            for (int k = 0; k < 3; ++k)
            {
                const float top = a[k] + (bb[k] - a[k]) * tx, bot = c[k] + (d[k] - c[k]) * tx;
                ch[k] = static_cast<int>(top + (bot - top) * ty + 0.5f);
            }
            blend(row[px], ps5ui::rgb(ch[0], ch[1], ch[2]), cov);
        }
    }
}

void stroke_circle_tint(Surface &s, float cx, float cy, float radius, float thickness, Color a, Color b)
{
    const float half = thickness * 0.5f;
    const float r = radius - half;
    const Box bx = clip_box(s, cx - radius - 1, cy - radius - 1, cx + radius + 1, cy + radius + 1);
    for (int py = bx.y0; py < bx.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = bx.x0; px < bx.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float d = m::abs(m::sqrt(dx * dx + dy * dy) - r) - half;
            const float cov = cov_from(0.5f - d);
            if (cov > 0.0f)
            {
                blend(row[px], mix(a, b, clamp01((dx + radius) / (2.0f * radius))), cov);
            }
        }
    }
}

void stroke_circle(Surface &s, float cx, float cy, float radius, float thickness, Color c)
{
    const float half = thickness * 0.5f;
    const float r = radius - half;
    const Box b = clip_box(s, cx - radius - 1, cy - radius - 1, cx + radius + 1, cy + radius + 1);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float d = m::abs(m::sqrt(dx * dx + dy * dy) - r) - half;
            blend(row[px], c, cov_from(0.5f - d));
        }
    }
}

void draw_line(Surface &s, float x0, float y0, float x1, float y1, float thickness, Color c)
{
    const float half = thickness * 0.5f;
    const Box b = clip_box(s, m::min(x0, x1) - half - 1, m::min(y0, y1) - half - 1,
                           m::max(x0, x1) + half + 1, m::max(y0, y1) + half + 1);
    const float vx = x1 - x0, vy = y1 - y0;
    const float len2 = m::max(vx * vx + vy * vy, 1e-6f);
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float wx = px + 0.5f - x0, wy = py + 0.5f - y0;
            const float t = m::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f);
            const float dx = wx - vx * t, dy = wy - vy * t;
            const float d = m::sqrt(dx * dx + dy * dy) - half;
            blend(row[px], c, cov_from(0.5f - d));
        }
    }
}

void draw_arc(Surface &s, float cx, float cy, float radius, float thickness, float start,
              float sweep, Color c)
{
    const float half = thickness * 0.5f;
    const Box b = clip_box(s, cx - radius - half - 1, cy - radius - half - 1,
                           cx + radius + half + 1, cy + radius + half + 1);
    const float two_pi = 2.0f * m::kPi;
    for (int py = b.y0; py < b.y1; ++py)
    {
        u32 *row = s.pixels + py * s.stride;
        for (int px = b.x0; px < b.x1; ++px)
        {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float dist = m::sqrt(dx * dx + dy * dy);
            const float radial = 0.5f - (m::abs(dist - radius) - half);
            if (radial <= 0.0f)
            {
                continue;
            }
            float angle = m::atan2(dy, dx) - start;
            angle = m::fmod(angle, two_pi);
            if (angle > sweep)
            {
                continue;
            }
            // Fade the tail for a softer spinner.
            const float fade = m::clamp(angle / sweep, 0.0f, 1.0f);
            blend(row[px], with_alpha(c, 0.15f + 0.85f * fade), cov_from(radial));
        }
    }
}

void dim(Surface &s, float amount)
{
    fill_rect(s, static_cast<float>(g_clip_x0), static_cast<float>(g_clip_y0),
              static_cast<float>(g_clip_x1 - g_clip_x0), static_cast<float>(g_clip_y1 - g_clip_y0),
              rgba(0, 0, 4, static_cast<int>(m::clamp(amount, 0.0f, 1.0f) * 255.0f)));
}

// ---------------------------------------------------------------------------
// Background
// ---------------------------------------------------------------------------

void render_background(Surface &s)
{
    // Fitted to the 4K Settings captures (see NOTES.md):
    //   right side           ~ (7, 8, 24)
    //   spotlight apex x~200  ~ (127, 108, 105) at the top, fading by y~600
    //   bottom haze y~950     ~ (90, 86, 92) on the left, fading to the right
    std::uint32_t seed = 0x9e3779b9u;
    const float sw = static_cast<float>(s.width) / 1920.0f;
    const float sh = static_cast<float>(s.height) / 1080.0f;
    for (int py = 0; py < s.height; ++py)
    {
        const float y = py / sh;
        u32 *row = s.pixels + py * s.stride;
        for (int px = 0; px < s.width; ++px)
        {
            const float x = px / sw;

            // Base: dim slate on the left falling to deep navy on the right.
            const float tx = m::clamp(x / 1750.0f, 0.0f, 1.0f);
            const float base_t = tx * tx * (3.0f - 2.0f * tx);
            float r = 30.0f + (6.5f - 30.0f) * base_t;
            float g = 30.0f + (7.5f - 30.0f) * base_t;
            float b = 40.0f + (23.0f - 40.0f) * base_t;
            // The left edge darkens slightly toward the top.
            const float left = m::clamp(1.0f - x / 900.0f, 0.0f, 1.0f) * m::clamp(1.0f - y / 700.0f, 0.0f, 1.0f);
            r -= 9.0f * left;
            g -= 8.0f * left;
            b -= 8.0f * left;

            // Spotlight cone from above the top-left; soft, wide, faint rays.
            const float ax = 300.0f, ay = -260.0f;
            const float dx = x - ax, dy = y - ay;
            const float width = 170.0f + 0.40f * dy;
            const float across = dx / width;
            const float cone = m::exp(-across * across * 1.25f);
            const float fall = m::exp(-(y + 60.0f) / 360.0f);
            const float angle = m::atan2(dx, dy);
            const float rays = 0.90f + 0.05f * m::sin(angle * 19.0f + 0.6f) +
                               0.035f * m::sin(angle * 37.0f + 2.1f) + 0.025f * m::sin(angle * 61.0f + 4.0f);
            const float spot = cone * fall * rays;
            r += 135.0f * spot;
            g += 112.0f * spot;
            b += 103.0f * spot;

            // Bottom haze: cool grey band near y~930, strongest at x~280.
            const float hy = (y - 935.0f) / 80.0f;
            const float hx = (x - 280.0f) / 720.0f;
            const float haze = m::exp(-hy * hy) * m::exp(-hx * hx);
            r += 44.0f * haze;
            g += 44.0f * haze;
            b += 44.0f * haze;
            // Weak secondary haze reaching further right.
            const float hx2 = (x - 700.0f) / 900.0f;
            const float haze2 = m::exp(-hy * hy * 0.5f) * m::exp(-hx2 * hx2);
            r += 10.0f * haze2;
            g += 12.0f * haze2;
            b += 13.0f * haze2;
            // Darken the last rows a little (the captures fall off below the haze).
            const float bottom = m::clamp((y - 1000.0f) / 80.0f, 0.0f, 1.0f);
            r -= 6.0f * bottom;
            g -= 6.0f * bottom;
            b -= 5.0f * bottom;

            // Dither to avoid banding in the dark gradients.
            seed = seed * 1664525u + 1013904223u;
            const float noise = (static_cast<float>((seed >> 9) & 0xffu) / 255.0f - 0.5f) * 1.6f;
            const int ri = static_cast<int>(m::clamp(r + noise, 0.0f, 255.0f));
            const int gi = static_cast<int>(m::clamp(g + noise, 0.0f, 255.0f));
            const int bi = static_cast<int>(m::clamp(b + noise, 0.0f, 255.0f));
            row[px] = u32(ri) | (u32(gi) << 8) | (u32(bi) << 16) | 0xff000000u;
        }
    }
}

// ---------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------

namespace
{
struct GlyphEntry
{
    std::uint32_t key; // 0 = empty
    std::int16_t w, h, xoff, yoff;
    unsigned char *bitmap;
};

constexpr int kCacheSlots = 4096;

struct BitmapGlyph
{
    char character;
    unsigned char rows[7];
};

constexpr BitmapGlyph kBitmapGlyphs[] = {
    {' ', {0, 0, 0, 0, 0, 0, 0}},        {'0', {14, 17, 19, 21, 25, 17, 14}},
    {'1', {4, 12, 4, 4, 4, 4, 14}},      {'2', {14, 17, 1, 2, 4, 8, 31}},
    {'3', {30, 1, 1, 14, 1, 1, 30}},     {'4', {2, 6, 10, 18, 31, 2, 2}},
    {'5', {31, 16, 16, 30, 1, 1, 30}},   {'6', {14, 16, 16, 30, 17, 17, 14}},
    {'7', {31, 1, 2, 4, 8, 8, 8}},       {'8', {14, 17, 17, 14, 17, 17, 14}},
    {'9', {14, 17, 17, 15, 1, 1, 14}},   {'A', {14, 17, 17, 31, 17, 17, 17}},
    {'B', {30, 17, 17, 30, 17, 17, 30}}, {'C', {14, 17, 16, 16, 16, 17, 14}},
    {'D', {30, 17, 17, 17, 17, 17, 30}}, {'E', {31, 16, 16, 30, 16, 16, 31}},
    {'F', {31, 16, 16, 30, 16, 16, 16}}, {'G', {14, 17, 16, 23, 17, 17, 14}},
    {'H', {17, 17, 17, 31, 17, 17, 17}}, {'I', {31, 4, 4, 4, 4, 4, 31}},
    {'J', {7, 2, 2, 2, 18, 18, 12}},     {'K', {17, 18, 20, 24, 20, 18, 17}},
    {'L', {16, 16, 16, 16, 16, 16, 31}}, {'M', {17, 27, 21, 21, 17, 17, 17}},
    {'N', {17, 25, 21, 19, 17, 17, 17}}, {'O', {14, 17, 17, 17, 17, 17, 14}},
    {'P', {30, 17, 17, 30, 16, 16, 16}}, {'Q', {14, 17, 17, 17, 21, 18, 13}},
    {'R', {30, 17, 17, 30, 20, 18, 17}}, {'S', {15, 16, 16, 14, 1, 1, 30}},
    {'T', {31, 4, 4, 4, 4, 4, 4}},       {'U', {17, 17, 17, 17, 17, 17, 14}},
    {'V', {17, 17, 17, 17, 17, 10, 4}},  {'W', {17, 17, 17, 21, 21, 21, 10}},
    {'X', {17, 17, 10, 4, 10, 17, 17}},  {'Y', {17, 17, 10, 4, 4, 4, 4}},
    {'Z', {31, 1, 2, 4, 8, 16, 31}},     {'.', {0, 0, 0, 0, 0, 12, 12}},
    {'-', {0, 0, 0, 31, 0, 0, 0}},       {':', {0, 12, 12, 0, 12, 12, 0}},
    {'/', {1, 1, 2, 4, 8, 16, 16}},      {'!', {4, 4, 4, 4, 4, 0, 4}},
    {'?', {14, 17, 1, 2, 4, 0, 4}},      {',', {0, 0, 0, 0, 12, 4, 8}},
    {'\'', {4, 4, 8, 0, 0, 0, 0}},       {'(', {2, 4, 8, 8, 8, 4, 2}},
    {')', {8, 4, 2, 2, 2, 4, 8}},        {'%', {17, 18, 4, 4, 8, 9, 17}},
    {'+', {0, 4, 4, 31, 4, 4, 0}},       {'$', {4, 15, 20, 14, 5, 30, 4}},
    {'&', {12, 18, 20, 8, 21, 18, 13}},  {'#', {10, 10, 31, 10, 31, 10, 10}},
};
} // namespace

struct FontImpl
{
    bool bitmap = false;
    unsigned char *data = nullptr;
    stbtt_fontinfo info{};
    float units_per_em_scale = 1.0f; // scale for 1px em
    int ascent = 0;
    GlyphEntry *cache = nullptr;
    int cache_used = 0;
};

namespace
{
FontImpl g_bitmap_impl{true};
FontSet g_fonts{};

void cache_clear(FontImpl *f)
{
    if (!f->cache)
    {
        return;
    }
    for (int i = 0; i < kCacheSlots; ++i)
    {
        free(f->cache[i].bitmap);
        f->cache[i].bitmap = nullptr;
        f->cache[i].key = 0;
    }
    f->cache_used = 0;
}

const GlyphEntry *glyph_lookup(FontImpl *f, int codepoint, float size, int subpixel)
{
    const int size_q = static_cast<int>(size * 2.0f + 0.5f);
    const std::uint32_t key = (static_cast<std::uint32_t>(codepoint & 0x1fffff) << 11) ^
                              (static_cast<std::uint32_t>(size_q & 0x1ff) << 2) ^
                              static_cast<std::uint32_t>(subpixel & 3) ^ 0x80000000u;
    std::uint32_t h = key * 2654435761u;
    for (int probe = 0; probe < kCacheSlots; ++probe)
    {
        GlyphEntry &e = f->cache[(h + probe) & (kCacheSlots - 1)];
        if (e.key == key)
        {
            return &e;
        }
        if (e.key == 0)
        {
            if (f->cache_used > kCacheSlots * 3 / 4)
            {
                cache_clear(f);
                return glyph_lookup(f, codepoint, size, subpixel);
            }
            const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, size);
            const float shift = subpixel * 0.25f;
            int w = 0, hgt = 0, xo = 0, yo = 0;
            unsigned char *bmp = stbtt_GetCodepointBitmapSubpixel(&f->info, scale, scale, shift, 0.0f,
                                                                 codepoint, &w, &hgt, &xo, &yo);
            e.key = key;
            e.w = static_cast<std::int16_t>(w);
            e.h = static_cast<std::int16_t>(hgt);
            e.xoff = static_cast<std::int16_t>(xo);
            e.yoff = static_cast<std::int16_t>(yo);
            e.bitmap = bmp;
            ++f->cache_used;
            return &e;
        }
    }
    return nullptr;
}

int utf8_next(const char *&p)
{
    const unsigned char c = static_cast<unsigned char>(*p);
    if (!c)
    {
        return 0;
    }
    if (c < 0x80)
    {
        ++p;
        return c;
    }
    int n = 0, cp = 0;
    if ((c & 0xe0) == 0xc0)
    {
        n = 1;
        cp = c & 0x1f;
    }
    else if ((c & 0xf0) == 0xe0)
    {
        n = 2;
        cp = c & 0x0f;
    }
    else if ((c & 0xf8) == 0xf0)
    {
        n = 3;
        cp = c & 0x07;
    }
    else
    {
        ++p;
        return '?';
    }
    ++p;
    for (int i = 0; i < n; ++i)
    {
        const unsigned char cc = static_cast<unsigned char>(*p);
        if ((cc & 0xc0) != 0x80)
        {
            return '?';
        }
        cp = (cp << 6) | (cc & 0x3f);
        ++p;
    }
    return cp;
}

const BitmapGlyph &bitmap_glyph(int cp)
{
    if (cp >= 'a' && cp <= 'z')
    {
        cp = cp - 'a' + 'A';
    }
    for (const BitmapGlyph &g : kBitmapGlyphs)
    {
        if (g.character == cp)
        {
            return g;
        }
    }
    return kBitmapGlyphs[0];
}

float bitmap_scale(float size) { return m::max(1.0f, m::floor(size / 9.0f + 0.5f)); }

float advance_of(FontImpl *f, float size, int cp, int next)
{
    if (f->bitmap)
    {
        return 6.0f * bitmap_scale(size);
    }
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
    float a = adv * stbtt_ScaleForMappingEmToPixels(&f->info, size);
    if (next)
    {
        a += stbtt_GetCodepointKernAdvance(&f->info, cp, next) *
             stbtt_ScaleForMappingEmToPixels(&f->info, size);
    }
    return a;
}

FontImpl *impl_for(Weight w)
{
    const Font &f = g_fonts.get(w);
    return f.impl ? f.impl : &g_bitmap_impl;
}

float draw_run(Surface &s, FontImpl *f, float size, float x, float y, const char *text, Color c,
               const char *stop)
{
    const char *p = text;
    float pen = x;
    int cp = utf8_next(p);
    while (cp && (!stop || p <= stop))
    {
        const char *peek = p;
        const int next = utf8_next(peek);
        if (f->bitmap)
        {
            const float sc = bitmap_scale(size);
            const BitmapGlyph &g = bitmap_glyph(cp);
            const float top = y - 7.0f * sc;
            for (int row = 0; row < 7; ++row)
            {
                for (int col = 0; col < 5; ++col)
                {
                    if (g.rows[row] & (1u << (4 - col)))
                    {
                        fill_rect(s, pen + col * sc, top + row * sc, sc, sc, c);
                    }
                }
            }
        }
        else
        {
            const int subpixel = static_cast<int>((pen - m::floor(pen)) * 4.0f) & 3;
            const GlyphEntry *e = glyph_lookup(f, cp, size, subpixel);
            if (e && e->bitmap)
            {
                const int gx = static_cast<int>(m::floor(pen)) + e->xoff;
                const int gy = static_cast<int>(m::floor(y + 0.5f)) + e->yoff;
                for (int row = 0; row < e->h; ++row)
                {
                    const int py = gy + row;
                    if (py < g_clip_y0 || py >= g_clip_y1 || py < 0 || py >= s.height)
                    {
                        continue;
                    }
                    const unsigned char *src = e->bitmap + row * e->w;
                    u32 *dst = s.pixels + py * s.stride;
                    for (int col = 0; col < e->w; ++col)
                    {
                        const int px = gx + col;
                        if (src[col] && px >= g_clip_x0 && px < g_clip_x1 && px >= 0 && px < s.width)
                        {
                            blend(dst[px], c, src[col]);
                        }
                    }
                }
            }
        }
        pen += advance_of(f, size, cp, next);
        cp = next;
        p = peek;
    }
    return pen - x;
}
} // namespace

const Font &FontSet::get(Weight w) const
{
    const Font *order[4];
    switch (w)
    {
    case Weight::Light:
        order[0] = &light; order[1] = &roman; order[2] = &medium; order[3] = &bold;
        break;
    case Weight::Medium:
        order[0] = &medium; order[1] = &roman; order[2] = &bold; order[3] = &light;
        break;
    case Weight::Bold:
        order[0] = &bold; order[1] = &medium; order[2] = &roman; order[3] = &light;
        break;
    default:
        order[0] = &roman; order[1] = &medium; order[2] = &light; order[3] = &bold;
        break;
    }
    for (const Font *f : order)
    {
        if (f->impl)
        {
            return *f;
        }
    }
    return light;
}

FontSet &fonts() { return g_fonts; }

bool font_load(Font &font, unsigned char *data, std::size_t size)
{
    font.impl = nullptr;
    if (!data || size < 12)
    {
        free(data);
        return false;
    }
    auto *impl = static_cast<FontImpl *>(malloc(sizeof(FontImpl)));
    auto *cache = static_cast<GlyphEntry *>(malloc(sizeof(GlyphEntry) * kCacheSlots));
    if (!impl || !cache)
    {
        free(impl);
        free(cache);
        free(data);
        return false;
    }
    m::memset_impl(impl, 0, sizeof(FontImpl));
    m::memset_impl(cache, 0, sizeof(GlyphEntry) * kCacheSlots);
    impl->data = data;
    impl->cache = cache;
    const int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0 || !stbtt_InitFont(&impl->info, data, offset))
    {
        free(cache);
        free(impl);
        free(data);
        return false;
    }
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&impl->info, &ascent, &descent, &gap);
    impl->ascent = ascent;
    font.impl = impl;
    return true;
}

Font font_fallback()
{
    Font f;
    f.impl = &g_bitmap_impl;
    return f;
}

float text_width(Weight w, float size, const char *utf8)
{
    FontImpl *f = impl_for(w);
    const char *p = utf8;
    float width = 0.0f;
    int cp = utf8_next(p);
    while (cp)
    {
        const char *peek = p;
        const int next = utf8_next(peek);
        width += advance_of(f, size, cp, next);
        cp = next;
        p = peek;
    }
    return width;
}

float text_ascent(Weight w, float size)
{
    FontImpl *f = impl_for(w);
    if (f->bitmap)
    {
        return 7.0f * bitmap_scale(size);
    }
    // Cap height of SST is about 0.70 em.
    int x0, y0, x1, y1;
    if (stbtt_GetCodepointBox(&f->info, 'H', &x0, &y0, &x1, &y1))
    {
        return y1 * stbtt_ScaleForMappingEmToPixels(&f->info, size);
    }
    return size * 0.7f;
}

float draw_text(Surface &s, Weight w, float size, float x, float y, const char *utf8, Color c,
                float max_width)
{
    if (!utf8 || !utf8[0])
    {
        return 0.0f;
    }
    FontImpl *f = impl_for(w);
#ifdef PS5UI_CHECK
    {
        const float full = text_width(w, size, utf8);
        const bool cut = max_width > 0.0f && full > max_width;
        check::run(x, y - size * 0.78f, x + (cut ? max_width : full), y + size * 0.22f, utf8, cut ? (check::g_in_wrap ? 2 : 1) : 0);
    }
#endif
    if (max_width > 0.0f)
    {
        const float full = text_width(w, size, utf8);
        if (full > max_width)
        {
            const float ell = text_width(w, size, "\xE2\x80\xA6");
            const char *p = utf8;
            const char *last_fit = utf8;
            float width = 0.0f;
            int cp = utf8_next(p);
            while (cp)
            {
                const char *peek = p;
                const int next = utf8_next(peek);
                const float adv = advance_of(f, size, cp, next);
                if (width + adv + ell > max_width)
                {
                    break;
                }
                width += adv;
                last_fit = p;
                cp = next;
                p = peek;
            }
            // Draw the prefix [utf8, last_fit) then the ellipsis.
            char buffer[512];
            int n = static_cast<int>(last_fit - utf8);
            if (n > 500)
            {
                n = 500;
            }
            for (int i = 0; i < n; ++i)
            {
                buffer[i] = utf8[i];
            }
            buffer[n] = '\0';
            while (n > 0 && buffer[n - 1] == ' ')
            {
                buffer[--n] = '\0';
            }
            const float drawn = draw_run(s, f, size, x, y, buffer, c, nullptr);
            return drawn + draw_run(s, f, size, x + drawn, y, "\xE2\x80\xA6", c, nullptr);
        }
    }
    return draw_run(s, f, size, x, y, utf8, c, nullptr);
}

float draw_text_right(Surface &s, Weight w, float size, float right, float y, const char *utf8,
                      Color c)
{
    const float width = text_width(w, size, utf8);
    draw_text(s, w, size, right - width, y, utf8, c);
    return width;
}

float draw_text_center(Surface &s, Weight w, float size, float cx, float y, const char *utf8,
                       Color c)
{
    const float width = text_width(w, size, utf8);
    draw_text(s, w, size, cx - width * 0.5f, y, utf8, c);
    return width;
}

namespace
{
// Wraps utf8 into lines no wider than width and draws them when s is set; returns the number of lines. A word wider than
// a whole line is broken between characters; when text is left over after max_lines, the last line ends in an ellipsis.
int wrap_text(Surface *s, Weight w, float size, float x, float y, float width, float line_height, const char *utf8,
              Color c, int max_lines)
{
    if (!utf8)
    {
        return 0;
    }
    char line[512];
    int lines = 0;
    const char *p = utf8;
    while (*p == ' ')
    {
        ++p;
    }
    while (*p && lines < max_lines)
    {
        int len = 0;
        const char *end = p;   // where this line's text stops
        const char *scan = p;
        while (*scan && *scan != '\n')
        {
            const char *word_end = scan;
            while (*word_end && *word_end != ' ' && *word_end != '\n')
            {
                ++word_end;
            }
            int candidate = len;
            if (candidate > 0)
            {
                line[candidate++] = ' ';
            }
            for (const char *q = scan; q < word_end && candidate < 500; ++q)
            {
                line[candidate++] = *q;
            }
            line[candidate] = '\0';
            if (text_width(w, size, line) > width)
            {
                if (len > 0)
                {
                    break;
                }
                // one word wider than the line: keep as many of its characters as fit
                int cut = 0;
                const char *q = scan;
                while (q < word_end)
                {
                    const char *nq = q;
                    utf8_next(nq);
                    int k = cut;
                    for (const char *r = q; r < nq && k < 500; ++r)
                    {
                        line[k++] = *r;
                    }
                    line[k] = '\0';
                    if (cut > 0 && text_width(w, size, line) > width)
                    {
                        break;
                    }
                    cut = k;
                    q = nq;
                }
                len = cut;
                end = q;
                break;
            }
            len = candidate;
            end = word_end;
            scan = word_end;
            while (*scan == ' ')
            {
                ++scan;
            }
        }
        line[len] = '\0';
        const char *next = end;
        while (*next == ' ')
        {
            ++next;
        }
        if (*next == '\n')
        {
            ++next;
        }
        const bool last = lines == max_lines - 1 && *next;
        if (s)
        {
            if (last && len < 496)
            {
                // text is left over: end the last line in an ellipsis
                line[len] = '\xE2';
                line[len + 1] = '\x80';
                line[len + 2] = '\xA6';
                line[len + 3] = '\0';
            }
#ifdef PS5UI_CHECK
            check::g_in_wrap = last ? 1 : 0;
#endif
            draw_text(*s, w, size, x, y + lines * line_height, line, c, last ? width : 0.0f);
#ifdef PS5UI_CHECK
            check::g_in_wrap = 0;
#endif
        }
        ++lines;
        if (next == p)
        {
            break;
        }
        p = next;
    }
    return lines;
}
} // namespace

int draw_text_wrapped(Surface &s, Weight w, float size, float x, float y, float width,
                      float line_height, const char *utf8, Color c, int max_lines)
{
    return wrap_text(&s, w, size, x, y, width, line_height, utf8, c, max_lines);
}

int count_wrapped_lines(Weight w, float size, float width, const char *utf8, int max_lines)
{
    return wrap_text(nullptr, w, size, 0.0f, 0.0f, width, 0.0f, utf8, Color{}, max_lines);
}

float draw_text_fit(Surface &s, Weight w, float size, float min_size, float x, float y, float max_width,
                    const char *utf8, Color c, int align)
{
    if (!utf8 || !utf8[0])
    {
        return 0.0f;
    }
    float sz = size;
    float width = text_width(w, sz, utf8);
    while (width > max_width && sz > min_size)
    {
        sz -= 1.0f;
        if (sz < min_size)
        {
            sz = min_size;
        }
        width = text_width(w, sz, utf8);
    }
    if (width > max_width)
    {
        width = max_width;
    }
    const float at = align == 1 ? x - width * 0.5f : align == 2 ? x - width : x;
    draw_text(s, w, sz, at, y, utf8, c, max_width);
    return width;
}

// ---------------------------------------------------------------------------
// Motion
// ---------------------------------------------------------------------------

float approach(float value, float target, float dt, float tau)
{
    if (tau <= 0.0f)
    {
        return target;
    }
    const float k = 1.0f - m::exp(-dt / tau);
    const float next = value + (target - value) * k;
    return m::abs(next - target) < 0.01f ? target : next;
}

float ease_out_cubic(float t)
{
    t = m::clamp(t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

float clamp01(float t) { return m::clamp(t, 0.0f, 1.0f); }

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

void focus_frame(Surface &s, float x, float y, float w, float h, float press, float alpha)
{
    using namespace theme;
    const Color fill = mix(kFocusFill, kFocusPressFill, clamp01(press));
    fill_round_rect(s, x, y, w, h, kFocusRadius, with_alpha(fill, alpha));
    stroke_round_rect_tint(s, x, y, w, h, kFocusRadius + 1.0f, kFocusThickness,
                           with_alpha(kFocusA, alpha), with_alpha(kFocusB, alpha));
}

void divider(Surface &s, float x0, float x1, float y)
{
    fill_rect(s, x0, y, x1 - x0, theme::kDividerThickness, theme::kDivider);
}

void toggle(Surface &s, float right, float center_y, float on, bool enabled)
{
    using namespace theme;
    on = clamp01(on);
    const float x = right - kToggleW;
    const float y = center_y - kToggleH * 0.5f;
    const Color track_off = rgb(50, 50, 60);
    const Color track_on = rgb(96, 96, 104);
    Color track = mix(track_off, track_on, on);
    if (!enabled)
    {
        track = with_alpha(track, 0.55f);
    }
    fill_round_rect(s, x, y, kToggleW, kToggleH, kToggleH * 0.5f, track);
    const float knob_r = 13.0f;
    const float cx = x + 16.0f + (kToggleW - 32.0f) * ease_out_cubic(on);
    const float alpha = enabled ? 1.0f : 0.55f;
    // Off: hollow grey ring. On: solid white knob.
    if (on < 1.0f)
    {
        stroke_circle(s, cx, center_y, knob_r - 0.5f, 2.2f, with_alpha(rgb(138, 136, 146), (1.0f - on) * alpha));
    }
    if (on > 0.0f)
    {
        fill_circle(s, cx, center_y, knob_r, with_alpha(rgb(238, 236, 240), on * alpha));
    }
}

void scrollbar(Surface &s, float x, float top, float height, float first, float visible,
               float total)
{
    using namespace theme;
    if (total <= visible || total <= 0.0f)
    {
        return;
    }
    fill_rect(s, x, top, 2.0f, height, kScrollTrack);
    const float thumb_h = m::max(40.0f, height * visible / total);
    const float max_first = total - visible;
    const float t = max_first > 0.0f ? m::clamp(first / max_first, 0.0f, 1.0f) : 0.0f;
    fill_round_rect(s, x - 1.0f, top + (height - thumb_h) * t, 4.0f, thumb_h, 2.0f, kScrollThumb);
}

void check_mark(Surface &s, float x, float center_y, float size, Color c)
{
    const float t = m::max(2.0f, size * 0.12f);
    draw_line(s, x, center_y, x + size * 0.36f, center_y + size * 0.34f, t, c);
    draw_line(s, x + size * 0.36f, center_y + size * 0.34f, x + size, center_y - size * 0.40f, t, c);
}

void chevron_right(Surface &s, float x, float center_y, float size, Color c)
{
    const float t = m::max(2.0f, size * 0.14f);
    draw_line(s, x, center_y - size * 0.5f, x + size * 0.5f, center_y, t, c);
    draw_line(s, x + size * 0.5f, center_y, x, center_y + size * 0.5f, t, c);
}

void button(Surface &s, float x, float y, float w, float h, const char *label, bool focused,
            bool enabled)
{
    using namespace theme;
    const float radius = h * 0.5f;
    const float baseline = y + h * 0.5f + text_ascent(Weight::Medium, 25.0f) * 0.5f;
#ifdef PS5UI_CHECK
    check::rect(x, y, w, h, rgb(0, 0, 0));
#endif
    if (focused && enabled)
    {
        fill_round_rect(s, x, y, w, h, radius, rgb(242, 242, 246));
        draw_text_fit(s, Weight::Medium, 25.0f, 19.0f, x + w * 0.5f, baseline, w - 28.0f, label, rgb(18, 18, 26), 1);
    }
    else
    {
        fill_round_rect(s, x, y, w, h, radius, rgba(255, 255, 255, enabled ? 26 : 10));
        stroke_round_rect(s, x, y, w, h, radius, 2.0f, rgba(255, 255, 255, enabled ? 90 : 30));
        draw_text_fit(s, Weight::Medium, 25.0f, 19.0f, x + w * 0.5f, baseline, w - 28.0f, label,
                      enabled ? kText : kDisabled, 1);
    }
}

void spinner(Surface &s, float cx, float cy, float radius, float time)
{
    const float start = m::fmod(time * 5.2f, 2.0f * m::kPi);
    stroke_circle(s, cx, cy, radius, 4.0f, rgba(255, 255, 255, 34));
    draw_arc(s, cx, cy, radius - 2.0f, 4.0f, start, 1.6f * m::kPi, rgb(240, 240, 246));
}

void pad_glyph(Surface &s, PadGlyph g, float cx, float cy, float size, Color c)
{
    if (g == PadGlyph::L1 || g == PadGlyph::R1)
    {
        // A bumper: a rounded tab with its name, as the system hints draw it.
        const float w = size * 1.5f, h = size * 0.86f;
        stroke_round_rect(s, cx - w * 0.5f, cy - h * 0.5f, w, h, h * 0.42f, 1.6f, with_alpha(c, 0.85f));
        const float ts = size * 0.5f;
        draw_text_center(s, Weight::Roman, ts, cx, cy + text_ascent(Weight::Roman, ts) * 0.5f,
                         g == PadGlyph::L1 ? "L1" : "R1", c);
        return;
    }
    const float r = size * 0.5f;
    stroke_circle(s, cx, cy, r, 1.6f, with_alpha(c, 0.85f));
    const float k = size * 0.22f;
    const float t = m::max(1.6f, size * 0.09f);
    switch (g)
    {
    case PadGlyph::Cross:
        draw_line(s, cx - k, cy - k, cx + k, cy + k, t, c);
        draw_line(s, cx - k, cy + k, cx + k, cy - k, t, c);
        break;
    case PadGlyph::Circle:
        stroke_circle(s, cx, cy, k * 1.15f, t, c);
        break;
    case PadGlyph::Square:
        stroke_round_rect(s, cx - k, cy - k, 2 * k, 2 * k, 1.0f, t, c);
        break;
    case PadGlyph::Triangle:
        draw_line(s, cx, cy - k * 1.1f, cx + k * 1.1f, cy + k * 0.8f, t, c);
        draw_line(s, cx + k * 1.1f, cy + k * 0.8f, cx - k * 1.1f, cy + k * 0.8f, t, c);
        draw_line(s, cx - k * 1.1f, cy + k * 0.8f, cx, cy - k * 1.1f, t, c);
        break;
    case PadGlyph::Options:
        for (int i = -1; i <= 1; ++i)
        {
            draw_line(s, cx - k, cy + i * k * 0.7f, cx + k, cy + i * k * 0.7f, t * 0.8f, c);
        }
        break;
    case PadGlyph::L1:
    case PadGlyph::R1:
        break; // drawn above
    }
}

float dpad_sequence(Surface &s, float x, float cy, const char *code, float size, Color c)
{
    const float step = size * 1.25f;
    const float h = size * 0.5f;
    const float t = m::max(1.6f, size * 0.13f);
    float pen = x;
    for (const char *p = code; *p; ++p)
    {
        const float cx = pen + size * 0.5f;
        switch (*p)
        {
        case 'U':
            draw_line(s, cx, cy - h, cx - h * 0.8f, cy + h * 0.2f, t, c);
            draw_line(s, cx, cy - h, cx + h * 0.8f, cy + h * 0.2f, t, c);
            draw_line(s, cx, cy - h, cx, cy + h, t, c);
            break;
        case 'D':
            draw_line(s, cx, cy + h, cx - h * 0.8f, cy - h * 0.2f, t, c);
            draw_line(s, cx, cy + h, cx + h * 0.8f, cy - h * 0.2f, t, c);
            draw_line(s, cx, cy - h, cx, cy + h, t, c);
            break;
        case 'L':
            draw_line(s, cx - h, cy, cx + h * 0.2f, cy - h * 0.8f, t, c);
            draw_line(s, cx - h, cy, cx + h * 0.2f, cy + h * 0.8f, t, c);
            draw_line(s, cx - h, cy, cx + h, cy, t, c);
            break;
        case 'R':
            draw_line(s, cx + h, cy, cx - h * 0.2f, cy - h * 0.8f, t, c);
            draw_line(s, cx + h, cy, cx - h * 0.2f, cy + h * 0.8f, t, c);
            draw_line(s, cx - h, cy, cx + h, cy, t, c);
            break;
        default:
            continue;
        }
        pen += step;
    }
    return pen - x;
}

void hint_bar(Surface &s, float right, float baseline, const Hint *hints, int count)
{
    using namespace theme;
    const float size = kSmallSize;
    const float glyph = 26.0f;
    float x = right;
    for (int i = count - 1; i >= 0; --i)
    {
        const float w = text_width(Weight::Roman, size, hints[i].label);
        x -= w;
        draw_text(s, Weight::Roman, size, x, baseline, hints[i].label, kValue);
        const bool bumper = hints[i].glyph == PadGlyph::L1 || hints[i].glyph == PadGlyph::R1;
        const float gw = bumper ? glyph * 1.5f : glyph;
        x -= 10.0f + gw * 0.5f;
        pad_glyph(s, hints[i].glyph, x, baseline - text_ascent(Weight::Roman, size) * 0.5f, glyph, kValue);
        x -= gw * 0.5f + 34.0f;
    }
}

// ---------------------------------------------------------------------------
// Sound cues
// ---------------------------------------------------------------------------

const char *cue_system_name(Cue cue)
{
    // Truncated to the RCO's 16-byte name field.
    switch (cue)
    {
    case Cue::Move: return "psfx_focus_move";
    case Cue::Enter: return "psfx_enter";
    case Cue::Back: return "psfx_cancel";
    case Cue::SwitchOn: return "psfx_switch_on";
    case Cue::SwitchOff: return "psfx_switch_off";
    case Cue::Error: return "psfx_error";
    case Cue::OpenMenu: return "psfx_open_option";
    case Cue::CloseMenu: return "psfx_close_optio";
    case Cue::OpenDialog: return "psfx_open_dialog";
    case Cue::Yes: return "psfx_yes_in_dial";
    case Cue::No: return "psfx_no_in_dialo";
    case Cue::ChangePane: return "psfx_change_pane";
    case Cue::CannotMove: return "psfx_cannot_move";
    case Cue::Notify: return "psfx_informative";
    default: return "";
    }
}

// HE-VAG coefficient table (128 x 4 taps). From vgmstream
// (src/coding/psv_decoder.c), Copyright (c) 2008-2025 Adam Gashlin, Fastelbja,
// Ronny Elfert, bnnm, et al. Used under the vgmstream licence: "Permission to
// use, copy, modify, and distribute this software for any purpose with or
// without fee is hereby granted, provided that the above copyright notice and
// this permission notice appear in all copies." (ISC-style; see NOTICE).
static const float kHevagCoefs[128][4] = {
    {-0.0f, -0.0f, -0.0f, -0.0f},
    {0.9375f, -0.0f, -0.0f, -0.0f},
    {1.796875f, -0.8125f, -0.0f, -0.0f},
    {1.53125f, -0.859375f, -0.0f, -0.0f},
    {1.90625f, -0.9375f, -0.0f, -0.0f},
    {1.7982178f, -0.86169434f, -0.0f, -0.0f},
    {1.770874f, -0.89916992f, -0.0f, -0.0f},
    {1.6992188f, -0.91821289f, -0.0f, -0.0f},
    {1.6031494f, -0.9375f, -0.0f, -0.0f},
    {1.4682617f, -0.9375f, -0.0f, -0.0f},
    {1.3139648f, -0.9375f, -0.0f, -0.0f},
    {1.1424561f, -0.9375f, -0.0f, -0.0f},
    {0.95605469f, -0.9375f, -0.0f, -0.0f},
    {0.75695801f, -0.9375f, -0.0f, -0.0f},
    {0.54785156f, -0.9375f, -0.0f, -0.0f},
    {0.33166504f, -0.9375f, -0.0f, -0.0f},
    {0.11108398f, -0.9375f, -0.0f, -0.0f},
    {-0.11108398f, -0.9375f, -0.0f, -0.0f},
    {-0.33166504f, -0.9375f, -0.0f, -0.0f},
    {-0.54785156f, -0.9375f, -0.0f, -0.0f},
    {-0.75695801f, -0.9375f, -0.0f, -0.0f},
    {-0.95605469f, -0.9375f, -0.0f, -0.0f},
    {-1.1424561f, -0.9375f, -0.0f, -0.0f},
    {-1.3139648f, -0.9375f, -0.0f, -0.0f},
    {-1.4682617f, -0.9375f, -0.0f, -0.0f},
    {-1.6031494f, -0.9375f, -0.0f, -0.0f},
    {-1.6992188f, -0.91821289f, -0.0f, -0.0f},
    {-1.770874f, -0.89916992f, -0.0f, -0.0f},
    {-1.7982178f, -0.86169434f, -0.0f, -0.0f},
    {0.65625f, -1.125f, 0.40625f, -0.375f},
    {-0.78125f, -0.875f, -0.40625f, -0.28125f},
    {-1.28125f, -0.90625f, -0.4375f, -0.125f},
    {-0.020385742f, -0.33227539f, -0.060302734f, -0.066040039f},
    {-0.90698242f, -0.27111816f, -0.28051758f, 0.051757812f},
    {-0.97668457f, -0.38647461f, -0.34350586f, 0.03527832f},
    {0.73461914f, -0.57983398f, 0.32336426f, -0.15844727f},
    {0.46362305f, -0.84790039f, 0.47302246f, -0.1484375f},
    {-1.0054932f, -0.31689453f, -0.25280762f, 0.027709961f},
    {1.1229248f, 0.24194336f, -0.16870117f, -0.28271484f},
    {1.5894775f, -0.37158203f, -0.46289062f, 0.15466309f},
    {1.6005859f, -0.54772949f, -0.2746582f, 0.20324707f},
    {-0.20361328f, -0.45703125f, -0.78808594f, 0.10253906f},
    {0.95446777f, -0.52832031f, 0.25769043f, -0.061767578f},
    {1.168335f, -0.16308594f, -0.092407227f, 0.059448242f},
    {1.2246094f, -0.31274414f, 0.036621094f, 0.024291992f},
    {-0.57922363f, -0.50317383f, -0.66967773f, -0.18225098f},
    {-0.71972656f, 0.2902832f, -0.58435059f, -0.84802246f},
    {-0.14562988f, -1.112915f, -0.15100098f, -0.38012695f},
    {0.33972168f, -0.86767578f, -0.19226074f, -0.17663574f},
    {-0.89526367f, -0.25170898f, -0.27001953f, 0.054443359f},
    {0.7479248f, -0.3145752f, -0.038452148f, -0.0021972656f},
    {1.1544189f, -0.22680664f, 0.012451172f, 0.031494141f},
    {0.96142578f, -0.54724121f, 0.25952148f, -0.065673828f},
    {-0.87548828f, -0.21911621f, -0.25256348f, 0.058837891f},
    {-0.89819336f, -0.2565918f, -0.27258301f, 0.053710938f},
    {-1.1193848f, -0.42834473f, -0.32641602f, -0.047729492f},
    {-0.32202148f, -0.32312012f, -0.23547363f, -0.1998291f},
    {0.2286377f, 1.1209717f, 0.22705078f, -0.70141602f},
    {1.1247559f, 0.22692871f, -0.13720703f, -0.29626465f},
    {1.6118164f, -0.36767578f, -0.50524902f, 0.16723633f},
    {1.5181885f, -0.58496094f, -0.03125f, 0.075927734f},
    {-0.32385254f, -0.13964844f, -0.38842773f, -0.83959961f},
    {1.1390381f, -0.12792969f, -0.10107422f, 0.061889648f},
    {0.20043945f, -0.075683594f, -0.11547852f, -0.51623535f},
    {0.51831055f, -0.92590332f, -0.065063477f, -0.27575684f},
    {-1.097168f, -0.47497559f, -0.34265137f, 0.0053710938f},
    {-0.31274414f, -0.3338623f, -0.21118164f, -0.23181152f},
    {0.38842773f, -0.058959961f, -0.087158203f, -0.17346191f},
    {0.96887207f, -0.46923828f, 0.34436035f, -0.12438965f},
    {1.229126f, -0.31848145f, 0.038330078f, 0.023803711f},
    {1.0253906f, -0.40246582f, 0.18933105f, -0.018920898f},
    {-1.0411377f, -0.33874512f, -0.296875f, -0.041015625f},
    {1.1568604f, -0.22973633f, 0.013183594f, 0.03125f},
    {0.0091552734f, -0.27355957f, -0.036376953f, -0.84680176f},
    {-1.1160889f, -0.5078125f, -0.36169434f, 0.00061035156f},
    {-0.88745117f, -0.23901367f, -0.26318359f, 0.056152344f},
    {-0.33447266f, 0.45715332f, 0.72460938f, -0.13293457f},
    {1.0977783f, 0.23779297f, -0.083374023f, -0.33007812f},
    {1.5992432f, -0.34606934f, -0.47045898f, 0.12878418f},
    {1.164917f, -0.23937988f, 0.015869141f, 0.030517578f},
    {0.64355469f, -0.52124023f, 0.38134766f, -0.38537598f},
    {-0.93945312f, -0.41296387f, -0.3548584f, -0.055664062f},
    {0.89221191f, 0.3079834f, 0.052978516f, -0.30041504f},
    {1.2542725f, -0.34997559f, 0.047729492f, 0.020996094f},
    {1.3354492f, -0.45422363f, 0.081176758f, 0.01184082f},
    {0.0029296875f, -0.037841797f, -0.15405273f, 0.0390625f},
    {-0.99145508f, -0.29431152f, -0.28210449f, -0.033081055f},
    {-1.0389404f, -0.37438965f, -0.28527832f, 0.019897461f},
    {0.039794922f, -0.46948242f, 0.051147461f, -0.1138916f},
    {1.0858154f, 0.26782227f, -0.066040039f, -0.3515625f},
    {1.4737549f, -0.22900391f, -0.24621582f, -0.073364258f},
    {1.0655518f, -0.41784668f, 0.2043457f, -0.020629883f},
    {1.5808105f, -0.46960449f, -0.36706543f, 0.23754883f},
    {1.2253418f, -0.3137207f, 0.036865234f, 0.024169922f},
    {1.1456299f, -0.33654785f, 0.12304688f, 0.0050048828f},
    {-0.57617188f, -0.61108398f, -0.34814453f, -0.14172363f},
    {0.96057129f, -0.52807617f, 0.26062012f, -0.061157227f},
    {0.29907227f, -1.0494385f, 0.15856934f, -0.33935547f},
    {1.2441406f, -0.33728027f, 0.043945312f, 0.022094727f},
    {1.3809814f, -0.51428223f, 0.10168457f, 0.0064697266f},
    {1.239502f, -0.33154297f, 0.042114258f, 0.022583008f},
    {1.1765137f, -0.17297363f, -0.08996582f, 0.058837891f},
    {0.47045898f, -0.5559082f, 0.3470459f, -0.41467285f},
    {0.81774902f, -0.6907959f, 0.27453613f, -0.13110352f},
    {1.3527832f, -0.47705078f, 0.088867188f, 0.009765625f},
    {-0.12524414f, -1.1975098f, -0.098266602f, -0.42260742f},
    {1.269043f, -0.45727539f, 0.16687012f, -0.01171875f},
    {1.2557373f, 0.12060547f, -0.23376465f, -0.17541504f},
    {0.9708252f, 0.47338867f, -0.093261719f, -0.39831543f},
    {1.5489502f, -0.4119873f, -0.40942383f, 0.25378418f},
    {0.81066895f, 0.38647461f, 0.028198242f, -0.25500488f},
    {-0.28662109f, -0.89770508f, -0.23730469f, -0.50317383f},
    {1.1340332f, -0.49304199f, 0.23010254f, -0.030029297f},
    {0.56555176f, -0.78161621f, 0.21337891f, -0.19763184f},
    {1.3729248f, -0.50354004f, 0.097900391f, 0.0074462891f},
    {1.1971436f, -0.27880859f, 0.026733398f, 0.027099609f},
    {1.1884766f, -0.1875f, -0.086181641f, 0.057739258f},
    {1.0302734f, -0.41943359f, 0.19067383f, -0.021484375f},
    {1.1361084f, -0.12463379f, -0.10192871f, 0.062133789f},
    {0.20727539f, -1.1016846f, 0.083984375f, -0.37072754f},
    {1.2468262f, -0.34069824f, 0.044921875f, 0.021850586f},
    {1.0241699f, 0.39648438f, -0.092529297f, -0.36486816f},
    {0.87902832f, 0.40478516f, 0.0056152344f, -0.3190918f},
    {-0.010742188f, -0.95324707f, -0.065673828f, -0.5579834f},
    {0.75598145f, -0.63342285f, 0.33691406f, -0.15197754f},
    {1.5045166f, -0.1574707f, -0.40087891f, 0.030883789f},
    {1.5947266f, -0.49743652f, -0.34472656f, 0.22912598f},
    {0.65100098f, 0.36608887f, 0.094604492f, -0.13818359f},
};

int decode_vag(const unsigned char *vag, std::size_t length, std::int16_t *out, int max_frames,
               int *sample_rate)
{
    if (length < 48 || vag[0] != 'V' || vag[1] != 'A' || vag[2] != 'G' || vag[3] != 'p')
    {
        return 0;
    }
    auto be32 = [vag](int at) {
        return (u32(vag[at]) << 24) | (u32(vag[at + 1]) << 16) | (u32(vag[at + 2]) << 8) | u32(vag[at + 3]);
    };
    const u32 version = be32(4);
    std::size_t size = be32(12); // all channels
    if (sample_rate)
    {
        *sample_rate = static_cast<int>(be32(16));
    }
    if (size > length - 48)
    {
        size = length - 48;
    }
    // Vita/PS4/PS5 clips (version 0x00020001/0x00030000) are HE-VAG with the
    // channel count at 0x1E and 16-byte frames interleaved per channel.
    const bool hevag = version == 0x00020001u || version == 0x00030000u;
    int channels = hevag ? vag[0x1e] : 1;
    if (channels < 1 || channels > 2)
    {
        channels = 1;
    }
    const unsigned char *data = vag + 48;
    const std::size_t frames_total = size / 16;
    int hist[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
    int produced[2] = {0, 0};
    int last_loud = 0;
    for (std::size_t f = 0; f < frames_total; ++f)
    {
        const int ch = static_cast<int>(f % static_cast<std::size_t>(channels));
        const unsigned char *frame = data + f * 16;
        int index = (frame[0] >> 4) & 0xf;
        const int shift = frame[0] & 0xf;
        const int flag = frame[1] & 0xf;
        if (hevag)
        {
            index |= frame[1] & 0xf0;
        }
        if (index > 127 || (!hevag && index > 4))
        {
            index = 0;
        }
        const float *c = kHevagCoefs[index]; // indices 0..4 match classic VAG
        int *h = hist[ch];
        for (int i = 0; i < 28; ++i)
        {
            int sample = 0;
            if (flag < 7)
            {
                const int byte = frame[2 + i / 2];
                int nibble = (i & 1) ? (byte >> 4) : (byte & 0xf);
                if (nibble >= 8)
                {
                    nibble -= 16;
                }
                const int code = (nibble << 12) >> shift;
                sample = static_cast<int>(h[0] * c[0] + h[1] * c[1] + h[2] * c[2] + h[3] * c[3]) + code;
            }
            h[3] = h[2];
            h[2] = h[1];
            h[1] = h[0];
            h[0] = sample;
            const int n = produced[ch]++;
            if (n >= max_frames)
            {
                continue;
            }
            const int clamped = sample > 32767 ? 32767 : (sample < -32768 ? -32768 : sample);
            out[n * 2 + ch] = static_cast<std::int16_t>(clamped);
            if (channels == 1)
            {
                out[n * 2 + 1] = static_cast<std::int16_t>(clamped);
            }
            if (clamped > 40 || clamped < -40)
            {
                last_loud = n + 1 > last_loud ? n + 1 : last_loud;
            }
        }
    }
    int frames = produced[0] < max_frames ? produced[0] : max_frames;
    // Keep a short tail after the last audible sample.
    const int tail = last_loud + 2400;
    return tail < frames ? tail : frames;
}

int synth_cue(Cue cue, std::int16_t *out, int max_frames)
{
    // Short, soft cues in the spirit of the PS5 UI. These are stand-ins until
    // the console's own enter/back sounds are located (see NOTES.md).
    struct Partial
    {
        float f0, f1, amp;
    };
    Partial parts[3] = {};
    int nparts = 0;
    float duration = 0.08f;
    float decay = 22.0f;
    switch (cue)
    {
    case Cue::ChangePane:
    case Cue::CannotMove:
    case Cue::Move:
        // Soft, short "tick" for focus moves (rounded, not clicky).
        parts[0] = {1850.0f, 1650.0f, 0.10f};
        parts[1] = {3700.0f, 3300.0f, 0.025f};
        nparts = 2;
        duration = 0.045f;
        decay = 95.0f;
        break;
    case Cue::OpenMenu:
    case Cue::OpenDialog:
    case Cue::Yes:
    case Cue::Enter:
        parts[0] = {880.0f, 1320.0f, 0.18f};
        parts[1] = {1760.0f, 2640.0f, 0.06f};
        nparts = 2;
        duration = 0.16f;
        decay = 26.0f;
        break;
    case Cue::CloseMenu:
    case Cue::No:
    case Cue::Back:
        parts[0] = {1180.0f, 740.0f, 0.16f};
        parts[1] = {2360.0f, 1480.0f, 0.05f};
        nparts = 2;
        duration = 0.15f;
        decay = 28.0f;
        break;
    case Cue::SwitchOn:
    case Cue::SwitchOff:
        parts[0] = {1500.0f, 1700.0f, 0.12f};
        nparts = 1;
        duration = 0.06f;
        decay = 70.0f;
        break;
    case Cue::Error:
        parts[0] = {330.0f, 300.0f, 0.18f};
        parts[1] = {660.0f, 600.0f, 0.05f};
        nparts = 2;
        duration = 0.22f;
        decay = 14.0f;
        break;
    case Cue::Notify:
    case Cue::Count:
        parts[0] = {988.0f, 988.0f, 0.13f};
        parts[1] = {1318.5f, 1318.5f, 0.11f};
        parts[2] = {1975.5f, 1975.5f, 0.04f};
        nparts = 3;
        duration = 0.45f;
        decay = 7.0f;
        break;
    }
    int frames = static_cast<int>(duration * kCueRate);
    if (frames > max_frames)
    {
        frames = max_frames;
    }
    float phase[3] = {0, 0, 0};
    for (int i = 0; i < frames; ++i)
    {
        const float t = static_cast<float>(i) / kCueRate;
        const float attack = m::min(1.0f, t / 0.004f);
        const float env = attack * m::exp(-t * decay);
        float v = 0.0f;
        for (int p = 0; p < nparts; ++p)
        {
            const float k = t / duration;
            const float f = parts[p].f0 + (parts[p].f1 - parts[p].f0) * k;
            phase[p] += 2.0f * m::kPi * f / kCueRate;
            if (phase[p] > 2.0f * m::kPi)
            {
                phase[p] -= 2.0f * m::kPi;
            }
            v += parts[p].amp * m::sin(phase[p]);
        }
        // Done cue: second partial enters slightly later (two-note chime).
        if (cue == Cue::Notify && t < 0.09f)
        {
            v = parts[0].amp * m::sin(phase[0]);
        }
        const int sample = static_cast<int>(m::clamp(v * env, -1.0f, 1.0f) * 32000.0f);
        out[i * 2] = static_cast<std::int16_t>(sample);
        out[i * 2 + 1] = static_cast<std::int16_t>(sample);
    }
    return frames;
}

} // namespace ps5ui
