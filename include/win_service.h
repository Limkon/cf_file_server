#ifndef CFFS_WIN_SERVICE_H
#define CFFS_WIN_SERVICE_H

#ifdef _WIN32
#include <stdbool.h>

/* Handles --service/--install-service/--uninstall-service. Returns true when handled. */
bool win_service_handle_command_line(int *exit_code);
bool win_service_is_installed(void);
bool win_service_is_running(void);
int win_service_run_elevated_action(bool install);
#endif

#endif
