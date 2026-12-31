/* Back Up Everything to a Computer: every save streamed to a computer's web browser as one .zip.
 *
 * The .zip is stored (a save image is encrypted, so it doesn't compress) and its length is known before the first
 * byte (each file's size is read first), so the browser shows how much is left. Each file's CRC is worked out just
 * before it is sent. A file bigger than 4 GB, or a .zip bigger than 4 GB, gets the zip64 fields; smaller ones are
 * plain zip that every unzip tool reads. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;  /* the path in the .zip ("PS5/FLAN-SAVES/.../encrypted/sdimg_x"), UTF-8 */
    const char *path;  /* a file on disk, or NULL ... */
    const char *text;  /* ... text kept in memory (info.txt, the read-me) */
    uint64_t size;     /* the file's size when the list was made (text: its length) */
} pcz_entry;

/* the .zip's whole length for these entries */
uint64_t pcz_total(const pcz_entry *e, size_t n);

/* where the bytes go (0 = sent) and how far it got: called before each entry with its index (and at the end with n);
 * nonzero stops. */
typedef int (*pcz_write_fn)(void *ctx, const void *p, size_t len);
typedef int (*pcz_step_fn)(void *ctx, size_t index, uint64_t sent);

/* Streams the .zip: 0 = all sent; -1 = a write failed; -2 = stopped by step. *changed counts files that weren't the
 * size they were, or changed while being read (the .zip stays whole: a short file is padded with zeros). */
int pcz_stream(const pcz_entry *e, size_t n, uint16_t dos_time, uint16_t dos_date, pcz_write_fn write_fn,
               pcz_step_fn step_fn, void *ctx, int *changed);

/* Install Everything from a Computer: a backup .zip the computer sent, unpacked into dest as save folders.
 *
 * Only what an install needs comes out: in each folder named like an Export to USB folder (<TITLE>_<save>_...),
 * info.txt, encrypted/<file>, and a save image straight in the folder (sdimg_...). The folder can sit anywhere in
 * the .zip (PS5/FLAN-SAVES/<folder>, or <folder> at the top); anything else (a read-me, decrypted files, __MACOSX)
 * is skipped. Stored and deflated entries, zip64, and '\' as a folder separator are read. A name with "..", an
 * encrypted entry or a bad CRC stops it.
 * 0 = unpacked (*folders = how many folders got a save image), -1 = a broken or unusable .zip (err says why),
 * -2 = stopped by progress (nonzero). */
typedef int (*pcz_progress_fn)(void *ctx, uint64_t done, uint64_t total);
/* max_out: the most it may write (the unpacked sizes of what it keeps are added up first; an entry that inflates
 * past its stated size stops it), so a .zip that unpacks to more than the room there is fails before it fills it */
int pcz_unpack(const char *zip_path, const char *dest, uint64_t max_out, pcz_progress_fn progress, void *ctx, int *folders,
               char *err, size_t err_cap);
