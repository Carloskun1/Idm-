#include "engine/download_engine.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "core/platform.h"
#include "core/url.h"
#include "http/http_client.h"
#include "log.h"

namespace {

constexpr int kPartChunk = 65536;
constexpr int kProbeIntervalMs = 100;
constexpr int kMaxPartSlots = 64;

bool parsePositiveInt64(const std::string& s, int64_t& out)
{
    if (s.empty())
        return false;
    char* end = nullptr;
    long long v = std::strtoll(s.c_str(), &end, 10);
    if (end == s.c_str() || v < 0)
        return false;
    while (end != nullptr && (*end == ' ' || *end == '\t'))
        end++;
    if (end == nullptr || *end != '\0')
        return false;
    out = static_cast<int64_t>(v);
    return true;
}

bool parseContentRangeTotal(const std::string& value, int64_t& total)
{
    size_t slash = value.rfind('/');
    if (slash == std::string::npos)
        return false;
    std::string tail = value.substr(slash + 1);
    // Quitar espacios
    size_t a = 0;
    while (a < tail.size() && (tail[a] == ' ' || tail[a] == '\t'))
        a++;
    size_t b = tail.size();
    while (b > a && (tail[b - 1] == ' ' || tail[b - 1] == '\t' || tail[b - 1] == '\r'))
        b--;
    tail = tail.substr(a, b - a);
    if (tail == "*")
        return false;
    int64_t v = 0;
    if (!parsePositiveInt64(tail, v))
        return false;
    total = v;
    return true;
}

bool headerHasChunked(const HttpResponseHead& head)
{
    const std::string* te = head.findHeader("Transfer-Encoding");
    if (te == nullptr)
        return false;
    std::string v;
    for (char c : *te)
        v += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return v.find("chunked") != std::string::npos;
}

std::string sanitizeFileName(const std::string& name)
{
    std::string out;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            out += '_';
        else
            out += c;
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.'))
        out.erase(out.begin());
    if (out.empty() || out == "." || out == "..")
        return "download.bin";
    return out;
}

int progressPermille(int64_t downloaded, int64_t total, bool completed)
{
    if (completed)
        return 1000;
    if (total <= 0)
        return 0;
    double v = (static_cast<double>(downloaded) * 1000.0) / static_cast<double>(total);
    if (v < 0)
        v = 0;
    if (v > 1000)
        v = 1000;
    return static_cast<int>(v);
}

bool copyFileRaw(const std::string& src, const std::string& dst, std::string& err)
{
    int in = open(src.c_str(), O_RDONLY);
    if (in < 0) {
        err = "no se pudo abrir " + src;
        return false;
    }
    int out = open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        close(in);
        err = "no se pudo crear " + dst;
        return false;
    }
    char buf[kPartChunk];
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(in);
            close(out);
            err = "error leyendo " + src;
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
                err = "error escribiendo " + dst;
                return false;
            }
            off += w;
        }
    }
    close(in);
    close(out);
    return true;
}

} // namespace

struct DownloadEngine::TaskShared {
    int64_t id = 0;
    DownloadRecord rec;
    std::vector<SegmentRecord> segs;
    std::unique_ptr<std::atomic<int64_t>[]> segDone;
    std::unique_ptr<std::atomic<bool>[]> segFinished;
    std::atomic<bool> pause{false};
    std::atomic<bool> cancel{false};
    std::atomic<bool> fatal{false};
    std::atomic<int64_t> downloaded{0};
    std::atomic<int> activeSegments{0};
    std::mutex errMu;
    std::string error;

    void setError(const std::string& e)
    {
        std::lock_guard<std::mutex> lk(errMu);
        if (error.empty())
            error = e.empty() ? "error desconocido" : e;
        fatal.store(true);
    }

    std::string getError()
    {
        std::lock_guard<std::mutex> lk(errMu);
        return error;
    }

    bool interrupted() const
    {
        return pause.load() || cancel.load() || fatal.load();
    }

    // Devuelve false si la tarea fue interrumpida durante la espera.
    bool sleepInterruptible(int ms)
    {
        for (int waited = 0; waited < ms; waited += 20) {
            if (interrupted())
                return false;
            int step = ms - waited;
            if (step > 20)
                step = 20;
            dcm::sleepMs(step);
        }
        return !interrupted();
    }
};

struct DownloadEngine::Impl {
    DownloadStore store;
    mutable std::mutex mu;
    mutable std::mutex configMu;
    Config cfg;
    std::map<int64_t, DownloadView> views;
    std::map<int64_t, std::shared_ptr<TaskShared>> tasks;
    std::thread scheduler;
    std::atomic<bool> stop{false};
    std::mutex throttleMu;
    uint64_t throttleNextMs = 0;
    bool inited = false;

    Config getConfig() const
    {
        std::lock_guard<std::mutex> lk(configMu);
        return cfg;
    }

    static std::string partPath(const DownloadRecord& rec, int idx)
    {
        return rec.destPath + ".dcm" + std::to_string(rec.id) + ".part" + std::to_string(idx);
    }

    void removeAllParts(const DownloadRecord& rec)
    {
        for (int i = 0; i < kMaxPartSlots; i++)
            dcm::removeFile(partPath(rec, i));
    }

