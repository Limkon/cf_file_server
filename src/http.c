#include "http.h"
#include "tls.h"
#include "util.h"

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One connection is handled start-to-finish on a single thread, so the
 * active TLS session lives in thread-local storage. That keeps every existing
 * http_send_* call site unchanged. */
#if defined(_MSC_VER)
#define CFFS_THREAD_LOCAL __declspec(thread)
#else
#define CFFS_THREAD_LOCAL __thread
#endif

static CFFS_THREAD_LOCAL void *g_tls_session = NULL;

void http_set_tls_session(void *tls) {
    g_tls_session = tls;
}

/* Transport shim: every byte goes through a TLS session when one is set on
 * the request (HTTPS) and through the raw socket otherwise (HTTP). */
static int transport_read(sock_t client, void *tls, char *buf, int len) {
    if (tls) return tls_read(tls, buf, len);
    return (int)recv(client, buf, len, 0);
}

static int transport_write(sock_t client, void *tls, const char *buf, size_t len) {
    if (tls) return tls_write(tls, buf, (int)len);
    return (int)send(client, buf, (int)len, 0);
}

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
        int n = transport_read(client, g_tls_session, buf + total,
                               (int)(CFFS_MAX_HEADERS_BYTES - total));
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
        } else if (strncasecmp_c(hname, "Transfer-Encoding", 17) == 0) {
            /* Case-insensitive substring check; strcasestr is not portable. */
            for (char *p = hval; *p; p++) {
                if (strncasecmp_c(p, "chunked", 7) == 0) { req->chunked = true; break; }
            }
        } else if (strncasecmp_c(hname, "Expect", 6) == 0) {
            for (char *p = hval; *p; p++) {
                if (strncasecmp_c(p, "100-continue", 12) == 0) { req->expect_continue = true; break; }
            }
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

    /* Answer "Expect: 100-continue" immediately. A browser/curl with a large
     * body sends headers first and waits for this interim response; some
     * proxies hold it back for many seconds, which the upload page shows as a
     * bar frozen at 99% before a single byte has been accepted. */
    if (req->expect_continue) {
        static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
        (void)transport_write(client, g_tls_session, cont, sizeof(cont) - 1);
    }

    return 0;
}

/* Reads raw bytes for chunked decoding. Unlike http_read_body_chunk it may
 * return more than one byte at a time from the buffered header tail, and it
 * never returns 0 before the socket says so. */
static int chunked_raw_read(sock_t client, http_request_t *req, void *buf, size_t max_len) {
    if (req->leftover_pos < req->leftover_len) {
        size_t avail = req->leftover_len - req->leftover_pos;
        size_t take = (avail < max_len) ? avail : max_len;
        memcpy(buf, req->leftover + req->leftover_pos, take);
        req->leftover_pos += take;
        return (int)take;
    }
    return transport_read(client, g_tls_session, (char *)buf, (int)max_len);
}

/* Reads one byte of chunk framing, skipping no data. */
static int chunked_raw_byte(sock_t client, http_request_t *req, char *out) {
    return chunked_raw_read(client, req, out, 1) == 1 ? 0 : -1;
}

/* Decodes a "Transfer-Encoding: chunked" body. Returns the number of payload
 * bytes written to buf, 0 once the terminating chunk is drained, or a
 * negative value on a malformed frame / closed connection. */
