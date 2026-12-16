#include "app.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "browser/page_grabber.h"
#include "core/platform.h"
#include "core/url.h"
#include "files/file_manager.h"
#include "gfx.h"

namespace {

constexpr gfx::Color kBg = gfx::rgb(0x05070D);
constexpr gfx::Color kPanel = gfx::rgb(0x0B1120);
constexpr gfx::Color kPanel2 = gfx::rgb(0x111A2E);
constexpr gfx::Color kBorder = gfx::rgb(0x1E2A44);
constexpr gfx::Color kBlue = gfx::rgb(0x00A8FF);
constexpr gfx::Color kViolet = gfx::rgb(0x9B59FF);
constexpr gfx::Color kWhite = gfx::rgb(0xE8F0FF);
constexpr gfx::Color kMuted = gfx::rgb(0x7A8AA8);
constexpr gfx::Color kGreen = gfx::rgb(0x2ED573);
constexpr gfx::Color kRed = gfx::rgb(0xFF4D5E);
constexpr gfx::Color kYellow = gfx::rgb(0xFFC542);

constexpr int kHeaderH = 96;
constexpr int kSidebarW = 360;
constexpr int kContentX = 392;
constexpr int kContentW = 1488;
constexpr int kListY = 220;
constexpr int kRowH = 104;
constexpr int kVisibleRows = 7;
constexpr int kFooterY = 1006;
constexpr int kFooterH = 74;

const char* kKeyRows[5] = {
    "1234567890",
    "qwertyuiop",
    "asdfghjkl-",
    "zxcvbnm._",
    ":/?&=%#@+~,"
};
const char* kKeySpecial[5] = { "ESPACIO", "BORRAR", "LIMPIAR", "OK", "CANCEL" };

const char* kSectionNames[static_cast<int>(Section::COUNT)] = {
    "INICIO", "ACTIVAS", "PENDIENTES", "COMPLETADAS", "NAVEGADOR",
    "ANADIR ENLACE", "ARCHIVOS", "HISTORIAL", "TORRENTS", "CONFIGURACION"
};

int keyRowCount(int row)
{
    if (row < 5)
        return static_cast<int>(std::strlen(kKeyRows[row]));
    return 5;
}

int clampInt(int v, int lo, int hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

std::string clipText(const std::string& s, int maxPx, int scale)
{
    if (scale <= 0)
        scale = 1;
    int charW = 6 * scale;
    int maxChars = maxPx / charW;
    if (maxChars < 1)
        return "";
    if (static_cast<int>(s.size()) <= maxChars)
        return s;
    if (maxChars <= 3)
        return s.substr(0, static_cast<size_t>(maxChars));
    return s.substr(0, static_cast<size_t>(maxChars - 3)) + "...";
}

std::string trimStr(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        b--;
    return s.substr(a, b - a);
}

std::string formatSpeed(double bps)
{
    char buf[64];
    if (bps < 1024.0)
        std::snprintf(buf, sizeof(buf), "%.0f B/s", bps);
    else if (bps < 1024.0 * 1024.0)
        std::snprintf(buf, sizeof(buf), "%.1f KB/s", bps / 1024.0);
    else
        std::snprintf(buf, sizeof(buf), "%.2f MB/s", bps / (1024.0 * 1024.0));
    return std::string(buf);
}

const char* statusLabel(DownloadStatus st)
{
    switch (st) {
    case DownloadStatus::Queued: return "EN COLA";
    case DownloadStatus::Active: return "ACTIVA";
    case DownloadStatus::Paused: return "PAUSADA";
    case DownloadStatus::Completed: return "COMPLETADA";
    case DownloadStatus::Error: return "ERROR";
    case DownloadStatus::Canceled: return "CANCELADA";
    }
    return "?";
}

void setStatus(AppState& app, const std::string& msg, bool ok, uint64_t durationMs = 4000)
{
    app.status = msg;
    app.statusOk = ok;
    app.statusUntil = dcm::monotonicMs() + durationMs;
}

void refreshDownloads(AppState& app)
{
    if (app.engine != nullptr)
        app.downloads = app.engine->snapshot();
    else
        app.downloads.clear();
    app.lastDownloadRefreshMs = dcm::monotonicMs();
}

void refreshHistory(AppState& app)
{
    if (app.engine != nullptr)
        app.history = app.engine->history();
    else
        app.history.clear();
    app.lastHistoryRefreshMs = dcm::monotonicMs();
}

bool repeatPulse(AppState& app, const InputState& input, int btn, uint64_t nowMs)
{
    if (input.pressed[btn]) {
        app.navHeldButton = btn;
        app.navNextMs = nowMs + 400;
        return true;
    }
    if (input.down[btn] && app.navHeldButton == btn && nowMs >= app.navNextMs) {
        app.navNextMs = nowMs + 110;
        return true;
    }
    if (!input.down[btn] && app.navHeldButton == btn)
        app.navHeldButton = -1;
    return false;
}

void clampList(AppState& app, int count, int visibleRows)
{
    if (count <= 0) {
        app.selected = 0;
        app.scroll = 0;
        return;
    }
    if (app.selected < 0)
        app.selected = 0;
    if (app.selected >= count)
        app.selected = count - 1;
    if (app.scroll > app.selected)
        app.scroll = app.selected;
    if (app.selected >= app.scroll + visibleRows)
        app.scroll = app.selected - visibleRows + 1;
    if (app.scroll < 0)
        app.scroll = 0;
}

void moveSelection(AppState& app, int delta, int count, int visibleRows)
{
    if (count <= 0) {
        app.selected = 0;
        app.scroll = 0;
        return;
    }
    app.selected += delta;
    if (app.selected < 0)
        app.selected = count - 1;
    if (app.selected >= count)
        app.selected = 0;
    clampList(app, count, visibleRows);
}

std::vector<DownloadView> collectByStatus(const AppState& app, const std::vector<DownloadStatus>& wanted)
{
    std::vector<DownloadView> out;
    for (auto& v : app.downloads) {
        for (DownloadStatus st : wanted) {
            if (v.status == st) {
                out.push_back(v);
                break;
            }
        }
    }
    return out;
}

bool isInList(const std::vector<std::string>& list, const std::string& value)
{
    return std::find(list.begin(), list.end(), value) != list.end();
}

void refreshFiles(AppState& app)
{
    if (app.filesAtRoots) {
        app.fileRoots = dcm::storageRoots();
        clampList(app, static_cast<int>(app.fileRoots.size()), 7);
        return;
    }
    std::string err;
    app.fileEntries = dcm::listDirectory(app.filesDir, err);
    if (!err.empty())
        setStatus(app, err, false);
    clampList(app, static_cast<int>(app.fileEntries.size()), 7);
}

void enterSection(AppState& app, Section s)
{
    app.section = s;
    app.selected = 0;
    app.scroll = 0;
    app.navHeldButton = -1;
    if (s == Section::Files) {
        app.filesAtRoots = true;
        app.fileOpMode = 0;
        app.fileClipPath.clear();
        app.fileClipName.clear();
        refreshFiles(app);
    } else if (s == Section::History) {
        refreshHistory(app);
    } else if (s == Section::Home) {
        refreshDownloads(app);
    } else if (s == Section::Settings) {
        app.settingsRow = 0;
    }
}

bool applyConfig(AppState& app, bool showOk)
{
    if (app.engine == nullptr || app.cfg == nullptr)
        return false;
    app.cfg->clamp();
    app.engine->updateConfig(*app.cfg);
    std::string err;
    if (!configSave(app.configPath, *app.cfg, err)) {
        setStatus(app, "Error guardando config: " + err, false, 5000);
        return false;
    }
    if (showOk)
        setStatus(app, "Configuracion aplicada y guardada", true, 2500);
    return true;
}

int64_t startDownloadUrl(AppState& app, const std::string& url)
{
    if (app.engine == nullptr) {
        setStatus(app, "Motor no iniciado", false);
        return -1;
    }
    DownloadRequest req;
    req.url = url;
    req.connections = 0;
    req.speedLimitKBps = -1;
    std::string err;
    int64_t id = app.engine->addDownload(req, err);
    if (id < 0) {
        setStatus(app, "Error: " + err, false, 5000);
        return -1;
    }
    DownloadView v;
    if (app.engine->getView(id, v))
        setStatus(app, "Descarga anadida: " + v.fileName, true, 4000);
    else
        setStatus(app, "Descarga anadida", true, 3000);
    refreshDownloads(app);
    return id;
}

void loadBrowserPage(AppState& app)
{
    if (app.cfg == nullptr)
        return;
    std::string url = trimStr(app.browserUrl);
    app.browserUrl = url;
    if (url.empty()) {
        setStatus(app, "Escribe una URL primero", false);
        return;
    }
    dcm::GrabResult r = dcm::grabPage(*app.cfg, url);
    app.browserLoaded = r.ok;
    app.browserError = r.error;
    app.browserTitle = r.title;
    app.browserFinalUrl = r.finalUrl;
    app.browserLinks = r.links;
    app.selected = 0;
    app.scroll = 0;
    if (r.ok) {
        if (!r.finalUrl.empty())
            app.browserUrl = r.finalUrl;
        setStatus(app, "Pagina cargada: " + std::to_string(r.links.size()) + " enlaces", true, 4000);
    } else {
        setStatus(app, "Error: " + r.error, false, 5000);
    }
}

void openConfirm(AppState& app, ConfirmKind kind, const std::string& title, const std::string& text,
                 int64_t id, const std::string& path)
{
    app.confirmOpen = true;
    app.confirmKind = kind;
    app.confirmTitle = title;
    app.confirmText = text;
    app.confirmId = id;
    app.confirmPath = path;
}

void openKeyboard(AppState& app, KeyboardMode mode, const std::string& title, const std::string& initial)
{
    app.keyboardOpen = true;
    app.keyboardMode = mode;
    app.keyboardTitle = title;
    app.keyboardText = initial;
    app.keyboardRow = 1;
    app.keyboardCol = 0;
}

void confirmKeyboard(AppState& app)
{
    std::string text = trimStr(app.keyboardText);
    KeyboardMode mode = app.keyboardMode;
    app.keyboardOpen = false;
    if (mode == KB_ADD_URL) {
        if (text.empty()) {
            setStatus(app, "URL vacia", false);
            return;
        }
        startDownloadUrl(app, text);
    } else if (mode == KB_BROWSER_URL) {
        app.browserUrl = text;
        if (text.empty())
            setStatus(app, "URL vacia", false);
        else
            loadBrowserPage(app);
    } else if (mode == KB_DOWNLOAD_DIR) {
        if (text.empty()) {
            setStatus(app, "Carpeta vacia: no se cambio", false);
            return;
        }
        if (app.cfg != nullptr) {
            app.cfg->downloadDir = text;
            if (applyConfig(app, false))
                setStatus(app, "Carpeta destino: " + text, true, 3500);
        }
    }
}

void adjustSettingValue(Config& c, int row, int dir)
{
    switch (row) {
    case 0: c.maxConcurrent = clampInt(c.maxConcurrent + dir, 1, 30); break;
    case 1: c.segmentsPerDownload = clampInt(c.segmentsPerDownload + dir, 1, 32); break;
    case 2:
        if (c.speedLimitKBps == 0 && dir > 0)
            c.speedLimitKBps = 64;
        else
            c.speedLimitKBps = clampInt(c.speedLimitKBps + dir * 64, 0, 100000);
        break;
    case 3: c.maxRetries = clampInt(c.maxRetries + dir, 0, 10); break;
    case 4: c.timeoutSeconds = clampInt(c.timeoutSeconds + dir * 5, 5, 120); break;
    case 5: c.resumeOnStart = !c.resumeOnStart; break;
    case 6: c.tlsVerify = !c.tlsVerify; break;
    default: break;
    }
    c.clamp();
}

} // namespace

namespace {

void handleConfirmInput(AppState& app, const InputState& input)
{
    if (input.pressed[PAD_CIRCLE] || input.pressed[PAD_SQUARE]) {
        app.confirmOpen = false;
        app.confirmKind = CONFIRM_NONE;
        setStatus(app, "Accion cancelada", true, 2000);
        return;
    }
    if (!input.pressed[PAD_CROSS])
        return;
    ConfirmKind kind = app.confirmKind;
    int64_t id = app.confirmId;
    std::string path = app.confirmPath;
    app.confirmOpen = false;
    app.confirmKind = CONFIRM_NONE;
    std::string err;
    bool ok = true;
    if (kind == CONFIRM_CANCEL_DOWNLOAD) {
        ok = app.engine != nullptr && app.engine->cancel(id, err);
        if (ok)
            setStatus(app, "Descarga cancelada", true);
        else
            setStatus(app, "Error: " + err, false);
        refreshDownloads(app);
    } else if (kind == CONFIRM_DELETE_FILE) {
        ok = dcm::deletePath(path, err);
        if (ok)
            setStatus(app, "Borrado: " + dcm::baseName(path), true);
        else
            setStatus(app, "Error: " + err, false);
        refreshFiles(app);
    } else if (kind == CONFIRM_REMOVE_RECORD) {
        ok = app.engine != nullptr && app.engine->removeRecord(id, false, err);
        if (ok)
            setStatus(app, "Registro eliminado (archivo conservado)", true);
        else
            setStatus(app, "Error: " + err, false);
        refreshDownloads(app);
    } else if (kind == CONFIRM_CLEAR_HISTORY) {
        ok = app.engine != nullptr && app.engine->clearHistory(err);
        if (ok)
            setStatus(app, "Historial borrado", true);
        else
            setStatus(app, "Error: " + err, false);
        refreshHistory(app);
    }
}

void backspaceKeyboard(AppState& app)
{
    if (!app.keyboardText.empty())
        app.keyboardText.pop_back();
}

void handleKeyboardInput(AppState& app, const InputState& input, uint64_t now)
{
    bool up = repeatPulse(app, input, PAD_UP, now);
    bool down = repeatPulse(app, input, PAD_DOWN, now);
    constexpr int kKbRows = 6;
    if (up || down) {
        int delta = down ? 1 : -1;
        app.keyboardRow = (app.keyboardRow + delta + kKbRows) % kKbRows;
        int rc = keyRowCount(app.keyboardRow);
        if (app.keyboardCol >= rc)
            app.keyboardCol = rc - 1;
    }
    if (input.pressed[PAD_LEFT] || input.pressed[PAD_RIGHT]) {
        int rc = keyRowCount(app.keyboardRow);
        int delta = input.pressed[PAD_RIGHT] ? 1 : -1;
        app.keyboardCol = (app.keyboardCol + delta + rc) % rc;
    }
    if (input.pressed[PAD_CIRCLE]) {
        app.keyboardOpen = false;
        setStatus(app, "Edicion cancelada", true, 2000);
        return;
    }
    if (input.pressed[PAD_SQUARE]) {
        backspaceKeyboard(app);
        return;
    }
    if (input.pressed[PAD_TRIANGLE]) {
        confirmKeyboard(app);
        return;
    }
    if (!input.pressed[PAD_CROSS])
        return;
    if (app.keyboardRow < 5) {
        char c = kKeyRows[app.keyboardRow][app.keyboardCol];
        if (app.keyboardText.size() < 512)
            app.keyboardText += c;
    } else {
        if (app.keyboardCol == 0) {
            if (app.keyboardText.size() < 512)
                app.keyboardText += ' ';
        } else if (app.keyboardCol == 1) {
            backspaceKeyboard(app);
        } else if (app.keyboardCol == 2) {
            app.keyboardText.clear();
        } else if (app.keyboardCol == 3) {
            confirmKeyboard(app);
        } else if (app.keyboardCol == 4) {
            app.keyboardOpen = false;
            setStatus(app, "Edicion cancelada", true, 2000);
        }
    }
    (void)kKeySpecial;
}

void updateHome(AppState& app, const InputState& input)
{
    if (input.pressed[PAD_CROSS])
        enterSection(app, Section::Active);
}

void updateActive(AppState& app, const InputState& input, uint64_t now)
{
    auto list = collectByStatus(app, { DownloadStatus::Active });
    int count = static_cast<int>(list.size());
    clampList(app, count, kVisibleRows);
    if (count <= 0)
        return;
    bool up = repeatPulse(app, input, PAD_UP, now);
    bool down = repeatPulse(app, input, PAD_DOWN, now);
    if (up && !down)
        moveSelection(app, -1, count, kVisibleRows);
    else if (down && !up)
        moveSelection(app, 1, count, kVisibleRows);
    const DownloadView& v = list[static_cast<size_t>(app.selected)];
    std::string err;
    if (input.pressed[PAD_CROSS]) {
        if (app.engine != nullptr && app.engine->pause(v.id, err))
            setStatus(app, "Pausada: " + v.fileName, true);
        else
            setStatus(app, "Error: " + err, false);
        refreshDownloads(app);
    } else if (input.pressed[PAD_SQUARE]) {
        openConfirm(app, CONFIRM_CANCEL_DOWNLOAD, "CANCELAR DESCARGA",
                    "Se borraran los datos parciales de " + v.fileName, v.id, v.destPath);
    }
}

void updatePending(AppState& app, const InputState& input, uint64_t now)
{
    auto list = collectByStatus(app, { DownloadStatus::Queued, DownloadStatus::Paused,
                                       DownloadStatus::Error });
    int count = static_cast<int>(list.size());
    clampList(app, count, kVisibleRows);
    if (count <= 0)
        return;
    bool up = repeatPulse(app, input, PAD_UP, now);
    bool down = repeatPulse(app, input, PAD_DOWN, now);
    if (up && !down)
        moveSelection(app, -1, count, kVisibleRows);
    else if (down && !up)
        moveSelection(app, 1, count, kVisibleRows);
    const DownloadView& v = list[static_cast<size_t>(app.selected)];
    std::string err;
    if (input.pressed[PAD_CROSS]) {
        bool ok;
        if (v.status == DownloadStatus::Paused || v.status == DownloadStatus::Error) {
            ok = app.engine != nullptr && app.engine->resume(v.id, err);
            if (ok)
                setStatus(app, "Reanudada: " + v.fileName, true);
            else
                setStatus(app, "Error: " + err, false);
        } else {
            ok = app.engine != nullptr && app.engine->pause(v.id, err);
            if (ok)
                setStatus(app, "Pausada: " + v.fileName, true);
            else
                setStatus(app, "Error: " + err, false);
        }
        refreshDownloads(app);
    } else if (input.pressed[PAD_SQUARE]) {
        openConfirm(app, CONFIRM_CANCEL_DOWNLOAD, "CANCELAR DESCARGA",
                    "Se borraran los datos parciales de " + v.fileName, v.id, v.destPath);
    }
}

void updateCompleted(AppState& app, const InputState& input, uint64_t now)
{
    auto list = collectByStatus(app, { DownloadStatus::Completed });
    int count = static_cast<int>(list.size());
    clampList(app, count, kVisibleRows);
    if (count <= 0)
        return;
    bool up = repeatPulse(app, input, PAD_UP, now);
    bool down = repeatPulse(app, input, PAD_DOWN, now);
    if (up && !down)
        moveSelection(app, -1, count, kVisibleRows);
    else if (down && !up)
        moveSelection(app, 1, count, kVisibleRows);
    const DownloadView& v = list[static_cast<size_t>(app.selected)];
    if (input.pressed[PAD_CROSS]) {
        setStatus(app, "Archivo: " + v.destPath, true, 4000);
    } else if (input.pressed[PAD_SQUARE]) {
        openConfirm(app, CONFIRM_REMOVE_RECORD, "BORRAR REGISTRO",
                    "Se eliminara el registro de " + v.fileName + ". El archivo se conserva.",
                    v.id, v.destPath);
    }
}

void updateBrowser(AppState& app, const InputState& input, uint64_t now)
{
    if (input.pressed[PAD_TRIANGLE]) {
        openKeyboard(app, KB_BROWSER_URL, "URL DE LA PAGINA", app.browserUrl);
        return;
    }
    int count = static_cast<int>(app.browserLinks.size());
    clampList(app, count, kVisibleRows);
    if (count <= 0) {
        if (input.pressed[PAD_CROSS])
            openKeyboard(app, KB_BROWSER_URL, "URL DE LA PAGINA", app.browserUrl);
        return;
    }
    bool up = repeatPulse(app, input, PAD_UP, now);
    bool down = repeatPulse(app, input, PAD_DOWN, now);
    if (up && !down)
        moveSelection(app, -1, count, kVisibleRows);
    else if (down && !up)
        moveSelection(app, 1, count, kVisibleRows);
    const dcm::LinkItem& item = app.browserLinks[static_cast<size_t>(app.selected)];
    if (input.pressed[PAD_SQUARE]) {
        startDownloadUrl(app, item.url);
    } else if (input.pressed[PAD_CROSS]) {
        if (item.isMedia) {
            startDownloadUrl(app, item.url);
        } else {
            app.browserUrl = item.url;
            loadBrowserPage(app);
        }
    }
}

void updateAddLink(AppState& app, const InputState& input)
{
    if (input.pressed[PAD_CROSS] || input.pressed[PAD_TRIANGLE])
        openKeyboard(app, KB_ADD_URL, "URL DE DESCARGA", "");
}

void updateFiles(AppState& app, const InputState& input, uint64_t now)
{
    int count = app.filesAtRoots ? static_cast<int>(app.fileRoots.size())
                                 : static_cast<int>(app.fileEntries.size());
    clampList(app, count, kVisibleRows);
    if (count > 0) {
        bool up = repeatPulse(app, input, PAD_UP, now);
        bool down = repeatPulse(app, input, PAD_DOWN, now);
        if (up && !down)
            moveSelection(app, -1, count, kVisibleRows);
        else if (down && !up)
            moveSelection(app, 1, count, kVisibleRows);
    }
    if (input.pressed[PAD_SQUARE]) {
        if (app.fileOpMode != 0) {
            app.fileOpMode = 0;
            app.fileClipPath.clear();
            app.fileClipName.clear();
            setStatus(app, "Operacion cancelada", true, 2500);
            return;
        }
        if (!app.filesAtRoots && count > 0) {
            const dcm::FileEntry& e = app.fileEntries[static_cast<size_t>(app.selected)];
            openConfirm(app, CONFIRM_DELETE_FILE, "BORRAR ARCHIVO",
                        "Se borrara de forma permanente: " + e.name, -1, e.path);
        }
        return;
    }
    if (input.pressed[PAD_CIRCLE]) {
        if (app.fileOpMode != 0) {
            app.fileOpMode = 0;
            app.fileClipPath.clear();
            app.fileClipName.clear();
            setStatus(app, "Operacion cancelada", true, 2500);
            return;
        }
        if (!app.filesAtRoots) {
            if (isInList(app.fileRoots, app.filesDir)) {
                app.filesAtRoots = true;
            } else {
                app.filesDir = dcm::dirName(app.filesDir);
            }
            app.selected = 0;
            app.scroll = 0;
            refreshFiles(app);
        }
        return;
    }
    if (input.pressed[PAD_CROSS]) {
        if (count <= 0)
            return;
        if (app.filesAtRoots) {
            app.filesDir = app.fileRoots[static_cast<size_t>(app.selected)];
            app.filesAtRoots = false;
            app.selected = 0;
            app.scroll = 0;
            refreshFiles(app);
        } else {
            const dcm::FileEntry& e = app.fileEntries[static_cast<size_t>(app.selected)];
            if (e.isDir) {
                app.filesDir = e.path;
                app.selected = 0;
                app.scroll = 0;
                refreshFiles(app);
            } else if (app.fileOpMode == 0) {
                setStatus(app, "Archivo: " + e.path + " (" + dcm::formatBytes(e.size) + ")", true,
                          4000);
            } else {
                setStatus(app, "Elige una carpeta o pulsa TRIANGULO para confirmar aqui", true,
                          3000);
            }
        }
        return;
    }
    if (input.pressed[PAD_TRIANGLE]) {
        if (app.fileOpMode == 0) {
            if (!app.filesAtRoots && count > 0) {
                const dcm::FileEntry& e = app.fileEntries[static_cast<size_t>(app.selected)];
                if (e.isDir) {
                    setStatus(app, "Solo se pueden copiar archivos", false);
                    return;
                }
                app.fileOpMode = 1;
                app.fileClipPath = e.path;
                app.fileClipName = e.name;
                setStatus(app, "Elige carpeta destino y pulsa TRIANGULO", true, 4000);
            }
        } else {
            if (app.filesAtRoots) {
                setStatus(app, "Entra en una carpeta destino con X", false);
                return;
            }
            if (app.fileClipPath.empty())
                return;
            std::string dest = dcm::joinPath(app.filesDir, app.fileClipName);
            if (dest == app.fileClipPath) {
                setStatus(app, "El destino es el mismo archivo", false);
                return;
            }
            if (dcm::pathExists(dest)) {
                setStatus(app, "Ya existe un archivo con ese nombre en el destino", false, 4000);
                return;
            }
            std::string err;
            bool ok = false;
            if (app.fileOpMode == 1)
                ok = dcm::copyFilePath(app.fileClipPath, dest, err);
            else
                ok = dcm::renamePath(app.fileClipPath, dest, err);
            if (ok)
                setStatus(app, (app.fileOpMode == 1 ? "Copiado en " : "Movido a ") + dest, true, 4000);
            else
                setStatus(app, "Error: " + err, false, 5000);
            if (ok) {
                app.fileOpMode = 0;
                app.fileClipPath.clear();
                app.fileClipName.clear();
            }
            refreshFiles(app);
        }
        return;
    }
    if (input.pressed[PAD_R2]) {
        if (app.fileOpMode == 0 && !app.filesAtRoots && count > 0) {
            const dcm::FileEntry& e = app.fileEntries[static_cast<size_t>(app.selected)];
            if (e.isDir) {
                setStatus(app, "Solo se pueden mover archivos", false);
                return;
            }
            app.fileOpMode = 2;
            app.fileClipPath = e.path;
            app.fileClipName = e.name;
            setStatus(app, "Elige carpeta destino y pulsa TRIANGULO", true, 4000);
        }
    }
}

void updateHistory(AppState& app, const InputState& input, uint64_t now)
{
    int count = static_cast<int>(app.history.size());
    clampList(app, count, kVisibleRows);
    if (count > 0) {
        bool up = repeatPulse(app, input, PAD_UP, now);
        bool down = repeatPulse(app, input, PAD_DOWN, now);
        if (up && !down)
            moveSelection(app, -1, count, kVisibleRows);
        else if (down && !up)
            moveSelection(app, 1, count, kVisibleRows);
    }
    if (input.pressed[PAD_SQUARE]) {
        openConfirm(app, CONFIRM_CLEAR_HISTORY, "LIMPIAR HISTORIAL",
                    "Se borrara todo el historial (los archivos descargados no se borran).", -1, "");
    } else if (input.pressed[PAD_CROSS] && count > 0) {
        const HistoryRecord& h = app.history[static_cast<size_t>(app.selected)];
        setStatus(app, "Archivo: " + h.destPath, true, 4000);
    }
}

void updateSettings(AppState& app, const InputState& input, uint64_t now)
{
    if (app.cfg == nullptr)
        return;
    if (repeatPulse(app, input, PAD_UP, now))
        app.settingsRow = (app.settingsRow - 1 + kSettingsRows) % kSettingsRows;
    if (repeatPulse(app, input, PAD_DOWN, now))
        app.settingsRow = (app.settingsRow + 1) % kSettingsRows;

    int dir = 0;
    if (input.pressed[PAD_RIGHT])
        dir = 1;
    else if (input.pressed[PAD_LEFT])
        dir = -1;
    if (dir != 0) {
        adjustSettingValue(*app.cfg, app.settingsRow, dir);
        applyConfig(app, true);
        return;
    }
    if (input.pressed[PAD_CROSS]) {
        int r = app.settingsRow;
        if (r == 7) {
            openKeyboard(app, KB_DOWNLOAD_DIR, "CARPETA DESTINO", app.cfg->downloadDir);
        } else if (r == 8) {
            applyConfig(app, true);
        } else if (r >= 0 && r <= 6) {
            adjustSettingValue(*app.cfg, r, 1);
            applyConfig(app, true);
        }
    }
}

} // namespace

void appInit(AppState& app)
{
    app.section = Section::Home;
    app.selected = 0;
    app.scroll = 0;
    app.lastDownloadRefreshMs = 0;
    app.lastHistoryRefreshMs = 0;
    refreshDownloads(app);
    refreshHistory(app);
    setStatus(app, "DCM 1DM+ listo - creditos: DCM", true, 5000);
}

void appUpdate(AppState& app, const InputState& input, uint32_t dtMs)
{
    app.frame++;
    app.fpsAccumMs += static_cast<float>(dtMs);
    app.fpsFrames++;
    if (app.fpsAccumMs >= 500.0f) {
        app.fps = static_cast<float>(app.fpsFrames) * 1000.0f / app.fpsAccumMs;
        app.fpsAccumMs = 0.0f;
        app.fpsFrames = 0;
    }

    uint64_t now = dcm::monotonicMs();
    if (now < app.lastDownloadRefreshMs ||
        now - app.lastDownloadRefreshMs >= 100) {
        refreshDownloads(app);
    }
    if (app.section == Section::History &&
        (now < app.lastHistoryRefreshMs || now - app.lastHistoryRefreshMs >= 500)) {
        refreshHistory(app);
    }

    if (app.confirmOpen) {
        handleConfirmInput(app, input);
        return;
    }
    if (app.keyboardOpen) {
        handleKeyboardInput(app, input, now);
        return;
    }

    if (input.pressed[PAD_R1] || input.pressed[PAD_L1]) {
        int idx = static_cast<int>(app.section);
        int count = static_cast<int>(Section::COUNT);
        idx = input.pressed[PAD_R1] ? (idx + 1) % count : (idx - 1 + count) % count;
        enterSection(app, static_cast<Section>(idx));
        return;
    }

    switch (app.section) {
    case Section::Home: updateHome(app, input); break;
    case Section::Active: updateActive(app, input, now); break;
    case Section::Pending: updatePending(app, input, now); break;
    case Section::Completed: updateCompleted(app, input, now); break;
    case Section::Browser: updateBrowser(app, input, now); break;
    case Section::AddLink: updateAddLink(app, input); break;
    case Section::Files: updateFiles(app, input, now); break;
    case Section::History: updateHistory(app, input, now); break;
    case Section::Torrents: break;
    case Section::Settings: updateSettings(app, input, now); break;
    case Section::COUNT: break;
    }
}

namespace {

void drawHeader(SDL_Renderer* r, const AppState& app, const InputState& input)
{
    gfx::fillRect(r, 0, 0, APP_WIDTH, kHeaderH, kPanel);
    gfx::fillRect(r, 0, kHeaderH - 3, APP_WIDTH, 3, kBlue);

    gfx::fillRect(r, 34, 18, 60, 60, kBlue);
    gfx::fillRect(r, 41, 25, 46, 46, kBg);
    gfx::fillRect(r, 48, 32, 12, 32, kBlue);
    gfx::fillRect(r, 66, 32, 15, 32, kViolet);

    gfx::drawText(r, "DCM 1DM+", 116, 12, 5, kWhite);
    gfx::drawText(r, "FASES 5 Y 6 - MOTOR DE DESCARGAS E INTEGRACION - CREDITOS: DCM", 118, 56, 2,
                  kMuted);

    const char* ver = "v0.90";
    int vw = gfx::textWidth(ver, 3);
    gfx::drawText(r, ver, APP_WIDTH - 40 - vw, 16, 3, kBlue);
    char line[96];
    std::snprintf(line, sizeof(line), "DS4 %s   %4.1f FPS", input.connected ? "OK" : "NO",
                  static_cast<double>(app.fps));
    int lw = gfx::textWidth(line, 2);
    gfx::drawText(r, line, APP_WIDTH - 40 - lw, 56, 2, input.connected ? kGreen : kRed);
}

void drawSidebar(SDL_Renderer* r, const AppState& app)
{
    gfx::fillRect(r, 0, kHeaderH, kSidebarW, APP_HEIGHT - kHeaderH, kPanel);
    gfx::fillRect(r, kSidebarW - 2, kHeaderH, 2, APP_HEIGHT - kHeaderH, kBorder);
    int cur = static_cast<int>(app.section);
    for (int i = 0; i < static_cast<int>(Section::COUNT); i++) {
        int y = 108 + i * 88;
        bool sel = i == cur;
        if (sel) {
            gfx::fillRect(r, 14, y, kSidebarW - 28, 76, kPanel2);
            gfx::frameRect(r, 14, y, kSidebarW - 28, 76, 2, kBlue);
            gfx::fillRect(r, 14, y, 6, 76, kBlue);
        }
        char idx[8];
        std::snprintf(idx, sizeof(idx), "%02d", i + 1);
        gfx::drawText(r, idx, 34, y + 28, 2, sel ? kBlue : kMuted);
        gfx::drawText(r, kSectionNames[i], 84, y + 22, 3, sel ? kWhite : kMuted);
    }
}

void drawSectionHeading(SDL_Renderer* r, const AppState& app, const std::string& subtitle)
{
    const char* title = kSectionNames[static_cast<int>(app.section)];
    gfx::drawText(r, title, kContentX, 110, 4, kWhite);
    int tw = gfx::textWidth(title, 4);
    gfx::fillRect(r, kContentX, 144, tw, 4, kViolet);
    if (!subtitle.empty())
        gfx::drawText(r, clipText(subtitle, kContentW, 2).c_str(), kContentX, 170, 2, kMuted);
}

void drawProgressBar(SDL_Renderer* r, int x, int y, int w, int h, int permille, gfx::Color fill)
{
    gfx::fillRect(r, x, y, w, h, kPanel2);
    int p = clampInt(permille, 0, 1000);
    int fw = w * p / 1000;
    if (fw > 0)
        gfx::fillRect(r, x, y, fw, h, fill);
    gfx::frameRect(r, x, y, w, h, 2, kBorder);
}

void drawRowBox(SDL_Renderer* r, int rowIndex, int scroll, int rowH, int listY, bool selected)
{
    int y = listY + (rowIndex - scroll) * rowH;
    int h = rowH - 8;
    if (selected) {
        gfx::fillRect(r, kContentX, y, kContentW, h, kPanel2);
        gfx::frameRect(r, kContentX, y, kContentW, h, 2, kBlue);
        gfx::fillRect(r, kContentX, y, 6, h, kBlue);
    } else {
        gfx::fillRect(r, kContentX, y, kContentW, h, kPanel);
        gfx::frameRect(r, kContentX, y, kContentW, h, 2, kBorder);
    }
}

void drawDownloadRow(SDL_Renderer* r, const DownloadView& v, int rowIndex, int scroll,
                     bool selected)
{
    drawRowBox(r, rowIndex, scroll, kRowH, kListY, selected);
    int y = kListY + (rowIndex - scroll) * kRowH;
    int x = kContentX + 26;
    gfx::drawText(r, clipText(v.fileName, 980, 3).c_str(), x, y + 10, 3, kWhite);
    char pct[32];
    std::snprintf(pct, sizeof(pct), "%d%%", v.progressPermille / 10);
    int pw = gfx::textWidth(pct, 3);
    gfx::Color pctColor = kBlue;
    if (v.status == DownloadStatus::Completed)
        pctColor = kGreen;
    else if (v.status == DownloadStatus::Error)
        pctColor = kRed;
    else if (v.status == DownloadStatus::Paused)
        pctColor = kYellow;
    gfx::drawText(r, pct, kContentX + kContentW - 28 - pw, y + 10, 3, pctColor);

    std::string info;
    if (v.status == DownloadStatus::Completed) {
        info = dcm::formatBytes(v.downloaded) + "  -  " + v.destPath;
    } else if (v.status == DownloadStatus::Active) {
        std::string total = v.totalSize > 0 ? dcm::formatBytes(v.totalSize) : std::string("?");
        info = dcm::formatBytes(v.downloaded) + " / " + total + "  -  " +
               formatSpeed(v.speedBps) + "  -  " + std::to_string(v.activeSegments) + "/" +
               std::to_string(v.segments) + " SEG";
    } else if (v.status == DownloadStatus::Error) {
        info = "ERROR: " + v.error;
    } else if (v.status == DownloadStatus::Paused) {
        std::string total = v.totalSize > 0 ? dcm::formatBytes(v.totalSize) : std::string("?");
        info = "PAUSADA  -  " + dcm::formatBytes(v.downloaded) + " / " + total;
    } else if (v.status == DownloadStatus::Queued) {
        info = "EN COLA  -  " + std::to_string(v.connections) + " SEG";
    } else {
        info = statusLabel(v.status);
    }
    gfx::drawText(r, clipText(info, kContentW - 60, 2).c_str(), x, y + 48, 2,
                  v.status == DownloadStatus::Error ? kRed : kMuted);
    gfx::Color barColor = kBlue;
    if (v.status == DownloadStatus::Completed)
        barColor = kGreen;
    else if (v.status == DownloadStatus::Error)
        barColor = kRed;
    else if (v.status == DownloadStatus::Paused)
        barColor = kYellow;
    drawProgressBar(r, x, y + 74, kContentW - 52, 12, v.progressPermille, barColor);
}

void renderDownloadList(SDL_Renderer* r, const AppState& app, const std::vector<DownloadView>& list,
                        const std::string& emptyMsg)
{
    if (list.empty()) {
        gfx::drawText(r, emptyMsg.c_str(), kContentX + 20, kListY + 30, 3, kMuted);
        return;
    }
    int start = std::max(0, app.scroll);
    int end = std::min(static_cast<int>(list.size()), start + kVisibleRows);
    for (int i = start; i < end; i++)
        drawDownloadRow(r, list[static_cast<size_t>(i)], i, app.scroll, i == app.selected);
}

void renderHome(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Resumen del motor de descargas (SQLite + HTTP/HTTPS segmentado)");
    int active = 0, pending = 0, completed = 0, errors = 0;
    double speed = 0.0;
    for (auto& v : app.downloads) {
        if (v.status == DownloadStatus::Active) {
            active++;
            speed += v.speedBps;
        } else if (v.status == DownloadStatus::Queued || v.status == DownloadStatus::Paused) {
            pending++;
        } else if (v.status == DownloadStatus::Completed) {
            completed++;
        } else if (v.status == DownloadStatus::Error) {
            errors++;
        }
    }
    struct Card {
        const char* label;
        std::string value;
        gfx::Color color;
    };
    Card cards[4] = {
        { "ACTIVAS", std::to_string(active), kBlue },
        { "PENDIENTES", std::to_string(pending), kViolet },
        { "COMPLETADAS", std::to_string(completed), kGreen },
        { "CON ERROR", std::to_string(errors), kRed }
    };
    int cw = (kContentW - 3 * 24) / 4;
    for (int i = 0; i < 4; i++) {
        int x = kContentX + i * (cw + 24);
        int y = 214;
        gfx::fillRect(r, x, y, cw, 170, kPanel);
        gfx::frameRect(r, x, y, cw, 170, 2, kBorder);
        gfx::fillRect(r, x, y, cw, 4, cards[i].color);
        gfx::drawText(r, cards[i].label, x + 24, y + 30, 2, kMuted);
        gfx::drawText(r, cards[i].value.c_str(), x + 24, y + 78, 6, cards[i].color);
    }
    int y = 420;
    gfx::fillRect(r, kContentX, y, kContentW, 450, kPanel);
    gfx::frameRect(r, kContentX, y, kContentW, 450, 2, kBorder);
    int lx = kContentX + 32;
    int lineY = y + 34;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "VELOCIDAD TOTAL: %s", formatSpeed(speed).c_str());
    gfx::drawText(r, buf, lx, lineY, 3, kWhite);
    lineY += 64;
    std::snprintf(buf, sizeof(buf), "CARPETA DESTINO: %s",
                  app.cfg != nullptr ? app.cfg->downloadDir.c_str() : "-");
    gfx::drawText(r, clipText(buf, kContentW - 64, 2).c_str(), lx, lineY, 2, kWhite);
    lineY += 42;
    int64_t freeB = app.cfg != nullptr ? dcm::freeSpaceBytes(app.cfg->downloadDir) : -1;
    std::snprintf(buf, sizeof(buf), "ESPACIO LIBRE: %s",
                  freeB >= 0 ? dcm::formatBytes(freeB).c_str() : "desconocido");
    gfx::drawText(r, buf, lx, lineY, 2, kWhite);
    lineY += 42;
    std::snprintf(buf, sizeof(buf), "AUTODIAGNOSTICO: %s",
                  app.diagSummary.empty() ? "no ejecutado" : app.diagSummary.c_str());
    gfx::drawText(r, buf, lx, lineY, 2, app.diagOk ? kGreen : kRed);
    lineY += 42;
    std::snprintf(buf, sizeof(buf),
                  "CONFIG: %d descargas simultaneas, %d segmentos, limite %d KB/s, TLS %s",
                  app.cfg != nullptr ? app.cfg->maxConcurrent : 0,
                  app.cfg != nullptr ? app.cfg->segmentsPerDownload : 0,
                  app.cfg != nullptr ? app.cfg->speedLimitKBps : 0,
                  (app.cfg != nullptr && app.cfg->tlsVerify) ? "verificado" : "sin verificar");
    gfx::drawText(r, clipText(buf, kContentW - 64, 2).c_str(), lx, lineY, 2, kMuted);
    lineY += 42;
    gfx::drawText(r, "Pulsa X para ir a ACTIVAS o L1/R1 para cambiar de seccion.", lx, lineY, 2,
                  kBlue);
    lineY += 42;
    gfx::drawText(r, "Torrents no esta disponible en esta fase (ver seccion TORRENTS).", lx, lineY,
                  2, kMuted);
}

} // namespace

