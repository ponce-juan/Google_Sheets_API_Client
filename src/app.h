#ifndef APP_H
#define APP_H

#include <stdio.h>

#include "db.h"
#include "http.h"
#include "schema.h"

/*
 * Flujo completo del cliente (T9), el mismo que muestra el README:
 *   ID/URL -> API Key -> TCP -> TLS -> GET -> status -> JSON -> schema -> hash -> SQLite
 *
 * Separado de main() para poder probarlo entero contra un servidor local.
 */

/* Códigos de salida del programa. 0 = todo bien, cualquier otro = falló y no se guardó nada. */
typedef enum {
    APP_OK = 0,
    APP_ERR_USO = 2,   /* argumentos, ID/URL o API Key mal */
    APP_ERR_RED = 3,   /* DNS, conexión TCP, TLS o lectura de la respuesta */
    APP_ERR_HTTP = 4,  /* la API respondió con un error (400, 401, 403, 404, 429, 5xx...) */
    APP_ERR_DATOS = 5, /* la respuesta no es JSON válido o no cumple el schema fijo */
    APP_ERR_DB = 6     /* problema con la base SQLite */
} app_exit_t;

typedef struct {
    const char *host;    /* "sheets.googleapis.com" */
    const char *port;    /* "443" */
    const char *ca_file; /* NULL = certificados raíz del sistema (lo normal) */
    const char *db_path; /* ej. "db/redes2.db" */
    const char *api_key; /* de la variable de entorno SHEETS_API_KEY */
    const char *target;  /* URL o ID de la planilla, como lo escribió el usuario */
    int timeout_sec;
} app_config_t;

typedef struct {
    char id[HTTP_ID_MAX];
    char title[256];
    char hash[SCHEMA_HASH_HEX_LEN];
    int http_status;           /* 0 si no llegó a haber respuesta */
    schema_report_t report;    /* qué campos desconocidos se podaron */
    db_outcome_t outcome;      /* válido solo si devolvió APP_OK */
    char message[512];         /* si falló: el motivo, listo para mostrar */
} app_result_t;

/* Crea las tablas (--init-db). Devuelve APP_OK o APP_ERR_DB, con el motivo en msg. */
int app_init_db(const char *db_path, char *msg, size_t msglen);

/* Consulta la metadata, la valida y la guarda. Devuelve un app_exit_t. */
int app_fetch(const app_config_t *cfg, app_result_t *res);

/* Imprime el resumen de una consulta exitosa (lo que ve el usuario en la terminal). */
void app_print_result(FILE *out, const app_result_t *res);

#endif