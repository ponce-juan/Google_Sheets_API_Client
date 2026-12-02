#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- buffer de texto que crece ---------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} strbuf_t;

static int sb_reserve(strbuf_t *sb, size_t extra)
{
    if (sb->len + extra + 1 <= sb->cap)
        return 0;
    size_t cap = sb->cap ? sb->cap : 32;
    while (cap < sb->len + extra + 1)
        cap *= 2;
    char *p = realloc(sb->data, cap);
    if (p == NULL)
        return -1;
    sb->data = p;
    sb->cap = cap;
    return 0;
}

static int sb_add(strbuf_t *sb, const char *s, size_t n)
{
    if (sb_reserve(sb, n) < 0)
        return -1;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return 0;
}

static int sb_addc(strbuf_t *sb, char c)
{
    return sb_add(sb, &c, 1);
}

/* ---------- parser ---------- */

typedef struct {
    const char *start;
    const char *p;
    const char *end;
    char *err;
    size_t errlen;
} parser_t;

static void fail(parser_t *ps, const char *msg)
{
    if (ps->err != NULL && ps->errlen > 0 && ps->err[0] == '\0')
        snprintf(ps->err, ps->errlen, "JSON inválido en la posición %zu: %s",
                 (size_t)(ps->p - ps->start), msg);
}

