// Flan Saves' own car for the Garage's mod screen: a body lofted from cross-sections (one set of proportions per kind
// of car), wheels, lights, and the parts the mod slots fit as simple shapes, drawn by a small software rasterizer
// (z-buffer, per-pixel light, 2x2 supersampling) in the style of body3d.cpp. Not the game's model: it shows where a
// part goes and what the paint finish does. Freestanding: only malloc and free, its own math.
#include "car3d.hpp"

#include "backend.hpp"

#include <cstddef>
#include <cstdint>

extern "C"
{
    void *malloc(std::size_t size);
    void free(void *ptr);
}

namespace se
{
using namespace ps5ui;

namespace
{
// ---------------------------------------------------------------------------------------------------- math
constexpr float kPi = 3.14159265358979f;

float fsqrt(float x)
{
    if (x <= 0.0f) return 0.0f;
#if defined(__x86_64__)
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
#else
    return __builtin_sqrtf(x);
#endif
}
float fabsf_(float x) { return x < 0.0f ? -x : x; }
float fmin_(float a, float b) { return a < b ? a : b; }
float fmax_(float a, float b) { return a > b ? a : b; }
float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
float floorf_(float x)
{
    const int i = static_cast<int>(x);
    return static_cast<float>(x < static_cast<float>(i) ? i - 1 : i);
}
float fsin(float x)
{
    const float two_pi = 2.0f * kPi;
    x = x - two_pi * floorf_((x + kPi) / two_pi);
    if (x > kPi * 0.5f) x = kPi - x;
    else if (x < -kPi * 0.5f) x = -kPi - x;
    const float x2 = x * x;
    return x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f * (1.0f - x2 / 72.0f))));
}
float fcos(float x) { return fsin(x + kPi * 0.5f); }
float smooth(float e0, float e1, float x)
{
    const float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float powi(float x, int n)
{
    float r = 1.0f;
    for (int i = 0; i < n; ++i) r *= x;
    return r;
}

struct V3
{
    float x, y, z;
};
V3 v3(float x, float y, float z) { return V3{x, y, z}; }
V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
V3 norm(V3 a)
{
    const float l = fsqrt(dot(a, a));
    return l > 1e-12f ? mul(a, 1.0f / l) : v3(0, 1, 0);
}

unsigned mix32(unsigned h)
{
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

// ---------------------------------------------------------------------------------------------------- the mesh
enum Mat : unsigned char
{
    kPaintM,   // the body colour (or a respray slot's)
    kGlass,
    kTyre,
    kRim,
    kTrimM,    // black plastic
    kChrome,
    kLight,    // lit from inside: its own colour
    kColour,   // a plain colour (plates, stripes, calipers)
    kHole      // the dark between a rim's spokes
};

struct Tri
{
    int a, b, c;
    unsigned char mat;
    unsigned char hl;
    Color col;
};

constexpr int kMaxVerts = 24000;
constexpr int kMaxTris = 40000;

struct Mesh
{
    V3 *p = nullptr, *n = nullptr;
    Tri *t = nullptr;
    int nv = 0, nt = 0;
};
Mesh g_mesh;

// what the next triangles are
unsigned char g_mat = kPaintM;
unsigned char g_hl = 0;
Color g_col = rgb(160, 164, 172);

void set(unsigned char mat, Color col, bool hl)
{
    g_mat = mat;
    g_col = col;
    g_hl = hl ? 1 : 0;
}

int vert(V3 p)
{
    if (g_mesh.nv >= kMaxVerts) return g_mesh.nv - 1;
    g_mesh.p[g_mesh.nv] = p;
    return g_mesh.nv++;
}

void tri(int a, int b, int c)
{
    if (g_mesh.nt >= kMaxTris) return;
    g_mesh.t[g_mesh.nt++] = Tri{a, b, c, g_mat, g_hl, g_col};
}
void quad(int a, int b, int c, int d)
{
    tri(a, b, c);
    tri(a, c, d);
}

// an axis-aligned box (its own corners, so its faces stay flat)
void box(V3 c, V3 h)
{
    static const int f[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    for (const auto &face : f)
    {
        int idx[4];
        for (int k = 0; k < 4; ++k)
        {
            const int q = face[k];
            idx[k] = vert(v3(c.x + ((q & 4) ? h.x : -h.x), c.y + ((q & 2) ? h.y : -h.y), c.z + ((q & 1) ? h.z : -h.z)));
        }
        quad(idx[0], idx[1], idx[2], idx[3]);
    }
}

// a cylinder along an axis (0 x, 1 y, 2 z) with its ends closed
void cylinder(int axis, V3 c, float r, float half, int segs)
{
    const int base = g_mesh.nv;
    for (int e = 0; e < 2; ++e)
        for (int j = 0; j < segs; ++j)
        {
            const float a = 2.0f * kPi * j / segs, u = fcos(a) * r, w = fsin(a) * r, d = e ? half : -half;
            vert(axis == 0 ? v3(c.x + d, c.y + u, c.z + w) : axis == 1 ? v3(c.x + u, c.y + d, c.z + w) : v3(c.x + u, c.y + w, c.z + d));
        }
    for (int j = 0; j < segs; ++j)
    {
        const int j2 = (j + 1) % segs;
        quad(base + j, base + j2, base + segs + j2, base + segs + j);
    }
    for (int e = 0; e < 2; ++e)
    {
        const V3 cc = axis == 0 ? v3(c.x + (e ? half : -half), c.y, c.z) : axis == 1 ? v3(c.x, c.y + (e ? half : -half), c.z)
                                                                                   : v3(c.x, c.y, c.z + (e ? half : -half));
        const int ce = vert(cc);
        for (int j = 0; j < segs; ++j) tri(ce, base + e * segs + j, base + e * segs + (j + 1) % segs);
    }
}

void normals()
{
    for (int i = 0; i < g_mesh.nv; ++i) g_mesh.n[i] = v3(0, 0, 0);
    for (int k = 0; k < g_mesh.nt; ++k)
    {
        const Tri &t = g_mesh.t[k];
        const V3 n = cross(sub(g_mesh.p[t.b], g_mesh.p[t.a]), sub(g_mesh.p[t.c], g_mesh.p[t.a]));
        g_mesh.n[t.a] = add(g_mesh.n[t.a], n);
        g_mesh.n[t.b] = add(g_mesh.n[t.b], n);
        g_mesh.n[t.c] = add(g_mesh.n[t.c], n);
    }
    for (int i = 0; i < g_mesh.nv; ++i) g_mesh.n[i] = norm(g_mesh.n[i]);
}

// ---------------------------------------------------------------------------------------------------- the shapes
// Proportions (metres; u runs 0 at the front bumper to 1 at the rear): the windscreen from u = xa to xb, the roof to
// xc, the rear glass down to xd.
struct Shape
{
    float L, W, roof, sill, belt, hood, deck, wheel, base;
    float xa, xb, xc, xd;
    bool bed, van;
};
const Shape kShapes[] = {
    {4.55f, 1.86f, 1.30f, 0.30f, 0.86f, 0.80f, 0.86f, 0.34f, 2.70f, 0.30f, 0.44f, 0.66f, 0.86f, false, false}, // 0 coupe
    {4.85f, 1.86f, 1.42f, 0.30f, 0.90f, 0.82f, 0.88f, 0.34f, 2.85f, 0.30f, 0.43f, 0.70f, 0.84f, false, false}, // 1 sedan
    {4.95f, 1.92f, 1.32f, 0.30f, 0.88f, 0.86f, 0.86f, 0.36f, 2.80f, 0.36f, 0.48f, 0.68f, 0.86f, false, false}, // 2 muscle
    {4.45f, 1.94f, 1.18f, 0.24f, 0.78f, 0.66f, 0.80f, 0.36f, 2.65f, 0.30f, 0.46f, 0.62f, 0.84f, false, false}, // 3 sports
    {4.60f, 2.02f, 1.12f, 0.20f, 0.74f, 0.58f, 0.78f, 0.37f, 2.70f, 0.26f, 0.44f, 0.58f, 0.88f, false, false}, // 4 super
    {4.80f, 1.96f, 1.80f, 0.46f, 1.12f, 1.06f, 1.10f, 0.40f, 2.85f, 0.26f, 0.38f, 0.86f, 0.97f, false, false}, // 5 suv
    {5.40f, 2.00f, 1.86f, 0.52f, 1.14f, 1.10f, 1.14f, 0.42f, 3.30f, 0.26f, 0.37f, 0.50f, 0.55f, true, false},  // 6 pickup
    {5.10f, 2.00f, 2.10f, 0.42f, 1.10f, 1.02f, 1.10f, 0.36f, 3.20f, 0.12f, 0.24f, 0.95f, 0.995f, false, true},  // 7 van
};
constexpr int kShapeCount = static_cast<int>(sizeof kShapes / sizeof kShapes[0]);

struct Body
{
    const Shape *s;
    float top(float u) const
    {
        // the hood, rising into the windscreen's base; the deck, rising into the rear glass
        if (u < 0.5f) return lerpf(s->hood, s->belt, smooth(0.0f, s->xa, u)) - 0.10f * (1.0f - smooth(0.0f, 0.05f, u));
        return lerpf(s->deck, s->belt, 1.0f - smooth(s->xd, 1.0f, u)) - 0.10f * smooth(0.95f, 1.0f, u);
    }
    float cabin(float u) const { return smooth(s->xa, s->xb, u) * (1.0f - smooth(s->xc, s->xd, u)); }
    float halfw(float u) const
    {
        const float e = smooth(0.0f, 0.08f, u) * smooth(1.0f, 0.92f, u);
        return s->W * 0.5f * (0.86f + 0.14f * e);
    }
    float x(float u) const { return s->L * (0.5f - u); }
    float u_of(float x) const { return 0.5f - x / s->L; }
};

// ---------------------------------------------------------------------------------------------------- building
void build_body(const Body &b, const CarLook &look)
{
    const Shape &s = *b.s;
    constexpr int kSections = 44, kHalf = 9, kSegs = 2 * (kHalf - 1);
    const int base = g_mesh.nv;
    unsigned char segmat[kSections][kHalf - 1];
    for (int i = 0; i < kSections; ++i)
    {
        const float u = static_cast<float>(i) / (kSections - 1);
        const float w = b.halfw(u), top = b.top(u), c = b.cabin(u);
        const float bot = s.sill + 0.10f * (1.0f - smooth(0.0f, 0.10f, u) * smooth(1.0f, 0.90f, u));
        const float roofy = top + (s.roof - top) * c;
        const float gw = w * 0.84f;
        const float hy[kHalf] = {bot, bot, bot + 0.07f, top - 0.07f, top, top + 0.002f, top + (roofy - top) * 0.90f, roofy, roofy};
        const float hz[kHalf] = {0.0f, w * 0.90f, w, w, w * 0.95f, gw, gw - w * 0.10f * c, lerpf(gw, w * 0.66f, c), 0.0f};
        for (int j = 0; j < kSegs; ++j)
        {
            const int k = j <= kHalf - 1 ? j : kSegs - j;
            const float z = j <= kHalf - 1 ? hz[k] : -hz[k];
            vert(v3(b.x(u), hy[k], z));
        }
        const bool ramp = (u > s.xa - 0.01f && u < s.xb + 0.01f) || (u > s.xc - 0.01f && u < s.xd + 0.01f);
        for (int k = 0; k < kHalf - 1; ++k) segmat[i][k] = kPaintM;
        if (c > 0.20f && (!s.van || u < 0.42f)) segmat[i][5] = kGlass;   // the side windows (a van's only at the front)
        if (c > 0.05f && ramp && !s.van) segmat[i][7] = segmat[i][6] = kGlass;   // the windscreen and the rear glass
        if (s.van && c > 0.05f && u < s.xb + 0.01f) segmat[i][7] = segmat[i][6] = kGlass;
        segmat[i][0] = kTrimM;                                 // the underside
    }
    for (int i = 0; i + 1 < kSections; ++i)
        for (int j = 0; j < kSegs; ++j)
        {
            const int k = j < kHalf - 1 ? j : kSegs - 1 - j;   // the half segment this ring segment mirrors
            const unsigned char m = segmat[i][k];
            set(m, m == kPaintM ? look.paint : rgb(0, 0, 0), false);
            const int j2 = (j + 1) % kSegs;
            const int a = base + i * kSegs + j, bb = base + i * kSegs + j2;
            const int c = base + (i + 1) * kSegs + j, d = base + (i + 1) * kSegs + j2;
            tri(a, c, bb);
            tri(bb, c, d);
        }
    // the nose and the tail
    set(kPaintM, look.paint, false);
    for (int e = 0; e < 2; ++e)
    {
        const int ring = base + (e ? (kSections - 1) * kSegs : 0);
        V3 cc = v3(0, 0, 0);
        for (int j = 0; j < kSegs; ++j) cc = add(cc, g_mesh.p[ring + j]);
        cc = mul(cc, 1.0f / kSegs);
        cc.x += e ? -0.03f : 0.03f;
        const int ce = vert(cc);
        for (int j = 0; j < kSegs; ++j)
        {
            if (e) tri(ce, ring + j, ring + (j + 1) % kSegs);
            else tri(ce, ring + (j + 1) % kSegs, ring + j);
        }
    }
    // a pickup's bed: its floor, dark, between the walls
    if (s.bed)
    {
        const bool hl = look.highlight == kCarBed;
        if (look.tint_set[kCarBed]) set(kColour, look.tint[kCarBed], hl);
        else set(kTrimM, rgb(0, 0, 0), hl);
        const float x0 = b.x(s.xd + 0.02f), x1 = b.x(0.985f), bw = b.halfw(0.8f), wall = 0.30f;
        box(v3((x0 + x1) * 0.5f, s.deck + 0.004f, 0), v3((x0 - x1) * 0.5f, 0.004f, bw - 0.09f));
        // its walls and the tailgate, in the body colour
        set(kPaintM, look.paint, false);
        for (int side = -1; side <= 1; side += 2)
            box(v3((x0 + x1) * 0.5f, s.deck + wall * 0.5f, side * (bw - 0.045f)), v3((x0 - x1) * 0.5f + 0.02f, wall * 0.5f, 0.045f));
        box(v3(x1 - 0.02f, s.deck + wall * 0.5f, 0), v3(0.04f, wall * 0.5f, bw - 0.02f));
        box(v3(x0 + 0.02f, s.deck + wall * 0.5f, 0), v3(0.04f, wall * 0.5f, bw - 0.02f));
    }
}

void build_wheel(const Shape &s, const CarLook &look, float x, float side)
{
    const float r = s.wheel, tw = 0.24f;
    const float zc = side * (s.W * 0.5f - tw * 0.40f);
    set(kTyre, rgb(0, 0, 0), false);
    cylinder(2, v3(x, r, zc), r, tw * 0.5f, 30);
    // the rim on the outer face: its spokes, the dark between them, the lip
    const float zf = zc + side * (tw * 0.5f + 0.004f);
    const float rr = r * clampf(0.66f + 0.10f * look.rim_size, 0.52f, 0.80f);
    const unsigned st = mix32(static_cast<unsigned>(look.rim_style) * 2654435761u);
    const int spokes = look.rim_style ? 5 + static_cast<int>(st % 6) : 5;
    const float thick = 0.18f + 0.12f * static_cast<float>((st >> 8) % 3);
    const bool hl = look.highlight == kCarHlWheels;
    constexpr int kSteps = 60;
    const int hub = vert(v3(x, r, zf + side * 0.012f));
    int ring_in[kSteps], ring_out[kSteps], ring_lip[kSteps];
    for (int j = 0; j < kSteps; ++j)
    {
        const float a = 2.0f * kPi * j / kSteps;
        ring_in[j] = vert(v3(x + fcos(a) * rr * 0.22f, r + fsin(a) * rr * 0.22f, zf + side * 0.008f));
        ring_out[j] = vert(v3(x + fcos(a) * rr * 0.86f, r + fsin(a) * rr * 0.86f, zf));
        ring_lip[j] = vert(v3(x + fcos(a) * rr, r + fsin(a) * rr, zf - side * 0.004f));
    }
    for (int j = 0; j < kSteps; ++j)
    {
        const int j2 = (j + 1) % kSteps;
        const float a = 2.0f * kPi * (j + 0.5f) / kSteps;
        float ph = a * spokes / (2.0f * kPi);
        ph -= floorf_(ph);
        const bool spoke = ph < thick || ph > 1.0f - thick * 0.25f;
        set(kRim, look.rim, hl);
        if (side > 0) tri(hub, ring_in[j], ring_in[j2]);
        else tri(hub, ring_in[j2], ring_in[j]);
        set(spoke ? kRim : kHole, spoke ? look.rim : rgb(10, 10, 12), hl);
        if (side > 0) quad(ring_in[j], ring_out[j], ring_out[j2], ring_in[j2]);
        else quad(ring_in[j], ring_in[j2], ring_out[j2], ring_out[j]);
        set(kRim, look.rim, hl);
        if (side > 0) quad(ring_out[j], ring_lip[j], ring_lip[j2], ring_out[j2]);
        else quad(ring_out[j], ring_out[j2], ring_lip[j2], ring_lip[j]);
    }
    // the caliper behind the spokes
    set(kColour, look.caliper, look.highlight == kCarHlCalipers);
    box(v3(x + rr * 0.45f, r + rr * 0.30f, zf - side * 0.03f), v3(0.05f, 0.08f, 0.015f));
    // tyre lettering on the sidewall
    if (look.tyre_letters)
    {
        set(kColour, rgb(235, 235, 235), hl);
        for (int j = 0; j < 40; ++j)
        {
            if ((j / 3) % 2) continue;
            const float a0 = 2.0f * kPi * j / 40, a1 = 2.0f * kPi * (j + 1) / 40;
            const float r0 = r * 0.83f, r1 = r * 0.92f, z = zf - side * 0.002f;
            const int p0 = vert(v3(x + fcos(a0) * r0, r + fsin(a0) * r0, z)), p1 = vert(v3(x + fcos(a0) * r1, r + fsin(a0) * r1, z));
            const int p2 = vert(v3(x + fcos(a1) * r1, r + fsin(a1) * r1, z)), p3 = vert(v3(x + fcos(a1) * r0, r + fsin(a1) * r0, z));
            if (side > 0) quad(p0, p1, p2, p3);
            else quad(p0, p3, p2, p1);
        }
    }
}

void build_parts(const Body &b, const CarLook &look)
{
    const Shape &s = *b.s;
    const float F = s.L * 0.5f, R = -s.L * 0.5f, hw = s.W * 0.5f;
    const float hf = b.top(0.03f), hr = b.top(0.97f);
    auto on = [&](int p) { return look.part[p] != 0; };
    auto var = [&](int p, int n) { return static_cast<int>((look.part[p] - 1) % n); };
    auto hlp = [&](int p) { return look.highlight == p; };
    // a part in its own material, or in the colour a respray slot gave it
    auto use = [&](int p, unsigned char def) {
        if (look.tint_set[p]) set(kColour, look.tint[p], hlp(p));
        else set(def, def == kPaintM ? look.paint : rgb(0, 0, 0), hlp(p));
    };
    // lights
    set(kLight, look.light_front, look.highlight == kCarHlLightsF);
    for (int side = -1; side <= 1; side += 2) box(v3(F - 0.06f, hf - 0.08f, side * (hw - 0.26f)), v3(0.06f, 0.05f, 0.17f));
    set(kLight, look.light_rear, look.highlight == kCarHlLightsR);
    for (int side = -1; side <= 1; side += 2) box(v3(R + 0.05f, hr - 0.09f, side * (hw - 0.24f)), v3(0.05f, 0.05f, 0.18f));
    // grille (always there: the part only changes its look)
    use(kCarGrille, on(kCarGrille) && var(kCarGrille, 2) ? kChrome : kTrimM);
    box(v3(F - 0.02f, hf - 0.17f, 0), v3(0.03f, 0.08f + (on(kCarGrille) ? 0.02f * var(kCarGrille, 3) : 0.0f), hw * 0.42f));
    if (on(kCarBumperF))
    {
        use(kCarBumperF, kPaintM);
        const int v = var(kCarBumperF, 3);
        box(v3(F + 0.03f + 0.02f * v, s.sill + 0.15f, 0), v3(0.09f + 0.02f * v, 0.12f + 0.02f * (v % 2), hw * 0.97f));
    }
    if (on(kCarBumperR))
    {
        use(kCarBumperR, kPaintM);
        const int v = var(kCarBumperR, 3);
        box(v3(R - 0.03f - 0.02f * v, s.sill + 0.15f, 0), v3(0.09f + 0.02f * v, 0.12f + 0.02f * (v % 2), hw * 0.97f));
    }
    if (on(kCarSplitter))
    {
        use(kCarSplitter, kTrimM);
        box(v3(F + 0.10f + 0.03f * var(kCarSplitter, 2), s.sill + 0.015f, 0), v3(0.10f, 0.014f, hw * 0.90f));
    }
    if (on(kCarCanards))
    {
        use(kCarCanards, kTrimM);
        for (int side = -1; side <= 1; side += 2) box(v3(F + 0.06f, s.sill + 0.22f, side * (hw * 0.86f)), v3(0.07f, 0.01f, 0.09f));
    }
    if (on(kCarSkirts))
    {
        use(kCarSkirts, kPaintM);
        for (int side = -1; side <= 1; side += 2)
            box(v3(0, s.sill + 0.03f, side * (hw + 0.012f)), v3(s.base * 0.5f - s.wheel * 1.05f, 0.06f + 0.02f * var(kCarSkirts, 2), 0.025f));
    }
    if (on(kCarSideSteps))
    {
        use(kCarSideSteps, kTrimM);
        for (int side = -1; side <= 1; side += 2)
            box(v3(0, s.sill - 0.04f, side * (hw + 0.07f)), v3(s.base * 0.5f - s.wheel * 1.1f, 0.025f, 0.07f));
    }
    if (on(kCarSpoiler))
    {
        const int v = var(kCarSpoiler, 4);
        const float h = 0.10f + 0.07f * v, x = R + 0.24f;
        use(kCarSpoiler, kTrimM);
        for (int side = -1; side <= 1; side += 2) box(v3(x, hr + h * 0.5f, side * hw * 0.52f), v3(0.03f, h * 0.5f, 0.02f));
        use(kCarSpoiler, kPaintM);
        box(v3(x - 0.03f, hr + h + 0.02f, 0), v3(0.13f + 0.02f * (v % 2), 0.022f, hw * 0.86f));
    }
    const float roof_front = b.x(s.xb), roof_back = b.x(s.xc);
    if (on(kCarRoofSpoiler))
    {
        use(kCarRoofSpoiler, kPaintM);
        box(v3(roof_back - 0.04f, s.roof + 0.012f, 0), v3(0.09f, 0.014f, hw * 0.58f));
    }
    if (on(kCarDiffuser))
    {
        use(kCarDiffuser, kTrimM);
        box(v3(R + 0.10f, s.sill + 0.01f, 0), v3(0.12f, 0.02f, hw * 0.70f));
        for (int k = -2; k <= 2; ++k) box(v3(R + 0.10f, s.sill + 0.05f, k * hw * 0.25f), v3(0.11f, 0.05f, 0.008f));
    }
    if (on(kCarBonnet))
    {
        const int v = var(kCarBonnet, 3);
        use(kCarBonnet, kPaintM);
        const float x = lerpf(F, b.x(s.xa), 0.45f);
        box(v3(x, b.top(b.u_of(x)) + 0.02f + 0.015f * v, 0), v3(s.L * 0.08f, 0.03f + 0.015f * v, hw * 0.24f));
    }
    if (on(kCarIntakes))
    {
        use(kCarIntakes, kTrimM);
        const float x = lerpf(F, b.x(s.xa), 0.30f);
        for (int side = -1; side <= 1; side += 2) box(v3(x, b.top(b.u_of(x)) + 0.012f, side * hw * 0.50f), v3(0.12f, 0.014f, 0.08f));
    }
    if (on(kCarHoodCatches))
    {
        use(kCarHoodCatches, kChrome);
        for (int side = -1; side <= 1; side += 2) box(v3(F - 0.16f, hf + 0.02f, side * hw * 0.62f), v3(0.03f, 0.02f, 0.03f));
    }
    if (on(kCarExhaust))
    {
        use(kCarExhaust, kChrome);
        const int n = 1 + var(kCarExhaust, 4);
        for (int k = 0; k < n; ++k)
        {
            const float z = n == 1 ? hw * 0.55f : lerpf(-hw * 0.55f, hw * 0.55f, static_cast<float>(k) / (n - 1));
            cylinder(0, v3(R - 0.04f, s.sill + 0.06f, z), 0.045f, 0.08f, 14);
        }
    }
    if (on(kCarBullbar))
    {
        use(kCarBullbar, var(kCarBullbar, 2) ? kChrome : kTrimM);
        for (int side = -1; side <= 1; side += 2) cylinder(1, v3(F + 0.20f, s.sill + 0.30f, side * hw * 0.45f), 0.03f, 0.30f, 10);
        cylinder(2, v3(F + 0.20f, s.sill + 0.58f, 0), 0.03f, hw * 0.50f, 10);
        cylinder(2, v3(F + 0.20f, s.sill + 0.20f, 0), 0.03f, hw * 0.60f, 10);
    }
    if (on(kCarSkidplate))
    {
        use(kCarSkidplate, kChrome);
        box(v3(F - 0.10f, s.sill - 0.02f, 0), v3(0.30f, 0.012f, hw * 0.60f));
    }
    if (on(kCarSnorkel))
    {
        use(kCarSnorkel, kTrimM);
        const float x = b.x(s.xa) + 0.04f;
        cylinder(1, v3(x, (b.top(s.xa) + s.roof) * 0.5f, hw + 0.05f), 0.05f, (s.roof - b.top(s.xa)) * 0.5f + 0.05f, 12);
    }
    if (on(kCarWings))
    {
        use(kCarWings, kPaintM);
        for (int fx = -1; fx <= 1; fx += 2)
            for (int side = -1; side <= 1; side += 2)
                box(v3(fx * s.base * 0.5f, s.wheel * 2.0f + 0.02f, side * (hw + 0.03f)), v3(s.wheel * 1.05f, 0.05f, 0.05f));
    }
    // mirrors (always there: the part only changes them)
    {
        use(kCarMirrors, kPaintM);
        const float x = b.x(s.xa) - 0.12f, y = b.top(s.xa) + 0.12f;
        for (int side = -1; side <= 1; side += 2) box(v3(x, y, side * (hw + 0.05f)), v3(0.06f, 0.05f, 0.07f));
    }
    if (on(kCarTrim) || look.tint_set[kCarTrim])
    {
        use(kCarTrim, var(kCarTrim, 2) ? kTrimM : kChrome);
        for (int side = -1; side <= 1; side += 2) box(v3(0, s.belt - 0.10f, side * (hw + 0.004f)), v3(s.L * 0.40f, 0.012f, 0.006f));
    }
    if (on(kCarRoof))
    {
        use(kCarRoof, var(kCarRoof, 2) ? kTrimM : kPaintM);
        box(v3((roof_front + roof_back) * 0.5f, s.roof + 0.006f, 0), v3((roof_front - roof_back) * 0.5f, 0.008f, hw * 0.62f));
    }
    if (on(kCarRoofRack))
    {
        use(kCarRoofRack, kTrimM);
        const float len = (roof_front - roof_back) * 0.5f, mid = (roof_front + roof_back) * 0.5f;
        for (int side = -1; side <= 1; side += 2) box(v3(mid, s.roof + 0.05f, side * hw * 0.56f), v3(len, 0.02f, 0.025f));
        for (int k = -1; k <= 1; ++k) box(v3(mid + k * len * 0.6f, s.roof + 0.075f, 0), v3(0.025f, 0.012f, hw * 0.58f));
        if (var(kCarRoofRack, 2)) box(v3(mid, s.roof + 0.15f, 0), v3(len * 0.6f, 0.07f, hw * 0.40f));
    }
    if (on(kCarRoofLights))
    {
        use(kCarRoofLights, kTrimM);
        box(v3(roof_front - 0.06f, s.roof + 0.06f, 0), v3(0.05f, 0.04f, hw * 0.62f));
        set(kLight, rgb(255, 250, 225), hlp(kCarRoofLights));
        for (int k = -3; k <= 3; ++k) box(v3(roof_front - 0.005f, s.roof + 0.06f, k * hw * 0.17f), v3(0.006f, 0.025f, 0.05f));
    }
    if (on(kCarRoofScoop))
    {
        use(kCarRoofScoop, kPaintM);
        box(v3(roof_front - 0.25f, s.roof + 0.05f, 0), v3(0.18f, 0.05f, 0.16f));
    }
    if (on(kCarAerial))
    {
        use(kCarAerial, kTrimM);
        cylinder(1, v3(R + 0.45f, hr + 0.32f, -hw * 0.80f), 0.008f, 0.32f, 6);
    }
    if (on(kCarTowing))
    {
        use(kCarTowing, kChrome);
        box(v3(R - 0.10f, s.sill + 0.02f, 0), v3(0.10f, 0.03f, 0.04f));
        cylinder(1, v3(R - 0.18f, s.sill + 0.07f, 0), 0.03f, 0.03f, 10);
    }
    if (on(kCarBed) && s.bed)
    {
        use(kCarBed, kTrimM);
        const float x = b.x(s.xd) - 0.10f;
        for (int side = -1; side <= 1; side += 2) cylinder(1, v3(x, s.deck + 0.25f, side * hw * 0.80f), 0.03f, 0.25f, 10);
        cylinder(2, v3(x, s.deck + 0.50f, 0), 0.03f, hw * 0.80f, 10);
        if (var(kCarBed, 2)) box(v3(lerpf(x, R, 0.5f), s.deck + 0.12f, 0), v3((x - R) * 0.42f, 0.12f, hw * 0.55f));
    }
    if (on(kCarRollcage))
    {
        use(kCarRollcage, kTrimM);
        const float x = (roof_front + roof_back) * 0.5f;
        for (int side = -1; side <= 1; side += 2) cylinder(1, v3(x, (s.belt + s.roof) * 0.5f, side * hw * 0.50f), 0.025f, (s.roof - s.belt) * 0.48f, 8);
        cylinder(2, v3(x, s.roof - 0.05f, 0), 0.025f, hw * 0.50f, 8);
    }
    if (on(kCarLivery))
    {
        // two stripes over the hood, the roof and the deck
        set(kColour, look.livery, hlp(kCarLivery));
        const int v = var(kCarLivery, 3);
        const float off = 0.10f + 0.06f * v, half = 0.05f + 0.02f * (v % 2);
        for (int side = -1; side <= 1; side += 2)
        {
            const float x0 = F - 0.05f, x1 = b.x(s.xa) + 0.05f;
            box(v3((x0 + x1) * 0.5f, b.top(b.u_of((x0 + x1) * 0.5f)) + 0.004f, side * off), v3((x0 - x1) * 0.5f, 0.004f, half));
            box(v3((roof_front + roof_back) * 0.5f, s.roof + 0.004f, side * off), v3((roof_front - roof_back) * 0.5f, 0.004f, half));
            if (!s.bed && !s.van)
            {
                const float r0 = b.x(s.xd) - 0.05f, r1 = R + 0.06f;
                box(v3((r0 + r1) * 0.5f, b.top(b.u_of((r0 + r1) * 0.5f)) + 0.004f, side * off), v3((r0 - r1) * 0.5f, 0.004f, half));
            }
        }
    }
    // the plates (their design's colour when a plate slot is fitted)
    set(kColour, look.tint_set[kCarPlate] ? look.tint[kCarPlate] : rgb(232, 232, 228), look.highlight == kCarPlate);
    box(v3(F + (on(kCarBumperF) ? 0.13f : 0.01f), s.sill + 0.16f, 0), v3(0.01f, 0.06f, 0.16f));
    box(v3(R - (on(kCarBumperR) ? 0.13f : 0.01f), s.sill + 0.22f, 0), v3(0.01f, 0.07f, 0.17f));
}

void build(const CarLook &look)
{
    g_mesh.nv = g_mesh.nt = 0;
    const int si = look.shape >= 0 && look.shape < kShapeCount ? look.shape : 1;
    Body b{&kShapes[si]};
    const Shape &s = *b.s;
    build_body(b, look);
    for (int fx = -1; fx <= 1; fx += 2)
        for (int side = -1; side <= 1; side += 2) build_wheel(s, look, fx * s.base * 0.5f, static_cast<float>(side));
    build_parts(b, look);
    normals();
}

// ---------------------------------------------------------------------------------------------------- drawing
using u32 = std::uint32_t;
struct Px
{
    float z;
    u32 c;
};
struct Cache
{
    CarLook look{};
    int w = 0, h = 0;
    bool valid = false;
    u32 *rgba = nullptr;
    float shadow_x = 0, shadow_w = 0, shadow_y = 0;
};
Cache g_cache;
Px *g_buf = nullptr;
int g_buf_n = 0;

inline u32 pack(float r, float g, float b)
{
    const int R = static_cast<int>(clampf(r, 0, 1) * 255.0f + 0.5f), G = static_cast<int>(clampf(g, 0, 1) * 255.0f + 0.5f),
              B = static_cast<int>(clampf(b, 0, 1) * 255.0f + 0.5f);
    return 0xFF000000u | static_cast<u32>(B) << 16 | static_cast<u32>(G) << 8 | static_cast<u32>(R);
}

// the studio around the car, as a reflection: a bright ceiling, a dark floor
float env(float ny) { return lerpf(0.10f, 0.95f, smooth(-0.25f, 0.55f, ny)); }

void render(const CarLook &look, int w, int h)
{
    build(look);
    const int W = w * 2, Hh = h * 2;
    if (g_buf_n < W * Hh)
    {
        free(g_buf);
        g_buf = static_cast<Px *>(malloc(sizeof(Px) * static_cast<std::size_t>(W) * Hh));
        g_buf_n = g_buf ? W * Hh : 0;
    }
    if (!g_buf) return;
    for (int i = 0; i < W * Hh; ++i) g_buf[i] = Px{1e9f, 0};
    static V3 *vp = nullptr, *vn = nullptr;
    if (!vp) vp = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vn) vn = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vp || !vn) return;
    // turn (yaw) and look down a little (pitch); x right, y up, z towards the viewer
    const float cy = fcos(look.yaw), sy = -fsin(look.yaw), pitch = 0.32f, cp = fcos(pitch), sp = fsin(pitch);
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        const V3 p = g_mesh.p[i], n = g_mesh.n[i];
        const V3 a = v3(p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy);
        const V3 an = v3(n.x * cy + n.z * sy, n.y, -n.x * sy + n.z * cy);
        vp[i] = v3(a.x, a.y * cp - a.z * sp, a.y * sp + a.z * cp);
        vn[i] = v3(an.x, an.y * cp - an.z * sp, an.y * sp + an.z * cp);
        minx = fmin_(minx, vp[i].x);
        maxx = fmax_(maxx, vp[i].x);
        miny = fmin_(miny, vp[i].y);
        maxy = fmax_(maxy, vp[i].y);
    }
    const float scale = fmin_(W * 0.90f / (maxx - minx), Hh * 0.80f / (maxy - miny));
    const float cx = W * 0.5f - (minx + maxx) * 0.5f * scale, base = Hh * 0.50f + (miny + maxy) * 0.5f * scale;
    const V3 L = norm(v3(-0.35f, 0.80f, 0.50f)), L2 = norm(v3(0.6f, 0.3f, -0.2f)), Hv = norm(add(L, v3(0, 0, 1)));
    const float pr = look.paint.r / 255.0f, pg = look.paint.g / 255.0f, pb = look.paint.b / 255.0f;
    for (int k = 0; k < g_mesh.nt; ++k)
    {
        const Tri &t = g_mesh.t[k];
        const int i0 = t.a, i1 = t.b, i2 = t.c;
        const float x0 = cx + vp[i0].x * scale, y0 = base - vp[i0].y * scale;
        const float x1 = cx + vp[i1].x * scale, y1 = base - vp[i1].y * scale;
        const float x2 = cx + vp[i2].x * scale, y2 = base - vp[i2].y * scale;
        const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (fabsf_(area) < 1e-6f) continue;
        int bx0 = static_cast<int>(fmin_(x0, fmin_(x1, x2))), bx1 = static_cast<int>(fmax_(x0, fmax_(x1, x2))) + 1;
        int by0 = static_cast<int>(fmin_(y0, fmin_(y1, y2))), by1 = static_cast<int>(fmax_(y0, fmax_(y1, y2))) + 1;
        if (bx0 < 0) bx0 = 0;
        if (by0 < 0) by0 = 0;
        if (bx1 > W) bx1 = W;
        if (by1 > Hh) by1 = Hh;
        const float inv = 1.0f / area;
        // the paint of this triangle: the body's own, or the part's
        const bool own = t.mat == kPaintM && t.col.r == look.paint.r && t.col.g == look.paint.g && t.col.b == look.paint.b;
        const float br = own ? pr : t.col.r / 255.0f, bgc = own ? pg : t.col.g / 255.0f, bb = own ? pb : t.col.b / 255.0f;
        for (int py = by0; py < by1; ++py)
            for (int px = bx0; px < bx1; ++px)
            {
                const float fx = px + 0.5f, fy = py + 0.5f;
                const float w0 = ((x1 - fx) * (y2 - fy) - (x2 - fx) * (y1 - fy)) * inv;
                const float w1 = ((x2 - fx) * (y0 - fy) - (x0 - fx) * (y2 - fy)) * inv;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const float z = -(w0 * vp[i0].z + w1 * vp[i1].z + w2 * vp[i2].z);
                Px &o = g_buf[py * W + px];
                if (z >= o.z) continue;
                V3 n = norm(add(add(mul(vn[i0], w0), mul(vn[i1], w1)), mul(vn[i2], w2)));
                if (n.z < 0) n = mul(n, -1.0f);
                const float dif = fmax_(0.0f, dot(n, L)), dif2 = fmax_(0.0f, dot(n, L2));
                const float sp1 = fmax_(0.0f, dot(n, Hv));
                const float ry = 2.0f * n.z * n.y;   // the reflected view ray's height (view along -z)
                const float rim = powi(1.0f - fmax_(0.0f, n.z), 3);
                float r = br, g = bgc, bl = bb, ks = 0.2f, kr = 0.0f;
                int shin = 4;
                switch (t.mat)
                {
                case kPaintM:
                    switch (look.finish)
                    {
                    case 1: ks = 0.40f; shin = 5; kr = 0.10f; break;                                  // metallic
                    case 2: ks = 0.03f; shin = 2; kr = 0.0f; break;                                   // matte
                    case 3: ks = 0.14f; shin = 3; kr = 0.03f; break;                                  // satin
                    case 4: r = lerpf(r, 1.0f, 0.4f) * 0.25f; g = lerpf(g, 1.0f, 0.4f) * 0.25f;     // chrome
                        bl = lerpf(bl, 1.0f, 0.4f) * 0.25f; ks = 0.9f; shin = 6; kr = 0.85f; break;
                    case 5: r = r * 0.45f + 0.30f; g = g * 0.45f + 0.30f; bl = bl * 0.45f + 0.30f;   // brushed metal
                        ks = 0.45f; shin = 3; kr = 0.30f; break;
                    default: ks = 0.55f; shin = 6; kr = 0.14f; break;                                  // gloss
                    }
                    if (look.shift > 0.0f && look.finish != 4)
                    {
                        // a colour shift: towards the next hue as the panel turns away
                        const float tt = clampf((1.0f - n.z) * (0.6f + 0.25f * look.shift), 0.0f, 1.0f);
                        const float sr = g, sg = bl, sb = r;
                        r = lerpf(r, sr, tt);
                        g = lerpf(g, sg, tt);
                        bl = lerpf(bl, sb, tt);
                    }
                    if (look.flakes > 0.0f)
                    {
                        const unsigned hsh = mix32(static_cast<unsigned>(px) * 73856093u ^ static_cast<unsigned>(py) * 19349663u ^
                                                   static_cast<unsigned>(k));
                        if ((hsh & 1023u) < static_cast<unsigned>(6.0f + 30.0f * look.flakes))
                        {
                            const float f = 0.10f + 0.55f * powi(sp1, 8);
                            r += f; g += f; bl += f;
                        }
                    }
                    break;
                case kGlass: r = 0.02f; g = 0.03f; bl = 0.04f; ks = 0.7f; shin = 6; kr = 0.12f; break;
                case kTyre: r = 0.06f; g = 0.06f; bl = 0.065f; ks = 0.04f; shin = 2; break;
                case kRim: ks = 0.6f; shin = 5; kr = 0.35f; r *= 0.75f; g *= 0.75f; bl *= 0.75f; break;
                case kTrimM: r = 0.06f; g = 0.06f; bl = 0.07f; ks = 0.12f; shin = 3; break;
                case kChrome: r = 0.20f; g = 0.20f; bl = 0.22f; ks = 0.9f; shin = 6; kr = 0.85f; break;
                case kHole: r = 0.03f; g = 0.03f; bl = 0.035f; ks = 0.0f; break;
                case kColour: ks = 0.25f; shin = 4; break;
                default: break;
                }
                float lit = 0.28f + 0.72f * dif + 0.16f * dif2;
                if (t.mat == kLight) lit = 1.0f;
                const float spec = ks * powi(sp1, 1 << shin);
                const float e = env(ry) * kr;
                r = r * lit * (1.0f - kr * 0.5f) + spec + e + 0.08f * rim;
                g = g * lit * (1.0f - kr * 0.5f) + spec + e + 0.08f * rim;
                bl = bl * lit * (1.0f - kr * 0.5f) + spec + e + 0.10f * rim;
                if (t.hl)
                {
                    // the part being picked, in the PS5 blue
                    const float tt = 0.55f;
                    r = r + (0.25f - r) * tt + 0.08f;
                    g = g + (0.58f - g) * tt + 0.08f;
                    bl = bl + (1.00f - bl) * tt + 0.08f;
                }
                o.z = z;
                o.c = pack(r, g, bl);
            }
    }
    if (!g_cache.rgba || g_cache.w != w || g_cache.h != h)
    {
        free(g_cache.rgba);
        g_cache.rgba = static_cast<u32 *>(malloc(sizeof(u32) * static_cast<std::size_t>(w) * h));
    }
    if (g_cache.rgba)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                int n = 0, R = 0, G = 0, B = 0;
                for (int q = 0; q < 4; ++q)
                {
                    const Px &p = g_buf[(2 * y + (q >> 1)) * W + 2 * x + (q & 1)];
                    if (p.z > 1e8f) continue;
                    ++n;
                    R += p.c & 0xFF;
                    G += (p.c >> 8) & 0xFF;
                    B += (p.c >> 16) & 0xFF;
                }
                g_cache.rgba[y * w + x] = n ? (static_cast<u32>(n * 255 / 4) << 24 | static_cast<u32>(B / n) << 16 |
                                               static_cast<u32>(G / n) << 8 | static_cast<u32>(R / n))
                                            : 0u;
            }
    // the floor shadow under the wheels
    g_cache.shadow_x = (cx + (minx + maxx) * 0.5f * scale) * 0.5f;
    g_cache.shadow_w = (maxx - minx) * scale * 0.5f * 0.5f;
    g_cache.shadow_y = (base - miny * scale) * 0.5f;
    g_cache.look = look;
    g_cache.w = w;
    g_cache.h = h;
    g_cache.valid = g_cache.rgba != nullptr;
}

