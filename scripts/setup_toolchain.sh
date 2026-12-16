#!/usr/bin/env bash
# Instala/verifica todo lo necesario para compilar DCM 1DM+ para PS4:
#   - OpenOrbis PS4 Toolchain v0.5.4
#   - clang/lld 18 (local desde apt.llvm.org si no esta en el sistema)
#   - CMake >= 3.20 (copia local si falta)
#   - OpenSSL 1.1 (lo necesita PkgTool.Core; se compila si no esta en el sistema)
set -euo pipefail

DCM_PS4_HOME="${DCM_PS4_HOME:-$HOME/.dcm-ps4}"
TOOLCHAIN_TAG="v0.5.4"
LLVM_MAJOR="18"
OPENSSL_VERSION="1.1.1w"
OPENSSL_TAG="OpenSSL_1_1_1w"

info() { printf '[setup] %s\n' "$*"; }
need() {
    for c in "$@"; do
        if ! command -v "$c" >/dev/null 2>&1; then
            echo "Falta la herramienta '$c' en el sistema." >&2
            exit 1
        fi
    done
}

need curl tar
mkdir -p "$DCM_PS4_HOME"

# 1. OpenOrbis PS4 Toolchain
TOOLCHAIN_DIR="$DCM_PS4_HOME/OpenOrbis/PS4Toolchain"
if [ ! -f "$TOOLCHAIN_DIR/lib/crt1.o" ]; then
    info "Descargando OpenOrbis PS4 Toolchain $TOOLCHAIN_TAG"
    curl -fL --retry 3 -o "$DCM_PS4_HOME/toolchain-llvm-18.tar.gz" \
        "https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/${TOOLCHAIN_TAG}/toolchain-llvm-18.tar.gz"
    tar xzf "$DCM_PS4_HOME/toolchain-llvm-18.tar.gz" -C "$DCM_PS4_HOME"
else
    info "OpenOrbis PS4 Toolchain ya presente"
fi

# 2. clang/lld 18
have_llvm=0
if [ -x "$DCM_PS4_HOME/llvm18/usr/lib/llvm-18/bin/clang-18" ]; then
    have_llvm=1
elif command -v clang-18 >/dev/null 2>&1 && command -v ld.lld-18 >/dev/null 2>&1; then
    have_llvm=1
fi
if [ "$have_llvm" -eq 0 ]; then
    need dpkg-deb gzip
    # shellcheck disable=SC1091
    . /etc/os-release
    codename="${VERSION_CODENAME:-}"
    if [ -z "$codename" ]; then
        echo "No se pudo detectar la version de la distro (VERSION_CODENAME)." >&2
        exit 1
    fi
    info "Descargando clang/lld $LLVM_MAJOR desde apt.llvm.org ($codename)"
    pkgs="$DCM_PS4_HOME/apt-llvm"
    mkdir -p "$pkgs"
    base="https://apt.llvm.org/${codename}"
    packages_url="${base}/dists/llvm-toolchain-${codename}-${LLVM_MAJOR}/main/binary-amd64/Packages.gz"
    curl -fsSL --retry 3 -o "$pkgs/Packages.gz" "$packages_url"
    gzip -dc "$pkgs/Packages.gz" | awk '
        /^Package: (clang-18|lld-18|libclang-cpp18|libllvm18|liblld-18|libclang-common-18-dev|libclang1-18|llvm-18-linker-tools)$/ { p = 1 }
        /^$/ { p = 0 }
        p
    ' | grep '^Filename:' | awk '{print $2}' > "$pkgs/files.txt"
    if [ ! -s "$pkgs/files.txt" ]; then
        echo "No se encontraron paquetes de LLVM $LLVM_MAJOR para $codename." >&2
        exit 1
    fi
    while read -r filename; do
        pkg_name="$(basename "$filename")"
        info "  $pkg_name"
        curl -fsSL --retry 3 -o "$pkgs/$pkg_name" "${base}/pool/main/l/llvm-toolchain-${LLVM_MAJOR}/${pkg_name}"
        dpkg-deb -x "$pkgs/$pkg_name" "$DCM_PS4_HOME/llvm18"
    done < "$pkgs/files.txt"
else
    info "clang/lld $LLVM_MAJOR ya disponibles"
fi

# 3. CMake >= 3.20
cmake_ok=0
if [ -x "$DCM_PS4_HOME/cmake/bin/cmake" ]; then
    cmake_ok=1
    cmake_ver="$("$DCM_PS4_HOME/cmake/bin/cmake" --version | head -1 | awk '{print $3}')"
elif command -v cmake >/dev/null 2>&1; then
    cmake_ver="$(cmake --version | head -1 | awk '{print $3}')"
    major="${cmake_ver%%.*}"
    rest="${cmake_ver#*.}"
    minor="${rest%%.*}"
    if [ "$major" -gt 3 ] || { [ "$major" -eq 3 ] && [ "$minor" -ge 20 ]; }; then
        cmake_ok=1
    fi
fi
if [ "$cmake_ok" -eq 0 ]; then
    info "Descargando CMake 3.30.5"
    curl -fsSL --retry 3 -o "$DCM_PS4_HOME/cmake.tar.gz" \
        "https://github.com/Kitware/CMake/releases/download/v3.30.5/cmake-3.30.5-linux-x86_64.tar.gz"
    rm -rf "$DCM_PS4_HOME/cmake"
    mkdir -p "$DCM_PS4_HOME/cmake"
    tar xzf "$DCM_PS4_HOME/cmake.tar.gz" -C "$DCM_PS4_HOME/cmake" --strip-components=1
else
    info "CMake del sistema suficiente ($cmake_ver)"
fi

# 4. OpenSSL 1.1 para PkgTool.Core
have_ssl11=0
if [ -f "$DCM_PS4_HOME/openssl11/lib/libssl.so.1.1" ]; then
    have_ssl11=1
elif ldconfig -p 2>/dev/null | grep -q 'libssl\.so\.1\.1'; then
    have_ssl11=1
fi
if [ "$have_ssl11" -eq 0 ]; then
    need gcc make perl
    info "Compilando OpenSSL $OPENSSL_VERSION (requerido por PkgTool.Core)"
    build="$DCM_PS4_HOME/openssl-src"
    mkdir -p "$build"
    curl -fsSL --retry 3 -o "$build/openssl.tar.gz" \
        "https://github.com/openssl/openssl/releases/download/${OPENSSL_TAG}/openssl-${OPENSSL_VERSION}.tar.gz"
    tar xzf "$build/openssl.tar.gz" -C "$build"
    (
        cd "$build/openssl-${OPENSSL_VERSION}"
        ./config shared no-tests no-asm --prefix="$DCM_PS4_HOME/openssl11" >/dev/null
        make -j"$(nproc)" build_libs >/dev/null
        make install_sw >/dev/null
    )
else
    info "OpenSSL 1.1 ya disponible"
fi

info "Herramientas listas en $DCM_PS4_HOME"
info "Siguiente paso: ./scripts/build.sh"
