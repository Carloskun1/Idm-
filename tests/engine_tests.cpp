#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "browser/html_parser.h"
#include "browser/page_grabber.h"
#include "config/config.h"
#include "core/diagnostics.h"
#include "core/platform.h"
#include "core/url.h"
#include "log.h"
#include "engine/download_engine.h"
#include "files/file_manager.h"
#include "http/http_client.h"

using namespace dcm;

static int g_checks = 0;
static int g_fails = 0;
static int g_testFails = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            g_testFails++;                                                                \
            g_fails++;                                                                    \
            std::fprintf(stderr, "  FALLO %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                                 \
    } while (0)

#define CHECK_MSG(cond, msg)                                                              \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            g_testFails++;                                                                \
            g_fails++;                                                                    \
            std::fprintf(stderr, "  FALLO %s:%d: %s (%s)\n", __FILE__, __LINE__, #cond,   \
                         std::string(msg).c_str());                                       \
        }                                                                                 \
    } while (0)

struct Env {
    std::string workDir;
    std::string httpBase;
    std::string httpsBase;
    std::string caFile;
};

static Env g_env;

static Config baseConfig()
{
    Config c;
    c.maxConcurrent = 3;
    c.segmentsPerDownload = 4;
    c.speedLimitKBps = 0;
    c.maxRetries = 2;
    c.timeoutSeconds = 10;
    c.resumeOnStart = true;
    c.tlsVerify = true;
    c.userAgent = "DCM1DM-Test/1.0";
    c.caFile.clear();
    return c;
}

static std::string httpGetText(const std::string& url, int* statusOut = nullptr)
{
    HttpRequest req;
    req.url = url;
    req.method = "GET";
    req.timeoutMs = 5000;
    req.tlsVerify = false;
    HttpClient client;
    HttpResponseHead head;
    std::string err;
    if (!client.open(req, head, err))
        return "";
    if (statusOut != nullptr)
        *statusOut = head.status;
    std::string out;
    char buf[4096];
    for (;;) {
        long n = client.read(buf, sizeof(buf), err);
        if (n <= 0)
            break;
        out.append(buf, static_cast<size_t>(n));
    }
    client.close();
    return out;
}

struct PathStats {
    int requests = 0;
    int ranges = 0;
};

static PathStats statsFor(const std::string& base, const std::string& path)
{
    PathStats ps;
    std::string body = httpGetText(base + "/stats");
    std::string key = "\"" + path + "\": {";
    size_t pos = body.find(key);
    if (pos == std::string::npos)
        return ps;
    size_t start = pos + key.size() - 1;
    int depth = 0;
    size_t end = start;
    for (; end < body.size(); end++) {
        if (body[end] == '{')
            depth++;
        else if (body[end] == '}') {
            depth--;
            if (depth == 0)
                break;
        }
    }
    if (end >= body.size())
        return ps;
    std::string entry = body.substr(start, end - start + 1);
    size_t rp = entry.find("\"requests\":");
    if (rp != std::string::npos)
        ps.requests = std::atoi(entry.c_str() + rp + 11);
    size_t gp = entry.find("\"ranges\":");
    if (gp != std::string::npos)
        ps.ranges = std::atoi(entry.c_str() + gp + 9);
    return ps;
}

static void resetStats(const std::string& base)
{
    httpGetText(base + "/reset");
}

static bool fileMatchesPattern(const std::string& path, int64_t expectedSize)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return false;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz != expectedSize) {
        std::fclose(f);
        return false;
    }
    unsigned char buf[8192];
    int64_t off = 0;
    bool ok = true;
    while (off < expectedSize) {
        size_t want = sizeof(buf);
        if (static_cast<int64_t>(want) > expectedSize - off)
            want = static_cast<size_t>(expectedSize - off);
        size_t n = std::fread(buf, 1, want, f);
        if (n != want) {
            ok = false;
            break;
        }
        for (size_t i = 0; i < n; i++) {
            unsigned char exp = static_cast<unsigned char>(
                (static_cast<unsigned long long>(off + static_cast<int64_t>(i)) * 31ULL + 7ULL) & 255ULL);
            if (buf[i] != exp) {
                ok = false;
                break;
            }
        }
        if (!ok)
            break;
        off += static_cast<int64_t>(n);
    }
    std::fclose(f);
    return ok;
}