bool same_colour(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
bool same_look(const CarLook &a, const CarLook &b)
{
    if (a.shape != b.shape || a.finish != b.finish || a.flakes != b.flakes || a.shift != b.shift || a.rim_style != b.rim_style ||
        a.rim_size != b.rim_size || a.tyre_letters != b.tyre_letters || a.highlight != b.highlight || a.yaw != b.yaw)
        return false;
    if (!same_colour(a.paint, b.paint) || !same_colour(a.rim, b.rim) || !same_colour(a.caliper, b.caliper) ||
        !same_colour(a.light_front, b.light_front) || !same_colour(a.light_rear, b.light_rear) || !same_colour(a.livery, b.livery))
        return false;
    for (int i = 0; i < kCarParts; ++i)
        if (a.part[i] != b.part[i] || a.tint_set[i] != b.tint_set[i] || (a.tint_set[i] && !same_colour(a.tint[i], b.tint[i])))
            return false;
    return true;
}

bool same_text(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

// ---------------------------------------------------------------------------------------------------- photos
constexpr int kPhotoW = 320, kPhotoH = 180, kPhotoSlots = 6, kMaxPhotos = 512;
struct PhotoPak
{
    bool tried = false, ok = false;
    int count = 0;
    unsigned keys[kMaxPhotos]{}, offs[kMaxPhotos]{}, lens[kMaxPhotos]{};
};
PhotoPak g_pak;
struct PhotoSlot
{
    unsigned key;
    unsigned used;
    signed char state;
    unsigned char rgb[kPhotoW * kPhotoH * 3];
};
PhotoSlot g_slots[kPhotoSlots];
unsigned g_tick = 0;
unsigned char g_jpeg[65536];
unsigned char g_index[16 + 12 * kMaxPhotos];
unsigned le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<unsigned>(p[3]) << 24); }

