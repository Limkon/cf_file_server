#ifndef CFFS_LOG_H
#define CFFS_LOG_H

#include <stddef.h>

/* Runtime diagnostic log.
 *
 * Why this exists: the Windows build is linked with -mwindows, so the
 * executable has NO console. Every fprintf(stderr, ...) breadcrumb -- including
 * "[上传] 接收完成 x: N 字节 / X 秒" which is the only way to tell a slow link
 * from a slow program -- was written to a handle that does not exist in a GUI
 * process. The user reported "日志打开了，但是没有生成日志" and was right: there
 * was no log FILE at all, only console output.
 *
 * log_init() opens it next to config.ini as "server.log", capped at 4MB with one
 * rotation, and mirrors everything to stderr when a console happens to exist
 * (Linux, or a Windows build started from cmd). log_msg() is the single entry
 * point; it is mutex-guarded because uploads finish on detached threads.
 *
 * If the file cannot be opened the program keeps working -- logging must never
 * be a reason for an upload to fail.
 */
void log_init(const char *config_file_path);
void log_shutdown(void);
void log_msg(const char *fmt, ...);

/* Path of the active log file, or "" when logging is unavailable. */
const char *log_path(void);

#endif /* CFFS_LOG_H */
