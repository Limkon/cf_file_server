#include "trash.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TRASH_MAX_ENTRIES 8192

static cffs_mutex_t g_trash_lock;
static bool g_trash_lock_inited = false;

static void trash_lock(void) {
    if (!g_trash_lock_inited) {
        cffs_mutex_init(&g_trash_lock);
        g_trash_lock_inited = true;
    }
    cffs_mutex_lock(&g_trash_lock);
}

static void trash_unlock(void) {
    cffs_mutex_unlock(&g_trash_lock);
}

/* Join a directory and a child name; returns -1 when the result overflows. */
static int path_join(char *out, size_t out_sz, const char *dir, const char *name) {
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    bool need_sep = dlen > 0 && dir[dlen - 1] != PATH_SEP_CHAR;
    if (dlen + nlen + (need_sep ? 1u : 0u) + 1u > out_sz) return -1;
    memcpy(out, dir, dlen);
    size_t pos = dlen;
    if (need_sep) out[pos++] = PATH_SEP_CHAR;
    memcpy(out + pos, name, nlen);
    out[pos + nlen] = '\0';
    return 0;
}

/* Bounded string copy that never truncates a name silently. */
static int copy_str(char *dst, size_t dst_sz, const char *src) {
    size_t len = strlen(src);
    if (len + 1 > dst_sz) return -1;
    memcpy(dst, src, len + 1);
    return 0;
}

/* Resolve a mount alias to its real root path. */
static int mount_root_real(server_config_t *cfg, const char *mount_name,
                           char *out, size_t out_sz) {
    char vpath[CFFS_MAX_PATH];
    int n = snprintf(vpath, sizeof(vpath), "/%s", mount_name);
    if (n < 0 || (size_t)n >= sizeof(vpath)) return -1;
    resolved_path_t root;
    if (path_guard_resolve(cfg, vpath, &root) != 0 || root.is_virtual_root) return -1;
    snprintf(out, out_sz, "%s", root.real_path);
    return 0;
}

static int trash_dir_path(const char *root_real, char *out, size_t out_sz) {
    return path_join(out, out_sz, root_real, CFFS_TRASH_DIR_NAME);
}

/* Ensure the trash directory exists; returns 0 when it is a directory. */
static int ensure_trash_dir(const char *trash_dir) {
    fs_info_t st;
    if (fs_stat_utf8(trash_dir, &st) == 0) {
        return st.is_dir ? 0 : -1;
    }
    if (fs_mkdir_utf8(trash_dir) != 0) return -1;
    if (fs_stat_utf8(trash_dir, &st) != 0 || !st.is_dir) return -1;
    return 0;
}

static const char *base_name_of(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *p = slash > back ? slash : back;
    return p ? p + 1 : path;
}

/* Find a free entry name inside the trash dir: name, "name (1)", ... */
static int unique_trash_name(const char *trash_dir, const char *base,
                             char *out, size_t out_sz) {
    char candidate[CFFS_MAX_PATH];
    for (int i = 0; i < 10000; i++) {
        if (i == 0) {
            snprintf(candidate, sizeof(candidate), "%s", base);
        } else {
            int n = snprintf(candidate, sizeof(candidate), "%s (%d)", base, i);
            if (n < 0 || (size_t)n >= sizeof(candidate)) return -1;
        }
        char full[CFFS_MAX_PATH];
        if (path_join(full, sizeof(full), trash_dir, candidate) != 0) return -1;
        fs_info_t st;
        if (fs_stat_utf8(full, &st) != 0) {
            return copy_str(out, out_sz, candidate);
        }
    }
    return -1;
}

static int write_meta(const char *meta_path, const char *orig_vpath,
                      int64_t deleted_at, const char *user) {
    FILE *fp = fs_fopen_utf8(meta_path, "wb");
    if (!fp) return -1;
    fprintf(fp, "vpath=%s\n", orig_vpath ? orig_vpath : "");
    fprintf(fp, "time=%lld\n", (long long)deleted_at);
    fprintf(fp, "user=%s\n", user ? user : "");
    fclose(fp);
    return 0;
}

