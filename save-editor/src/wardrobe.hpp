// The GTA VI Wardrobe catalogue the app shows (garments and saved outfits), generated from Save Garage by
// backend/tools/gen_wardrobe.py into wardrobe_catalog.inc. What a save owns comes from the inspect's "wardrobe".
#pragma once

namespace se
{
constexpr int kWdMaxGarments = 5120;
constexpr int kWdMaxOutfits = 512;
constexpr int kWdCatCount = 9;

enum WdTag : unsigned char
{
    kWdStory = 1,    // the story gives it: adding it before its mission may clash
    kWdWatch = 2,    // a luxury watch the gang hideouts hand out
    kWdEdited = 4,   // only seen in edited saves: the game may drop it
    kWdItemDb = 8,   // in the game's item database, never seen in a save
    kWdGameData = 16,
    kWdShop = 32     // a story garment the story only sells (Mud Club stall): removable
};

struct WdGarment
{
    unsigned id;
    unsigned char who;   // 1 Lucia, 2 Jason, 3 both
    unsigned char cat;   // kWdCats index
    unsigned char tags;  // WdTag bits
    unsigned short style, colour;
    const char *name;
};

struct WdOutfit
{
    const char *id;      // "l-563e915a"
    unsigned char who;   // 0 Lucia, 1 Jason
    const char *name;
    unsigned char story, tested, pieces;
    const char *note;
};

// the shop cosmetics (hair, make-up, nail polish, grillz): kind 2 nail, 3 hair, 4 make-up, 7 grillz, 8 toenail
struct WdCosmetic
{
    unsigned id;
    unsigned char kind;
    const char *name;
};
const char *wd_cosmetic_name(unsigned id); // null when the catalogue doesn't list it
const char *wd_cosmetic_kind(int kind);

int wd_garment_count();
const WdGarment &wd_garment(int i);
int wd_find_garment(unsigned id); // -1 when the catalogue doesn't have it
const char *wd_cat_name(int cat);
int wd_outfit_count();
const WdOutfit &wd_outfit(int i);
int wd_find_outfit(const char *id, int length);
} // namespace se
