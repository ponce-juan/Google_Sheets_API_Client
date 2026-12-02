#ifndef TLS_H
#define TLS_H

#include <stddef.h>
#include <sys/types.h>

/*
 * Capa TLS (T4) sobre un socket TCP ya conectado (ver net.h).
 *
 * Responsabilidades:
 *   - Handshake TLS (mínimo TLS 1.2).
 *   - Verificar el certificado del servidor y que corresponda al nombre pedido.
 *   - Enviar y recibir datos cifrados.
 *
 * El descriptor NO pertenece a este módulo: tls_close() no lo cierra.
 * Quien lo abrió con net_tcp_connect() lo cierra con net_close().
 */

#define TLS_ERR_LEN 256

typedef struct tls_conn tls_conn_t;

/*
 * Inicia TLS sobre fd.
 *   hostname : nombre esperado del servidor (ej. "sheets.googleapis.com").
 *              Se usa para SNI y para validar el certificado.
 *   ca_file  : archivo PEM con la CA de confianza, o NULL para usar los
 *              certificados raíz del sistema. NULL es lo normal; el archivo
 *              se usa en los tests con un certificado propio.
 *   err      : buffer (TLS_ERR_LEN bytes) para el mensaje de error, o NULL.
 * Devuelve la conexión o NULL si falla (handshake o certificado inválido).
 */
tls_conn_t *tls_connect(int fd, const char *hostname, const char *ca_file,
                        char *err);

/* Escribe exactamente len bytes. Devuelve len, o -1 si hay error. */
ssize_t tls_write_all(tls_conn_t *c, const void *buf, size_t len);

/* Lee hasta len bytes. Devuelve los bytes leídos, 0 si el servidor cerró
 * la conexión, o -1 si hay error (incluye timeout). */
ssize_t tls_read(tls_conn_t *c, void *buf, size_t len);

/* Versión de TLS y cifrado negociados (ej. "TLSv1.3", "TLS_AES_256_GCM_SHA384").
 * Las cadenas pertenecen a OpenSSL: no se liberan. */
const char *tls_version(const tls_conn_t *c);
const char *tls_cipher(const tls_conn_t *c);

/* Cierra la sesión TLS y libera la memoria. Acepta NULL. No cierra el fd. */
void tls_close(tls_conn_t *c);

#endif