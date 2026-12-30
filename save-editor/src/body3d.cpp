// Flan Saves' own figure for the body sliders: a mannequin built from lofted rings (torso, head, limbs) whose radii the
// sliders' amounts push in and out, drawn by a small software rasterizer (z-buffer, per-pixel light, 2x2
// supersampling). Freestanding: only malloc and free, its own math.
#include "body3d.hpp"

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
// e^x for the bumps (x <= 0): (1 + x/256)^256
float fexp(float x)
{
    if (x < -30.0f) return 0.0f;
    float y = 1.0f + x / 256.0f;
    if (y <= 0.0f) return 0.0f;
    for (int i = 0; i < 8; ++i) y *= y;
    return y;
}
float smooth(float e0, float e1, float x)
{
    const float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// angle difference in -pi..pi
float adiff(float a, float b)
{
    float d = a - b;
    while (d > kPi) d -= 2.0f * kPi;
    while (d < -kPi) d += 2.0f * kPi;
    return d;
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
V3 lerp3(V3 a, V3 b, float t) { return add(a, mul(sub(b, a), t)); }

// ---------------------------------------------------------------------------------------------------- the mesh
enum Mat : unsigned char
{
    kSkin,
    kCloth,
    kHair
};

constexpr int kMaxVerts = 32000;
constexpr int kMaxTris = 64000;

struct Vert
{
    V3 p, n;
    float hl;        // how much the highlighted control moves this point (0..1)
    float paint;     // how much of the face paint (brows, eyes, lips, stubble) covers the skin here
    unsigned char mat, kind;
};
enum Paint : unsigned char
{
    kNoPaint,
    kPaintBrow,
    kPaintEye,
    kPaintLips,
    kPaintStubble
};
float g_paint = 0.0f;           // set by the head's shape for the vertex being made
unsigned char g_kind = kNoPaint;

struct Mesh
{
    Vert *v = nullptr;
    int (*t)[3] = nullptr;
    int nv = 0, nt = 0;
};

Mesh g_mesh;

int vert(V3 p, unsigned char mat, float hl)
{
    if (g_mesh.nv >= kMaxVerts) return g_mesh.nv - 1;
    Vert &v = g_mesh.v[g_mesh.nv];
    v.p = p;
    v.n = v3(0, 0, 0);
    v.hl = hl;
    v.mat = mat;
    v.paint = g_paint;
    v.kind = g_kind;
    return g_mesh.nv++;
}

void tri(int a, int b, int c)
{
    if (g_mesh.nt >= kMaxTris) return;
    g_mesh.t[g_mesh.nt][0] = a;
    g_mesh.t[g_mesh.nt][1] = b;
    g_mesh.t[g_mesh.nt][2] = c;
    g_mesh.nt++;
}

// a grid of rings x segments (segments wrap around); base = the first vertex
void grid(int base, int rings, int segs)
{
    for (int i = 0; i + 1 < rings; ++i)
        for (int j = 0; j < segs; ++j)
        {
            const int j2 = (j + 1) % segs;
            const int a = base + i * segs + j, b = base + i * segs + j2;
            const int c = base + (i + 1) * segs + j, d = base + (i + 1) * segs + j2;
            tri(a, c, b);
            tri(b, c, d);
        }
}

// a fan closing a ring (the first or last of a grid)
void cap(int ring_base, int segs, V3 centre, unsigned char mat, float hl)
{
    const int c = vert(centre, mat, hl);
    for (int j = 0; j < segs; ++j) tri(c, ring_base + j, ring_base + (j + 1) % segs);
}

void normals()
{
    for (int i = 0; i < g_mesh.nv; ++i) g_mesh.v[i].n = v3(0, 0, 0);
    for (int k = 0; k < g_mesh.nt; ++k)
    {
        Vert &a = g_mesh.v[g_mesh.t[k][0]], &b = g_mesh.v[g_mesh.t[k][1]], &c = g_mesh.v[g_mesh.t[k][2]];
        const V3 n = cross(sub(b.p, a.p), sub(c.p, a.p));
        a.n = add(a.n, n);
        b.n = add(b.n, n);
        c.n = add(c.n, n);
    }
    for (int i = 0; i < g_mesh.nv; ++i) g_mesh.v[i].n = norm(g_mesh.v[i].n);
}

// ---------------------------------------------------------------------------------------------------- the body
// A slider's push on the surface: a bump (gaussian in height and around the ring) on one part.
struct Body
{
    const BodyLook *look;
    float H;          // height (m)
    bool f;
    float a(int c) const { return clampf(look->amount[c], -1.0f, 1.0f); }
    float hl(int c, float w) const { return look->highlight == c ? w : 0.0f; }
};

float bump(float y, float yc, float sy, float th, float thc, float sth)
{
    const float dy = (y - yc) / sy, dt = adiff(th, thc) / sth;
    return fexp(-0.5f * (dy * dy + dt * dt));
}

// Torso keyframes (fractions of the height): y, half width, front depth, back depth.
struct Key
{
    float y, w, df, db;
};

const Key kTorsoF[] = {
    {0.455f, 0.072f, 0.050f, 0.060f}, {0.475f, 0.098f, 0.060f, 0.070f}, {0.505f, 0.110f, 0.058f, 0.072f},
    {0.540f, 0.103f, 0.054f, 0.062f}, {0.590f, 0.083f, 0.050f, 0.046f}, {0.625f, 0.077f, 0.050f, 0.046f},
    {0.665f, 0.083f, 0.052f, 0.052f}, {0.700f, 0.090f, 0.054f, 0.056f}, {0.735f, 0.098f, 0.052f, 0.058f},
    {0.770f, 0.104f, 0.046f, 0.054f}, {0.795f, 0.102f, 0.040f, 0.048f}, {0.812f, 0.082f, 0.034f, 0.040f},
    {0.832f, 0.040f, 0.032f, 0.034f}, {0.846f, 0.026f, 0.024f, 0.026f}};
const Key kTorsoM[] = {
    {0.455f, 0.070f, 0.050f, 0.056f}, {0.475f, 0.092f, 0.058f, 0.064f}, {0.505f, 0.100f, 0.056f, 0.064f},
    {0.540f, 0.098f, 0.056f, 0.058f}, {0.590f, 0.092f, 0.056f, 0.052f}, {0.625f, 0.094f, 0.058f, 0.054f},
    {0.665f, 0.102f, 0.062f, 0.060f}, {0.700f, 0.112f, 0.066f, 0.064f}, {0.735f, 0.122f, 0.066f, 0.066f},
    {0.770f, 0.128f, 0.060f, 0.064f}, {0.795f, 0.124f, 0.050f, 0.056f}, {0.812f, 0.098f, 0.040f, 0.046f},
    {0.832f, 0.048f, 0.036f, 0.038f}, {0.846f, 0.032f, 0.028f, 0.030f}};
constexpr int kKeys = static_cast<int>(sizeof kTorsoF / sizeof kTorsoF[0]);

// Catmull-Rom through the keys
Key torso_key(const Key *k, float y)
{
    if (y <= k[0].y) return k[0];
    if (y >= k[kKeys - 1].y) return k[kKeys - 1];
    int i = 0;
    while (i + 2 < kKeys && y > k[i + 1].y) ++i;
    const Key &p1 = k[i], &p2 = k[i + 1];
    const Key &p0 = k[i > 0 ? i - 1 : i], &p3 = k[i + 2 < kKeys ? i + 2 : i + 1];
    const float t = (y - p1.y) / (p2.y - p1.y), t2 = t * t, t3 = t2 * t;
    auto cr = [&](float a, float b, float c, float d) {
        return 0.5f * (2.0f * b + (-a + c) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 + (-a + 3.0f * b - 3.0f * c + d) * t3);
    };
    return Key{y, cr(p0.w, p1.w, p2.w, p3.w), cr(p0.df, p1.df, p2.df, p3.df), cr(p0.db, p1.db, p2.db, p3.db)};
}

// superellipse direction for angle th (0 = +x side, pi/2 = front +z)
void sedir(float th, float &cx, float &sz)
{
    const float c = fcos(th), s = fsin(th);
    // |v|^0.75: a little squarer than an ellipse, like a torso
    auto sp = [](float v) {
        const float a = fabsf_(v);
        const float r = fsqrt(a) * fsqrt(fsqrt(a));
        return v < 0 ? -r : r;
    };
    cx = sp(c);
    sz = sp(s);
}

constexpr float kFront = kPi * 0.5f, kBack = kPi * 1.5f, kRight = 0.0f, kLeft = kPi;

void build_torso(const Body &b)
{
    const Key *keys = b.f ? kTorsoF : kTorsoM;
    const float H = b.H;
    const int rings = 64, segs = 56;
    const float y0 = keys[0].y, y1 = keys[kKeys - 1].y;
    // the sliders' controls on the torso
    const float hip_shift = 0.022f * b.a(kBodyHipHeight);
    const float chest_y = (b.f ? 0.718f : 0.722f) + 0.014f * b.a(kBodyChestHeight) + 0.008f * b.a(kBodyChestLift);
    const float vol = b.f ? 0.040f + 0.022f * b.a(kBodyChestVolume) + 0.008f * b.a(kBodyWeightChest) + 0.008f * b.a(kBodyBreastsPlastic)
                          : 0.004f + 0.008f * b.a(kBodyChestVolume) + 0.006f * b.a(kBodyWeightChest);
    const float pecs = (b.f ? 0.004f : 0.014f) + 0.012f * b.a(kBodyMuscleChest);
    const float spread = 0.42f + 0.07f * b.a(kBodyBreastsSpacing);
    const float firm = 1.0f - 0.25f * b.a(kBodyBreastsPlastic) - 0.15f * b.a(kBodyChestLift);   // how far they fall
    const float butt = (b.f ? 0.022f : 0.012f) + 0.012f * b.a(kBodyButtShape) + 0.010f * b.a(kBodyMuscleButt) + 0.012f * b.a(kBodyWeightButt);
    const float belly = (b.f ? 0.004f : 0.006f) + 0.016f * b.a(kBodyBellyRoundness) + 0.018f * b.a(kBodyWeightBelly) - 0.006f * b.a(kBodyMuscleBelly);
    const float hips = 0.010f * b.a(kBodyMuscleHip) + 0.012f * b.a(kBodyWeightHip);
    const float obl = 0.007f * b.a(kBodyMuscleObliques) + 0.012f * b.a(kBodyWeightObliques);
    const float lats = 0.012f * b.a(kBodyMuscleBack), backw = 0.010f * b.a(kBodyWeightBack);
    const float shoul = 0.008f * b.a(kBodyMuscleShoulder) + 0.006f * b.a(kBodyWeightShoulder);

    const int base = g_mesh.nv;
    for (int i = 0; i < rings; ++i)
    {
        const float u = static_cast<float>(i) / (rings - 1);
        const float yf = y0 + (y1 - y0) * u;
        // the hip control moves the widest part of the hips up or down
        const float yk = yf - hip_shift * bump(yf, 0.505f, 0.035f, 0, 0, 1);
        Key k = torso_key(keys, yk);
        for (int j = 0; j < segs; ++j)
        {
            const float th = 2.0f * kPi * j / segs;
            float cx, sz;
            sedir(th, cx, sz);
            const float w = k.w, d = sz >= 0 ? k.df : k.db;
            float hlw = 0.0f;
            auto push = [&](int control, float, float g) { hlw = fmax_(hlw, b.hl(control, g)); };
            float r_out = 0.0f;   // pushed along the surface's outward direction (in metres, as a fraction of H)
            // breasts / pecs
            for (int side = -1; side <= 1; side += 2)
            {
                const float thc = kFront + side * spread;
                const float dyb = (yf - chest_y) / 0.034f;
                const float sy = dyb < 0 ? 0.030f * (0.9f + 0.4f * firm) : 0.026f;   // the lower side falls further
                const float g = bump(yf, chest_y - 0.004f * firm, sy, th, thc, 0.36f);
                r_out += vol * g;
                push(kBodyChestVolume, 0, g);
                push(kBodyChestHeight, 0, g);
                push(kBodyChestLift, 0, g);
                push(kBodyBreastsPlastic, 0, g);
                push(kBodyBreastsSpacing, 0, g);
                push(kBodyWeightChest, 0, g);
                const float gp = bump(yf, chest_y + 0.012f, 0.032f, th, kFront + side * 0.40f, 0.45f);
                r_out += pecs * gp;
                push(kBodyMuscleChest, 0, gp);
            }
            // butt
            for (int side = -1; side <= 1; side += 2)
            {
                const float g = bump(yf, 0.488f + 0.004f * b.a(kBodyButtShape), 0.030f, th, kBack + side * 0.42f, 0.42f);
                r_out += butt * g;
                push(kBodyButtShape, 0, g);
                push(kBodyMuscleButt, 0, g);
                push(kBodyWeightButt, 0, g);
            }
            // belly
            {
                const float g = bump(yf, 0.585f, 0.035f, th, kFront, 0.65f);
                r_out += belly * g;
                push(kBodyBellyRoundness, 0, g);
                push(kBodyWeightBelly, 0, g);
                push(kBodyMuscleBelly, 0, bump(yf, 0.61f, 0.04f, th, kFront, 0.45f));
            }
            // hips and obliques (the sides)
            for (int side = 0; side < 2; ++side)
            {
                const float thc = side ? kLeft : kRight;
                const float gh = bump(yf, 0.505f, 0.03f, th, thc, 0.55f);
                r_out += hips * gh;
                push(kBodyMuscleHip, 0, gh);
                push(kBodyWeightHip, 0, gh);
                push(kBodyHipHeight, 0, gh);
                const float go = bump(yf, 0.60f, 0.035f, th, thc, 0.6f);
                r_out += obl * go;
                push(kBodyMuscleObliques, 0, go);
                push(kBodyWeightObliques, 0, go);
            }
            // back: lats out to the sides at the ribs, the weight on the back
            for (int side = -1; side <= 1; side += 2)
            {
                const float gl = bump(yf, 0.71f, 0.05f, th, kBack + side * 1.05f, 0.45f);
                r_out += lats * gl;
                push(kBodyMuscleBack, 0, gl);
                const float gb = bump(yf, 0.69f, 0.07f, th, kBack + side * 0.5f, 0.6f);
                r_out += backw * gb;
                push(kBodyWeightBack, 0, gb);
            }
            // shoulders (the trapezius slope)
            {
                const float g = bump(yf, 0.81f, 0.015f, th, kBack, 1.4f) + bump(yf, 0.81f, 0.015f, th, kFront, 1.4f);
                r_out += shoul * 0.5f * g;
                push(kBodyMuscleShoulder, 0, clampf(g, 0, 1));
                push(kBodyWeightShoulder, 0, clampf(g, 0, 1));
            }
            V3 p = v3(w * cx * H, yf * H, d * sz * H);
            const V3 out = norm(v3(cx / (w > 1e-4f ? w : 1e-4f), 0, sz / (d > 1e-4f ? d : 1e-4f)));
            p = add(p, mul(out, r_out * H));
            // clothes: a top over the chest (her), shorts over the hips
            unsigned char mat = kSkin;
            if (yf < 0.548f) mat = kCloth;
            if (b.f && yf > chest_y - 0.045f && yf < chest_y + 0.045f) mat = kCloth;
            vert(p, mat, hlw);
        }
    }
    grid(base, rings, segs);
    cap(base, segs, v3(0, y0 * H - 0.004f * H, 0), kCloth, 0);
    cap(base + (rings - 1) * segs, segs, v3(0, y1 * H, 0), kSkin, 0);
}

// A limb: a tube from a to b. prof(t, th) gives its radius (fraction of H) and the highlight for a point.
struct Limb
{
    V3 a, b;
    V3 side;   // a direction across the limb (its "x")
};

template <typename F>
void build_tube(const Body &body, const Limb &l, int rings, int segs, F prof, bool cap_a, bool cap_b)
{
    const V3 axis = norm(sub(l.b, l.a));
    const V3 x = norm(sub(l.side, mul(axis, dot(l.side, axis))));
    const V3 z = cross(x, axis);   // front
    const int base = g_mesh.nv;
    for (int i = 0; i < rings; ++i)
    {
        const float t = static_cast<float>(i) / (rings - 1);
        const V3 c = lerp3(l.a, l.b, t);
        for (int j = 0; j < segs; ++j)
        {
            const float th = 2.0f * kPi * j / segs;
            float hl = 0.0f;
            unsigned char mat = kSkin;
            const float r = prof(t, th, hl, mat) * body.H;
            const V3 dir = add(mul(x, fcos(th)), mul(z, -fsin(th)));
            vert(add(c, mul(dir, r)), mat, hl);
        }
    }
    grid(base, rings, segs);
    if (cap_a) cap(base, segs, l.a, kSkin, 0);
    if (cap_b) cap(base + (rings - 1) * segs, segs, l.b, kSkin, 0);
}

// a closed blob (head, hands, feet): rings from bottom to top of an ellipsoid with a profile
template <typename F>
void build_blob(V3 centre, float rx, float ry, float rz, int rings, int segs, F shape)
{
    const int base = g_mesh.nv;
    for (int i = 0; i < rings; ++i)
    {
        const float v = static_cast<float>(i) / (rings - 1);   // 0 bottom .. 1 top
        const float phi = -kPi * 0.5f + kPi * v;
        const float cr = fcos(phi), sy = fsin(phi);
        for (int j = 0; j < segs; ++j)
        {
            const float th = 2.0f * kPi * j / segs;
            float k = 1.0f, hl = 0.0f;
            unsigned char mat = kSkin;
            V3 off = v3(0, 0, 0);
            shape(v, th, k, off, hl, mat);
            V3 p = v3(rx * cr * fcos(th) * k, ry * sy, rz * cr * fsin(th) * k);
            vert(add(add(centre, p), off), mat, hl);
        }
    }
    grid(base, rings, segs);
    cap(base, segs, add(centre, v3(0, -ry, 0)), kSkin, 0);
    cap(base + (rings - 1) * segs, segs, add(centre, v3(0, ry, 0)), kSkin, 0);
}

// the head's width at height v (0 chin .. 1 crown): the jaw narrower than the cheeks, less so front to back
float head_k(float v, float th, bool female)
{
    const float side = fabsf_(fcos(th));
    // his jaw stays wide down to the corners, hers narrows to the chin
    const float narrow = female ? 1.0f - smooth(0.0f, 0.42f, v) : (1.0f - smooth(0.0f, 0.30f, v)) * 0.85f;
    return 1.0f - (0.24f * side + 0.06f * (1.0f - side)) * narrow;
}

void build_body(const BodyLook &look)
{
    g_mesh.nv = g_mesh.nt = 0;
    Body b{&look, look.female ? 1.70f : 1.84f, look.female};
    const float H = b.H;
    const Key *keys = b.f ? kTorsoF : kTorsoM;
    build_torso(b);

    // ---- legs
    const float thigh = (b.f ? 0.050f : 0.048f) + 0.006f * b.a(kBodyMuscleThigh) + 0.008f * b.a(kBodyWeightThigh);
    const float upper = 0.007f * b.a(kBodyThighUpperWidth);
    const float calf = (b.f ? 0.006f : 0.008f) + 0.005f * b.a(kBodyMuscleCalf) + 0.006f * b.a(kBodyWeightCalf);
    for (int side = -1; side <= 1; side += 2)
    {
        Limb l{v3(side * 0.050f * H, 0.505f * H, 0.004f * H), v3(side * 0.060f * H, 0.045f * H, -0.004f * H), v3(1, 0, 0)};
        build_tube(b, l, 56, 30, [&](float t, float th, float &hl, unsigned char &mat) {
            const float knee = 0.50f;
            float r = t < knee ? thigh + (0.030f - thigh) * smooth(0.0f, knee, t) : 0.030f + (0.019f - 0.030f) * smooth(knee, 1.0f, t);
            const float gu = fexp(-0.5f * ((t - 0.06f) / 0.09f) * ((t - 0.06f) / 0.09f));
            r += upper * gu;
            // inner thigh fuller near the top for her
            const float gt = fexp(-0.5f * ((t - 0.22f) / 0.16f) * ((t - 0.22f) / 0.16f));
            const float gc = fexp(-0.5f * ((t - 0.66f) / 0.08f) * ((t - 0.66f) / 0.08f)) *
                             fexp(-0.5f * (adiff(th, kBack) / 0.9f) * (adiff(th, kBack) / 0.9f));
            r += calf * gc;
            // knee cap
            r += 0.004f * fexp(-0.5f * ((t - knee) / 0.03f) * ((t - knee) / 0.03f)) * fexp(-0.5f * (adiff(th, kFront) / 0.6f) * (adiff(th, kFront) / 0.6f));
            hl = fmax_(b.hl(kBodyMuscleThigh, gt), b.hl(kBodyWeightThigh, gt));
            hl = fmax_(hl, b.hl(kBodyThighUpperWidth, gu));
            hl = fmax_(hl, fmax_(b.hl(kBodyMuscleCalf, gc), b.hl(kBodyWeightCalf, gc)));
            mat = t < (b.f ? 0.10f : 0.22f) ? kCloth : kSkin;
            return r;
        }, false, false);
        // foot
        const V3 fc = v3(side * 0.061f * H, 0.020f * H, 0.030f * H);
        build_blob(fc, 0.026f * H, 0.020f * H, 0.060f * H, 12, 18, [&](float v, float th, float &k, V3 &off, float &, unsigned char &) {
            (void)th;
            k = 1.0f;
            off = v3(0, v < 0.35f ? (0.35f - v) * 0.02f * H : 0.0f, 0);
        });
    }

    // ---- arms
    const Key sh = torso_key(keys, 0.785f);
    const float sx = sh.w * H * 0.86f, sy = 0.785f * H;
    const float upa = (b.f ? 0.031f : 0.036f) + 0.004f * b.a(kBodyMuscleUpperArm) + 0.005f * b.a(kBodyWeightUpperArm);
    const float bic = (b.f ? 0.003f : 0.006f) + 0.006f * b.a(kBodyMuscleBiceps);
    const float tri_ = (b.f ? 0.003f : 0.005f) + 0.005f * b.a(kBodyMuscleTriceps);
    const float fore = (b.f ? 0.022f : 0.027f) + 0.004f * b.a(kBodyMuscleForearm) + 0.004f * b.a(kBodyWeightForearm);
    const float delt = (b.f ? 0.006f : 0.010f) + 0.007f * b.a(kBodyMuscleShoulder) + 0.005f * b.a(kBodyWeightShoulder);
    for (int side = -1; side <= 1; side += 2)
    {
        const V3 a = v3(side * sx, sy, -0.004f * H), w = v3(side * (sx + 0.070f * H), 0.452f * H, 0.012f * H);
        // the shoulder: a round deltoid over where the arm meets the body
        {
            const float dr = (b.f ? 0.030f : 0.036f) + 0.006f * b.a(kBodyMuscleShoulder) + 0.004f * b.a(kBodyWeightShoulder);
            const float hl = fmax_(b.hl(kBodyMuscleShoulder, 1.0f), b.hl(kBodyWeightShoulder, 1.0f));
            build_blob(v3(side * (sx + 0.012f * H), sy - 0.012f * H, -0.003f * H), dr * H * 1.0f, dr * H * 1.55f, dr * H, 16, 24,
                       [&](float, float, float &, V3 &, float &h, unsigned char &) { h = hl; });
        }
        Limb l{a, w, v3(side * 0.94f, 0.34f, 0)};
        build_tube(b, l, 48, 26, [&](float t, float th, float &hl, unsigned char &mat) {
            (void)mat;
            const float elbow = 0.47f;
            float r = t < elbow ? upa + (0.023f - upa) * smooth(0.15f, elbow, t) : 0.023f + (fore - 0.023f) * fexp(-0.5f * ((t - 0.62f) / 0.12f) * ((t - 0.62f) / 0.12f));
            if (t > 0.75f) r = r + (0.016f - r) * smooth(0.75f, 1.0f, t);
            const float gb = fexp(-0.5f * ((t - 0.28f) / 0.09f) * ((t - 0.28f) / 0.09f)) * fexp(-0.5f * (adiff(th, kFront) / 0.8f) * (adiff(th, kFront) / 0.8f));
            const float gtr = fexp(-0.5f * ((t - 0.26f) / 0.10f) * ((t - 0.26f) / 0.10f)) * fexp(-0.5f * (adiff(th, kBack) / 0.8f) * (adiff(th, kBack) / 0.8f));
            const float gd = fexp(-0.5f * ((t - 0.04f) / 0.07f) * ((t - 0.04f) / 0.07f));
            const float gu = 1.0f - smooth(0.36f, 0.50f, t);
            const float gf = fexp(-0.5f * ((t - 0.64f) / 0.12f) * ((t - 0.64f) / 0.12f));
            r += bic * gb + tri_ * gtr + delt * gd;
            hl = fmax_(b.hl(kBodyMuscleBiceps, gb), b.hl(kBodyMuscleTriceps, gtr));
            hl = fmax_(hl, fmax_(b.hl(kBodyMuscleShoulder, gd), b.hl(kBodyWeightShoulder, gd)));
            hl = fmax_(hl, fmax_(b.hl(kBodyMuscleUpperArm, gu), b.hl(kBodyWeightUpperArm, gu)));
            hl = fmax_(hl, fmax_(b.hl(kBodyMuscleForearm, gf), b.hl(kBodyWeightForearm, gf)));
            return r;
        }, true, false);
        // hand
        const V3 ax = norm(sub(w, a));
        const V3 hc = add(w, mul(ax, 0.040f * H));
        build_blob(hc, 0.011f * H, 0.044f * H, 0.022f * H, 14, 16, [&](float v, float, float &k, V3 &, float &, unsigned char &) {
            k = 0.80f + 0.20f * smooth(0.1f, 0.6f, v) - 0.25f * smooth(0.55f, 1.0f, v) * 0.0f;
        });
    }

    // ---- neck and head
    const float neck = (b.f ? 0.031f : 0.040f) + 0.005f * b.a(kBodyMuscleNeck) + 0.005f * b.a(kBodyWeightNeck);
    Limb nl{v3(0, 0.825f * H, -0.004f * H), v3(0, 0.885f * H, 0.002f * H), v3(1, 0, 0)};
    build_tube(b, nl, 12, 28, [&](float t, float, float &hl, unsigned char &) {
        const float g = 1.0f - 0.4f * fabsf_(t - 0.5f);
        hl = fmax_(b.hl(kBodyMuscleNeck, g), b.hl(kBodyWeightNeck, g));
        return neck * (1.0f + 0.12f * smooth(0.5f, 0.0f, t));
    }, false, false);
    const V3 hc = v3(0, 0.928f * H, 0.010f * H);
    const float hrx = (b.f ? 0.050f : 0.055f) * H, hry = 0.068f * H, hrz = (b.f ? 0.060f : 0.064f) * H;
    build_blob(hc, hrx, hry, hrz, 44, 72, [&](float v, float th, float &k, V3 &off, float &, unsigned char &mat) {
        k = head_k(v, th, b.f);
        (void)mat;
        {
            auto g = [](float x, float s) { return fexp(-0.5f * (x / s) * (x / s)); };
            const float fa = fabsf_(adiff(th, kFront));
            // brows: an arch over each eye; eyes: an almond below; lips; his stubble over the jaw and chin
            const float bx = (fa - 0.36f) / 0.20f;
            const float brow = g(v - (0.612f + 0.012f * (1.0f - bx * bx)), 0.010f) * smooth(0.0f, 0.15f, 1.0f - bx * bx);
            const float eye = g(v - 0.553f, 0.009f) * g(fa - 0.36f, 0.085f);
            const float lips = g(v - 0.305f, 0.016f) * g(fa, 0.17f);
            const float stub = b.f ? 0.0f : smooth(0.42f, 0.33f, v) * smooth(1.35f, 1.0f, fa) * smooth(0.04f, 0.14f, v) *
                                                 (1.0f - 0.85f * g(v - 0.305f, 0.022f) * g(fa, 0.22f));
            g_paint = 0.0f;
            g_kind = kNoPaint;
            const float best[4] = {brow * 0.95f, eye, lips * 0.55f, stub * 0.55f};
            for (int q = 0; q < 4; ++q)
                if (best[q] > g_paint) { g_paint = best[q]; g_kind = static_cast<unsigned char>(q + 1); }
            if (g_paint < 0.01f) { g_paint = 0.0f; g_kind = kNoPaint; }
        }
        auto g = [](float x, float s) { return fexp(-0.5f * (x / s) * (x / s)); };
        const float af = adiff(th, kFront);
        // nose, chin, brow and the hollows of the eyes; ears at the sides; the back of the skull fuller
        const float nose = g(v - 0.46f, 0.045f) * g(af, 0.10f) * (v < 0.46f ? 1.0f : g(v - 0.46f, 0.06f) * 1.0f);
        const float chin = g(v - 0.17f, 0.06f) * g(af, 0.35f);
        const float brow = g(v - 0.61f, 0.04f) * g(af, 0.55f);
        const float eyes = g(v - 0.555f, 0.035f) * (g(adiff(th, kFront + 0.36f), 0.14f) + g(adiff(th, kFront - 0.36f), 0.14f));
        const float ears = g(v - 0.50f, 0.055f) * (g(adiff(th, kRight), 0.11f) + g(adiff(th, kLeft), 0.11f));
        const float skull = g(v - 0.62f, 0.20f) * g(adiff(th, kBack), 0.9f);
        const V3 dir = v3(fcos(th), 0, fsin(th));
        off = mul(dir, (0.007f * nose + 0.002f * chin + 0.003f * brow - 0.004f * eyes + 0.004f * ears + 0.010f * skull) * H);
    });
    g_paint = 0.0f;
    g_kind = kNoPaint;
    // hair: a cap over the head above the hairline (high on the forehead, by the ears at the sides, the nape behind)
    {
        const int rings = 22, segs = 72;
        const int base = g_mesh.nv;
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < segs; ++j)
            {
                const float th = 2.0f * kPi * j / segs;
                const float af = fabsf_(adiff(th, kFront)) / kPi;   // 0 the face .. 1 the back
                float line = 0.73f - 0.09f * smooth(0.04f, 0.30f, af) - 0.10f * smooth(0.30f, 0.52f, af) -
                             (b.f ? 0.26f : 0.18f) * smooth(0.58f, 0.95f, af);
                // sideburns in front of the ears
                const float sb = fexp(-0.5f * ((af - 0.43f) / 0.035f) * ((af - 0.43f) / 0.035f));
                line -= (b.f ? 0.05f : 0.10f) * sb;
                const float t = static_cast<float>(i) / (rings - 1);
                const float v = line + (1.0f - line) * t;
                const float phi = -kPi * 0.5f + kPi * v, cr = fcos(phi);
                const float k = head_k(v, th, b.f);
                const float lift = 1.012f + (b.f ? 0.070f : 0.040f) * smooth(0.0f, 0.25f, t);   // the edge lies on the skin
                const float skull = fexp(-0.5f * ((v - 0.62f) / 0.20f) * ((v - 0.62f) / 0.20f)) *
                                    fexp(-0.5f * (adiff(th, kBack) / 0.9f) * (adiff(th, kBack) / 0.9f));
                V3 p = v3(hrx * cr * fcos(th) * k * lift, hry * fsin(phi) * lift, hrz * cr * fsin(th) * k * lift);
                p = add(p, mul(v3(fcos(th), 0, fsin(th)), 0.010f * skull * H * lift));
                vert(add(hc, p), kHair, 0);
            }
        grid(base, rings, segs);
        cap(base + (rings - 1) * segs, segs, add(hc, v3(0, hry * (b.f ? 1.075f : 1.045f), 0)), kHair, 0);
    }
    if (b.f)
    {
        // a ponytail from the back of the head
        Limb pl{add(hc, v3(0, 0.030f * H, -hrz * 0.92f)), add(hc, v3(0, -0.11f * H, -hrz * 1.25f)), v3(1, 0, 0)};
        build_tube(b, pl, 26, 20, [&](float t, float, float &, unsigned char &mat) {
            mat = t > 0.06f && t < 0.10f ? kCloth : kHair;   // the tie
            const float tie = t > 0.06f && t < 0.10f ? 0.004f : 0.0f;
            return 0.014f + 0.016f * fexp(-0.5f * ((t - 0.35f) / 0.22f) * ((t - 0.35f) / 0.22f)) - 0.010f * t * t + tie;
        }, true, true);
    }
    normals();
}

// ---------------------------------------------------------------------------------------------------- drawing
struct Cache
{
    BodyLook look{};
    int w = 0, h = 0;
    bool valid = false;
    u32 *rgba = nullptr;   // w*h, straight alpha 0xAABBGGRR
};
Cache g_cache;

struct Px
{
    float z;
    u32 c;
};

inline u32 pack(float r, float g, float b)
{
    const int R = static_cast<int>(clampf(r, 0, 1) * 255.0f + 0.5f), G = static_cast<int>(clampf(g, 0, 1) * 255.0f + 0.5f),
              B = static_cast<int>(clampf(b, 0, 1) * 255.0f + 0.5f);
    return 0xFF000000u | static_cast<u32>(B) << 16 | static_cast<u32>(G) << 8 | static_cast<u32>(R);
}

void render(const BodyLook &look, int w, int h)
{
    build_body(look);
    const int W = w * 2, Hh = h * 2;
    Px *buf = static_cast<Px *>(malloc(sizeof(Px) * static_cast<std::size_t>(W) * Hh));
    if (!buf) return;
    for (int i = 0; i < W * Hh; ++i) buf[i] = Px{1e9f, 0};
    const float H = look.female ? 1.70f : 1.84f;
    const float scale = (Hh * 0.92f) / (1.0f * H);
    const float cx = W * 0.5f, base = Hh * 0.965f;
    const float cy = fcos(look.yaw), sy = fsin(look.yaw);
    // view-space positions (x right, y up, z towards the viewer) and normals
    static V3 *vp = nullptr, *vn = nullptr;
    if (!vp) vp = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vn) vn = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vp || !vn) { free(buf); return; }
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        const V3 p = g_mesh.v[i].p, n = g_mesh.v[i].n;
        vp[i] = v3(p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy);
        vn[i] = v3(n.x * cy + n.z * sy, n.y, -n.x * sy + n.z * cy);
    }
    const V3 L = norm(v3(-0.45f, 0.55f, 0.70f)), L2 = norm(v3(0.7f, 0.1f, -0.3f)), Hv = norm(add(L, v3(0, 0, 1)));
    const float sr = look.skin.r / 255.0f, sg = look.skin.g / 255.0f, sb = look.skin.b / 255.0f;
    const float hr = look.hair.r / 255.0f, hg = look.hair.g / 255.0f, hb = look.hair.b / 255.0f;
    for (int k = 0; k < g_mesh.nt; ++k)
    {
        const int i0 = g_mesh.t[k][0], i1 = g_mesh.t[k][1], i2 = g_mesh.t[k][2];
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
        const unsigned char mat = g_mesh.v[i0].mat;
        // the paint of the triangle: the kind of its most painted corner
        unsigned char kind = g_mesh.v[i0].kind;
        {
            float pm = g_mesh.v[i0].paint;
            if (g_mesh.v[i1].paint > pm) { pm = g_mesh.v[i1].paint; kind = g_mesh.v[i1].kind; }
            if (g_mesh.v[i2].paint > pm) kind = g_mesh.v[i2].kind;
        }
        for (int py = by0; py < by1; ++py)
            for (int px = bx0; px < bx1; ++px)
            {
                const float fx = px + 0.5f, fy = py + 0.5f;
                const float w0 = ((x1 - fx) * (y2 - fy) - (x2 - fx) * (y1 - fy)) * inv;
                const float w1 = ((x2 - fx) * (y0 - fy) - (x0 - fx) * (y2 - fy)) * inv;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const float z = -(w0 * vp[i0].z + w1 * vp[i1].z + w2 * vp[i2].z);
                Px &o = buf[py * W + px];
                if (z >= o.z) continue;
                V3 n = norm(add(add(mul(vn[i0], w0), mul(vn[i1], w1)), mul(vn[i2], w2)));
                if (n.z < 0) n = mul(n, -1.0f);   // the inside of a shell seen through a gap
                const float hl = w0 * g_mesh.v[i0].hl + w1 * g_mesh.v[i1].hl + w2 * g_mesh.v[i2].hl;
                const float dif = fmax_(0.0f, dot(n, L)), dif2 = fmax_(0.0f, dot(n, L2));
                float spec = fmax_(0.0f, dot(n, Hv));
                for (int q = 0; q < 5; ++q) spec *= spec;   // ^32
                float rim = 1.0f - fmax_(0.0f, n.z);
                rim = rim * rim * rim;
                float r, g, bl, ks;
                if (mat == kSkin)
                {
                    r = sr; g = sg; bl = sb; ks = 0.10f;
                    const float pw = w0 * g_mesh.v[i0].paint + w1 * g_mesh.v[i1].paint + w2 * g_mesh.v[i2].paint;
                    if (pw > 0.005f)
                    {
                        float pr, pg, pb;
                        if (kind == kPaintBrow) { pr = hr * 0.85f; pg = hg * 0.85f; pb = hb * 0.85f; }
                        else if (kind == kPaintEye) { pr = 0.10f; pg = 0.07f; pb = 0.06f; }
                        else if (kind == kPaintLips) { pr = sr * 0.80f + 0.05f; pg = sg * 0.58f; pb = sb * 0.62f; }
                        else { pr = sr * 0.55f + hr * 0.25f; pg = sg * 0.55f + hg * 0.25f; pb = sb * 0.58f + hb * 0.25f; }
                        const float t = clampf(pw, 0, 1);
                        r += (pr - r) * t; g += (pg - g) * t; bl += (pb - bl) * t;
                    }
                }
                else if (mat == kHair) { r = hr; g = hg; bl = hb; ks = 0.22f; }

                else { r = 0.20f; g = 0.21f; bl = 0.25f; ks = 0.05f; }
                const float lit = 0.30f + 0.70f * dif + 0.18f * dif2;
                r = r * lit + ks * spec + 0.16f * rim * 0.75f;
                g = g * lit + ks * spec + 0.16f * rim * 0.85f;
                bl = bl * lit + ks * spec + 0.16f * rim;
                if (hl > 0.02f)
                {
                    // the part the slider moves, in the PS5 blue
                    const float t = clampf(hl, 0, 1) * 0.65f;
                    r = r + (0.22f - r) * t + 0.10f * t;
                    g = g + (0.55f - g) * t + 0.10f * t;
                    bl = bl + (1.00f - bl) * t + 0.10f * t;
                }
                o.z = z;
                o.c = pack(r, g, bl);
            }
    }
    // 2x2 down to the picture, with coverage as alpha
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
                    const Px &p = buf[(2 * y + (q >> 1)) * W + 2 * x + (q & 1)];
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
    free(buf);
    g_cache.look = look;
    g_cache.w = w;
    g_cache.h = h;
    g_cache.valid = g_cache.rgba != nullptr;
}

