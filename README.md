# DCM 1DM+ (PlayStation 4)

Port/adaptacion homebrew de 1DM+ para PlayStation 4.
Desarrollador y creditos: **DCM**.

Estado actual: **Fases 7, 8 y 9** - CI con artefacto PKG, diagnostico para PS4 y correcciones/optimizacion (version 0.93: base de datos SQLite operativa en PS4 sin `lstat`/`readlink`, y version 0.92: arranque seguro, carga de modulos del sistema y respaldo `/temp0`).

Reconstruccion propia en C/C++ basada en la funcionalidad documentada del APK de referencia. No incluye codigo, parches ni recursos graficos del APK MOD original.

## Funcionalidades

- Motor de descargas HTTP/HTTPS: descarga segmentada (hasta 32 partes, `Range`), reanudacion con `.part`, cola con limite de descargas concurrentes, pausa/cancelar/reintentos con espera progresiva, limite de velocidad, redirecciones, chunked, TLS con CA opcional.
- Persistencia en SQLite en modo WAL (`dcm1dm.db`): descargas, segmentos e historial; recuperacion al reiniciar.
- Grabber HTML: extrae titulo, enlaces, imagenes, video/audio y URLs de una pagina.
- Navegador integrado sin JavaScript: carga paginas, muestra texto y enlaces, permite descargar enlaces encontrados.
- Administrador de archivos: navegar raices (PS4 `/data`, `/data/DCM1DM`, `Downloads`, USB `/mnt/usb*`), crear carpeta, copiar, mover, borrar, subir de carpeta y ver espacio libre.
- UI SDL2 1920x1080 con tema DCM y control DualShock 4, 10 secciones: Inicio, Activas, Pendientes, Completadas, Navegador, Anadir enlace, Archivos, Historial, Torrents y Configuracion (teclado en pantalla ASCII, dialogos de confirmacion).
- Diagnostico (Fase 8): registro persistente en `/data/DCM1DM/dcm1dm.log` (la sesion anterior se conserva como `dcm1dm.log.prev`) y autodiagnostico al arrancar (directorio de datos, carpeta de descargas, base de datos, registro y espacio libre); el resultado se muestra en Inicio como `AUTODIAGNOSTICO: 5/5 OK`.
- Torrents: seccion informativa; libtorrent-rasterbar sigue sin portar.

## Estructura

```
CMakeLists.txt              Proyecto CMake + empaquetado (eboot.bin, param.sfo, gp4, PKG)
cmake/ps4-toolchain.cmake   Toolchain CMake para OpenOrbis PS4 (clang/lld 18)
src/main.cpp                Arranque SDL2, log persistente, autodiagnostico y bucle principal
src/app.*                   UI de 10 secciones
src/input.*                 Entrada DualShock 4 via SDL2 Joystick
src/gfx.*, src/font5x7.h    Dibujo por software (rectangulos, fuente 5x7)
src/log.h                   Registro con marca de tiempo a consola y archivo (rotacion .prev)
src/core/                   Plataforma (rutas PS4/host, tiempo, archivos), URLs y diagnostico
src/config/                 Configuracion JSON (config.json)
src/http/                   Cliente HTTP/HTTPS: backend host (sockets+OpenSSL) y PS4 (libSceHttp/libSceSsl)
src/engine/                 Almacen SQLite y motor de descargas
src/browser/                Parser HTML y grabber de paginas
src/files/                  Administrador de archivos
third_party/sqlite/         SQLite vendorizado
assets/ps4/                 icon0.png propio, right.sprx y modulos stub
tests/                      Servidor local HTTP/HTTPS y pruebas host del motor
scripts/build.sh            Configura CMake, compila y empaqueta el PKG
scripts/test_engine.sh      Compila y ejecuta las pruebas host del motor
scripts/setup_toolchain.sh  Prepara OpenOrbis, clang/lld 18, CMake y OpenSSL 1.1
.github/workflows/build.yml CI: tests host + compilacion PS4 + artefactos y logs
```

## Preparar herramientas (una sola vez)

```bash
./scripts/setup_toolchain.sh
```

## Probar en host

```bash
./scripts/test_engine.sh
```

Genera un certificado TLS autofirmado, arranca `tests/test_server.py` y ejecuta `tests/engine_tests.cpp`: configuracion, URLs, parser/grabber, descargas simples y segmentadas, pausa/reanudacion inmediata y tras detencion, reinicio del motor, cola, limite de velocidad, errores HTTP, redirecciones, chunked, TLS, archivos, log persistente y autodiagnostico.

## Compilar PKG

```bash
./scripts/build.sh
```

Salidas:

