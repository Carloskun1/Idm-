#pragma once

#include <cstdint>
#include <string>
#include <sys/stat.h>

namespace dcm {

std::string dataDir();
std::string fallbackDataDir();
std::string defaultDownloadDir();
bool dirWritable(const std::string& path);
std::string pickWritableDir(const std::string& preferred, const std::string& fallback, std::string& err);
bool prepareVideoSubsystem(std::string& err);
uint64_t nowUnix();
uint64_t monotonicMs();
void sleepMs(int ms);
bool ensureDir(const std::string& path);
bool fileExists(const std::string& path);
bool pathStat(const std::string& path, struct stat* st);
int64_t fileSize(const std::string& path);
bool removeFile(const std::string& path);
std::string joinPath(const std::string& a, const std::string& b);
std::string baseName(const std::string& path);
std::string dirName(const std::string& path);
std::string formatTimestamp(int64_t unixSec);

} // namespace dcm