bool same_look(const BodyLook &a, const BodyLook &b)
{
    if (a.female != b.female || a.highlight != b.highlight || a.yaw != b.yaw) return false;
    if (a.skin.r != b.skin.r || a.skin.g != b.skin.g || a.skin.b != b.skin.b) return false;
    if (a.hair.r != b.hair.r || a.hair.g != b.hair.g || a.hair.b != b.hair.b) return false;
    for (int i = 0; i < kBodyControls; ++i)
        if (a.amount[i] != b.amount[i]) return false;
    return true;
}

bool same_text(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b)
    {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x + 32);
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y + 32);
        if (x != y) return false;
    }
    return *a == *b;
}

const char *const kNames[kBodyControls] = {
    "Butt: shape", "Chest: height", "Chest: lift", "Chest: volume", "Hip: height", "Muscle: back", "Muscle: belly",
    "Muscle: biceps", "Muscle: butt", "Muscle: calf", "Muscle: chest", "Muscle: forearm", "Muscle: hip", "Muscle: neck",
    "Muscle: obliques", "Muscle: shoulder", "Muscle: thigh", "Muscle: triceps", "Muscle: upper arm", "Thigh: upper width",
    "Weight: back", "Weight: belly", "Weight: butt", "Weight: calf", "Weight: chest", "Weight: forearm", "Weight: hip",
    "Weight: neck", "Weight: obliques", "Weight: shoulder", "Weight: thigh", "Weight: upper arm", "Breasts: plastic",
    "Breasts: spacing", "Belly: roundness"};
} // namespace