- `dist/DCM1DM-Fase9.pkg` - PKG instalable (Content ID `IV0000-DCMX00001_00-DCM1DMPLUS000000`, TITLE_ID `DCMX00001`, version SFO 01.00)
- `build/pkg/eboot.bin` - ejecutable PS4 (FSELF)
- `build/dcm1dm.elf` - ELF enlazado con `link.x`

## Integracion continua (Fase 7)

`.github/workflows/build.yml` se ejecuta en push, pull request y manualmente (`workflow_dispatch`):

- Job `tests`: instala `g++`, `curl`, `openssl`, `python3`, ejecuta `./scripts/test_engine.sh` y publica `test-engine.log` aunque falle.
- Job `build`: instala compilador/CMake, cachea la toolchain en `.ci-ps4`, ejecuta `./scripts/setup_toolchain.sh` y `./scripts/build.sh`, verifica la cabecera del PKG (`7f 43 4e 54`), la existencia de `eboot.bin`, `dcm1dm.elf` y `param.sfo`, y genera `SHA256SUMS.txt`.
- Artefactos: `DCM1DM-Fase9` (PKG, `eboot.bin`, ELF, `param.sfo`, `SHA256SUMS.txt`) y `DCM1DM-Fase9-build-logs` / `DCM1DM-Fase9-tests-log` (registros de compilacion y tests).

## Probar en PS4 (Fase 8)

No se ha podido ejecutar en una consola fisica desde este entorno; este es el procedimiento:

1. Consola con GoldHEN/HEN y homebrew habilitado.
2. Copiar `dist/DCM1DM-Fase9.pkg` por USB e instalarlo desde el instalador de paquetes del HEN.
3. Abrir **DCM 1DM+**: debe mostrarse la UI a 1920x1080 y en Inicio `AUTODIAGNOSTICO: 5/5 OK`.
4. Si algo falla, recuperar `/data/DCM1DM/dcm1dm.log` (o `/temp0/DCM1DM/dcm1dm.log` si `/data` no se pudo escribir) y su `.prev`: en la UI, seccion Archivos, entrar en `/data/DCM1DM`, seleccionar el archivo, opcion copiar y destino en la raiz USB (`/mnt/usb0`). El registro contiene cada etapa de arranque (datos, motor, autodiagnostico, SDL2, entrada) y los errores de descarga. Si el arranque falla antes de la UI, la app muestra una pantalla de error con el detalle y las opciones Reintentar (X) o Salir (O) en lugar de cerrarse.

Controles: D-pad/cruceta navega, X selecciona/confirma, O vuelve/cancela, cuadrado abre opciones de descarga, triangulo abre el teclado, L1/R1 cambian de seccion. En Configuracion los cambios se guardan al momento en `/data/DCM1DM/config.json`.

Lista de comprobacion en consola: arranque y autodiagnostico; video 1080p y mando DS4; Anadir enlace con descarga simple y segmentada; pausa, reanudacion y cancelacion; limite de velocidad; Navegador y grabber; Archivos (crear, copiar a USB, borrar); Configuracion; HTTPS con certificado valido; reinicio con descarga pendiente y reanudacion.

## Datos y limites

- Datos en `/data/DCM1DM` (`config.json`, `dcm1dm.db`, `dcm1dm.log`, descargas por defecto).
- El backend HTTP de PS4 usa libSceHttp/libSceSsl; compila y enlaza, pero no se ha ejecutado en consola fisica.
- El navegador no ejecuta JavaScript.
- Orbis no mantiene descargas de fondo fiables con la app cerrada; el planificador solo actua con la app abierta.
- Torrents no disponible (libtorrent-rasterbar sin portar).
- La compilacion cruzada, el empaquetado y las pruebas host se verifican con `./scripts/build.sh` y `./scripts/test_engine.sh`; la ejecucion real en PS4 y la UI en pantalla fisica siguen pendientes de las pruebas de la Fase 8.

## Correcciones Fase 9

- Pausa visible de inmediato (estado `Paused` en la vista sin esperar al hilo de descarga) y reanudacion inmediata; las tareas terminadas se eliminan del mapa de tareas bajo el mismo mutex, evitando condiciones de carrera al reanudar o relanzar el mismo ID.
- SQLite con `journal_mode=WAL`, `synchronous=NORMAL` y `busy_timeout=5000` para reducir bloqueos entre la UI y el motor. En PS4 (`__ORBIS__`) se usa `journal_mode=DELETE` y `temp_store=MEMORY`, y se omite `lstat`/`readlink` en el VFS de SQLite porque la libc de Orbis los implementa como stubs `ENOSYS` (causaban `unable to open database file`).
- El scheduler ya no retiene el mutex mientras escribe el progreso en SQLite (se persiste fuera del bloqueo cada segundo).
- Registro persistente con rotacion y autodiagnostico al arrancar; pruebas nuevas del log, del autodiagnostico y de la pausa/reanudacion inmediata.
