#ifndef CFFS_RENDER_H
#define CFFS_RENDER_H

#include "config.h"
#include "path_guard.h"
#include "search.h"
#include "util.h"

int render_virtual_root_html(server_config_t *cfg, strbuf_t *out);
int render_directory_html(server_config_t *cfg, const resolved_path_t *dir_res, strbuf_t *out);
int render_search_html(server_config_t *cfg, const char *base_vpath, const char *keyword,
                       const search_results_t *results, const char *err_msg, strbuf_t *out);

#endif /* CFFS_RENDER_H */
