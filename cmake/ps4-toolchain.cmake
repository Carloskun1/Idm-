# Toolchain CMake para PlayStation 4 (OpenOrbis PS4 Toolchain + clang/lld 18).
#
# Uso normal:
#   source scripts/env.sh
#   cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/ps4-toolchain.cmake -DCMAKE_BUILD_TYPE=Release
#
# El entorno (OO_PS4_TOOLCHAIN, PS4_CC, PS4_CXX, PS4_LLD) lo prepara scripts/env.sh.

set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(PS4 TRUE CACHE BOOL "Compilacion cruzada para PlayStation 4 (OpenOrbis)")

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN} OR "$ENV{OO_PS4_TOOLCHAIN}" STREQUAL "")
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN no esta definido. Ejecuta 'source scripts/env.sh' antes de configurar.")
endif()

file(TO_CMAKE_PATH "$ENV{OO_PS4_TOOLCHAIN}" PS4_TOOLCHAIN)
set(PS4_TOOLCHAIN "${PS4_TOOLCHAIN}" CACHE PATH "Raiz de OpenOrbis PS4 Toolchain")

if(DEFINED ENV{PS4_CC} AND NOT "$ENV{PS4_CC}" STREQUAL "")
    set(PS4_CC "$ENV{PS4_CC}")
else()
    set(PS4_CC "clang-18")
endif()
if(DEFINED ENV{PS4_CXX} AND NOT "$ENV{PS4_CXX}" STREQUAL "")
    set(PS4_CXX "$ENV{PS4_CXX}")
else()
    set(PS4_CXX "clang++-18")
endif()
if(DEFINED ENV{PS4_LLD} AND NOT "$ENV{PS4_LLD}" STREQUAL "")
    set(PS4_LLD "$ENV{PS4_LLD}")
else()
    set(PS4_LLD "ld.lld-18")
endif()

set(CMAKE_C_COMPILER "${PS4_CC}")
set(CMAKE_CXX_COMPILER "${PS4_CXX}")
set(CMAKE_C_COMPILER_TARGET "x86_64-pc-freebsd12-elf")
set(CMAKE_CXX_COMPILER_TARGET "x86_64-pc-freebsd12-elf")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER_WORKS 1)
set(CMAKE_CXX_COMPILER_WORKS 1)

# Flags equivalentes al Makefile de los samples oficiales de OpenOrbis.
set(PS4_COMMON_FLAGS "--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -D_GNU_SOURCE -D__ORBIS__ -isysroot ${PS4_TOOLCHAIN} -isystem ${PS4_TOOLCHAIN}/include")
set(CMAKE_C_FLAGS_INIT "${PS4_COMMON_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${PS4_COMMON_FLAGS} -isystem ${PS4_TOOLCHAIN}/include/c++/v1")

# Enlazado directo con ld.lld y link.x de OpenOrbis (igual que el sample SDL2 oficial).
set(PS4_LINK_LIBS "-lc -lkernel -lc++ -lSceUserService -lSceVideoOut -lSceAudioOut -lScePad -lSceSysmodule -lSceNet -lSceSsl -lSceHttp -lSDL2 -lm -lpthread")
set(PS4_LINK_COMMAND "${PS4_LLD} <OBJECTS> -o <TARGET> -m elf_x86_64 -pie --script ${PS4_TOOLCHAIN}/link.x --eh-frame-hdr -L${PS4_TOOLCHAIN}/lib ${PS4_LINK_LIBS} ${PS4_TOOLCHAIN}/lib/crt1.o")
set(CMAKE_CXX_LINK_EXECUTABLE "${PS4_LINK_COMMAND}")
set(CMAKE_C_LINK_EXECUTABLE "${PS4_LINK_COMMAND}")

set(CMAKE_FIND_ROOT_PATH "${PS4_TOOLCHAIN}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
