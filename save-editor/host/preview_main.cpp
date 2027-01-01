// Host preview: runs the real editor with a mock backend, replays a script
// of button presses and writes frames to PPM for visual review.
//   preview FONT_DIR OUT_DIR
#include "../../ui/host/host_support.hpp"
#include "../src/editor.hpp"
#include "../src/tr.hpp"
#include "../src/looks_ui.hpp"
#include "../src/picker_ui.hpp"
#include <cstring>
#include <cstdlib>

namespace se { void mock_set_offline(bool); }
using namespace se;

namespace
{
Job g_job;
bool g_has_job = false;
bool submit(const Job &job) { if (g_has_job) return false; g_job = job; g_has_job = true; return true; }
bool poll(JobResult &r)
{
    if (!g_has_job) return false;
    run_job(g_job, r, nullptr);
    g_has_job = false;
    return true;
}
void play(ps5ui::Cue) {}
void progress(char *out, int) { out[0] = '\0'; }
}

// A demo catalog for the picker preview: Jason's people looks, multi-select.
namespace picker_demo
{
bool sel[2000];
const char *title(void *) { return "Demo Catalog"; }
int tabs(void *) { return 2; }
const char *tab_name(void *, int t) { return t ? "Story Cast" : "People"; }
int idx(int t, int i)
{
    int n = 0, k = 0;
    const LookInfo *all = look_catalog(1, &n);
    for (int q = 0; q < n; ++q)
        if ((all[q].flags & kLookGen) && ((all[q].flags & kLookPeople) ? t == 0 : t == 1) && k++ == i) return q;
    return 0;
}
int count(void *, int t)
{
    int n = 0, k = 0;
    const LookInfo *all = look_catalog(1, &n);
    for (int q = 0; q < n; ++q) k += (all[q].flags & kLookGen) && ((all[q].flags & kLookPeople) ? t == 0 : t == 1);
    return k;
}
const char *label(void *, int t, int i) { int n; return look_catalog(1, &n)[idx(t, i)].name; }
const char *value(void *, int t, int i) { return sel[idx(t, i)] ? "Selected" : ""; }
bool on(void *, int t, int i) { return sel[idx(t, i)]; }
void toggle(void *, int t, int i) { sel[idx(t, i)] = !sel[idx(t, i)]; }
void details(void *, int t, int i, char *title, int cap, char lines[6][96], int *nl, char *note, int ncap)
{
    int n; const LookInfo &l = look_catalog(1, &n)[idx(t, i)];
    std::snprintf(title, cap, "%s", l.name);
    std::snprintf(lines[0], 96, "Face pieces|%d", l.face);
    std::snprintf(lines[1], 96, "Hair|%s", l.hair[0] ? l.hair : "Included");
    *nl = 2;
    std::snprintf(note, ncap, "A demo of the catalog browser.");
}
void footer(void *, char *out, int cap) { int k = 0; for (bool b : sel) k += b; std::snprintf(out, cap, "%d selected", k); }
}