void photos_load()
{
    g_pak.tried = true;
    if (file_read_at("cars.pak", 0, reinterpret_cast<char *>(g_index), 16) != 16 || g_index[0] != 'F' || g_index[1] != 'L' ||
        g_index[2] != 'C' || g_index[3] != 'P' || le32(g_index + 4) != 1 ||
        le32(g_index + 12) != (static_cast<unsigned>(kPhotoW) << 16 | kPhotoH))
        return;
    const int count = static_cast<int>(le32(g_index + 8));
    if (count <= 0 || count > kMaxPhotos ||
        file_read_at("cars.pak", 16, reinterpret_cast<char *>(g_index + 16), 12 * count) != 12 * count)
        return;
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
} // namespace

// ---------------------------------------------------------------------------------------------------- the API
bool car_colour_of_name(const char *name, Color *out)
{
    if (!name || !name[0]) return false;
    struct Word
    {
        const char *w;
        Color c;
    };
    // longest first, so "Hot Pink" wins over "Pink" and "Dark Green" over "Green"
    static const Word kWords[] = {
        {"Hot Pink", rgb(255, 40, 150)},   {"Dark Green", rgb(20, 90, 40)}, {"Dark Blue", rgb(20, 40, 120)},
        {"Light Blue", rgb(120, 180, 240)}, {"Gun Metal", rgb(70, 74, 80)}, {"Carbon", rgb(40, 40, 44)},
        {"Plastic", rgb(22, 22, 24)},      {"Black", rgb(18, 18, 20)},      {"White", rgb(236, 236, 236)},
        {"Silver", rgb(196, 198, 204)},    {"Chrome", rgb(210, 212, 218)},  {"Steel", rgb(150, 154, 160)},
        {"Titanium", rgb(130, 132, 138)},  {"Gold", rgb(212, 170, 60)},     {"Bronze", rgb(160, 110, 60)},
        {"Copper", rgb(184, 104, 64)},     {"Red", rgb(200, 30, 30)},       {"Wine", rgb(110, 20, 40)},
        {"Orange", rgb(240, 120, 20)},     {"Yellow", rgb(240, 200, 30)},   {"Lime", rgb(150, 220, 40)},
        {"Green", rgb(40, 160, 60)},       {"Teal", rgb(20, 140, 140)},     {"Cyan", rgb(40, 200, 230)},
        {"Blue", rgb(30, 80, 210)},        {"Purple", rgb(120, 50, 180)},   {"Violet", rgb(140, 70, 200)},
        {"Pink", rgb(240, 120, 180)},      {"Brown", rgb(110, 70, 40)},     {"Beige", rgb(210, 190, 150)},
        {"Gray", rgb(120, 122, 126)},      {"Grey", rgb(120, 122, 126)},
    };
    for (const Word &w : kWords)
        for (const char *p = name; *p; ++p)
        {
            const char *a = p, *b = w.w;
            while (*b && *a == *b) ++a, ++b;
            if (!*b)
            {
                *out = w.c;
                return true;
            }
        }
    return false;
}

