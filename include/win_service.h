#ifndef CFFS_WIN_SERVICE_H
#define CFFS_WIN_SERVICE_H

#ifdef _WIN32
#include <stdbool.h>

/* Handles --service/--install-service/--uninstall-service. Returns true when handled. */
/* Actions the desktop UI can ask the elevated helper to perform. */
#define WIN_SERVICE_ACTION_INSTALL   0
#define WIN_SERVICE_ACTION_UNINSTALL 1
#define WIN_SERVICE_ACTION_RESTART   2

/* Handles --service/--install-service/--uninstall-service/--restart-service. */
bool win_service_handle_command_line(int *exit_code);
bool win_service_is_installed(void);
bool win_service_is_running(void);
int win_service_run_elevated_action(int action);
#endif

#endif
