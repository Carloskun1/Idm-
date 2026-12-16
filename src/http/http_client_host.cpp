#include "http/http_client.h"

#ifndef __ORBIS__

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "core/platform.h"
#include "core/url.h"

namespace {

std::string lowerCopy(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trimCopy(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
        b--;
    return s.substr(a, b - a);
}

bool isIpLiteral(const std::string& host)
{
    struct in_addr v4;
    struct in6_addr v6;
    return inet_pton(AF_INET, host.c_str(), &v4) == 1 || inet_pton(AF_INET6, host.c_str(), &v6) == 1;
}

int waitSocket(int fd, short events, int timeoutMs)
{
    if (timeoutMs < 0)
        timeoutMs = 0;
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    for (;;) {
        int r = poll(&pfd, 1, timeoutMs);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return r;
        if (pfd.revents & (POLLERR | POLLNVAL))
            return -1;
        return 1;
    }
}

int remainingMs(uint64_t deadline)
{
    uint64_t now = dcm::monotonicMs();
    if (now >= deadline)
        return 0;
    return static_cast<int>(deadline - now);
}

std::string sslErrorText(SSL* ssl, int ret)
{
    unsigned long e = ERR_get_error();
    if (e != 0) {
        char buf[256];
        ERR_error_string_n(e, buf, sizeof(buf));
        return std::string(buf);
    }
    if (ssl != nullptr) {
        long vr = SSL_get_verify_result(ssl);
        if (vr != X509_V_OK)
            return std::string("certificado TLS rechazado: ") + X509_verify_cert_error_string(vr);
    }
    if (ret == 0)
        return "conexion TLS cerrada por el servidor";
    return "error TLS";
}

} // namespace

struct HttpClient::Impl {
    int fd = -1;
    SSL_CTX* ctx = nullptr;
    SSL* ssl = nullptr;
    bool tls = false;
    bool verify = true;
    bool methodHead = false;
    bool chunked = false;
    bool hasLength = false;
    bool eof = false;
    bool chunkDone = false;
    bool needChunkCrlf = false;
    long long remaining = 0;
    long long chunkRemaining = 0;
    std::string host;
    int timeoutMs = 15000;
    std::string buf;
    size_t bufPos = 0;
};

namespace {

int connectTcp(const std::string& host, int port, int timeoutMs, std::string& err)
{
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char portStr[16];
    std::snprintf(portStr, sizeof(portStr), "%d", port);
    struct addrinfo* res = nullptr;
    int gai = getaddrinfo(host.c_str(), portStr, &hints, &res);
    if (gai != 0) {
        err = std::string("DNS: ") + gai_strerror(gai);
        return -1;
    }
    int fd = -1;
    for (struct addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0)
            continue;
        int flags = fcntl(s, F_GETFL, 0);
        if (flags >= 0)
            fcntl(s, F_SETFL, flags | O_NONBLOCK);
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (rc == 0) {
            fd = s;
            break;
        }
        if (errno == EINPROGRESS) {
            int w = waitSocket(s, POLLOUT, timeoutMs);
            if (w > 0) {
                int soErr = 0;
                socklen_t len = sizeof(soErr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &len);
                if (soErr == 0) {
                    fd = s;
                    break;
                }
                errno = soErr;
            } else if (w == 0) {
                err = "timeout conectando con " + host;
            }
        }
        close(s);
    }
    freeaddrinfo(res);
    if (fd < 0 && err.empty())
        err = "no se pudo conectar con " + host + ": " + std::strerror(errno);
    return fd;
}

SSL_CTX* makeTlsContext(const HttpRequest& req, std::string& err)
{
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (ctx == nullptr) {
        err = "OpenSSL: no se pudo crear el contexto TLS";
        return nullptr;
    }
    if (req.tlsVerify) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
        if (!req.caFile.empty()) {
            if (SSL_CTX_load_verify_locations(ctx, req.caFile.c_str(), nullptr) != 1) {
                err = "TLS: no se pudo cargar la CA " + req.caFile;
                SSL_CTX_free(ctx);
                return nullptr;
            }
        } else {
            SSL_CTX_set_default_verify_paths(ctx);
        }
    } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
    }
    return ctx;
}

