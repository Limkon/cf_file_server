#ifndef CFFS_HTTP_H
#define CFFS_HTTP_H

#include "platform.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CFFS_MAX_HEADERS_BYTES 16384

typedef struct {
    char method[16];
    char raw_uri[CFFS_MAX_PATH];
    char path[CFFS_MAX_PATH];     /* URL-decoded path portion */
    char query[CFFS_MAX_PATH];    /* Raw query string after '?' */
    char auth_header[512];
    char range_header[256];
    char power_confirm_header[64];
    char delete_pass_header[256];
    char power_pass_header[256];
    /* Reverse-proxy client IP hints (Cloudflare Tunnel / cloudflared). */
    char cf_connecting_ip[128];
    char x_forwarded_for[512];
    char x_real_ip[128];
    /* Resolved source IP (auth_get_client_ip), filled by handle_http_request
     * before auth so sub-handlers can use it for audit/brute-force. */
    char client_ip[128];
    /* Authenticated identity, filled by handle_http_request after login:
     * account_idx -1 = main account, >=0 = extra account index. */
    int account_idx;
    unsigned acct_perms; /* auth_effective_perms() result for this request */
    char auth_user[128];
    uint64_t content_length;

    /* Buffered body tail read together with headers */
    unsigned char leftover[CFFS_MAX_HEADERS_BYTES];
    size_t leftover_len;
    size_t leftover_pos;
} http_request_t;

int http_read_request_headers(sock_t client, http_request_t *req);
int http_read_body_chunk(sock_t client, http_request_t *req, void *buf, size_t max_len);
int http_read_body_exact(sock_t client, http_request_t *req, char *out_buf, size_t max_len);

int http_send_all(sock_t client, const void *buf, size_t len);
int http_send_response(sock_t client, int status, const char *status_text,
                       const char *content_type, const char *extra_headers,
                       const void *body, size_t body_len);
int http_send_json(sock_t client, int status, const char *json_str);
int http_send_html(sock_t client, int status, const char *html_str, size_t html_len);
int http_send_error(sock_t client, int status, const char *status_text, const char *msg);
int http_send_error_with_extra(sock_t client, int status, const char *status_text,
                               const char *msg, const char *extra_headers);

#endif /* CFFS_HTTP_H */
