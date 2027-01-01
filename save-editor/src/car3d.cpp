// Flan Saves' own car for the Garage's mod screen: a body lofted from dense cross-sections (one set of proportions per
// kind of car) with wheel arches, a greenhouse of see-through glass and a simple cabin behind it, wheels with real
// depth (tyre, lip, spokes, disc, caliper), lamps, grilles and panel lines laid onto the body's own surface, and every
// part a mod slot fits modelled as its own shape. Drawn by a small software rasterizer: perspective, a depth pre-pass,
// per-pixel studio lighting (clear coat, metal, glass), a soft floor shadow and 2x2 supersampling. It is not the
// game's model: it shows where a part goes and what the paint finish does. Freestanding: only malloc and free, its own
// math.
#include "car3d.hpp"

#include "backend.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>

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
float fract(float x) { return x - floorf_(x); }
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
    while (n-- > 0) r *= x;
    return r;
}
// e^x for x <= 0: (1 + x/256)^256
float fexp(float x)
{
    if (x < -30.0f) return 0.0f;
    float y = 1.0f + x / 256.0f;
    if (y <= 0.0f) return 0.0f;
    for (int i = 0; i < 8; ++i) y *= y;
    return y;
}
float gauss(float x, float s) { return fexp(-0.5f * (x / s) * (x / s)); }
// x^(1/4) and x^(1/3) for 0..1
float root4(float x) { return fsqrt(fsqrt(fmax_(x, 0.0f))); }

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
    kPaintM,     // the body colour (or a respray slot's)
    kGlass,      // see-through, drawn after everything else
    kTyre,
    kRim,
    kTrimM,      // satin black plastic
    kGloss,      // gloss black (pillars, lamp housings)
    kChrome,
    kLight,      // lit from inside: its own colour
    kLens,       // a clear lamp lens over a silver reflector
    kColour,     // a plain colour (a respray slot's, stripes, calipers)
    kHole,       // the dark inside an opening
    kMesh,       // grille mesh
    kBars,       // chrome grille bars
    kPlate,      // a number plate
    kDisc,       // brake disc
    kInterior,   // the cabin seen through the glass
    kSeam,       // a panel line: the paint, darkened
    kCarbon,
    kAlu,        // brushed aluminium
    kUnder,      // the underside
    kSlatC,      // grille slats: chrome bars over the dark (vertical when the patch turns its uv)
    kSlatB,      // grille slats: gloss black bars
    kGridC,      // an egg-crate grille: chrome
    kGridB,      // an egg-crate grille: black
    kOpen        // not drawn: an open top
};

struct Tri
{
    int a, b, c;
    unsigned char mat;
    unsigned char hl;
    unsigned char solid;   // the body shell: its inside shows as cabin
    Color col;
};

constexpr int kMaxVerts = 60000;
constexpr int kMaxTris = 90000;

struct Mesh
{
    V3 *p = nullptr, *n = nullptr;
    float *tu = nullptr, *tv = nullptr, *ao = nullptr;
    Tri *t = nullptr;
    int nv = 0, nt = 0;
};
Mesh g_mesh;

// what the next triangles and vertices are
unsigned char g_mat = kPaintM;
unsigned char g_hl = 0;
unsigned char g_solid = 0;
Color g_col = rgb(160, 164, 172);
float g_ao = 1.0f;

void set(unsigned char mat, Color col, bool hl)
{
    g_mat = mat;
    g_col = col;
    g_hl = hl ? 1 : 0;
}

int vert(V3 p, float u = 0.0f, float v = 0.0f)
{
    if (g_mesh.nv >= kMaxVerts) return g_mesh.nv - 1;
    const int i = g_mesh.nv++;
    g_mesh.p[i] = p;
    g_mesh.tu[i] = u;
    g_mesh.tv[i] = v;
    g_mesh.ao[i] = g_ao;
    return i;
}

void tri(int a, int b, int c)
{
    if (g_mesh.nt >= kMaxTris) return;
    g_mesh.t[g_mesh.nt++] = Tri{a, b, c, g_mat, g_hl, g_solid, g_col};
}
void quad(int a, int b, int c, int d)
{
    tri(a, b, c);
    tri(a, c, d);
}
// rows x cols vertices from base, row-major; wrap joins the last column to the first
void grid(int base, int rows, int cols, bool wrap)
{
    const int cq = wrap ? cols : cols - 1;
    for (int i = 0; i + 1 < rows; ++i)
        for (int j = 0; j < cq; ++j)
        {
            const int j2 = (j + 1) % cols;
            quad(base + i * cols + j, base + i * cols + j2, base + (i + 1) * cols + j2, base + (i + 1) * cols + j);
        }
}
void fan(int ring, int n, V3 c)
{
    const int ce = vert(c);
    for (int j = 0; j < n; ++j) tri(ce, ring + j, ring + (j + 1) % n);
}

// an oriented rounded box: centre, half sizes along the axes ex, ey, ez, edge radius
void rbox(V3 c, V3 ex, V3 ey, V3 ez, V3 h, float r, int n = 5)
{
    r = fmin_(r, fmin_(h.x, fmin_(h.y, h.z)) * 0.98f);
    static const int kAx[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (int f = 0; f < 6; ++f)
        for (int sgn = -1; sgn <= 1; sgn += 2)
        {
            if (f % 2) continue;
            const int a0 = kAx[f][0], a1 = kAx[f][1], a2 = kAx[f][2];
            const int base = g_mesh.nv;
            for (int i = 0; i <= n; ++i)
                for (int j = 0; j <= n; ++j)
                {
                    float q[3];
                    q[a0] = static_cast<float>(sgn);
                    q[a1] = -1.0f + 2.0f * i / n;
                    q[a2] = -1.0f + 2.0f * j / n;
                    const float hh[3] = {h.x, h.y, h.z};
                    float pl[3], in[3];
                    for (int k = 0; k < 3; ++k)
                    {
                        pl[k] = q[k] * hh[k];
                        in[k] = clampf(pl[k], -(hh[k] - r), hh[k] - r);
                    }
                    V3 d = norm(v3(pl[0] - in[0], pl[1] - in[1], pl[2] - in[2]));
                    const V3 lp = v3(in[0] + d.x * r, in[1] + d.y * r, in[2] + d.z * r);
                    vert(add(c, add(add(mul(ex, lp.x), mul(ey, lp.y)), mul(ez, lp.z))), q[a1], q[a2]);
                }
            grid(base, n + 1, n + 1, false);
        }
}
void rbox(V3 c, V3 h, float r, int n = 5) { rbox(c, v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1), h, r, n); }