bool tlsHandshake(HttpClient::Impl* im, int timeoutMs, std::string& err)
{
    SSL* ssl = SSL_new(im->ctx);
    if (ssl == nullptr) {
        err = "OpenSSL: SSL_new fallo";
        return false;
    }
    im->ssl = ssl;
    SSL_set_fd(ssl, im->fd);
    bool isIp = isIpLiteral(im->host);
    if (!isIp)
        SSL_set_tlsext_host_name(ssl, im->host.c_str());
    if (im->verify) {
        if (isIp)
            X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), im->host.c_str());
        else
            SSL_set1_host(ssl, im->host.c_str());
    }
    uint64_t deadline = dcm::monotonicMs() + static_cast<uint64_t>(timeoutMs);
    for (;;) {
        int r = SSL_connect(ssl);
        if (r == 1)
            return true;
        int e = SSL_get_error(ssl, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            int rem = remainingMs(deadline);
            if (rem <= 0) {
                err = "TLS: timeout en handshake";
                return false;
            }
            if (waitSocket(im->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, rem) <= 0) {
                err = "TLS: timeout en handshake";
                return false;
            }
            continue;
        }
        err = "TLS: " + sslErrorText(ssl, r);
        return false;
    }
}

bool sendAll(HttpClient::Impl* im, const char* data, size_t len, int timeoutMs, std::string& err)
{
    uint64_t deadline = dcm::monotonicMs() + static_cast<uint64_t>(timeoutMs);
    size_t sent = 0;
    while (sent < len) {
        int rem = remainingMs(deadline);
        if (rem <= 0) {
            err = "timeout enviando peticion HTTP";
            return false;
        }
        if (!im->tls) {
            ssize_t n = send(im->fd, data + sent, len - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && (errno == EINTR))
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (waitSocket(im->fd, POLLOUT, rem) <= 0) {
                    err = "timeout enviando peticion HTTP";
                    return false;
                }
                continue;
            }
            err = std::string("send: ") + std::strerror(errno);
            return false;
        } else {
            int n = SSL_write(im->ssl, data + sent, static_cast<int>(len - sent));
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            int e = SSL_get_error(im->ssl, n);
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                if (waitSocket(im->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, rem) <= 0) {
                    err = "timeout enviando peticion HTTP";
                    return false;
                }
                continue;
            }
            err = "TLS envio: " + sslErrorText(im->ssl, n);
            return false;
        }
    }
    return true;
}

// 0 = EOF, -1 = error, >0 = bytes
long rawRead(HttpClient::Impl* im, char* out, size_t cap, int timeoutMs, std::string& err)
{
    uint64_t deadline = dcm::monotonicMs() + static_cast<uint64_t>(timeoutMs);
    for (;;) {
        int rem = remainingMs(deadline);
        if (rem <= 0) {
            err = "timeout de lectura";
            return -1;
        }
        if (!im->tls) {
            ssize_t n = recv(im->fd, out, cap, 0);
            if (n > 0)
                return static_cast<long>(n);
            if (n == 0)
                return 0;
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int w = waitSocket(im->fd, POLLIN, rem);
                if (w < 0) {
                    err = std::string("poll: ") + std::strerror(errno);
                    return -1;
                }
                if (w == 0) {
                    err = "timeout de lectura";
                    return -1;
                }
                continue;
            }
            err = std::string("recv: ") + std::strerror(errno);
            return -1;
        }
        int n = SSL_read(im->ssl, out, static_cast<int>(cap));
        if (n > 0)
            return n;
        int e = SSL_get_error(im->ssl, n);
        if (e == SSL_ERROR_ZERO_RETURN)
            return 0;
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            int w = waitSocket(im->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, rem);
            if (w <= 0) {
                err = "timeout de lectura TLS";
                return -1;
            }
            continue;
        }
        if (e == SSL_ERROR_SYSCALL && n == 0)
            return 0;
        err = "TLS lectura: " + sslErrorText(im->ssl, n);
        return -1;
    }
}

