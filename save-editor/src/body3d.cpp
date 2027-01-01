// Flan Saves' own figure for the body sliders: a body sculpted from rounded shapes (pelvis, ribcage, each muscle, the
// limbs, hands, feet, the head and its features) blended smoothly into one skin, so the sliders grow and shrink the
// parts they name. The skin is found on a grid (a coarse pass, then a fine one near the surface only) and drawn by a
// small software rasterizer: per-pixel light with a soft skin tone, shadowing from the shape itself, a floor shadow
// and 2x2 supersampling. It is not the game's character. Freestanding: only malloc and free, its own math.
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
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
// the angle of (x, y), -pi..pi
float fatan2(float y, float x)
{
    const float ax = fabsf_(x), ay = fabsf_(y);
    const float mx = fmax_(ax, ay), mn = fmin_(ax, ay);
    if (mx < 1e-12f) return 0.0f;
    const float a = mn / mx, s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = kPi * 0.5f - r;
    if (x < 0) r = kPi - r;
    return y < 0 ? -r : r;
}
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
float len(V3 a) { return fsqrt(dot(a, a)); }
V3 norm(V3 a)
{
    const float l = len(a);
    return l > 1e-12f ? mul(a, 1.0f / l) : v3(0, 1, 0);
}
V3 lerp3(V3 a, V3 b, float t) { return add(a, mul(sub(b, a), t)); }

// ---------------------------------------------------------------------------------------------------- the shapes
// The figure is measured for a person 1.75 m tall (metres, y up, z forward, x to the figure's left) and scaled.
enum Group : unsigned char
{
    kGTorso,   // can carry a top or shorts
    kGThigh,   // can carry shorts
    kGLimb,
    kGHead,
    kGHair
};
enum Kind : unsigned char
{
    kEll,      // an ellipsoid: a centre, b radii
    kCap,      // a tapered capsule from a to b, radius r1 to r2
    kCarve     // an ellipsoid taken away
};
struct Prim
{
    unsigned char kind, group;
    signed char ctl[3];   // the sliders that move it (for the highlight)
    V3 a, b;
    float r1, r2, k;      // k: how softly it joins what came before
    V3 bc;                // bounds
    float br;
    float hair_line;      // hair only: how far down it reaches at the back
    float fade;           // hair only: how far the line climbs at the sides (a short cut's faded sides)
    bool hs;              // made in head space (the head is drawn a little larger than the body's scale)
};
constexpr int kMaxPrims = 100;
Prim g_prims[kMaxPrims];
int g_np = 0;
float g_S = 1.0f;         // scale from the 1.75 m figure
// the head and hair are made at the body's scale, then drawn larger about the chin and set a little lower, so the
// head sits on a shorter neck as the characters' do
float g_hk = 1.0f;
constexpr float kHeadPivot = 1.56f, kHeadDrop = 0.012f;
V3 head_in(V3 w)
{
    const float P = kHeadPivot * g_S, D = kHeadDrop * g_S;
    return v3(w.x / g_hk, (w.y - P + D) / g_hk + P, w.z / g_hk);
}
V3 head_out(V3 u)
{
    const float P = kHeadPivot * g_S, D = kHeadDrop * g_S;
    return v3(u.x * g_hk, (u.y - P) * g_hk + P - D, u.z * g_hk);
}

void prim_bounds(Prim &p)
{
    if (p.kind == kCap)
    {
        p.bc = lerp3(p.a, p.b, 0.5f);
        p.br = len(sub(p.b, p.a)) * 0.5f + fmax_(p.r1, p.r2);
    }
    else
    {
        p.bc = p.a;
        p.br = fmax_(p.b.x, fmax_(p.b.y, p.b.z));
    }
    p.br += p.k;
}
Prim &prim(unsigned char kind, unsigned char group, V3 a, V3 b, float r1, float r2, float k, int c0 = -1, int c1 = -1, int c2 = -1)
{
    static Prim dummy;
    if (g_np >= kMaxPrims) return dummy;
    Prim &p = g_prims[g_np++];
    const float S = g_S;
    p.kind = kind;
    p.group = group;
    p.ctl[0] = static_cast<signed char>(c0);
    p.ctl[1] = static_cast<signed char>(c1);
    p.ctl[2] = static_cast<signed char>(c2);
    p.a = mul(a, S);
    p.b = kind == kCap ? mul(b, S) : mul(b, S);
    p.r1 = r1 * S;
    p.r2 = r2 * S;
    p.k = k * S;
    p.hair_line = 0.0f;
    p.fade = 0.0f;
    p.hs = false;
    prim_bounds(p);
    return p;
}
Prim &ell(unsigned char g, V3 c, V3 r, float k, int c0 = -1, int c1 = -1, int c2 = -1) { return prim(kEll, g, c, r, 0, 0, k, c0, c1, c2); }
Prim &cap(unsigned char g, V3 a, V3 b, float r1, float r2, float k, int c0 = -1, int c1 = -1, int c2 = -1)
{
    return prim(kCap, g, a, b, r1, r2, k, c0, c1, c2);
}

float sd_ell(V3 p, V3 c, V3 r)
{
    const V3 q = sub(p, c);
    const float k0 = len(v3(q.x / r.x, q.y / r.y, q.z / r.z));
    const float k1 = len(v3(q.x / (r.x * r.x), q.y / (r.y * r.y), q.z / (r.z * r.z)));
    return k1 > 1e-12f ? k0 * (k0 - 1.0f) / k1 : -fmin_(r.x, fmin_(r.y, r.z));
}
float sd_cap(V3 p, V3 a, V3 b, float r1, float r2)
{
    const V3 pa = sub(p, a), ba = sub(b, a);
    const float t = clampf(dot(pa, ba) / fmax_(dot(ba, ba), 1e-12f), 0.0f, 1.0f);
    return len(sub(pa, mul(ba, t))) - lerpf(r1, r2, t);
}
float sd_prim(const Prim &pr, V3 p)
{
    if (pr.hs) p = head_in(p);
    float d = pr.kind == kCap ? sd_cap(p, pr.a, pr.b, pr.r1, pr.r2) : sd_ell(p, pr.a, pr.b);
    if (pr.group == kGHair)
    {
        // hair is the cap above the hairline: high on the forehead, by the ears, down to the nape behind
        const float S = g_S;
        const float z = (p.z - pr.a.z) / S;
        const float line = (1.600f + 1.15f * fmax_(z, 0.0f) - pr.hair_line * fmax_(-z, 0.0f) + pr.fade * fabsf_(p.x / S)) * S;
        d = fmax_(d, line - p.y);
    }
    return pr.hs ? d * g_hk : d;
}
float smin(float a, float b, float k)
{
    const float h = fmax_(k - fabsf_(a - b), 0.0f) / k;
    return fmin_(a, b) - h * h * k * 0.25f;
}

// the distance to the skin (negative inside); *grp the group of the nearest shape
// the shapes near the part of the grid being worked on (all of them when g_list is null)
const unsigned char *g_list = nullptr;
int g_nlist = 0;

