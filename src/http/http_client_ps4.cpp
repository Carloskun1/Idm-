#include "http/http_client.h"

#ifdef __ORBIS__

#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/url.h"
#include "log.h"

// Tamanos de pool para libSceSsl / libSceHttp (valores conservadores).
#ifndef SSL_POOLSIZE
#define SSL_POOLSIZE (256 * 1024)
#endif
#ifndef LIBHTTP_POOLSIZE
#define LIBHTTP_POOLSIZE (512 * 1024)
#endif

namespace {

bool g_httpInited = false;
int32_t g_netMemId = 0;
int32_t g_sslId = 0;
int32_t g_httpId = 0;

std::string lowerCopy(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trimCopy(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
        b--;
    return s.substr(a, b - a);
}

std::string errorCode(const char* what, int32_t rc)
{
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s: 0x%08X", what, static_cast<unsigned int>(rc));
    return std::string(buf);
}

} // namespace

struct HttpClient::Impl {
    int32_t tpl = -1;
    int32_t conn = -1;
    int32_t req = -1;
    int timeoutMs = 15000;
    bool verify = true;
    bool headOnly = false;
    bool hasLength = false;
    bool eof = false;
    long long remaining = 0;
};

namespace {

int32_t sslCallback(int32_t libsslCtxId, uint32_t verifyErr, void* const sslCert[], int32_t certNum, void* userArg)
{
    (void)libsslCtxId;
    (void)sslCert;
    (void)certNum;
    HttpClient::Impl* im = static_cast<HttpClient::Impl*>(userArg);
    if (im != nullptr && im->verify && verifyErr != 0) {
        dcmLog("TLS PS4 rechazo certificado (error 0x%08X)", verifyErr);
        return 0;
    }
    return 1;
}

void parseHeaderBlock(const char* raw, size_t size, HttpResponseHead& head)
{
    std::string block(raw, size);
    size_t pos = 0;
    bool first = true;
    while (pos < block.size()) {
        size_t nl = block.find('\n', pos);
        std::string line = block.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (first) {
            first = false;
            if (line.compare(0, 5, "HTTP/") == 0)
                head.status = std::atoi(line.c_str() + 8);
        } else if (!line.empty()) {
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string name = lowerCopy(trimCopy(line.substr(0, colon)));
                std::string value = trimCopy(line.substr(colon + 1));
                head.headers.emplace_back(name, value);
            }
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
}

bool isRedirectStatus(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

} // namespace

HttpClient::HttpClient() = default;

HttpClient::~HttpClient()
{
    close();
}

void HttpClient::close()
{
    if (impl_ == nullptr)
        return;
    if (impl_->req >= 0)
        sceHttpDeleteRequest(impl_->req);
    if (impl_->conn >= 0)
        sceHttpDeleteConnection(impl_->conn);
    if (impl_->tpl >= 0)
        sceHttpDeleteTemplate(impl_->tpl);
    delete impl_;
    impl_ = nullptr;
}

bool HttpClient::open(const HttpRequest& req, HttpResponseHead& head, std::string& err)
{
    close();
    err.clear();
    head = HttpResponseHead();
    if (!dcm::isValidHttpUrl(req.url)) {
        err = "URL invalida: " + req.url;
        return false;
    }
    if (!g_httpInited) {
        err = "HTTP PS4 no inicializado";
        return false;
    }

    HttpRequest cur = req;
    for (int redirect = 0; redirect <= 5; redirect++) {
        dcm::UrlParts p = dcm::parseUrl(cur.url);
        if (!p.valid) {
            err = "URL invalida: " + cur.url;
            close();
            return false;
        }
        Impl* im = new Impl();
        impl_ = im;
        im->timeoutMs = cur.timeoutMs;
        im->verify = cur.tlsVerify;
        im->headOnly = (cur.method == "HEAD");

        const std::string ua = cur.userAgent.empty() ? std::string("DCM1DM+/0.90 (PS4)") : cur.userAgent;
        im->tpl = sceHttpCreateTemplate(g_httpId, ua.c_str(), ORBIS_HTTP_VERSION_1_1, 1);
        if (im->tpl < 0) {
            err = errorCode("sceHttpCreateTemplate", im->tpl);
            close();
            return false;
        }
        sceHttpsSetSslCallback(im->tpl, sslCallback, im);
        if (cur.timeoutMs > 0) {
            uint32_t usec = static_cast<uint32_t>(cur.timeoutMs) * 1000u;
            int32_t trc = sceHttpSetConnectTimeOut(im->tpl, usec);
            if (trc >= 0)
                trc = sceHttpSetSendTimeOut(im->tpl, usec);
            (void)trc;
        }

        im->conn = sceHttpCreateConnectionWithURL(im->tpl, cur.url.c_str(), 1);
        if (im->conn < 0) {
            err = errorCode("sceHttpCreateConnectionWithURL", im->conn);
            close();
            return false;
        }
        if (cur.method == "HEAD")
            im->req = sceHttpCreateRequestWithURL2(im->conn, "HEAD", cur.url.c_str(), 0);
        else
            im->req = sceHttpCreateRequestWithURL(im->conn, ORBIS_METHOD_GET, cur.url.c_str(), 0);
        if (im->req < 0) {
            err = errorCode("sceHttpCreateRequestWithURL", im->req);
            close();
            return false;
        }
        for (const auto& h : cur.headers) {
            int32_t rc = sceHttpAddRequestHeader(im->req, h.first.c_str(), h.second.c_str(), 0);
            if (rc < 0)
                dcmLog("aviso: cabecera %s rechazada (0x%08X)", h.first.c_str(), static_cast<unsigned int>(rc));
        }
        int32_t rc = sceHttpSendRequest(im->req, nullptr, 0);
        if (rc < 0) {
            err = errorCode("sceHttpSendRequest", rc);
            close();
            return false;
        }

        HttpResponseHead curHead;
        curHead.finalUrl = cur.url;
        int32_t status = 0;
        rc = sceHttpGetStatusCode(im->req, &status);
        if (rc < 0) {
            err = errorCode("sceHttpGetStatusCode", rc);
            close();
            return false;
        }
        curHead.status = status;

        char* rawHeaders = nullptr;
        size_t rawSize = 0;
        if (sceHttpGetAllResponseHeaders(im->req, &rawHeaders, &rawSize) >= 0 && rawHeaders != nullptr && rawSize > 0)
            parseHeaderBlock(rawHeaders, rawSize, curHead);

        int32_t lenType = 0;
        size_t contentLen = 0;
        bool lenOk = sceHttpGetResponseContentLength(im->req, &lenType, &contentLen) >= 0;
        if (lenOk && lenType == ORBIS_HTTP_CONTENTLEN_EXIST && curHead.findHeader("content-length") == nullptr)
            curHead.headers.emplace_back("content-length", std::to_string(contentLen));

        if (im->headOnly || curHead.status == 204 || curHead.status == 304) {
            im->eof = true;
        } else if (lenOk && lenType == ORBIS_HTTP_CONTENTLEN_EXIST) {
            im->hasLength = true;
            im->remaining = static_cast<long long>(contentLen);
            if (im->remaining == 0)
                im->eof = true;
        }

        if (cur.followRedirects && isRedirectStatus(curHead.status)) {
            const std::string* loc = curHead.findHeader("location");
            if (loc != nullptr && !loc->empty()) {
                std::string next = dcm::resolveUrl(cur.url, *loc);
                close();
                cur.url = next;
                if (curHead.status == 303)
                    cur.method = "GET";
                continue;
            }
        }
        head = curHead;
        return true;
    }
    err = "demasiadas redirecciones";
    close();
    return false;
}

long HttpClient::read(char* buf, size_t cap, std::string& err)
{
    if (impl_ == nullptr || cap == 0)
        return 0;
    Impl* im = impl_;
    err.clear();
    if (im->eof)
        return 0;

    size_t want = cap > 65536 ? 65536 : cap;
    if (im->hasLength) {
        if (im->remaining <= 0) {
            im->eof = true;
            return 0;
        }
        if (static_cast<long long>(want) > im->remaining)
            want = static_cast<size_t>(im->remaining);
    }
    int32_t n = sceHttpReadData(im->req, buf, static_cast<uint32_t>(want));
    if (n < 0) {
        err = errorCode("sceHttpReadData", n);
        return -1;
    }
    if (n == 0) {
        if (im->hasLength && im->remaining > 0) {
            err = "conexion cerrada antes de completar Content-Length";
            return -1;
        }
        im->eof = true;
        return 0;
    }
    if (im->hasLength) {
        im->remaining -= n;
        if (im->remaining <= 0)
            im->eof = true;
    }
    return n;
}

bool httpGlobalInit(std::string& err)
{
    if (g_httpInited)
        return true;
    int32_t rc = static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET));
    if (rc < 0) {
        err = errorCode("cargar modulo NET", rc);
        return false;
    }
    rc = static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP));
    if (rc < 0) {
        err = errorCode("cargar modulo HTTP", rc);
        return false;
    }
    rc = static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL));
    if (rc < 0) {
        err = errorCode("cargar modulo SSL", rc);
        return false;
    }
    sceNetInit();
    int32_t memId = sceNetPoolCreate("dcmNetPool", 4 * 1024, 0);
    if (memId < 0) {
        err = errorCode("sceNetPoolCreate", memId);
        return false;
    }
    g_netMemId = memId;
    int32_t sslId = sceSslInit(SSL_POOLSIZE);
    if (sslId < 0) {
        err = errorCode("sceSslInit", sslId);
        sceNetPoolDestroy(g_netMemId);
        return false;
    }
    g_sslId = sslId;
    int32_t httpId = sceHttpInit(g_netMemId, g_sslId, LIBHTTP_POOLSIZE);
    if (httpId < 0) {
        err = errorCode("sceHttpInit", httpId);
        sceSslTerm();
        sceNetPoolDestroy(g_netMemId);
        return false;
    }
    g_httpId = httpId;
    g_httpInited = true;
    return true;
}

void httpGlobalShutdown()
{
    if (!g_httpInited)
        return;
    sceHttpTerm(g_httpId);
    sceSslTerm();
    sceNetPoolDestroy(g_netMemId);
    g_httpInited = false;
}

#endif // __ORBIS__
