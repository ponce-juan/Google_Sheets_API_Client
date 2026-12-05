# Evidencias

Registro de las pruebas realizadas sobre el API Client de Google Sheets.
Cada bloque indica el comando ejecutado, la salida real obtenida y qué demuestra.

- **Autor:** Ponce Juan
## Entorno de prueba:

| Componente | Detalle |
|---|---|
| Sistema Operativo | KDE Neon User Edition|
| Kernel/Arquitectura | Linux 7.0.0-43-generic x86_64 |
| Compilador | gcc 13.3.0 |
| Make | GNU Make 4.3 |
| OpenSSL | 3.0.13 |
| SQLite | 3.45.1 |
| Red | IPv4 con IP pública fija (restricción /16 en la API Key) |


## Cómo leer este documento

- Las salidas están pegadas tal como las devolvió el programa, sin editar.
- Los tests locales (`make test`) no necesitan internet. Los tests de red (`make test-red`) sí.
- Las evidencias de tareas todavía no hechas figuran como **Pendiente**.

## Resumen de estado

| Tarea | Qué se prueba | Estado | Fecha |
|---|---|---|---|
| T3 | Socket TCP: tests locales | Hecho | 19/11/2026 |
| T3 | Socket TCP: conexión real a Google | Hecho | 19/11/2026 |
| T4 | TLS contra servidor local y contra Google | Hecho | 21/11/2026 |
| T5 | Pedido HTTP y armado de URL | Hecho | 22/11/2026 |
| T6 | Parser JSON y validación de schema | Hecho | 25/11/2026 |
| T7 | Persistencia en SQLite | Hecho | 26/11/2026 |
| T8 | Hash de schema y versionado | Hecho | 28/11/2026 |
| T9 | Manejo de errores HTTP (400, 401, 403, 404, 429, 5xx) | Hecho | 30/11/2026 |
| T10 | Ejecución completa contra una planilla real | Hecho | 03/12/2026 |

## Criterios de aceptación y dónde se evidencian
 
Los criterios son los de la sección 5 del Contrato.
 
| # | Criterio | Evidencia |
|---|---|---|
| 1 | Resuelve el `spreadsheetId` desde una URL o un ID directo | T5 (tests de extracción) y T10.1 (ID pelado y URL con `/edit?gid=0#gid=0` contra Google) |
| 2 | Conexión TCP + TLS exitosa contra `sheets.googleapis.com` con sockets propios | T3.2, T4.2 y T10.1 |
| 3 | Respuesta válida de la API usando solo la API Key | T10.1 |
| 4 | Validación contra el schema fijo y comportamiento ante un cambio (poda o finalización controlada) | T6 (poda y errores), T9 (código de salida 5) y T10.1 (campo `spreadsheetTheme` podado en una respuesta real) |
| 5 | Almacenamiento del payload en SQLite (`assets`) | T7 y T10.2 |
| 6 | Detecta cambio y no cambio de schema, y versiona en `assets_history` | T8 y T10.4 (misma estructura: sin historial; hash distinto: el estado anterior pasa al historial) |
| 7 | Trazabilidad: reconstruir qué se consultó y cuándo | T10.2 (`asset_uri`, `created_at`, `updated_at`) y T10.4 (`assets_history.changed_at`) |
| 8 | Errores HTTP (400/401/403/404/429/5xx) sin interrupción abrupta | T9 (todos los códigos, con servidor simulado) y T10.3 (400, 404 y 403 reales) |

---

## T3 - Socket TCP

### T3.1 Tests locales (sin internet)

**Comando:**

```bash
make test
```

**Salida:**

```text
ok  - conecta y transmite datos en ambos sentidos
ok  - puerto cerrado: falla con mensaje (conexión TCP: Connection refused)
ok  - host inexistente: falla en el DNS (resolución DNS: Name or service not known)
ok  - rechaza IPv6: el cliente solo usa IPv4 (resolución DNS: Address family for hostname not supported)
ok  - argumentos nulos y descriptor inválido
ok  - timeout: la conexión se corta a tiempo

Todos los tests de red pasaron.
```