int car_shape_of_class(const char *c)
{
    if (same_text(c, "Coupes")) return 0;
    if (same_text(c, "Sedans")) return 1;
    if (same_text(c, "Muscle Cars")) return 2;
    if (same_text(c, "Sports")) return 3;
    if (same_text(c, "Supercars")) return 4;
    if (same_text(c, "SUVs") || same_text(c, "Off-Road Vehicles") || same_text(c, "Emergency")) return 5;
    if (same_text(c, "Pickups")) return 6;
    if (same_text(c, "Vans") || same_text(c, "Utility") || same_text(c, "Industrial") || same_text(c, "Trucks") ||
        same_text(c, "Transport Vehicles") || same_text(c, "Military"))
        return 7;
    if (same_text(c, "Bikes") || same_text(c, "Aircraft") || same_text(c, "Watercraft") || same_text(c, "Trains") ||
        same_text(c, "Trailers"))
        return -1;
    return 1;
}

bool car_slot_view(const char *slot, int *part, int *hl, bool *rear)
{
    struct Map
    {
        const char *slot;
        int part, hl;
        bool rear;
    };
    static const Map kMap[] = {
        {"bumper_f", kCarBumperF, kCarBumperF, false}, {"bumper_r", kCarBumperR, kCarBumperR, true},
        {"splitter", kCarSplitter, kCarSplitter, false}, {"skirts", kCarSkirts, kCarSkirts, false},
        {"skirt_splitter", kCarSkirts, kCarSkirts, false}, {"spoiler", kCarSpoiler, kCarSpoiler, true},
        {"roof_spoiler", kCarRoofSpoiler, kCarRoofSpoiler, true}, {"diffuser", kCarDiffuser, kCarDiffuser, true},
        {"bonnet", kCarBonnet, kCarBonnet, false}, {"intakes", kCarIntakes, kCarIntakes, false},
        {"exhaust", kCarExhaust, kCarExhaust, true}, {"grill", kCarGrille, kCarGrille, false},
        {"bullbars", kCarBullbar, kCarBullbar, false}, {"skidplate", kCarSkidplate, kCarSkidplate, false},
        {"snorkel", kCarSnorkel, kCarSnorkel, false}, {"wings", kCarWings, kCarWings, false},
        {"wing_mirrors", kCarMirrors, kCarMirrors, false}, {"roof", kCarRoof, kCarRoof, false},
        {"roof_attachments", kCarRoofRack, kCarRoofRack, false}, {"roof_accessories", kCarRoofRack, kCarRoofRack, false},
        {"lights_roof", kCarRoofLights, kCarRoofLights, false}, {"aerials", kCarAerial, kCarAerial, true},
        {"aerial_mounts", kCarAerial, kCarAerial, true}, {"towing", kCarTowing, kCarTowing, true},
        {"truckbed_accessories", kCarBed, kCarBed, true}, {"livery", kCarLivery, kCarLivery, false},
        {"plate_front_rear", kCarPlate, kCarPlate, true}, {"plate_base", kCarPlate, kCarPlate, true},
        {"plate_position", kCarPlate, kCarPlate, true}, {"sidesteps", kCarSideSteps, kCarSideSteps, false},
        {"bumper_f_canards", kCarCanards, kCarCanards, false}, {"roof_scoops", kCarRoofScoop, kCarRoofScoop, false},
        {"interior_rollcage", kCarRollcage, kCarRollcage, false}, {"bonnet_catches", kCarHoodCatches, kCarHoodCatches, false},
        {"respray_ext_trim1", kCarTrim, kCarTrim, false},
        {"rims", -1, kCarHlWheels, false}, {"wheel_rim_size", -1, kCarHlWheels, false},
        {"tyres_sidewall_sticker", -1, kCarHlWheels, false}, {"respray_wheel_brake_caliper", -1, kCarHlCalipers, false},
        {"light_tint_front", -1, kCarHlLightsF, false}, {"lights_front", -1, kCarHlLightsF, false},
        {"light_tint_rear", -1, kCarHlLightsR, true},
        {"respray_ext_bumper_f", kCarBumperF, kCarBumperF, false}, {"respray_ext_bumper_r", kCarBumperR, kCarBumperR, true},
        {"respray_ext_bonnet", kCarBonnet, kCarBonnet, false}, {"respray_ext_mirrors", kCarMirrors, kCarMirrors, false},
        {"respray_ext_roof", kCarRoof, kCarRoof, false}, {"respray_ext_spoiler_body", kCarSpoiler, kCarSpoiler, true},
        {"respray_ext_bedliner", kCarBed, kCarBed, true}, {"respray_eng_exh_tips", kCarExhaust, kCarExhaust, true},
    };
    for (const Map &m : kMap)
        if (same_text(slot, m.slot))
        {
            *part = m.part;
            *hl = m.hl;
            *rear = m.rear;
            return true;
        }
    *part = -1;
    *hl = kViewNone;
    *rear = false;
    return false;
}

