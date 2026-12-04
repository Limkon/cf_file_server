#ifdef _WIN32

#include "win_ui.h"
#include "config.h"
#include "platform.h"
#include "server.h"
#include "resource.h"
#include "win_service.h"

#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 兼容极老 SDK：NOTIFYICON_VERSION_4 未定义时兜底 */
#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif

#define APP_CLASS L"CFFileServerWindow"
#define APP_TITLE L"私有文件服务助手"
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
#define ID_WEBMOUNT 308
#define ID_STARTUP 309
#define ID_CTRL 310
#define ID_ALT 311
#define ID_SHIFT 312
#define ID_WIN 313
#define ID_KEY 314
#define ID_STATUS 315
#define ID_TRAY 316
#define ID_POWER 317
#define ID_SERVICE_STATUS 318
#define ID_SERVICE_INSTALL 319
#define ID_SERVICE_REMOVE 320
#define ID_DOWNLOAD 321
#define ID_HIDE_ON_STARTUP 322
#define ID_DELPASS 323

static server_config_t g_cfg;
static HWND g_hwnd;
static NOTIFYICONDATAW g_tray;
static HANDLE g_instance_mutex;
static HFONT g_app_font;
static bool g_tray_added;
static bool g_server_owned_by_service;

static BOOL CALLBACK set_child_font(HWND child, LPARAM font) {
    SendMessageW(child, WM_SETFONT, (WPARAM)font, TRUE);
    return TRUE;
}

static void apply_system_font(void) {
    LOGFONTW lf = {0};
    lf.lfHeight = -14;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    g_app_font = CreateFontIndirectW(&lf);
    if (!g_app_font) g_app_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    SendMessageW(g_hwnd, WM_SETFONT, (WPARAM)g_app_font, TRUE);
    EnumChildWindows(g_hwnd, set_child_font, (LPARAM)g_app_font);
}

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

static UINT hotkey_mods(void) {
    UINT mods = MOD_NOREPEAT;
    if (IsDlgButtonChecked(g_hwnd, ID_CTRL) == BST_CHECKED) mods |= MOD_CONTROL;
    if (IsDlgButtonChecked(g_hwnd, ID_ALT) == BST_CHECKED) mods |= MOD_ALT;
    if (IsDlgButtonChecked(g_hwnd, ID_SHIFT) == BST_CHECKED) mods |= MOD_SHIFT;
    if (IsDlgButtonChecked(g_hwnd, ID_WIN) == BST_CHECKED) mods |= MOD_WIN;
    return mods;
}

static int selected_key(void) {
    int index = (int)SendDlgItemMessageW(g_hwnd, ID_KEY, CB_GETCURSEL, 0, 0);
    if (index < 0) return 'F';
    return (int)SendDlgItemMessageW(g_hwnd, ID_KEY, CB_GETITEMDATA, (WPARAM)index, 0);
}