**Qué demuestra:**

| Test | Demuestra |
|---|---|
| conecta y transmite | El socket se conecta y envía/recibe bytes en ambos sentidos. |
| puerto cerrado | Si nadie escucha, devuelve error con mensaje claro (no se cuelga). |
| host inexistente | Un nombre que no resuelve falla en la etapa de DNS. |
| rechaza IPv6 | El cliente usa solo IPv4, que es lo que exige la restricción de IP de la API Key. |
| argumentos nulos | Con argumentos inválidos devuelve error y no se rompe. |
| timeout | Si el destino no responde, la conexión se corta a tiempo. |

### T3.2 Conexión real a Google

**Comando:**

```bash
make test-red
```

**Salida:**

```text
Conexión TCP establecida con sheets.googleapis.com:443 (IPv4 172.217.112.4)
```

**Qué demuestra:** que el socket construido a mano llega a `sheets.googleapis.com:443` por IPv4. La IP puede cambiar entre ejecuciones porque Google rota las direcciones del nombre.

---

## T4 - TLS con OpenSSL

### T4.1 Tests locales (sin internet)
 
**Comando:**
 
```bash
make test
```
 
**Salida (parte de TLS):**
 
```text
./build/test_tls
ok  - handshake y eco cifrado (TLSv1.3, TLS_AES_256_GCM_SHA384)
ok  - certificado no confiable: se rechaza (certificado no válido: self-signed certificate)
ok  - nombre distinto al del certificado: se rechaza (certificado no válido: hostname mismatch)
ok  - servidor que no habla TLS: falla el handshake (handshake TLS: error:0A00010B:SSL routines::wrong version number)
ok  - argumentos inválidos y conexión nula

Todos los tests de TLS pasaron.
```
 
**Qué demuestra:**
 
| Test | Demuestra |
|---|---|
| handshake y eco cifrado | Se negocia TLS 1.2 o superior y los datos viajan cifrados en ambos sentidos. |
| certificado no confiable | Un certificado que no firma una CA de confianza se rechaza. |
| nombre distinto al del certificado | Si el certificado no corresponde al nombre pedido, se rechaza. Evita que alguien se haga pasar por Google. |
| servidor que no habla TLS | Si el otro lado responde en texto plano, el handshake falla con mensaje claro. |
| argumentos inválidos | Con argumentos inválidos devuelve error y no se rompe. |
 
**Nota:** los tests usan un certificado autofirmado de prueba (`tests/fixtures/test_cert.pem`) que solo vale para `localhost`. No tiene ninguna relación con Google ni con la API Key.
 
### T4.2 Conexión TLS real a Google
 
**Comando:**
 
```bash
make test-red
```
 
**Salida (parte de TLS):**
 
```text
Conexión TCP establecida con sheets.googleapis.com:443 (IPv4 172.217.115.4)

TLS establecido con sheets.googleapis.com (IPv4 172.217.119.4)
  versión: TLSv1.3
  cifrado: TLS_AES_256_GCM_SHA384
  certificado verificado contra las raíces del sistema
  primera línea de la respuesta: HTTP/1.1 400 Bad Request
```
 
**Qué demuestra:** que el cliente completa el handshake con `sheets.googleapis.com`, verifica su certificado con las raíces del sistema y recibe una respuesta HTTP por el canal cifrado.

El `400 Bad Request` es esperado: la prueba pide `/` sin ID de planilla ni API Key. Lo que se verifica es el canal cifrado, no la API.

Las dos IP distintas se deben a que `make test-red` ejecuta dos programas (`test_net_real` y `test_tls_real`) y cada uno resuelve el nombre por su cuenta: Google rota las direcciones.

