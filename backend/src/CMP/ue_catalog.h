/* A game's catalog from its own .pak files (ue_pak.h): the object paths of every asset under some content folders,
 * written the way a save refers to them ("/Game/Blueprints/Items/WeaponsRevised/Primary_MK18.Primary_MK18_C" for a
 * blueprint class, "/Game/Blueprints/Customization/Voices/CV_White_1.CV_White_1" for a data asset: each asset is read
 * to tell which). Kept in a text file, one path per line after a "# stamp" line that says which paks it came from, so
 * it is made again only when the game changes. */
#ifndef GARLIC_UE_CATALOG_H
#define GARLIC_UE_CATALOG_H

#include <stddef.h>

/* the stamp of the paks in dir (count, total size, newest change), to compare with a catalog's */
int ue_catalog_stamp(const char *paks_dir, char *out, size_t cap);
/* 1 when the catalog at path was made from the paks as they are now */
int ue_catalog_fresh(const char *paks_dir, const char *path);
/* Reads the paks in dir and writes the catalog of the assets under the folders (content paths like
 * "Blueprints/Items/"; plugin content is included as "/<Plugin>/..."). Returns how many assets, -1 on error. */
int ue_catalog_build(const char *paks_dir, const char *const *folders, size_t nfolders, const char *path, char *err,
                     size_t err_sz);
/* For any game: every asset a save could name (the package paths "/Game/Items/Weapons/BP_Rifle" of its .uasset and
 * .umap files, leaving out art, sound, animation, effects and interface files), from its paks and IoStore containers,
 * written folder by folder ("# catalog 2" format). At most UE_CATALOG_MAX. Returns how many, -1 on error (err says). */
#define UE_CATALOG_MAX 200000
int ue_catalog_build_all(const char *paks_dir, const char *path, char *err, size_t err_sz);
/* Loads a catalog of either kind: *paths (malloc'ed array of malloc'ed strings, whole paths, sorted for a "catalog 2"
 * one). Returns the count, -1 when there is none. */
int ue_catalog_load(const char *path, char ***paths);
void ue_catalog_free(char **paths, int n);

#endif