// a tube from a to b (closed ends when caps)
void tube(V3 a, V3 b, float r, int segs, bool caps = true)
{
    const V3 ax = norm(sub(b, a));
    const V3 t0 = fabsf_(ax.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
    const V3 e1 = norm(cross(ax, t0)), e2 = cross(ax, e1);
    const int base = g_mesh.nv;
    for (int e = 0; e < 2; ++e)
        for (int j = 0; j < segs; ++j)
        {
            const float an = 2.0f * kPi * j / segs;
            vert(add(e ? b : a, add(mul(e1, fcos(an) * r), mul(e2, fsin(an) * r))), static_cast<float>(j) / segs, static_cast<float>(e));
        }
    grid(base, 2, segs, true);
    if (caps)
    {
        fan(base, segs, a);
        fan(base + segs, segs, b);
    }
}
// a ball
void ball(V3 c, V3 r, int rings = 8, int segs = 12)
{
    const int base = g_mesh.nv;
    for (int i = 0; i <= rings; ++i)
    {
        const float ph = -kPi * 0.5f + kPi * i / rings;
        for (int j = 0; j < segs; ++j)
        {
            const float th = 2.0f * kPi * j / segs;
            vert(add(c, v3(r.x * fcos(ph) * fcos(th), r.y * fsin(ph), r.z * fcos(ph) * fsin(th))));
        }
    }
    grid(base, rings + 1, segs, true);
}
// tubes through points, with balls at the bends
void tubes(const V3 *p, int n, float r, int segs)
{
    for (int i = 0; i + 1 < n; ++i) tube(p[i], p[i + 1], r, segs, false);
    for (int i = 0; i < n; ++i) ball(p[i], v3(r, r, r), 5, segs);
}
// a closed outline in (x, y) pushed along z from z0 to z1, ends closed
void sweep_z(const float (*pr)[2], int n, float x0, float y0, float sx, float sy, float ang, float z0, float z1)
{
    const float ca = fcos(ang), sa = fsin(ang);
    const int base = g_mesh.nv;
    for (int e = 0; e < 2; ++e)
        for (int k = 0; k < n; ++k)
        {
            const float px = pr[k][0] * sx, py = pr[k][1] * sy;
            vert(v3(x0 + px * ca - py * sa, y0 + px * sa + py * ca, e ? z1 : z0), static_cast<float>(k) / n, static_cast<float>(e));
        }
    grid(base, 2, n, true);
    float cx = 0, cy = 0;
    for (int k = 0; k < n; ++k)
    {
        cx += g_mesh.p[base + k].x;
        cy += g_mesh.p[base + k].y;
    }
    cx /= n;
    cy /= n;
    fan(base, n, v3(cx, cy, z0));
    fan(base + n, n, v3(cx, cy, z1));
}

// a flat plate cut to an outline: pr[k] = (a, b), a along ea scaled by sa, b along eb by sb, th thick (the outline must
// be star-shaped about its centre)
void plate(V3 o, V3 ea, V3 eb, const float (*pr)[2], int n, float sa, float sb, float th)
{
    const V3 nn = norm(cross(ea, eb));
    const int base = g_mesh.nv;
    V3 c = v3(0, 0, 0);
    for (int e = 0; e < 2; ++e)
        for (int k = 0; k < n; ++k)
        {
            const V3 p = add(add(add(o, mul(ea, pr[k][0] * sa)), mul(eb, pr[k][1] * sb)), mul(nn, e ? th * 0.5f : -th * 0.5f));
            vert(p, static_cast<float>(k) / n, static_cast<float>(e));
            if (!e) c = add(c, p);
        }
    grid(base, 2, n, true);
    c = mul(c, 1.0f / static_cast<float>(n));
    fan(base, n, add(c, mul(nn, -th * 0.5f)));
    fan(base + n, n, add(c, mul(nn, th * 0.5f)));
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
// Proportions in metres. u runs 0 at the front bumper to 1 at the rear: the axles at af and ar, the windscreen from
// the cowl ua to the roof at ub, the roof to uc, the rear glass down to ud.
struct Shape
{
    float L, W, H;                       // length, width, roof height
    float R, rimk, tw;                   // tyre radius, rim radius as a part of it, tyre width
    float ride, belt, hoodF, deckR;      // rocker bottom, beltline, hood front edge, deck rear edge
    float af, ar;
    float ua, ub, uc, ud;
    float roofw, crown, rcrown, shoulder; // roof half width (of the half width), hood crown, roof crown, shoulder drop
    float nose, tail;                    // how deep the front and rear faces round off
    float taperF, taperR, hip, flare, wedge;
    int face;                            // 0 modern, 1 muscle, 2 super, 3 truck, 4 van
    int doors;
    bool bed, van;
    float noseTop, tailTop;              // how far back the hood and the deck round down into the faces
    bool clad;                           // black plastic round the arches and along the sills
    // what some models have besides (0: none)
    bool conv = false;                   // an open top: the windscreen only, the cabin open
    float fins = 0.0f;                   // tail fins' height
    float boxu = 0.0f, boxh = 0.0f;      // a cargo box from boxu to the back, up to boxh
    int boxc = 0;                        // the box: 0 white, 1 the paint
    float glass0 = 0.0f, glass1 = 0.0f;  // the side glass's start and end, when set
    int pillars = 0;                     // pillars spread across the side glass (buses, window vans)
    float bpil = 0.0f;                   // the B pillar's place from ub (0) to uc (1), when set
    float rakeF = 0.0f, rakeR = 0.0f;    // how far the face leans back from the bumper up to the hood (deck)
    float bowF = 0.0f, bowR = 0.0f;      // 0 square corners in plan .. 1 a round bow
};
const Shape kShapes[] = {
    // L      W      H      R       rimk   tw      ride   belt   hoodF  deckR  af      ar      ua     ub     uc     ud
    //   roofw  crown   rcrown  shldr  nose   tail   taperF taperR hip     flare   wedge face doors bed van noseTop tailTop clad
    // coupe
    {4.62f, 1.88f, 1.32f, 0.345f, 0.72f, 0.265f, 0.14f, 0.93f, 0.82f, 0.92f, 0.190f, 0.800f, 0.36f, 0.50f, 0.63f, 0.87f,
     0.68f, 0.030f, 0.030f, 0.13f, 0.18f, 0.22f, 0.07f, 0.08f, 0.040f, 0.018f, 0.06f, 0, 2, false, false, 0.13f, 0.18f, false},
    // sedan
    {4.92f, 1.87f, 1.45f, 0.345f, 0.70f, 0.250f, 0.16f, 0.98f, 0.84f, 1.00f, 0.185f, 0.785f, 0.310f, 0.475f, 0.645f, 0.800f,
     0.72f, 0.025f, 0.045f, 0.14f, 0.18f, 0.22f, 0.06f, 0.07f, 0.020f, 0.012f, 0.05f, 0, 4, false, false, 0.13f, 0.18f, false},
    // muscle
    {4.98f, 1.93f, 1.36f, 0.350f, 0.68f, 0.280f, 0.15f, 0.93f, 0.86f, 0.93f, 0.205f, 0.795f, 0.42f, 0.55f, 0.69f, 0.86f,
     0.70f, 0.020f, 0.030f, 0.14f, 0.10f, 0.14f, 0.04f, 0.04f, 0.045f, 0.022f, 0.03f, 1, 2, false, false, 0.09f, 0.12f, false},
    // sports
    {4.42f, 1.89f, 1.24f, 0.345f, 0.74f, 0.270f, 0.13f, 0.88f, 0.76f, 0.88f, 0.200f, 0.805f, 0.38f, 0.52f, 0.62f, 0.87f,
     0.66f, 0.015f, 0.030f, 0.12f, 0.20f, 0.22f, 0.08f, 0.08f, 0.055f, 0.022f, 0.08f, 0, 2, false, false, 0.15f, 0.18f, false},
    // super
    {4.58f, 2.03f, 1.12f, 0.350f, 0.75f, 0.300f, 0.11f, 0.88f, 0.66f, 0.94f, 0.200f, 0.800f, 0.25f, 0.44f, 0.55f, 0.92f,
     0.56f, -0.020f, 0.025f, 0.11f, 0.20f, 0.16f, 0.09f, 0.05f, 0.050f, 0.018f, 0.10f, 2, 2, false, false, 0.18f, 0.16f, false},
    // suv
    {4.86f, 1.98f, 1.72f, 0.395f, 0.70f, 0.275f, 0.30f, 1.14f, 1.02f, 1.16f, 0.185f, 0.795f, 0.28f, 0.41f, 0.89f, 0.975f,
     0.74f, 0.020f, 0.030f, 0.15f, 0.26f, 0.10f, 0.08f, 0.05f, 0.015f, 0.025f, 0.10f, 3, 4, false, false, 0.30f, 0.10f, true},
    // pickup
    {5.45f, 2.02f, 1.90f, 0.415f, 0.62f, 0.285f, 0.36f, 1.22f, 1.18f, 1.22f, 0.180f, 0.785f, 0.255f, 0.335f, 0.50f, 0.52f,
     0.80f, 0.015f, 0.030f, 0.15f, 0.18f, 0.06f, 0.05f, 0.00f, 0.000f, 0.025f, 0.00f, 3, 4, true, false, 0.20f, 0.06f, true},
    // van
    {5.20f, 2.02f, 2.15f, 0.360f, 0.62f, 0.240f, 0.30f, 1.10f, 0.98f, 1.10f, 0.155f, 0.745f, 0.12f, 0.245f, 0.975f, 0.995f,
     0.84f, 0.020f, 0.040f, 0.15f, 0.22f, 0.06f, 0.08f, 0.02f, 0.000f, 0.010f, 0.00f, 4, 4, false, true, 0.35f, 0.06f, false},
    // hatch
    {4.20f, 1.80f, 1.48f, 0.320f, 0.66f, 0.225f, 0.15f, 0.97f, 0.86f, 1.02f, 0.175f, 0.825f, 0.32f, 0.45f, 0.80f, 0.965f,
     0.74f, 0.025f, 0.030f, 0.13f, 0.16f, 0.10f, 0.06f, 0.06f, 0.020f, 0.012f, 0.06f, 0, 4, false, false, 0.13f, 0.10f, false},
    // wagon
    {4.95f, 1.86f, 1.48f, 0.340f, 0.70f, 0.245f, 0.16f, 0.98f, 0.84f, 1.04f, 0.180f, 0.790f, 0.32f, 0.43f, 0.90f, 0.975f,
     0.76f, 0.025f, 0.030f, 0.14f, 0.18f, 0.10f, 0.06f, 0.05f, 0.015f, 0.012f, 0.04f, 0, 4, false, false, 0.13f, 0.08f, false},
    // liftback
    {4.98f, 1.90f, 1.40f, 0.350f, 0.72f, 0.255f, 0.15f, 0.96f, 0.84f, 0.98f, 0.185f, 0.800f, 0.310f, 0.470f, 0.600f, 0.930f,
     0.70f, 0.025f, 0.045f, 0.13f, 0.18f, 0.18f, 0.07f, 0.07f, 0.025f, 0.014f, 0.05f, 0, 4, false, false, 0.13f, 0.14f, false},
    // crossover
    {4.70f, 1.92f, 1.64f, 0.370f, 0.68f, 0.255f, 0.24f, 1.06f, 0.98f, 1.10f, 0.180f, 0.805f, 0.30f, 0.43f, 0.84f, 0.965f,
     0.74f, 0.025f, 0.030f, 0.14f, 0.18f, 0.10f, 0.06f, 0.06f, 0.020f, 0.020f, 0.08f, 0, 4, false, false, 0.13f, 0.10f, true},
    // classic (a long sedan from the 50s to the 70s)
    {5.45f, 2.00f, 1.40f, 0.350f, 0.62f, 0.240f, 0.16f, 0.92f, 0.86f, 0.92f, 0.175f, 0.795f, 0.36f, 0.46f, 0.66f, 0.77f,
     0.72f, 0.015f, 0.025f, 0.12f, 0.10f, 0.12f, 0.03f, 0.02f, 0.000f, 0.000f, 0.00f, 1, 4, false, false, 0.08f, 0.08f, false},
    // roadster
    {4.30f, 1.86f, 1.22f, 0.340f, 0.74f, 0.260f, 0.13f, 0.90f, 0.76f, 0.90f, 0.190f, 0.810f, 0.40f, 0.49f, 0.62f, 0.80f,
     0.64f, 0.020f, 0.030f, 0.12f, 0.20f, 0.20f, 0.08f, 0.07f, 0.050f, 0.020f, 0.06f, 0, 2, false, false, 0.15f, 0.16f, false,
     true},
    // box truck (the cab lofted, the box beside)
    {7.20f, 2.30f, 2.45f, 0.460f, 0.58f, 0.260f, 0.70f, 1.55f, 1.45f, 1.40f, 0.130f, 0.740f, 0.14f, 0.19f, 0.30f, 0.31f,
     0.84f, 0.020f, 0.030f, 0.12f, 0.06f, 0.04f, 0.00f, 0.00f, 0.000f, 0.010f, 0.00f, 3, 2, false, true, 0.08f, 0.04f, false,
     false, 0.0f, 0.31f, 3.40f, 0},
    // semi (a conventional tractor: long hood, cab, the frame behind)
    {6.60f, 2.50f, 3.15f, 0.520f, 0.56f, 0.290f, 0.95f, 1.85f, 1.80f, 1.30f, 0.140f, 0.770f, 0.30f, 0.34f, 0.58f, 0.60f,
     0.94f, 0.020f, 0.030f, 0.14f, 0.05f, 0.04f, 0.00f, 0.00f, 0.000f, 0.010f, 0.00f, 3, 2, true, false, 0.08f, 0.04f, false},
    // bus
    {12.0f, 2.55f, 3.10f, 0.500f, 0.60f, 0.300f, 0.36f, 1.35f, 1.25f, 1.35f, 0.080f, 0.770f, 0.02f, 0.05f, 0.985f, 0.995f,
     0.92f, 0.020f, 0.030f, 0.10f, 0.20f, 0.18f, 0.02f, 0.02f, 0.000f, 0.000f, 0.00f, 4, 2, false, true, 0.25f, 0.18f, false,
     false, 0.0f, 0.0f, 0.0f, 0, 0.03f, 0.96f, 9},
};
const char *const kShapeNames[] = {"coupe", "sedan", "muscle", "sports", "super", "suv", "pickup", "van", "hatch", "wagon",
                                   "liftback", "cuv", "classic", "roadster", "boxtruck", "semi", "bus"};
constexpr int kShapeCount = static_cast<int>(sizeof kShapes / sizeof kShapes[0]);

constexpr int kShapeNameCount = static_cast<int>(sizeof kShapeNames / sizeof kShapeNames[0]);
static_assert(kShapeNameCount == kShapeCount, "a name for every shape");

// How a model's front and back are laid out, in parts of its face: x from the middle (0) to the side (1) of the face's
// half width, y from the face's bottom (0) to its top (1), half sizes the same way.
struct LampSpec
{
    float x, y, w, h, skew;
    int p, kind;
};
enum FrontLamp
{
    kLampModern,   // a housing with projectors (and the running light drl says)
    kLampRound,    // one round lamp a side in a chrome ring
    kLampQuad,     // two round lamps a side
    kLampSlim,     // a thin strip of light
    kLampRect,     // a rectangular sealed beam in a chrome bezel
    kLampPopup,    // pop-up lamps, down
    kLampTwinRect  // two rectangles a side
};
enum RearLamp
{
    kRearBand,     // a wide lamp with a lit band
    kRearTall,     // upright lamps at the corners
    kRearRound2,   // two round lamps a side
    kRearRound1,   // one round lamp a side
    kRearStrip,    // a thin strip
    kRearBox,      // an old square lens in a chrome frame
    kRearTri       // three upright bars a side in a dark housing
};
enum GrilleKind
{
    kGrMesh,       // honeycomb
    kGrSlatC,      // chrome slats across
    kGrSlatB,      // black slats across
    kGrVertC,      // chrome bars up and down
    kGrGridB,      // black egg crate
    kGrGridC,      // chrome egg crate
    kGrPanel,      // a closed gloss panel (electric cars)
    kGrBody        // closed, the body colour
};
struct Style
{
    LampSpec fl, rl;
    int drl;                      // the running light: 0 none, 1 along the top, 2 an L, 3 a C, 4 below
    float gy, gw, gh, gt;         // the grille: centre, half sizes, taper
    int gp, gk, gf;               // its roundness, kind (GrilleKind), frame (0 none, 1 chrome, 2 gloss black, 3 paint)
    float iy, iw, ih;             // the lower intake
    int ik;                       // -1 none, 0 one, 1 two, 2 three
    float cx, cy, cw, ch;         // corner pieces
    int ck;                       // -1 none, 0 vents, 1 round fog lamps, 2 slim fog lamps, 3 blades
    int rbar;                     // a lit bar across the back between the lamps
    float plf, plr;               // the plates' heights
    int bump;                     // bumpers: 0 painted, 1 black plastic, 2 chrome bars
    int chrome;                   // the window surround in chrome
    int roof;                     // the roof in black
    int badge;
    int scoop;                    // the hood: 0 flat, 1 a bulge, 2 a scoop, 3 twin nostrils
    int spare;                    // a spare wheel on the back
    int stripe;                   // a chrome strip along the side
    int twin;                     // the grille split in two either side of the middle
    int ex;                       // the stock exhaust: an ExhaustKind, or 11 four tips in pairs either side of the middle
};

Style style_for(int face)
{
    Style t{};
    t.drl = 0;
    t.ik = 0;
    t.ck = -1;
    t.badge = 1;
    switch (face)
    {
    case 1:   // muscle: a full-width grille with round lamps in it
        t.fl = {0.605f, 0.68f, 0.17f, 0.12f, 0.0f, 2, kLampQuad};
        t.gy = 0.68f, t.gw = 0.86f, t.gh = 0.15f, t.gt = 0.0f, t.gp = 8, t.gk = kGrMesh, t.gf = 1;
        t.iy = 0.26f, t.iw = 0.50f, t.ih = 0.06f;
        t.rl = {0.66f, 0.72f, 0.23f, 0.07f, 0.012f, 4, kRearBand};
        t.plf = 0.42f, t.plr = 0.45f;
        break;
    case 2:   // super: slim lamps high at the corners, big intakes low
        t.fl = {0.66f, 0.74f, 0.22f, 0.07f, 0.025f, 4, kLampSlim};
        t.drl = 1;
        t.gy = 0.22f, t.gw = 0.30f, t.gh = 0.10f, t.gt = 0.0f, t.gp = 4, t.gk = kGrMesh, t.gf = 0;
        t.ik = -1;
        t.cx = 0.62f, t.cy = 0.32f, t.cw = 0.24f, t.ch = 0.17f, t.ck = 0;
        t.rl = {0.66f, 0.72f, 0.23f, 0.06f, 0.012f, 4, kRearStrip};
        t.rbar = 1;
        t.plf = 0.40f, t.plr = 0.45f;
        break;
    case 3:   // truck: a tall grille between tall lamps
    case 4:   // van
        t.fl = {0.76f, 0.70f, 0.15f, 0.09f, 0.0f, 8, kLampRect};
        t.gy = face == 4 ? 0.60f : 0.62f, t.gw = face == 4 ? 0.42f : 0.52f, t.gh = face == 4 ? 0.10f : 0.19f;
        t.gt = 0.0f, t.gp = 8, t.gk = kGrMesh, t.gf = face == 4 ? 0 : 1;
        t.iy = 0.20f, t.iw = 0.55f, t.ih = 0.06f;
        t.rl = {0.82f, 0.66f, 0.10f, 0.16f, 0.0f, 8, kRearTall};
        t.plf = 0.36f, t.plr = 0.40f;
        break;
    default:  // modern: swept lamps, a trapezoid grille, a lower intake
        t.fl = {0.62f, 0.76f, 0.28f, 0.10f, 0.030f, 4, kLampModern};
        t.drl = 1;
        t.gy = 0.48f, t.gw = 0.36f, t.gh = 0.17f, t.gt = -0.30f, t.gp = 4, t.gk = kGrMesh, t.gf = 0;
        t.iy = 0.16f, t.iw = 0.62f, t.ih = 0.06f;
        t.rl = {0.66f, 0.72f, 0.23f, 0.07f, 0.012f, 4, kRearBand};
        t.rbar = 1;
        t.plf = 0.36f, t.plr = 0.45f;
        break;
    }
    return t;
}

// each base shape's raked faces and bow (rakeF, rakeR, bowF, bowR)
void base_extras(int base, Shape &s)
{
    static const float k[kShapeCount][4] = {
        {0.18f, 0.12f, 0.25f, 0.3f}, {0.16f, 0.10f, 0.25f, 0.3f}, {0.06f, 0.04f, 0.1f, 0.1f}, {0.20f, 0.12f, 0.3f, 0.3f},
        {0.24f, 0.14f, 0.3f, 0.3f}, {0.18f, 0.06f, 0.2f, 0.2f}, {0.12f, 0.02f, 0.1f, 0.0f}, {0.14f, 0.02f, 0.15f, 0.0f},
        {0.20f, 0.06f, 0.3f, 0.3f}, {0.18f, 0.06f, 0.25f, 0.2f}, {0.20f, 0.12f, 0.3f, 0.3f}, {0.18f, 0.06f, 0.3f, 0.3f},
        {0.04f, 0.04f, 0.05f, 0.05f}, {0.38f, 0.14f, 0.6f, 0.4f}, {0.0f, 0.0f, 0.05f, 0.0f}, {0.0f, 0.0f, 0.05f, 0.0f},
        {0.04f, 0.0f, 0.1f, 0.0f}};
    if (base < 0 || base >= kShapeCount) return;
    s.rakeF = k[base][0];
    s.rakeR = k[base][1];
    s.bowF = k[base][2];
    s.bowR = k[base][3];
}

// ---- a model's own drawing: "<base shape> key=value,value ..." (see car_models.inc)
struct CarModelSpec
{
    unsigned model;
    const char *spec;
};
#include "car_models.inc"

bool word_is(const char *a, const char *ae, const char *b)
{
    for (; a < ae && *b; ++a, ++b)
        if (*a != *b) return false;
    return a == ae && !*b;
}
float parse_num(const char *&p)
{
    bool neg = false;
    if (*p == '-') neg = true, ++p;
    float v = 0.0f, scale = 1.0f;
    bool frac = false;
    for (;; ++p)
    {
        if (*p >= '0' && *p <= '9')
        {
            if (frac) v += (*p - '0') * (scale *= 0.1f);
            else v = v * 10.0f + (*p - '0');
        }
        else if (*p == '.' && !frac) frac = true;
        else break;
    }
    return neg ? -v : v;
}

// applies a spec to a shape and a style; false when the base isn't known
bool apply_spec(const char *sp, Shape &s, Style &t)
{
    const char *p = sp;
    while (*p == ' ') ++p;
    const char *e = p;
    while (*e && *e != ' ') ++e;
    int base = -1;
    for (int i = 0; i < kShapeCount; ++i)
        if (word_is(p, e, kShapeNames[i])) base = i;
    if (base < 0) return false;
    s = kShapes[base];
    base_extras(base, s);
    t = style_for(s.face);
    bool face_set = false;
    for (p = e;;)
    {
        while (*p == ' ') ++p;
        if (!*p) break;
        const char *k = p;
        while (*p && *p != '=' && *p != ' ') ++p;
        const char *ke = p;
        float v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        int n = 0;
        if (*p == '=')
        {
            ++p;
            while (n < 8)
            {
                v[n++] = parse_num(p);
                if (*p != ',') break;
                ++p;
            }
        }
        else v[n++] = 1.0f;
        while (*p && *p != ' ') ++p;
        struct F
        {
            const char *name;
            float *at;
        };
        const F fs[] = {{"L", &s.L}, {"W", &s.W}, {"H", &s.H}, {"R", &s.R}, {"rimk", &s.rimk}, {"tw", &s.tw}, {"ride", &s.ride},
                        {"belt", &s.belt}, {"hood", &s.hoodF}, {"deck", &s.deckR}, {"af", &s.af}, {"ar", &s.ar}, {"ua", &s.ua},
                        {"ub", &s.ub}, {"uc", &s.uc}, {"ud", &s.ud}, {"roofw", &s.roofw}, {"crown", &s.crown},
                        {"rcrown", &s.rcrown}, {"shoulder", &s.shoulder}, {"nose", &s.nose}, {"tail", &s.tail},
                        {"taperF", &s.taperF}, {"taperR", &s.taperR}, {"hip", &s.hip}, {"flare", &s.flare}, {"wedge", &s.wedge},
                        {"noseTop", &s.noseTop}, {"tailTop", &s.tailTop}, {"rakeF", &s.rakeF}, {"rakeR", &s.rakeR}, {"bowF", &s.bowF}, {"bowR", &s.bowR}, {"fins", &s.fins}, {"bpil", &s.bpil},
                        {"plf", &t.plf}, {"plr", &t.plr}};
        bool done = false;
        for (const F &f : fs)
            if (word_is(k, ke, f.name))
            {
                *f.at = v[0];
                done = true;
            }
        if (done) continue;
        const int iv = static_cast<int>(v[0] + (v[0] < 0 ? -0.5f : 0.5f));
        auto lamp_of = [&](LampSpec &l) {
            float *d[5] = {&l.x, &l.y, &l.w, &l.h, &l.skew};
            for (int i = 0; i < 5 && i < n; ++i) *d[i] = v[i];
            if (n > 5) l.p = static_cast<int>(v[5]);
            if (n > 6) l.kind = static_cast<int>(v[6]);
        };
        if (word_is(k, ke, "face"))
        {
            s.face = iv;
            if (!face_set) t = style_for(s.face);
        }
        else if (word_is(k, ke, "doors")) s.doors = iv;
        else if (word_is(k, ke, "bed")) s.bed = iv != 0;
        else if (word_is(k, ke, "van")) s.van = iv != 0;
        else if (word_is(k, ke, "clad")) s.clad = iv != 0;
        else if (word_is(k, ke, "conv")) s.conv = iv != 0;
        else if (word_is(k, ke, "soft"))
        {
            // a convertible the game shows with its fabric top up: the cabin closed under a black roof
            s.conv = false;
            t.roof = 1;
        }
        else if (word_is(k, ke, "box"))
        {
            s.boxu = v[0];
            s.boxh = v[1];
            s.boxc = static_cast<int>(v[2]);
        }
        else if (word_is(k, ke, "glass"))
        {
            s.glass0 = v[0];
            s.glass1 = v[1];
        }
        else if (word_is(k, ke, "pillars")) s.pillars = iv;
        else if (word_is(k, ke, "fl")) lamp_of(t.fl), face_set = true;
        else if (word_is(k, ke, "rl")) lamp_of(t.rl), face_set = true;
        else if (word_is(k, ke, "drl")) t.drl = iv;
        else if (word_is(k, ke, "fg"))
        {
            float *d[4] = {&t.gy, &t.gw, &t.gh, &t.gt};
            for (int i = 0; i < 4 && i < n; ++i) *d[i] = v[i];
            if (n > 4) t.gp = static_cast<int>(v[4]);
            if (n > 5) t.gk = static_cast<int>(v[5]);
            if (n > 6) t.gf = static_cast<int>(v[6]);
            face_set = true;
        }
        else if (word_is(k, ke, "fi"))
        {
            t.iy = v[0], t.iw = v[1], t.ih = v[2];
            t.ik = n > 3 ? static_cast<int>(v[3]) : 0;
            if (n == 1 && v[0] < 0) t.ik = -1;
        }
        else if (word_is(k, ke, "fc"))
        {
            t.cx = v[0], t.cy = v[1], t.cw = v[2], t.ch = v[3];
            t.ck = n > 4 ? static_cast<int>(v[4]) : 0;
            if (n == 1 && v[0] < 0) t.ck = -1;
        }
        else if (word_is(k, ke, "rbar")) t.rbar = iv;
        else if (word_is(k, ke, "bump")) t.bump = iv;
        else if (word_is(k, ke, "chrome")) t.chrome = iv;
        else if (word_is(k, ke, "roof")) t.roof = iv;
        else if (word_is(k, ke, "badge")) t.badge = iv;
        else if (word_is(k, ke, "scoop")) t.scoop = iv;
        else if (word_is(k, ke, "spare")) t.spare = iv;
        else if (word_is(k, ke, "stripe")) t.stripe = iv;
        else if (word_is(k, ke, "twin")) t.twin = iv;
        else if (word_is(k, ke, "ex")) t.ex = iv;
    }
    return true;
}

const CarModelSpec *model_spec(unsigned model)
{
    if (!model) return nullptr;
    for (const CarModelSpec &m : kCarModels)
        if (m.model == model) return &m;
    return nullptr;
}

Shape g_shape = kShapes[0];
Style g_style = style_for(0);
const Shape *g_s = &g_shape;

float xof(float u) { return g_s->L * (0.5f - u); }
float uof(float x) { return 0.5f - x / g_s->L; }
float belt_at(float u) { return g_s->belt + g_s->wedge * (u - 0.5f); }

float halfw(float u)
{
    const Shape &s = *g_s;
    float w = s.W * 0.5f;
    const float tf = 1.0f - smooth(0.0f, 0.24f, u), tr = 1.0f - smooth(1.0f, 0.78f, u);
    w *= (1.0f - s.taperF * tf * tf) * (1.0f - s.taperR * tr * tr);
    // haunches over the rear wheels, a waist at the doors
    w += s.hip * gauss(u - s.ar, 0.10f) - 0.35f * s.hip * gauss(u - (s.ua + s.uc) * 0.5f, 0.10f);
    return w;
}

// the arch over an axle: its top edge's height at x (or -1 away from it) and how near the wheel x is (0..1)
float arch_r() { return g_s->R * 1.13f + 0.012f; }
float arch_y(float x, float *near)
{
    const Shape &s = *g_s;
    const float ra = arch_r();
    float best = -1.0f, nr = 0.0f;
    for (int a = 0; a < 2; ++a)
    {
        const float dx = x - xof(a ? s.ar : s.af);
        nr = fmax_(nr, 1.0f - smooth(ra - 0.02f, ra + 0.10f, fabsf_(dx)));
        if (fabsf_(dx) < ra) best = fmax_(best, s.R + 0.012f + fsqrt(ra * ra - dx * dx));
    }
    if (near) *near = nr;
    return best;
}

// the height where the side meets the top (hood, beltline, deck)
float top_edge(float u)
{
    const Shape &s = *g_s;
    float y;
    if (u < s.ua)
    {
        const float t = u / s.ua;
        y = lerpf(s.hoodF, belt_at(s.ua), 1.0f - powi(1.0f - t, 2) * (1.0f - 0.35f * t));
    }
    else if (u <= s.ud) y = belt_at(u);
    else if (s.bed) y = lerpf(belt_at(s.ud), s.deckR, smooth(s.ud, s.ud + 0.05f, u));   // a bed or a frame: level behind the cab
    else y = lerpf(belt_at(s.ud), s.deckR, (u - s.ud) / (1.0f - s.ud));
    // fenders rise over the wheels when the arch would cut into the shoulder
    const float need = s.R + arch_r() + 0.075f - (y - s.shoulder);
    if (need > 0.0f)
    {
        float g = 0.0f;
        for (int a = 0; a < 2; ++a) g = fmax_(g, gauss(xof(u) - xof(a ? s.ar : s.af), 0.42f));
        y += need * g;
    }
    return y;
}

// the roof edge's height: the hood or deck where there is no greenhouse
float roof_edge(float u, float tp)
{
    const Shape &s = *g_s;
    const float roofy = s.H - s.rcrown;
    if (u <= s.ua || u >= s.ud) return tp;
    if (s.conv && u > s.ub) return tp;
    if (u < s.ub)
    {
        const float t = (u - s.ua) / (s.ub - s.ua);
        return lerpf(top_edge(s.ua), roofy, 1.0f - powi(1.0f - t, 2) * (1.0f - 0.4f * t) * 1.0f);
    }
    if (u <= s.uc) return roofy + 0.012f * fsin(kPi * (u - s.ub) / (s.uc - s.ub));
    const float t = (u - s.uc) / (s.ud - s.uc);
    return lerpf(roofy, top_edge(s.ud), t * t * (1.6f - 0.6f * t));
}

constexpr int kNH = 17;   // points on half a cross-section, from the middle underneath round to the middle on top
struct Prof
{
    float y[kNH], z[kNH];
    float k;     // how much greenhouse
    float bed;   // how much pickup bed
};

void profile(float u, Prof &p)
{
    const Shape &s = *g_s;
    const float x = xof(u);
    const float w = halfw(u);
    const float tp = top_edge(u);
    const float bot = s.ride + 0.05f * (1.0f - smooth(0.0f, 0.13f, u)) + 0.07f * (1.0f - smooth(1.0f, 0.86f, u));
    const float sh = fmax_(tp - s.shoulder, bot + 0.16f);
    const float crown = u < 0.5f ? s.crown : 0.03f;
    const float gh = roof_edge(u, tp);
    const float roofy = s.H - s.rcrown;
    const float k = clampf((gh - tp) / fmax_(roofy - tp, 0.05f), 0.0f, 1.0f);
    const float rw = w * s.roofw * (0.94f + 0.06f * smooth(s.ua, s.ub + 0.04f, u) * smooth(s.ud, s.uc - 0.03f, u));
    const float ys[9] = {bot + 0.03f, bot, bot + 0.025f, bot + 0.075f, lerpf(bot, sh, 0.40f), lerpf(bot, sh, 0.78f), sh,
                         lerpf(sh, tp, 0.6f), tp};
    const float zs[9] = {0.0f, 0.78f * w, 0.905f * w, 0.940f * w, 0.968f * w, w, 0.992f * w, 0.955f * w, 0.910f * w};
    for (int i = 0; i < 9; ++i)
    {
        p.y[i] = ys[i];
        p.z[i] = zs[i];
    }
    // the top: hood or deck, or the greenhouse over the beltline
    static const float kOff[8] = {0.86f, 0.74f, 0.62f, 0.50f, 0.38f, 0.25f, 0.12f, 0.0f};
    float yon[8], zon[8];
    yon[0] = tp + 0.012f;
    zon[0] = 0.898f * w;
    const V3 A = v3(0, tp + 0.02f, 0.89f * w), B = v3(0, gh - 0.055f, rw + 0.016f);
    for (int q = 1; q <= 3; ++q)
    {
        const float t = q / 3.0f;
        yon[q] = lerpf(A.y, B.y, t);
        zon[q] = lerpf(A.z, B.z, t) + 0.012f * fsin(kPi * t);
    }
    // the roof rolls over from the glass in a round edge, then crowns across
    const float rc = fmax_(s.rcrown, 0.045f);
    yon[4] = gh - 0.004f;
    zon[4] = rw * 0.93f;
    yon[5] = gh + rc * 0.58f;
    zon[5] = rw * 0.70f;
    yon[6] = gh + rc * 0.90f;
    zon[6] = rw * 0.36f;
    yon[7] = gh + rc;
    zon[7] = 0.0f;
    // a pickup's bed: the rail, down the inner wall, across the floor
    float bd = 0.0f;
    if (s.bed)
    {
        const float bs = s.ud + 0.015f, be = 0.985f;
        bd = smooth(bs, bs + 0.02f, u) * smooth(be, be - 0.02f, u);
    }
    const float floor_y = tp - fmin_(0.50f, fmax_(tp - s.ride - 0.12f, 0.04f));
    const float ybed[8] = {tp, tp - 0.02f, floor_y + 0.04f, floor_y, floor_y, floor_y, floor_y, floor_y};
    const float zbed[8] = {0.86f * w, 0.845f * w, 0.835f * w, 0.80f * w, 0.55f * w, 0.35f * w, 0.15f * w, 0.0f};
    for (int q = 0; q < 8; ++q)
    {
        const float zo = kOff[q] * w;
        const float zz = zo / (0.915f * w);
        float yo = tp + crown * (1.0f - zz * zz);
        float zf = zo;
        if (bd > 0.0f)
        {
            yo = lerpf(yo, ybed[q], bd);
            zf = lerpf(zo, zbed[q], bd);
        }
        p.y[9 + q] = lerpf(yo, yon[q], k);
        p.z[9 + q] = lerpf(zf, zon[q], k);
    }
    p.k = k;
    p.bed = bd;
    // tail fins rise along the rear fenders
    if (s.fins > 0.0f && k < 0.05f)
    {
        const float f = s.fins * smooth(0.66f, 0.96f, u);
        p.y[7] += f * 0.55f;
        p.y[8] += f;
        p.y[9] += f * 0.95f;
        p.y[10] += f * 0.30f;
    }
    // wheel arches: the lower side lifts onto the arch, with a rolled lip
    float near = 0.0f;
    const float ay = arch_y(x, &near);
    if (near > 0.0f)
        for (int i = 1; i <= 7; ++i)
        {
            if (ay > 0.0f && p.y[i] < ay) p.y[i] = fmin_(ay, p.y[6] - 0.02f * (7 - i));
            const float ref = ay > 0.0f ? ay : s.R + arch_r();
            p.z[i] += s.flare * near * gauss(p.y[i] - ref, 0.07f) * (i <= 6 ? 1.0f : 0.5f);
        }
    // the front and rear faces: the corners round off in plan, the hood (or deck) rounds down into the face, the chin
    // tucks under
    const float rd = u < 0.5f ? u * s.L : (1.0f - u) * s.L;   // metres from the end
    // a raked face: above the bumper the face leans back to the hood's (deck's) edge
    const float rk = u < 0.5f ? s.rakeF : s.rakeR;
    if (rk > 0.0f && rd < rk)
    {
        const float yb = lerpf(bot, tp, u < 0.5f ? 0.38f : 0.44f);
        const float t = rd / rk;
        const float cap = yb + (tp + 0.02f - yb) * (1.0f - (1.0f - t) * (1.0f - t) * 0.35f) * t;
        for (int i = 0; i < kNH; ++i)
            if (p.y[i] > yb)
            {
                const float kk = 0.05f, h = fmax_(kk - fabsf_(p.y[i] - cap), 0.0f) / kk;
                p.y[i] = fmax_(yb + (p.y[i] - yb) * 0.02f, fmin_(p.y[i], cap) - h * h * kk * 0.25f);
            }
    }
    const float dp = u < 0.5f ? s.nose : s.tail, dt = u < 0.5f ? s.noseTop : s.tailTop, db = 0.12f;
    if (rd < dp || rd < dt || rd < db)
    {
        auto sq = [](float t) { return t >= 1.0f ? 1.0f : root4(1.0f - powi(1.0f - t, 4)); };
        auto circ = [](float t) { return t >= 1.0f ? 1.0f : fsqrt(1.0f - (1.0f - t) * (1.0f - t)); };
        const float bow = u < 0.5f ? s.bowF : s.bowR;
        const float fz = lerpf(sq(rd / dp), circ(rd / dp), bow), ft = circ(rd / dt), fb = sq(rd / db);
        const float yc = lerpf(bot, tp, 0.42f);
        for (int i = 0; i < kNH; ++i)
        {
            p.y[i] = yc + (p.y[i] - yc) * (p.y[i] > yc ? ft : fb);
            p.z[i] *= fz;
        }
    }
}

// the section's outer z at height y (-1 when y misses it)
float prof_z(const Prof &p, float y)
{
    float best = -1.0f;
    for (int i = 0; i + 1 < kNH; ++i)
    {
        const float y0 = p.y[i], y1 = p.y[i + 1];
        if ((y < y0) == (y < y1)) continue;
        const float t = (y - y0) / (y1 - y0);
        best = fmax_(best, lerpf(p.z[i], p.z[i + 1], t));
    }
    return best;
}
// the section's top y at |z| (-1 when z misses it)
float prof_top(const Prof &p, float z)
{
    z = fabsf_(z);
    float best = -1.0f;
    for (int i = 0; i + 1 < kNH; ++i)
    {
        const float z0 = p.z[i], z1 = p.z[i + 1];
        if ((z < z0) == (z < z1)) continue;
        const float t = (z - z0) / (z1 - z0);
        best = fmax_(best, lerpf(p.y[i], p.y[i + 1], t));
    }
    return best;
}

// where a ray along the car's length first meets the body (front: from ahead, else from behind)
bool face_x(bool front, float y, float z, float *x)
{
    Prof p;
    z = fabsf_(z);
    auto inside = [&](float u) {
        profile(u, p);
        return prof_z(p, y) >= z;
    };
    const float step = 0.004f;
    float prev = front ? 0.0f : 1.0f;
    for (int i = 1; i < 80; ++i)
    {
        const float u = front ? i * step : 1.0f - i * step;
        if (inside(u))
        {
            float a = prev, b = u;
            for (int it = 0; it < 12; ++it)
            {
                const float m = (a + b) * 0.5f;
                if (inside(m)) b = m;
                else a = m;
            }
            *x = xof(b);
            return true;
        }
        prev = u;
    }
    return false;
}
float top_y(float x, float z)
{
    Prof p;
    profile(clampf(uof(x), 0.0f, 1.0f), p);
    return prof_top(p, z);
}
float side_z(float x, float y)
{
    Prof p;
    profile(clampf(uof(x), 0.0f, 1.0f), p);
    return prof_z(p, y);
}

// ---------------------------------------------------------------------------------------------------- parts laid on the body
// A patch on the body's surface, seen from one side: front (a = z, b = y), rear (a = z, b = y), top (a = x, b = z),
// side (a = x, b = y, on the +z side when dir is 3, -z when 4). Its outline is a rounded rectangle (p: 2 an ellipse,
// 4 rounded, 8 nearly square) around (ac, bc) with half sizes ha, hb, the b edge slanted by skew across a. It floats
// off by off (plus bulge in the middle) and gets walls down to the surface when walls.
enum Dir
{
    kFront,
    kRear,
    kTop,
    kSideP,
    kSideN,
    kCorner   // along g_corner_d onto the body, a across it (level), b = y, about the point g_corner_o
};
V3 g_corner_o, g_corner_d;   // a corner patch's middle (x, z; y unused) and the way it looks in (level, unit)
struct PatchSpec
{
    int dir;
    float ac, bc, ha, hb;
    float skew = 0.0f;
    float taper = 0.0f;   // the a half size grows by this part towards +b
    int p = 4;
    float off = 0.004f;
    float bulge = 0.0f;
    bool walls = false;
    int na = 10, nb = 6;
    float uvs = 1.0f;   // uv units per metre
    bool turn = false;  // swap u and v (upright grille bars)
};

bool surface_at1(int dir, float a, float b, V3 *out)
{
    float x;
    switch (dir)
    {
    case kFront:
    case kRear:
    {
        if (!face_x(dir == kFront, b, a, &x)) return false;
        // a ray that slips under the overhang and meets the body by the wheel has missed the face
        const Shape &s = *g_s;
        const float reach = (dir == kFront ? s.nose + s.rakeF : s.tail + s.rakeR) + 0.40f;
        if (fabsf_(x - (dir == kFront ? xof(0.0f) : xof(1.0f))) > reach) return false;
        *out = v3(x, b, a);
        return true;
    }
    case kTop:
    {
        const float y = top_y(a, b);
        if (y < 0.0f) return false;
        *out = v3(a, y, b);
        return true;
    }
    case kCorner:
    {
        // march in from outside along the way in until the point is inside the body
        const V3 d = g_corner_d, t = v3(-d.z, 0.0f, d.x);
        const V3 o = add(add(v3(g_corner_o.x, b, g_corner_o.z), mul(t, a)), mul(d, -0.5f));
        Prof p;
        auto inside = [&](float k) {
            const V3 q = add(o, mul(d, k));
            const float u = uof(q.x);
            if (u < 0.0f || u > 1.0f) return false;
            profile(u, p);
            return prof_z(p, b) >= fabsf_(q.z);
        };
        float prev = 0.0f;
        for (int i = 1; i <= 50; ++i)
        {
            const float k = i * 0.02f;
            if (!inside(k))
            {
                prev = k;
                continue;
            }
            float lo = prev, hi = k;
            for (int it = 0; it < 10; ++it)
            {
                const float m = (lo + hi) * 0.5f;
                if (inside(m)) hi = m;
                else lo = m;
            }
            *out = add(o, mul(d, hi));
            return true;
        }
        return false;
    }
    default:
    {
        const float z = side_z(a, b);
        if (z < 0.0f) return false;
        *out = v3(a, b, dir == kSideP ? z : -z);
        return true;
    }
    }
}

// as above, but a point past the body's edge slides in towards the middle until it lands on it
bool surface_at(int dir, float a, float b, V3 *out)
{
    if (surface_at1(dir, a, b, out)) return true;
    float ca = a, cb = b;
    for (int k = 0; k < 24; ++k)
    {
        if (dir == kTop) cb *= 0.96f, ca *= 0.99f;                        // z towards the middle, x a little
        else if (dir == kFront || dir == kRear) ca *= 0.97f;              // z towards the middle
        else cb = lerpf(cb, g_s->belt * 0.6f, 0.08f);                     // y towards the side's middle
        if (surface_at1(dir, ca, cb, out)) return true;
    }
    return false;
}

V3 outward(int dir)
{
    switch (dir)
    {
    case kFront: return v3(1, 0, 0);
    case kRear: return v3(-1, 0, 0);
    case kTop: return v3(0, 1, 0);
    case kSideP: return v3(0, 0, 1);
    case kCorner: return mul(g_corner_d, -1.0f);
    default: return v3(0, 0, -1);
    }
}

void squircle(float a, float b, int p, float *x, float *y)
{
    float sx = 2.0f * a - 1.0f, sy = 2.0f * b - 1.0f;
    const float m = fmax_(fabsf_(sx), fabsf_(sy));
    if (m < 1e-6f)
    {
        *x = *y = 0.0f;
        return;
    }
    float n;
    const float x2 = sx * sx, y2 = sy * sy;
    if (p <= 2) n = fsqrt(x2 + y2);
    else if (p <= 4) n = root4(x2 * x2 + y2 * y2);
    else n = fsqrt(root4(x2 * x2 * x2 * x2 + y2 * y2 * y2 * y2));
    *x = sx * m / n;
    *y = sy * m / n;
}

bool patch(const PatchSpec &ps)
{
    const int na = ps.na, nb = ps.nb;
    constexpr int kMax = 24;
    if (na > kMax || nb > kMax) return false;
    V3 S[kMax + 1][kMax + 1];
    float U[kMax + 1][kMax + 1], Vv[kMax + 1][kMax + 1];
    for (int i = 0; i <= na; ++i)
        for (int j = 0; j <= nb; ++j)
        {
            float sx, sy;
            squircle(static_cast<float>(i) / na, static_cast<float>(j) / nb, ps.p, &sx, &sy);
            const float a = ps.ac + sx * ps.ha * (1.0f + ps.taper * sy), b = ps.bc + sy * ps.hb + ps.skew * sx;
            if (!surface_at(ps.dir, a, b, &S[i][j])) return false;
            U[i][j] = (ps.turn ? b - ps.bc : a - ps.ac) * ps.uvs;
            Vv[i][j] = (ps.turn ? a - ps.ac : b - ps.bc) * ps.uvs;
        }
    const V3 outd = outward(ps.dir);
    V3 N[kMax + 1][kMax + 1];
    for (int i = 0; i <= na; ++i)
        for (int j = 0; j <= nb; ++j)
        {
            const V3 da = sub(S[i < na ? i + 1 : i][j], S[i > 0 ? i - 1 : i][j]);
            const V3 db = sub(S[i][j < nb ? j + 1 : j], S[i][j > 0 ? j - 1 : j]);
            const V3 c = cross(da, db);
            V3 n = dot(c, c) < 1e-14f ? outd : norm(c);
            if (dot(n, outd) < 0.0f) n = mul(n, -1.0f);
            N[i][j] = n;
        }
    const int top = g_mesh.nv;
    for (int i = 0; i <= na; ++i)
        for (int j = 0; j <= nb; ++j)
        {
            const float ea = static_cast<float>(i) / na, eb = static_cast<float>(j) / nb;
            const float bl = ps.bulge * fsqrt(fmax_(0.0f, fsin(kPi * ea))) * fsqrt(fmax_(0.0f, fsin(kPi * eb)));
            vert(add(S[i][j], mul(N[i][j], ps.off + bl)), U[i][j], Vv[i][j]);
        }
    grid(top, na + 1, nb + 1, false);
    if (ps.walls)
    {
        // round the outline: its top edge and the same points on the surface
        int ring[4 * kMax + 4][2];
        int n = 0;
        for (int i = 0; i < na; ++i) ring[n][0] = i, ring[n++][1] = 0;
        for (int j = 0; j < nb; ++j) ring[n][0] = na, ring[n++][1] = j;
        for (int i = na; i > 0; --i) ring[n][0] = i, ring[n++][1] = nb;
        for (int j = nb; j > 0; --j) ring[n][0] = 0, ring[n++][1] = j;
        const int base = g_mesh.nv;
        for (int k = 0; k < n; ++k)
        {
            const int i = ring[k][0], j = ring[k][1];
            vert(add(S[i][j], mul(N[i][j], ps.off)));
            vert(add(S[i][j], mul(N[i][j], -0.004f)));
        }
        for (int k = 0; k < n; ++k)
        {
            const int k2 = (k + 1) % n;
            quad(base + 2 * k, base + 2 * k2, base + 2 * k2 + 1, base + 2 * k + 1);
        }
    }
    return true;
}

PatchSpec spec(int dir, float ac, float bc, float ha, float hb)
{
    PatchSpec p;
    p.dir = dir;
    p.ac = ac;
    p.bc = bc;
    p.ha = ha;
    p.hb = hb;
    return p;
}

// a thin line along the surface from (a0, b0) to (a1, b1)
void line(int dir, float a0, float b0, float a1, float b1, float width, int steps)
{
    const float da = a1 - a0, db = b1 - b0, len = fsqrt(da * da + db * db);
    if (len < 1e-4f) return;
    const float na = -db / len * width * 0.5f, nb = da / len * width * 0.5f;
    const int base = g_mesh.nv;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / steps;
        for (int e = -1; e <= 1; e += 2)
        {
            V3 p;
            const float a = a0 + da * t + e * na, b = b0 + db * t + e * nb;
            if (!surface_at(dir, a, b, &p)) p = v3(0, -10, 0);
            vert(add(p, mul(outward(dir), 0.0025f)));
        }
    }
    for (int i = 0; i < steps; ++i)
    {
        if (g_mesh.p[base + 2 * i].y < -5 || g_mesh.p[base + 2 * i + 2].y < -5) continue;
        quad(base + 2 * i, base + 2 * i + 1, base + 2 * i + 3, base + 2 * i + 2);
    }
}

// ---------------------------------------------------------------------------------------------------- the body
struct Ctx
{
    const CarLook *look;
    bool on(int p) const { return look->part[p] != 0; }
    int var(int p, int n) const { return static_cast<int>((look->part[p] - 1) % n); }
    int style(int p) const { return look->part[p] - 1; }   // car_part_style()'s kind, less one
    bool hlp(int p) const { return look->highlight == p; }
    // a part in its own material, or in the colour a respray slot gave it
    void use(int p, unsigned char def) const
    {
        if (look->tint_set[p]) set(kColour, look->tint[p], hlp(p));
        else set(def, def == kPaintM ? look->paint : rgb(0, 0, 0), hlp(p));
    }
};

// where the side glass starts and ends, and the pillars across it
void glass_range(float *g0, float *g1)
{
    const Shape &s = *g_s;
    *g0 = s.ua + 0.25f * (s.ub - s.ua);
    if (s.glass1 > 0.0f)
    {
        if (s.glass0 > 0.0f) *g0 = s.glass0;
        *g1 = s.glass1;
        return;
    }
    if (s.van) *g1 = s.ub + 0.09f;
    else if (s.bed) *g1 = s.ud - 0.01f;
    else if (s.doors == 4 && s.ud - s.uc < 0.20f) *g1 = s.ud - 0.07f;   // an SUV: glass nearly to the back
    else if (s.doors == 4) *g1 = s.uc + 0.30f * (s.ud - s.uc);
    else *g1 = s.uc + 0.52f * (s.ud - s.uc);
}
float bpil_u()
{
    const Shape &s = *g_s;
    return s.ub + (s.bpil > 0.0f ? s.bpil : 0.47f) * (s.uc - s.ub);
}
bool on_pillar(float u)
{
    const Shape &s = *g_s;
    if (s.pillars > 0)
    {
        float g0, g1;
        glass_range(&g0, &g1);
        for (int k = 1; k <= s.pillars; ++k)
            if (fabsf_(u - (g0 + (g1 - g0) * k / (s.pillars + 1))) * s.L < 0.05f) return true;
    }
    if (s.doors != 4 || s.van) return false;
    const float b = bpil_u();
    if (fabsf_(u - b) < 0.011f) return true;
    if (s.ud - s.uc < 0.20f && fabsf_(u - (s.ub + 0.86f * (s.uc - s.ub))) < 0.009f) return true;   // an SUV's C pillar
    return false;
}

void build_body(const Ctx &cx)
{
    const Shape &s = *g_s;
    const CarLook &look = *cx.look;
    constexpr int kSections = 124, kSplit = 8;
    static unsigned char mats[kSections][kNH];
    static int vid[kSections][2][kNH][2];
    float g0, g1;
    glass_range(&g0, &g1);
    const bool trim_chrome = cx.on(kCarTrim) && cx.var(kCarTrim, 2) == 0;
    for (int i = 0; i < kSections; ++i)
    {
        const float t = static_cast<float>(i) / (kSections - 1);
        const float u = clampf(t - 0.75f * fsin(2.0f * kPi * t) / (2.0f * kPi), 0.0f, 1.0f);
        Prof p;
        profile(u, p);
        const float x = xof(u);
        for (int e = 0; e < 2; ++e)
            for (int j = 0; j < kNH; ++j)
            {
                if (e == 1 && (j == 0 || j == kNH - 1))
                {
                    vid[i][1][j][0] = vid[i][0][j][0];
                    vid[i][1][j][1] = vid[i][0][j][1];
                    continue;
                }
                const V3 q = v3(x, p.y[j], e ? -p.z[j] : p.z[j]);
                vid[i][e][j][0] = vid[i][e][j][1] = vert(q, u, static_cast<float>(j));
                if (j == kSplit || j == 6) vid[i][e][j][1] = vert(q, u, static_cast<float>(j));
            }
        // what each segment (point j to j + 1) is made of
        const bool ws = u > s.ua + 0.004f && u < s.ub - 0.006f && p.k > 0.02f && !s.van;
        const bool wsv = s.van && u > s.ua + 0.004f && u < s.ub - 0.006f;
        const bool rg = u > s.uc + 0.006f && u < s.ud - 0.004f && !s.van;
        const bool side = p.k > 0.3f && u > g0 && u < g1;
        for (int j = 0; j + 1 < kNH; ++j)
        {
            unsigned char m = kPaintM;
            if (j <= 1) m = kUnder;
            else if (s.clad && j == 2) m = kTrimM;
            else if (j == 8 && p.k > 0.15f) m = trim_chrome || g_style.chrome ? kChrome : kGloss;
            else if (j >= 9 && j <= 11 && side) m = on_pillar(u) ? kGloss : kGlass;
            else if (j >= 13 && (ws || wsv || rg)) m = kGlass;
            else if (g_style.roof && j >= 12 && p.k > 0.9f && u > s.ub && u < s.uc) m = kGloss;
            if (p.bed > 0.5f && j >= 9) m = kHole;
            if (s.conv && j >= 9 && u > s.ub + 0.008f && u < s.uc + 0.04f) m = kOpen;
            mats[i][j] = m;
        }
    }
    g_solid = 1;
    for (int i = 0; i + 1 < kSections; ++i)
        for (int e = 0; e < 2; ++e)
            for (int j = 0; j + 1 < kNH; ++j)
            {
                const unsigned char m = mats[i][j];
                if (m == kOpen) continue;
                if (m == kHole && s.bed)
                {
                    if (look.tint_set[kCarBed]) set(kColour, look.tint[kCarBed], cx.hlp(kCarBed));
                    else set(kTrimM, rgb(0, 0, 0), cx.hlp(kCarBed));
                }
                else if (m == kPaintM) set(kPaintM, look.paint, false);
                else if ((m == kGloss || m == kChrome) && j == 8 && look.tint_set[kCarTrim]) set(kColour, look.tint[kCarTrim], cx.hlp(kCarTrim));
                else set(m, rgb(0, 0, 0), m == kChrome && cx.hlp(kCarTrim));
                const int g0i = j == kSplit || j == 6 ? 1 : 0;
                const int a0 = vid[i][e][j][g0i], a1 = vid[i][e][j + 1][0];
                const int b0 = vid[i + 1][e][j][g0i], b1 = vid[i + 1][e][j + 1][0];
                if (e == 0) quad(a0, a1, b1, b0);
                else quad(a0, b0, b1, a1);
            }
    g_solid = 0;
}

// ---------------------------------------------------------------------------------------------------- the cabin
void build_cabin(const Ctx &)
{
    const Shape &s = *g_s;
    const float hw = s.W * 0.5f;
    set(kInterior, rgb(0, 0, 0), false);
    const float xa = xof(s.ua), xb = xof(s.ub), xc = xof(s.uc);
    const float floor_y = s.ride + 0.18f, top = lerpf(s.belt, s.H, 0.80f);
    // a tub that hides the inside of the shell, the dashboard
    rbox(v3((xa + xc) * 0.5f, (floor_y + s.belt) * 0.5f - 0.05f, 0), v3((xa - xc) * 0.5f + 0.05f, (s.belt - floor_y) * 0.5f, hw - 0.14f), 0.05f, 2);
    rbox(v3(xa - 0.16f, s.belt - 0.03f, 0), v3(0.20f, 0.07f, hw - 0.16f), 0.05f, 3);
    // the seats
    const int rows = s.doors == 4 && !s.van ? 2 : 1;
    for (int r = 0; r < rows; ++r)
    {
        const float top_r = r == 0 ? top : lerpf(top, s.belt, 0.15f);
        float xs = r == 0 ? fmin_(xb - 0.30f, xa - 0.85f) : fmin_(xb - 1.15f, xc + 0.10f);
        if (r == 1)
        {
            // the back seat's headrests stay inside the rear glass, where it slopes down from the roof
            const float xd = xof(s.ud), k = clampf((s.H - top_r) / fmax_(s.H - s.belt, 0.1f), 0.0f, 1.0f);
            xs = fmax_(xs, xc + (xd - xc) * k + 0.16f);
        }
        for (int side = -1; side <= 1; side += 2)
        {
            if (r == 1 && side == 1) continue;
            const float zs = r == 0 ? side * hw * 0.42f : 0.0f;
            const float wz = r == 0 ? 0.24f : hw * 0.80f;
            const V3 ex = norm(v3(0.96f, 0.26f, 0)), ey = v3(-ex.y, ex.x, 0);
            rbox(v3(xs, (floor_y + top_r - 0.14f) * 0.5f + 0.06f, zs), ex, ey, v3(0, 0, 1),
                 v3(0.07f, (top_r - 0.14f - floor_y) * 0.5f, wz), 0.06f, 3);
            rbox(v3(xs + 0.25f, floor_y + 0.12f, zs), v3(0.24f, 0.07f, wz), 0.05f, 3);
            if (r == 0) rbox(v3(xs - 0.06f, top_r - 0.07f, zs), v3(0.05f, 0.08f, 0.12f), 0.04f, 3);
            else
                for (int k = -1; k <= 1; k += 2) rbox(v3(xs - 0.06f, top_r - 0.07f, k * hw * 0.45f), v3(0.05f, 0.07f, 0.12f), 0.04f, 3);
        }
    }
    // the steering wheel
    {
        const V3 c = v3(xa - 0.42f, s.belt + 0.04f, hw * 0.42f);
        V3 pts[13];
        const V3 e2 = norm(v3(0.35f, 0.94f, 0.0f));
        for (int k = 0; k <= 12; ++k)
        {
            const float a = 2.0f * kPi * k / 12;
            pts[k] = add(c, add(v3(0, 0, fcos(a) * 0.17f), mul(e2, fsin(a) * 0.17f)));
        }
        for (int k = 0; k < 12; ++k) tube(pts[k], pts[k + 1], 0.016f, 6, false);
    }
}

// ---------------------------------------------------------------------------------------------------- wheels
float g_wheel_z = 0.8f;

void build_wheel(const Ctx &cx, float x, float side)
{
    const Shape &s = *g_s;
    const CarLook &look = *cx.look;
    const float R = s.R, tw = s.tw;
    const float rr = R * clampf(s.rimk + 0.07f * look.rim_size, 0.56f, 0.82f);
    const float h = R - rr;
    const float zc = side * g_wheel_z;
    auto P = [&](float r, float ang, float a) { return v3(x + fcos(ang) * r, R + fsin(ang) * r, zc + side * a); };
    const bool hl = look.highlight == kCarHlWheels;
    constexpr int kSteps = 56;
    // the tyre
    {
        const float pr[][2] = {{rr + 0.006f, -0.42f}, {rr + 0.45f * h, -0.50f}, {R - 0.16f * h, -0.485f}, {R - 0.02f, -0.44f},
                               {R, -0.36f}, {R, 0.36f}, {R - 0.02f, 0.44f}, {R - 0.16f * h, 0.485f},
                               {rr + 0.45f * h, 0.50f}, {rr + 0.006f, 0.42f}};
        constexpr int n = 10;
        set(kTyre, rgb(0, 0, 0), false);
        const int base = g_mesh.nv;
        for (int j = 0; j < kSteps; ++j)
        {
            const float ang = 2.0f * kPi * j / kSteps;
            for (int k = 0; k < n; ++k) vert(P(pr[k][0], ang, pr[k][1] * tw), static_cast<float>(j), static_cast<float>(k));
        }
        for (int j = 0; j < kSteps; ++j)
        {
            const int j2 = (j + 1) % kSteps;
            for (int k = 0; k + 1 < n; ++k)
            {
                if (side > 0) quad(base + j * n + k, base + j * n + k + 1, base + j2 * n + k + 1, base + j2 * n + k);
                else quad(base + j * n + k, base + j2 * n + k, base + j2 * n + k + 1, base + j * n + k + 1);
            }
        }
        // white letters on the outer sidewall
        if (look.tyre_letters)
        {
            set(kColour, rgb(236, 236, 236), hl);
            for (int j = 0; j < 72; ++j)
            {
                if ((j / 4) % 3 == 2 || j % 4 == 3) continue;
                const float a0 = 2.0f * kPi * j / 72, a1 = 2.0f * kPi * (j + 0.8f) / 72;
                const float r0 = rr + 0.32f * h, r1 = rr + 0.62f * h, az = 0.505f * tw;
                const int p0 = vert(P(r0, a0, az)), p1 = vert(P(r1, a0, az)), p2 = vert(P(r1, a1, az)), p3 = vert(P(r0, a1, az));
                quad(p0, p1, p2, p3);
            }
        }
    }
    // the rim's lip and barrel
    const float af = 0.36f * tw;   // the face
    {
        const float pr[][2] = {{rr + 0.004f, 0.40f * tw}, {rr - 0.004f, 0.43f * tw}, {rr - 0.016f, 0.42f * tw},
                               {rr - 0.022f, 0.37f * tw}, {rr - 0.024f, -0.38f * tw}};
        constexpr int n = 5;
        const int base = g_mesh.nv;
        set(kRim, look.rim, hl);
        for (int j = 0; j < kSteps; ++j)
        {
            const float ang = 2.0f * kPi * j / kSteps;
            for (int k = 0; k < n; ++k)
            {
                g_ao = k >= 3 ? 0.45f : 1.0f;
                vert(P(pr[k][0], ang, pr[k][1]), 0, 0);
            }
        }
        g_ao = 1.0f;
        for (int j = 0; j < kSteps; ++j)
        {
            const int j2 = (j + 1) % kSteps;
            for (int k = 0; k + 1 < n; ++k) quad(base + j * n + k, base + j * n + k + 1, base + j2 * n + k + 1, base + j2 * n + k);
        }
    }
    // the brake disc and its hat, the caliper
    {
        g_ao = 0.7f;
        set(kDisc, rgb(0, 0, 0), false);
        const int base = g_mesh.nv;
        const float ad = -0.06f * tw;
        for (int j = 0; j < kSteps; ++j)
        {
            const float ang = 2.0f * kPi * j / kSteps;
            vert(P(rr * 0.34f, ang, ad), static_cast<float>(j) / kSteps, 0);
            vert(P(rr * 0.86f, ang, ad), static_cast<float>(j) / kSteps, 1);
        }
        for (int j = 0; j < kSteps; ++j)
        {
            const int j2 = (j + 1) % kSteps;
            quad(base + 2 * j, base + 2 * j + 1, base + 2 * j2 + 1, base + 2 * j2);
        }
        set(kHole, rgb(0, 0, 0), false);
        const int c = vert(P(0, 0, ad - 0.01f));
        for (int j = 0; j < kSteps; ++j) tri(c, base + 2 * j, base + 2 * ((j + 1) % kSteps));
        g_ao = 1.0f;
        set(kColour, look.caliper, look.highlight == kCarHlCalipers);
        const float ac = kPi * 0.30f;
        const int cb = g_mesh.nv;
        constexpr int kc = 7;
        for (int k = 0; k <= kc; ++k)
        {
            const float ang = ac - 0.50f + 1.0f * k / kc;
            vert(P(rr * 0.60f, ang, 0.10f * tw));
            vert(P(rr * 0.88f, ang, 0.10f * tw));
            vert(P(rr * 0.88f, ang, -0.10f * tw));
            vert(P(rr * 0.60f, ang, -0.10f * tw));
        }
        for (int k = 0; k < kc; ++k)
            for (int q = 0; q < 4; ++q) quad(cb + 4 * k + q, cb + 4 * k + (q + 1) % 4, cb + 4 * (k + 1) + (q + 1) % 4, cb + 4 * (k + 1) + q);
        for (int e = 0; e < 2; ++e)
        {
            const int r0 = cb + 4 * (e ? kc : 0);
            quad(r0, r0 + 1, r0 + 2, r0 + 3);
        }
    }
    // the spokes: a style from the rim's id
    const unsigned st = mix32(static_cast<unsigned>(look.rim_style) * 2654435761u + 7u);
    const int style = look.rim_style ? static_cast<int>(st % 8) : 0;
    int spokes = 5;
    float wh = 0.055f, wl = 0.050f, twist = 0.0f, dish = 0.020f;
    bool pairs = false, cross = false;
    switch (style)
    {
    case 1: spokes = 5; pairs = true; wh = 0.034f; wl = 0.026f; dish = 0.028f; break;
    case 2: spokes = 6; wh = 0.050f; wl = 0.040f; dish = 0.015f; break;
    case 3: spokes = 7; wh = 0.040f; wl = 0.032f; twist = 0.45f; dish = 0.018f; break;
    case 4: spokes = 10; cross = true; wh = 0.016f; wl = 0.014f; twist = 0.5f; dish = 0.010f; break;
    case 5: spokes = 16; wh = 0.018f; wl = 0.016f; dish = 0.030f; break;
    case 6: spokes = 5; wh = 0.070f; wl = 0.040f; dish = 0.035f; break;
    case 7: spokes = 8; wh = 0.046f; wl = 0.070f; dish = 0.008f; break;
    default: break;
    }
    const float scale = rr / 0.24f;
    wh *= scale;
    wl *= scale;
    const float rh = rr * 0.26f, rl = rr - 0.020f;
    set(kRim, look.rim, hl);
    auto spoke = [&](float ang, float w0, float w1, float tw2) {
        constexpr int ns = 6;
        const int b = g_mesh.nv;
        for (int q = 0; q <= ns; ++q)
        {
            const float t = static_cast<float>(q) / ns;
            const float r = lerpf(rh, rl, t), hwid = lerpf(w0, w1, t) * 0.5f;
            const float a = af - dish * powi(1.0f - t, 2) - 0.004f;
            const float an = ang + tw2 * t * t;
            const float da = hwid / r;
            vert(P(r, an - da, a), 0, 0);
            vert(P(r, an + da, a), 0, 0);
            vert(P(r, an + da * 0.8f, a - 0.028f), 0, 0);
            vert(P(r, an - da * 0.8f, a - 0.028f), 0, 0);
        }
        for (int q = 0; q < ns; ++q)
        {
            const int r0 = b + 4 * q, r1 = r0 + 4;
            quad(r0, r0 + 1, r1 + 1, r1);
            quad(r0 + 1, r0 + 2, r1 + 2, r1 + 1);
            quad(r0 + 3, r0, r1, r1 + 3);
        }
    };
    for (int k = 0; k < spokes; ++k)
    {
        const float ang = 2.0f * kPi * k / spokes + 0.3f;
        if (pairs)
        {
            spoke(ang - 0.09f, wh, wl, 0.0f);
            spoke(ang + 0.09f, wh, wl, 0.0f);
        }
        else spoke(ang, wh, wl, twist);
        if (cross) spoke(ang + kPi / spokes, wh, wl, -twist);
    }
    // the hub and its cap
    {
        const int base = g_mesh.nv;
        const float ah = af - dish - 0.002f;
        for (int j = 0; j < 24; ++j)
        {
            const float ang = 2.0f * kPi * j / 24;
            vert(P(rh * 1.05f, ang, ah - 0.01f));
            vert(P(rh * 0.70f, ang, ah + 0.004f));
        }
        for (int j = 0; j < 24; ++j)
        {
            const int j2 = (j + 1) % 24;
            quad(base + 2 * j, base + 2 * j2, base + 2 * j2 + 1, base + 2 * j + 1);
        }
        set(kGloss, rgb(0, 0, 0), hl);
        const int c = vert(P(0, 0, ah + 0.012f));
        for (int j = 0; j < 24; ++j) tri(c, base + 2 * j + 1, base + 2 * ((j + 1) % 24) + 1);
    }
}

// ---------------------------------------------------------------------------------------------------- lamps, grilles, details
const float kFoil[][2] = {{1.00f, 0.000f}, {0.80f, 0.040f}, {0.55f, 0.072f}, {0.30f, 0.088f}, {0.12f, 0.078f}, {0.03f, 0.050f},
                          {0.00f, 0.020f}, {0.02f, -0.008f}, {0.15f, -0.020f}, {0.45f, -0.018f}, {0.75f, -0.008f}};
constexpr int kFoilN = static_cast<int>(sizeof kFoil / sizeof kFoil[0]);

struct Face
{
    float bot, top, w;   // the front (or rear) face's bottom and top and half width
};
Face face_of(bool front)
{
    Prof p;
    const Shape &s = *g_s;
    const float u = front ? s.nose / s.L + 0.01f : 1.0f - s.tail / s.L - 0.01f;
    profile(u, p);
    Face f;
    f.bot = p.y[1];
    f.top = fmin_(p.y[kNH - 1], top_edge(u) + 0.05f);
    f.w = p.z[5];
    // a raked face reaches up to where the hood (deck) starts
    const float rk = front ? s.rakeF : s.rakeR;
    if (rk > 0.0f)
    {
        const float ut = front ? rk * 0.92f / s.L : 1.0f - rk * 0.92f / s.L;
        Prof q;
        profile(ut, q);
        f.top = fmin_(q.y[kNH - 1], top_edge(ut) + 0.05f);
    }
    return f;
}

// a round light: a chrome ring, the lens, the bulb
void round_lamp(int dir, float zc, float yc, float r, Color light, bool hl, bool front, float off)
{
    PatchSpec q = spec(dir, zc, yc, r * 1.16f, r * 1.16f);
    q.p = 2;
    q.off = off;
    q.na = q.nb = 10;
    q.walls = true;
    set(kChrome, rgb(0, 0, 0), hl);
    patch(q);
    q.ha = q.hb = r;
    q.off = off + 0.003f;
    q.walls = false;
    if (front) set(kLens, rgb(0, 0, 0), hl);
    else set(kLight, rgb(light.r * 55 / 100, light.g * 35 / 100, light.b * 35 / 100), hl);
    patch(q);
    q.ha = q.hb = r * (front ? 0.42f : 0.55f);
    q.off = off + 0.006f;
    set(kLight, light, hl);
    patch(q);
}

// a strip of light on a face
void light_strip(int dir, float zc, float yc, float hz, float hy, float skew, Color light, bool hl, float off)
{
    PatchSpec d = spec(dir, zc, yc, hz, hy);
    d.skew = skew;
    d.p = 8;
    d.off = off;
    d.na = 12;
    d.nb = 2;
    set(kLight, light, hl);
    patch(d);
}

// a lamp's outer end carried round the corner onto the side, so it shows from three quarters as it does on the car
void lamp_wrap(bool front, int side, float zo, float yc, float hy, bool hl, Color light)
{
    const Shape &s = *g_s;
    const float len = fmax_(front ? s.nose : s.tail, 0.10f) * 1.1f + 0.10f;
    float x0;   // where the lamp's outer end sits on the face
    if (!face_x(front, yc, zo, &x0)) return;
    // looking in at the corner from 45 degrees, across from the lamp's end round towards the side
    const float fx = front ? 1.0f : -1.0f, sz = static_cast<float>(side);
    g_corner_d = v3(-fx * 0.7071f, 0.0f, -sz * 0.7071f);
    g_corner_o = v3(x0, 0.0f, sz * zo);
    const int dir = kCorner;
    // a runs along (-d.z, 0, d.x): for the front right that is back and out
    const float ta = (front ? 1.0f : -1.0f) * sz;
    const float ac = ta * len * 0.5f;
    PatchSpec h = spec(dir, ac, yc, len * 0.5f + 0.01f, hy * 0.85f);
    h.p = 4;
    h.off = 0.006f;
    h.walls = true;
    h.na = 8;
    h.nb = 4;
    if (front) set(kLens, rgb(0, 0, 0), hl);
    else set(kLight, rgb(light.r * 45 / 100, light.g * 30 / 100, light.b * 30 / 100), hl);
    patch(h);
    PatchSpec d = spec(dir, ac * 1.1f, yc + hy * (front ? 0.3f : 0.0f), len * 0.36f, hy * 0.22f);
    d.p = 8;
    d.off = 0.009f;
    d.na = 6;
    d.nb = 2;
    set(kLight, light, hl);
    patch(d);
}

void front_lamp(const Ctx &cx, const Face &ff, float hf, int side)
{
    const Style &t = g_style;
    const LampSpec &l = t.fl;
    const CarLook &look = *cx.look;
    const bool hl = look.highlight == kCarHlLightsF;
    const float zc = side * ff.w * l.x, yc = ff.bot + hf * l.y, hz = ff.w * l.w, hy = hf * l.h, sk = side * l.skew;
    const Color c = look.light_front;
    switch (l.kind)
    {
    case kLampPopup:
        break;   // drawn on the hood (build_extras)
    case kLampRound:
    case kLampQuad:
    {
        const int n = l.kind == kLampQuad ? 2 : 1;
        const float r = fmin_(hy, n == 2 ? hz * 0.48f : hz);
        for (int k = 0; k < n; ++k)
        {
            const float z = n == 1 ? zc : zc + side * (k ? -1.0f : 1.0f) * (hz - r * 1.1f);
            round_lamp(kFront, z, yc, r, c, hl, true, 0.012f);
        }
        break;
    }
    case kLampRect:
    case kLampTwinRect:
    {
        const int n = l.kind == kLampTwinRect ? 2 : 1;
        for (int k = 0; k < n; ++k)
        {
            const float w = n == 1 ? hz : hz * 0.48f;
            const float z = n == 1 ? zc : zc + side * (k ? -1.0f : 1.0f) * (hz - w);
            PatchSpec b = spec(kFront, z, yc, w + 0.012f, hy + 0.012f);
            b.p = 8;
            b.off = 0.008f;
            b.walls = true;
            b.na = 10;
            b.nb = 6;
            set(kChrome, rgb(0, 0, 0), hl);
            patch(b);
            b.ha = w;
            b.hb = hy;
            b.off = 0.011f;
            b.walls = false;
            set(kLens, rgb(0, 0, 0), hl);
            patch(b);
            b.ha = w * 0.55f;
            b.hb = hy * 0.55f;
            b.off = 0.013f;
            set(kLight, c, hl);
            patch(b);
        }
        break;
    }
    case kLampSlim:
    {
        PatchSpec h = spec(kFront, zc, yc, hz, hy);
        h.skew = sk;
        h.p = l.p;
        h.off = 0.006f;
        h.walls = true;
        h.na = 14;
        h.nb = 4;
        set(kLens, rgb(0, 0, 0), hl);
        patch(h);
        light_strip(kFront, zc, yc + hy * 0.15f, hz * 0.92f, hy * 0.32f, sk, c, hl, 0.009f);
        break;
    }
    default:   // modern: a housing, a running light, projectors
    {
        PatchSpec h = spec(kFront, zc, yc, hz, hy);
        h.skew = sk;
        h.p = l.p;
        h.off = 0.006f;
        h.walls = true;
        h.na = 14;
        h.nb = 6;
        set(kLens, rgb(0, 0, 0), hl);
        patch(h);
        const float out = zc + side * hz * 0.86f;
        switch (t.drl)
        {
        case 1: light_strip(kFront, zc, yc + hy * 0.62f, hz * 0.92f, hy * 0.16f, sk, c, hl, 0.009f); break;
        case 2:
            light_strip(kFront, out, yc, hy * 0.14f, hy * 0.80f, 0.0f, c, hl, 0.009f);
            light_strip(kFront, zc + side * hz * 0.25f, yc - hy * 0.70f, hz * 0.62f, hy * 0.13f, sk, c, hl, 0.009f);
            break;
        case 3:
            light_strip(kFront, zc, yc + hy * 0.68f, hz * 0.90f, hy * 0.13f, sk, c, hl, 0.009f);
            light_strip(kFront, zc, yc - hy * 0.68f, hz * 0.90f, hy * 0.13f, sk, c, hl, 0.009f);
            light_strip(kFront, out, yc, hy * 0.13f, hy * 0.70f, 0.0f, c, hl, 0.009f);
            break;
        case 4: light_strip(kFront, zc, yc - hy * 1.35f, hz * 0.85f, hy * 0.14f, sk, c, hl, 0.006f); break;
        default: break;
        }
        for (int k = 0; k < 2; ++k)
        {
            const float sxp = (-0.5f + k) * 1.0f * side;
            const float zz = zc + sxp * hz * 0.9f;
            const float r = fmin_(hy * 0.42f, hz * 0.22f);
            PatchSpec q = spec(kFront, zz, yc - hy * 0.12f + sk * sxp, r, r);
            q.p = 2;
            q.off = 0.010f;
            q.na = q.nb = 8;
            set(kChrome, rgb(0, 0, 0), hl);
            patch(q);
            q.ha = q.hb = r * 0.55f;
            q.off = 0.012f;
            set(kLight, c, hl);
            patch(q);
        }
        break;
    }
    }
    // (a slanted lamp on a round nose would have its wrap cross it, seen from the front: it keeps to the face)
    if ((l.kind == kLampModern || l.kind == kLampSlim || l.kind == kLampRect) && l.x + l.w >= 0.84f &&
        (g_s->bowF < 0.28f || fabsf_(l.skew) < 0.02f))
        lamp_wrap(true, side, fabsf_(zc) + hz * 0.9f, yc, hy, hl, c);
}

void rear_lamp(const Ctx &cx, const Face &fr, float hr, int side)
{
    const LampSpec &l = g_style.rl;
    const CarLook &look = *cx.look;
    const bool hl = look.highlight == kCarHlLightsR;
    const float zc = side * fr.w * l.x, yc = fr.bot + hr * l.y, hz = fr.w * l.w, hy = hr * l.h, sk = side * l.skew;
    const Color c = look.light_rear, dim = rgb(c.r * 45 / 100, c.g * 30 / 100, c.b * 30 / 100);
    switch (l.kind)
    {
    case kRearRound1:
    case kRearRound2:
    {
        const int n = l.kind == kRearRound2 ? 2 : 1;
        const float r = fmin_(hy, n == 2 ? hz * 0.48f : hz);
        for (int k = 0; k < n; ++k)
            round_lamp(kRear, n == 1 ? zc : zc + side * (k ? -1.0f : 1.0f) * (hz - r * 1.1f), yc, r, c, hl, false, 0.010f);
        break;
    }
    case kRearBox:
    {
        PatchSpec b = spec(kRear, zc, yc, hz + 0.012f, hy + 0.012f);
        b.p = 8;
        b.off = 0.007f;
        b.walls = true;
        b.na = 10;
        b.nb = 6;
        set(kChrome, rgb(0, 0, 0), hl);
        patch(b);
        b.ha = hz;
        b.hb = hy;
        b.off = 0.010f;
        b.walls = false;
        set(kLight, dim, hl);
        patch(b);
        light_strip(kRear, zc + side * hz * 0.15f, yc + hy * 0.2f, hz * 0.75f, hy * 0.45f, 0.0f, c, hl, 0.012f);
        PatchSpec w = spec(kRear, zc - side * hz * 0.72f, yc - hy * 0.55f, hz * 0.22f, hy * 0.3f);
        w.p = 8;
        w.off = 0.012f;
        w.na = 4;
        w.nb = 2;
        set(kLens, rgb(0, 0, 0), hl);
        patch(w);
        break;
    }
    default:   // a band, upright corners, a strip: a dark housing with its lit part
    {
        PatchSpec h = spec(kRear, zc, yc, hz, hy);
        h.skew = sk;
        h.p = l.p;
        h.off = 0.006f;
        h.walls = true;
        h.na = 14;
        h.nb = 6;
        set(kLight, dim, hl);
        patch(h);
        if (l.kind == kRearTri)
        {
            // three bars standing up, leaning with the housing, the outer one a touch taller
            for (int k = 0; k < 3; ++k)
            {
                const float f = (k - 1) * 0.62f;
                const float bh = hy * (k == 2 ? 0.86f : 0.78f);
                light_strip(kRear, zc + side * hz * f, yc, hz * 0.17f, bh, 0.0f, c, hl, 0.010f);
            }
        }
        else if (l.kind == kRearTall) light_strip(kRear, zc, yc + hy * 0.35f, hz * 0.8f, hy * 0.35f, 0.0f, c, hl, 0.009f);
        else if (l.kind == kRearStrip) light_strip(kRear, zc, yc, hz * 0.95f, hy * 0.40f, sk, c, hl, 0.009f);
        else light_strip(kRear, zc, yc, hz * 0.9f, hy * 0.28f, sk, c, hl, 0.009f);
        if (l.x + l.w >= 0.84f) lamp_wrap(false, side, fabsf_(zc) + hz * 0.9f, yc, hy, hl, c);
        break;
    }
    }
}

// a grille opening of a kind (GrilleKind), with a frame (0 none, 1 chrome, 2 gloss black, 3 paint)
void grille(const Ctx &cx, int dir, float zc, float yc, float hz, float hy, float skew, int p, int kind, int frame, int part,
            float taper = 0.0f)
{
    const CarLook &look = *cx.look;
    const bool hl = part >= 0 && cx.hlp(part);
    if (frame)
    {
        PatchSpec f = spec(dir, zc, yc, hz + 0.016f, hy + 0.016f);
        f.skew = skew;
        f.taper = taper;
        f.p = p;
        f.off = 0.008f;
        f.walls = true;
        f.na = 14;
        f.nb = 6;
        if (part >= 0 && look.tint_set[part]) set(kColour, look.tint[part], hl);
        else if (frame == 3) set(kPaintM, look.paint, hl);
        else set(frame == 2 ? kGloss : kChrome, rgb(0, 0, 0), hl);
        patch(f);
    }
    PatchSpec g = spec(dir, zc, yc, hz, hy);
    g.skew = skew;
    g.taper = taper;
    g.p = p;
    g.off = frame ? 0.010f : 0.005f;
    g.walls = !frame;
    g.na = 14;
    g.nb = 6;
    // a tall grille gets fewer, thicker bars (about nine down it, or across it when they stand up), so it reads at a
    // glance and doesn't shimmer
    g.turn = kind == kGrVertC;
    g.uvs = fmin_(1.0f, 9.0f / (76.0f * fmax_(g.turn ? hz : hy, 0.01f)));
    unsigned char m = kMesh;
    switch (kind)
    {
    case kGrSlatC:
    case kGrVertC: m = kSlatC; break;
    case kGrSlatB: m = kSlatB; break;
    case kGrGridB: m = kGridB; break;
    case kGrGridC: m = kGridC; break;
    case kGrPanel: m = kGloss; break;
    case kGrBody: m = kPaintM; break;
    default: break;
    }
    if (m == kPaintM) set(kPaintM, look.paint, hl);
    else set(m, part >= 0 && look.tint_set[part] ? look.tint[part] : rgb(0, 0, 0), hl);
    patch(g);
}

void plate(const Ctx &cx, bool front, float yc)
{
    const CarLook &look = *cx.look;
    set(kPlate, look.tint_set[kCarPlate] ? look.tint[kCarPlate] : rgb(232, 232, 226), look.highlight == kCarPlate);
    PatchSpec p = spec(front ? kFront : kRear, 0.0f, yc, 0.24f, 0.062f);
    p.p = 8;
    p.off = front ? 0.014f : 0.010f;
    p.walls = true;
    p.na = 10;
    p.nb = 4;
    p.uvs = 1.0f;
    patch(p);
}

void build_face(const Ctx &cx)
{
    const Style &t = g_style;
    const CarLook &look = *cx.look;
    const Face ff = face_of(true), fr = face_of(false);
    const float hf = ff.top - ff.bot, hr = fr.top - fr.bot;
    // ---- the front: the grille (the mod's kind when one is fitted), the lamps, the intakes, the corners
    int gk = t.gk;
    if (cx.on(kCarGrille))
    {
        static const int kMod[4] = {kGrMesh, kGrSlatB, kGrGridB, kGrSlatC};
        gk = kMod[cx.var(kCarGrille, 4)];
    }
    if (t.gw > 0.0f && t.twin)
        for (int side = -1; side <= 1; side += 2)
            grille(cx, kFront, side * ff.w * t.gw * 1.12f, ff.bot + hf * t.gy, ff.w * t.gw, hf * t.gh, 0.0f, t.gp, gk, t.gf,
                   kCarGrille, t.gt);
    else if (t.gw > 0.0f)
        grille(cx, kFront, 0.0f, ff.bot + hf * t.gy, ff.w * t.gw, hf * t.gh, 0.0f, t.gp, gk, t.gf, kCarGrille, t.gt);
    if (t.badge && t.gw > 0.0f && !t.twin)
    {
        PatchSpec b = spec(kFront, 0.0f, ff.bot + hf * t.gy, fmin_(0.045f, ff.w * t.gw * 0.3f), fmin_(0.030f, hf * t.gh * 0.5f));
        b.p = 2;
        b.off = t.gf ? 0.016f : 0.012f;
        b.na = b.nb = 8;
        set(kChrome, rgb(0, 0, 0), false);
        patch(b);
    }
    for (int side = -1; side <= 1; side += 2) front_lamp(cx, ff, hf, side);
    if (t.ik >= 0 && t.ih > 0.0f)
    {
        const float iy = ff.bot + hf * t.iy, iw = ff.w * t.iw, ih = hf * t.ih;
        if (t.ik == 0) grille(cx, kFront, 0.0f, iy, iw, ih, 0.0f, 4, kGrMesh, 0, -1);
        else
        {
            if (t.ik == 2) grille(cx, kFront, 0.0f, iy, iw * 0.42f, ih, 0.0f, 4, kGrMesh, 0, -1);
            for (int side = -1; side <= 1; side += 2)
                grille(cx, kFront, side * iw * (t.ik == 2 ? 0.80f : 0.55f), iy, iw * (t.ik == 2 ? 0.18f : 0.40f), ih, 0.0f, 4,
                       kGrMesh, 0, -1);
        }
    }
    if (t.ck >= 0)
        for (int side = -1; side <= 1; side += 2)
        {
            const float zc = side * ff.w * t.cx, yc = ff.bot + hf * t.cy, hz = ff.w * t.cw, hy = hf * t.ch;
            const bool hl = look.highlight == kCarHlLightsF;
            if (t.ck == 0) grille(cx, kFront, zc, yc, hz, hy, -0.03f * side, 4, kGrMesh, 0, kCarGrille);
            else if (t.ck == 1) round_lamp(kFront, zc, yc, fmin_(hz, hy), look.light_front, hl, true, 0.008f);
            else if (t.ck == 2) light_strip(kFront, zc, yc, hz, hy, 0.0f, look.light_front, hl, 0.007f);
            else
            {
                PatchSpec b = spec(kFront, zc, yc, hz, hy);
                b.p = 8;
                b.off = 0.008f;
                b.walls = true;
                set(kGloss, rgb(0, 0, 0), false);
                patch(b);
            }
        }
    // no front plate: the state the cars come from only plates the back
    // ---- the rear
    for (int side = -1; side <= 1; side += 2)
    {
        rear_lamp(cx, fr, hr, side);
        // reflectors low
        PatchSpec r = spec(kRear, side * fr.w * 0.80f, fr.bot + hr * 0.20f, 0.07f, 0.012f);
        r.p = 8;
        r.off = 0.006f;
        r.na = 6;
        r.nb = 2;
        set(kLight, rgb(120, 10, 10), look.highlight == kCarHlLightsR);
        patch(r);
    }
    if (t.rbar)
        light_strip(kRear, 0.0f, fr.bot + hr * (t.rl.y + t.rl.h * 0.3f), fr.w * fmax_(0.2f, t.rl.x - t.rl.w), 0.010f, 0.0f,
                    look.light_rear, look.highlight == kCarHlLightsR, 0.007f);
    if (!cx.on(kCarDiffuser))
    {
        PatchSpec v = spec(kRear, 0.0f, fr.bot + hr * 0.10f, fr.w * 0.62f, hr * 0.06f);
        v.p = 8;
        v.off = 0.006f;
        v.walls = true;
        set(kTrimM, rgb(0, 0, 0), false);
        patch(v);
    }
    plate(cx, false, fr.bot + hr * t.plr);
    // ---- bumpers the model has of its own: chrome bars or black plastic
    for (int end = 0; end < 2; ++end)
    {
        const bool front = end == 0;
        if (cx.on(front ? kCarBumperF : kCarBumperR) || !t.bump) continue;
        const Face &f = front ? ff : fr;
        const float h = front ? hf : hr;
        PatchSpec b = spec(front ? kFront : kRear, 0.0f, f.bot + h * (t.bump == 2 ? 0.26f : 0.15f), f.w * 0.97f,
                           t.bump == 2 ? 0.065f : h * 0.15f);
        b.p = 8;
        b.off = t.bump == 2 ? 0.035f : 0.006f;
        b.walls = t.bump == 2;
        b.na = 18;
        b.nb = 4;
        set(t.bump == 2 ? kChrome : kTrimM, rgb(0, 0, 0), false);
        patch(b);
    }
}

void build_lines(const Ctx &cx)
{
    const Shape &s = *g_s;
    const CarLook &look = *cx.look;
    (void)look;
    set(kSeam, rgb(0, 0, 0), false);
    float g0, g1;
    glass_range(&g0, &g1);
    // the hood's shut lines
    const float hz = halfw(0.2f) * 0.78f;
    const float xh0 = xof(s.nose / s.L + 0.02f), xh1 = xof(s.ua - 0.01f);
    if (s.face != 4)
        for (int side = -1; side <= 1; side += 2) line(kTop, xh0, side * hz, xh1, side * hz * 0.98f, 0.006f, 14);
    line(kTop, xh1, -hz * 0.98f, xh1, hz * 0.98f, 0.006f, 10);
    // the doors
    for (int side = -1; side <= 1; side += 2)
    {
        const int dir = side > 0 ? kSideP : kSideN;
        const float xd0 = xof(s.ua + 0.012f);
        const float yb = s.ride + 0.09f;
        const float yt = belt_at(s.ua) - 0.01f;
        line(dir, xd0, yb, xd0 + 0.03f, yt, 0.006f, 8);
        const float ud1 = s.doors == 4 && !s.van ? bpil_u() : fmin_(g1, s.uc + 0.05f);
        const float xd1 = xof(ud1);
        line(dir, xd1, yb, xd1, belt_at(ud1) - 0.01f, 0.006f, 8);
        if (s.doors == 4 && !s.van)
        {
            const float xd2 = xof(fmin_(g1 + 0.01f, s.ar - 0.13f));
            line(dir, xd2, fmax_(yb, arch_y(xd2, nullptr) + 0.02f), xd2, belt_at(uof(xd2)) - 0.01f, 0.006f, 8);
        }
        line(dir, xd0 + 0.03f, yb + 0.002f, xd1, yb + 0.002f, 0.005f, 10);
        // handles
        set(kGloss, rgb(0, 0, 0), false);
        const float hx = xd1 + 0.16f, hy = belt_at(ud1) - 0.085f;
        PatchSpec h = spec(dir, hx, hy, 0.075f, 0.014f);
        h.p = 8;
        h.off = 0.007f;
        h.walls = true;
        h.na = 6;
        h.nb = 2;
        patch(h);
        if (s.doors == 4 && !s.van)
        {
            h.ac = xof(fmin_(g1 + 0.01f, s.ar - 0.13f)) + 0.15f;
            patch(h);
        }
        set(kSeam, rgb(0, 0, 0), false);
    }
    // the trunk lid
    if (!s.bed && !s.van && s.ud < 0.95f)
    {
        const float xt = xof(s.ud + 0.01f);
        const float tz = halfw(s.ud + 0.05f) * 0.80f;
        line(kTop, xt, -tz, xt, tz, 0.006f, 10);
    }
    // wipers
    if (!s.van)
    {
        set(kTrimM, rgb(0, 0, 0), false);
        const float xw = xof(s.ua + 0.012f);
        for (int k = 0; k < 2; ++k)
        {
            const float z0 = (k ? 0.05f : -0.55f) * halfw(s.ua);
            const float z1 = z0 + 0.50f * halfw(s.ua);
            line(kTop, xw, z0, xw - 0.015f, z1, 0.012f, 6);
        }
    }
}

void build_mirrors(const Ctx &cx)
{
    const Shape &s = *g_s;
    const int st = cx.on(kCarMirrors) ? cx.style(kCarMirrors) : -1;
    const int head = st < 0 ? 0 : st % 3, mount = st < 0 ? 0 : (st / 3) % 4;
    const float u = s.ua + 0.30f * (s.ub - s.ua);
    const float x = xof(u), y = belt_at(u) + (s.van || s.face == 3 ? 0.14f : 0.09f) - (mount == 3 ? 0.05f : 0.0f);
    const float zs = side_z(x, belt_at(u) - 0.02f);
    const float reach = mount == 1 ? 0.10f : mount == 2 ? 0.13f : mount == 3 ? 0.03f : 0.06f;
    for (int side = -1; side <= 1; side += 2)
    {
        const float len = head == 2 ? 0.075f : head == 1 ? 0.11f : 0.10f, tall = head == 1 ? 0.046f : 0.055f;
        const V3 c = v3(x - 0.02f, y, side * (zs + reach + len * 0.5f));
        // the head: a rounded shell, a squared-off aero one, or a classic oval in chrome
        if (head == 2)
        {
            cx.use(kCarMirrors, st < 0 ? kPaintM : kChrome);
            ball(c, v3(0.045f, 0.046f, len), 6, 12);
        }
        else
        {
            cx.use(kCarMirrors, kPaintM);
            rbox(c, v3(0.055f, tall, len), head == 1 ? 0.016f : 0.040f, 4);
        }
        set(kChrome, rgb(0, 0, 0), cx.hlp(kCarMirrors));
        if (head == 2) ball(add(c, v3(-0.040f, 0, 0)), v3(0.008f, 0.038f, len - 0.012f), 4, 12);
        else rbox(add(c, v3(-0.052f, 0, 0)), v3(0.006f, tall - 0.010f, len - 0.012f), head == 1 ? 0.004f : 0.02f, 2);
        // the mount
        cx.use(kCarMirrors, st >= 0 && head == 2 ? kChrome : kTrimM);
        const V3 root = v3(x - 0.01f, y - 0.03f, side * (zs - 0.01f)), tip = v3(x - 0.02f, y - 0.01f, side * (zs + reach + 0.01f));
        if (mount == 1)
        {
            tube(root, lerp3(root, tip, 0.5f), 0.026f, 8);
            tube(lerp3(root, tip, 0.5f), tip, 0.013f, 8);
        }
        else if (mount == 2)
        {
            tube(root, tip, 0.005f, 6);
            tube(add(root, v3(0, 0.035f, 0)), add(tip, v3(0, 0.02f, 0)), 0.005f, 6);
        }
        else tube(root, tip, mount == 3 ? 0.03f : 0.016f, 6);
    }
}

// a strip round a wheel arch: out (how far it stands off the side), wide (radial), thick (how far it reaches out)
void arch_strip(float xa, int side, float wide, float out, float thick)
{
    const Shape &s = *g_s;
    const float ra = arch_r() + 0.005f, hw = s.W * 0.5f;
    constexpr int n = 18;
    const int base = g_mesh.nv;
    for (int k = 0; k <= n; ++k)
    {
        const float ang = kPi * (-0.02f + 1.04f * k / n);
        const float x = xa + fcos(ang) * ra, y = s.R + 0.012f + fsin(ang) * ra;
        const float z = side_z(x, fmax_(y, s.ride + 0.03f) + 0.03f);
        const float zz = (z < 0.0f ? hw : z) + out;
        const V3 rd = v3(fcos(ang), fsin(ang), 0);
        const V3 c = v3(x, y, side * zz);
        vert(add(c, mul(rd, wide)));
        vert(add(add(c, mul(rd, wide * 0.6f)), v3(0, 0, side * thick)));
        vert(add(add(c, mul(rd, -0.004f)), v3(0, 0, side * thick)));
        vert(add(add(c, mul(rd, -0.004f)), v3(0, 0, side * -0.03f)));
    }
    for (int k = 0; k < n; ++k)
        for (int q = 0; q < 3; ++q) quad(base + 4 * k + q, base + 4 * k + q + 1, base + 4 * (k + 1) + q + 1, base + 4 * (k + 1) + q);
}

// ---------------------------------------------------------------------------------------------------- mod parts
// the kinds of part the drawing knows (car_part_style() picks one from the part's name; the value is the kind plus one)
enum BumperKind { kBumpFascia, kBumpFascia2, kBumpFascia3, kBumpOffRoad, kBumpOffRoadTall, kBumpOffRoadBull, kBumpBash1,
                  kBumpBash2, kBumpOverriders, kBumpOverridersBig };
enum WingKind { kWingDuck, kWingLow, kWingGT, kWingMid, kWingDrag, kWingRoof };
enum HoodKind { kHoodBulge, kHoodVents, kHoodScoop, kHoodCarbon, kHoodCowl };
enum RoofKind { kRoofCarbon, kRoofGloss, kRoofPaint, kRoofVinyl, kRoofGlass, kRoofOpen };
enum ExhaustKind { kExSingle, kExSame, kExSplit, kExQuad, kExCentre, kExSide, kExUp, kExDown, kExCorner1, kExCorner2, kExCorner3 };
enum LightbarKind { kLbMedium, kLbSmall, kLbLarge, kLbSpots2, kLbSpots3, kLbSpots4, kLbSpots6, kLbEmergency };
enum BedKind { kBedCage, kBedCover, kBedCamper, kBedRack };
enum AerialKind { kAerialFin, kAerialWhip, kAerialTwin };
enum RackKind { kRackFull, kRackBox, kRackRails, kRackBars, kRackPlanks };
// the parts below pack a few traits from the name into the style: kind + n * trait + ...
enum IntakeKind { kInTrumpets, kInFilter, kInCover, kInPipes };                 // + 4 count(0 one, 1 two, 2 many) + 12 tall
                                                                               // + 24 top (trumpets: 0 open, 1 mesh, 2 domed,
                                                                               // 3 covered; filters: 0 round, 1 pill, 2 pan, 3 box)
enum StepKind { kStepBoard, kStepPipe, kStepPipeStepped, kStepSlider };        // + 4 short + 8 finish (0 plain, 1 strip, 2 holes)
enum TowKind { kTowBall, kTowHitch, kTowHook, kTowStrap, kTowCharm, kTowWinch }; // + 8 charm (0 ring, 1 stadium, 2 triangle,
                                                                               // 3 heart, 4 robust)
enum SnorkelKind { kSnRam, kSnFlat, kSnDome, kSnPeriscope, kSnBox };           // + 5 tall
// canards: count-1 + 2 angle (0 flat, 1 angled, 2 high) + 6 outline (0 square, 1 angular, 2 curved, 3 winged)
// skirts: size (0 small, 1, 2 large) + 3 wings (0 none, 1 front, 2 both ends, 3 fins, 4 blade) + 15 angular
// mirrors: head (0 rounded, 1 squared, 2 oval) + 3 mount (0 stalk, 1 cone, 2 wire, 3 dropped)
// roof scoops: length (0 short, 1, 2 long) + 3 height (0 low, 1, 2 raised) + 9 twin + 18 outline (0 round, 1 square, 2 raked)
// skid plates: long + 2 angled + 4 cut (0 none, 1 circles, 2 slots, 3 mixed) + 16 heavy
// hood catches: 0 pins, 1 flat latches

// an off-road bumper, bash bars or overriders across one end, as the bumper slots name them
void steel_bumper(const Ctx &cx, bool front, const Face &f, float h)
{
    const int part = front ? kCarBumperF : kCarBumperR;
    const int st = cx.style(part) % 10, beam = cx.style(part) / 10;   // 0 standard, 1 aggressive, 2 modern, 3 flat, 4 welded
    const float dx = front ? 1.0f : -1.0f;
    auto end_x = [&](float y, float z) {
        float x = front ? xof(0.0f) : xof(1.0f);
        face_x(front, y, z, &x);
        return x;
    };
    const float y = f.bot + h * 0.24f;
    if (st == kBumpOverriders || st == kBumpOverridersBig)
    {
        const bool big = st == kBumpOverridersBig;
        cx.use(part, kChrome);
        for (int side = -1; side <= 1; side += 2)
        {
            const float z = side * f.w * 0.42f;
            rbox(v3(end_x(y, z) + dx * 0.045f, y + 0.05f, z), v3(0.05f, big ? 0.15f : 0.11f, big ? 0.045f : 0.032f), 0.02f, 3);
        }
        return;
    }
    if (st == kBumpBash1 || st == kBumpBash2)
    {
        // square steel tube, straight across the middle and angled back at the corners, held off the body on short square
        // legs; the double one stacks two with small links between
        cx.use(part, kAlu);
        const int n = st == kBumpBash2 ? 2 : 1;
        const float t = 0.034f, pitch = 0.135f;
        const float ybase = f.bot + h * (front ? 0.30f : 0.26f) - (n == 2 ? pitch * 0.5f : 0.0f);
        auto sq = [&](V3 a, V3 b, float hy, float hz) {
            const V3 ex = norm(sub(b, a)), ez = norm(cross(ex, v3(0, 1, 0))), ey = cross(ez, ex);
            const float l = fsqrt(dot(sub(b, a), sub(b, a)));
            rbox(mul(add(a, b), 0.5f), ex, ey, ez, v3(l * 0.5f + hz * 0.6f, hy, hz), 0.006f, 2);
        };
        const float xm = end_x(ybase, 0.0f) + dx * 0.15f;
        for (int k = 0; k < n; ++k)
        {
            const float yy = ybase + pitch * k, zs = f.w * 0.52f, ze = f.w * 0.90f;
            const float xe = end_x(yy, ze) + dx * 0.04f;
            sq(v3(xe, yy, -ze), v3(xm, yy, -zs), t, t);
            sq(v3(xm, yy, -zs), v3(xm, yy, zs), t, t);
            sq(v3(xm, yy, zs), v3(xe, yy, ze), t, t);
        }
        for (int side = -1; side <= 1; side += 2)
        {
            const float z = side * f.w * 0.32f;
            sq(v3(end_x(ybase, z) - dx * 0.03f, ybase, z), v3(xm, ybase, z), t * 0.8f, t * 0.8f);
            if (n == 2) sq(v3(xm, ybase, z), v3(xm, ybase + pitch, z), t * 0.8f, t * 0.8f);
        }
        return;
    }
    // the off-road bumpers, as the mod shops show them: a welded steel plate across the lower face whose ends turn back
    // round the corners, a slot across its top, a recess for a winch and red shackles below; aggressive ones rise at the
    // corners into lamp boxes; welded ones are open tube frames; modern ones carry a lamp strip in the slot
    const bool tall = st == kBumpOffRoadTall, aggr = beam == 1, modern = beam == 2, flat = beam == 3, welded = beam == 4;
    const bool hl = cx.hlp(part);
    const float zw = f.w * 0.97f;
    const float y0 = f.bot + 0.02f;
    const float y1 = f.bot + fmax_(h * (welded ? 0.30f : flat ? 0.30f : tall || aggr ? 0.46f : 0.40f),
                                   welded || flat ? 0.24f : tall || aggr ? 0.40f : 0.34f);
    const float xm = end_x((y0 + y1) * 0.5f, 0.0f) + dx * (welded ? 0.10f : 0.035f);
    cx.use(part, kTrimM);
    if (welded)
    {
        // two tubes, the upper one longer, joined at the ends and held off the body on square legs
        for (int k = 0; k < 2; ++k)
        {
            const float yy = k ? y1 - 0.03f : y0 + 0.07f, zo = zw * (k ? 0.95f : 0.80f);
            const float xe = end_x(yy, zo) + dx * 0.02f;
            const V3 bar[4] = {v3(xe, yy, -zo), v3(xm, yy, -zo * 0.78f), v3(xm, yy, zo * 0.78f), v3(xe, yy, zo)};
            tubes(bar, 4, 0.032f, 10);
        }
        for (int side = -1; side <= 1; side += 2)
        {
            tube(v3(xm, y0 + 0.07f, side * zw * 0.62f), v3(xm, y1 - 0.03f, side * zw * 0.62f), 0.026f, 8);
            rbox(v3((xm + end_x(y1, side * zw * 0.4f)) * 0.5f, y1 - 0.03f, side * zw * 0.40f), v3(fabsf_(xm - end_x(y1, side * zw * 0.4f)) * 0.5f + 0.02f, 0.025f, 0.025f), 0.006f, 2);
        }
        return;
    }
    const float hy = (y1 - y0) * 0.5f, yc = (y0 + y1) * 0.5f;
    const float dep = flat ? 0.035f : 0.075f;
    // the face: an upper block, and below it a block leaning back for the approach angle
    rbox(v3(xm, yc + hy * 0.15f, 0.0f), v3(dep, hy * 0.85f, zw * 0.78f), 0.012f, 3);
    {
        const V3 ex = norm(v3(dx * 1.0f, -1.0f, 0.0f)), ey = v3(-ex.y * dx, ex.x * dx, 0.0f);
        rbox(v3(xm - dx * 0.035f, y0 + hy * 0.22f, 0.0f), ex, ey, v3(0, 0, 1), v3(hy * 0.28f, dep * 0.8f, zw * 0.74f), 0.01f, 2);
    }
    // the ends, turned back towards the wheels; aggressive and tall ones stand higher
    for (int side = -1; side <= 1; side += 2)
    {
        const float ze = zw * 0.92f, xe = end_x(yc, ze);
        const V3 ex = norm(v3(dx * 0.7f, 0.0f, side * 1.0f)), ez = v3(-ex.z, 0.0f, ex.x);
        const float lift = aggr || tall ? 0.06f : 0.0f;
        const V3 c = v3((xm + xe) * 0.5f, yc + hy * 0.2f + lift * 0.5f, side * zw * 0.90f);
        rbox(c, ex, v3(0, 1, 0), ez, v3(0.05f, hy * 0.78f + lift * 0.5f, fmax_(0.10f, fabsf_(xm - xe) * 0.7f + 0.05f)), 0.012f, 2);
        if (aggr || tall)
        {
            // a square lamp box on top of each end
            const V3 lc = v3(xm - dx * 0.03f, y1 + lift + 0.045f, side * zw * 0.80f);
            rbox(lc, v3(0.05f, 0.045f, 0.055f), 0.01f, 2);
            set(kLight, front ? cx.look->light_front : rgb(170, 30, 30), hl);
            rbox(add(lc, v3(dx * 0.051f, 0, 0)), v3(0.003f, 0.032f, 0.040f), 0.008f, 2);
            cx.use(part, kTrimM);
        }
        // red shackles on the lower lip
        if (!flat)
        {
            cx.look->tint_set[part] ? cx.use(part, kTrimM) : set(kColour, rgb(196, 30, 34), hl);
            const float zr = side * zw * 0.42f, xr = xm + dx * (dep + 0.02f);
            const V3 loop[4] = {v3(xr - dx * 0.02f, y0 + 0.06f, zr - 0.025f), v3(xr + dx * 0.01f, y0 + 0.035f, zr - 0.02f),
                                v3(xr + dx * 0.01f, y0 + 0.035f, zr + 0.02f), v3(xr - dx * 0.02f, y0 + 0.06f, zr + 0.025f)};
            tubes(loop, 4, 0.010f, 6);
            cx.use(part, kTrimM);
        }
    }
    // the slot across the top, lit when the bumper is a modern one
    if (modern) set(kLight, front ? cx.look->light_front : rgb(200, 30, 30), hl);
    else set(kHole, rgb(0, 0, 0), hl);
    rbox(v3(xm + dx * dep, yc + hy * 0.55f, 0.0f), v3(0.004f, hy * (modern ? 0.10f : 0.16f), zw * 0.46f), 0.004f, 2);
    cx.use(part, kTrimM);
    if (front && !flat)
    {
        // the winch recess in the middle, with its fairlead
        set(kHole, rgb(0, 0, 0), hl);
        rbox(v3(xm + dx * dep, yc - hy * 0.10f, 0.0f), v3(0.004f, hy * 0.26f, zw * 0.17f), 0.01f, 2);
        set(kAlu, rgb(0, 0, 0), hl);
        rbox(v3(xm + dx * (dep + 0.006f), yc - hy * 0.10f, 0.0f), v3(0.006f, hy * 0.08f, zw * 0.08f), 0.01f, 2);
        cx.use(part, kTrimM);
    }
    if (aggr && front)
    {
        // aggressive: small lamps either side of the recess
        set(kLight, cx.look->light_front, hl);
        for (int side = -1; side <= 1; side += 2)
            rbox(v3(xm + dx * (dep + 0.002f), yc - hy * 0.10f, side * zw * 0.34f), v3(0.003f, hy * 0.12f, zw * 0.06f), 0.006f, 2);
        cx.use(part, kTrimM);
    }
    if (st == kBumpOffRoadBull && front)
    {
        const float x = xm + dx * 0.06f, yt = f.bot + h * 0.82f, zo = f.w * 0.55f;
        const V3 hoop[4] = {v3(x, y1, -zo), v3(x, yt, -zo * 0.85f), v3(x, yt, zo * 0.85f), v3(x, y1, zo)};
        tubes(hoop, 4, 0.030f, 10);
        for (int side = -1; side <= 1; side += 2) tube(v3(x, y1, side * zo * 0.3f), v3(x, yt, side * zo * 0.3f), 0.022f, 8);
    }
}

// what comes up through a hole in the hood: velocity stacks, an air filter, a cover or pipes
void hood_intake(const Ctx &cx)
{
    const Shape &s = *g_s;
    const int st = cx.style(kCarIntakes);
    const int kind = st % 4, count = (st / 4) % 3, tall = (st / 12) % 2, top = (st / 24) % 4;
    const float uc = s.ua * 0.55f, xc = xof(uc), yb = top_y(xc, 0.0f), hwh = halfw(uc);
    const bool hl = cx.hlp(kCarIntakes);
    const float ha = kind == kInCover ? 0.17f : 0.14f, hb = fmin_(hwh * 0.40f, kind == kInFilter && top == 1 ? 0.24f : 0.19f);
    set(kHole, rgb(0, 0, 0), hl);
    PatchSpec q = spec(kTop, xc, 0.0f, ha, hb);
    q.p = 4;
    q.off = 0.004f;
    q.na = 6;
    q.nb = 6;
    patch(q);
    switch (kind)
    {
    case kInTrumpets:
    {
        const int n = count == 0 ? 1 : count == 1 ? 2 : 8;
        const float r = n == 1 ? 0.050f : n == 2 ? 0.040f : 0.026f, h = tall ? 0.15f : 0.085f;
        set(kAlu, rgb(0, 0, 0), hl);
        rbox(v3(xc, yb - 0.01f, 0), v3(ha * 0.8f, 0.03f, hb * 0.8f), 0.012f, 2);
        for (int k = 0; k < n; ++k)
        {
            const float px = n == 8 ? xc + (k / 4 ? -0.05f : 0.05f) : xc;
            const float pz = n == 8 ? (-0.75f + 0.5f * (k % 4)) * hb * 0.8f : n == 2 ? (k ? 1.0f : -1.0f) * hb * 0.45f : 0.0f;
            cx.use(kCarIntakes, kChrome);
            tube(v3(px, yb, pz), v3(px, yb + h, pz), r, 12, false);
            tube(v3(px, yb + h - 0.006f, pz), v3(px, yb + h + 0.006f, pz), r * 1.35f, 12);   // the flared lip
            if (top == 0) set(kHole, rgb(0, 0, 0), hl);
            else if (top == 1) set(kMesh, rgb(0, 0, 0), hl);
            tube(v3(px, yb + h + 0.006f, pz), v3(px, yb + h + 0.008f, pz), r * 0.95f, 12);
            if (top == 2) ball(v3(px, yb + h + 0.01f, pz), v3(r * 1.2f, r * 0.8f, r * 1.2f), 4, 12);
        }
        break;
    }
    case kInFilter:
    {
        const float y0 = yb + 0.01f, eh = tall ? 0.06f : 0.0f;
        if (top == 1)
        {
            // a pill-shaped filter across the car
            eh > 0.0f ? set(kMesh, rgb(0, 0, 0), hl) : cx.use(kCarIntakes, kChrome);
            tube(v3(xc, y0 + 0.06f, -hb * 0.85f), v3(xc, y0 + 0.06f, hb * 0.85f), 0.06f, 14);
            cx.use(kCarIntakes, kChrome);
            for (int e = -1; e <= 1; e += 2) ball(v3(xc, y0 + 0.06f, e * hb * 0.85f), v3(0.062f, 0.062f, 0.03f), 4, 14);
        }
        else if (top == 3)
        {
            set(kMesh, rgb(0, 0, 0), hl);
            if (eh > 0.0f) rbox(v3(xc, y0 + eh * 0.5f, 0), v3(0.12f, eh * 0.5f, hb * 0.75f), 0.01f, 2);
            cx.use(kCarIntakes, kTrimM);
            rbox(v3(xc, y0 + eh + 0.025f, 0), v3(0.13f, 0.025f, hb * 0.82f), 0.012f, 3);
        }
        else
        {
            // round: a tall element under a lid, or a flat pan
            const float r = top == 2 ? 0.17f : 0.14f, lid = top == 2 ? 0.018f : 0.03f;
            const float el = eh > 0.0f ? eh : (top == 2 ? 0.02f : 0.045f);
            set(kMesh, rgb(0, 0, 0), hl);
            tube(v3(xc, y0, 0), v3(xc, y0 + el, 0), r * 0.92f, 18);
            cx.use(kCarIntakes, kChrome);
            tube(v3(xc, y0 + el, 0), v3(xc, y0 + el + lid, 0), r, 18);
            ball(v3(xc, y0 + el + lid, 0), v3(0.02f, 0.012f, 0.02f), 3, 8);
        }
        break;
    }
    case kInCover:
        cx.use(kCarIntakes, top == 3 ? kTrimM : kPaintM);
        rbox(v3(xc - 0.02f, yb + 0.035f, 0), v3(ha * 1.05f, 0.05f, hb * 1.05f), 0.045f, 4);
        set(kHole, rgb(0, 0, 0), hl);
        rbox(v3(xc + ha * 1.05f - 0.03f, yb + 0.05f, 0), v3(0.004f, 0.022f, hb * 0.7f), 0.004f, 2);
        break;
    default:
    {
        // pipes up out of the engine, turned forwards and out
        const int n = count == 1 ? 2 : 4;
        for (int k = 0; k < n; ++k)
        {
            const float pz = (n == 2 ? (k ? 0.5f : -0.5f) : -0.75f + 0.5f * k) * hb;
            cx.use(kCarIntakes, kChrome);
            const V3 p[3] = {v3(xc - 0.04f, yb - 0.01f, pz), v3(xc - 0.02f, yb + 0.09f, pz), v3(xc + 0.10f, yb + 0.13f, pz * 1.25f)};
            tubes(p, 3, 0.030f, 10);
            set(kHole, rgb(0, 0, 0), hl);
            tube(add(p[2], v3(-0.002f, 0, 0)), add(p[2], v3(0.004f, 0.001f, 0)), 0.026f, 10);
        }
        break;
    }
    }
}

// towing gear: a hitch, a hook, a strap with a charm on it at the back, or a winch on the front
void towing(const Ctx &cx, const Face &ff, const Face &fr, float fx0, float rx0, float hfront)
{
    const int st = cx.style(kCarTowing);
    const int kind = st % 8, charm = (st / 8) % 5;
    const bool hl = cx.hlp(kCarTowing);
    const bool tint = cx.look->tint_set[kCarTowing];
    auto strap_colour = [&]() { tint ? cx.use(kCarTowing, kColour) : set(kColour, rgb(200, 34, 38), hl); };
    const float y = fr.bot + 0.03f;
    if (kind == kTowWinch)
    {
        // a winch on a receiver bar under the back, as the Towing slot fits it: a drum wound with steel cable between two
        // end housings, a fairlead and a red hook
        const float x = rx0 - 0.11f, yw = fr.bot + 0.07f;
        cx.use(kCarTowing, kTrimM);
        rbox(v3(rx0 - 0.04f, yw - 0.05f, 0), v3(0.09f, 0.025f, 0.025f), 0.005f, 2);
        rbox(v3(x, yw, -0.19f), v3(0.06f, 0.065f, 0.035f), 0.012f, 2);
        rbox(v3(x, yw, 0.19f), v3(0.06f, 0.065f, 0.035f), 0.012f, 2);
        tube(v3(x + 0.01f, yw + 0.06f, -0.16f), v3(x + 0.01f, yw + 0.06f, 0.16f), 0.012f, 8);
        set(kAlu, rgb(0, 0, 0), hl);
        tube(v3(x, yw, -0.155f), v3(x, yw, 0.155f), 0.058f, 14);
        rbox(v3(x - 0.065f, yw, 0), v3(0.008f, 0.03f, 0.08f), 0.006f, 2);   // the fairlead
        strap_colour();
        tube(v3(x - 0.075f, yw, 0), v3(x - 0.09f, yw - 0.06f, 0), 0.010f, 8);   // the hook
        tube(v3(x - 0.09f, yw - 0.06f, 0), v3(x - 0.07f, yw - 0.09f, 0), 0.010f, 8);
        return;
    }
    if (kind == kTowBall || kind == kTowHitch)
    {
        cx.use(kCarTowing, kTrimM);
        rbox(v3(rx0 - 0.06f, y, 0), v3(0.12f, 0.03f, 0.03f), 0.006f, 2);
        if (kind == kTowHitch)
        {
            set(kHole, rgb(0, 0, 0), hl);
            rbox(v3(rx0 - 0.181f, y, 0), v3(0.002f, 0.021f, 0.021f), 0.002f, 2);
            cx.use(kCarTowing, kChrome);
            tube(v3(rx0 - 0.12f, y, -0.04f), v3(rx0 - 0.12f, y, 0.04f), 0.006f, 6);   // the pin
            return;
        }
        cx.use(kCarTowing, kChrome);
        tube(v3(rx0 - 0.16f, y, 0), v3(rx0 - 0.16f, y + 0.06f, 0), 0.012f, 8);
        ball(v3(rx0 - 0.16f, y + 0.085f, 0), v3(0.026f, 0.026f, 0.026f), 6, 10);
        return;
    }
    // hooks, straps and charms sit at one side of the bumper
    const float z = fr.w * 0.55f;
    float xs = rx0;
    face_x(false, y + 0.02f, z, &xs);
    if (kind == kTowHook)
    {
        strap_colour();
        rbox(v3(xs - 0.01f, y + 0.02f, z), v3(0.03f, 0.03f, 0.018f), 0.008f, 2);
        const V3 hook[5] = {v3(xs - 0.03f, y + 0.02f, z), v3(xs - 0.09f, y + 0.02f, z), v3(xs - 0.11f, y - 0.02f, z),
                            v3(xs - 0.09f, y - 0.05f, z), v3(xs - 0.06f, y - 0.03f, z)};
        tubes(hook, 5, 0.012f, 8);
        return;
    }
    // a strap loop hanging from the bumper, a charm on the end of it
    strap_colour();
    const float yl = kind == kTowCharm ? y - 0.10f : y - 0.08f;
    rbox(v3(xs - 0.012f, (y + 0.03f + yl) * 0.5f, z - 0.012f), v3(0.003f, (y + 0.03f - yl) * 0.5f, 0.010f), 0.002f, 2);
    rbox(v3(xs - 0.012f, (y + 0.03f + yl) * 0.5f, z + 0.012f), v3(0.003f, (y + 0.03f - yl) * 0.5f, 0.010f), 0.002f, 2);
    rbox(v3(xs - 0.012f, yl, z), v3(0.003f, 0.006f, 0.022f), 0.003f, 2);
    if (kind != kTowCharm) return;
    static const float kStadium[][2] = {{-0.5f, -0.2f}, {0.5f, -0.2f}, {0.62f, 0.0f}, {0.5f, 0.2f}, {-0.5f, 0.2f}, {-0.62f, 0.0f}};
    static const float kTriangle[][2] = {{-0.5f, 0.45f}, {0.5f, 0.45f}, {0.0f, -0.5f}};
    static const float kHeart[][2] = {{0.0f, -0.55f}, {0.48f, 0.0f}, {0.46f, 0.32f}, {0.24f, 0.45f}, {0.0f, 0.25f}, {-0.24f, 0.45f}, {-0.46f, 0.32f}, {-0.48f, 0.0f}};
    cx.use(kCarTowing, kChrome);
    const V3 cc = v3(xs - 0.014f, yl - 0.045f, z), ez = v3(0, 0, 1), ey = v3(0, 1, 0);
    switch (charm)
    {
    case 1: plate(cc, ey, ez, kStadium, 6, 0.08f, 0.08f, 0.008f); break;
    case 2: plate(cc, ey, ez, kTriangle, 3, 0.07f, 0.07f, 0.008f); break;
    case 3: plate(cc, ey, ez, kHeart, 8, 0.075f, 0.075f, 0.008f); break;
    case 4:
    {
        // a heavy ring
        constexpr int n = 12;
        V3 ring[n + 1];
        for (int k = 0; k <= n; ++k)
        {
            const float a = 2.0f * kPi * k / n;
            ring[k] = add(cc, v3(0, fsin(a) * 0.03f, fcos(a) * 0.03f));
        }
        tubes(ring, n + 1, 0.009f, 6);
        break;
    }
    default: ball(cc, v3(0.012f, 0.03f, 0.03f), 4, 10); break;
    }
}

// side steps under the doors: a running board, a tube (with step pads) or a rock slider; a short one under the front door
void side_steps(const Ctx &cx)
{
    const Shape &s = *g_s;
    const int st = cx.style(kCarSideSteps);
    const int kind = st % 4, shortl = (st / 4) % 2, finish = (st / 8) % 3;
    const float ra = arch_r();
    const float x0 = xof(s.af) - ra - 0.05f;
    float x1 = xof(s.ar) + ra + 0.05f;
    if (shortl) x1 = lerpf(x0, x1, 0.48f);
    const float y = s.ride - 0.04f;
    for (int side = -1; side <= 1; side += 2)
    {
        const float zb = side_z((x0 + x1) * 0.5f, s.ride + 0.06f);
        cx.use(kCarSideSteps, kTrimM);
        if (kind == kStepPipe || kind == kStepPipeStepped)
        {
            const float zo = side * (zb + 0.09f), zi = side * (zb - 0.04f);
            cx.use(kCarSideSteps, kind == kStepPipe ? kChrome : kTrimM);
            const V3 bar[4] = {v3(x0, y + 0.03f, zi), v3(x0 - 0.07f, y, zo), v3(x1 + 0.07f, y, zo), v3(x1, y + 0.03f, zi)};
            tubes(bar, 4, 0.034f, 10);
            for (int k = 0; k < 2; ++k)
            {
                const float xm = lerpf(x0, x1, 0.3f + 0.4f * k);
                tube(v3(xm, y, zo), v3(xm, y + 0.02f, zi), 0.018f, 8);
                if (kind == kStepPipeStepped)
                {
                    set(kAlu, rgb(0, 0, 0), cx.hlp(kCarSideSteps));
                    rbox(v3(xm, y + 0.036f, zo - side * 0.02f), v3(0.09f, 0.006f, 0.05f), 0.004f, 2);
                    cx.use(kCarSideSteps, kTrimM);
                }
            }
            continue;
        }
        if (kind == kStepSlider)
        {
            // a boxed steel rail along the sill with a kick-out tube
            const float xm = (x0 + x1) * 0.5f, hl = (x0 - x1) * 0.5f;
            rbox(v3(xm, y + 0.02f, side * (zb + 0.01f)), v3(hl, 0.045f, 0.05f), 0.01f, 2);
            const V3 kick[4] = {v3(x0 - 0.03f, y + 0.01f, side * zb), v3(x0 - 0.12f, y - 0.01f, side * (zb + 0.13f)),
                                v3(x1 + 0.12f, y - 0.01f, side * (zb + 0.13f)), v3(x1 + 0.03f, y + 0.01f, side * zb)};
            tubes(kick, 4, 0.024f, 8);
            continue;
        }
        // a running board
        const float xm = (x0 + x1) * 0.5f, hl = (x0 - x1) * 0.5f;
        rbox(v3(xm, y, side * (zb + 0.07f)), v3(hl, 0.018f, 0.10f), 0.012f, 3);
        for (int k = 0; k < 3; ++k)
        {
            const float xb = lerpf(x0, x1, 0.15f + 0.35f * k);
            if (shortl && k == 2) break;
            rbox(v3(xb, y + 0.02f, side * (zb - 0.01f)), v3(0.03f, 0.03f, 0.06f), 0.01f, 2);
        }
        if (finish == 1)
        {
            set(kAlu, rgb(0, 0, 0), cx.hlp(kCarSideSteps));
            rbox(v3(xm, y + 0.016f, side * (zb + 0.08f)), v3(hl - 0.04f, 0.004f, 0.045f), 0.003f, 2);
        }
        else if (finish == 2)
        {
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSideSteps));
            for (int k = 0; k < 9; ++k)
                rbox(v3(lerpf(x0 - 0.06f, x1 + 0.06f, k / 8.0f), y + 0.016f, side * (zb + 0.07f)), v3(0.018f, 0.004f, 0.018f), 0.017f, 2);
        }
    }
}