float field(V3 p, unsigned char *grp = nullptr)
{
    float d = 1e9f, best = 1e9f;
    unsigned char g = kGTorso;
    const int n = g_list ? g_nlist : g_np;
    for (int j = 0; j < n; ++j)
    {
        const Prim &pr = g_prims[g_list ? g_list[j] : j];
        const float lb = len(sub(p, pr.bc)) - pr.br;
        if (pr.kind == kCarve)
        {
            if (lb > 0.0f) continue;
            const float dc = sd_ell(p, pr.a, pr.b);
            d = -smin(-d, dc, pr.k);
            continue;
        }
        if (lb > d + pr.k && lb > best) continue;
        const float di = sd_prim(pr, p);
        if (di < best)
        {
            best = di;
            g = pr.group;
        }
        d = smin(d, di, pr.k);
    }
    if (grp) *grp = g;
    return d;
}

// the distance to the nearest shape of each group (not blended)
void group_dist(V3 p, float d[5])
{
    for (int g = 0; g < 5; ++g) d[g] = 1e9f;
    const int n = g_list ? g_nlist : g_np;
    for (int j = 0; j < n; ++j)
    {
        const Prim &pr = g_prims[g_list ? g_list[j] : j];
        if (pr.kind == kCarve) continue;
        const float lb = len(sub(p, pr.bc)) - pr.br;
        if (lb > d[pr.group]) continue;
        const float di = sd_prim(pr, p);
        if (di < d[pr.group]) d[pr.group] = di;
    }
}

struct Body
{
    const BodyLook *look;
    bool f;
    float a(int c) const { return clampf(look->amount[c], -1.0f, 1.0f); }
};

