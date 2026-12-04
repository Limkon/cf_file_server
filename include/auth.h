#ifndef CFFS_AUTH_H
#define CFFS_AUTH_H

#include "config.h"
#include "http.h"
#include <stdbool.h>

bool auth_check_request(const server_config_t *cfg, const http_request_t *req);
int auth_send_challenge(sock_t client);

/* Delete password: when cfg->delete_password is non-empty, every delete
 * operation must provide the matching password. */
bool auth_check_delete_password(const server_config_t *cfg, const char *provided);

/* Power password: when cfg->power_password is non-empty, every power
 * operation (shutdown or restart) must provide the matching password. */
bool auth_check_power_password(const server_config_t *cfg, const char *provided);

/* ---- Brute-force protection (per source IP, independent per channel) ----
 * Channels are tracked separately so that a successful login does not reset
 * the delete/power password guess counters (every API call carries a valid
 * login, which would otherwise make operation-password protection useless).
 * Policy per channel: 3 consecutive failures -> block 10 min; after expiry
 * a single further failure -> block 30 min; then a single failure ->
 * block 60 min (stays at 60 min until a success on that channel).
 * Only attempts carrying a password count as failures; anonymous probes
 * and empty guesses do not.
 */
typedef enum {
    AUTH_CH_LOGIN = 0,
    AUTH_CH_DELETE,
    AUTH_CH_POWER
} auth_channel_t;

void auth_bruteforce_init(void);

/* Resolve the real client IP. When the TCP peer is loopback (local
 * cloudflared), trust CF-Connecting-IP / X-Forwarded-For / X-Real-IP
 * headers; otherwise use the TCP peer address to prevent spoofing. */
void auth_get_client_ip(const http_request_t *req, const char *peer_ip,
                        char *out, size_t out_sz);

/* Returns true when the source is currently blocked on the given channel;
 * retry_after_sec receives the remaining seconds. */
bool auth_is_blocked(auth_channel_t channel, const char *client_ip, long *retry_after_sec);

/* Record an authentication outcome on the given channel.
 * had_credentials=false means the request carried no password and must not
 * count as a failure. */
void auth_record_result(auth_channel_t channel, const char *client_ip,
                        bool success, bool had_credentials);

/* what: short label shown in the message, e.g. "登录", "删除", "关机". */
int auth_send_blocked(sock_t client, long retry_after_sec, const char *what);

#endif /* CFFS_AUTH_H */
