/*
 * test_http.c - Tests del módulo HTTP (T5), sin internet.
 * Se corren desde la raíz del proyecto (usan tests/fixtures/).
 */

#include "check.h"
#include "fake_google.h"
#include "http.h"
#include "net.h"
#include "tls.h"

#include <string.h>

#define ID "1A2b3C4d5E6f7G8h9I0jKlMnOpQrStUvWxYz_-abcdEF"
#define KEY "AIzaSyA-FakeKey_ParaTests0123456789abcd"

/* ---------- extracción del ID ---------- */

static void test_id_validos(void)
{
    struct {
        const char *entrada;
        const char *desc;
    } casos[] = {
        {ID, "ID pelado"},
        {"  " ID "\n", "ID pelado con espacios y salto de línea"},
        {"https://docs.google.com/spreadsheets/d/" ID "/edit#gid=0", "URL con /edit#gid"},
        {"https://docs.google.com/spreadsheets/d/" ID "/edit?usp=sharing", "URL con ?usp=sharing"},
        {"https://docs.google.com/spreadsheets/d/" ID, "URL sin nada después del ID"},
        {"https://docs.google.com/spreadsheets/d/" ID "/", "URL terminada en /"},
        {"http://docs.google.com/spreadsheets/d/" ID "/edit", "URL con http"},
        {"docs.google.com/spreadsheets/d/" ID "/edit", "URL sin esquema"},
        {"https://docs.google.com/spreadsheets/u/0/d/" ID "/edit", "URL con cuenta /u/0/"},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        char id[HTTP_ID_MAX];
        if (http_extract_spreadsheet_id(casos[i].entrada, id, sizeof id) != 0)
            fprintf(stderr, "no se aceptó: %s\n", casos[i].desc);
        CHECK(http_extract_spreadsheet_id(casos[i].entrada, id, sizeof id) == 0);
        CHECK(strcmp(id, ID) == 0);
    }
    printf("ok  - ID: %zu formas válidas (pelado y URLs) dan el mismo ID\n",
           sizeof casos / sizeof casos[0]);
}

static void test_id_invalidos(void)
{
    const char *malos[] = {
        "",
        "   ",
        "abc",                                                    /* muy corto */
        "1A2b3C4d5E6f7G8h9I0jKl mnOpQr",                          /* espacio adentro */
        "1A2b3C4d5E6f7G8h9I0jKl%20mnOpQr",                        /* % no permitido */
        "1A2b3C4d5E6f7G8h9I0jKlMnOpQr\r\nX-Evil: 1",              /* inyección de encabezado */
        "https://example.com/spreadsheets/d/" ID "/edit",         /* otro host */
        "https://docs.google.com.evil.com/spreadsheets/d/" ID,    /* host parecido */
        "https://docs.google.com/document/d/" ID "/edit",         /* no es una planilla */
        "https://docs.google.com/spreadsheets/" ID,               /* falta /d/ */
        "https://docs.google.com/spreadsheets/d/",                /* sin ID */
        "https://docs.google.com/spreadsheets/d/corto/edit",      /* ID muy corto */
        "https://docs.google.com/spreadsheets/d/..%2f..%2fetc",   /* caracteres raros */
        "ftp://docs.google.com/spreadsheets/d/" ID,               /* esquema no soportado */
    };
    char id[HTTP_ID_MAX];
    for (size_t i = 0; i < sizeof malos / sizeof malos[0]; i++) {
        if (http_extract_spreadsheet_id(malos[i], id, sizeof id) == 0)
            fprintf(stderr, "se aceptó una entrada inválida: %s\n", malos[i]);
        CHECK(http_extract_spreadsheet_id(malos[i], id, sizeof id) == -1);
    }
    CHECK(http_extract_spreadsheet_id(NULL, id, sizeof id) == -1);
    CHECK(http_extract_spreadsheet_id(ID, NULL, 0) == -1);
    CHECK(http_extract_spreadsheet_id(ID, id, 10) == -1); /* buffer chico */

    char muy_largo[300];
    memset(muy_largo, 'a', sizeof muy_largo - 1);
    muy_largo[sizeof muy_largo - 1] = '\0';
    CHECK(http_extract_spreadsheet_id(muy_largo, id, sizeof id) == -1);
    printf("ok  - ID: %zu entradas inválidas rechazadas\n",
           sizeof malos / sizeof malos[0] + 4);
}

/* ---------- pedido ---------- */

