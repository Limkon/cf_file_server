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

/* ---- Login brute-force protection (per source IP) ----
 * Policy: 3 consecutive failures -> block 10 min; after expiry a single
 * further failure -> block 30 min; then a single failure -> block 60 min
 * (stays at 60 min until a successful login). Only requests carrying an
 * Authorization header count as failures; anonymous 401 challenges do not.
 */
void auth_bruteforce_init(void);

/* Resolve the real client IP. When the TCP peer is loopback (local
 * cloudflared), trust CF-Connecting-IP / X-Forwarded-For / X-Real-IP
 * headers; otherwise use the TCP peer address to prevent spoofing. */
void auth_get_client_ip(const http_request_t *req, const char *peer_ip,
                        char *out, size_t out_sz);

/* Returns true when the source is currently blocked; retry_after_sec
 * receives the remaining seconds. */
bool auth_is_blocked(const char *client_ip, long *retry_after_sec);

/* Record an authentication outcome. had_credentials=false means the request
 * carried no Authorization header and must not count as a failure. */
void auth_record_result(const char *client_ip, bool success, bool had_credentials);

int auth_send_blocked(sock_t client, long retry_after_sec);

#endif /* CFFS_AUTH_H */
