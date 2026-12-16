#include "config/config.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/platform.h"

void Config::clamp()
{
    if (maxConcurrent < 1)
        maxConcurrent = 1;
    if (maxConcurrent > 30)
        maxConcurrent = 30;
    if (segmentsPerDownload < 1)
        segmentsPerDownload = 1;
    if (segmentsPerDownload > 32)
        segmentsPerDownload = 32;
    if (speedLimitKBps < 0)
        speedLimitKBps = 0;
    if (maxRetries < 0)
        maxRetries = 0;
    if (maxRetries > 10)
        maxRetries = 10;
    if (timeoutSeconds < 5)
        timeoutSeconds = 5;
    if (timeoutSeconds > 120)
        timeoutSeconds = 120;
    if (downloadDir.empty())
        downloadDir = dcm::defaultDownloadDir();
    if (userAgent.empty())
        userAgent = "DCM1DM+/0.90 (PS4)";
}

static std::string escapeJson(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

std::string configToJson(const Config& cfg)
{
    std::ostringstream os;
    os << "{\n";
    os << "  \"maxConcurrent\": " << cfg.maxConcurrent << ",\n";
    os << "  \"segmentsPerDownload\": " << cfg.segmentsPerDownload << ",\n";
    os << "  \"speedLimitKBps\": " << cfg.speedLimitKBps << ",\n";
    os << "  \"maxRetries\": " << cfg.maxRetries << ",\n";
    os << "  \"timeoutSeconds\": " << cfg.timeoutSeconds << ",\n";
    os << "  \"resumeOnStart\": " << (cfg.resumeOnStart ? "true" : "false") << ",\n";
    os << "  \"tlsVerify\": " << (cfg.tlsVerify ? "true" : "false") << ",\n";
    os << "  \"downloadDir\": \"" << escapeJson(cfg.downloadDir) << "\",\n";
    os << "  \"userAgent\": \"" << escapeJson(cfg.userAgent) << "\",\n";
    os << "  \"caFile\": \"" << escapeJson(cfg.caFile) << "\"\n";
    os << "}\n";
    return os.str();
}

namespace {

struct JsonParser {
    const std::string& s;
    size_t pos = 0;
    std::string err;

    explicit JsonParser(const std::string& src) : s(src) {}

    void skipWs()
    {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
            pos++;
    }

    bool consume(char c)
    {
        skipWs();
        if (pos < s.size() && s[pos] == c) {
            pos++;
            return true;
        }
        return false;
    }

    bool parseString(std::string& out)
    {
        skipWs();
        if (pos >= s.size() || s[pos] != '"') {
            err = "se esperaba cadena JSON";
            return false;
        }
        pos++;
        out.clear();
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"')
                return true;
            if (c == '\\') {
                if (pos >= s.size())
                    break;
                char e = s[pos++];
                switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (pos + 4 > s.size()) {
                        err = "escape \\u incompleto";
                        return false;
                    }
                    unsigned int code = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = s[pos++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                        else { err = "hex invalido en \\u"; return false; }
                    }
                    if (code < 0x80) {
                        out += static_cast<char>(code);
                    } else if (code < 0x800) {
                        out += static_cast<char>(0xC0 | (code >> 6));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    } else {
                        out += static_cast<char>(0xE0 | (code >> 12));
                        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default:
                    err = "escape desconocido";
                    return false;
                }
            } else {
                out += c;
            }
        }
        err = "cadena sin cerrar";
        return false;
    }

    bool parseNumber(double& out)
    {
        skipWs();
        size_t start = pos;
        if (pos < s.size() && (s[pos] == '-' || s[pos] == '+'))
            pos++;
        while (pos < s.size() && (std::isdigit(static_cast<unsigned char>(s[pos])) || s[pos] == '.' ||
                                  s[pos] == 'e' || s[pos] == 'E' || s[pos] == '-' || s[pos] == '+'))
            pos++;
        if (pos == start) {
            err = "se esperaba numero";
            return false;
        }
        std::string num = s.substr(start, pos - start);
        char* end = nullptr;
        out = std::strtod(num.c_str(), &end);
        if (end == nullptr || *end != '\0') {
            err = "numero invalido";
            return false;
        }
        return true;
    }

    bool parseBool(bool& out)
    {
        skipWs();
        if (s.compare(pos, 4, "true") == 0) { pos += 4; out = true; return true; }
        if (s.compare(pos, 5, "false") == 0) { pos += 5; out = false; return true; }
        err = "se esperaba booleano";
        return false;
    }
};

} // namespace

bool configFromJson(const std::string& json, Config& cfg, std::string& err)
{
    JsonParser p(json);
    if (!p.consume('{')) {
        err = "config JSON: se esperaba '{'";
        return false;
    }
    p.skipWs();
    if (p.consume('}')) {
        cfg.clamp();
        return true;
    }
    while (true) {
        std::string key;
        if (!p.parseString(key)) {
            err = "config JSON: " + p.err;
            return false;
        }
        if (!p.consume(':')) {
            err = "config JSON: falta ':'";
            return false;
        }
        p.skipWs();
        if (p.pos >= json.size()) {
            err = "config JSON: fin inesperado";
            return false;
        }
        char c = json[p.pos];
        if (c == '"') {
            std::string v;
            if (!p.parseString(v)) { err = "config JSON: " + p.err; return false; }
            if (key == "downloadDir") cfg.downloadDir = v;
            else if (key == "userAgent") cfg.userAgent = v;
            else if (key == "caFile") cfg.caFile = v;
        } else if (c == 't' || c == 'f') {
            bool b = false;
            if (!p.parseBool(b)) { err = "config JSON: " + p.err; return false; }
            if (key == "resumeOnStart") cfg.resumeOnStart = b;
            else if (key == "tlsVerify") cfg.tlsVerify = b;
        } else if (c == 'n') {
            if (json.compare(p.pos, 4, "null") == 0) {
                p.pos += 4;
            } else {
                err = "config JSON: valor invalido";
                return false;
            }
        } else {
            double num = 0.0;
            if (!p.parseNumber(num)) { err = "config JSON: " + p.err; return false; }
            int iv = static_cast<int>(num);
            if (key == "maxConcurrent") cfg.maxConcurrent = iv;
            else if (key == "segmentsPerDownload") cfg.segmentsPerDownload = iv;
            else if (key == "speedLimitKBps") cfg.speedLimitKBps = iv;
            else if (key == "maxRetries") cfg.maxRetries = iv;
            else if (key == "timeoutSeconds") cfg.timeoutSeconds = iv;
        }
        if (p.consume(','))
            continue;
        if (p.consume('}'))
            break;
        err = "config JSON: se esperaba ',' o '}'";
        return false;
    }
    cfg.clamp();
    return true;
}

bool configLoad(const std::string& path, Config& cfg, std::string& err)
{
    std::ifstream in(path);
    if (!in) {
        // Sin archivo: valores por defecto.
        cfg.clamp();
        return true;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return configFromJson(ss.str(), cfg, err);
}

bool configSave(const std::string& path, const Config& cfg, std::string& err)
{
    std::string dir = dcm::dirName(path);
    if (!dir.empty() && dir != "." && !dcm::ensureDir(dir)) {
        err = "no se pudo crear el directorio de configuracion: " + dir;
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        err = "no se pudo escribir " + path;
        return false;
    }
    out << configToJson(cfg);
    out.flush();
    if (!out) {
        err = "error escribiendo " + path;
        return false;
    }
    return true;
}
