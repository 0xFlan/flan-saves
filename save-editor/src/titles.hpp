// Every PS4 and PS5 game's name, store region and concept (one concept = one game in every region), from titles.pak
// (tools/make_titles.py) in the app's folder.
#pragma once

namespace se
{
struct TitleInfo
{
    char tid[10];
    unsigned concept;
    char region;          // the content ID's first letter: 'U', 'E', 'J', 'H', 'I', '?'; 'A' / 'W' (make_titles.py REGION_FIX)
    const char *name;     // in the pack, valid while the app runs
};
// The pack's entry for a Title ID; false when the pack or the title isn't there.
bool title_info(const char *tid, TitleInfo *out);
// The other copies of the same game (same concept, same console: PPSA with PPSA, CUSA with CUSA), up to cap.
int title_copies(const char *tid, TitleInfo *out, int cap);
// "US / Americas", "Europe / UK / Australia", "Japan", "Asia", ..., or "Other region".
const char *region_label(char region);
} // namespace se