    void updateViewFromTaskLocked(const TaskShared& t, bool completed)
    {
        auto it = views.find(t.id);
        if (it == views.end())
            return;
        DownloadView& v = it->second;
        v.totalSize = t.rec.totalSize;
        v.downloaded = t.downloaded.load();
        v.status = t.rec.status;
        v.error = t.rec.error;
        v.segments = static_cast<int>(t.segs.size());
        v.connections = static_cast<int>(t.segs.size());
        v.progressPermille = progressPermille(v.downloaded, v.totalSize, completed);
    }

    void finalizePaused(std::shared_ptr<TaskShared> t)
    {
        std::string e;
        if (!t->rec.resumable) {
            if (!t->segs.empty()) {
                dcm::removeFile(partPath(t->rec, 0));
                t->segs[0].done = 0;
                if (t->segDone)
                    t->segDone[0].store(0);
            }
            t->downloaded.store(0);
        }
        t->rec.downloaded = t->downloaded.load();
        t->rec.status = DownloadStatus::Paused;
        t->rec.error.clear();
        store.saveSegments(t->id, t->segs, e);
        store.updateDownload(t->rec, e);
        std::lock_guard<std::mutex> lk(mu);
        auto it = views.find(t->id);
        if (it != views.end()) {
            it->second.status = DownloadStatus::Paused;
            it->second.error.clear();
            it->second.downloaded = t->rec.downloaded;
            it->second.totalSize = t->rec.totalSize;
            it->second.segments = static_cast<int>(t->segs.size());
            it->second.progressPermille = progressPermille(t->rec.downloaded, t->rec.totalSize, false);
            it->second.activeSegments = 0;
            it->second.speedBps = 0.0f;
        }
        tasks.erase(t->id);
    }

    void finalizeError(std::shared_ptr<TaskShared> t, const std::string& error)
    {
        std::string e;
        if (!t->rec.resumable) {
            if (!t->segs.empty()) {
                dcm::removeFile(partPath(t->rec, 0));
                t->segs[0].done = 0;
                if (t->segDone)
                    t->segDone[0].store(0);
            }
            t->downloaded.store(0);
        }
        t->rec.downloaded = t->downloaded.load();
        t->rec.status = DownloadStatus::Error;
        t->rec.error = error;
        store.saveSegments(t->id, t->segs, e);
        store.updateDownload(t->rec, e);
        std::lock_guard<std::mutex> lk(mu);
        auto it = views.find(t->id);
        if (it != views.end()) {
            it->second.status = DownloadStatus::Error;
            it->second.error = error;
            it->second.downloaded = t->rec.downloaded;
            it->second.totalSize = t->rec.totalSize;
            it->second.segments = static_cast<int>(t->segs.size());
            it->second.progressPermille = progressPermille(t->rec.downloaded, t->rec.totalSize, false);
            it->second.activeSegments = 0;
            it->second.speedBps = 0.0f;
        }
        tasks.erase(t->id);
    }

    void finalizeCanceled(std::shared_ptr<TaskShared> t)
    {
        std::string e;
        removeAllParts(t->rec);
        store.clearSegments(t->id, e);
        store.deleteHistoryForDownload(t->id, e);
        store.deleteDownload(t->id, e);
        std::lock_guard<std::mutex> lk(mu);
        views.erase(t->id);
        tasks.erase(t->id);
    }