int main(int argc, char **argv)
{
    if (const char *lang = std::getenv("FLAN_LANG")) se::tr_init(std::atoi(lang)); // the system's language number
    if (argc < 3) { std::fprintf(stderr, "usage: preview FONT_DIR OUT_DIR\n"); return 2; }
    ps5ui_host::load_fonts(argv[1]);
    ps5ui::Surface bg, s;
    ps5ui::surface_alloc(bg, 1920, 1080);
    ps5ui::surface_alloc(s, 1920, 1080);
    ps5ui::render_background(bg);
    editor_init(Platform{play, submit, poll, progress});

    struct Step { unsigned button; const char *shot; };
    // Each step: press a button, then settle ~0.6 s; optional screenshot.
    const Step script[] = {
        {0, "01-saves"},
        {kBtnRight, "02-saves-pane"},
        {kBtnDown, nullptr},
        {kBtnCross, "03-editor-money-nav"},
        {kBtnRight, "04-money-pane"},
        {kBtnCross, "05-number-editor"},
        {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnRight, nullptr}, {kBtnUp, "06-number-edited"},
        {kBtnCross, "07-money-edited"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "08-health"},
        {kBtnDown, nullptr}, {kBtnCross, "09-armour-on"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "10-cheats"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "11-cheats-scrolled"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, "12-time-choice"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "13-time-set"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "14-backups"},
        {kBtnLeft, nullptr}, {kBtnCircle, "15-discard-dialog"},
        {kBtnRight, nullptr}, {kBtnCross, nullptr},
        {kBtnTriangle, "16-saved-toast"},
        {kBtnLeft, nullptr}, {kBtnLeft, nullptr}, {kBtnCircle, "17-back-home"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "18-ror-saves"},
        {kBtnCross, "19-unsupported"},
    };
    const Step stats_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr},         // open Autosave
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},    // Money -> Stats
        {kBtnRight, "s1-stats-top"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, "s2-stats-skills"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "s3-stats-time"},
        {kBtnCross, "s4-stats-number"},
        {kBtnUp, nullptr}, {kBtnCross, "s5-stats-edited"},
    };
    const Step world_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnCross, nullptr},                                   // open Story Save 4
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnRight, nullptr}, {kBtnDown, "w1-world"},
        {kBtnCross, "w2-map-on"}, {kBtnDown, nullptr}, {kBtnCross, "w3-leave-choice"},
    };
    const Step items_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr},                     // open Autosave
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr},                // Weapons and Items
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "i1-ammo"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "i3-missing-lucia"},
        {kBtnCross, "i4-missing-on"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "i5-missing-jason"},
        {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr},
        {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr},
        {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, // Cheats
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, "i2-cheat-code"},
    };
    const Step looks_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr},                     // open Autosave
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "l1-looks-pane"},
        {kBtnDown, nullptr}, {kBtnCross, "l2-browser"},
        {kBtnRight, nullptr}, {kBtnRight, "l3-browser-mandy"},
        {kBtnR1, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "l4-story-cast"},
        {kBtnR1, "l5-people"},
        {kBtnL1, nullptr}, {kBtnL1, nullptr}, {kBtnRight, nullptr}, {kBtnCross, "l6-sheet"},
        {kBtnUp, nullptr}, {kBtnCross, "l7-sheet-toggle"}, {kBtnDown, nullptr}, {kBtnCross, "l8-picked"},
    };
    const Step money_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnRight, "m1-money"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "m2-stacks-on"}, {kBtnDown, "m3-repair"},
    };
    if (argc > 3 && std::strcmp(argv[3], "picker") == 0)
    {
        PickerProvider pv{};
        pv.title = picker_demo::title; pv.tab_count = picker_demo::tabs; pv.tab_name = picker_demo::tab_name;
        pv.count = picker_demo::count; pv.label = picker_demo::label; pv.value = picker_demo::value;
        pv.on = picker_demo::on; pv.toggle = picker_demo::toggle; pv.details = picker_demo::details; pv.footer = picker_demo::footer;
        // open an editor first (the picker draws on the editor page)
        const unsigned open_steps[] = {0, kBtnRight, kBtnCross};
        for (unsigned b : open_steps) { editor_input(b); for (int i = 0; i < 36; ++i) editor_update(1.0f / 60.0f); }
        picker_open(pv, nullptr, nullptr);
        const struct { unsigned b; const char *shot; } ps[] = {
            {0, "p1-list"}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "p2-selected"},
            {kBtnTriangle, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "p3-keyboard"},
            {kBtnR2, "p4-filtered"}, {kBtnR1, "p5-tab2"}};
        char path2[1024];
        for (auto &st : ps)
        {
            editor_input(st.b);
            for (int i = 0; i < 30; ++i) editor_update(1.0f / 60.0f);
            if (st.shot) { editor_draw(s, bg); std::snprintf(path2, sizeof path2, "%s/%s.ppm", argv[2], st.shot); ps5ui_host::write_ppm(path2, s); }
        }
        return 0;
    }
    const Step notes_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnTriangle, "n1-note-keyboard"}, {kBtnCross, nullptr}, {kBtnRight, nullptr},
        {kBtnCross, nullptr}, {kBtnTriangle, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnR2, "n2-noted"},
    };
    const Step ron_script[] = {
        {0, "r0-home"}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnRight, "r1-ron"},
        {kBtnDown, nullptr}, {kBtnCross, "r2-enum"}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnCross, "r3-edited"},
    };
    const Step dd2_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, "d0-groups"}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnRight, "d1-skills"}, {kBtnCross, "d2-skill-picker"}, {kBtnDown, nullptr}, {kBtnCross, "d3-picked"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "d4-augment-picker"},
        {kBtnR1, "d5-augment-tab2"}, {kBtnCircle, nullptr}, {kBtnLeft, nullptr}, {kBtnUp, nullptr}, {kBtnUp, nullptr}, {kBtnRight, "d6-vocation"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "d7-vocation-picker"},
    };
    const Step uv_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, "u0-suggested"}, {kBtnRight, "u1-suggested-pane"}, {kBtnLeft, nullptr},
        {kBtnDown, nullptr}, {kBtnRight, "u2-inventory"}, {kBtnLeft, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "u3-about"}, {kBtnLeft, nullptr}, {kBtnDown, nullptr},
        {kBtnRight, "u4-savedata"}, {kBtnCross, "u5-files"}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "u6-file-root"},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "u7-level-number"}, {kBtnUp, nullptr}, {kBtnCross, "u8-staged"},
        {kBtnCircle, "u9-savedata-pane"},
    };
    const Step uvs_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "s0-character"},
        {kBtnCross, "s1-keyboard"}, {kBtnCross, nullptr}, {kBtnCross, nullptr}, {kBtnR2, "s2-typed"}, {kBtnOptions, "s3-done"},
    };
    // the Save Data search: Search Save Data, type "a", the results, go to the first one
    const Step find_script[] = {
        {0, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, "f0-files"}, {kBtnCross, "f1-keyboard"}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnR2, "f2-found"},
        {kBtnDown, nullptr}, {kBtnDown, "f3-first"}, {kBtnCross, "f4-there"}, {kBtnCross, "f5-text"},
    };
    const Step about_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "a0-about-nav"},
        {kBtnRight, "a1-about-pane"},
    };
    const Step guns_script[] = {
        {0, "g0-home"}, {kBtnDown, nullptr}, {kBtnRight, "g0-pane"}, {kBtnCross, "g0-open"}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnRight, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "g1-guns-rows"}, {kBtnCross, "g2-guns-picker"},
        {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "g3-picked"}, {kBtnR1, "g4-jason"},
        {kBtnCircle, "g5-pane"},
    };
    const Step body_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnRight, "b1-body"}, {kBtnCross, "b2-skills-number"}, {kBtnTriangle, nullptr}, {kBtnCross, "b3-edited"},
    };
    const Step wd_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "w0-nav"}, {kBtnRight, "w1-pane"}, {kBtnCross, "w2-clothes"},
        {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "w3-picked"}, {kBtnR1, "w4-bottoms"}, {kBtnL1, nullptr}, {kBtnL1, "w4b-other"},
        {kBtnCircle, "w5-pane"}, {kBtnDown, nullptr}, {kBtnCross, "w6-all"}, {kBtnDown, nullptr}, {kBtnCross, "w7-outfits"},
        {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "w8-outfits-full"},
        {kBtnCircle, "w9-pane"}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "w10-salon-row"},
        {kBtnCross, "w11-salon"}, {kBtnCross, "w12-natural"}, {kBtnCircle, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "w13-shop"},
        {kBtnCross, nullptr}, {kBtnCircle, "w14-pane"},
    };
    const Step gar_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "c0-nav"}, {kBtnRight, "c1-pane"},
        {kBtnCross, "c2-add"}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, "c3-picked"}, {kBtnR1, nullptr}, {kBtnR1, "c4-editions"}, {kBtnCircle, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, "c5-props"}, {kBtnDown, nullptr}, {kBtnCross, "c6-given"}, {kBtnCircle, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, "c7-vehicles"}, {kBtnCross, "c8-remove"}, {kBtnCircle, "c9-pane"},
    };
    const Step cmp_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, "p0-nav"},
        {kBtnRight, "p1-pane"}, {kBtnDown, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, "p2-picked"},
    };
    const Step wx_script[] = {
        {0, nullptr}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, "x0-nav"}, {kBtnRight, "x1-pane"}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "x2-pane"}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnCross, "x3-contacts"}, {kBtnCross, nullptr}, {kBtnR1, nullptr}, {kBtnCross, "x4-added"}, {kBtnCircle, nullptr},
        {kBtnDown, nullptr}, {kBtnCross, "x5-teleport"}, {kBtnDown, nullptr}, {kBtnCross, "x6-picked"}, {kBtnCircle, "x7-pane"},
    };
    const Step raw_script[] = {
        {0, "s-home"}, {kBtnDown, nullptr}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, "s0-nav"}, {kBtnRight, "s1-pane"}, {kBtnCross, "s2-sections"}, {kBtnDown, nullptr},
        {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnDown, nullptr}, {kBtnCross, "s3-node"}, {kBtnDown, nullptr},
        {kBtnCross, "s4-deeper"}, {kBtnDown, nullptr}, {kBtnCross, "s5-picked"}, {kBtnCircle, nullptr}, {kBtnCircle, "s6-pane"},
    };
    // README shots (run with FLAN_DEMO=1)
    const Step readme_script[] = {
        {0, "readme-1-home"}, {kBtnRight, nullptr}, {kBtnCross, nullptr}, {kBtnRight, "readme-2-editor"},
        {kBtnCross, nullptr}, {kBtnUp, "readme-3-number"}, {kBtnCross, "readme-4-pending"},
        {kBtnLeft, nullptr}, {kBtnDown, nullptr}, {kBtnRight, "readme-5-character"}, {kBtnCross, "readme-6-keyboard"},
    };
    // real GAME SAVE PREFIX [GROUPS]: pick game GAME (0-based) and its save SAVE, then shoot each group's pane
    if (argc > 6 && std::strcmp(argv[3], "real") == 0)
    {
        char rp[1024];
        auto go = [&](unsigned b, const char *shot) {
            editor_input(b);
            for (int i = 0; i < 40; ++i) editor_update(1.0f / 60.0f);
            if (shot) { editor_draw(s, bg); std::snprintf(rp, sizeof rp, "%s/%s-%s.ppm", argv[2], argv[6], shot); ps5ui_host::write_ppm(rp, s); }
        };
        go(0, nullptr);
        for (int i = 0; i < std::atoi(argv[4]); ++i) go(kBtnDown, nullptr);
        go(kBtnRight, nullptr);
        for (int i = 0; i < std::atoi(argv[5]); ++i) go(kBtnDown, nullptr);
        go(0, "home");
        if (argc > 8 && std::strcmp(argv[8], "usbopts") == 0)
        {
            // a save on a USB drive: Options, Install on This Console, the first user, Install
            go(kBtnOptions, "u0-options");
            go(kBtnCross, "u1-users");
            go(kBtnCross, "u2-confirm");
            go(kBtnCross, "u3-done");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "all") == 0)
        {
            // Options away from a save: Back Up Everything (confirm, done), then Install Everything (user, confirm, done)
            go(kBtnLeft, "a0-nav");
            go(kBtnOptions, "a1-menu");
            go(kBtnCross, nullptr); go(kBtnDown, nullptr);
            go(kBtnCross, "a2-confirm");
            go(kBtnCross, "a3-done");
            go(kBtnCross, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnCross, "a4-users");
            go(kBtnCross, "a5-confirm");
            go(kBtnCross, "a6-done");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "pc") == 0)
        {
            // Options away from a save: Back Up Everything, To a Computer (the steps when none is connected, or the
            // computers), the confirm, the result
            go(kBtnLeft, nullptr);
            go(kBtnOptions, nullptr); go(kBtnCross, "p0-where");
            go(kBtnCross, "p1-computers");
            if (!std::getenv("FLAN_PC")) { go(kBtnCross, "p1b-again"); return 0; }
            go(kBtnDown, nullptr); go(kBtnDown, "p2-another"); go(kBtnCross, "p3-setup"); go(kBtnCircle, nullptr);
            go(kBtnOptions, nullptr); go(kBtnCross, nullptr); go(kBtnCross, nullptr);
            go(kBtnCross, "p4-confirm");
            go(kBtnCross, "p5-done");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "pcin") == 0)
        {
            // Options away from a save: Install Everything from a Computer, the user, the computer, the confirm
            go(kBtnLeft, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, "i0-menu");
            go(kBtnCross, "i1-users");
            go(kBtnCross, "i2-computers");
            go(kBtnCross, "i3-confirm");
            go(kBtnCross, "i4-result");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "bring") == 0)
        {
            // Options, Bring In Files, the first source, the plan, the result
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnDown, "b0-options");
            go(kBtnCross, "b1-sources");
            go(kBtnCross, "b2-plan");
            go(kBtnCross, "b3-done");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "trash") == 0)
        {
            // Options away from a save: Trash (put back, empty), Bring Back a Replaced Save; then Delete on a save
            go(kBtnLeft, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnDown, "t0-menu");
            go(kBtnCross, "t1-trash"); go(kBtnCross, "t2-confirm"); go(kBtnCross, "t3-done"); go(kBtnCross, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr);
            go(kBtnCross, "t4-replaced"); go(kBtnCross, "t5-confirm"); go(kBtnCross, "t6-done"); go(kBtnCross, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnCross, nullptr);
            go(kBtnDown, nullptr); go(kBtnDown, "t7-empty"); go(kBtnCross, "t8-confirm"); go(kBtnCross, "t9-done"); go(kBtnCross, nullptr);
            go(kBtnRight, nullptr);
            go(kBtnOptions, nullptr); for (int i = 0; i < 5; ++i) go(kBtnDown, nullptr);
            go(0, "ta-options");
            go(kBtnCross, "tb-confirm"); go(kBtnCross, "tc-done");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "logs") == 0)
        {
            // Save a Log: from the game list (Options, the menu's last item, the result), then from a save's Options
            go(kBtnLeft, "l0-nav");
            go(kBtnOptions, nullptr); go(kBtnUp, "l1-ask");
            go(kBtnCross, "l2-saved");
            go(kBtnCross, nullptr);
            go(kBtnRight, nullptr);
            go(kBtnOptions, nullptr); go(kBtnUp, "l3-options");
            go(kBtnCross, "l4-saved");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "opts") == 0)
        {
            go(kBtnOptions, "o0-options");
            go(kBtnDown, nullptr); go(kBtnCross, "o1-accounts");
            go(kBtnCross, "o2-confirm"); go(kBtnCircle, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnCross, "o3-region");
            go(kBtnCross, "o4-region-confirm"); go(kBtnCross, "o5-copied"); go(kBtnCross, nullptr);
            go(kBtnOptions, nullptr); go(kBtnDown, nullptr); go(kBtnCross, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr);
            go(kBtnCross, "o6-keyboard");
            go(kBtnCircle, nullptr); go(kBtnCircle, nullptr);
            go(kBtnOptions, nullptr); go(kBtnCross, "o7-exported");
            go(kBtnDown, nullptr); go(kBtnCross, "o8-usb");
            for (int i = 0; i < 90; ++i) editor_update(1.0f / 60.0f);
            go(0, "o9-usb-done");
            return 0;
        }
        go(kBtnCross, "nav");
        if (argc > 8 && std::strcmp(argv[8], "stick") == 0)
        {
            // open group argv[7], select its 3rd row, scroll the stick down, then back up
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr); go(kBtnDown, nullptr); go(kBtnDown, "st0-start");
            for (int i = 0; i < 30; ++i) { editor_scroll(20.0f); editor_update(1.0f / 60.0f); }
            go(0, "st1-down");
            for (int i = 0; i < 400; ++i) { editor_scroll(36.0f); editor_update(1.0f / 60.0f); }
            go(0, "st2-bottom");
            for (int i = 0; i < 20; ++i) { editor_scroll(-20.0f); editor_update(1.0f / 60.0f); }
            go(0, "st3-up");
            go(kBtnDown, "st4-dpad");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "toggles") == 0)
        {
            // open group argv[7], switch every row on (Cross, Down), then save
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr);
            for (int i = 0; i < 40; ++i) { go(kBtnCross, nullptr); go(kBtnDown, nullptr); }
            go(0, "t0-all");
            go(kBtnTriangle, "t1-saved");
            return 0;
        }
        if (argc > 9 && std::strcmp(argv[8], "mods") == 0)
        {
            // Garage (group argv[7]): Mod a Car, the car argv[9] down the list, a finish, then the next tab's second row
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr);
            go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr);
            go(kBtnCross, "m0-cars");
            for (int i = 0; i < std::atoi(argv[9]); ++i) go(kBtnDown, nullptr);
            go(kBtnCross, "m1-paint");
            go(kBtnDown, nullptr); go(kBtnCross, "m2-finish");
            go(kBtnR1, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnCross, "m3-bumper");
            go(kBtnCircle, "m4-garage");
            go(kBtnTriangle, "m5-saved");
            return 0;
        }
        if (argc > 10 && std::strcmp(argv[8], "slide") == 0)
        {
            // open group argv[7], step argv[9] rows down, move the slider there argv[10] stops (minus: left), save
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr);
            for (int i = 0; i < std::atoi(argv[9]); ++i) go(kBtnDown, nullptr);
            const int n = std::atoi(argv[10]);
            for (int i = 0; i < (n < 0 ? -n : n); ++i) go(n < 0 ? kBtnLeft : kBtnRight, nullptr);
            go(kBtnDown, nullptr);
            go(kBtnRight, nullptr);
            go(kBtnUp, "s0-slid");
            go(kBtnTriangle, "s1-saved");
            return 0;
        }
        if (argc > 9 && std::strcmp(argv[8], "toggle") == 0)
        {
            // open group argv[7], switch on only the row argv[9] steps down, then save
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr);
            for (int i = 0; i < std::atoi(argv[9]); ++i) go(kBtnDown, nullptr);
            go(kBtnCross, "t0-one");
            go(kBtnTriangle, "t1-saved");
            return 0;
        }
        if (argc > 8 && std::strcmp(argv[8], "days") == 0)
        {
            // open group argv[7] (World), Days Later's dropdown, pick 3 days
            for (int g = 0; g < std::atoi(argv[7]); ++g) go(kBtnDown, nullptr);
            go(kBtnRight, nullptr); go(kBtnDown, nullptr); go(kBtnCross, "d0-choice");
            go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnDown, nullptr); go(kBtnCross, "d1-picked");
            go(kBtnTriangle, "d2-review");
            return 0;
        }
        const int groups = argc > 7 ? std::atoi(argv[7]) : 6;
        char name[16];
        for (int g = 0; g < groups; ++g)
        {
            if (g) { go(kBtnLeft, nullptr); go(kBtnDown, nullptr); }
            std::snprintf(name, sizeof name, "g%d", g);
            go(kBtnRight, name);
        }
        return 0;
    }
    if (argc > 3 && std::strcmp(argv[3], "readme") == 0)
    {
        char rp[1024];
        for (const Step &st : readme_script)
        {
            editor_input(st.button);
            for (int i = 0; i < 36; ++i) editor_update(1.0f / 60.0f);
            if (st.shot) { editor_draw(s, bg); std::snprintf(rp, sizeof rp, "%s/%s.ppm", argv[2], st.shot); ps5ui_host::write_ppm(rp, s); }
        }
        return 0;
    }
    const bool raw_mode = argc > 3 && std::strcmp(argv[3], "raw") == 0;
    const bool wx_mode = argc > 3 && std::strcmp(argv[3], "worldx") == 0;
    const bool cmp_mode = argc > 3 && std::strcmp(argv[3], "completion") == 0;
    const bool gar_mode = argc > 3 && std::strcmp(argv[3], "garage") == 0;
    const bool wd_mode = argc > 3 && std::strcmp(argv[3], "wardrobe") == 0;
    const bool body_mode = argc > 3 && std::strcmp(argv[3], "body") == 0;
    const bool guns_mode = argc > 3 && std::strcmp(argv[3], "guns") == 0;
    const bool ron_mode = argc > 3 && std::strcmp(argv[3], "ron") == 0;
    const bool dd2_mode = argc > 3 && std::strcmp(argv[3], "dd2") == 0;
    const bool uv_mode = argc > 3 && std::strcmp(argv[3], "uv") == 0;
    const bool about_mode = argc > 3 && std::strcmp(argv[3], "about") == 0;
    const bool uvs_mode = argc > 3 && std::strcmp(argv[3], "uvs") == 0;
    const bool notes_mode = argc > 3 && std::strcmp(argv[3], "notes") == 0;
    const bool money_mode = argc > 3 && std::strcmp(argv[3], "money") == 0;
    const bool looks_mode = argc > 3 && std::strcmp(argv[3], "looks") == 0;
    const bool stats_mode = argc > 3 && std::strcmp(argv[3], "stats") == 0;
    const bool world_mode = argc > 3 && std::strcmp(argv[3], "world") == 0;
    const bool items_mode = argc > 3 && std::strcmp(argv[3], "items") == 0;
    const bool find_mode = argc > 3 && std::strcmp(argv[3], "find") == 0;
    const Step *steps = find_mode ? find_script : raw_mode ? raw_script : wx_mode ? wx_script : cmp_mode ? cmp_script : gar_mode ? gar_script : wd_mode ? wd_script : body_mode ? body_script : guns_mode ? guns_script : about_mode ? about_script : uvs_mode ? uvs_script : uv_mode ? uv_script : dd2_mode ? dd2_script : ron_mode ? ron_script : notes_mode ? notes_script : money_mode ? money_script : looks_mode ? looks_script : items_mode ? items_script : world_mode ? world_script : (stats_mode ? stats_script : script);
    const int nsteps = find_mode ? static_cast<int>(sizeof find_script / sizeof find_script[0])
                     : raw_mode ? static_cast<int>(sizeof raw_script / sizeof raw_script[0])
                     : wx_mode ? static_cast<int>(sizeof wx_script / sizeof wx_script[0])
                     : cmp_mode ? static_cast<int>(sizeof cmp_script / sizeof cmp_script[0])
                     : gar_mode ? static_cast<int>(sizeof gar_script / sizeof gar_script[0])
                     : wd_mode ? static_cast<int>(sizeof wd_script / sizeof wd_script[0])
                     : body_mode ? static_cast<int>(sizeof body_script / sizeof body_script[0])
                     : guns_mode ? static_cast<int>(sizeof guns_script / sizeof guns_script[0])
                     : about_mode ? static_cast<int>(sizeof about_script / sizeof about_script[0])
                     : uvs_mode ? static_cast<int>(sizeof uvs_script / sizeof uvs_script[0])
                     : uv_mode ? static_cast<int>(sizeof uv_script / sizeof uv_script[0])
                     : dd2_mode ? static_cast<int>(sizeof dd2_script / sizeof dd2_script[0])
                     : ron_mode ? static_cast<int>(sizeof ron_script / sizeof ron_script[0])
                     : notes_mode ? static_cast<int>(sizeof notes_script / sizeof notes_script[0])
                     : money_mode ? static_cast<int>(sizeof money_script / sizeof money_script[0])
                     : looks_mode ? static_cast<int>(sizeof looks_script / sizeof looks_script[0])
                     : items_mode ? static_cast<int>(sizeof items_script / sizeof items_script[0])
                     : world_mode ? static_cast<int>(sizeof world_script / sizeof world_script[0])
                     : stats_mode ? static_cast<int>(sizeof stats_script / sizeof stats_script[0])
                                  : static_cast<int>(sizeof script / sizeof script[0]);
    char path[1024];
    int frame = 0;
    for (int si = 0; si < nsteps; ++si)
    {
        const Step &step = steps[si];
        editor_input(step.button);
        for (int i = 0; i < 36; ++i) editor_update(1.0f / 60.0f);
        ++frame;
        if (step.shot)
        {
            editor_draw(s, bg);
            std::snprintf(path, sizeof path, "%s/%s.ppm", argv[2], step.shot);
            ps5ui_host::write_ppm(path, s);
        }
    }
    // Mid-transition and busy frames for motion review.
    return 0;
}