void car_draw(Surface &s, int x, int y, int w, int h, const CarLook &look, float alpha)
{
    if (w <= 0 || h <= 0) return;
    if (!g_mesh.p)
    {
        g_mesh.p = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
        g_mesh.n = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
        g_mesh.t = static_cast<Tri *>(malloc(sizeof(Tri) * kMaxTris));
        if (!g_mesh.p || !g_mesh.n || !g_mesh.t) return;
    }
    if (!g_cache.valid || g_cache.w != w || g_cache.h != h || !same_look(g_cache.look, look)) render(look, w, h);
    if (!g_cache.valid) return;
    // a soft shadow on the floor
    const int sh = 30;
    for (int py = -sh; py <= sh; ++py)
    {
        const int syy = y + static_cast<int>(g_cache.shadow_y) + py;
        if (syy < 0 || syy >= s.height) continue;
        const int half = static_cast<int>(g_cache.shadow_w * 1.05f);
        for (int px = -half; px <= half; ++px)
        {
            const int sx = x + static_cast<int>(g_cache.shadow_x) + px;
            if (sx < 0 || sx >= s.width) continue;
            const float ex = static_cast<float>(px) / (g_cache.shadow_w * 1.05f), ey = static_cast<float>(py) / sh;
            const float d = ex * ex + ey * ey;
            if (d >= 1.0f) continue;
            const float a = (1.0f - d) * (1.0f - d) * 0.45f * alpha;
            u32 &dst = s.pixels[syy * s.stride + sx];
            const float k = 1.0f - a;
            const u32 r = static_cast<u32>((dst & 0xFF) * k), g = static_cast<u32>(((dst >> 8) & 0xFF) * k), b = static_cast<u32>(((dst >> 16) & 0xFF) * k);
            dst = (dst & 0xFF000000u) | b << 16 | g << 8 | r;
        }
    }
    for (int py = 0; py < h; ++py)
    {
        const int syy = y + py;
        if (syy < 0 || syy >= s.height) continue;
        for (int px = 0; px < w; ++px)
        {
            const int sx = x + px;
            if (sx < 0 || sx >= s.width) continue;
            const u32 c = g_cache.rgba[py * w + px];
            const float a = ((c >> 24) & 0xFF) / 255.0f * alpha;
            if (a <= 0.0f) continue;
            u32 &dst = s.pixels[syy * s.stride + sx];
            const float k = 1.0f - a;
            const u32 r = static_cast<u32>((dst & 0xFF) * k + (c & 0xFF) * a);
            const u32 g = static_cast<u32>(((dst >> 8) & 0xFF) * k + ((c >> 8) & 0xFF) * a);
            const u32 b = static_cast<u32>(((dst >> 16) & 0xFF) * k + ((c >> 16) & 0xFF) * a);
            dst = (dst & 0xFF000000u) | b << 16 | g << 8 | r;
        }
    }
}

