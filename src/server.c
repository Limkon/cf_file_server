#include "server.h"
#include "audit.h"
#include "auth.h"
#include "handlers.h"
#include "http.h"
#include "log.h"
#include "share.h"
#include "tls.h"
#include "trash.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <netinet/tcp.h>
#endif

/* Poll read-ready flag: WinSock spells it differently from POSIX. */
#ifdef _WIN32
#define POLLIN_EVT POLLRDNORM
#else
#define POLLIN_EVT POLLIN
#endif

/* A port is TLS-serving when HTTPS is enabled and a usable context was built. */
#define TLS_IS_ACTIVE(cfg_ptr) \
    ((cfg_ptr)->enable_https && (cfg_ptr)->https_port > 0 && tls_available() && \
     (cfg_ptr)->tls_ready)

typedef struct {
    server_config_t *cfg;
    sock_t client;
    char peer_ip[64];
    bool use_tls;
} client_worker_t;

static void client_worker_fn(void *arg) {
    client_worker_t *w = (client_worker_t *)arg;
    sock_t client = w->client;
    server_config_t *cfg = w->cfg;
    char peer_ip[64];
    bool use_tls = w->use_tls;
    snprintf(peer_ip, sizeof(peer_ip), "%s", w->peer_ip);
    free(w);

    /* 120s idle timeout. The previous 30s could cut a legitimately slow upload
     * mid-body on a congested link; the timeout only fires when the socket is
     * silent, so a transfer that keeps moving is never interrupted. */
    sock_set_timeouts(client, 120000);

    /* Large socket buffers. A tunnel to the client has a big bandwidth-delay
     * product; the default receive window makes the sender stall waiting for
     * ACKs and turns a wide link into a slow trickle. These are best effort:
     * the OS clamps them to its own maximum, so failure is not an error.
     * TCP_NODELAY matters for latency of the small JSON replies. */
    {
        int sockbuf = 1 << 20; /* 1MB, clamped by the OS */
#ifdef _WIN32
        /* Deliberately NOT touching SO_RCVBUF on Windows: setting it disables
         * the receive-window auto-tuning that Vista+ does well, and a fixed 1MB
         * window is usually slower than what autotuning would pick. Send buffer
         * and TCP_NODELAY are safe. */
        setsockopt(client, SOL_SOCKET, SO_SNDBUF, (const char *)&sockbuf, sizeof(sockbuf));
        int nodelay = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof(nodelay));
#else
        setsockopt(client, SOL_SOCKET, SO_RCVBUF, &sockbuf, sizeof(sockbuf));
        setsockopt(client, SOL_SOCKET, SO_SNDBUF, &sockbuf, sizeof(sockbuf));
        int nodelay = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
#endif
    }

    void *session = NULL;
    if (use_tls) {
        session = tls_accept_session(client);
        if (!session) {
            sock_close(client);
            return; /* Handshake failed: not an HTTP client, drop it. */
        }
        http_set_tls_session(session);
    }

    http_request_t *req = (http_request_t *)malloc(sizeof(*req));
    if (req) {
        if (http_read_request_headers(client, req) == 0) {
            req->tls = session;
            handle_http_request(cfg, client, req, peer_ip);
        }
        free(req);
    }
    http_set_tls_session(NULL);
    if (session) tls_close_session(session);

    sock_close(client);
}

static sock_t open_listen_socket(const server_config_t *cfg, int port, const char *label) {
    sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCK) {
        fprintf(stderr, "[错误] 无法创建 %s 监听套接字\n", label);
        return INVALID_SOCK;
    }
    int opt = 1;
#ifdef _WIN32
    setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt));
#else
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, cfg->bind_addr, &addr.sin_addr) != 1) {
        fprintf(stderr, "[错误] 无效的监听 IP 地址: %s\n", cfg->bind_addr);
        sock_close(fd);
        return INVALID_SOCK;
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "[错误] 无法绑定 %s:%d（端口可能已被占用）\n", cfg->bind_addr, port);
        sock_close(fd);
        return INVALID_SOCK;
    }
    if (listen(fd, 64) != 0) {
        fprintf(stderr, "[错误] %s listen() 失败\n", label);
        sock_close(fd);
        return INVALID_SOCK;
    }
    return fd;
}

