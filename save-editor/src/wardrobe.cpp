#include "wardrobe.hpp"

namespace se
{
#include "wardrobe_catalog.inc"

static_assert(sizeof kWdGarments / sizeof kWdGarments[0] <= kWdMaxGarments, "raise kWdMaxGarments");
static_assert(sizeof kWdOutfits / sizeof kWdOutfits[0] <= kWdMaxOutfits, "raise kWdMaxOutfits");
static_assert(sizeof kWdCats / sizeof kWdCats[0] == kWdCatCount, "kWdCatCount");

namespace
{
constexpr int kGarments = static_cast<int>(sizeof kWdGarments / sizeof kWdGarments[0]);
int g_by_id[kGarments];
bool g_sorted = false;

void sort_ids()
{
    for (int i = 0; i < kGarments; ++i) g_by_id[i] = i;
    // shell sort by id: no <algorithm> on the console build
    for (int gap = kGarments / 2; gap > 0; gap /= 2)
    {
        for (int i = gap; i < kGarments; ++i)
        {
            const int v = g_by_id[i];
            int j = i;
            while (j >= gap && kWdGarments[g_by_id[j - gap]].id > kWdGarments[v].id)
            {
                g_by_id[j] = g_by_id[j - gap];
                j -= gap;
            }
            g_by_id[j] = v;
        }
    }
    g_sorted = true;
}
} // namespace

int wd_garment_count() { return kGarments; }
const WdGarment &wd_garment(int i) { return kWdGarments[i]; }
const char *wd_cat_name(int cat) { return cat >= 0 && cat < kWdCatCount ? kWdCats[cat] : ""; }
int wd_outfit_count() { return static_cast<int>(sizeof kWdOutfits / sizeof kWdOutfits[0]); }
const WdOutfit &wd_outfit(int i) { return kWdOutfits[i]; }

int wd_find_garment(unsigned id)
{
    if (!g_sorted) sort_ids();
    int lo = 0, hi = kGarments - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        const unsigned v = kWdGarments[g_by_id[mid]].id;
        if (v == id) return g_by_id[mid];
        if (v < id) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

const char *wd_cosmetic_name(unsigned id)
{
    int lo = 0, hi = static_cast<int>(sizeof kWdCosmetics / sizeof kWdCosmetics[0]) - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (kWdCosmetics[mid].id == id) return kWdCosmetics[mid].name;
        if (kWdCosmetics[mid].id < id) lo = mid + 1;
        else hi = mid - 1;
    }
    return nullptr;
}

const char *wd_cosmetic_kind(int kind)
{
    switch (kind)
    {
    case 2: return "Nail polish";
    case 3: return "Hair";
    case 4: return "Make-up";
    case 7: return "Grillz";
    case 8: return "Toenail polish";
    default: return "Shop item";
    }
}

int wd_find_outfit(const char *id, int length)
{
    for (int i = 0; i < wd_outfit_count(); ++i)
    {
        const char *a = kWdOutfits[i].id;
        int k = 0;
        while (k < length && a[k] && a[k] == id[k]) ++k;
        if (k == length && !a[k]) return i;
    }
    return -1;
}
} // namespace se