namespace {

void renderBrowser(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Navegador HTTP sin JavaScript: descarga la pagina y lista sus enlaces");
    int uy = 202;
    gfx::fillRect(r, kContentX, uy, kContentW, 56, kPanel);
    gfx::frameRect(r, kContentX, uy, kContentW, 56, 2, kBorder);
    std::string urlShow = app.browserUrl.empty()
                              ? "(sin URL - pulsa TRIANGULO para escribir una URL)"
                              : app.browserUrl;
    gfx::drawText(r, clipText(urlShow, kContentW - 32, 2).c_str(), kContentX + 16, uy + 18, 2,
                  app.browserUrl.empty() ? kMuted : kBlue);

    int ty = 272;
    std::string titleShow;
    bool titleGood = false;
    if (!app.browserError.empty() && !app.browserLoaded) {
        titleShow = "ERROR: " + app.browserError;
    } else if (app.browserLoaded) {
        titleShow = "TITULO: " +
                    (app.browserTitle.empty() ? std::string("(sin titulo)") : app.browserTitle) +
                    "   -   " + std::to_string(app.browserLinks.size()) + " enlaces";
        titleGood = true;
    } else {
        titleShow = "Sin pagina cargada. Pulsa TRIANGULO para escribir una URL.";
    }
    gfx::drawText(r, clipText(titleShow, kContentW, 2).c_str(), kContentX + 4, ty, 2,
                  titleGood ? kWhite : kRed);

    int listY = 314;
    int rowH = 88;
    int visible = 7;
    if (app.browserLinks.empty()) {
        gfx::drawText(r, "No hay enlaces que mostrar.", kContentX + 16, listY + 20, 2, kMuted);
        return;
    }
    int start = std::max(0, app.scroll);
    int end = std::min(static_cast<int>(app.browserLinks.size()), start + visible);
    for (int i = start; i < end; i++) {
        drawRowBox(r, i, app.scroll, rowH, listY, i == app.selected);
        int y = listY + (i - app.scroll) * rowH;
        const dcm::LinkItem& l = app.browserLinks[static_cast<size_t>(i)];
        gfx::drawText(r, clipText(l.label, 1100, 3).c_str(), kContentX + 24, y + 8, 3, kWhite);
        if (l.isMedia)
            gfx::drawText(r, "[MEDIA]", kContentX + kContentW - 130, y + 8, 2, kViolet);
        gfx::drawText(r, clipText(l.url, kContentW - 60, 2).c_str(), kContentX + 24, y + 44, 2,
                      kMuted);
    }
}

void renderAddLink(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Anadir una URL de descarga al motor");
    int y = 214;
    gfx::fillRect(r, kContentX, y, kContentW, 380, kPanel);
    gfx::frameRect(r, kContentX, y, kContentW, 380, 2, kBorder);
    int lx = kContentX + 32;
    int ly = y + 34;
    gfx::drawText(r, "Pulsa X o TRIANGULO para abrir el teclado en pantalla.", lx, ly, 3, kWhite);
    ly += 62;
    gfx::drawText(r, "Introduce una URL http:// o https:// y pulsa TRIANGULO para aceptar.", lx,
                  ly, 2, kMuted);
    ly += 42;
    gfx::drawText(r, "El motor consulta el servidor, detecta tamano y soporte de rangos, y reparte", lx,
                  ly, 2, kMuted);
    ly += 34;
    gfx::drawText(r, "la descarga en segmentos simultaneos con pausa y reanudacion.", lx, ly, 2,
                  kMuted);
    ly += 52;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "CARPETA DESTINO: %s",
                  app.cfg != nullptr ? app.cfg->downloadDir.c_str() : "-");
    gfx::drawText(r, clipText(buf, kContentW - 64, 2).c_str(), lx, ly, 2, kBlue);
    ly += 42;
    std::snprintf(buf, sizeof(buf), "SEGMENTOS POR DEFECTO: %d   -   DESCARGA SIMULTANEAS: %d",
                  app.cfg != nullptr ? app.cfg->segmentsPerDownload : 0,
                  app.cfg != nullptr ? app.cfg->maxConcurrent : 0);
    gfx::drawText(r, buf, lx, ly, 2, kMuted);
    ly += 42;
    gfx::drawText(r, "Tambien puedes capturar enlaces desde la seccion NAVEGADOR.", lx, ly, 2, kMuted);
}

