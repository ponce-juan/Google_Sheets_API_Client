/*
 * test_schema.c - Tests del schema fijo, la poda y el hash (T6/T8). Sin red.
 * Se corren desde la raíz del proyecto (usan tests/fixtures/).
 */

#include "check.h"
#include "json.h"
#include "schema.h"

#include <string.h>

/* Hashes calculados aparte con una implementación independiente (Python) de la
 * regla del README: SHA-256 de las rutas "campo:tipo" ordenadas, una por línea. */
#define HASH_OK_DOS_HOJAS \
    "68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71"
#define HASH_SIN_OPCIONALES \
    "8c5c92e99f353078979f584e25566b2765643af1bae9d4138a1b03962a06439c"

static jnode_t *load(const char *name)
{
    char path[160], err[JSON_ERR_LEN];
    snprintf(path, sizeof path, "tests/fixtures/%s", name);
    size_t len;
    char *txt = read_whole_file(path, &len);
    jnode_t *n = json_parse(txt, len, err, sizeof err);
    if (n == NULL)
        fprintf(stderr, "%s: %s\n", name, err);
    CHECK(n != NULL);
    free(txt);
    return n;
}

/* Carga, valida y calcula el hash de un fixture que debe ser válido. */
static jnode_t *load_valid(const char *name, char hash[SCHEMA_HASH_HEX_LEN],
                           schema_report_t *rep)
{
    char err[SCHEMA_ERR_LEN];
    jnode_t *n = load(name);
    if (schema_validate_and_prune(n, rep, err, sizeof err) != 0)
        fprintf(stderr, "%s: %s\n", name, err);
    CHECK(schema_validate_and_prune(n, NULL, err, sizeof err) == 0); /* idempotente */
    CHECK(schema_hash(n, hash) == 0);
    return n;
}

static int has_sample(const schema_report_t *r, const char *path)
{
    for (int i = 0; i < r->sample_n; i++)
        if (strcmp(r->sample[i], path) == 0)
            return 1;
    return 0;
}

/* Valida un fixture que debe fallar y devuelve el mensaje. */
static void expect_error(const char *name, const char *esperado)
{
    char err[SCHEMA_ERR_LEN];
    jnode_t *n = load(name);
    CHECK(schema_validate_and_prune(n, NULL, err, sizeof err) == -1);
    if (strstr(err, esperado) == NULL)
        fprintf(stderr, "mensaje: %s\nesperado que contenga: %s\n", err, esperado);
    CHECK(strstr(err, esperado) != NULL);
    printf("ok  - %s: error controlado (%s)\n", name, err);
    json_free(n);
}

static void expect_error_inline(const char *json, const char *esperado)
{
    char jerr[JSON_ERR_LEN], err[SCHEMA_ERR_LEN];
    jnode_t *n = json_parse(json, strlen(json), jerr, sizeof jerr);
    CHECK(n != NULL);
    CHECK(schema_validate_and_prune(n, NULL, err, sizeof err) == -1);
    if (strstr(err, esperado) == NULL)
        fprintf(stderr, "mensaje: %s\nesperado que contenga: %s\n", err, esperado);
    CHECK(strstr(err, esperado) != NULL);
    json_free(n);
}

static void test_respuesta_valida_y_poda(void)
{
    char hash[SCHEMA_HASH_HEX_LEN];
    schema_report_t rep;
    jnode_t *n = load_valid("ok_dos_hojas.json", hash, &rep);

    /* Lo que no está en el schema se podó... */
    CHECK(rep.pruned_count == 3);
    CHECK(has_sample(&rep, "properties.spreadsheetTheme"));
    CHECK(has_sample(&rep, "sheets[].merges"));
    CHECK(has_sample(&rep, "sheets[].properties.gridProperties.frozenRowCount"));

    char *s = json_serialize(n);
    CHECK(strstr(s, "spreadsheetTheme") == NULL);
    CHECK(strstr(s, "merges") == NULL);
    CHECK(strstr(s, "frozenRowCount") == NULL);
    /* ...y lo conocido se conservó, incluido el contenido opaco de defaultFormat. */
    CHECK(strstr(s, "\"title\":\"Planilla de prueba\"") != NULL);
    CHECK(strstr(s, "\"Hoja 1\"") != NULL);
    CHECK(strstr(s, "wrapStrategy") != NULL);
    free(s);
    json_free(n);
    printf("ok  - respuesta válida: se poda lo desconocido (%d campos) y se conserva lo conocido\n",
           rep.pruned_count);
}