const unsigned char *car_photo(unsigned model, int *w, int *h)
{
    *w = kPhotoW;
    *h = kPhotoH;
    ++g_tick;
    if (!g_pak.tried) photos_load();
    if (!g_pak.ok || !model) return nullptr;
    for (PhotoSlot &slot : g_slots)
        if (slot.state != 0 && slot.key == model)
        {
            slot.used = g_tick;
            return slot.state > 0 ? slot.rgb : nullptr;
        }
    int lo = 0, hi = g_pak.count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (g_pak.keys[mid] < model) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= g_pak.count || g_pak.keys[lo] != model) return nullptr;
    PhotoSlot *slot = &g_slots[0];
    for (PhotoSlot &s2 : g_slots)
    {
        if (s2.state == 0) { slot = &s2; break; }
        if (s2.used < slot->used) slot = &s2;
    }
    slot->key = model;
    slot->used = g_tick;
    slot->state = -1;
    const int len = static_cast<int>(g_pak.lens[lo]);
    if (len > 0 && len <= static_cast<int>(sizeof g_jpeg) &&
        file_read_at("cars.pak", g_pak.offs[lo], reinterpret_cast<char *>(g_jpeg), len) == len &&
        decode_jpeg(g_jpeg, len, slot->rgb, kPhotoW, kPhotoH))
    {
        slot->state = 1;
        return slot->rgb;
    }
    return nullptr;
}

