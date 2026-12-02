#include "app.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "net.h"
#include "tls.h"

/* Guarda el motivo del error en res->message y devuelve el código de salida. */
static int fail(app_result_t *res, int code, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static int fail(app_result_t *res, int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(res->message, sizeof res->message, fmt, ap);
    va_end(ap);
    return code;
}

void app_print_result(FILE *out, const app_result_t *res)
{
    fprintf(out, "Planilla:     %s\n", res->title);
    fprintf(out, "ID:           %s\n", res->id);
    fprintf(out, "schema_hash:  %s\n", res->hash);
    if (res->report.pruned_count > 0) {
        fprintf(out, "Campos desconocidos descartados (%d):", res->report.pruned_count);
        for (int i = 0; i < res->report.sample_n; i++)
            fprintf(out, " %s%s", res->report.sample[i],
                    i + 1 < res->report.sample_n ? "," : "");
        if (res->report.more)
            fprintf(out, " ...");
        fprintf(out, "\n");
    }
    fprintf(out, "Resultado:    %s\n", db_outcome_text(res->outcome));
}

int app_init_db(const char *db_path, char *msg, size_t msglen)
{
    char err[DB_ERR_LEN];
    db_t db;
    if (msg != NULL && msglen > 0)
        msg[0] = '\0';
    if (db_open(&db, db_path, err) < 0 || db_init_schema(&db, err) < 0) {
        if (msg != NULL)
            snprintf(msg, msglen, "%s", err);
        db_close(&db);
        return APP_ERR_DB;
    }
    db_close(&db);
    return APP_OK;
}

/* "status: mensaje" del cuerpo de error de Google, sin saltos de línea y
 * sin la API Key aunque Google la repitiera. */
static void google_error_detail(const char *body, size_t len, const char *api_key,
                                char *out, size_t n)
{
    out[0] = '\0';
    jnode_t *root = json_parse(body, len, NULL, 0);
    if (root == NULL)
        return;

    jnode_t *e = json_get(root, "error");
    jnode_t *msg = e != NULL ? json_get(e, "message") : NULL;
    jnode_t *st = e != NULL ? json_get(e, "status") : NULL;

    char tmp[256];
    tmp[0] = '\0';
    if (msg != NULL && msg->type == J_STRING) {
        if (st != NULL && st->type == J_STRING)
            snprintf(tmp, sizeof tmp, "%s: %s", st->str, msg->str);
        else
            snprintf(tmp, sizeof tmp, "%s", msg->str);
    }
    json_free(root);

    if (api_key != NULL && api_key[0] != '\0' && strstr(tmp, api_key) != NULL) {
        snprintf(out, n, "(detalle omitido: repetía la API Key)");
        return;
    }
    size_t j = 0;
    for (size_t i = 0; tmp[i] != '\0' && j + 1 < n; i++)
        out[j++] = ((unsigned char)tmp[i] < 0x20) ? ' ' : tmp[i];
    out[j] = '\0';
}

static int http_error(app_result_t *res, const http_response_t *r, const char *api_key)
{
    const char *base;
    char generic[96];

    switch (r->status) {
    case 400:
        base = "La API rechazó el pedido (HTTP 400). Revisá que el ID de la planilla y la API Key sean correctos.";
        break;
    case 401:
        base = "No autorizado (HTTP 401). La API Key no es válida o la planilla exige autenticación.";
        break;
    case 403:
        base = "Acceso denegado (HTTP 403). Revisá que la planilla sea pública (\"Cualquiera con el enlace\"), "
               "que la API Key esté restringida a tu IP actual (IPv4) y que la Google Sheets API esté habilitada.";
        break;
    case 404:
        base = "Planilla no encontrada (HTTP 404). Revisá el ID.";
        break;
    case 429:
        base = "Se superó la cuota de la API (HTTP 429). Esperá unos minutos y reintentá.";
        break;
    default:
        if (r->status >= 500 && r->status <= 599)
            snprintf(generic, sizeof generic,
                     "Error del servidor de Google (HTTP %d). Reintentá más tarde.", r->status);
        else
            snprintf(generic, sizeof generic, "Respuesta inesperada de la API (HTTP %d).",
                     r->status);
        base = generic;
    }

    char detail[256];
    google_error_detail(r->body, r->body_len, api_key, detail, sizeof detail);
    if (detail[0] != '\0')
        return fail(res, APP_ERR_HTTP, "%s Detalle de Google: %s", base, detail);
    return fail(res, APP_ERR_HTTP, "%s", base);
}

int app_fetch(const app_config_t *cfg, app_result_t *res)
{
    memset(res, 0, sizeof *res);

    /* 1. Entradas del usuario: se validan antes de tocar la red. */
    if (http_extract_spreadsheet_id(cfg->target, res->id, sizeof res->id) < 0)
        return fail(res, APP_ERR_USO,
                    "El argumento no es un ID ni una URL de planilla válida. "
                    "Ejemplo: https://docs.google.com/spreadsheets/d/<ID>/edit");

    if (cfg->api_key == NULL || cfg->api_key[0] == '\0')
        return fail(res, APP_ERR_USO,
                    "Falta la API Key. Definila con: export SHEETS_API_KEY=\"tu-api-key\"");
    char probe[1024];
    if (http_build_request(probe, sizeof probe, cfg->host, res->id, cfg->api_key) < 0)
        return fail(res, APP_ERR_USO,
                    "SHEETS_API_KEY tiene un formato inválido "
                    "(solo letras, números, '-' y '_', entre 20 y 100 caracteres).");

    /* 2. Base de datos: se comprueba antes de gastar un pedido a la API. */
    db_t db;
    char err[DB_ERR_LEN > TLS_ERR_LEN ? DB_ERR_LEN : TLS_ERR_LEN];
    if (db_open(&db, cfg->db_path, err) < 0)
        return fail(res, APP_ERR_DB, "%s", err);
    if (!db_is_initialized(&db)) {
        db_close(&db);
        return fail(res, APP_ERR_DB,
                    "La base '%s' no tiene las tablas. Ejecutá primero: ./sheets_client --init-db",
                    cfg->db_path);
    }

    int code = APP_ERR_RED;
    int fd = -1;
    tls_conn_t *tls = NULL;
    http_response_t resp = {0};
    jnode_t *root = NULL;
    char *payload = NULL;

    /* 3. Red: TCP -> TLS -> pedido GET */
    net_info_t info;
    fd = net_tcp_connect(cfg->host, cfg->port, cfg->timeout_sec, &info);
    if (fd < 0) {
        code = fail(res, APP_ERR_RED, "No se pudo conectar a %s:%s (%s)", cfg->host, cfg->port,
                    info.error);
        goto done;
    }
    tls = tls_connect(fd, cfg->host, cfg->ca_file, err);
    if (tls == NULL) {
        code = fail(res, APP_ERR_RED, "No se pudo establecer TLS con %s (%s)", cfg->host, err);
        goto done;
    }
    if (http_get(tls, cfg->host, res->id, cfg->api_key, &resp, err) < 0) {
        code = fail(res, APP_ERR_RED, "Falló la consulta a la API (%s)", err);
        goto done;
    }
    res->http_status = resp.status;

    /* 4. Estado HTTP */
    if (resp.status != 200) {
        code = http_error(res, &resp, cfg->api_key);
        goto done;
    }

    /* 5. JSON -> schema fijo (poda lo desconocido, rechaza lo roto) */
    char jerr[JSON_ERR_LEN];
    root = json_parse(resp.body, resp.body_len, jerr, sizeof jerr);
    if (root == NULL) {
        code = fail(res, APP_ERR_DATOS, "La respuesta de la API no es JSON válido (%s)", jerr);
        goto done;
    }
    char serr[SCHEMA_ERR_LEN];
    if (schema_validate_and_prune(root, &res->report, serr, sizeof serr) < 0) {
        code = fail(res, APP_ERR_DATOS,
                    "La respuesta no cumple el schema esperado: %s. No se guardó nada.", serr);
        goto done;
    }

    jnode_t *sid = json_get(root, "spreadsheetId");
    if (strcmp(sid->str, res->id) != 0) {
        code = fail(res, APP_ERR_DATOS,
                    "El spreadsheetId de la respuesta no coincide con el pedido. No se guardó nada.");
        goto done;
    }
    snprintf(res->title, sizeof res->title, "%s", json_get(json_get(root, "properties"), "title")->str);

    /* 6. Hash de la estructura y guardado con versionado */
    if (schema_hash(root, res->hash) < 0) {
        code = fail(res, APP_ERR_DATOS, "No se pudo calcular el schema_hash");
        goto done;
    }
    payload = json_serialize(root);
    if (payload == NULL) {
        code = fail(res, APP_ERR_DATOS, "No se pudo armar el JSON a guardar");
        goto done;
    }

    char uri[HTTP_ID_MAX + 64];
    snprintf(uri, sizeof uri, "https://docs.google.com/spreadsheets/d/%s", sid->str);
    if (db_save_asset(&db, uri, res->title, payload, res->hash, &res->outcome, err) < 0) {
        code = fail(res, APP_ERR_DB, "%s", err);
        goto done;
    }
    code = APP_OK;

done:
    free(payload);
    json_free(root);
    http_response_free(&resp);
    tls_close(tls);
    net_close(fd);
    db_close(&db);
    return code;
}