#include "config.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_init_defaults(server_config_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->bind_addr, sizeof(cfg->bind_addr), "127.0.0.1");
    cfg->port = 8080;
    snprintf(cfg->title, sizeof(cfg->title), "私有文件中心");
    snprintf(cfg->username, sizeof(cfg->username), "admin");
    snprintf(cfg->password, sizeof(cfg->password), "admin123456");
    cfg->delete_password[0] = '\0';
    cfg->power_password[0] = '\0';
    cfg->allow_upload = true;
    cfg->allow_download = true;
    cfg->allow_mkdir = true;
    cfg->allow_delete = false;
    cfg->allow_web_mount = true;
    cfg->allow_power_control = false;
    cfg->enable_audit_log = true;
    cfg->enable_trash = true;
    cfg->trash_retention_days = 30;
    cfg->enable_https = false;
    cfg->https_port = 8443;
    cfg->https_cert[0] = '\0';
    cfg->https_key[0] = '\0';
    cfg->start_with_windows = true;
    cfg->hide_on_startup = true;
    cfg->show_tray_icon = true;
    cfg->enable_hotkey = true;
    cfg->hotkey_modifiers = 0x0001 | 0x0002; /* MOD_ALT | MOD_CONTROL */
    cfg->hotkey_vk = 'F';
    /* Default guest account: browse-only and NOT activated. */
    snprintf(cfg->accounts[0].username, sizeof(cfg->accounts[0].username), "guest");
    cfg->accounts[0].password[0] = '\0';
    cfg->accounts[0].perms = 0;
    cfg->accounts[0].active = false;
    cfg->account_count = 1;
    cffs_mutex_init(&cfg->lock);
}

void config_destroy(server_config_t *cfg) {
    if (!cfg) return;
    cffs_mutex_destroy(&cfg->lock);
}

static bool parse_bool(const char *v) {
    if (!v) return false;
    return (strcmp(v, "1") == 0 ||
            strcmp(v, "true") == 0 ||
            strcmp(v, "TRUE") == 0 ||
            strcmp(v, "yes") == 0 ||
            strcmp(v, "on") == 0);
}

/* Permission word list ("download+upload") <-> ACCT_P_* bits. "browse" is
 * accepted but means no extra bits (browsing is always granted). */
static unsigned parse_account_perms(const char *s) {
    unsigned perms = 0;
    if (!s) return 0;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", s);
    for (char *tok = strtok(buf, "+| \t"); tok; tok = strtok(NULL, "+| \t")) {
        if (strcmp(tok, "download") == 0) perms |= ACCT_P_DOWNLOAD;
        else if (strcmp(tok, "upload") == 0) perms |= ACCT_P_UPLOAD;
        else if (strcmp(tok, "mkdir") == 0) perms |= ACCT_P_MKDIR;
        else if (strcmp(tok, "delete") == 0) perms |= ACCT_P_DELETE;
        else if (strcmp(tok, "power") == 0) perms |= ACCT_P_POWER;
        else if (strcmp(tok, "all") == 0) perms |= ACCT_P_ALL;
        /* "browse" and unknown words: ignored */
    }
    return perms;
}

static void format_account_perms(unsigned perms, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if ((perms & ACCT_P_ALL) == 0) {
        snprintf(out, out_sz, "browse");
        return;
    }
    size_t len = 0;
    const struct { unsigned bit; const char *name; } words[] = {
        { ACCT_P_DOWNLOAD, "download" }, { ACCT_P_UPLOAD, "upload" },
        { ACCT_P_MKDIR, "mkdir" }, { ACCT_P_DELETE, "delete" },
        { ACCT_P_POWER, "power" },
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (!(perms & words[i].bit)) continue;
        int n = snprintf(out + len, (len < out_sz) ? out_sz - len : 0,
                         "%s%s", (len > 0) ? "+" : "", words[i].name);
        if (n > 0) len += (size_t)n;
    }
}

/* Value format: password,perms,active (split from the right so the password
 * itself may contain commas). Returns 0 on success. */
