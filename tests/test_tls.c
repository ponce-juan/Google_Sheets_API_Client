/*
 * test_tls.c - Tests del módulo TLS (T4), sin salir a internet.
 * Se ejecutan con: make test (desde la raíz del proyecto)
 *
 * Cada test levanta un servidor en 127.0.0.1 como proceso hijo (fork) con el
 * certificado de prueba de tests/fixtures/. Ese certificado es autofirmado y
 * solo sirve para estas pruebas.
 */

#include "net.h"
#include "tls.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

#define CERT "tests/fixtures/test_cert.pem"
#define KEY "tests/fixtures/test_key.pem"

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "FALLO %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                       \
        }                                                                  \
    } while (0)

typedef enum { SRV_TLS_ECO, SRV_TEXTO_PLANO } srv_mode_t;

/* Hijo: atiende UNA conexión y termina. */
static void server_child(int lfd, srv_mode_t mode)
{
    int cfd = accept(lfd, NULL, NULL);
    if (cfd < 0)
        _exit(1);

    if (mode == SRV_TEXTO_PLANO) {
        /* Responde como un servidor HTTP sin TLS. */
        const char *msg = "HTTP/1.1 200 OK\r\n\r\n";
        if (write(cfd, msg, strlen(msg)) < 0)
            _exit(1);
        close(cfd);
        _exit(0);
    }

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == NULL ||
        SSL_CTX_use_certificate_file(ctx, CERT, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, KEY, SSL_FILETYPE_PEM) != 1)
        _exit(2);

    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, cfd);
    if (SSL_accept(ssl) == 1) { /* si el cliente rechaza el certificado, falla acá */
        char buf[256];
        int n = SSL_read(ssl, buf, sizeof buf);
        if (n > 0)
            SSL_write(ssl, buf, n); /* eco */
        SSL_shutdown(ssl);
    }
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(cfd);
    _exit(0);
}

/* Padre: abre el puerto, lanza el hijo y devuelve su pid. */
static pid_t start_server(srv_mode_t mode, char port_str[8])
{
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&addr, sizeof addr) == 0);
    CHECK(listen(lfd, 5) == 0);

    socklen_t len = sizeof addr;
    CHECK(getsockname(lfd, (struct sockaddr *)&addr, &len) == 0);
    snprintf(port_str, 8, "%u", (unsigned)ntohs(addr.sin_port));

    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0)
        server_child(lfd, mode); /* no vuelve */
    close(lfd);
    return pid;
}

static void stop_server(pid_t pid)
{
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
}

static void test_handshake_y_eco(void)
{
    char port[8], err[TLS_ERR_LEN];
    pid_t srv = start_server(SRV_TLS_ECO, port);

    net_info_t info;
    int fd = net_tcp_connect("127.0.0.1", port, 5, &info);
    CHECK(fd >= 0);

    tls_conn_t *c = tls_connect(fd, "localhost", CERT, err);
    CHECK(c != NULL);
    CHECK(err[0] == '\0');
    CHECK(strncmp(tls_version(c), "TLSv1.", 6) == 0); /* 1.2 o superior */
    CHECK(strlen(tls_cipher(c)) > 0);

    CHECK(tls_write_all(c, "hola tls", 8) == 8);
    char buf[32] = {0};
    CHECK(tls_read(c, buf, sizeof buf) == 8);
    CHECK(strcmp(buf, "hola tls") == 0);

    /* El servidor ya cerró: lectura devuelve 0 (fin ordenado), no error. */
    CHECK(tls_read(c, buf, sizeof buf) == 0);

    printf("ok  - handshake y eco cifrado (%s, %s)\n", tls_version(c),
           tls_cipher(c));
    tls_close(c);
    net_close(fd);
    stop_server(srv);
}

static void test_certificado_no_confiable(void)
{
    char port[8], err[TLS_ERR_LEN];
    pid_t srv = start_server(SRV_TLS_ECO, port);

    net_info_t info;
    int fd = net_tcp_connect("127.0.0.1", port, 5, &info);
    CHECK(fd >= 0);

    /* Sin ca_file se usan las raíces del sistema: el certificado de prueba
     * (autofirmado) no está ahí y debe rechazarse. */
    tls_conn_t *c = tls_connect(fd, "localhost", NULL, err);
    CHECK(c == NULL);
    CHECK(strstr(err, "certificado no válido") != NULL);
    printf("ok  - certificado no confiable: se rechaza (%s)\n", err);

    net_close(fd);
    stop_server(srv);
}

static void test_nombre_distinto(void)
{
    char port[8], err[TLS_ERR_LEN];
    pid_t srv = start_server(SRV_TLS_ECO, port);

    net_info_t info;
    int fd = net_tcp_connect("127.0.0.1", port, 5, &info);
    CHECK(fd >= 0);

    /* El certificado es de "localhost": pedirlo como otro nombre debe fallar,
     * aunque la CA sea de confianza. Evita que alguien se haga pasar por Google. */
    tls_conn_t *c = tls_connect(fd, "otro.example.com", CERT, err);
    CHECK(c == NULL);
    CHECK(strstr(err, "certificado no válido") != NULL);
    printf("ok  - nombre distinto al del certificado: se rechaza (%s)\n", err);

    net_close(fd);
    stop_server(srv);
}

static void test_servidor_sin_tls(void)
{
    char port[8], err[TLS_ERR_LEN];
    pid_t srv = start_server(SRV_TEXTO_PLANO, port);

    net_info_t info;
    int fd = net_tcp_connect("127.0.0.1", port, 5, &info);
    CHECK(fd >= 0);

    tls_conn_t *c = tls_connect(fd, "localhost", CERT, err);
    CHECK(c == NULL);
    CHECK(strstr(err, "handshake TLS") != NULL);
    printf("ok  - servidor que no habla TLS: falla el handshake (%s)\n", err);

    net_close(fd);
    stop_server(srv);
}

static void test_argumentos_invalidos(void)
{
    char err[TLS_ERR_LEN];
    CHECK(tls_connect(-1, "localhost", NULL, err) == NULL);
    CHECK(strstr(err, "argumentos") != NULL);
    CHECK(tls_connect(3, NULL, NULL, err) == NULL);
    CHECK(tls_connect(3, "", NULL, NULL) == NULL); /* err NULL permitido */
    CHECK(tls_write_all(NULL, "x", 1) == -1);
    CHECK(tls_read(NULL, err, 1) == -1);
    tls_close(NULL); /* no debe romper */
    printf("ok  - argumentos inválidos y conexión nula\n");
}

int main(void)
{
    /* Escribir en un socket cerrado no debe matar el programa. */
    signal(SIGPIPE, SIG_IGN);

    test_handshake_y_eco();
    test_certificado_no_confiable();
    test_nombre_distinto();
    test_servidor_sin_tls();
    test_argumentos_invalidos();
    printf("\nTodos los tests de TLS pasaron.\n");
    return 0;
}