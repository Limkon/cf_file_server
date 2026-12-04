#include "search.h"
#include "path_guard.h"
#include "util.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

void search_results_free(search_results_t *r) {
    if (!r) return;
    free(r->items);
    r->items = NULL;
    r->count = 0;
    r->visited = 0;
    r->truncated = false;
}

/* Byte-wise case-insensitive substring search. ASCII letters are folded;
 * non-ASCII UTF-8 bytes (e.g. Chinese) are matched exactly. */
static bool name_contains(const char *haystack, const char *needle) {
    if (!haystack || !needle || *needle == '\0') return false;
    size_t hlen = strlen(haystack);
    size_t nlen = strlen(needle);
    if (nlen > hlen) return false;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        bool match = true;
        for (size_t j = 0; j < nlen; j++) {
            unsigned char a = (unsigned char)haystack[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a < 0x80 && b < 0x80) {
                if (tolower(a) != tolower(b)) { match = false; break; }
            } else {
                if (a != b) { match = false; break; }
            }
        }
        if (match) return true;
    }
    return false;
}

typedef struct {
    server_config_t *cfg;
    const char *keyword;
    search_results_t *out;
    bool stop;
} search_ctx_t;

static bool search_add(search_ctx_t *ctx, const char *vpath, const fs_dirent_t *ent) {
    search_results_t *out = ctx->out;
    if (out->count >= CFFS_SEARCH_MAX_RESULTS) {
        out->truncated = true;
        ctx->stop = true;
        return false;
    }
    search_result_t *slot = &out->items[out->count];
    snprintf(slot->vpath, sizeof(slot->vpath), "%s", vpath);
    snprintf(slot->name, sizeof(slot->name), "%s", ent->name);
    slot->is_dir = ent->is_dir;
    slot->size = ent->size;
    slot->mtime = ent->mtime;
    out->count++;
    if (out->count >= CFFS_SEARCH_MAX_RESULTS) {
        out->truncated = true;
        ctx->stop = true;
    }
    return true;
}

static void search_walk(search_ctx_t *ctx, const char *real_dir,
                        const char *virt_dir, int depth) {
    if (ctx->stop || depth > CFFS_SEARCH_MAX_DEPTH) {
        if (depth > CFFS_SEARCH_MAX_DEPTH) ctx->out->truncated = true;
        return;
    }
    fs_dir_t *dp = fs_opendir_utf8(real_dir);
    if (!dp) return;

    fs_dirent_t ent;
    while (!ctx->stop && fs_readdir_utf8(dp, &ent) > 0) {
        if (strcmp(ent.name, ".cffs_trash") == 0) continue; /* recycle bin */
        ctx->out->visited++;
        if (ctx->out->visited >= CFFS_SEARCH_MAX_VISITED) {
            ctx->out->truncated = true;
            ctx->stop = true;
            break;
        }

        char child_vpath[CFFS_MAX_PATH];
        int n = snprintf(child_vpath, sizeof(child_vpath), "%s/%s", virt_dir, ent.name);
        if (n < 0 || (size_t)n >= sizeof(child_vpath)) {
            continue;
        }

        if (name_contains(ent.name, ctx->keyword)) {
            search_add(ctx, child_vpath, &ent);
            if (ctx->stop) break;
        }

        if (ent.is_dir) {
            char child_real[CFFS_MAX_PATH];
            size_t rlen = strlen(real_dir);
            bool has_sep = (rlen > 0 && real_dir[rlen - 1] == PATH_SEP_CHAR);
            int m = snprintf(child_real, sizeof(child_real), "%s%s%s",
                             real_dir, has_sep ? "" : PATH_SEP_STR, ent.name);
            if (m < 0 || (size_t)m >= sizeof(child_real)) continue;
            /* Re-resolve through the guard so symlinks/junctions that escape
             * the mount are never followed. */
            resolved_path_t cres;
            if (path_guard_resolve(ctx->cfg, child_vpath, &cres) != 0) continue;
            search_walk(ctx, cres.real_path, child_vpath, depth + 1);
        }
    }
    fs_closedir_utf8(dp);
}

