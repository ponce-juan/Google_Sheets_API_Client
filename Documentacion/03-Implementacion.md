# Implementación

Cómo está construido el API Client de Google Sheets: arquitectura, módulos, flujo de una consulta y las decisiones de diseño con su motivo.

- **Autor:** Ponce Juan
- **Lenguaje:** C11 (`gcc`), Linux.
- **Tamaño aproximado:** 2.400 líneas en `src/` y 2.500 en `tests/`.

Documentos relacionados: [README](../README.md) (uso y contrato con la API), [01-BDD](01-BDD.md) (base de datos), [02-API_SETUP](02-API_SETUP.md) (API Key), [04-Evidencias](04-Evidencias.md) (pruebas y salidas reales).

---

## 1. Qué hace y qué no

**Hace:** dada una URL o un ID de planilla pública de Google Sheets, pide su **metadata** (`GET /v4/spreadsheets/{id}`), la valida contra un schema fijo, calcula un hash de su estructura y la guarda en SQLite. Si la estructura cambió respecto de la última vez, conserva la versión anterior en una tabla de historial.

**No hace** (fuera de alcance, decidido con los docentes):

- Leer valores de celdas (no se envía `includeGridData`).
- Escribir en la planilla (con API Key simple no es posible).
- OAuth 2.0 ni Service Accounts.

---

## 2. Arquitectura

El programa es una cadena de capas. Cada una usa solo la de abajo y se puede probar sola.

```text
              main.c            argumentos de línea de comandos, códigos de salida
                │
              app.c             orquesta todo el flujo (app_fetch)
                │
   ┌────────────┼──────────────────────────┐
   │            │                          │
 http.c      schema.c  ←── json.c        db.c
 (pedido y   (validar,     (parser y     (SQLite: assets,
 respuesta)   podar, hash)  serializador)  assets_history)
   │
 tls.c               TLS con OpenSSL
   │
 net.c               socket TCP (getaddrinfo + connect)
   │
 glibc / kernel
```

**Dependencias externas:** solo OpenSSL (TLS y SHA-256) y SQLite3. Todo lo demás es glibc o código propio: el socket, el protocolo HTTP/1.1, el parser JSON y la validación.

---

## 3. Módulos

| Módulo | Responsabilidad | Funciones principales |
|---|---|---|
| `net.c` | Abrir una conexión TCP **solo IPv4**, con timeout. | `net_tcp_connect`, `net_close` |
| `tls.c` | Handshake TLS, verificación del certificado y del nombre, lectura y escritura cifradas. | `tls_connect`, `tls_write_all`, `tls_read`, `tls_close` |
| `http.c` | Extraer el ID, armar el `GET`, leer y entender la respuesta. | `http_extract_spreadsheet_id`, `http_build_request`, `http_parse_response`, `http_get` |
| `json.c` | Parser JSON a un árbol en memoria y serializador. | `json_parse`, `json_get`, `json_remove`, `json_serialize`, `json_free` |
| `schema.c` | Validar contra el schema fijo, podar lo desconocido, calcular el `schema_hash`. | `schema_validate_and_prune`, `schema_hash` |
| `db.c` | Abrir la base, crear tablas y guardar con versionado dentro de una transacción. | `db_open`, `db_init_schema`, `db_save_asset` |
| `app.c` | Unir todo: validar entradas, consultar, mapear errores, guardar. | `app_fetch`, `app_init_db`, `app_print_result` |
| `main.c` | Leer argumentos y variable de entorno, devolver el código de salida. | `main` |

### 3.1 `net.c` - socket TCP

