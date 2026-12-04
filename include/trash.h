#ifndef CFFS_TRASH_H
#define CFFS_TRASH_H

#include "config.h"
#include "path_guard.h"
#include <stdbool.h>

/* Per-mount recycle bin: <mount root>/.cffs_trash/<name> plus a sibling
 * "<name>.meta" sidecar recording the original virtual path, deletion
 * time and operator. Deleting moves the item here instead of removing it;
 * the trash page can restore or permanently purge entries. The trash
 * directory is hidden from browsing/search/zip and blocked by the path
 * guard (see path_guard.c). */

#define CFFS_TRASH_DIR_NAME ".cffs_trash"

typedef struct {
    char trash_name[CFFS_MAX_NAME];   /* Entry name inside .cffs_trash */
    char orig_vpath[CFFS_MAX_PATH];   /* Original virtual path ("" if unknown) */
    char user[64];                    /* Operator who deleted it */
    int64_t deleted_at;               /* Unix timestamp */
    bool is_dir;
    uint64_t size;                    /* 0 for directories */
} trash_entry_t;

/* Move a resolved file/dir into its mount's trash. Returns 0 on success. */
int trash_move(server_config_t *cfg, const resolved_path_t *res, const char *user);

/* List one mount's trash entries (malloc'd array, caller frees).
 * Returns 0 on success (count may be 0), -1 on error. */
int trash_list_mount(server_config_t *cfg, const char *mount_name,
                     trash_entry_t **out, int *count);

/* Restore one entry to its original location (falls back to the mount
 * root when the original parent directory no longer exists).
 * Returns 0 on success, -1 if the entry/metadata is missing, -2 on IO error. */
int trash_restore(server_config_t *cfg, const char *mount_name, const char *trash_name);

/* Permanently delete one entry (recursive). Returns 0 on success. */
int trash_purge(server_config_t *cfg, const char *mount_name, const char *trash_name);

/* Permanently delete every entry of one mount. Returns 0 on success. */
int trash_purge_all(server_config_t *cfg, const char *mount_name);

/* Purge entries older than cfg->trash_retention_days across all mounts.
 * No-op when trash is disabled or retention <= 0 (keep forever). */
void trash_auto_purge(server_config_t *cfg);

#endif /* CFFS_TRASH_H */