void build_parts(const Ctx &cx)
{
    const Shape &s = *g_s;
    const CarLook &look = *cx.look;
    const float hw = s.W * 0.5f;
    const Face ff = face_of(true), fr = face_of(false);
    const float hfront = ff.top - ff.bot, hrear = fr.top - fr.bot;
    const float roof_front = xof(s.ub), roof_back = xof(s.uc), roof_mid = (roof_front + roof_back) * 0.5f;
    const float roof_len = (roof_front - roof_back) * 0.5f;
    float fx0 = s.L * 0.5f, rx0 = -s.L * 0.5f;
    face_x(true, ff.bot + 0.15f, 0.0f, &fx0);
    face_x(false, fr.bot + 0.15f, 0.0f, &rx0);
    // the front bumper: a deeper lower fascia with its own intakes
    if (cx.on(kCarBumperF) && cx.style(kCarBumperF) % 10 >= kBumpOffRoad) steel_bumper(cx, true, ff, hfront);
    else if (cx.on(kCarBumperF))
    {
        const int v = cx.style(kCarBumperF) % 3;
        cx.use(kCarBumperF, kPaintM);
        PatchSpec b = spec(kFront, 0.0f, ff.bot + hfront * 0.25f, ff.w * 0.97f, hfront * 0.21f);
        b.p = 8;
        b.off = 0.020f + 0.012f * v;
        b.walls = true;
        b.na = 18;
        b.nb = 6;
        patch(b);
        set(kMesh, rgb(0, 0, 0), cx.hlp(kCarBumperF));
        const float iy = ff.bot + hfront * 0.18f;
        for (int side = -1; side <= 1; side += 2)
        {
            PatchSpec q = spec(kFront, side * ff.w * 0.66f, iy, ff.w * (v == 2 ? 0.20f : 0.15f), hfront * (v == 1 ? 0.12f : 0.08f));
            q.p = 4;
            q.skew = v == 2 ? 0.03f * side : 0.0f;
            q.off = b.off + 0.004f;
            q.na = 8;
            q.nb = 4;
            patch(q);
        }
        PatchSpec c = spec(kFront, 0.0f, iy, ff.w * (v == 1 ? 0.40f : 0.34f), hfront * 0.07f);
        c.p = 4;
        c.off = b.off + 0.004f;
        c.na = 10;
        c.nb = 4;
        patch(c);
        if (v == 1)
        {
            cx.use(kCarBumperF, kCarbon);
            PatchSpec l = spec(kFront, 0.0f, ff.bot + 0.012f, ff.w * 0.95f, 0.012f);
            l.p = 8;
            l.off = b.off + 0.03f;
            l.walls = true;
            l.na = 16;
            l.nb = 2;
            patch(l);
        }
    }
    if (cx.on(kCarBumperR) && cx.style(kCarBumperR) % 10 >= kBumpOffRoad) steel_bumper(cx, false, fr, hrear);
    else if (cx.on(kCarBumperR))
    {
        const int v = cx.style(kCarBumperR) % 3;
        cx.use(kCarBumperR, kPaintM);
        PatchSpec b = spec(kRear, 0.0f, fr.bot + hrear * 0.27f, fr.w * 0.97f, hrear * 0.20f);
        b.p = 8;
        b.off = 0.020f + 0.010f * v;
        b.walls = true;
        b.na = 18;
        b.nb = 6;
        patch(b);
        set(kMesh, rgb(0, 0, 0), cx.hlp(kCarBumperR));
        for (int side = -1; side <= 1; side += 2)
        {
            PatchSpec q = spec(kRear, side * fr.w * 0.78f, fr.bot + hrear * 0.18f, fr.w * 0.10f, hrear * 0.06f);
            q.p = 4;
            q.off = b.off + 0.004f;
            q.na = 6;
            q.nb = 3;
            patch(q);
        }
        set(kTrimM, rgb(0, 0, 0), cx.hlp(kCarBumperR));
        PatchSpec c = spec(kRear, 0.0f, fr.bot + hrear * 0.08f, fr.w * (v == 2 ? 0.70f : 0.55f), hrear * 0.05f);
        c.p = 8;
        c.off = b.off + 0.004f;
        c.na = 10;
        c.nb = 2;
        patch(c);
    }
    // a splitter: a flat blade under the nose, following its outline
    if (cx.on(kCarSplitter))
    {
        const int sst = cx.style(kCarSplitter);
        const int v = sst % 3, trim = (sst / 3) % 4;
        cx.use(kCarSplitter, kGloss);
        const float y = ff.bot + 0.004f;
        constexpr int n = 14;
        const int base = g_mesh.nv;
        for (int k = 0; k <= n; ++k)
        {
            const float z = (-0.96f + 1.92f * k / n) * ff.w;
            float x = fx0;
            face_x(true, ff.bot + 0.03f, z, &x);
            const float ext = 0.04f + 0.045f * v + (cx.on(kCarBumperF) ? 0.03f : 0.0f);
            vert(v3(x + ext, y, z));
            vert(v3(x - 0.20f, y, z));
            vert(v3(x - 0.20f, y - 0.014f, z));
            vert(v3(x + ext, y - 0.014f, z));
        }
        for (int k = 0; k < n; ++k)
            for (int q = 0; q < 4; ++q) quad(base + 4 * k + q, base + 4 * k + (q + 1) % 4, base + 4 * (k + 1) + (q + 1) % 4, base + 4 * (k + 1) + q);
        for (int e = 0; e < 2; ++e)
        {
            const int r0 = base + 4 * (e ? n : 0);
            quad(r0, r0 + 1, r0 + 2, r0 + 3);
            const V3 a = g_mesh.p[r0], b = g_mesh.p[r0 + 1];
            if (trim == 1) rbox(v3((a.x + b.x) * 0.5f + 0.05f, y + 0.04f, a.z), v3(0.10f, 0.045f, 0.006f), 0.004f, 2);   // end plates
            if (trim == 3)
            {
                // the tips turn up round the corners
                const V3 ex = norm(v3(0.5f, 0.0f, a.z > 0.0f ? 1.0f : -1.0f)), ey = norm(v3(0.0f, 1.0f, a.z > 0.0f ? -0.5f : 0.5f));
                rbox(v3(a.x - 0.02f, y + 0.03f, a.z), ex, ey, cross(ex, ey), v3(0.07f, 0.006f, 0.04f), 0.004f, 2);
            }
        }
        if (trim == 2)
            for (int k = 0; k < 4; ++k)
            {
                // fins under the blade
                const float z = (-0.75f + 0.5f * k) * ff.w;
                float x = fx0;
                face_x(true, ff.bot + 0.03f, z, &x);
                rbox(v3(x - 0.02f, y - 0.03f, z), v3(0.09f, 0.025f, 0.004f), 0.003f, 2);
            }
    }
    // canards: dive planes standing out of the bumper's corners, rising towards the back
    if (cx.on(kCarCanards))
    {
        const int st = cx.style(kCarCanards);
        const int count = 1 + st % 2, angle = (st / 2) % 3, outline = (st / 6) % 4;
        static const float kSquare[][2] = {{-0.5f, 0.0f}, {0.5f, 0.0f}, {0.42f, 0.80f}, {-0.5f, 1.0f}};
        static const float kAngular[][2] = {{-0.5f, 0.0f}, {0.5f, 0.0f}, {0.5f, 0.18f}, {-0.15f, 1.0f}, {-0.5f, 1.0f}};
        static const float kCurved[][2] = {{-0.5f, 0.0f}, {0.5f, 0.0f}, {0.44f, 0.36f}, {0.24f, 0.70f}, {-0.05f, 0.93f}, {-0.5f, 1.0f}};
        cx.use(kCarCanards, kGloss);
        for (int side = -1; side <= 1; side += 2)
            for (int k = 0; k < count; ++k)
            {
                const float y = ff.bot + hfront * ((angle == 2 ? 0.40f : 0.24f) + 0.16f * k);
                const float z = side * ff.w * 0.90f;
                float x = fx0;
                face_x(true, y, z, &x);
                const float tilt = angle == 0 ? 0.12f : angle == 1 ? 0.30f : 0.46f;
                const V3 along = norm(v3(0.72f, -tilt, -side * 0.70f));   // round the corner, its front end lower
                const V3 out = norm(v3(0.60f, 0.0f, side * 0.80f));       // standing out of the corner
                const V3 o = v3(x - 0.035f, y, z + side * 0.012f);
                const float len = 0.18f - 0.03f * k, dep = 0.085f - 0.015f * k;
                if (outline == 0) plate(o, along, out, kSquare, 4, len, dep, 0.009f);
                else if (outline == 2) plate(o, along, out, kCurved, 6, len, dep, 0.009f);
                else plate(o, along, out, kAngular, 5, len, dep, 0.009f);
                if (outline == 3) plate(add(o, mul(out, dep * 0.96f)), along, v3(0, 1, 0), kSquare, 4, len * 0.75f, 0.04f, 0.007f);
            }
    }
    // side skirts between the arches
    if (cx.on(kCarSideSteps) && !cx.on(kCarSkirts)) side_steps(cx);
    if (cx.on(kCarSkirts))
    {
        const bool steps = false;
        const int st = cx.style(kCarSkirts);
        const int v = st % 3, wings = (st / 3) % 5, angular = (st / 15) % 2;
        cx.use(kCarSkirts, kTrimM);
        const float ra = arch_r();
        const float x0 = xof(s.af) - ra - 0.03f, x1 = xof(s.ar) + ra + 0.03f;
        static const float kTri[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
        static const float kFin[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.62f, 0.62f}, {0.22f, 0.92f}, {0.0f, 1.0f}};
        for (int side = -1; side <= 1; side += 2)
        {
            // the winglets, fins or blade the name gives, in carbon
            const float out = 0.025f + 0.015f * v;
            if (wings)
            {
                cx.use(kCarSkirts, kGloss);
                const V3 sd = v3(0, 0, static_cast<float>(side));
                for (int e = 0; e < (wings == 2 ? 2 : 1); ++e)
                {
                    if (wings == 4) break;
                    const float xe = e ? x1 + 0.01f : x0 - 0.01f;
                    const float ze = side * (side_z(xe, s.ride + 0.06f) + out);
                    if (wings == 3)
                    {
                        for (int k = 0; k < 3; ++k)
                        {
                            const float xf = lerpf(x0, x1, 0.18f + 0.16f * k);
                            const float zf = side * (side_z(xf, s.ride + 0.06f) + out * 0.9f);
                            plate(v3(xf, s.ride - 0.03f, zf), v3(0, 1, 0), sd, kFin, 5, 0.09f, 0.05f, 0.006f);
                        }
                        break;
                    }
                    const V3 along = v3(e ? 1.0f : -1.0f, 0, 0);
                    plate(v3(xe, s.ride - 0.02f, ze), along, sd, angular ? kTri : kFin, angular ? 3 : 5, 0.20f, 0.07f, 0.008f);
                }
                if (wings == 4)
                {
                    const float xm = (x0 + x1) * 0.5f;
                    rbox(v3(xm, s.ride - 0.05f - 0.02f * v, side * (side_z(xm, s.ride + 0.06f) + out + 0.015f)),
                         v3((x0 - x1) * 0.5f, 0.005f, 0.035f), 0.004f, 2);
                }
                cx.use(kCarSkirts, kTrimM);
            }
            constexpr int n = 12;
            const int base = g_mesh.nv;
            for (int k = 0; k <= n; ++k)
            {
                const float x = lerpf(x0, x1, static_cast<float>(k) / n);
                const float y = s.ride;
                const float z = side_z(x, y + 0.06f);
                if (steps)
                {
                    const float zo = z + 0.16f;
                    vert(v3(x, y - 0.03f, side * (z - 0.05f)));
                    vert(v3(x, y - 0.02f, side * zo));
                    vert(v3(x, y - 0.05f, side * zo));
                    vert(v3(x, y - 0.06f, side * (z - 0.05f)));
                }
                else
                {
                    vert(v3(x, y + 0.10f, side * (z - 0.002f)));
                    vert(v3(x, y + 0.02f, side * (z + out)));
                    vert(v3(x, y - 0.03f - 0.02f * v, side * (z + out * 0.8f)));
                    vert(v3(x, y - 0.03f - 0.02f * v, side * (z - 0.06f)));
                }
            }
            for (int k = 0; k < n; ++k)
                for (int q = 0; q < 4; ++q) quad(base + 4 * k + q, base + 4 * k + (q + 1) % 4, base + 4 * (k + 1) + (q + 1) % 4, base + 4 * (k + 1) + q);
            for (int e = 0; e < 2; ++e)
            {
                const int r0 = base + 4 * (e ? n : 0);
                quad(r0, r0 + 1, r0 + 2, r0 + 3);
            }
        }
    }
    // the rear wing
    if (cx.on(kCarSpoiler))
    {
        const int wst = cx.style(kCarSpoiler);
        const int v = wst % 6, size = (wst / 6) % 3, height = (wst / 18) % 3, swan = (wst / 54) % 2, carbon = (wst / 108) % 2;
        if (v == kWingRoof && !s.bed && !s.conv)
        {
            // on the roof's back edge, over the rear glass
            cx.use(kCarSpoiler, kPaintM);
            const float x = roof_back + 0.10f;
            const float y = top_y(x, 0.0f) - 0.012f;
            sweep_z(kFoil, kFoilN, x, y, -0.36f, 0.22f, 0.16f, -halfw(s.uc) * s.roofw * 0.92f, halfw(s.uc) * s.roofw * 0.92f);
        }
        else if (v == kWingDrag && !s.bed && !s.van)
        {
            // a flat blade standing up off the deck's edge (a clear one when the name says so)
            if (carbon) set(kGlass, rgb(0, 0, 0), cx.hlp(kCarSpoiler));
            else cx.use(kCarSpoiler, kPaintM);
            // the aggressive one is a wider blade, laid further back, between low side posts
            const float x = xof(0.972f);
            const float y = top_y(x, 0.0f);
            const V3 up = norm(v3(size == 2 ? -0.85f : -0.40f, 1.0f, 0.0f)), th = v3(up.y, -up.x, 0.0f);
            const float span = halfw(0.96f) * (size == 2 ? 0.95f : 0.90f), blade = size == 2 ? 0.10f : 0.08f;
            rbox(add(v3(x, y, 0.0f), mul(up, blade - 0.005f)), up, th, v3(0, 0, 1), v3(blade, 0.007f, span), 0.005f, 2);
            for (int side = -1; side <= 1; side += 2)
                rbox(add(v3(x + 0.04f, y, side * span), mul(up, 0.06f)), v3(0.08f, 0.06f, 0.006f), 0.004f, 2);
        }
        else if (s.bed || s.van || s.ud - s.uc < 0.15f)
        {
            // a lip over the tailgate or the hatch
            cx.use(kCarSpoiler, kPaintM);
            const float x = s.bed ? xof(0.965f) : roof_back + 0.08f;
            const float y = top_y(x, 0.0f) + (s.bed ? 0.01f : -0.012f);
            const float span = s.bed ? hw * 0.80f : halfw(s.uc) * s.roofw * 0.92f;
            sweep_z(kFoil, kFoilN, x, y, s.bed ? -0.26f : -0.34f, s.bed ? 0.35f : 0.24f, s.bed ? 0.10f : 0.14f, -span, span);
        }
        else if (v == 0)
        {
            // a ducktail lip on the deck's edge: small, or large and kicked up
            const float dk = 0.75f + 0.28f * size;
            cx.use(kCarSpoiler, carbon ? kCarbon : kPaintM);
            const float x = xof(0.965f);
            const float y = top_y(x + 0.12f, 0.0f);
            static const float kDuck[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.02f}, {0.0f, 0.55f}};
            sweep_z(kDuck, 4, x, y - 0.015f, 0.28f * dk, 0.14f * dk, 0.0f, -halfw(0.96f) * 0.88f, halfw(0.96f) * 0.88f);
        }
        else
        {
            const bool gt = v == kWingGT;
            const float grow = 0.82f + 0.18f * size;
            const float chord = (gt ? 0.30f : 0.24f) * grow;
            const float h = (height == 0 ? 0.07f : height == 2 ? 0.22f : 0.14f) + (gt ? 0.04f : 0.0f) - (v == kWingLow ? 0.04f : 0.0f);
            const float ux = 0.955f;
            const float x = xof(ux) + chord * 0.35f;
            const float deck = top_y(x - chord * 0.5f, 0.0f);
            const float y = deck + 0.02f + fmax_(h, 0.05f);
            const float span = fmin_(hw, halfw(ux) * 1.02f) * (gt ? 0.92f : 0.80f + 0.05f * size);
            const unsigned char wing_mat = carbon ? kCarbon : kPaintM;
            cx.use(kCarSpoiler, wing_mat);
            sweep_z(kFoil, kFoilN, x, y, -chord, -chord * 1.1f, -(0.12f + (gt ? 0.08f : 0.04f)), -span, span);
            // stands (swan necks hang it from above) and end plates
            cx.use(kCarSpoiler, kTrimM);
            for (int side = -1; side <= 1; side += 2)
            {
                const float zs = side * span * 0.55f;
                if (swan)
                {
                    const V3 pts[4] = {v3(x - chord * 0.75f, deck - 0.01f, zs), v3(x - chord * 0.95f, y + 0.05f, zs),
                                       v3(x - chord * 0.55f, y + 0.07f, zs), v3(x - chord * 0.45f, y + 0.015f, zs)};
                    tubes(pts, 4, 0.013f, 6);
                }
                else if (gt)
                {
                    const V3 pts[3] = {v3(x - chord * 0.55f, deck - 0.01f, zs), v3(x - chord * 0.2f, y - 0.06f, zs),
                                       v3(x - chord * 0.35f, y + 0.02f, zs)};
                    tubes(pts, 3, 0.014f, 6);
                }
                else rbox(v3(x - chord * 0.5f, (deck + y) * 0.5f, zs), v3(0.05f, (y - deck) * 0.5f + 0.01f, 0.010f), 0.008f, 2);
                cx.use(kCarSpoiler, wing_mat);
                const float plate_h = (gt ? 0.11f : 0.07f) + 0.015f * size;
                rbox(v3(x - chord * 0.5f, y + 0.02f, side * (span + 0.005f)), v3(chord * 0.62f, plate_h, 0.006f), 0.005f, 2);
                cx.use(kCarSpoiler, kTrimM);
            }
        }
    }
    if (cx.on(kCarRoofSpoiler))
    {
        cx.use(kCarRoofSpoiler, kPaintM);
        const float x = roof_back + 0.10f;
        const float y = top_y(x, 0.0f) - 0.012f;
        sweep_z(kFoil, kFoilN, x, y, -0.36f, 0.22f, 0.16f, -halfw(s.uc) * s.roofw * 0.92f, halfw(s.uc) * s.roofw * 0.92f);
    }
    // a diffuser: a raked floor with strakes
    if (cx.on(kCarDiffuser))
    {
        const int dst = cx.style(kCarDiffuser);
        const int fins = dst % 4, size = (dst / 4) % 3, winglets = (dst / 12) % 2;
        cx.use(kCarDiffuser, kTrimM);
        PatchSpec d = spec(kRear, 0.0f, fr.bot + hrear * (0.07f + 0.02f * size), fr.w * 0.70f, hrear * (0.05f + 0.025f * size));
        d.p = 8;
        d.off = 0.010f;
        d.walls = true;
        d.na = 14;
        d.nb = 3;
        patch(d);
        const int n = fins == 0 ? 0 : fins == 1 ? 4 : fins == 2 ? 6 : 2;
        const float fh = (fins == 3 ? 0.08f : 0.045f) + 0.012f * size;
        for (int k = 0; k < n; ++k)
        {
            const float z = (-1.0f + 2.0f * k / (n - 1)) * fr.w * (fins == 3 ? 0.35f : 0.58f);
            float x = rx0;
            face_x(false, fr.bot + 0.04f, z, &x);
            // standing on the underside and rising towards the back with it, inside the bumper's height
            const V3 ex = norm(v3(1.0f, -0.30f, 0.0f)), ey = v3(-ex.y, ex.x, 0);
            rbox(v3(x + 0.10f, fr.bot + fh * 0.55f + 0.02f, z), ex, ey, v3(0, 0, 1), v3(0.16f, fh, 0.005f), 0.004f, 2);
        }
        if (winglets)
            for (int side = -1; side <= 1; side += 2)
            {
                // small wings bolted on at its outer ends
                const float z = side * fr.w * 0.78f;
                float x = rx0;
                face_x(false, fr.bot + 0.06f, z, &x);
                const V3 ex = norm(v3(1.0f, -0.25f, 0.0f)), ey = v3(-ex.y, ex.x, 0);
                rbox(v3(x - 0.05f, fr.bot + 0.07f, z), ex, ey, v3(0, 0, 1), v3(0.07f, 0.005f, fr.w * 0.12f), 0.004f, 2);
            }
    }
    // the hood: a bulge, vents or a scoop
    if (cx.on(kCarBonnet))
    {
        const int v = cx.style(kCarBonnet) % 5;
        const float x0 = xof(s.nose / s.L + 0.04f), x1 = xof(s.ua - 0.02f);
        cx.use(kCarBonnet, v == kHoodCarbon ? kCarbon : kPaintM);
        PatchSpec b = spec(kTop, (x0 + x1) * 0.5f, 0.0f, (x0 - x1) * (v == kHoodCarbon ? 0.46f : 0.42f),
                           halfw(0.2f) * (v == kHoodVents ? 0.45f : v == kHoodCarbon ? 0.62f : 0.30f));
        b.p = 4;
        b.off = 0.004f;
        b.bulge = v == kHoodVents ? 0.015f : v == kHoodCarbon ? 0.006f : v == kHoodCowl ? 0.055f : 0.045f;
        b.na = 14;
        b.nb = 10;
        patch(b);
        if (v == 1)
        {
            for (int side = -1; side <= 1; side += 2)
            {
                set(kHole, rgb(0, 0, 0), cx.hlp(kCarBonnet));
                PatchSpec q = spec(kTop, (x0 + x1) * 0.5f + 0.05f, side * halfw(0.2f) * 0.26f, 0.16f, 0.09f);
                q.p = 8;
                q.off = 0.022f;
                q.na = 6;
                q.nb = 4;
                patch(q);
                cx.use(kCarBonnet, kPaintM);
                for (int k = 0; k < 5; ++k)
                {
                    PatchSpec sl = spec(kTop, (x0 + x1) * 0.5f + 0.05f - 0.14f + 0.07f * k, side * halfw(0.2f) * 0.26f, 0.01f, 0.09f);
                    sl.p = 8;
                    sl.off = 0.027f;
                    sl.walls = true;
                    sl.na = 2;
                    sl.nb = 4;
                    patch(sl);
                }
            }
        }
        if (v == kHoodCowl)
        {
            // a cowl: the raised middle opens towards the windscreen
            const float xm = x1 + (x0 - x1) * 0.10f;
            const float ym = top_y(xm, 0.0f) + 0.035f;
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarBonnet));
            rbox(v3(xm, ym - 0.012f, 0), v3(0.02f, 0.026f, halfw(0.2f) * 0.22f), 0.01f, 2);
        }
        if (v == 2)
        {
            // the scoop's mouth, facing forward
            const float xm = (x0 + x1) * 0.5f + (x0 - x1) * 0.18f;
            const float ym = top_y(xm, 0.0f) + 0.045f;
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarBonnet));
            rbox(v3(xm, ym - 0.012f, 0), v3(0.02f, 0.030f, halfw(0.2f) * 0.20f), 0.01f, 2);
        }
    }
    if (cx.on(kCarIntakes)) hood_intake(cx);
    else if (s.face == 2)
    {
        const int v = 1;
        const float grow = 0.8f;
        if (v == 0 || s.face >= 3)
        {
            // louvres on the hood over the front wheels
            for (int side = -1; side <= 1; side += 2)
            {
                const float xc = xof(s.af) - 0.05f, zc = side * halfw(s.af) * 0.66f;
                set(kHole, rgb(0, 0, 0), cx.hlp(kCarIntakes));
                PatchSpec q = spec(kTop, xc, zc, 0.14f, 0.10f);
                q.p = 8;
                q.off = 0.005f;
                q.na = 6;
                q.nb = 4;
                patch(q);
                cx.use(kCarIntakes, kTrimM);
                for (int k = 0; k < 5; ++k)
                {
                    PatchSpec sl = spec(kTop, xc - 0.11f + 0.055f * k, zc, 0.008f, 0.10f);
                    sl.p = 8;
                    sl.off = 0.012f;
                    sl.walls = true;
                    sl.na = 2;
                    sl.nb = 4;
                    patch(sl);
                }
            }
        }
        else
        {
            // side intakes ahead of the rear wheels (a supercar has them anyway: these are bigger)
            for (int side = -1; side <= 1; side += 2)
            {
                const int dir = side > 0 ? kSideP : kSideN;
                const float xc = xof(s.ar) + arch_r() + 0.22f, yc = lerpf(s.ride, belt_at(s.ar), 0.55f);
                cx.use(kCarIntakes, kPaintM);
                PatchSpec f = spec(dir, xc, yc, 0.24f * grow, 0.11f * grow);
                f.p = 4;
                f.skew = 0.05f;
                f.off = 0.012f;
                f.walls = true;
                f.na = 10;
                f.nb = 5;
                patch(f);
                set(kMesh, rgb(0, 0, 0), cx.hlp(kCarIntakes));
                f.ha -= 0.03f;
                f.hb -= 0.03f;
                f.off = 0.015f;
                f.walls = false;
                patch(f);
            }
        }
    }
    if (cx.on(kCarHoodCatches))
    {
        const bool latch = cx.style(kCarHoodCatches) % 2 == 1;
        for (int side = -1; side <= 1; side += 2)
        {
            const float x = xof(s.nose / s.L + 0.05f), z = side * halfw(0.05f) * 0.55f;
            const float y = top_y(x, z);
            if (latch)
            {
                // a flat lever latch on a plate
                cx.use(kCarHoodCatches, kTrimM);
                rbox(v3(x - 0.03f, y + 0.004f, z), v3(0.055f, 0.006f, 0.028f), 0.006f, 2);
                cx.use(kCarHoodCatches, kAlu);
                rbox(v3(x - 0.04f, y + 0.012f, z), v3(0.04f, 0.005f, 0.012f), 0.005f, 2);
                continue;
            }
            cx.use(kCarHoodCatches, kChrome);
            tube(v3(x, y - 0.005f, z), v3(x, y + 0.012f, z), 0.022f, 12);
            cx.use(kCarHoodCatches, kTrimM);
            tube(v3(x - 0.01f, y + 0.012f, z), v3(x - 0.09f, top_y(x - 0.09f, z) + 0.01f, z), 0.007f, 6);
        }
    }
    // exhaust tips
    {
        const bool fitted = cx.on(kCarExhaust);
        const int sv = fitted ? cx.style(kCarExhaust) : 0;
        int v = fitted ? sv % 11 : g_style.ex;
        const int tip = (sv / 11) % 4, big = (sv / 44) % 2, carbon = (sv / 88) % 2;
        const bool square = tip == 1, oval = tip == 2;
        const unsigned char tip_mat = carbon ? kCarbon : kChrome;
        const bool tall = s.bed || s.boxh > 0.0f || s.face >= 3;
        const bool hl = fitted && cx.hlp(kCarExhaust);
        if (v == kExUp && !tall) v = kExSide;   // a car's blast pipes run out along the sill
        // the open end of a tip, facing along d: dark, or a perforated insert
        auto mouth = [&](V3 c, V3 d, float r) {
            set(tip == 3 ? kMesh : kHole, rgb(0, 0, 0), hl);
            tube(sub(c, mul(d, 0.002f)), add(c, mul(d, 0.002f)), r, 14, true);
        };
        if (v == kExUp || v == kExSide)
        {
            cx.use(kCarExhaust, kChrome);
            if (v == kExUp)
            {
                // stacks standing in the front corners of the bed, past the roof, their tops cut on a slant facing back
                // (one on the right, or a pair)
                const float x = xof(s.ud) - 0.14f, yt = s.H + 0.14f;
                for (int side = -1; side <= 1; side += 2)
                {
                    if (!big && side < 0) continue;
                    const float z = side * (hw - 0.14f);
                    tube(v3(x, s.belt - 0.25f, z), v3(x, yt, z), 0.062f, 12, false);
                    tube(v3(x, yt, z), v3(x - 0.04f, yt + 0.06f, z), 0.062f, 12, false);
                    mouth(v3(x - 0.045f, yt + 0.062f, z), norm(v3(-1.0f, 0.8f, 0.0f)), 0.058f);
                    cx.use(kCarExhaust, kTrimM);
                    tube(v3(x + 0.01f, s.belt + 0.05f, z), v3(x + 0.07f, s.belt + 0.05f, z), 0.014f, 6);   // a bracket to the cab
                    cx.use(kCarExhaust, kChrome);
                }
            }
            else
            {
                // pipes out of the sill ahead of the rear wheel, on both sides
                const float x = xof(s.ar) + arch_r() + 0.10f, y = s.ride + 0.02f;
                for (int side = -1; side <= 1; side += 2)
                {
                    const float z = side_z(x, y + 0.06f);
                    for (int k = 0; k < 2; ++k)
                    {
                        const float xx = x + 0.11f * k;
                        cx.use(kCarExhaust, tip_mat);
                        if (square)
                        {
                            rbox(v3(xx, y, side * (z - 0.035f)), v3(0.046f, 0.032f, 0.065f), 0.008f, 3);
                            set(kHole, rgb(0, 0, 0), hl);
                            rbox(v3(xx, y, side * (z + 0.031f)), v3(0.036f, 0.023f, 0.002f), 0.004f, 2);
                            continue;
                        }
                        tube(v3(xx, y, side * (z - 0.10f)), v3(xx, y, side * (z + 0.03f)), 0.040f, 12, false);
                        mouth(v3(xx, y, side * (z + 0.027f)), v3(0, 0, static_cast<float>(side)), 0.032f);
                    }
                }
            }
            v = -1;
        }
        if (v >= kExCorner1 && v <= kExCorner3)
        {
            // tips at the back corners, pointing out to the sides
            const int n = v - kExCorner1 + 1;
            const float y = fr.bot + hrear * 0.08f, r = big ? 0.045f : 0.036f;
            for (int side = -1; side <= 1; side += 2)
                for (int k = 0; k < n; ++k)
                {
                    float x = rx0;
                    face_x(false, y, side * fr.w * 0.85f, &x);
                    const float xx = x + 0.14f + 0.095f * k, z = side * (hw - 0.02f);
                    cx.use(kCarExhaust, tip_mat);
                    if (square)
                    {
                        rbox(v3(xx, y, z - side * 0.03f), v3(r * 1.2f, r * 0.8f, 0.05f), 0.01f, 3);
                        set(kHole, rgb(0, 0, 0), hl);
                        rbox(v3(xx, y, z + side * 0.021f), v3(r * 0.95f, r * 0.6f, 0.002f), 0.004f, 2);
                        continue;
                    }
                    tube(v3(xx, y, z - side * 0.09f), v3(xx, y, z + side * 0.02f), r, 14, false);
                    mouth(v3(xx, y, z + side * 0.018f), v3(0, 0, static_cast<float>(side)), r * 0.8f);
                }
            v = -1;
        }
        int n = v < 0 ? 0 : 1;
        float zs[4] = {0, 0, 0, 0};
        float r = fitted ? (big ? 0.055f : 0.045f) : 0.032f;
        switch (v)
        {
        case kExSame: n = 2; zs[0] = fr.w * 0.50f; zs[1] = fr.w * 0.62f; break;
        case kExSplit: n = 2; zs[0] = -fr.w * 0.60f; zs[1] = fr.w * 0.60f; r += 0.005f; break;
        case kExQuad: n = 4; zs[0] = -fr.w * 0.66f; zs[1] = -fr.w * 0.54f; zs[2] = fr.w * 0.54f; zs[3] = fr.w * 0.66f; break;
        case kExCentre: n = 2; zs[0] = -0.06f; zs[1] = 0.06f; r += 0.005f; break;
        case 11: n = 4; zs[0] = -0.22f; zs[1] = -0.11f; zs[2] = 0.11f; zs[3] = 0.22f; r += 0.006f; break;
        case kExDown: zs[0] = fr.w * 0.50f; break;
        default: zs[0] = fr.w * 0.55f; break;
        }
        if (v < 0) n = 0;
        const float y = fr.bot + hrear * 0.10f;
        for (int k = 0; k < n; ++k)
        {
            float x = rx0;
            face_x(false, y, zs[k], &x);
            if (fitted) cx.use(kCarExhaust, tip_mat);
            else set(kChrome, rgb(0, 0, 0), false);
            if (v == kExDown)
            {
                tube(v3(x + 0.10f, y, zs[k]), v3(x + 0.02f, y - 0.06f, zs[k]), r, 12, false);
                continue;
            }
            if (square || oval)
            {
                // a box tip, or an oval one (a rounded box as wide as two round tips)
                const float hz = oval ? r * 1.6f : r * 1.25f, hy = oval ? r * 0.8f : r * 0.85f;
                rbox(v3(x + 0.02f, y, zs[k]), v3(0.06f, hy, hz), oval ? hy * 0.95f : 0.010f, 3);
                set(kHole, rgb(0, 0, 0), hl);
                rbox(v3(x - 0.039f, y, zs[k]), v3(0.004f, hy * 0.75f, hz * 0.82f), oval ? hy * 0.7f : 0.004f, 2);
                continue;
            }
            tube(v3(x + 0.08f, y, zs[k]), v3(x - 0.035f, y, zs[k]), r, 16, false);
            mouth(v3(x - 0.032f, y, zs[k]), v3(-1, 0, 0), r * 0.80f);
        }
    }
    // a bull bar
    if (cx.on(kCarBullbar))
    {
        const int bv = cx.style(kCarBullbar) % 4;
        cx.use(kCarBullbar, kTrimM);
        const float x = fx0 + 0.16f;
        const float y0 = ff.bot + 0.04f, y1 = ff.bot + hfront * 0.80f;
        const float zo = ff.w * 0.50f;
        if (bv >= 2)
        {
            // a cut-out steel plate bar: a frame plate with holes through it, on two legs
            rbox(v3(x, (y0 + y1) * 0.5f + 0.04f, 0), v3(0.012f, (y1 - y0) * 0.5f - 0.02f, zo), 0.03f, 3);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarBullbar));
            const int rows = bv == 3 ? 3 : 2, cols = bv == 3 ? 5 : 3;
            for (int i = 0; i < rows; ++i)
                for (int j = 0; j < cols; ++j)
                {
                    const float yy = lerpf(y0 + 0.10f, y1 - 0.04f, (i + 0.5f) / rows);
                    const float zz = (-1.0f + 2.0f * (j + 0.5f) / cols) * zo * 0.82f;
                    const float hz = zo * (bv == 3 ? 0.11f : 0.20f + 0.06f * (j % 2)), hy = (y1 - y0) / rows * (bv == 3 ? 0.28f : 0.32f);
                    rbox(v3(x + 0.013f, yy, zz), v3(0.002f, hy, hz), fmin_(hy, hz) * 0.8f, 2);
                }
            cx.use(kCarBullbar, kTrimM);
            for (int side = -1; side <= 1; side += 2) rbox(v3(x - 0.08f, y0 + 0.02f, side * zo * 0.6f), v3(0.08f, 0.03f, 0.03f), 0.01f, 2);
        }
        else
        {
        const V3 hoop[6] = {v3(x - 0.10f, y0, -zo), v3(x, y0 + 0.08f, -zo), v3(x, y1, -zo * 0.85f), v3(x, y1, zo * 0.85f),
                            v3(x, y0 + 0.08f, zo), v3(x - 0.10f, y0, zo)};
        tubes(hoop, 6, 0.030f, 10);
        tube(v3(x, ff.bot + hfront * 0.36f, -zo), v3(x, ff.bot + hfront * 0.36f, zo), 0.024f, 10);
        for (int side = -1; side <= 1; side += 2)
            tube(v3(x, y0 + 0.10f, side * zo * 0.30f), v3(x, y1, side * zo * 0.30f), 0.020f, 8);
        if (bv == 1) tube(v3(x, ff.bot + hfront * 0.58f, -zo * 0.9f), v3(x, ff.bot + hfront * 0.58f, zo * 0.9f), 0.020f, 10);
        }
    }
    if (cx.on(kCarSkidplate))
    {
        const int st = cx.style(kCarSkidplate);
        const int longp = st % 2, angled = (st / 2) % 2, cut = (st / 4) % 4, heavy = (st / 16) % 2;
        const V3 ex = norm(v3(1.0f, angled ? 0.62f : 0.38f, 0.0f)), ey = v3(-ex.y, ex.x, 0), ez = v3(0, 0, 1);
        const float len = longp ? 0.30f : 0.19f, th = heavy ? 0.013f : 0.008f, wz = ff.w * 0.55f;
        const V3 c = v3(fx0 - 0.02f - (longp ? 0.10f : 0.0f), ff.bot + 0.03f - (longp ? 0.04f : 0.0f), 0);
        cx.use(kCarSkidplate, kTrimM);
        rbox(c, ex, ey, ez, v3(len, th, wz), 0.006f, 3);
        // its cut-outs: rows of circles, horizontal slots, or both
        if (cut)
        {
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSkidplate));
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 5; ++j)
                {
                    const float a = (-0.55f + 0.55f * i) * len, b = (-0.70f + 0.35f * j) * wz;
                    const bool slot = cut == 2 || (cut == 3 && (i + j) % 2);
                    const V3 h = slot ? v3(0.018f, 0.0015f, wz * 0.13f) : v3(0.022f, 0.0015f, 0.022f);
                    if (slot && j % 2) continue;
                    rbox(add(add(add(c, mul(ex, a)), mul(ey, th + 0.001f)), mul(ez, b)), ex, ey, ez, h, slot ? 0.016f : 0.021f, 2);
                }
        }
        if (heavy)
        {
            set(kChrome, rgb(0, 0, 0), cx.hlp(kCarSkidplate));
            for (int i = -1; i <= 1; i += 2)
                for (int j = -1; j <= 1; j += 2)
                    ball(add(add(add(c, mul(ex, i * len * 0.85f)), mul(ey, th)), mul(ez, j * wz * 0.9f)), v3(0.012f, 0.008f, 0.012f), 3, 6);
        }
    }
    // a snorkel up the A pillar
    if (cx.on(kCarSnorkel))
    {
        cx.use(kCarSnorkel, kTrimM);
        const float side = 1.0f;
        const float xa = xof(s.ua);
        const float zb = side_z(xa + 0.20f, belt_at(s.ua) - 0.10f) + 0.045f;
        const float zt = halfw(s.ub) * s.roofw + 0.06f;
        V3 pts[4] = {v3(xa + 0.22f, belt_at(s.ua) - 0.20f, side * zb), v3(xa + 0.05f, belt_at(s.ua) + 0.02f, side * zb),
                           v3(xof(s.ub) + 0.08f, s.H - 0.08f, side * zt), v3(xof(s.ub) + 0.10f, s.H + 0.04f, side * zt)};
        const int st = cx.style(kCarSnorkel);
        const int cap = st % 5;
        if (st / 5 % 2) pts[3].y += 0.12f;
        tubes(pts, 4, 0.042f, 10);
        const V3 top = pts[3];
        switch (cap)
        {
        case kSnFlat:   // a flat cap over the open top
            tube(add(top, v3(0, 0.01f, 0)), add(top, v3(0, 0.03f, 0)), 0.046f, 12);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSnorkel));
            tube(add(top, v3(0, 0.03f, 0)), add(top, v3(0, 0.05f, 0)), 0.040f, 12);
            cx.use(kCarSnorkel, kTrimM);
            tube(add(top, v3(0, 0.05f, 0)), add(top, v3(0, 0.062f, 0)), 0.066f, 12);
            break;
        case kSnDome:   // a vented dome
            tube(add(top, v3(0, 0.0f, 0)), add(top, v3(0, 0.03f, 0)), 0.044f, 12);
            ball(add(top, v3(0, 0.045f, 0)), v3(0.07f, 0.045f, 0.07f), 6, 12);
            break;
        case kSnPeriscope:   // up, then bent forward like a periscope
        {
            const V3 bend = add(top, v3(0, 0.08f, 0));
            tube(top, bend, 0.042f, 10);
            tube(bend, add(bend, v3(0.14f, 0.0f, 0)), 0.046f, 10);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSnorkel));
            tube(add(bend, v3(0.138f, 0, 0)), add(bend, v3(0.142f, 0, 0)), 0.038f, 10);
            break;
        }
        case kSnBox:
            rbox(add(top, v3(0.04f, 0.04f, 0)), v3(0.07f, 0.055f, 0.06f), 0.008f, 2);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSnorkel));
            rbox(add(top, v3(0.111f, 0.04f, 0)), v3(0.003f, 0.04f, 0.045f), 0.002f, 2);
            break;
        default:   // a ram head facing forward
            rbox(add(top, v3(0.05f, 0.03f, 0)), v3(0.08f, 0.05f, 0.055f), 0.03f, 3);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarSnorkel));
            rbox(add(top, v3(0.13f, 0.03f, 0)), v3(0.004f, 0.035f, 0.040f), 0.002f, 2);
            break;
        }
    }
    // wide arches bolted over the wheels
    if (cx.on(kCarWings))
    {
        cx.use(kCarWings, cx.var(kCarWings, 2) ? kTrimM : kPaintM);
        const float ra = arch_r() + 0.015f;
        for (int a = 0; a < 2; ++a)
            for (int side = -1; side <= 1; side += 2)
            {
                const float xa = xof(a ? s.ar : s.af);
                constexpr int n = 16;
                const int base = g_mesh.nv;
                for (int k = 0; k <= n; ++k)
                {
                    const float ang = kPi * (0.02f + 0.96f * k / n);
                    const float x = xa + fcos(ang) * ra, y = s.R + 0.012f + fsin(ang) * ra;
                    const float z = side_z(x, fmax_(y, s.ride + 0.03f) + 0.03f);
                    const float zz = z < 0.0f ? hw : z;
                    const V3 rd = v3(fcos(ang), fsin(ang), 0);
                    const V3 c = v3(x, y, side * zz);
                    vert(add(c, mul(rd, 0.10f)));
                    vert(add(add(c, mul(rd, 0.06f)), v3(0, 0, side * 0.055f)));
                    vert(add(add(c, mul(rd, -0.005f)), v3(0, 0, side * 0.060f)));
                    vert(add(add(c, mul(rd, -0.005f)), v3(0, 0, side * -0.01f)));
                }
                for (int k = 0; k < n; ++k)
                    for (int q = 0; q < 3; ++q) quad(base + 4 * k + q, base + 4 * k + q + 1, base + 4 * (k + 1) + q + 1, base + 4 * (k + 1) + q);
                // bolts
                set(kChrome, rgb(0, 0, 0), cx.hlp(kCarWings));
                for (int k = 1; k < 6; ++k)
                {
                    const float ang = kPi * k / 6.0f;
                    const float x = xa + fcos(ang) * (ra + 0.035f), y = s.R + 0.012f + fsin(ang) * (ra + 0.035f);
                    const float z = side_z(x, fmax_(y, s.ride + 0.03f) + 0.03f);
                    ball(v3(x, y, side * ((z < 0.0f ? hw : z) + 0.045f)), v3(0.008f, 0.008f, 0.006f), 3, 6);
                }
                cx.use(kCarWings, cx.var(kCarWings, 2) ? kTrimM : kPaintM);
            }
    }
    // the roof panel
    if (cx.on(kCarRoof))
    {
        const int v = cx.style(kCarRoof) % 6;
        cx.use(kCarRoof, v == kRoofCarbon ? kCarbon : v == kRoofGloss ? kGloss : v == kRoofVinyl ? kTrimM : v == kRoofGlass ? kGloss
                                                                                                              : kPaintM);
        const bool glass = v == kRoofGlass;
        PatchSpec r = spec(kTop, glass ? roof_mid + roof_len * 0.25f : roof_mid, 0.0f, roof_len * (glass ? 0.55f : 0.92f),
                           halfw(0.5f) * s.roofw * (glass ? 0.62f : 0.82f));
        r.p = 8;
        r.off = 0.004f;
        r.na = 12;
        r.nb = 8;
        r.uvs = 1.0f;
        if (v != kRoofOpen && !s.conv) patch(r);
    }
    if (cx.on(kCarRoofRack))
    {
        const int st = cx.style(kCarRoofRack);
        const int kind = st % 5, look = (st / 5) % 4;   // look: 0 black, 1 round piped tubes, 2 rugged, 3 a low flat platform
        const bool hl = cx.hlp(kCarRoofRack);
        const float zr = halfw(0.5f) * s.roofw * 0.80f;
        const float xa = roof_mid + roof_len * 0.92f, xb = roof_mid - roof_len * 0.92f;
        const float yr = s.H + 0.055f;
        auto tube_mat = [&]() { cx.use(kCarRoofRack, look == 1 ? kChrome : kTrimM); };
        // a bar along the car (x0..x1) or across it (z0..z1): a round tube, or a flat section
        auto bar_x = [&](float x0, float x1, float y, float z, float r) {
            if (look == 1) tube(v3(x0, y, z), v3(x1, y, z), r, 8);
            else rbox(v3((x0 + x1) * 0.5f, y, z), v3(fabsf_(x0 - x1) * 0.5f, r, r * 1.3f), r * 0.5f, 2);
        };
        auto bar_z = [&](float x, float y, float z0, float z1, float r) {
            if (look == 1) tube(v3(x, y, z0), v3(x, y, z1), r, 8);
            else rbox(v3(x, y, (z0 + z1) * 0.5f), v3(r * 1.6f, r, fabsf_(z1 - z0) * 0.5f), r * 0.5f, 2);
        };
        tube_mat();
        if (kind == kRackRails || kind == kRackFull)
            for (int side = -1; side <= 1; side += 2)
            {
                // rails along the roof's edges, on feet
                bar_x(xa, xb, yr - 0.01f, side * zr, 0.018f);
                for (int k = 0; k < 3; ++k) rbox(v3(lerpf(xa, xb, 0.05f + 0.45f * k), s.H + 0.02f, side * zr), v3(0.03f, 0.03f, 0.02f), 0.01f, 2);
            }
        if (kind == kRackBars || kind == kRackBox || kind == kRackPlanks)
            for (int k = -1; k <= 1; k += 2)
            {
                // two bars across on towers at the roof's edges
                const float x = roof_mid + k * roof_len * 0.50f;
                bar_z(x, yr + 0.015f, -zr - 0.04f, zr + 0.04f, 0.016f);
                for (int side = -1; side <= 1; side += 2) rbox(v3(x, s.H + 0.03f, side * zr), v3(0.035f, 0.035f, 0.025f), 0.01f, 2);
            }
        if (kind == kRackFull && look == 3)
        {
            // a low flat platform of black slats over the whole roof, a wind deflector at its front
            const float xf = lerpf(xa, xb, 0.0f), xr = lerpf(xa, xb, 1.0f), zf = zr * 1.02f, yp = yr + 0.01f;
            for (int side = -1; side <= 1; side += 2) bar_x(xf, xr, yp, side * zf, 0.016f);
            bar_z(xf, yp, -zf, zf, 0.016f);
            bar_z(xr, yp, -zf, zf, 0.016f);
            for (int k = 1; k < 9; ++k) bar_z(lerpf(xf, xr, k / 9.0f), yp, -zf, zf, 0.011f);
            const V3 ex = norm(v3(0.5f, 0.86f, 0.0f)), ey = v3(-ex.y, ex.x, 0);
            rbox(v3(xf + 0.02f, yp + 0.02f, 0), ex, ey, v3(0, 0, 1), v3(0.04f, 0.005f, zf * 0.9f), 0.004f, 2);
        }
        else if (kind == kRackFull)
        {
            // a basket: a frame round the roof with slats across, a deflector at the front
            const float yf = yr + 0.06f, xf = lerpf(xa, xb, 0.04f), xr = lerpf(xa, xb, 0.96f), zf = zr * 0.95f;
            for (int side = -1; side <= 1; side += 2)
            {
                bar_x(xf, xr, yf, side * zf, 0.016f);
                for (int k = 0; k < 4; ++k) tube(v3(lerpf(xf, xr, k / 3.0f), yr, side * zr), v3(lerpf(xf, xr, k / 3.0f), yf, side * zf), 0.010f, 6);
                if (look == 2) bar_x(xf, xr, yf + 0.06f, side * zf, 0.014f);   // a rugged one: a second rail higher
            }
            bar_z(xf, yf, -zf, zf, 0.016f);
            bar_z(xr, yf, -zf, zf, 0.016f);
            for (int k = 1; k < 5; ++k) bar_z(lerpf(xf, xr, k / 5.0f), yr + 0.01f, -zf, zf, 0.010f);
            if (look != 1)
            {
                cx.use(kCarRoofRack, kTrimM);
                const V3 ex = norm(v3(0.6f, 0.8f, 0.0f)), ey = v3(-ex.y, ex.x, 0);
                rbox(v3(xf + 0.03f, yf - 0.01f, 0), ex, ey, v3(0, 0, 1), v3(0.05f, 0.005f, zf), 0.004f, 2);
            }
            if (look == 2)
            {
                set(kMesh, rgb(0, 0, 0), hl);
                rbox(v3((xf + xr) * 0.5f, yr + 0.002f, 0), v3((xf - xr) * 0.5f, 0.003f, zf), 0.003f, 2);
            }
        }
        if (kind == kRackPlanks)
        {
            // wooden planks along the bars
            set(kColour, rgb(122, 86, 54), hl);
            for (int k = 0; k < 4; ++k)
            {
                const float z = (-0.75f + 0.5f * k) * zr;
                rbox(v3(roof_mid, yr + 0.045f, z), v3(roof_len * 0.75f, 0.012f, zr * 0.2f), 0.004f, 2);
            }
        }
        if (kind == kRackBox)
        {
            cx.use(kCarRoofRack, kGloss);
            rbox(v3(roof_mid, yr + 0.11f, 0), v3(roof_len * 0.75f, look == 0 ? 0.075f : 0.09f, zr * 0.70f), 0.06f, 5);
        }
    }
    if (cx.on(kCarRoofLights))
    {
        const int st = cx.style(kCarRoofLights);
        const int kind = st % 3, size = (st / 3) % 4, count = (st / 12) % 8, thin = (st / 96) % 2;
        const bool hl = cx.hlp(kCarRoofLights);
        cx.use(kCarRoofLights, kTrimM);
        const float x = roof_front - 0.08f, y = s.H + 0.08f;
        static const float kBarW[4] = {0.30f, 0.45f, 0.70f, 0.92f};
        const float zr = halfw(0.5f) * s.roofw * (kind == 0 ? kBarW[size] * (count == 2 ? 0.48f : 1.0f) : 0.80f);
        if (kind == 1)
        {
            // spotlights on a bar: classic chrome, small swivel pods, rugged square pods, or chrome with a black cap
            const int n = count < 1 ? 2 : count;
            const float zb = halfw(0.5f) * s.roofw * 0.80f;
            for (int side = -1; side <= 1; side += 2)
                rbox(v3(x - 0.02f, s.H + 0.03f, side * zb * 0.9f), v3(0.03f, 0.04f, 0.015f), 0.01f, 2);
            tube(v3(x, y - 0.03f, -zb), v3(x, y - 0.03f, zb), 0.014f, 8);
            for (int k = 0; k < n; ++k)
            {
                const float z = n == 1 ? 0.0f : (-1.0f + 2.0f * k / (n - 1)) * zb * 0.85f;
                // the lamps are as big as the bar's spacing allows, like the shops' big round spots
                const float room = n == 1 ? 0.12f : zb * 0.85f / (n - 1) * 0.46f;
                const float rr = fmin_(room, size == 1 ? 0.085f : size == 2 ? 0.075f : 0.115f);
                const float yl = y - 0.01f + rr;
                cx.use(kCarRoofLights, kTrimM);
                tube(v3(x, y - 0.03f, z), v3(x, yl - rr * 0.7f, z), 0.010f, 6);   // the stem
                if (size == 2)
                {
                    // rugged: square pods
                    rbox(v3(x - 0.03f, yl, z), v3(0.045f, rr, rr), 0.012f, 3);
                    set(kLight, rgb(255, 250, 230), hl);
                    rbox(v3(x + 0.016f, yl, z), v3(0.003f, rr * 0.78f, rr * 0.78f), 0.008f, 2);
                    continue;
                }
                // a round can facing forward: black for swivel pods, chrome for the classics (amber-tinted glass)
                cx.use(kCarRoofLights, size == 1 ? kTrimM : kChrome);
                tube(v3(x - 0.07f, yl, z), v3(x, yl, z), rr, 14);
                ball(v3(x - 0.07f, yl, z), v3(0.03f, rr * 0.9f, rr * 0.9f), 4, 14);
                set(kLight, size == 1 ? rgb(255, 252, 240) : rgb(255, 214, 150), hl);
                tube(v3(x, yl, z), v3(x + 0.006f, yl, z), rr * 0.84f, 14);
                if (size == 3)
                {
                    cx.use(kCarRoofLights, kTrimM);
                    rbox(v3(x + 0.01f, yl + rr * 0.45f, z), v3(0.006f, rr * 0.35f, rr * 0.8f), 0.004f, 2);
                }
            }
        }
        else if (kind == 2)
        {
            // an emergency bar in red and blue sections
            const int n = count < 3 ? 3 : count;
            for (int side = -1; side <= 1; side += 2)
                rbox(v3(x - 0.02f, s.H + 0.03f, side * zr * 0.9f), v3(0.03f, 0.04f, 0.015f), 0.01f, 2);
            rbox(v3(x, y, 0), v3(0.12f, 0.045f, zr), 0.02f, 3);
            for (int k = 0; k < n; ++k)
            {
                const float z0 = -zr + 2.0f * zr * k / n, z1 = -zr + 2.0f * zr * (k + 1) / n;
                set(kLight, k == n / 2 && n % 2 ? rgb(240, 240, 240) : (k < n / 2 ? rgb(230, 30, 30) : rgb(40, 80, 240)), hl);
                rbox(v3(x, y + 0.01f, (z0 + z1) * 0.5f), v3(0.118f, 0.036f, (z1 - z0) * 0.46f), 0.018f, 3);
            }
        }
        else
        {
            // LED bars, one or two side by side, slim when the name says thin
            const int bars = count == 2 ? 2 : 1;
            const float bh = thin ? 0.026f : 0.045f;
            for (int b = 0; b < bars; ++b)
            {
                const float zc = bars == 2 ? (b ? 1.0f : -1.0f) * (zr + 0.03f) : 0.0f;
                cx.use(kCarRoofLights, kTrimM);
                for (int side = -1; side <= 1; side += 2)
                    rbox(v3(x - 0.02f, s.H + 0.03f, zc + side * zr * 0.9f), v3(0.03f, 0.04f, 0.015f), 0.01f, 2);
                rbox(v3(x, y, zc), v3(0.05f, bh, zr), 0.015f, 3);
                const int n = 1 + size;
                for (int k = -n; k <= n; ++k)
                {
                    set(kChrome, rgb(0, 0, 0), hl);
                    rbox(v3(x + 0.048f, y, zc + k * zr * 0.86f / n), v3(0.006f, bh * 0.72f, zr * 0.36f / n), 0.004f, 2);
                    set(kLight, rgb(255, 250, 230), hl);
                    rbox(v3(x + 0.054f, y, zc + k * zr * 0.86f / n), v3(0.004f, bh * 0.5f, zr * 0.28f / n), 0.004f, 2);
                }
            }
        }
    }
    if (cx.on(kCarRoofScoop))
    {
        const int st = cx.style(kCarRoofScoop);
        const int len = st % 3, height = (st / 3) % 3, twin = (st / 9) % 2, outline = (st / 18) % 3;
        const float sl = 0.28f + 0.14f * len, sh = 0.040f + 0.022f * height, wz = twin ? 0.075f : 0.15f;
        // side views, the opening at the front (x = 1)
        static const float kRound[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.82f}, {0.9f, 1.0f}, {0.55f, 0.86f}, {0.0f, 0.08f}};
        static const float kSquareP[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.78f, 1.0f}, {0.0f, 0.18f}};
        static const float kRaked[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.86f, 1.0f}, {0.62f, 0.98f}, {0.0f, 0.10f}};
        const float xf = roof_front - 0.06f;
        for (int k = 0; k < (twin ? 2 : 1); ++k)
        {
            const float zc = twin ? (k ? 0.13f : -0.13f) : 0.0f;
            const float yb = top_y(xf - sl * 0.5f, zc) - 0.006f;
            cx.use(kCarRoofScoop, kPaintM);
            if (outline == 1) sweep_z(kSquareP, 5, xf - sl, yb, sl, sh, 0.0f, zc - wz, zc + wz);
            else if (outline == 2) sweep_z(kRaked, 5, xf - sl, yb, sl, sh, 0.0f, zc - wz, zc + wz);
            else sweep_z(kRound, 6, xf - sl, yb, sl, sh, 0.0f, zc - wz, zc + wz);
            set(kHole, rgb(0, 0, 0), cx.hlp(kCarRoofScoop));
            const float xo = outline == 2 ? xf - sl * 0.07f : xf;
            rbox(v3(xo + 0.002f, yb + sh * 0.5f, zc), v3(0.004f, sh * 0.34f, wz * 0.78f), 0.004f, 2);
        }
    }
    if (cx.on(kCarAerial))
    {
        const int st = cx.style(kCarAerial);
        const int kind = st % 3, tip = (st / 3) % 4, twin = (st / 12) % 2, len = (st / 24) % 3, sprung = (st / 72) % 2;
        cx.use(kCarAerial, kGloss);
        if (kind == 2 && !s.bed && !s.conv)
        {
            // a shark fin at the back of the roof
            static const float kFin[][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.78f, 0.55f}, {0.60f, 0.62f}, {0.40f, 0.30f}};
            sweep_z(kFin, 5, roof_back + 0.20f, s.H - 0.005f, -0.20f, 0.11f, 0.0f, -0.025f, 0.025f);
        }
        else
        {
            for (int k = 0; k < (twin ? 2 : 1); ++k)
            {
                const float x = xof(0.93f), z = (k ? 1.0f : -1.0f) * halfw(0.93f) * 0.80f;
                const float y = top_y(x, z);
                const float h = kind == 1 ? 0.10f : len == 0 ? 0.35f : len == 2 ? 1.05f : 0.70f;
                const V3 top = v3(x - h * 0.11f, y + h, z);
                cx.use(kCarAerial, kTrimM);
                ball(v3(x, y, z), v3(0.016f, 0.012f, 0.016f), 4, 8);
                if (sprung)
                {
                    // a coiled spring at its foot
                    cx.use(kCarAerial, kChrome);
                    tube(v3(x, y, z), v3(x - 0.007f, y + 0.07f, z), 0.013f, 8);
                    cx.use(kCarAerial, kTrimM);
                }
                tube(v3(x, y, z), top, kind == 1 ? 0.014f : 0.005f, 6);
                if (tip == 3)
                {
                    set(kColour, rgb(235, 235, 235), cx.hlp(kCarAerial));
                    rbox(top, v3(0.02f, 0.02f, 0.02f), 0.004f, 2);
                }
                else if (tip)
                {
                    set(kColour, rgb(230, 60, 40), cx.hlp(kCarAerial));
                    const float br = tip == 2 ? 0.035f : 0.022f;
                    ball(top, v3(br, br, br), 5, 10);
                }
            }
        }
    }
    if (cx.on(kCarTowing)) towing(cx, ff, fr, fx0, rx0, hfront);
    if (cx.on(kCarBed) && s.bed)
    {
        const int v = cx.style(kCarBed) % 4;
        const float bx0 = xof(s.ud + 0.02f), bx1 = xof(0.98f);
        const float ry = top_edge(0.75f);
        const float bw = halfw(0.75f) * 0.86f;
        if (v == kBedCamper)
        {
            // a cap over the bed up to the roof, glass along its sides and back
            const float top = s.H - 0.03f, hx = (bx0 - bx1) * 0.5f, cxm = (bx0 + bx1) * 0.5f;
            cx.use(kCarBed, kPaintM);
            rbox(v3(cxm, (ry + top) * 0.5f, 0), v3(hx, (top - ry) * 0.5f, bw + 0.03f), 0.05f, 4);
            set(kGloss, rgb(0, 0, 0), cx.hlp(kCarBed));
            for (int side = -1; side <= 1; side += 2)
                rbox(v3(cxm, ry + (top - ry) * 0.58f, side * (bw + 0.034f)), v3(hx * 0.82f, (top - ry) * 0.26f, 0.004f), 0.02f, 2);
            rbox(v3(bx1 - 0.002f, ry + (top - ry) * 0.58f, 0), v3(0.004f, (top - ry) * 0.26f, bw * 0.8f), 0.02f, 2);
        }
        else if (v == kBedRack)
        {
            // a frame of posts and rails over the bed
            cx.use(kCarBed, kTrimM);
            const float top = s.H + 0.02f;
            for (int side = -1; side <= 1; side += 2)
            {
                for (int k = 0; k < 3; ++k)
                {
                    const float x = lerpf(bx0, bx1, 0.04f + 0.46f * k);
                    tube(v3(x, ry, side * bw), v3(x, top, side * bw), 0.02f, 8);
                }
                tube(v3(bx0, top, side * bw), v3(bx1, top, side * bw), 0.022f, 8);
            }
            for (int k = 0; k < 3; ++k)
            {
                const float x = lerpf(bx0, bx1, 0.04f + 0.46f * k);
                tube(v3(x, top, -bw), v3(x, top, bw), 0.02f, 8);
            }
        }
        else if (v == kBedCage)
        {
            // a cage standing in the bed: a hoop behind the cab up to the roof, then (slanted) braces down to the bed walls,
            // or (wall mounted) rails running back along the walls on one or more legs; reinforced ones cross the hoop
            const int look = cx.style(kCarBed) / 4 % 3, reinf = cx.style(kCarBed) / 12 % 2, alu = cx.style(kCarBed) / 24 % 2;
            cx.use(kCarBed, alu ? kAlu : kTrimM);
            const float x = bx0 - 0.08f, top = s.H + 0.04f, zb = bw * 0.94f, zt = bw * 0.84f;
            const V3 hoop[4] = {v3(x, ry, -zb), v3(x, top, -zt), v3(x, top, zt), v3(x, ry, zb)};
            tubes(hoop, 4, 0.032f, 10);
            tube(v3(x, lerpf(ry, top, 0.55f), -zb * 0.97f), v3(x, lerpf(ry, top, 0.55f), zb * 0.97f), 0.024f, 8);
            if (reinf) tube(v3(x, ry + 0.02f, -zb), v3(x, top, zt), 0.024f, 8);
            for (int side = -1; side <= 1; side += 2)
            {
                if (look == 0)
                    tube(v3(x, top - 0.02f, side * zt), v3(lerpf(bx0, bx1, 0.55f), ry, side * zb), 0.028f, 8);
                else
                {
                    const float xe = lerpf(bx0, bx1, look == 2 ? 0.80f : 0.60f), yr = lerpf(ry, top, 0.55f);
                    tube(v3(x, yr, side * zb * 0.97f), v3(xe, yr, side * zb), 0.026f, 8);
                    tube(v3(xe, yr, side * zb), v3(xe, ry, side * zb), 0.026f, 8);
                    if (look == 2) tube(v3(lerpf(bx0, bx1, 0.42f), yr, side * zb), v3(lerpf(bx0, bx1, 0.42f), ry, side * zb), 0.024f, 8);
                }
            }
        }
        else
        {
            cx.use(kCarBed, kTrimM);
            rbox(v3((bx0 + bx1) * 0.5f, ry + 0.012f, 0), v3((bx0 - bx1) * 0.5f, 0.014f, bw + 0.02f), 0.01f, 3);
        }
    }
    if (cx.on(kCarRollcage))
    {
        cx.use(kCarRollcage, kTrimM);
        const float xf = xof(s.ub) + 0.05f, xb = xof(s.ub) - 0.55f;
        const float yt = s.H - 0.07f, yb = s.ride + 0.25f;
        const float z = halfw(0.5f) * s.roofw * 0.88f;
        const V3 main[4] = {v3(xb, yb, -z), v3(xb, yt, -z * 0.92f), v3(xb, yt, z * 0.92f), v3(xb, yb, z)};
        tubes(main, 4, 0.022f, 8);
        for (int side = -1; side <= 1; side += 2)
        {
            const V3 a[3] = {v3(xf + 0.35f, belt_at(s.ua) - 0.10f, side * z), v3(xf, yt, side * z * 0.92f), v3(xb, yt, side * z * 0.92f)};
            tubes(a, 3, 0.02f, 8);
        }
        tube(v3(xb, yb, -z), v3(xb, yt, z * 0.92f), 0.02f, 8);
    }
    if (cx.on(kCarLivery))
    {
        set(kColour, look.livery, cx.hlp(kCarLivery));
        const int v = cx.var(kCarLivery, 3);
        if (v == 2)
        {
            // a stripe along each side
            for (int side = -1; side <= 1; side += 2)
            {
                const int dir = side > 0 ? kSideP : kSideN;
                const float yc = lerpf(s.ride, belt_at(0.5f), 0.55f);
                for (int seg = 0; seg < 3; ++seg)
                {
                    const float ra = arch_r() + 0.04f;
                    float xa, xb;
                    if (seg == 0) { xa = xof(0.02f); xb = xof(s.af) + ra; }
                    else if (seg == 1) { xa = xof(s.af) - ra; xb = xof(s.ar) + ra; }
                    else { xa = xof(s.ar) - ra; xb = xof(0.98f); }
                    if (xa - xb < 0.08f) continue;
                    PatchSpec st = spec(dir, (xa + xb) * 0.5f, yc, (xa - xb) * 0.5f, 0.035f);
                    st.p = 8;
                    st.off = 0.003f;
                    st.na = 12;
                    st.nb = 2;
                    patch(st);
                }
            }
        }
        else
        {
            const float off = v == 0 ? 0.13f : 0.0f, half = v == 0 ? 0.07f : 0.16f;
            for (int side = -1; side <= 1; side += 2)
            {
                if (v == 1 && side > 0) continue;
                const float zc = side * off;
                const float segs[3][2] = {{xof(0.015f), xof(s.ua - 0.004f)}, {xof(s.ub + 0.004f), xof(s.uc - 0.004f)}, {xof(s.ud + 0.004f), xof(0.985f)}};
                for (int k = 0; k < 3; ++k)
                {
                    if (k == 2 && (s.bed || s.van || s.ud > 0.95f)) continue;
                    const float xa = segs[k][0], xb = segs[k][1];
                    if (xa - xb < 0.05f) continue;
                    PatchSpec st = spec(kTop, (xa + xb) * 0.5f, zc, (xa - xb) * 0.5f, half);
                    st.p = 8;
                    st.off = 0.003f;
                    st.na = 16;
                    st.nb = 3;
                    patch(st);
                }
            }
        }
    }
    if (cx.on(kCarTrim) && cx.var(kCarTrim, 2) == 0)
    {
        // a bright strip along the sides
        cx.use(kCarTrim, kChrome);
        for (int side = -1; side <= 1; side += 2)
        {
            const int dir = side > 0 ? kSideP : kSideN;
            const float ra = arch_r() + 0.05f;
            const float xa = xof(s.af) - ra, xb = xof(s.ar) + ra;
            PatchSpec st = spec(dir, (xa + xb) * 0.5f, s.ride + 0.10f, (xa - xb) * 0.5f, 0.010f);
            st.p = 8;
            st.off = 0.004f;
            st.walls = true;
            st.na = 12;
            st.nb = 2;
            patch(st);
        }
    }
}