static void read_meta(const char *meta_path, trash_entry_t *e) {
    e->orig_vpath[0] = '\0';
    e->user[0] = '\0';
    e->deleted_at = 0;
    FILE *fp = fs_fopen_utf8(meta_path, "rb");
    if (!fp) return;
    char line[CFFS_MAX_PATH];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *cr = strchr(line, '\r');
        if (cr) *cr = '\0';
        if (strncmp(line, "vpath=", 6) == 0) {
            copy_str(e->orig_vpath, sizeof(e->orig_vpath), line + 6);
        } else if (strncmp(line, "time=", 5) == 0) {
            e->deleted_at = (int64_t)strtoll(line + 5, NULL, 10);
        } else if (strncmp(line, "user=", 5) == 0) {
            snprintf(e->user, sizeof(e->user), "%.63s", line + 5);
        }
    }
    fclose(fp);
}

/* Recursive delete used by purge (fs_remove_utf8 only removes empty dirs). */
static int remove_recursive(const char *real_path) {
    fs_info_t st;
    if (fs_stat_utf8(real_path, &st) != 0) return -1;
    if (!st.is_dir) return fs_remove_utf8(real_path);
    fs_dir_t *dp = fs_opendir_utf8(real_path);
    if (!dp) return -1;
    fs_dirent_t ent;
    int rc = 0;
    while (fs_readdir_utf8(dp, &ent) > 0) {
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        char child[CFFS_MAX_PATH];
        if (path_join(child, sizeof(child), real_path, ent.name) != 0) { rc = -1; continue; }
        if (remove_recursive(child) != 0) rc = -1;
    }
    fs_closedir_utf8(dp);
    if (fs_remove_utf8(real_path) != 0) rc = -1;
    return rc;
}

int trash_move(server_config_t *cfg, const resolved_path_t *res, const char *user) {
    if (!cfg || !res || res->is_virtual_root || res->is_mount_root) return -1;
    char root_real[CFFS_MAX_PATH];
    if (mount_root_real(cfg, res->mount_name, root_real, sizeof(root_real)) != 0) return -1;
    char trash_dir[CFFS_MAX_PATH];
    if (trash_dir_path(root_real, trash_dir, sizeof(trash_dir)) != 0) return -1;

    trash_lock();
    int rc = -1;
    char entry_name[CFFS_MAX_NAME];
    char src[CFFS_MAX_PATH], dst[CFFS_MAX_PATH], meta[CFFS_MAX_PATH];
    if (ensure_trash_dir(trash_dir) == 0 &&
        unique_trash_name(trash_dir, base_name_of(res->real_path),
                          entry_name, sizeof(entry_name)) == 0) {
        char meta_name[CFFS_MAX_NAME + 8];
        snprintf(meta_name, sizeof(meta_name), "%.*s.meta", CFFS_MAX_NAME - 1, entry_name);
        snprintf(src, sizeof(src), "%s", res->real_path);
        if (path_join(dst, sizeof(dst), trash_dir, entry_name) != 0 ||
            path_join(meta, sizeof(meta), trash_dir, meta_name) != 0) {
            trash_unlock();
            return -1;
        }
        if (fs_rename_utf8(src, dst) == 0) {
            if (write_meta(meta, res->clean_vpath, (int64_t)time(NULL), user) == 0) {
                rc = 0;
            } else {
                /* Roll back: put it back where it was. */
                fs_rename_utf8(dst, src);
            }
        }
    }
    trash_unlock();
    return rc;
}

