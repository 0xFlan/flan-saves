/* Save files from the PC version of a game, made ready for its PS5 version (Bring In Files).
 *
 * Armored Core VI: the PC keeps the files of the PS5 save (userdata0000 ... userdata0010) in one BND4 file
 * (AC60000.sl2) with entries USER_DATA000 ... USER_DATA010, each encrypted with AES-128-CBC after a 16-byte IV
 * (FromSoftware's PC saves may put an MD5 of the entry before it). Decrypted, a file starts with the
 * "---- begin ----" marker every PS5 file of the game starts with, or after its 4-byte length. The layout is found
 * on USER_DATA000 (it must start with the marker) and used for the rest. */
#ifndef GARLIC_PC_IMPORT_H
#define GARLIC_PC_IMPORT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char name[64];      /* the name the PS5 save uses for it */
    uint8_t *data;      /* malloc'ed */
    size_t len;
} pc_file;

/* 1 when d is a BND4 file */
int pc_is_bnd4(const uint8_t *d, size_t n);
/* the entries of a BND4 file, as they are: out[k].name is the entry's name. Returns the count, -1 on error. */
int pc_bnd4_unpack(const uint8_t *d, size_t n, pc_file *out, int cap, char *err, size_t err_sz);
/* an Armored Core VI PC save (.sl2): userdata0000 ... userdata0009, decrypted (the PS5 save keeps its own
 * userdata0010, the game's regulation). Returns the count, -1 (err set) when it isn't one or won't decrypt. */
int pc_ac6_unpack(const uint8_t *d, size_t n, pc_file *out, int cap, char *err, size_t err_sz);
void pc_files_free(pc_file *f, int n);

/* AES-128 (exposed for the tests) */
void pc_aes128_cbc_decrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n);
void pc_aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

#endif
