#!/usr/bin/env bash
# Compila y ejecuta los tests host del motor de descargas contra un servidor
# HTTP/HTTPS local. No necesita la toolchain de PS4.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$ROOT/build/host"
WORK="$(mktemp -d)"
SERVER_PID=""

cleanup() {
    if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT

CC_BIN="${CC:-gcc}"
CXX_BIN="${CXX:-g++}"

mkdir -p "$BUILD_DIR"

echo "[test] generando certificado TLS autofirmado de prueba"
openssl req -x509 -newkey rsa:2048 -keyout "$WORK/key.pem" -out "$WORK/cert.pem" \
    -days 2 -nodes -subj "/CN=localhost" \
    -addext "subjectAltName=IP:127.0.0.1,DNS:localhost" \
    -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=digitalSignature,keyEncipherment,keyCertSign" >/dev/null 2>&1

echo "[test] arrancando servidor local de pruebas"
python3 "$ROOT/tests/test_server.py" --cert "$WORK/cert.pem" --key "$WORK/key.pem" \
    >"$WORK/server.out" 2>"$WORK/server.err" &
SERVER_PID=$!

HTTP_PORT=""
HTTPS_PORT=""
for _ in $(seq 1 100); do
    HTTP_PORT="$(sed -n 's/^HTTP_PORT=//p' "$WORK/server.out" | head -n1)"
    HTTPS_PORT="$(sed -n 's/^HTTPS_PORT=//p' "$WORK/server.out" | head -n1)"
    if [ -n "$HTTP_PORT" ] && [ -n "$HTTPS_PORT" ]; then
        break
    fi
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        echo "[test] el servidor de pruebas termino antes de tiempo" >&2
        cat "$WORK/server.err" >&2 || true
        exit 1
    fi
    sleep 0.1
done
if [ -z "$HTTP_PORT" ] || [ -z "$HTTPS_PORT" ]; then
    echo "[test] no se pudo obtener el puerto del servidor de pruebas" >&2
    cat "$WORK/server.err" >&2 || true
    exit 1
fi
echo "[test] HTTP 127.0.0.1:$HTTP_PORT HTTPS 127.0.0.1:$HTTPS_PORT"

echo "[test] compilando SQLite y tests host"
if [ ! -f "$BUILD_DIR/sqlite3.o" ] || [ "$ROOT/third_party/sqlite/sqlite3.c" -nt "$BUILD_DIR/sqlite3.o" ]; then
    "$CC_BIN" -O2 -c -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION \
        "$ROOT/third_party/sqlite/sqlite3.c" -o "$BUILD_DIR/sqlite3.o"
fi

SOURCES=(
    "$ROOT/src/core/platform.cpp"
    "$ROOT/src/core/url.cpp"
    "$ROOT/src/core/diagnostics.cpp"
    "$ROOT/src/config/config.cpp"
    "$ROOT/src/engine/download_store.cpp"
    "$ROOT/src/engine/download_engine.cpp"
    "$ROOT/src/http/http_client_host.cpp"
    "$ROOT/src/browser/html_parser.cpp"
    "$ROOT/src/browser/page_grabber.cpp"
    "$ROOT/src/files/file_manager.cpp"
    "$ROOT/tests/engine_tests.cpp"
)

"$CXX_BIN" -std=c++17 -O2 -Wall -Wextra -pthread \
    -I "$ROOT/src" -I "$ROOT/third_party/sqlite" \
    "${SOURCES[@]}" "$BUILD_DIR/sqlite3.o" \
    -lssl -lcrypto -lpthread -o "$BUILD_DIR/engine_tests"

echo "[test] ejecutando tests host"
set +e
DCM_DATA_DIR="$WORK/data" \
TEST_WORK_DIR="$WORK/work" \
TEST_HTTP_BASE="http://127.0.0.1:$HTTP_PORT" \
TEST_HTTPS_BASE="https://127.0.0.1:$HTTPS_PORT" \
TEST_CA_FILE="$WORK/cert.pem" \
"$BUILD_DIR/engine_tests"
STATUS=$?
set -e
if [ "$STATUS" -ne 0 ]; then
    echo "[test] FALLARON los tests (codigo $STATUS)" >&2
fi
exit "$STATUS"
