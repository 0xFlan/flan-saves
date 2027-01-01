// A 3D car for the Garage's mod screen: Flan Saves' own drawing (not the game's model), one shape per kind of car,
// painted with the chosen finish and carrying the parts the mod slots fit. The part being picked can be lit up.
#pragma once

#include "../../ui/ps5ui.hpp"

namespace se
{
// The parts the drawing can show, by what they are on a car.
enum CarPart : int
{
    kCarBumperF,
    kCarBumperR,
    kCarSplitter,
    kCarSkirts,
    kCarSpoiler,
    kCarRoofSpoiler,
    kCarDiffuser,
    kCarBonnet,
    kCarIntakes,
    kCarExhaust,
    kCarGrille,
    kCarBullbar,
    kCarSkidplate,
    kCarSnorkel,
    kCarWings,
    kCarMirrors,
    kCarRoof,
    kCarRoofRack,
    kCarRoofLights,
    kCarAerial,
    kCarTowing,
    kCarBed,
    kCarLivery,
    kCarPlate,
    kCarSideSteps,
    kCarCanards,
    kCarRoofScoop,
    kCarRollcage,
    kCarTrim,
    kCarHoodCatches,
    kCarParts
};

// Everything else a slot can change that shows on the car (wheels, lights, the slot's own colour).
enum CarView : int
{
    kViewPaint = -2,
    kViewNone = -1
};

struct CarLook
{
    int shape = 0;                         // car_shape_of_class()
    unsigned model = 0;                    // the garage model: its own shape when the drawing knows it
    ps5ui::Color paint = ps5ui::rgb(160, 164, 172);
    // the paint finish: 0 gloss, 1 metallic, 2 matte, 3 satin, 4 chrome, 5 brushed metal, 6 colour shift
    int finish = 0;
    float flakes = 0.0f;                   // 0 none .. 1 large
    float shift = 0.0f;                    // colour shift strength
    unsigned char part[kCarParts]{};       // 0 none fitted, else the part's style (1 = the first option)
    bool tint_set[kCarParts]{};            // a respray slot's colour on that part
    ps5ui::Color tint[kCarParts]{};
    int rim_style = 1;                     // 0 none read; spokes and look come from it
    ps5ui::Color rim = ps5ui::rgb(190, 192, 198);
    float rim_size = 0.0f;                 // -1 .. 1 around the car's own
    bool tyre_letters = false;
    ps5ui::Color caliper = ps5ui::rgb(60, 60, 64);
    ps5ui::Color light_front = ps5ui::rgb(235, 240, 255), light_rear = ps5ui::rgb(200, 30, 30);
    ps5ui::Color livery = ps5ui::rgb(240, 240, 240);
    int highlight = kViewNone;             // a CarPart to light up, kViewNone, or kCarParts + n for the extras below
    float yaw = 0.6f;                      // turn, in radians (0: side on, front to the right)
};
// highlight values past the parts
constexpr int kCarHlWheels = kCarParts, kCarHlLightsF = kCarParts + 1, kCarHlLightsR = kCarParts + 2,
              kCarHlCalipers = kCarParts + 3;

// Whether the drawing has the model's own shape (car_models.inc); false: none (it draws its class's) or photo only.
bool car_model_known(unsigned model, bool *photo_only);
// The style a part slot's option draws in (CarLook::part), from the option's catalogue name ("Single Bash Bar", "GT Wing",
// "Folded Away Roof", "Dual Square Exhausts"); by its place in the list when the name says nothing; 0 for a removal.
int car_part_style(int part, const char *name, int index);
// The drawing's shape for a garage.hpp class name ("Sports", "Pickups"), or -1 for one it doesn't draw (bikes, boats).
int car_shape_of_class(const char *class_name);
// What a mod slot ("bumper_f", "respray_ext_bonnet") shows as: *part a CarPart or -1, *hl what to light up, *rear true
// when the slot is at the back (the car turns round). Returns false for a slot that doesn't show on the outside.
bool car_slot_view(const char *slot, int *part, int *hl, bool *rear);
// A colour named in a part's name ("Anodized Red", "Large Plain Dry Carbon", "50% Black Tint"); false for none.
bool car_colour_of_name(const char *name, ps5ui::Color *out);
// Draws the car in the rectangle (it keeps its last picture while nothing changes).
void car_draw(ps5ui::Surface &s, int x, int y, int w, int h, const CarLook &look, float alpha);

// cars.pak (packs/, made by tools/make_carpics.py) in the app's folder: a photo of each model, 320 x 180.
// The decoded photo (RGB), or null when the pack hasn't got the model (or it isn't decoded yet this frame).
const unsigned char *car_photo(unsigned model, int *w, int *h);
// Draws a photo scaled into the rectangle, with rounded corners.
void car_photo_draw(ps5ui::Surface &s, const unsigned char *rgb, int pw, int ph, float x, float y, float w, float h, float alpha);
// The car's own colour, read off the middle of its photo.
ps5ui::Color car_photo_colour(const unsigned char *rgb, int pw, int ph);
} // namespace se
