#ifdef _WIN32
#include "win_service.h"
#include "config.h"
#include "platform.h"
#include "server.h"

#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#define SERVICE_NAME L"CFFileServer"
#define SERVICE_DISPLAY L"CF File Server"

static SERVICE_STATUS_HANDLE g_status_handle;
static SERVICE_STATUS g_status;

static void set_status(DWORD state, DWORD error, DWORD hint) {
    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = state;
    g_status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    g_status.dwWin32ExitCode = error;
    g_status.dwWaitHint = hint;
    SetServiceStatus(g_status_handle, &g_status);
}

static void WINAPI service_control(DWORD control) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        set_status(SERVICE_STOP_PENDING, NO_ERROR, 1000);
        /* Closing the process also closes the listener and all worker sockets. */
        ExitProcess(0);
    }
}

static void WINAPI service_main(DWORD argc, LPWSTR *argv) {
    (void)argc; (void)argv;
    g_status_handle = RegisterServiceCtrlHandlerW(SERVICE_NAME, service_control);
    if (!g_status_handle) return;
    memset(&g_status, 0, sizeof(g_status));
    set_status(SERVICE_START_PENDING, NO_ERROR, 5000);

    if (platform_init() != 0) {
        set_status(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, 0);
        return;
    }
    char dir[CFFS_MAX_PATH], path[CFFS_MAX_PATH];
    if (platform_get_exe_dir(dir, sizeof(dir)) == 0) {
        /* Build the path with bounded copies: a "%s\config.ini" snprintf can
         * truncate for a long exe dir and trips -Wformat-truncation on MinGW. */
        size_t dlen = strlen(dir);
        size_t need = dlen + strlen("\\config.ini") + 1;
        if (need <= sizeof(path)) {
            memcpy(path, dir, dlen);
            memcpy(path + dlen, "\\config.ini", strlen("\\config.ini") + 1);
        } else {
            snprintf(path, sizeof(path), "config.ini");
        }
    } else {
        snprintf(path, sizeof(path), "config.ini");
    }
    server_config_t cfg;
    config_init_defaults(&cfg);
    if (config_load_or_create(&cfg, path) != 0) {
        config_destroy(&cfg);
        platform_cleanup();
        set_status(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, 0);
        return;
    }
    set_status(SERVICE_RUNNING, NO_ERROR, 0);
    int rc = server_run_forever(&cfg);
    config_destroy(&cfg);
    platform_cleanup();
    set_status(SERVICE_STOPPED, rc == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR, 0);
}

static int install_service(void) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return 1;
    wchar_t command[MAX_PATH + 32];
    swprintf(command, MAX_PATH + 32, L"\"%ls\" --service", exe);
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    if (!scm) return 1;
    SC_HANDLE service = CreateServiceW(scm, SERVICE_NAME, SERVICE_DISPLAY,
        SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | DELETE | SERVICE_START,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
        command, NULL, NULL, NULL, L"LocalSystem", NULL);
    if (!service && GetLastError() == ERROR_SERVICE_EXISTS) {
        service = OpenServiceW(scm, SERVICE_NAME,
                               SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START);
        if (service) ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_AUTO_START,
            SERVICE_NO_CHANGE, command, NULL, NULL, NULL, L"LocalSystem", NULL, SERVICE_DISPLAY);
    }
    int rc = service ? 0 : 1;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return rc;
}

static int uninstall_service(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return 1;
    SC_HANDLE service = OpenServiceW(scm, SERVICE_NAME,
                                     SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!service) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        return err == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : 1;
    }
    SERVICE_STATUS status;
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 30; i++) {
        SERVICE_STATUS_PROCESS sp;
        DWORD needed;
        if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&sp, sizeof(sp), &needed) ||
            sp.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(100);
    }
    int rc = DeleteService(service) ? 0 : 1;
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return rc;
}

