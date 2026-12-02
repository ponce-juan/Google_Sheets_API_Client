/*
 * test_app.c - Flujo completo del cliente (T9), de punta a punta y sin internet.
 *
 * Se usa un servidor TLS local que imita a Google (tests/fake_google.h) y una
 * base SQLite temporal. Se prueba todo el recorrido real del programa:
 *   ID/URL -> TCP -> TLS -> GET -> status -> JSON -> schema -> hash -> SQLite
 * Se corren desde la raíz del proyecto (usan tests/fixtures/).
 */

#include "app.h"
#include "check.h"
#include "fake_google.h"

#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ID "1A2b3C4d5E6f7G8h9I0jKlMnOpQrStUvWxYz_-abcdEF"
#define OTRO_ID "9Z8y7X6w5V4u3T2s1R0qPoNmLkJiHgFeDcBa_-ZZZZ"
#define KEY "AIzaSyA-FakeKey_ParaTests0123456789abcd"
#define URL "https://docs.google.com/spreadsheets/d/" ID "/edit#gid=0"
#define ASSET_URI "https://docs.google.com/spreadsheets/d/" ID

#define HASH_OK_DOS_HOJAS \
    "68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71"
#define HASH_SIN_OPCIONALES \
    "8c5c92e99f353078979f584e25566b2765643af1bae9d4138a1b03962a06439c"

/* ---------- ayudas ---------- */

/* Respuesta HTTP completa como texto (liberar con free). chunked: 2 bloques. */
static char *http_reply(int status, const char *body, int chunked)
{
    size_t len = strlen(body);
    char *out = malloc(len + 512);
    CHECK(out != NULL);
    int n = snprintf(out, len + 512,
                     "HTTP/1.1 %d X\r\nContent-Type: application/json; charset=UTF-8\r\n", status);
    if (!chunked) {
        n += snprintf(out + n, len + 512 - (size_t)n, "Content-Length: %zu\r\n\r\n%s", len, body);
    } else {
        size_t first = len < 10 ? len : 10;
        n += snprintf(out + n, len + 512 - (size_t)n, "Transfer-Encoding: chunked\r\n\r\n");
        n += snprintf(out + n, len + 512 - (size_t)n, "%zx\r\n%.*s\r\n", first, (int)first, body);
        if (len > first)
            n += snprintf(out + n, len + 512 - (size_t)n, "%zx\r\n%s\r\n", len - first,
                          body + first);
        snprintf(out + n, len + 512 - (size_t)n, "0\r\n\r\n");
    }
    return out;
}

static char *fixture_reply(const char *name, int status, int chunked)
{
    char path[160];
    snprintf(path, sizeof path, "tests/fixtures/%s", name);
    char *body = read_whole_file(path, NULL);
    char *r = http_reply(status, body, chunked);
    free(body);
    return r;
}

static void new_db(char path[32])
{
    strcpy(path, "/tmp/test_app_XXXXXX");
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    char msg[DB_ERR_LEN];
    CHECK(app_init_db(path, msg, sizeof msg) == APP_OK);
}

static long long sql_int(const char *dbpath, const char *sql)
{
    sqlite3 *c;
    CHECK(sqlite3_open(dbpath, &c) == SQLITE_OK);
    sqlite3_stmt *st;
    CHECK(sqlite3_prepare_v2(c, sql, -1, &st, NULL) == SQLITE_OK);
    long long v = -1;
    if (sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    sqlite3_close(c);
    return v;
}

static void sql_text(const char *dbpath, const char *sql, char *out, size_t n)
{
    sqlite3 *c;
    CHECK(sqlite3_open(dbpath, &c) == SQLITE_OK);
    sqlite3_stmt *st;
    CHECK(sqlite3_prepare_v2(c, sql, -1, &st, NULL) == SQLITE_OK);
    out[0] = '\0';
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0) != NULL)
        snprintf(out, n, "%s", (const char *)sqlite3_column_text(st, 0));
    sqlite3_finalize(st);
    sqlite3_close(c);
}