    bool mergeParts(TaskShared& t, std::string& err)
    {
        if (t.segs.size() == 1) {
            std::string src = partPath(t.rec, 0);
            dcm::removeFile(t.rec.destPath);
            if (rename(src.c_str(), t.rec.destPath.c_str()) == 0)
                return true;
            if (!copyFileRaw(src, t.rec.destPath, err))
                return false;
            dcm::removeFile(src);
            return true;
        }
        int out = open(t.rec.destPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) {
            err = "no se pudo crear el archivo destino";
            return false;
        }
        char buf[kPartChunk];
        for (size_t i = 0; i < t.segs.size(); i++) {
            std::string src = partPath(t.rec, static_cast<int>(i));
            int in = open(src.c_str(), O_RDONLY);
            if (in < 0) {
                close(out);
                err = "falta el archivo temporal de la parte " + std::to_string(i);
                return false;
            }
            for (;;) {
                ssize_t n = read(in, buf, sizeof(buf));
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    close(in);
                    close(out);
                    err = "error leyendo la parte " + std::to_string(i);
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
                        err = "error escribiendo el archivo final";
                        return false;
                    }
                    off += w;
                }
            }
            close(in);
        }
        close(out);
        for (size_t i = 0; i < t.segs.size(); i++)
            dcm::removeFile(partPath(t.rec, static_cast<int>(i)));
        return true;
    }

    void finalizeCompleted(std::shared_ptr<TaskShared> t)
    {
        std::string err;
        if (!mergeParts(*t, err)) {
            finalizeError(t, "no se pudo ensamblar el archivo: " + err);
            return;
        }
        int64_t finalSize = dcm::fileSize(t->rec.destPath);
        if (finalSize < 0) {
            finalizeError(t, "el archivo final no existe tras el ensamblado");
            return;
        }
        if (t->rec.totalSize > 0 && finalSize != t->rec.totalSize) {
            dcm::removeFile(t->rec.destPath);
            finalizeError(t, "el tamano final no coincide con el servidor");
            return;
        }
        t->rec.status = DownloadStatus::Completed;
        t->rec.downloaded = t->rec.totalSize > 0 ? t->rec.totalSize : finalSize;
        t->rec.totalSize = t->rec.downloaded;
        t->rec.completedAt = static_cast<int64_t>(dcm::nowUnix());
        t->rec.error.clear();
        std::string e;
        store.updateDownload(t->rec, e);
        store.clearSegments(t->id, e);

        HistoryRecord h;
        h.downloadId = t->id;
        h.url = t->rec.url;
        h.fileName = t->rec.fileName;
        h.destPath = t->rec.destPath;
        h.totalSize = t->rec.downloaded;
        h.completedAt = t->rec.completedAt;
        h.status = DownloadStatus::Completed;
        store.addHistory(h, e);

        std::lock_guard<std::mutex> lk(mu);
        auto it = views.find(t->id);
        if (it != views.end()) {
            it->second.status = DownloadStatus::Completed;
            it->second.error.clear();
            it->second.downloaded = t->rec.downloaded;
            it->second.totalSize = t->rec.totalSize;
            it->second.segments = static_cast<int>(t->segs.size());
            it->second.progressPermille = 1000;
            it->second.activeSegments = 0;
            it->second.speedBps = 0.0f;
        }
        tasks.erase(t->id);
    }

    void throttle(const DownloadRecord& rec, int64_t bytes, TaskShared& t)
    {
        Config c = getConfig();
        int limit = rec.speedLimitKBps >= 0 ? rec.speedLimitKBps : c.speedLimitKBps;
        if (limit <= 0 || bytes <= 0)
            return;
        uint64_t now = dcm::monotonicMs();
        uint64_t slot;
        {
            std::lock_guard<std::mutex> lk(throttleMu);
            uint64_t next = throttleNextMs > now ? throttleNextMs : now;
            double dur = static_cast<double>(bytes) * 1000.0 / (static_cast<double>(limit) * 1024.0);
            throttleNextMs = next + static_cast<uint64_t>(dur);
            slot = next;
        }
        while (!t.interrupted()) {
            uint64_t cur = dcm::monotonicMs();
            if (cur >= slot)
                break;
            uint64_t rem = slot - cur;
            int step = rem > 20 ? 20 : static_cast<int>(rem);
            if (step <= 0)
                step = 1;
            if (!t.sleepInterruptible(step))
                break;
        }
    }

    void runSegment(std::shared_ptr<TaskShared> t, int idx)
    {
        Config cfg = getConfig();
        int maxRetries = cfg.maxRetries;
        int64_t start = t->segs[idx].start;
        int64_t end = t->segs[idx].end;
        int64_t len = end >= 0 ? end - start + 1 : -1;
        int attempt = 0;

        while (!t->interrupted() && !t->segFinished[idx].load()) {
            int64_t done = t->segs[idx].done;
            if (len >= 0 && done >= len) {
                t->segFinished[idx].store(true);
                break;
            }
            bool useRange = t->rec.resumable && end >= 0;

            HttpRequest req;
            req.url = t->rec.url;
            req.method = "GET";
            req.timeoutMs = cfg.timeoutSeconds * 1000;
            req.tlsVerify = cfg.tlsVerify;
            req.caFile = cfg.caFile;
            req.userAgent = cfg.userAgent;
            req.headers.push_back({"Accept-Encoding", "identity"});
            if (useRange) {
                req.headers.push_back({"Range", "bytes=" + std::to_string(start + done) + "-" +
                                                    std::to_string(end)});
            }

            HttpClient client;
            HttpResponseHead head;
            std::string err;
            if (!client.open(req, head, err)) {
                if (attempt >= maxRetries) {
                    t->setError("error de red: " + err);
                    break;
                }
                if (!t->sleepInterruptible(300 * (attempt + 1)))
                    break;
                attempt++;
                continue;
            }
            if (t->interrupted()) {
                client.close();
                break;
            }

            int st = head.status;
            bool acceptable = false;
            if (useRange) {
                if (st == 206) {
                    acceptable = true;
                } else if (st == 200) {
                    if (done > 0 || t->segs.size() > 1) {
                        client.close();
                        t->setError("el servidor no admite descargas por rangos");
                        break;
                    }
                    acceptable = true;
                }
            } else if (st == 200 || st == 206) {
                acceptable = true;
            }
            if (!acceptable) {
                client.close();
                bool retryable = (st >= 500 && st < 600) || st == 408 || st == 429;
                if (!retryable) {
                    t->setError("HTTP " + std::to_string(st));
                    break;
                }
                if (attempt >= maxRetries) {
                    t->setError("HTTP " + std::to_string(st) + " tras " + std::to_string(maxRetries) +
                                " reintentos");
                    break;
                }
                if (!t->sleepInterruptible(300 * (attempt + 1)))
                    break;
                attempt++;
                continue;
            }

            std::string p = partPath(t->rec, idx);
            int fd = open(p.c_str(), O_WRONLY | O_CREAT, 0644);
            if (fd < 0) {
                client.close();
                t->setError("no se pudo abrir el archivo temporal de parte");
                break;
            }
            t->activeSegments.fetch_add(1);
            char buf[kPartChunk];
            bool streamErr = false;
            std::string streamErrText;
            bool madeProgress = false;
            bool hitEof = false;
            while (!t->interrupted()) {
                size_t want = sizeof(buf);
                if (len >= 0) {
                    int64_t rem = len - t->segs[idx].done;
                    if (rem <= 0)
                        break;
                    if (static_cast<int64_t>(want) > rem)
                        want = static_cast<size_t>(rem);
                }
                std::string rerr;
                long n = client.read(buf, want, rerr);
                if (n < 0) {
                    streamErr = true;
                    streamErrText = rerr.empty() ? "error de red" : rerr;
                    break;
                }
                if (n == 0) {
                    hitEof = true;
                    break;
                }
                ssize_t w = pwrite(fd, buf, static_cast<size_t>(n), static_cast<off_t>(t->segs[idx].done));
                if (w != static_cast<ssize_t>(n)) {
                    streamErr = true;
                    streamErrText = "error escribiendo el archivo temporal";
                    t->setError(streamErrText);
                    break;
                }
                t->segs[idx].done += n;
                t->segDone[idx].store(t->segs[idx].done, std::memory_order_relaxed);
                t->downloaded.fetch_add(n, std::memory_order_relaxed);
                madeProgress = true;
                throttle(t->rec, n, *t);
            }
            t->activeSegments.fetch_sub(1);
            close(fd);
            client.close();
            if (t->interrupted())
                break;

            if (!streamErr) {
                if (len >= 0) {
                    if (t->segs[idx].done >= len) {
                        t->segFinished[idx].store(true);
                        break;
                    }
                    streamErr = true;
                    streamErrText = "descarga incompleta";
                } else if (hitEof) {
                    t->segFinished[idx].store(true);
                    break;
                } else {
                    streamErr = true;
                    streamErrText = "descarga interrumpida";
                }
            }

            if (madeProgress)
                attempt = 0;
            if (!t->rec.resumable && !t->segs.empty()) {
                int64_t prevDone = t->segs[0].done;
                if (prevDone > 0) {
                    t->downloaded.fetch_sub(prevDone, std::memory_order_relaxed);
                    dcm::removeFile(partPath(t->rec, 0));
                    t->segs[0].done = 0;
                    t->segDone[0].store(0, std::memory_order_relaxed);
                }
            }
            if (attempt >= maxRetries) {
                t->setError(streamErrText);
                break;
            }
            if (!t->sleepInterruptible(300 * (attempt + 1)))
                break;
            attempt++;
        }
    }

    void runTask(std::shared_ptr<TaskShared> t)
    {
        Config cfg = getConfig();
        bool probeDone = false;
        int64_t total = 0;
        bool resumable = false;
        std::string etag;
        std::string lastMod;
        std::string finalUrl;

        int attempt = 0;
        while (!t->interrupted()) {
            HttpRequest req;
            req.url = t->rec.url;
            req.method = "GET";
            req.timeoutMs = cfg.timeoutSeconds * 1000;
            req.tlsVerify = cfg.tlsVerify;
            req.caFile = cfg.caFile;
            req.userAgent = cfg.userAgent;
            req.headers.push_back({"Range", "bytes=0-0"});
            req.headers.push_back({"Accept-Encoding", "identity"});

            HttpClient client;
            HttpResponseHead head;
            std::string err;
            if (!client.open(req, head, err)) {
                if (attempt >= cfg.maxRetries) {
                    t->setError("error de red: " + err);
                    break;
                }
                if (!t->sleepInterruptible(300 * (attempt + 1)))
                    break;
                attempt++;
                continue;
            }
            int st = head.status;
            if ((st >= 500 && st < 600) || st == 408 || st == 429) {
                client.close();
                if (attempt >= cfg.maxRetries) {
                    t->setError("HTTP " + std::to_string(st) + " tras " + std::to_string(cfg.maxRetries) +
                                " reintentos");
                    break;
                }
                if (!t->sleepInterruptible(300 * (attempt + 1)))
                    break;
                attempt++;
                continue;
            }
            if (st == 206) {
                const std::string* cr = head.findHeader("Content-Range");
                int64_t parsedTotal = 0;
                if (cr != nullptr && parseContentRangeTotal(*cr, parsedTotal) && parsedTotal > 0) {
                    resumable = true;
                    total = parsedTotal;
                } else {
                    resumable = false;
                    total = 0;
                }
            } else if (st == 416) {
                const std::string* cr = head.findHeader("Content-Range");
                int64_t parsedTotal = 0;
                if (cr != nullptr && parseContentRangeTotal(*cr, parsedTotal) && parsedTotal > 0) {
                    resumable = true;
                    total = parsedTotal;
                } else {
                    client.close();
                    t->setError("HTTP 416");
                    break;
                }
            } else if (st >= 200 && st < 300) {
                resumable = false;
                total = 0;
                const std::string* cl = head.findHeader("Content-Length");
                if (cl != nullptr && !headerHasChunked(head)) {
                    int64_t v = 0;
                    if (parsePositiveInt64(*cl, v) && v > 0)
                        total = v;
                }
            } else {
                client.close();
                t->setError("HTTP " + std::to_string(st));
                break;
            }
            const std::string* eTag = head.findHeader("ETag");
            if (eTag != nullptr)
                etag = *eTag;
            const std::string* lm = head.findHeader("Last-Modified");
            if (lm != nullptr)
                lastMod = *lm;
            if (!head.finalUrl.empty())
                finalUrl = head.finalUrl;
            client.close();
            probeDone = true;
            break;
        }

        if (probeDone) {
            bool restart = false;
            if (t->rec.totalSize > 0 && total > 0 && t->rec.totalSize != total)
                restart = true;
            if (!t->rec.etag.empty() && !etag.empty() && t->rec.etag != etag)
                restart = true;
            if (restart) {
                removeAllParts(t->rec);
                std::string e;
                store.clearSegments(t->id, e);
                t->downloaded.store(0);
            }
            if (!finalUrl.empty())
                t->rec.url = finalUrl;
            t->rec.totalSize = total;
            t->rec.resumable = resumable;
            t->rec.etag = etag;
            t->rec.lastModified = lastMod;

            std::vector<SegmentRecord> planned;
            if (resumable && total > 0) {
                int64_t n64 = total / 32768;
                if (n64 < 1)
                    n64 = 1;
                int n = t->rec.segments;
                if (n < 1)
                    n = 1;
                if (n > 32)
                    n = 32;
                if (static_cast<int64_t>(n) > n64)
                    n = static_cast<int>(n64);
                int64_t base = total / n;
                int64_t rem = total % n;
                int64_t off = 0;
                for (int i = 0; i < n; i++) {
                    int64_t len = base + (i < rem ? 1 : 0);
                    SegmentRecord s;
                    s.idx = i;
                    s.start = off;
                    s.end = off + len - 1;
                    s.done = 0;
                    planned.push_back(s);
                    off += len;
                }
            } else {
                SegmentRecord s;
                s.idx = 0;
                s.start = 0;
                s.end = total > 0 ? total - 1 : -1;
                s.done = 0;
                planned.push_back(s);
            }

            std::vector<SegmentRecord> saved = store.loadSegments(t->id);
            bool compatible = resumable && !restart && saved.size() == planned.size() &&
                              !planned.empty();
            if (compatible) {
                for (size_t i = 0; i < planned.size(); i++) {
                    if (saved[i].start != planned[i].start || saved[i].end != planned[i].end) {
                        compatible = false;
                        break;
                    }
                }
            }
            if (compatible) {
                for (size_t i = 0; i < planned.size(); i++) {
                    int64_t len = planned[i].end - planned[i].start + 1;
                    std::string p = partPath(t->rec, static_cast<int>(i));
                    int64_t fs = dcm::fileSize(p);
                    int64_t d = fs > 0 ? std::min(fs, len) : 0;
                    if (fs > d)
                        truncate(p.c_str(), static_cast<off_t>(d));
                    planned[i].done = d;
                }
            } else {
                removeAllParts(t->rec);
                std::string e;
                store.clearSegments(t->id, e);
                for (auto& s : planned)
                    s.done = 0;
            }

            t->segs = planned;
            size_t nseg = t->segs.size();
            t->segDone.reset(new std::atomic<int64_t>[nseg]);
            t->segFinished.reset(new std::atomic<bool>[nseg]);
            int64_t sumDone = 0;
            for (size_t i = 0; i < nseg; i++) {
                t->segDone[i].store(t->segs[i].done);
                t->segFinished[i].store(false);
                sumDone += t->segs[i].done;
            }
            t->downloaded.store(sumDone);
            t->rec.downloaded = sumDone;
            t->rec.status = DownloadStatus::Active;
            t->rec.error.clear();
            {
                std::string e;
                store.saveSegments(t->id, t->segs, e);
                store.updateDownload(t->rec, e);
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                auto it = views.find(t->id);
                if (it != views.end()) {
                    it->second.status = DownloadStatus::Active;
                    it->second.error.clear();
                    it->second.totalSize = t->rec.totalSize;
                    it->second.downloaded = sumDone;
                    it->second.segments = static_cast<int>(nseg);
                    it->second.connections = static_cast<int>(nseg);
                    it->second.progressPermille =
                        progressPermille(sumDone, t->rec.totalSize, false);
                }
            }

            std::vector<std::thread> workers;
            for (size_t i = 0; i < nseg; i++) {
                if (t->segs[i].end >= 0) {
                    int64_t len = t->segs[i].end - t->segs[i].start + 1;
                    if (t->segs[i].done >= len) {
                        t->segFinished[i].store(true);
                        continue;
                    }
                }
                int idx = static_cast<int>(i);
                workers.emplace_back([this, t, idx]() { this->runSegment(t, idx); });
            }
            for (auto& w : workers)
                w.join();
        }

        if (t->cancel.load()) {
            finalizeCanceled(t);
            return;
        }
        if (t->pause.load()) {
            finalizePaused(t);
            return;
        }
        if (t->fatal.load()) {
            finalizeError(t, t->getError());
            return;
        }
        if (!probeDone) {
            finalizeError(t, "descarga interrumpida");
            return;
        }
        bool allDone = true;
        for (size_t i = 0; i < t->segs.size(); i++) {
            if (!t->segFinished[i].load()) {
                allDone = false;
                break;
            }
        }
        if (!allDone) {
            finalizeError(t, "descarga incompleta");
            return;
        }
        finalizeCompleted(t);
    }

    void schedulerLoop()
    {
        std::map<int64_t, std::pair<uint64_t, int64_t>> prev;
        uint64_t lastPersist = dcm::monotonicMs();
        while (!stop.load()) {
            dcm::sleepMs(kProbeIntervalMs);
            if (stop.load())
                break;
            Config c = getConfig();
            uint64_t now = dcm::monotonicMs();
            std::vector<std::shared_ptr<TaskShared>> toLaunch;
            std::vector<std::pair<int64_t, int64_t>> toPersist;
            {
                std::lock_guard<std::mutex> lk(mu);
                std::map<int64_t, std::pair<uint64_t, int64_t>> nextPrev;
                for (auto& kv : tasks) {
                    TaskShared& t = *kv.second;
                    auto vit = views.find(kv.first);
                    if (vit == views.end())
                        continue;
                    DownloadView& v = vit->second;
                    int64_t dl = t.downloaded.load();
                    v.downloaded = dl;
                    v.totalSize = t.rec.totalSize;
                    v.activeSegments = t.activeSegments.load();
                    v.progressPermille = progressPermille(dl, v.totalSize, false);
                    auto it = prev.find(kv.first);
                    float bps = 0.0f;
                    if (it != prev.end()) {
                        uint64_t dt = now > it->second.first ? now - it->second.first : 0;
                        int64_t db = dl - it->second.second;
                        if (dt > 0 && db >= 0)
                            bps = static_cast<float>(static_cast<double>(db) * 1000.0 /
                                                     static_cast<double>(dt));
                    }
                    v.speedBps = v.speedBps * 0.5f + bps * 0.5f;
                    nextPrev[kv.first] = {now, dl};
                }
                prev.swap(nextPrev);
                for (auto& kv : views) {
                    if (tasks.find(kv.first) == tasks.end()) {
                        kv.second.speedBps = 0.0f;
                        kv.second.activeSegments = 0;
                    }
                }
                while (static_cast<int>(tasks.size()) < c.maxConcurrent) {
                    int64_t pick = -1;
                    for (auto& kv : views) {
                        if (kv.second.status == DownloadStatus::Queued &&
                            tasks.find(kv.first) == tasks.end()) {
                            pick = kv.first;
                            break;
                        }
                    }
                    if (pick < 0)
                        break;
                    DownloadRecord rec;
                    std::string e;
                    if (!store.getDownload(pick, rec, e)) {
                        views[pick].status = DownloadStatus::Error;
                        views[pick].error = e;
                        continue;
                    }
                    store.setStatus(pick, DownloadStatus::Active, "", e);
                    rec.status = DownloadStatus::Active;
                    rec.error.clear();
                    auto t = std::make_shared<TaskShared>();
                    t->id = pick;
                    t->rec = rec;
                    t->downloaded.store(rec.downloaded);
                    views[pick].status = DownloadStatus::Active;
                    views[pick].error.clear();
                    tasks[pick] = t;
                    toLaunch.push_back(t);
                }
                if (now - lastPersist >= 1000) {
                    lastPersist = now;
                    for (auto& kv : tasks)
                        toPersist.push_back({kv.first, kv.second->downloaded.load()});
                }
            }
            for (auto& p : toPersist) {
                std::string e;
                store.updateProgress(p.first, p.second, e);
            }
            for (auto& t : toLaunch) {
                std::thread([this, t]() {
                    this->runTask(t);
                    std::lock_guard<std::mutex> lk(mu);
                    auto it = tasks.find(t->id);
                    if (it != tasks.end() && it->second == t) {
                        tasks.erase(it);
                        auto vit = views.find(t->id);
                        if (vit != views.end())
                            vit->second.speedBps = 0.0f;
                    }
                }).detach();
            }
        }
    }
};