static bool waitFor(const std::function<bool()>& pred, int timeoutMs)
{
    uint64_t deadline = monotonicMs() + static_cast<uint64_t>(timeoutMs);
    for (;;) {
        if (pred())
            return true;
        if (monotonicMs() >= deadline)
            return false;
        sleepMs(20);
    }
}

struct EngineCase {
    DownloadEngine eng;
    Config cfg;
    std::string dir;
    std::string err;

    bool start(const std::string& name, const Config& base)
    {
        dir = g_env.workDir + "/" + name;
        std::string dl = dir + "/dl";
        ensureDir(dl);
        cfg = base;
        cfg.downloadDir = dl;
        return eng.init(dir + "/dcm.db", cfg, err);
    }

    std::string dlPath(const std::string& file) const
    {
        return dir + "/dl/" + file;
    }

    ~EngineCase() { eng.shutdown(); }
};

static void beginTest(const char* name)
{
    g_testFails = 0;
    std::printf("[test] %s\n", name);
    std::fflush(stdout);
}

static void endTest(const char* name)
{
    if (g_testFails == 0)
        std::printf("  OK\n");
    else
        std::printf("  FALLOS: %d\n", g_testFails);
    std::fflush(stdout);
    (void)name;
}

static int64_t addSimple(DownloadEngine& eng, const std::string& url, const std::string& name,
                         int connections = 0)
{
    DownloadRequest req;
    req.url = url;
    req.fileName = name;
    req.connections = connections;
    std::string err;
    int64_t id = eng.addDownload(req, err);
    if (id < 0)
        std::fprintf(stderr, "  addDownload fallo: %s\n", err.c_str());
    return id;
}

// ---------------------------------------------------------------- tests

static void testConfigAndUrl()
{
    beginTest("config y URL");
    Config c;
    c.maxConcurrent = 999;
    c.segmentsPerDownload = 0;
    c.speedLimitKBps = -5;
    c.maxRetries = 99;
    c.timeoutSeconds = 1;
    c.clamp();
    CHECK(c.maxConcurrent == 30);
    CHECK(c.segmentsPerDownload == 1);
    CHECK(c.speedLimitKBps == 0);
    CHECK(c.maxRetries == 10);
    CHECK(c.timeoutSeconds == 5);
    c.maxConcurrent = 0;
    c.segmentsPerDownload = 999;
    c.maxRetries = -1;
    c.timeoutSeconds = 9999;
    c.clamp();
    CHECK(c.maxConcurrent == 1);
    CHECK(c.segmentsPerDownload == 32);
    CHECK(c.maxRetries == 0);
    CHECK(c.timeoutSeconds == 120);

    Config a = baseConfig();
    a.maxConcurrent = 5;
    a.segmentsPerDownload = 6;
    a.speedLimitKBps = 512;
    a.maxRetries = 4;
    a.timeoutSeconds = 25;
    a.resumeOnStart = false;
    a.tlsVerify = false;
    a.downloadDir = "/tmp/dcm dir";
    a.userAgent = "Agente/1";
    std::string json = configToJson(a);
    Config b;
    std::string err;
    CHECK(configFromJson(json, b, err));
    CHECK(b.maxConcurrent == a.maxConcurrent);
    CHECK(b.segmentsPerDownload == a.segmentsPerDownload);
    CHECK(b.speedLimitKBps == a.speedLimitKBps);
    CHECK(b.maxRetries == a.maxRetries);
    CHECK(b.timeoutSeconds == a.timeoutSeconds);
    CHECK(b.resumeOnStart == a.resumeOnStart);
    CHECK(b.tlsVerify == a.tlsVerify);
    CHECK(b.downloadDir == a.downloadDir);
    CHECK(b.userAgent == a.userAgent);

    std::string cfgPath = g_env.workDir + "/config_test.json";
    CHECK(configSave(cfgPath, a, err));
    Config loaded;
    CHECK(configLoad(cfgPath, loaded, err));
    CHECK(loaded.downloadDir == a.downloadDir);
    CHECK(loaded.maxConcurrent == a.maxConcurrent);
    CHECK(!configFromJson("{ esto no es json", b, err));

    UrlParts p = parseUrl("https://example.com:8443/a/b.txt?x=1#frag");
    CHECK(p.valid);
    CHECK(p.tls);
    CHECK(p.scheme == "https");
    CHECK(p.host == "example.com");
    CHECK(p.port == 8443);
    CHECK(p.path == "/a/b.txt?x=1");
    CHECK(!parseUrl("ftp://example.com/x").valid);
    CHECK(!parseUrl("no-es-url").valid);
    CHECK(resolveUrl("http://h/a/b.html", "../c/d.mp4") == "http://h/c/d.mp4");
    CHECK(resolveUrl("http://h/a/b.html?q=1", "x.png") == "http://h/a/x.png");
    CHECK(resolveUrl("http://h/a", "https://otro/z") == "https://otro/z");
    CHECK(resolveUrl("http://h/dir/", "rel/dos.zip") == "http://h/dir/rel/dos.zip");
    CHECK(urlDecode("hola%20mundo%2B") == "hola mundo+");
    CHECK(urlFileName("http://h/a/b%20c.zip?x=1") == "b c.zip");
    CHECK(urlFileName("http://h/") == "download.bin");
    endTest("config");
}

