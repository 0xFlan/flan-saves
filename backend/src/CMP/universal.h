/* The universal save editor: for a game without its own editor, find what its save files hold and offer it in Flan
 * Saves the way the game editors do: friendly groups (Money, Character, Inventory, Progress, Stats, World, Settings,
 * ...) of named values, every value of every file in the Save Data browser, and an About This Save page that says
 * what each file is (or why it can't be read).
 *
 * Each file is read through any wrapping it has (gzip, zlib, base64, nested) as one of the formats games commonly use
 * (uv_tree.h): Unreal Engine GVAS (UE4 and UE5, every tag layout), JSON, XML and plists, INI / key=value / Lua
 * tables. Values are changed exactly where they are: binary numbers in place at their width, text tokens in the style
 * they were written, the wrapping redone. Before anything is written, the new file is read again and every value is
 * compared with the original: only the values asked for may differ. */
#ifndef GARLIC_UNIVERSAL_H
#define GARLIC_UNIVERSAL_H

#include "rd_common.h"

typedef struct {
    const char *game;       /* the game's name ("" when unknown) */
    const char *title_id;
    const char *platform;   /* "PS5" | "PS4" */
    const char *save_name;  /* the save's directory name */
    const char *save_title; /* the system's title for the save (param.sfo), may be NULL */
    const char *save_detail;/* its subtitle / detail, may be NULL */
    /* the game's own list of assets (package paths "/Game/Items/BP_Rifle", sorted), read from its files once
     * (ue_catalog.h), or NULL; and what to say about it in About This Save (NULL: nothing) */
    const char *const *assets;
    size_t nassets;
    const char *catalog_note;
} uv_meta;

/* The friendly groups ("{...},{...}" without brackets, so the caller can add its own) and the About This Save group
 * (one "{...}"). *n_fields: values offered in the groups. 0 ok. */
int uv_inspect(const rd_file *files, size_t n, const uv_meta *meta, gj_buf *groups, gj_buf *about, int *n_fields,
               char *err, size_t err_sz);
/* The same, and the game's references ("/Game/Items/BP_Rifle.BP_Rifle_C") as choices: each is offered with the assets
 * of its kind near it (its folder, or the folders beside it, with the same name prefix), from meta->assets and from
 * the save's own references, written the same way; lists gets the shared lists ("id":[{value,label,group}],...
 * without braces) the fields name with "list". A reference with nothing else to pick is left to Save Data. */
int uv_inspect_lists(const rd_file *files, size_t n, const uv_meta *meta, gj_buf *groups, gj_buf *about, gj_buf *lists,
                     int *n_fields, char *err, size_t err_sz);

/* The Save Data browser. section "" lists the files: {"sections":[{"hash","name","bytes","readOnly"}]}; otherwise the
 * children of the node at path (a JSON array of keys and indexes) in file <section>, from offset, at most 200:
 * {"section","total","offset","readOnly","items":[{"key","label","kind","raw"|"count","readOnly","min","max","id"}]}.
 * Items' ids are the same ids the friendly fields use, so an edit made in either place is applied the same way. */
int uv_browse(const rd_file *files, size_t n, const char *section, const char *path_json, size_t offset, gj_buf *out,
              char *err, size_t err_sz);

/* Search the Save Data: every value or group (in any file) whose name or value has text in it (any case), at most 100:
 * {"found":[{"section","file","path":[the parent's keys and indexes],"index","label","where","kind","raw"}],"more":bool}.
 * index is the value's place in its parent, so uv_browse(section, path, index / 200 * 200) lists it. */
int uv_find(const rd_file *files, size_t n, const char *text, gj_buf *out, char *err, size_t err_sz);

/* Apply body {"edits":[{"id":"u.<file>.<hash>","old":..,"value":..}]}: only ids starting "u." are this module's (the
 * rest are ignored). *outs (malloc'ed) are the changed files, whole, each checked by reading it again; changed gets
 * "Label old -> new" strings ("..." entries joined by commas, without brackets). *n_edits: how many edits were
 * this module's. */
int uv_apply(const rd_file *files, size_t n, const char *body, size_t len, rd_file **outs, size_t *n_out, gj_buf *changed,
             int *n_edits, char *err, size_t err_sz);

/* One group of every value inside the elements found at the root paths ("RosterSaveData/Characters", "Loadouts",
 * keys separated by "/"), except the keys in skip: labels name the element ("Marcus Carter · Voice"); a text whose key
 * has more than one value in the files is a choice of those values, any other writable text a text field. Writes
 * "{...}" to out, or nothing when there is nothing to offer. For games with their own editor (Ready or Not): what
 * its curated rows leave out. */
typedef struct { const char *key, *list_id; } uv_keylist;   /* a text under this key offers the shared list list_id */
int uv_detail_group(const rd_file *files, size_t n, const char *name, const char *const *roots, size_t nroots,
                    const char *const *skip, size_t nskip, const uv_keylist *lists, size_t nlists, gj_buf *out, int *n_fields,
                    char *err, size_t err_sz);
/* an asset path or enum value as a name ("/Game/.../CV_White_1.CV_White_1" -> "White 1") */
/* The value finder's view of a file: 1 and the unpacked bytes when it's kept compressed or encoded, 0 when its
 * bytes are searched as they are, -1 out of memory. */
int uv_unwrap_file(const rd_file *f, uint8_t **plain, size_t *plen);
/* f packed again around new unpacked bytes, then read back to check. 0 ok */
int uv_rewrap_file(const rd_file *f, const uint8_t *plain, size_t plen, uint8_t **out, size_t *out_len);

void uv_clean_name(const char *v, char *out, size_t cap);

/* The files' engine for a title ("Unreal Engine 4.27", ...) or NULL: for the save list and the editor's header. */
const char *uv_engine_name(const rd_file *files, size_t n, char *buf, size_t cap);

#endif