DownloadEngine::DownloadEngine() = default;

DownloadEngine::~DownloadEngine()
{
    shutdown();
}

bool DownloadEngine::init(const std::string& dbPath, const Config& cfgIn, std::string& err)
{
    if (impl_ != nullptr) {
        err = "el motor ya esta iniciado";
        return false;
    }
    Config c = cfgIn;
    c.clamp();
    if (c.downloadDir.empty())
        c.downloadDir = dcm::defaultDownloadDir();
    if (!dcm::ensureDir(c.downloadDir)) {
        err = "no se pudo crear la carpeta de descargas: " + c.downloadDir;
        return false;
    }
    if (!httpGlobalInit(err))
        return false;

    Impl* im = new Impl();
    im->cfg = c;
    if (!im->store.open(dbPath, err)) {
        delete im;
        httpGlobalShutdown();
        return false;
    }
    std::vector<DownloadRecord> recs = im->store.listDownloads();
    for (auto& rec : recs) {
        if (rec.status == DownloadStatus::Active) {
            if (c.resumeOnStart) {
                rec.status = DownloadStatus::Queued;
                rec.error.clear();
            } else {
                rec.status = DownloadStatus::Paused;
            }
            std::string e;
            im->store.setStatus(rec.id, rec.status, rec.error, e);
        }
        DownloadView v;
        v.id = rec.id;
        v.url = rec.url;
        v.fileName = rec.fileName;
        v.destPath = rec.destPath;
        v.error = rec.error;
        v.totalSize = rec.totalSize;
        v.downloaded = rec.downloaded;
        v.status = rec.status;
        v.segments = rec.segments;
        v.connections = rec.connections;
        v.progressPermille = progressPermille(rec.downloaded, rec.totalSize,
                                              rec.status == DownloadStatus::Completed);
        im->views[rec.id] = v;
    }
    im->inited = true;
    im->stop.store(false);
    try {
        im->scheduler = std::thread([im]() { im->schedulerLoop(); });
    } catch (const std::exception& e) {
        err = std::string("no se pudo crear el hilo del planificador: ") + e.what();
        delete im;
        httpGlobalShutdown();
        return false;
    } catch (...) {
        err = "no se pudo crear el hilo del planificador";
        delete im;
        httpGlobalShutdown();
        return false;
    }
    impl_ = im;
    return true;
}