## T5 - Pedido HTTP y armado de URL

**Comando:** `make test` (parte `test_http`)
 
**Salida:**
 
```text
ok  - ID: 9 formas válidas (pelado y URLs) dan el mismo ID
ok  - ID: 18 entradas inválidas rechazadas
ok  - pedido GET bien formado; datos peligrosos rechazados
ok  - respuesta con Content-Length (completa, truncada, inválida)
ok  - respuesta chunked (bloques, extensiones, trailers, cortes)
ok  - respuesta sin largo: solo vale si el servidor cerró
ok  - respuestas que no son HTTP o llegaron cortadas
ok  - http_get contra servidor TLS local (trozos, chunked, 403, sin cerrar, cortada, vacía, basura)

Todos los tests de HTTP pasaron.
```
 
**Qué demuestra:**
 
| Test | Demuestra |
|---|---|
| ID: formas válidas | Un ID pelado y 8 variantes de URL (con `/edit#gid`, `?usp=sharing`, `/u/0/`, http, sin esquema, espacios y salto de línea) dan el mismo ID. |
| ID: entradas inválidas | Otro host, host parecido (`docs.google.com.evil.com`), documento que no es planilla, ID corto o con caracteres raros, e intento de inyectar encabezados: se rechazan. |
| pedido | El `GET /v4/spreadsheets/{id}?key=...` sale bien formado; una API Key, ID o host con caracteres peligrosos no llega a armar el pedido. |
| respuesta | Se interpreta `Content-Length`, `Transfer-Encoding: chunked` (con extensiones y trailers) y respuestas sin largo; las cortadas o que no son HTTP dan error. |
| `http_get` contra servidor TLS local | La respuesta llega partida en trozos, chunked, con 403, sin que el servidor cierre, cortada, vacía o basura: cada caso termina bien o con un mensaje claro. La API Key nunca aparece en un mensaje de error. |

## T6 - Parser JSON y validación de schema

**Comando:** `make test` (partes `test_json` y `test_schema`)
 
**Salida:**
 
```text
ok  - valores simples (bool, null, números, strings)
ok  - objetos y arrays anidados
ok  - escapes, \uXXXX y pares sustitutos
ok  - 26 entradas inválidas rechazadas con mensaje
ok  - anidamiento excesivo rechazado, uno razonable aceptado
ok  - serializar y volver a parsear da el mismo JSON
ok  - quitar campos (medio, último, único)
ok  - nombres de tipo

Todos los tests de JSON pasaron.

ok  - respuesta válida: se poda lo desconocido (3 campos) y se conserva lo conocido
ok  - el hash coincide con el calculado de forma independiente
ok  - misma estructura, mismo hash
ok  - agregar pestañas (2 -> 5) no cambia el hash
ok  - cambiar un valor (el título) no cambia el hash
ok  - campos nuevos de Google: se podan y el hash no cambia
ok  - un campo opcional que desaparece no es error y cambia el hash
ok  - sin_title.json: error controlado (falta el campo obligatorio 'properties.title')
ok  - tipo_cambiado.json: error controlado (el campo 'sheets[].properties.index' debería ser number pero es string)
ok  - claves repetidas y argumentos nulos

Todos los tests de schema pasaron.
```
 
**Qué demuestra:**
 
| Test | Demuestra |
|---|---|
| JSON: válidos | Objetos, arrays, números, strings con escapes, `\uXXXX` y pares sustitutos. |
| JSON: 26 entradas inválidas | Truncado, coma final, comillas simples, texto sobrante, HTML en lugar de JSON, etc.: todas se rechazan con la posición del error. |
| JSON: profundidad | Un anidamiento excesivo se rechaza y no rompe el programa. |
| schema: poda | Lo que no está en el schema fijo se quita y se informa; lo conocido se conserva. |
| schema: errores | Falta un campo obligatorio o un campo conocido llega con otro tipo: error controlado con la ruta del campo. |
| schema: hash | El hash coincide con el calculado aparte con otra implementación; agregar pestañas o cambiar un valor no lo cambia; que un campo opcional desaparezca, sí. |

