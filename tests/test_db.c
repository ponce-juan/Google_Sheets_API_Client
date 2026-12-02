/*
 * test_db.c - Tests de la base SQLite y del versionado (T7/T8).
 * Usan SQLite en memoria (":memory:"): sin archivos ni red.
 * Se corren desde la raíz del proyecto (comparan con db/schema.sql).
 */

#include "check.h"
#include "db.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define URI "https://docs.google.com/spreadsheets/d/1A2b3C4d5E6f7G8h9I0jKlMnOpQrStUvWxYz_-abcdEF"
#define HASH_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define HASH_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define HASH_C "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"

/* Ejecuta una consulta que devuelve un número (o -1 si falla). */
static long long scalar(db_t *db, const char *sql)
{
    sqlite3_stmt *st = NULL;
    CHECK(sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) == SQLITE_OK);
    long long v = -1;
    if (sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return v;
}

/* Ejecuta una consulta que devuelve un texto; lo copia en out. */
static void text(db_t *db, const char *sql, char *out, size_t n)
{
    sqlite3_stmt *st = NULL;
    CHECK(sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) == SQLITE_OK);
    out[0] = '\0';
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0) != NULL)
        snprintf(out, n, "%s", (const char *)sqlite3_column_text(st, 0));
    sqlite3_finalize(st);
}

static db_t nueva_base(void)
{
    db_t db;
    char err[DB_ERR_LEN];
    CHECK(db_open(&db, ":memory:", err) == 0);
    CHECK(db_init_schema(&db, err) == 0);
    return db;
}

static void test_schema_y_foreign_keys(void)
{
    db_t db = nueva_base();
    char err[DB_ERR_LEN];

    CHECK(db_is_initialized(&db) == 1);
    CHECK(db_init_schema(&db, err) == 0); /* repetible: usa IF NOT EXISTS */
    CHECK(scalar(&db, "SELECT count(*) FROM sqlite_master WHERE name IN "
                      "('assets','assets_history','idx_assets_history_asset_id')") == 3);
    CHECK(scalar(&db, "PRAGMA foreign_keys") == 1);
    db_close(&db);
    CHECK(db.conn == NULL);
    db_close(&db); /* doble cierre: no rompe */
    printf("ok  - tablas e índice creados, repetible, foreign keys activas\n");
}

static void test_insert(void)
{
    db_t db = nueva_base();
    char err[DB_ERR_LEN];
    db_outcome_t o;

    CHECK(db_save_asset(&db, URI, "Planilla", "{\"a\":1}", HASH_A, &o, err) == 0);
    CHECK(o == DB_INSERTED);
    CHECK(scalar(&db, "SELECT count(*) FROM assets") == 1);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 0);

    char t[256];
    text(&db, "SELECT entity || '/' || provider FROM assets", t, sizeof t);
    CHECK(strcmp(t, "spreadsheet/google_sheets") == 0);
    text(&db, "SELECT title FROM assets", t, sizeof t);
    CHECK(strcmp(t, "Planilla") == 0);

    /* título nulo permitido */
    CHECK(db_save_asset(&db, URI "x", NULL, "{}", HASH_A, &o, err) == 0);
    CHECK(scalar(&db, "SELECT count(*) FROM assets WHERE title IS NULL") == 1);
    db_close(&db);
    printf("ok  - primer guardado: INSERT, sin historial\n");
}

static void test_mismo_hash_actualiza_sin_historial(void)
{
    db_t db = nueva_base();
    char err[DB_ERR_LEN];
    db_outcome_t o;

    CHECK(db_save_asset(&db, URI, "Titulo 1", "{\"a\":1}", HASH_A, &o, err) == 0);
    /* se fuerza un updated_at viejo para comprobar que el UPDATE lo renueva */
    CHECK(sqlite3_exec(db.conn, "UPDATE assets SET updated_at = '2000-01-01 00:00:00'", NULL,
                       NULL, NULL) == SQLITE_OK);

    CHECK(db_save_asset(&db, URI, "Titulo 2", "{\"a\":2}", HASH_A, &o, err) == 0);
    CHECK(o == DB_UPDATED);
    CHECK(scalar(&db, "SELECT count(*) FROM assets") == 1);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 0); /* sin historial */

    char t[256];
    text(&db, "SELECT title FROM assets", t, sizeof t);
    CHECK(strcmp(t, "Titulo 2") == 0);
    text(&db, "SELECT meta_payload FROM assets", t, sizeof t);
    CHECK(strcmp(t, "{\"a\":2}") == 0);
    CHECK(scalar(&db, "SELECT updated_at > '2000-01-01 00:00:00' FROM assets") == 1);
    db_close(&db);
    printf("ok  - mismo hash: UPDATE de contenido y updated_at, sin historial\n");
}