void DownloadEngine::shutdown()
{
    if (impl_ == nullptr)
        return;
    Impl* im = impl_;
    impl_ = nullptr;
    im->stop.store(true);
    if (im->scheduler.joinable())
        im->scheduler.join();
    {
        std::lock_guard<std::mutex> lk(im->mu);
        for (auto& kv : im->tasks)
            kv.second->pause.store(true);
    }
    uint64_t deadline = dcm::monotonicMs() + 30000;
    while (true) {
        bool empty;
        {
            std::lock_guard<std::mutex> lk(im->mu);
            empty = im->tasks.empty();
        }
        if (empty)
            break;
        if (dcm::monotonicMs() >= deadline)
            break;
        dcm::sleepMs(20);
    }
    im->store.close();
    httpGlobalShutdown();
    delete im;
}

void DownloadEngine::updateConfig(const Config& cfg)
{
    if (impl_ == nullptr)
        return;
    Config c = cfg;
    c.clamp();
    if (c.downloadDir.empty())
        c.downloadDir = dcm::defaultDownloadDir();
    dcm::ensureDir(c.downloadDir);
    std::lock_guard<std::mutex> lk(impl_->configMu);
    impl_->cfg = c;
}

Config DownloadEngine::config() const
{
    if (impl_ == nullptr) {
        Config c;
        c.clamp();
        return c;
    }
    return impl_->getConfig();
}

