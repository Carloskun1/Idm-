#include <SDL2/SDL.h>
#include <cstdio>
#include <string>
#include <vector>

#include "app.h"
#include "config/config.h"
#include "core/diagnostics.h"
#include "core/platform.h"
#include "engine/download_engine.h"
#include "input.h"
#include "log.h"

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::string data = dcm::dataDir();
    if (!dcm::ensureDir(data)) {
        dcmLog("No se pudo crear el directorio de datos: %s", data.c_str());
        return 1;
    }
    std::string logPath = dcm::joinPath(data, "dcm1dm.log");
    dcmLogInit(logPath);
    dcmLog("DCM 1DM+ v0.90 - Fases 7-9 (CI, diagnostico PS4 y optimizacion) - creditos: DCM");

    std::string configPath = dcm::joinPath(data, "config.json");
    Config cfg;
    if (dcm::fileExists(configPath)) {
        std::string cerr;
        if (!configLoad(configPath, cfg, cerr))
            dcmLog("Aviso: no se pudo leer %s (%s); usando valores por defecto",
                   configPath.c_str(), cerr.c_str());
    }
    if (cfg.downloadDir.empty())
        cfg.downloadDir = dcm::defaultDownloadDir();
    dcm::ensureDir(cfg.downloadDir);

    std::string dbPath = dcm::joinPath(data, "dcm1dm.db");
    DownloadEngine engine;
    std::string eerr;
    if (!engine.init(dbPath, cfg, eerr)) {
        dcmLog("No se pudo iniciar el motor de descargas: %s", eerr.c_str());
        return 1;
    }
    dcmLog("Motor iniciado: BD %s, descargas %s", dbPath.c_str(), cfg.downloadDir.c_str());

    std::vector<dcm::DiagItem> diag = dcm::runSystemDiagnostics(data, cfg.downloadDir, logPath, dbPath);
    for (const auto& item : diag)
        dcmLog("DIAG %s: %s (%s)", item.ok ? "OK" : "FALLO", item.name.c_str(), item.detail.c_str());
    dcmLog("Autodiagnostico: %s", dcm::diagnosticsSummary(diag).c_str());

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) != 0) {
        dcmLog("SDL_Init fallo: %s", SDL_GetError());
        engine.shutdown();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow("DCM 1DM+", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                          APP_WIDTH, APP_HEIGHT, 0);
    if (window == nullptr) {
        dcmLog("SDL_CreateWindow fallo: %s", SDL_GetError());
        SDL_Quit();
        engine.shutdown();
        return 1;
    }

    SDL_Surface* surface = SDL_GetWindowSurface(window);
    SDL_Renderer* renderer = surface != nullptr ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    if (renderer == nullptr) {
        dcmLog("No se pudo crear el render por software: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        engine.shutdown();
        return 1;
    }

    dcmLog("Video SDL2 listo: %dx%d", APP_WIDTH, APP_HEIGHT);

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
