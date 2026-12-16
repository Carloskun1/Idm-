#include "engine/download_store.h"

#include <cstring>

#include "core/platform.h"
#include "sqlite3.h"

const char* downloadStatusName(DownloadStatus st)
{
    switch (st) {
    case DownloadStatus::Queued: return "EN COLA";
    case DownloadStatus::Active: return "DESCARGANDO";
    case DownloadStatus::Paused: return "PAUSADA";
    case DownloadStatus::Completed: return "COMPLETADA";
    case DownloadStatus::Error: return "ERROR";
    case DownloadStatus::Canceled: return "CANCELADA";
    }
    return "?";
}

namespace {

std::string columnText(sqlite3_stmt* stmt, int col)
{
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt != nullptr ? reinterpret_cast<const char*>(txt) : "";
}

void readDownloadRow(sqlite3_stmt* stmt, DownloadRecord& rec)
{
    rec.id = sqlite3_column_int64(stmt, 0);
    rec.url = columnText(stmt, 1);
    rec.destPath = columnText(stmt, 2);
    rec.fileName = columnText(stmt, 3);
    rec.totalSize = sqlite3_column_int64(stmt, 4);
    rec.downloaded = sqlite3_column_int64(stmt, 5);
    rec.status = static_cast<DownloadStatus>(sqlite3_column_int(stmt, 6));
    rec.segments = sqlite3_column_int(stmt, 7);
    rec.connections = sqlite3_column_int(stmt, 8);
    rec.speedLimitKBps = sqlite3_column_int(stmt, 9);
    rec.createdAt = sqlite3_column_int64(stmt, 10);
    rec.completedAt = sqlite3_column_int64(stmt, 11);
    rec.error = columnText(stmt, 12);
    rec.etag = columnText(stmt, 13);
    rec.lastModified = columnText(stmt, 14);
    rec.resumable = sqlite3_column_int(stmt, 15) != 0;
}

} // namespace

DownloadStore::~DownloadStore()
{
    close();
}

bool DownloadStore::exec(const char* sql, std::string& err)
{
    char* msg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &msg) != SQLITE_OK) {
        err = msg != nullptr ? msg : "error SQLite";
        if (msg != nullptr)
            sqlite3_free(msg);
        return false;
    }
    return true;
}

bool DownloadStore::open(const std::string& dbPath, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ != nullptr)
        return true;
    std::string dir = dcm::dirName(dbPath);
    if (!dir.empty() && dir != "." && !dcm::ensureDir(dir)) {
        err = "no se pudo crear el directorio de datos: " + dir;
        return false;
    }
    if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
        err = db_ != nullptr ? sqlite3_errmsg(db_) : "no se pudo abrir la base de datos";
        if (db_ != nullptr) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }
    sqlite3_busy_timeout(db_, 5000);
#ifdef __ORBIS__
    sqlite3_exec(db_, "PRAGMA journal_mode=DELETE;", nullptr, nullptr, nullptr);
#else
    sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
#endif
    sqlite3_exec(db_, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db_, "PRAGMA temp_store=MEMORY;", nullptr, nullptr, nullptr);
    const char* schema =
        "PRAGMA foreign_keys = ON;"
        "CREATE TABLE IF NOT EXISTS downloads ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " url TEXT NOT NULL,"
        " dest_path TEXT NOT NULL,"
        " file_name TEXT NOT NULL,"
        " total_size INTEGER NOT NULL DEFAULT 0,"
        " downloaded INTEGER NOT NULL DEFAULT 0,"
        " status INTEGER NOT NULL DEFAULT 0,"
        " segments INTEGER NOT NULL DEFAULT 1,"
        " connections INTEGER NOT NULL DEFAULT 1,"
        " speed_limit INTEGER NOT NULL DEFAULT -1,"
        " created_at INTEGER NOT NULL DEFAULT 0,"
        " completed_at INTEGER NOT NULL DEFAULT 0,"
        " error TEXT NOT NULL DEFAULT '',"
        " etag TEXT NOT NULL DEFAULT '',"
        " last_modified TEXT NOT NULL DEFAULT '',"
        " resumable INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS segments ("
        " download_id INTEGER NOT NULL,"
        " idx INTEGER NOT NULL,"
        " start_pos INTEGER NOT NULL,"
        " end_pos INTEGER NOT NULL,"
        " done INTEGER NOT NULL DEFAULT 0,"
        " PRIMARY KEY (download_id, idx),"
        " FOREIGN KEY (download_id) REFERENCES downloads(id) ON DELETE CASCADE"
        ");"
        "CREATE TABLE IF NOT EXISTS history ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " download_id INTEGER NOT NULL DEFAULT 0,"
        " url TEXT NOT NULL,"
        " file_name TEXT NOT NULL,"
        " dest_path TEXT NOT NULL,"
        " total_size INTEGER NOT NULL DEFAULT 0,"
        " completed_at INTEGER NOT NULL DEFAULT 0,"
        " status INTEGER NOT NULL DEFAULT 3,"
        " error TEXT NOT NULL DEFAULT ''"
        ");";
    if (!exec(schema, err)) {
        sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }
    return true;
}