void renderFiles(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Administrador de archivos (carpeta de datos y dispositivos USB)");
    int y0 = 204;
    if (app.fileOpMode != 0) {
        std::string b = (app.fileOpMode == 1 ? "MODO COPIAR: " : "MODO MOVER: ") + app.fileClipName +
                        "  ->  elige carpeta y pulsa TRIANGULO (CUADRADO cancela)";
        gfx::fillRect(r, kContentX, 196, kContentW, 48, kPanel2);
        gfx::frameRect(r, kContentX, 196, kContentW, 48, 2, kViolet);
        gfx::drawText(r, clipText(b, kContentW - 32, 2).c_str(), kContentX + 16, 212, 2, kViolet);
        y0 = 252;
    }
    std::string pathShow = app.filesAtRoots ? std::string("RAICES DE ALMACENAMIENTO") : app.filesDir;
    gfx::fillRect(r, kContentX, y0, kContentW, 48, kPanel);
    gfx::frameRect(r, kContentX, y0, kContentW, 48, 2, kBorder);
    gfx::drawText(r, clipText(pathShow, kContentW - 260, 2).c_str(), kContentX + 16, y0 + 16, 2,
                  kBlue);
    if (!app.filesAtRoots) {
        int64_t freeB = dcm::freeSpaceBytes(app.filesDir);
        if (freeB >= 0) {
            std::string fs = "LIBRE: " + dcm::formatBytes(freeB);
            int fw = gfx::textWidth(fs.c_str(), 2);
            gfx::drawText(r, fs.c_str(), kContentX + kContentW - 16 - fw, y0 + 16, 2, kMuted);
        }
    }
    int listY = y0 + 64;
    int rowH = 96;
    int visible = 7;
    if (app.filesAtRoots) {
        if (app.fileRoots.empty()) {
            gfx::drawText(r, "No hay raices de almacenamiento disponibles.", kContentX + 16,
                          listY + 16, 2, kMuted);
            return;
        }
        int start = std::max(0, app.scroll);
        int end = std::min(static_cast<int>(app.fileRoots.size()), start + visible);
        for (int i = start; i < end; i++) {
            drawRowBox(r, i, app.scroll, rowH, listY, i == app.selected);
            int y = listY + (i - app.scroll) * rowH;
            gfx::drawText(r, "[RAIZ]", kContentX + 24, y + 28, 2, kBlue);
            gfx::drawText(r, clipText(app.fileRoots[static_cast<size_t>(i)], kContentW - 180, 3).c_str(),
                          kContentX + 130, y + 20, 3, kWhite);
        }
        return;
    }
    if (app.fileEntries.empty()) {
        gfx::drawText(r, "Carpeta vacia.", kContentX + 16, listY + 16, 2, kMuted);
        return;
    }
    int start = std::max(0, app.scroll);
    int end = std::min(static_cast<int>(app.fileEntries.size()), start + visible);
    for (int i = start; i < end; i++) {
        drawRowBox(r, i, app.scroll, rowH, listY, i == app.selected);
        int y = listY + (i - app.scroll) * rowH;
        const dcm::FileEntry& e = app.fileEntries[static_cast<size_t>(i)];
        if (e.isDir) {
            gfx::drawText(r, "[DIR]", kContentX + 24, y + 28, 2, kViolet);
            gfx::drawText(r, clipText(e.name, kContentW - 180, 3).c_str(), kContentX + 130, y + 20,
                          3, kWhite);
        } else {
            gfx::drawText(r, clipText(e.name, 1080, 3).c_str(), kContentX + 24, y + 20, 3,
                          kWhite);
            std::string sz = dcm::formatBytes(e.size);
            int sw = gfx::textWidth(sz.c_str(), 2);
            gfx::drawText(r, sz.c_str(), kContentX + kContentW - 24 - sw, y + 30, 2, kMuted);
        }
    }
}

