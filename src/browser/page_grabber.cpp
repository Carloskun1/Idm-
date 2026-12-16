#include "browser/page_grabber.h"

#include "core/url.h"
#include "http/http_client.h"

namespace dcm {

GrabResult grabPage(const Config& cfg, const std::string& url)
{
    GrabResult result;
    if (!isValidHttpUrl(url)) {
        result.error = "URL no valida (solo http/https)";
        return result;
    }
    HttpRequest req;
    req.url = url;
    req.method = "GET";
    req.timeoutMs = cfg.timeoutSeconds * 1000;
    req.followRedirects = true;
    req.tlsVerify = cfg.tlsVerify;
    req.caFile = cfg.caFile;
    req.userAgent = cfg.userAgent;
    req.headers.push_back({"Accept-Encoding", "identity"});

    HttpClient client;
    HttpResponseHead head;
    std::string err;
    if (!client.open(req, head, err)) {
        result.error = err.empty() ? "no se pudo conectar" : err;
        return result;
    }
    result.status = head.status;
    result.finalUrl = head.finalUrl.empty() ? url : head.finalUrl;
    if (head.status < 200 || head.status >= 300) {
        client.close();
        result.error = "HTTP " + std::to_string(head.status);
        return result;
    }

    std::string body;
    constexpr size_t kMaxBytes = 2 * 1024 * 1024;
    char buf[16384];
    while (body.size() < kMaxBytes) {
        size_t want = sizeof(buf);
        if (body.size() + want > kMaxBytes)
            want = kMaxBytes - body.size();
        std::string rerr;
        long n = client.read(buf, want, rerr);
        if (n < 0) {
            client.close();
            result.error = rerr.empty() ? "error leyendo la pagina" : rerr;
            return result;
        }
        if (n == 0)
            break;
        body.append(buf, static_cast<size_t>(n));
    }
    client.close();

    ParsedPage page = parseHtmlPage(body, result.finalUrl);
    result.title = page.title;
    result.links = page.links;
    result.ok = true;
    return result;
}

} // namespace dcm
