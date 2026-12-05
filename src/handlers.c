#include "handlers.h"
#include "audit.h"
#include "log.h"
#include "auth.h"
#include "path_guard.h"
#include "render.h"
#include "search.h"
#include "share.h"
#include "trash.h"
#include "util.h"
#include "zip_archive.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

/* Remembers which on-disk name an upload session ended up using.
 *
 * A chunked upload is retried whenever a response is lost, and the first
 * chunk carries offset=0. Without this the retry looked like a brand new file,
 * the "don't overwrite" rule picked "name (1).ext", and the remaining chunks
 * followed the new name: one file arrived as several. The session key is the
 * client's "upload id" plus the target directory, so a retry of the first
 * chunk reopens the file it already created. */
#define UPLOAD_SESSIONS 64
#define UPLOAD_SESSION_TTL_S 3600

typedef struct {
    char key[160];
    char name[CFFS_MAX_NAME];
    int64_t last_used;
} upload_session_t;

static upload_session_t g_upload_sessions[UPLOAD_SESSIONS];
static cffs_mutex_t g_upload_sessions_mu;
static bool g_upload_sessions_ready = false;

/* Called from the first upload request; keeps the globals off the init path. */
static void upload_sessions_init(void) {
    static cffs_mutex_t init_mu;
    static bool init_mu_ready = false;
    if (!init_mu_ready) {
        cffs_mutex_init(&init_mu);
        init_mu_ready = true;
    }
    cffs_mutex_lock(&init_mu);
    if (!g_upload_sessions_ready) {
        cffs_mutex_init(&g_upload_sessions_mu);
        memset(g_upload_sessions, 0, sizeof(g_upload_sessions));
        g_upload_sessions_ready = true;
    }
    cffs_mutex_unlock(&init_mu);
}

static void upload_session_key(char *out, size_t out_sz, const char *sid, const char *dir) {
    size_t n = 0;
    if (out_sz == 0) return;
    for (const char *p = sid; *p && n + 2 < out_sz; p++) out[n++] = *p;
    if (n + 1 < out_sz) out[n++] = '|';
    for (const char *p = dir; *p && n + 1 < out_sz; p++) out[n++] = *p;
    out[n] = '\0';
}

/* Returns the remembered file name for this session (empty when unknown). */
static void upload_session_get(const char *key, char *name_out, size_t name_sz) {
    name_out[0] = '\0';
    if (!g_upload_sessions_ready || key[0] == '\0') return;
    cffs_mutex_lock(&g_upload_sessions_mu);
    for (int i = 0; i < UPLOAD_SESSIONS; i++) {
        if (g_upload_sessions[i].key[0] && strcmp(g_upload_sessions[i].key, key) == 0) {
            snprintf(name_out, name_sz, "%s", g_upload_sessions[i].name);
            g_upload_sessions[i].last_used = (int64_t)time(NULL);
            break;
        }
    }
    cffs_mutex_unlock(&g_upload_sessions_mu);
}

static void upload_session_put(const char *key, const char *name) {
    if (!g_upload_sessions_ready || key[0] == '\0') return;
    cffs_mutex_lock(&g_upload_sessions_mu);
    int slot = -1;
    int64_t now = (int64_t)time(NULL);
    for (int i = 0; i < UPLOAD_SESSIONS; i++) {
        if (g_upload_sessions[i].key[0] && strcmp(g_upload_sessions[i].key, key) == 0) {
            slot = i;
            break;
        }
        if (g_upload_sessions[i].key[0] == '\0' && slot < 0) slot = i;
    }
    if (slot < 0) {
        /* Full: reuse the least recently used entry. */
        slot = 0;
        for (int i = 1; i < UPLOAD_SESSIONS; i++) {
            if (g_upload_sessions[i].last_used < g_upload_sessions[slot].last_used) slot = i;
        }
    }
    if (g_upload_sessions[slot].key[0] &&
        now - g_upload_sessions[slot].last_used > UPLOAD_SESSION_TTL_S) {
        /* Stale; harmless to overwrite. */
    }
    snprintf(g_upload_sessions[slot].key, sizeof(g_upload_sessions[slot].key), "%s", key);
    snprintf(g_upload_sessions[slot].name, sizeof(g_upload_sessions[slot].name), "%s", name);
    g_upload_sessions[slot].last_used = now;
    cffs_mutex_unlock(&g_upload_sessions_mu);
}

/* Finishing an upload = moving "<name>.part" onto the final name.
 *
 * On Windows that move can stall for a long time while an antivirus or the
 * search indexer still holds the freshly written file. The client has every
 * byte acknowledged before this runs, so the stall no longer sits between the
 * last byte and the response. */
typedef struct {
    char temp_real[CFFS_MAX_PATH];
    char target_real[CFFS_MAX_PATH];
    char detail[1024];
    char client_ip[128];
    char user[128];
} upload_finish_t;

static void upload_finish_fn(void *arg) {
    upload_finish_t *job = (upload_finish_t *)arg;
    if (!job) return;
    /* An antivirus or indexer may hold the fresh file for a while. Retrying a
     * few times with a short pause turns a permanent failure into a slow
     * success, and the client already saw the upload confirmed. */
    for (int attempt = 0; attempt < 60; attempt++) {
        fs_remove_utf8(job->target_real);
        if (fs_rename_utf8(job->temp_real, job->target_real) == 0) {
            audit_log_simple(job->client_ip, job->user, "UPLOAD", job->detail, "OK");
            free(job);
            return;
        }
#ifdef _WIN32
        Sleep(500);
#else
        usleep(500 * 1000);
#endif
    }
    fs_remove_utf8(job->temp_real);
    audit_log_simple(job->client_ip, job->user, "UPLOAD", job->detail, "MOVE_FAILED");
    log_msg("[警告] 上传文件保存失败（目标可能被占用）: %s\n", job->target_real);
    free(job);
}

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

