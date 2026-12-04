#include "server.h"
#include "audit.h"
#include "auth.h"
#include "handlers.h"
#include "http.h"
#include "trash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    server_config_t *cfg;
    sock_t client;
    char peer_ip[64];
} client_worker_t;

static void client_worker_fn(void *arg) {
    client_worker_t *w = (client_worker_t *)arg;
    sock_t client = w->client;
    server_config_t *cfg = w->cfg;
    char peer_ip[64];
    snprintf(peer_ip, sizeof(peer_ip), "%s", w->peer_ip);
    free(w);

    sock_set_timeouts(client, 30000);

    http_request_t *req = (http_request_t *)malloc(sizeof(*req));
    if (req) {
        if (http_read_request_headers(client, req) == 0) {
            handle_http_request(cfg, client, req, peer_ip);
        }
        free(req);
    }

    sock_close(client);
}

int server_run_forever(server_config_t *cfg) {
    auth_bruteforce_init();
    audit_init();

    sock_t listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == INVALID_SOCK) {
        fprintf(stderr, "[错误] 无法创建监听套接字\n");
        return -1;
    }

    int opt = 1;
#ifdef _WIN32
    /* On Windows use SO_EXCLUSIVEADDRUSE or omit SO_REUSEADDR so port conflicts are caught cleanly */
    setsockopt(listen_fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt));
#else
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)cfg->port);
    if (inet_pton(AF_INET, cfg->bind_addr, &addr.sin_addr) != 1) {
        fprintf(stderr, "[错误] 无效的监听 IP 地址: %s\n", cfg->bind_addr);
        sock_close(listen_fd);
        return -1;
    }

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "[错误] 无法绑定 %s:%d（端口可能已被占用）\n", cfg->bind_addr, cfg->port);
        sock_close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, 64) != 0) {
        fprintf(stderr, "[错误] listen() 失败\n");
        sock_close(listen_fd);
        return -1;
    }

    printf("============================================================\n");
    printf("  %s 已启动!\n", cfg->title);
    printf("  本地访问地址   : http://%s:%d\n", cfg->bind_addr, cfg->port);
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
        struct sockaddr_in caddr;
#ifdef _WIN32
        int clen = sizeof(caddr);
#else
        socklen_t clen = sizeof(caddr);
#endif
        sock_t client = accept(listen_fd, (struct sockaddr *)&caddr, &clen);
        if (client == INVALID_SOCK) {
            continue;
        }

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
        snprintf(w->peer_ip, sizeof(w->peer_ip), "%s", peer_ip);

        if (cffs_thread_detach_spawn(client_worker_fn, w) != 0) {
            free(w);
            sock_close(client);
        }
    }

    sock_close(listen_fd);
    return 0;
}
