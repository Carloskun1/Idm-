#include <SDL2/SDL.h>
#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "app.h"
#include "config/config.h"
#include "core/diagnostics.h"
#include "core/platform.h"
#include "engine/download_engine.h"
#include "gfx.h"
#include "input.h"
#include "log.h"

namespace {

enum class ErrorAction { Retry, Exit };

void wrapText(const std::string& text, size_t maxChars, std::vector<std::string>& out)
{
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        std::string line = end == std::string::npos ? text.substr(pos) : text.substr(pos, end - pos);
        while (line.size() > maxChars) {
            size_t cut = line.rfind(' ', maxChars);
            if (cut == std::string::npos || cut < maxChars / 2)
                cut = maxChars;
            out.push_back(line.substr(0, cut));
            line = line.substr(cut);
            while (!line.empty() && line[0] == ' ')
                line.erase(0, 1);
        }
        out.push_back(line);
        if (end == std::string::npos)
            break;
        pos = end + 1;
    }
}

void drawErrorScreen(SDL_Renderer* renderer, const std::string& title, const std::string& detail,
                     bool allowRetry)
{
    const gfx::Color bg = gfx::rgb(0x05070D);
    const gfx::Color panel = gfx::rgb(0x0B1120);
    const gfx::Color border = gfx::rgb(0x1E2A44);
    const gfx::Color accent = gfx::rgb(0x00A8FF);
    const gfx::Color white = gfx::rgb(0xE8F0FF);
    const gfx::Color muted = gfx::rgb(0x7A8AA8);
    const gfx::Color red = gfx::rgb(0xFF4D5E);

    gfx::fillRect(renderer, 0, 0, APP_WIDTH, APP_HEIGHT, bg);
    gfx::fillRect(renderer, 0, 0, APP_WIDTH, 104, panel);
    gfx::fillRect(renderer, 0, 101, APP_WIDTH, 3, accent);
    gfx::drawText(renderer, "DCM 1DM+", 48, 30, 5, white);
    const char* tag = "ERROR DE ARRANQUE";
    gfx::drawText(renderer, tag, APP_WIDTH - 48 - gfx::textWidth(tag, 3), 40, 3, red);

    int y = 220;
    gfx::fillRect(renderer, 112, y - 44, APP_WIDTH - 224, 2, border);
    gfx::drawText(renderer, title.c_str(), 112, y, 4, white);
    y += 120;

    std::vector<std::string> lines;
    wrapText(detail, 92, lines);
    for (const std::string& line : lines) {
        if (y > 860)
            break;
        gfx::drawText(renderer, line.c_str(), 112, y, 2, white);
        y += 44;
    }

    gfx::fillRect(renderer, 112, 928, APP_WIDTH - 224, 2, border);
    const char* hint = allowRetry ? "CROSS / ENTER: reintentar    CIRCLE / ESC: salir"
                                  : "CIRCLE / ESC: salir";
    gfx::drawText(renderer, hint, 112, 966, 2, muted);
    gfx::drawText(renderer, "Desarrollador y creditos: DCM", 112, 1010, 2, accent);
}

ErrorAction showStartupError(SDL_Window* window, SDL_Renderer* renderer, const std::string& title,
                             const std::string& detail, bool allowRetry)
{
    drawErrorScreen(renderer, title, detail, allowRetry);
    SDL_UpdateWindowSurface(window);
    for (;;) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT)
                return ErrorAction::Exit;
            if (ev.type == SDL_KEYDOWN) {
                SDL_Keycode key = ev.key.keysym.sym;
                if (allowRetry && (key == SDLK_RETURN || key == SDLK_SPACE || key == SDLK_KP_ENTER))
                    return ErrorAction::Retry;
                if (key == SDLK_ESCAPE)
                    return ErrorAction::Exit;
            }
            if (ev.type == SDL_JOYBUTTONDOWN) {
                int btn = ev.jbutton.button;
                if (allowRetry && btn == PAD_CROSS)
                    return ErrorAction::Retry;
                if (btn == PAD_CIRCLE || btn == PAD_OPTIONS)
                    return ErrorAction::Exit;
            }
        }
        SDL_Delay(16);
    }
}

