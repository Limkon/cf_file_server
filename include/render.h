#ifndef CFFS_RENDER_H
#define CFFS_RENDER_H

#include "config.h"
#include "http.h"
#include "path_guard.h"
#include "search.h"
#include "share.h"
#include "util.h"

/* req carries the authenticated identity (account_idx/acct_perms/auth_user);
 * pages hide actions the current account may not use. */
int render_virtual_root_html(server_config_t *cfg, const http_request_t *req, strbuf_t *out);
int render_directory_html(server_config_t *cfg, const http_request_t *req,
                           const resolved_path_t *dir_res, strbuf_t *out);
int render_search_html(server_config_t *cfg, const http_request_t *req,
                       const char *base_vpath, const char *keyword,
                       const search_results_t *results, const char *err_msg, strbuf_t *out);
int render_trash_html(server_config_t *cfg, const http_request_t *req, strbuf_t *out);
/* Public, read-only page for a share link. */
int render_share_html(server_config_t *cfg, const share_entry_t *share,
                      const char *sub, const char *real_dir, strbuf_t *out);
/* Logged-in management page for share links. */
int render_shares_page(server_config_t *cfg, const http_request_t *req, strbuf_t *out);

#endif /* CFFS_RENDER_H */