static void skip_ws(parser_t *ps)
{
    while (ps->p < ps->end &&
           (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r'))
        ps->p++;
}

static jnode_t *node_new(jtype_t type)
{
    jnode_t *n = calloc(1, sizeof *n);
    if (n != NULL)
        n->type = type;
    return n;
}

static void append_child(jnode_t *parent, jnode_t *child)
{
    if (parent->last != NULL)
        parent->last->next = child;
    else
        parent->first = child;
    parent->last = child;
}

static int hex4(parser_t *ps, unsigned *out)
{
    if (ps->end - ps->p < 4)
        return -1;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = ps->p[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return -1;
    }
    ps->p += 4;
    *out = v;
    return 0;
}

static int add_utf8(strbuf_t *sb, unsigned cp)
{
    char b[4];
    size_t n;
    if (cp < 0x80) {
        b[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    return sb_add(sb, b, n);
}

/* Lee un string entre comillas (ps->p está en la comilla de apertura). */
static char *parse_string_raw(parser_t *ps)
{
    strbuf_t sb = {0};
    ps->p++; /* comilla de apertura */

    for (;;) {
        if (ps->p >= ps->end) {
            fail(ps, "string sin cerrar");
            goto error;
        }
        unsigned char c = (unsigned char)*ps->p;
        if (c == '"') {
            ps->p++;
            break;
        }
        if (c < 0x20) {
            fail(ps, "carácter de control sin escapar dentro de un string");
            goto error;
        }
        if (c != '\\') {
            if (sb_addc(&sb, (char)c) < 0)
                goto nomem;
            ps->p++;
            continue;
        }

        /* secuencia de escape */
        ps->p++;
        if (ps->p >= ps->end) {
            fail(ps, "escape incompleto");
            goto error;
        }
        char e = *ps->p++;
        int rc = 0;
        switch (e) {
        case '"': rc = sb_addc(&sb, '"'); break;
        case '\\': rc = sb_addc(&sb, '\\'); break;
        case '/': rc = sb_addc(&sb, '/'); break;
        case 'b': rc = sb_addc(&sb, '\b'); break;
        case 'f': rc = sb_addc(&sb, '\f'); break;
        case 'n': rc = sb_addc(&sb, '\n'); break;
        case 'r': rc = sb_addc(&sb, '\r'); break;
        case 't': rc = sb_addc(&sb, '\t'); break;
        case 'u': {
            unsigned cp;
            if (hex4(ps, &cp) < 0) {
                fail(ps, "\\u debe tener 4 dígitos hexadecimales");
                goto error;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF) { /* primera mitad de un par */
                unsigned lo;
                if (ps->end - ps->p < 2 || ps->p[0] != '\\' || ps->p[1] != 'u') {
                    fail(ps, "par sustituto incompleto");
                    goto error;
                }
                ps->p += 2;
                if (hex4(ps, &lo) < 0 || lo < 0xDC00 || lo > 0xDFFF) {
                    fail(ps, "par sustituto inválido");
                    goto error;
                }
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                fail(ps, "sustituto bajo sin su par");
                goto error;
            }
            if (cp == 0) {
                fail(ps, "\\u0000 no está soportado");
                goto error;
            }
            rc = add_utf8(&sb, cp);
            break;
        }
        default:
            fail(ps, "escape desconocido");
            goto error;
        }
        if (rc < 0)
            goto nomem;
    }

    if (sb.data == NULL) { /* string vacío */
        sb.data = malloc(1);
        if (sb.data == NULL)
            goto nomem;
        sb.data[0] = '\0';
    }
    return sb.data;

nomem:
    fail(ps, "sin memoria");
error:
    free(sb.data);
    return NULL;
}

static jnode_t *parse_value(parser_t *ps, int depth);

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static jnode_t *parse_number(parser_t *ps)
{
    const char *s = ps->p;
    const char *q = s;
    if (q < ps->end && *q == '-')
        q++;
    if (q >= ps->end || !is_digit(*q)) {
        fail(ps, "número inválido");
        return NULL;
    }
    if (*q == '0') {
        q++;
        if (q < ps->end && is_digit(*q)) {
            ps->p = q;
            fail(ps, "número con ceros a la izquierda");
            return NULL;
        }
    } else {
        while (q < ps->end && is_digit(*q))
            q++;
    }
    if (q < ps->end && *q == '.') {
        q++;
        if (q >= ps->end || !is_digit(*q)) {
            ps->p = q;
            fail(ps, "número inválido: falta la parte decimal");
            return NULL;
        }
        while (q < ps->end && is_digit(*q))
            q++;
    }
    if (q < ps->end && (*q == 'e' || *q == 'E')) {
        q++;
        if (q < ps->end && (*q == '+' || *q == '-'))
            q++;
        if (q >= ps->end || !is_digit(*q)) {
            ps->p = q;
            fail(ps, "número inválido: exponente incompleto");
            return NULL;
        }
        while (q < ps->end && is_digit(*q))
            q++;
    }

    jnode_t *n = node_new(J_NUMBER);
    if (n == NULL) {
        fail(ps, "sin memoria");
        return NULL;
    }
    n->str = malloc((size_t)(q - s) + 1);
    if (n->str == NULL) {
        free(n);
        fail(ps, "sin memoria");
        return NULL;
    }
    memcpy(n->str, s, (size_t)(q - s));
    n->str[q - s] = '\0';
    ps->p = q;
    return n;
}

static jnode_t *parse_literal(parser_t *ps, const char *word, jtype_t type,
                              int boolean)
{
    size_t n = strlen(word);
    if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0) {
        fail(ps, "valor inesperado");
        return NULL;
    }
    jnode_t *node = node_new(type);
    if (node == NULL) {
        fail(ps, "sin memoria");
        return NULL;
    }
    node->boolean = boolean;
    ps->p += n;
    return node;
}

static jnode_t *parse_array(parser_t *ps, int depth)
{
    jnode_t *arr = node_new(J_ARRAY);
    if (arr == NULL) {
        fail(ps, "sin memoria");
        return NULL;
    }
    ps->p++; /* '[' */
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') {
        ps->p++;
        return arr;
    }
    for (;;) {
        jnode_t *v = parse_value(ps, depth + 1);
        if (v == NULL)
            goto error;
        append_child(arr, v);
        skip_ws(ps);
        if (ps->p >= ps->end) {
            fail(ps, "array sin cerrar");
            goto error;
        }
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == ']') {
            ps->p++;
            return arr;
        }
        fail(ps, "se esperaba ',' o ']'");
        goto error;
    }
error:
    json_free(arr);
    return NULL;
}

static jnode_t *parse_object(parser_t *ps, int depth)
{
    jnode_t *obj = node_new(J_OBJECT);
    if (obj == NULL) {
        fail(ps, "sin memoria");
        return NULL;
    }
    ps->p++; /* '{' */
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') {
        ps->p++;
        return obj;
    }
    for (;;) {
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != '"') {
            fail(ps, "se esperaba el nombre de un campo entre comillas");
            goto error;
        }
        char *key = parse_string_raw(ps);
        if (key == NULL)
            goto error;
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') {
            free(key);
            fail(ps, "se esperaba ':'");
            goto error;
        }
        ps->p++;
        jnode_t *v = parse_value(ps, depth + 1);
        if (v == NULL) {
            free(key);
            goto error;
        }
        v->key = key;
        append_child(obj, v);
        skip_ws(ps);
        if (ps->p >= ps->end) {
            fail(ps, "objeto sin cerrar");
            goto error;
        }
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == '}') {
            ps->p++;
            return obj;
        }
        fail(ps, "se esperaba ',' o '}'");
        goto error;
    }
error:
    json_free(obj);
    return NULL;
}

static jnode_t *parse_value(parser_t *ps, int depth)
{
    if (depth > JSON_MAX_DEPTH) {
        fail(ps, "anidamiento demasiado profundo");
        return NULL;
    }
    skip_ws(ps);
    if (ps->p >= ps->end) {
        fail(ps, "el texto terminó antes de tiempo");
        return NULL;
    }
    char c = *ps->p;
    if (c == '{')
        return parse_object(ps, depth);
    if (c == '[')
        return parse_array(ps, depth);
    if (c == '"') {
        char *s = parse_string_raw(ps);
        if (s == NULL)
            return NULL;
        jnode_t *n = node_new(J_STRING);
        if (n == NULL) {
            free(s);
            fail(ps, "sin memoria");
            return NULL;
        }
        n->str = s;
        return n;
    }
    if (c == 't')
        return parse_literal(ps, "true", J_BOOL, 1);
    if (c == 'f')
        return parse_literal(ps, "false", J_BOOL, 0);
    if (c == 'n')
        return parse_literal(ps, "null", J_NULL, 0);
    if (c == '-' || is_digit(c))
        return parse_number(ps);
    fail(ps, "valor inesperado");
    return NULL;
}