/* Una consulta completa contra un servidor TLS falso que responde `reply`
 * (NULL = cierra sin responder). Devuelve el código de salida. */
static int fetch(const char *reply, const char *db, const char *target, const char *key,
                 const char *ca, app_result_t *res, char *reqline)
{
    char port[8];
    int req_fd;
    fake_reply_t rep = {{reply, NULL}, 0};
    pid_t srv = fake_google_start(&rep, 1, port, &req_fd);

    app_config_t cfg = {
        .host = "localhost",
        .port = port,
        .ca_file = ca,
        .db_path = db,
        .api_key = key,
        .target = target,
        .timeout_sec = 2,
    };
    int rc = app_fetch(&cfg, res);

    if (reqline != NULL && fake_google_read_request(req_fd, reqline, 512) != 0)
        if (reqline != NULL)
            reqline[0] = '\0';
    fake_google_stop(srv, req_fd);

    /* En ningún caso la API Key puede aparecer en los mensajes. */
    CHECK(strstr(res->message, KEY) == NULL);
    return rc;
}

/* Consulta que debe fallar antes de tocar la red (no hay servidor). */
static int fetch_sin_red(const char *db, const char *target, const char *key,
                         app_result_t *res)
{
    app_config_t cfg = {
        .host = "localhost", .port = "1", .ca_file = FAKE_CERT, .db_path = db,
        .api_key = key, .target = target, .timeout_sec = 2,
    };
    int rc = app_fetch(&cfg, res);
    CHECK(res->http_status == 0);
    CHECK(strstr(res->message, KEY) == NULL);
    return rc;
}

/* ---------- tests ---------- */