- Resuelve el nombre con `getaddrinfo` pidiendo `AF_INET` y `SOCK_STREAM`.
- `socket()` se crea con los datos que devuelve `getaddrinfo` (`ai_family`, `ai_socktype`, `ai_protocol`), que para este caso valen lo mismo que las constantes `AF_INET`, `SOCK_STREAM` y `IPPROTO_TCP`. Así el código sigue siendo correcto si el resolver devolviera otra combinación.
- El `connect` es **no bloqueante** con `poll` y luego se consulta `SO_ERROR`. Es la forma de tener un timeout de conexión; un `connect` bloqueante puede tardar minutos.
- Después de conectar se pasa el socket a modo bloqueante y se fijan `SO_RCVTIMEO` y `SO_SNDTIMEO` con el mismo timeout (15 s), para que ninguna lectura o escritura quede colgada.
- Devuelve la IP a la que llegó y un mensaje de error en español si falla.

### 3.2 `tls.c` - TLS

- Método `TLS_client_method`, versión mínima **TLS 1.2**.
- `SSL_VERIFY_PEER` con las raíces del sistema (o un archivo `ca_file` en los tests).
- `SSL_set1_host` comprueba que el certificado corresponda a `sheets.googleapis.com`, y se envía SNI.
- Los errores se traducen con `SSL_get_error` y `X509_verify_cert_error_string` (por ejemplo, `self-signed certificate`, `hostname mismatch`).
- `tls_close` libera la sesión pero **no** cierra el descriptor: quien lo abrió es quien lo cierra.

### 3.3 `http.c` - HTTP/1.1 propio

**Pedido** (lo único que envía el cliente):

```text
GET /v4/spreadsheets/<ID>?key=<API_KEY> HTTP/1.1
Host: sheets.googleapis.com
User-Agent: sheets-client/1.0 (trabajo de Redes)
Accept: application/json
Accept-Encoding: identity
Connection: close
```

- `Accept-Encoding: identity` evita que Google comprima el cuerpo (no hay descompresor).
- `Connection: close` simplifica la lectura: el servidor cierra al terminar.

**Respuesta.** Se leen los encabezados y el cuerpo según corresponda:

1. `Transfer-Encoding: chunked` (con extensiones y trailers),
2. `Content-Length`,
3. si no hay ninguno, hasta que el servidor cierre.

Tope de respuesta: **8 MiB**. Una respuesta cortada, vacía o que no es HTTP termina en un error claro.

**Extracción del ID.** Acepta un ID pelado o una URL `docs.google.com/spreadsheets/[u/N/]d/<ID>/...`, con `http`, `https` o sin esquema. El ID debe tener entre 20 y 100 caracteres de `[A-Za-z0-9_-]`. Se rechazan otros hosts (incluido `docs.google.com.evil.com`), documentos que no son planillas e intentos de inyectar encabezados.

### 3.4 `json.c` - parser propio

- Árbol de nodos (`jnode_t`) con tipos `null`, `bool`, `number`, `string`, `array`, `object`.
- Cubre el estándar: escapes, `\uXXXX` y pares sustitutos a UTF-8. Rechaza `NUL` embebido, coma final, comillas simples, texto sobrante y entradas truncadas.
- **Profundidad máxima 64** (`JSON_MAX_DEPTH`): evita que un JSON malicioso agote la pila.
- Los números se guardan como texto original (el schema solo necesita saber que son números).
- Los errores informan la posición.

### 3.5 `schema.c` - schema fijo, poda y hash

Ver sección 5 para las reglas. El módulo recorre el árbol con tablas de campos definidas en C (nombre, tipo, obligatorio o no, subcampos).

### 3.6 `db.c` - SQLite

- El esquema de tablas **se embebe en el binario** a partir de `db/schema.sql`: el `Makefile` genera `build/db_schema_sql.h`. Así hay una sola fuente de verdad y el programa no depende de encontrar el archivo en tiempo de ejecución.
- Se activa `PRAGMA foreign_keys = ON` en cada conexión.
- Si faltan las tablas ("no such table"), el error indica ejecutar `--init-db`.

### 3.7 `app.c` - el flujo

`app_fetch` ejecuta los pasos de la sección 4 y usa un único punto de salida (`goto done`) que libera todo: payload, árbol JSON, respuesta, TLS, socket y base. Devuelve el código de salida; el motivo queda en `res->message`.

---