long readBuffered(HttpClient::Impl* im, char* out, size_t cap, int timeoutMs, std::string& err)
{
    if (im->bufPos < im->buf.size()) {
        size_t avail = im->buf.size() - im->bufPos;
        size_t n = std::min(avail, cap);
        std::memcpy(out, im->buf.data() + im->bufPos, n);
        im->bufPos += n;
        if (im->bufPos >= im->buf.size()) {
            im->buf.clear();
            im->bufPos = 0;
        }
        return static_cast<long>(n);
    }
    return rawRead(im, out, cap, timeoutMs, err);
}

bool readExact(HttpClient::Impl* im, char* out, size_t len, int timeoutMs, std::string& err)
{
    size_t got = 0;
    while (got < len) {
        long n = readBuffered(im, out + got, len - got, timeoutMs, err);
        if (n < 0)
            return false;
        if (n == 0) {
            err = "conexion cerrada inesperadamente";
            return false;
        }
        got += static_cast<size_t>(n);
    }
    return true;
}

bool isRedirectStatus(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

bool readResponseHead(HttpClient::Impl* im, HttpResponseHead& head, const std::string& method, int timeoutMs,
                      std::string& err)
{
    std::string raw;
    char tmp[4096];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos) {
        long n = rawRead(im, tmp, sizeof(tmp), timeoutMs, err);
        if (n < 0)
            return false;
        if (n == 0) {
            err = "conexion cerrada antes de recibir cabeceras";
            return false;
        }
        raw.append(tmp, static_cast<size_t>(n));
        headerEnd = raw.find("\r\n\r\n");
        if (raw.size() > 65536 && headerEnd == std::string::npos) {
            err = "cabeceras HTTP demasiado grandes";
            return false;
        }
    }
    std::string headerPart = raw.substr(0, headerEnd);
    im->buf = raw.substr(headerEnd + 4);
    im->bufPos = 0;

    size_t lineStart = 0;
    bool first = true;
    while (lineStart <= headerPart.size()) {
        size_t nl = headerPart.find("\r\n", lineStart);
        std::string line = headerPart.substr(lineStart, nl == std::string::npos ? std::string::npos : nl - lineStart);
        if (first) {
            first = false;
            // HTTP/1.1 200 OK
            size_t sp = line.find(' ');
            if (sp == std::string::npos) {
                err = "respuesta HTTP invalida";
                return false;
            }
            head.status = std::atoi(line.c_str() + sp + 1);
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
        lineStart = nl + 2;
    }

    if (method == "HEAD" || head.status == 204 || head.status == 304 || (head.status >= 100 && head.status < 200)) {
        im->hasLength = true;
        im->remaining = 0;
        im->eof = true;
        return true;
    }
    const std::string* te = head.findHeader("transfer-encoding");
    if (te != nullptr && lowerCopy(*te).find("chunked") != std::string::npos) {
        im->chunked = true;
        return true;
    }
    const std::string* cl = head.findHeader("content-length");
    if (cl != nullptr && !cl->empty()) {
        char* end = nullptr;
        long long len = std::strtoll(cl->c_str(), &end, 10);
        if (end != cl->c_str() && len >= 0) {
            im->hasLength = true;
            im->remaining = len;
            if (len == 0)
                im->eof = true;
            return true;
        }
    }
    // Sin longitud: leer hasta que el servidor cierre.
    return true;
}

std::string buildRequest(const HttpRequest& req, const dcm::UrlParts& p)
{
    std::string out;
    out.reserve(256);
    out += req.method;
    out += ' ';
    out += p.path;
    out += " HTTP/1.1\r\nHost: ";
    out += p.authority();
    out += "\r\nUser-Agent: ";
    out += req.userAgent.empty() ? std::string("DCM1DM+/0.90 (PS4)") : req.userAgent;
    out += "\r\nAccept: */*\r\nConnection: close\r\n";
    for (const auto& h : req.headers) {
        std::string lname = lowerCopy(h.first);
        if (lname == "host" || lname == "connection" || lname == "user-agent")
            continue;
        out += h.first;
        out += ": ";
        out += h.second;
        out += "\r\n";
    }
    out += "\r\n";
    return out;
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
    if (impl_->ssl != nullptr)
        SSL_free(impl_->ssl);
    if (impl_->ctx != nullptr)
        SSL_CTX_free(impl_->ctx);
    if (impl_->fd >= 0)
        ::close(impl_->fd);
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
        im->host = p.host;
        im->tls = p.tls;
        im->verify = cur.tlsVerify;
        im->methodHead = (cur.method == "HEAD");
        im->timeoutMs = cur.timeoutMs;

        int fd = connectTcp(p.host, p.port, cur.timeoutMs, err);
        if (fd < 0) {
            close();
            return false;
        }
        im->fd = fd;
        if (p.tls) {
            im->ctx = makeTlsContext(cur, err);
            if (im->ctx == nullptr) {
                close();
                return false;
            }
            if (!tlsHandshake(im, cur.timeoutMs, err)) {
                close();
                return false;
            }
        }
        std::string requestText = buildRequest(cur, p);
        if (!sendAll(im, requestText.data(), requestText.size(), cur.timeoutMs, err)) {
            close();
            return false;
        }
        HttpResponseHead curHead;
        curHead.finalUrl = cur.url;
        if (!readResponseHead(im, curHead, cur.method, cur.timeoutMs, err)) {
            close();
            return false;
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

    if (im->chunked) {
        for (;;) {
            if (im->chunkRemaining > 0) {
                size_t want = static_cast<size_t>(std::min<long long>(static_cast<long long>(cap), im->chunkRemaining));
                long n = readBuffered(im, buf, want, im->timeoutMs, err);
                if (n < 0)
                    return -1;
                if (n == 0) {
                    err = "conexion cerrada dentro de un chunk";
                    return -1;
                }
                im->chunkRemaining -= n;
                if (im->chunkRemaining == 0)
                    im->needChunkCrlf = true;
                return n;
            }
            if (im->needChunkCrlf) {
                char crlf[2];
                if (!readExact(im, crlf, 2, im->timeoutMs, err))
                    return -1;
                im->needChunkCrlf = false;
            }
            if (im->chunkDone) {
                im->eof = true;
                return 0;
            }
            std::string line;
            while (line.size() < 64) {
                char c = 0;
                long n = readBuffered(im, &c, 1, im->timeoutMs, err);
                if (n < 0)
                    return -1;
                if (n == 0) {
                    err = "conexion cerrada leyendo tamano de chunk";
                    return -1;
                }
                if (c == '\n')
                    break;
                if (c != '\r')
                    line += c;
            }
            long long sz = 0;
            bool any = false;
            for (char c : line) {
                if (c == ';' || c == ' ')
                    break;
                int v = -1;
                if (c >= '0' && c <= '9') v = c - '0';
                else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                if (v < 0)
                    break;
                any = true;
                sz = (sz << 4) | v;
            }
            if (!any) {
                err = "tamano de chunk invalido";
                return -1;
            }
            if (sz == 0) {
                im->chunkDone = true;
                im->eof = true;
                return 0;
            }
            im->chunkRemaining = sz;
        }
    }

    if (im->hasLength) {
        if (im->remaining <= 0) {
            im->eof = true;
            return 0;
        }
        size_t want = static_cast<size_t>(std::min<long long>(static_cast<long long>(cap), im->remaining));
        long n = readBuffered(im, buf, want, im->timeoutMs, err);
        if (n < 0)
            return -1;
        if (n == 0) {
            err = "conexion cerrada antes de completar Content-Length";
            return -1;
        }
        im->remaining -= n;
        if (im->remaining <= 0)
            im->eof = true;
        return n;
    }

    long n = readBuffered(im, buf, cap, im->timeoutMs, err);
    if (n == 0)
        im->eof = true;
    return n;
}

bool httpGlobalInit(std::string& err)
{
    (void)err;
    signal(SIGPIPE, SIG_IGN);
    return true;
}

void httpGlobalShutdown()
{
}

#endif // !__ORBIS__