void car_photo_draw(Surface &s, const unsigned char *rgb, int pw, int ph, float x, float y, float w, float h, float alpha)
{
    if (!rgb || w <= 1 || h <= 1) return;
    const float rad = 14.0f;
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = static_cast<int>(x + w), y1 = static_cast<int>(y + h);
    for (int py = y0; py < y1; ++py)
    {
        if (py < 0 || py >= s.height) continue;
        const float v = (py - y + 0.5f) / h * (ph - 1);
        const int iv = static_cast<int>(v);
        const float fv = v - iv;
        const int iv2 = iv + 1 < ph ? iv + 1 : iv;
        for (int px = x0; px < x1; ++px)
        {
            if (px < 0 || px >= s.width) continue;
            // the rounded corners
            float a = alpha;
            const float dx = fmax_(fmax_(x + rad - (px + 0.5f), (px + 0.5f) - (x + w - rad)), 0.0f);
            const float dy = fmax_(fmax_(y + rad - (py + 0.5f), (py + 0.5f) - (y + h - rad)), 0.0f);
            if (dx > 0.0f && dy > 0.0f)
            {
                const float d = fsqrt(dx * dx + dy * dy) - rad;
                if (d > 0.5f) continue;
                if (d > -0.5f) a *= 0.5f - d;
            }
            const float u = (px - x + 0.5f) / w * (pw - 1);
            const int iu = static_cast<int>(u);
            const float fu = u - iu;
            const int iu2 = iu + 1 < pw ? iu + 1 : iu;
            const unsigned char *p00 = rgb + (iv * pw + iu) * 3, *p10 = rgb + (iv * pw + iu2) * 3;
            const unsigned char *p01 = rgb + (iv2 * pw + iu) * 3, *p11 = rgb + (iv2 * pw + iu2) * 3;
            float c[3];
            for (int q = 0; q < 3; ++q)
                c[q] = (p00[q] * (1 - fu) + p10[q] * fu) * (1 - fv) + (p01[q] * (1 - fu) + p11[q] * fu) * fv;
            u32 &dst = s.pixels[py * s.stride + px];
            const float k = 1.0f - a;
            const u32 r = static_cast<u32>((dst & 0xFF) * k + c[0] * a);
            const u32 g = static_cast<u32>(((dst >> 8) & 0xFF) * k + c[1] * a);
            const u32 b = static_cast<u32>(((dst >> 16) & 0xFF) * k + c[2] * a);
            dst = (dst & 0xFF000000u) | b << 16 | g << 8 | r;
        }
    }
}

