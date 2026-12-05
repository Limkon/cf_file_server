#include "platform.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <bcrypt.h>
#include <direct.h>
#include <io.h>

struct fs_dir_s {
    HANDLE handle;
    WIN32_FIND_DATAW fdata;
    bool first_pending;
};

static int utf8_to_wide(const char *utf8, wchar_t *wbuf, int wbuf_len) {
    if (!utf8 || !wbuf || wbuf_len <= 0) return -1;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, wbuf_len);
    return (n > 0) ? 0 : -1;
}

static int wide_to_utf8(const wchar_t *wstr, char *buf, int buf_len) {
    if (!wstr || !buf || buf_len <= 0) return -1;
    int n = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, buf, buf_len, NULL, NULL);
    return (n > 0) ? 0 : -1;
}

static int64_t filetime_to_unix(FILETIME ft) {
    ULARGE_INTEGER ull;
    ull.LowPart = ft.dwLowDateTime;
    ull.HighPart = ft.dwHighDateTime;
    if (ull.QuadPart < 116444736000000000ULL) return 0;
    return (int64_t)((ull.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

int platform_init(void) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    WSADATA wsa;
    return (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) ? 0 : -1;
}

void platform_cleanup(void) {
    WSACleanup();
}

void sock_close(sock_t s) {
    if (s != INVALID_SOCK) {
        closesocket(s);
    }
}

int sock_set_timeouts(sock_t s, int timeout_ms) {
    DWORD tv = (DWORD)timeout_ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    return 0;
}

void cffs_mutex_init(cffs_mutex_t *m) { InitializeCriticalSection(m); }
void cffs_mutex_lock(cffs_mutex_t *m) { EnterCriticalSection(m); }
void cffs_mutex_unlock(cffs_mutex_t *m) { LeaveCriticalSection(m); }
void cffs_mutex_destroy(cffs_mutex_t *m) { DeleteCriticalSection(m); }

typedef struct {
    void (*fn)(void *);
    void *arg;
} win_thread_ctx_t;

static DWORD WINAPI win_thread_entry(LPVOID param) {
    win_thread_ctx_t *ctx = (win_thread_ctx_t *)param;
    void (*fn)(void *) = ctx->fn;
    void *arg = ctx->arg;
    free(ctx);
    fn(arg);
    return 0;
}

int cffs_thread_detach_spawn(void (*fn)(void *), void *arg) {
    win_thread_ctx_t *ctx = (win_thread_ctx_t *)malloc(sizeof(*ctx));
    if (!ctx) return -1;
    ctx->fn = fn;
    ctx->arg = arg;
    HANDLE h = CreateThread(NULL, 0, win_thread_entry, ctx, 0, NULL);
    if (!h) {
        free(ctx);
        return -1;
    }
    CloseHandle(h);
    return 0;
}

int fs_stat_utf8(const char *utf8_path, fs_info_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    wchar_t wpath[CFFS_MAX_PATH];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH) != 0) return -1;

    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) {
        /* Fallback for special virtual/RAMDisk drive roots like Y:\ */
        size_t wlen = wcslen(wpath);
        if ((wlen == 2 && wpath[1] == L':') ||
            (wlen == 3 && wpath[1] == L':' && (wpath[2] == L'\\' || wpath[2] == L'/'))) {
            wchar_t root[4] = { wpath[0], L':', L'\\', L'\0' };
            DWORD attr = GetFileAttributesW(root);
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                out->exists = true;
                out->is_dir = true;
                return 0;
            }
        }
        return -1;
    }

    out->exists = true;
    out->is_dir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    ULARGE_INTEGER sz;
    sz.LowPart = fad.nFileSizeLow;
    sz.HighPart = fad.nFileSizeHigh;
    out->size = out->is_dir ? 0 : (uint64_t)sz.QuadPart;
    out->mtime = filetime_to_unix(fad.ftLastWriteTime);
    return 0;
}

int fs_canonicalize_utf8(const char *utf8_path, char *out_buf, size_t out_sz) {
    wchar_t wpath[CFFS_MAX_PATH];
    wchar_t wfull[CFFS_MAX_PATH];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH) != 0) return -1;

    /* Handle bare drive like "C:" -> "C:\" so GetFullPathNameW doesn't use CWD on drive C */
    if (wcslen(wpath) == 2 && wpath[1] == L':') {
        wpath[2] = L'\\';
        wpath[3] = L'\0';
    }

    DWORD len = GetFullPathNameW(wpath, CFFS_MAX_PATH, wfull, NULL);
    if (len == 0 || len >= CFFS_MAX_PATH) return -1;

    /* Strip trailing backslash unless it is a drive root like "C:\" */
    while (len > 3 && (wfull[len - 1] == L'\\' || wfull[len - 1] == L'/')) {
        wfull[len - 1] = L'\0';
        len--;
    }

    return wide_to_utf8(wfull, out_buf, (int)out_sz);
}