static void testHtmlAndGrabber()
{
    beginTest("parser HTML y grabber");
    std::string html =
        "<html><head><title>Hola &amp; Adios</title></head><body>"
        "<a href='page2.html'>Pag 2</a>"
        "<a href='/x/y.mp4'>Video</a>"
        "<a href='page2.html'>Duplicado</a>"
        "<a href='javascript:alert(1)'>js</a>"
        "<a href='mailto:a@b.c'>correo</a>"
        "<a href='#ancla'>ancla</a>"
        "</body></html>";
    ParsedPage page = parseHtmlPage(html, "http://ejemplo.com/dir/");
    CHECK(page.title == "Hola & Adios");
    CHECK(page.baseUrl == "http://ejemplo.com/dir/");
    CHECK(page.links.size() == 2);
    if (page.links.size() >= 2) {
        CHECK(page.links[0].url == "http://ejemplo.com/dir/page2.html");
        CHECK(page.links[0].label == "Pag 2");
        CHECK(!page.links[0].isMedia);
        CHECK(page.links[1].url == "http://ejemplo.com/x/y.mp4");
        CHECK(page.links[1].isMedia);
    }
    CHECK(looksLikeMediaUrl("http://a/b/c.MP4?x=1"));
    CHECK(!looksLikeMediaUrl("http://a/b/c.txt"));
    CHECK(htmlEntityDecode("a&#65;&#x42;&lt;&gt;&quot;") == "aAB<>\"");
    ParsedPage page2 = parseHtmlPage(
        "<base href='http://otro.com/sub/'><a href='z.pdf'>PDF</a>", "http://ejemplo.com/");
    CHECK(page2.links.size() == 1);
    if (!page2.links.empty()) {
        CHECK(page2.links[0].url == "http://otro.com/sub/z.pdf");
        CHECK(page2.links[0].isMedia);
    }

    Config cfg = baseConfig();
    GrabResult r = grabPage(cfg, g_env.httpBase + "/html");
    CHECK_MSG(r.ok, r.error);
    CHECK(r.title == "DCM & Test Page");
    auto findLink = [&](const std::string& url) -> const LinkItem* {
        for (auto& l : r.links) {
            if (l.url == url)
                return &l;
        }
        return nullptr;
    };
    const LinkItem* uno = findLink(g_env.httpBase + "/file/uno.bin");
    CHECK_MSG(uno != nullptr, g_env.httpBase + "/file/uno.bin");
    if (uno != nullptr)
        CHECK(uno->label == "Uno");
    const LinkItem* dos = findLink(g_env.httpBase + "/rel/dos.zip");
    CHECK(dos != nullptr);
    if (dos != nullptr) {
        CHECK(dos->label == "Dos relativo");
        CHECK(dos->isMedia);
    }
    const LinkItem* img = findLink(g_env.httpBase + "/img/pic.jpg");
    CHECK(img != nullptr);
    const LinkItem* clip = findLink(g_env.httpBase + "/vid/clip.mp4");
    CHECK(clip != nullptr);
    const LinkItem* raw = findLink(g_env.httpBase + "/ext/archivo.txt");
    CHECK(raw != nullptr);
    int unoCount = 0;
    for (auto& l : r.links) {
        if (l.url == g_env.httpBase + "/file/uno.bin")
            unoCount++;
        CHECK(l.url.find("javascript:") == std::string::npos);
        CHECK(l.url.find("mailto:") == std::string::npos);
    }
    CHECK(unoCount == 1);

    GrabResult bad = grabPage(cfg, g_env.httpBase + "/status404");
    CHECK(!bad.ok);
    CHECK(bad.status == 404);
    CHECK(bad.error.find("404") != std::string::npos);
    endTest("html");
}