Color car_photo_colour(const unsigned char *rgb, int pw, int ph)
{
    if (!rgb) return ps5ui::rgb(160, 164, 172);
    // the most colourful pixels of the middle, where the body is: their average, weighted by how colourful they are
    float sr = 0, sg = 0, sb = 0, sw = 0;
    for (int y = ph * 35 / 100; y < ph * 70 / 100; y += 2)
        for (int x = pw * 30 / 100; x < pw * 70 / 100; x += 2)
        {
            const unsigned char *p = rgb + (y * pw + x) * 3;
            const int mx = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
            const int mn = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
            const float sat = mx ? static_cast<float>(mx - mn) / mx : 0.0f;
            const float wgt = 0.05f + sat * sat * 4.0f;
            sr += p[0] * wgt;
            sg += p[1] * wgt;
            sb += p[2] * wgt;
            sw += wgt;
        }
    if (sw <= 0) return ps5ui::rgb(160, 164, 172);
    float r = sr / sw, g = sg / sw, b = sb / sw;
    // a little brighter: photos are lit by the scene, the drawing has its own light
    const float k = 1.15f;
    // and never near black, or a black car is lost on the dark panel
    const float lum = 0.3f * r + 0.59f * g + 0.11f * b;
    if (lum < 58.0f)
    {
        const float lift = 58.0f - lum;
        r += lift;
        g += lift;
        b += lift;
    }
    return ps5ui::rgb(static_cast<int>(clampf(r * k, 0, 255)), static_cast<int>(clampf(g * k, 0, 255)),
                      static_cast<int>(clampf(b * k, 0, 255)));
}
} // namespace se