void build_shapes(const Body &b)
{
    g_np = 0;
    const bool f = b.f;
    auto A = [&](int c) { return b.a(c); };
    // ---- the torso
    const float hipy = 0.93f + 0.025f * A(kBodyHipHeight);
    const float hipw = (f ? 0.178f : 0.154f) + 0.010f * A(kBodyWeightHip) + 0.006f * A(kBodyMuscleHip);
    ell(kGTorso, v3(0, hipy, -0.005f), v3(hipw, 0.11f, f ? 0.108f : 0.102f), 0.0f, kBodyHipHeight, kBodyWeightHip, kBodyMuscleHip);
    // the waist: Weight: obliques (the editor's Waist) takes it in or lets it out at the sides
    const float waist = (f ? 0.116f : 0.128f) + 0.015f * A(kBodyWeightObliques) + 0.010f * A(kBodyWeightBelly);
    ell(kGTorso, v3(0, 1.075f, 0.005f), v3(waist, 0.13f, (f ? 0.082f : 0.092f) + 0.012f * A(kBodyWeightBelly) + 0.004f * A(kBodyWeightObliques)), 0.07f,
        kBodyWeightObliques);
    const float ribw = (f ? 0.132f : 0.158f) + 0.008f * A(kBodyWeightBack) + 0.006f * A(kBodyMuscleBack);
    ell(kGTorso, v3(0, 1.245f, -0.008f), v3(ribw, 0.165f, f ? 0.102f : 0.110f), 0.08f, kBodyWeightBack);
    // the upper back and the trapezius up to the neck
    const float trap = (f ? 0.028f : 0.033f) + 0.010f * A(kBodyMuscleShoulder) + 0.008f * A(kBodyWeightShoulder);
    ell(kGTorso, v3(0, 1.405f, -0.035f), v3(f ? 0.125f : 0.145f, 0.075f, 0.075f + 0.01f * A(kBodyWeightBack)), 0.06f, kBodyWeightBack);
    cap(kGTorso, v3(-0.045f, 1.465f, -0.035f), v3(-0.17f, 1.425f, -0.025f), trap, trap * 0.7f, 0.05f, kBodyMuscleShoulder, kBodyWeightShoulder);
    cap(kGTorso, v3(0.045f, 1.465f, -0.035f), v3(0.17f, 1.425f, -0.025f), trap, trap * 0.7f, 0.05f, kBodyMuscleShoulder, kBodyWeightShoulder);
    // the lats
    const float lat = (f ? 0.040f : 0.064f) + 0.020f * A(kBodyMuscleBack);
    for (int s = -1; s <= 1; s += 2)
        ell(kGTorso, v3(s * (ribw - 0.035f), 1.26f, -0.045f), v3(lat, 0.13f, 0.055f), 0.05f, kBodyMuscleBack);
    // the chest: pecs, and breasts for her
    const float chesty = 1.30f + 0.020f * A(kBodyChestHeight);
    const float pec = (f ? 0.030f : 0.043f) + 0.014f * A(kBodyMuscleChest) + 0.008f * A(kBodyWeightChest);
    for (int s = -1; s <= 1; s += 2)
        ell(kGTorso, v3(s * 0.066f, chesty, 0.050f), v3(0.070f, 0.052f, pec), 0.05f, kBodyMuscleChest, kBodyWeightChest);
    if (!f)
    {
        // the breastbone's groove between the pecs, and their lower edge
        for (int s = -1; s <= 1; s += 2)
            prim(kCarve, kGTorso, v3(s * 0.070f, chesty - 0.072f, 0.050f + pec + 0.030f), v3(0.064f, 0.016f, 0.026f), 0, 0, 0.040f);
    }
    // the collarbones, from the base of the neck out to the shoulders
    for (int s = -1; s <= 1; s += 2)
        cap(kGTorso, v3(s * 0.020f, 1.430f, 0.030f), v3(s * 0.165f, 1.440f, -0.005f), 0.026f, 0.030f, 0.05f);
    if (f)
    {
        const float vol = clampf(1.0f + 0.32f * A(kBodyChestVolume) + 0.12f * A(kBodyWeightChest) + 0.18f * A(kBodyBreastsPlastic), 0.45f, 1.6f);
        const float lift = 0.5f + 0.25f * A(kBodyChestLift) + 0.25f * A(kBodyBreastsPlastic);   // 0 falls .. 1 high
        const float spread = 0.071f + 0.012f * A(kBodyBreastsSpacing);
        const float r = 0.050f * vol;
        for (int s = -1; s <= 1; s += 2)
        {
            const float yb = chesty - 0.050f - 0.030f * (1.0f - lift) * vol;
            // a teardrop: the fullness low, a slope up into the chest above it, blended in rather than set on
            ell(kGTorso, v3(s * spread, yb, 0.068f + 0.020f * vol), v3(r * 1.05f, r * (1.0f - 0.08f * lift), r * 0.88f), 0.045f,
                kBodyChestVolume, kBodyBreastsPlastic, kBodyChestLift);
            g_prims[g_np - 1].ctl[0] = kBodyChestVolume;
            ell(kGTorso, v3(s * spread * 1.02f, yb + r * 0.60f, 0.056f + 0.010f * vol), v3(r * 0.80f, r * 0.75f, r * 0.45f), 0.05f,
                kBodyChestVolume, kBodyBreastsPlastic, kBodyChestLift);
            g_prims[g_np - 1].ctl[0] = kBodyChestVolume;
        }
    }
    // the belly and its muscles
    const float belly = 0.045f * fmax_(0.0f, A(kBodyWeightBelly)) + 0.030f * fmax_(0.0f, A(kBodyBellyRoundness)) -
                        0.012f * fmax_(0.0f, A(kBodyMuscleBelly));
    if (belly > 0.004f)
        ell(kGTorso, v3(0, 1.04f + belly * 0.5f, 0.055f + belly * 0.5f), v3(0.105f + belly, 0.095f + belly * 0.45f, 0.04f + belly), 0.06f,
            kBodyWeightBelly, kBodyBellyRoundness, kBodyMuscleBelly);
    // the abs show as the belly muscle slider goes up
    const float abs_ = fmax_(0.0f, A(kBodyMuscleBelly)) + (f ? 0.0f : 0.25f);
    if (abs_ > 0.05f)
        for (int r = 0; r < 3; ++r)
            for (int s = -1; s <= 1; s += 2)
                ell(kGTorso, v3(s * 0.029f, 1.165f - 0.056f * r, 0.066f), v3(0.027f, 0.026f, 0.014f + 0.010f * abs_), 0.03f, kBodyMuscleBelly);
    // obliques and love handles, the hips
    const float obl = fmax_(0.016f, 0.030f + 0.014f * A(kBodyMuscleObliques) + 0.018f * A(kBodyWeightObliques));
    for (int s = -1; s <= 1; s += 2)
        ell(kGTorso, v3(s * (waist - 0.025f), 1.05f, -0.005f), v3(obl + 0.005f, 0.080f, 0.060f), 0.09f, kBodyMuscleObliques, kBodyWeightObliques);
    const float hipb = 0.040f + 0.016f * A(kBodyMuscleHip) + 0.020f * A(kBodyWeightHip);
    for (int s = -1; s <= 1; s += 2)
        ell(kGTorso, v3(s * (hipw - 0.025f), hipy - 0.02f, 0.0f), v3(hipb, 0.085f, 0.070f), 0.05f, kBodyMuscleHip, kBodyWeightHip, kBodyHipHeight);
    // the glutes
    const float glute = (f ? 0.090f : 0.078f) + 0.012f * A(kBodyMuscleButt) + 0.016f * A(kBodyWeightButt) + 0.008f * A(kBodyButtShape);
    for (int s = -1; s <= 1; s += 2)
        ell(kGTorso, v3(s * 0.066f, hipy - 0.035f - 0.01f * A(kBodyWeightButt), -0.060f - 0.012f * A(kBodyButtShape)),
            v3(glute, glute * 1.02f, glute * (0.82f + 0.08f * A(kBodyButtShape))), 0.04f, kBodyButtShape, kBodyMuscleButt, kBodyWeightButt);
    // a smooth mannequin groin between the thighs, so no crease shades dark there
    ell(kGTorso, v3(0, hipy - 0.075f, 0.030f), v3(0.062f, 0.055f, 0.052f), 0.06f);
    // ---- the neck and head
    const float neck = (f ? 0.055f : 0.063f) + 0.007f * A(kBodyMuscleNeck) + 0.008f * A(kBodyWeightNeck);
    cap(kGLimb, v3(0, 1.43f, -0.025f), v3(0, 1.585f, -0.005f), neck, neck * 0.88f, 0.05f, kBodyMuscleNeck, kBodyWeightNeck);
    g_hk = f ? 1.06f : 1.07f;
    const int head0 = g_np;
    ell(kGHead, v3(0, 1.650f, -0.010f), v3(f ? 0.071f : 0.076f, 0.088f, 0.095f), 0.03f);
    ell(kGHead, v3(0, 1.676f, -0.030f), v3(f ? 0.070f : 0.074f, 0.068f, 0.080f), 0.04f);   // the crown and the back of the skull
    ell(kGHead, v3(0, 1.598f, 0.030f), v3(f ? 0.047f : 0.055f, 0.058f, 0.063f), 0.035f);   // the jaw
    ell(kGHead, v3(0, 1.556f, 0.058f), f ? v3(0.020f, 0.016f, 0.020f) : v3(0.027f, 0.019f, 0.024f), 0.03f);   // the chin
    cap(kGHead, v3(0, 1.640f, 0.087f), v3(0, 1.607f, 0.101f), 0.008f, 0.012f, 0.016f);   // the nose
    for (int s = -1; s <= 1; s += 2) ell(kGHead, v3(s * 0.008f, 1.605f, 0.094f), v3(0.009f, 0.007f, 0.008f), 0.012f);   // its wings
    cap(kGHead, v3(-0.040f, 1.657f, 0.077f), v3(0.040f, 1.657f, 0.077f), 0.009f, 0.009f, 0.02f);   // the brow
    for (int s = -1; s <= 1; s += 2)
    {
        ell(kGHead, v3(s * 0.073f, 1.628f, -0.008f), v3(0.013f, 0.030f, 0.020f), 0.012f);   // ears
        ell(kGHead, v3(s * 0.047f, 1.620f, 0.050f), v3(0.020f, 0.014f, 0.020f), 0.03f);   // cheekbones
        prim(kCarve, kGHead, v3(s * 0.033f, 1.638f, 0.092f), v3(0.019f, 0.013f, 0.014f), 0, 0, 0.018f);   // eye sockets
    }
    // lips
    ell(kGHead, v3(0, 1.582f, 0.084f), v3(0.021f, 0.006f, 0.009f), 0.010f);
    ell(kGHead, v3(0, 1.573f, 0.082f), v3(0.019f, 0.006f, 0.009f), 0.010f);
    for (int k = head0; k < g_np; ++k)
    {
        Prim &pr = g_prims[k];
        pr.hs = true;
        pr.bc = head_out(pr.bc);
        pr.br *= g_hk;
    }
    // ---- the arms, hanging a little away from the body
    const float sx = f ? 0.170f : 0.196f;
    const float upa = (f ? 0.040f : 0.047f) + 0.004f * A(kBodyMuscleUpperArm) + 0.006f * A(kBodyWeightUpperArm);
    const float fore = (f ? 0.033f : 0.040f) + 0.004f * A(kBodyMuscleForearm) + 0.005f * A(kBodyWeightForearm);
    const float delt = (f ? 0.050f : 0.064f) + 0.008f * A(kBodyMuscleShoulder) + 0.006f * A(kBodyWeightShoulder);
    const float bic = (f ? 0.022f : 0.030f) + 0.010f * A(kBodyMuscleBiceps) + 0.003f * A(kBodyMuscleUpperArm);
    const float tri = (f ? 0.026f : 0.032f) + 0.009f * A(kBodyMuscleTriceps) + 0.003f * A(kBodyMuscleUpperArm);
    for (int s = -1; s <= 1; s += 2)
    {
        const V3 S = v3(s * sx, 1.425f, -0.015f), E = v3(s * (sx + 0.050f), 1.150f, -0.035f), W = v3(s * (sx + 0.078f), 0.905f, -0.005f);
        ell(kGLimb, add(S, v3(s * 0.010f, -0.045f, 0.0f)), v3(delt * 0.92f, delt * 1.20f, delt * 1.02f), 0.06f, kBodyMuscleShoulder, kBodyWeightShoulder);
        cap(kGLimb, S, E, upa, upa * 0.78f, 0.04f, kBodyMuscleUpperArm, kBodyWeightUpperArm);
        ell(kGLimb, add(lerp3(S, E, 0.52f), v3(0, 0, 0.020f)), v3(bic, 0.068f, bic), 0.03f, kBodyMuscleBiceps, kBodyMuscleUpperArm);
        ell(kGLimb, add(lerp3(S, E, 0.42f), v3(0, 0, -0.024f)), v3(tri * 0.95f, 0.080f, tri), 0.03f, kBodyMuscleTriceps, kBodyMuscleUpperArm);
        cap(kGLimb, E, W, fore, fore * 0.60f, 0.03f, kBodyMuscleForearm, kBodyWeightForearm);
        ell(kGLimb, add(lerp3(E, W, 0.25f), v3(0, 0, 0.005f)), v3(fore * 1.05f, 0.075f, fore * 0.92f), 0.03f, kBodyMuscleForearm, kBodyWeightForearm);
        // the hand: a palm, the fingers together, the thumb
        const V3 pc = add(W, v3(s * 0.004f, -0.052f, 0.006f));
        ell(kGLimb, pc, v3(0.017f, 0.047f, 0.041f), 0.02f);
        cap(kGLimb, add(pc, v3(0, -0.035f, 0.0f)), add(pc, v3(-s * 0.010f, -0.115f, 0.010f)), 0.017f, 0.012f, 0.012f);
        cap(kGLimb, add(pc, v3(0, -0.035f, 0.020f)), add(pc, v3(-s * 0.010f, -0.105f, 0.035f)), 0.012f, 0.010f, 0.010f);
        cap(kGLimb, add(pc, v3(-s * 0.010f, -0.010f, 0.035f)), add(pc, v3(-s * 0.020f, -0.060f, 0.050f)), 0.011f, 0.009f, 0.012f);
    }
    // ---- the legs
    const float thigh = (f ? 0.085f : 0.082f) + 0.008f * A(kBodyMuscleThigh) + 0.010f * A(kBodyWeightThigh);
    const float upper = 0.010f * A(kBodyThighUpperWidth);
    const float calf = (f ? 0.044f : 0.050f) + 0.008f * A(kBodyMuscleCalf) + 0.008f * A(kBodyWeightCalf);
    for (int s = -1; s <= 1; s += 2)
    {
        // her hip joints sit wider than his, so her thighs part just below the hips as his do
        const V3 Hj = v3(s * (f ? 0.101f : 0.092f), hipy - 0.02f, 0.0f), K = v3(s * (f ? 0.095f : 0.098f), 0.495f, 0.012f),
                 An = v3(s * 0.102f, 0.085f, -0.012f);
        cap(kGThigh, Hj, K, thigh, 0.052f, 0.06f, kBodyMuscleThigh, kBodyWeightThigh);
        ell(kGThigh, add(lerp3(Hj, K, 0.42f), v3(0, 0, 0.028f)), v3(thigh * 0.78f, 0.15f, thigh * 0.62f), 0.05f, kBodyMuscleThigh, kBodyWeightThigh);
        ell(kGThigh, add(lerp3(Hj, K, 0.16f), v3(s * 0.035f, 0, 0)), v3(0.045f + fmax_(upper, -0.02f), 0.085f, 0.060f), 0.05f,
            kBodyThighUpperWidth);
        ell(kGLimb, add(K, v3(0, 0.005f, 0.030f)), v3(0.030f, 0.034f, 0.020f), 0.04f);
        ell(kGThigh, add(K, v3(-s * 0.018f, 0.085f, 0.012f)), v3(0.034f, 0.060f, 0.036f), 0.05f, kBodyMuscleThigh, kBodyWeightThigh);
        cap(kGLimb, K, An, 0.047f, 0.031f, 0.05f, kBodyMuscleCalf, kBodyWeightCalf);
        ell(kGLimb, add(lerp3(K, An, 0.30f), v3(-s * 0.004f, 0, -0.022f)), v3(calf * 1.02f, 0.125f, calf * 1.05f), 0.05f, kBodyMuscleCalf, kBodyWeightCalf);
        // the foot
        cap(kGLimb, add(An, v3(0, -0.050f, -0.040f)), add(An, v3(s * 0.010f, -0.066f, 0.150f)), 0.030f, 0.018f, 0.03f);
        ell(kGLimb, add(An, v3(s * 0.004f, -0.052f, 0.062f)), v3(0.036f, 0.024f, 0.078f), 0.03f);
    }
}

