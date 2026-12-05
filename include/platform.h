#ifndef CFFS_PLATFORM_H
#define CFFS_PLATFORM_H

#ifndef _WIN32
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET sock_t;
#define INVALID_SOCK INVALID_SOCKET
#define PATH_SEP_CHAR '\\'
#define PATH_SEP_STR "\\"
typedef CRITICAL_SECTION cffs_mutex_t;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCK (-1)
#define PATH_SEP_CHAR '/'
#define PATH_SEP_STR "/"
typedef pthread_mutex_t cffs_mutex_t;
#endif

#define CFFS_MAX_PATH 2048
#define CFFS_MAX_NAME 512

typedef struct {
    bool exists;
    bool is_dir;
    uint64_t size;
    int64_t mtime;
} fs_info_t;

typedef struct {
    char name[CFFS_MAX_NAME];
    bool is_dir;
    uint64_t size;
    int64_t mtime;
} fs_dirent_t;

typedef struct fs_dir_s fs_dir_t;

/* Network & Console initialization */
int platform_init(void);
void platform_cleanup(void);
void sock_close(sock_t s);
int sock_set_timeouts(sock_t s, int timeout_ms);
/* Monotonic wall-clock milliseconds. Unlike clock(), it keeps counting while
 * the thread blocks on a socket, which is what an upload-throughput figure
 * needs. Only differences are meaningful. */
int64_t platform_monotonic_ms(void);
/* Cryptographically strong random bytes (CSPRNG). Returns 0 on success. */
int platform_random_bytes(unsigned char *buf, size_t len);

/* Threading & Mutex */
void cffs_mutex_init(cffs_mutex_t *m);
void cffs_mutex_lock(cffs_mutex_t *m);
void cffs_mutex_unlock(cffs_mutex_t *m);
void cffs_mutex_destroy(cffs_mutex_t *m);
int cffs_thread_detach_spawn(void (*fn)(void *), void *arg);

/* UTF-8 Cross-Platform 64-bit File & Directory Operations */
int fs_stat_utf8(const char *utf8_path, fs_info_t *out);
int fs_canonicalize_utf8(const char *utf8_path, char *out_buf, size_t out_sz);
FILE *fs_fopen_utf8(const char *utf8_path, const char *mode);
int fs_fseek64(FILE *fp, uint64_t offset, int origin);
int64_t fs_ftell64(FILE *fp);
/* Cut the file off at its current position. Chunked uploads call this after a
 * finished file so a stale, longer file with the same name cannot leave its
 * tail behind ("newfile" shorter than "oldfile" used to keep the old bytes). */
int fs_truncate_here(FILE *fp);
int fs_mkdir_utf8(const char *utf8_path);
int fs_remove_utf8(const char *utf8_path);
/* Rename/move within the same volume (fails if destination exists on Windows). */
int fs_rename_utf8(const char *old_utf8, const char *new_utf8);

/* Directory Enumeration */
fs_dir_t *fs_opendir_utf8(const char *utf8_path);
int fs_readdir_utf8(fs_dir_t *dir, fs_dirent_t *entry);
void fs_closedir_utf8(fs_dir_t *dir);

/* Executable directory helper (for locating config.ini next to .exe) */
int platform_get_exe_dir(char *out_buf, size_t out_sz);

/* Schedule a system shutdown/restart after a short delay. */
int platform_power_action(bool restart);

#endif /* CFFS_PLATFORM_H */