static void test_hash_distinto_versiona(void)
{
    db_t db = nueva_base();
    char err[DB_ERR_LEN];
    db_outcome_t o;

    CHECK(db_save_asset(&db, URI, "v1", "{\"version\":1}", HASH_A, &o, err) == 0);
    CHECK(db_save_asset(&db, URI, "v2", "{\"version\":2}", HASH_B, &o, err) == 0);
    CHECK(o == DB_NEW_VERSION);

    /* assets guarda lo vigente... */
    char t[256];
    text(&db, "SELECT meta_payload FROM assets", t, sizeof t);
    CHECK(strcmp(t, "{\"version\":2}") == 0);
    text(&db, "SELECT schema_hash FROM assets", t, sizeof t);
    CHECK(strcmp(t, HASH_B) == 0);
    CHECK(scalar(&db, "SELECT count(*) FROM assets") == 1);

    /* ...y el historial, el estado anterior con SU hash. */
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 1);
    text(&db, "SELECT history_payload FROM assets_history", t, sizeof t);
    CHECK(strcmp(t, "{\"version\":1}") == 0);
    text(&db, "SELECT schema_hash FROM assets_history", t, sizeof t);
    CHECK(strcmp(t, HASH_A) == 0);
    CHECK(scalar(&db, "SELECT a.id = h.asset_id FROM assets a, assets_history h") == 1);

    /* Otro cambio: segunda fila de historial, con el estado v2. */
    CHECK(db_save_asset(&db, URI, "v3", "{\"version\":3}", HASH_C, &o, err) == 0);
    CHECK(o == DB_NEW_VERSION);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 2);
    text(&db, "SELECT history_payload FROM assets_history ORDER BY id DESC LIMIT 1", t,
         sizeof t);
    CHECK(strcmp(t, "{\"version\":2}") == 0);

    /* Volver a guardar lo mismo no suma historial. */
    CHECK(db_save_asset(&db, URI, "v3", "{\"version\":3}", HASH_C, &o, err) == 0);
    CHECK(o == DB_UPDATED);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 2);
    db_close(&db);
    printf("ok  - hash distinto: el estado previo va al historial y recién después se actualiza\n");
}

static void test_rollback_si_falla(void)
{
    db_t db = nueva_base();
    char err[DB_ERR_LEN];
    db_outcome_t o;

    CHECK(db_save_asset(&db, URI, "v1", "{\"version\":1}", HASH_A, &o, err) == 0);

    /* Un hash de largo incorrecto viola el CHECK de la tabla. El historial se
     * escribe ANTES del UPDATE: si todo no se deshace, quedaría una copia
     * en assets_history sin que assets haya cambiado. */
    CHECK(db_save_asset(&db, URI, "v2", "{\"version\":2}", "corto", &o, err) == -1);
    CHECK(strstr(err, "CHECK constraint failed") != NULL);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 0);
    char t[256];
    text(&db, "SELECT meta_payload FROM assets", t, sizeof t);
    CHECK(strcmp(t, "{\"version\":1}") == 0);

    /* Un JSON roto en el INSERT inicial tampoco deja nada. */
    CHECK(db_save_asset(&db, URI "otro", "t", "{no es json", HASH_A, &o, err) == -1);
    CHECK(strstr(err, "CHECK constraint failed") != NULL);
    CHECK(scalar(&db, "SELECT count(*) FROM assets") == 1);

    /* Y la conexión sigue usable (la transacción se cerró). */
    CHECK(db_save_asset(&db, URI, "v2", "{\"version\":2}", HASH_B, &o, err) == 0);
    CHECK(o == DB_NEW_VERSION);
    db_close(&db);
    printf("ok  - si algo falla se deshace todo: no queda historial a medias\n");
}

