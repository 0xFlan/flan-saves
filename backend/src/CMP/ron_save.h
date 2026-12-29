/* Ready or Not (PPSA18605) profile editor.
 *
 * Port of ReadyOrNotDocument from 0xFlan/ps5-save-editor
 * (Sources/PS5SaveEditorCore/ReadyOrNotSave.swift): component classification, roster
 * discovery, mission catalog, fields and the apply logic, on top of gvas.c.
 *
 * On PS5 every Ready or Not profile component (CommanderProfile, MetaGameProfile, the
 * multiplayer profile holding LevelStats, LocalAchievements) is its own save directory
 * holding one GVAS file, ue4savegame.dpx.sav. The editor works on the set of components
 * (key = save directory name); a CommanderProfile component is required, as in the app. */
#ifndef GARLIC_RON_SAVE_H
#define GARLIC_RON_SAVE_H

#include "rd_common.h"

#define RON_TITLE_ID "PPSA18605"
#define RON_COMPONENT_FILE "ue4savegame.dpx.sav"

typedef struct ron_doc ron_doc;

/* Parse components and build the field list (the Swift app's GameField list). */
int ron_doc_load(rd_arena *a, const rd_file *files, size_t n, ron_doc **out, char *err, size_t err_sz);
const gf_list *ron_doc_fields(const ron_doc *d);
/* Component kind of one key: "commander" | "meta" | "levelStats" | "achievements" | "unknown". */
const char *ron_doc_kind(const ron_doc *d, const char *key);

/* Swift-faithful apply: edits in order, unknown ids ignored, validation errors refuse the
 * whole set. Outputs (malloc'ed, sorted by key) are only the components that changed. */
int ron_doc_apply(ron_doc *d, const rd_edits *edits, rd_file **outs, size_t *n_out, char *err, size_t err_sz);

/* ---- Flan Saves JSON (generic editor schema, see rd_common.h) ---- */
/* {"ok":true,"game":"ron","title":"Ready or Not","file":..,"groups":[...],"notes":[...],"problem":null} */
int ron_inspect_json(const rd_file *files, size_t n, const char *file_label, gj_buf *out, char *err, size_t err_sz);
/* Body {"confirm":true,"file":..,"edits":[{"id","old","value"}]}. Checks "old", applies, re-parses
 * the result and verifies every edited field, then returns the changed components and
 * {"ok":true,"snapshot":null,"changed":["Label old -> new",...],"files":[...]} in out. */
int ron_apply_json(const rd_file *files, size_t n, const char *body, size_t body_len,
                   rd_file **outs, size_t *n_out, gj_buf *out, char *err, size_t err_sz);
/* The same with the game's catalog (object paths from its .pak files, ue_catalog.h): every gun, attachment and
 * piece of gear of the right kind becomes a choice, in shared lists. */
int ron_inspect_json_cat(const rd_file *files, size_t n, const char *file_label, const char *const *catalog, size_t ncatalog,
                         gj_buf *out, char *err, size_t err_sz);
int ron_apply_json_cat(const rd_file *files, size_t n, const char *const *catalog, size_t ncatalog, const char *body,
                       size_t body_len, rd_file **outs, size_t *n_out, gj_buf *out, char *err, size_t err_sz);
/* Swift-shaped {"fields":[...],"notes":[...]} for parity tests. */
int ron_fields_json(const rd_file *files, size_t n, gj_buf *out, char *err, size_t err_sz);

#endif
