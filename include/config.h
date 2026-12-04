#ifndef CFFS_CONFIG_H
#define CFFS_CONFIG_H

#include "platform.h"
#include <stdbool.h>

#define CFFS_MAX_MOUNTS 64

typedef struct {
    char name[128];              /* Virtual mount alias shown on Web UI, e.g. "C盘" */
    char raw_path[CFFS_MAX_PATH];/* Original configured path, e.g. "C:\" */
    char real_root[CFFS_MAX_PATH];/* Canonicalized root path */
} mount_entry_t;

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
} server_config_t;

void config_init_defaults(server_config_t *cfg);
void config_destroy(server_config_t *cfg);
int config_load_or_create(server_config_t *cfg, const char *path);
int config_save(server_config_t *cfg);

/* Thread-safe mount management */
int config_add_mount(server_config_t *cfg, const char *name, const char *dir_path, char *err_buf, size_t err_sz);
int config_remove_mount(server_config_t *cfg, const char *name);

#endif /* CFFS_CONFIG_H */
