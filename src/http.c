#include "http.h"
#include "util.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int strncasecmp_c(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (tolower(ca) != tolower(cb)) return (int)tolower(ca) - (int)tolower(cb);
        if (ca == '\0') return 0;
    }
    return 0;
}

static const char *find_header_end(const char *buf, size_t len, size_t *hdr_bytes) {
    for (size_t i = 0; i + 1 < len; i++) {
        if (i + 3 < len &&
            buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            *hdr_bytes = i + 4;
            return buf + i;
        }
        if (buf[i] == '\n' && buf[i + 1] == '\n') {
            *hdr_bytes = i + 2;
            return buf + i;
        }
    }
    return NULL;
}

int http_read_request_headers(sock_t client, http_request_t *req) {
    if (!req) return -1;
    memset(req, 0, sizeof(*req));

    char buf[CFFS_MAX_HEADERS_BYTES + 1];
    size_t total = 0;
    size_t hdr_bytes = 0;
    const char *hdr_end = NULL;

    while (total < CFFS_MAX_HEADERS_BYTES) {
        int n = (int)recv(client, buf + total, (int)(CFFS_MAX_HEADERS_BYTES - total), 0);
        if (n <= 0) return -1;
        total += (size_t)n;
        buf[total] = '\0';
        hdr_end = find_header_end(buf, total, &hdr_bytes);
        if (hdr_end) break;
    }

    if (!hdr_end) return -1;

    /* Store any leftover body bytes read past \r\n\r\n */
    if (total > hdr_bytes) {
        req->leftover_len = total - hdr_bytes;
        memcpy(req->leftover, buf + hdr_bytes, req->leftover_len);
        req->leftover_pos = 0;
    }

    /* Null-terminate header block for line-by-line parsing */
    buf[hdr_end - buf] = '\0';

    char *saveptr = NULL;
    char *line = str_next_tok(buf, "\r\n", &saveptr);
    if (!line) return -1;

    /* Request line: METHOD URI HTTP/1.x */
    char *sp1 = strchr(line, ' ');
    if (!sp1) return -1;
    *sp1 = '\0';
    char *uri = sp1 + 1;
    while (*uri == ' ') uri++;
    char *sp2 = strchr(uri, ' ');
    if (sp2) *sp2 = '\0';

    snprintf(req->method, sizeof(req->method), "%s", line);
    snprintf(req->raw_uri, sizeof(req->raw_uri), "%s", uri);

    /* Split URI into path and query */
    char raw_path[CFFS_MAX_PATH];
    const char *qmark = strchr(uri, '?');
    if (qmark) {
        size_t plen = (size_t)(qmark - uri);
        if (plen >= sizeof(raw_path)) return -1;
        memcpy(raw_path, uri, plen);
        raw_path[plen] = '\0';
        snprintf(req->query, sizeof(req->query), "%s", qmark + 1);
    } else {
        snprintf(raw_path, sizeof(raw_path), "%s", uri);
        req->query[0] = '\0';
    }

    if (url_decode(raw_path, req->path, sizeof(req->path)) != 0) {
        return -1;
    }

    /* Parse headers */
    while (1) {
        line = str_next_tok(NULL, "\r\n", &saveptr);
        if (!line) break;
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        char *hname = str_trim(line);
        char *hval = str_trim(colon + 1);

        if (strncasecmp_c(hname, "Authorization", 14) == 0) {
            snprintf(req->auth_header, sizeof(req->auth_header), "%s", hval);
        } else if (strncasecmp_c(hname, "Range", 6) == 0) {
            snprintf(req->range_header, sizeof(req->range_header), "%s", hval);
        } else if (strncasecmp_c(hname, "Content-Length", 15) == 0) {
            req->content_length = (uint64_t)strtoull(hval, NULL, 10);
        } else if (strncasecmp_c(hname, "X-CFFS-Power-Confirm", 20) == 0) {
            snprintf(req->power_confirm_header, sizeof(req->power_confirm_header), "%s", hval);
        } else if (strncasecmp_c(hname, "X-CFFS-Delete-Password", 22) == 0) {
            snprintf(req->delete_pass_header, sizeof(req->delete_pass_header), "%s", hval);
        } else if (strncasecmp_c(hname, "X-CFFS-Power-Password", 21) == 0) {
            snprintf(req->power_pass_header, sizeof(req->power_pass_header), "%s", hval);
        } else if (strncasecmp_c(hname, "CF-Connecting-IP", 16) == 0) {
            snprintf(req->cf_connecting_ip, sizeof(req->cf_connecting_ip), "%s", hval);
        } else if (strncasecmp_c(hname, "X-Forwarded-For", 15) == 0) {
            snprintf(req->x_forwarded_for, sizeof(req->x_forwarded_for), "%s", hval);
        } else if (strncasecmp_c(hname, "X-Real-IP", 9) == 0) {
            snprintf(req->x_real_ip, sizeof(req->x_real_ip), "%s", hval);
        }
    }

    return 0;
}

