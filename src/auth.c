#include "auth.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define AUTH_MAX_TRACKED_IPS 256
/* Idle reset: if a previously penalized source stays quiet for this long
 * after its block expired, its escalation level returns to zero. */
#define AUTH_IDLE_RESET_SEC (2 * 3600)

typedef struct {
    bool in_use;
    int channel; /* auth_channel_t: login/delete/power tracked independently */
    char ip[128];
    int fail_count;     /* consecutive failures at level 0 (up to 3) */
    int block_level;    /* 0=none, 1=blocked 10min, 2=blocked 30min, 3=blocked 60min */
    time_t block_until; /* 0 when not blocked */
    time_t last_attempt;
} auth_fail_entry_t;

static auth_fail_entry_t g_auth_entries[AUTH_MAX_TRACKED_IPS];
static cffs_mutex_t g_auth_lock;
static bool g_auth_inited = false;

void auth_bruteforce_init(void) {
    if (g_auth_inited) return;
    memset(g_auth_entries, 0, sizeof(g_auth_entries));
    cffs_mutex_init(&g_auth_lock);
    g_auth_inited = true;
}

static bool constant_time_eq(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    unsigned char diff = (unsigned char)(la ^ lb);
    size_t n = (la < lb) ? la : lb;
    for (size_t i = 0; i < n; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0 && la == lb;
}

bool auth_check_delete_password(const server_config_t *cfg, const char *provided) {
    if (!cfg) return false;
    if (cfg->delete_password[0] == '\0') return true;
    if (!provided) return false;
    return constant_time_eq(provided, cfg->delete_password);
}

bool auth_check_power_password(const server_config_t *cfg, const char *provided) {
    if (!cfg) return false;
    if (cfg->power_password[0] == '\0') return true;
    if (!provided) return false;
    return constant_time_eq(provided, cfg->power_password);
}

static bool is_loopback_peer(const char *peer_ip) {
    if (!peer_ip || *peer_ip == '\0') return false;
    if (strncmp(peer_ip, "127.", 4) == 0) return true;
    if (strcmp(peer_ip, "::1") == 0) return true;
    if (strcmp(peer_ip, "::ffff:127.0.0.1") == 0) return true;
    return false;
}

static void copy_first_forwarded_ip(const char *xff, char *out, size_t out_sz) {
    /* X-Forwarded-For: client, proxy1, proxy2 -> take the first entry. */
    while (xff && *xff && isspace((unsigned char)*xff)) xff++;
    size_t i = 0;
    while (xff && *xff && *xff != ',' && i + 1 < out_sz) {
        out[i++] = *xff++;
    }
    out[i] = '\0';
    /* Trim trailing spaces. */
    while (i > 0 && isspace((unsigned char)out[i - 1])) out[--i] = '\0';
}

void auth_get_client_ip(const http_request_t *req, const char *peer_ip,
                        char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';

    /* Only trust proxy headers when the TCP peer is local cloudflared. */
    if (req && is_loopback_peer(peer_ip)) {
        if (req->cf_connecting_ip[0] != '\0') {
            snprintf(out, out_sz, "%s", req->cf_connecting_ip);
            return;
        }
        if (req->x_forwarded_for[0] != '\0') {
            copy_first_forwarded_ip(req->x_forwarded_for, out, out_sz);
            if (out[0] != '\0') return;
        }
        if (req->x_real_ip[0] != '\0') {
            snprintf(out, out_sz, "%s", req->x_real_ip);
            return;
        }
    }

    if (peer_ip && *peer_ip) {
        snprintf(out, out_sz, "%s", peer_ip);
    } else {
        snprintf(out, out_sz, "unknown");
    }
}

static auth_fail_entry_t *find_entry_locked(auth_channel_t channel, const char *client_ip) {
    for (int i = 0; i < AUTH_MAX_TRACKED_IPS; i++) {
        if (g_auth_entries[i].in_use && g_auth_entries[i].channel == (int)channel &&
            strcmp(g_auth_entries[i].ip, client_ip) == 0) {
            return &g_auth_entries[i];
        }
    }
    return NULL;
}

static auth_fail_entry_t *alloc_entry_locked(auth_channel_t channel, const char *client_ip) {
    for (int i = 0; i < AUTH_MAX_TRACKED_IPS; i++) {
        if (!g_auth_entries[i].in_use) {
            auth_fail_entry_t *e = &g_auth_entries[i];
            memset(e, 0, sizeof(*e));
            e->in_use = true;
            e->channel = (int)channel;
            snprintf(e->ip, sizeof(e->ip), "%s", client_ip);
            return e;
        }
    }
    /* Table full: evict the stalest non-blocked entry, else the stalest one. */
    time_t now = time(NULL);
    auth_fail_entry_t *victim = NULL;
    for (int pass = 0; pass < 2 && !victim; pass++) {
        time_t oldest = now + 1;
        for (int i = 0; i < AUTH_MAX_TRACKED_IPS; i++) {
            auth_fail_entry_t *e = &g_auth_entries[i];
            if (pass == 0 && e->block_until > now) continue; /* keep blocked ones first */
            if (e->last_attempt < oldest) {
                oldest = e->last_attempt;
                victim = e;
            }
        }
    }
    if (victim) {
        memset(victim, 0, sizeof(*victim));
        victim->in_use = true;
        victim->channel = (int)channel;
        snprintf(victim->ip, sizeof(victim->ip), "%s", client_ip);
    }
    return victim;
}

static const char *channel_label(auth_channel_t channel) {
    switch (channel) {
        case AUTH_CH_DELETE: return "删除";
        case AUTH_CH_POWER: return "关机";
        case AUTH_CH_LOGIN:
        default: return "登录";
    }
}

static void maybe_idle_reset_locked(auth_fail_entry_t *e, time_t now) {
    if (e->block_level > 0 && e->block_until > 0 && now >= e->block_until &&
        (now - e->last_attempt) > AUTH_IDLE_RESET_SEC) {
        e->block_level = 0;
        e->fail_count = 0;
        e->block_until = 0;
    }
    /* Also reset a level-0 fail streak that went quiet for a long time. */
    if (e->block_level == 0 && e->fail_count > 0 &&
        (now - e->last_attempt) > AUTH_IDLE_RESET_SEC) {
        e->fail_count = 0;
    }
}

bool auth_is_blocked(auth_channel_t channel, const char *client_ip, long *retry_after_sec) {
    if (!g_auth_inited || !client_ip || *client_ip == '\0') return false;
    time_t now = time(NULL);
    bool blocked = false;
    long remain = 0;

    cffs_mutex_lock(&g_auth_lock);
    auth_fail_entry_t *e = find_entry_locked(channel, client_ip);
    if (e) {
        maybe_idle_reset_locked(e, now);
        if (e->block_until > now) {
            blocked = true;
            remain = (long)(e->block_until - now);
        }
    }
    cffs_mutex_unlock(&g_auth_lock);

    if (retry_after_sec) *retry_after_sec = remain;
    return blocked;
}

void auth_record_result(auth_channel_t channel, const char *client_ip,
                        bool success, bool had_credentials) {
    if (!g_auth_inited || !client_ip || *client_ip == '\0') return;
    if (success) {
        cffs_mutex_lock(&g_auth_lock);
        auth_fail_entry_t *e = find_entry_locked(channel, client_ip);
        if (e) {
            e->fail_count = 0;
            e->block_level = 0;
            e->block_until = 0;
            e->last_attempt = time(NULL);
        }
        cffs_mutex_unlock(&g_auth_lock);
        return;
    }
    /* Failures without credentials (plain anonymous probe) do not count. */
    if (!had_credentials) return;

    const char *label = channel_label(channel);
    time_t now = time(NULL);
    cffs_mutex_lock(&g_auth_lock);
    auth_fail_entry_t *e = find_entry_locked(channel, client_ip);
    if (!e) {
        e = alloc_entry_locked(channel, client_ip);
        if (!e) {
            cffs_mutex_unlock(&g_auth_lock);
            return;
        }
    }
    /* Already blocked: the request was rejected before password check, keep
     * the existing block untouched (do not extend it on every probe). */
    if (e->block_until > now) {
        cffs_mutex_unlock(&g_auth_lock);
        return;
    }
    maybe_idle_reset_locked(e, now);
    e->last_attempt = now;

    if (e->block_level == 0) {
        e->fail_count++;
        if (e->fail_count >= 3) {
            e->block_until = now + 10 * 60;
            e->block_level = 1;
            e->fail_count = 0;
            printf("[安全] 来源 %s %s密码连续错误 3 次，已封禁 10 分钟\n", e->ip, label);
            fflush(stdout);
        }
    } else if (e->block_level == 1) {
        e->block_until = now + 30 * 60;
        e->block_level = 2;
        printf("[安全] 来源 %s 解封后再次%s密码错误，已封禁 30 分钟\n", e->ip, label);
        fflush(stdout);
    } else if (e->block_level == 2) {
        e->block_until = now + 60 * 60;
        e->block_level = 3;
        printf("[安全] 来源 %s 多次%s密码错误，已封禁 60 分钟\n", e->ip, label);
        fflush(stdout);
    } else {
        e->block_until = now + 60 * 60;
        printf("[安全] 来源 %s 多次%s密码错误，继续封禁 60 分钟\n", e->ip, label);
        fflush(stdout);
    }
    cffs_mutex_unlock(&g_auth_lock);
}

int auth_login(const server_config_t *cfg, const http_request_t *req,
               char *user_out, size_t user_sz) {
    if (user_out && user_sz > 0) user_out[0] = '\0';
    if (!cfg) return AUTH_LOGIN_FAIL;
    /* If main password is empty, authentication is disabled: everyone is main. */
    if (cfg->password[0] == '\0') {
        if (user_out && user_sz > 0) snprintf(user_out, user_sz, "%s", cfg->username);
        return -1;
    }
    if (!req || req->auth_header[0] == '\0') return AUTH_LOGIN_FAIL;

    const char *h = req->auth_header;
    if (tolower((unsigned char)h[0]) != 'b' ||
        tolower((unsigned char)h[1]) != 'a' ||
        tolower((unsigned char)h[2]) != 's' ||
        tolower((unsigned char)h[3]) != 'i' ||
        tolower((unsigned char)h[4]) != 'c' ||
        !isspace((unsigned char)h[5])) {
        return AUTH_LOGIN_FAIL;
    }

    const char *b64 = h + 6;
    while (*b64 && isspace((unsigned char)*b64)) b64++;

    unsigned char decoded[512];
    size_t dlen = 0;
    if (base64_decode(b64, decoded, sizeof(decoded), &dlen) != 0) {
        return AUTH_LOGIN_FAIL;
    }

    char *colon = strchr((char *)decoded, ':');
    if (!colon) return AUTH_LOGIN_FAIL;
    *colon = '\0';
    const char *user = (const char *)decoded;
    const char *pass = colon + 1;
    /* Report the attempted name even on failure (audit + brute-force). */
    if (user_out && user_sz > 0) snprintf(user_out, user_sz, "%s", user);

    /* Main account wins (an extra account shadowing it can never log in). */
    if (constant_time_eq(user, cfg->username) && constant_time_eq(pass, cfg->password)) {
        if (user_out && user_sz > 0) snprintf(user_out, user_sz, "%s", cfg->username);
        return -1;
    }
    for (int i = 0; i < cfg->account_count; i++) {
        const account_entry_t *a = &cfg->accounts[i];
        if (!a->active) continue;
        if (a->password[0] == '\0') continue; /* must set a password first */
        if (strcmp(user, a->username) == 0 && constant_time_eq(pass, a->password)) {
            if (user_out && user_sz > 0) snprintf(user_out, user_sz, "%s", a->username);
            return i;
        }
    }
    return AUTH_LOGIN_FAIL;
}

unsigned auth_effective_perms(const server_config_t *cfg, int account_idx) {
    if (!cfg) return 0;
    unsigned g = 0;
    if (cfg->allow_download) g |= ACCT_P_DOWNLOAD;
    if (cfg->allow_upload) g |= ACCT_P_UPLOAD;
    if (cfg->allow_mkdir) g |= ACCT_P_MKDIR;
    if (cfg->allow_delete) g |= ACCT_P_DELETE;
    if (cfg->allow_power_control) g |= ACCT_P_POWER;
    bool pass_delete = (cfg->delete_password[0] != '\0');
    if (account_idx < 0) {
        /* Main account: globals rule; delete_password bypasses delete switches. */
        if (pass_delete) g |= (ACCT_P_DELETE | ACCT_P_MKDIR);
        return g;
    }
    if (account_idx >= cfg->account_count) return 0;
    unsigned eff = cfg->accounts[account_idx].perms & g;
    if (pass_delete) eff |= (cfg->accounts[account_idx].perms & (ACCT_P_DELETE | ACCT_P_MKDIR));
    return eff;
}

int auth_send_challenge(sock_t client) {
    const char *body = "401 Unauthorized - 请输入访问账号密码";
    return http_send_response(
        client,
        401,
        "Unauthorized",
        "text/plain; charset=utf-8",
        "WWW-Authenticate: Basic realm=\"Private File Server\", charset=\"UTF-8\"\r\n",
        body,
        strlen(body)
    );
}

int auth_send_blocked(sock_t client, long retry_after_sec, const char *what) {
    if (retry_after_sec < 1) retry_after_sec = 1;
    if (!what || *what == '\0') what = "登录";
    long minutes = (retry_after_sec + 59) / 60;
    char body[256];
    snprintf(body, sizeof(body),
             "%s密码错误次数过多，该来源已被临时封禁约 %ld 分钟，请稍后再试。",
             what, minutes);
    char extra[128];
    snprintf(extra, sizeof(extra), "Retry-After: %ld\r\n", retry_after_sec);
    return http_send_error_with_extra(client, 429, "Too Many Requests", body, extra);
}
