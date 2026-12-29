/* Unreal Engine .pak files and IoStore containers: the list of files they hold, read from the index (pak versions 1 to
 * 11, IoStore tables of contents with a directory index; neither may be encrypted), and the bytes of a pak file stored
 * without compression or encryption. For catalogs of what a game
 * can put in a save (Ready or Not's guns, attachments, voices, outfits), read from the game's own files while they
 * are mounted. */
#ifndef GARLIC_UE_PAK_H
#define GARLIC_UE_PAK_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t offset, size, usize;   /* where the file's record starts in the pak, its stored and real size */
    int compressed, encrypted;
    int version;                    /* the pak's version (for the record header size) */
} ue_entry;

/* Every file of every *.pak and IoStore *.utoc in dir: cb(ctx, pak path, file path as "Project/Content/Dir/File.ext"
 * (the mount point in front, without its "../../../"), entry); entry is NULL for an IoStore file (its bytes aren't
 * readable here). A non-zero return from cb stops. Paks with an encrypted index and encrypted IoStore containers are
 * skipped (counted in *skipped). 0 ok, -1 when dir can't be read. */
int ue_pak_scan(const char *dir, int (*cb)(void *ctx, const char *pak, const char *path, const ue_entry *e), void *ctx,
                int *skipped, char *err, size_t err_sz);

/* The bytes of one stored file (not compressed or encrypted), at most max bytes. *out malloc'ed. 0 ok. */
int ue_pak_read(const char *pak, const ue_entry *e, size_t max, uint8_t **out, size_t *len);

#endif
