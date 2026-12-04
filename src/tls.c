#include "tls.h"

#include <stdio.h>
#include <string.h>

#ifdef CFFS_HAVE_TLS

#include <openssl/err.h>
#include <openssl/ssl.h>

static SSL_CTX *g_ctx = NULL;

bool tls_available(void) {
    return true;
}

int tls_context_init(const char *cert_file, const char *key_file, char *err, size_t err_size) {
    if (!cert_file || !key_file || cert_file[0] == '\0' || key_file[0] == '\0') {
        if (err && err_size) snprintf(err, err_size, "证书或私钥路径为空");
        return -1;
    }
    if (g_ctx) {
        SSL_CTX_free(g_ctx);
        g_ctx = NULL;
    }
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx) {
        if (err && err_size) snprintf(err, err_size, "无法创建 TLS 上下文");
        return -1;
    }
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE |
                          SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    /* Certificate chain + key load in one call so a mismatched pair fails here. */
    if (SSL_CTX_use_certificate_chain_file(ctx, cert_file) != 1) {
        if (err && err_size) {
            snprintf(err, err_size, "无法读取证书文件: %s", cert_file);
        }
        SSL_CTX_free(ctx);
        return -1;
    }
    if (SSL_CTX_use_PrivateKey_file(ctx, key_file, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        if (err && err_size) {
            snprintf(err, err_size, "私钥无效或与证书不匹配: %s", key_file);
        }
        SSL_CTX_free(ctx);
        return -1;
    }
    g_ctx = ctx;
    return 0;
}

void *tls_accept_session(sock_t client) {
    if (!g_ctx) return NULL;
    SSL *ssl = SSL_new(g_ctx);
    if (!ssl) return NULL;
    if (SSL_set_fd(ssl, (int)client) != 1) {
        SSL_free(ssl);
        return NULL;
    }
    if (SSL_accept(ssl) != 1) {
        SSL_free(ssl);
        return NULL;
    }
    return ssl;
}

void tls_close_session(void *session) {
    if (!session) return;
    SSL *ssl = (SSL *)session;
    SSL_shutdown(ssl);
    SSL_free(ssl);
}

int tls_read(void *session, char *buf, int len) {
    if (!session || len <= 0) return -1;
    int n = SSL_read((SSL *)session, buf, len);
    if (n > 0) return n;
    int e = SSL_get_error((SSL *)session, n);
    if (e == SSL_ERROR_ZERO_RETURN) return 0;
    return -1;
}

int tls_write(void *session, const char *buf, int len) {
    if (!session || len <= 0) return -1;
    int n = SSL_write((SSL *)session, buf, len);
    if (n > 0) return n;
    return -1;
}

void tls_context_free(void) {
    if (g_ctx) {
        SSL_CTX_free(g_ctx);
        g_ctx = NULL;
    }
}

#else /* !CFFS_HAVE_TLS */

/* Stubs keep the HTTP layer free of #ifdef noise on builds without OpenSSL. */
bool tls_available(void) {
    return false;
}

int tls_context_init(const char *cert_file, const char *key_file, char *err, size_t err_size) {
    (void)cert_file;
    (void)key_file;
    if (err && err_size) snprintf(err, err_size, "本次编译未包含 OpenSSL，无法启用 HTTPS");
    return -1;
}

void *tls_accept_session(sock_t client) {
    (void)client;
    return NULL;
}

void tls_close_session(void *session) {
    (void)session;
}

int tls_read(void *session, char *buf, int len) {
    (void)session; (void)buf; (void)len;
    return -1;
}

int tls_write(void *session, const char *buf, int len) {
    (void)session; (void)buf; (void)len;
    return -1;
}

void tls_context_free(void) {
}

#endif /* CFFS_HAVE_TLS */