int trash_list_mount(server_config_t *cfg, const char *mount_name,
                     trash_entry_t **out, int *count) {
    if (!cfg || !mount_name || !out || !count) return -1;
    *out = NULL;
    *count = 0;
    char root_real[CFFS_MAX_PATH];
    if (mount_root_real(cfg, mount_name, root_real, sizeof(root_real)) != 0) return -1;
    char trash_dir[CFFS_MAX_PATH];
    if (trash_dir_path(root_real, trash_dir, sizeof(trash_dir)) != 0) return -1;

    trash_lock();
    fs_dir_t *dp = fs_opendir_utf8(trash_dir);
    if (!dp) {
        trash_unlock();
        return 0; /* No trash yet: empty list. */
    }
    trash_entry_t *arr = (trash_entry_t *)calloc(TRASH_MAX_ENTRIES, sizeof(trash_entry_t));
    int n = 0;
    if (arr) {
        fs_dirent_t ent;
        while (n < TRASH_MAX_ENTRIES && fs_readdir_utf8(dp, &ent) > 0) {
            if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
            size_t len = strlen(ent.name);
            if (len > 5 && strcmp(ent.name + len - 5, ".meta") == 0) continue; /* sidecars */
            trash_entry_t *e = &arr[n];
            snprintf(e->trash_name, sizeof(e->trash_name), "%s", ent.name);
            e->is_dir = ent.is_dir;
            e->size = ent.is_dir ? 0 : ent.size;
            e->deleted_at = ent.mtime;
            char meta_name[CFFS_MAX_NAME + 8];
            char meta[CFFS_MAX_PATH];
            snprintf(meta_name, sizeof(meta_name), "%.*s.meta", CFFS_MAX_NAME - 1, ent.name);
            if (path_join(meta, sizeof(meta), trash_dir, meta_name) == 0) read_meta(meta, e);
            n++;
        }
    }
    fs_closedir_utf8(dp);
    trash_unlock();
    if (!arr) return -1;
    *out = arr;
    *count = n;
    return 0;
}

int trash_restore(server_config_t *cfg, const char *mount_name, const char *trash_name) {
    if (!cfg || !mount_name || !trash_name || trash_name[0] == '\0') return -1;
    /* The trash name must be a plain entry name, never a path. */
    if (strchr(trash_name, '/') || strchr(trash_name, '\\') ||
        strcmp(trash_name, ".") == 0 || strcmp(trash_name, "..") == 0) return -1;
    char root_real[CFFS_MAX_PATH];
    if (mount_root_real(cfg, mount_name, root_real, sizeof(root_real)) != 0) return -1;
    char trash_dir[CFFS_MAX_PATH];
    if (trash_dir_path(root_real, trash_dir, sizeof(trash_dir)) != 0) return -1;
    char meta_name[CFFS_MAX_NAME + 8];
    char src[CFFS_MAX_PATH], meta[CFFS_MAX_PATH];
    snprintf(meta_name, sizeof(meta_name), "%.*s.meta", CFFS_MAX_NAME - 1, trash_name);
    if (path_join(src, sizeof(src), trash_dir, trash_name) != 0 ||
        path_join(meta, sizeof(meta), trash_dir, meta_name) != 0) return -1;

    trash_lock();
    int rc = -1;
    fs_info_t st;
    if (fs_stat_utf8(src, &st) == 0) {
        trash_entry_t e;
        memset(&e, 0, sizeof(e));
        read_meta(meta, &e);
        if (e.orig_vpath[0] != '\0') {
            /* Prefer the original parent; fall back to the mount root. */
            char parent_vpath[CFFS_MAX_PATH];
            snprintf(parent_vpath, sizeof(parent_vpath), "%s", e.orig_vpath);
            char *slash = strrchr(parent_vpath, '/');
            resolved_path_t parent;
            bool parent_ok = false;
            if (slash && slash != parent_vpath) {
                *slash = '\0';
                if (path_guard_resolve(cfg, parent_vpath, &parent) == 0 &&
                    !parent.is_virtual_root) {
                    fs_info_t pst;
                    if (fs_stat_utf8(parent.real_path, &pst) == 0 && pst.is_dir) {
                        parent_ok = true;
                    }
                }
            }
            char dest_dir[CFFS_MAX_PATH];
            if (parent_ok) {
                snprintf(dest_dir, sizeof(dest_dir), "%s", parent.real_path);
            } else {
                snprintf(dest_dir, sizeof(dest_dir), "%s", root_real);
            }
            char dest_name[CFFS_MAX_NAME];
            if (unique_trash_name(dest_dir, base_name_of(e.orig_vpath),
                                  dest_name, sizeof(dest_name)) == 0) {
                char dst[CFFS_MAX_PATH];
                if (path_join(dst, sizeof(dst), dest_dir, dest_name) == 0 &&
                    fs_rename_utf8(src, dst) == 0) {
                    fs_remove_utf8(meta);
                    rc = 0;
                }
            }
        }
    }
    trash_unlock();
    return rc;
}

