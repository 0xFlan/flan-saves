// A 3D figure for the body sliders: Flan Saves' own mannequin (a woman's and a man's build), shaped by the sliders'
// amounts and drawn with a small software renderer. The part a slider changes can be lit up.
#pragma once

#include "../../ui/ps5ui.hpp"

namespace se
{
// The sliders the figure shows, by the name the save editor gives them ("Chest: volume").
enum BodyControl : int
{
    kBodyButtShape,
    kBodyChestHeight,
    kBodyChestLift,
    kBodyChestVolume,
    kBodyHipHeight,
    kBodyMuscleBack,
    kBodyMuscleBelly,
    kBodyMuscleBiceps,
    kBodyMuscleButt,
    kBodyMuscleCalf,
    kBodyMuscleChest,
    kBodyMuscleForearm,
    kBodyMuscleHip,
    kBodyMuscleNeck,
    kBodyMuscleObliques,
    kBodyMuscleShoulder,
    kBodyMuscleThigh,
    kBodyMuscleTriceps,
    kBodyMuscleUpperArm,
    kBodyThighUpperWidth,
    kBodyWeightBack,
    kBodyWeightBelly,
    kBodyWeightButt,
    kBodyWeightCalf,
    kBodyWeightChest,
    kBodyWeightForearm,
    kBodyWeightHip,
    kBodyWeightNeck,
    kBodyWeightObliques,
    kBodyWeightShoulder,
    kBodyWeightThigh,
    kBodyWeightUpperArm,
    kBodyBreastsPlastic,
    kBodyBreastsSpacing,
    kBodyBellyRoundness,
    kBodyControls
};

struct BodyLook
{
    bool female = true;
    float amount[kBodyControls]{};   // each slider's amount, -1..1 (0 where the character has none)
    ps5ui::Color skin = ps5ui::rgb(178, 122, 90);
    ps5ui::Color hair = ps5ui::rgb(36, 25, 21);
    int highlight = -1;              // a BodyControl to light up, or -1
    float yaw = 0.0f;                // turn, in radians (0 faces the viewer)
};

// The control a slider name means ("Muscle: biceps"), or -1.
int body_control(const char *name);
// Whether the part a control changes is seen best from behind (the butt, the back, the calves).
bool body_control_at_back(int control);
// Draws the figure in the rectangle (it keeps its last picture while nothing changes).
void body_draw(ps5ui::Surface &s, int x, int y, int w, int h, const BodyLook &look, float alpha);
} // namespace se