static void test_flujo_completo_y_versionado(void)
{
    char db[32], req[512], t[512];
    new_db(db);
    app_result_t res;
    char *r;

    /* 1. Primera consulta: asset nuevo. Llega chunked, como responde Google. */
    r = fixture_reply("ok_dos_hojas.json", 200, 1);
    CHECK(fetch(r, db, URL, KEY, FAKE_CERT, &res, req) == APP_OK);
    free(r);
    CHECK(res.outcome == DB_INSERTED);
    CHECK(res.http_status == 200);
    CHECK(strcmp(res.id, ID) == 0);
    CHECK(strcmp(res.title, "Planilla de prueba") == 0);
    CHECK(strcmp(res.hash, HASH_OK_DOS_HOJAS) == 0);
    CHECK(res.report.pruned_count == 3);
    CHECK(strcmp(req, "GET /v4/spreadsheets/" ID "?key=" KEY " HTTP/1.1") == 0);

    CHECK(sql_int(db, "SELECT count(*) FROM assets") == 1);
    CHECK(sql_int(db, "SELECT count(*) FROM assets_history") == 0);
    sql_text(db, "SELECT asset_uri FROM assets", t, sizeof t);
    CHECK(strcmp(t, ASSET_URI) == 0);
    sql_text(db, "SELECT schema_hash FROM assets", t, sizeof t);
    CHECK(strcmp(t, HASH_OK_DOS_HOJAS) == 0);
    CHECK(sql_int(db, "SELECT json_valid(meta_payload) FROM assets") == 1);
    CHECK(sql_int(db, "SELECT instr(meta_payload, 'merges') FROM assets") == 0); /* podado */
    CHECK(sql_int(db, "SELECT json_array_length(meta_payload, '$.sheets') FROM assets") == 2);
    printf("ok  - consulta completa: asset nuevo, 3 campos desconocidos podados, hash esperado\n");

    /* Lo que ve el usuario en la terminal al terminar bien. */
    char *salida = NULL;
    size_t salida_len = 0;
    FILE *mem = open_memstream(&salida, &salida_len);
    CHECK(mem != NULL);
    app_print_result(mem, &res);
    fclose(mem);
    CHECK(strstr(salida, "Planilla:     Planilla de prueba\n") != NULL);
    CHECK(strstr(salida, "ID:           " ID "\n") != NULL);
    CHECK(strstr(salida, "schema_hash:  " HASH_OK_DOS_HOJAS "\n") != NULL);
    CHECK(strstr(salida, "Campos desconocidos descartados (3): properties.spreadsheetTheme, "
                         "sheets[].properties.gridProperties.frozenRowCount, "
                         "sheets[].merges\n") != NULL);
    CHECK(strstr(salida, "Resultado:    asset nuevo guardado\n") != NULL);
    CHECK(strstr(salida, KEY) == NULL);
    printf("ok  - resumen que se muestra al usuario:\n");
    for (char *l = strtok(salida, "\n"); l != NULL; l = strtok(NULL, "\n"))
        printf("        | %s\n", l);
    free(salida);

    /* 2. Se agregaron pestañas, misma estructura: se refresca, sin historial. */
    r = fixture_reply("ok_cinco_hojas.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_OK); /* ahora con el ID pelado */
    free(r);
    CHECK(res.outcome == DB_UPDATED);
    CHECK(sql_int(db, "SELECT json_array_length(meta_payload, '$.sheets') FROM assets") == 5);
    CHECK(sql_int(db, "SELECT count(*) FROM assets_history") == 0);
    printf("ok  - 2 -> 5 pestañas: se actualiza sin crear una versión\n");

    /* 3. Google agrega campos nuevos: se podan y no hay versión nueva. */
    r = fixture_reply("campo_nuevo.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_OK);
    free(r);
    CHECK(res.outcome == DB_UPDATED);
    CHECK(res.report.pruned_count == 6); /* los 3 de siempre + los 3 campos nuevos */
    CHECK(sql_int(db, "SELECT instr(meta_payload, 'propiedadNueva') FROM assets") == 0);
    CHECK(sql_int(db, "SELECT count(*) FROM assets_history") == 0);
    printf("ok  - campos nuevos de Google: se podan, no se versiona\n");

    /* 4. Un campo opcional desaparece: cambia la estructura, hay versión. */
    r = fixture_reply("sin_opcionales.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_OK);
    free(r);
    CHECK(res.outcome == DB_NEW_VERSION);
    CHECK(strcmp(res.hash, HASH_SIN_OPCIONALES) == 0);
    CHECK(sql_int(db, "SELECT count(*) FROM assets") == 1);
    CHECK(sql_int(db, "SELECT count(*) FROM assets_history") == 1);
    sql_text(db, "SELECT schema_hash FROM assets_history", t, sizeof t);
    CHECK(strcmp(t, HASH_OK_DOS_HOJAS) == 0); /* el historial guarda el hash ANTERIOR */
    sql_text(db, "SELECT json_extract(history_payload, '$.properties.locale') FROM assets_history",
             t, sizeof t);
    CHECK(strcmp(t, "es_AR") == 0);           /* ...y el payload anterior completo */
    CHECK(sql_int(db, "SELECT json_extract(meta_payload, '$.properties.locale') IS NULL FROM assets") == 1);
    sql_text(db, "SELECT schema_hash FROM assets", t, sizeof t);
    CHECK(strcmp(t, HASH_SIN_OPCIONALES) == 0);
    printf("ok  - un campo opcional desaparece: nueva versión, el estado previo va al historial\n");

    unlink(db);
}

static void test_errores_http(void)
{
    static const struct {
        int status;
        const char *message;
        const char *gstatus;
    } casos[] = {
        {400, "API key not valid. Please pass a valid API key.", "INVALID_ARGUMENT"},
        {401, "Request had invalid authentication credentials.", "UNAUTHENTICATED"},
        {403, "The caller does not have permission", "PERMISSION_DENIED"},
        {404, "Requested entity was not found.", "NOT_FOUND"},
        {429, "Quota exceeded for quota metric 'Read requests'.", "RESOURCE_EXHAUSTED"},
        {500, "Internal error encountered.", "INTERNAL"},
        {503, "The service is currently unavailable.", "UNAVAILABLE"},
    };
    char db[32];
    new_db(db);

    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        char body[400], expect[16];
        snprintf(body, sizeof body,
                 "{\n \"error\": {\n  \"code\": %d,\n  \"message\": \"%s\",\n  \"status\": \"%s\"\n }\n}\n",
                 casos[i].status, casos[i].message, casos[i].gstatus);
        char *r = http_reply(casos[i].status, body, 0);
        app_result_t res;
        CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_HTTP);
        free(r);
        CHECK(res.http_status == casos[i].status);
        snprintf(expect, sizeof expect, "HTTP %d", casos[i].status);
        CHECK(strstr(res.message, expect) != NULL);
        CHECK(strstr(res.message, casos[i].message) != NULL);  /* detalle de Google */
        CHECK(strstr(res.message, casos[i].gstatus) != NULL);
        CHECK(strchr(res.message, '\n') == NULL);
        printf("ok  - HTTP %d -> salida %d: %s\n", casos[i].status, APP_ERR_HTTP, res.message);
    }

    /* Un 502 con HTML (típico de un proxy): igual es un error claro, sin detalle inventado. */
    char *r = http_reply(502, "<html><body>Bad Gateway</body></html>", 0);
    app_result_t res;
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_HTTP);
    free(r);
    CHECK(strstr(res.message, "HTTP 502") != NULL);
    CHECK(strstr(res.message, "Detalle de Google") == NULL);
    printf("ok  - HTTP 502 con HTML: error claro, sin detalle inventado\n");

    /* Si Google repitiera la API Key en su mensaje, no se muestra. */
    char eco[300];
    snprintf(eco, sizeof eco, "{\"error\":{\"message\":\"la key %s es mala\",\"status\":\"X\"}}", KEY);
    r = http_reply(400, eco, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_HTTP);
    free(r);
    CHECK(strstr(res.message, "omitido") != NULL);
    printf("ok  - si la respuesta repite la API Key, el detalle se omite\n");

    CHECK(sql_int(db, "SELECT count(*) FROM assets") == 0); /* ningún error guardó nada */
    unlink(db);
}

