#include "garage.hpp"

namespace se
{
#include "garage_catalog.inc"

static_assert(sizeof kGarModels / sizeof kGarModels[0] <= kGarMaxModels, "raise kGarMaxModels");
static_assert(sizeof kGarEditions / sizeof kGarEditions[0] <= kGarMaxEditions, "raise kGarMaxEditions");
static_assert(sizeof kGarProperties / sizeof kGarProperties[0] <= kGarMaxProps, "raise kGarMaxProps");

int gar_model_count() { return static_cast<int>(sizeof kGarModels / sizeof kGarModels[0]); }
const GarModel &gar_model(int i) { return kGarModels[i]; }
const char *gar_class_name(int cls)
{
    return cls >= 0 && cls < static_cast<int>(sizeof kGarClasses / sizeof kGarClasses[0]) ? kGarClasses[cls] : "";
}
int gar_find_model(unsigned model)
{
    for (int i = 0; i < gar_model_count(); ++i)
    {
        if (kGarModels[i].model == model) return i;
    }
    return -1;
}
int gar_edition_count() { return static_cast<int>(sizeof kGarEditions / sizeof kGarEditions[0]); }
const GarEdition &gar_edition(int i) { return kGarEditions[i]; }
int gar_property_count() { return static_cast<int>(sizeof kGarProperties / sizeof kGarProperties[0]); }
const GarProperty &gar_property(int i) { return kGarProperties[i]; }
int gar_find_property(unsigned id)
{
    for (int i = 0; i < gar_property_count(); ++i)
    {
        if (kGarProperties[i].id == id) return i;
    }
    return -1;
}
} // namespace se