## 4. Flujo de una consulta

```text
1. Validar entradas (sin tocar la red)
   ├── ID o URL válidos                  → si no: código 2
   ├── SHEETS_API_KEY presente y válida  → si no: código 2
2. Abrir la base y comprobar que tiene las tablas   → si no: código 6
   (se hace ANTES de gastar un pedido a la API)
3. TCP → TLS → GET                                  → si falla: código 3
4. Estado HTTP distinto de 200                      → código 4
5. Parsear JSON                                     → si no es válido: código 5
6. Validar y podar contra el schema fijo            → si no cumple: código 5
7. Comprobar que spreadsheetId == el pedido         → si no: código 5
8. Calcular schema_hash y serializar el JSON podado
9. Guardar con versionado (una transacción)         → si falla: código 6
```

En cualquier error **no se guarda nada**.

---

## 5. Schema fijo, poda y hash

### Reglas

| Situación | Qué pasa |
|---|---|
| Falta un campo obligatorio, o un campo conocido llega con otro tipo | Error controlado (código 5) con la ruta del campo. No se guarda nada. |
| Aparece un campo desconocido | Se **poda** (se quita del árbol), se informa por consola y no genera versión. |
| Un campo opcional aparece o desaparece | No es error: cambia el hash y se versiona. |

Campos obligatorios: `spreadsheetId`, `properties`, `properties.title`, `sheets`, `sheets[].properties`. El resto de lo documentado en el README es opcional.

### Detalles de la poda

- Se poda "de adentro hacia afuera", y también los campos duplicados.
- `properties.defaultFormat` se trata como **objeto opaco**: se conserva tal cual, sin validar su interior, porque Google lo define con muchos subcampos y no aporta a este proyecto.
- Dentro de `gridProperties` solo se conservan `rowCount` y `columnCount`. Por eso en cada consulta real se informan campos descartados como `properties.spreadsheetTheme`, `sheets[].merges` o `gridProperties.frozenRowCount`: es lo esperado (ver T10 en las evidencias).
- El informe guarda la cantidad total y hasta 6 rutas distintas de ejemplo; si hay más, se muestra `...`.

### `schema_hash`

1. Se recorre el árbol ya podado y se arma una línea `ruta:tipo` por cada campo, sin valores. Ejemplos: `properties.title:string`, `sheets[].properties.sheetId:number`.
2. Los elementos de un array se **agrupan bajo una sola ruta** (`sheets[]`), con la unión de los campos de todos sus elementos.
3. Se ordenan, se eliminan repetidas y se calcula **SHA-256** (con `EVP_Digest` de OpenSSL) del conjunto, en hexadecimal.

Consecuencias:

- Agregar o borrar pestañas **no** cambia el hash.
- Cambiar un valor (por ejemplo el título) **no** cambia el hash.
- Que un campo opcional aparezca o desaparezca, o que cambie un tipo, **sí** lo cambia.

Verificación independiente: el hash del fixture `ok_dos_hojas.json` se calculó aparte con otra implementación, y coincide con el de las dos planillas reales (`68a31354...`). Esto confirma que la estructura real de Google es la que modela el schema.

---

## 6. Persistencia y versionado

`db_save_asset` ejecuta todo dentro de `BEGIN IMMEDIATE ... COMMIT`:

| Caso | Acción |
|---|---|
| No existe el `asset_uri` | `INSERT` en `assets`. |
| Existe y el hash es **igual** | `UPDATE` de `title`, `meta_payload` y `updated_at`. Sin historial. |
| Existe y el hash es **distinto** | Se copia el estado previo (payload y hash) a `assets_history` y **después** se hace el `UPDATE`. |

Si algo falla en el medio se hace `ROLLBACK`: nunca queda una fila de historial sin su actualización.

`asset_uri` es `https://docs.google.com/spreadsheets/d/<spreadsheetId>`, con `UNIQUE`. Las restricciones de las tablas (`CHECK(json_valid(...))`, largo del hash, constantes de `entity` y `provider`, foreign key con `ON DELETE CASCADE`) están explicadas en [01-BDD](01-BDD.md).

