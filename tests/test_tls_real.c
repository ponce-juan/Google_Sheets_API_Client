/*
 * test_tls_real.c - Prueba MANUAL contra internet (T4).
 * Se ejecuta con: make test-red
 *
 * Abre TCP + TLS contra sheets.googleapis.com:443, verificando el certificado
 * con las raíces del sistema, y pide "/" por HTTP/1.1 para ver la primera
 * línea de la respuesta. Un 404 o similar es esperado: lo que se prueba es
 * que el canal cifrado funciona, no la API.
 * Opcional: ./build/test_tls_real <host> <puerto>
 */

#include "net.h"
#include "tls.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *host = argc > 1 ? argv[1] : "sheets.googleapis.com";
    const char *port = argc > 2 ? argv[2] : "443";

    signal(SIGPIPE, SIG_IGN);

    net_info_t info;
    int fd = net_tcp_connect(host, port, 10, &info);
    if (fd < 0) {
        fprintf(stderr, "No se pudo conectar a %s:%s -> %s\n", host, port,
                info.error);
        return 1;
    }

    char err[TLS_ERR_LEN];
    tls_conn_t *c = tls_connect(fd, host, NULL, err);
    if (c == NULL) {
        fprintf(stderr, "TLS falló con %s -> %s\n", host, err);
        net_close(fd);
        return 1;
    }
    printf("TLS establecido con %s (IPv4 %s)\n", host, info.ip);
    printf("  versión: %s\n", tls_version(c));
    printf("  cifrado: %s\n", tls_cipher(c));
    printf("  certificado verificado contra las raíces del sistema\n");

    char req[256];
    //Respuesta esperada 400 Bad Request 
    //Solicito / sin la API Key para probar el canal
    int n = snprintf(req, sizeof req,
                    "GET / HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
                    host);
    if (tls_write_all(c, req, (size_t)n) != n) {
        fprintf(stderr, "No se pudo enviar el pedido\n");
        tls_close(c);
        net_close(fd);
        return 1;
    }

    char buf[1024];
    ssize_t got = tls_read(c, buf, sizeof buf - 1);
    if (got <= 0) {
        fprintf(stderr, "No se recibió respuesta\n");
        tls_close(c);
        net_close(fd);
        return 1;
    }
    buf[got] = '\0';
    char *eol = strstr(buf, "\r\n");
    if (eol != NULL)
        *eol = '\0';
    printf("  primera línea de la respuesta: %s\n", buf);

    tls_close(c);
    net_close(fd);
    return 0;
}