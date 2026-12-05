#ifndef CFFS_AUDIT_H
#define CFFS_AUDIT_H

#include "config.h"
#include <stddef.h>

/* ---- Operation audit log ----
 * Appends one line per significant event to "audit.log" next to the config
 * file (single ".1" backup kept when the file exceeds 4 MB). All entry
 * points are thread-safe and no-ops when cfg->enable_audit_log is false.
 *
 * Logged events: login failures (with credentials), uploads, mkdir,
 * deletes (success + password failures), power actions (success +
 * password failures), mount add/remove, batch zip downloads.
 * Plain file downloads/views are intentionally not logged (too noisy).
 */
void audit_init(void);

/* Resolve the audit log path (config dir + "audit.log"). */
void audit_get_path(const server_config_t *cfg, char *out, size_t out_sz);

/* op: e.g. "AUTH", "UPLOAD", "MKDIR", "DELETE", "POWER", "MOUNT", "ZIP".
 * detail/result: short free text; control characters are sanitized. */
void audit_log(const server_config_t *cfg, const char *client_ip, const char *user,
               const char *op, const char *detail, const char *result);

/* Remember the log location for callers that run without a config pointer
 * (the detached thread that finishes an upload). */
void audit_set_target(const server_config_t *cfg);
void audit_log_simple(const char *client_ip, const char *user, const char *op,
                      const char *detail, const char *result);

#endif /* CFFS_AUDIT_H */
