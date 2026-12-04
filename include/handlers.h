#ifndef CFFS_HANDLERS_H
#define CFFS_HANDLERS_H

#include "config.h"
#include "http.h"

void handle_http_request(server_config_t *cfg, sock_t client,
                         http_request_t *req, const char *peer_ip);

#endif /* CFFS_HANDLERS_H */
