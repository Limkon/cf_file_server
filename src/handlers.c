#include "handlers.h"
#include "audit.h"
#include "auth.h"
#include "path_guard.h"
#include "render.h"
#include "search.h"
#include "trash.h"
#include "util.h"
#include "zip_archive.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void send_json_ok(sock_t client) {
    http_send_json(client, 200, "{\"ok\":true}");
}

static void send_json_err(sock_t client, int status, const char *err_msg) {
    strbuf_t sb;
    sb_init(&sb, 256);
    sb_append_str(&sb, "{\"ok\":false,\"error\":\"");
    sb_append_json_escaped(&sb, err_msg ? err_msg : "操作失败");
    sb_append_str(&sb, "\"}");
    http_send_json(client, status, sb.data);
    sb_free(&sb);
}

static void handle_file_stream(sock_t client, const http_request_t *req,
                               const char *real_path, uint64_t file_size, bool is_head) {
    const char *slash = strrchr(real_path, PATH_SEP_CHAR);
    const char *fname = slash ? (slash + 1) : real_path;
    const char *mime = guess_mime_type(fname);

    char dl_flag[16] = {0};
    bool force_dl = (query_get_param(req->query, "dl", dl_flag, sizeof(dl_flag)) == 0 &&
                     strcmp(dl_flag, "1") == 0);

    strbuf_t disp;
    sb_init(&disp, 256);
    sb_append_str(&disp, "Accept-Ranges: bytes\r\nContent-Disposition: ");
    sb_append_str(&disp, force_dl ? "attachment" : "inline");
    sb_append_str(&disp, "; filename*=UTF-8''");
    sb_append_url_encoded_path(&disp, fname);
    sb_append_str(&disp, "\r\n");

    uint64_t start = 0;
    uint64_t end = (file_size > 0) ? (file_size - 1) : 0;
    bool partial = false;

    if (req->range_header[0] != '\0' && file_size > 0) {
        int rrc = parse_http_range(req->range_header, file_size, &start, &end);
        if (rrc == -2) {
            char cr[128];
            snprintf(cr, sizeof(cr), "Content-Range: bytes */%" PRIu64 "\r\n", file_size);
            http_send_response(client, 416, "Range Not Satisfiable", "text/plain", cr, "", 0);
            sb_free(&disp);
            return;
        } else if (rrc == 0) {
            partial = true;
            sb_appendf(&disp, "Content-Range: bytes %" PRIu64 "-%" PRIu64 "/%" PRIu64 "\r\n",
                       start, end, file_size);
        }
    }

    uint64_t send_len = (file_size == 0) ? 0 : (end - start + 1);

    FILE *fp = NULL;
    if (!is_head && send_len > 0) {
        fp = fs_fopen_utf8(real_path, "rb");
        if (!fp) {
            sb_free(&disp);
            http_send_error(client, 403, "Forbidden", "无法读取文件（可能没有权限或文件正在被独占）");
            return;
        }
        if (start > 0 && fs_fseek64(fp, start, SEEK_SET) != 0) {
            fclose(fp);
            sb_free(&disp);
            http_send_error(client, 500, "Internal Server Error", "文件定位失败");
            return;
        }
    }

    char hdr[2048];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %" PRIu64 "\r\n"
        "Connection: close\r\n"
        "%s"
        "\r\n",
        partial ? 206 : 200,
        partial ? "Partial Content" : "OK",
        mime,
        send_len,
        disp.data
    );
    sb_free(&disp);

    if (hn <= 0 || (size_t)hn >= sizeof(hdr) || http_send_all(client, hdr, (size_t)hn) != 0) {
        if (fp) fclose(fp);
        return;
    }

    if (fp) {
        size_t buf_sz = 65536;
        unsigned char *buf = (unsigned char *)malloc(buf_sz);
        if (buf) {
            uint64_t remain = send_len;
            while (remain > 0) {
                size_t want = (remain < buf_sz) ? (size_t)remain : buf_sz;
                size_t got = fread(buf, 1, want, fp);
                if (got == 0) break;
                if (http_send_all(client, buf, got) != 0) break;
                remain -= got;
            }
            free(buf);
        }
        fclose(fp);
    }
}

