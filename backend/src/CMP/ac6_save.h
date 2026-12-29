/* Armored Core VI: Fires of Rubicon (PPSA02269) save editor.
 *
 * The PS5 save holds userdata0000 ... userdata0010. The game's own data (userdata0000) and the system data
 * (userdata0009: options, key config, the load screen's profile summary) are FromSoftware's sectioned format, not
 * encrypted on the PS5 (the PC version wraps the same data in AES with an MD5; the PS5 files carry neither): blocks
 * between "---- begin ----" and "----  end  ----" markers of 32-byte section headers (a 16-byte name, the data's
 * size, a version) and their data, which may hold a nested block after its own fields. userdata0010 is the game's
 * regulation (its parameters, compressed) and is never touched.
 *
 * Sections are copies of the game's structures without their 8-byte vtable pointer, so the field offsets come from
 * The Grand Archives' ARMORED CORE VI Cheat Engine table (GPL-3.0), checked against a real save:
 *   PlayerBasicInfo   +0x08 AP, +0x6C COAM, +0x70 COAM earned in total, +0x80 the pilot's name (UTF-16)
 *   OsReinforce       OS tuning: 20 int32 (17 known, three left as they are)
 *   PlayerGameData    the parts inventory before its nested block: 72 bytes, then records of 16 bytes
 *                     {handle, (type << 28) | part ID, count, 0}
 *   ProfileSummary    (system file) +0x10 the pilot's name as the load screen shows it
 * Part names: backend/src/CMP/ac6_names.inc (generated from the same table). */
#ifndef GARLIC_AC6_SAVE_H
#define GARLIC_AC6_SAVE_H

#include "rd_common.h"

#define AC6_TITLE_ID "PPSA02269"

/* a file of the format with the game's data (GameDataMan) / the system data (ProfileSummary) */
int ac6_is_game_file(const uint8_t *d, size_t n);
int ac6_is_system_file(const uint8_t *d, size_t n);

/* Flan Saves generic editor schema (see rd_common.h). sys may be NULL. */
int ac6_inspect_json(const rd_file *game, const rd_file *sys, gj_buf *out, char *err, size_t err_sz);
/* *game_out / *sys_out (malloc'ed, key = the input's key) are set only for files that changed; each is read again
 * and every edited value checked before it is returned. */
int ac6_apply_json(const rd_file *game, const rd_file *sys, const char *body, size_t body_len, rd_file *game_out,
                   rd_file *sys_out, gj_buf *json, char *err, size_t err_sz);

#endif