static int parse_account_value(server_config_t *cfg, const char *name, const char *val) {
    if (!cfg || !name || !val) return -1;
    if (cfg->account_count >= CFFS_MAX_ACCOUNTS) return -1;
    if (name[0] == '\0' || strlen(name) >= sizeof(cfg->accounts[0].username)) return -1;
    if (strcmp(name, cfg->username) == 0) return -1; /* must not shadow main */
    for (int i = 0; i < cfg->account_count; i++) {
        if (strcmp(cfg->accounts[i].username, name) == 0) return -1; /* dup */
    }
    const char *last = strrchr(val, ',');
    if (!last || last[1] == '\0') return -1;
    bool active = parse_bool(str_trim((char *)last + 1));
    size_t head_len = (size_t)(last - val);
    if (head_len >= 512) return -1;
    char head[512];
    memcpy(head, val, head_len);
    head[head_len] = '\0';
    const char *mid = strrchr(head, ',');
    if (!mid) return -1;
    unsigned perms = parse_account_perms(str_trim((char *)mid + 1));
    /* Password = everything before the perms field (may be empty). */
    size_t pass_len = (size_t)(mid - head);
    while (pass_len > 0 && (head[pass_len - 1] == ' ' || head[pass_len - 1] == '\t')) pass_len--;
    if (pass_len >= sizeof(cfg->accounts[0].password)) return -1;

    account_entry_t *a = &cfg->accounts[cfg->account_count++];
    snprintf(a->username, sizeof(a->username), "%s", name);
    memcpy(a->password, pass_len ? head : "", pass_len);
    a->password[pass_len] = '\0';
    a->perms = perms;
    a->active = active;
    return 0;
}

static int add_mount_unlocked(server_config_t *cfg, const char *name, const char *dir_path,
                              bool require_exists, char *err_buf, size_t err_sz) {
    if (!is_valid_single_name(name)) {
        if (err_buf) snprintf(err_buf, err_sz, "目录别名不合法（不能包含 / \\ : * ? 等特殊符号）");
        return -1;
    }
    if (!dir_path || *dir_path == '\0') {
        if (err_buf) snprintf(err_buf, err_sz, "物理目录路径不能为空");
        return -1;
    }

    if (require_exists) {
        fs_info_t st;
        if (fs_stat_utf8(dir_path, &st) != 0 || !st.exists || !st.is_dir) {
            if (err_buf) snprintf(err_buf, err_sz, "目标路径不存在或不是文件夹: %s", dir_path);
            return -1;
        }
    }

    char canon[CFFS_MAX_PATH];
    if (fs_canonicalize_utf8(dir_path, canon, sizeof(canon)) != 0) {
        if (require_exists) {
            if (err_buf) snprintf(err_buf, err_sz, "无法解析规范路径: %s", dir_path);
            return -1;
        }
        snprintf(canon, sizeof(canon), "%s", dir_path);
    }

    /* Update existing mount if alias matches */
    for (int i = 0; i < cfg->mount_count; i++) {
        if (strcmp(cfg->mounts[i].name, name) == 0) {
            snprintf(cfg->mounts[i].raw_path, sizeof(cfg->mounts[i].raw_path), "%s", dir_path);
            snprintf(cfg->mounts[i].real_root, sizeof(cfg->mounts[i].real_root), "%s", canon);
            return 0;
        }
    }

    if (cfg->mount_count >= CFFS_MAX_MOUNTS) {
        if (err_buf) snprintf(err_buf, err_sz, "挂载目录数量已达上限 (%d)", CFFS_MAX_MOUNTS);
        return -1;
    }

    mount_entry_t *m = &cfg->mounts[cfg->mount_count++];
    snprintf(m->name, sizeof(m->name), "%s", name);
    snprintf(m->raw_path, sizeof(m->raw_path), "%s", dir_path);
    snprintf(m->real_root, sizeof(m->real_root), "%s", canon);
    return 0;
}

