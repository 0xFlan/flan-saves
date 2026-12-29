/* Dragon's Dogma 2 (PPSA09663) save editor.
 *
 * Port of DD2Document, REEParser and Lime from 0xFlan's macOS app 0xFlan/ps5-save-editor
 * (Sources/PS5SaveEditorCore/DD2Save.swift, BigUInt256.swift, SHA3.swift): the Lime container (Capcom's save
 * encryption: per 4 KiB block an RSA-like wrapped AES-128 key and IV, AES-OFB, a SHA3-256 checksum, a Murmur3 file
 * signature), the optional deflated payload, the RE Engine value tree, the field list (money, the Arisen and the main
 * pawn, inventory stacks) and the apply logic. Encrypting reuses the save's own key banks, so a file with an
 * uncompressed payload (flag 0x10) is written byte for byte as the Swift app writes it. A deflated payload (flag
 * 0x18) is compressed by this port's own deflate encoder, not Apple's, so its bytes differ while the payload it
 * inflates to is the same. */
#ifndef GARLIC_DD2_SAVE_H
#define GARLIC_DD2_SAVE_H

#include "rd_common.h"

#define DD2_TITLE_ID "PPSA09663"

/* Swift-shaped {"fields":[...],"notes":[...]} for parity tests */
int dd2_fields_json(const rd_file *file, gj_buf *out, char *err, size_t err_sz);
/* Swift-faithful apply: *out (malloc'ed, key = the input key) only when something changed (*changed set) */
int dd2_apply(const rd_file *file, const rd_edits *edits, rd_file *out, int *changed, char *err, size_t err_sz);
/* tests: every leaf path containing filter (NULL: all), with its integer value */
int dd2_dump_keys(const rd_file *file, const char *filter, gj_buf *out, char *err, size_t err_sz);
/* the decrypted (and inflated) payload, for tests */
int dd2_payload(const uint8_t *data, size_t len, uint8_t **out, size_t *out_len, char *err, size_t err_sz);

/* Flan Saves generic editor schema (see rd_common.h) */
int dd2_inspect_json(const rd_file *file, const char *file_label, gj_buf *out, char *err, size_t err_sz);
int dd2_apply_json(const rd_file *file, const char *body, size_t body_len, rd_file *out, gj_buf *json, char *err,
                   size_t err_sz);

#endif