static void testSimpleAndSegmented()
{
    beginTest("descarga simple y segmentada");
    resetStats(g_env.httpBase);
    {
        EngineCase ec;
        CHECK(ec.start("simple", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/file/simple.bin?size=100000", "simple.bin", 1);
        CHECK(id > 0);
        CHECK_MSG(ec.eng.waitForIdle(15000), ec.err);
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(v.totalSize == 100000);
        CHECK(v.downloaded == 100000);
        CHECK(v.progressPermille == 1000);
        CHECK(fileMatchesPattern(ec.dlPath("simple.bin"), 100000));
        auto hist = ec.eng.history();
        CHECK(hist.size() == 1);
        if (!hist.empty()) {
            CHECK(hist[0].fileName == "simple.bin");
            CHECK(hist[0].downloadId == id);
            CHECK(hist[0].status == DownloadStatus::Completed);
        }
        // Registro duplicado: nombre distinto automatico
        DownloadRequest req;
        req.url = g_env.httpBase + "/file/simple.bin?size=100000";
        req.fileName = "simple.bin";
        req.connections = 1;
        std::string e;
        int64_t id2 = ec.eng.addDownload(req, e);
        CHECK(id2 > 0);
        if (id2 > 0) {
            CHECK(ec.eng.waitForIdle(15000));
            DownloadView v2;
            CHECK(ec.eng.getView(id2, v2));
            CHECK(v2.fileName != "simple.bin");
            CHECK(fileMatchesPattern(v2.destPath, 100000));
        }
        CHECK(ec.eng.clearHistory(e));
        CHECK(ec.eng.history().empty());
    }

    resetStats(g_env.httpBase);
    {
        EngineCase ec;
        CHECK(ec.start("segmented", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/file/seg.bin?size=1048576", "seg.bin", 4);
        CHECK(id > 0);
        CHECK_MSG(ec.eng.waitForIdle(30000), ec.err);
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(v.totalSize == 1048576);
        CHECK(v.segments == 4);
        CHECK(fileMatchesPattern(ec.dlPath("seg.bin"), 1048576));
        PathStats ps = statsFor(g_env.httpBase, "/file/seg.bin");
        CHECK_MSG(ps.requests >= 5, std::to_string(ps.requests));
        CHECK_MSG(ps.ranges >= 5, std::to_string(ps.ranges));
        // No deben quedar partes
        std::string e;
        auto entries = listDirectory(ec.dir + "/dl", e);
        CHECK(entries.size() == 1);
    }
    endTest("simple/segmented");
}

static void testPauseResumeAndRestart()
{
    beginTest("pausa, reanudacion y reinicio del motor");
    resetStats(g_env.httpBase);
    {
        EngineCase ec;
        CHECK(ec.start("pause", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/slow?size=524288&rate=131072&name=pause.bin",
                               "pause.bin", 2);
        CHECK(id > 0);
        bool gotData = waitFor(
            [&]() {
                DownloadView v;
                return ec.eng.getView(id, v) && v.downloaded >= 65536;
            },
            15000);
        CHECK(gotData);
        std::string e;
        CHECK(ec.eng.pause(id, e));
        CHECK_MSG(ec.eng.waitForIdle(15000), e);
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Paused);
        CHECK(v.downloaded > 0);
        CHECK(v.downloaded < 524288);
        int64_t pausedAt = v.downloaded;
        PathStats beforeResume = statsFor(g_env.httpBase, "/slow");
        CHECK(beforeResume.ranges >= 1);
        CHECK(ec.eng.resume(id, e));
        CHECK_MSG(ec.eng.waitForIdle(30000), e);
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(v.downloaded == 524288);
        CHECK(fileMatchesPattern(ec.dlPath("pause.bin"), 524288));
        PathStats afterResume = statsFor(g_env.httpBase, "/slow");
        CHECK_MSG(afterResume.ranges > beforeResume.ranges,
                  std::to_string(beforeResume.ranges) + " -> " + std::to_string(afterResume.ranges));
        CHECK(pausedAt > 0);
    }

    // Reinicio del motor a mitad de descarga
    resetStats(g_env.httpBase);
    {
        std::string dir = g_env.workDir + "/restart";
        std::string dl = dir + "/dl";
        ensureDir(dl);
        std::string db = dir + "/dcm.db";
        Config cfg = baseConfig();
        cfg.downloadDir = dl;
        int64_t id = -1;
        {
            DownloadEngine eng;
            std::string e;
            CHECK(eng.init(db, cfg, e));
            id = addSimple(eng, g_env.httpBase + "/slow?size=524288&rate=131072&name=restart.bin",
                           "restart.bin", 2);
            CHECK(id > 0);
            bool gotData = waitFor(
                [&]() {
                    DownloadView v;
                    return eng.getView(id, v) && v.downloaded >= 65536;
                },
                15000);
            CHECK(gotData);
            CHECK(eng.pause(id, e));
            CHECK(eng.waitForIdle(15000));
            DownloadView v;
            CHECK(eng.getView(id, v));
            CHECK(v.status == DownloadStatus::Paused);
            CHECK(v.downloaded > 0);
            eng.shutdown();
        }
        {
            DownloadEngine eng;
            std::string e;
            CHECK_MSG(eng.init(db, cfg, e), e);
            auto snap = eng.snapshot();
            CHECK(snap.size() == 1);
            DownloadView v;
            CHECK(eng.getView(id, v));
            CHECK(v.status == DownloadStatus::Paused);
            CHECK(v.downloaded > 0);
            CHECK(eng.resume(id, e));
            CHECK_MSG(eng.waitForIdle(30000), e);
            CHECK(eng.getView(id, v));
            CHECK(v.status == DownloadStatus::Completed);
            CHECK(fileMatchesPattern(dl + "/restart.bin", 524288));
            auto hist = eng.history();
            CHECK(hist.size() == 1);
            eng.shutdown();
        }
    }
    endTest("pause/resume");
}

static void testCancel()
{
    beginTest("cancelar descarga");
    {
        EngineCase ec;
        CHECK(ec.start("cancel", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/slow?size=1048576&rate=131072&name=cancel.bin",
                               "cancel.bin", 2);
        CHECK(id > 0);
        bool gotData = waitFor(
            [&]() {
                DownloadView v;
                return ec.eng.getView(id, v) && v.downloaded >= 32768;
            },
            15000);
        CHECK(gotData);
        std::string e;
        CHECK(ec.eng.cancel(id, e));
        CHECK_MSG(ec.eng.waitForIdle(15000), e);
        DownloadView v;
        CHECK(!ec.eng.getView(id, v));
        CHECK(ec.eng.snapshot().empty());
        auto entries = listDirectory(ec.dir + "/dl", e);
        CHECK(entries.empty());
        CHECK(!pathExists(ec.dlPath("cancel.bin")));
    }
    endTest("cancel");
}

static void testQueue()
{
    beginTest("cola con maxConcurrent=2");
    resetStats(g_env.httpBase);
    EngineCase ec;
    Config cfg = baseConfig();
    cfg.maxConcurrent = 2;
    CHECK(ec.start("queue", cfg));
    int64_t ids[4];
    for (int i = 0; i < 4; i++) {
        ids[i] = addSimple(ec.eng,
                           g_env.httpBase + "/slow?size=196608&rate=196608&name=q" + std::to_string(i) + ".bin",
                           "q" + std::to_string(i) + ".bin", 1);
        CHECK(ids[i] > 0);
    }
    int maxActive = 0;
    uint64_t deadline = monotonicMs() + 30000;
    bool allDone = false;
    while (monotonicMs() < deadline) {
        int active = 0;
        bool done = true;
        auto snap = ec.eng.snapshot();
        for (auto& v : snap) {
            if (v.status == DownloadStatus::Active)
                active++;
            if (v.status != DownloadStatus::Completed && v.status != DownloadStatus::Error)
                done = false;
        }
        if (active > maxActive)
            maxActive = active;
        CHECK_MSG(active <= 2, std::to_string(active));
        if (done) {
            allDone = true;
            break;
        }
        sleepMs(25);
    }
    CHECK(allDone);
    CHECK_MSG(maxActive == 2, std::to_string(maxActive));
    for (int i = 0; i < 4; i++) {
        DownloadView v;
        CHECK(ec.eng.getView(ids[i], v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(fileMatchesPattern(ec.dlPath("q" + std::to_string(i) + ".bin"), 196608));
    }
    endTest("queue");
}

static void testSpeedLimit()
{
    beginTest("limite de velocidad");
    EngineCase ec;
    Config cfg = baseConfig();
    cfg.speedLimitKBps = 128;
    cfg.segmentsPerDownload = 1;
    CHECK(ec.start("ratelimit", cfg));
    uint64_t t0 = monotonicMs();
    int64_t id = addSimple(ec.eng, g_env.httpBase + "/file/rate.bin?size=262144", "rate.bin", 1);
    CHECK(id > 0);
    CHECK_MSG(ec.eng.waitForIdle(20000), ec.err);
    uint64_t elapsed = monotonicMs() - t0;
    DownloadView v;
    CHECK(ec.eng.getView(id, v));
    CHECK(v.status == DownloadStatus::Completed);
    CHECK(fileMatchesPattern(ec.dlPath("rate.bin"), 262144));
    CHECK_MSG(elapsed >= 1200, "tardo " + std::to_string(elapsed) + " ms");
    endTest("ratelimit");
}

static void testHttpVariants()
{
    beginTest("errores HTTP, sin rangos, chunked y redireccion");
    {
        EngineCase ec;
        Config cfg = baseConfig();
        cfg.maxRetries = 0;
        CHECK(ec.start("variants", cfg));
        int64_t id404 = addSimple(ec.eng, g_env.httpBase + "/status404", "no.bin", 1);
        CHECK(id404 > 0);
        CHECK(ec.eng.waitForIdle(10000));
        DownloadView v;
        CHECK(ec.eng.getView(id404, v));
        CHECK(v.status == DownloadStatus::Error);
        CHECK(v.error.find("404") != std::string::npos);

        int64_t idNoRange = addSimple(ec.eng, g_env.httpBase + "/norange/nr.bin?size=65536", "nr.bin", 4);
        CHECK(idNoRange > 0);
        int64_t idChunked = addSimple(ec.eng, g_env.httpBase + "/chunked/ch.bin?size=70000", "ch.bin", 4);
        CHECK(idChunked > 0);
        int64_t idRedir = addSimple(ec.eng, g_env.httpBase + "/redirect?size=50000&name=redir.bin",
                                    "redir.bin", 4);
        CHECK(idRedir > 0);
        CHECK(ec.eng.waitForIdle(20000));
        CHECK(ec.eng.getView(idNoRange, v));
        CHECK_MSG(v.status == DownloadStatus::Completed, v.error);
        CHECK(v.totalSize == 65536);
        CHECK(fileMatchesPattern(ec.dlPath("nr.bin"), 65536));
        CHECK(ec.eng.getView(idChunked, v));
        CHECK_MSG(v.status == DownloadStatus::Completed, v.error);
        CHECK(v.downloaded == 70000);
        CHECK(fileMatchesPattern(ec.dlPath("ch.bin"), 70000));
        CHECK(ec.eng.getView(idRedir, v));
        CHECK_MSG(v.status == DownloadStatus::Completed, v.error);
        CHECK(v.downloaded == 50000);
        CHECK(fileMatchesPattern(ec.dlPath("redir.bin"), 50000));
    }
    endTest("variants");
}

static void testTls()
{
    beginTest("TLS con CA correcta, sin CA y verificacion desactivada");
    CHECK(!g_env.httpsBase.empty());
    {
        EngineCase ec;
        Config cfg = baseConfig();
        cfg.tlsVerify = true;
        cfg.caFile = g_env.caFile;
        CHECK(ec.start("tls_ok", cfg));
        int64_t id = addSimple(ec.eng, g_env.httpsBase + "/file/tls.bin?size=20000", "tls.bin", 1);
        CHECK(id > 0);
        CHECK_MSG(ec.eng.waitForIdle(15000), ec.err);
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK_MSG(v.status == DownloadStatus::Completed, v.error);
        CHECK(fileMatchesPattern(ec.dlPath("tls.bin"), 20000));
    }
    {
        EngineCase ec;
        Config cfg = baseConfig();
        cfg.maxRetries = 0;
        cfg.tlsVerify = true;
        cfg.caFile.clear();
        CHECK(ec.start("tls_bad", cfg));
        int64_t id = addSimple(ec.eng, g_env.httpsBase + "/file/tlsbad.bin?size=1000", "tlsbad.bin", 1);
        CHECK(id > 0);
        CHECK(ec.eng.waitForIdle(10000));
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Error);
        CHECK(!v.error.empty());
        CHECK(!pathExists(ec.dlPath("tlsbad.bin")));
    }
    {
        EngineCase ec;
        Config cfg = baseConfig();
        cfg.maxRetries = 0;
        cfg.tlsVerify = false;
        cfg.caFile.clear();
        CHECK(ec.start("tls_noverify", cfg));
        int64_t id = addSimple(ec.eng, g_env.httpsBase + "/file/tlsnv.bin?size=1000", "tlsnv.bin", 1);
        CHECK(id > 0);
        CHECK(ec.eng.waitForIdle(10000));
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK_MSG(v.status == DownloadStatus::Completed, v.error);
        CHECK(fileMatchesPattern(ec.dlPath("tlsnv.bin"), 1000));
    }
    endTest("tls");
}

static void testFileManagerAndStorage()
{
    beginTest("administrador de archivos");
    std::string base = g_env.workDir + "/files";
    ensureDir(base);
    std::string e;
    std::string sub = base + "/sub";
    CHECK(makeDirectory(sub, e));
    CHECK(isDirectoryPath(sub));
    {
        FILE* f = std::fopen((base + "/a.txt").c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("hola", f);
            std::fclose(f);
        }
        f = std::fopen((base + "/b.bin").c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            for (int i = 0; i < 10; i++)
                std::fputc(i, f);
            std::fclose(f);
        }
    }
    auto entries = listDirectory(base, e);
    CHECK_MSG(entries.size() == 3, std::to_string(entries.size()));
    if (entries.size() == 3) {
        CHECK(entries[0].isDir && entries[0].name == "sub");
        CHECK(!entries[1].isDir && entries[1].name == "a.txt");
        CHECK(entries[2].name == "b.bin");
        CHECK(entries[2].size == 10);
    }
    CHECK(copyFilePath(base + "/a.txt", sub + "/copia.txt", e));
    CHECK(pathExists(sub + "/copia.txt"));
    CHECK(renamePath(sub + "/copia.txt", sub + "/renombrada.txt", e));
    CHECK(!pathExists(sub + "/copia.txt"));
    CHECK(pathExists(sub + "/renombrada.txt"));
    CHECK(deletePath(sub, e));
    CHECK(!pathExists(sub));
    CHECK(freeSpaceBytes(base) >= 0);
    CHECK(formatBytes(0) == "0 B");
    CHECK(formatBytes(2048) == "2.0 KB");
    CHECK(formatBytes(1048576) == "1.0 MB");
    ensureDir(dataDir());
    auto roots = storageRoots();
    bool hasData = false;
    for (auto& r : roots) {
        if (r == dataDir())
            hasData = true;
    }
    CHECK(hasData);
    endTest("files");
}

static void testDiagAndPauseImmediate()
{
    beginTest("log persistente, autodiagnostico y pausa inmediata");
    std::string dir = g_env.workDir + "/diag";
    ensureDir(dir);
    std::string logPath = dir + "/dcm1dm.log";
    dcmLogInit(logPath);
    dcmLog("prueba de registro %d", 42);
    sleepMs(30);
    CHECK(fileExists(logPath));
    {
        std::FILE* f = std::fopen(logPath.c_str(), "rb");
        std::string content;
        if (f != nullptr) {
            char buf[256];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
                content.append(buf, n);
            std::fclose(f);
        }
        CHECK(content.find("prueba de registro 42") != std::string::npos);
    }
    dcmLogInit(logPath);
    dcmLog("segunda sesion");
    CHECK(fileExists(logPath));
    CHECK(fileExists(logPath + ".prev"));
    {
        std::FILE* f = std::fopen((logPath + ".prev").c_str(), "rb");
        std::string content;
        if (f != nullptr) {
            char buf[256];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
                content.append(buf, n);
            std::fclose(f);
        }
        CHECK(content.find("prueba de registro 42") != std::string::npos);
    }
    dcmLogClose();

    // pausa visible de inmediato y reanudacion inmediata
    {
        EngineCase ec;
        CHECK(ec.start("pauseimmediate", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/slow?size=524288&rate=131072&name=imm.bin",
                               "imm.bin", 2);
        CHECK(id > 0);
        CHECK(waitFor(
            [&]() {
                DownloadView v;
                return ec.eng.getView(id, v) && v.downloaded >= 32768;
            },
            15000));
        std::string e;
        CHECK(ec.eng.pause(id, e));
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Paused);
        CHECK(ec.eng.resume(id, e));
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Active);
        CHECK_MSG(ec.eng.waitForIdle(30000), e);
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(fileMatchesPattern(ec.dlPath("imm.bin"), 524288));

        std::vector<DiagItem> items = runSystemDiagnostics(ec.dir, ec.cfg.downloadDir, logPath,
                                                           ec.dir + "/dcm.db");
        CHECK(items.size() == 5);
        CHECK(diagnosticsPassed(items) == static_cast<int>(items.size()));
        CHECK(diagnosticsSummary(items) == "5/5 OK");
    }

    // pausa completada y reanudacion posterior
    {
        EngineCase ec;
        CHECK(ec.start("pausefinal", baseConfig()));
        int64_t id = addSimple(ec.eng, g_env.httpBase + "/slow?size=524288&rate=131072&name=fin.bin",
                               "fin.bin", 2);
        CHECK(id > 0);
        CHECK(waitFor(
            [&]() {
                DownloadView v;
                return ec.eng.getView(id, v) && v.downloaded >= 32768;
            },
            15000));
        std::string e;
        CHECK(ec.eng.pause(id, e));
        CHECK_MSG(ec.eng.waitForIdle(15000), e);
        DownloadView v;
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Paused);
        CHECK(ec.eng.resume(id, e));
        CHECK_MSG(ec.eng.waitForIdle(30000), e);
        CHECK(ec.eng.getView(id, v));
        CHECK(v.status == DownloadStatus::Completed);
        CHECK(fileMatchesPattern(ec.dlPath("fin.bin"), 524288));
    }
    endTest("diag/pausa");
}

static void testPlatformStartupHelpers()
{
    std::printf("[test] arranque seguro (directorios y modulos)\n");
    g_testFails = 0;

    std::string base = joinPath(g_env.workDir, "startup_helpers");
    ensureDir(base);

    std::string nested = joinPath(base, "a/b/c");
    CHECK(ensureDir(nested));
    CHECK(fileExists(nested));
    CHECK(dirWritable(nested));

    std::string blocker = joinPath(base, "archivo");
    std::FILE* f = std::fopen(blocker.c_str(), "wb");
    CHECK(f != nullptr);
    if (f != nullptr) {
        std::fputs("x", f);
        std::fclose(f);
    }
    std::string blocked = joinPath(blocker, "sub");
    CHECK(!ensureDir(blocked));
    CHECK(!dirWritable(blocked));

    struct stat st;
    CHECK(pathStat(blocker, &st));
    CHECK(S_ISREG(st.st_mode));
    CHECK(!pathStat(joinPath(base, "no_existe"), &st));

    std::string e;
    std::string picked = pickWritableDir(nested, joinPath(base, "fallback"), e);
    CHECK(picked == nested);
    CHECK(e.empty());
    CHECK(fileExists(picked));

    std::string fb = joinPath(base, "fallback");
    picked = pickWritableDir(blocked, fb, e);
    CHECK(picked == fb);
    CHECK(!e.empty());
    CHECK(dirWritable(fb));

    picked = pickWritableDir(blocked, blocked, e);
    CHECK(picked.empty());
    CHECK(!e.empty());

    CHECK(!fallbackDataDir().empty());
    e = "previo";
    CHECK(prepareVideoSubsystem(e));
    CHECK(e.empty());
    removeFile(blocker);

    if (g_testFails == 0)
        std::printf("  OK\n");
}

int main()
{
    const char* work = std::getenv("TEST_WORK_DIR");
    const char* httpBase = std::getenv("TEST_HTTP_BASE");
    const char* httpsBase = std::getenv("TEST_HTTPS_BASE");
    const char* caFile = std::getenv("TEST_CA_FILE");
    if (work == nullptr || httpBase == nullptr || httpsBase == nullptr || caFile == nullptr) {
        std::fprintf(stderr, "Faltan variables TEST_WORK_DIR / TEST_HTTP_BASE / TEST_HTTPS_BASE / TEST_CA_FILE\n");
        return 2;
    }
    g_env.workDir = work;
    g_env.httpBase = httpBase;
    g_env.httpsBase = httpsBase;
    g_env.caFile = caFile;
    ensureDir(g_env.workDir);
    std::string e;
    CHECK_MSG(httpGlobalInit(e), e);

    testConfigAndUrl();
    testHtmlAndGrabber();
    testSimpleAndSegmented();
    testPauseResumeAndRestart();
    testCancel();
    testQueue();
    testSpeedLimit();
    testHttpVariants();
    testTls();
    testFileManagerAndStorage();
    testDiagAndPauseImmediate();
    testPlatformStartupHelpers();

    httpGlobalShutdown();
    std::printf("\nRESULTADO: %d comprobaciones, %d fallos\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
