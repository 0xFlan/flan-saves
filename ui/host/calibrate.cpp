// Redraws two Settings captures with ps5ui for side-by-side comparison.
#include "host_support.hpp"
using namespace ps5ui;

int main(int argc, char **argv)
{
    if (argc < 3) { std::fprintf(stderr, "usage: calibrate FONT_DIR OUT_PREFIX\n"); return 2; }
    ps5ui_host::load_fonts(argv[1]);
    Surface bg, s;
    surface_alloc(bg, 1920, 1080);
    surface_alloc(s, 1920, 1080);
    render_background(bg);

    // 1) Settings top level, focus on Accessibility (capture 184415).
    copy_surface(s, bg);
    reset_clip(s);
    draw_text(s, theme::kTitleWeight, theme::kTitleSize, theme::kTitleX, theme::kTitleBaseline, "Settings", theme::kText);
    const char *items[] = {"Guide & Tips, Health & Safety, and Other Information", "Accessibility", "Network", "Users and Accounts", "Family and Parental Controls", "System", "Storage", "Sound", "Screen and Video"};
    for (int i = 0; i < 9; ++i)
    {
        const float top = theme::kListTop + i * theme::kListRowPitch;
        if (i == 1) focus_frame(s, theme::kListFocusX, top, theme::kListFocusRight - theme::kListFocusX, theme::kListRowPitch);
        fill_circle(s, theme::kListIconX, top + theme::kListRowPitch * 0.5f, 15.0f, rgba(255, 255, 255, 230));
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, theme::kListLabelX, top + theme::kRowBaseline, items[i], theme::kText);
        if (i != 0 && i != 1) divider(s, theme::kListLabelX, theme::kListRight, top - 1);
    }
    scrollbar(s, 1630, 186, 486, 0, 9, 18);
    char path[1024];
    std::snprintf(path, sizeof path, "%s-settings.ppm", argv[2]);
    ps5ui_host::write_ppm(path, s);

    // 2) Accessibility, focus on Invert Colors with description (capture 184430).
    copy_surface(s, bg);
    draw_text(s, theme::kTitleWeight, theme::kTitleSize, theme::kTitleX, theme::kTitleBaseline, "Accessibility", theme::kText);
    const char *nav[] = {"Display and Sound", "Screen Reader", "Controllers", "Closed Captions", "Chat Transcription"};
    for (int i = 0; i < 5; ++i)
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, theme::kNavLabelX, theme::kNavTop + i * theme::kNavPitch + theme::kNavBaseline, nav[i], i == 0 ? theme::kText : theme::kDim);
    struct R { const char *l; int kind; const char *v; };
    R rows[] = {{"Zoom",0,""},{"Invert Colors",1,""},{"Color Correction",0,""},{"Text Size",2,"Standard"},{"Bold Text",1,""},{"High Contrast",1,""},{"Show Check Mark on Enabled Settings",1,""},{"Auto-Scroll Speed",2,"Standard"},{"Reduce Motion",1,""}};
    float y = theme::kPaneTop;
    for (int i = 0; i < 9; ++i)
    {
        const bool focused = i == 1;
        const float h = theme::kRowPitch + (focused ? theme::kRowDescExtra : 0);
        if (focused) focus_frame(s, theme::kPaneFocusX, y, theme::kPaneFocusRight - theme::kPaneFocusX, h);
        else if (i > 0 && i != 2) divider(s, theme::kPaneLabelX, theme::kPaneRight, y - 1);
        draw_text(s, theme::kLabelWeight, theme::kLabelSize, theme::kPaneLabelX, y + theme::kRowBaseline, rows[i].l, theme::kText);
        if (focused) draw_text(s, theme::kDescWeight, theme::kDescSize, theme::kPaneLabelX, y + theme::kRowDescBaseline, "Invert the colors on the screen. When enabled, HDR (high dynamic range) is turned off.", theme::kDesc);
        const float cy = y + (focused ? 52.0f : theme::kRowPitch * 0.5f);
        if (rows[i].kind == 1) toggle(s, theme::kPaneRight, cy, 0.0f);
        if (rows[i].kind == 2) draw_text_right(s, theme::kValueWeight, theme::kValueSize, theme::kPaneRight - 4, y + theme::kRowBaseline - 3, rows[i].v, theme::kValue);
        y += h;
    }
    scrollbar(s, theme::kScrollbarX, 186, 700, 0, 9, 13);
    std::snprintf(path, sizeof path, "%s-access.ppm", argv[2]);
    ps5ui_host::write_ppm(path, s);
    return 0;
}
