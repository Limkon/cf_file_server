#ifdef _WIN32

#include "win_ui.h"
#include "config.h"
#include "platform.h"
#include "server.h"
#include "resource.h"
#include "win_service.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Uniform layout grid (pixels). Every section uses the same left label
 * column and row pitch so nothing can drift or overlap:
 *   MARGIN      - window content margin
 *   LABEL_X/W   - section captions and field labels
 *   FIELD_X     - first input control
 *   FIELD_W     - single full-width input
 *   ROW         - vertical pitch inside a section (22px control + 4px gap)
 *   SEC_GAP     - gap between two section frames
 * The client area is derived from these (UI_CLIENT_W/H), never hard-coded. */
#define UI_MARGIN      16
#define UI_LABEL_X     UI_MARGIN
#define UI_LABEL_W     78
#define UI_FIELD_X     (UI_LABEL_X + UI_LABEL_W)   /* 94 */
#define UI_FIELD_W     380                        /* ends at 474 */
#define UI_RIGHT       (UI_FIELD_X + UI_FIELD_W)   /* 474 */

/* Compact vertical rhythm: 22px controls on a 26px pitch, 10px between
 * frames and one 20px caption line per frame. */
#define UI_H           22
#define UI_ROW         26
#define UI_SEC_GAP     10
#define UI_CAP         20   /* frame caption band */
#define UI_PAD         6    /* space under the last row of a frame */
#define UI_SEC_H(r)    (UI_CAP + (r) * UI_ROW + UI_PAD)

/* Client area is derived from the content, never hard-coded: frames span
 * UI_MARGIN-8 .. UI_RIGHT+8, so add a matching right margin. */
#define UI_CLIENT_W    (UI_RIGHT + 8 + UI_MARGIN)  /* 498 */
/* Rough starting height only: the real one comes from create_controls(), so a
 * taller font or an extra line can never clip the status bar again. */
/* Accounts window: its own frame width. Chosen so the widest row
 * (密码 176 + gap 10 + 激活该账号 118) ends exactly on the frame's 8px inner
 * padding: 94 + 176 + 10 + 118 = 398 <= 404 - 8. Controls inside a frame
 * therefore get (8 + 404 - 8) - 94 = 310px, never the main window's 380. */
#define UI_ACCT_W      404
#define UI_CLIENT_H    716

/* 兼容极老 SDK：NOTIFYICON_VERSION_4 未定义时兜底 */
#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif

#define APP_CLASS L"CFFileServerWindow"
#define APP_TITLE L"文件服务助手"
#define WM_TRAY (WM_APP + 1)
#define WM_CFFS_SHOWME (WM_APP + 2)
#define HOTKEY_ID 100
#define TRAY_ID 101
#define ID_SAVE 200
#define ID_BROWSER 201
#define ID_CONFIG 202
#define ID_HIDE 203
#define ID_EXIT 204
#define ID_SHOW 205
#define ID_QUIT 206
#define ID_BIND 300
#define ID_PORT 301
#define ID_TITLE 302
#define ID_USER 303
#define ID_PASS 304
#define ID_UPLOAD 305
#define ID_MKDIR 306
#define ID_DELETE 307
#define ID_STARTUP 309
#define ID_HOTKEY_ENABLE 310
#define ID_HOTKEY_CAPTURE 311
#define ID_STATUS 315
#define ID_TRAY 316
#define ID_POWER 317
#define ID_SERVICE_STATUS 318
#define ID_SERVICE_INSTALL 319
#define ID_SERVICE_REMOVE 320
#define ID_SERVICE_RESTART 335
#define ID_DOWNLOAD 321
#define ID_HIDE_ON_STARTUP 322
#define ID_DELPASS 323
#define ID_POWERPASS 324
#define ID_AUDIT 325
#define ID_ACCOUNTS 326
#define ID_TRASH 327
#define ID_TRASH_DAYS 328
#define ID_HTTPS 329
#define ID_HTTPS_PORT 330
#define ID_HTTPS_CERT 331
#define ID_HTTPS_KEY 332
#define ID_HTTPS_CERT_BROWSE 333
#define ID_HTTPS_KEY_BROWSE 334
/* 账号管理独立窗口控件（仅在该窗口内使用） */
#define ID_ACCT_LIST 401
#define ID_ACCT_NAME 402
#define ID_ACCT_PASS 403
#define ID_ACCT_P_DOWNLOAD 404
#define ID_ACCT_P_UPLOAD 405
#define ID_ACCT_P_MKDIR 406
#define ID_ACCT_P_DELETE 407
#define ID_ACCT_P_POWER 408
#define ID_ACCT_ACTIVE 409
#define ID_ACCT_SAVE 410
#define ID_ACCT_DELETE 411
#define ID_ACCT_CLOSE 412

static server_config_t g_cfg;
static HWND g_hwnd;
static HWND g_acct_hwnd; /* 账号管理独立窗口（未打开时为 NULL） */
static NOTIFYICONDATAW g_tray;
static HANDLE g_instance_mutex;
static HFONT g_app_font;
static bool g_tray_added;
static bool g_server_owned_by_service;
static bool g_hotkey_capturing;
static bool g_hotkey_registered;

static BOOL CALLBACK set_child_font(HWND child, LPARAM font) {
    SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
    return TRUE;
}

/* Create the font once. Kept separate from applying it: the layout code needs
 * the real metrics while it sizes text boxes, i.e. before any child exists to
 * receive WM_SETFONT. */
static void ensure_app_font(void) {
    if (g_app_font) return;
    LOGFONTW lf = {0};
    lf.lfHeight = -14;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    g_app_font = CreateFontIndirectW(&lf);
    if (!g_app_font) g_app_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
}

static void apply_system_font(void) {
    ensure_app_font();
    SendMessageW(g_hwnd, WM_SETFONT, (WPARAM)g_app_font, TRUE);
    EnumChildWindows(g_hwnd, set_child_font, (LPARAM)g_app_font);
}

/* Real line height of the app font. Multi-line STATIC boxes used to be sized
 * with hard-coded numbers (56 for three lines), which clipped the last line as
 * soon as the applied font was taller than the default one. Measuring keeps
 * the text fully visible without freezing a too-generous height. */
static int ui_line_height(int fallback) {
    HDC hdc = GetDC(g_hwnd);
    if (!hdc) return fallback;
    HGDIOBJ old = g_app_font ? SelectObject(hdc, g_app_font) : NULL;
    TEXTMETRICW tm;
    int h = fallback;
    if (GetTextMetricsW(hdc, &tm))
        h = (int)tm.tmHeight + (int)tm.tmExternalLeading;
    if (old) SelectObject(hdc, old);
    ReleaseDC(g_hwnd, hdc);
    return h > 0 ? h : fallback;
}

/* Height for a STATIC holding `lines` explicit \r\n lines (1px spare each). */
#define UI_TEXT_H(lines) (ui_line_height(20) * (lines) + 4)

static void utf8_to_wide(const char *src, wchar_t *dst, int cap) {
    if (!src || MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0) dst[0] = L'\0';
}

static void wide_to_utf8(const wchar_t *src, char *dst, int cap) {
    if (!src || WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, cap, NULL, NULL) <= 0) dst[0] = '\0';
}

static void set_text(int id, const char *value) {
    wchar_t text[2048];
    utf8_to_wide(value, text, (int)(sizeof(text) / sizeof(text[0])));
    SetDlgItemTextW(g_hwnd, id, text);
}

