#!/usr/bin/env bash
# Compila DCM 1DM+ v0.90 (Fases 7-9) para PS4 y genera el PKG instalable.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck disable=SC1091
source "$SCRIPT_DIR/env.sh"

if [ ! -f "$OO_PS4_TOOLCHAIN/lib/crt1.o" ]; then
    echo "No se encuentra la OpenOrbis PS4 Toolchain en $OO_PS4_TOOLCHAIN" >&2
    echo "Ejecuta primero: ./scripts/setup_toolchain.sh" >&2
    exit 1
fi
if [ -z "${PS4_CC:-}" ] || [ ! -x "$PS4_CC" ]; then
    echo "No se encuentra clang-18 ($PS4_CC). Ejecuta: ./scripts/setup_toolchain.sh" >&2
    exit 1
fi

BUILD_TYPE="${BUILD_TYPE:-Release}"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build}"

cmake -S "$ROOT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT_DIR/cmake/ps4-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"

cmake --build "$BUILD_DIR" --target pkg -j"$(nproc)"

PKG="$BUILD_DIR/pkg/IV0000-DCMX00001_00-DCM1DMPLUS000000.pkg"
if [ ! -f "$PKG" ]; then
    echo "No se genero el PKG esperado: $PKG" >&2
    exit 1
fi

mkdir -p "$ROOT_DIR/dist"
cp -f "$PKG" "$ROOT_DIR/dist/DCM1DM-Fase9.pkg"

echo ""
echo "PKG:   $ROOT_DIR/dist/DCM1DM-Fase9.pkg"
echo "EBOOT: $BUILD_DIR/pkg/eboot.bin"
