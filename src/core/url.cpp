#include "core/url.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace dcm {

static std::string toLower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string UrlParts::authority() const
{
    bool defaultPort = (scheme == "http" && port == 80) || (scheme == "https" && port == 443);
    if (defaultPort || port <= 0)
        return host;
    return host + ":" + std::to_string(port);
}

UrlParts parseUrl(const std::string& url)
{
    UrlParts p;
    size_t sep = url.find("://");
    if (sep == std::string::npos || sep == 0)
        return p;
    p.scheme = toLower(url.substr(0, sep));
    if (p.scheme != "http" && p.scheme != "https")
        return p;
    p.tls = (p.scheme == "https");

    size_t authStart = sep + 3;
    size_t pathStart = url.find_first_of("/?#", authStart);
    std::string auth = url.substr(authStart, pathStart == std::string::npos ? std::string::npos : pathStart - authStart);
    std::string rest = pathStart == std::string::npos ? "" : url.substr(pathStart);

    size_t at = auth.rfind('@');
    if (at != std::string::npos)
        auth = auth.substr(at + 1);

    std::string portStr;
    if (!auth.empty() && auth[0] == '[') {
        size_t end = auth.find(']');
        if (end == std::string::npos)
            return p;
        p.host = auth.substr(1, end - 1);
        if (end + 1 < auth.size() && auth[end + 1] == ':')
            portStr = auth.substr(end + 2);
    } else {
        size_t colon = auth.rfind(':');
        if (colon != std::string::npos) {
            p.host = auth.substr(0, colon);
            portStr = auth.substr(colon + 1);
        } else {
            p.host = auth;
        }
    }
    if (p.host.empty())
        return p;

    if (portStr.empty()) {
        p.port = p.tls ? 443 : 80;
    } else {
        char* end = nullptr;
        long port = std::strtol(portStr.c_str(), &end, 10);
        if (end == nullptr || *end != '\0' || port <= 0 || port > 65535)
            return p;
        p.port = static_cast<int>(port);
    }

    size_t hash = rest.find('#');
    if (hash != std::string::npos)
        rest = rest.substr(0, hash);
    if (rest.empty())
        rest = "/";
    else if (rest[0] == '?')
        rest = "/" + rest;
    p.path = rest;
    p.valid = true;
    return p;
}

bool isValidHttpUrl(const std::string& url)
{
    return parseUrl(url).valid;
}

static std::string normalizePath(const std::string& path)
{
    std::string pathPart = path;
    std::string query;
    size_t q = path.find('?');
    if (q != std::string::npos) {
        query = path.substr(q);
        pathPart = path.substr(0, q);
    }
    bool trailingSlash = !pathPart.empty() && pathPart.back() == '/';
    std::vector<std::string> segs;
    size_t pos = 0;
    while (pos <= pathPart.size()) {
        size_t next = pathPart.find('/', pos);
        std::string seg = pathPart.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (seg == "..") {
            if (!segs.empty())
                segs.pop_back();
        } else if (!seg.empty() && seg != ".") {
            segs.push_back(seg);
        }
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    std::string out = "/";
    for (size_t i = 0; i < segs.size(); i++) {
        if (i > 0)
            out += '/';
        out += segs[i];
    }
    if (trailingSlash && out.size() > 1)
        out += '/';
    return out + query;
}

static std::string baseAuthority(const std::string& base, const UrlParts& bp)
{
    size_t sep = base.find("://");
    if (sep == std::string::npos)
        return bp.authority();
    size_t start = sep + 3;
    size_t end = base.find_first_of("/?#", start);
    std::string auth = base.substr(start, end == std::string::npos ? std::string::npos : end - start);
    size_t at = auth.rfind('@');
    if (at != std::string::npos)
        auth = auth.substr(at + 1);
    return auth;
}

std::string resolveUrl(const std::string& base, const std::string& ref)
{
    if (ref.empty())
        return base;
    // Referencia con esquema absoluto.
    size_t schemeSep = ref.find("://");
    if (schemeSep != std::string::npos) {
        size_t firstDelim = ref.find_first_of("/?#");
        if (firstDelim == std::string::npos || schemeSep < firstDelim)
            return ref;
    }
    UrlParts bp = parseUrl(base);
    if (!bp.valid)
        return ref;
    std::string prefix = bp.scheme + "://" + baseAuthority(base, bp);
    if (ref.compare(0, 2, "//") == 0)
        return bp.scheme + ":" + ref;
    if (ref[0] == '#')
        return base.substr(0, base.find('#')) + ref;

    std::string basePath = bp.path;
    size_t baseHash = basePath.find('#');
    if (baseHash != std::string::npos)
        basePath = basePath.substr(0, baseHash);

    if (ref[0] == '/')
        return prefix + normalizePath(ref);
    if (ref[0] == '?') {
        size_t q = basePath.find('?');
        if (q != std::string::npos)
            basePath = basePath.substr(0, q);
        return prefix + basePath + ref;
    }
    size_t slash = basePath.rfind('/');
    std::string dir = slash == std::string::npos ? "/" : basePath.substr(0, slash + 1);
    size_t q = ref.find('?');
    size_t h = ref.find('#');
    size_t cut = std::min(q == std::string::npos ? ref.size() : q, h == std::string::npos ? ref.size() : h);
    std::string refPath = ref.substr(0, cut);
    std::string refSuffix = ref.substr(cut);
    std::string joined = dir + refPath;
    // normalizePath separa la query al final; anadimos el sufijo de la referencia.
    std::string norm = normalizePath(joined);
    if (refSuffix.find('?') != std::string::npos)
        norm = norm + refSuffix;
    return prefix + norm;
}

std::string urlDecode(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char h1 = s[i + 1], h2 = s[i + 2];
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int a = hexVal(h1), b = hexVal(h2);
            if (a >= 0 && b >= 0) {
                out += static_cast<char>((a << 4) | b);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

std::string urlFileName(const std::string& url)
{
    UrlParts p = parseUrl(url);
    std::string path = p.valid ? p.path : url;
    size_t q = path.find('?');
    if (q != std::string::npos)
        path = path.substr(0, q);
    size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    name = urlDecode(name);
    std::string clean;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            clean += '_';
        else
            clean += c;
    }
    if (clean.empty() || clean == "." || clean == "..")
        return "download.bin";
    return clean;
}

} // namespace dcm