## T7 - Persistencia en SQLite

**Comando:** `make test` (parte `test_db`)
 
**Salida:**
 
```text
ok  - tablas e índice creados, repetible, foreign keys activas
ok  - primer guardado: INSERT, sin historial
ok  - mismo hash: UPDATE de contenido y updated_at, sin historial
ok  - hash distinto: el estado previo va al historial y recién después se actualiza
ok  - si algo falla se deshace todo: no queda historial a medias
ok  - la base rechaza JSON roto, constantes erróneas, hash corto, FK rota y URI repetida
ok  - base sin tablas: el error indica ejecutar --init-db (no se pudo preparar la consulta: la base no tiene las tablas; ejecutá primero ./sheets_client --init-db)
ok  - errores de apertura y persistencia en archivo real
ok  - las tablas del programa coinciden con db/schema.sql

Todos los tests de base de datos pasaron.
```
 
**Qué demuestra:**
 
| Test | Demuestra |
|---|---|
| tablas y foreign keys | Las tablas e índice se crean (se puede repetir) y las foreign keys quedan activas. |
| la base rechaza | JSON roto, `entity`/`provider` distintos de las constantes, hash de largo incorrecto, historial de un asset inexistente y `asset_uri` repetido: los rechaza la propia base. |
| `ON DELETE CASCADE` | 	Borrar un asset borra su historial. Se verifica dentro de la línea "la base rechaza..." de la salida. |
| sin tablas | Si falta `--init-db`, el error lo indica. |
| coincide con `db/schema.sql` | Las tablas del programa son exactamente las de `db/schema.sql`. |

## T8 - Hash de schema y versionado

**Comando:** `make test` (partes `test_db` y `test_app`)
 
```text
ok  - primer guardado: INSERT, sin historial
ok  - mismo hash: UPDATE de contenido y updated_at, sin historial
ok  - hash distinto: el estado previo va al historial y recién después se actualiza
ok  - si algo falla se deshace todo: no queda historial a medias
ok  - consulta completa: asset nuevo, 3 campos desconocidos podados, hash esperado
ok  - 2 -> 5 pestañas: se actualiza sin crear una versión
ok  - campos nuevos de Google: se podan, no se versiona
ok  - un campo opcional desaparece: nueva versión, el estado previo va al historial
```

**Qué demuestra:**
 
| Caso | Resultado |
|---|---|
| Primera consulta | `INSERT` en `assets`, historial vacío. |
| Misma estructura (de 2 a 5 pestañas) | `UPDATE` de contenido y `updated_at`, **sin** historial. |
| Google agrega campos nuevos | Se podan y **no** se genera versión. |
| Un campo opcional desaparece | Cambia el hash: el estado anterior (payload y hash) pasa a `assets_history` y luego se actualiza `assets`. |
| Falla a mitad de camino | Se deshace todo: no queda un historial sin su actualización. |

## T9 - Manejo de errores

**Comando:** `make test` (parte `test_app`)
 
**Salida:**
 