---

## 7. Decisiones de diseño

| # | Decisión | Motivo | Alternativa descartada |
|---|---|---|---|
| 1 | **API Key simple** con restricción por IP `/16` | Definido con los docentes: OAuth es demasiado complejo para el alcance. El `/16` evita reconfigurar si el proveedor cambia la IP dentro del bloque. | OAuth 2.0 / Service Account |
| 2 | **Solo IPv4** (`AF_INET`) | La restricción de la key es sobre IPv4; por IPv6 Google devolvería 403. | Dejar que `getaddrinfo` elija (`AF_UNSPEC`) |
| 3 | **TLS siempre verificado**, mínimo 1.2, sin opción de desactivarlo | Una API Key viaja en la URL: sin verificación, cualquiera en la red podría robarla. | Un flag `--insecure` |
| 4 | **HTTP/1.1 propio**, con `Connection: close` e `identity` | Lo pide el trabajo (capa de aplicación) y simplifica: no hay keep-alive ni compresión. | `libcurl` |
| 5 | **JSON propio** con tope de profundidad | Lo pide el trabajo; el tope evita desbordar la pila. | `cJSON`, `jansson` |
| 6 | **Pedir la metadata completa y filtrar con el schema fijo**, sin `fields` | El schema fijo es la fuente de verdad y detecta lo que Google agrega. Con `fields`, un campo nuevo nunca se vería. | Enviar `fields=` |
| 7 | **Podar lo desconocido** y no versionar por eso | Decidido con los docentes. Evita guardar basura y versiones por campos que no importan. | Guardar todo tal cual |
| 8 | **Error ante campo obligatorio ausente o tipo cambiado** | Un cambio así rompe el contrato; es mejor avisar que guardar datos dudosos. | Guardar igual con una advertencia |
| 9 | **Hash de la estructura (rutas + tipos)**, no del contenido | Detecta cambios de *schema*, que es lo que se quiere versionar. Cambiar un título o la cantidad de pestañas no es un cambio de schema. | Hash del JSON completo |
| 10 | **Comprobar la base antes de la red** | No gastar un pedido a la API (con cuota) si igual no se puede guardar. | Comprobar al final |
| 11 | **Esquema SQL embebido en el binario** | Una sola fuente (`db/schema.sql`); el programa no depende del directorio desde donde se ejecuta. | Leer el archivo en ejecución, o duplicar el SQL en C |
| 12 | **Códigos de salida distintos por tipo de error** | Un script puede distinguir "no hay red" de "la API rechazó" o "la base falló". | Siempre 1 |
| 13 | **Comprobar que `spreadsheetId` de la respuesta coincide con el pedido** | Defensa contra una respuesta inesperada o mezclada. | Confiar en el servidor |

---

## 8. Seguridad

- **La API Key nunca está en el código ni en el repositorio.** Se lee de `SHEETS_API_KEY`. `.gitignore` excluye `*.db` y archivos con la key.
- **No aparece en mensajes de error.** Si Google repitiera la key en el detalle de un error, ese detalle se reemplaza por `(detalle omitido: repetía la API Key)`.
- **Anti inyección de encabezados:** el ID, la key y el host se limitan a caracteres seguros (`[A-Za-z0-9_-]` para ID y key) antes de armar el pedido. Un salto de línea no puede llegar al pedido.
- **Límites:** respuesta máxima 8 MiB, JSON hasta 64 niveles, timeouts de 15 s en conexión, lectura y escritura.
- **`SIGPIPE` ignorado:** escribir en una conexión que el servidor cerró devuelve error en lugar de matar el programa.
- **SQL:** los datos que vienen de la respuesta (título, payload, hash, URI) se pasan como parámetros de sentencias preparadas (`sqlite3_bind_*`), nunca concatenados en el SQL.

---

## 9. Manejo de errores

Todos los errores llegan a `main` como un código y un mensaje en español, sin trazas ni volcados.