void renderHistory(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Historial de descargas completadas");
    if (app.history.empty()) {
        gfx::drawText(r, "El historial esta vacio.", kContentX + 20, kListY + 30, 3, kMuted);
        return;
    }
    int start = std::max(0, app.scroll);
    int end = std::min(static_cast<int>(app.history.size()), start + kVisibleRows);
    for (int i = start; i < end; i++) {
        drawRowBox(r, i, app.scroll, kRowH, kListY, i == app.selected);
        int y = kListY + (i - app.scroll) * kRowH;
        const HistoryRecord& h = app.history[static_cast<size_t>(i)];
        gfx::drawText(r, clipText(h.fileName, 980, 3).c_str(), kContentX + 26, y + 10, 3,
                      kWhite);
        std::string info = dcm::formatBytes(h.totalSize) + "  -  " +
                           dcm::formatTimestamp(h.completedAt) + "  -  " + h.destPath;
        gfx::drawText(r, clipText(info, kContentW - 60, 2).c_str(), kContentX + 26, y + 52, 2,
                      kMuted);
    }
}

void renderTorrents(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Estado real de la integracion de torrents");
    int y = 214;
    gfx::fillRect(r, kContentX, y, kContentW, 420, kPanel);
    gfx::frameRect(r, kContentX, y, kContentW, 420, 2, kYellow);
    int lx = kContentX + 32;
    int ly = y + 34;
    gfx::drawText(r, "TORRENTS: NO DISPONIBLE EN ESTA FASE", lx, ly, 4, kYellow);
    ly += 84;
    gfx::drawText(r, "El APK original usa libtorrent-rasterbar mediante el binding nativo", lx, ly,
                  2, kWhite);
    ly += 38;
    gfx::drawText(r, "jlibtorrent 1.2.19 (biblioteca .so de Android). En PlayStation 4 no existe", lx,
                  ly, 2, kWhite);
    ly += 38;
    gfx::drawText(r, "ese binario y portar libtorrent a Orbis es experimental.", lx, ly, 2, kWhite);
    ly += 52;
    gfx::drawText(r, "Esta planificado para la Fase 7 como modulo aislado. No se muestran", lx, ly,
                  2, kMuted);
    ly += 34;
    gfx::drawText(r, "botones falsos ni descargas simuladas: esta seccion es solo informativa.", lx,
                  ly, 2, kMuted);
    ly += 52;
    gfx::drawText(r, "Si estan operativas las descargas HTTP/HTTPS segmentadas, el navegador", lx,
                  ly, 2, kGreen);
    ly += 34;
    gfx::drawText(r, "sin JavaScript, el grabber de enlaces, los archivos, el historial y la", lx,
                  ly, 2, kGreen);
    ly += 34;
    gfx::drawText(r, "configuracion completa.", lx, ly, 2, kGreen);
}