int64_t DownloadEngine::addDownload(const DownloadRequest& req, std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return -1;
    }
    if (!dcm::isValidHttpUrl(req.url)) {
        err = "URL no valida (solo http/https)";
        return -1;
    }
    Config c = impl_->getConfig();
    std::string fileName = req.fileName.empty() ? dcm::urlFileName(req.url) : req.fileName;
    fileName = sanitizeFileName(fileName);
    std::string destDir = req.destDir.empty() ? c.downloadDir : req.destDir;
    if (destDir.empty())
        destDir = dcm::defaultDownloadDir();
    if (!dcm::ensureDir(destDir)) {
        err = "no se pudo crear la carpeta destino: " + destDir;
        return -1;
    }
    int conns = req.connections > 0 ? req.connections : c.segmentsPerDownload;
    if (conns < 1)
        conns = 1;
    if (conns > 32)
        conns = 32;

    std::lock_guard<std::mutex> lk(impl_->mu);
    std::string destPath;
    std::string stem = fileName;
    std::string ext;
    size_t dot = fileName.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        stem = fileName.substr(0, dot);
        ext = fileName.substr(dot);
    }
    for (int n = 0; n < 10000; n++) {
        std::string candidate = dcm::joinPath(destDir, n == 0 ? fileName : stem + " (" + std::to_string(n) + ")" + ext);
        bool taken = dcm::fileExists(candidate);
        if (!taken) {
            for (auto& kv : impl_->views) {
                if (kv.second.destPath == candidate) {
                    taken = true;
                    break;
                }
            }
        }
        if (!taken) {
            destPath = candidate;
            break;
        }
    }
    if (destPath.empty()) {
        err = "no se encontro un nombre libre en la carpeta destino";
        return -1;
    }

    DownloadRecord rec;
    rec.url = req.url;
    rec.destPath = destPath;
    rec.fileName = dcm::baseName(destPath);
    rec.totalSize = 0;
    rec.downloaded = 0;
    rec.status = DownloadStatus::Queued;
    rec.segments = conns;
    rec.connections = conns;
    rec.speedLimitKBps = req.speedLimitKBps;
    rec.createdAt = static_cast<int64_t>(dcm::nowUnix());
    rec.completedAt = 0;
    rec.resumable = false;
    if (!impl_->store.insertDownload(rec, err))
        return -1;

    DownloadView v;
    v.id = rec.id;
    v.url = rec.url;
    v.fileName = rec.fileName;
    v.destPath = rec.destPath;
    v.totalSize = 0;
    v.downloaded = 0;
    v.status = DownloadStatus::Queued;
    v.segments = conns;
    v.connections = conns;
    impl_->views[rec.id] = v;
    return rec.id;
}

