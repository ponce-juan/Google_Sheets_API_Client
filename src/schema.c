#include "schema.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

/*
 * Definición del schema como tablas.
 *   name     : nombre del campo (la tabla termina con name == NULL)
 *   type     : tipo JSON esperado
 *   required : 1 si es obligatorio
 *   fields   : campos permitidos dentro de un objeto, o de los objetos de un
 *              array. NULL = contenido opaco: se valida solo el tipo y se
 *              guarda tal cual (no se poda por dentro ni entra al hash).
 */
typedef struct schema_node {
    const char *name;
    jtype_t type;
    int required;
    const struct schema_node *fields;
} schema_node_t;

static const schema_node_t GRID_PROPERTIES[] = {
    {"rowCount", J_NUMBER, 0, NULL},
    {"columnCount", J_NUMBER, 0, NULL},
    {NULL, J_NULL, 0, NULL},
};

static const schema_node_t SHEET_PROPERTIES[] = {
    {"sheetId", J_NUMBER, 0, NULL},
    {"title", J_STRING, 0, NULL},
    {"index", J_NUMBER, 0, NULL},
    {"sheetType", J_STRING, 0, NULL},
    {"gridProperties", J_OBJECT, 0, GRID_PROPERTIES},
    {NULL, J_NULL, 0, NULL},
};

static const schema_node_t SHEET_ITEM[] = {
    {"properties", J_OBJECT, 1, SHEET_PROPERTIES},
    {NULL, J_NULL, 0, NULL},
};

static const schema_node_t SPREADSHEET_PROPERTIES[] = {
    {"title", J_STRING, 1, NULL},
    {"locale", J_STRING, 0, NULL},
    {"timeZone", J_STRING, 0, NULL},
    {"autoRecalc", J_STRING, 0, NULL},
    {"defaultFormat", J_OBJECT, 0, NULL}, /* opaco: formato de celda por defecto */
    {NULL, J_NULL, 0, NULL},
};

static const schema_node_t ROOT_FIELDS[] = {
    {"spreadsheetId", J_STRING, 1, NULL},
    {"spreadsheetUrl", J_STRING, 0, NULL},
    {"properties", J_OBJECT, 1, SPREADSHEET_PROPERTIES},
    {"sheets", J_ARRAY, 1, SHEET_ITEM},
    {NULL, J_NULL, 0, NULL},
};

/* ---------- utilidades ---------- */

static void join_path(char *out, size_t n, const char *parent, const char *name)
{
    if (parent[0] == '\0')
        snprintf(out, n, "%s", name);
    else
        snprintf(out, n, "%s.%s", parent, name);
}

static const schema_node_t *find_field(const schema_node_t *fields,
                                       const char *name)
{
    for (const schema_node_t *f = fields; f->name != NULL; f++)
        if (strcmp(f->name, name) == 0)
            return f;
    return NULL;
}

/* ---------- validación y poda ---------- */

typedef struct {
    schema_report_t *report;
    char *err;
    size_t errlen;
} ctx_t;