static bool register_hotkey_from_ui(void) {
    UnregisterHotKey(g_hwnd, HOTKEY_ID);
    return RegisterHotKey(g_hwnd, HOTKEY_ID, hotkey_mods(), (UINT)selected_key()) != 0;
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
    wcscpy(g_tray.szTip, L"私有文件服务助手");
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

static void save_settings(void) {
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
    g_cfg.allow_upload = IsDlgButtonChecked(g_hwnd, ID_UPLOAD) == BST_CHECKED;
    g_cfg.allow_download = IsDlgButtonChecked(g_hwnd, ID_DOWNLOAD) == BST_CHECKED;
    g_cfg.allow_mkdir = IsDlgButtonChecked(g_hwnd, ID_MKDIR) == BST_CHECKED;
    g_cfg.allow_delete = IsDlgButtonChecked(g_hwnd, ID_DELETE) == BST_CHECKED;
    g_cfg.allow_web_mount = IsDlgButtonChecked(g_hwnd, ID_WEBMOUNT) == BST_CHECKED;
    g_cfg.allow_power_control = IsDlgButtonChecked(g_hwnd, ID_POWER) == BST_CHECKED;
    g_cfg.start_with_windows = IsDlgButtonChecked(g_hwnd, ID_STARTUP) == BST_CHECKED;
    g_cfg.hide_on_startup = IsDlgButtonChecked(g_hwnd, ID_HIDE_ON_STARTUP) == BST_CHECKED;
    g_cfg.show_tray_icon = IsDlgButtonChecked(g_hwnd, ID_TRAY) == BST_CHECKED;
    g_cfg.hotkey_modifiers = (int)(hotkey_mods() & ~MOD_NOREPEAT);
    g_cfg.hotkey_vk = selected_key();

    if (!register_hotkey_from_ui()) {
        MessageBoxW(g_hwnd, L"快捷键已被其他程序占用，请换一个组合。", APP_TITLE, MB_ICONERROR);
        return;
    }
    if (config_save(&g_cfg) != 0 || startup_set(g_cfg.start_with_windows) != 0) {
        MessageBoxW(g_hwnd, L"保存失败，请检查配置文件或注册表权限。", APP_TITLE, MB_ICONERROR);
        return;
    }
    if (g_cfg.show_tray_icon) add_tray(); else remove_tray();
    MessageBoxW(g_hwnd, L"设置已保存并应用！\n监听地址或端口的修改将在下次启动时生效。", L"提示", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
}

static void update_service_status(void) {
    if (!g_hwnd) return;
    const wchar_t *text = win_service_is_running() ? L"运行中（服务优先）" :
                          win_service_is_installed() ? L"已安装（下次开机自动运行）" : L"未安装";
    SetDlgItemTextW(g_hwnd, ID_SERVICE_STATUS, text);
}

static void service_action(bool install) {
    const wchar_t *question = install
        ? L"安装系统服务需要管理员权限。安装后请重启电脑，服务将优先运行，注册表启动会自动退出。是否继续？"
        : L"卸载服务需要管理员权限。卸载后请重新启动桌面程序，以恢复注册表启动方式。是否继续？";
    if (MessageBoxW(g_hwnd, question, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    if (win_service_run_elevated_action(install) != 0) {
        MessageBoxW(g_hwnd, install ? L"服务安装失败或管理员授权被取消。" : L"服务卸载失败或管理员授权被取消。",
                    APP_TITLE, MB_OK | MB_ICONERROR);
        return;
    }
    update_service_status();
    MessageBoxW(g_hwnd, install ? L"服务已安装，将在下次开机时自动运行。" : L"服务已停止并卸载。请重新启动本程序以使用桌面启动方式。",
                L"提示", MB_OK | MB_ICONINFORMATION);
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

static void create_controls(void) {
    label(L"监听地址:", 20, 22, 80); control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 105, 18, 145, 24, ID_BIND);
    label(L"服务端口:", 270, 22, 70); control(L"EDIT", L"", WS_BORDER | ES_NUMBER, 340, 18, 80, 24, ID_PORT);
    label(L"页面标题:", 20, 58, 80); control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 105, 54, 315, 24, ID_TITLE);
    label(L"登录账号:", 20, 94, 80); control(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 105, 90, 315, 24, ID_USER);
    label(L"登录密码:", 20, 130, 80); control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 105, 126, 315, 24, ID_PASS);
    label(L"删除密码:", 20, 166, 80); control(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 105, 162, 315, 24, ID_DELPASS);

    label(L"功能权限:", 20, 210, 80);
    control(L"BUTTON", L"上传", BS_AUTOCHECKBOX, 105, 206, 50, 24, ID_UPLOAD);
    control(L"BUTTON", L"下载", BS_AUTOCHECKBOX, 155, 206, 50, 24, ID_DOWNLOAD);
    control(L"BUTTON", L"新建/移除目录", BS_AUTOCHECKBOX, 205, 206, 110, 24, ID_MKDIR);
    control(L"BUTTON", L"删除", BS_AUTOCHECKBOX, 315, 206, 50, 24, ID_DELETE);
    control(L"BUTTON", L"网页挂载", BS_AUTOCHECKBOX, 365, 206, 70, 24, ID_WEBMOUNT);
    label(L"远程控制:", 20, 246, 80);
    control(L"BUTTON", L"允许关机 / 重启", BS_AUTOCHECKBOX, 105, 242, 145, 24, ID_POWER);
    label(L"系统服务:", 20, 282, 80);
    control(L"STATIC", L"未安装", SS_CENTERIMAGE, 105, 278, 145, 24, ID_SERVICE_STATUS);
    control(L"BUTTON", L"安装", 0, 260, 276, 75, 26, ID_SERVICE_INSTALL);
    control(L"BUTTON", L"卸载", 0, 345, 276, 75, 26, ID_SERVICE_REMOVE);
    control(L"BUTTON", L"开机启动", BS_AUTOCHECKBOX, 20, 314, 100, 24, ID_STARTUP);
    control(L"BUTTON", L"启动时隐藏界面", BS_AUTOCHECKBOX, 135, 314, 145, 24, ID_HIDE_ON_STARTUP);
    control(L"BUTTON", L"显示托盘图标", BS_AUTOCHECKBOX, 295, 314, 125, 24, ID_TRAY);

    label(L"界面快捷键:", 20, 354, 80);
    control(L"BUTTON", L"Ctrl", BS_AUTOCHECKBOX, 105, 350, 55, 24, ID_CTRL);
    control(L"BUTTON", L"Alt", BS_AUTOCHECKBOX, 160, 350, 50, 24, ID_ALT);
    control(L"BUTTON", L"Shift", BS_AUTOCHECKBOX, 210, 350, 60, 24, ID_SHIFT);
    control(L"BUTTON", L"Win", BS_AUTOCHECKBOX, 270, 350, 60, 24, ID_WIN);
    HWND combo = control(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 330, 348, 90, 200, ID_KEY);
    for (int c = 'A'; c <= 'Z'; c++) {
        wchar_t s[2] = {(wchar_t)c, 0};
        int i = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)s);
        SendMessageW(combo, CB_SETITEMDATA, i, c);
        if (c == g_cfg.hotkey_vk) SendMessageW(combo, CB_SETCURSEL, i, 0);
    }
    for (int n = 1; n <= 12; n++) {
        wchar_t s[5]; swprintf(s, 5, L"F%d", n);
        int i = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)s);
        SendMessageW(combo, CB_SETITEMDATA, i, VK_F1 + n - 1);
        if (VK_F1 + n - 1 == g_cfg.hotkey_vk) SendMessageW(combo, CB_SETCURSEL, i, 0);
    }
    if (SendMessageW(combo, CB_GETCURSEL, 0, 0) == CB_ERR) SendMessageW(combo, CB_SETCURSEL, 5, 0);

    control(L"BUTTON", L"保存设置", BS_DEFPUSHBUTTON, 20, 402, 77, 30, ID_SAVE);
    control(L"BUTTON", L"打开服务", 0, 105, 402, 77, 30, ID_BROWSER);
    control(L"BUTTON", L"高级设置", 0, 190, 402, 77, 30, ID_CONFIG);
    control(L"BUTTON", L"隐藏后台", 0, 275, 402, 77, 30, ID_HIDE);
    control(L"BUTTON", L"退出程序", 0, 360, 402, 77, 30, ID_QUIT);
    control(L"STATIC", L"服务状态：正在后台运行\r\n操作提示：关闭主界面只会隐藏程序。\r\n恢复界面：单击/双击托盘图标或按界面快捷键。",
            WS_BORDER | SS_LEFT | SS_NOPREFIX, 20, 449, 417, 68, ID_STATUS);

    apply_system_font();

    set_text(ID_BIND, g_cfg.bind_addr);
    char port[16]; snprintf(port, sizeof(port), "%d", g_cfg.port); set_text(ID_PORT, port);
    set_text(ID_TITLE, g_cfg.title); set_text(ID_USER, g_cfg.username); set_text(ID_PASS, g_cfg.password);
    set_text(ID_DELPASS, g_cfg.delete_password);
    CheckDlgButton(g_hwnd, ID_UPLOAD, g_cfg.allow_upload ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_DOWNLOAD, g_cfg.allow_download ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_MKDIR, g_cfg.allow_mkdir ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_DELETE, g_cfg.allow_delete ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_WEBMOUNT, g_cfg.allow_web_mount ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_POWER, g_cfg.allow_power_control ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_STARTUP, g_cfg.start_with_windows ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_HIDE_ON_STARTUP, g_cfg.hide_on_startup ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_TRAY, g_cfg.show_tray_icon ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_CTRL, (g_cfg.hotkey_modifiers & MOD_CONTROL) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_ALT, (g_cfg.hotkey_modifiers & MOD_ALT) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_SHIFT, (g_cfg.hotkey_modifiers & MOD_SHIFT) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwnd, ID_WIN, (g_cfg.hotkey_modifiers & MOD_WIN) ? BST_CHECKED : BST_UNCHECKED);
    update_service_status();
    SetDlgItemTextW(g_hwnd, ID_STATUS, g_server_owned_by_service
        ? L"服务状态：Windows 服务正在运行\r\n桌面程序：仅提供配置管理，不重复监听端口。\r\n恢复界面：单击/双击托盘图标或按界面快捷键。"
        : L"服务状态：桌面程序正在后台运行\r\n操作提示：关闭主界面只会隐藏程序。\r\n恢复界面：单击/双击托盘图标或按界面快捷键。");

}

