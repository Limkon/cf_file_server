#ifndef CFFS_SEARCH_H
#define CFFS_SEARCH_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CFFS_SEARCH_MAX_RESULTS 200
#define CFFS_SEARCH_MAX_VISITED 30000
#define CFFS_SEARCH_MAX_DEPTH 12
#define CFFS_SEARCH_MAX_QUERY 128

typedef struct {
    char vpath[CFFS_MAX_PATH];   /* Virtual path, e.g. "/D盘/Movies/a.mp4" */
    char name[CFFS_MAX_NAME];
    bool is_dir;
    uint64_t size;
    int64_t mtime;
} search_result_t;

typedef struct {
    search_result_t *items;
    size_t count;
    size_t visited;
    bool truncated;
} search_results_t;

void search_results_free(search_results_t *r);

/* Search file/dir names for a case-insensitive substring match.
 * base_vpath: "/" searches all mounts, otherwise a virtual dir such as
 * "/D盘/Movies". Scope is strictly limited to configured mounts.
 * Returns 0 on success, -1 on invalid args, -2 on forbidden traversal. */
int file_search(server_config_t *cfg, const char *base_vpath,
                const char *keyword, search_results_t *out,
                char *err_buf, size_t err_sz);

#endif /* CFFS_SEARCH_H */