/* Copy a file or directory tree (fs_rename_utf8 only moves, so copies need
 * a recursive walk). Symlinks are skipped so a copy can never escape the
 * mount through a link to the outside. */
static int copy_recursive(const char *src, const char *dst) {
    fs_info_t st;
    if (fs_stat_utf8(src, &st) != 0 || !st.exists) return -1;
    if (!st.is_dir) {
        FILE *in = fs_fopen_utf8(src, "rb");
        if (!in) return -1;
        FILE *out = fs_fopen_utf8(dst, "wb");
        if (!out) { fclose(in); return -1; }
        int rc = 0;
        unsigned char *buf = (unsigned char *)malloc(65536);
        if (!buf) { fclose(in); fclose(out); return -1; }
        size_t got;
        while ((got = fread(buf, 1, 65536, in)) > 0) {
            if (fwrite(buf, 1, got, out) != got) { rc = -1; break; }
        }
        if (ferror(in)) rc = -1;
        free(buf);
        fclose(in);
        if (fclose(out) != 0) rc = -1;
        return rc;
    }
    if (fs_mkdir_utf8(dst) != 0) return -1;
    fs_dir_t *dp = fs_opendir_utf8(src);
    if (!dp) return -1;
    int rc = 0;
    fs_dirent_t ent;
    while (fs_readdir_utf8(dp, &ent) > 0) {
        if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
        if (strcmp(ent.name, CFFS_TRASH_DIR_NAME) == 0) continue; /* never copy the recycle bin */
        char child_src[CFFS_MAX_PATH], child_dst[CFFS_MAX_PATH];
        int n1 = snprintf(child_src, sizeof(child_src), "%s%s%s", src,
                          src[strlen(src) - 1] == PATH_SEP_CHAR ? "" : PATH_SEP_STR, ent.name);
        int n2 = snprintf(child_dst, sizeof(child_dst), "%s%s%s", dst,
                          dst[strlen(dst) - 1] == PATH_SEP_CHAR ? "" : PATH_SEP_STR, ent.name);
        if (n1 < 0 || (size_t)n1 >= sizeof(child_src) ||
            n2 < 0 || (size_t)n2 >= sizeof(child_dst)) { rc = -1; continue; }
        if (copy_recursive(child_src, child_dst) != 0) rc = -1;
    }
    fs_closedir_utf8(dp);
    return rc;
}

/* POST /api/fileop?action=rename|move|copy&path=<src>[&name=<new name>]
 *                   [&dest=<target dir virtual path>]
 * rename/move require the create+delete bits for the item kind because they
 * remove the original entry; copy only needs the create bit of the target. */
static void handle_api_fileop(server_config_t *cfg, sock_t client, const http_request_t *req) {
    char action[16] = {0}, vpath[CFFS_MAX_PATH] = {0};
    if (query_get_param(req->query, "action", action, sizeof(action)) != 0 ||
        query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0) {
        send_json_err(client, 400, "参数不完整");
        return;
    }
    bool is_move = (strcmp(action, "move") == 0);
    bool is_copy = (strcmp(action, "copy") == 0);
    bool is_rename = (strcmp(action, "rename") == 0);
    if (!is_move && !is_copy && !is_rename) {
        send_json_err(client, 400, "未知操作");
        return;
    }

    resolved_path_t src_res;
    if (path_guard_resolve(cfg, vpath, &src_res) != 0 || src_res.is_virtual_root || src_res.is_mount_root) {
        send_json_err(client, 403, "不允许操作挂载根目录");
        return;
    }
    fs_info_t src_st;
    if (fs_stat_utf8(src_res.real_path, &src_st) != 0 || !src_st.exists) {
        send_json_err(client, 404, "源文件或目录不存在");
        return;
    }

    /* Renaming or moving an entry removes it from its old location, so it must
     * be gated by the delete password exactly like deletion is — otherwise the
     * password could be bypassed by moving files instead of deleting them. */
    if ((is_move || is_rename) && cfg->delete_password[0] != '\0') {
        long retry_after = 0;
        if (auth_is_blocked(AUTH_CH_DELETE, req->client_ip, &retry_after)) {
            auth_send_blocked(client, retry_after, "移动/重命名");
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
            audit_log(cfg, req->client_ip, req->auth_user,
                      is_move ? "MOVE" : "RENAME", vpath, "密码错误");
            send_json_err(client, 403, "删除密码错误或未提供，拒绝移动/重命名");
            return;
        }
        auth_record_result(AUTH_CH_DELETE, req->client_ip, true, true);
    }

    /* Removing the original entry needs the same rights as deleting it. */
    if ((is_move || is_rename) &&
        (src_st.is_dir ? !(req->acct_perms & ACCT_P_MKDIR) : !(req->acct_perms & ACCT_P_DELETE))) {
        send_json_err(client, 403, "当前账号没有移动/重命名权限");
        return;
    }

    char name[CFFS_MAX_NAME] = {0};
    if (is_rename) {
        if (query_get_param(req->query, "name", name, sizeof(name)) != 0 || name[0] == '\0') {
            send_json_err(client, 400, "缺少 name 参数");
            return;
        }
    } else {
        /* move and copy keep the original name unless the caller renames on the
         * way; both are "put this entry into that folder" operations, so an
         * omitted name must not be an error (copy used to demand one). */
        query_get_param(req->query, "name", name, sizeof(name));
        if (name[0] == '\0') {
            const char *leaf = strrchr(src_res.clean_vpath, '/');
            snprintf(name, sizeof(name), "%s", leaf ? leaf + 1 : "");
        }
    }
    if (name[0] == '\0' || !is_valid_single_name(name) ||
        strcmp(name, CFFS_TRASH_DIR_NAME) == 0) {
        send_json_err(client, 400, "名称不合法");
        return;
    }

    /* Destination directory: the target folder for move/copy, the parent for rename. */
    char dest_vpath[CFFS_MAX_PATH];
    if (is_move || is_copy) {
        if (query_get_param(req->query, "dest", dest_vpath, sizeof(dest_vpath)) != 0) {
            send_json_err(client, 400, "缺少 dest 参数");
            return;
        }
    } else {
        snprintf(dest_vpath, sizeof(dest_vpath), "%s", src_res.clean_vpath);
        char *slash = strrchr(dest_vpath, '/');
        if (!slash || slash == dest_vpath) {
            send_json_err(client, 403, "不允许重命名挂载根目录");
            return;
        }
        *slash = '\0';
    }

    resolved_path_t dest_res;
    if (path_guard_resolve(cfg, dest_vpath, &dest_res) != 0 || dest_res.is_virtual_root) {
        send_json_err(client, 404, "目标目录不存在");
        return;
    }
    fs_info_t dest_st;
    if (fs_stat_utf8(dest_res.real_path, &dest_st) != 0 || !dest_st.is_dir) {
        send_json_err(client, 404, "目标目录不存在");
        return;
    }
    if ((is_move || is_copy) && !(req->acct_perms & ACCT_P_MKDIR)) {
        send_json_err(client, 403, "当前账号没有在目标目录新建内容的权限");
        return;
    }

    char target_real[CFFS_MAX_PATH];
    if (path_guard_join_child(cfg, &dest_res, name, target_real, sizeof(target_real)) != 0) {
        send_json_err(client, 400, "目标路径不合法");
        return;
    }
    if (strcmp(target_real, src_res.real_path) == 0) {
        send_json_ok(client); /* No-op rename to the same name. */
        return;
    }
    fs_info_t exist;
    if (fs_stat_utf8(target_real, &exist) == 0 && exist.exists) {
        send_json_err(client, 409, "目标位置已存在同名文件或目录");
        return;
    }
    /* Refuse to move/copy a directory into itself or a descendant. */
    if (src_st.is_dir) {
        size_t slen = strlen(src_res.real_path);
        if (strncmp(target_real, src_res.real_path, slen) == 0 &&
            target_real[slen] == PATH_SEP_CHAR) {
            send_json_err(client, 400, "不能把文件夹移动到它自己的子目录里");
            return;
        }
    }

    int rc = is_copy ? copy_recursive(src_res.real_path, target_real)
                     : fs_rename_utf8(src_res.real_path, target_real);
    if (rc != 0) {
        send_json_err(client, 500, is_copy
            ? "复制失败（请检查磁盘空间或权限）"
            : "移动失败（跨磁盘请改用复制，或目标被其他程序占用）");
        return;
    }

    char detail[CFFS_MAX_PATH * 2 + 8];
    snprintf(detail, sizeof(detail), "%s -> %s/%s", src_res.clean_vpath, dest_vpath, name);
    audit_log(cfg, req->client_ip, req->auth_user,
              is_copy ? "COPY" : (is_move ? "MOVE" : "RENAME"), detail, "OK");
    send_json_ok(client);
}

