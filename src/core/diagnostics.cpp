#include "core/diagnostics.h"

#include <cstdio>
#include <string>

#include "core/platform.h"
#include "files/file_manager.h"

namespace dcm {

namespace {

DiagItem checkWritableDir(const char* name, const std::string& dir)
{
    DiagItem item;
    item.name = name;
    if (dir.empty()) {
        item.detail = "ruta vacia";
        return item;
    }
    if (!ensureDir(dir)) {
        item.detail = "no se pudo crear " + dir;
        return item;
    }
    std::string probe = joinPath(dir, ".dcm_diag.tmp");
    std::FILE* f = std::fopen(probe.c_str(), "wb");
    if (f == nullptr) {
        item.detail = "sin permiso de escritura en " + dir;
        return item;
    }
    bool ok = std::fputs("ok", f) >= 0;
    std::fclose(f);
    if (ok) {
        char buf[8] = { 0 };
        std::FILE* r = std::fopen(probe.c_str(), "rb");
        if (r == nullptr) {
            ok = false;
        } else {
            size_t n = std::fread(buf, 1, sizeof(buf) - 1, r);
            std::fclose(r);
            ok = n == 2 && buf[0] == 'o' && buf[1] == 'k';
        }
    }
    removeFile(probe);
    item.ok = ok;
    item.detail = ok ? dir : "fallo de escritura/lectura en " + dir;
    return item;
}

} // namespace

std::vector<DiagItem> runSystemDiagnostics(const std::string& dataDirPath,
                                           const std::string& downloadDirPath,
                                           const std::string& logPath,
                                           const std::string& dbPath)
{
    std::vector<DiagItem> items;
    items.push_back(checkWritableDir("Directorio de datos", dataDirPath));
    items.push_back(checkWritableDir("Carpeta de descargas", downloadDirPath));

    {
        DiagItem it;
        it.name = "Base de datos";
        int64_t sz = fileExists(dbPath) ? fileSize(dbPath) : -1;
        it.ok = sz > 0;
        it.detail = it.ok ? dbPath + " (" + formatBytes(sz) + ")" : "falta o esta vacia: " + dbPath;
        items.push_back(it);
    }
    {
        DiagItem it;
        it.name = "Registro";
        std::FILE* f = logPath.empty() ? nullptr : std::fopen(logPath.c_str(), "a");
        it.ok = f != nullptr;
        if (f != nullptr)
            std::fclose(f);
        it.detail = it.ok ? logPath : "no se puede escribir " + logPath;
        items.push_back(it);
    }
    {
        DiagItem it;
        it.name = "Espacio libre";
        int64_t freeB = freeSpaceBytes(dataDirPath);
        const int64_t minBytes = 50LL * 1024 * 1024;
        it.ok = freeB >= minBytes;
        it.detail = freeB >= 0 ? formatBytes(freeB) + (it.ok ? "" : " (< 50 MB libres)")
                               : "desconocido";
        items.push_back(it);
    }
    return items;
}

int diagnosticsPassed(const std::vector<DiagItem>& items)
{
    int n = 0;
    for (const auto& it : items) {
        if (it.ok)
            n++;
    }
    return n;
}

std::string diagnosticsSummary(const std::vector<DiagItem>& items)
{
    return std::to_string(diagnosticsPassed(items)) + "/" + std::to_string(items.size()) + " OK";
}

} // namespace dcm