int trash_purge(server_config_t *cfg, const char *mount_name, const char *trash_name) {
    if (!cfg || !mount_name || !trash_name || trash_name[0] == '\0') return -1;
    if (strchr(trash_name, '/') || strchr(trash_name, '\\') ||
        strcmp(trash_name, ".") == 0 || strcmp(trash_name, "..") == 0) return -1;
    char root_real[CFFS_MAX_PATH];
    if (mount_root_real(cfg, mount_name, root_real, sizeof(root_real)) != 0) return -1;
    char trash_dir[CFFS_MAX_PATH];
    if (trash_dir_path(root_real, trash_dir, sizeof(trash_dir)) != 0) return -1;
    char meta_name[CFFS_MAX_NAME + 8];
    char target[CFFS_MAX_PATH], meta[CFFS_MAX_PATH];
    snprintf(meta_name, sizeof(meta_name), "%.*s.meta", CFFS_MAX_NAME - 1, trash_name);
    if (path_join(target, sizeof(target), trash_dir, trash_name) != 0 ||
        path_join(meta, sizeof(meta), trash_dir, meta_name) != 0) return -1;

    trash_lock();
    int rc = remove_recursive(target);
    if (rc == 0) fs_remove_utf8(meta);
    trash_unlock();
    return rc;
}

int trash_purge_all(server_config_t *cfg, const char *mount_name) {
    trash_entry_t *arr = NULL;
    int count = 0;
    if (trash_list_mount(cfg, mount_name, &arr, &count) != 0) return -1;
    int rc = 0;
    for (int i = 0; i < count; i++) {
        if (trash_purge(cfg, mount_name, arr[i].trash_name) != 0) rc = -1;
    }
    free(arr);
    return rc;
}

void trash_auto_purge(server_config_t *cfg) {
    if (!cfg || !cfg->enable_trash || cfg->trash_retention_days <= 0) return;
    int64_t cutoff = (int64_t)time(NULL) - (int64_t)cfg->trash_retention_days * 86400;
    cffs_mutex_lock(&cfg->lock);
    int mounts = cfg->mount_count;
    char names[CFFS_MAX_MOUNTS][128];
    for (int i = 0; i < mounts; i++) {
        snprintf(names[i], sizeof(names[i]), "%s", cfg->mounts[i].name);
    }
    cffs_mutex_unlock(&cfg->lock);

    for (int i = 0; i < mounts; i++) {
        trash_entry_t *arr = NULL;
        int count = 0;
        if (trash_list_mount(cfg, names[i], &arr, &count) != 0) continue;
        int purged = 0;
        for (int j = 0; j < count; j++) {
            if (arr[j].deleted_at > 0 && arr[j].deleted_at < cutoff) {
                if (trash_purge(cfg, names[i], arr[j].trash_name) == 0) purged++;
            }
        }
        free(arr);
        if (purged > 0) {
            printf("[回收站] 挂载 %s 自动清空 %d 个超过 %d 天的条目\n",
                   names[i], purged, cfg->trash_retention_days);
            fflush(stdout);
        }
    }
}