void renderSettings(SDL_Renderer* r, const AppState& app)
{
    drawSectionHeading(r, app, "Izq/Der ajustar - X editar/toggle - Arriba/Abajo mover (se guarda al instante)");
    int y0 = 208;
    int rowH = 84;
    for (int i = 0; i < kSettingsRows; i++) {
        int y = y0 + i * rowH;
        int h = rowH - 8;
        bool sel = i == app.settingsRow;
        if (sel) {
            gfx::fillRect(r, kContentX, y, kContentW, h, kPanel2);
            gfx::frameRect(r, kContentX, y, kContentW, h, 2, kBlue);
            gfx::fillRect(r, kContentX, y, 6, h, kBlue);
        } else {
            gfx::fillRect(r, kContentX, y, kContentW, h, kPanel);
            gfx::frameRect(r, kContentX, y, kContentW, h, 2, kBorder);
        }
        struct RowDef {
            const char* label;
            std::string value;
        };
        const Config& c = *app.cfg;
        RowDef rows[kSettingsRows] = {
            { "DESCARGAS SIMULTANEAS", std::to_string(c.maxConcurrent) },
            { "SEGMENTOS POR DESCARGA", std::to_string(c.segmentsPerDownload) },
            { "LIMITE DE VELOCIDAD (KB/S)",
              c.speedLimitKBps == 0 ? std::string("SIN LIMITE") : std::to_string(c.speedLimitKBps) },
            { "REINTENTOS MAXIMOS", std::to_string(c.maxRetries) },
            { "TIEMPO LIMITE (SEGUNDOS)", std::to_string(c.timeoutSeconds) },
            { "REANUDAR AL INICIAR", c.resumeOnStart ? "SI" : "NO" },
            { "VERIFICAR TLS", c.tlsVerify ? "SI" : "NO" },
            { "CARPETA DESTINO", clipText(c.downloadDir, 780, 2) },
            { "GUARDAR CONFIGURACION", "X GUARDAR AHORA" }
        };
        gfx::drawText(r, rows[i].label, kContentX + 26, y + 24, 3, sel ? kWhite : kMuted);
        gfx::Color vc = kBlue;
        if (i == 5 || i == 6)
            vc = rows[i].value == "SI" ? kGreen : kRed;
        if (i == 8)
            vc = kViolet;
        gfx::drawText(r, rows[i].value.c_str(), kContentX + 660, i == 7 ? y + 30 : y + 24, i == 7 ? 2 : 3,
                      vc);
    }
}

} // namespace

