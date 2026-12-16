#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dcm {

struct FileEntry {
    std::string name;
    std::string path;
    bool isDir = false;
    int64_t size = 0;
    int64_t mtime = 0;
};

std::vector<std::string> storageRoots();
std::vector<FileEntry> listDirectory(const std::string& dir, std::string& err);
bool makeDirectory(const std::string& path, std::string& err);
bool deletePath(const std::string& path, std::string& err);
bool renamePath(const std::string& from, const std::string& to, std::string& err);
bool copyFilePath(const std::string& from, const std::string& to, std::string& err);
bool pathExists(const std::string& path);
bool isDirectoryPath(const std::string& path);
int64_t freeSpaceBytes(const std::string& path);
std::string formatBytes(int64_t bytes);

} // namespace dcm