/* Guarda el mensaje de error (si hay buffer) y devuelve -1. */
static int fail(ctx_t *c, const char *fmt, ...)
{
    if (c->err != NULL && c->errlen > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(c->err, c->errlen, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static void note_pruned(ctx_t *c, const char *path)
{
    schema_report_t *r = c->report;
    if (r == NULL)
        return;
    r->pruned_count++;
    for (int i = 0; i < r->sample_n; i++)
        if (strcmp(r->sample[i], path) == 0)
            return;
    if (r->sample_n < SCHEMA_SAMPLES) {
        snprintf(r->sample[r->sample_n], SCHEMA_PATH_LEN, "%s", path);
        r->sample_n++;
    } else {
        r->more = 1;
    }
}

static int validate_object(ctx_t *c, jnode_t *obj, const schema_node_t *fields,
                           const char *path);

/* Valida un valor contra la definición de su campo. */
static int validate_value(ctx_t *c, jnode_t *v, const schema_node_t *f,
                          const char *path)
{
    if (v->type != f->type)
        return fail(c, "el campo '%s' debería ser %s pero es %s", path,
                    json_type_name(f->type), json_type_name(v->type));

    if (f->fields == NULL)
        return 0; /* escalar u opaco: nada más que revisar */

    if (f->type == J_OBJECT)
        return validate_object(c, v, f->fields, path);

    /* array de objetos */
    char item_path[SCHEMA_PATH_LEN + 4]; /* + "[]" */
    snprintf(item_path, sizeof item_path, "%s[]", path);
    for (jnode_t *e = v->first; e != NULL; e = e->next) {
        if (e->type != J_OBJECT)
            return fail(c, "el campo '%s' debería ser object pero es %s",
                        item_path, json_type_name(e->type));
        if (validate_object(c, e, f->fields, item_path) < 0)
            return -1;
    }
    return 0;
}

static int validate_object(ctx_t *c, jnode_t *obj, const schema_node_t *fields,
                           const char *path)
{
    char child_path[SCHEMA_PATH_LEN];

    /* 1. Campos conocidos: obligatorios presentes y con el tipo correcto. */
    for (const schema_node_t *f = fields; f->name != NULL; f++) {
        join_path(child_path, sizeof child_path, path, f->name);
        jnode_t *v = json_get(obj, f->name);
        if (v == NULL) {
            if (f->required)
                return fail(c, "falta el campo obligatorio '%s'", child_path);
            continue;
        }
        if (validate_value(c, v, f, child_path) < 0)
            return -1;
    }

    /* 2. Campos desconocidos (y repetidos): se podan. */
    jnode_t *child = obj->first;
    while (child != NULL) {
        jnode_t *next = child->next;
        const schema_node_t *f = find_field(fields, child->key);
        int duplicated = (f != NULL && json_get(obj, child->key) != child);
        if (f == NULL || duplicated) {
            join_path(child_path, sizeof child_path, path, child->key);
            note_pruned(c, child_path);
            json_remove(obj, child);
        }
        child = next;
    }
    return 0;
}

int schema_validate_and_prune(jnode_t *root, schema_report_t *report, char *err,
                              size_t errlen)
{
    if (err != NULL && errlen > 0)
        err[0] = '\0';
    if (report != NULL)
        memset(report, 0, sizeof *report);

    ctx_t c = {report, err, errlen};
    if (root == NULL || root->type != J_OBJECT) {
        if (err != NULL && errlen > 0)
            snprintf(err, errlen, "la respuesta debería ser un objeto JSON pero es %s",
                     root == NULL ? "nula" : json_type_name(root->type));
        return -1;
    }
    return validate_object(&c, root, ROOT_FIELDS, "");
}

/* ---------- hash de la estructura ---------- */

typedef struct {
    char **lines;
    size_t n;
    size_t cap;
    int failed;
} lines_t;

static void add_line(lines_t *l, const char *path, jtype_t type)
{
    if (l->failed)
        return;
    if (l->n == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 32;
        char **p = realloc(l->lines, cap * sizeof *p);
        if (p == NULL) {
            l->failed = 1;
            return;
        }
        l->lines = p;
        l->cap = cap;
    }
    size_t len = strlen(path) + 1 + strlen(json_type_name(type)) + 1;
    char *s = malloc(len);
    if (s == NULL) {
        l->failed = 1;
        return;
    }
    snprintf(s, len, "%s:%s", path, json_type_name(type));
    l->lines[l->n++] = s;
}

static void collect_object(lines_t *l, const jnode_t *obj,
                           const schema_node_t *fields, const char *path)
{
    char child_path[SCHEMA_PATH_LEN];
    for (const jnode_t *c = obj->first; c != NULL; c = c->next) {
        const schema_node_t *f = find_field(fields, c->key);
        if (f == NULL)
            continue; /* no debería pasar: el árbol ya está podado */
        join_path(child_path, sizeof child_path, path, c->key);
        add_line(l, child_path, c->type);

        if (f->fields == NULL)
            continue; /* opaco: solo cuenta su propia ruta y tipo */
        if (c->type == J_OBJECT) {
            collect_object(l, c, f->fields, child_path);
        } else if (c->type == J_ARRAY) {
            char item_path[SCHEMA_PATH_LEN + 4]; /* + "[]" */
            snprintf(item_path, sizeof item_path, "%s[]", child_path);
            for (const jnode_t *e = c->first; e != NULL; e = e->next) {
                add_line(l, item_path, e->type);
                if (e->type == J_OBJECT)
                    collect_object(l, e, f->fields, item_path);
            }
        }
    }
}

static int cmp_lines(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int schema_hash(const jnode_t *root, char hex[SCHEMA_HASH_HEX_LEN])
{
    if (root == NULL || root->type != J_OBJECT || hex == NULL)
        return -1;

    lines_t l = {0};
    collect_object(&l, root, ROOT_FIELDS, "");

    int rc = -1;
    char *text = NULL;
    if (!l.failed) {
        qsort(l.lines, l.n, sizeof *l.lines, cmp_lines);

        /* Se arma el texto con las rutas distintas, una por línea. */
        size_t total = 1;
        for (size_t i = 0; i < l.n; i++)
            total += strlen(l.lines[i]) + 1;
        text = malloc(total);
        if (text != NULL) {
            size_t pos = 0;
            for (size_t i = 0; i < l.n; i++) {
                if (i > 0 && strcmp(l.lines[i], l.lines[i - 1]) == 0)
                    continue; /* duplicada: varias pestañas con los mismos campos */
                size_t len = strlen(l.lines[i]);
                memcpy(text + pos, l.lines[i], len);
                pos += len;
                text[pos++] = '\n';
            }
            text[pos] = '\0';

            unsigned char md[EVP_MAX_MD_SIZE];
            unsigned int mdlen = 0;
            if (EVP_Digest(text, pos, md, &mdlen, EVP_sha256(), NULL) == 1 &&
                mdlen == 32) {
                for (unsigned i = 0; i < mdlen; i++)
                    snprintf(hex + 2 * i, 3, "%02x", md[i]);
                rc = 0;
            }
        }
    }

    free(text);
    for (size_t i = 0; i < l.n; i++)
        free(l.lines[i]);
    free(l.lines);
    return rc;
}