int http_read_body_chunk(sock_t client, http_request_t *req, void *buf, size_t max_len) {
    if (max_len == 0) return 0;
    if (req->leftover_pos < req->leftover_len) {
        size_t avail = req->leftover_len - req->leftover_pos;
        size_t take = (avail < max_len) ? avail : max_len;
        memcpy(buf, req->leftover + req->leftover_pos, take);
        req->leftover_pos += take;
        return (int)take;
    }
    return (int)recv(client, (char *)buf, (int)max_len, 0);
}

int http_read_body_exact(sock_t client, http_request_t *req, char *out_buf, size_t max_len) {
    if (req->content_length >= max_len) return -1;
    size_t want = (size_t)req->content_length;
    size_t got = 0;
    while (got < want) {
        int n = http_read_body_chunk(client, req, out_buf + got, want - got);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    out_buf[got] = '\0';
    return (int)got;
}

int http_send_all(sock_t client, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 65536) chunk = 65536;
        int n = (int)send(client, p + sent, (int)chunk, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

int http_send_response(sock_t client, int status, const char *status_text,
                       const char *content_type, const char *extra_headers,
                       const void *body, size_t body_len) {
    char hdr[2048];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %llu\r\n"
        "Connection: close\r\n"
        "%s"
        "\r\n",
        status, status_text,
        content_type ? content_type : "text/plain; charset=utf-8",
        (unsigned long long)body_len,
        extra_headers ? extra_headers : ""
    );
    if (n <= 0 || (size_t)n >= sizeof(hdr)) return -1;
    if (http_send_all(client, hdr, (size_t)n) != 0) return -1;
    if (body && body_len > 0) {
        if (http_send_all(client, body, body_len) != 0) return -1;
    }
    return 0;
}

int http_send_json(sock_t client, int status, const char *json_str) {
    const char *st = (status == 200) ? "OK" :
                     (status == 400) ? "Bad Request" :
                     (status == 403) ? "Forbidden" :
                     (status == 404) ? "Not Found" :
                     (status == 429) ? "Too Many Requests" : "Error";
    return http_send_response(client, status, st,
                              "application/json; charset=utf-8",
                              "Cache-Control: no-store\r\n",
                              json_str, strlen(json_str));
}

int http_send_html(sock_t client, int status, const char *html_str, size_t html_len) {
    const char *st = (status == 200) ? "OK" : "Error";
    return http_send_response(client, status, st,
                              "text/html; charset=utf-8",
                              "Cache-Control: no-store\r\n",
                              html_str, html_len);
}

int http_send_error_with_extra(sock_t client, int status, const char *status_text,
                               const char *msg, const char *extra_headers) {
    strbuf_t sb;
    sb_init(&sb, 512);
    sb_appendf(&sb,
        "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>%d %s</title>"
        "<style>body{font-family:system-ui,sans-serif;background:#f5f7fa;color:#1f2937;"
        "display:flex;align-items:center;justify-content:center;height:90vh;margin:0}"
        ".card{background:#fff;padding:28px 36px;border-radius:12px;box-shadow:0 4px 20px rgba(0,0,0,.08);text-align:center}"
        "h2{margin:0 0 10px;color:#dc2626}a{color:#2563eb;text-decoration:none}</style></head>"
        "<body><div class=\"card\"><h2>%d %s</h2><p>",
        status, status_text, status, status_text);
    sb_append_html_escaped(&sb, msg ? msg : status_text);
    sb_append_str(&sb, "</p><p><a href=\"/\">返回首页</a></p></div></body></html>");
    char extra[256];
    snprintf(extra, sizeof(extra), "Cache-Control: no-store\r\n%s",
             extra_headers ? extra_headers : "");
    int rc = http_send_response(client, status, status_text,
                                "text/html; charset=utf-8",
                                extra, sb.data, sb.len);
    sb_free(&sb);
    return rc;
}

int http_send_error(sock_t client, int status, const char *status_text, const char *msg) {
    return http_send_error_with_extra(client, status, status_text, msg, NULL);
}
