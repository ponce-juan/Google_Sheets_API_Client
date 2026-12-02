#ifndef JSON_H
#define JSON_H

#include <stddef.h>

/*
 * Parser JSON propio (T6). Construye un árbol en memoria.
 *
 * Soporta el JSON completo del estándar (objetos, arrays, strings con
 * escapes y \uXXXX, números, true/false/null). Rechaza texto mal formado,
 * texto sobrante después del valor y anidamiento mayor a JSON_MAX_DEPTH.
 */

#define JSON_MAX_DEPTH 64
#define JSON_ERR_LEN 160

typedef enum {
    J_NULL,
    J_BOOL,
    J_NUMBER,
    J_STRING,
    J_ARRAY,
    J_OBJECT
} jtype_t;

typedef struct jnode {
    jtype_t type;
    char *key;           /* nombre del campo si el padre es un objeto, si no NULL */
    char *str;           /* J_STRING: texto decodificado. J_NUMBER: texto original */
    int boolean;         /* J_BOOL */
    struct jnode *first; /* primer hijo (J_ARRAY / J_OBJECT) */
    struct jnode *last;  /* último hijo */
    struct jnode *next;  /* hermano siguiente */
} jnode_t;

/* Parsea text[0..len). Devuelve la raíz o NULL (con el motivo en err). */
jnode_t *json_parse(const char *text, size_t len, char *err, size_t errlen);

/* Libera el árbol completo. Acepta NULL. */
void json_free(jnode_t *n);

/* Hijo de un objeto por nombre, o NULL si no existe o obj no es un objeto. */
jnode_t *json_get(const jnode_t *obj, const char *key);

/* Saca child de parent y lo libera. Devuelve 1 si lo encontró, 0 si no. */
int json_remove(jnode_t *parent, jnode_t *child);

/* JSON compacto (sin espacios) en memoria nueva; liberar con free(). */
char *json_serialize(const jnode_t *n);

/* "object", "array", "string", "number", "boolean" o "null". */
const char *json_type_name(jtype_t t);

#endif