// ---------------------------------------------------------------------------------------------------- the skin
struct Vert
{
    V3 p, n;
    float hl;      // how much the highlighted slider moves this point (0..1)
    float ao;
    float hair, cloth;   // 0..1, a half at the edge, so the edge can be found between the corners of a triangle
    unsigned char face;  // on the face: its features are painted per pixel
};
constexpr int kMaxVerts = 60000;
constexpr int kMaxTris = 120000;
struct Mesh
{
    Vert *v = nullptr;
    int (*t)[3] = nullptr;
    int nv = 0, nt = 0;
};
Mesh g_mesh;

// the grid
constexpr float kCell = 0.0078f;   // at 1.75 m
constexpr int kCoarse = 4;
struct Grid
{
    int nx = 0, ny = 0, nz = 0;
    V3 o;
    float c = kCell;
    float *d = nullptr;      // value at each point
    int *cell = nullptr;     // vertex of each cell, or -1
    unsigned char *act = nullptr;   // coarse cells near the skin
    int cap = 0, cap_act = 0;
};
Grid g_grid;

inline int gidx(const Grid &g, int x, int y, int z) { return (z * g.ny + y) * g.nx + x; }

// the face's features, painted over the skin colour (r, g, b are 0..1 display values)
void face_colour(const Body &b, V3 p, float &r, float &g, float &bl, float hr, float hg, float hb)
{
    const float S = g_S;
    p = head_in(p);
    const float x = fabsf_(p.x / S), y = p.y / S;
    // the features are on the front of the head only
    float gate = smooth(-0.005f, 0.025f, p.z / S);
    auto mix = [&](float t, float cr, float cg, float cb) {
        t = clampf(t * gate, 0.0f, 1.0f);
        r += (cr - r) * t;
        g += (cg - g) * t;
        bl += (cb - bl) * t;
    };
    const float fy = b.f ? 0.0f : -0.004f;
    // brows: an arch above each eye, thicker at the inner end
    {
        const float t = (x - 0.016f) / 0.036f;
        if (t > 0.0f && t < 1.0f)
        {
            const float yc = 1.6575f + fy + 0.0045f * (1.0f - (2.0f * t - 0.6f) * (2.0f * t - 0.6f)) - 0.002f * t;
            const float th = (b.f ? 0.0029f : 0.0036f) * (1.15f - 0.55f * t);
            const float d = fabsf_(y - yc) / th;
            mix((1.0f - smooth(0.7f, 1.3f, d)) * smooth(0.0f, 0.12f, t) * smooth(1.0f, 0.82f, t) * 0.9f, hr * 0.8f, hg * 0.8f, hb * 0.8f);
        }
    }
    // eyes: an almond with the white, the iris, the pupil and the upper lid line
    {
        const float ex = (x - 0.0335f) / 0.0145f, ey = (y - (1.6385f + fy)) / 0.0058f;
        const float shape = ex * ex + ey * ey * (1.0f + 0.35f * ex);
        if (shape < 1.6f)
        {
            const float in = 1.0f - smooth(0.75f, 1.0f, shape);
            mix(in * 0.85f, 0.80f, 0.76f, 0.72f);
            const float ix = (x - 0.0330f) / 0.0058f, iy = (y - (1.6385f + fy)) / 0.0058f, ir = ix * ix + iy * iy;
            mix(in * (1.0f - smooth(0.70f, 1.0f, ir)), 0.24f, 0.16f, 0.10f);
            mix(in * (1.0f - smooth(0.12f, 0.25f, ir)), 0.03f, 0.03f, 0.03f);
            // the upper lid and lashes along the top of the almond
            const float lid = fabsf_(ey - fsqrt(clampf((1.0f - ex * ex) / (1.0f + 0.35f * ex), 0.0f, 1.0f)));
            mix((1.0f - smooth(0.15f, 0.45f, lid)) * smooth(1.15f, 0.85f, fabsf_(ex)) * 0.9f, 0.08f, 0.05f, 0.05f);
        }
    }
    // the lips, with the line between them
    {
        const float lx = x / 0.0205f, ly = (y - (1.5775f + fy)) / 0.0085f;
        const float q = lx * lx + ly * ly;
        if (q < 1.6f)
        {
            mix((1.0f - smooth(0.6f, 1.0f, q)) * (b.f ? 0.70f : 0.40f), r * 0.82f + 0.06f, g * 0.58f, bl * 0.62f);
            mix((1.0f - smooth(0.0f, 0.22f, fabsf_(ly))) * (1.0f - smooth(0.6f, 1.0f, lx * lx)) * 0.7f, r * 0.45f, g * 0.30f, bl * 0.30f);
        }
    }
    // the nostrils
    {
        const float nx = (x - 0.0070f) / 0.0035f, ny = (y - 1.6015f) / 0.0020f;
        mix((1.0f - smooth(0.4f, 1.0f, nx * nx + ny * ny)) * 0.35f * smooth(0.080f, 0.092f, p.z / S), r * 0.35f, g * 0.25f, bl * 0.25f);
    }
}

