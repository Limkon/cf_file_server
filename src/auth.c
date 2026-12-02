#include "auth.h"
#include "util.h"

#include <ctype.h>
#include <string.h>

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

bool auth_check_request(const server_config_t *cfg, const http_request_t *req) {
    if (!cfg) return false;
    /* If password is empty, authentication is disabled */
    if (cfg->password[0] == '\0') return true;
    if (!req || req->auth_header[0] == '\0') return false;

    const char *h = req->auth_header;
    if (tolower((unsigned char)h[0]) != 'b' ||
        tolower((unsigned char)h[1]) != 'a' ||
        tolower((unsigned char)h[2]) != 's' ||
        tolower((unsigned char)h[3]) != 'i' ||
        tolower((unsigned char)h[4]) != 'c' ||
        !isspace((unsigned char)h[5])) {
        return false;
    }

    const char *b64 = h + 6;
    while (*b64 && isspace((unsigned char)*b64)) b64++;

    unsigned char decoded[512];
    size_t dlen = 0;
    if (base64_decode(b64, decoded, sizeof(decoded), &dlen) != 0) {
        return false;
    }

    char *colon = strchr((char *)decoded, ':');
    if (!colon) return false;
    *colon = '\0';
    const char *user = (const char *)decoded;
    const char *pass = colon + 1;

    bool u_ok = constant_time_eq(user, cfg->username);
    bool p_ok = constant_time_eq(pass, cfg->password);
    return u_ok && p_ok;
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
