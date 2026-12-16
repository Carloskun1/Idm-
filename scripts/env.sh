#!/usr/bin/env bash
# Prepara el entorno de compilacion cruzada para PS4 (OpenOrbis + clang/lld 18).
# Uso: source scripts/env.sh

if [ -z "${DCM_PS4_HOME:-}" ]; then
    if [ -d "/vercel/sandbox/ps4/OpenOrbis/PS4Toolchain" ]; then
        DCM_PS4_HOME="/vercel/sandbox/ps4"
    else
        DCM_PS4_HOME="$HOME/.dcm-ps4"
    fi
fi
export DCM_PS4_HOME

export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-$DCM_PS4_HOME/OpenOrbis/PS4Toolchain}"

if [ -x "$DCM_PS4_HOME/llvm18/usr/lib/llvm-18/bin/clang-18" ]; then
    _dcm_llvm_bin="$DCM_PS4_HOME/llvm18/usr/lib/llvm-18/bin"
    export PS4_CC="${PS4_CC:-$_dcm_llvm_bin/clang-18}"
    export PS4_CXX="${PS4_CXX:-$_dcm_llvm_bin/clang++}"
    export PS4_LLD="${PS4_LLD:-$_dcm_llvm_bin/ld.lld}"
    export LD_LIBRARY_PATH="$DCM_PS4_HOME/llvm18/usr/lib/x86_64-linux-gnu:$DCM_PS4_HOME/llvm18/usr/lib/llvm-18/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
elif command -v clang-18 >/dev/null 2>&1; then
    export PS4_CC="${PS4_CC:-$(command -v clang-18)}"
    export PS4_CXX="${PS4_CXX:-$(command -v clang++-18 || command -v clang++ || command -v clang-18)}"
    export PS4_LLD="${PS4_LLD:-$(command -v ld.lld-18 || command -v ld.lld)}"
fi

if [ -x "$DCM_PS4_HOME/cmake/bin/cmake" ]; then
    export PATH="$DCM_PS4_HOME/cmake/bin:$PATH"
fi

# PkgTool.Core (.NET Core 3.0) necesita OpenSSL 1.1.
if [ -d "$DCM_PS4_HOME/openssl11/lib" ]; then
    export LD_LIBRARY_PATH="$DCM_PS4_HOME/openssl11/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

# PkgTool.Core extrae su bundle .NET en /var/tmp y falla sin ICU.
export DOTNET_BUNDLE_EXTRACT_BASE_DIR="${DOTNET_BUNDLE_EXTRACT_BASE_DIR:-$DCM_PS4_HOME/dotnet-cache}"
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="${DOTNET_SYSTEM_GLOBALIZATION_INVARIANT:-1}"
mkdir -p "$DOTNET_BUNDLE_EXTRACT_BASE_DIR" 2>/dev/null || true
