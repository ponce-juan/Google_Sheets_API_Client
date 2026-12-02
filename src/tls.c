#include "tls.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>

struct tls_conn {
    SSL_CTX *ctx;
    SSL *ssl;
};

static void set_err(char *err, const char *fmt, const char *detail)
{
    if (err != NULL)
        snprintf(err, TLS_ERR_LEN, fmt, detail);
}

/* Última falla de OpenSSL como texto (vacío si no hay ninguna pendiente). */
static void openssl_error_text(char *out, size_t len)
{
    unsigned long e = ERR_get_error();
    if (e != 0)
        ERR_error_string_n(e, out, len);
    else
        snprintf(out, len, "error desconocido");
    ERR_clear_error();
}

static void free_conn(tls_conn_t *c)
{
    if (c == NULL)
        return;
    if (c->ssl != NULL)
        SSL_free(c->ssl);
    if (c->ctx != NULL)
        SSL_CTX_free(c->ctx);
    free(c);
}

tls_conn_t *tls_connect(int fd, const char *hostname, const char *ca_file,
                        char *err)
{
    char detail[TLS_ERR_LEN / 2]; /* más corto que err: cabe dentro del mensaje final */

    if (err != NULL)
        err[0] = '\0';
    if (fd < 0 || hostname == NULL || hostname[0] == '\0') {
        set_err(err, "TLS: %s", "argumentos inválidos");
        return NULL;
    }

    tls_conn_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        set_err(err, "TLS: %s", "sin memoria");
        return NULL;
    }

    /* 1. Contexto: reglas generales (versión mínima y certificados de confianza). */
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (c->ctx == NULL) {
        openssl_error_text(detail, sizeof detail);
        set_err(err, "TLS: no se pudo crear el contexto (%s)", detail);
        free_conn(c);
        return NULL;
    }
    SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION);

    int loaded = (ca_file != NULL)
                     ? SSL_CTX_load_verify_locations(c->ctx, ca_file, NULL)
                     : SSL_CTX_set_default_verify_paths(c->ctx);
    if (loaded != 1) {
        openssl_error_text(detail, sizeof detail);
        set_err(err, "TLS: no se pudieron cargar los certificados de confianza (%s)",
                detail);
        free_conn(c);
        return NULL;
    }

    /* Si el certificado no es válido, el handshake debe fallar. */
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);

    /* 2. Sesión sobre el socket. */
    c->ssl = SSL_new(c->ctx);
    if (c->ssl == NULL || SSL_set_fd(c->ssl, fd) != 1) {
        openssl_error_text(detail, sizeof detail);
        set_err(err, "TLS: no se pudo crear la sesión (%s)", detail);
        free_conn(c);
        return NULL;
    }

    /* SNI: le dice al servidor qué nombre buscamos (Google lo necesita). */
    SSL_set_tlsext_host_name(c->ssl, hostname);
    /* El certificado tiene que corresponder a este nombre. */
    if (SSL_set1_host(c->ssl, hostname) != 1) {
        set_err(err, "TLS: %s", "no se pudo fijar el nombre a verificar");
        free_conn(c);
        return NULL;
    }

    /* 3. Handshake. */
    int rc = SSL_connect(c->ssl);
    if (rc != 1) {
        int e = SSL_get_error(c->ssl, rc);
        long vr = SSL_get_verify_result(c->ssl);
        if (vr != X509_V_OK) {
            set_err(err, "certificado no válido: %s",
                    X509_verify_cert_error_string(vr));
        } else if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            /* El socket tiene timeout (SO_RCVTIMEO): acá significa que venció. */
            set_err(err, "TLS: %s", "tiempo de espera agotado en el handshake");
        } else {
            openssl_error_text(detail, sizeof detail);
            set_err(err, "handshake TLS: %s", detail);
        }
        ERR_clear_error();
        free_conn(c);
        return NULL;
    }
    return c;
}

ssize_t tls_write_all(tls_conn_t *c, const void *buf, size_t len)
{
    if (c == NULL || buf == NULL)
        return -1;

    const char *p = buf;
    size_t done = 0;
    while (done < len) {
        int n = SSL_write(c->ssl, p + done, (int)(len - done));
        if (n <= 0) {
            ERR_clear_error();
            return -1;
        }
        done += (size_t)n;
    }
    return (ssize_t)done;
}

ssize_t tls_read(tls_conn_t *c, void *buf, size_t len)
{
    if (c == NULL || buf == NULL || len == 0)
        return -1;

    errno = 0; /* para distinguir "no hubo error del sistema" más abajo */
    int n = SSL_read(c->ssl, buf, (int)len);
    if (n > 0)
        return n;

    int e = SSL_get_error(c->ssl, n);
    ERR_clear_error();
    if (e == SSL_ERROR_ZERO_RETURN)
        return 0; /* el servidor cerró la sesión de forma ordenada */
    /* Algunos servidores cierran el TCP sin el aviso final de TLS. Si el
     * sistema no reporta un error real, se trata como fin de datos. */
    if (e == SSL_ERROR_SYSCALL && errno == 0)
        return 0;
    return -1; /* error real o timeout de lectura */
}

const char *tls_version(const tls_conn_t *c)
{
    return (c != NULL) ? SSL_get_version(c->ssl) : "";
}

const char *tls_cipher(const tls_conn_t *c)
{
    return (c != NULL) ? SSL_get_cipher_name(c->ssl) : "";
}

void tls_close(tls_conn_t *c)
{
    if (c == NULL)
        return;
    SSL_shutdown(c->ssl); /* aviso de cierre al servidor (un solo intento) */
    ERR_clear_error();
    free_conn(c);
}