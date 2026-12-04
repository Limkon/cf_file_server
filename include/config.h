#ifndef CFFS_CONFIG_H
#define CFFS_CONFIG_H

#include "platform.h"
#include <stdbool.h>

#define CFFS_MAX_MOUNTS 64
#define CFFS_MAX_ACCOUNTS 16

/* Extra-account permission bits. Browsing/searching/inline view is granted
 * to every active account; these bits gate the rest. Effective permission
 * is (account bits AND global allow_* switches), except that a configured
 * delete_password lets the delete branch bypass the global switches
 * (the account bits still apply). */
#define ACCT_P_DOWNLOAD (1u << 0)
#define ACCT_P_UPLOAD   (1u << 1)
#define ACCT_P_MKDIR    (1u << 2) /* mkdir + rmdir, mirroring allow_mkdir */
#define ACCT_P_DELETE   (1u << 3) /* delete files */
#define ACCT_P_POWER    (1u << 4) /* shutdown / restart */
#define ACCT_P_ALL      (ACCT_P_DOWNLOAD | ACCT_P_UPLOAD | ACCT_P_MKDIR | \
                         ACCT_P_DELETE | ACCT_P_POWER)

typedef struct {
    char name[128];              /* Virtual mount alias shown on Web UI, e.g. "C盘" */
    char raw_path[CFFS_MAX_PATH];/* Original configured path, e.g. "C:\" */
    char real_root[CFFS_MAX_PATH];/* Canonicalized root path */
} mount_entry_t;

/* Extra login account. active=false or empty password => cannot log in. */
typedef struct {
    char username[64];
    char password[128];
    unsigned perms; /* ACCT_P_* bits */
    bool active;
} account_entry_t;

typedef struct {
    char config_file[CFFS_MAX_PATH];
    char bind_addr[64];
    int port;
    char title[128];
    char username[128];
    char password[128];
    /* Delete password: when non-empty, deletion is enabled but requires this
     * password on every /api/delete call (header X-CFFS-Delete-Password). */
    char delete_password[128];
    /* Power password: when non-empty, every /api/power call (shutdown or
     * restart) must provide this password (header X-CFFS-Power-Password). */
    char power_password[128];
    bool allow_upload;
    bool allow_download;
    bool allow_mkdir;
    bool allow_delete;
    bool allow_web_mount;
    bool allow_power_control;
    /* Operation audit log switch (writes audit.log next to config file). */
    bool enable_audit_log;
    /* Recycle bin: deletions move into <mount root>/.cffs_trash instead of
     * being removed; entries older than trash_retention_days are purged on
     * startup (0 = keep forever). */
    bool enable_trash;
    int trash_retention_days;
    /* LAN HTTPS: served on its own TLS port with a PEM certificate/key pair.
     * When the build has no OpenSSL (or the files are unusable) the server
     * keeps running plain HTTP and logs why. */
    bool enable_https;
    int https_port;
    char https_cert[CFFS_MAX_PATH];
    char https_key[CFFS_MAX_PATH];
    bool tls_ready; /* runtime only: TLS context built successfully */

    /* Windows desktop application settings. */
    bool start_with_windows;
    bool hide_on_startup;
    bool show_tray_icon;
    bool enable_hotkey;
    int hotkey_modifiers;
    int hotkey_vk;

    cffs_mutex_t lock;
    mount_entry_t mounts[CFFS_MAX_MOUNTS];
    int mount_count;
    account_entry_t accounts[CFFS_MAX_ACCOUNTS];
    int account_count;
} server_config_t;

void config_init_defaults(server_config_t *cfg);
void config_destroy(server_config_t *cfg);
int config_load_or_create(server_config_t *cfg, const char *path);
int config_save(server_config_t *cfg);

/* Thread-safe mount management */
int config_add_mount(server_config_t *cfg, const char *name, const char *dir_path, char *err_buf, size_t err_sz);
int config_remove_mount(server_config_t *cfg, const char *name);

#endif /* CFFS_CONFIG_H */