static void test_pedido(void)
{
    char req[1024];
    int n = http_build_request(req, sizeof req, "sheets.googleapis.com", ID, KEY);
    CHECK(n > 0 && (size_t)n == strlen(req));
    CHECK(strncmp(req, "GET /v4/spreadsheets/" ID "?key=" KEY " HTTP/1.1\r\n", 20) == 0);
    CHECK(strstr(req, "GET /v4/spreadsheets/" ID "?key=" KEY " HTTP/1.1\r\n") == req);
    CHECK(strstr(req, "\r\nHost: sheets.googleapis.com\r\n") != NULL);
    CHECK(strstr(req, "\r\nConnection: close\r\n") != NULL);
    CHECK(strstr(req, "\r\nAccept-Encoding: identity\r\n") != NULL);
    CHECK(strcmp(req + n - 4, "\r\n\r\n") == 0); /* termina con la línea en blanco */

    /* Datos con caracteres no permitidos: se rechazan (no se arma el pedido). */
    CHECK(http_build_request(req, sizeof req, "sheets.googleapis.com", ID,
                             "key con espacio y salto\r\nX: 1") == -1);
    CHECK(http_build_request(req, sizeof req, "sheets.googleapis.com", ID, "corta") == -1);
    CHECK(http_build_request(req, sizeof req, "sheets.googleapis.com", "id/../x", KEY) == -1);
    CHECK(http_build_request(req, sizeof req, "host\r\nX: y", ID, KEY) == -1);
    CHECK(http_build_request(req, sizeof req, "", ID, KEY) == -1);
    CHECK(http_build_request(req, 40, "sheets.googleapis.com", ID, KEY) == -1); /* no entra */
    CHECK(http_build_request(NULL, 0, "h.com", ID, KEY) == -1);
    printf("ok  - pedido GET bien formado; datos peligrosos rechazados\n");
}

/* ---------- respuesta ---------- */

static void parse_ok(const char *raw, int eof, int status, const char *body)
{
    http_response_t r;
    char err[HTTP_ERR_LEN];
    int rc = http_parse_response(raw, strlen(raw), eof, &r, err);
    if (rc != 0)
        fprintf(stderr, "error inesperado: %s\n", err);
    CHECK(rc == 0);
    CHECK(r.status == status);
    CHECK(strcmp(r.body, body) == 0);
    CHECK(r.body_len == strlen(body));
    http_response_free(&r);
}

static void parse_falla(const char *raw, int eof, const char *esperado)
{
    http_response_t r;
    char err[HTTP_ERR_LEN];
    CHECK(http_parse_response(raw, strlen(raw), eof, &r, err) == -1);
    if (strstr(err, esperado) == NULL)
        fprintf(stderr, "mensaje: %s\nesperado: %s\n", err, esperado);
    CHECK(strstr(err, esperado) != NULL);
}

static void test_respuesta_content_length(void)
{
    parse_ok("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 7\r\n\r\n{\"a\":1}",
             0, 200, "{\"a\":1}");
    /* nombre del encabezado en otro formato de mayúsculas, sobrante ignorado */
    parse_ok("HTTP/1.1 403 Forbidden\r\ncontent-length: 2\r\n\r\n{}EXTRA", 0, 403, "{}");
    parse_ok("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n", 0, 404, "");
    parse_falla("HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n{\"a\":1}", 1,
                "respuesta incompleta");
    parse_falla("HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\n{}", 1, "Content-Length inválido");
    parse_falla("HTTP/1.1 200 OK\r\nContent-Length: 99999999999\r\n\r\n{}", 1, "demasiado grande");
    printf("ok  - respuesta con Content-Length (completa, truncada, inválida)\n");
}

static void test_respuesta_chunked(void)
{
    /* dos bloques, uno con extensión y tamaño en mayúsculas, y trailer */
    parse_ok("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
             "4\r\n{\"a\"\r\n"
             "3;ext=1\r\n:1}\r\n"
             "0\r\nX-Trailer: z\r\n\r\n",
             0, 200, "{\"a\":1}");
    parse_ok("HTTP/1.1 200 OK\r\nTRANSFER-ENCODING: Chunked\r\n\r\nA\r\n0123456789\r\n0\r\n\r\n",
             0, 200, "0123456789");
    /* chunked tiene prioridad sobre Content-Length */
    parse_ok("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n"
             "5\r\nhello\r\n0\r\n\r\n",
             0, 200, "hello");
    parse_falla("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a\"\r\n", 1,
                "chunked se cortó");
    parse_falla("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\nabc", 1,
                "chunked se cortó");
    parse_falla("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nabc\r\n", 1,
                "tamaño de bloque ilegible");
    parse_falla("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFFFFFFFFFFF\r\n", 1,
                "tamaño de bloque enorme");
    printf("ok  - respuesta chunked (bloques, extensiones, trailers, cortes)\n");
}

static void test_respuesta_sin_largo(void)
{
    parse_ok("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"x\":true}", 1, 200, "{\"x\":true}");
    /* sin largo declarado y sin cierre no se sabe si terminó: no se acepta */
    parse_falla("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"x\":tr", 0, "no declara su largo");
    printf("ok  - respuesta sin largo: solo vale si el servidor cerró\n");
}

