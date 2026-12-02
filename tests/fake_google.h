#ifndef FAKE_GOOGLE_H
#define FAKE_GOOGLE_H

/*
 * Servidor TLS falso que hace de "Google" en los tests (sin internet).
 *
 * Corre como proceso hijo en 127.0.0.1, con el certificado de prueba de
 * tests/fixtures/. Atiende n conexiones, una por cada respuesta armada:
 *   - lee el pedido hasta el fin de los encabezados,
 *   - le pasa al test la primera línea del pedido por un pipe,
 *   - envía la respuesta en partes (para probar la lectura incremental),
 *   - y cierra la conexión, o la deja abierta si hang = 1.
 */

#include "check.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <openssl/ssl.h>

#define FAKE_CERT "tests/fixtures/test_cert.pem"
#define FAKE_KEY "tests/fixtures/test_key.pem"
#define FAKE_MAX_PARTS 6

typedef struct {
    const char *parts[FAKE_MAX_PARTS]; /* trozos de la respuesta; termina en NULL */
    int hang;                          /* 1: no cierra la conexión al terminar */
} fake_reply_t;

static inline void fake_serve_one(SSL_CTX *ctx, int cfd, const fake_reply_t *rep,
                                  int req_fd)
{
    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, cfd);
    if (SSL_accept(ssl) == 1) {
        char req[4096];
        size_t got = 0;
        req[0] = '\0';
        while (got < sizeof req - 1 && strstr(req, "\r\n\r\n") == NULL) {
            int r = SSL_read(ssl, req + got, (int)(sizeof req - 1 - got));
            if (r <= 0)
                break;
            got += (size_t)r;
            req[got] = '\0';
        }
        char *eol = strstr(req, "\r\n");
        if (eol != NULL) {
            *eol = '\n';
            if (write(req_fd, req, (size_t)(eol - req) + 1) < 0)
                _exit(3);
        }

        for (int i = 0; i < FAKE_MAX_PARTS && rep->parts[i] != NULL; i++) {
            SSL_write(ssl, rep->parts[i], (int)strlen(rep->parts[i]));
            struct timespec pausa = {0, 20 * 1000 * 1000}; /* 20 ms */
            nanosleep(&pausa, NULL); /* los trozos llegan separados */
        }

        if (rep->hang) {
            char tmp[64];
            while (SSL_read(ssl, tmp, sizeof tmp) > 0) {
            }
        } else {
            SSL_shutdown(ssl);
        }
    }
    SSL_free(ssl);
}

static inline void fake_child(int lfd, const fake_reply_t *replies, int n, int req_fd)
{
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == NULL ||
        SSL_CTX_use_certificate_file(ctx, FAKE_CERT, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, FAKE_KEY, SSL_FILETYPE_PEM) != 1)
        _exit(2);

    for (int i = 0; i < n; i++) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0)
            _exit(1);
        fake_serve_one(ctx, cfd, &replies[i], req_fd);
        close(cfd);
    }
    SSL_CTX_free(ctx);
    _exit(0);
}

/*
 * Levanta el servidor. Devuelve el pid del hijo, deja el puerto en port y el
 * extremo de lectura del pipe (primeras líneas de los pedidos) en *req_fd.
 */
static inline pid_t fake_google_start(const fake_reply_t *replies, int n,
                                      char port[8], int *req_fd)
{
    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&addr, sizeof addr) == 0);
    CHECK(listen(lfd, 8) == 0);

    socklen_t len = sizeof addr;
    CHECK(getsockname(lfd, (struct sockaddr *)&addr, &len) == 0);
    snprintf(port, 8, "%u", (unsigned)ntohs(addr.sin_port));

    int pfd[2];
    CHECK(pipe(pfd) == 0);

    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(pfd[0]);
        fake_child(lfd, replies, n, pfd[1]); /* no vuelve */
    }
    close(lfd);
    close(pfd[1]);
    *req_fd = pfd[0];
    return pid;
}

/* Espera al hijo y cierra el pipe. */
static inline void fake_google_stop(pid_t pid, int req_fd)
{
    close(req_fd);
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
}

/* Lee una línea de pedido del pipe (sin '\n'). Devuelve 0 si había una. */
static inline int fake_google_read_request(int req_fd, char *line, size_t n)
{
    size_t i = 0;
    while (i + 1 < n) {
        char c;
        if (read(req_fd, &c, 1) != 1)
            return -1;
        if (c == '\n')
            break;
        line[i++] = c;
    }
    line[i] = '\0';
    return 0;
}

#endif