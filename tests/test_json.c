/*
 * test_json.c - Tests del parser JSON propio (T6). Sin red.
 */

#include "check.h"
#include "json.h"

#include <string.h>

static jnode_t *parse(const char *s, char *err)
{
    return json_parse(s, strlen(s), err, JSON_ERR_LEN);
}

static void test_valores_simples(void)
{
    char err[JSON_ERR_LEN];
    jnode_t *n;

    n = parse("  true ", err);
    CHECK(n != NULL && n->type == J_BOOL && n->boolean == 1);
    json_free(n);

    n = parse("false", err);
    CHECK(n != NULL && n->type == J_BOOL && n->boolean == 0);
    json_free(n);

    n = parse("null", err);
    CHECK(n != NULL && n->type == J_NULL);
    json_free(n);

    n = parse("-12.5e+3", err);
    CHECK(n != NULL && n->type == J_NUMBER && strcmp(n->str, "-12.5e+3") == 0);
    json_free(n);

    n = parse("0", err);
    CHECK(n != NULL && n->type == J_NUMBER);
    json_free(n);

    n = parse("\"hola\"", err);
    CHECK(n != NULL && n->type == J_STRING && strcmp(n->str, "hola") == 0);
    json_free(n);

    n = parse("\"\"", err);
    CHECK(n != NULL && n->type == J_STRING && n->str[0] == '\0');
    json_free(n);
    printf("ok  - valores simples (bool, null, números, strings)\n");
}

static void test_estructuras(void)
{
    char err[JSON_ERR_LEN];
    jnode_t *n = parse(
        "{\"a\": 1, \"b\": [true, null, \"x\"], \"c\": {\"d\": {}} , \"e\": []}",
        err);
    CHECK(n != NULL && n->type == J_OBJECT);

    jnode_t *a = json_get(n, "a");
    CHECK(a != NULL && a->type == J_NUMBER && strcmp(a->str, "1") == 0);

    jnode_t *b = json_get(n, "b");
    CHECK(b != NULL && b->type == J_ARRAY);
    CHECK(b->first->type == J_BOOL);
    CHECK(b->first->next->type == J_NULL);
    CHECK(strcmp(b->first->next->next->str, "x") == 0);
    CHECK(b->first->key == NULL); /* los elementos de un array no tienen nombre */

    jnode_t *d = json_get(json_get(n, "c"), "d");
    CHECK(d != NULL && d->type == J_OBJECT && d->first == NULL);
    CHECK(json_get(n, "e")->type == J_ARRAY);
    CHECK(json_get(n, "no_existe") == NULL);
    CHECK(json_get(a, "x") == NULL); /* a no es un objeto */
    json_free(n);
    printf("ok  - objetos y arrays anidados\n");
}

static void test_escapes_y_unicode(void)
{
    char err[JSON_ERR_LEN];
    jnode_t *n = parse("\"l\\u00ednea\\n\\\"q\\\" \\ud83d\\ude00 \\/\"", err);
    CHECK(n != NULL);
    /* í (U+00ED) = C3 AD, 😀 (U+1F600) = F0 9F 98 80 */
    CHECK(strcmp(n->str, "l\xC3\xADnea\n\"q\" \xF0\x9F\x98\x80 /") == 0);
    json_free(n);

    /* UTF-8 directo se conserva tal cual */
    n = parse("\"ñandú\"", err);
    CHECK(n != NULL && strcmp(n->str, "ñandú") == 0);
    json_free(n);
    printf("ok  - escapes, \\uXXXX y pares sustitutos\n");
}

static void test_invalidos(void)
{
    const char *malos[] = {
        "",                      /* vacío */
        "   ",                   /* solo espacios */
        "{",                     /* truncado */
        "{\"a\": 1",             /* sin cerrar */
        "[1, 2",                 /* array sin cerrar */
        "{\"a\": 1,}",           /* coma final */
        "[1,]",                  /* coma final en array */
        "{'a': 1}",              /* comillas simples */
        "{\"a\" 1}",             /* falta ':' */
        "{a: 1}",                /* nombre sin comillas */
        "\"sin cerrar",          /* string sin cerrar */
        "\"tab\there\"",         /* carácter de control sin escapar */
        "\"\\x\"",               /* escape desconocido */
        "\"\\u12\"",             /* \u incompleto */
        "\"\\ud83d\"",           /* sustituto sin par */
        "\"\\ude00\"",           /* sustituto bajo suelto */
        "\"\\u0000\"",           /* NUL no soportado */
        "01",                    /* ceros a la izquierda */
        "1.",                    /* decimal incompleto */
        "1e",                    /* exponente incompleto */
        "-",                     /* menos solo */
        "tru",                   /* literal incompleto */
        "nulo",                  /* literal mal escrito */
        "{} {}",                 /* texto sobrante */
        "1 2",                   /* texto sobrante */
        "<html>Bad Request</html>", /* no es JSON (error típico de un proxy) */
    };
    for (size_t i = 0; i < sizeof malos / sizeof malos[0]; i++) {
        char err[JSON_ERR_LEN];
        jnode_t *n = parse(malos[i], err);
        if (n != NULL) {
            fprintf(stderr, "se aceptó un JSON inválido: %s\n", malos[i]);
            CHECK(n == NULL);
        }
        CHECK(strstr(err, "JSON inválido") != NULL);
    }
    CHECK(json_parse(NULL, 0, NULL, 0) == NULL); /* nulos y err NULL permitido */
    printf("ok  - %zu entradas inválidas rechazadas con mensaje\n",
           sizeof malos / sizeof malos[0]);
}

