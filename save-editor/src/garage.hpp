// The GTA VI Garage catalogue the app shows (vehicle models, edition cars, properties), generated from Save Garage by
// backend/tools/gen_garage.py into garage_catalog.inc. What a save has comes from the inspect's "garage".
#pragma once

namespace se
{
constexpr int kGarMaxModels = 400;
constexpr int kGarMaxEditions = 8;
constexpr int kGarMaxProps = 48;
constexpr int kGarMaxVehicles = 64;

enum GarFlag : unsigned char
{
    kGarExperimental = 1, // never garaged in a game-written save, or built from game data: needs experimental
    kGarCrashWarn = 2,    // players report crashes when it spawns
    kGarCrashCall = 4,    // ... when it is delivered after a call
    kGarEdition = 8,
    kGarPolice = 16
};

struct GarModel
{
    unsigned model;
    const char *label;
    unsigned char cls;
    unsigned char flags;
};

struct GarEdition
{
    unsigned model;
    const char *label, *edition, *garage;
    unsigned char experimental;
};

struct GarProperty
{
    unsigned id;
    const char *label, *kind;
    unsigned char spots; // garage spots it brings
    unsigned char experimental;
};

int gar_model_count();
const GarModel &gar_model(int i);
int gar_find_model(unsigned model);
const char *gar_class_name(int cls);
int gar_edition_count();
const GarEdition &gar_edition(int i);
int gar_property_count();
const GarProperty &gar_property(int i);
int gar_find_property(unsigned id);
} // namespace se
