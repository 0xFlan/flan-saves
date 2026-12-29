// Host check: the app's Wardrobe request built from a real inspect (/tmp/flan-saves/g6/insp.json), written as an edits
// object for backend/tests/golden_dispatch.py --edits. Saves are personal data: nothing here is committed.
#include "model.hpp"
#include "util.hpp"
#include <cstdio>
#include <cstring>

using namespace se;

static GtaState st;
static GtaEdits ed;
static char body[1 << 20];
static char out[131072];

int main(int argc, char **argv)
{
    std::FILE *f = std::fopen("/tmp/flan-saves/g6/insp.json", "rb");
    if (!f) return 1;
    const int n = static_cast<int>(std::fread(body, 1, sizeof body - 1, f));
    std::fclose(f);
    if (!gta_parse_inspect(body, n, st) || !st.wd_ok) { std::fprintf(stderr, "no wardrobe\n"); return 1; }
    if (!st.file[0]) std::strcpy(st.file, "x");
    int added = 0, removed = 0;
    for (int i = 0; i < wd_garment_count() && (added < 3 || removed < 2); ++i)
    {
        if (!(wd_garment(i).who & 1)) continue;
        const unsigned char h = st.wd_have[0][i];
        if (!(h & 1) && added < 3 && !(wd_garment(i).tags & (kWdStory | kWdItemDb | kWdGameData))) { ed.wd_flip[0][i] = 1; ++added; }
        else if ((h & 2) && removed < 2) { ed.wd_flip[0][i] = 1; ++removed; }
    }
    if (argc > 1 && !std::strcmp(argv[1], "all")) { ed.wd_all[1] = true; ed.wd_watches = true; }
    if (argc > 1 && !std::strcmp(argv[1], "garage"))
    {
        int gave = 0, spots = st.gar_free_spots;
        for (int i = 0; i < gar_property_count() && !gave; ++i)
        {
            if (st.gar_prop_known[i] && !st.gar_prop_owned[i] && same_text(gar_property(i).kind, "garage") && gar_property(i).spots >= 2)
            {
                ed.gar_give[i] = true;
                spots += gar_property(i).spots;
                gave = 1;
            }
        }
        for (int i = 0, n = 0; i < gar_model_count() && n < spots; ++i)
        {
            if (!(gar_model(i).flags & kGarExperimental) && (i % 7) == 3) { ed.gar_add[i] = true; ++n; }
        }
        for (int i = 0; i < st.gar_vehicle_count; ++i)
        {
            if (!st.gar_vehicle[i].tracked && same_text(st.gar_vehicle[i].where, "garage")) { ed.gar_remove[i] = true; break; }
        }
        std::fprintf(stderr, "garage edits counted: %d\n", gta_count_edits(st, ed));
        if (!gta_build_apply(st, ed, out, sizeof out)) return 1;
        const char *e = std::strstr(out, "\"edits\":");
        std::fwrite(e + 8, 1, std::strlen(e + 8) - 1, stdout);
        std::printf("\n");
        return 0;
    }
    for (int i = 0; i < wd_outfit_count(); ++i)
    {
        if (wd_outfit(i).who == 0 && !st.wd_outfit_in[i] && !wd_outfit(i).story) { ed.wd_outfit_add[i] = true; break; }
    }
    std::fprintf(stderr, "edits counted: %d\n", gta_count_edits(st, ed));
    if (!gta_build_apply(st, ed, out, sizeof out)) { std::fprintf(stderr, "build failed\n"); return 1; }
    const char *e = std::strstr(out, "\"edits\":");
    const int len = static_cast<int>(std::strlen(e + 8));
    std::fwrite(e + 8, 1, static_cast<size_t>(len - 1), stdout);   // drop the request's closing brace
    std::printf("\n");
    return 0;
}