// how much the highlighted slider's shapes move a vertex
void vertex_hl(Vert &vt, int hl)
{
    const float S = g_S;
    vt.hl = 0.0f;
    if (hl < 0) return;
    for (int k = 0; k < g_np; ++k)
    {
        const Prim &pr = g_prims[k];
        if (pr.ctl[0] != hl && pr.ctl[1] != hl && pr.ctl[2] != hl) continue;
        if (len(sub(vt.p, pr.bc)) - pr.br > 0.04f * S) continue;
        vt.hl = fmax_(vt.hl, 1.0f - smooth(0.004f * S, 0.045f * S, sd_prim(pr, vt.p)));
    }
}

// a vertex's normal from the field, how shut in it is, what it is made of, the highlight and whether it is on the face
void vertex_attr(const Body &b, Vert &vt)
{
    const float S = g_S;
    const int hl = b.look->highlight;
    const V3 p = vt.p;
    float occ = 0.0f;
    for (int k = 1; k <= 3; ++k)
    {
        const float dd = 0.013f * S * k;
        occ += (dd - field(add(p, mul(vt.n, dd)))) / (dd * static_cast<float>(1 << k));
    }
    vt.ao = clampf(1.0f - 1.6f * occ, 0.25f, 1.0f) * (0.62f + 0.38f * smooth(0.0f, 0.45f * S, p.y));
    float gd[5];
    group_dist(p, gd);
    const float y = p.y / S, soft = 1.0f / (1.4f * kCell);
    const float other_hair = fmin_(fmin_(gd[kGTorso], gd[kGThigh]), fmin_(gd[kGLimb], gd[kGHead]));
    vt.hair = clampf(0.5f + (other_hair - gd[kGHair]) / S * soft, 0.0f, 1.0f);
    vt.cloth = 0.0f;   // the figure is shown bare, as a shape to judge the sliders on
    vt.face = gd[kGHead] < 0.02f * S && y > 1.50f ? 1 : 0;
    vertex_hl(vt, hl);
}