static void get_text(int id, char *out, int cap) {
    wchar_t text[2048];
    GetDlgItemTextW(g_hwnd, id, text, (int)(sizeof(text) / sizeof(text[0])));
    wide_to_utf8(text, out, cap);
}

static int startup_set(bool enabled) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return -1;
    LONG rc;
    if (enabled) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t command[MAX_PATH + 32];
        swprintf(command, MAX_PATH + 32, L"\"%ls\" --startup", exe);
        rc = RegSetValueExW(key, L"CFFileServer", 0, REG_SZ, (const BYTE *)command,
                            (DWORD)((wcslen(command) + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(key, L"CFFileServer");
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS ? 0 : -1;
}

/* ---- 全局唤出快捷键（录制式设置，参考 Shutdwon 实现） ----
 * 界面一行：启用勾选 + 组合显示按钮，点击按钮后直接在键盘上按下新组合。 */

static bool is_hotkey_modifier_key(WPARAM vk) {
    switch (vk) {
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return true;
        default:
            return false;
    }
}

/* 从键盘消息解析主键码（排除纯修饰键与 Esc），不可用返回 0。 */
static UINT hotkey_vk_from_key(WPARAM vk) {
    if (is_hotkey_modifier_key(vk)) return 0;
    if (vk == VK_ESCAPE) return 0; /* Esc 保留给“取消录制” */
    if (vk > 0xFF) return 0;
    return (UINT)vk;
}

/* 组合格式化为可读文本，如 "Ctrl+Alt+F"、"Win+Shift+F5"。 */
static void format_hotkey_text(UINT modifiers, UINT vk, wchar_t *buf, int cap) {
    if (!buf || cap <= 0) return;
    /* 修饰键顺序固定为 Win/Ctrl/Alt/Shift，与 Windows 自身写法一致。 */
    wchar_t mods[32] = L"";
    if (modifiers & MOD_WIN) wcscat(mods, L"Win+");
    if (modifiers & MOD_CONTROL) wcscat(mods, L"Ctrl+");
    if (modifiers & MOD_ALT) wcscat(mods, L"Alt+");
    if (modifiers & MOD_SHIFT) wcscat(mods, L"Shift+");

    wchar_t key[64] = L"";
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        key[0] = (wchar_t)vk;
        key[1] = L'\0';
    } else if (vk >= (UINT)VK_F1 && vk <= (UINT)VK_F24) {
        swprintf(key, 64, L"F%u", vk - (UINT)VK_F1 + 1);
    } else if (vk >= (UINT)VK_NUMPAD0 && vk <= (UINT)VK_NUMPAD9) {
        swprintf(key, 64, L"Num%u", vk - (UINT)VK_NUMPAD0);
    } else {
        /* 其余按键用扫描码换本地化名称（方向键、Home/End 等）。 */
        UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        LONG lparam = (LONG)(scan << 16);
        switch (vk) {
            case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
            case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_RIGHT:
            case VK_UP: case VK_DOWN: case VK_DIVIDE: case VK_NUMLOCK:
                lparam |= (1L << 24); /* 扩展位，否则会取到小键盘键名 */
                break;
            default:
                break;
        }
        if (GetKeyNameTextW(lparam, key, 64) == 0) {
            swprintf(key, 64, L"0x%02X", vk);
        }
    }
    swprintf(buf, cap, L"%ls%ls", mods, key);
}

static void unregister_app_hotkey(void) {
    if (g_hotkey_registered) {
        UnregisterHotKey(g_hwnd, HOTKEY_ID);
        g_hotkey_registered = false;
    }
}

/* 按当前配置注册/重注册。返回 true 表示处于期望状态。 */
static bool apply_hotkey_from_cfg(void) {
    unregister_app_hotkey();
    if (!g_cfg.enable_hotkey) return true;

    UINT mods = (UINT)g_cfg.hotkey_modifiers & (MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN);
    UINT vk = (UINT)g_cfg.hotkey_vk;
    /* 没有修饰键的热键会吞掉普通按键，拒绝注册。 */
    if (mods == 0 || vk == 0) return false;
    if (!RegisterHotKey(g_hwnd, HOTKEY_ID, mods | MOD_NOREPEAT, vk)) return false;
    g_hotkey_registered = true;
    return true;
}

static void show_hotkey_register_failure(void) {
    wchar_t combo[64];
    wchar_t msg[256];
    format_hotkey_text((UINT)g_cfg.hotkey_modifiers, (UINT)g_cfg.hotkey_vk, combo, 64);
    swprintf(msg, 256, L"热键 %ls 注册失败，可能已被其他程序占用。\n可在设置里换一个组合，或关闭热键。", combo);
    MessageBoxW(g_hwnd, msg, L"热键", MB_OK | MB_ICONWARNING | MB_TOPMOST);
}

/* 刷新热键行控件：启用勾选 + 组合文本（录制中显示提示，未启用时禁用按钮）。 */
static void refresh_hotkey_controls(void) {
    if (!g_hwnd) return;
    CheckDlgButton(g_hwnd, ID_HOTKEY_ENABLE, g_cfg.enable_hotkey ? BST_CHECKED : BST_UNCHECKED);
    if (g_hotkey_capturing) {
        SetDlgItemTextW(g_hwnd, ID_HOTKEY_CAPTURE, L"请按下新组合(Esc取消)");
        EnableWindow(GetDlgItem(g_hwnd, ID_HOTKEY_CAPTURE), TRUE);
    } else if (g_cfg.enable_hotkey) {
        wchar_t combo[64];
        format_hotkey_text((UINT)g_cfg.hotkey_modifiers, (UINT)g_cfg.hotkey_vk, combo, 64);
        SetDlgItemTextW(g_hwnd, ID_HOTKEY_CAPTURE, combo);
        EnableWindow(GetDlgItem(g_hwnd, ID_HOTKEY_CAPTURE), TRUE);
    } else {
        SetDlgItemTextW(g_hwnd, ID_HOTKEY_CAPTURE, L"未启用");
        EnableWindow(GetDlgItem(g_hwnd, ID_HOTKEY_CAPTURE), FALSE);
    }
}

static void show_window(void) {
    ShowWindow(g_hwnd, SW_SHOW);
    ShowWindow(g_hwnd, SW_RESTORE);
    SetForegroundWindow(g_hwnd);
}

static void remove_tray(void) {
    if (g_tray_added) {
        Shell_NotifyIconW(NIM_DELETE, &g_tray);
        g_tray_added = false;
    }
}

static void add_tray(void) {
    if (g_tray_added || !g_cfg.show_tray_icon) return;
    memset(&g_tray, 0, sizeof(g_tray));
    g_tray.cbSize = sizeof(g_tray);
    g_tray.hWnd = g_hwnd;
    g_tray.uID = TRAY_ID;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAY;
    g_tray.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_APPICON));
    wcscpy(g_tray.szTip, L"文件服务助手");
    /* 清理可能残留的幽灵图标（异常退出时） */
    Shell_NotifyIconW(NIM_DELETE, &g_tray);
    if (Shell_NotifyIconW(NIM_ADD, &g_tray)) {
        /* 启用 v4 行为，确保单击/双击等鼠标消息回调正常 */
        g_tray.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &g_tray);
        g_tray_added = true;
    } else {
        g_tray_added = false;
    }
}

