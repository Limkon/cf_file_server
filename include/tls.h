#ifndef CFFS_TLS_H
#define CFFS_TLS_H

#include "platform.h"
#include <stdbool.h>
#include <stddef.h>

/* Optional TLS transport. When the build links OpenSSL (CFFS_HAVE_TLS) the
 * server can serve HTTPS on the LAN; otherwise every call fails cleanly and
 * the server keeps speaking plain HTTP. The HTTP layer only ever calls
 * tls_read/tls_write, so enabling TLS never changes request handling. */

bool tls_available(void);

/* Load certificate + key (PEM). Returns 0 on success and fills err on failure. */
int tls_context_init(const char *cert_file, const char *key_file, char *err, size_t err_size);

/* Wrap a freshly accepted socket. NULL means the handshake failed. */
void *tls_accept_session(sock_t client);

void tls_close_session(void *session);

/* Same contract as recv()/send(). */
int tls_read(void *session, char *buf, int len);
int tls_write(void *session, const char *buf, int len);

void tls_context_free(void);

#endif /* CFFS_TLS_H */