static void handle_api_upload(server_config_t *cfg, sock_t client, http_request_t *req) {
    upload_sessions_init();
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
    /* "total" is the size of the WHOLE file. A file is sent as several requests
     * (a Cloudflare tunnel cuts any single request at 100s), so the server must
     * not rename ".part" into place until the piece that completes the file has
     * arrived. Without this the first piece was renamed immediately and every
     * later piece opened a "name.part" that no longer existed. 0 means unknown
     * (single-request uploads), which keeps the old behaviour. */
    uint64_t total_size = 0;
    {
        char tot_str[32] = {0};
        if (query_get_param(req->query, "total", tot_str, sizeof(tot_str)) == 0) {
            total_size = (uint64_t)strtoull(tot_str, NULL, 10);
        }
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

    /* Folder uploads send "sub/dir/file.ext" as the name: create each level. */
    if (strchr(fname, '/') || strchr(fname, '\\')) {
        resolved_path_t walk = dir_res;
        char seg_buf[CFFS_MAX_NAME];
        snprintf(seg_buf, sizeof(seg_buf), "%s", fname);
        char *save = NULL;
        char *seg = str_next_tok(seg_buf, "/\\", &save);
        bool bad = false;
        while (seg) {
            char *next = str_next_tok(NULL, "/\\", &save);
            if (!next) {
                /* Last segment is the file name itself. */
                snprintf(fname, sizeof(fname), "%s", seg);
                break;
            }
            if (seg[0] == '\0' || strcmp(seg, ".") == 0 || strcmp(seg, "..") == 0) {
                bad = true;
                break;
            }
            char child_real[CFFS_MAX_PATH];
            if (path_guard_join_child(cfg, &walk, seg, child_real, sizeof(child_real)) != 0) {
                bad = true;
                break;
            }
            fs_info_t cst;
            if (fs_stat_utf8(child_real, &cst) != 0 || !cst.exists) {
                if (fs_mkdir_utf8(child_real) != 0) {
                    bad = true;
                    break;
                }
                if (fs_stat_utf8(child_real, &cst) != 0 || !cst.exists) {
                    bad = true;
                    break;
                }
            }
            if (!cst.is_dir) {
                bad = true;
                break;
            }
            memcpy(walk.real_path, child_real, sizeof(walk.real_path));
            walk.real_path[sizeof(walk.real_path) - 1] = '\0';
            {
                char joined[CFFS_MAX_PATH];
                int jn = snprintf(joined, sizeof(joined), "%s/%s", walk.clean_vpath, seg);
                if (jn < 0 || (size_t)jn >= sizeof(joined)) {
                    bad = true;
                    break;
                }
                memcpy(walk.clean_vpath, joined, sizeof(walk.clean_vpath));
            }
            seg = next;
        }
        if (bad) {
            send_json_err(client, 400, "上传路径包含非法目录名");
            return;
        }
        dir_res = walk;
    }

    char target_real[CFFS_MAX_PATH];
    if (path_guard_join_child(cfg, &dir_res, fname, target_real, sizeof(target_real)) != 0) {
        send_json_err(client, 400, "文件名包含非法字符");
        return;
    }

    /* offset=0 starts a new file. "overwrite=0" keeps existing files intact by
     * picking "name (1).ext" instead, which lets folder uploads merge safely.
     * The chosen name is echoed back because a chunked upload keeps sending
     * chunks: without it they would go to the original name, leaving a
     * truncated fragment under the new name and stale bytes on the old one. */
    char ovw[16] = {0};
    bool allow_overwrite = !(query_get_param(req->query, "overwrite", ovw, sizeof(ovw)) == 0 &&
                             strcmp(ovw, "0") == 0);

    /* "sid" identifies one upload on the client. A retried first chunk must
     * reopen the file it already created instead of inventing a second name. */
    char sid[96] = {0};
    char sess_key[160] = {0};
    if (query_get_param(req->query, "sid", sid, sizeof(sid)) == 0 && sid[0] != '\0') {
        upload_session_key(sess_key, sizeof(sess_key), sid, dir_res.clean_vpath);
    }
    bool renamed = false;
    bool resumed = false;
    if (offset == 0 && !allow_overwrite && sess_key[0] != '\0') {
        char prev[CFFS_MAX_NAME] = {0};
        upload_session_get(sess_key, prev, sizeof(prev));
        if (prev[0] != '\0') {
            char prev_real[CFFS_MAX_PATH];
            if (path_guard_join_child(cfg, &dir_res, prev, prev_real, sizeof(prev_real)) == 0) {
                fs_info_t probe;
                if (fs_stat_utf8(prev_real, &probe) == 0 && probe.exists) {
                    snprintf(fname, sizeof(fname), "%s", prev);
                    snprintf(target_real, sizeof(target_real), "%s", prev_real);
                    renamed = true; /* tell the client the name again */
                    resumed = true;
                }
            }
        }
    }
    if (offset == 0 && !allow_overwrite && !resumed) {
        fs_info_t existing;
        if (fs_stat_utf8(target_real, &existing) == 0 && existing.exists) {
            char base[CFFS_MAX_NAME];
            snprintf(base, sizeof(base), "%s", fname);
            char *dot = strrchr(base, '.');
            for (int dup = 1; dup < 10000; dup++) {
                char cand[CFFS_MAX_NAME];
                if (dot && dot != base) {
                    int cl = snprintf(cand, sizeof(cand), "%.*s (%d)%.*s",
                                      (int)(dot - base), base, dup,
                                      (int)(sizeof(base) - (size_t)(dot - base) - 1), dot);
                    if (cl < 0 || (size_t)cl >= sizeof(cand)) break;
                } else {
                    int cl = snprintf(cand, sizeof(cand), "%.400s (%d)", base, dup);
                    if (cl < 0 || (size_t)cl >= sizeof(cand)) break;
                }
                char cand_real[CFFS_MAX_PATH];
                if (path_guard_join_child(cfg, &dir_res, cand, cand_real, sizeof(cand_real)) != 0) {
                    break;
                }
                fs_info_t probe;
                if (fs_stat_utf8(cand_real, &probe) != 0 || !probe.exists) {
                    snprintf(fname, sizeof(fname), "%s", cand);
                    snprintf(target_real, sizeof(target_real), "%s", cand_real);
                    renamed = true;
                    break;
                }
            }
        }
    }

    /* The body is streamed into "<name>.part" and renamed into place only once
     * it arrived in full. Writing straight to the final name left a truncated
     * file behind whenever a big upload was interrupted, and the retry then
     * had to pick "name (1).ext": one file, two entries, one of them garbage. */
    char temp_real[CFFS_MAX_PATH];
    int tn = snprintf(temp_real, sizeof(temp_real), "%s.part", target_real);
    if (tn < 0 || (size_t)tn >= sizeof(temp_real)) {
        send_json_err(client, 500, "目标路径过长");
        return;
    }

    FILE *fp = NULL;
    if (offset == 0) {
        fp = fs_fopen_utf8(temp_real, "wb");
    } else {
        fp = fs_fopen_utf8(temp_real, "r+b");
        if (fp && fs_fseek64(fp, offset, SEEK_SET) != 0) {
            fclose(fp);
            fp = NULL;
        }
    }

    if (!fp) {
        send_json_err(client, 500, "无法写入目标文件（请检查磁盘权限或空间）");
        return;
    }
    if (offset == 0 && sess_key[0] != '\0') upload_session_put(sess_key, fname);

    /* Console breadcrumb: with a tunnel in front, "stuck at 99%" is either
     * "the request never arrived" or "it arrived and the finish stalled".
     * Printing on entry tells the two apart without a debugger. */
    log_msg("[上传] 开始接收 %s (%llu 字节) <- %s\n", fname,
            (unsigned long long)req->content_length, req->client_ip);

    /* Timing breadcrumb. Without it a slow upload is unattributable: a tunnel
     * that needs 90s for 10MB and a server that is slow to write look exactly
     * the same from the browser. Printing bytes/seconds tells them apart from
     * one line of console output. */
    /* Monotonic wall clock, not clock(): the thread blocks in recv() for most
     * of an upload, and clock() would measure ~0 CPU seconds and report a
     * nonsense throughput. */
    int64_t up_t0 = platform_monotonic_ms();

    /* 256KB: fewer read/write syscalls per upload. On Windows each small write
     * costs far more than on Linux, and a 5MB+ file over a tunnel used to be
     * dominated by that overhead. */
    size_t buf_sz = 256 * 1024;
    unsigned char *buf = (unsigned char *)malloc(buf_sz);
    if (!buf) {
        fclose(fp);
        send_json_err(client, 500, "内存分配失败");
        return;
    }

    /* A chunked body has no advertised length: keep reading until the framing
     * says the body ended. A Content-Length body stops at its byte count. */
    uint64_t want_total = req->content_length;
    uint64_t written = 0;
    bool write_ok = true;
    while (req->chunked ? written < want_total || !req->chunk_done : written < want_total) {
        size_t want = buf_sz;
        if (!req->chunked && want_total - written < buf_sz) want = (size_t)(want_total - written);
        int n = http_read_body_chunk(client, req, buf, want);
        if (n <= 0) {
            /* A well-formed chunked body ends with the zero-length chunk and
             * http_read_body_chunk reports that as 0 with chunk_done set. */
            if (req->chunked && req->chunk_done) break;
            write_ok = false;
            break;
        }
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
            write_ok = false;
            break;
        }
        written += (uint64_t)n;
    }

    free(buf);
    uint64_t declared_len = req->content_length;
    req->content_length = written;

    {
        double secs = (double)(platform_monotonic_ms() - up_t0) / 1000.0;
        if (secs < 0.001) secs = 0.001;
        log_msg("[上传] 接收完成 %s: %llu 字节 / %.2f 秒 = %.2f MB/s <- %s\n",
                fname, (unsigned long long)written, secs,
                (double)written / 1048576.0 / secs, req->client_ip);
        /* On a broken transfer the byte counts are the whole diagnosis:
         *   received 0                 -> the request never started reaching us
         *   0 < received < wanted      -> the link or the tunnel cut it mid-body
         *   received == wanted         -> the body arrived; the reply was lost
         * Printing the shortfall turns "it failed" into a statement about where. */
        if (!write_ok) {
            log_msg("[上传] 上行提前中断 %s: 已收 %llu / 应为 %llu 字节，缺 %llu"
                            "（差 %.1f%%）<- %s\n",
                    fname, (unsigned long long)written,
                    (unsigned long long)want_total,
                    (unsigned long long)(want_total > written ? want_total - written : 0),
                    want_total ? 100.0 * (double)(want_total > written ? want_total - written : 0) /
                                 (double)want_total : 0.0,
                    req->client_ip);
        }
    }

    if (!write_ok) {
        fclose(fp);
        fs_remove_utf8(temp_real);
        send_json_err(client, 500, "上传中断或磁盘已满，未完成的临时文件已删除");
        return;
    }
    /* Is this the piece that completes the file?
     *
     * total_size == 0 means the client sent the whole file in one request (or
     * an older client that does not send "total"), so yes. Otherwise the file
     * is done when everything up to total_size is on disk. Between pieces the
     * ".part" file must be left alone: truncating it to the piece length and
     * renaming it into place after piece one is exactly what made piece two
     * fail, because it then opened a ".part" that no longer existed. */
    bool is_final = (total_size == 0) || (offset + written >= total_size);

    /* A piece that claims to be part of a larger file but delivered fewer bytes
     * than it declared is a truncated transfer: the tunnel cut it. Reporting
     * "partial, all good" would let the client advance its offset past the hole
     * and produce a silently corrupt file -- the one outcome that must never
     * happen. Answer with a failure so the piece is resent. */
    if (!write_ok || (total_size != 0 && declared_len != 0 &&
                      written != declared_len)) {
        fclose(fp);
        send_json_err(client, 500, "本片未完整到达，请重发该片");
        return;
    }

    if (!is_final) {
        fclose(fp);
        strbuf_t sb;
        sb_init(&sb, 96);
        sb_appendf(&sb, "{\"ok\":true,\"partial\":true,\"received\":%llu}",
                   (unsigned long long)(offset + written));
        http_send_json(client, 200, sb.data);
        sb_free(&sb);
        return;
    }

    /* The last piece defines the real length: a shorter file that reused a
     * longer name used to keep the stale tail of the old content. Truncate
     * while the handle is still open, then close. */
    bool fit_ok = (fs_truncate_here(fp) == 0);
    fclose(fp);
    if (!fit_ok) {
        fs_remove_utf8(temp_real);
        send_json_err(client, 500, "文件长度修正失败");
        return;
    }

    /* Answer BEFORE moving the file into place, then finish the move on a
     * background thread.
     *
     * On Windows, DeleteFileW / MoveFileW on a just-written large file can
     * block for minutes while an antivirus or the search indexer holds the
     * handle. That used to happen between the last byte and the response, so
     * the browser sat on "waiting for the server" (real report: 109s and
     * counting) although every byte had already arrived. The payload is safe
     * under the .part name, so the client can be released first.
     *
     * Not even one inline rename() is attempted: on Windows a single call can
     * block for minutes while an antivirus or the indexer holds the file, and
     * the call would sit directly between the last byte and the response. The
     * move and the audit line happen on a detached thread that retries for a
     * while, so a temporarily locked file still lands instead of failing. */
    if (renamed) {
        strbuf_t sb;
        sb_init(&sb, 128);
        sb_append_str(&sb, "{\"ok\":true,\"name\":\"");
        sb_append_json_escaped(&sb, fname);
        sb_append_str(&sb, "\"}");
        http_send_json(client, 200, sb.data);
        sb_free(&sb);
    } else {
        send_json_ok(client);
    }

    upload_finish_t *job = (upload_finish_t *)malloc(sizeof(*job));
    bool queued = false;
    if (job) {
        snprintf(job->temp_real, sizeof(job->temp_real), "%s", temp_real);
        snprintf(job->target_real, sizeof(job->target_real), "%s", target_real);
        snprintf(job->detail, sizeof(job->detail), "%s/%s +%llu字节", vpath, fname,
                 (unsigned long long)(req->content_length));
        snprintf(job->client_ip, sizeof(job->client_ip), "%s", req->client_ip);
        snprintf(job->user, sizeof(job->user), "%s", req->auth_user);
        if (cffs_thread_detach_spawn(upload_finish_fn, job) == 0) {
            queued = true;
        } else {
            free(job);
        }
    }
    if (!queued) {
        /* No thread available: finish inline so the file still appears, even
         * if that means waiting out the antivirus scan here. This is the ONLY
         * other place that may log the success.
         *
         * The unconditional audit line that used to sit below this block was
         * left over from before the move went onto a background thread. Once
         * the thread also logged, every upload produced TWO identical entries
         * a second apart-in-nothing: same second, same byte count. On a 6MB
         * file that is impossible by definition, and it was visible in the
         * user's own audit.log from 16:59 onwards. */
        fs_remove_utf8(target_real);
        if (fs_rename_utf8(temp_real, target_real) != 0) {
            fs_remove_utf8(temp_real);
            audit_log(cfg, req->client_ip, req->auth_user, "UPLOAD",
                      temp_real, "MOVE_FAILED");
            return;
        }
        {
            char detail[1024];
            snprintf(detail, sizeof(detail), "%s/%s +%llu字节", vpath, fname,
                     (unsigned long long)(req->content_length));
            audit_log(cfg, req->client_ip, req->auth_user, "UPLOAD", detail, "OK");
        }
    }
}