bool DownloadEngine::pause(int64_t id, std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return false;
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto tit = impl_->tasks.find(id);
    auto vit = impl_->views.find(id);
    if (vit == impl_->views.end()) {
        err = "descarga no encontrada";
        return false;
    }
    if (tit != impl_->tasks.end()) {
        tit->second->pause.store(true);
        if (vit->second.status == DownloadStatus::Active ||
            vit->second.status == DownloadStatus::Queued) {
            vit->second.status = DownloadStatus::Paused;
            vit->second.error.clear();
            vit->second.speedBps = 0.0f;
            vit->second.activeSegments = 0;
        }
        return true;
    }
    if (vit->second.status == DownloadStatus::Queued) {
        if (!impl_->store.setStatus(id, DownloadStatus::Paused, "", err))
            return false;
        vit->second.status = DownloadStatus::Paused;
        vit->second.error.clear();
        return true;
    }
    err = "la descarga no esta activa";
    return false;
}

bool DownloadEngine::resume(int64_t id, std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return false;
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto vit = impl_->views.find(id);
    if (vit == impl_->views.end()) {
        err = "descarga no encontrada";
        return false;
    }
    auto tit = impl_->tasks.find(id);
    if (tit != impl_->tasks.end()) {
        tit->second->pause.store(false);
        if (vit->second.status == DownloadStatus::Paused) {
            vit->second.status = DownloadStatus::Active;
            vit->second.error.clear();
        }
        return true;
    }
    DownloadStatus st = vit->second.status;
    if (st == DownloadStatus::Paused || st == DownloadStatus::Error ||
        st == DownloadStatus::Queued) {
        if (!impl_->store.setStatus(id, DownloadStatus::Queued, "", err))
            return false;
        vit->second.status = DownloadStatus::Queued;
        vit->second.error.clear();
        vit->second.speedBps = 0.0f;
        return true;
    }
    err = "la descarga ya finalizo";
    return false;
}

