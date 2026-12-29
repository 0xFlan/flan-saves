// An on-screen keyboard in the style of the PS5 system keyboard, drawn by the toolkit (no system dialog needed).
// D-pad moves, Cross types, Square deletes, Triangle adds a space, R2 / Done confirms, Circle cancels, L2 toggles
// capitals, and the number row covers digits for number entry.
#pragma once

#include "ps5ui.hpp"

namespace ps5ui
{
struct Keyboard
{
    bool open = false;
    bool numeric = false;     // digits only (value finder, money)
    bool caps = false;
    char title[64]{};
    char text[96]{};
    int length = 0;
    int max_length = 64;
    int row = 0, col = 0;
    float t = 0.0f;
};

void keyboard_open(Keyboard &k, const char *title, const char *initial, bool numeric, int max_length);
// Handles one press (pad bits as the apps use them). Returns 1 when confirmed, -1 when cancelled, 0 otherwise.
// The sound to play for the press is written to cue (Cue::Count when none).
int keyboard_input(Keyboard &k, unsigned pressed, Cue &cue);
void keyboard_update(Keyboard &k, float dt);
void keyboard_draw(Surface &s, const Keyboard &k);
} // namespace ps5ui