int file_search(server_config_t *cfg, const char *base_vpath,
                const char *keyword, search_results_t *out,
                char *err_buf, size_t err_sz) {
    if (!cfg || !out) return -1;
    memset(out, 0, sizeof(*out));
    if (!keyword || *keyword == '\0') {
        if (err_buf) snprintf(err_buf, err_sz, "搜索关键词不能为空");
        return -1;
    }
    if (strlen(keyword) > CFFS_SEARCH_MAX_QUERY) {
        if (err_buf) snprintf(err_buf, err_sz, "搜索关键词过长");
        return -1;
    }
    /* Reject path separators in keyword: we match single file/dir names. */
    if (strchr(keyword, '/') || strchr(keyword, '\\')) {
        if (err_buf) snprintf(err_buf, err_sz, "关键词不能包含路径分隔符");
        return -1;
    }
    if (!base_vpath || *base_vpath == '\0') base_vpath = "/";

    out->items = (search_result_t *)calloc(CFFS_SEARCH_MAX_RESULTS, sizeof(search_result_t));
    if (!out->items) {
        if (err_buf) snprintf(err_buf, err_sz, "内存分配失败");
        return -1;
    }

    search_ctx_t ctx;
    ctx.cfg = cfg;
    ctx.keyword = keyword;
    ctx.out = out;
    ctx.stop = false;

    if (strcmp(base_vpath, "/") == 0) {
        /* Snapshot mount aliases so we don't hold the lock while walking. */
        char aliases[CFFS_MAX_MOUNTS][128];
        int alias_count = 0;
        cffs_mutex_lock(&cfg->lock);
        for (int i = 0; i < cfg->mount_count && i < CFFS_MAX_MOUNTS; i++) {
            snprintf(aliases[alias_count], sizeof(aliases[alias_count]),
                     "%s", cfg->mounts[i].name);
            alias_count++;
        }
        cffs_mutex_unlock(&cfg->lock);

        if (alias_count == 0) {
            if (err_buf) snprintf(err_buf, err_sz, "当前尚未配置任何挂载目录");
            search_results_free(out);
            return -1;
        }

        for (int i = 0; i < alias_count && !ctx.stop; i++) {
            char mount_vpath[160];
            snprintf(mount_vpath, sizeof(mount_vpath), "/%.127s", aliases[i]);
            resolved_path_t res;
            int rc = path_guard_resolve(cfg, mount_vpath, &res);
            if (rc == -2) {
                search_results_free(out);
                if (err_buf) snprintf(err_buf, err_sz, "检测到非法路径越界访问，已拦截");
                return -2;
            }
            if (rc != 0) continue; /* mount offline: skip */
            /* Match the mount alias itself. */
            if (name_contains(res.mount_name, keyword)) {
                fs_dirent_t ment;
                memset(&ment, 0, sizeof(ment));
                snprintf(ment.name, sizeof(ment.name), "%s", res.mount_name);
                ment.is_dir = true;
                search_add(&ctx, res.clean_vpath, &ment);
                if (ctx.stop) break;
            }
            search_walk(&ctx, res.real_path, res.clean_vpath, 1);
        }
        return 0;
    }

    resolved_path_t base;
    int rc = path_guard_resolve(cfg, base_vpath, &base);
    if (rc == -2) {
        search_results_free(out);
        if (err_buf) snprintf(err_buf, err_sz, "检测到非法路径越界访问，已拦截");
        return -2;
    }
    if (rc != 0) {
        search_results_free(out);
        if (err_buf) snprintf(err_buf, err_sz, "搜索起点目录无效");
        return -1;
    }
    fs_info_t st;
    if (fs_stat_utf8(base.real_path, &st) != 0 || !st.exists || !st.is_dir) {
        search_results_free(out);
        if (err_buf) snprintf(err_buf, err_sz, "搜索起点目录不存在");
        return -1;
    }
    search_walk(&ctx, base.real_path, base.clean_vpath, 1);
    return 0;
}