static void test_hash_conocido(void)
{
    char hash[SCHEMA_HASH_HEX_LEN];
    jnode_t *n = load_valid("ok_dos_hojas.json", hash, NULL);
    CHECK(strlen(hash) == 64);
    CHECK(strcmp(hash, HASH_OK_DOS_HOJAS) == 0);
    json_free(n);
    printf("ok  - el hash coincide con el calculado de forma independiente\n");
}

static void test_hash_estable(void)
{
    char h1[SCHEMA_HASH_HEX_LEN], h2[SCHEMA_HASH_HEX_LEN];
    jnode_t *a = load_valid("ok_dos_hojas.json", h1, NULL);
    jnode_t *b = load_valid("ok_dos_hojas.json", h2, NULL);
    CHECK(strcmp(h1, h2) == 0);
    json_free(a);
    json_free(b);
    printf("ok  - misma estructura, mismo hash\n");
}

static void test_mas_pestanas_mismo_hash(void)
{
    char h2[SCHEMA_HASH_HEX_LEN], h5[SCHEMA_HASH_HEX_LEN];
    jnode_t *a = load_valid("ok_dos_hojas.json", h2, NULL);
    jnode_t *b = load_valid("ok_cinco_hojas.json", h5, NULL);
    CHECK(strcmp(h2, h5) == 0);
    json_free(a);
    json_free(b);
    printf("ok  - agregar pestañas (2 -> 5) no cambia el hash\n");
}

static void test_valores_no_cambian_hash(void)
{
    char h1[SCHEMA_HASH_HEX_LEN], h2[SCHEMA_HASH_HEX_LEN];
    jnode_t *a = load_valid("ok_dos_hojas.json", h1, NULL);

    jnode_t *b = load("ok_dos_hojas.json");
    json_get(json_get(b, "properties"), "title")->str[0] = 'X'; /* otro título */
    char err[SCHEMA_ERR_LEN];
    CHECK(schema_validate_and_prune(b, NULL, err, sizeof err) == 0);
    CHECK(schema_hash(b, h2) == 0);
    CHECK(strcmp(h1, h2) == 0);
    json_free(a);
    json_free(b);
    printf("ok  - cambiar un valor (el título) no cambia el hash\n");
}

static void test_campo_nuevo_se_poda_sin_nueva_version(void)
{
    char h_ok[SCHEMA_HASH_HEX_LEN], h_new[SCHEMA_HASH_HEX_LEN];
    schema_report_t rep;
    jnode_t *a = load_valid("ok_dos_hojas.json", h_ok, NULL);
    jnode_t *b = load_valid("campo_nuevo.json", h_new, &rep);

    CHECK(has_sample(&rep, "campoNuevoRaiz"));
    CHECK(has_sample(&rep, "properties.propiedadNueva"));
    CHECK(has_sample(&rep, "sheets[].properties.tabColorNuevo"));
    CHECK(strcmp(h_ok, h_new) == 0); /* lo desconocido no genera versión */
    json_free(a);
    json_free(b);
    printf("ok  - campos nuevos de Google: se podan y el hash no cambia\n");
}

