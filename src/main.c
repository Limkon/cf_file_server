#include "config.h"
#include "platform.h"
#include "server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog) {
    printf("用法: %s [选项]\n\n", prog);
    printf("选项:\n");
    printf("  -c <路径>            指定配置文件路径 (默认: 程序同目录 config.ini)\n");
    printf("  -p <端口>            覆盖监听端口 (默认: 8080)\n");
    printf("  -b <IP>              覆盖监听地址 (默认: 127.0.0.1)\n");
    printf("  --add <名称>=<路径>  添加访问目录到配置文件 (可多次使用)\n");
    printf("  -h, --help           显示此帮助信息\n");
}

static int app_run(int argc, char **argv) {
    if (platform_init() != 0) {
        fprintf(stderr, "[错误] 平台网络初始化失败\n");
        return 1;
    }

    char cfg_path[CFFS_MAX_PATH] = {0};
    int port_override = 0;
    const char *bind_override = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            platform_cleanup();
            return 0;
        } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            snprintf(cfg_path, sizeof(cfg_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            port_override = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) {
            bind_override = argv[++i];
        } else if (strcmp(argv[i], "--add") == 0 && i + 1 < argc) {
            ++i; /* Handled after config is loaded */
        }
    }

    if (cfg_path[0] == '\0') {
        char exe_dir[CFFS_MAX_PATH - 32];
        if (platform_get_exe_dir(exe_dir, sizeof(exe_dir)) == 0) {
            snprintf(cfg_path, sizeof(cfg_path), "%s%sconfig.ini", exe_dir, PATH_SEP_STR);
        } else {
            snprintf(cfg_path, sizeof(cfg_path), "config.ini");
        }
    }

    server_config_t cfg;
    config_init_defaults(&cfg);
    if (config_load_or_create(&cfg, cfg_path) != 0) {
        fprintf(stderr, "[警告] 无法读写配置文件 %s，将使用内存默认配置运行\n", cfg_path);
    }

    bool modified = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--add") == 0 && i + 1 < argc) {
            const char *spec = argv[++i];
            const char *eq = strchr(spec, '=');
            if (!eq || eq == spec) {
                fprintf(stderr, "[错误] --add 参数格式应为 名称=路径，例如 --add D盘=D:\\\n");
                config_destroy(&cfg);
                platform_cleanup();
                return 1;
            }
            char name[128];
            size_t nlen = (size_t)(eq - spec);
            if (nlen >= sizeof(name)) nlen = sizeof(name) - 1;
            memcpy(name, spec, nlen);
            name[nlen] = '\0';
            const char *dpath = eq + 1;

            char err[256] = {0};
            if (config_add_mount(&cfg, name, dpath, err, sizeof(err)) != 0) {
                fprintf(stderr, "[错误] 添加目录失败: %s\n", err);
                config_destroy(&cfg);
                platform_cleanup();
                return 1;
            }
            printf("[成功] 已添加访问目录: %s => %s\n", name, dpath);
            modified = true;
        }
    }
    if (modified) {
        config_save(&cfg);
    }

    if (port_override > 0 && port_override <= 65535) {
        cfg.port = port_override;
    }
    if (bind_override && *bind_override) {
        snprintf(cfg.bind_addr, sizeof(cfg.bind_addr), "%s", bind_override);
    }

    int rc = server_run_forever(&cfg);
    config_destroy(&cfg);
    platform_cleanup();
    return (rc == 0) ? 0 : 1;
}

#if defined(_WIN32)
#include <shellapi.h>
static int run_with_win_utf8_args(void) {
    int wargc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (!wargv || wargc <= 0) {
        return app_run(0, NULL);
    }
    char **uargv = (char **)calloc((size_t)wargc + 1, sizeof(char *));
    if (!uargv) {
        LocalFree(wargv);
        return 1;
    }
    for (int i = 0; i < wargc; i++) {
        int needed = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        uargv[i] = (char *)malloc((size_t)(needed > 0 ? needed : 1));
        if (uargv[i] && needed > 0) {
            WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, uargv[i], needed, NULL, NULL);
        } else if (uargv[i]) {
            uargv[i][0] = '\0';
        }
    }
    LocalFree(wargv);
    int rc = app_run(wargc, uargv);
    for (int i = 0; i < wargc; i++) free(uargv[i]);
    free(uargv);
    return rc;
}

#if defined(CFFS_WIN_GUI)
#include "win_ui.h"
#include "win_service.h"
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    (void)hInst; (void)hPrev; (void)lpCmd; (void)nShow;
    int service_rc = 0;
    if (win_service_handle_command_line(&service_rc)) return service_rc;
    return win_ui_run();
}
#else
int main(void) {
    return run_with_win_utf8_args();
}
#endif

#else /* POSIX */
int main(int argc, char **argv) {
    return app_run(argc, argv);
}
#endif
