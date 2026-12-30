// Character looks browser: a PS5-style grid of the looks a character can wear, the details of the focused one,
// and the sheet that picks which parts to write. The look data itself is Save Garage's (see looks_catalog.inc).
#pragma once

#include "../../ui/ps5ui.hpp"

namespace se
{
struct LookInfo
{
    const char *id;
    const char *name;
    const char *about;
    const char *note;
    const char *players;
    const char *hair;   // the look's hairstyle name, when the game names it
    unsigned model;     // joaat of the ped model (portrait key)
    unsigned flags;     // kLook*
    int src;            // 0 game, 1 generated, 2 working save, 3 story, 4 own, 5 community, 6 pick
    int parts;          // kPart* the look can write
    int face, hair_n, body, outfit, npc_only;
};

enum : unsigned
{
    kLookGen = 1,
    kLookCw = 2,
    kLookConfirmed = 4,
    kLookCommunity = 8,
    kLookFaceOnly = 16,
    kLookSkinUnsure = 32,
    kLookTested = 64,
    kLookPlayers = 128,
    kLookRecipe = 256,
    kLookSave = 512,
    kLookPeople = 1024
};

enum : int
{
    kPartFace = 1,
    kPartHair = 2,
    kPartBody = 4,
    kPartOutfit = 8
};

const LookInfo *look_catalog(int who, int *count);
const LookInfo *look_find(int who, const char *id);
// "Mandy" / "Lucia's Own Look"
void look_title(int who, const LookInfo &look, char *out, int capacity);
// "Face, Hair and Body"
void look_parts_text(int parts, char *out, int capacity);

struct LookPick
{
    int who;
    char id[64];
    int parts;
    bool own_skin;
};

void looks_open(int who, const char *now_id, void (*play)(ps5ui::Cue));
bool looks_is_open();
// Handles one press. Returns true when the browser closed; has_pick is set when a look was chosen.
bool looks_input(unsigned pressed, LookPick &pick, bool &has_pick);
void looks_scroll(float px); // right stick
void looks_update(float dt);
void looks_draw(ps5ui::Surface &s, float dx, float alpha);
} // namespace se