FILE *fs_fopen_utf8(const char *utf8_path, const char *mode) {
    wchar_t wpath[CFFS_MAX_PATH];
    wchar_t wmode[32];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH) != 0) return NULL;
    if (utf8_to_wide(mode, wmode, 32) != 0) return NULL;
    return _wfopen(wpath, wmode);
}

int fs_fseek64(FILE *fp, uint64_t offset, int origin) {
    return _fseeki64(fp, (int64_t)offset, origin);
}

int64_t fs_ftell64(FILE *fp) {
    return _ftelli64(fp);
}

int fs_truncate_here(FILE *fp) {
    if (!fp) return -1;
    fflush(fp);
    return _chsize_s(_fileno(fp), _ftelli64(fp)) == 0 ? 0 : -1;
}

int64_t platform_monotonic_ms(void) {
    return (int64_t)GetTickCount64();
}

int platform_random_bytes(unsigned char *buf, size_t len) {
    if (!buf || len == 0) return 0;
    /* BCryptGenRandom with BCRYPT_USE_SYSTEM_PREFERRED_RNG needs no provider
     * handle and is available on Windows 7+ (also under MinGW-w64). */
    NTSTATUS st = BCryptGenRandom(NULL, buf, (ULONG)len,
                                  BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return (st == 0) ? 0 : -1;
}

int fs_mkdir_utf8(const char *utf8_path) {
    wchar_t wpath[CFFS_MAX_PATH];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH) != 0) return -1;
    return CreateDirectoryW(wpath, NULL) ? 0 : -1;
}

int fs_remove_utf8(const char *utf8_path) {
    wchar_t wpath[CFFS_MAX_PATH];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH) != 0) return -1;
    DWORD attr = GetFileAttributesW(wpath);
    if (attr == INVALID_FILE_ATTRIBUTES) return -1;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        return RemoveDirectoryW(wpath) ? 0 : -1;
    }
    return DeleteFileW(wpath) ? 0 : -1;
}

int fs_rename_utf8(const char *old_utf8, const char *new_utf8) {
    wchar_t wold[CFFS_MAX_PATH], wnew[CFFS_MAX_PATH];
    if (utf8_to_wide(old_utf8, wold, CFFS_MAX_PATH) != 0) return -1;
    if (utf8_to_wide(new_utf8, wnew, CFFS_MAX_PATH) != 0) return -1;
    return MoveFileW(wold, wnew) ? 0 : -1;
}

fs_dir_t *fs_opendir_utf8(const char *utf8_path) {
    wchar_t wpath[CFFS_MAX_PATH];
    wchar_t pattern[CFFS_MAX_PATH];
    if (utf8_to_wide(utf8_path, wpath, CFFS_MAX_PATH - 4) != 0) return NULL;

    size_t len = wcslen(wpath);
    if (len == 0 || len + 3 >= CFFS_MAX_PATH) return NULL;
    wcscpy(pattern, wpath);
    if (pattern[len - 1] == L'\\' || pattern[len - 1] == L'/') {
        wcscat(pattern, L"*");
    } else {
        wcscat(pattern, L"\\*");
    }

    fs_dir_t *dir = (fs_dir_t *)calloc(1, sizeof(*dir));
    if (!dir) return NULL;

    dir->handle = FindFirstFileW(pattern, &dir->fdata);
    if (dir->handle == INVALID_HANDLE_VALUE) {
        free(dir);
        return NULL;
    }
    dir->first_pending = true;
    return dir;
}

