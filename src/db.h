#ifndef DB_H
#define DB_H

#include <sqlite3.h>

/*
 * Persistencia en SQLite (T7) y versionado de schema (T8).
 *
 * Regla de db_save_asset(), todo dentro de UNA transacción:
 *   - no existe el asset                -> INSERT en assets
 *   - existe y el schema_hash es igual  -> UPDATE de title, meta_payload y updated_at
 *   - existe y el schema_hash cambió    -> primero se copia el estado previo
 *                                          (payload + hash) a assets_history y
 *                                          recién después se hace el UPDATE
 * Si algo falla, se deshace todo (ROLLBACK): nunca queda un historial a medias.
 */

#define DB_ERR_LEN 256
#define DB_HASH_LEN 64 /* largo del SHA-256 en hexadecimal */

typedef struct {
    sqlite3 *conn;
} db_t;

typedef enum {
    DB_INSERTED,    /* asset nuevo */
    DB_UPDATED,     /* mismo schema_hash: se refrescó el contenido */
    DB_NEW_VERSION  /* cambió el schema_hash: el estado previo fue al historial */
} db_outcome_t;

/* Abre (o crea) el archivo de base y activa las foreign keys. 0 = ok, -1 = error. */
int db_open(db_t *db, const char *path, char *err);

void db_close(db_t *db);

/* Crea las tablas e índices si no existen (se puede repetir sin riesgo). */
int db_init_schema(db_t *db, char *err);

/* 1 si existen las tablas assets y assets_history, 0 si no. */
int db_is_initialized(db_t *db);

/*
 * Guarda el asset según la regla de arriba.
 *   asset_uri : clave única, ej. https://docs.google.com/spreadsheets/d/<ID>
 *   title     : título de la planilla (puede ser NULL)
 *   payload   : JSON ya validado y podado
 *   hash      : schema_hash, 64 caracteres hexadecimales
 */
int db_save_asset(db_t *db, const char *asset_uri, const char *title,
                  const char *payload, const char *hash, db_outcome_t *outcome,
                  char *err);

/* Texto en español para mostrar el resultado. */
const char *db_outcome_text(db_outcome_t o);

#endif