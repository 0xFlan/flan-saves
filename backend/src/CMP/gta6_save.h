/* Public C API for the in-place GTA VI save editor (local backend of the native app). */
#ifndef GARLIC_GTA6_SAVE_H
#define GARLIC_GTA6_SAVE_H

#include <stddef.h>

#define GTA6_SNAPSHOT_BASE "/data/save_files/gta6_snapshots"

int gta6_title_supported(const char *title_id);
int gta6_status_json(const char *title_id, const char *save_name, int mounted,
                     char **out_json, char *err, size_t err_sz);
int gta6_inspect_json(const char *root, const char *file, const char *title_id,
                      const char *save_name, char **out_json, char *err, size_t err_sz);
int gta6_stat_json(const char *root, const char *file, const char *base, const char *qual,
                   const char *owner, char **out_json, char *err, size_t err_sz);
int gta6_raw_json(const char *root, const char *file, const char *section, const char *path, size_t offset, char **out_json,
                  char *err, size_t err_sz);
int gta6_named_stats_json(const char *root, const char *file, char **out_json, char *err, size_t err_sz);
int gta6_apply_json(const char *root, const char *title_id, const char *snap_base,
                    const char *snap_key, const char *body, char **out_json, char *err, size_t err_sz);
int gta6_snapshot_json(const char *root, const char *snap_base, const char *snap_key,
                       const char *body, char **out_json, char *err, size_t err_sz);
int gta6_snapshots_json(const char *snap_base, const char *snap_key,
                        char **out_json, char *err, size_t err_sz);
int gta6_restore_json(const char *root, const char *snap_base, const char *snap_key,
                      const char *body, char **out_json, char *err, size_t err_sz);

#endif
