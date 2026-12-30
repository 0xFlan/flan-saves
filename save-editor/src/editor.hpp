// Save Editor UI: screens, input and drawing (platform-agnostic).
#pragma once

#include "../../ui/ps5ui.hpp"
#include "backend.hpp"

namespace se
{
// ScePad button bits.
constexpr unsigned kBtnOptions = 0x0008;
constexpr unsigned kBtnUp = 0x0010;
constexpr unsigned kBtnRight = 0x0020;
constexpr unsigned kBtnDown = 0x0040;
constexpr unsigned kBtnLeft = 0x0080;
constexpr unsigned kBtnL2 = 0x0100;
constexpr unsigned kBtnR2 = 0x0200;
constexpr unsigned kBtnL1 = 0x0400;
constexpr unsigned kBtnR1 = 0x0800;
constexpr unsigned kBtnTriangle = 0x1000;
constexpr unsigned kBtnCircle = 0x2000;
constexpr unsigned kBtnCross = 0x4000;
constexpr unsigned kBtnSquare = 0x8000;

struct Platform
{
    void (*play)(ps5ui::Cue cue);
    bool (*submit)(const Job &job);       // false if a job is already running
    bool (*poll)(JobResult &result);      // true once, when a job finished
    void (*progress)(char *out, int capacity);
};

void editor_init(const Platform &platform);
void editor_input(unsigned pressed);
void editor_scroll(float px); // right stick: move the list view, the selection follows only when it leaves it
void editor_update(float dt);
void editor_draw(ps5ui::Surface &surface, const ps5ui::Surface &background);

struct EditorStatus
{
    const char *screen;
    bool backend_online;
    int games;
    int saves;
    int changes;
    bool busy;
};
EditorStatus editor_status();

} // namespace se