static void server_thread(void *unused) { (void)unused; server_run_forever(&g_cfg); }

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case ID_SAVE: save_settings(); break;
                case ID_BROWSER: open_browser(); break;
                case ID_CONFIG: open_config(); break;
                case ID_HIDE: ShowWindow(hwnd, SW_HIDE); break;
                case ID_QUIT: confirm_and_exit(); break;
                case ID_SHOW: show_window(); break;
                case ID_SERVICE_INSTALL: service_action(true); break;
                case ID_SERVICE_REMOVE: service_action(false); break;
                case ID_EXIT: DestroyWindow(hwnd); break;
            }
            return 0;
        case WM_HOTKEY:
            if (wp == HOTKEY_ID) { if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE); else show_window(); }
            return 0;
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
            UnregisterHotKey(hwnd, HOTKEY_ID);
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
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);
    g_hwnd = CreateWindowExW(0, APP_CLASS, APP_TITLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              CW_USEDEFAULT, CW_USEDEFAULT, 465, 587, NULL, NULL, wc.hInstance, NULL);
    if (!g_hwnd) return 1;
    create_controls(); add_tray();
    if (!register_hotkey_from_ui()) MessageBoxW(g_hwnd, L"默认快捷键被占用，请在配置窗口中修改。", APP_TITLE, MB_ICONWARNING);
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