static void test_datos_invalidos(void)
{
    char db[32];
    new_db(db);
    app_result_t res;
    char *r;

    r = http_reply(200, "<html>esto no es json</html>", 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_DATOS);
    free(r);
    CHECK(strstr(res.message, "no es JSON válido") != NULL);
    printf("ok  - 200 con texto que no es JSON: error controlado (%s)\n", res.message);

    r = http_reply(200, "{\"spreadsheetId\":\"", 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_DATOS);
    free(r);
    CHECK(strstr(res.message, "no es JSON válido") != NULL);
    printf("ok  - 200 con JSON truncado: error controlado\n");

    r = fixture_reply("sin_title.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_DATOS);
    free(r);
    CHECK(strstr(res.message, "properties.title") != NULL);
    printf("ok  - falta un campo obligatorio: %s\n", res.message);

    r = fixture_reply("tipo_cambiado.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_DATOS);
    free(r);
    CHECK(strstr(res.message, "sheets[].properties.index") != NULL);
    printf("ok  - un campo conocido cambia de tipo: %s\n", res.message);

    /* Respuesta válida pero de OTRA planilla que la pedida. */
    r = fixture_reply("ok_dos_hojas.json", 200, 0);
    CHECK(fetch(r, db, OTRO_ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_DATOS);
    free(r);
    CHECK(strstr(res.message, "no coincide") != NULL);
    printf("ok  - la respuesta es de otra planilla: se rechaza\n");

    CHECK(sql_int(db, "SELECT count(*) FROM assets") == 0); /* nada se guardó */
    unlink(db);
}

static void test_uso_y_base(void)
{
    char db[32];
    new_db(db);
    app_result_t res;

    CHECK(fetch_sin_red(db, "esto-no-es-un-id", KEY, &res) == APP_ERR_USO);
    CHECK(strstr(res.message, "ID ni una URL") != NULL);
    CHECK(fetch_sin_red(db, "https://example.com/spreadsheets/d/" ID, KEY, &res) == APP_ERR_USO);
    printf("ok  - ID o URL inválidos: error de uso, sin tocar la red\n");

    CHECK(fetch_sin_red(db, ID, NULL, &res) == APP_ERR_USO);
    CHECK(strstr(res.message, "SHEETS_API_KEY") != NULL);
    CHECK(fetch_sin_red(db, ID, "", &res) == APP_ERR_USO);
    CHECK(fetch_sin_red(db, ID, "key con espacio\r\nX-Evil: 1", &res) == APP_ERR_USO);
    CHECK(strstr(res.message, "formato inválido") != NULL);
    printf("ok  - falta la API Key o tiene formato inválido: error de uso\n");

    /* Base sin tablas: se avisa antes de gastar un pedido a la API. */
    char vacia[32];
    strcpy(vacia, "/tmp/test_app_XXXXXX");
    int fd = mkstemp(vacia);
    CHECK(fd >= 0);
    close(fd);
    CHECK(fetch_sin_red(vacia, ID, KEY, &res) == APP_ERR_DB);
    CHECK(strstr(res.message, "--init-db") != NULL);
    printf("ok  - base sin inicializar: %s\n", res.message);

    CHECK(fetch_sin_red("/no/existe/carpeta/x.db", ID, KEY, &res) == APP_ERR_DB);
    CHECK(strstr(res.message, "no se pudo abrir la base") != NULL);

    char msg[DB_ERR_LEN];
    CHECK(app_init_db(vacia, msg, sizeof msg) == APP_OK);
    CHECK(app_init_db(vacia, msg, sizeof msg) == APP_OK); /* repetible */
    CHECK(sql_int(vacia, "SELECT count(*) FROM sqlite_master WHERE type='table' "
                         "AND name IN ('assets','assets_history')") == 2);
    CHECK(app_init_db("/no/existe/carpeta/x.db", msg, sizeof msg) == APP_ERR_DB);
    printf("ok  - --init-db crea las tablas, se puede repetir y falla con mensaje si no puede\n");

    unlink(db);
    unlink(vacia);
}

static void test_red(void)
{
    char db[32];
    new_db(db);
    app_result_t res;

    /* Nadie escucha en el puerto. */
    app_config_t cfg = {
        .host = "localhost", .port = "1", .ca_file = FAKE_CERT, .db_path = db,
        .api_key = KEY, .target = ID, .timeout_sec = 2,
    };
    CHECK(app_fetch(&cfg, &res) == APP_ERR_RED);
    CHECK(strstr(res.message, "No se pudo conectar") != NULL);
    printf("ok  - sin servidor: %s\n", res.message);

    /* El servidor tiene un certificado que no es de confianza (ca_file = NULL). */
    char *r = fixture_reply("ok_dos_hojas.json", 200, 0);
    CHECK(fetch(r, db, ID, KEY, NULL, &res, NULL) == APP_ERR_RED);
    free(r);
    CHECK(strstr(res.message, "certificado no válido") != NULL);
    printf("ok  - certificado no confiable: %s\n", res.message);

    /* El servidor cierra sin responder. */
    CHECK(fetch(NULL, db, ID, KEY, FAKE_CERT, &res, NULL) == APP_ERR_RED);
    CHECK(strstr(res.message, "no se recibió respuesta") != NULL);
    printf("ok  - el servidor cierra sin responder: error de red claro\n");

    CHECK(sql_int(db, "SELECT count(*) FROM assets") == 0);
    unlink(db);
}

int main(void)
{
    test_flujo_completo_y_versionado();
    test_errores_http();
    test_datos_invalidos();
    test_uso_y_base();
    test_red();
    printf("\nTodos los tests de la aplicación pasaron.\n");
    return 0;
}