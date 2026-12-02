#include "http.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ID_MIN 20
#define ID_MAX 100
#define KEY_MIN 20
#define KEY_MAX 100

static void set_err(char *err, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void set_err(char *err, const char *fmt, ...)
{
    if (err == NULL)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, HTTP_ERR_LEN, fmt, ap);
    va_end(ap);
}

/* ---------- ID de la planilla ---------- */

static int is_token_char(char c)
{
    return isalnum((unsigned char)c) || c == '-' || c == '_';
}

static int valid_token(const char *s, size_t len, size_t min, size_t max)
{
    if (len < min || len > max)
        return 0;
    for (size_t i = 0; i < len; i++)
        if (!is_token_char(s[i]))
            return 0;
    return 1;
}

int http_extract_spreadsheet_id(const char *input, char *id, size_t idlen)
{
    if (input == NULL || id == NULL || idlen < ID_MAX + 1)
        return -1;
    id[0] = '\0';

    /* Se recortan espacios y saltos de línea de los extremos (pegado de la terminal). */
    while (*input != '\0' && isspace((unsigned char)*input))
        input++;
    size_t len = strlen(input);
    while (len > 0 && isspace((unsigned char)input[len - 1]))
        len--;
    if (len == 0)
        return -1;

    const char *start = input;
    size_t n = len;

    int looks_like_url = memchr(input, '/', len) != NULL || memchr(input, '.', len) != NULL;
    if (looks_like_url) {
        const char *p = input;
        const char *end = input + len;

        if (len >= 8 && strncmp(p, "https://", 8) == 0)
            p += 8;
        else if (len >= 7 && strncmp(p, "http://", 7) == 0)
            p += 7;

        static const char HOST[] = "docs.google.com";
        size_t hl = sizeof HOST - 1;
        if ((size_t)(end - p) < hl || strncmp(p, HOST, hl) != 0)
            return -1;
        p += hl;

        static const char SEG[] = "/spreadsheets/";
        size_t sl = sizeof SEG - 1;
        if ((size_t)(end - p) < sl || strncmp(p, SEG, sl) != 0)
            return -1;
        p += sl;

        /* Admite /spreadsheets/u/0/d/<ID> (cuenta de Google elegida). */
        if (end - p > 2 && p[0] == 'u' && p[1] == '/') {
            const char *q = p + 2;
            while (q < end && isdigit((unsigned char)*q))
                q++;
            if (q < end && *q == '/' && q > p + 2)
                p = q + 1;
        }

        if (end - p < 2 || p[0] != 'd' || p[1] != '/')
            return -1;
        p += 2;

        start = p;
        while (p < end && *p != '/' && *p != '?' && *p != '#')
            p++;
        n = (size_t)(p - start);
    }

    if (!valid_token(start, n, ID_MIN, ID_MAX))
        return -1;
    memcpy(id, start, n);
    id[n] = '\0';
    return 0;
}

/* ---------- pedido ---------- */

static int valid_host(const char *h)
{
    size_t len = strlen(h);
    if (len == 0 || len > 253)
        return 0;
    for (size_t i = 0; i < len; i++)
        if (!(isalnum((unsigned char)h[i]) || h[i] == '.' || h[i] == '-'))
            return 0;
    return 1;
}

int http_build_request(char *out, size_t outlen, const char *host,
                       const char *spreadsheet_id, const char *api_key)
{
    if (out == NULL || host == NULL || spreadsheet_id == NULL || api_key == NULL)
        return -1;
    if (!valid_host(host) ||
        !valid_token(spreadsheet_id, strlen(spreadsheet_id), ID_MIN, ID_MAX) ||
        !valid_token(api_key, strlen(api_key), KEY_MIN, KEY_MAX))
        return -1;

    int n = snprintf(out, outlen,
                     "GET /v4/spreadsheets/%s?key=%s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "User-Agent: sheets-client/1.0 (trabajo de Redes)\r\n"
                     "Accept: application/json\r\n"
                     "Accept-Encoding: identity\r\n"
                     "Connection: close\r\n"
                     "\r\n",
                     spreadsheet_id, api_key, host);
    if (n < 0 || (size_t)n >= outlen)
        return -1;
    return n;
}

/* ---------- respuesta ---------- */

/* Busca un encabezado (sin distinguir mayúsculas) dentro de [hdrs, hdrs+len).
 * Copia su valor, sin espacios en los bordes, en value. Devuelve 1 si existe. */
