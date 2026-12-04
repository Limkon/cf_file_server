#ifndef CFFS_SHARE_H
#define CFFS_SHARE_H

#include "config.h"
#include <stdbool.h>

/* Read-only share links: a token maps to one mounted file or directory and
 * needs no login. Only browsing and downloading are allowed, writable
 * operations are refused. Directory shares can be explored as a read-only
 * tree and downloaded as a ZIP. Tokens are stored in a plain-text file next
 * to the config (shares.conf) so entries survive restarts. Optional expiry
 * and download-count limits keep links from living forever. */

#define CFFS_SHARE_TOKEN_LEN 16
#define CFFS_SHARE_MAX 512

typedef struct {
    char token[CFFS_SHARE_TOKEN_LEN + 1];
    char vpath[CFFS_MAX_PATH];   /* Shared virtual path at creation time */
    char real_path[CFFS_MAX_PATH]; /* Canonical path, re-validated on use */
    char mount_name[128];
    bool is_dir;
    int64_t created_at;
    int64_t expire_at;           /* 0 = never */
    int64_t max_downloads;       /* -1 = unlimited */
    int64_t downloads;           /* Successful full downloads so far */
    char note[128];
    bool enabled;
} share_entry_t;

/* Load tokens from <config dir>/shares.conf (missing file = empty). */
void share_init(server_config_t *cfg);

/* Create a share for an already-resolved path. Returns 0 on success and
 * copies the token into out_token. */
int share_create(server_config_t *cfg, const char *vpath, const char *master_user,
                 int64_t expire_hours, int64_t max_downloads,
                 const char *note, char *out_token, size_t out_sz);

/* Look up a token. When the token is expired or out of downloads it is
 * removed and NULL is returned. The returned pointer stays valid because the
 * caller receives a copy. */
bool share_get(server_config_t *cfg, const char *token, share_entry_t *out);

/* Count one served download; auto-removes the share when the cap is hit. */
void share_count_download(server_config_t *cfg, const char *token);

/* Delete one share (or all shares). */
int share_revoke(server_config_t *cfg, const char *token);
void share_revoke_all(server_config_t *cfg);

/* Snapshot all shares for rendering (caller frees). */
int share_list(server_config_t *cfg, share_entry_t **out, int *count);

/* Cheap access checks shared by the HTTP handlers. */
bool share_is_expired(const share_entry_t *e, int64_t now);

#endif /* CFFS_SHARE_H */