static void handle_directory_download(sock_t client, const resolved_path_t *res) {
    const char *name = strrchr(res->clean_vpath, '/');
    name = (name && name[1]) ? name + 1 : res->mount_name;

    uint64_t archive_size = 0;
    char err[256] = {0};
    FILE *archive = zip_archive_directory(res->real_path, name, &archive_size, err, sizeof(err));
    if (!archive) {
        http_send_error(client, 500, "Internal Server Error", err[0] ? err : "目录打包失败");
        return;
    }

    strbuf_t headers;
    sb_init(&headers, 256);
    sb_append_str(&headers,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename*=UTF-8''");
    sb_append_url_encoded_path(&headers, name);
    sb_appendf(&headers,
        ".zip\r\nContent-Length: %" PRIu64 "\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        archive_size);

    if (http_send_all(client, headers.data, headers.len) == 0) {
        unsigned char *buf = (unsigned char *)malloc(65536);
        if (buf) {
            size_t got;
            while ((got = fread(buf, 1, 65536, archive)) > 0) {
                if (http_send_all(client, buf, got) != 0) break;
            }
            free(buf);
        }
    }
    sb_free(&headers);
    fclose(archive);
}

static void handle_api_upload(server_config_t *cfg, sock_t client, http_request_t *req) {
    if (!cfg->allow_upload) {
        send_json_err(client, 403, "当前配置已禁用上传功能");
        return;
    }
    if (!(req->acct_perms & ACCT_P_UPLOAD)) {
        send_json_err(client, 403, "当前账号没有上传权限");
        return;
    }

    char vpath[CFFS_MAX_PATH] = {0};
    char fname[CFFS_MAX_NAME] = {0};
    char off_str[64] = {0};
    if (query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0 ||
        query_get_param(req->query, "name", fname, sizeof(fname)) != 0) {
        send_json_err(client, 400, "缺少 path 或 name 参数");
        return;
    }

    uint64_t offset = 0;
    if (query_get_param(req->query, "offset", off_str, sizeof(off_str)) == 0) {
        offset = (uint64_t)strtoull(off_str, NULL, 10);
    }

    resolved_path_t dir_res;
    if (path_guard_resolve(cfg, vpath, &dir_res) != 0 || dir_res.is_virtual_root) {
        send_json_err(client, 403, "目标目录无效或禁止在根目录直接上传");
        return;
    }

    fs_info_t dst_st;
    if (fs_stat_utf8(dir_res.real_path, &dst_st) != 0 || !dst_st.is_dir) {
        send_json_err(client, 404, "目标文件夹不存在");
        return;
    }

    char target_real[CFFS_MAX_PATH];
    if (path_guard_join_child(cfg, &dir_res, fname, target_real, sizeof(target_real)) != 0) {
        send_json_err(client, 400, "文件名包含非法字符");
        return;
    }

    FILE *fp = NULL;
    if (offset == 0) {
        fp = fs_fopen_utf8(target_real, "wb");
    } else {
        fp = fs_fopen_utf8(target_real, "r+b");
        if (fp && fs_fseek64(fp, offset, SEEK_SET) != 0) {
            fclose(fp);
            fp = NULL;
        }
    }

    if (!fp) {
        send_json_err(client, 500, "无法写入目标文件（请检查磁盘权限或空间）");
        return;
    }

    size_t buf_sz = 65536;
    unsigned char *buf = (unsigned char *)malloc(buf_sz);
    if (!buf) {
        fclose(fp);
        send_json_err(client, 500, "内存分配失败");
        return;
    }

    uint64_t remain = req->content_length;
    bool write_ok = true;
    while (remain > 0) {
        size_t want = (remain < buf_sz) ? (size_t)remain : buf_sz;
        int n = http_read_body_chunk(client, req, buf, want);
        if (n <= 0) {
            write_ok = false;
            break;
        }
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
            write_ok = false;
            break;
        }
        remain -= (uint64_t)n;
    }

    free(buf);
    fclose(fp);

    if (!write_ok) {
        send_json_err(client, 500, "文件分片写入中断或磁盘已满");
        return;
    }
    {
        char detail[1024];
        snprintf(detail, sizeof(detail), "%s/%s +%llu字节", vpath, fname,
                 (unsigned long long)(req->content_length));
        audit_log(cfg, req->client_ip, req->auth_user, "UPLOAD", detail, "OK");
    }
    send_json_ok(client);
}

static void handle_api_mkdir(server_config_t *cfg, sock_t client, const http_request_t *req) {
    if (!cfg->allow_mkdir) {
        send_json_err(client, 403, "当前配置已禁用新建文件夹");
        return;
    }
    if (!(req->acct_perms & ACCT_P_MKDIR)) {
        send_json_err(client, 403, "当前账号没有新建目录权限");
        return;
    }
    char vpath[CFFS_MAX_PATH] = {0};
    char name[CFFS_MAX_NAME] = {0};
    if (query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0 ||
        query_get_param(req->query, "name", name, sizeof(name)) != 0) {
        send_json_err(client, 400, "参数不完整");
        return;
    }

    resolved_path_t dir_res;
    if (path_guard_resolve(cfg, vpath, &dir_res) != 0 || dir_res.is_virtual_root) {
        send_json_err(client, 403, "目标路径无效");
        return;
    }

    char child_real[CFFS_MAX_PATH];
    if (path_guard_join_child(cfg, &dir_res, name, child_real, sizeof(child_real)) != 0) {
        send_json_err(client, 400, "文件夹名称不合法");
        return;
    }

    if (fs_mkdir_utf8(child_real) != 0) {
        send_json_err(client, 500, "新建文件夹失败（可能同名目录已存在或无权限）");
        return;
    }
    {
        char detail[1024];
        snprintf(detail, sizeof(detail), "%s/%s", vpath, name);
        audit_log(cfg, req->client_ip, req->auth_user, "MKDIR", detail, "OK");
    }
    send_json_ok(client);
}

static void handle_api_delete(server_config_t *cfg, sock_t client, const http_request_t *req) {
    char vpath[CFFS_MAX_PATH] = {0};
    if (query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0) {
        send_json_err(client, 400, "缺少 path 参数");
        return;
    }

    resolved_path_t res;
    if (path_guard_resolve(cfg, vpath, &res) != 0 || res.is_virtual_root || res.is_mount_root) {
        send_json_err(client, 403, "不允许删除挂载根目录");
        return;
    }

    fs_info_t info;
    if (fs_stat_utf8(res.real_path, &info) != 0 || !info.exists) {
        send_json_err(client, 404, "目标不存在");
        return;
    }

    /* Delete password: when configured, deletion is enabled but every call
     * must supply the correct password (header preferred, query fallback). */
    bool need_del_pass = (cfg->delete_password[0] != '\0');
    if (need_del_pass) {
        long retry_after = 0;
        if (auth_is_blocked(AUTH_CH_DELETE, req->client_ip, &retry_after)) {
            auth_send_blocked(client, retry_after, "删除");
            return;
        }
        char provided[256] = {0};
        if (req->delete_pass_header[0] != '\0') {
            snprintf(provided, sizeof(provided), "%s", req->delete_pass_header);
        } else {
            query_get_param(req->query, "delpass", provided, sizeof(provided));
        }
        if (!auth_check_delete_password(cfg, provided)) {
            auth_record_result(AUTH_CH_DELETE, req->client_ip, false, provided[0] != '\0');
            audit_log(cfg, req->client_ip, req->auth_user, "DELETE", vpath, "密码错误");
            send_json_err(client, 403, "删除密码错误或未提供，拒绝删除");
            return;
        }
        auth_record_result(AUTH_CH_DELETE, req->client_ip, true, true);
        /* Password correct: deletion allowed regardless of allow_* switches,
         * but extra accounts still need their own delete bits. */
        if (info.is_dir ? !(req->acct_perms & ACCT_P_MKDIR)
                        : !(req->acct_perms & ACCT_P_DELETE)) {
            send_json_err(client, 403, "当前账号没有删除权限");
            return;
        }
    } else if (info.is_dir ? !cfg->allow_mkdir : !cfg->allow_delete) {
        send_json_err(client, 403, info.is_dir
            ? "当前配置已禁用移除目录功能（由 allow_mkdir 控制）"
            : "当前配置已禁用删除文件功能（由 allow_delete 控制）");
        return;
    } else if (info.is_dir ? !(req->acct_perms & ACCT_P_MKDIR)
                           : !(req->acct_perms & ACCT_P_DELETE)) {
        send_json_err(client, 403, "当前账号没有删除权限");
        return;
    }

    if (cfg->enable_trash) {
        /* Recycle bin: move into the mount's .cffs_trash instead of removing. */
        if (trash_move(cfg, &res, req->auth_user) != 0) {
            send_json_err(client, 500, "移入回收站失败（请检查磁盘权限或空间）");
            return;
        }
        audit_log(cfg, req->client_ip, req->auth_user, "DELETE", vpath, "TRASHED");
        send_json_ok(client);
        return;
    }
    if (fs_remove_utf8(res.real_path) != 0) {
        send_json_err(client, 500, "删除失败（若为文件夹，需先清空内部文件）");
        return;
    }
    audit_log(cfg, req->client_ip, req->auth_user, "DELETE", vpath, "OK");
    send_json_ok(client);
}

/* POST /api/trash?action=list|restore|purge|purge_all&mount=<name>[&name=<entry>]
 * Restore/purge require the same account bits as deleting that kind of item. */
static void handle_api_trash(server_config_t *cfg, sock_t client, const http_request_t *req) {
    if (!cfg->enable_trash) {
        send_json_err(client, 403, "回收站功能未启用");
        return;
    }
    if (!(req->acct_perms & (ACCT_P_DELETE | ACCT_P_MKDIR))) {
        send_json_err(client, 403, "当前账号没有管理回收站的权限");
        return;
    }
    char action[32] = {0}, mount[128] = {0}, name[CFFS_MAX_NAME] = {0};
    if (query_get_param(req->query, "action", action, sizeof(action)) != 0 ||
        query_get_param(req->query, "mount", mount, sizeof(mount)) != 0) {
        send_json_err(client, 400, "参数不完整");
        return;
    }

    if (strcmp(action, "list") == 0) {
        trash_entry_t *arr = NULL;
        int count = 0;
        if (trash_list_mount(cfg, mount, &arr, &count) != 0) {
            send_json_err(client, 404, "挂载不存在");
            return;
        }
        strbuf_t sb;
        sb_init(&sb, 4096);
        sb_append_str(&sb, "{\"ok\":true,\"items\":[");
        for (int i = 0; i < count; i++) {
            if (i > 0) sb_append_str(&sb, ",");
            sb_append_str(&sb, "{\"name\":\"");
            sb_append_json_escaped(&sb, arr[i].trash_name);
            sb_append_str(&sb, "\",\"orig\":\"");
            sb_append_json_escaped(&sb, arr[i].orig_vpath);
            sb_append_str(&sb, "\",\"user\":\"");
            sb_append_json_escaped(&sb, arr[i].user);
            sb_appendf(&sb, "\",\"time\":%lld,\"is_dir\":%s,\"size\":%" PRIu64 "}",
                       (long long)arr[i].deleted_at, arr[i].is_dir ? "true" : "false",
                       arr[i].size);
        }
        sb_append_str(&sb, "]}");
        http_send_json(client, 200, sb.data ? sb.data : "{}");
        sb_free(&sb);
        free(arr);
        return;
    }

    if (strcmp(action, "purge_all") == 0) {
        if (!(req->acct_perms & ACCT_P_DELETE) || !(req->acct_perms & ACCT_P_MKDIR)) {
            send_json_err(client, 403, "当前账号没有删除权限");
            return;
        }
        if (trash_purge_all(cfg, mount) != 0) {
            send_json_err(client, 500, "清空失败（请检查磁盘权限）");
            return;
        }
        audit_log(cfg, req->client_ip, req->auth_user, "PURGE_ALL", mount, "OK");
        send_json_ok(client);
        return;
    }

    if (query_get_param(req->query, "name", name, sizeof(name)) != 0) {
        send_json_err(client, 400, "缺少 name 参数");
        return;
    }

    if (strcmp(action, "restore") == 0 || strcmp(action, "purge") == 0) {
        /* The entry kind decides which account bit is required. */
        trash_entry_t *arr = NULL;
        int count = 0;
        if (trash_list_mount(cfg, mount, &arr, &count) != 0) {
            send_json_err(client, 404, "挂载不存在");
            return;
        }
        bool is_dir = false, found = false;
        for (int i = 0; i < count; i++) {
            if (strcmp(arr[i].trash_name, name) == 0) { is_dir = arr[i].is_dir; found = true; break; }
        }
        free(arr);
        if (!found) {
            send_json_err(client, 404, "回收站中没有该条目");
            return;
        }
        if (is_dir ? !(req->acct_perms & ACCT_P_MKDIR) : !(req->acct_perms & ACCT_P_DELETE)) {
            send_json_err(client, 403, "当前账号没有删除权限");
            return;
        }
        int rc = (strcmp(action, "restore") == 0)
            ? trash_restore(cfg, mount, name)
            : trash_purge(cfg, mount, name);
        if (rc != 0) {
            send_json_err(client, 500, strcmp(action, "restore") == 0
                ? "还原失败（原目录可能已不存在或磁盘权限不足）"
                : "彻底删除失败（请检查磁盘权限）");
            return;
        }
        audit_log(cfg, req->client_ip, req->auth_user,
                  strcmp(action, "restore") == 0 ? "RESTORE" : "PURGE",
                  name, "OK");
        send_json_ok(client);
        return;
    }

    send_json_err(client, 400, "未知操作");
}

static void handle_api_search(server_config_t *cfg, sock_t client, const http_request_t *req) {
    char keyword[CFFS_SEARCH_MAX_QUERY + 16] = {0};
    char base[CFFS_MAX_PATH] = {0};
    if (query_get_param(req->query, "q", keyword, sizeof(keyword)) != 0 ||
        keyword[0] == '\0') {
        send_json_err(client, 400, "缺少搜索关键词 q");
        return;
    }
    if (query_get_param(req->query, "path", base, sizeof(base)) != 0) {
        snprintf(base, sizeof(base), "/");
    }

    search_results_t results;
    char err[256] = {0};
    int rc = file_search(cfg, base, keyword, &results, err, sizeof(err));
    if (rc == -2) {
        send_json_err(client, 403, err[0] ? err : "检测到非法路径越界访问，已拦截");
        return;
    }
    if (rc != 0) {
        send_json_err(client, 400, err[0] ? err : "搜索失败");
        return;
    }

    strbuf_t sb;
    sb_init(&sb, 8192);
    sb_append_str(&sb, "{\"ok\":true,\"truncated\":");
    sb_append_str(&sb, results.truncated ? "true" : "false");
    sb_appendf(&sb, ",\"count\":%u,\"visited\":%u,\"results\":[",
               (unsigned)results.count, (unsigned)results.visited);
    for (size_t i = 0; i < results.count; i++) {
        const search_result_t *r = &results.items[i];
        char sz_str[64], tm_str[64];
        if (r->is_dir) snprintf(sz_str, sizeof(sz_str), "-");
        else format_human_size(r->size, sz_str, sizeof(sz_str));
        format_mtime(r->mtime, tm_str, sizeof(tm_str));
        if (i > 0) sb_append_str(&sb, ",");
        sb_append_str(&sb, "{\"path\":\"");
        sb_append_json_escaped(&sb, r->vpath);
        sb_append_str(&sb, "\",\"name\":\"");
        sb_append_json_escaped(&sb, r->name);
        sb_appendf(&sb, "\",\"is_dir\":%s,\"size_str\":\"",
                   r->is_dir ? "true" : "false");
        sb_append_json_escaped(&sb, sz_str);
        sb_append_str(&sb, "\",\"mtime_str\":\"");
        sb_append_json_escaped(&sb, tm_str);
        sb_append_str(&sb, "\"}");
    }
    sb_append_str(&sb, "]}");
    http_send_json(client, 200, sb.data);
    sb_free(&sb);
    search_results_free(&results);
}

static void handle_search_page(server_config_t *cfg, sock_t client, const http_request_t *req,
                               bool is_head) {
    char keyword[CFFS_SEARCH_MAX_QUERY + 16] = {0};
    char base[CFFS_MAX_PATH] = {0};
    query_get_param(req->query, "q", keyword, sizeof(keyword));
    if (query_get_param(req->query, "path", base, sizeof(base)) != 0) {
        snprintf(base, sizeof(base), "/");
    }
    strbuf_t html;
    if (keyword[0] == '\0') {
        render_search_html(cfg, req, base, keyword, NULL, NULL, &html);
    } else {
        search_results_t results;
        char err[256] = {0};
        int rc = file_search(cfg, base, keyword, &results, err, sizeof(err));
        if (rc == -2) {
            http_send_error(client, 403, "Forbidden", err[0] ? err : "检测到非法路径越界访问，已拦截");
            return;
        }
        if (rc != 0) {
            render_search_html(cfg, req, base, keyword, NULL, err[0] ? err : "搜索失败", &html);
        } else {
            render_search_html(cfg, req, base, keyword, &results, NULL, &html);
            search_results_free(&results);
        }
    }
    http_send_html(client, 200, html.data, is_head ? 0 : html.len);
    sb_free(&html);
}

#define CFFS_ZIPSEL_MAX_ITEMS 200
#define CFFS_ZIPSEL_MAX_BODY 65536

/* POST /api/download-zip: body is UTF-8 text, one URL-encoded virtual path
 * per line. Packs the selection into a single ZIP archive. */
static void handle_api_download_zip(server_config_t *cfg, sock_t client, http_request_t *req) {
    if (!cfg->allow_download) {
        send_json_err(client, 403, "当前配置已禁用下载功能");
        return;
    }
    if (!(req->acct_perms & ACCT_P_DOWNLOAD)) {
        send_json_err(client, 403, "当前账号没有下载权限");
        return;
    }
    if (req->content_length == 0 || req->content_length > CFFS_ZIPSEL_MAX_BODY) {
        send_json_err(client, 400, "请求体为空或过大（单次最多选择 200 项）");
        return;
    }

    size_t body_len = (size_t)req->content_length;
    char *body = (char *)malloc(body_len + 1);
    if (!body) {
        send_json_err(client, 500, "内存分配失败");
        return;
    }
    if (http_read_body_exact(client, req, body, body_len + 1) < 0) {
        free(body);
        send_json_err(client, 400, "请求体读取失败");
        return;
    }

    /* Resolve each line through the path guard (heap: ~420KB, too big for stack). */
    typedef struct {
        char real_path[CFFS_MAX_PATH];
        char zip_name[CFFS_MAX_NAME + 32];
        bool is_dir;
        int64_t mtime;
    } zipsel_item_t;
    zipsel_item_t *items = (zipsel_item_t *)calloc(CFFS_ZIPSEL_MAX_ITEMS, sizeof(zipsel_item_t));
    if (!items) {
        free(body);
        send_json_err(client, 500, "内存分配失败");
        return;
    }
    size_t n = 0;
    bool truncated = false;

    char *saveptr = NULL;
    char *line = str_next_tok(body, "\r\n", &saveptr);
    while (line) {
        char vpath[CFFS_MAX_PATH];
        if (line[0] != '\0' && url_decode(line, vpath, sizeof(vpath)) == 0) {
            if (n >= CFFS_ZIPSEL_MAX_ITEMS) {
                truncated = true;
                break;
            }
            resolved_path_t res;
            fs_info_t st;
            if (path_guard_resolve(cfg, vpath, &res) == 0 && !res.is_virtual_root &&
                fs_stat_utf8(res.real_path, &st) == 0 && st.exists) {
                const char *leaf = strrchr(res.clean_vpath, '/');
                leaf = (leaf && leaf[1]) ? (leaf + 1) : res.mount_name;
                /* De-duplicate leaf names so entries from different mounts
                 * never collide inside the archive. */
                char base[CFFS_MAX_NAME];
                snprintf(base, sizeof(base), "%s", leaf);
                for (int dup = 1; ; dup++) {
                    bool clash = false;
                    char cand[CFFS_MAX_NAME + 32];
                    if (dup == 1) {
                        snprintf(cand, sizeof(cand), "%s%s", base, st.is_dir ? "/" : "");
                    } else if (st.is_dir) {
                        snprintf(cand, sizeof(cand), "%s (%d)/", base, dup);
                    } else {
                        const char *dot = strrchr(base, '.');
                        if (dot && dot != base) {
                            snprintf(cand, sizeof(cand), "%.*s (%d)%s",
                                     (int)(dot - base), base, dup, dot);
                        } else {
                            snprintf(cand, sizeof(cand), "%s (%d)", base, dup);
                        }
                    }
                    for (size_t k = 0; k < n; k++) {
                        if (strcmp(items[k].zip_name, cand) == 0) { clash = true; break; }
                    }
                    if (!clash) {
                        snprintf(items[n].zip_name, sizeof(items[n].zip_name), "%s", cand);
                        break;
                    }
                }
                snprintf(items[n].real_path, sizeof(items[n].real_path), "%s", res.real_path);
                items[n].is_dir = st.is_dir;
                items[n].mtime = st.mtime;
                n++;
            }
        }
        line = str_next_tok(NULL, "\r\n", &saveptr);
    }
    free(body);

    if (n == 0) {
        free(items);
        send_json_err(client, 400, "所选文件均不存在或无效");
        return;
    }
    (void)truncated;

    const char **rp = (const char **)malloc(n * sizeof(char *));
    const char **zn = (const char **)malloc(n * sizeof(char *));
    bool *dirs = (bool *)malloc(n * sizeof(bool));
    int64_t *mts = (int64_t *)malloc(n * sizeof(int64_t));
    if (!rp || !zn || !dirs || !mts) {
        free(rp); free(zn); free(dirs); free(mts); free(items);
        send_json_err(client, 500, "内存分配失败");
        return;
    }
    for (size_t i = 0; i < n; i++) {
        rp[i] = items[i].real_path;
        zn[i] = items[i].zip_name;
        dirs[i] = items[i].is_dir;
        mts[i] = items[i].mtime;
    }

    uint64_t archive_size = 0;
    char err[256] = {0};
    FILE *archive = zip_archive_selection(rp, zn, dirs, mts, n,
                                          &archive_size, err, sizeof(err));
    free(rp); free(zn); free(dirs); free(mts); free(items);
    if (!archive) {
        send_json_err(client, 500, err[0] ? err : "选中文件打包失败");
        return;
    }

    const char *zip_label = "选中文件.zip";
    strbuf_t headers;
    sb_init(&headers, 256);
    sb_append_str(&headers,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename*=UTF-8''");
    sb_append_url_encoded_path(&headers, zip_label);
    sb_appendf(&headers,
        "\r\nContent-Length: %" PRIu64 "\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        archive_size);

    if (http_send_all(client, headers.data, headers.len) == 0) {
        unsigned char *buf = (unsigned char *)malloc(65536);
        if (buf) {
            size_t got;
            while ((got = fread(buf, 1, 65536, archive)) > 0) {
                if (http_send_all(client, buf, got) != 0) break;
            }
            free(buf);
        }
    }
    {
        char detail[64];
        snprintf(detail, sizeof(detail), "%zu项", n);
        audit_log(cfg, req->client_ip, req->auth_user, "ZIP", detail, "OK");
    }
    sb_free(&headers);
    fclose(archive);
}

static void handle_api_power(server_config_t *cfg, sock_t client, const http_request_t *req) {
    if (!cfg->allow_power_control) {
        send_json_err(client, 403, "远程关机和重启功能未启用");
        return;
    }
    if (!(req->acct_perms & ACCT_P_POWER)) {
        send_json_err(client, 403, "当前账号没有关机/重启权限");
        return;
    }
    /* A custom header forces cross-origin browsers to preflight, preventing CSRF. */
    if (strcmp(req->power_confirm_header, "power-control") != 0) {
        send_json_err(client, 403, "缺少电源操作确认标记");
        return;
    }
    /* Power password: when configured, shutdown and restart both require it
     * (header preferred, query fallback). */
    if (cfg->power_password[0] != '\0') {
        long retry_after = 0;
        if (auth_is_blocked(AUTH_CH_POWER, req->client_ip, &retry_after)) {
            auth_send_blocked(client, retry_after, "关机");
            return;
        }
        char provided[256] = {0};
        if (req->power_pass_header[0] != '\0') {
            snprintf(provided, sizeof(provided), "%s", req->power_pass_header);
        } else {
            query_get_param(req->query, "powerpass", provided, sizeof(provided));
        }
        if (!auth_check_power_password(cfg, provided)) {
            auth_record_result(AUTH_CH_POWER, req->client_ip, false, provided[0] != '\0');
            audit_log(cfg, req->client_ip, req->auth_user, "POWER", "密码验证", "密码错误");
            send_json_err(client, 403, "关机密码错误或未提供，拒绝执行");
            return;
        }
        auth_record_result(AUTH_CH_POWER, req->client_ip, true, true);
    }
    char action[32] = {0};
    if (query_get_param(req->query, "action", action, sizeof(action)) != 0) {
        send_json_err(client, 400, "缺少 action 参数");
        return;
    }
    bool restart;
    if (strcmp(action, "shutdown") == 0) restart = false;
    else if (strcmp(action, "restart") == 0) restart = true;
    else {
        send_json_err(client, 400, "仅支持 shutdown 或 restart");
        return;
    }
    if (platform_power_action(restart) != 0) {
        send_json_err(client, 500, "无法执行电源操作，请检查系统权限");
        return;
    }
    audit_log(cfg, req->client_ip, req->auth_user, "POWER", restart ? "restart" : "shutdown", "OK");
    send_json_ok(client);
}

static void handle_api_mounts(server_config_t *cfg, sock_t client, const http_request_t *req) {
    if (!cfg->allow_web_mount) {
        send_json_err(client, 403, "当前配置已锁定在线挂载修改");
        return;
    }
    if (req->account_idx >= 0) {
        send_json_err(client, 403, "只有主账号可以修改挂载");
        return;
    }

    char action[32] = {0};
    char name[128] = {0};
    if (query_get_param(req->query, "action", action, sizeof(action)) != 0 ||
        query_get_param(req->query, "name", name, sizeof(name)) != 0) {
        send_json_err(client, 400, "参数不完整");
        return;
    }

    if (strcmp(action, "add") == 0) {
        char dpath[CFFS_MAX_PATH] = {0};
        if (query_get_param(req->query, "path", dpath, sizeof(dpath)) != 0) {
            send_json_err(client, 400, "缺少本机路径参数");
            return;
        }
        char err[256] = {0};
        if (config_add_mount(cfg, name, dpath, err, sizeof(err)) != 0) {
            send_json_err(client, 400, err);
            return;
        }
        config_save(cfg);
        {
            char detail[1024];
            snprintf(detail, sizeof(detail), "add %s => %s", name, dpath);
            audit_log(cfg, req->client_ip, req->auth_user, "MOUNT", detail, "OK");
        }
        send_json_ok(client);
    } else if (strcmp(action, "remove") == 0) {
        if (config_remove_mount(cfg, name) != 0) {
            send_json_err(client, 404, "未找到该挂载项");
            return;
        }
        config_save(cfg);
        {
            char detail[256];
            snprintf(detail, sizeof(detail), "remove %s", name);
            audit_log(cfg, req->client_ip, req->auth_user, "MOUNT", detail, "OK");
        }
        send_json_ok(client);
    } else {
        send_json_err(client, 400, "未知操作");
    }
}

void handle_http_request(server_config_t *cfg, sock_t client, http_request_t *req,
                         const char *peer_ip) {
    char client_ip[128] = {0};
    auth_get_client_ip(req, peer_ip, client_ip, sizeof(client_ip));
    snprintf(req->client_ip, sizeof(req->client_ip), "%s", client_ip);

    long retry_after = 0;
    if (auth_is_blocked(AUTH_CH_LOGIN, client_ip, &retry_after)) {
        auth_send_blocked(client, retry_after, "登录");
        return;
    }

    char auth_user[128] = {0};
    int account_idx = auth_login(cfg, req, auth_user, sizeof(auth_user));
    if (account_idx == AUTH_LOGIN_FAIL) {
        bool had_credentials = (req->auth_header[0] != '\0' && cfg->password[0] != '\0');
        auth_record_result(AUTH_CH_LOGIN, client_ip, false, had_credentials);
        if (had_credentials) {
            char detail[192];
            snprintf(detail, sizeof(detail), "用户%s密码错误",
                     auth_user[0] ? auth_user : "?");
            audit_log(cfg, client_ip, auth_user, "AUTH", detail, "DENIED");
        }
        auth_send_challenge(client);
        return;
    }
    req->account_idx = account_idx;
    req->acct_perms = auth_effective_perms(cfg, account_idx);
    snprintf(req->auth_user, sizeof(req->auth_user), "%s", auth_user);
    auth_record_result(AUTH_CH_LOGIN, client_ip, true, true);

    /* API Routes */
    if (strcmp(req->method, "POST") == 0) {
        if (strcmp(req->path, "/api/upload") == 0) {
            handle_api_upload(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/mkdir") == 0) {
            handle_api_mkdir(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/delete") == 0) {
            handle_api_delete(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/mounts") == 0) {
            handle_api_mounts(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/power") == 0) {
            handle_api_power(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/download-zip") == 0) {
            handle_api_download_zip(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/trash") == 0) {
            handle_api_trash(cfg, client, req);
            return;
        }
        send_json_err(client, 404, "未知接口");
        return;
    }

    bool is_head = (strcmp(req->method, "HEAD") == 0);
    if (strcmp(req->method, "GET") != 0 && !is_head) {
        http_send_error(client, 405, "Method Not Allowed", "不支持的请求方法");
        return;
    }

    if (strcmp(req->path, "/favicon.ico") == 0) {
        http_send_response(client, 204, "No Content", "image/x-icon", NULL, NULL, 0);
        return;
    }

    /* File search (scope strictly limited to mounted directories). */
    if (strcmp(req->path, "/api/search") == 0) {
        if (is_head) {
            http_send_response(client, 200, "OK", "application/json; charset=utf-8",
                               "Cache-Control: no-store\r\n", NULL, 0);
            return;
        }
        handle_api_search(cfg, client, req);
        return;
    }
    if (strcmp(req->path, "/search") == 0) {
        handle_search_page(cfg, client, req, is_head);
        return;
    }
    if (strcmp(req->path, "/trash") == 0) {
        if (!cfg->enable_trash) {
            http_send_error(client, 403, "Forbidden", "回收站功能未启用");
            return;
        }
        if (!(req->acct_perms & (ACCT_P_DELETE | ACCT_P_MKDIR))) {
            http_send_error(client, 403, "Forbidden", "当前账号没有管理回收站的权限");
            return;
        }
        strbuf_t html;
        render_trash_html(cfg, req, &html);
        http_send_html(client, 200, html.data, is_head ? 0 : html.len);
        sb_free(&html);
        return;
    }

    resolved_path_t res;
    int rc = path_guard_resolve(cfg, req->path, &res);
    if (rc == -2) {
        http_send_error(client, 403, "Forbidden", "检测到非法路径越界访问，已拦截");
        return;
    }
    if (rc != 0) {
        http_send_error(client, 404, "Not Found", "请求的目录或挂载点不存在");
        return;
    }

    if (res.is_virtual_root) {
        strbuf_t html;
        render_virtual_root_html(cfg, req, &html);
        http_send_html(client, 200, html.data, is_head ? 0 : html.len);
        sb_free(&html);
        return;
    }

    fs_info_t st;
    if (fs_stat_utf8(res.real_path, &st) != 0 || !st.exists) {
        http_send_error(client, 404, "Not Found", "目标文件或文件夹不存在");
        return;
    }

    if (st.is_dir) {
        char download[16] = {0};
        bool download_zip = !is_head &&
            query_get_param(req->query, "download", download, sizeof(download)) == 0 &&
            strcmp(download, "zip") == 0;
        if (download_zip && !cfg->allow_download) {
            http_send_error(client, 403, "Forbidden", "当前配置已禁用下载功能");
            return;
        }
        if (download_zip && !(req->acct_perms & ACCT_P_DOWNLOAD)) {
            http_send_error(client, 403, "Forbidden", "当前账号没有下载权限");
            return;
        }
        if (download_zip) {
            handle_directory_download(client, &res);
            return;
        }
        strbuf_t html;
        render_directory_html(cfg, req, &res, &html);
        http_send_html(client, 200, html.data, is_head ? 0 : html.len);
        sb_free(&html);
    } else {
        char dl_flag[16] = {0};
        bool force_download = query_get_param(req->query, "dl", dl_flag, sizeof(dl_flag)) == 0 &&
                              strcmp(dl_flag, "1") == 0;
        if (force_download && !cfg->allow_download) {
            http_send_error(client, 403, "Forbidden", "当前配置已禁用下载功能");
            return;
        }
        if (force_download && !(req->acct_perms & ACCT_P_DOWNLOAD)) {
            http_send_error(client, 403, "Forbidden", "当前账号没有下载权限");
            return;
        }
        handle_file_stream(client, req, res.real_path, st.size, is_head);
    }
}