int runApp()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::string dataErr;
    std::string data = dcm::pickWritableDir(dcm::dataDir(), dcm::fallbackDataDir(), dataErr);
    if (data.empty()) {
        data = dcm::dataDir();
    }
    std::string logPath = dcm::joinPath(data, "dcm1dm.log");
    dcmLogInit(logPath);
    dcmLog("DCM 1DM+ v0.92 - inicio seguro PS4 (modulos SDL2, respaldo /temp0) - creditos: DCM");
    if (!dataErr.empty())
        dcmLog("Aviso directorio de datos: %s", dataErr.c_str());
    dcmLog("Directorio de datos: %s", data.c_str());

    std::string configPath = dcm::joinPath(data, "config.json");
    Config cfg;
    if (dcm::fileExists(configPath)) {
        std::string cerr;
        if (!configLoad(configPath, cfg, cerr))
            dcmLog("Aviso: no se pudo leer %s (%s); usando valores por defecto",
                   configPath.c_str(), cerr.c_str());
    }
    if (cfg.downloadDir.empty())
        cfg.downloadDir = dcm::joinPath(data, "Downloads");
    if (!dcm::dirWritable(cfg.downloadDir)) {
        std::string alt = dcm::joinPath(data, "Downloads");
        if (cfg.downloadDir != alt && dcm::dirWritable(alt)) {
            dcmLog("Aviso: carpeta de descargas no escribible (%s); usando %s",
                   cfg.downloadDir.c_str(), alt.c_str());
            cfg.downloadDir = alt;
        }
    }

    std::string modErr;
    bool modulesOk = dcm::prepareVideoSubsystem(modErr);
    if (!modulesOk)
        dcmLog("Aviso: carga de modulos de video/entrada: %s", modErr.c_str());
    else
        dcmLog("Modulos PS4 de video/entrada cargados");

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        dcmLog("SDL_Init(VIDEO) fallo: %s", SDL_GetError());
        dcmLogClose();
        return 0;
    }
    bool joystickReady = false;
    if (modulesOk) {
        if (SDL_InitSubSystem(SDL_INIT_JOYSTICK) != 0) {
            dcmLog("Aviso: joystick SDL no disponible: %s", SDL_GetError());
            SDL_ClearError();
        } else {
            joystickReady = true;
        }
    } else {
        dcmLog("Aviso: se omite la entrada de mando porque faltan modulos del sistema");
    }
    dcmLog("Subsistemas SDL: video=OK mando=%s", joystickReady ? "OK" : "no");

    SDL_Window* window = SDL_CreateWindow("DCM 1DM+", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                          APP_WIDTH, APP_HEIGHT, 0);
    if (window == nullptr) {
        dcmLog("SDL_CreateWindow fallo: %s", SDL_GetError());
        SDL_Quit();
        dcmLogClose();
        return 0;
    }

    SDL_Surface* surface = SDL_GetWindowSurface(window);
    SDL_Renderer* renderer = surface != nullptr ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    if (renderer == nullptr) {
        dcmLog("No se pudo crear el render por software: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        dcmLogClose();
        return 0;
    }
    dcmLog("Video SDL2 listo: %dx%d", APP_WIDTH, APP_HEIGHT);

    std::string dbPath = dcm::joinPath(data, "dcm1dm.db");
    DownloadEngine engine;
    std::string eerr;
    while (!engine.init(dbPath, cfg, eerr)) {
        dcmLog("No se pudo iniciar el motor de descargas: %s", eerr.c_str());
        std::string detail = eerr;
        detail += "\n\nDatos: " + data;
        detail += "\nBD: " + dbPath;
        detail += "\nDescargas: " + cfg.downloadDir;
        detail += "\nRegistro: " + logPath;
        ErrorAction act = showStartupError(window, renderer, "No se pudo iniciar el motor de descargas",
                                           detail, true);
        if (act != ErrorAction::Retry) {
            SDL_DestroyRenderer(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
            dcmLog("DCM 1DM+ cerrado en pantalla de error");
            dcmLogClose();
            return 0;
        }
        dcmLog("Reintentando inicio del motor de descargas...");
        eerr.clear();
    }
    dcmLog("Motor iniciado: BD %s, descargas %s", dbPath.c_str(), cfg.downloadDir.c_str());

    std::vector<dcm::DiagItem> diag = dcm::runSystemDiagnostics(data, cfg.downloadDir, logPath, dbPath);
    for (const auto& item : diag)
        dcmLog("DIAG %s: %s (%s)", item.ok ? "OK" : "FALLO", item.name.c_str(), item.detail.c_str());
    dcmLog("Autodiagnostico: %s", dcm::diagnosticsSummary(diag).c_str());

    InputState input;
    inputInit(input);

    AppState app;
    app.engine = &engine;
    app.cfg = &cfg;
    app.configPath = configPath;
    app.diagSummary = dcm::diagnosticsSummary(diag);
    app.diagOk = dcm::diagnosticsPassed(diag) == static_cast<int>(diag.size());
    appInit(app);

    Uint32 lastTicks = SDL_GetTicks();
    while (app.running) {
        Uint32 frameStart = SDL_GetTicks();
        Uint32 dtMs = frameStart - lastTicks;
        lastTicks = frameStart;
        if (dtMs > 100)
            dtMs = 100;

        if (!inputPump(input))
            app.running = false;

        appUpdate(app, input, dtMs);
        appRender(app, input, renderer);

        if (SDL_UpdateWindowSurface(window) != 0) {
            dcmLog("SDL_UpdateWindowSurface fallo: %s", SDL_GetError());
            break;
        }

        Uint32 elapsed = SDL_GetTicks() - frameStart;
        if (elapsed < 16)
            SDL_Delay(16 - elapsed);
    }

    inputShutdown(input);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    engine.shutdown();
    dcmLog("DCM 1DM+ cerrado tras %u cuadros", app.frame);
    dcmLogClose();
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;
    try {
        return runApp();
    } catch (const std::exception& e) {
        dcmLog("Excepcion no controlada: %s", e.what());
    } catch (...) {
        dcmLog("Excepcion desconocida no controlada");
    }
    dcmLogClose();
    return 0;
}
