#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>

#include "tls.h"

/*
 * HTTP/1.1 mínimo (T5): lo justo para un GET a la API de Google Sheets.
 *   - Extraer el spreadsheetId de una URL o de un ID pelado.
 *   - Armar el pedido GET /v4/spreadsheets/{id}?key=...
 *   - Leer la respuesta (Content-Length, chunked o hasta el cierre).
 *
 * La API Key viaja en la URL del pedido (así lo exige Google con key=...).
 * Este módulo NUNCA la copia a mensajes de error ni la imprime.
 */

#define HTTP_ERR_LEN 200
#define HTTP_ID_MAX 128                         /* tamaño del buffer del ID */
#define HTTP_MAX_RESPONSE (8 * 1024 * 1024)     /* tope de respuesta: 8 MiB */

typedef struct {
    int status;        /* código HTTP, ej. 200 */
    char *body;        /* cuerpo (terminado en '\0'); liberar con http_response_free */
    size_t body_len;
} http_response_t;

/*
 * Obtiene el spreadsheetId. Acepta:
 *   - un ID pelado:  1A2b3C...
 *   - una URL:       https://docs.google.com/spreadsheets/d/<ID>/edit#gid=0
 * Devuelve 0 y copia el ID en id (HTTP_ID_MAX bytes), o -1 si la entrada no sirve.
 */
int http_extract_spreadsheet_id(const char *input, char *id, size_t idlen);

/*
 * Arma el pedido completo (línea de pedido + encabezados). Devuelve su largo,
 * o -1 si algún dato tiene caracteres no permitidos o no entra en out.
 * Rechaza ID, key y host con caracteres raros (evita inyectar encabezados).
 */
int http_build_request(char *out, size_t outlen, const char *host,
                       const char *spreadsheet_id, const char *api_key);

/*
 * Interpreta una respuesta ya recibida. eof indica si el servidor cerró la
 * conexión (necesario cuando la respuesta no declara su largo).
 * Devuelve 0 y completa resp, o -1 con el motivo en err (HTTP_ERR_LEN bytes).
 */
int http_parse_response(const char *raw, size_t len, int eof,
                        http_response_t *resp, char *err);

void http_response_free(http_response_t *resp);

/* Envía el pedido por la conexión TLS y lee la respuesta completa. */
int http_get(tls_conn_t *conn, const char *host, const char *spreadsheet_id,
             const char *api_key, http_response_t *resp, char *err);

#endif