jnode_t *json_parse(const char *text, size_t len, char *err, size_t errlen)
{
    if (err != NULL && errlen > 0)
        err[0] = '\0';

    parser_t ps;
    ps.start = text;
    ps.p = text;
    ps.end = text + len;
    ps.err = err;
    ps.errlen = errlen;

    if (text == NULL) {
        fail(&ps, "texto nulo");
        return NULL;
    }

    jnode_t *root = parse_value(&ps, 0);
    if (root == NULL)
        return NULL;

    skip_ws(&ps);
    if (ps.p != ps.end) {
        fail(&ps, "hay texto después del valor JSON");
        json_free(root);
        return NULL;
    }
    return root;
}

/* ---------- árbol ---------- */

void json_free(jnode_t *n)
{
    while (n != NULL) {
        jnode_t *next = n->next;
        json_free(n->first);
        free(n->key);
        free(n->str);
        free(n);
        n = next;
    }
}

jnode_t *json_get(const jnode_t *obj, const char *key)
{
    if (obj == NULL || obj->type != J_OBJECT || key == NULL)
        return NULL;
    for (jnode_t *c = obj->first; c != NULL; c = c->next)
        if (c->key != NULL && strcmp(c->key, key) == 0)
            return c;
    return NULL;
}

int json_remove(jnode_t *parent, jnode_t *child)
{
    if (parent == NULL || child == NULL)
        return 0;
    jnode_t *prev = NULL;
    for (jnode_t *c = parent->first; c != NULL; prev = c, c = c->next) {
        if (c != child)
            continue;
        if (prev != NULL)
            prev->next = c->next;
        else
            parent->first = c->next;
        if (parent->last == c)
            parent->last = prev;
        c->next = NULL; /* json_free recorre hermanos: se corta la cadena */
        json_free(c);
        return 1;
    }
    return 0;
}

const char *json_type_name(jtype_t t)
{
    switch (t) {
    case J_OBJECT: return "object";
    case J_ARRAY: return "array";
    case J_STRING: return "string";
    case J_NUMBER: return "number";
    case J_BOOL: return "boolean";
    default: return "null";
    }
}

/* ---------- serialización ---------- */

static int ser_string(strbuf_t *sb, const char *s)
{
    if (sb_addc(sb, '"') < 0)
        return -1;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        int rc;
        switch (*p) {
        case '"': rc = sb_add(sb, "\\\"", 2); break;
        case '\\': rc = sb_add(sb, "\\\\", 2); break;
        case '\b': rc = sb_add(sb, "\\b", 2); break;
        case '\f': rc = sb_add(sb, "\\f", 2); break;
        case '\n': rc = sb_add(sb, "\\n", 2); break;
        case '\r': rc = sb_add(sb, "\\r", 2); break;
        case '\t': rc = sb_add(sb, "\\t", 2); break;
        default:
            if (*p < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", *p);
                rc = sb_add(sb, tmp, 6);
            } else {
                rc = sb_addc(sb, (char)*p);
            }
        }
        if (rc < 0)
            return -1;
    }
    return sb_addc(sb, '"');
}

static int ser_node(strbuf_t *sb, const jnode_t *n)
{
    switch (n->type) {
    case J_NULL:
        return sb_add(sb, "null", 4);
    case J_BOOL:
        return n->boolean ? sb_add(sb, "true", 4) : sb_add(sb, "false", 5);
    case J_NUMBER:
        return sb_add(sb, n->str, strlen(n->str));
    case J_STRING:
        return ser_string(sb, n->str);
    case J_ARRAY:
    case J_OBJECT: {
        char open = n->type == J_ARRAY ? '[' : '{';
        char close = n->type == J_ARRAY ? ']' : '}';
        if (sb_addc(sb, open) < 0)
            return -1;
        for (const jnode_t *c = n->first; c != NULL; c = c->next) {
            if (c != n->first && sb_addc(sb, ',') < 0)
                return -1;
            if (n->type == J_OBJECT) {
                if (ser_string(sb, c->key) < 0 || sb_addc(sb, ':') < 0)
                    return -1;
            }
            if (ser_node(sb, c) < 0)
                return -1;
        }
        return sb_addc(sb, close);
    }
    }
    return -1;
}

char *json_serialize(const jnode_t *n)
{
    if (n == NULL)
        return NULL;
    strbuf_t sb = {0};
    if (ser_node(&sb, n) < 0) {
        free(sb.data);
        return NULL;
    }
    return sb.data;
}