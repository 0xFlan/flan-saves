// A full-screen catalog browser in the PS5 Settings style, for long lists the editor's panes can't hold: garments,
// vehicles, every stat, collectibles. Tabs switched with L1/R1, Settings rows (switches for multi-select, or plain
// rows that pick one), Square jumps to the next letter, and a details panel. A feature supplies a Provider.
#pragma once

#include "../../ui/ps5ui.hpp"

namespace se
{
struct PickerProvider
{
    // Title ("Lucia's Wardrobe") and tabs ("Tops", "Shoes", ...).
    const char *(*title)(void *ctx);
    int (*tab_count)(void *ctx);
    const char *(*tab_name)(void *ctx, int tab);
    // Items of a tab, in display order.
    int (*count)(void *ctx, int tab);
    const char *(*label)(void *ctx, int tab, int i);
    // Text on the right of the row ("Owned", "$12,500"); may return "" (optional, may be null).
    const char *(*value)(void *ctx, int tab, int i);
    // Multi-select: is the item switched on, can it be changed; toggling flips it (optional, may be null for single pick).
    bool (*on)(void *ctx, int tab, int i);
    bool (*enabled)(void *ctx, int tab, int i);
    void (*toggle)(void *ctx, int tab, int i);
    // Single pick (used when toggle is null): returns true to close the browser.
    bool (*pick)(void *ctx, int tab, int i);
    // Details panel lines for the focused item (title, then up to 6 "label|value" lines and a note); optional.
    void (*details)(void *ctx, int tab, int i, char *title, int title_cap, char lines[6][96], int *line_count,
                    char *note, int note_cap);
    // An optional RGB picture (w x h) for the focused item (portrait, vehicle); null for none.
    const unsigned char *(*picture)(void *ctx, int tab, int i, int *w, int *h);
    // Optional art at the top of the details panel (a photo, the 3D car), drawn at (x, y) and w wide: returns the
    // height it used, 0 for none (then the picture above, if any, is used).
    float (*art)(void *ctx, int tab, int i, ps5ui::Surface &s, float x, float y, float w, float alpha);
    // A line under the list ("3 selected"); optional.
    void (*footer)(void *ctx, char *out, int cap);
    // Where the browser opens (the current choice): returns the item and sets *tab; -1 for the top (optional).
    int (*initial)(void *ctx, int *tab);
};

void picker_open(const PickerProvider &provider, void *ctx, void (*play)(ps5ui::Cue));
bool picker_is_open();
// Returns true when the browser closed this press.
bool picker_input(unsigned pressed);
void picker_scroll(float px); // right stick
void picker_update(float dt);
void picker_draw(ps5ui::Surface &s);
} // namespace se