// what a model has besides its body: a cargo box, a spare wheel, pop-up lamps, a stock hood scoop, a chrome side strip
void build_extras(const Ctx &cx)
{
    const Shape &s = *g_s;
    const Style &t = g_style;
    const CarLook &look = *cx.look;
    if (s.boxu > 0.0f && s.boxh > 0.0f)
    {
        const float x0 = xof(s.boxu) - 0.04f, x1 = xof(1.0f) - 0.02f;
        const float y0 = s.R * 2.0f + 0.10f, y1 = s.boxh;
        if (s.boxc) set(kPaintM, look.paint, false);
        else set(kColour, rgb(226, 226, 222), false);
        rbox(v3((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.0f), v3((x0 - x1) * 0.5f, (y1 - y0) * 0.5f, s.W * 0.5f + 0.02f), 0.035f, 3);
        set(kTrimM, rgb(0, 0, 0), false);
        rbox(v3((x0 + x1) * 0.5f, y0 - 0.05f, 0.0f), v3((x0 - x1) * 0.5f - 0.02f, 0.05f, s.W * 0.5f - 0.02f), 0.01f, 2);
    }
    if (t.spare)
    {
        const Face fr = face_of(false);
        const float yc = fr.bot + (fr.top - fr.bot) * 0.52f;
        float rx = -s.L * 0.5f;
        face_x(false, yc, 0.0f, &rx);
        const float r = s.R * 0.95f;
        set(kTyre, rgb(0, 0, 0), false);
        tube(v3(rx + 0.02f, yc, 0.0f), v3(rx - 0.24f, yc, 0.0f), r, 24);
        set(kRim, look.rim, false);
        tube(v3(rx - 0.20f, yc, 0.0f), v3(rx - 0.245f, yc, 0.0f), r * 0.62f, 18);
    }
    if (t.fl.kind == kLampPopup)
    {
        // the closed lamps: a lid's shut lines on the hood at each front corner
        set(kSeam, rgb(0, 0, 0), false);
        const float xa = xof(s.nose / s.L + 0.02f), xb = xa - 0.26f;
        for (int side = -1; side <= 1; side += 2)
        {
            const float z0 = side * halfw(0.1f) * 0.42f, z1 = side * halfw(0.1f) * 0.86f;
            line(kTop, xa, z0, xa, z1, 0.006f, 6);
            line(kTop, xb, z0, xb, z1, 0.006f, 6);
            line(kTop, xa, z0, xb, z0, 0.006f, 6);
            line(kTop, xa, z1, xb, z1, 0.006f, 6);
        }
    }
    if (t.scoop && !cx.on(kCarBonnet))
    {
        const float xa = xof(s.nose / s.L + 0.04f), xb = xof(s.ua - 0.02f);
        set(kPaintM, look.paint, false);
        PatchSpec b = spec(kTop, (xa + xb) * 0.5f - (xa - xb) * 0.05f, 0.0f, (xa - xb) * 0.34f, halfw(0.2f) * (t.scoop == 3 ? 0.42f : 0.28f));
        b.p = 4;
        b.off = 0.003f;
        b.bulge = t.scoop == 1 ? 0.028f : 0.040f;
        b.na = 12;
        b.nb = 8;
        patch(b);
        if (t.scoop >= 2)
        {
            set(kHole, rgb(0, 0, 0), false);
            const int n = t.scoop == 3 ? 2 : 1;
            for (int k = 0; k < n; ++k)
            {
                PatchSpec o = spec(kTop, b.ac + b.ha * 0.55f, n == 1 ? 0.0f : (k ? 1.0f : -1.0f) * b.hb * 0.5f, b.ha * 0.18f,
                                   b.hb * (n == 1 ? 0.55f : 0.32f));
                o.p = 4;
                o.off = b.off + b.bulge * 0.92f;
                o.na = 6;
                o.nb = 6;
                patch(o);
            }
        }
    }
    if (t.stripe)
    {
        set(kChrome, rgb(0, 0, 0), false);
        const float y = s.ride + (s.belt - s.ride) * 0.42f;
        for (int side = -1; side <= 1; side += 2)
            line(side > 0 ? kSideP : kSideN, xof(0.06f), y, xof(0.95f), y + s.wedge * 0.0f, 0.016f, 40);
    }
}

void build(const CarLook &look)
{
    g_mesh.nv = g_mesh.nt = 0;
    g_ao = 1.0f;
    g_solid = 0;
    const int si = look.shape >= 0 && look.shape < kShapeCount ? look.shape : 1;
    const CarModelSpec *ms = model_spec(look.model);
    if (!ms || !apply_spec(ms->spec, g_shape, g_style))
    {
        g_shape = kShapes[si];
        base_extras(si, g_shape);
        g_style = style_for(g_shape.face);
    }
    // a roof taken off (or folded away) opens the car
    if (look.part[kCarRoof] && (look.part[kCarRoof] - 1) % 6 == kRoofOpen && !g_shape.van && g_shape.boxh <= 0.0f)
        g_shape.conv = true;
    g_s = &g_shape;
    const Shape &s = *g_s;
    Ctx cx{&look};
    build_body(cx);
    build_cabin(cx);
    build_face(cx);
    build_lines(cx);
    build_mirrors(cx);
    build_extras(cx);
    if (s.clad && !cx.on(kCarWings))
    {
        set(kTrimM, rgb(0, 0, 0), false);
        for (int a = 0; a < 2; ++a)
            for (int side = -1; side <= 1; side += 2) arch_strip(xof(a ? s.ar : s.af), side, 0.095f, 0.0f, 0.024f);
    }
    // the wheels sit just inside the arches
    g_wheel_z = fmin_(halfw(s.af), halfw(s.ar)) - s.tw * 0.5f - 0.012f;
    for (int a = 0; a < 2; ++a)
        for (int side = -1; side <= 1; side += 2) build_wheel(cx, xof(a ? s.ar : s.af), static_cast<float>(side));
    build_parts(cx);
    normals();
    // the floor darkens what is low down and faces it
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        const float y = g_mesh.p[i].y;
        float ao = 0.55f + 0.45f * smooth(0.0f, 0.55f, y);
        if (g_mesh.n[i].y < 0.0f) ao *= 1.0f + 0.45f * g_mesh.n[i].y;
        g_mesh.ao[i] *= ao;
    }
}