static void test_respuesta_invalida(void)
{
    parse_falla("", 1, "no llegaron los encabezados");
    parse_falla("HTTP/1.1 200 OK\r\nContent-Le", 1, "no llegaron los encabezados");
    parse_falla("<html>hola</html>\r\n\r\n", 1, "línea de estado inválida");
    parse_falla("HTTP/2 200\r\n\r\n", 1, "línea de estado inválida");
    parse_falla("HTTP/1.1 20 OK\r\n\r\n", 1, "línea de estado inválida");
    parse_falla("HTTP/1.1 abc OK\r\n\r\n", 1, "línea de estado inválida");

    http_response_t r;
    CHECK(http_parse_response(NULL, 0, 1, &r, NULL) == -1);
    http_response_free(NULL);
    printf("ok  - respuestas que no son HTTP o llegaron cortadas\n");
}

/* ---------- http_get contra el servidor TLS falso ---------- */

static void get_con_servidor(const fake_reply_t *rep, int esperado_ok, int status,
                             const char *body_o_error)
{
    char port[8];
    int req_fd;
    pid_t srv = fake_google_start(rep, 1, port, &req_fd);

    net_info_t info;
    int fd = net_tcp_connect("127.0.0.1", port, 1, &info);
    CHECK(fd >= 0);
    char terr[TLS_ERR_LEN];
    tls_conn_t *c = tls_connect(fd, "localhost", FAKE_CERT, terr);
    CHECK(c != NULL);

    http_response_t r;
    char err[HTTP_ERR_LEN];
    int rc = http_get(c, "localhost", ID, KEY, &r, err);
    if (esperado_ok) {
        if (rc != 0)
            fprintf(stderr, "error inesperado: %s\n", err);
        CHECK(rc == 0);
        CHECK(r.status == status);
        CHECK(strcmp(r.body, body_o_error) == 0);
        http_response_free(&r);
    } else {
        CHECK(rc == -1);
        if (strstr(err, body_o_error) == NULL)
            fprintf(stderr, "mensaje: %s\nesperado: %s\n", err, body_o_error);
        CHECK(strstr(err, body_o_error) != NULL);
        CHECK(strstr(err, KEY) == NULL); /* la API Key nunca aparece en un error */
    }

    /* El servidor recibió exactamente el pedido esperado. */
    char line[512];
    CHECK(fake_google_read_request(req_fd, line, sizeof line) == 0);
    CHECK(strcmp(line, "GET /v4/spreadsheets/" ID "?key=" KEY " HTTP/1.1") == 0);

    tls_close(c);
    net_close(fd);
    fake_google_stop(srv, req_fd);
}

static void test_http_get(void)
{
    /* La respuesta llega en 3 trozos y el servidor cierra. */
    fake_reply_t partida = {{"HTTP/1.1 200 OK\r\nContent-Le", "ngth: 7\r\n\r\n{\"a\"", ":1}", NULL}, 0};
    get_con_servidor(&partida, 1, 200, "{\"a\":1}");

    /* chunked, como responde Google */
    fake_reply_t chunked = {{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n",
                             "4\r\n{\"a\"\r\n", "3\r\n:1}\r\n0\r\n\r\n", NULL}, 0};
    get_con_servidor(&chunked, 1, 200, "{\"a\":1}");

    /* Respuesta de error de la API: llega como respuesta normal con otro status. */
    fake_reply_t err403 = {{"HTTP/1.1 403 Forbidden\r\nContent-Length: 15\r\n\r\n{\"error\":\"x\"}  ", NULL}, 0};
    get_con_servidor(&err403, 1, 403, "{\"error\":\"x\"}  ");

    /* El servidor no cierra pero la respuesta ya está completa: se acepta al
     * vencer el tiempo de lectura (1 s). */
    fake_reply_t sin_cerrar = {{"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}", NULL}, 1};
    get_con_servidor(&sin_cerrar, 1, 200, "{}");

    /* Cuerpo cortado a la mitad: error. */
    fake_reply_t cortada = {{"HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n{\"a\"", NULL}, 0};
    get_con_servidor(&cortada, 0, 0, "respuesta incompleta");

    /* Cierra sin mandar nada: error claro. */
    fake_reply_t vacia = {{NULL}, 0};
    get_con_servidor(&vacia, 0, 0, "no se recibió respuesta");

    /* No es HTTP. */
    fake_reply_t basura = {{"esto no es http\r\n\r\n", NULL}, 0};
    get_con_servidor(&basura, 0, 0, "línea de estado inválida");

    printf("ok  - http_get contra servidor TLS local (trozos, chunked, 403, sin cerrar, cortada, vacía, basura)\n");
}

int main(void)
{
    test_id_validos();
    test_id_invalidos();
    test_pedido();
    test_respuesta_content_length();
    test_respuesta_chunked();
    test_respuesta_sin_largo();
    test_respuesta_invalida();
    test_http_get();
    printf("\nTodos los tests de HTTP pasaron.\n");
    return 0;
}