| Código | Origen | Ejemplos |
|---|---|---|
| 0 | Éxito | Insertado, actualizado o nueva versión. |
| 2 | Uso | ID o URL inválidos; falta `SHEETS_API_KEY` o tiene formato inválido; opción desconocida. |
| 3 | Red / TLS | DNS que falla, puerto cerrado, timeout, certificado no confiable, servidor que cierra sin responder. |
| 4 | Error de la API | 400, 401, 403, 404, 429, 5xx. El mensaje incluye la causa probable y el detalle que devuelve Google. |
| 5 | Datos inválidos | Respuesta que no es JSON, JSON truncado, falta un campo obligatorio, tipo cambiado, `spreadsheetId` distinto. |
| 6 | Base de datos | Faltan las tablas, no se puede abrir el archivo, falla la transacción. |

Casos reales verificados contra Google: 400 (key falsa), 404 (ID inexistente) y 403 (planilla privada). Ver T10.3 en [04-Evidencias](04-Evidencias.md).

---

## 10. Pruebas

Sin frameworks: un macro `CHECK` propio (`tests/check.h`). `make test` compila y ejecuta 7 programas **sin internet**; `make test-red` hace pruebas contra `sheets.googleapis.com`.

| Programa | Qué prueba |
|---|---|
| `test_net` | Conexión, puerto cerrado, DNS que falla, IPv6 rechazado, timeout, argumentos nulos. |
| `test_tls` | Handshake y eco cifrado contra un servidor local; certificado no confiable; nombre distinto; servidor sin TLS. |
| `test_json` | Entradas válidas, 26 entradas inválidas, profundidad. |
| `test_schema` | Poda, errores por campo faltante o tipo cambiado, hash estable e hash que cambia. Usa los fixtures de `tests/fixtures/`. |
| `test_http` | Extracción del ID, armado del pedido, respuestas con `Content-Length`, chunked, sin largo, cortadas, y `http_get` contra un servidor TLS local. |
| `test_db` | Tablas, `CHECK`, foreign keys, `CASCADE`, insert, update con y sin historial, `ROLLBACK`, coincidencia con `db/schema.sql`. |
| `test_app` | El flujo completo contra `fake_google.h`, un servidor TLS local (`fork` + `pipe`) que imita a Google: éxito, versionado, cada error HTTP, datos inválidos, códigos de salida. |

Los servidores de prueba usan un certificado autofirmado (`tests/fixtures/test_cert.pem`) válido solo para `localhost`, sin relación con Google ni con la API Key.

Además:

- Todo compila sin advertencias con `-Wall -Wextra`.
- Los tests se corrieron con **AddressSanitizer y UBSan** (`-fsanitize=address,undefined`) sin errores ni fugas de memoria.
- La prueba con Google real (dos planillas públicas, consultas repetidas y errores) se documenta en T10 de las evidencias.

---

## 11. Compilación

```bash
make                # ./sheets_client
make test           # tests locales
make test-red       # pruebas con red real
make clean
```

Flags: `-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -O2 -g`. Se enlaza con `-lssl -lcrypto -lsqlite3`.

---

## 12. Limitaciones y posibles mejoras

- **Solo IPv4**, por la restricción de la key. Si la red del usuario solo tuviera IPv6, no funcionaría.
- **Una planilla por ejecución.** Para varias, se llama al programa varias veces.
- **Solo metadata.** Los valores de celdas quedan fuera de alcance.
- **Sin reintentos automáticos** ante 429 o 5xx: se informa y el usuario reintenta.
- **Sin compresión HTTP** (`identity`): la metadata es chica, no hace falta.
- **El cambio de schema real no se pudo provocar en Google** (no se puede pedir a demanda). Se probó con tests contra un servidor simulado y, en la prueba real, alterando a mano el hash guardado (T10.4).
- **Posibles mejoras:** leer un archivo con varias planillas, soporte de OAuth para planillas privadas, un comando para listar el historial de un asset.