static int find_header(const char *hdrs, size_t len, const char *name,
                       char *value, size_t vlen)
{
    size_t nl = strlen(name);
    const char *p = hdrs;
    const char *end = hdrs + len;

    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        const char *line_end = eol != NULL ? eol : end;
        const char *le = line_end;
        if (le > p && le[-1] == '\r')
            le--;

        if ((size_t)(le - p) > nl && p[nl] == ':' && strncasecmp(p, name, nl) == 0) {
            const char *v = p + nl + 1;
            while (v < le && (*v == ' ' || *v == '\t'))
                v++;
            const char *ve = le;
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t'))
                ve--;
            size_t n = (size_t)(ve - v);
            if (n >= vlen)
                n = vlen - 1;
            memcpy(value, v, n);
            value[n] = '\0';
            return 1;
        }
        if (eol == NULL)
            break;
        p = eol + 1;
    }
    return 0;
}

/* Decodifica "Transfer-Encoding: chunked". Devuelve el cuerpo (malloc) o NULL. */
static char *decode_chunked(const char *p, size_t len, size_t *out_len, char *err)
{
    const char *end = p + len;
    char *out = malloc(len + 1); /* el cuerpo decodificado nunca es más largo */
    if (out == NULL) {
        set_err(err, "sin memoria");
        return NULL;
    }
    size_t olen = 0;

    for (;;) {
        /* línea con el tamaño en hexadecimal (puede traer ";extensiones") */
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        if (eol == NULL)
            goto truncated;

        size_t size = 0;
        const char *q = p;
        int digits = 0;
        while (q < eol && isxdigit((unsigned char)*q)) {
            unsigned d = isdigit((unsigned char)*q)
                             ? (unsigned)(*q - '0')
                             : (unsigned)(tolower((unsigned char)*q) - 'a' + 10);
            if (size > (SIZE_MAX >> 4)) {
                set_err(err, "cuerpo chunked inválido: tamaño de bloque enorme");
                goto bad;
            }
            size = (size << 4) | d;
            digits++;
            q++;
        }
        if (digits == 0 || (q < eol && *q != ';' && *q != '\r' && *q != ' ')) {
            set_err(err, "cuerpo chunked inválido: tamaño de bloque ilegible");
            goto bad;
        }
        p = eol + 1;

        if (size == 0)
            break; /* último bloque (los trailers, si hay, se ignoran) */

        if ((size_t)(end - p) < size)
            goto truncated;
        memcpy(out + olen, p, size);
        olen += size;
        p += size;

        /* cada bloque termina con CRLF */
        if (end - p >= 2 && p[0] == '\r' && p[1] == '\n')
            p += 2;
        else if (end - p >= 1 && p[0] == '\n')
            p += 1;
        else
            goto truncated;
    }
    out[olen] = '\0';
    *out_len = olen;
    return out;

truncated:
    set_err(err, "respuesta incompleta: el cuerpo chunked se cortó antes de terminar");
bad:
    free(out);
    return NULL;
}

