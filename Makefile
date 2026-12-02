# Makefile del cliente de Google Sheets.
#
#   make              compila ./sheets_client
#   make test         todos los tests locales (sin internet)
#   make test-red     pruebas manuales contra sheets.googleapis.com:443
#   make clean        borra build/ y el ejecutable
#
# Requiere (Ubuntu/Debian): sudo apt install build-essential libssl-dev libsqlite3-dev

CC      = gcc
CFLAGS  = -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -O2 -g
BUILD   = build
INC     = -Isrc -Itests -I$(BUILD)

LIB_SSL    = -lssl -lcrypto
LIB_SQLITE = -lsqlite3

# Módulos
NET    = src/net.c
TLS    = src/tls.c
HTTP   = src/http.c
JSON   = src/json.c
SCHEMA = src/schema.c
DB     = src/db.c
APP    = src/app.c

# Si cambia cualquier encabezado, se recompila todo (el proyecto es chico).
HDRS = $(wildcard src/*.h) $(wildcard tests/*.h) $(BUILD)/db_schema_sql.h

TESTS = test_net test_tls test_json test_schema test_http test_db test_app

.PHONY: all test test-red clean

all: sheets_client

sheets_client: src/main.c $(APP) $(HTTP) $(TLS) $(NET) $(JSON) $(SCHEMA) $(DB) $(HDRS)
	$(CC) $(CFLAGS) $(INC) -o $@ src/main.c $(APP) $(HTTP) $(TLS) $(NET) $(JSON) $(SCHEMA) $(DB) $(LIB_SSL) $(LIB_SQLITE)

# Tests sin internet (usan servidores locales). Se corren desde la raíz del
# proyecto porque leen tests/fixtures/ y db/schema.sql.
test: $(addprefix $(BUILD)/,$(TESTS))
	@for t in $(TESTS); do ./$(BUILD)/$$t || exit 1; echo; done

# Pruebas manuales contra sheets.googleapis.com:443 (necesitan internet)
test-red: $(BUILD)/test_net_real $(BUILD)/test_tls_real
	./$(BUILD)/test_net_real
	./$(BUILD)/test_tls_real

# --- definición de las tablas, generada desde db/schema.sql ---------------
# Así schema.sql es la única fuente de verdad: el programa usa la misma
# definición que se documenta, sin copiarla a mano.
$(BUILD)/db_schema_sql.h: db/schema.sql | $(BUILD)
	{ echo 'static const char DB_SCHEMA_SQL[] ='; \
	  sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/    "/' -e 's/$$/\\n"/' $<; \
	  echo '    ;'; } > $@

# --- tests ---------------------------------------------------------------
$(BUILD)/test_net: tests/test_net.c $(NET) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_net.c $(NET)

$(BUILD)/test_net_real: tests/test_net_real.c $(NET) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_net_real.c $(NET)

$(BUILD)/test_tls: tests/test_tls.c $(TLS) $(NET) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_tls.c $(TLS) $(NET) $(LIB_SSL)

$(BUILD)/test_tls_real: tests/test_tls_real.c $(TLS) $(NET) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_tls_real.c $(TLS) $(NET) $(LIB_SSL)

$(BUILD)/test_json: tests/test_json.c $(JSON) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_json.c $(JSON)

$(BUILD)/test_schema: tests/test_schema.c $(SCHEMA) $(JSON) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_schema.c $(SCHEMA) $(JSON) $(LIB_SSL)

$(BUILD)/test_http: tests/test_http.c $(HTTP) $(TLS) $(NET) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_http.c $(HTTP) $(TLS) $(NET) $(LIB_SSL)

$(BUILD)/test_db: tests/test_db.c $(DB) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_db.c $(DB) $(LIB_SQLITE)

$(BUILD)/test_app: tests/test_app.c $(APP) $(HTTP) $(TLS) $(NET) $(JSON) $(SCHEMA) $(DB) $(HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_app.c $(APP) $(HTTP) $(TLS) $(NET) $(JSON) $(SCHEMA) $(DB) $(LIB_SSL) $(LIB_SQLITE)

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD) sheets_client