bool DownloadEngine::cancel(int64_t id, std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return false;
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto tit = impl_->tasks.find(id);
    if (tit != impl_->tasks.end()) {
        tit->second->cancel.store(true);
        return true;
    }
    auto vit = impl_->views.find(id);
    if (vit == impl_->views.end()) {
        err = "descarga no encontrada";
        return false;
    }
    DownloadRecord rec;
    if (!impl_->store.getDownload(id, rec, err))
        return false;
    impl_->removeAllParts(rec);
    std::string e;
    impl_->store.clearSegments(id, e);
    impl_->store.deleteHistoryForDownload(id, e);
    impl_->store.deleteDownload(id, e);
    impl_->views.erase(id);
    return true;
}

bool DownloadEngine::removeRecord(int64_t id, bool deleteFile, std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return false;
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (impl_->tasks.find(id) != impl_->tasks.end()) {
        err = "la descarga esta activa; pausala o cancelala primero";
        return false;
    }
    DownloadRecord rec;
    if (!impl_->store.getDownload(id, rec, err))
        return false;
    if (deleteFile)
        dcm::removeFile(rec.destPath);
    impl_->removeAllParts(rec);
    std::string e;
    impl_->store.clearSegments(id, e);
    impl_->store.deleteHistoryForDownload(id, e);
    impl_->store.deleteDownload(id, err);
    impl_->views.erase(id);
    return true;
}

std::vector<DownloadView> DownloadEngine::snapshot() const
{
    std::vector<DownloadView> out;
    if (impl_ == nullptr)
        return out;
    std::lock_guard<std::mutex> lk(impl_->mu);
    out.reserve(impl_->views.size());
    for (auto& kv : impl_->views)
        out.push_back(kv.second);
    return out;
}

bool DownloadEngine::getView(int64_t id, DownloadView& out) const
{
    if (impl_ == nullptr)
        return false;
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto it = impl_->views.find(id);
    if (it == impl_->views.end())
        return false;
    out = it->second;
    return true;
}

std::vector<HistoryRecord> DownloadEngine::history() const
{
    if (impl_ == nullptr)
        return {};
    return impl_->store.listHistory();
}

bool DownloadEngine::clearHistory(std::string& err)
{
    if (impl_ == nullptr) {
        err = "el motor no esta iniciado";
        return false;
    }
    return impl_->store.clearHistory(err);
}

bool DownloadEngine::waitForIdle(int timeoutMs)
{
    if (impl_ == nullptr)
        return true;
    uint64_t deadline = dcm::monotonicMs() + static_cast<uint64_t>(timeoutMs > 0 ? timeoutMs : 0);
    for (;;) {
        bool idle;
        {
            std::lock_guard<std::mutex> lk(impl_->mu);
            idle = impl_->tasks.empty();
            if (idle) {
                for (auto& kv : impl_->views) {
                    DownloadStatus st = kv.second.status;
                    if (st == DownloadStatus::Queued || st == DownloadStatus::Active) {
                        idle = false;
                        break;
                    }
                }
            }
        }
        if (idle)
            return true;
        if (dcm::monotonicMs() >= deadline)
            return false;
        dcm::sleepMs(20);
    }
}