void DownloadStore::close()
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool DownloadStore::insertDownload(DownloadRecord& rec, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    const char* sql =
        "INSERT INTO downloads (url, dest_path, file_name, total_size, downloaded, status, segments,"
        " connections, speed_limit, created_at, completed_at, error, etag, last_modified, resumable)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(stmt, 1, rec.url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, rec.destPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, rec.fileName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, rec.totalSize);
    sqlite3_bind_int64(stmt, 5, rec.downloaded);
    sqlite3_bind_int(stmt, 6, static_cast<int>(rec.status));
    sqlite3_bind_int(stmt, 7, rec.segments);
    sqlite3_bind_int(stmt, 8, rec.connections);
    sqlite3_bind_int(stmt, 9, rec.speedLimitKBps);
    sqlite3_bind_int64(stmt, 10, rec.createdAt);
    sqlite3_bind_int64(stmt, 11, rec.completedAt);
    sqlite3_bind_text(stmt, 12, rec.error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 13, rec.etag.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 14, rec.lastModified.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 15, rec.resumable ? 1 : 0);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    rec.id = sqlite3_last_insert_rowid(db_);
    return true;
}

bool DownloadStore::updateDownload(const DownloadRecord& rec, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    const char* sql =
        "UPDATE downloads SET url=?, dest_path=?, file_name=?, total_size=?, downloaded=?, status=?,"
        " segments=?, connections=?, speed_limit=?, completed_at=?, error=?, etag=?, last_modified=?,"
        " resumable=? WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(stmt, 1, rec.url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, rec.destPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, rec.fileName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, rec.totalSize);
    sqlite3_bind_int64(stmt, 5, rec.downloaded);
    sqlite3_bind_int(stmt, 6, static_cast<int>(rec.status));
    sqlite3_bind_int(stmt, 7, rec.segments);
    sqlite3_bind_int(stmt, 8, rec.connections);
    sqlite3_bind_int(stmt, 9, rec.speedLimitKBps);
    sqlite3_bind_int64(stmt, 10, rec.completedAt);
    sqlite3_bind_text(stmt, 11, rec.error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 12, rec.etag.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 13, rec.lastModified.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 14, rec.resumable ? 1 : 0);
    sqlite3_bind_int64(stmt, 15, rec.id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadStore::updateProgress(int64_t id, int64_t downloaded, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE downloads SET downloaded=? WHERE id=?;", -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, downloaded);
    sqlite3_bind_int64(stmt, 2, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadStore::setStatus(int64_t id, DownloadStatus st, const std::string& error, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE downloads SET status=?, error=? WHERE id=?;", -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int(stmt, 1, static_cast<int>(st));
    sqlite3_bind_text(stmt, 2, error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadStore::deleteDownload(int64_t id, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM downloads WHERE id=?;", -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool DownloadStore::getDownload(int64_t id, DownloadRecord& out, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    const char* sql =
        "SELECT id,url,dest_path,file_name,total_size,downloaded,status,segments,connections,"
        "speed_limit,created_at,completed_at,error,etag,last_modified,resumable FROM downloads WHERE id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        readDownloadRow(stmt, out);
        sqlite3_finalize(stmt);
        return true;
    }
    sqlite3_finalize(stmt);
    err = "descarga no encontrada";
    return false;
}

std::vector<DownloadRecord> DownloadStore::listDownloads()
{
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<DownloadRecord> out;
    if (db_ == nullptr)
        return out;
    const char* sql =
        "SELECT id,url,dest_path,file_name,total_size,downloaded,status,segments,connections,"
        "speed_limit,created_at,completed_at,error,etag,last_modified,resumable FROM downloads ORDER BY id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return out;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        DownloadRecord rec;
        readDownloadRow(stmt, rec);
        out.push_back(rec);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool DownloadStore::saveSegments(int64_t downloadId, const std::vector<SegmentRecord>& segs, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    if (!exec("BEGIN IMMEDIATE;", err))
        return false;
    std::string delSql = "DELETE FROM segments WHERE download_id=" + std::to_string(downloadId) + ";";
    if (!exec(delSql.c_str(), err)) {
        exec("ROLLBACK;", err);
        return false;
    }
    const char* sql = "INSERT INTO segments (download_id, idx, start_pos, end_pos, done) VALUES (?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        exec("ROLLBACK;", err);
        return false;
    }
    for (const SegmentRecord& s : segs) {
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
        sqlite3_bind_int64(stmt, 1, downloadId);
        sqlite3_bind_int(stmt, 2, s.idx);
        sqlite3_bind_int64(stmt, 3, s.start);
        sqlite3_bind_int64(stmt, 4, s.end);
        sqlite3_bind_int64(stmt, 5, s.done);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            err = sqlite3_errmsg(db_);
            sqlite3_finalize(stmt);
            exec("ROLLBACK;", err);
            return false;
        }
    }
    sqlite3_finalize(stmt);
    if (!exec("COMMIT;", err))
        return false;
    return true;
}

std::vector<SegmentRecord> DownloadStore::loadSegments(int64_t downloadId)
{
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<SegmentRecord> out;
    if (db_ == nullptr)
        return out;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT idx,start_pos,end_pos,done FROM segments WHERE download_id=? ORDER BY idx ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return out;
    sqlite3_bind_int64(stmt, 1, downloadId);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SegmentRecord s;
        s.idx = sqlite3_column_int(stmt, 0);
        s.start = sqlite3_column_int64(stmt, 1);
        s.end = sqlite3_column_int64(stmt, 2);
        s.done = sqlite3_column_int64(stmt, 3);
        out.push_back(s);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool DownloadStore::clearSegments(int64_t downloadId, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    std::string sql = "DELETE FROM segments WHERE download_id=" + std::to_string(downloadId) + ";";
    return exec(sql.c_str(), err);
}

bool DownloadStore::addHistory(const HistoryRecord& rec, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    const char* sql =
        "INSERT INTO history (download_id,url,file_name,dest_path,total_size,completed_at,status,error)"
        " VALUES (?,?,?,?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, rec.downloadId);
    sqlite3_bind_text(stmt, 2, rec.url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, rec.fileName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, rec.destPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, rec.totalSize);
    sqlite3_bind_int64(stmt, 6, rec.completedAt);
    sqlite3_bind_int(stmt, 7, static_cast<int>(rec.status));
    sqlite3_bind_text(stmt, 8, rec.error.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

std::vector<HistoryRecord> DownloadStore::listHistory()
{
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<HistoryRecord> out;
    if (db_ == nullptr)
        return out;
    const char* sql =
        "SELECT id,download_id,url,file_name,dest_path,total_size,completed_at,status,error"
        " FROM history ORDER BY completed_at DESC, id DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return out;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        HistoryRecord h;
        h.id = sqlite3_column_int64(stmt, 0);
        h.downloadId = sqlite3_column_int64(stmt, 1);
        h.url = columnText(stmt, 2);
        h.fileName = columnText(stmt, 3);
        h.destPath = columnText(stmt, 4);
        h.totalSize = sqlite3_column_int64(stmt, 5);
        h.completedAt = sqlite3_column_int64(stmt, 6);
        h.status = static_cast<DownloadStatus>(sqlite3_column_int(stmt, 7));
        h.error = columnText(stmt, 8);
        out.push_back(h);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool DownloadStore::clearHistory(std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    return exec("DELETE FROM history;", err);
}

bool DownloadStore::deleteHistoryForDownload(int64_t downloadId, std::string& err)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (db_ == nullptr) {
        err = "base de datos cerrada";
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM history WHERE download_id=?;", -1, &stmt, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, downloadId);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}
