cmake_minimum_required(VERSION 3.20)
project(dcm1dm VERSION 0.90 LANGUAGES C CXX)

if(NOT PS4)
    message(FATAL_ERROR "Este proyecto se compila para PS4 con cmake/ps4-toolchain.cmake. Usa ./scripts/build.sh")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Metadatos del PKG. Desarrollador y creditos: DCM.
set(DCM_TITLE "DCM 1DM+")
set(DCM_VERSION "0.90")
set(DCM_TITLE_ID "DCM1DM001")
set(DCM_CONTENT_ID "IV0000-DCM1DM001_00-DCM1DMPLUS000000")

string(LENGTH "${DCM_TITLE_ID}" _title_id_len)
string(LENGTH "${DCM_CONTENT_ID}" _content_id_len)
if(NOT _title_id_len EQUAL 9)
    message(FATAL_ERROR "TITLE_ID debe tener 9 caracteres (tiene ${_title_id_len})")
endif()
if(NOT _content_id_len EQUAL 36)
    message(FATAL_ERROR "CONTENT_ID debe tener 36 caracteres (tiene ${_content_id_len})")
endif()

add_executable(dcm1dm
    src/main.cpp
    src/app.cpp
    src/gfx.cpp
    src/input.cpp
    src/core/platform.cpp
    src/core/url.cpp
    src/core/diagnostics.cpp
    src/config/config.cpp
    src/engine/download_store.cpp
    src/engine/download_engine.cpp
    src/http/http_client_ps4.cpp
    src/browser/html_parser.cpp
    src/browser/page_grabber.cpp
    src/files/file_manager.cpp
    third_party/sqlite/sqlite3.c
)
target_include_directories(dcm1dm PRIVATE src third_party/sqlite)
set_target_properties(dcm1dm PROPERTIES OUTPUT_NAME "dcm1dm.elf")
target_compile_options(dcm1dm PRIVATE -Wall -Wextra)
target_compile_definitions(dcm1dm PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
set_source_files_properties(third_party/sqlite/sqlite3.c PROPERTIES COMPILE_OPTIONS "-w")

# ---------------------------------------------------------------------------
# Empaquetado PS4: eboot.bin -> sce_sys -> pkg.gp4 -> PKG instalable
# ---------------------------------------------------------------------------
set(PS4_TOOLCHAIN_BIN "${PS4_TOOLCHAIN}/bin/linux")
set(PS4_PKGROOT "${CMAKE_BINARY_DIR}/pkg")
set(PS4_EBOOT "${PS4_PKGROOT}/eboot.bin")
set(PS4_OELF "${CMAKE_BINARY_DIR}/dcm1dm.oelf")
set(PS4_SFO "${PS4_PKGROOT}/sce_sys/param.sfo")
set(PS4_GP4 "${PS4_PKGROOT}/pkg.gp4")
set(PS4_PKG "${PS4_PKGROOT}/${DCM_CONTENT_ID}.pkg")

set(PS4_ASSETS_SRC "${CMAKE_SOURCE_DIR}/assets/ps4")
set(PS4_STAGED_ICON "${PS4_PKGROOT}/sce_sys/icon0.png")
set(PS4_STAGED_RIGHT "${PS4_PKGROOT}/sce_sys/about/right.sprx")
set(PS4_STAGED_LIBC "${PS4_PKGROOT}/sce_module/libc.prx")
set(PS4_STAGED_FIOS "${PS4_PKGROOT}/sce_module/libSceFios2.prx")

add_custom_command(
    OUTPUT "${PS4_EBOOT}" "${PS4_OELF}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PS4_PKGROOT}/sce_sys/about" "${PS4_PKGROOT}/sce_module"
    COMMAND "${PS4_TOOLCHAIN_BIN}/create-fself" -in=$<TARGET_FILE:dcm1dm> -out=${PS4_OELF} --eboot "${PS4_EBOOT}" --paid 0x3800000000000011
    DEPENDS dcm1dm
    COMMENT "Generando eboot.bin (create-fself)"
    VERBATIM
)

add_custom_command(
    OUTPUT "${PS4_SFO}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_new "${PS4_SFO}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" APP_TYPE --type Integer --maxsize 4 --value 1
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" APP_VER --type Utf8 --maxsize 8 --value "${DCM_VERSION}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" ATTRIBUTE --type Integer --maxsize 4 --value 0
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" CATEGORY --type Utf8 --maxsize 4 --value "gd"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" CONTENT_ID --type Utf8 --maxsize 48 --value "${DCM_CONTENT_ID}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" SYSTEM_VER --type Integer --maxsize 4 --value 0
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" TITLE --type Utf8 --maxsize 128 --value "${DCM_TITLE}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" TITLE_ID --type Utf8 --maxsize 12 --value "${DCM_TITLE_ID}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" sfo_setentry "${PS4_SFO}" VERSION --type Utf8 --maxsize 8 --value "${DCM_VERSION}"
    COMMENT "Generando sce_sys/param.sfo"
    VERBATIM
)

add_custom_command(
    OUTPUT "${PS4_STAGED_ICON}" "${PS4_STAGED_RIGHT}" "${PS4_STAGED_LIBC}" "${PS4_STAGED_FIOS}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PS4_PKGROOT}/sce_sys/about" "${PS4_PKGROOT}/sce_module"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PS4_ASSETS_SRC}/sce_sys/icon0.png" "${PS4_STAGED_ICON}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PS4_ASSETS_SRC}/sce_sys/about/right.sprx" "${PS4_STAGED_RIGHT}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PS4_ASSETS_SRC}/sce_module/libc.prx" "${PS4_STAGED_LIBC}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PS4_ASSETS_SRC}/sce_module/libSceFios2.prx" "${PS4_STAGED_FIOS}"
    DEPENDS
        "${PS4_ASSETS_SRC}/sce_sys/icon0.png"
        "${PS4_ASSETS_SRC}/sce_sys/about/right.sprx"
        "${PS4_ASSETS_SRC}/sce_module/libc.prx"
        "${PS4_ASSETS_SRC}/sce_module/libSceFios2.prx"
    COMMENT "Copiando assets del PKG"
    VERBATIM
)

add_custom_command(
    OUTPUT "${PS4_GP4}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/create-gp4" -out "${PS4_GP4}" --content-id=${DCM_CONTENT_ID}
            --files "eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png sce_module/libSceFios2.prx sce_module/libc.prx"
    WORKING_DIRECTORY "${PS4_PKGROOT}"
    DEPENDS "${PS4_EBOOT}" "${PS4_SFO}" "${PS4_STAGED_ICON}" "${PS4_STAGED_RIGHT}" "${PS4_STAGED_LIBC}" "${PS4_STAGED_FIOS}"
    COMMENT "Generando pkg.gp4"
    VERBATIM
)

add_custom_command(
    OUTPUT "${PS4_PKG}"
    COMMAND "${PS4_TOOLCHAIN_BIN}/PkgTool.Core" pkg_build pkg.gp4 .
    WORKING_DIRECTORY "${PS4_PKGROOT}"
    DEPENDS "${PS4_GP4}"
    COMMENT "Construyendo PKG para PS4"
    VERBATIM
)

add_custom_target(pkg ALL DEPENDS "${PS4_PKG}" "${PS4_EBOOT}" "${PS4_OELF}")
