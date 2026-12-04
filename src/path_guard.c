#include "path_guard.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool path_prefix_match(const char *root, const char *target) {
    size_t rlen = strlen(root);
    size_t tlen = strlen(target);
    if (tlen < rlen) return false;

#ifdef _WIN32
    for (size_t i = 0; i < rlen; i++) {
        if (tolower((unsigned char)root[i]) != tolower((unsigned char)target[i])) {
            return false;
        }
    }
#else
    if (strncmp(root, target, rlen) != 0) return false;
#endif

    if (tlen == rlen) return true;
    if (rlen > 0 && root[rlen - 1] == PATH_SEP_CHAR) return true;
    return target[rlen] == PATH_SEP_CHAR;
}

static bool has_unsafe_subpath(const char *sub) {
    if (!sub) return true;
    /* Block colons (Windows drive injection or NTFS Alternate Data Streams) */
    if (strchr(sub, ':') != NULL) return true;

    const char *p = sub;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        if (*p == '\0') break;
        const char *end = p;
        while (*end && *end != '/' && *end != '\\') end++;
        size_t seg_len = (size_t)(end - p);
        if ((seg_len == 1 && p[0] == '.') ||
            (seg_len == 2 && p[0] == '.' && p[1] == '.')) {
            return true;
        }
        /* The recycle bin is managed only through the trash API/page. */
        if (seg_len == 11 && strncmp(p, ".cffs_trash", 11) == 0) {
            return true;
        }
        p = end;
    }
    return false;
}

int path_guard_resolve(server_config_t *cfg, const char *decoded_vpath, resolved_path_t *out) {
    if (!cfg || !decoded_vpath || !out) return -1;
    memset(out, 0, sizeof(*out));

    const char *p = decoded_vpath;
    while (*p == '/') p++;

    if (*p == '\0') {
        out->is_virtual_root = true;
        snprintf(out->clean_vpath, sizeof(out->clean_vpath), "/");
        return 0;
    }

    /* Extract first segment = mount alias */
    const char *slash = strchr(p, '/');
    size_t alias_len = slash ? (size_t)(slash - p) : strlen(p);
    if (alias_len == 0 || alias_len >= sizeof(out->mount_name)) return -1;

    char alias[128];
    memcpy(alias, p, alias_len);
    alias[alias_len] = '\0';

    const char *sub = slash ? (slash + 1) : "";
    while (*sub == '/') sub++;

    if (has_unsafe_subpath(sub)) {
        return -2;
    }

    /* Copy mount root under mutex */
    char mount_raw[CFFS_MAX_PATH] = {0};
    bool found = false;
    cffs_mutex_lock(&cfg->lock);
    for (int i = 0; i < cfg->mount_count; i++) {
        if (strcmp(cfg->mounts[i].name, alias) == 0) {
            snprintf(mount_raw, sizeof(mount_raw), "%s", cfg->mounts[i].raw_path);
            found = true;
            break;
        }
    }
    cffs_mutex_unlock(&cfg->lock);

    if (!found) return -1;

    char canon_root[CFFS_MAX_PATH];
    if (fs_canonicalize_utf8(mount_raw, canon_root, sizeof(canon_root)) != 0) {
        return -1;
    }

    /* Strip trailing slashes from sub */
    char clean_sub[CFFS_MAX_PATH];
    snprintf(clean_sub, sizeof(clean_sub), "%s", sub);
    size_t slen = strlen(clean_sub);
    while (slen > 0 && (clean_sub[slen - 1] == '/' || clean_sub[slen - 1] == '\\')) {
        clean_sub[--slen] = '\0';
    }

    char candidate[CFFS_MAX_PATH];
    if (clean_sub[0] == '\0') {
        snprintf(candidate, sizeof(candidate), "%s", canon_root);
    } else {
        char native_sub[CFFS_MAX_PATH];
        snprintf(native_sub, sizeof(native_sub), "%s", clean_sub);
        for (size_t i = 0; native_sub[i]; i++) {
            if (native_sub[i] == '/' || native_sub[i] == '\\') {
                native_sub[i] = PATH_SEP_CHAR;
            }
        }
        size_t rlen = strlen(canon_root);
        bool root_has_sep = (rlen > 0 && canon_root[rlen - 1] == PATH_SEP_CHAR);
        int n = snprintf(candidate, sizeof(candidate), "%s%s%s",
                         canon_root, root_has_sep ? "" : PATH_SEP_STR, native_sub);
        if (n < 0 || (size_t)n >= sizeof(candidate)) return -1;
    }

    char canon_target[CFFS_MAX_PATH];
    if (fs_canonicalize_utf8(candidate, canon_target, sizeof(canon_target)) != 0) {
        return -1;
    }

    if (!path_prefix_match(canon_root, canon_target)) {
        return -2;
    }

    int n = snprintf(out->mount_name, sizeof(out->mount_name), "%s", alias);
    if (n < 0 || (size_t)n >= sizeof(out->mount_name)) return -1;
    n = snprintf(out->real_path, sizeof(out->real_path), "%s", canon_target);
    if (n < 0 || (size_t)n >= sizeof(out->real_path)) return -1;
    out->is_mount_root = (strcmp(canon_root, canon_target) == 0);

    if (clean_sub[0] == '\0') {
        n = snprintf(out->clean_vpath, sizeof(out->clean_vpath), "/%s", alias);
    } else {
        /* Keep forward slashes in clean_vpath */
        for (size_t i = 0; clean_sub[i]; i++) {
            if (clean_sub[i] == '\\') clean_sub[i] = '/';
        }
        n = snprintf(out->clean_vpath, sizeof(out->clean_vpath), "/%s/%s", alias, clean_sub);
    }
    if (n < 0 || (size_t)n >= sizeof(out->clean_vpath)) return -1;

    return 0;
}

int path_guard_join_child(server_config_t *cfg, const resolved_path_t *parent_dir,
                          const char *child_name, char *out_real, size_t out_sz) {
    if (!cfg || !parent_dir || parent_dir->is_virtual_root || !is_valid_single_name(child_name)) {
        return -1;
    }

    char child_vpath[CFFS_MAX_PATH];
    int n = snprintf(child_vpath, sizeof(child_vpath), "%s/%s",
                     parent_dir->clean_vpath, child_name);
    if (n < 0 || (size_t)n >= sizeof(child_vpath)) return -1;

    resolved_path_t child_res;
    if (path_guard_resolve(cfg, child_vpath, &child_res) != 0) {
        return -1;
    }

    int written = snprintf(out_real, out_sz, "%s", child_res.real_path);
    if (written < 0 || (size_t)written >= out_sz) return -1;
    return 0;
}