int config_add_mount(server_config_t *cfg, const char *name, const char *dir_path, char *err_buf, size_t err_sz) {
    cffs_mutex_lock(&cfg->lock);
    int rc = add_mount_unlocked(cfg, name, dir_path, true, err_buf, err_sz);
    cffs_mutex_unlock(&cfg->lock);
    return rc;
}

int config_remove_mount(server_config_t *cfg, const char *name) {
    cffs_mutex_lock(&cfg->lock);
    int found = -1;
    for (int i = 0; i < cfg->mount_count; i++) {
        if (strcmp(cfg->mounts[i].name, name) == 0) {
            found = i;
            break;
        }
    }
    if (found >= 0) {
        for (int i = found; i + 1 < cfg->mount_count; i++) {
            cfg->mounts[i] = cfg->mounts[i + 1];
        }
        cfg->mount_count--;
    }
    cffs_mutex_unlock(&cfg->lock);
    return (found >= 0) ? 0 : -1;
}

int config_save(server_config_t *cfg) {
    if (!cfg || cfg->config_file[0] == '\0') return -1;
    cffs_mutex_lock(&cfg->lock);

    FILE *fp = fs_fopen_utf8(cfg->config_file, "wb");
    if (!fp) {
        cffs_mutex_unlock(&cfg->lock);
        return -1;
    }

    fprintf(fp,
        "# ============================================================\n"
        "# Cloudflare Tunnel 轻量私有文件服务配置文件 (UTF-8 编码)\n"
        "# Cloudflare 路由填写: 类型 HTTP -> URL %s:%d\n"
        "# ============================================================\n\n"
        "[server]\n"
        "# 监听地址 (搭配本机 cloudflared 强烈建议保持 127.0.0.1，安全免防火墙弹窗)\n"
        "bind = %s\n"
        "port = %d\n"
        "title = %s\n\n"
        "# 访问账号与密码 (强烈建议修改默认密码！若 password 留空则不设密码)\n"
        "username = %s\n"
        "password = %s\n"
        "# 删除密码：留空表示不启用；设置后将开启删除功能，但每次删除都必须输入该密码\n"
        "delete_password = %s\n"
        "# 关机密码：留空表示不启用；设置后关机/重启都必须输入该密码\n"
        "power_password = %s\n\n"
        "# 功能开关 (1 = 开启, 0 = 关闭)\n"
        "allow_upload = %d\n"
        "allow_download = %d\n"
        "# allow_mkdir 同时控制新建目录和移除空目录\n"
        "allow_mkdir = %d\n"
        "# allow_delete 仅控制删除文件\n"
        "allow_delete = %d\n"
        "allow_web_mount = %d\n"
        "# 远程关机/重启属于高风险功能，默认关闭\n"
        "allow_power_control = %d\n"
        "# 操作审计日志：记录登录失败、上传、新建、删除、关机、挂载变更等到 audit.log\n"
        "enable_audit_log = %d\n"
        "# 回收站：删除先移入各挂载根目录的 .cffs_trash，可在网页回收站页还原/彻底删除\n"
        "enable_trash = %d\n"
        "# 回收站保留天数：启动时自动清空超过该天数的条目，0 = 永久保留\n"
        "trash_retention_days = %d\n"
        "# 局域网 HTTPS：需要编译时链接 OpenSSL，并准备 PEM 证书与私钥\n"
        "enable_https = %d\n"
        "https_port = %d\n"
        "https_cert = %s\n"
        "https_key = %s\n\n"
        "[app]\n"
        "# Windows UI: 开机启动与显示/隐藏窗口的全局快捷键\n"
        "start_with_windows = %d\n"
        "hide_on_startup = %d\n"
        "show_tray_icon = %d\n"
        "enable_hotkey = %d\n"
        "hotkey_modifiers = %d\n"
        "hotkey_vk = %d\n\n"
        "[mounts]\n"
        "# 格式: 显示名称 = 本地磁盘或文件夹路径 (支持添加多个盘或任意子目录)\n",
        cfg->bind_addr, cfg->port,
        cfg->bind_addr,
        cfg->port,
        cfg->title,
        cfg->username,
        cfg->password,
        cfg->delete_password,
        cfg->power_password,
        cfg->allow_upload ? 1 : 0,
        cfg->allow_download ? 1 : 0,
        cfg->allow_mkdir ? 1 : 0,
        cfg->allow_delete ? 1 : 0,
        cfg->allow_web_mount ? 1 : 0,
        cfg->allow_power_control ? 1 : 0,
        cfg->enable_audit_log ? 1 : 0,
        cfg->enable_trash ? 1 : 0,
        cfg->trash_retention_days,
        cfg->enable_https ? 1 : 0,
        cfg->https_port,
        cfg->https_cert,
        cfg->https_key,
        cfg->start_with_windows ? 1 : 0,
        cfg->hide_on_startup ? 1 : 0,
        cfg->show_tray_icon ? 1 : 0,
        cfg->enable_hotkey ? 1 : 0,
        cfg->hotkey_modifiers,
        cfg->hotkey_vk
    );

    for (int i = 0; i < cfg->mount_count; i++) {
        fprintf(fp, "%s = %s\n", cfg->mounts[i].name, cfg->mounts[i].raw_path);
    }

    fprintf(fp, "\n[accounts]\n");
    fprintf(fp, "# 格式: 用户名 = 密码,权限,激活(1/0)；权限用+连接: download upload mkdir delete power all，browse 表示仅浏览\n");
    fprintf(fp, "# 未激活或密码为空的账号无法登录；主账号不受本节限制\n");
    for (int i = 0; i < cfg->account_count; i++) {
        char perms[128];
        format_account_perms(cfg->accounts[i].perms, perms, sizeof(perms));
        fprintf(fp, "%s = %s,%s,%d\n", cfg->accounts[i].username,
                cfg->accounts[i].password, perms,
                cfg->accounts[i].active ? 1 : 0);
    }

    fclose(fp);
    cffs_mutex_unlock(&cfg->lock);
    return 0;
}

