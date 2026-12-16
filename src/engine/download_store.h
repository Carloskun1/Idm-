#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

enum class DownloadStatus {
    Queued = 0,
    Active = 1,
    Paused = 2,
    Completed = 3,
    Error = 4,
    Canceled = 5
};

const char* downloadStatusName(DownloadStatus st);

struct SegmentRecord {
    int idx = 0;
    int64_t start = 0;
    int64_t end = -1; // inclusive; -1 = tamano desconocido
    int64_t done = 0;
};

struct DownloadRecord {
    int64_t id = 0;
    std::string url;
    std::string destPath;
    std::string fileName;
    int64_t totalSize = 0;
    int64_t downloaded = 0;
    DownloadStatus status = DownloadStatus::Queued;
    int segments = 1;
    int connections = 1;
    int speedLimitKBps = -1; // -1 = usar limite global
    int64_t createdAt = 0;
    int64_t completedAt = 0;
    std::string error;
    std::string etag;
    std::string lastModified;
    bool resumable = false;
};

struct HistoryRecord {
    int64_t id = 0;
    int64_t downloadId = 0;
    std::string url;
    std::string fileName;
    std::string destPath;
    int64_t totalSize = 0;
    int64_t completedAt = 0;
    DownloadStatus status = DownloadStatus::Completed;
    std::string error;
};

class DownloadStore {
public:
    DownloadStore() = default;
    ~DownloadStore();
    DownloadStore(const DownloadStore&) = delete;
    DownloadStore& operator=(const DownloadStore&) = delete;

    bool open(const std::string& dbPath, std::string& err);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    bool insertDownload(DownloadRecord& rec, std::string& err);
    bool updateDownload(const DownloadRecord& rec, std::string& err);
    bool updateProgress(int64_t id, int64_t downloaded, std::string& err);
    bool setStatus(int64_t id, DownloadStatus st, const std::string& error, std::string& err);
    bool deleteDownload(int64_t id, std::string& err);
    bool getDownload(int64_t id, DownloadRecord& out, std::string& err);
    std::vector<DownloadRecord> listDownloads();

    bool saveSegments(int64_t downloadId, const std::vector<SegmentRecord>& segs, std::string& err);
    std::vector<SegmentRecord> loadSegments(int64_t downloadId);
    bool clearSegments(int64_t downloadId, std::string& err);

    bool addHistory(const HistoryRecord& rec, std::string& err);
    std::vector<HistoryRecord> listHistory();
    bool clearHistory(std::string& err);
    bool deleteHistoryForDownload(int64_t downloadId, std::string& err);

private:
    bool exec(const char* sql, std::string& err);

    sqlite3* db_ = nullptr;
    std::mutex mu_;
};