bool build_skin(const Body &b)
{
    Grid &g = g_grid;
    const float S = g_S;
    g.c = kCell * S;
    g.o = v3(-0.40f * S, -0.01f * S, -0.24f * S);
    // the grid's size in whole coarse cells
    g.nx = (static_cast<int>(0.80f * S / g.c) / kCoarse + 1) * kCoarse + 1;
    g.ny = (static_cast<int>(1.80f * S / g.c) / kCoarse + 1) * kCoarse + 1;
    g.nz = (static_cast<int>(0.50f * S / g.c) / kCoarse + 1) * kCoarse + 1;
    const int n = g.nx * g.ny * g.nz;
    const int cx = (g.nx - 1) / kCoarse, cy = (g.ny - 1) / kCoarse, cz = (g.nz - 1) / kCoarse;
    if (g.cap < n)
    {
        free(g.d);
        free(g.cell);
        g.d = static_cast<float *>(malloc(sizeof(float) * static_cast<std::size_t>(n)));
        g.cell = static_cast<int *>(malloc(sizeof(int) * static_cast<std::size_t>(n)));
        g.cap = g.d && g.cell ? n : 0;
    }
    if (g.cap_act < cx * cy * cz)
    {
        free(g.act);
        g.act = static_cast<unsigned char *>(malloc(static_cast<std::size_t>(cx * cy * cz)));
        g.cap_act = g.act ? cx * cy * cz : 0;
    }
    if (!g.cap || !g.cap_act) return false;
    auto P = [&](int x, int y, int z) { return v3(g.o.x + x * g.c, g.o.y + y * g.c, g.o.z + z * g.c); };
    // coarse pass: the field at every fourth point; a coarse cell is near the skin when a corner is closer than its size
    const float near = g.c * kCoarse * 1.8f;
    for (int z = 0; z < g.nz; z += kCoarse)
        for (int y = 0; y < g.ny; y += kCoarse)
            for (int x = 0; x < g.nx; x += kCoarse) g.d[gidx(g, x, y, z)] = field(P(x, y, z));
    for (int z = 0; z < cz; ++z)
        for (int y = 0; y < cy; ++y)
            for (int x = 0; x < cx; ++x)
            {
                bool a = false;
                for (int q = 0; q < 8 && !a; ++q)
                {
                    const float dv = g.d[gidx(g, (x + (q & 1)) * kCoarse, (y + ((q >> 1) & 1)) * kCoarse, (z + (q >> 2)) * kCoarse)];
                    if (fabsf_(dv) < near) a = true;
                }
                g.act[(z * cy + y) * cx + x] = a ? 1 : 0;
            }
    // per near coarse cell: the shapes close enough to matter, the field at its points, then a vertex in each fine cell
    // the skin passes through (the mean of where it crosses the cell's edges)
    for (int i = 0; i < n; ++i) g.cell[i] = -2;   // -2: not worked out
    g_mesh.nv = g_mesh.nt = 0;
    static const int kEdge[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    unsigned char list[kMaxPrims];
    const float reach = near + 0.045f * S, half = g.c * kCoarse * 0.87f;
    for (int zc = 0; zc < cz; ++zc)
        for (int yc = 0; yc < cy; ++yc)
            for (int xc = 0; xc < cx; ++xc)
            {
                if (!g.act[(zc * cy + yc) * cx + xc]) continue;
                const V3 mid = P(xc * kCoarse + kCoarse / 2, yc * kCoarse + kCoarse / 2, zc * kCoarse + kCoarse / 2);
                int nl = 0;
                for (int i = 0; i < g_np; ++i)
                    if (len(sub(mid, g_prims[i].bc)) - g_prims[i].br - half < reach) list[nl++] = static_cast<unsigned char>(i);
                g_list = list;
                g_nlist = nl;
                // every other point first; then every point, but only in the 2x2x2 blocks the skin could pass through
                auto eval = [&](int x, int y, int z) {
                    const int i = gidx(g, x, y, z);
                    if (g.cell[i] != -2) return;
                    g.d[i] = field(P(x, y, z));
                    g.cell[i] = -1;
                };
                for (int z = zc * kCoarse; z <= (zc + 1) * kCoarse; z += 2)
                    for (int y = yc * kCoarse; y <= (yc + 1) * kCoarse; y += 2)
                        for (int x = xc * kCoarse; x <= (xc + 1) * kCoarse; x += 2) eval(x, y, z);
                const float mid_near = g.c * 2.0f * 1.74f * 1.1f;
                for (int z = zc * kCoarse; z < (zc + 1) * kCoarse; z += 2)
                    for (int y = yc * kCoarse; y < (yc + 1) * kCoarse; y += 2)
                        for (int x = xc * kCoarse; x < (xc + 1) * kCoarse; x += 2)
                        {
                            bool close = false;
                            for (int q = 0; q < 8 && !close; ++q)
                                close = fabsf_(g.d[gidx(g, x + 2 * (q & 1), y + 2 * ((q >> 1) & 1), z + 2 * (q >> 2))]) < mid_near;
                            if (!close) continue;
                            for (int dz = 0; dz <= 2; ++dz)
                                for (int dy = 0; dy <= 2; ++dy)
                                    for (int dx = 0; dx <= 2; ++dx) eval(x + dx, y + dy, z + dz);
                        }
                for (int z = zc * kCoarse; z < (zc + 1) * kCoarse; ++z)
                    for (int y = yc * kCoarse; y < (yc + 1) * kCoarse; ++y)
                        for (int x = xc * kCoarse; x < (xc + 1) * kCoarse; ++x)
                        {
                            float dv[8];
                            int inside = 0;
                            bool known = true;
                            for (int q = 0; q < 8 && known; ++q)
                            {
                                const int i = gidx(g, x + (q & 1), y + ((q >> 1) & 1), z + (q >> 2));
                                known = g.cell[i] != -2;
                                dv[q] = g.d[i];
                                inside += dv[q] < 0.0f;
                            }
                            if (!known) continue;
                            if (inside == 0 || inside == 8) continue;
                            V3 sum = v3(0, 0, 0);
                            int cnt = 0;
                            for (const auto &e : kEdge)
                            {
                                const float d0 = dv[e[0]], d1 = dv[e[1]];
                                if ((d0 < 0.0f) == (d1 < 0.0f)) continue;
                                const float t = d0 / (d0 - d1);
                                const V3 p0 = v3(static_cast<float>(e[0] & 1), static_cast<float>((e[0] >> 1) & 1), static_cast<float>(e[0] >> 2));
                                const V3 p1 = v3(static_cast<float>(e[1] & 1), static_cast<float>((e[1] >> 1) & 1), static_cast<float>(e[1] >> 2));
                                sum = add(sum, lerp3(p0, p1, t));
                                ++cnt;
                            }
                            if (!cnt || g_mesh.nv >= kMaxVerts) continue;
                            Vert &vt = g_mesh.v[g_mesh.nv];
                            const V3 u = mul(sum, 1.0f / cnt);
                            vt.p = add(P(x, y, z), mul(u, g.c));
                            // the normal: the slope of the field across the cell at the vertex
                            auto l2 = [](float a, float c, float t) { return a + (c - a) * t; };
                            const float gx = l2(l2(dv[1] - dv[0], dv[3] - dv[2], u.y), l2(dv[5] - dv[4], dv[7] - dv[6], u.y), u.z);
                            const float gy = l2(l2(dv[2] - dv[0], dv[3] - dv[1], u.x), l2(dv[6] - dv[4], dv[7] - dv[5], u.x), u.z);
                            const float gz = l2(l2(dv[4] - dv[0], dv[5] - dv[1], u.x), l2(dv[6] - dv[2], dv[7] - dv[3], u.x), u.y);
                            vt.n = norm(v3(gx, gy, gz));
                            vertex_attr(b, vt);
                            // the cell's own slot lives at its lowest corner
                            g.cell[gidx(g, x, y, z)] = g_mesh.nv++;
                        }
            }
    g_list = nullptr;
    // a quad across each grid edge the skin crosses, joining the four cells round it
    auto cellv = [&](int x, int y, int z) {
        if (x < 0 || y < 0 || z < 0 || x >= g.nx - 1 || y >= g.ny - 1 || z >= g.nz - 1) return -1;
        const int v = g.cell[gidx(g, x, y, z)];
        return v >= 0 ? v : -1;
    };
    for (int zc = 0; zc < cz; ++zc)
        for (int yc = 0; yc < cy; ++yc)
            for (int xc = 0; xc < cx; ++xc)
            {
                if (!g.act[(zc * cy + yc) * cx + xc]) continue;
                for (int z = zc * kCoarse; z < (zc + 1) * kCoarse; ++z)
                    for (int y = yc * kCoarse; y < (yc + 1) * kCoarse; ++y)
                        for (int x = xc * kCoarse; x < (xc + 1) * kCoarse; ++x)
                        {
                            const float d0 = g.d[gidx(g, x, y, z)];
                            if (g.cell[gidx(g, x, y, z)] == -2) continue;
                            for (int axis = 0; axis < 3; ++axis)
                            {
                                const int x1 = x + (axis == 0), y1 = y + (axis == 1), z1 = z + (axis == 2);
                                if (x1 >= g.nx || y1 >= g.ny || z1 >= g.nz) continue;
                                if (g.cell[gidx(g, x1, y1, z1)] == -2) continue;
                                const float d1 = g.d[gidx(g, x1, y1, z1)];
                                if ((d0 < 0.0f) == (d1 < 0.0f)) continue;
                                int c[4];
                                if (axis == 0)
                                {
                                    c[0] = cellv(x, y - 1, z - 1);
                                    c[1] = cellv(x, y, z - 1);
                                    c[2] = cellv(x, y, z);
                                    c[3] = cellv(x, y - 1, z);
                                }
                                else if (axis == 1)
                                {
                                    c[0] = cellv(x - 1, y, z - 1);
                                    c[1] = cellv(x - 1, y, z);
                                    c[2] = cellv(x, y, z);
                                    c[3] = cellv(x, y, z - 1);
                                }
                                else
                                {
                                    c[0] = cellv(x - 1, y - 1, z);
                                    c[1] = cellv(x, y - 1, z);
                                    c[2] = cellv(x, y, z);
                                    c[3] = cellv(x - 1, y, z);
                                }
                                if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[3] < 0 || g_mesh.nt + 2 > kMaxTris) continue;
                                if (d0 < 0.0f)
                                {
                                    const int t = c[1];
                                    c[1] = c[3];
                                    c[3] = t;
                                }
                                int *t0 = g_mesh.t[g_mesh.nt++];
                                t0[0] = c[0];
                                t0[1] = c[1];
                                t0[2] = c[2];
                                int *t1 = g_mesh.t[g_mesh.nt++];
                                t1[0] = c[0];
                                t1[1] = c[2];
                                t1[2] = c[3];
                            }
                        }
            }
    return true;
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
Px *g_buf = nullptr;
int g_buf_n = 0;

inline float disp(float x)
{
    x = x < 0.0f ? 0.0f : x;
    x = x / (1.0f + 0.20f * x) * 1.20f;
    return fsqrt(clampf(x, 0.0f, 1.0f));
}
inline u32 pack(float r, float g, float b)
{
    const int R = static_cast<int>(clampf(r, 0, 1) * 255.0f + 0.5f), G = static_cast<int>(clampf(g, 0, 1) * 255.0f + 0.5f),
              B = static_cast<int>(clampf(b, 0, 1) * 255.0f + 0.5f);
    return 0xFF000000u | static_cast<u32>(B) << 16 | static_cast<u32>(G) << 8 | static_cast<u32>(R);
}

void render(const BodyLook &look, int w, int h)
{
    Body b{&look, look.female};
    // the skin is kept while the build and the amounts stay the same; only the highlight is worked out again
    static BodyLook built;
    static bool have = false;
    bool same = have && built.female == look.female;
    for (int i = 0; same && i < kBodyControls; ++i) same = built.amount[i] == look.amount[i];
    if (!same)
    {
        have = false;
        g_S = (look.female ? 1.70f : 1.84f) / 1.75f;
        build_shapes(b);
        if (!build_skin(b)) return;
        built = look;
        have = true;
    }
    else if (built.highlight != look.highlight)
    {
        for (int i = 0; i < g_mesh.nv; ++i) vertex_hl(g_mesh.v[i], look.highlight);
        built.highlight = look.highlight;
    }
    const int W = w * 2, Hh = h * 2;
    if (g_buf_n < W * Hh)
    {
        free(g_buf);
        g_buf = static_cast<Px *>(malloc(sizeof(Px) * static_cast<std::size_t>(W) * Hh));
        g_buf_n = g_buf ? W * Hh : 0;
    }
    if (!g_buf) return;
    for (int i = 0; i < W * Hh; ++i) g_buf[i] = Px{0.0f, 0};
    static V3 *vp = nullptr, *vn = nullptr;
    static float *sx = nullptr, *sy = nullptr;
    if (!vp) vp = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vn) vn = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!sx) sx = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
    if (!sy) sy = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
    if (!vp || !vn || !sx || !sy) return;
    const float H = 1.75f * g_S;
    // a little from above, with a long lens
    const float cy = fcos(look.yaw), sy_ = fsin(look.yaw), pitch = 0.06f, cp = fcos(pitch), sp = fsin(pitch);
    const float D = 7.0f;
    const float scale = (Hh * 0.93f) / H;
    const float cx = W * 0.5f, base = Hh * 0.975f;
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        const V3 p = g_mesh.v[i].p, n = g_mesh.v[i].n;
        const V3 a = v3(p.x * cy + p.z * sy_, p.y - H * 0.5f, -p.x * sy_ + p.z * cy);
        const V3 an = v3(n.x * cy + n.z * sy_, n.y, -n.x * sy_ + n.z * cy);
        vp[i] = v3(a.x, a.y * cp - a.z * sp + H * 0.5f, a.y * sp + a.z * cp);
        vn[i] = v3(an.x, an.y * cp - an.z * sp, an.y * sp + an.z * cp);
        const float k = D / (D - vp[i].z);
        sx[i] = cx + vp[i].x * scale * k;
        sy[i] = base - vp[i].y * scale * k;
    }
    const V3 L = norm(v3(-0.45f, 0.70f, 0.60f)), L2 = norm(v3(0.75f, 0.15f, -0.45f));
    const float sr = look.skin.r / 255.0f, sg = look.skin.g / 255.0f, sb = look.skin.b / 255.0f;
    const float hr = look.hair.r / 255.0f, hg = look.hair.g / 255.0f, hb = look.hair.b / 255.0f;
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < g_mesh.nt; ++k)
        {
            const int i0 = g_mesh.t[k][0], i1 = g_mesh.t[k][1], i2 = g_mesh.t[k][2];
            const float x0 = sx[i0], y0 = sy[i0], x1 = sx[i1], y1 = sy[i1], x2 = sx[i2], y2 = sy[i2];
            const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            if (fabsf_(area) < 1e-6f) continue;
            int bx0 = static_cast<int>(fmin_(x0, fmin_(x1, x2))), bx1 = static_cast<int>(fmax_(x0, fmax_(x1, x2))) + 1;
            int by0 = static_cast<int>(fmin_(y0, fmin_(y1, y2))), by1 = static_cast<int>(fmax_(y0, fmax_(y1, y2))) + 1;
            if (bx0 < 0) bx0 = 0;
            if (by0 < 0) by0 = 0;
            if (bx1 > W) bx1 = W;
            if (by1 > Hh) by1 = Hh;
            if (bx0 >= bx1 || by0 >= by1) continue;
            const float inv = 1.0f / area;
            const float a0 = -(y2 - y1) * inv, b0 = (x2 - x1) * inv, c0 = (x1 * y2 - x2 * y1) * inv;
            const float a1 = -(y0 - y2) * inv, b1 = (x0 - x2) * inv, c1 = (x2 * y0 - x0 * y2) * inv;
            const float z0 = vp[i0].z, z1 = vp[i1].z, z2 = vp[i2].z;
            const Vert &V0 = g_mesh.v[i0], &V1 = g_mesh.v[i1], &V2 = g_mesh.v[i2];
            const bool face = V0.face || V1.face || V2.face;
            for (int py = by0; py < by1; ++py)
            {
                const float fy = py + 0.5f, fx0 = bx0 + 0.5f;
                float w0 = a0 * fx0 + b0 * fy + c0, w1 = a1 * fx0 + b1 * fy + c1;
                Px *row = g_buf + py * W;
                for (int px = bx0; px < bx1; ++px, w0 += a0, w1 += a1)
                {
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    const float z = 100.0f + z2 + w0 * (z0 - z2) + w1 * (z1 - z2);
                    Px &o = row[px];
                    if (pass == 0)
                    {
                        if (z > o.z) o.z = z;
                        continue;
                    }
                    if (z != o.z) continue;
                    V3 n = norm(add(add(mul(vn[i0], w0), mul(vn[i1], w1)), mul(vn[i2], w2)));
                    if (n.z < 0) n = mul(n, -1.0f);
                    const float hl = w0 * V0.hl + w1 * V1.hl + w2 * V2.hl;
                    const float ao = w0 * V0.ao + w1 * V1.ao + w2 * V2.ao;
                    const float nl = dot(n, L), nl2 = fmax_(0.0f, dot(n, L2));
                    const V3 Hv = norm(add(L, v3(0, 0, 1)));
                    float sp1 = fmax_(0.0f, dot(n, Hv));
                    float rim = 1.0f - fmax_(0.0f, n.z);
                    rim = rim * rim * rim;
                    const float hw = smooth(0.35f, 0.65f, w0 * V0.hair + w1 * V1.hair + w2 * V2.hair);
                    const float cw = smooth(0.35f, 0.65f, w0 * V0.cloth + w1 * V1.cloth + w2 * V2.cloth) * (1.0f - hw);
                    const float kw = 1.0f - hw - cw;
                    float r0 = sr, g0 = sg, b0s = sb;
                    if (face && kw > 0.0f)
                        face_colour(b, add(add(mul(V0.p, w0), mul(V1.p, w1)), mul(V2.p, w2)), r0, g0, b0s, hr, hg, hb);
                    // hair: fine strands combed back from the hairline
                    float st = 1.0f;
                    if (hw > 0.01f)
                    {
                        const V3 wp = add(add(mul(V0.p, w0), mul(V1.p, w1)), mul(V2.p, w2));
                        const float ang = fatan2(wp.x, wp.y - 1.60f * g_S);
                        st = 0.78f + 0.14f * fsin(ang * 95.0f + 7.0f * fsin(ang * 13.0f + wp.z * 40.0f)) + 0.08f * fsin(ang * 41.0f);
                    }
                    const float r = kw * r0 * r0 + hw * hr * hr * st + cw * 0.030f;
                    const float g = kw * g0 * g0 + hw * hg * hg * st + cw * 0.032f;
                    const float bl = kw * b0s * b0s + hw * hb * hb * st + cw * 0.040f;
                    const float amb = (0.16f + 0.14f * (n.y * 0.5f + 0.5f)) * ao;
                    // skin: light wraps round a little and the shadow side warms, as light does in skin
                    const float plain = fmax_(0.0f, nl);
                    const float dif = lerpf(plain, fmax_(0.0f, (nl + 0.25f) / 1.25f), kw);
                    const float difr = lerpf(plain, fmax_(0.0f, (nl + 0.45f) / 1.45f), kw);
                    const float shadow = 0.45f + 0.55f * ao;
                    float spv = sp1;
                    for (int q = 0; q < 4; ++q) spv *= spv;   // ^16
                    const float spec = (0.05f * kw * spv + 0.03f * cw * fsqrt(spv) + 0.14f * hw * spv * spv * st) * shadow;
                    const float lr = amb + 1.05f * difr * shadow + 0.22f * nl2;
                    const float lg = amb + 1.05f * (dif * 0.85f + difr * 0.15f) * shadow + 0.22f * nl2;
                    const float lb = amb + 1.05f * dif * shadow + 0.24f * nl2;
                    float R = r * lr + spec + 0.05f * rim * ao;
                    float G = g * lg + spec + 0.055f * rim * ao;
                    float B = bl * lb + spec + 0.065f * rim * ao;
                    R = disp(R);
                    G = disp(G);
                    B = disp(B);
                    if (hl > 0.02f)
                    {
                        // the part the slider moves, in the PS5 blue
                        // tinted, keeping the light and shade so the shape still reads
                        const float t = clampf(hl, 0, 1) * 0.70f;
                        const float lum = 0.30f * R + 0.59f * G + 0.11f * B;
                        R += (clampf(lum * 0.30f + 0.02f, 0, 1) - R) * t;
                        G += (clampf(lum * 0.75f + 0.10f, 0, 1) - G) * t;
                        B += (clampf(lum * 1.00f + 0.32f, 0, 1) - B) * t;
                    }
                    o.c = pack(R, G, B);
                }
            }
        }
    // 2x2 down to the picture, with coverage as alpha, and the floor shadow where the figure isn't
    if (!g_cache.rgba || g_cache.w != w || g_cache.h != h)
    {
        free(g_cache.rgba);
        g_cache.rgba = static_cast<u32 *>(malloc(sizeof(u32) * static_cast<std::size_t>(w) * h));
    }
    if (!g_cache.rgba)
    {
        g_cache.valid = false;
        return;
    }
    const float fy = base * 0.5f;   // the floor line in the picture
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float R = 0, G = 0, B = 0, A = 0;
            const float ex = (x - w * 0.5f) / (w * 0.20f), ey = (y - fy) / (h * 0.016f);
            const float dsh = ex * ex + ey * ey;
            const float shadow = dsh < 1.0f ? (1.0f - dsh) * (1.0f - dsh) * 0.5f : 0.0f;
            for (int q = 0; q < 4; ++q)
            {
                const Px &p = g_buf[(2 * y + (q >> 1)) * W + 2 * x + (q & 1)];
                if (p.z > 0.0f)
                {
                    R += (p.c & 0xFF) / 255.0f;
                    G += ((p.c >> 8) & 0xFF) / 255.0f;
                    B += ((p.c >> 16) & 0xFF) / 255.0f;
                    A += 1.0f;
                }
                else A += shadow;
            }
            if (A <= 0.0f)
            {
                g_cache.rgba[y * w + x] = 0u;
                continue;
            }
            const int Ri = static_cast<int>(R / A * 255.0f), Gi = static_cast<int>(G / A * 255.0f), Bi = static_cast<int>(B / A * 255.0f);
            const int Ai = static_cast<int>(clampf(A * 0.25f, 0.0f, 1.0f) * 255.0f);
            g_cache.rgba[y * w + x] = static_cast<u32>(Ai) << 24 | static_cast<u32>(Bi) << 16 | static_cast<u32>(Gi) << 8 | static_cast<u32>(Ri);
        }
    g_cache.look = look;
    g_cache.w = w;
    g_cache.h = h;
    g_cache.valid = true;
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

bool body_control_at_back(int control)
{
    switch (control)
    {
    case kBodyButtShape:
    case kBodyMuscleButt:
    case kBodyWeightButt:
    case kBodyMuscleBack:
    case kBodyWeightBack:
    case kBodyMuscleTriceps:
    case kBodyMuscleCalf:
    case kBodyWeightCalf:
        return true;
    default:
        return false;
    }
}

void body_draw(Surface &s, int x, int y, int w, int h, const BodyLook &look, float alpha)
{
    if (w <= 0 || h <= 0) return;
    if (!g_mesh.v)
    {
        g_mesh.v = static_cast<Vert *>(malloc(sizeof(Vert) * kMaxVerts));
        g_mesh.t = static_cast<int(*)[3]>(malloc(sizeof(int[3]) * kMaxTris));
        if (!g_mesh.v || !g_mesh.t)
        {
            free(g_mesh.v);
            free(g_mesh.t);
            g_mesh = Mesh{};
            return;
        }
    }
    if (!g_cache.valid || g_cache.w != w || g_cache.h != h || !same_look(g_cache.look, look)) render(look, w, h);
    if (!g_cache.valid) return;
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