// ---------------------------------------------------------------------------------------------------- drawing
using u32 = std::uint32_t;
struct Px
{
    float z;        // depth: larger is nearer; 0 is nothing
    int tri;        // the nearest solid triangle
    float w0, w1;   // where on it
};
struct Gx
{
    float z;
    u32 c;     // the glass's colour (added) with its cover in the top byte
};
struct Cache
{
    CarLook look{};
    int w = 0, h = 0;
    bool valid = false;
    u32 *rgba = nullptr;
};
Cache g_cache;
Px *g_buf = nullptr;
Gx *g_glass = nullptr;
int g_buf_n = 0;

inline float disp(float x)
{
    // a soft shoulder, then gamma 2
    x = x < 0.0f ? 0.0f : x;
    x = x / (1.0f + 0.22f * x) * 1.22f;
    return fsqrt(clampf(x, 0.0f, 1.0f));
}
inline u32 pack(float r, float g, float b, float a = 1.0f)
{
    const int R = static_cast<int>(clampf(r, 0, 1) * 255.0f + 0.5f), G = static_cast<int>(clampf(g, 0, 1) * 255.0f + 0.5f),
              B = static_cast<int>(clampf(b, 0, 1) * 255.0f + 0.5f), A = static_cast<int>(clampf(a, 0, 1) * 255.0f + 0.5f);
    return static_cast<u32>(A) << 24 | static_cast<u32>(B) << 16 | static_cast<u32>(G) << 8 | static_cast<u32>(R);
}