```text
ok  - consulta completa: asset nuevo, 3 campos desconocidos podados, hash esperado
ok  - resumen que se muestra al usuario:
        | Planilla:     Planilla de prueba
        | ID:           1A2b3C4d5E6f7G8h9I0jKlMnOpQrStUvWxYz_-abcdEF
        | schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
        | Campos desconocidos descartados (3): properties.spreadsheetTheme, sheets[].properties.gridProperties.frozenRowCount, sheets[].merges
        | Resultado:    asset nuevo guardado
ok  - 2 -> 5 pestañas: se actualiza sin crear una versión
ok  - campos nuevos de Google: se podan, no se versiona
ok  - un campo opcional desaparece: nueva versión, el estado previo va al historial
ok  - HTTP 400 -> salida 4: La API rechazó el pedido (HTTP 400). Revisá que el ID de la planilla y la API Key sean correctos. Detalle de Google: INVALID_ARGUMENT: API key not valid. Please pass a valid API key.
ok  - HTTP 401 -> salida 4: No autorizado (HTTP 401). La API Key no es válida o la planilla exige autenticación. Detalle de Google: UNAUTHENTICATED: Request had invalid authentication credentials.
ok  - HTTP 403 -> salida 4: Acceso denegado (HTTP 403). Revisá que la planilla sea pública ("Cualquiera con el enlace"), que la API Key esté restringida a tu IP actual (IPv4) y que la Google Sheets API esté habilitada. Detalle de Google: PERMISSION_DENIED: The caller does not have permission
ok  - HTTP 404 -> salida 4: Planilla no encontrada (HTTP 404). Revisá el ID. Detalle de Google: NOT_FOUND: Requested entity was not found.
ok  - HTTP 429 -> salida 4: Se superó la cuota de la API (HTTP 429). Esperá unos minutos y reintentá. Detalle de Google: RESOURCE_EXHAUSTED: Quota exceeded for quota metric 'Read requests'.
ok  - HTTP 500 -> salida 4: Error del servidor de Google (HTTP 500). Reintentá más tarde. Detalle de Google: INTERNAL: Internal error encountered.
ok  - HTTP 503 -> salida 4: Error del servidor de Google (HTTP 503). Reintentá más tarde. Detalle de Google: UNAVAILABLE: The service is currently unavailable.
ok  - HTTP 502 con HTML: error claro, sin detalle inventado
ok  - si la respuesta repite la API Key, el detalle se omite
ok  - 200 con texto que no es JSON: error controlado (La respuesta de la API no es JSON válido (JSON inválido en la posición 0: valor inesperado))
ok  - 200 con JSON truncado: error controlado
ok  - falta un campo obligatorio: La respuesta no cumple el schema esperado: falta el campo obligatorio 'properties.title'. No se guardó nada.
ok  - un campo conocido cambia de tipo: La respuesta no cumple el schema esperado: el campo 'sheets[].properties.index' debería ser number pero es string. No se guardó nada.
ok  - la respuesta es de otra planilla: se rechaza
ok  - ID o URL inválidos: error de uso, sin tocar la red
ok  - falta la API Key o tiene formato inválido: error de uso
ok  - base sin inicializar: La base '/tmp/test_app_OYasH2' no tiene las tablas. Ejecutá primero: ./sheets_client --init-db
ok  - --init-db crea las tablas, se puede repetir y falla con mensaje si no puede
ok  - sin servidor: No se pudo conectar a localhost:1 (conexión TCP: Connection refused)
ok  - certificado no confiable: No se pudo establecer TLS con localhost (certificado no válido: self-signed certificate)
ok  - el servidor cierra sin responder: error de red claro

Todos los tests de la aplicación pasaron.
```
 
**Qué demuestra:** el recorrido completo (ID o URL → TCP → TLS → GET → JSON → schema → hash → SQLite) contra un servidor TLS local que imita a Google.
 
| Situación | Código de salida | Resultado |
|---|---|---|
| Consulta correcta | 0 | Se guarda, se versiona si cambió la estructura y se muestra un resumen. |
| HTTP 400, 401, 403, 404, 429, 500, 503 | 4 | Mensaje en español con la causa probable y el detalle de Google; no se guarda nada. |
| 502 con HTML (proxy) | 4 | Error claro, sin inventar detalle. |
| 200 con texto que no es JSON, o JSON truncado | 5 | Error controlado. |
| Falta un campo obligatorio o un tipo cambió | 5 | Error con la ruta del campo; no se guarda nada. |
| Respuesta de otra planilla | 5 | Se rechaza. |
| ID o URL inválidos, falta o formato inválido de la API Key | 2 | Error antes de tocar la red. |
| Base sin tablas | 6 | Se avisa antes de gastar un pedido a la API. |
| Sin servidor, certificado no confiable, servidor que cierra sin responder | 3 | Error de red claro. |
 
