// Generic game editor model: any game whose Save Manager module describes its values as groups of typed fields
// (Ready or Not, Dragon's Dogma 2, the universal editor, ...). The schema:
//   inspect {"ok":true,"game","title","file",
//            "lists":{"<id>":[{"value","label","group"}...]},        shared option lists (optional)
//            "groups":[{"name","fields":[{"id","label","type","value","min","max","step","unit",
//                       "options":[{"value","label","group"}] | "list":"<id>","desc","experimental","readonly"}]}],
//            "problem"}
//   apply   {"confirm":true,"file","edits":[{"id","old","value"}]}
// An enum's options live in one pool: inline options are copied into it, a "list" field points at a shared list
// (a 1,200-item catalog is sent once however many fields use it). Options with a "group" are shown in tabs.
#pragma once

namespace se
{
constexpr int kGenGroups = 24;
constexpr int kGenFields = 1200;
constexpr int kGenOptionPool = 4096;
constexpr int kGenLists = 64;

enum class GenType
{
    Int,
    Float,
    Bool,
    Enum,
    String,
    Info
};

struct GenOption
{
    char value[200];    // object paths (Ready or Not's catalog) run past 130 characters
    char label[48];
    char group[24];     // the tab it is listed under ("" for none)
};

struct GenList
{
    char id[32];
    int first, count;
};

struct GenField
{
    char id[48];
    char label[64];
    GenType type;
    double value;       // int / float / bool (0 or 1)
    char text[200];     // string, enum value (object paths)
    double min, max, step;
    char unit[12];
    char desc[128];
    int max_length;     // string: the longest text it takes
    bool experimental, readonly;
    int option_first, option_count;   // into GenericState::options
    char list[32];      // the shared list it uses, until the parse resolves it
    int group;
};

struct GenericState
{
    bool ok;
    char error[160];
    char game[16];
    char title[64];
    char file[64];
    char problem[128];
    int group_count;
    char group_name[kGenGroups][48];
    GenField fields[kGenFields];
    int field_count;
    GenOption options[kGenOptionPool];
    int option_total;
    GenList lists[kGenLists];
    int list_count;
};

struct GenericEdits
{
    bool set[kGenFields];
    double value[kGenFields];
    char text[kGenFields][200]; // enum choice / text
};

bool generic_parse(const char *body, int length, GenericState &out);
char *append_json_string(char *at, char *limit, const char *text);   // "text", escaped
int generic_count(const GenericState &s, const GenericEdits &e);
bool generic_build_apply(const GenericState &s, const GenericEdits &e, char *out, int capacity);
// an enum field's option k, and the label shown for a value ("" when the value isn't one of its options)
const GenOption &generic_option(const GenericState &s, const GenField &f, int k);
const char *generic_option_label(const GenericState &s, const GenField &f, const char *value);
// does the field need the full-screen picker (more than the dropdown's 8 rows, or tabs)
bool generic_needs_picker(const GenericState &s, const GenField &f);
} // namespace se