// the studio, seen in a reflection (view space, y up): a dark floor under a sharp horizon, a bright ceiling, a big
// soft box overhead and two tall strips at the sides. rough softens it.
float env(V3 r, float rough)
{
    const float y = r.y;
    const float hz = smooth(-0.03f - rough * 0.35f, 0.04f + rough * 0.35f, y);
    const float sky = 0.42f + 0.22f * smooth(0.0f, 0.9f, y) - 0.18f * smooth(0.25f, 0.0f, y) * smooth(-0.02f, 0.02f, y);
    const float flo = 0.012f + 0.02f * smooth(-1.0f, -0.1f, y);
    float e = lerpf(flo, sky, hz);
    e += 2.2f * smooth(0.80f - rough * 0.4f, 0.92f, y);
    const float w1 = 0.09f + rough * 0.35f;
    e += 1.6f * smooth(w1, w1 * 0.25f, fabsf_(r.x + 0.70f)) * smooth(-0.10f - rough * 0.3f, 0.05f, y) * smooth(0.75f + rough * 0.2f, 0.55f, y);
    e += 0.9f * smooth(w1, w1 * 0.25f, fabsf_(r.x - 0.62f)) * smooth(-0.10f - rough * 0.3f, 0.05f, y) * smooth(0.70f + rough * 0.2f, 0.50f, y);
    return e;
}

