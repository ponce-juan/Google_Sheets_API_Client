#include "db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Definición de las tablas: se genera desde db/schema.sql al compilar (ver
 * Makefile), así hay una sola fuente de verdad. */
#include "db_schema_sql.h"

static void set_err(char *err, const char *what, sqlite3 *conn)
{
    if (err == NULL)
        return;
    const char *msg = conn != NULL ? sqlite3_errmsg(conn) : "error desconocido";
    if (strstr(msg, "no such table") != NULL)
        snprintf(err, DB_ERR_LEN,
                 "%s: la base no tiene las tablas; ejecutá primero ./sheets_client --init-db",
                 what);
    else
        snprintf(err, DB_ERR_LEN, "%s: %s", what, msg);
}

int db_open(db_t *db, const char *path, char *err)
{
    if (err != NULL)
        err[0] = '\0';
    if (db == NULL || path == NULL) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "base de datos: argumentos inválidos");
        return -1;
    }
    db->conn = NULL;

    sqlite3 *conn = NULL;
    if (sqlite3_open_v2(path, &conn, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) !=
        SQLITE_OK) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "no se pudo abrir la base '%s': %s", path,
                     conn != NULL ? sqlite3_errmsg(conn) : "sin memoria");
        sqlite3_close(conn);
        return -1;
    }
    sqlite3_busy_timeout(conn, 3000);

    /* SQLite no valida las foreign keys salvo que se active en cada conexión. */
    char *msg = NULL;
    if (sqlite3_exec(conn, "PRAGMA foreign_keys = ON;", NULL, NULL, &msg) != SQLITE_OK) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "no se pudieron activar las foreign keys: %s",
                     msg != NULL ? msg : "error");
        sqlite3_free(msg);
        sqlite3_close(conn);
        return -1;
    }

    db->conn = conn;
    return 0;
}

void db_close(db_t *db)
{
    if (db != NULL && db->conn != NULL) {
        sqlite3_close(db->conn);
        db->conn = NULL;
    }
}

int db_init_schema(db_t *db, char *err)
{
    if (err != NULL)
        err[0] = '\0';
    if (db == NULL || db->conn == NULL) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "base de datos no abierta");
        return -1;
    }
    char *msg = NULL;
    if (sqlite3_exec(db->conn, DB_SCHEMA_SQL, NULL, NULL, &msg) != SQLITE_OK) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "no se pudieron crear las tablas: %s",
                     msg != NULL ? msg : "error");
        sqlite3_free(msg);
        return -1;
    }
    return 0;
}

int db_is_initialized(db_t *db)
{
    if (db == NULL || db->conn == NULL)
        return 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn,
                           "SELECT count(*) FROM sqlite_master WHERE type = 'table' "
                           "AND name IN ('assets', 'assets_history')",
                           -1, &st, NULL) != SQLITE_OK)
        return 0;
    int ok = sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2;
    sqlite3_finalize(st);
    return ok;
}

/* ---------- guardado con versionado ---------- */

static int exec(db_t *db, const char *sql, char *err)
{
    if (sqlite3_exec(db->conn, sql, NULL, NULL, NULL) != SQLITE_OK) {
        set_err(err, "error de base de datos", db->conn);
        return -1;
    }
    return 0;
}

/* Prepara una sentencia y le asigna los parámetros de texto (NULL = SQL NULL). */
static sqlite3_stmt *prepare_bind(db_t *db, const char *sql, int n, const char *const *text,
                                  char *err)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->conn, sql, -1, &st, NULL) != SQLITE_OK) {
        set_err(err, "no se pudo preparar la consulta", db->conn);
        return NULL;
    }
    for (int i = 0; i < n; i++) {
        int rc = text[i] != NULL ? sqlite3_bind_text(st, i + 1, text[i], -1, SQLITE_TRANSIENT)
                                 : sqlite3_bind_null(st, i + 1);
        if (rc != SQLITE_OK) {
            set_err(err, "no se pudo enlazar un parámetro", db->conn);
            sqlite3_finalize(st);
            return NULL;
        }
    }
    return st;
}

/* Ejecuta una sentencia que no devuelve filas. */
static int run(db_t *db, const char *sql, int n, const char *const *text, char *err)
{
    sqlite3_stmt *st = prepare_bind(db, sql, n, text, err);
    if (st == NULL)
        return -1;
    int rc = sqlite3_step(st);
    if (rc != SQLITE_DONE) {
        set_err(err, "no se pudo guardar", db->conn);
        sqlite3_finalize(st);
        return -1;
    }
    sqlite3_finalize(st);
    return 0;
}

