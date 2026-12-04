#include "share.h"
#include "path_guard.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <stdlib.h> /* rand_s */
#endif

static share_entry_t g_shares[CFFS_SHARE_MAX];
static int g_share_count = 0;
static cffs_mutex_t g_share_lock;
static bool g_lock_inited = false;

static void share_lock(void) {
    if (!g_lock_inited) {
        cffs_mutex_init(&g_share_lock);
        g_lock_inited = true;
    }
    cffs_mutex_lock(&g_share_lock);
}

static void share_unlock(void) {
    cffs_mutex_unlock(&g_share_lock);
}

/* <config dir>/shares.conf, falling back to the working directory. */
static void share_file_path(server_config_t *cfg, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!cfg || cfg->config_file[0] == '\0') {
        snprintf(out, out_sz, "shares.conf");
        return;
    }
    const char *s1 = strrchr(cfg->config_file, '/');
    const char *s2 = strrchr(cfg->config_file, '\\');
    const char *sep = (s1 > s2) ? s1 : s2;
    if (!sep) {
        snprintf(out, out_sz, "shares.conf");
        return;
    }
    size_t dir_len = (size_t)(sep - cfg->config_file);
    if (dir_len + 1 + 12 > out_sz) {
        snprintf(out, out_sz, "shares.conf");
        return;
    }
    memcpy(out, cfg->config_file, dir_len);
    out[dir_len] = '\0';
    size_t len = strlen(out);
    snprintf(out + len, out_sz - len, "%sshares.conf", PATH_SEP_STR);
}

/* Fill bytes from the platform CSPRNG; returns false when unavailable. */
static bool secure_random_bytes(unsigned char *buf, size_t len) {
#ifdef _WIN32
    /* BCryptGenRandom lives in bcrypt, but rand_s is part of the CRT and is
     * backed by RtlGenRandom on every supported Windows version. */
    for (size_t i = 0; i < len; i++) {
        unsigned int v = 0;
        if (rand_s(&v) != 0) return false;
        buf[i] = (unsigned char)(v & 0xff);
    }
    return true;
#else
    FILE *fp = fopen("/dev/urandom", "rb");
    if (!fp) return false;
    size_t got = fread(buf, 1, len, fp);
    fclose(fp);
    return got == len;
#endif
}

static void make_token(char *out, size_t out_sz) {
    /* Alphabet without look-alike characters (0/o/1/l/i). Indexing is modulo
     * ARRAY_LEN so every drawn byte yields a printable character. */
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    const size_t alpha_len = sizeof(alphabet) - 1;
    unsigned char raw[CFFS_SHARE_TOKEN_LEN];
    if (!secure_random_bytes(raw, sizeof(raw))) {
        /* Extremely unlikely: fall back to time + address entropy. */
        unsigned long long seed = (unsigned long long)time(NULL) ^
                                  (unsigned long long)(size_t)out;
        for (size_t i = 0; i < sizeof(raw); i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            raw[i] = (unsigned char)(seed >> 33);
        }
    }
    size_t n = CFFS_SHARE_TOKEN_LEN;
    if (n + 1 > out_sz) n = out_sz - 1;
    for (size_t i = 0; i < n; i++) out[i] = alphabet[raw[i] % alpha_len];
    out[n] = '\0';
}

/* Persist every share. Paths may contain spaces, so the tab separates fields. */
static void share_save(server_config_t *cfg) {
    char path[CFFS_MAX_PATH];
    share_file_path(cfg, path, sizeof(path));
    FILE *fp = fs_fopen_utf8(path, "wb");
    if (!fp) return;
    fprintf(fp, "# CFFS share links (managed by the web UI, do not edit while running)\n");
    for (int i = 0; i < g_share_count; i++) {
        const share_entry_t *e = &g_shares[i];
        fprintf(fp, "%s\t%d\t%lld\t%lld\t%lld\t%s\t%s\t%s\t%d\n",
                e->token, e->enabled ? 1 : 0,
                (long long)e->created_at, (long long)e->expire_at,
                (long long)e->max_downloads, e->note,
                e->mount_name, e->vpath, (int)e->downloads);
    }
    fclose(fp);
}

void share_init(server_config_t *cfg) {
    share_lock();
    g_share_count = 0;
    char path[CFFS_MAX_PATH];
    share_file_path(cfg, path, sizeof(path));
    FILE *fp = fs_fopen_utf8(path, "rb");
    if (fp) {
        char line[CFFS_MAX_PATH * 3];
        while (g_share_count < CFFS_SHARE_MAX && fgets(line, sizeof(line), fp)) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            if (line[0] == '#' || line[0] == '\0') continue;
            /* token enabled created expire maxdl note mount vpath downloads */
            char *fields[9] = {0};
            int nf = 0;
            char *p = line;
            while (nf < 9) {
                fields[nf++] = p;
                char *tab = strchr(p, '\t');
                if (!tab) break;
                *tab = '\0';
                p = tab + 1;
            }
            if (nf < 8) continue;
            share_entry_t *e = &g_shares[g_share_count];
            memset(e, 0, sizeof(*e));
            snprintf(e->token, sizeof(e->token), "%s", fields[0]);
            e->enabled = atoi(fields[1]) != 0;
            e->created_at = (int64_t)strtoll(fields[2], NULL, 10);
            e->expire_at = (int64_t)strtoll(fields[3], NULL, 10);
            e->max_downloads = (int64_t)strtoll(fields[4], NULL, 10);
            snprintf(e->note, sizeof(e->note), "%s", fields[5]);
            snprintf(e->mount_name, sizeof(e->mount_name), "%s", fields[6]);
            snprintf(e->vpath, sizeof(e->vpath), "%s", fields[7]);
            e->downloads = (nf >= 9) ? (int64_t)strtoll(fields[8], NULL, 10) : 0;
            /* The stored real path is only a cache: re-resolve on use. */
            resolved_path_t res;
            if (path_guard_resolve(cfg, e->vpath, &res) == 0 && !res.is_virtual_root) {
                snprintf(e->real_path, sizeof(e->real_path), "%s", res.real_path);
                e->is_dir = false;
                fs_info_t st;
                if (fs_stat_utf8(res.real_path, &st) == 0) e->is_dir = st.is_dir;
                g_share_count++;
            }
        }
        fclose(fp);
    }
    share_unlock();
}

