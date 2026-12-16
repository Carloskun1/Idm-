#include "files/file_manager.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "core/platform.h"

namespace dcm {

namespace {

std::string lowerCopy(const std::string& s)
{
    std::string out = s;
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool entryLess(const FileEntry& a, const FileEntry& b)
{
    if (a.isDir != b.isDir)
        return a.isDir;
    return lowerCopy(a.name) < lowerCopy(b.name);
}

bool removeRecursive(const std::string& path, std::string& err)
{
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) {
        if (errno == ENOENT)
            return true;
        err = "no se pudo acceder a " + path;
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (d == nullptr) {
            err = "no se pudo abrir la carpeta " + path;
            return false;
        }
        struct dirent* ent;
        while ((ent = readdir(d)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0)
                continue;
            if (!removeRecursive(joinPath(path, ent->d_name), err)) {
                closedir(d);
                return false;
            }
        }
        closedir(d);
        if (rmdir(path.c_str()) != 0) {
            err = "no se pudo borrar la carpeta " + path;
            return false;
        }
        return true;
    }
    if (unlink(path.c_str()) != 0) {
        err = "no se pudo borrar " + path;
        return false;
    }
    return true;
}

} // namespace

std::vector<std::string> storageRoots()
{
    std::vector<std::string> candidates;
#ifdef __ORBIS__
    candidates.push_back("/data");
    candidates.push_back("/data/DCM1DM");
    candidates.push_back("/data/DCM1DM/Downloads");
    for (int i = 0; i < 8; i++)
        candidates.push_back("/mnt/usb" + std::to_string(i));
    candidates.push_back("/mnt/ext0");
#else
    std::string data = dataDir();
    candidates.push_back(data);
    candidates.push_back(joinPath(data, "Downloads"));
    candidates.push_back("/tmp");
#endif
    std::vector<std::string> roots;
    for (auto& c : candidates) {
        if (isDirectoryPath(c) &&
            std::find(roots.begin(), roots.end(), c) == roots.end())
            roots.push_back(c);
    }
    return roots;
}

bool isDirectoryPath(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::vector<FileEntry> listDirectory(const std::string& dir, std::string& err)
{
    std::vector<FileEntry> out;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) {
        err = "no se pudo abrir la carpeta: " + dir;
        return out;
    }
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0)
            continue;
        std::string full = joinPath(dir, ent->d_name);
        struct stat st;
        if (stat(full.c_str(), &st) != 0)
            continue;
        FileEntry e;
        e.name = ent->d_name;
        e.path = full;
        e.isDir = S_ISDIR(st.st_mode);
        e.size = e.isDir ? 0 : static_cast<int64_t>(st.st_size);
        e.mtime = static_cast<int64_t>(st.st_mtime);
        out.push_back(e);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), entryLess);
    return out;
}

bool makeDirectory(const std::string& path, std::string& err)
{
    if (!ensureDir(path)) {
        err = "no se pudo crear la carpeta: " + path;
        return false;
    }
    return true;
}

bool deletePath(const std::string& path, std::string& err)
{
    if (path.empty() || path == "/") {
        err = "ruta no permitida";
        return false;
    }
    return removeRecursive(path, err);
}

bool renamePath(const std::string& from, const std::string& to, std::string& err)
{
    if (rename(from.c_str(), to.c_str()) != 0) {
        err = "no se pudo mover " + from;
        return false;
    }
    return true;
}

bool copyFilePath(const std::string& from, const std::string& to, std::string& err)
{
    if (isDirectoryPath(from)) {
        err = "no se pueden copiar carpetas";
        return false;
    }
    int in = open(from.c_str(), O_RDONLY);
    if (in < 0) {
        err = "no se pudo abrir " + from;
        return false;
    }
    int out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        close(in);
        err = "no se pudo crear " + to;
        return false;
    }
    char buf[65536];
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(in);
            close(out);
            err = "error leyendo " + from;
            return false;
        }
        if (n == 0)
            break;
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, static_cast<size_t>(n - off));
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                close(in);
                close(out);
                err = "error escribiendo " + to;
                return false;
            }
            off += w;
        }
    }
    close(in);
    close(out);
    return true;
}

bool pathExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

int64_t freeSpaceBytes(const std::string& path)
{
    struct statvfs vfs;
    if (statvfs(path.c_str(), &vfs) != 0)
        return -1;
    return static_cast<int64_t>(vfs.f_bavail) * static_cast<int64_t>(vfs.f_frsize);
}

std::string formatBytes(int64_t bytes)
{
    char buf[64];
    if (bytes < 0)
        return "?";
    if (bytes < 1024) {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    } else if (bytes < 1024LL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024LL * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return std::string(buf);
}

} // namespace dcm
