#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <vector>

#include "browser/html_parser.h"
#include "config/config.h"
#include "engine/download_engine.h"
#include "files/file_manager.h"
#include "input.h"

constexpr int APP_WIDTH = 1920;
constexpr int APP_HEIGHT = 1080;
constexpr int kSettingsRows = 9;

enum class Section {
    Home = 0,
    Active,
    Pending,
    Completed,
    Browser,
    AddLink,
    Files,
    History,
    Torrents,
    Settings,
    COUNT
};

enum ConfirmKind {
    CONFIRM_NONE = 0,
    CONFIRM_CANCEL_DOWNLOAD,
    CONFIRM_DELETE_FILE,
    CONFIRM_REMOVE_RECORD,
    CONFIRM_CLEAR_HISTORY
};

enum KeyboardMode {
    KB_ADD_URL = 0,
    KB_BROWSER_URL,
    KB_DOWNLOAD_DIR
};

struct AppState {
    bool running = true;
    uint32_t frame = 0;
    float fps = 0.0f;
    float fpsAccumMs = 0.0f;
    uint32_t fpsFrames = 0;

    DownloadEngine* engine = nullptr;
    Config* cfg = nullptr;
    std::string configPath;
    std::string diagSummary;
    bool diagOk = true;

    Section section = Section::Home;
    int selected = 0;
    int scroll = 0;

    int navHeldButton = -1;
    uint64_t navNextMs = 0;

    std::vector<DownloadView> downloads;
    std::vector<HistoryRecord> history;
    uint64_t lastDownloadRefreshMs = 0;
    uint64_t lastHistoryRefreshMs = 0;

    std::string status;
    bool statusOk = true;
    uint64_t statusUntil = 0;

    bool confirmOpen = false;
    ConfirmKind confirmKind = CONFIRM_NONE;
    std::string confirmTitle;
    std::string confirmText;
    int64_t confirmId = -1;
    std::string confirmPath;

    bool keyboardOpen = false;
    KeyboardMode keyboardMode = KB_ADD_URL;
    std::string keyboardTitle;
    std::string keyboardText;
    int keyboardRow = 1;
    int keyboardCol = 0;

    std::string browserUrl;
    std::string browserTitle;
    std::string browserFinalUrl;
    std::string browserError;
    std::vector<dcm::LinkItem> browserLinks;
    bool browserLoaded = false;

    std::vector<std::string> fileRoots;
    bool filesAtRoots = true;
    std::string filesDir;
    std::vector<dcm::FileEntry> fileEntries;
    int fileOpMode = 0; // 0 normal, 1 copiar, 2 mover (eligiendo destino)
    std::string fileClipPath;
    std::string fileClipName;

    int settingsRow = 0;
};

void appInit(AppState& app);
void appUpdate(AppState& app, const InputState& input, uint32_t dtMs);
void appRender(const AppState& app, const InputState& input, SDL_Renderer* renderer);