int share_create(server_config_t *cfg, const char *vpath, const char *master_user,
                 int64_t expire_hours, int64_t max_downloads,
                 const char *note, char *out_token, size_t out_sz) {
    (void)master_user;
    if (!cfg || !vpath || !out_token) return -1;
    resolved_path_t res;
    if (path_guard_resolve(cfg, vpath, &res) != 0 || res.is_virtual_root) return -1;
    fs_info_t st;
    if (fs_stat_utf8(res.real_path, &st) != 0 || !st.exists) return -1;

    share_lock();
    if (g_share_count >= CFFS_SHARE_MAX) {
        share_unlock();
        return -2;
    }
    share_entry_t *e = &g_shares[g_share_count];
    memset(e, 0, sizeof(*e));
    make_token(e->token, sizeof(e->token));
    snprintf(e->vpath, sizeof(e->vpath), "%s", res.clean_vpath);
    snprintf(e->real_path, sizeof(e->real_path), "%s", res.real_path);
    snprintf(e->mount_name, sizeof(e->mount_name), "%s", res.mount_name);
    e->is_dir = st.is_dir;
    e->created_at = (int64_t)time(NULL);
    e->expire_at = (expire_hours > 0) ? e->created_at + expire_hours * 3600 : 0;
    e->max_downloads = (max_downloads >= 0) ? max_downloads : -1;
    e->downloads = 0;
    snprintf(e->note, sizeof(e->note), "%s", note ? note : "");
    e->enabled = true;
    g_share_count++;
    if (out_sz > 0) snprintf(out_token, out_sz, "%s", e->token);
    share_save(cfg);
    share_unlock();
    return 0;
}

bool share_is_expired(const share_entry_t *e, int64_t now) {
    if (!e) return true;
    if (!e->enabled) return true;
    if (e->expire_at > 0 && now >= e->expire_at) return true;
    if (e->max_downloads >= 0 && e->downloads >= e->max_downloads) return true;
    return false;
}

/* Drop index i; caller holds the lock. */
static void share_remove_at(server_config_t *cfg, int i, bool save) {
    if (i < 0 || i >= g_share_count) return;
    for (int k = i; k + 1 < g_share_count; k++) g_shares[k] = g_shares[k + 1];
    g_share_count--;
    if (save) share_save(cfg);
}

bool share_get(server_config_t *cfg, const char *token, share_entry_t *out) {
    if (!cfg || !token || !out || token[0] == '\0') return false;
    bool found = false;
    share_lock();
    for (int i = 0; i < g_share_count; i++) {
        if (strcmp(g_shares[i].token, token) != 0) continue;
        if (share_is_expired(&g_shares[i], (int64_t)time(NULL))) {
            share_remove_at(cfg, i, true); /* Expired entries disappear on use. */
            break;
        }
        *out = g_shares[i];
        /* Refresh the cached real path (mounts can change at runtime). */
        resolved_path_t res;
        if (path_guard_resolve(cfg, out->vpath, &res) == 0 && !res.is_virtual_root) {
            snprintf(out->real_path, sizeof(out->real_path), "%s", res.real_path);
        }
        found = true;
        break;
    }
    share_unlock();
    return found;
}

void share_count_download(server_config_t *cfg, const char *token) {
    if (!cfg || !token) return;
    share_lock();
    for (int i = 0; i < g_share_count; i++) {
        if (strcmp(g_shares[i].token, token) != 0) continue;
        g_shares[i].downloads++;
        if (g_shares[i].max_downloads >= 0 &&
            g_shares[i].downloads >= g_shares[i].max_downloads) {
            share_remove_at(cfg, i, true); /* Last allowed download used up. */
        } else {
            share_save(cfg);
        }
        break;
    }
    share_unlock();
}

int share_revoke(server_config_t *cfg, const char *token) {
    if (!cfg || !token) return -1;
    int rc = -1;
    share_lock();
    for (int i = 0; i < g_share_count; i++) {
        if (strcmp(g_shares[i].token, token) == 0) {
            share_remove_at(cfg, i, true);
            rc = 0;
            break;
        }
    }
    share_unlock();
    return rc;
}

void share_revoke_all(server_config_t *cfg) {
    if (!cfg) return;
    share_lock();
    g_share_count = 0;
    share_save(cfg);
    share_unlock();
}

int share_list(server_config_t *cfg, share_entry_t **out, int *count) {
    (void)cfg;
    if (!out || !count) return -1;
    *out = NULL;
    *count = 0;
    share_entry_t *arr = (share_entry_t *)calloc(CFFS_SHARE_MAX, sizeof(share_entry_t));
    if (!arr) return -1;
    share_lock();
    int n = 0;
    int64_t now = (int64_t)time(NULL);
    for (int i = 0; i < g_share_count; i++) {
        if (share_is_expired(&g_shares[i], now)) continue; /* hide dead links */
        arr[n++] = g_shares[i];
    }
    share_unlock();
    *out = arr;
    *count = n;
    return 0;
}