/* GET/POST /api/verify?path=<dir>&name=<file>&size=<n>[&total=<n>]
 *
 * "Did my file actually arrive?" Without it the browser has only a yes/no
 * answer to a request that may have failed AFTER the bytes landed, and its only
 * recovery move is to resend the whole file -- the 0%..99%..0%..99% loop the
 * user reported. Resending is also what produced a second audit entry when the
 * first attempt had in fact succeeded.
 *
 * Deliberately read-only: no session bookkeeping, no side effects. It answers
 * with the on-disk state so the client can decide to stop.
 *
 *   {"ok":true,"exists":true,"size":N,"name":"final name"}
 *
 * "exists" is true when a file with exactly the requested size sits there. The
 * final name may differ from the requested one ("name (1).ext" when overwrite
 * is off), so the client passes the name the server echoed back, and this
 * handler also reports the size it actually found. */
static void handle_api_verify(server_config_t *cfg, sock_t client, const http_request_t *req) {
    char vpath[CFFS_MAX_PATH] = {0};
    char name[CFFS_MAX_NAME] = {0};
    char size_str[32] = {0};
    if (query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0) {
        snprintf(vpath, sizeof(vpath), "/");
    }
    if (query_get_param(req->query, "name", name, sizeof(name)) != 0 || name[0] == '\0') {
        send_json_err(client, 400, "参数不完整");
        return;
    }
    unsigned long long want_size = 0;
    bool have_size = (query_get_param(req->query, "size", size_str, sizeof(size_str)) == 0);
    if (have_size) want_size = strtoull(size_str, NULL, 10);

    resolved_path_t dir_res;
    if (path_guard_resolve(cfg, vpath, &dir_res) != 0) {
        send_json_err(client, 404, "目录不存在或不在挂载范围内");
        return;
    }

    /* The name may carry sub-directories, exactly like the upload it verifies. */
    char fname[CFFS_MAX_NAME];
    snprintf(fname, sizeof(fname), "%s", name);
    char walk_real[CFFS_MAX_PATH];
    snprintf(walk_real, sizeof(walk_real), "%s", dir_res.real_path);
    char seg_buf[CFFS_MAX_NAME];
    snprintf(seg_buf, sizeof(seg_buf), "%s", fname);
    char *save = NULL;
    char *seg = str_next_tok(seg_buf, "/\\", &save);
    while (seg) {
        char *next = str_next_tok(NULL, "/\\", &save);
        if (!next) {
            snprintf(fname, sizeof(fname), "%s", seg);
            break;
        }
        if (seg[0] == '\0' || strcmp(seg, ".") == 0 || strcmp(seg, "..") == 0) {
            send_json_err(client, 400, "路径包含非法目录名");
            return;
        }
        char child_real[CFFS_MAX_PATH];
        if (path_guard_join_child(cfg, &dir_res, seg, child_real, sizeof(child_real)) != 0) {
            send_json_err(client, 400, "路径包含非法目录名");
            return;
        }
        snprintf(walk_real, sizeof(walk_real), "%s", child_real);
        seg = next;
    }

    char target_real[CFFS_MAX_PATH];
    if (path_guard_join_child(cfg, &dir_res, fname, target_real, sizeof(target_real)) != 0) {
        send_json_err(client, 400, "文件名包含非法字符");
        return;
    }
    (void)walk_real;

    strbuf_t sb;
    sb_init(&sb, 192);
    fs_info_t st;
    bool exists = (fs_stat_utf8(target_real, &st) == 0 && st.exists && !st.is_dir);
    uint64_t found = exists ? st.size : 0;
    bool sized_ok = exists && (!have_size || found == (uint64_t)want_size);
    sb_append_str(&sb, "{\"ok\":true,\"exists\":");
    sb_append_str(&sb, sized_ok ? "true" : "false");
    sb_appendf(&sb, ",\"size\":%llu,\"present\":%s,\"name\":\"",
               (unsigned long long)found, exists ? "true" : "false");
    sb_append_json_escaped(&sb, fname);
    sb_append_str(&sb, "\"}");
    http_send_json(client, 200, sb.data);
    sb_free(&sb);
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
        /* %zu is not portable across older MinGW CRTs; cast to unsigned long. */
        snprintf(detail, sizeof(detail), "%lu项", (unsigned long)n);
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

/* POST /api/share?action=create&path=<vpath>[&expire_hours=N][&max_downloads=N][&note=...]
 *              | action=list | action=revoke&token=... | action=revoke_all */
static void handle_api_share(server_config_t *cfg, sock_t client, const http_request_t *req) {
    char action[32] = {0};
    if (query_get_param(req->query, "action", action, sizeof(action)) != 0) {
        send_json_err(client, 400, "缺少 action 参数");
        return;
    }

    if (strcmp(action, "create") == 0) {
        /* Creating a link makes content reachable without login, so it needs
         * the same right as sharing it: download for files, create for dirs. */
        char vpath[CFFS_MAX_PATH] = {0};
        if (query_get_param(req->query, "path", vpath, sizeof(vpath)) != 0) {
            send_json_err(client, 400, "缺少 path 参数");
            return;
        }
        resolved_path_t res;
        if (path_guard_resolve(cfg, vpath, &res) != 0 || res.is_virtual_root) {
            send_json_err(client, 403, "目标路径无效");
            return;
        }
        fs_info_t st;
        if (fs_stat_utf8(res.real_path, &st) != 0 || !st.exists) {
            send_json_err(client, 404, "目标不存在");
            return;
        }
        bool ok_perm = st.is_dir ? (req->acct_perms & ACCT_P_MKDIR) != 0
                                 : (req->acct_perms & ACCT_P_DOWNLOAD) != 0;
        if (!ok_perm) {
            send_json_err(client, 403, "当前账号没有创建分享链接的权限");
            return;
        }
        char exp_s[32] = {0}, max_s[32] = {0}, note[128] = {0};
        int64_t expire_hours = 0;
        int64_t max_downloads = -1;
        if (query_get_param(req->query, "expire_hours", exp_s, sizeof(exp_s)) == 0) {
            expire_hours = (int64_t)strtoll(exp_s, NULL, 10);
            if (expire_hours < 0 || expire_hours > 24 * 365 * 10) expire_hours = 0;
        }
        if (query_get_param(req->query, "max_downloads", max_s, sizeof(max_s)) == 0) {
            max_downloads = (int64_t)strtoll(max_s, NULL, 10);
            if (max_downloads <= 0) max_downloads = -1;
        }
        query_get_param(req->query, "note", note, sizeof(note));

        char token[CFFS_SHARE_TOKEN_LEN + 1] = {0};
        int rc = share_create(cfg, vpath, req->auth_user, expire_hours,
                              max_downloads, note, token, sizeof(token));
        if (rc == -2) {
            send_json_err(client, 507, "分享链接数量已达上限，请先撤销旧链接");
            return;
        }
        if (rc != 0) {
            send_json_err(client, 500, "创建分享链接失败");
            return;
        }
        audit_log(cfg, req->client_ip, req->auth_user, "SHARE", vpath, "OK");
        strbuf_t sb;
        sb_init(&sb, 256);
        sb_append_str(&sb, "{\"ok\":true,\"token\":\"");
        sb_append_json_escaped(&sb, token);
        sb_append_str(&sb, "\",\"url\":\"/s/");
        sb_append_json_escaped(&sb, token);
        sb_append_str(&sb, "\"}");
        http_send_json(client, 200, sb.data);
        sb_free(&sb);
        return;
    }

    if (strcmp(action, "list") == 0) {
        share_entry_t *arr = NULL;
        int count = 0;
        if (share_list(cfg, &arr, &count) != 0) {
            send_json_err(client, 500, "读取分享列表失败");
            return;
        }
        strbuf_t sb;
        sb_init(&sb, 1024);
        sb_append_str(&sb, "{\"ok\":true,\"items\":[");
        for (int i = 0; i < count; i++) {
            if (i > 0) sb_append_str(&sb, ",");
            sb_append_str(&sb, "{\"token\":\"");
            sb_append_json_escaped(&sb, arr[i].token);
            sb_append_str(&sb, "\",\"path\":\"");
            sb_append_json_escaped(&sb, arr[i].vpath);
            sb_append_str(&sb, "\",\"note\":\"");
            sb_append_json_escaped(&sb, arr[i].note);
            sb_append_str(&sb, "\",\"is_dir\":");
            sb_append_str(&sb, arr[i].is_dir ? "true" : "false");
            sb_appendf(&sb, ",\"created\":%lld,\"expire\":%lld,\"max\":%lld,\"downloads\":%lld}",
                       (long long)arr[i].created_at, (long long)arr[i].expire_at,
                       (long long)arr[i].max_downloads, (long long)arr[i].downloads);
        }
        sb_append_str(&sb, "]}");
        http_send_json(client, 200, sb.data);
        sb_free(&sb);
        free(arr);
        return;
    }

    if (strcmp(action, "revoke") == 0) {
        char token[CFFS_SHARE_TOKEN_LEN + 1] = {0};
        if (query_get_param(req->query, "token", token, sizeof(token)) != 0) {
            send_json_err(client, 400, "缺少 token 参数");
            return;
        }
        if (share_revoke(cfg, token) != 0) {
            send_json_err(client, 404, "未找到该分享链接");
            return;
        }
        audit_log(cfg, req->client_ip, req->auth_user, "SHARE_REVOKE", token, "OK");
        send_json_ok(client);
        return;
    }

    if (strcmp(action, "revoke_all") == 0) {
        share_revoke_all(cfg);
        audit_log(cfg, req->client_ip, req->auth_user, "SHARE_REVOKE", "all", "OK");
        send_json_ok(client);
        return;
    }

    send_json_err(client, 400, "未知操作");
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

/* A share link path looks like /s/<token> or /s/<token>/<sub>/<path>. */
static bool parse_share_path(const char *path, char *token, size_t token_sz,
                             char *sub, size_t sub_sz) {
    if (token_sz < CFFS_SHARE_TOKEN_LEN + 1 || strncmp(path, "/s/", 3) != 0) return false;
    const char *p = path + 3;
    size_t n = 0;
    while (p[n] && p[n] != '/' && n < CFFS_SHARE_TOKEN_LEN) n++;
    if (n == 0 || n > CFFS_SHARE_TOKEN_LEN) return false;
    memcpy(token, p, n);
    token[n] = '\0';
    const char *rest = p + n;
    while (*rest == '/') rest++;
    snprintf(sub, sub_sz, "%s", rest);
    return true;
}

/* Serve /s/... without authentication. Only reads are allowed. */
static void handle_share_request(server_config_t *cfg, sock_t client, http_request_t *req,
                                 const char *token, const char *sub, bool is_head) {
    share_entry_t e;
    if (!share_get(cfg, token, &e)) {
        http_send_error(client, 404, "Not Found", "分享链接不存在、已过期或已失效");
        return;
    }
    fs_info_t root_st;
    if (fs_stat_utf8(e.real_path, &root_st) != 0 || !root_st.exists) {
        http_send_error(client, 404, "Not Found", "分享的内容已被移动或删除");
        return;
    }

    /* Resolve the sub path strictly inside the shared root. */
    char target_real[CFFS_MAX_PATH];
    snprintf(target_real, sizeof(target_real), "%s", e.real_path);
    if (sub[0] != '\0') {
        if (!e.is_dir) {
            http_send_error(client, 404, "Not Found", "分享的是单个文件，没有子路径");
            return;
        }
        char vpath[CFFS_MAX_PATH];
        int n = snprintf(vpath, sizeof(vpath), "%s/%s", e.vpath, sub);
        if (n < 0 || (size_t)n >= sizeof(vpath)) {
            http_send_error(client, 400, "Bad Request", "路径过长");
            return;
        }
        resolved_path_t res;
        if (path_guard_resolve(cfg, vpath, &res) != 0) {
            http_send_error(client, 403, "Forbidden", "检测到非法路径访问，已拦截");
            return;
        }
        /* Containment check: the resolved path must stay under the share root. */
        size_t rlen = strlen(e.real_path);
        if (strncmp(res.real_path, e.real_path, rlen) != 0 ||
            (res.real_path[rlen] != '\0' && res.real_path[rlen] != PATH_SEP_CHAR)) {
            http_send_error(client, 403, "Forbidden", "该路径不在分享范围内");
            return;
        }
        snprintf(target_real, sizeof(target_real), "%s", res.real_path);
    }

    fs_info_t st;
    if (fs_stat_utf8(target_real, &st) != 0 || !st.exists) {
        http_send_error(client, 404, "Not Found", "请求的内容不存在");
        return;
    }

    char dl[16] = {0};
    bool want_dl = (query_get_param(req->query, "dl", dl, sizeof(dl)) == 0 && strcmp(dl, "1") == 0);
    char zq[16] = {0};
    bool want_zip = (query_get_param(req->query, "download", zq, sizeof(zq)) == 0 &&
                     strcmp(zq, "zip") == 0);

    if (st.is_dir) {
        if (!want_zip) {
            strbuf_t html;
            render_share_html(cfg, &e, sub, target_real, &html);
            http_send_html(client, 200, html.data, is_head ? 0 : html.len);
            sb_free(&html);
            return;
        }
        const char *leaf = strrchr(target_real, PATH_SEP_CHAR);
        leaf = leaf ? leaf + 1 : e.mount_name;
        uint64_t archive_size = 0;
        char err[256] = {0};
        FILE *archive = zip_archive_directory(target_real, leaf, &archive_size, err, sizeof(err));
        if (!archive) {
            http_send_error(client, 500, "Internal Server Error", err[0] ? err : "打包失败");
            return;
        }
        strbuf_t headers;
        sb_init(&headers, 256);
        sb_append_str(&headers,
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/zip\r\n"
            "Content-Disposition: attachment; filename*=UTF-8''");
        sb_append_url_encoded_path(&headers, leaf);
        sb_appendf(&headers,
            ".zip\r\nContent-Length: %" PRIu64 "\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
            archive_size);
        if (http_send_all(client, headers.data, headers.len) == 0 && !is_head) {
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
        if (!is_head) {
            /* Directory ZIPs count against the download cap too. */
            share_count_download(cfg, token);
            audit_log(cfg, req->client_ip, "share", "SHARE_ZIP", e.vpath, "OK");
        }
        return;
    }

    (void)want_dl;
    handle_file_stream(client, req, target_real, st.size, is_head);
    if (!is_head) {
        share_count_download(cfg, token);
        audit_log(cfg, req->client_ip, "share", "SHARE_DL", e.vpath, "OK");
    }
}

void handle_http_request(server_config_t *cfg, sock_t client, http_request_t *req,
                         const char *peer_ip) {
    char client_ip[128] = {0};
    auth_get_client_ip(req, peer_ip, client_ip, sizeof(client_ip));
    snprintf(req->client_ip, sizeof(req->client_ip), "%s", client_ip);

    /* Public share links bypass login entirely (read-only). */
    {
        char share_token[CFFS_SHARE_TOKEN_LEN + 1] = {0};
        char share_sub[CFFS_MAX_PATH] = {0};
        if (parse_share_path(req->path, share_token, sizeof(share_token),
                             share_sub, sizeof(share_sub))) {
            bool is_head = (strcmp(req->method, "HEAD") == 0);
            if (strcmp(req->method, "GET") != 0 && !is_head) {
                http_send_error(client, 405, "Method Not Allowed", "分享链接只支持浏览和下载");
                return;
            }
            handle_share_request(cfg, client, req, share_token, share_sub, is_head);
            return;
        }
    }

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
        if (strcmp(req->path, "/api/verify") == 0) {
            handle_api_verify(cfg, client, req);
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
        if (strcmp(req->path, "/api/share") == 0) {
            handle_api_share(cfg, client, req);
            return;
        }
        if (strcmp(req->path, "/api/fileop") == 0) {
            handle_api_fileop(cfg, client, req);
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
    if (strcmp(req->path, "/shares") == 0) {
        strbuf_t html;
        render_shares_page(cfg, req, &html);
        http_send_html(client, 200, html.data, is_head ? 0 : html.len);
        sb_free(&html);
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