La API Key nunca aparece en un mensaje de error; si Google la repitiera en su respuesta, el detalle se omite.

## T10 - Ejecución completa

**Entorno:** consultas del 03/12/2026 contra `sheets.googleapis.com`, con la API Key restringida por IP. Las planillas de prueba son públicas ("Cualquiera con el enlace"). Las fechas de la base están en UTC; la hora de Argentina es UTC-3.
 
### T10.1 Creación de las tablas y consultas
 
**Comandos:**
 
```bash
./sheets_client --init-db
./sheets_client "1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw"        # primera vez
./sheets_client "1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw"        # segunda vez
./sheets_client "https://docs.google.com/spreadsheets/d/1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o/edit?gid=0#gid=0"   # primera vez
./sheets_client "https://docs.google.com/spreadsheets/d/1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o/edit?gid=0#gid=0"   # segunda vez
```
 
**Salida:**
 
```text
Base de datos lista: db/redes2.db (tablas assets y assets_history).
 
Planilla:     Test-API-Client-Google-Sheets
ID:           1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw
schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
Campos desconocidos descartados (1): properties.spreadsheetTheme
Resultado:    asset nuevo guardado
 
Planilla:     Test-API-Client-Google-Sheets
ID:           1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw
schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
Campos desconocidos descartados (1): properties.spreadsheetTheme
Resultado:    asset actualizado (misma estructura, sin nueva versión)
 
Planilla:     Test-API-2
ID:           1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o
schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
Campos desconocidos descartados (1): properties.spreadsheetTheme
Resultado:    asset nuevo guardado
 
Planilla:     Test-API-2
ID:           1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o
schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
Campos desconocidos descartados (1): properties.spreadsheetTheme
Resultado:    asset actualizado (misma estructura, sin nueva versión)
```
 
**Qué demuestra:**
 
- El recorrido completo funciona contra Google real: socket TCP, TLS, `GET`, JSON, schema, hash y SQLite.
- Acepta tanto un ID pelado como una URL con `/edit?gid=0#gid=0`.
- Una consulta repetida no genera una versión nueva.
- Las dos planillas dan el mismo `schema_hash`, que además coincide con el calculado de forma independiente para el fixture `ok_dos_hojas.json`: la estructura real de Google es la que modela el schema fijo.
- El único campo desconocido que Google devolvió es `properties.spreadsheetTheme`: se poda y se informa.
 
### T10.2 Contenido de la base
 
**Comandos:**
 
```bash
sqlite3 db/redes2.db "SELECT id, asset_uri, title, schema_hash, created_at, updated_at FROM assets;"
sqlite3 db/redes2.db "SELECT json_extract(meta_payload,'$.properties.title') AS titulo, json_array_length(meta_payload,'$.sheets') AS pestañas FROM assets;"
```
 
**Salida:**
 
```text
1|https://docs.google.com/spreadsheets/d/1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw|Test-API-Client-Google-Sheets|68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71|2026-12-03 13:46:56|2026-12-03 14:12:17
2|https://docs.google.com/spreadsheets/d/1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o|Test-API-2|68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71|2026-12-03 13:49:53|2026-12-03 14:13:49
 
Test-API-Client-Google-Sheets|1
Test-API-2|3
```
 
**Qué demuestra:** hay un `asset` por planilla, con su `asset_uri` único; `updated_at` es posterior a `created_at` porque las repeticiones actualizaron la fila sin crear otra; y el `meta_payload` guardado es JSON válido con la cantidad de pestañas de cada planilla (1 y 3).
 
### T10.3 Errores reales de la API
 
**Comandos:**
 