static void populate_initial_mounts(server_config_t *cfg) {
#ifdef _WIN32
    /* Auto-detect existing Windows drive letters on first run */
    const char *candidates[] = { "C", "D", "E", "F", "Y" };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        char root[8];
        char alias[32];
        snprintf(root, sizeof(root), "%s:\\", candidates[i]);
        fs_info_t st;
        if (fs_stat_utf8(root, &st) == 0 && st.exists && st.is_dir) {
            snprintf(alias, sizeof(alias), "%s盘", candidates[i]);
            add_mount_unlocked(cfg, alias, root, false, NULL, 0);
        }
    }
#else
    char cwd[CFFS_MAX_PATH];
    if (platform_get_exe_dir(cwd, sizeof(cwd)) == 0) {
        add_mount_unlocked(cfg, "默认目录", cwd, false, NULL, 0);
    }
#endif
}

int config_load_or_create(server_config_t *cfg, const char *path) {
    snprintf(cfg->config_file, sizeof(cfg->config_file), "%s", path);

    FILE *fp = fs_fopen_utf8(path, "rb");
    if (!fp) {
        populate_initial_mounts(cfg);
        return config_save(cfg);
    }

    char section[64] = "server";
    bool accounts_seen = false;
    char line[2560];
    while (fgets(line, sizeof(line), fp) != NULL) {
        char *s = str_trim(line);
        if (*s == '\0' || *s == '#' || *s == ';') continue;

        if (*s == '[') {
            char *end = strchr(s, ']');
            if (end) {
                *end = '\0';
                char *sec = str_trim(s + 1);
                snprintf(section, sizeof(section), "%s", sec);
                /* The file defines accounts (even if empty): drop the
                 * built-in guest default so deletions persist. */
                if (strcmp(section, "accounts") == 0 && !accounts_seen) {
                    cfg->account_count = 0;
                    accounts_seen = true;
                }
            }
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = str_trim(s);
        char *val = str_trim(eq + 1);
        if (*key == '\0') continue;

        if (strcmp(section, "server") == 0) {
            if (strcmp(key, "bind") == 0) {
                snprintf(cfg->bind_addr, sizeof(cfg->bind_addr), "%s", val);
            } else if (strcmp(key, "port") == 0) {
                int p = atoi(val);
                if (p > 0 && p <= 65535) cfg->port = p;
            } else if (strcmp(key, "title") == 0) {
                snprintf(cfg->title, sizeof(cfg->title), "%s", val);
            } else if (strcmp(key, "username") == 0) {
                snprintf(cfg->username, sizeof(cfg->username), "%s", val);
            } else if (strcmp(key, "password") == 0) {
                snprintf(cfg->password, sizeof(cfg->password), "%s", val);
            } else if (strcmp(key, "delete_password") == 0) {
                snprintf(cfg->delete_password, sizeof(cfg->delete_password), "%s", val);
            } else if (strcmp(key, "power_password") == 0) {
                snprintf(cfg->power_password, sizeof(cfg->power_password), "%s", val);
            } else if (strcmp(key, "allow_upload") == 0) {
                cfg->allow_upload = parse_bool(val);
            } else if (strcmp(key, "allow_download") == 0) {
                cfg->allow_download = parse_bool(val);
            } else if (strcmp(key, "allow_mkdir") == 0) {
                cfg->allow_mkdir = parse_bool(val);
            } else if (strcmp(key, "allow_delete") == 0) {
                cfg->allow_delete = parse_bool(val);
            } else if (strcmp(key, "allow_web_mount") == 0) {
                cfg->allow_web_mount = parse_bool(val);
            } else if (strcmp(key, "allow_power_control") == 0) {
                cfg->allow_power_control = parse_bool(val);
            } else if (strcmp(key, "enable_audit_log") == 0) {
                cfg->enable_audit_log = parse_bool(val);
            } else if (strcmp(key, "enable_trash") == 0) {
                cfg->enable_trash = parse_bool(val);
            } else if (strcmp(key, "enable_https") == 0) {
                cfg->enable_https = parse_bool(val);
            } else if (strcmp(key, "https_port") == 0) {
                int p = atoi(val);
                if (p > 0 && p <= 65535) cfg->https_port = p;
            } else if (strcmp(key, "https_cert") == 0) {
                snprintf(cfg->https_cert, sizeof(cfg->https_cert), "%s", val);
            } else if (strcmp(key, "https_key") == 0) {
                snprintf(cfg->https_key, sizeof(cfg->https_key), "%s", val);
            } else if (strcmp(key, "trash_retention_days") == 0) {
                int days = atoi(val);
                if (days >= 0 && days <= 36500) cfg->trash_retention_days = days;
            }
        } else if (strcmp(section, "app") == 0) {
            if (strcmp(key, "start_with_windows") == 0) {
                cfg->start_with_windows = parse_bool(val);
            } else if (strcmp(key, "hide_on_startup") == 0) {
                cfg->hide_on_startup = parse_bool(val);
            } else if (strcmp(key, "show_tray_icon") == 0) {
                cfg->show_tray_icon = parse_bool(val);
            } else if (strcmp(key, "enable_hotkey") == 0) {
                cfg->enable_hotkey = parse_bool(val);
            } else if (strcmp(key, "hotkey_modifiers") == 0) {
                cfg->hotkey_modifiers = atoi(val);
            } else if (strcmp(key, "hotkey_vk") == 0) {
                int key_code = atoi(val);
                if (key_code > 0 && key_code <= 255) cfg->hotkey_vk = key_code;
            }
        } else if (strcmp(section, "mounts") == 0) {
            add_mount_unlocked(cfg, key, val, false, NULL, 0);
        } else if (strcmp(section, "accounts") == 0) {
            parse_account_value(cfg, key, val);
        }
    }

    fclose(fp);
    return 0;
}
