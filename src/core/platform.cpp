#include "core/platform.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#endif

namespace dcm {

std::string dataDir()
{
#ifdef __ORBIS__
    return "/data/DCM1DM";
#else
    const char* env = std::getenv("DCM_DATA_DIR");
    if (env != nullptr && env[0] != '\0')
        return std::string(env);
    const char* home = std::getenv("HOME");
    if (home != nullptr && home[0] != '\0')
        return std::string(home) + "/.dcm1dm";
    return "/tmp/dcm1dm";
#endif
}

std::string fallbackDataDir()
{
#ifdef __ORBIS__
    return "/temp0/DCM1DM";
#else
    return "/tmp/dcm1dm";
#endif
}

std::string defaultDownloadDir()
{
    return joinPath(dataDir(), "Downloads");
}

bool dirWritable(const std::string& path)
{
    if (!ensureDir(path))
        return false;
    std::string probe = joinPath(path, ".dcm_write_probe.tmp");
    std::FILE* f = std::fopen(probe.c_str(), "wb");
    if (f == nullptr)
        return false;
    bool ok = std::fputc('1', f) != EOF;
    if (std::fclose(f) != 0)
        ok = false;
    removeFile(probe);
    return ok;
}

std::string pickWritableDir(const std::string& preferred, const std::string& fallback, std::string& err)
{
    err.clear();
    if (!preferred.empty() && dirWritable(preferred))
        return preferred;
    if (!fallback.empty() && fallback != preferred && dirWritable(fallback)) {
        err = "no se puede escribir en " + (preferred.empty() ? std::string("(vacio)") : preferred) +
              "; usando " + fallback;
        return fallback;
    }
    err = "no hay directorio de datos escribible (probado: " +
          (preferred.empty() ? std::string("(vacio)") : preferred);
    if (!fallback.empty() && fallback != preferred)
        err += ", " + fallback;
    err += ")";
    return std::string();
}

bool prepareVideoSubsystem(std::string& err)
{
    err.clear();
#ifdef __ORBIS__
    // El libSDL2.a de OpenOrbis llama a sceUserService/scePad/sceAudioOut sin cargar
    // sus modulos; los stubs quedan sin resolver y la consola cierra la app (CE-34878-0).
    // Se cargan aqui antes de SDL_Init, igual que hace el fork SDL2 ps4 de PacBrew.
    struct Module {
        OrbisSysModuleInternal id;
        const char* name;
    };
    static const Module kModules[] = {
        { ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE, "SYSTEM_SERVICE" },
        { ORBIS_SYSMODULE_INTERNAL_USER_SERVICE, "USER_SERVICE" },
        { ORBIS_SYSMODULE_INTERNAL_PAD, "PAD" },
        { ORBIS_SYSMODULE_INTERNAL_AUDIOOUT, "AUDIOOUT" },
    };
    bool ok = true;
    for (const Module& m : kModules) {
        int32_t rc = static_cast<int32_t>(sceSysmoduleLoadModuleInternal(m.id));
        if (rc < 0) {
            ok = false;
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s=0x%08X", m.name, static_cast<uint32_t>(rc));
            if (!err.empty())
                err += "; ";
            err += buf;
        }
    }
    return ok;
#else
    return true;
#endif
}

uint64_t nowUnix()
{
    return static_cast<uint64_t>(std::time(nullptr));
}

uint64_t monotonicMs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

void sleepMs(int ms)
{
    if (ms <= 0)
        return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

bool ensureDir(const std::string& path)
{
    if (path.empty())
        return false;
    struct stat st;
    if (stat(path.c_str(), &st) == 0)
        return S_ISDIR(st.st_mode);
    std::string cur;
    size_t pos = 0;
    if (path[0] == '/') {
        cur = "/";
        pos = 1;
    }
    while (pos <= path.size()) {
        size_t next = path.find('/', pos);
        std::string part = path.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != '/')
                cur += '/';
            cur += part;
            if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST)
                return false;
        }
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool fileExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool pathStat(const std::string& path, struct stat* st)
{
#ifdef __ORBIS__
    return stat(path.c_str(), st) == 0;
#else
    return lstat(path.c_str(), st) == 0;
#endif
}

int64_t fileSize(const std::string& path)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        return -1;
    return static_cast<int64_t>(st.st_size);
}

bool removeFile(const std::string& path)
{
    return unlink(path.c_str()) == 0 || errno == ENOENT;
}

std::string joinPath(const std::string& a, const std::string& b)
{
    if (a.empty())
        return b;
    if (b.empty())
        return a;
    if (b[0] == '/')
        return b;
    if (a.back() == '/')
        return a + b;
    return a + "/" + b;
}

std::string baseName(const std::string& path)
{
    size_t pos = path.find_last_of('/');
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

std::string dirName(const std::string& path)
{
    size_t pos = path.find_last_of('/');
    if (pos == std::string::npos)
        return ".";
    if (pos == 0)
        return "/";
    return path.substr(0, pos);
}

std::string formatTimestamp(int64_t unixSec)
{
    std::time_t t = static_cast<std::time_t>(unixSec);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
    return std::string(buf);
}

} // namespace dcm