```bash
SHEETS_API_KEY="AIzaSyA-Clave_Falsa_0123456789abcdefghijk" ./sheets_client 1KUzlsIPNddBoDurk0tckXVn990qVnD8ztav57HQh-Yw
./sheets_client 1AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
./sheets_client "https://docs.google.com/spreadsheets/d/1xtIDXh4Ioa8ck34ubWO-ILVhhmj7JqPLEgkzQ6ygUnQ/edit?gid=0#gid=0"
```
 
**Salida:**
 
```text
Error: La API rechazó el pedido (HTTP 400). Revisá que el ID de la planilla y la API Key sean correctos. Detalle de Google: INVALID_ARGUMENT: API key not valid. Please pass a valid API key.
salida: 4
 
Error: Planilla no encontrada (HTTP 404). Revisá el ID. Detalle de Google: NOT_FOUND: Requested entity was not found.
salida: 4
 
Error: Acceso denegado (HTTP 403). Revisá que la planilla sea pública ("Cualquiera con el enlace"), que la API Key esté restringida a tu IP actual (IPv4) y que la Google Sheets API esté habilitada. Detalle de Google: PERMISSION_DENIED: The caller does not have permission
salida: 4
```
 
| Caso | Cómo se provocó | Resultado |
|---|---|---|
| 400 | API Key con formato válido pero falsa | Error claro con el detalle de Google; código de salida 4 |
| 404 | ID con formato válido que no existe | Error claro con el detalle de Google; código de salida 4 |
| 403 | Planilla que no es pública | Error claro con las causas probables; código de salida 4 |
 
**Qué demuestra:** los tres errores se manejan de forma controlada, con un mensaje en español y un código de salida distinto de 0, y no se guarda nada. La API Key no aparece en ningún mensaje.
 
### T10.4 Versionado ante un cambio de estructura
 
Google no permite provocar un cambio de estructura a pedido, así que se **simuló**: se reemplazó a mano el `schema_hash` guardado de `Test-API-2` por uno distinto, de modo que la consulta siguiente lo detecte como un cambio.
 
**Comandos:**
 
```bash
sqlite3 db/redes2.db "UPDATE assets SET schema_hash = hex(zeroblob(32)) WHERE title = 'Test-API-2';"
./sheets_client "https://docs.google.com/spreadsheets/d/1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o/edit"
sqlite3 db/redes2.db "SELECT id, asset_id, substr(schema_hash,1,12), changed_at FROM assets_history;"
```
 
**Salida:**
 
```text
Planilla:     Test-API-2
ID:           1juZSRlG3Gr7oaZOZxhd_qIMKSUB1Ylhi_TBZUXEWA-o
schema_hash:  68a31354772b705a800d707119280b36bc7b13265ba368ab419e7cfdb8cd8e71
Campos desconocidos descartados (3): properties.spreadsheetTheme, sheets[].properties.gridProperties.frozenRowCount, sheets[].merges
Resultado:    asset actualizado: cambió la estructura, el estado anterior pasó al historial
 
1|1|FakeHash772b|2026-12-03 14:07:52
2|2|000000000000|2026-12-03 14:28:18
```
 
**Qué demuestra:**
 
- Al detectar un hash distinto, el estado anterior (con su hash, `000000000000...`) pasó a `assets_history` y recién después se actualizó `assets`.
- Quedó la fila `2|2|000000000000`, asociada al asset 2 (`Test-API-2`).
- La fila 1 es de una prueba manual anterior sobre el asset 1, hecha con un hash escrito a mano (`FakeHash...`). Prueba el mismo mecanismo.
 
**Otra observación:** entre la primera y esta corrida de `Test-API-2` cambió la cantidad de campos desconocidos (de 1 a 3): Google devolvió además `sheets[].merges` y `gridProperties.frozenRowCount`. Se podaron y el `schema_hash` real no cambió, es decir que los campos desconocidos no generan versión.
 