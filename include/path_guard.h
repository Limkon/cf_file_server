#ifndef CFFS_PATH_GUARD_H
#define CFFS_PATH_GUARD_H

#include "config.h"
#include <stdbool.h>

typedef struct {
    bool is_virtual_root;               /* True when requesting "/" */
    char mount_name[128];               /* Matched mount alias, e.g. "D盘" */
    char clean_vpath[CFFS_MAX_PATH];    /* Normalized virtual path, e.g. "/D盘/Movies" */
    char real_path[CFFS_MAX_PATH];      /* Canonical physical path on disk */
    bool is_mount_root;                 /* True when real_path is the mount root itself */
} resolved_path_t;

/*
 * Resolves a URL-decoded virtual path (e.g. "/D盘/work/doc.pdf") against
 * configured mounts and enforces strict canonical directory-traversal protection.
 * Returns 0 on success, -1 if not found / invalid, -2 if forbidden traversal.
 */
int path_guard_resolve(server_config_t *cfg, const char *decoded_vpath, resolved_path_t *out);

/*
 * Safely joins a resolved directory with a validated single child filename/foldername
 * and re-verifies canonical containment.
 */
int path_guard_join_child(server_config_t *cfg, const resolved_path_t *parent_dir,
                          const char *child_name, char *out_real, size_t out_sz);

#endif /* CFFS_PATH_GUARD_H */