static void test_reglas_de_la_base(void)
{
    db_t db = nueva_base();
    char *msg;

    /* Lo que la propia base rechaza, aunque otro programa intente saltarse el cliente. */
    const char *malos[] = {
        "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) VALUES "
        "('u1','spreadsheet','google_sheets','{roto',  '" HASH_A "')",
        "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) VALUES "
        "('u2','otra_cosa','google_sheets','{}', '" HASH_A "')",
        "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) VALUES "
        "('u3','spreadsheet','otro_proveedor','{}', '" HASH_A "')",
        "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) VALUES "
        "('u4','spreadsheet','google_sheets','{}', 'corto')",
        "INSERT INTO assets_history (asset_id,history_payload,schema_hash) VALUES "
        "(999,'{}','" HASH_A "')", /* asset inexistente: foreign key */
    };
    for (size_t i = 0; i < sizeof malos / sizeof malos[0]; i++) {
        msg = NULL;
        int rc = sqlite3_exec(db.conn, malos[i], NULL, NULL, &msg);
        if (rc == SQLITE_OK)
            fprintf(stderr, "la base aceptó algo inválido: %s\n", malos[i]);
        CHECK(rc != SQLITE_OK);
        sqlite3_free(msg);
    }

    /* asset_uri único */
    CHECK(sqlite3_exec(db.conn,
                       "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) "
                       "VALUES ('dup','spreadsheet','google_sheets','{}','" HASH_A "')",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(sqlite3_exec(db.conn,
                       "INSERT INTO assets (asset_uri,entity,provider,meta_payload,schema_hash) "
                       "VALUES ('dup','spreadsheet','google_sheets','{}','" HASH_A "')",
                       NULL, NULL, NULL) != SQLITE_OK);

    /* ON DELETE CASCADE: borrar el asset borra su historial */
    CHECK(sqlite3_exec(db.conn,
                       "INSERT INTO assets_history (asset_id,history_payload,schema_hash) "
                       "SELECT id,'{}','" HASH_A "' FROM assets",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 1);
    CHECK(sqlite3_exec(db.conn, "DELETE FROM assets", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(scalar(&db, "SELECT count(*) FROM assets_history") == 0);
    db_close(&db);
    printf("ok  - la base rechaza JSON roto, constantes erróneas, hash corto, FK rota y URI repetida\n");
}

static void test_sin_tablas(void)
{
    db_t db;
    char err[DB_ERR_LEN];
    db_outcome_t o;
    CHECK(db_open(&db, ":memory:", err) == 0); /* sin init_schema */
    CHECK(db_is_initialized(&db) == 0);
    CHECK(db_is_initialized(NULL) == 0);
    CHECK(db_save_asset(&db, URI, "t", "{}", HASH_A, &o, err) == -1);
    CHECK(strstr(err, "--init-db") != NULL);
    db_close(&db);
    printf("ok  - base sin tablas: el error indica ejecutar --init-db (%s)\n", err);
}

static void test_archivo_y_errores_de_apertura(void)
{
    db_t db;
    char err[DB_ERR_LEN];
    CHECK(db_open(&db, "/no/existe/carpeta/x.db", err) == -1);
    CHECK(strstr(err, "no se pudo abrir la base") != NULL);
    CHECK(db_open(NULL, ":memory:", err) == -1);
    CHECK(db_open(&db, NULL, err) == -1);
    CHECK(db_init_schema(NULL, err) == -1);
    db_outcome_t o;
    CHECK(db_save_asset(NULL, URI, "t", "{}", HASH_A, &o, err) == -1);

    /* Un archivo real: lo guardado sobrevive al cerrar y volver a abrir. */
    char path[] = "/tmp/test_db_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    CHECK(db_open(&db, path, err) == 0);
    CHECK(db_init_schema(&db, err) == 0);
    CHECK(db_save_asset(&db, URI, "t", "{\"k\":1}", HASH_A, &o, err) == 0);
    db_close(&db);
    CHECK(db_open(&db, path, err) == 0);
    CHECK(scalar(&db, "SELECT count(*) FROM assets") == 1);
    db_close(&db);
    unlink(path);
    printf("ok  - errores de apertura y persistencia en archivo real\n");
}

/* La definición que usa el programa sale de db/schema.sql: se comprueba que
 * crea exactamente las mismas tablas que ese archivo. */
static void test_schema_coincide_con_archivo(void)
{
    db_t a = nueva_base();
    db_t b;
    char err[DB_ERR_LEN];
    CHECK(db_open(&b, ":memory:", err) == 0);
    char *sql = read_whole_file("db/schema.sql", NULL);
    CHECK(sqlite3_exec(b.conn, sql, NULL, NULL, NULL) == SQLITE_OK);
    free(sql);

    const char *q = "SELECT group_concat(sql, '|') FROM (SELECT sql FROM sqlite_master "
                    "WHERE sql IS NOT NULL ORDER BY name)";
    char ta[4096], tb[4096];
    text(&a, q, ta, sizeof ta);
    text(&b, q, tb, sizeof tb);
    CHECK(ta[0] != '\0');
    CHECK(strcmp(ta, tb) == 0);
    db_close(&a);
    db_close(&b);
    printf("ok  - las tablas del programa coinciden con db/schema.sql\n");
}

int main(void)
{
    test_schema_y_foreign_keys();
    test_insert();
    test_mismo_hash_actualiza_sin_historial();
    test_hash_distinto_versiona();
    test_rollback_si_falla();
    test_reglas_de_la_base();
    test_sin_tablas();
    test_archivo_y_errores_de_apertura();
    test_schema_coincide_con_archivo();
    printf("\nTodos los tests de base de datos pasaron.\n");
    return 0;
}