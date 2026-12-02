#ifndef CFFS_AUTH_H
#define CFFS_AUTH_H

#include "config.h"
#include "http.h"
#include <stdbool.h>

bool auth_check_request(const server_config_t *cfg, const http_request_t *req);
int auth_send_challenge(sock_t client);

#endif /* CFFS_AUTH_H */