struct Lit
{
    float r, g, b, a;
};

// one point's colour (linear light), from its material, normal and view direction
Lit shade(const Tri &t, V3 n, V3 vd, float tu, float tv, float ao, const CarLook &look, unsigned noise, bool inside)
{
    const V3 L1 = norm(v3(-0.30f, 0.95f, 0.40f)), L2 = norm(v3(0.75f, 0.25f, 0.30f));
    float ndv = dot(n, vd);
    if (ndv < 0.0f)
    {
        n = mul(n, -1.0f);
        ndv = -ndv;
    }
    const V3 R = sub(mul(n, 2.0f * ndv), vd);
    const float d1 = fmax_(0.0f, dot(n, L1)), d2 = fmax_(0.0f, dot(n, L2));
    const float amb = (0.10f + 0.18f * (n.y * 0.5f + 0.5f)) * ao;
    const float dif = amb + (1.05f * d1 + 0.16f * d2) * (0.35f + 0.65f * ao);
    const V3 Hh = norm(add(L1, vd));
    const float nh = fmax_(0.0f, dot(n, Hh));
    const float f5 = powi(1.0f - ndv, 5);
    const float fc = 0.04f + 0.96f * f5;   // clear coat
    float cr = t.col.r / 255.0f, cg = t.col.g / 255.0f, cb = t.col.b / 255.0f;
    cr *= cr;
    cg *= cg;
    cb *= cb;
    Lit o{0, 0, 0, 1};
    auto out = [&](float r, float g, float b) {
        o.r = r;
        o.g = g;
        o.b = b;
    };
    if (inside)
    {
        out(0.004f * dif, 0.004f * dif, 0.0045f * dif);
        return o;
    }
    switch (t.mat)
    {
    case kPaintM:
    {
        float r = cr, g = cg, b = cb;
        if (look.shift > 0.0f && look.finish != 4)
        {
            // a colour shift: towards the next hue as the panel turns away
            const float tt = clampf((1.0f - ndv) * (0.6f + 0.25f * look.shift), 0.0f, 1.0f);
            const float sr = g, sg = b, sb = r;
            r = lerpf(r, sr, tt);
            g = lerpf(g, sg, tt);
            b = lerpf(b, sb, tt);
        }
        const float e0 = env(R, 0.0f);
        const float hi = powi(powi(nh, 16), 16) * 6.0f;
        float kr = 0.0f, kd = 1.0f, coat = 1.0f, rough = 0.3f, metal = 0.0f;
        switch (look.finish)
        {
        case 1: metal = 0.55f; kd = 0.55f; rough = 0.30f; break;                  // metallic
        case 2: coat = 0.0f; rough = 0.9f; kr = 0.02f; break;                     // matte
        case 3: coat = 0.35f; rough = 0.5f; kr = 0.04f; break;                    // satin
        case 4: metal = 1.0f; kd = 0.03f; coat = 0.2f; rough = 0.02f; break;      // chrome
        case 5: metal = 0.8f; kd = 0.15f; coat = 0.2f; rough = 0.55f; break;      // brushed metal
        default: break;                                                            // gloss
        }
        if (look.finish == 4)
        {
            r = lerpf(r, 1.0f, 0.5f);
            g = lerpf(g, 1.0f, 0.5f);
            b = lerpf(b, 1.0f, 0.5f);
        }
        const float eb = metal > 0.0f || kr > 0.0f ? env(R, rough) : 0.0f;
        // the clear coat: the studio's lights and horizon on top of the colour
        const float fcoat = 0.05f + 0.95f * f5;
        float sp = coat * (fcoat * e0 * 1.5f + hi * 0.05f);
        float fr = r * (kd * dif) + r * metal * eb * 0.85f + kr * eb + sp;
        float fg = g * (kd * dif) + g * metal * eb * 0.85f + kr * eb + sp;
        float fb = b * (kd * dif) + b * metal * eb * 0.85f + kr * eb + sp;
        if (look.flakes > 0.0f)
        {
            if ((noise & 1023u) < static_cast<unsigned>(8.0f + 40.0f * look.flakes))
            {
                const float f = (0.05f + 0.8f * powi(nh, 12)) * (0.5f + 0.5f * look.flakes);
                fr += f * (0.5f + r);
                fg += f * (0.5f + g);
                fb += f * (0.5f + b);
            }
        }
        out(fr, fg, fb);
        break;
    }
    case kGlass:
    {
        const float fg = 0.03f + 0.55f * f5;
        const float e = fmax_(env(R, 0.0f) - 0.14f, 0.0f) * fg * 1.4f + 0.002f + powi(powi(nh, 16), 16) * 0.3f;
        o.a = clampf(0.78f + 0.20f * (1.0f - ndv), 0.0f, 0.97f);
        out(0.006f * o.a + e, 0.008f * o.a + e, 0.011f * o.a + e);
        break;
    }
    case kTyre:
    {
        // tread grooves round the tyre
        float c = 0.020f;
        if (tv > 3.5f && tv < 5.5f) c = fract(tu * 3.0f) < 0.18f ? 0.010f : 0.024f;
        out(c * dif + 0.02f * env(R, 0.8f), c * dif + 0.02f * env(R, 0.8f), c * dif + 0.022f * env(R, 0.8f));
        break;
    }
    case kRim:
    {
        // painted alloy: mostly its own colour, a soft sheen
        const float e = env(R, 0.40f);
        const float sp = powi(powi(nh, 8), 4) * 0.6f;
        const float k = 0.55f * dif + 0.30f * e;
        out(cr * k + sp * 0.25f, cg * k + sp * 0.25f, cb * k + sp * 0.25f);
        break;
    }
    case kChrome:
    case kBars:
    {
        const float e = env(R, 0.02f) * 0.90f + 0.02f;
        out(e * 0.95f, e * 0.96f, e);
        break;
    }
    case kAlu:
    {
        const float e = env(R, 0.45f) * 0.65f + 0.10f * dif;
        out(e, e, e * 1.02f);
        break;
    }
    case kLight:
    {
        const float e = fc * env(R, 0.0f);
        out(cr * 1.8f + e + 0.05f, cg * 1.8f + e + 0.05f, cb * 1.8f + e + 0.05f);
        break;
    }
    case kLens:
    {
        const float e = env(R, 0.12f);
        const float v = 0.015f * dif + 0.32f * e + fc * env(R, 0.0f);
        out(v, v, v * 1.05f);
        break;
    }
    case kGloss:
    {
        const float v = 0.006f * dif + fc * env(R, 0.0f) + powi(powi(nh, 16), 16) * 0.2f;
        out(v, v, v * 1.05f);
        break;
    }
    case kTrimM:
    {
        const float v = 0.018f * dif + 0.035f * env(R, 0.6f);
        out(v, v, v * 1.05f);
        break;
    }
    case kMesh:
    {
        // a honeycomb: hexagon cells of 2 cm
        const float s = 55.0f;
        float qx = tu * s, qy = tv * s * 1.1547f;
        const float row = floorf_(qy);
        if (static_cast<int>(row) & 1) qx += 0.5f;
        const float fx = fract(qx) - 0.5f, fy = fract(qy) - 0.5f;
        const float d = fmax_(fabsf_(fx) * 1.0f, fabsf_(fy) * 1.2f);
        const float hole = smooth(0.30f, 0.36f, d);
        const float v = lerpf(0.002f, 0.022f * dif + 0.05f * env(R, 0.4f), hole);
        if (t.col.r || t.col.g || t.col.b) out(cr * v * 8.0f, cg * v * 8.0f, cb * v * 8.0f);
        else out(v, v, v * 1.05f);
        break;
    }
    case kPlate:
    {
        // a border and a row of characters
        const float a = tu / 0.24f, b = tv / 0.062f;   // -1..1
        float c = 1.0f;
        if (fabsf_(a) > 0.93f || fabsf_(b) > 0.78f) c = 0.08f;
        else if (fabsf_(b) < 0.45f && fabsf_(a) < 0.80f)
        {
            const float ch = fract((a + 0.80f) / 1.60f * 7.0f);
            if (ch > 0.15f && ch < 0.85f && !(fabsf_(a) < 0.12f)) c = 0.06f;
        }
        const float sp = fc * env(R, 0.2f) * 0.5f;
        out(cr * c * dif + sp, cg * c * dif + sp, cb * c * dif + sp * 1.1f);
        break;
    }
    case kDisc:
    {
        const bool slot = fract(tu * 24.0f) < 0.08f && tv > 0.2f && tv < 0.9f;
        const float v = slot ? 0.03f : 0.10f * dif + 0.18f * env(R, 0.5f);
        out(v, v, v);
        break;
    }
    case kInterior:
    {
        const float v = 0.007f * dif + 0.02f * fc * env(R, 0.5f);
        out(v, v, v * 1.05f);
        break;
    }
    case kSeam:
    {
        const float pr = look.paint.r / 255.0f, pg = look.paint.g / 255.0f, pb = look.paint.b / 255.0f;
        out(pr * pr * 0.12f * dif, pg * pg * 0.12f * dif, pb * pb * 0.12f * dif);
        break;
    }
    case kCarbon:
    {
        // a twill weave of 8 mm
        const float s = 125.0f;
        const int ix = static_cast<int>(floorf_(tu * s)), iy = static_cast<int>(floorf_(tv * s));
        const bool w = ((ix + (iy >> 1)) >> 1) & 1;
        const float base = w ? 0.030f : 0.016f;
        const float v = base * dif + fc * env(R, 0.0f) + powi(powi(nh, 16), 16) * 0.15f;
        out(v, v, v * 1.06f);
        break;
    }
    case kSlatC:
    case kSlatB:
    case kGridC:
    case kGridB:
    {
        // bars 2.6 cm apart (both ways for an egg crate), chrome or gloss black over the dark behind
        const float pitch = t.mat == kGridC || t.mat == kGridB ? 30.0f : 38.0f;
        const float a = fract(tv * pitch), b2 = fract(tu * pitch);
        const bool grid = t.mat == kGridC || t.mat == kGridB;
        const bool bar = a < 0.42f || (grid && b2 < 0.30f);
        if (!bar)
        {
            out(0.002f * dif, 0.002f * dif, 0.0025f * dif);
            break;
        }
        // each bar is rounded: its normal leans up at the top edge, down at the bottom
        const float lean = (a - 0.21f) / 0.21f;
        V3 rn = norm(add(R, v3(0.0f, grid ? 0.0f : -0.5f * lean, 0.0f)));
        if (t.mat == kSlatC || t.mat == kGridC)
        {
            const float e = env(rn, 0.05f) * 0.85f + 0.02f;
            out(e * 0.95f, e * 0.96f, e);
        }
        else
        {
            const float v = 0.008f * dif + fc * env(rn, 0.05f) + 0.04f * env(rn, 0.5f);
            out(v, v, v * 1.05f);
        }
        break;
    }
    case kHole: out(0.004f * dif, 0.004f * dif, 0.005f * dif); break;
    case kUnder: out(0.008f * dif, 0.008f * dif, 0.009f * dif); break;
    default:   // kColour
    {
        const float sp = fc * env(R, 0.1f) * 0.7f + powi(powi(nh, 16), 8) * 0.2f;
        out(cr * dif + sp, cg * dif + sp, cb * dif + sp);
        break;
    }
    }
    return o;
}

