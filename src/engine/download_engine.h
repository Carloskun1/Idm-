#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "config/config.h"
#include "engine/download_store.h"

struct DownloadRequest {
    std::string url;
    std::string destDir;      // vacio = config.downloadDir
    std::string fileName;     // vacio = deducido de la URL
    int connections = 0;      // 0 = config.segmentsPerDownload
    int speedLimitKBps = -1;  // -1 = limite global de config, 0 = sin limite
};

struct DownloadView {
    int64_t id = 0;
    std::string url;
    std::string fileName;
    std::string destPath;
    std::string error;
    int64_t totalSize = 0;
    int64_t downloaded = 0;
    DownloadStatus status = DownloadStatus::Queued;
    int segments = 1;
    int activeSegments = 0;
    int connections = 1;
    float speedBps = 0.0f;
    int progressPermille = 0;
};

class DownloadEngine {
public:
    DownloadEngine();
    ~DownloadEngine();
    DownloadEngine(const DownloadEngine&) = delete;
    DownloadEngine& operator=(const DownloadEngine&) = delete;

    bool init(const std::string& dbPath, const Config& cfg, std::string& err);
    void shutdown();

    void updateConfig(const Config& cfg);
    Config config() const;

    int64_t addDownload(const DownloadRequest& req, std::string& err);
    bool pause(int64_t id, std::string& err);
    bool resume(int64_t id, std::string& err);
    bool cancel(int64_t id, std::string& err);
    bool removeRecord(int64_t id, bool deleteFile, std::string& err);

    std::vector<DownloadView> snapshot() const;
    bool getView(int64_t id, DownloadView& out) const;
    std::vector<HistoryRecord> history() const;
    bool clearHistory(std::string& err);

    // Bloquea hasta que no queden descargas activas ni en cola.
    bool waitForIdle(int timeoutMs);

private:
    struct TaskShared;
    struct Impl;
    Impl* impl_ = nullptr;
};