int http_parse_response(const char *raw, size_t len, int eof,
                        http_response_t *resp, char *err)
{
    if (err != NULL)
        err[0] = '\0';
    if (resp == NULL || raw == NULL)
        return -1;
    memset(resp, 0, sizeof *resp);

    /* 1. Fin de los encabezados */
    const char *sep = NULL;
    size_t sep_len = 4;
    for (size_t i = 0; i + 3 < len; i++)
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            sep = raw + i;
            break;
        }
    if (sep == NULL) {
        set_err(err, "respuesta HTTP incompleta: no llegaron los encabezados completos");
        return -1;
    }
    size_t hdr_len = (size_t)(sep - raw);
    const char *body = sep + sep_len;
    size_t body_avail = len - hdr_len - sep_len;

    /* 2. Línea de estado: "HTTP/1.1 200 OK" */
    if (hdr_len < 12 || strncmp(raw, "HTTP/1.", 7) != 0 || (raw[7] != '0' && raw[7] != '1') ||
        raw[8] != ' ' || !isdigit((unsigned char)raw[9]) || !isdigit((unsigned char)raw[10]) ||
        !isdigit((unsigned char)raw[11]) || (hdr_len > 12 && raw[12] != ' ' && raw[12] != '\r')) {
        set_err(err, "respuesta no es HTTP: línea de estado inválida");
        return -1;
    }
    int status = (raw[9] - '0') * 100 + (raw[10] - '0') * 10 + (raw[11] - '0');

    /* 3. Cómo viene el cuerpo */
    const char *hdrs = raw;
    char value[64];
    char *decoded = NULL;
    size_t decoded_len = 0;

    if (find_header(hdrs, hdr_len, "Transfer-Encoding", value, sizeof value) &&
        strcasecmp(value, "chunked") == 0) {
        decoded = decode_chunked(body, body_avail, &decoded_len, err);
        if (decoded == NULL)
            return -1;
    } else if (find_header(hdrs, hdr_len, "Content-Length", value, sizeof value)) {
        char *endp;
        errno = 0;
        unsigned long long cl = strtoull(value, &endp, 10);
        if (value[0] == '\0' || *endp != '\0' || errno != 0 || !isdigit((unsigned char)value[0])) {
            set_err(err, "Content-Length inválido");
            return -1;
        }
        if (cl > HTTP_MAX_RESPONSE) {
            set_err(err, "respuesta demasiado grande");
            return -1;
        }
        if (body_avail < cl) {
            set_err(err, "respuesta incompleta: Content-Length %llu pero llegaron %zu bytes",
                    cl, body_avail);
            return -1;
        }
        decoded = malloc((size_t)cl + 1);
        if (decoded == NULL) {
            set_err(err, "sin memoria");
            return -1;
        }
        memcpy(decoded, body, (size_t)cl);
        decoded[cl] = '\0';
        decoded_len = (size_t)cl;
    } else {
        /* Sin largo declarado: el cuerpo llega hasta que el servidor cierra. */
        if (!eof) {
            set_err(err, "respuesta incompleta: no declara su largo y la conexión no se cerró");
            return -1;
        }
        decoded = malloc(body_avail + 1);
        if (decoded == NULL) {
            set_err(err, "sin memoria");
            return -1;
        }
        memcpy(decoded, body, body_avail);
        decoded[body_avail] = '\0';
        decoded_len = body_avail;
    }

    resp->status = status;
    resp->body = decoded;
    resp->body_len = decoded_len;
    return 0;
}

void http_response_free(http_response_t *resp)
{
    if (resp == NULL)
        return;
    free(resp->body);
    resp->body = NULL;
    resp->body_len = 0;
}

/* ---------- pedido y respuesta por la conexión ---------- */

int http_get(tls_conn_t *conn, const char *host, const char *spreadsheet_id,
             const char *api_key, http_response_t *resp, char *err)
{
    if (err != NULL)
        err[0] = '\0';
    if (conn == NULL || resp == NULL) {
        set_err(err, "argumentos inválidos");
        return -1;
    }

    char req[1024];
    int n = http_build_request(req, sizeof req, host, spreadsheet_id, api_key);
    if (n < 0) {
        set_err(err, "no se pudo armar el pedido: ID, API Key o host con formato inválido");
        return -1;
    }
    if (tls_write_all(conn, req, (size_t)n) != n) {
        set_err(err, "no se pudo enviar el pedido (conexión cerrada o tiempo agotado)");
        return -1;
    }

    size_t cap = 16 * 1024, len = 0;
    char *buf = malloc(cap + 1);
    if (buf == NULL) {
        set_err(err, "sin memoria");
        return -1;
    }

    int eof = 0;
    int read_failed = 0;
    for (;;) {
        if (len == cap) {
            if (cap >= HTTP_MAX_RESPONSE) {
                set_err(err, "respuesta demasiado grande (más de %d MiB)",
                        HTTP_MAX_RESPONSE / (1024 * 1024));
                free(buf);
                return -1;
            }
            cap *= 2;
            char *p = realloc(buf, cap + 1);
            if (p == NULL) {
                free(buf);
                set_err(err, "sin memoria");
                return -1;
            }
            buf = p;
        }
        ssize_t r = tls_read(conn, buf + len, cap - len);
        if (r > 0) {
            len += (size_t)r;
            continue;
        }
        if (r == 0)
            eof = 1;
        else
            read_failed = 1;
        break;
    }
    buf[len] = '\0';

    /* Si la lectura falló (por ejemplo, el servidor no cerró y venció el
     * tiempo) pero la respuesta ya está completa según su propio largo,
     * se acepta. Si no, es un error. */
    char perr[HTTP_ERR_LEN];
    int rc = http_parse_response(buf, len, eof, resp, perr);
    free(buf);
    if (rc < 0) {
        if (len == 0)
            set_err(err, "no se recibió respuesta (el servidor cerró la conexión o venció el tiempo de espera)");
        else if (read_failed)
            set_err(err, "error leyendo la respuesta: %s", perr);
        else
            set_err(err, "%s", perr);
        return -1;
    }
    return 0;
}