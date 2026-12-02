#ifndef SCHEMA_H
#define SCHEMA_H

#include <stddef.h>

#include "json.h"

/*
 * Schema fijo de la metadata de Google Sheets (T6/T8).
 * Es el mismo que documenta el README, sección "Schema fijo y política ante cambios".
 *
 * Qué hace schema_validate_and_prune() sobre el árbol JSON recibido:
 *   - falta un campo obligatorio, o un campo conocido tiene otro tipo
 *       -> error controlado (devuelve -1 con el motivo en err)
 *   - aparece un campo desconocido
 *       -> se poda (se quita del árbol) y se anota en el informe
 *   - un campo opcional falta -> no es error
 */

#define SCHEMA_ERR_LEN 200
#define SCHEMA_SAMPLES 6
#define SCHEMA_PATH_LEN 96
#define SCHEMA_HASH_HEX_LEN 65 /* 64 caracteres hex + '\0' */

typedef struct {
    int pruned_count;                              /* campos descartados en total (con repetidos) */
    int sample_n;                                  /* cuántas rutas distintas se guardaron */
    char sample[SCHEMA_SAMPLES][SCHEMA_PATH_LEN];  /* primeras rutas distintas */
    int more;                                      /* 1 si hubo más rutas distintas que las guardadas */
} schema_report_t;

/* Devuelve 0 si la respuesta cumple el schema (ya podada), -1 si no. */
int schema_validate_and_prune(jnode_t *root, schema_report_t *report, char *err,
                              size_t errlen);

/*
 * SHA-256 (hex en minúsculas) de la ESTRUCTURA del árbol ya podado: el conjunto
 * ordenado de rutas "campo:tipo", sin valores. Los elementos de un array se
 * agrupan bajo una sola ruta ("sheets[]"), así que agregar o quitar pestañas no
 * cambia el hash. Devuelve 0 si pudo calcularlo, -1 si no.
 */
int schema_hash(const jnode_t *root, char hex[SCHEMA_HASH_HEX_LEN]);

#endif