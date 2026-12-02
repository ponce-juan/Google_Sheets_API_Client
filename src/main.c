/*
 * main.c - Línea de comandos del cliente de Google Sheets.
 *
 *   ./sheets_client <URL|ID>            consulta, valida, guarda y versiona
 *   ./sheets_client --init-db           crea las tablas
 *   ./sheets_client --db <ruta> ...     usa otra base (por defecto db/redes2.db)
 *   ./sheets_client --help
 *
 * La API Key se lee de la variable de entorno SHEETS_API_KEY.
 */

#include "app.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_DB "db/redes2.db"
#define API_HOST "sheets.googleapis.com"
#define API_PORT "443"
#define TIMEOUT_SEC 15

static void usage(FILE *out)
{
    fprintf(out,
            "Uso:\n"
            "  sheets_client <URL|ID>          Consulta la metadata de la planilla, la valida\n"
            "                                  contra el schema fijo y la guarda en SQLite.\n"
            "  sheets_client --init-db         Crea las tablas assets y assets_history.\n"
            "  sheets_client --db <ruta> ...   Usa otra base de datos (por defecto %s).\n"
            "  sheets_client --help            Muestra esta ayuda.\n"
            "\n"
            "La API Key se lee de la variable de entorno SHEETS_API_KEY.\n"
            "Ejemplo:\n"
            "  export SHEETS_API_KEY=\"tu-api-key\"\n"
            "  sheets_client --init-db\n"
            "  sheets_client \"https://docs.google.com/spreadsheets/d/<ID>/edit\"\n"
            "\n"
            "Códigos de salida: 0 ok, 2 uso, 3 red/TLS, 4 error de la API, 5 datos inválidos,\n"
            "6 base de datos.\n",
            DEFAULT_DB);
}

int main(int argc, char **argv)
{
    const char *db_path = DEFAULT_DB;
    const char *target = NULL;
    int init_db = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "--init-db") == 0) {
            init_db = 1;
        } else if (strcmp(argv[i], "--db") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --db necesita una ruta.\n\n");
                usage(stderr);
                return APP_ERR_USO;
            }
            db_path = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "Error: opción desconocida '%s'.\n\n", argv[i]);
            usage(stderr);
            return APP_ERR_USO;
        } else if (target == NULL) {
            target = argv[i];
        } else {
            fprintf(stderr, "Error: sobra el argumento '%s'.\n\n", argv[i]);
            usage(stderr);
            return APP_ERR_USO;
        }
    }

    if (init_db) {
        if (target != NULL) {
            fprintf(stderr, "Error: --init-db no lleva URL ni ID.\n\n");
            usage(stderr);
            return APP_ERR_USO;
        }
        char msg[DB_ERR_LEN];
        int rc = app_init_db(db_path, msg, sizeof msg);
        if (rc != APP_OK) {
            fprintf(stderr, "Error: %s\n", msg);
            return rc;
        }
        printf("Base de datos lista: %s (tablas assets y assets_history).\n", db_path);
        return APP_OK;
    }

    if (target == NULL) {
        usage(stderr);
        return APP_ERR_USO;
    }

    /* Escribir en una conexión que el servidor cerró no debe matar el programa. */
    signal(SIGPIPE, SIG_IGN);

    app_config_t cfg = {
        .host = API_HOST,
        .port = API_PORT,
        .ca_file = NULL, /* certificados raíz del sistema */
        .db_path = db_path,
        .api_key = getenv("SHEETS_API_KEY"),
        .target = target,
        .timeout_sec = TIMEOUT_SEC,
    };

    app_result_t res;
    int rc = app_fetch(&cfg, &res);
    if (rc != APP_OK) {
        fprintf(stderr, "Error: %s\n", res.message);
        return rc;
    }

    app_print_result(stdout, &res);
    return APP_OK;
}