static void open_browser(void) {
    wchar_t url[256];
    swprintf(url, 256, L"http://%hs:%d", g_cfg.bind_addr, g_cfg.port);
    ShellExecuteW(g_hwnd, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

static void open_config(void) {
    wchar_t path[CFFS_MAX_PATH];
    utf8_to_wide(g_cfg.config_file, path, CFFS_MAX_PATH);
    ShellExecuteW(g_hwnd, L"open", L"notepad.exe", path, NULL, SW_SHOWNORMAL);
}

static void confirm_and_exit(void) {
    const wchar_t *msg = g_server_owned_by_service
        ? L"桌面程序仅提供配置管理，Windows 服务将继续运行。\n确定退出桌面程序吗？"
        : L"退出后文件服务将停止，远程设备将无法访问。\n确定退出程序吗？";
    if (MessageBoxW(g_hwnd, msg, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    DestroyWindow(g_hwnd);
}

static bool restart_service_now(bool quiet_success);
static void update_service_status(void);
static void update_status_text(void);

static void save_settings(void) {
    /* Capture the binding before the edit controls overwrite it: only a change
     * of bind/port needs the running service to be restarted. */
    char old_bind[64];
    int old_port = g_cfg.port;
    snprintf(old_bind, sizeof(old_bind), "%s", g_cfg.bind_addr);

    char port_text[32];
    get_text(ID_BIND, g_cfg.bind_addr, sizeof(g_cfg.bind_addr));
    get_text(ID_PORT, port_text, sizeof(port_text));
    int port = atoi(port_text);
    if (port < 1 || port > 65535) {
        MessageBoxW(g_hwnd, L"端口必须在 1 到 65535 之间。", APP_TITLE, MB_ICONERROR);
        return;
    }
    g_cfg.port = port;
    get_text(ID_TITLE, g_cfg.title, sizeof(g_cfg.title));
    get_text(ID_USER, g_cfg.username, sizeof(g_cfg.username));
    get_text(ID_PASS, g_cfg.password, sizeof(g_cfg.password));
    get_text(ID_DELPASS, g_cfg.delete_password, sizeof(g_cfg.delete_password));
    get_text(ID_POWERPASS, g_cfg.power_password, sizeof(g_cfg.power_password));
    g_cfg.allow_upload = IsDlgButtonChecked(g_hwnd, ID_UPLOAD) == BST_CHECKED;
    g_cfg.allow_download = IsDlgButtonChecked(g_hwnd, ID_DOWNLOAD) == BST_CHECKED;
    g_cfg.allow_mkdir = IsDlgButtonChecked(g_hwnd, ID_MKDIR) == BST_CHECKED;
    g_cfg.allow_delete = IsDlgButtonChecked(g_hwnd, ID_DELETE) == BST_CHECKED;
    g_cfg.allow_power_control = IsDlgButtonChecked(g_hwnd, ID_POWER) == BST_CHECKED;
    g_cfg.enable_audit_log = IsDlgButtonChecked(g_hwnd, ID_AUDIT) == BST_CHECKED;
    g_cfg.enable_trash = IsDlgButtonChecked(g_hwnd, ID_TRASH) == BST_CHECKED;
    g_cfg.enable_https = IsDlgButtonChecked(g_hwnd, ID_HTTPS) == BST_CHECKED;
    {
        char hp[32];
        get_text(ID_HTTPS_PORT, hp, sizeof(hp));
        int v = atoi(hp);
        if (v > 0 && v <= 65535) g_cfg.https_port = v;
        get_text(ID_HTTPS_CERT, g_cfg.https_cert, sizeof(g_cfg.https_cert));
        get_text(ID_HTTPS_KEY, g_cfg.https_key, sizeof(g_cfg.https_key));
    }
    {
        char days_text[32];
        get_text(ID_TRASH_DAYS, days_text, sizeof(days_text));
        int days = atoi(days_text);
        g_cfg.trash_retention_days = days < 0 ? 0 : (days > 36500 ? 36500 : days);
    }
    g_cfg.start_with_windows = IsDlgButtonChecked(g_hwnd, ID_STARTUP) == BST_CHECKED;
    g_cfg.hide_on_startup = IsDlgButtonChecked(g_hwnd, ID_HIDE_ON_STARTUP) == BST_CHECKED;
    g_cfg.show_tray_icon = IsDlgButtonChecked(g_hwnd, ID_TRAY) == BST_CHECKED;
    g_cfg.enable_hotkey = IsDlgButtonChecked(g_hwnd, ID_HOTKEY_ENABLE) == BST_CHECKED;

    if (!apply_hotkey_from_cfg() && g_cfg.enable_hotkey) {
        show_hotkey_register_failure();
    }
    if (config_save(&g_cfg) != 0 || startup_set(g_cfg.start_with_windows) != 0) {
        MessageBoxW(g_hwnd, L"保存失败，请检查配置文件或注册表权限。", APP_TITLE, MB_ICONERROR);
        return;
    }
    if (g_cfg.show_tray_icon) add_tray(); else remove_tray();

    /* "下次启动时生效" was a dead end for service users: the desktop window
     * never listens, so nothing they did in this window could ever take
     * effect. Apply it now instead. */
    bool rebind = (strcmp(old_bind, g_cfg.bind_addr) != 0) || (old_port != g_cfg.port);
    if (rebind && win_service_is_running()) {
        if (restart_service_now(true)) {
            MessageBoxW(g_hwnd, L"设置已保存，服务已重启，新的监听地址/端口已生效。",
                        L"提示", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        }
        /* A failed restart already reported itself with the manual fallback. */
        return;
    }
    MessageBoxW(g_hwnd,
                rebind ? L"设置已保存！监听地址/端口将在下次启动时生效。"
                       : L"设置已保存并应用！",
                L"提示", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
}

static void update_service_status(void) {
    if (!g_hwnd) return;
    const wchar_t *text = win_service_is_running() ? L"运行中（服务优先）" :
                          win_service_is_installed() ? L"已安装" : L"未安装";
    SetDlgItemTextW(g_hwnd, ID_SERVICE_STATUS, text);
}

/* 状态栏第三行按热键实际状态动态生成，避免写死组合误导用户。 */
static void update_status_text(void) {
    if (!g_hwnd) return;
    wchar_t status[256];
    if (g_cfg.enable_hotkey && g_hotkey_registered) {
        wchar_t combo[64];
        format_hotkey_text((UINT)g_cfg.hotkey_modifiers, (UINT)g_cfg.hotkey_vk, combo, 64);
        swprintf(status, 256,
            g_server_owned_by_service
            ? L"服务状态：Windows 服务正在运行\r\n桌面程序：仅提供配置管理，不重复监听端口。\r\n恢复界面：单击/双击托盘图标或按 %ls。"
            : L"服务状态：桌面程序正在后台运行\r\n操作提示：关闭主界面只会隐藏程序。\r\n恢复界面：单击/双击托盘图标或按 %ls。",
            combo);
    } else {
        swprintf(status, 256, L"%ls",
            g_server_owned_by_service
            ? L"服务状态：Windows 服务正在运行\r\n桌面程序：仅提供配置管理，不重复监听端口。\r\n恢复界面：单击/双击托盘图标。"
            : L"服务状态：桌面程序正在后台运行\r\n操作提示：关闭主界面只会隐藏程序。\r\n恢复界面：单击/双击托盘图标。");
    }
    SetDlgItemTextW(g_hwnd, ID_STATUS, status);
}

/* Restart the running Windows service so it re-reads config.ini. This is the
 * only way a changed 监听地址/端口 takes effect while the service owns the
 * listener: the desktop window is a configuration shell and never listens. */
static bool restart_service_now(bool quiet_success) {
    if (!win_service_is_installed()) {
        MessageBoxW(g_hwnd, L"尚未安装系统服务，无需重启。\n"
                            L"当前由桌面程序在后台监听，保存后立即生效。",
                    APP_TITLE, MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (win_service_run_elevated_action(WIN_SERVICE_ACTION_RESTART) != 0) {
        MessageBoxW(g_hwnd,
            L"重启服务失败或管理员授权被取消。\n\n"
            L"新的监听地址/端口尚未生效。可用管理员权限的 PowerShell 手动重启：\n"
            L"    Restart-Service CFFileServer",
            APP_TITLE, MB_OK | MB_ICONERROR);
        return false;
    }
    g_server_owned_by_service = win_service_is_running();
    update_service_status();
    update_status_text();
    if (!quiet_success) {
        MessageBoxW(g_hwnd, L"服务已重启，新的监听地址/端口已生效。",
                    L"提示", MB_OK | MB_ICONINFORMATION);
    }
    return true;
}

static void service_action(int action) {
    const bool install = (action == WIN_SERVICE_ACTION_INSTALL);
    const wchar_t *question = install
        ? L"安装系统服务需要管理员权限。安装后请重启电脑，服务将优先运行，注册表启动会自动退出。是否继续？"
        : L"卸载服务需要管理员权限。卸载后请重新启动桌面程序，以恢复注册表启动方式。是否继续？";
    if (MessageBoxW(g_hwnd, question, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    if (win_service_run_elevated_action(install ? WIN_SERVICE_ACTION_INSTALL
                                                : WIN_SERVICE_ACTION_UNINSTALL) != 0) {
        MessageBoxW(g_hwnd, install ? L"服务安装失败或管理员授权被取消。" : L"服务卸载失败或管理员授权被取消。",
                    APP_TITLE, MB_OK | MB_ICONERROR);
        return;
    }
    g_server_owned_by_service = win_service_is_running();
    update_service_status();
    update_status_text();
    MessageBoxW(g_hwnd, install ? L"服务已安装，将在下次开机时自动运行。" : L"服务已停止并卸载。请重新启动本程序以使用桌面启动方式。",
                L"提示", MB_OK | MB_ICONINFORMATION);
}

/* ---- 其他账号管理（独立窗口） ----
 * 主界面只留一个「账号管理」入口，点开后在本窗口增删改其他账号及其权限，
 * 每次修改立即写入 config.ini 的 [accounts] 段。 */

static void acct_set_text(int id, const char *value) {
    wchar_t text[2048];
    utf8_to_wide(value, text, (int)(sizeof(text) / sizeof(text[0])));
    SetDlgItemTextW(g_acct_hwnd, id, text);
}

static void acct_get_text(int id, char *out, int cap) {
    wchar_t text[2048];
    GetDlgItemTextW(g_acct_hwnd, id, text, (int)(sizeof(text) / sizeof(text[0])));
    wide_to_utf8(text, out, cap);
}

/* 权限位转可读文本，如 "下载 上传"；无权限时显示 "仅浏览"。 */
static void format_acct_perms(unsigned perms, wchar_t *buf, int cap) {
    if (!buf || cap <= 0) return;
    static const struct { unsigned bit; const wchar_t *text; } items[] = {
        { ACCT_P_DOWNLOAD, L"下载" }, { ACCT_P_UPLOAD, L"上传" },
        { ACCT_P_MKDIR, L"新建目录" }, { ACCT_P_DELETE, L"删除" },
        { ACCT_P_POWER, L"关机/重启" },
    };
    buf[0] = L'\0';
    size_t used = 0;                       /* characters written, NUL excluded */
    const size_t max = (size_t)cap - 1;
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        if (!(perms & items[i].bit)) continue;
        if (used) {
            if (used + 1 > max) break;
            buf[used++] = L' ';
        }
        size_t len = wcslen(items[i].text);
        if (used + len > max) break;
        memcpy(buf + used, items[i].text, len * sizeof(wchar_t));
        used += len;
        buf[used] = L'\0';
    }
    if (used == 0) {
        const wchar_t *fallback = L"仅浏览";
        size_t len = wcslen(fallback);
        if (len > max) len = max;
        memcpy(buf, fallback, len * sizeof(wchar_t));
        buf[len] = L'\0';
    }
}

static void acct_refresh_list(void) {
    if (!g_acct_hwnd) return;
    HWND list = GetDlgItem(g_acct_hwnd, ID_ACCT_LIST);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < g_cfg.account_count; i++) {
        const account_entry_t *a = &g_cfg.accounts[i];
        wchar_t name[64], perms[128], line[256];
        utf8_to_wide(a->username, name, 64);
        format_acct_perms(a->perms, perms, 128);
        swprintf(line, 256, L"%ls  [%ls]  权限: %ls", name,
                 a->active ? L"已激活" : L"未激活", perms);
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line);
    }
}

static void acct_set_check(int id, bool on) {
    CheckDlgButton(g_acct_hwnd, id, on ? BST_CHECKED : BST_UNCHECKED);
}

static bool acct_get_check(int id) {
    return IsDlgButtonChecked(g_acct_hwnd, id) == BST_CHECKED;
}

/* 把列表选中项载入编辑区；无选中时清空。 */
static void acct_load_selected(void) {
    if (!g_acct_hwnd) return;
    HWND list = GetDlgItem(g_acct_hwnd, ID_ACCT_LIST);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_cfg.account_count) {
        acct_set_text(ID_ACCT_NAME, "");
        acct_set_text(ID_ACCT_PASS, "");
        acct_set_check(ID_ACCT_P_DOWNLOAD, false);
        acct_set_check(ID_ACCT_P_UPLOAD, false);
        acct_set_check(ID_ACCT_P_MKDIR, false);
        acct_set_check(ID_ACCT_P_DELETE, false);
        acct_set_check(ID_ACCT_P_POWER, false);
        acct_set_check(ID_ACCT_ACTIVE, false);
        return;
    }
    const account_entry_t *a = &g_cfg.accounts[sel];
    acct_set_text(ID_ACCT_NAME, a->username);
    acct_set_text(ID_ACCT_PASS, a->password);
    acct_set_check(ID_ACCT_P_DOWNLOAD, (a->perms & ACCT_P_DOWNLOAD) != 0);
    acct_set_check(ID_ACCT_P_UPLOAD, (a->perms & ACCT_P_UPLOAD) != 0);
    acct_set_check(ID_ACCT_P_MKDIR, (a->perms & ACCT_P_MKDIR) != 0);
    acct_set_check(ID_ACCT_P_DELETE, (a->perms & ACCT_P_DELETE) != 0);
    acct_set_check(ID_ACCT_P_POWER, (a->perms & ACCT_P_POWER) != 0);
    acct_set_check(ID_ACCT_ACTIVE, a->active);
}

/* 去掉字符串首尾空格（原地修改）。 */
static void trim_inplace(char *s) {
    char *end;
    while (*s == ' ' || *s == '\t') memmove(s, s + 1, strlen(s));
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
}

/* 添加或更新编辑区账号，保存后刷新列表。 */
static void acct_save_selected(void) {
    char name[64], pass[128];
    acct_get_text(ID_ACCT_NAME, name, sizeof(name));
    acct_get_text(ID_ACCT_PASS, pass, sizeof(pass));
    trim_inplace(name);
    if (!name[0]) {
        MessageBoxW(g_acct_hwnd, L"请填写账号。", L"账号管理", MB_OK | MB_ICONWARNING);
        return;
    }
    if (strcmp(name, g_cfg.username) == 0) {
        MessageBoxW(g_acct_hwnd, L"该名称与主账号相同，登录时主账号优先，本账号将无法使用。\n请换一个名称。",
                    L"账号管理", MB_OK | MB_ICONWARNING);
        return;
    }
    bool active = acct_get_check(ID_ACCT_ACTIVE);
    if (active && !pass[0]) {
        MessageBoxW(g_acct_hwnd, L"激活的账号必须设置登录密码（空密码账号无法登录）。",
                    L"账号管理", MB_OK | MB_ICONWARNING);
        return;
    }
    unsigned perms = 0;
    if (acct_get_check(ID_ACCT_P_DOWNLOAD)) perms |= ACCT_P_DOWNLOAD;
    if (acct_get_check(ID_ACCT_P_UPLOAD)) perms |= ACCT_P_UPLOAD;
    if (acct_get_check(ID_ACCT_P_MKDIR)) perms |= ACCT_P_MKDIR;
    if (acct_get_check(ID_ACCT_P_DELETE)) perms |= ACCT_P_DELETE;
    if (acct_get_check(ID_ACCT_P_POWER)) perms |= ACCT_P_POWER;

    int idx = -1;
    for (int i = 0; i < g_cfg.account_count; i++) {
        if (strcmp(g_cfg.accounts[i].username, name) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        if (g_cfg.account_count >= CFFS_MAX_ACCOUNTS) {
            MessageBoxW(g_acct_hwnd, L"账号数量已达到上限（16 个）。", L"账号管理", MB_OK | MB_ICONWARNING);
            return;
        }
        idx = g_cfg.account_count++;
    }
    snprintf(g_cfg.accounts[idx].username, sizeof(g_cfg.accounts[idx].username), "%s", name);
    snprintf(g_cfg.accounts[idx].password, sizeof(g_cfg.accounts[idx].password), "%s", pass);
    g_cfg.accounts[idx].perms = perms;
    g_cfg.accounts[idx].active = active;
    if (config_save(&g_cfg) != 0) {
        MessageBoxW(g_acct_hwnd, L"保存失败，请检查配置文件权限。", L"账号管理", MB_OK | MB_ICONERROR);
        return;
    }
    acct_refresh_list();
    HWND list = GetDlgItem(g_acct_hwnd, ID_ACCT_LIST);
    SendMessageW(list, LB_SETCURSEL, idx, 0);
    acct_load_selected();
}

static void acct_delete_selected(void) {
    HWND list = GetDlgItem(g_acct_hwnd, ID_ACCT_LIST);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || sel < 0 || sel >= g_cfg.account_count) return;
    wchar_t name[64], msg[160];
    utf8_to_wide(g_cfg.accounts[sel].username, name, 64);
    swprintf(msg, 160, L"确定删除账号 %ls 吗？", name);
    if (MessageBoxW(g_acct_hwnd, msg, L"账号管理", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    for (int i = (int)sel; i + 1 < g_cfg.account_count; i++) {
        g_cfg.accounts[i] = g_cfg.accounts[i + 1];
    }
    g_cfg.account_count--;
    if (config_save(&g_cfg) != 0) {
        MessageBoxW(g_acct_hwnd, L"保存失败，请检查配置文件权限。", L"账号管理", MB_OK | MB_ICONERROR);
        return;
    }
    acct_refresh_list();
    acct_load_selected();
}

static HWND acct_control(const wchar_t *cls, const wchar_t *text, DWORD style,
                         int x, int y, int w, int h, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                           x, y, w, h, g_acct_hwnd, (HMENU)(INT_PTR)id,
                           GetModuleHandleW(NULL), NULL);
}

static void acct_label(const wchar_t *text, int x, int y, int w) {
    acct_control(L"STATIC", text, 0, x, y, w, 22, 0);
}

static LRESULT CALLBACK acct_window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case ID_ACCT_SAVE: acct_save_selected(); break;
                case ID_ACCT_DELETE: acct_delete_selected(); break;
                case ID_ACCT_CLOSE: DestroyWindow(hwnd); break;
                case ID_ACCT_LIST:
                    if (HIWORD(wp) == LBN_SELCHANGE) acct_load_selected();
                    break;
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY: g_acct_hwnd = NULL; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* Size the frame so the *client* area is exactly cx x cy: with a DPI-aware
 * font the caption/border thickness varies, so hard-coding the outer size
 * leaves either a clipped row or dead space on the right. */
static void resize_window_to_client(HWND hwnd, int cx, int cy, BOOL has_menu) {
    RECT rc = {0, 0, cx, cy};
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    AdjustWindowRectEx(&rc, style, has_menu, ex);
    SetWindowPos(hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void open_accounts_window(void) {
    if (g_acct_hwnd) {
        ShowWindow(g_acct_hwnd, SW_SHOW);
        SetForegroundWindow(g_acct_hwnd);
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = acct_window_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"CFFileServerAccounts";
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APPICON));
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        registered = true;
    }
    g_acct_hwnd = CreateWindowExW(0, L"CFFileServerAccounts", L"账号管理 - 文件服务助手",
                                  WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                  CW_USEDEFAULT, CW_USEDEFAULT,
                                  UI_ACCT_W + 8 + UI_MARGIN + 16, 430,
                                  g_hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_acct_hwnd) return;

    /* Mirrors the main window's compact grid (16px margin, 78px label column,
     * 22px controls on a 26px pitch) but with its own width: reusing
     * UI_FIELD_W here made the account-name box 474px wide inside a 420px
     * client area, i.e. 54px past the right edge. The frame width is derived
     * first, then the controls fill it minus the 8px inner padding used
     * everywhere else in this dialog. */
    const int ax = UI_MARGIN, alx = UI_FIELD_X;
    const int acw = UI_ACCT_W;                  /* frame width */
    const int aw = (8 + acw - 8) - alx;         /* fill the frame, 8px inner pad */
    int ay = 8;

    /* Account list gets a caption so the area does not read as dead space.
     * The list spans the whole frame: it has no label column, so reusing the
     * field width (which stops short to leave room for labels) left 78px of
     * empty space on the right. */
    const int list_h = UI_CAP + 108 + UI_PAD;
    const int list_w = (8 + acw - 8) - (ax - 8 + 8);   /* full frame width */
    acct_control(L"BUTTON", L"账号列表（选中后可在下方编辑）", BS_GROUPBOX, ax - 8, ay, acw, list_h, 0);
    acct_control(L"LISTBOX", L"", WS_BORDER | LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP,
                 ax, ay + UI_CAP, list_w, 108, ID_ACCT_LIST);
    ay += list_h + UI_SEC_GAP;

    /* Account-info frame: caption + 4 rows on the shared pitch. Permissions
     * are split over two rows to stay inside the frame width. */
    const int info_y = ay;
    const int info_h = UI_SEC_H(4);
    acct_control(L"BUTTON", L"账号信息", BS_GROUPBOX, ax - 8, info_y, acw, info_h, 0);
    const int row1 = info_y + UI_CAP;
    const int row2 = row1 + UI_ROW;
    const int row3 = row2 + UI_ROW;
    const int row4 = row3 + UI_ROW;
    acct_label(L"账号:", ax, row1 + 3, UI_LABEL_W);
    acct_control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, alx, row1, aw, UI_H, ID_ACCT_NAME);
    acct_label(L"密码:", ax, row2 + 3, UI_LABEL_W);
    acct_control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, alx, row2, 176, UI_H, ID_ACCT_PASS);
    acct_control(L"BUTTON", L"激活该账号", BS_AUTOCHECKBOX, alx + 186, row2, 118, UI_H, ID_ACCT_ACTIVE);
    acct_label(L"权限:", ax, row3 + 3, UI_LABEL_W);
    acct_control(L"BUTTON", L"下载", BS_AUTOCHECKBOX, alx, row3, 58, UI_H, ID_ACCT_P_DOWNLOAD);
    acct_control(L"BUTTON", L"上传", BS_AUTOCHECKBOX, alx + 62, row3, 58, UI_H, ID_ACCT_P_UPLOAD);
    acct_control(L"BUTTON", L"新建目录", BS_AUTOCHECKBOX, alx + 124, row3, 92, UI_H, ID_ACCT_P_MKDIR);
    acct_control(L"BUTTON", L"删除", BS_AUTOCHECKBOX, alx + 220, row3, 58, UI_H, ID_ACCT_P_DELETE);
    acct_control(L"BUTTON", L"关机 / 重启", BS_AUTOCHECKBOX, alx, row4, 108, UI_H, ID_ACCT_P_POWER);
    ay = info_y + info_h + UI_SEC_GAP;

    /* Buttons: same style throughout, evenly spaced. */
    acct_control(L"BUTTON", L"添加 / 更新", WS_TABSTOP, ax - 8, ay, 96, 28, ID_ACCT_SAVE);
    acct_control(L"BUTTON", L"删除选中", WS_TABSTOP, ax - 8 + 104, ay, 96, 28, ID_ACCT_DELETE);
    acct_control(L"BUTTON", L"关闭", WS_TABSTOP, ax - 8 + 208, ay, 96, 28, ID_ACCT_CLOSE);
    ay += 28 + 10;

    /* Two short lines sized by measured font metrics; a fixed 40px used to
     * clip the second line. */
    const int hint_h = UI_TEXT_H(2);
    acct_control(L"STATIC",
                 L"浏览/搜索对所有激活账号可用，其余权限还受主界面全局开关限制。\r\n"
                 L"未激活或密码为空的账号无法登录；与主账号同名时主账号优先。",
                 WS_BORDER | SS_LEFT | SS_NOPREFIX, ax - 8, ay, acw, hint_h, 0);
    ay += hint_h + 8;

    const int acct_client_w = (ax - 8) + acw + UI_MARGIN;
    const int acct_client_h = ay;

    /* 字体与主窗口保持一致 */
    if (g_app_font) {
        SendMessageW(g_acct_hwnd, WM_SETFONT, (WPARAM)g_app_font, TRUE);
        EnumChildWindows(g_acct_hwnd, set_child_font, (LPARAM)g_app_font);
    }
    /* Size after the font is in place so the frame fits the real metrics. */
    resize_window_to_client(g_acct_hwnd, acct_client_w, acct_client_h, FALSE);
    acct_refresh_list();
    acct_load_selected();
    ShowWindow(g_acct_hwnd, SW_SHOW);
    UpdateWindow(g_acct_hwnd);
}

static HWND control(const wchar_t *cls, const wchar_t *text, DWORD style,
                    int x, int y, int w, int h, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                           x, y, w, h, g_hwnd, (HMENU)(INT_PTR)id,
                           GetModuleHandleW(NULL), NULL);
}

static void label(const wchar_t *text, int x, int y, int w) {
    control(L"STATIC", text, 0, x, y, w, 22, 0);
}

/* Section frame. Controls placed after it are drawn on top of it because
 * siblings are created in z-order. */
static void group_box(const wchar_t *text, int x, int y, int w, int h) {
    control(L"BUTTON", text, BS_GROUPBOX, x, y, w, h, 0);
}

static int create_controls(void) {
    /* Every frame advances y by its own computed height, so adding a row can
     * never overlap the next section. Row counts are passed to UI_SEC_H(). */
    ensure_app_font();   /* metrics must be real before any text box is sized */
    const int sec_w = UI_RIGHT - UI_MARGIN + 16;
    int y = 8;

    /* ---- 服务设置（2 行）---- */
    group_box(L"服务设置", UI_MARGIN - 8, y, sec_w, UI_SEC_H(2));
    int iy = y + UI_CAP;
    label(L"监听地址:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, UI_FIELD_X, iy, 168, UI_H, ID_BIND);
    label(L"服务端口:", UI_FIELD_X + 174, iy + 3, 72);
    control(L"EDIT", L"", WS_BORDER | ES_NUMBER, UI_FIELD_X + 248, iy, 76, UI_H, ID_PORT);
    iy += UI_ROW;
    label(L"页面标题:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, UI_FIELD_X, iy, UI_FIELD_W, UI_H, ID_TITLE);
    y += UI_SEC_H(2) + UI_SEC_GAP;

    /* ---- 登录与操作密码（3 行）---- */
    group_box(L"登录与操作密码", UI_MARGIN - 8, y, sec_w, UI_SEC_H(3));
    iy = y + UI_CAP;
    label(L"登录账号:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, UI_FIELD_X, iy, UI_FIELD_W, UI_H, ID_USER);
    iy += UI_ROW;
    label(L"登录密码:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, UI_FIELD_X, iy, UI_FIELD_W, UI_H, ID_PASS);
    iy += UI_ROW;
    label(L"删除密码:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, UI_FIELD_X, iy, 168, UI_H, ID_DELPASS);
    label(L"关机密码:", UI_FIELD_X + 174, iy + 3, 72);
    control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, UI_FIELD_X + 250, iy, 124, UI_H, ID_POWERPASS);
    y += UI_SEC_H(3) + UI_SEC_GAP;

    /* ---- 功能权限（4 行：勾选项 2 行 + 回收站 2 行）---- */
    group_box(L"功能权限与回收站", UI_MARGIN - 8, y, sec_w, UI_SEC_H(4));
    iy = y + UI_CAP;
    control(L"BUTTON", L"上传", BS_AUTOCHECKBOX, UI_FIELD_X, iy, 58, UI_H, ID_UPLOAD);
    control(L"BUTTON", L"下载", BS_AUTOCHECKBOX, UI_FIELD_X + 62, iy, 58, UI_H, ID_DOWNLOAD);
    control(L"BUTTON", L"新建 / 移除目录", BS_AUTOCHECKBOX, UI_FIELD_X + 124, iy, 128, UI_H, ID_MKDIR);
    control(L"BUTTON", L"删除", BS_AUTOCHECKBOX, UI_FIELD_X + 256, iy, 58, UI_H, ID_DELETE);
    iy += UI_ROW;
    control(L"BUTTON", L"允许关机 / 重启", BS_AUTOCHECKBOX, UI_FIELD_X, iy, 128, UI_H, ID_POWER);
    control(L"BUTTON", L"记录操作日志", BS_AUTOCHECKBOX, UI_FIELD_X + 132, iy, 124, UI_H, ID_AUDIT);
    control(L"BUTTON", L"启用回收站", BS_AUTOCHECKBOX, UI_FIELD_X + 260, iy, 118, UI_H, ID_TRASH);
    iy += UI_ROW;
    label(L"保留天数:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_NUMBER | WS_TABSTOP, UI_FIELD_X, iy, 64, UI_H, ID_TRASH_DAYS);
    /* Must stay on one line inside 308px: at 14px a full-width glyph is ~14px,
     * so the previous 26-glyph sentence wrapped into a clipped second line.
     * SS_ENDELLIPSIS is the fallback — an explicit "..." beats silent clipping. */
    control(L"STATIC", L"天（0 = 永久保留，删除的文件可在网页还原）",
            SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, UI_FIELD_X + 72, iy + 3, UI_FIELD_W - 72, UI_H, -1);
    y += UI_SEC_H(4) + UI_SEC_GAP;

    /* ---- 局域网 HTTPS（3 行）---- */
    group_box(L"局域网 HTTPS", UI_MARGIN - 8, y, sec_w, UI_SEC_H(3));
    iy = y + UI_CAP;
    control(L"BUTTON", L"启用 HTTPS", BS_AUTOCHECKBOX, UI_FIELD_X, iy, 118, UI_H, ID_HTTPS);
    label(L"端口:", UI_FIELD_X + 124, iy + 3, 40);
    control(L"EDIT", L"", WS_BORDER | ES_NUMBER | WS_TABSTOP, UI_FIELD_X + 164, iy, 64, UI_H, ID_HTTPS_PORT);
    label(L"证书:", UI_MARGIN, iy + UI_ROW + 3, UI_LABEL_W);
    iy += UI_ROW;
    control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, UI_FIELD_X, iy, UI_FIELD_W - 62, UI_H, ID_HTTPS_CERT);
    control(L"BUTTON", L"选择...", WS_TABSTOP, UI_FIELD_X + UI_FIELD_W - 56, iy, 56, UI_H, ID_HTTPS_CERT_BROWSE);
    iy += UI_ROW;
    label(L"私钥:", UI_MARGIN, iy + 3, UI_LABEL_W);
    control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, UI_FIELD_X, iy, UI_FIELD_W - 62, UI_H, ID_HTTPS_KEY);
    control(L"BUTTON", L"选择...", WS_TABSTOP, UI_FIELD_X + UI_FIELD_W - 56, iy, 56, UI_H, ID_HTTPS_KEY_BROWSE);
    y += UI_SEC_H(3) + UI_SEC_GAP;

    /* ---- 系统服务与启动（2 行）---- */
    group_box(L"系统服务与启动", UI_MARGIN - 8, y, sec_w, UI_SEC_H(2));
    iy = y + UI_CAP;
    label(L"服务状态:", UI_MARGIN, iy + 3, UI_LABEL_W);
    /* Four buttons plus the status box have to fit between UI_FIELD_X (94)
     * and UI_RIGHT (474): 96 + 4*66 + 4*4px gaps = 376, ending on 470 so a
     * wider font still cannot push the last button past the frame. */
    control(L"STATIC", L"未安装", SS_CENTERIMAGE, UI_FIELD_X, iy, 96, UI_H, ID_SERVICE_STATUS);
    control(L"BUTTON", L"安装服务", WS_TABSTOP, UI_FIELD_X + 100, iy, 66, UI_H, ID_SERVICE_INSTALL);
    control(L"BUTTON", L"卸载服务", WS_TABSTOP, UI_FIELD_X + 170, iy, 66, UI_H, ID_SERVICE_REMOVE);
    control(L"BUTTON", L"重启服务", WS_TABSTOP, UI_FIELD_X + 240, iy, 66, UI_H, ID_SERVICE_RESTART);
    control(L"BUTTON", L"账号管理", WS_TABSTOP, UI_FIELD_X + 310, iy, 66, UI_H, ID_ACCOUNTS);
    iy += UI_ROW;
    control(L"BUTTON", L"开机启动", BS_AUTOCHECKBOX, UI_FIELD_X, iy, 92, UI_H, ID_STARTUP);
    control(L"BUTTON", L"启动时隐藏界面", BS_AUTOCHECKBOX, UI_FIELD_X + 96, iy, 136, UI_H, ID_HIDE_ON_STARTUP);
    control(L"BUTTON", L"显示托盘图标", BS_AUTOCHECKBOX, UI_FIELD_X + 236, iy, 128, UI_H, ID_TRAY);
    y += UI_SEC_H(2) + UI_SEC_GAP;

    /* ---- 界面快捷键（1 行）---- */
    group_box(L"界面快捷键", UI_MARGIN - 8, y, sec_w, UI_SEC_H(1));
    iy = y + UI_CAP;
    control(L"BUTTON", L"启用快捷键", BS_AUTOCHECKBOX, UI_FIELD_X, iy, 118, UI_H, ID_HOTKEY_ENABLE);
    control(L"BUTTON", L"点击设置快捷键", WS_TABSTOP, UI_FIELD_X + 124, iy, 170, UI_H, ID_HOTKEY_CAPTURE);
    y += UI_SEC_H(1) + UI_SEC_GAP;

    /* ---- 底部操作按钮：与分组框同宽等分（474 → 5×88 + 4×8）---- */
    {
        const int bw = 88, bgap = 8, bx0 = UI_MARGIN - 8;
        const int bh = 28;
        control(L"BUTTON", L"保存设置", WS_TABSTOP, bx0, y, bw, bh, ID_SAVE);
        control(L"BUTTON", L"打开网页", WS_TABSTOP, bx0 + (bw + bgap), y, bw, bh, ID_BROWSER);
        control(L"BUTTON", L"高级设置", WS_TABSTOP, bx0 + (bw + bgap) * 2, y, bw, bh, ID_CONFIG);
        control(L"BUTTON", L"隐藏后台", WS_TABSTOP, bx0 + (bw + bgap) * 3, y, bw, bh, ID_HIDE);
        control(L"BUTTON", L"退出程序", WS_TABSTOP, bx0 + (bw + bgap) * 4, y, bw, bh, ID_QUIT);
        y += bh + 10;
    }

    /* ---- 状态栏（三行，高度按字体实测，绝不写死）---- */
    {
        const int th = UI_TEXT_H(3);
        control(L"STATIC", L"服务状态：正在后台运行\r\n操作提示：关闭主界面只会隐藏程序。\r\n恢复界面：单击/双击托盘图标或按全局快捷键。",
                WS_BORDER | SS_LEFT | SS_NOPREFIX, UI_MARGIN - 8, y, sec_w, th, ID_STATUS);
        y += th + 8;
    }

    apply_system_font();

    set_text(ID_BIND, g_cfg.bind_addr);
    char port[16]; snprintf(port, sizeof(port), "%d", g_cfg.port); set_text(ID_PORT, port);
    set_text(ID_TITLE, g_cfg.title); set_text(ID_USER, g_cfg.username); set_text(ID_PASS, g_cfg.password);
    set_text(ID_DELPASS, g_cfg.delete_password);
    set_text(ID_POWERPASS, g_cfg.power_password);
    CheckDlgButton(g_hwnd, ID_UPLOAD, g_cfg.allow_upload ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_DOWNLOAD, g_cfg.allow_download ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_MKDIR, g_cfg.allow_mkdir ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_DELETE, g_cfg.allow_delete ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_POWER, g_cfg.allow_power_control ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_AUDIT, g_cfg.enable_audit_log ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_TRASH, g_cfg.enable_trash ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_HTTPS, g_cfg.enable_https ? BST_CHECKED : BST_UNCHECKED);
    { char hp[16]; snprintf(hp, sizeof(hp), "%d", g_cfg.https_port); set_text(ID_HTTPS_PORT, hp); }
    set_text(ID_HTTPS_CERT, g_cfg.https_cert);
    set_text(ID_HTTPS_KEY, g_cfg.https_key);
    { char days[16]; snprintf(days, sizeof(days), "%d", g_cfg.trash_retention_days); set_text(ID_TRASH_DAYS, days); }
    CheckDlgButton(g_hwnd, ID_STARTUP, g_cfg.start_with_windows ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_HIDE_ON_STARTUP, g_cfg.hide_on_startup ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_TRAY, g_cfg.show_tray_icon ? BST_CHECKED : BST_UNCHECKED);
    update_service_status();
    refresh_hotkey_controls();
    update_status_text();

    return y;
}

static void server_thread(void *unused) { (void)unused; server_run_forever(&g_cfg); }

/* Ask for a certificate/key PEM file and put its path into the given edit. */
static void browse_pem_into(int edit_id, const wchar_t *title) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {0};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"PEM 文件 (*.pem;*.crt;*.key)\0*.pem;*.crt;*.key\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    SetDlgItemTextW(g_hwnd, edit_id, path);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case ID_SAVE: save_settings(); break;
                case ID_ACCOUNTS: open_accounts_window(); break;
                case ID_HTTPS_CERT_BROWSE: browse_pem_into(ID_HTTPS_CERT, L"选择 HTTPS 证书文件"); break;
                case ID_HTTPS_KEY_BROWSE: browse_pem_into(ID_HTTPS_KEY, L"选择 HTTPS 私钥文件"); break;
                case ID_BROWSER: open_browser(); break;
                case ID_CONFIG: open_config(); break;
                case ID_HIDE: ShowWindow(hwnd, SW_HIDE); break;
                case ID_QUIT: confirm_and_exit(); break;
                case ID_SHOW: show_window(); break;
                case ID_SERVICE_INSTALL: service_action(WIN_SERVICE_ACTION_INSTALL); break;
                case ID_SERVICE_REMOVE: service_action(WIN_SERVICE_ACTION_UNINSTALL); break;
                case ID_SERVICE_RESTART: restart_service_now(false); break;
                case ID_HOTKEY_ENABLE: {
                    g_cfg.enable_hotkey = IsDlgButtonChecked(hwnd, ID_HOTKEY_ENABLE) == BST_CHECKED;
                    if (g_cfg.enable_hotkey) {
                        if (!apply_hotkey_from_cfg()) show_hotkey_register_failure();
                    } else {
                        unregister_app_hotkey();
                    }
                    refresh_hotkey_controls();
                    update_status_text();
                    break;
                }
                case ID_HOTKEY_CAPTURE:
                    /* 进入录制状态：焦点拿回主窗口，此后按键由 WM_KEYDOWN 捕获 */
                    g_hotkey_capturing = true;
                    SetFocus(hwnd);
                    refresh_hotkey_controls();
                    break;
                case ID_EXIT: DestroyWindow(hwnd); break;
            }
            return 0;
        case WM_HOTKEY:
            if (wp == HOTKEY_ID) { if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE); else show_window(); }
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (!g_hotkey_capturing) break; /* 未录制则交回默认处理 */
            /* Esc 取消录制 */
            if (wp == VK_ESCAPE) {
                g_hotkey_capturing = false;
                refresh_hotkey_controls();
                return 0;
            }
            /* 纯修饰键先不结束，等主键 */
            if (is_hotkey_modifier_key(wp)) return 0;
            UINT vk = hotkey_vk_from_key(wp);
            if (vk == 0) return 0;
            /* 读取实际按下的修饰键状态 */
            UINT mods = 0;
            if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
            if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
            if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
            if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
            if (mods == 0) {
                MessageBoxW(hwnd, L"热键必须包含至少一个修饰键（Ctrl / Alt / Shift / Win）。",
                            L"热键", MB_OK | MB_ICONWARNING | MB_TOPMOST);
                return 0;
            }
            /* 记录新组合并立即注册，失败则回滚旧组合 */
            int old_mods = g_cfg.hotkey_modifiers;
            int old_vk = g_cfg.hotkey_vk;
            g_cfg.hotkey_modifiers = (int)mods;
            g_cfg.hotkey_vk = (int)vk;
            g_cfg.enable_hotkey = true;
            g_hotkey_capturing = false;
            if (!apply_hotkey_from_cfg()) {
                g_cfg.hotkey_modifiers = old_mods;
                g_cfg.hotkey_vk = old_vk;
                apply_hotkey_from_cfg();
                show_hotkey_register_failure();
            }
            refresh_hotkey_controls();
            update_status_text();
            return 0;
        }
        case WM_TRAY: {
            /* 取低 16 位，兼容 Win7 的 v0 回调格式；单击或双击托盘图标均呼出主界面 */
            UINT evt = LOWORD(lp);
            if (evt == WM_LBUTTONDBLCLK || evt == WM_LBUTTONDOWN) {
                show_window();
            } else if (evt == WM_RBUTTONUP || evt == WM_CONTEXTMENU) {
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_SHOW, L"显示主界面");
                AppendMenuW(menu, MF_STRING, ID_BROWSER, L"打开服务");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, ID_EXIT, L"退出");
                POINT p; GetCursorPos(&p); SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, NULL);
                PostMessageW(hwnd, WM_NULL, 0, 0); /* 防菜单卡死 */
                DestroyMenu(menu);
            }
            return 0;
        }
        case WM_CFFS_SHOWME: show_window(); return 0;
        case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
        case WM_DESTROY:
            unregister_app_hotkey();
            remove_tray();
            PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool is_startup_invocation(void) {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool startup = argv && argc > 1 && wcscmp(argv[1], L"--startup") == 0;
    if (argv) LocalFree(argv);
    return startup;
}

int win_ui_run(void) {
    g_server_owned_by_service = win_service_is_running();
    if (is_startup_invocation() && g_server_owned_by_service) return 0;
    g_instance_mutex = CreateMutexW(NULL, TRUE, L"Local\\CFFileServerSingleInstance");
    if (!g_instance_mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        /* 重复运行：唤起已运行实例的主界面后直接退出（FindWindow 可找到隐藏窗口）。
         * 新进程拥有前台权限，先同步通知老窗口显示，再由本进程将其置前。 */
        HWND existing = FindWindowW(APP_CLASS, NULL);
        if (existing) {
            SendMessageW(existing, WM_CFFS_SHOWME, 0, 0);
            SetForegroundWindow(existing);
        } else {
            MessageBoxW(NULL, L"CF File Server 已经在运行，请查看系统托盘。", APP_TITLE, MB_OK | MB_ICONINFORMATION);
        }
        if (g_instance_mutex) CloseHandle(g_instance_mutex);
        return 0;
    }
    if (platform_init() != 0) return 1;
    config_init_defaults(&g_cfg);
    char dir[CFFS_MAX_PATH], path[CFFS_MAX_PATH];
    if (platform_get_exe_dir(dir, sizeof(dir)) == 0) snprintf(path, sizeof(path), "%s\\config.ini", dir);
    else snprintf(path, sizeof(path), "config.ini");
    config_load_or_create(&g_cfg, path);
    startup_set(g_cfg.start_with_windows);

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = window_proc; wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = APP_CLASS;
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);
    g_hwnd = CreateWindowExW(0, APP_CLASS, APP_TITLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              CW_USEDEFAULT, CW_USEDEFAULT, UI_CLIENT_W + 16, UI_CLIENT_H + 39, NULL, NULL, wc.hInstance, NULL);
    if (!g_hwnd) return 1;
    const int client_h = create_controls() + 8;
    resize_window_to_client(g_hwnd, UI_CLIENT_W, client_h, FALSE);
    add_tray();
    if (!apply_hotkey_from_cfg() && g_cfg.enable_hotkey) show_hotkey_register_failure();
    refresh_hotkey_controls();
    update_status_text();
    if (!g_server_owned_by_service) cffs_thread_detach_spawn(server_thread, NULL);
    bool hide_initially = is_startup_invocation() && g_cfg.hide_on_startup;
    ShowWindow(g_hwnd, hide_initially ? SW_HIDE : SW_SHOW);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    config_destroy(&g_cfg); platform_cleanup();
    if (g_instance_mutex) CloseHandle(g_instance_mutex);
    return (int)msg.wParam;
}
#else
typedef int cffs_win_ui_not_available;
#endif