static void test_opcional_ausente_cambia_hash(void)
{
    char h_ok[SCHEMA_HASH_HEX_LEN], h_sin[SCHEMA_HASH_HEX_LEN];
    jnode_t *a = load_valid("ok_dos_hojas.json", h_ok, NULL);
    jnode_t *b = load_valid("sin_opcionales.json", h_sin, NULL);
    CHECK(strcmp(h_ok, h_sin) != 0);
    CHECK(strcmp(h_sin, HASH_SIN_OPCIONALES) == 0);
    json_free(a);
    json_free(b);
    printf("ok  - un campo opcional que desaparece no es error y cambia el hash\n");
}

static void test_errores(void)
{
    expect_error("sin_title.json", "falta el campo obligatorio 'properties.title'");
    expect_error("tipo_cambiado.json",
                 "'sheets[].properties.index' debería ser number pero es string");
    expect_error_inline("[]", "debería ser un objeto JSON pero es array");
    expect_error_inline("{\"properties\":{\"title\":\"t\"},\"sheets\":[]}",
                        "falta el campo obligatorio 'spreadsheetId'");
    expect_error_inline("{\"spreadsheetId\":\"a\",\"sheets\":[]}",
                        "falta el campo obligatorio 'properties'");
    expect_error_inline("{\"spreadsheetId\":\"a\",\"properties\":{\"title\":\"t\"}}",
                        "falta el campo obligatorio 'sheets'");
    expect_error_inline(
        "{\"spreadsheetId\":\"a\",\"properties\":{\"title\":\"t\"},\"sheets\":\"x\"}",
        "'sheets' debería ser array pero es string");
    expect_error_inline(
        "{\"spreadsheetId\":\"a\",\"properties\":{\"title\":\"t\"},\"sheets\":[1]}",
        "'sheets[]' debería ser object pero es number");
    expect_error_inline(
        "{\"spreadsheetId\":\"a\",\"properties\":{\"title\":\"t\"},\"sheets\":[{}]}",
        "falta el campo obligatorio 'sheets[].properties'");
    expect_error_inline(
        "{\"spreadsheetId\":7,\"properties\":{\"title\":\"t\"},\"sheets\":[]}",
        "'spreadsheetId' debería ser string pero es number");
    expect_error_inline(
        "{\"spreadsheetId\":\"a\",\"properties\":{\"title\":null},\"sheets\":[]}",
        "'properties.title' debería ser string pero es null");
}

static void test_duplicados_y_nulos(void)
{
    char jerr[JSON_ERR_LEN], err[SCHEMA_ERR_LEN], hash[SCHEMA_HASH_HEX_LEN];
    schema_report_t rep;
    const char *dup =
        "{\"spreadsheetId\":\"a\",\"spreadsheetId\":5,"
        "\"properties\":{\"title\":\"t\"},\"sheets\":[]}";
    jnode_t *n = json_parse(dup, strlen(dup), jerr, sizeof jerr);
    CHECK(n != NULL);
    /* El segundo spreadsheetId (de otro tipo) no puede colarse: se descarta. */
    CHECK(schema_validate_and_prune(n, &rep, err, sizeof err) == 0);
    CHECK(rep.pruned_count == 1);
    char *s = json_serialize(n);
    CHECK(strstr(s, "5") == NULL);
    free(s);
    CHECK(schema_hash(n, hash) == 0);
    json_free(n);

    CHECK(schema_validate_and_prune(NULL, NULL, err, sizeof err) == -1);
    CHECK(schema_validate_and_prune(NULL, NULL, NULL, 0) == -1);
    CHECK(schema_hash(NULL, hash) == -1);
    printf("ok  - claves repetidas y argumentos nulos\n");
}

int main(void)
{
    test_respuesta_valida_y_poda();
    test_hash_conocido();
    test_hash_estable();
    test_mas_pestanas_mismo_hash();
    test_valores_no_cambian_hash();
    test_campo_nuevo_se_poda_sin_nueva_version();
    test_opcional_ausente_cambia_hash();
    test_errores();
    test_duplicados_y_nulos();
    printf("\nTodos los tests de schema pasaron.\n");
    return 0;
}