int fs_readdir_utf8(fs_dir_t *dir, fs_dirent_t *entry) {
    if (!dir || !entry) return -1;
    while (1) {
        if (dir->first_pending) {
            dir->first_pending = false;
        } else {
            if (!FindNextFileW(dir->handle, &dir->fdata)) {
                return 0; /* End of directory */
            }
        }
        if (wcscmp(dir->fdata.cFileName, L".") == 0 ||
            wcscmp(dir->fdata.cFileName, L"..") == 0) {
            continue;
        }
        if (wide_to_utf8(dir->fdata.cFileName, entry->name, sizeof(entry->name)) != 0) {
            continue;
        }
        entry->is_dir = (dir->fdata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        ULARGE_INTEGER sz;
        sz.LowPart = dir->fdata.nFileSizeLow;
        sz.HighPart = dir->fdata.nFileSizeHigh;
        entry->size = entry->is_dir ? 0 : (uint64_t)sz.QuadPart;
        entry->mtime = filetime_to_unix(dir->fdata.ftLastWriteTime);
        return 1;
    }
}

void fs_closedir_utf8(fs_dir_t *dir) {
    if (!dir) return;
    if (dir->handle != INVALID_HANDLE_VALUE) {
        FindClose(dir->handle);
    }
    free(dir);
}

int platform_get_exe_dir(char *out_buf, size_t out_sz) {
    wchar_t wpath[CFFS_MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, wpath, CFFS_MAX_PATH);
    if (len == 0 || len >= CFFS_MAX_PATH) return -1;
    wchar_t *slash = wcsrchr(wpath, L'\\');
    if (slash) *slash = L'\0';
    return wide_to_utf8(wpath, out_buf, (int)out_sz);
}

int platform_power_action(bool restart) {
    wchar_t command[128];
    swprintf(command, sizeof(command) / sizeof(command[0]),
             L"shutdown.exe %ls /t 5 /f /d p:0:0",
             restart ? L"/r" : L"/s");
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) return -1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

#else /* POSIX (Linux / macOS) */

#include <dirent.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

struct fs_dir_s {
    DIR *dp;
    char base_path[CFFS_MAX_PATH];
};

int platform_init(void) {
    signal(SIGPIPE, SIG_IGN);
    return 0;
}

void platform_cleanup(void) {}

void sock_close(sock_t s) {
    if (s >= 0) close(s);
}

int sock_set_timeouts(sock_t s, int timeout_ms) {
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return 0;
}

void cffs_mutex_init(cffs_mutex_t *m) { pthread_mutex_init(m, NULL); }
void cffs_mutex_lock(cffs_mutex_t *m) { pthread_mutex_lock(m); }
void cffs_mutex_unlock(cffs_mutex_t *m) { pthread_mutex_unlock(m); }
void cffs_mutex_destroy(cffs_mutex_t *m) { pthread_mutex_destroy(m); }

typedef struct {
    void (*fn)(void *);
    void *arg;
} posix_thread_ctx_t;

static void *posix_thread_entry(void *param) {
    posix_thread_ctx_t *ctx = (posix_thread_ctx_t *)param;
    void (*fn)(void *) = ctx->fn;
    void *arg = ctx->arg;
    free(ctx);
    fn(arg);
    return NULL;
}

int cffs_thread_detach_spawn(void (*fn)(void *), void *arg) {
    posix_thread_ctx_t *ctx = (posix_thread_ctx_t *)malloc(sizeof(*ctx));
    if (!ctx) return -1;
    ctx->fn = fn;
    ctx->arg = arg;
    pthread_t tid;
    if (pthread_create(&tid, NULL, posix_thread_entry, ctx) != 0) {
        free(ctx);
        return -1;
    }
    pthread_detach(tid);
    return 0;
}

int fs_stat_utf8(const char *utf8_path, fs_info_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    struct stat st;
    if (stat(utf8_path, &st) != 0) return -1;
    out->exists = true;
    out->is_dir = S_ISDIR(st.st_mode);
    out->size = out->is_dir ? 0 : (uint64_t)st.st_size;
    out->mtime = (int64_t)st.st_mtime;
    return 0;
}

/* Lexical normalization when target file doesn't exist yet (e.g. upload/mkdir) */
int fs_canonicalize_utf8(const char *utf8_path, char *out_buf, size_t out_sz) {
    if (!utf8_path || !out_buf || out_sz < 2) return -1;

    /* realpath(path, buf) may write PATH_MAX bytes, which can exceed a
     * CFFS_MAX_PATH buffer; ask glibc to allocate instead and copy with a
     * length check. */
    char *resolved = realpath(utf8_path, NULL);
    if (resolved) {
        size_t len = strlen(resolved);
        while (len > 1 && resolved[len - 1] == '/') {
            resolved[--len] = '\0';
        }
        int rc = (len + 1 > out_sz) ? -1 : 0;
        if (rc == 0) memcpy(out_buf, resolved, len + 1);
        free(resolved);
        return rc;
    }

    /* If final component does not exist yet, resolve parent + append leaf */
    char tmp[CFFS_MAX_PATH];
    if (strlen(utf8_path) >= sizeof(tmp)) return -1;
    strcpy(tmp, utf8_path);
    size_t tlen = strlen(tmp);
    while (tlen > 1 && tmp[tlen - 1] == '/') {
        tmp[--tlen] = '\0';
    }
    char *slash = strrchr(tmp, '/');
    if (!slash) return -1;

    const char *leaf = slash + 1;
    if (strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0 || *leaf == '\0') {
        return -1;
    }

    char *parent_buf = NULL;
    if (slash == tmp) {
        parent_buf = (char *)"/";
    } else {
        *slash = '\0';
        parent_buf = realpath(tmp, NULL);
        if (!parent_buf) return -1;
    }

    int n = snprintf(out_buf, out_sz, "%s%s%s",
                     parent_buf,
                     (strcmp(parent_buf, "/") == 0) ? "" : "/",
                     leaf);
    if (parent_buf != (char *)"/") free(parent_buf);
    return (n > 0 && (size_t)n < out_sz) ? 0 : -1;
}

FILE *fs_fopen_utf8(const char *utf8_path, const char *mode) {
    return fopen(utf8_path, mode);
}

int fs_fseek64(FILE *fp, uint64_t offset, int origin) {
    return fseeko(fp, (off_t)offset, origin);
}

int64_t fs_ftell64(FILE *fp) {
    return (int64_t)ftello(fp);
}

int fs_truncate_here(FILE *fp) {
    if (!fp) return -1;
    fflush(fp);
    return ftruncate(fileno(fp), (off_t)ftello(fp)) == 0 ? 0 : -1;
}

int64_t platform_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int platform_random_bytes(unsigned char *buf, size_t len) {
    if (!buf || len == 0) return 0;
    FILE *fp = fopen("/dev/urandom", "rb");
    if (!fp) return -1;
    size_t got = fread(buf, 1, len, fp);
    fclose(fp);
    return (got == len) ? 0 : -1;
}

int fs_mkdir_utf8(const char *utf8_path) {
    return mkdir(utf8_path, 0755);
}

int fs_remove_utf8(const char *utf8_path) {
    struct stat st;
    if (lstat(utf8_path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) return rmdir(utf8_path);
    return unlink(utf8_path);
}

int fs_rename_utf8(const char *old_utf8, const char *new_utf8) {
    return rename(old_utf8, new_utf8) == 0 ? 0 : -1;
}

fs_dir_t *fs_opendir_utf8(const char *utf8_path) {
    DIR *dp = opendir(utf8_path);
    if (!dp) return NULL;
    fs_dir_t *dir = (fs_dir_t *)calloc(1, sizeof(*dir));
    if (!dir) {
        closedir(dp);
        return NULL;
    }
    dir->dp = dp;
    snprintf(dir->base_path, sizeof(dir->base_path), "%s", utf8_path);
    return dir;
}

int fs_readdir_utf8(fs_dir_t *dir, fs_dirent_t *entry) {
    if (!dir || !entry) return -1;
    struct dirent *de;
    while ((de = readdir(dir->dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        snprintf(entry->name, sizeof(entry->name), "%s", de->d_name);
        char full[CFFS_MAX_PATH + 512];
        snprintf(full, sizeof(full), "%s/%s", dir->base_path, de->d_name);
        fs_info_t info;
        if (fs_stat_utf8(full, &info) == 0) {
            entry->is_dir = info.is_dir;
            entry->size = info.size;
            entry->mtime = info.mtime;
        } else {
            entry->is_dir = false;
            entry->size = 0;
            entry->mtime = 0;
        }
        return 1;
    }
    return 0;
}

void fs_closedir_utf8(fs_dir_t *dir) {
    if (!dir) return;
    if (dir->dp) closedir(dir->dp);
    free(dir);
}

int platform_get_exe_dir(char *out_buf, size_t out_sz) {
    char buf[CFFS_MAX_PATH];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        char *slash = strrchr(buf, '/');
        if (slash) *slash = '\0';
        snprintf(out_buf, out_sz, "%s", buf);
        return 0;
    }
    if (getcwd(out_buf, out_sz) != NULL) return 0;
    return -1;
}

int platform_power_action(bool restart) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        sleep(5);
        if (restart) {
            execl("/sbin/shutdown", "shutdown", "-r", "now", (char *)NULL);
        } else {
            execl("/sbin/shutdown", "shutdown", "-h", "now", (char *)NULL);
        }
        _exit(127);
    }
    return 0;
}

#endif
