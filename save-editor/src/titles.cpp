#include "titles.hpp"

#include "backend.hpp"

#include <cstddef>

extern "C"
{
    void *malloc(std::size_t size);
    void free(void *ptr);
}

namespace se
{
namespace
{
unsigned char *g_pak = nullptr;
unsigned g_count = 0, g_pool = 0;
bool g_tried = false;

unsigned u32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<unsigned>(p[3]) << 24; }

bool load()
{
    if (g_tried) return g_pak != nullptr;
    g_tried = true;
    unsigned char h[16];
    if (file_read_at("titles.pak", 0, reinterpret_cast<char *>(h), 16) != 16 || h[0] != 'F' || h[1] != 'L' || h[2] != 'T' ||
        h[3] != 'P' || u32(h + 4) != 1)
        return false;
    const unsigned count = u32(h + 8), pool = u32(h + 12);
    if (count > 1000000 || pool > (64u << 20)) return false;
    const unsigned size = 12 * count + pool;
    unsigned char *b = static_cast<unsigned char *>(malloc(size + 1));
    if (!b) return false;
    // read in pieces (file_read_at takes an int length)
    for (unsigned at = 0; at < size;)
    {
        const int want = size - at > (1u << 20) ? (1 << 20) : static_cast<int>(size - at);
        if (file_read_at("titles.pak", 16 + static_cast<long long>(at), reinterpret_cast<char *>(b + at), want) != want)
        {
            free(b);
            return false;
        }
        at += static_cast<unsigned>(want);
    }
    b[size] = 0;
    g_pak = b;
    g_count = count;
    g_pool = pool;
    return true;
}

bool key_of(const char *tid, unsigned *key)
{
    if (!tid) return false;
    unsigned prefix;
    if (tid[0] == 'C' && tid[1] == 'U' && tid[2] == 'S' && tid[3] == 'A') prefix = 0;
    else if (tid[0] == 'P' && tid[1] == 'P' && tid[2] == 'S' && tid[3] == 'A') prefix = 1;
    else return false;
    unsigned n = 0;
    for (int i = 4; i < 9; ++i)
    {
        if (tid[i] < '0' || tid[i] > '9') return false;
        n = n * 10 + static_cast<unsigned>(tid[i] - '0');
    }
    *key = prefix << 20 | n;
    return true;
}

void fill(unsigned i, TitleInfo *out)
{
    const unsigned char *e = g_pak + 12 * i;
    const unsigned key = u32(e), packed = u32(e + 8);
    const char *pre = (key >> 20) ? "PPSA" : "CUSA";
    unsigned n = key & 0xFFFFF;
    for (int k = 0; k < 4; ++k) out->tid[k] = pre[k];
    for (int k = 8; k >= 4; --k, n /= 10) out->tid[k] = static_cast<char>('0' + n % 10);
    out->tid[9] = '\0';
    out->concept = u32(e + 4);
    out->region = static_cast<char>(packed & 0xFF);
    const unsigned off = packed >> 8;
    out->name = off < g_pool ? reinterpret_cast<const char *>(g_pak + 12 * g_count + off) : "";
}
} // namespace

bool title_info(const char *tid, TitleInfo *out)
{
    unsigned key;
    if (!key_of(tid, &key) || !load()) return false;
    unsigned lo = 0, hi = g_count;
    while (lo < hi)
    {
        const unsigned mid = (lo + hi) / 2;
        if (u32(g_pak + 12 * mid) < key) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= g_count || u32(g_pak + 12 * lo) != key) return false;
    fill(lo, out);
    return true;
}

namespace
{
// names compared by their letters and digits only, ASCII case ignored ("Dragon's Dogma 2" == "DRAGONS DOGMA 2")
bool same_name(const char *a, const char *b)
{
    auto next = [](const char *&p) -> int {
        while (*p && !((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || (*p & 0x80))) ++p;
        if (!*p) return 0;
        const char c = *p++;
        return c >= 'A' && c <= 'Z' ? c + 32 : static_cast<unsigned char>(c);
    };
    for (;;)
    {
        const int x = next(a), y = next(b);
        if (x != y) return false;
        if (!x) return true;
    }
}
bool has_word(const char *name, const char *word)
{
    for (const char *p = name; *p; ++p)
    {
        const char *a = p, *w = word;
        while (*w && (*a == *w || (*a >= 'A' && *a <= 'Z' && *a + 32 == *w))) ++a, ++w;
        if (!*w) return true;
    }
    return false;
}
// a demo, a test or a trial of the game, sold under the same concept
bool side_product(const char *name)
{
    static const char *const kWords[] = {"test", "demo", "trial", "beta", "character creator", "playtest"};
    for (const char *w : kWords) if (has_word(name, w)) return true;
    return false;
}
} // namespace

int title_copies(const char *tid, TitleInfo *out, int cap)
{
    TitleInfo self;
    if (!title_info(tid, &self) || !self.concept) return 0;
    const unsigned console = self.tid[0] == 'P' ? 1u : 0u;
    // the copies named as this one, then a copy with its own name (a Japanese or Chinese title) in a region that has
    // none named as this one
    bool named_in[128] = {false};
    named_in[static_cast<unsigned char>(self.region) & 127] = true;
    int n = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (unsigned i = 0; i < g_count && n < cap; ++i)
        {
            const unsigned char *e = g_pak + 12 * i;
            if (u32(e + 4) != self.concept || (u32(e) >> 20) != console) continue;
            TitleInfo t;
            fill(i, &t);
            bool same = true;
            for (int k = 0; k < 9; ++k) same = same && t.tid[k] == self.tid[k];
            if (same || side_product(t.name)) continue;
            const bool named = same_name(t.name, self.name);
            if (pass == 0 && named)
            {
                out[n++] = t;
                named_in[static_cast<unsigned char>(t.region) & 127] = true;
            }
            else if (pass == 1 && !named && (t.region == 'J' || t.region == 'H' || t.region == 'K') &&
                     !named_in[static_cast<unsigned char>(t.region) & 127])
            {
                out[n++] = t;
                named_in[static_cast<unsigned char>(t.region) & 127] = true;   // one per region
            }
        }
    return n;
}

const char *region_label(char region)
{
    switch (region)
    {
    case 'U': return "US / Americas";
    case 'E': return "Europe / UK / Australia";
    case 'J': return "Japan";
    case 'H': return "Asia";
    case 'K': return "Korea";
    case 'A': return "Australia / New Zealand";
    case 'W': return "US / Europe / UK";
    default: return "Other region";
    }
}
} // namespace se