namespace {

void drawFooter(SDL_Renderer* r, const AppState& app, const char* hint, uint64_t now)
{
    gfx::fillRect(r, 0, kFooterY, APP_WIDTH, kFooterH, kPanel);
    gfx::fillRect(r, 0, kFooterY, APP_WIDTH, 2, kBorder);
    gfx::drawText(r, clipText(hint, 900, 2).c_str(), kContentX, kFooterY + 26, 2, kMuted);
    if (!app.status.empty() && now < app.statusUntil) {
        std::string s = clipText(app.status, 820, 2);
        int sw = gfx::textWidth(s.c_str(), 2);
        gfx::drawText(r, s.c_str(), APP_WIDTH - 40 - sw, kFooterY + 26, 2,
                      app.statusOk ? kGreen : kRed);
    }
}

void drawConfirm(SDL_Renderer* r, const AppState& app)
{
    int w = 980, h = 300;
    int x = (APP_WIDTH - w) / 2;
    int y = 360;
    gfx::fillRect(r, x - 4, y - 4, w + 8, h + 8, kViolet);
    gfx::fillRect(r, x, y, w, h, kPanel);
    gfx::frameRect(r, x, y, w, h, 2, kViolet);
    gfx::drawText(r, app.confirmTitle.c_str(), x + 36, y + 34, 4, kWhite);
    gfx::drawText(r, clipText(app.confirmText, w - 72, 2).c_str(), x + 36, y + 118, 2, kWhite);
    gfx::drawText(r, "X CONFIRMAR        O CANCELAR", x + 36, y + 220, 3, kBlue);
}

void keyCellRect(int row, int col, int* x, int* y, int* w, int* h)
{
    const int panelX = (APP_WIDTH - 1400) / 2;
    const int panelY = 140;
    if (row < 5) {
        int cx = panelX + (1400 - (10 * 112 + 9 * 8)) / 2;
        *x = cx + col * 120;
        *y = panelY + 190 + row * 74;
        *w = 112;
        *h = 66;
    } else {
        int ws[5] = { 240, 200, 200, 200, 200 };
        int gap = 14;
        int total = gap * 4;
        for (int i = 0; i < 5; i++)
            total += ws[i];
        int px = panelX + (1400 - total) / 2;
        for (int i = 0; i < col; i++)
            px += ws[i] + gap;
        *x = px;
        *y = panelY + 190 + 5 * 74;
        *w = ws[col];
        *h = 70;
    }
}

void drawKeyboard(SDL_Renderer* r, const AppState& app)
{
    const int w = 1400, h = 800;
    const int x = (APP_WIDTH - w) / 2;
    const int y = 140;
    gfx::fillRect(r, x - 3, y - 3, w + 6, h + 6, kBlue);
    gfx::fillRect(r, x, y, w, h, kPanel);
    gfx::frameRect(r, x, y, w, h, 2, kBlue);
    gfx::drawText(r, app.keyboardTitle.c_str(), x + 40, y + 24, 4, kWhite);
    int fx = x + 40, fy = y + 86, fw = w - 80, fh = 64;
    gfx::fillRect(r, fx, fy, fw, fh, kBg);
    gfx::frameRect(r, fx, fy, fw, fh, 2, kBlue);
    std::string shown = app.keyboardText + "_";
    gfx::drawText(r, clipText(shown, fw - 32, 3).c_str(), fx + 16, fy + 20, 3, kWhite);
    for (int row = 0; row < 6; row++) {
        int rc = keyRowCount(row);
        for (int col = 0; col < rc; col++) {
            int cx, cy, cw, ch;
            keyCellRect(row, col, &cx, &cy, &cw, &ch);
            bool sel = (row == app.keyboardRow && col == app.keyboardCol);
            if (sel) {
                gfx::fillRect(r, cx, cy, cw, ch, kBlue);
                gfx::frameRect(r, cx, cy, cw, ch, 2, kWhite);
            } else {
                gfx::fillRect(r, cx, cy, cw, ch, kPanel2);
                gfx::frameRect(r, cx, cy, cw, ch, 2, kBorder);
            }
            if (row < 5) {
                char label[2] = { kKeyRows[row][col], '\0' };
                int tw = gfx::textWidth(label, 3);
                gfx::drawText(r, label, cx + (cw - tw) / 2, cy + 20, 3, sel ? kBg : kWhite);
            } else {
                const char* label = kKeySpecial[col];
                int tw = gfx::textWidth(label, 2);
                gfx::drawText(r, label, cx + (cw - tw) / 2, cy + 27, 2, sel ? kBg : kWhite);
            }
        }
    }
    gfx::drawText(r, "CRUZ MOVER   X ESCRIBIR   CUADRADO BORRAR   TRIANGULO ACEPTAR   O CANCELAR",
                  x + 40, y + 740, 2, kMuted);
}

const char* sectionHint(const AppState& app)
{
    switch (app.section) {
    case Section::Home: return "L1/R1 SECCION   X IR A ACTIVAS";
    case Section::Active: return "ARRIBA/ABAJO MOVER   X PAUSAR   CUADRADO CANCELAR   L1/R1 SECCION";
    case Section::Pending: return "X REANUDAR/PAUSAR   CUADRADO CANCELAR   L1/R1 SECCION";
    case Section::Completed: return "X VER RUTA   CUADRADO BORRAR REGISTRO   L1/R1 SECCION";
    case Section::Browser: return "X ABRIR/DESCARGAR   CUADRADO DESCARGAR   TRIANGULO URL   L1/R1 SECCION";
    case Section::AddLink: return "X O TRIANGULO ESCRIBIR URL   L1/R1 SECCION";
    case Section::Files:
        if (app.fileOpMode != 0)
            return "X ENTRAR EN CARPETA   TRIANGULO CONFIRMAR DESTINO   CUADRADO CANCELAR";
        return "X ABRIR   TRIANGULO COPIAR   R2 MOVER   CUADRADO BORRAR   O SUBIR";
    case Section::History: return "X VER RUTA   CUADRADO LIMPIAR HISTORIAL   L1/R1 SECCION";
    case Section::Torrents: return "SOLO INFORMATIVO - L1/R1 SECCION";
    case Section::Settings: return "IZQ/DER AJUSTAR   X EDITAR/TOGGLE   ARRIBA/ABAJO MOVER";
    case Section::COUNT: break;
    }
    return "";
}

} // namespace

