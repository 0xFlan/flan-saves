/* Ghost of Yotei (PPSA26344) save editor: money, materials, ammunition and skills.
 *
 * Every save holds one file of 616,448 bytes: dis.dat in suckerpunchUser0-9 (manual saves) and suckerpunchAuto0-4
 * (autosaves), memory.dat in sce_sdmemory (the newest autosave). It isn't encrypted or compressed. Little-endian:
 *   0x00  uint32  version (0x150)
 *   0x04  uint32  slot: 0-9 manual saves, 10-14 autosaves (not covered by the checksum)
 *   0x08  uint32  used length, this header included; the rest of the file is zero
 *   0x0C  uint32  checksum: version + used length + every byte from 0x10 to the used length
 * An empty slot is all zero.
 *
 * What the player carries is a table: a uint32 count (48), then for each item
 *   uint32 name length, the name ("Mon", "IngredComMetal", "ArrowNormal"), and 21 bytes:
 *   +0  uint32  0 after a load, 1 (3 seen once) when the item was used or gained since. Left alone
 *   +4  uint8   1 once the player has had the item
 *   +5  uint32  the amount
 *   +9  uint32  ammunition: the amount again. Anything else: 0
 *   +13 8 bytes not understood
 * A second table further on has the same names with 16-byte records, all zero in every save seen. It is left alone.
 *
 * Skills are 92 records of 12 bytes: 02, uint16 0x2BAA (the list), uint16 the skill, its state, five zero bytes. States:
 * 00 00 locked, 01 40 available (an altar can teach it), 02 C0 learned. Which skill is which isn't known.
 *
 * Worked out from the saves of one playthrough. Changed money, materials and ammunition were loaded by the game and were
 * still there in its later saves, 99 arrows where 10 were carried before included. Shinobi steel, gun parts and viper
 * rations showed in the game when they were given to a player who had never had any, and
 * available skills made learned were open in the game. */
#ifndef GARLIC_YOTEI_SAVE_H
#define GARLIC_YOTEI_SAVE_H

#include "rd_common.h"

#define YOTEI_TITLE_ID "PPSA26344"

/* 1 when d is a save of the game with a right checksum and an item table that can be read */
int yotei_is_save(const uint8_t *d, size_t n);

/* Flan Saves generic editor schema (see rd_common.h). */
int yotei_inspect_json(const rd_file *f, gj_buf *out, char *err, size_t err_sz);
/* *out_file (malloc'ed, key = the input's key): the file with the edits made and its checksum made again. It is read
 * again first: every edited value must show, and no byte outside those values and the checksum may differ. */
int yotei_apply_json(const rd_file *f, const char *body, size_t body_len, rd_file *out_file, gj_buf *json, char *err,
                     size_t err_sz);

#endif