int body_control(const char *name)
{
    if (!name) return -1;
    for (int i = 0; i < kBodyControls; ++i)
        if (same_text(name, kNames[i])) return i;
    return -1;
}

void body_draw(Surface &s, int x, int y, int w, int h, const BodyLook &look, float alpha)
{
    if (w <= 0 || h <= 0) return;
    if (!g_mesh.v)
    {
        g_mesh.v = static_cast<Vert *>(malloc(sizeof(Vert) * kMaxVerts));
        g_mesh.t = static_cast<int(*)[3]>(malloc(sizeof(int[3]) * kMaxTris));
        if (!g_mesh.v || !g_mesh.t) return;
    }
    if (!g_cache.valid || g_cache.w != w || g_cache.h != h || !same_look(g_cache.look, look)) render(look, w, h);
    if (!g_cache.valid) return;
    // a soft shadow on the floor
    for (int py = 0; py < 40; ++py)
    {
        const int sy = y + static_cast<int>(h * 0.965f) - 20 + py;
        if (sy < 0 || sy >= s.height) continue;
        for (int px = -w / 4; px <= w / 4; ++px)
        {
            const int sx = x + w / 2 + px;
            if (sx < 0 || sx >= s.width) continue;
            const float ex = static_cast<float>(px) / (w * 0.22f), ey = (py - 20) / 14.0f;
            const float d = ex * ex + ey * ey;
            if (d >= 1.0f) continue;
            const float a = (1.0f - d) * (1.0f - d) * 0.35f * alpha;
            u32 &dst = s.pixels[sy * s.stride + sx];
            const float k = 1.0f - a;
            const u32 r = static_cast<u32>((dst & 0xFF) * k), g = static_cast<u32>(((dst >> 8) & 0xFF) * k), b = static_cast<u32>(((dst >> 16) & 0xFF) * k);
            dst = (dst & 0xFF000000u) | b << 16 | g << 8 | r;
        }
    }
    for (int py = 0; py < h; ++py)
    {
        const int sy = y + py;
        if (sy < 0 || sy >= s.height) continue;
        for (int px = 0; px < w; ++px)
        {
            const int sx = x + px;
            if (sx < 0 || sx >= s.width) continue;
            const u32 c = g_cache.rgba[py * w + px];
            const float a = ((c >> 24) & 0xFF) / 255.0f * alpha;
            if (a <= 0.0f) continue;
            u32 &dst = s.pixels[sy * s.stride + sx];
            const float k = 1.0f - a;
            const u32 r = static_cast<u32>((dst & 0xFF) * k + (c & 0xFF) * a);
            const u32 g = static_cast<u32>(((dst >> 8) & 0xFF) * k + ((c >> 8) & 0xFF) * a);
            const u32 b = static_cast<u32>(((dst >> 16) & 0xFF) * k + ((c >> 16) & 0xFF) * a);
            dst = (dst & 0xFF000000u) | b << 16 | g << 8 | r;
        }
    }
}
} // namespace se