int server_run_forever(server_config_t *cfg) {
    auth_bruteforce_init();
    audit_init();
    /* Open server.log beside config.ini. The Windows GUI build is linked with
     * -mwindows and therefore has no console, so without this file every
     * diagnostic line (including the upload throughput figures) goes nowhere. */
    log_init(cfg->config_file);
    log_msg("[启动] 日志文件: %s\n", log_path());
    audit_set_target(cfg);
    share_init(cfg);

    /* Optional HTTPS listener: a failed setup degrades to HTTP-only. */
    if (cfg->enable_https) {
        char err[256] = {0};
        if (!tls_available()) {
            printf("[提示] 本次编译未包含 OpenSSL，HTTPS 已跳过（仅提供 HTTP）\n");
            cfg->tls_ready = false;
        } else if (tls_context_init(cfg->https_cert, cfg->https_key, err, sizeof(err)) != 0) {
            printf("[提示] HTTPS 证书加载失败，已跳过：%s\n", err);
            cfg->tls_ready = false;
        } else {
            cfg->tls_ready = true;
        }
        fflush(stdout);
    }

    sock_t listen_fd = open_listen_socket(cfg, cfg->port, "HTTP");
    if (listen_fd == INVALID_SOCK) return -1;

    sock_t tls_fd = INVALID_SOCK;
    if (TLS_IS_ACTIVE(cfg)) {
        if (cfg->https_port == cfg->port) {
            printf("[提示] HTTPS 端口与 HTTP 端口相同，已跳过 HTTPS 监听\n");
            cfg->tls_ready = false;
        } else {
            tls_fd = open_listen_socket(cfg, cfg->https_port, "HTTPS");
            if (tls_fd == INVALID_SOCK) {
                printf("[提示] HTTPS 监听失败，继续仅提供 HTTP\n");
                cfg->tls_ready = false;
            }
        }
    }

    printf("============================================================\n");
    printf("  %s 已启动!\n", cfg->title);
    printf("  本地访问地址   : http://%s:%d\n", cfg->bind_addr, cfg->port);
    /* Same summary in the file: the GUI build has no console at all, so this
     * line is the only proof the server actually came up. */
    log_msg("[启动] %s 监听 http://%s:%d，配置 %s\n", cfg->title,
            cfg->bind_addr, cfg->port, cfg->config_file);
    if (TLS_IS_ACTIVE(cfg)) {
        printf("  局域网 HTTPS   : https://%s:%d  (证书: %s)\n",
               cfg->bind_addr, cfg->https_port, cfg->https_cert);
    } else if (cfg->enable_https) {
        printf("  局域网 HTTPS   : 未启用（OpenSSL 缺失或证书无效）\n");
    }
    printf("  Cloudflare路由 : 类型选 [HTTP]  ->  URL 填 [%s:%d]\n", cfg->bind_addr, cfg->port);
    printf("  当前配置文件   : %s\n", cfg->config_file);
    if (cfg->password[0] != '\0') {
        printf("  登录账号       : %s  (密码见 config.ini)\n", cfg->username);
        printf("  防暴破保护     : 已启用（3次错误封禁10分钟，升级30/60分钟）\n");
    } else {
        printf("  登录验证       : 未开启密码保护 (建议在 config.ini 设置 password)\n");
    }
    if (cfg->delete_password[0] != '\0') {
        printf("  删除保护       : 已启用删除密码，每次删除需验证\n");
    }
    if (cfg->power_password[0] != '\0') {
        printf("  关机保护       : 已启用关机密码，关机/重启需验证\n");
    }
    if (cfg->delete_password[0] != '\0' || cfg->power_password[0] != '\0') {
        printf("  操作密码防暴破 : 删除/关机密码独立计数，3次错误封禁（策略同登录）\n");
    }
    if (cfg->enable_audit_log) {
        char audit_path[CFFS_MAX_PATH];
        audit_get_path(cfg, audit_path, sizeof(audit_path));
        printf("  操作审计日志   : 已启用 (%s)\n", audit_path);
    } else {
        printf("  操作审计日志   : 未启用 (可在 config.ini 设置 enable_audit_log)\n");
    }
    if (cfg->enable_trash) {
        if (cfg->trash_retention_days > 0) {
            printf("  回收站         : 已启用 (保留 %d 天，启动时自动清空超期条目)\n",
                   cfg->trash_retention_days);
        } else {
            printf("  回收站         : 已启用 (永久保留)\n");
        }
        trash_auto_purge(cfg);
    } else {
        printf("  回收站         : 未启用 (删除将直接永久销毁)\n");
    }
    printf("  已挂载目录数   : %d 个\n", cfg->mount_count);
    for (int i = 0; i < cfg->mount_count; i++) {
        printf("    - /%s  =>  %s\n", cfg->mounts[i].name, cfg->mounts[i].raw_path);
    }
    printf("============================================================\n");
    fflush(stdout);

    while (1) {
        /* Wait on both listeners; sd[0] is HTTP, sd[1] is HTTPS when active. */
        struct pollfd sd[2];
        int nfds = 0;
        sd[nfds].fd = listen_fd;
        sd[nfds].events = POLLIN_EVT;
        sd[nfds].revents = 0;
        nfds++;
        if (tls_fd != INVALID_SOCK) {
            sd[nfds].fd = tls_fd;
            sd[nfds].events = POLLIN_EVT;
            sd[nfds].revents = 0;
            nfds++;
        }
#ifdef _WIN32
        int pr = WSAPoll(sd, (ULONG)nfds, -1);
#else
        int pr = poll(sd, (nfds_t)nfds, -1);
#endif
        if (pr < 0) {
#ifdef _WIN32
            continue;
#else
            if (errno == EINTR) continue;
            break;
#endif
        }

        for (int i = 0; i < nfds; i++) {
            if (!(sd[i].revents & POLLIN_EVT)) continue;
            struct sockaddr_in caddr;
#ifdef _WIN32
            int clen = sizeof(caddr);
#else
            socklen_t clen = sizeof(caddr);
#endif
            sock_t client = accept(sd[i].fd, (struct sockaddr *)&caddr, &clen);
            if (client == INVALID_SOCK) continue;

            char peer_ip[64] = {0};
            if (inet_ntop(AF_INET, &caddr.sin_addr, peer_ip, sizeof(peer_ip)) == NULL) {
                snprintf(peer_ip, sizeof(peer_ip), "unknown");
            }

            client_worker_t *w = (client_worker_t *)malloc(sizeof(*w));
            if (!w) {
                sock_close(client);
                continue;
            }
            w->cfg = cfg;
            w->client = client;
            w->use_tls = (sd[i].fd == tls_fd);
            snprintf(w->peer_ip, sizeof(w->peer_ip), "%s", peer_ip);

            if (cffs_thread_detach_spawn(client_worker_fn, w) != 0) {
                free(w);
                sock_close(client);
            }
        }
    }

    if (tls_fd != INVALID_SOCK) sock_close(tls_fd);
    tls_context_free();
    sock_close(listen_fd);
    return 0;
}