static void test_profundidad(void)
{
    char deep[(JSON_MAX_DEPTH + 10) * 2 + 1];
    size_t n = JSON_MAX_DEPTH + 10;
    memset(deep, '[', n);
    memset(deep + n, ']', n);
    deep[2 * n] = '\0';

    char err[JSON_ERR_LEN];
    CHECK(parse(deep, err) == NULL);
    CHECK(strstr(err, "profundo") != NULL);

    char ok[21];
    memset(ok, '[', 10);
    memset(ok + 10, ']', 10);
    ok[20] = '\0';
    jnode_t *t = parse(ok, err);
    CHECK(t != NULL);
    json_free(t);
    printf("ok  - anidamiento excesivo rechazado, uno razonable aceptado\n");
}

static void test_serializar_y_ida_y_vuelta(void)
{
    char err[JSON_ERR_LEN];
    const char *src =
        "{ \"s\" : \"a\\\"b\\\\c\\n\\u0001\" , \"n\": [1, 2.50, -3e2, true, null],"
        " \"o\": {\"x\": \"ñ\"} }";
    jnode_t *a = parse(src, err);
    CHECK(a != NULL);

    char *s1 = json_serialize(a);
    CHECK(s1 != NULL);
    CHECK(strcmp(s1,
                 "{\"s\":\"a\\\"b\\\\c\\n\\u0001\",\"n\":[1,2.50,-3e2,true,null],"
                 "\"o\":{\"x\":\"ñ\"}}") == 0);

    /* Ida y vuelta: parsear lo serializado y volver a serializar da lo mismo. */
    jnode_t *b = parse(s1, err);
    CHECK(b != NULL);
    char *s2 = json_serialize(b);
    CHECK(strcmp(s1, s2) == 0);

    free(s1);
    free(s2);
    json_free(a);
    json_free(b);
    CHECK(json_serialize(NULL) == NULL);
    printf("ok  - serializar y volver a parsear da el mismo JSON\n");
}

static void test_remover(void)
{
    char err[JSON_ERR_LEN];
    jnode_t *n = parse("{\"a\":1,\"b\":2,\"c\":3}", err);
    CHECK(n != NULL);

    CHECK(json_remove(n, json_get(n, "b")) == 1); /* del medio */
    CHECK(json_get(n, "b") == NULL);
    CHECK(json_remove(n, json_get(n, "c")) == 1); /* el último */
    CHECK(json_remove(n, json_get(n, "a")) == 1); /* el único que queda */
    CHECK(n->first == NULL && n->last == NULL);

    char *s = json_serialize(n);
    CHECK(strcmp(s, "{}") == 0);
    free(s);
    CHECK(json_remove(n, NULL) == 0);
    json_free(n);
    printf("ok  - quitar campos (medio, último, único)\n");
}

static void test_nombres_de_tipo(void)
{
    CHECK(strcmp(json_type_name(J_OBJECT), "object") == 0);
    CHECK(strcmp(json_type_name(J_ARRAY), "array") == 0);
    CHECK(strcmp(json_type_name(J_STRING), "string") == 0);
    CHECK(strcmp(json_type_name(J_NUMBER), "number") == 0);
    CHECK(strcmp(json_type_name(J_BOOL), "boolean") == 0);
    CHECK(strcmp(json_type_name(J_NULL), "null") == 0);
    printf("ok  - nombres de tipo\n");
}

int main(void)
{
    test_valores_simples();
    test_estructuras();
    test_escapes_y_unicode();
    test_invalidos();
    test_profundidad();
    test_serializar_y_ida_y_vuelta();
    test_remover();
    test_nombres_de_tipo();
    printf("\nTodos los tests de JSON pasaron.\n");
    return 0;
}