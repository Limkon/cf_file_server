#include "audit.h"
#include "platform.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

/* Rotate when the log exceeds 4 MB; keep one backup ("audit.log.1"). */
#define AUDIT_MAX_BYTES (4u * 1024u * 1024u)

static cffs_mutex_t g_audit_lock;
static bool g_audit_inited = false;
/* Path snapshot so background workers can log without carrying a config
 * pointer around (an upload finishes on a detached thread). */
static char g_audit_path[CFFS_MAX_PATH];
static bool g_audit_enabled = false;

void audit_init(void) {
    if (g_audit_inited) return;
    cffs_mutex_init(&g_audit_lock);
    g_audit_inited = true;
}

void audit_get_path(const server_config_t *cfg, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!cfg || cfg->config_file[0] == '\0') {
        snprintf(out, out_sz, "audit.log");
        return;
    }
    /* Directory portion of config_file + separator + "audit.log". */
    const char *sep1 = strrchr(cfg->config_file, '/');
    const char *sep2 = strrchr(cfg->config_file, '\\');
    const char *sep = (sep1 > sep2) ? sep1 : sep2;
    if (!sep) {
        snprintf(out, out_sz, "audit.log");
        return;
    }
    size_t dir_len = (size_t)(sep - cfg->config_file);
    if (dir_len + 1 + 9 + 1 > out_sz) { /* dir + sep + "audit.log" + NUL */
        snprintf(out, out_sz, "audit.log");
        return;
    }
    memcpy(out, cfg->config_file, dir_len);
    out[dir_len] = '\0';
    size_t len = strlen(out);
    snprintf(out + len, out_sz - len, "%saudit.log", PATH_SEP_STR);
}

/* Strip control characters (log injection via crafted paths/names). */
static void sanitize_field(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    if (!src) src = "-";
    size_t i = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && i + 1 < dst_sz; p++) {
        dst[i++] = (*p < 0x20 || *p == 0x7F) ? ' ' : (char)*p;
    }
    dst[i] = '\0';
}

void audit_set_target(const server_config_t *cfg) {
    if (!cfg) return;
    g_audit_enabled = cfg->enable_audit_log;
    audit_get_path(cfg, g_audit_path, sizeof(g_audit_path));
}

void audit_log(const server_config_t *cfg, const char *client_ip, const char *user,
               const char *op, const char *detail, const char *result) {
    if (!cfg || !cfg->enable_audit_log) return;
    if (!g_audit_inited) return;

    char ip[128], usr[128], opc[32], det[512], res[64];
    sanitize_field(client_ip, ip, sizeof(ip));
    sanitize_field(user, usr, sizeof(usr));
    sanitize_field(op, opc, sizeof(opc));
    sanitize_field(detail, det, sizeof(det));
    sanitize_field(result, res, sizeof(res));

    time_t now = time(NULL);
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    if (localtime_r(&now, &tmv) == NULL) memset(&tmv, 0, sizeof(tmv));
#endif
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);

    char path[CFFS_MAX_PATH];
    audit_get_path(cfg, path, sizeof(path));

    cffs_mutex_lock(&g_audit_lock);
    FILE *fp = fs_fopen_utf8(path, "ab");
    if (fp) {
        /* Size check for rotation. */
        if (fseek(fp, 0, SEEK_END) == 0) {
            long sz = ftell(fp);
            if (sz > (long)AUDIT_MAX_BYTES) {
                fclose(fp);
                fp = NULL;
                /* Rotate only when "path.1" fits; otherwise keep appending. */
                if (strlen(path) + 3 <= sizeof(path)) {
                    char backup[CFFS_MAX_PATH];
                    size_t plen = strlen(path);
                    memcpy(backup, path, plen);
                    backup[plen] = '.';
                    backup[plen + 1] = '1';
                    backup[plen + 2] = '\0';
                    remove(backup);
                    rename(path, backup);
                }
                fp = fs_fopen_utf8(path, "ab");
            }
        }
        if (fp) {
            fprintf(fp, "[%s] %s %s %s %s -> %s\n", ts, ip, usr, opc, det, res);
            fclose(fp);
        }
    }
    cffs_mutex_unlock(&g_audit_lock);
}

/* Same line format, using the path snapshot instead of a config pointer. */
void audit_log_simple(const char *client_ip, const char *user, const char *op,
                      const char *detail, const char *result) {
    if (!g_audit_inited || !g_audit_enabled || g_audit_path[0] == '\0') return;

    char ip[128], usr[128], opc[32], det[512], res[64];
    sanitize_field(client_ip, ip, sizeof(ip));
    sanitize_field(user, usr, sizeof(usr));
    sanitize_field(op, opc, sizeof(opc));
    sanitize_field(detail, det, sizeof(det));
    sanitize_field(result, res, sizeof(res));

    time_t now = time(NULL);
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    if (localtime_r(&now, &tmv) == NULL) memset(&tmv, 0, sizeof(tmv));
#endif
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);

    cffs_mutex_lock(&g_audit_lock);
    FILE *fp = fs_fopen_utf8(g_audit_path, "ab");
    if (fp) {
        fprintf(fp, "[%s] %s %s %s %s -> %s\n", ts, ip, usr, opc, det, res);
        fclose(fp);
    }
    cffs_mutex_unlock(&g_audit_lock);
}
