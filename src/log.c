#include "log.h"
#include "platform.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Rotate at 4MB, keep one backup ("server.log.1"). A diagnostic log that grows
 * without bound would eventually fill the user's disk; one backup is enough to
 * cover a restart. */
#define LOG_MAX_BYTES (4u * 1024u * 1024u)

static cffs_mutex_t g_log_lock;
static bool g_log_inited = false;
static bool g_log_enabled = false;
static FILE *g_log_fp = NULL;
static char g_log_file[CFFS_MAX_PATH];

/* Where the diagnostics belong: beside config.ini, like audit.log. */
static void log_path_from_config(const char *config_file, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    const char *sep = NULL;
    if (config_file && config_file[0] != '\0') {
        const char *s1 = strrchr(config_file, '/');
        const char *s2 = strrchr(config_file, '\\');
        sep = (s1 > s2) ? s1 : s2;
    }
    if (!sep) {
        snprintf(out, out_sz, "server.log");
        return;
    }
    size_t dir_len = (size_t)(sep - config_file);
    if (dir_len + 1 + 10 + 1 > out_sz) { /* dir + sep + "server.log" + NUL */
        snprintf(out, out_sz, "server.log");
        return;
    }
    memcpy(out, config_file, dir_len);
    out[dir_len] = '\0';
    snprintf(out + dir_len, out_sz - dir_len, "%sserver.log", PATH_SEP_STR);
}

static void log_open_locked(void) {
    if (g_log_file[0] == '\0') return;
    g_log_fp = fopen(g_log_file, "a");
    g_log_enabled = (g_log_fp != NULL);
}

void log_init(const char *config_file_path) {
    if (!g_log_inited) {
        cffs_mutex_init(&g_log_lock);
        g_log_inited = true;
    }
    cffs_mutex_lock(&g_log_lock);
    log_path_from_config(config_file_path, g_log_file, sizeof(g_log_file));
    if (!g_log_fp) log_open_locked();
    cffs_mutex_unlock(&g_log_lock);
}

void log_shutdown(void) {
    if (!g_log_inited) return;
    cffs_mutex_lock(&g_log_lock);
    if (g_log_fp) {
        fflush(g_log_fp);
        fclose(g_log_fp);
        g_log_fp = NULL;
    }
    g_log_enabled = false;
    cffs_mutex_unlock(&g_log_lock);
}

const char *log_path(void) {
    return g_log_file;
}

static void log_rotate_locked(void) {
    if (!g_log_fp) return;
    fs_info_t st;
    if (fs_stat_utf8(g_log_file, &st) == 0 && st.exists &&
        st.size < (uint64_t)LOG_MAX_BYTES) {
        return;
    }
    fclose(g_log_fp);
    g_log_fp = NULL;
    char backup[CFFS_MAX_PATH + 4];
    snprintf(backup, sizeof(backup), "%s.1", g_log_file);
    fs_remove_utf8(backup); /* move replaces, but be explicit for Windows */
    fs_rename_utf8(g_log_file, backup);
    log_open_locked();
}

void log_msg(const char *fmt, ...) {
    if (!fmt) return;

    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof(line)) n = (int)sizeof(line) - 1;

    /* Timestamp in front of every line: a log without one cannot be lined up
     * against the browser's "took 30s" claim. */
    char stamp[32];
    time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tmv);

    if (!g_log_inited) {
        cffs_mutex_init(&g_log_lock);
        g_log_inited = true;
    }
    cffs_mutex_lock(&g_log_lock);
    if (!g_log_fp && g_log_file[0] != '\0') log_open_locked();
    if (g_log_fp) {
        log_rotate_locked();
        if (g_log_fp) {
            fprintf(g_log_fp, "[%s] %s", stamp, line);
            fflush(g_log_fp);
        }
    }
    cffs_mutex_unlock(&g_log_lock);

    /* Mirror to stderr when the process actually has one. Under -mwindows this
     * is a no-op, which is precisely why the file above is required. */
    fprintf(stderr, "[%s] %s", stamp, line);
    fflush(stderr);
}