/* Stop the service, wait for it to actually leave SERVICE_RUNNING, then start
 * it again. Returns 0 only when the service ends up running.
 *
 * Why the wait matters: the service holds the listening socket until its
 * process exits (service_control calls ExitProcess). Calling StartService
 * before that point returns ERROR_SERVICE_ALREADY_RUNNING and the user's new
 * bind address silently does not take effect - which is exactly the bug this
 * button exists to fix. */
static int restart_service(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return 1;
    SC_HANDLE service = OpenServiceW(scm, SERVICE_NAME,
                                     SERVICE_STOP | SERVICE_START |
                                     SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(scm);
        return 1;
    }

    int rc = 0;
    SERVICE_STATUS status;
    if (ControlService(service, SERVICE_CONTROL_STOP, &status)) {
        for (int i = 0; i < 100; i++) {              /* up to 10 s */
            SERVICE_STATUS_PROCESS sp;
            DWORD needed;
            if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                      (BYTE *)&sp, sizeof(sp), &needed))
                break;
            if (sp.dwCurrentState == SERVICE_STOPPED) break;
            Sleep(100);
        }
    } else if (GetLastError() != ERROR_SERVICE_NOT_ACTIVE) {
        /* Not "already stopped" means the stop itself was refused. */
        rc = 1;
    }

    if (rc == 0 && !StartServiceW(service, 0, NULL)) {
        /* Already running is fine (nothing to restart), anything else is not. */
        if (GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) rc = 1;
    }

    /* Confirm the service really came back up before claiming success. */
    if (rc == 0) {
        rc = 1;
        for (int i = 0; i < 100; i++) {              /* up to 10 s */
            SERVICE_STATUS_PROCESS sp;
            DWORD needed;
            if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                     (BYTE *)&sp, sizeof(sp), &needed) &&
                sp.dwCurrentState == SERVICE_RUNNING) {
                rc = 0;
                break;
            }
            Sleep(100);
        }
    }

    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return rc;
}

bool win_service_is_installed(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE service = OpenServiceW(scm, SERVICE_NAME, SERVICE_QUERY_STATUS);
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return service != NULL;
}

bool win_service_is_running(void) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE service = OpenServiceW(scm, SERVICE_NAME, SERVICE_QUERY_STATUS);
    SERVICE_STATUS_PROCESS sp;
    DWORD needed;
    bool running = service && QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
        (BYTE *)&sp, sizeof(sp), &needed) && sp.dwCurrentState == SERVICE_RUNNING;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return running;
}

int win_service_run_elevated_action(int action) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return -1;
    const wchar_t *param = L"--install-service";
    if (action == WIN_SERVICE_ACTION_UNINSTALL) param = L"--uninstall-service";
    else if (action == WIN_SERVICE_ACTION_RESTART) param = L"--restart-service";
    SHELLEXECUTEINFOW info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.hwnd = NULL;
    info.lpVerb = L"runas";
    info.lpFile = exe;
    info.lpParameters = param;
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) return -1;
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code == 0 ? 0 : -1;
}

bool win_service_handle_command_line(int *exit_code) {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    bool handled = false;
    int rc = 0;
    if (argc > 1 && wcscmp(argv[1], L"--service") == 0) {
        SERVICE_TABLE_ENTRYW table[] = {{SERVICE_NAME, service_main}, {NULL, NULL}};
        rc = StartServiceCtrlDispatcherW(table) ? 0 : 1;
        handled = true;
    } else if (argc > 1 && wcscmp(argv[1], L"--install-service") == 0) {
        rc = install_service(); handled = true;
    } else if (argc > 1 && wcscmp(argv[1], L"--uninstall-service") == 0) {
        rc = uninstall_service(); handled = true;
    } else if (argc > 1 && wcscmp(argv[1], L"--restart-service") == 0) {
        rc = restart_service(); handled = true;
    }
    LocalFree(argv);
    if (exit_code) *exit_code = rc;
    return handled;
}
#else
typedef int cffs_win_service_not_available;
#endif