static int http_read_chunked_body(sock_t client, http_request_t *req, void *buf, size_t max_len) {
    if (req->chunk_done) return 0;
    if (req->chunk_need_crlf) {
        char lf;
        if (chunked_raw_byte(client, req, &lf) != 0) return -1;
        if (lf != '\r') return -1;
        if (chunked_raw_byte(client, req, &lf) != 0) return -1;
        if (lf != '\n') return -1;
        req->chunk_need_crlf = 0;
    }
    if (req->chunk_left == 0) {
        /* Start (or continue) a chunk: "<hex-size>[;ext]CRLF" */
        char line[128];
        size_t li = 0;
        while (1) {
            char c;
            if (chunked_raw_byte(client, req, &c) != 0) return -1;
            if (c == '\n') break;
            if (c != '\r') {
                if (li + 1 >= sizeof(line)) return -1;
                line[li++] = c;
            }
        }
        line[li] = '\0';
        char *semi = strchr(line, ';');
        if (semi) *semi = '\0';
        if (li == 0) return -1;
        unsigned long long sz = strtoull(line, NULL, 16);
        if (sz == 0) {
            /* Trailer headers, terminated by an empty line. */
            while (1) {
                char t[2];
                if (chunked_raw_byte(client, req, &t[0]) != 0) break;
                if (t[0] == '\n') break;
            }
            req->chunk_done = true;
            return 0;
        }
        if (sz > (unsigned long long)INT_MAX) return -1;
        req->chunk_left = (int)sz;
    }
    size_t want = (size_t)req->chunk_left;
    if (want > max_len) want = max_len;
    int n = chunked_raw_read(client, req, buf, want);
    if (n <= 0) return -1;
    req->chunk_left -= n;
    if (req->chunk_left == 0) req->chunk_need_crlf = 1;
    return n;
}

int http_read_body_chunk(sock_t client, http_request_t *req, void *buf, size_t max_len) {
    if (max_len == 0) return 0;
    if (req->chunked) return http_read_chunked_body(client, req, buf, max_len);
    if (req->leftover_pos < req->leftover_len) {
        size_t avail = req->leftover_len - req->leftover_pos;
        size_t take = (avail < max_len) ? avail : max_len;
        memcpy(buf, req->leftover + req->leftover_pos, take);
        req->leftover_pos += take;
        return (int)take;
    }
    return transport_read(client, g_tls_session, (char *)buf, (int)max_len);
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

static int send_all_tls(sock_t client, void *tls, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 65536) chunk = 65536;
        int n = transport_write(client, tls, p + sent, chunk);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

int http_send_all(sock_t client, const void *buf, size_t len) {
    return send_all_tls(client, g_tls_session, buf, len);
}

int http_send_all_tls(sock_t client, void *tls, const void *buf, size_t len) {
    return send_all_tls(client, tls, buf, len);
}

static int send_response_tls(sock_t client, void *tls, int status, const char *status_text,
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
    if (send_all_tls(client, tls, hdr, (size_t)n) != 0) return -1;
    if (body && body_len > 0) {
        if (send_all_tls(client, tls, body, body_len) != 0) return -1;
    }
    return 0;
}

int http_send_response(sock_t client, int status, const char *status_text,
                       const char *content_type, const char *extra_headers,
                       const void *body, size_t body_len) {
    return send_response_tls(client, g_tls_session, status, status_text, content_type,
                             extra_headers, body, body_len);
}

int http_send_response_tls(sock_t client, void *tls, int status, const char *status_text,
                           const char *content_type, const char *extra_headers,
                           const void *body, size_t body_len) {
    return send_response_tls(client, tls, status, status_text, content_type,
                             extra_headers, body, body_len);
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

int http_send_json_tls(sock_t client, void *tls, int status, const char *json_str) {
    const char *st = (status == 200) ? "OK" : "Error";
    return send_response_tls(client, tls, status, st,
                             "application/json; charset=utf-8",
                             "Cache-Control: no-store\r\n", json_str, strlen(json_str));
}

int http_send_html_tls(sock_t client, void *tls, int status, const char *html_str, size_t html_len) {
    return send_response_tls(client, tls, status, "OK",
                             "text/html; charset=utf-8",
                             "Cache-Control: no-store\r\n", html_str, html_len);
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

int http_send_error_tls(sock_t client, void *tls, int status, const char *status_text, const char *msg) {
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
    int rc = send_response_tls(client, tls, status, status_text,
                               "text/html; charset=utf-8",
                               "Cache-Control: no-store\r\n", sb.data, sb.len);
    sb_free(&sb);
    return rc;
}