static char *dup_text(const unsigned char *s)
{
    if (s == NULL)
        return NULL;
    size_t n = strlen((const char *)s) + 1;
    char *p = malloc(n);
    if (p != NULL)
        memcpy(p, s, n);
    return p;
}

int db_save_asset(db_t *db, const char *asset_uri, const char *title, const char *payload,
                  const char *hash, db_outcome_t *outcome, char *err)
{
    if (err != NULL)
        err[0] = '\0';
    if (db == NULL || db->conn == NULL || asset_uri == NULL || payload == NULL ||
        hash == NULL || outcome == NULL) {
        if (err != NULL)
            snprintf(err, DB_ERR_LEN, "base de datos: argumentos inválidos");
        return -1;
    }

    int rc = -1;
    char *old_hash = NULL;
    char *old_payload = NULL;
    sqlite3_int64 id = 0;
    int exists = 0;

    /* IMMEDIATE: toma el permiso de escritura desde el principio, así nadie
     * cambia la fila entre que la leemos y la actualizamos. */
    if (exec(db, "BEGIN IMMEDIATE", err) < 0)
        return -1;

    /* 1. ¿Existe ya el asset? */
    {
        const char *p[] = {asset_uri};
        sqlite3_stmt *st = prepare_bind(
            db, "SELECT id, schema_hash, meta_payload FROM assets WHERE asset_uri = ?1", 1, p,
            err);
        if (st == NULL)
            goto done;
        int s = sqlite3_step(st);
        if (s == SQLITE_ROW) {
            exists = 1;
            id = sqlite3_column_int64(st, 0);
            old_hash = dup_text(sqlite3_column_text(st, 1));
            old_payload = dup_text(sqlite3_column_text(st, 2));
            if (old_hash == NULL || old_payload == NULL) {
                sqlite3_finalize(st);
                if (err != NULL)
                    snprintf(err, DB_ERR_LEN, "sin memoria");
                goto done;
            }
        } else if (s != SQLITE_DONE) {
            set_err(err, "no se pudo consultar el asset", db->conn);
            sqlite3_finalize(st);
            goto done;
        }
        sqlite3_finalize(st);
    }

    if (!exists) {
        /* 2a. Asset nuevo */
        const char *p[] = {asset_uri, title, payload, hash};
        if (run(db,
                "INSERT INTO assets (asset_uri, title, entity, provider, meta_payload, "
                "schema_hash) VALUES (?1, ?2, 'spreadsheet', 'google_sheets', ?3, ?4)",
                4, p, err) < 0)
            goto done;
        *outcome = DB_INSERTED;
    } else if (strcmp(old_hash, hash) == 0) {
        /* 2b. Misma estructura: se refresca el contenido, sin historial */
        char idtxt[32];
        snprintf(idtxt, sizeof idtxt, "%lld", (long long)id);
        const char *p[] = {title, payload, idtxt};
        if (run(db,
                "UPDATE assets SET title = ?1, meta_payload = ?2, "
                "updated_at = CURRENT_TIMESTAMP WHERE id = CAST(?3 AS INTEGER)",
                3, p, err) < 0)
            goto done;
        *outcome = DB_UPDATED;
    } else {
        /* 2c. Cambió la estructura: primero el estado previo al historial... */
        char idtxt[32];
        snprintf(idtxt, sizeof idtxt, "%lld", (long long)id);
        const char *h[] = {idtxt, old_payload, old_hash};
        if (run(db,
                "INSERT INTO assets_history (asset_id, history_payload, schema_hash) "
                "VALUES (CAST(?1 AS INTEGER), ?2, ?3)",
                3, h, err) < 0)
            goto done;
        /* ...y recién después se pisa la fila vigente. */
        const char *p[] = {title, payload, hash, idtxt};
        if (run(db,
                "UPDATE assets SET title = ?1, meta_payload = ?2, schema_hash = ?3, "
                "updated_at = CURRENT_TIMESTAMP WHERE id = CAST(?4 AS INTEGER)",
                4, p, err) < 0)
            goto done;
        *outcome = DB_NEW_VERSION;
    }

    if (exec(db, "COMMIT", err) < 0)
        goto done;
    rc = 0;

done:
    if (rc < 0) {
        /* Se conserva el mensaje original aunque el ROLLBACK diga algo. */
        sqlite3_exec(db->conn, "ROLLBACK", NULL, NULL, NULL);
    }
    free(old_hash);
    free(old_payload);
    return rc;
}

const char *db_outcome_text(db_outcome_t o)
{
    switch (o) {
    case DB_INSERTED:
        return "asset nuevo guardado";
    case DB_UPDATED:
        return "asset actualizado (misma estructura, sin nueva versión)";
    case DB_NEW_VERSION:
        return "asset actualizado: cambió la estructura, el estado anterior pasó al historial";
    }
    return "";
}