struct Cam
{
    float cy, sy, cp, sp;   // yaw and pitch
    float D;                // camera distance
    float F, cx, base;      // screen scale and centre
};
inline V3 to_view(const Cam &c, V3 p)
{
    const V3 a = v3(p.x * c.cy + p.z * c.sy, p.y, -p.x * c.sy + p.z * c.cy);
    return v3(a.x, a.y * c.cp - a.z * c.sp, a.y * c.sp + a.z * c.cp);
}

// the floor shadow's darkness at a point on the floor
float floor_shadow(float x, float z)
{
    const Shape &s = *g_s;
    const float hx = s.L * 0.5f - 0.30f, hz = s.W * 0.5f - 0.18f, rc = 0.35f;
    const float qx = fabsf_(x) - (hx - rc), qz = fabsf_(z) - (hz - rc);
    const float ox = fmax_(qx, 0.0f), oz = fmax_(qz, 0.0f);
    const float d = fsqrt(ox * ox + oz * oz) + fmin_(fmax_(qx, qz), 0.0f) - rc;
    float a = 0.50f * (1.0f - smooth(-0.35f, 0.55f, d));
    for (int k = 0; k < 2; ++k)
        for (int side = -1; side <= 1; side += 2)
        {
            const float dx = (x - xof(k ? s.ar : s.af)) / 0.24f, dz = (z - side * g_wheel_z) / 0.16f;
            a += 0.40f * fexp(-(dx * dx + dz * dz));
        }
    return clampf(a, 0.0f, 0.85f);
}

void render(const CarLook &look, int w, int h)
{
    build(look);
    const int W = w * 2, Hh = h * 2;
    if (g_buf_n < W * Hh)
    {
        free(g_buf);
        free(g_glass);
        g_buf = static_cast<Px *>(malloc(sizeof(Px) * static_cast<std::size_t>(W) * Hh));
        g_glass = static_cast<Gx *>(malloc(sizeof(Gx) * static_cast<std::size_t>(W) * Hh));
        g_buf_n = g_buf && g_glass ? W * Hh : 0;
    }
    if (!g_buf || !g_glass) return;
    for (int i = 0; i < W * Hh; ++i)
    {
        g_buf[i] = Px{0.0f, -1, 0.0f, 0.0f};
        g_glass[i] = Gx{0.0f, 0};
    }
    static V3 *vp = nullptr, *vn = nullptr;
    static float *sx = nullptr, *sy = nullptr, *iw = nullptr;
    if (!vp) vp = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!vn) vn = static_cast<V3 *>(malloc(sizeof(V3) * kMaxVerts));
    if (!sx) sx = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
    if (!sy) sy = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
    if (!iw) iw = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
    if (!vp || !vn || !sx || !sy || !iw) return;
    const Shape &s = *g_s;
    Cam cam;
    const float pitch = 0.27f;
    cam.cy = fcos(look.yaw);
    cam.sy = -fsin(look.yaw);
    cam.cp = fcos(pitch);
    cam.sp = fsin(pitch);
    cam.D = 3.0f * s.L;
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        vp[i] = to_view(cam, g_mesh.p[i]);
        vn[i] = to_view(cam, g_mesh.n[i]);
        iw[i] = 1.0f / (cam.D - vp[i].z);
        const float px = vp[i].x * iw[i], py = vp[i].y * iw[i];
        minx = fmin_(minx, px);
        maxx = fmax_(maxx, px);
        miny = fmin_(miny, py);
        maxy = fmax_(maxy, py);
    }
    // the floor under the car counts for the fit, so its shadow isn't cut off
    for (int k = 0; k < 4; ++k)
    {
        const V3 q = to_view(cam, v3((k & 1 ? 0.5f : -0.5f) * s.L, 0.0f, (k & 2 ? 0.5f : -0.5f) * s.W));
        const float wq = 1.0f / (cam.D - q.z);
        miny = fmin_(miny, q.y * wq);
    }
    cam.F = fmin_(W * 0.92f / (maxx - minx), Hh * 0.90f / (maxy - miny));
    cam.cx = W * 0.5f - (minx + maxx) * 0.5f * cam.F;
    cam.base = Hh * 0.5f + (miny + maxy) * 0.5f * cam.F;
    for (int i = 0; i < g_mesh.nv; ++i)
    {
        sx[i] = cam.cx + vp[i].x * iw[i] * cam.F;
        sy[i] = cam.base - vp[i].y * iw[i] * cam.F;
    }
    // one point of a triangle, lit, in display colour
    auto shade_at = [&](int k, float w0, float w1, int px, int py, float *alpha) {
        const Tri &t = g_mesh.t[k];
        const int i0 = t.a, i1 = t.b, i2 = t.c;
        const float w2 = 1.0f - w0 - w1;
        const V3 n = norm(add(add(mul(vn[i0], w0), mul(vn[i1], w1)), mul(vn[i2], w2)));
        const V3 pv = add(add(mul(vp[i0], w0), mul(vp[i1], w1)), mul(vp[i2], w2));
        const V3 vd = norm(v3(-pv.x, -pv.y, cam.D - pv.z));
        const float tu = w0 * g_mesh.tu[i0] + w1 * g_mesh.tu[i1] + w2 * g_mesh.tu[i2];
        const float tv = w0 * g_mesh.tv[i0] + w1 * g_mesh.tv[i1] + w2 * g_mesh.tv[i2];
        const float ao = w0 * g_mesh.ao[i0] + w1 * g_mesh.ao[i1] + w2 * g_mesh.ao[i2];
        const bool inside = t.solid && dot(n, vd) < 0.0f;
        const unsigned noise = mix32(static_cast<unsigned>(px) * 73856093u ^ static_cast<unsigned>(py) * 19349663u);
        const Lit l = shade(t, n, vd, tu, tv, ao, look, noise, inside);
        float r = disp(l.r), g = disp(l.g), b = disp(l.b);
        if (t.hl)
        {
            // the part being picked, in the PS5 blue
            const float tt = 0.55f;
            r = r + (0.25f - r) * tt + 0.08f;
            g = g + (0.58f - g) * tt + 0.08f;
            b = b + (1.00f - b) * tt + 0.08f;
        }
        *alpha = l.a;
        return pack(r, g, b, l.a);
    };
    // pass 0: the nearest solid triangle at each sample; pass 1: the glass in front of it
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < g_mesh.nt; ++k)
        {
            const Tri &t = g_mesh.t[k];
            const bool glass = t.mat == kGlass;
            if (glass != (pass == 1)) continue;
            const int i0 = t.a, i1 = t.b, i2 = t.c;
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
            const float z0 = iw[i0], z1 = iw[i1], z2 = iw[i2];
            // the barycentric weights as planes in x and y: w = a x + b y + c
            const float a0 = -(y2 - y1) * inv, b0 = (x2 - x1) * inv, c0 = (x1 * y2 - x2 * y1) * inv;
            const float a1 = -(y0 - y2) * inv, b1 = (x0 - x2) * inv, c1 = (x2 * y0 - x0 * y2) * inv;
            for (int py = by0; py < by1; ++py)
            {
                const float fy = py + 0.5f, fx0 = bx0 + 0.5f;
                float w0 = a0 * fx0 + b0 * fy + c0, w1 = a1 * fx0 + b1 * fy + c1;
                Px *row = g_buf + py * W;
                for (int px = bx0; px < bx1; ++px, w0 += a0, w1 += a1)
                {
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    const float z = z2 + w0 * (z0 - z2) + w1 * (z1 - z2);
                    Px &o = row[px];
                    if (pass == 0)
                    {
                        if (z > o.z) o = Px{z, k, w0, w1};
                        continue;
                    }
                    Gx &gl = g_glass[py * W + px];
                    if (z <= o.z || z <= gl.z) continue;
                    float a;
                    const u32 c = shade_at(k, w0, w1, px, py, &a);
                    gl = Gx{z, c};
                }
            }
        }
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
    // the floor under a pixel: a ray from the eye (0, 0, D) through it, down to y = 0, back into the car's frame
    auto floor_at = [&](float fx, float fy, float *wx, float *wz) {
        const float dx = (fx - cam.cx) / cam.F, dy = (cam.base - fy) / cam.F;
        const float k = -(cam.D * cam.sp) / (dy * cam.cp - cam.sp);
        if (k <= 0.0f) return false;
        const V3 p = v3(dx * k, dy * k, cam.D - k);
        const float az = -p.y * cam.sp + p.z * cam.cp;
        *wx = p.x * cam.cy - az * cam.sy;
        *wz = p.x * cam.sy + az * cam.cy;
        return true;
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float R = 0, G = 0, B = 0, A = 0;
            float shadow = -1.0f;
            for (int q = 0; q < 4; ++q)
            {
                const int sxp = 2 * x + (q & 1), syp = 2 * y + (q >> 1);
                const int idx = syp * W + sxp;
                const Px &p = g_buf[idx];
                const Gx &gl = g_glass[idx];
                float r, g, b, a;
                if (p.tri >= 0)
                {
                    float al;
                    const u32 c = shade_at(p.tri, p.w0, p.w1, sxp, syp, &al);
                    r = (c & 0xFF) / 255.0f;
                    g = ((c >> 8) & 0xFF) / 255.0f;
                    b = ((c >> 16) & 0xFF) / 255.0f;
                    a = 1.0f;
                    if (gl.z > p.z)
                    {
                        const float ga = ((gl.c >> 24) & 0xFF) / 255.0f;
                        r = r * (1.0f - ga) + (gl.c & 0xFF) / 255.0f;
                        g = g * (1.0f - ga) + ((gl.c >> 8) & 0xFF) / 255.0f;
                        b = b * (1.0f - ga) + ((gl.c >> 16) & 0xFF) / 255.0f;
                    }
                }
                else
                {
                    if (shadow < 0.0f)
                    {
                        float wx, wz;
                        shadow = floor_at(2.0f * x + 1.0f, 2.0f * y + 1.0f, &wx, &wz) ? floor_shadow(wx, wz) : 0.0f;
                    }
                    r = g = b = 0.0f;
                    a = shadow;
                }
                R += r * a;
                G += g * a;
                B += b * a;
                A += a;
            }
            if (A <= 0.0f)
            {
                g_cache.rgba[y * w + x] = 0u;
                continue;
            }
            g_cache.rgba[y * w + x] = pack(R / A, G / A, B / A, A * 0.25f);
        }
    g_cache.look = look;
    g_cache.w = w;
    g_cache.h = h;
    g_cache.valid = true;
}

bool same_colour(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
bool same_look(const CarLook &a, const CarLook &b)
{
    if (a.model != b.model) return false;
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

bool car_model_known(unsigned model, bool *photo_only)
{
    const CarModelSpec *m = model_spec(model);
    if (photo_only) *photo_only = m && m->spec[0] == '-';
    return m && m->spec[0] != '-';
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

namespace
{
// whether the name has the word in it (any case)
bool name_says(const char *n, const char *w)
{
    if (!n) return false;
    for (const char *p = n; *p; ++p)
    {
        int k = 0;
        for (; w[k]; ++k)
        {
            char a = p[k], b = w[k];
            if (!a) return false;
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
            if (a != b) break;
        }
        if (!w[k]) return true;
    }
    return false;
}
bool says_any(const char *n, std::initializer_list<const char *> ws)
{
    for (const char *w : ws)
        if (name_says(n, w)) return true;
    return false;
}
}

int car_part_style(int part, const char *n, int index)
{
    if (says_any(n, {"Removal", "Remove"}) && part != kCarRoof) return 0;
    const int by_list = 1 + index % 250;
    if (!n) return by_list;
    switch (part)
    {
    case kCarBumperF:
    case kCarBumperR:
        if (name_says(n, "Overrider")) return 1 + (name_says(n, "Thick") ? kBumpOverridersBig : kBumpOverriders);
        if (name_says(n, "Bash Bar")) return 1 + (says_any(n, {"Double", "Twin"}) ? kBumpBash2 : kBumpBash1);
        if (name_says(n, "Bull Bar")) return 1 + kBumpOffRoadBull;
        if (name_says(n, "Off-Road") || name_says(n, "Welded") || (name_says(n, "Modern") && part == kCarBumperR))
        {
            // the off-road bumpers differ in their build: + 10 * (0 standard, 1 aggressive, 2 modern with a lamp strip, 3 flat plate,
            // 4 welded tube frame)
            const int look = name_says(n, "Aggressive") ? 1 : name_says(n, "Welded") ? 4 : name_says(n, "Modern") ? 2 : says_any(n, {"Flat", "Plate"}) ? 3 : 0;
            return 1 + (name_says(n, "Tall") ? kBumpOffRoadTall : kBumpOffRoad) + 10 * look;
        }
        if (name_says(n, "Stock")) return 0;
        if (name_says(n, "Custom")) return 1 + kBumpFascia2;
        return 1 + index % 3;
    case kCarSpoiler:
    {
        // kind + 6 size (0 small, 1, 2 large) + 18 height (0 low, 1, 2 tall) + 54 swan neck + 108 carbon (glass on a drag blade)
        int kind = kWingMid;
        if (says_any(n, {"Roof Mounted", "Window", "Upper Mounted"})) kind = kWingRoof;
        else if (says_any(n, {"Ducktail", "Trunk Lip", "Lip Spoiler", "Bunny"})) kind = kWingDuck;
        else if (says_any(n, {"Drag", "Two Stage", "Extended Flat"})) kind = kWingDrag;
        else if (says_any(n, {"GT", "Race", "Track", "Competition", "Top Mounted", "Tall", "High", "Large Wing", "Aggressive",
                              "Thick", "Adjustable", "Performance"}))
            kind = kWingGT;
        else if (says_any(n, {"Small", "Low", "Trunk Mounted", "Simple", "Flat", "Street", "Bolted", "Spoiler"})) kind = kWingLow;
        const int size = says_any(n, {"Small", "Low Profile", "Simple", "Trunk Lip"}) && !name_says(n, "Large") ? 0
                       : says_any(n, {"Large", "Extended", "Thick", "Aggressive", "Two Stage"}) ? 2 : 1;
        const int height = says_any(n, {"Tall", "High"}) ? 2 : says_any(n, {"Low", "Trunk", "Flat", "Lip"}) ? 0 : 1;
        const int swan = name_says(n, "Top Mounted") ? 1 : 0;
        const int carbon = says_any(n, {"Race", "Track", "Competition", "GT", "Performance", "Transparent"}) ? 1 : 0;
        return 1 + kind + 6 * size + 18 * height + 54 * swan + 108 * carbon;
    }
    case kCarBonnet:
        if (says_any(n, {"Carbon", "Stripped", "Race"})) return 1 + kHoodCarbon;
        if (name_says(n, "Cowl")) return 1 + kHoodCowl;
        if (says_any(n, {"Scoop", "Induction"})) return 1 + kHoodScoop;
        if (says_any(n, {"Vent", "Cooling", "Ridged", "Filleted"})) return 1 + kHoodVents;
        return 1 + kHoodBulge;
    case kCarRoof:
        if (says_any(n, {"Remove", "Folded", "Trimmed"})) return 1 + kRoofOpen;
        if (name_says(n, "Vinyl")) return 1 + kRoofVinyl;
        if (says_any(n, {"Sunroof", "Glass"})) return 1 + kRoofGlass;
        if (says_any(n, {"Hardtop", "Stock", "Over Bed"})) return 1 + kRoofPaint;
        return 1 + kRoofPaint;
    case kCarExhaust:
    {
        // layout + 11 tip (0 round, 1 square, 2 oval, 3 perforated) + 44 large bore + 88 carbon
        int lay = kExSingle;
        if (says_any(n, {"Upward", "Blast", "Stack", "Tall Exhaust"})) lay = kExUp;
        else if (name_says(n, "Side Facing")) lay = name_says(n, "Triple") ? kExCorner3 : says_any(n, {"Double", "Dual"}) ? kExCorner2 : kExCorner1;
        else if (name_says(n, "Side")) lay = kExSide;   // side exhausts: out of the sill ahead of the rear wheel
        else if (says_any(n, {"Quad", "Triple", "Four"})) lay = kExQuad;
        else if (says_any(n, {"Stadium", "Infinity", "Center", "Centre", "Trumpet"})) lay = kExCentre;
        else if (name_says(n, "Down")) lay = kExDown;
        else if (says_any(n, {"Dual", "Double", "Twin", "Muscle", "Pipes"})) lay = kExSplit;
        const int tip = says_any(n, {"Square", "Rectangular", "Hex"}) ? 1 : name_says(n, "Oval") ? 2 : says_any(n, {"Perforated", "Holed"}) ? 3 : 0;
        int big = says_any(n, {"Large", "Tuner", "Bore Exhaust"}) && !name_says(n, "Small") ? 1 : 0;
        if (lay == kExUp) big = says_any(n, {"Dual", "Double", "Twin", "Stacks"}) ? 1 : 0;   // stacks: one or a pair
        return 1 + lay + 11 * tip + 44 * big + 88 * (name_says(n, "Carbon") ? 1 : 0);
    }
    case kCarRoofLights:
    {
        // kind (0 bar, 1 spots, 2 emergency) + 3 size (bars: 0 extra small .. 3 large; spots: 0 classic, 1 swivel, 2 rugged,
        // 3 capped) + 12 count + 96 thin
        const int count = name_says(n, "X6") ? 6 : name_says(n, "X5") ? 5 : name_says(n, "X4") ? 4 : name_says(n, "X3") ? 3
                        : name_says(n, "X2") ? 2 : says_any(n, {"Five"}) ? 5 : says_any(n, {"Triple", "Capped"}) ? 3 : says_any(n, {"Dual", "Sport"}) ? 2 : 1;
        if (name_says(n, "Emergency")) return 1 + 2 + 12 * count;
        if (says_any(n, {"Spotlight", "Classic"}))
        {
            const int look = name_says(n, "Capped") ? 3 : name_says(n, "Rugged") ? 2 : name_says(n, "Swivel") ? 1 : 0;
            return 1 + 1 + 3 * look + 12 * count;
        }
        const int size = name_says(n, "Extra Small") ? 0 : says_any(n, {"Small", "Sport"}) ? 1 : name_says(n, "Large") ? 3 : 2;
        return 1 + 3 * size + 12 * count + 96 * (says_any(n, {"Thin", "Sport"}) ? 1 : 0);
    }
    case kCarBed:
        if (name_says(n, "Camper")) return 1 + kBedCamper;
        if (name_says(n, "Rack")) return 1 + kBedRack;
        if (name_says(n, "Cover")) return 1 + kBedCover;
        // cages: kind + 4 look (0 slanted, 1 wall mounted, 2 multi mounted) + 12 reinforced + 24 machined
        return 1 + kBedCage + 4 * (name_says(n, "Multi") ? 2 : name_says(n, "Wall") ? 1 : 0) + 12 * (name_says(n, "Reinforced") ? 1 : 0)
                 + 24 * (name_says(n, "Machined") ? 1 : 0);
    case kCarAerial:
    {
        // kind (0 whip, 1 stub, 2 fin) + 3 tip (0 none, 1 ball, 2 large ball, 3 dice) + 12 twin + 24 length (0 short, 1, 2 tall)
        // + 72 sprung base
        const int kind = name_says(n, "Shark") ? 2 : says_any(n, {"Stub", "Bullet"}) ? 1 : 0;
        const int tip = name_says(n, "Dice") ? 3 : name_says(n, "Large Ball") ? 2 : says_any(n, {"Ball", "Bullet"}) ? 1 : 0;
        const int len = says_any(n, {"Short", "Stub"}) ? 0 : name_says(n, "Tall") ? 2 : 1;
        const int sprung = says_any(n, {"Sprung", "Rugged"}) ? 1 : 0;
        return 1 + kind + 3 * tip + 12 * (name_says(n, "Twin") ? 1 : 0) + 24 * len + 72 * sprung;
    }
    case kCarRoofRack:
    {
        // kind + 5 look (0 modern flat black, 1 round piped tubes, 2 rugged)
        int kind = kRackFull;
        if (name_says(n, "Box")) kind = kRackBox;
        else if (name_says(n, "Plank")) kind = kRackPlanks;
        else if (name_says(n, "Rails") && !name_says(n, "Rack")) kind = kRackRails;
        else if (name_says(n, "Bars")) kind = kRackBars;
        const int look = says_any(n, {"Piped", "Retro", "Classic", "Curved"}) ? 1 : says_any(n, {"Rugged", "Meshed", "Off-Road"}) ? 2
                       : says_any(n, {"Bolted", "Modern", "Flat"}) && kind == kRackFull ? 3 : 0;
        return 1 + kind + 5 * look;
    }
    case kCarSplitter:
    {
        // reach (0 short, 1, 2 long) + 3 trim (0 plain, 1 end plates, 2 fins under it, 3 upturned tips)
        const int reach = says_any(n, {"Flat", "Simple", "Street", "Retro", "Body", "Elements"}) ? 0
                        : says_any(n, {"Race", "Competition", "Aggressive", "Drag", "Thick", "Performance"}) ? 2 : 1;
        const int trim = says_any(n, {"Winglet", "Winged", "Flared"}) ? 1 : says_any(n, {"Fin"}) ? 2 : name_says(n, "Curved") ? 3 : 0;
        return 1 + reach + 3 * trim;
    }
    case kCarDiffuser:
    {
        // fins (0 none, 1 four, 2 six, 3 two big) + 4 size (0 shallow, 1, 2 deep) + 12 winglets
        const int fins = name_says(n, "Double Finned") ? 3 : says_any(n, {"Strake", "Race", "Performance", "Multi"}) ? 2
                       : name_says(n, "Flat") ? 0 : 1;
        const int size = says_any(n, {"Large", "Multi", "Race", "Adjustable"}) ? 2 : says_any(n, {"Simple", "Flat", "Retro"}) ? 0 : 1;
        return 1 + fins + 4 * size + 12 * (name_says(n, "Winglet") ? 1 : 0);
    }
    case kCarBullbar:
        // 0 a tube hoop, 1 custom (more bars, chrome), 2 a cut-out steel plate, 3 one with even rows of holes
        return 1 + (name_says(n, "Uniformly") ? 3 : name_says(n, "Cutout") ? 2 : name_says(n, "Custom") ? 1 : 0);
    case kCarCanards:
    {
        const int count = says_any(n, {"Double", "Twin"}) ? 1 : 0;
        const int angle = name_says(n, "High") ? 2 : says_any(n, {"Angled", "Angular"}) ? 1 : 0;
        const int outline = name_says(n, "Winged") ? 3 : says_any(n, {"Curved", "Classic", "Retro"}) ? 2 : name_says(n, "Squared") ? 0 : 1;
        return 1 + count + 2 * angle + 6 * outline;
    }
    case kCarSkirts:
    {
        const int size = says_any(n, {"Small", "Short"}) ? 0 : says_any(n, {"Large", "Extruded", "Aggressive", "Race"}) ? 2 : 1;
        int wings = 0;
        if (says_any(n, {"Splitter", "Blade"})) wings = 4;
        else if (name_says(n, "Finned")) wings = 3;
        else if (says_any(n, {"Dual", "Two Tier", "Winglets"})) wings = 2;
        else if (name_says(n, "Wing")) wings = 1;
        const int angular = says_any(n, {"Square", "Triangular", "Peaked", "Flat", "Ramp", "Aggressive"}) ? 1 : 0;
        return 1 + size + 3 * wings + 15 * angular;
    }
    case kCarSideSteps:
    {
        int kind = kStepBoard;
        if (name_says(n, "Stepped")) kind = kStepPipeStepped;
        else if (name_says(n, "Pipe")) kind = kStepPipe;
        else if (says_any(n, {"Aggressive", "Welded"})) kind = kStepSlider;
        const int shortl = name_says(n, "Short") ? 1 : 0;
        const int finish = name_says(n, "Complex") ? 2 : says_any(n, {"Modern", "Custom", "Full"}) ? 1 : 0;
        return 1 + kind + 4 * shortl + 8 * finish;
    }
    case kCarMirrors:
    {
        const int head = says_any(n, {"Oval", "Classic"}) ? 2 : says_any(n, {"Squared", "Aggressive", "Sport", "Street", "Custom", "Molded"}) ? 1 : 0;
        const int mount = name_says(n, "Conical") ? 1 : name_says(n, "Wire") ? 2 : name_says(n, "Dropped") ? 3 : 0;
        return 1 + head + 3 * mount;
    }
    case kCarRoofScoop:
    {
        const int len = says_any(n, {"Small", "Low Profile", "Oval"}) ? 0 : says_any(n, {"Extended", "Rally", "Specialist"}) ? 2 : 1;
        const int height = name_says(n, "Low Profile") ? 0 : says_any(n, {"Raised", "Specialist", "Race"}) ? 2 : 1;
        const int twin = says_any(n, {"Double", "Scoops"}) ? 1 : 0;
        const int outline = says_any(n, {"Square", "Bolted"}) ? 1 : says_any(n, {"Angled", "Rally", "Race"}) ? 2 : 0;
        return 1 + len + 3 * height + 9 * twin + 18 * outline;
    }
    case kCarSkidplate:
    {
        const int longp = name_says(n, "Long") ? 1 : 0, angled = name_says(n, "Angled") ? 1 : 0;
        const int cut = name_says(n, "Circle") ? 1 : name_says(n, "Horizontal") ? 2 : says_any(n, {"Irregular", "Trail"}) ? 3 : 0;
        const int heavy = says_any(n, {"Heavy", "Rugged", "Off-Road"}) ? 1 : 0;
        return 1 + longp + 2 * angled + 4 * cut + 16 * heavy;
    }
    case kCarTowing:
    {
        if (name_says(n, "Winch")) return 1 + kTowWinch;
        if (name_says(n, "Charm"))
        {
            const int charm = name_says(n, "Stadium") ? 1 : name_says(n, "Triangle") ? 2 : name_says(n, "Heart") ? 3 : name_says(n, "Robust") ? 4 : 0;
            return 1 + kTowCharm + 8 * charm;
        }
        if (name_says(n, "Strap")) return 1 + kTowStrap;
        if (name_says(n, "Hook")) return 1 + kTowHook;
        if (name_says(n, "Ball")) return 1 + kTowBall;
        return 1 + kTowHitch;
    }
    case kCarSnorkel:
    {
        const int cap = name_says(n, "Periscope") ? kSnPeriscope : name_says(n, "Dome") ? kSnDome : says_any(n, {"Flat", "Capped"}) ? kSnFlat
                      : says_any(n, {"Box", "Rugged"}) ? kSnBox : kSnRam;
        return 1 + cap + 5 * (name_says(n, "Tall") ? 1 : 0);
    }
    case kCarHoodCatches:
        return 1 + (says_any(n, {"Modern", "Quick"}) ? 1 : 0);
    case kCarIntakes:
    {
        int kind = kInPipes, count = 2, tall = 0, top = 0;
        if (name_says(n, "Trumpet"))
        {
            kind = kInTrumpets;
            count = name_says(n, "Single") || (name_says(n, "Meshed Trumpet") && !name_says(n, "Double")) ? 0 : says_any(n, {"Twin", "Double"}) ? 1 : 2;
            tall = says_any(n, {"Tall", "Crazy"}) ? 1 : 0;
            top = name_says(n, "Mesh") ? 1 : name_says(n, "Domed") ? 2 : name_says(n, "Covered") ? 3 : 0;
        }
        else if (name_says(n, "Filter"))
        {
            kind = kInFilter;
            count = 0;
            tall = says_any(n, {"Exposed", "Performance"}) ? 1 : 0;
            top = name_says(n, "Pill") ? 1 : name_says(n, "Pan") ? 2 : says_any(n, {"Square", "Casket", "Aerofoil"}) ? 3 : 0;
        }
        else if (name_says(n, "Cover"))
        {
            kind = kInCover;
            count = 0;
            top = name_says(n, "Modern") ? 3 : 0;
        }
        else count = says_any(n, {"Slanted", "Muscle"}) ? 1 : 2;
        return 1 + kind + 4 * count + 12 * tall + 24 * top;
    }
    case kCarLivery:
        if (name_says(n, "Side Stripe")) return 1 + 2;
        if (says_any(n, {"Stripes", "Racer", "Rally"})) return 1 + (name_says(n, "Stripes") ? 0 : 1);
        return by_list;
    default:
        return by_list;
    }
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
        g_mesh.tu = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
        g_mesh.tv = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
        g_mesh.ao = static_cast<float *>(malloc(sizeof(float) * kMaxVerts));
        g_mesh.t = static_cast<Tri *>(malloc(sizeof(Tri) * kMaxTris));
        if (!g_mesh.p || !g_mesh.n || !g_mesh.tu || !g_mesh.tv || !g_mesh.ao || !g_mesh.t)
        {
            free(g_mesh.p);
            free(g_mesh.n);
            free(g_mesh.tu);
            free(g_mesh.tv);
            free(g_mesh.ao);
            free(g_mesh.t);
            g_mesh = Mesh{};
            return;
        }
    }
    if (!g_cache.valid || g_cache.w != w || g_cache.h != h || !same_look(g_cache.look, look)) render(look, w, h);
    if (!g_cache.valid) return;
    // the picture carries its own floor shadow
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