void appRender(const AppState& app, const InputState& input, SDL_Renderer* renderer)
{
    gfx::fillRect(renderer, 0, 0, APP_WIDTH, APP_HEIGHT, kBg);
    drawHeader(renderer, app, input);
    drawSidebar(renderer, app);

    switch (app.section) {
    case Section::Home:
        renderHome(renderer, app);
        break;
    case Section::Active: {
        auto list = collectByStatus(app, { DownloadStatus::Active });
        drawSectionHeading(renderer, app, "Descargas en curso: pausa, progreso y segmentos");
        renderDownloadList(renderer, app, list, "No hay descargas activas.");
        break;
    }
    case Section::Pending: {
        auto list = collectByStatus(app, { DownloadStatus::Queued, DownloadStatus::Paused,
                                           DownloadStatus::Error });
        drawSectionHeading(renderer, app, "En cola, pausadas y con error: reanudar o cancelar");
        renderDownloadList(renderer, app, list, "No hay descargas pendientes.");
        break;
    }
    case Section::Completed: {
        auto list = collectByStatus(app, { DownloadStatus::Completed });
        drawSectionHeading(renderer, app, "Descargas completadas y guardadas en disco");
        renderDownloadList(renderer, app, list, "Todavia no hay descargas completadas.");
        break;
    }
    case Section::Browser:
        renderBrowser(renderer, app);
        break;
    case Section::AddLink:
        renderAddLink(renderer, app);
        break;
    case Section::Files:
        renderFiles(renderer, app);
        break;
    case Section::History:
        renderHistory(renderer, app);
        break;
    case Section::Torrents:
        renderTorrents(renderer, app);
        break;
    case Section::Settings:
        if (app.cfg != nullptr)
            renderSettings(renderer, app);
        break;
    case Section::COUNT:
        break;
    }

    drawFooter(renderer, app, sectionHint(app), dcm::monotonicMs());
    if (app.confirmOpen)
        drawConfirm(renderer, app);
    if (app.keyboardOpen)
        drawKeyboard(renderer, app);
}
