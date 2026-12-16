#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

struct HttpRequest {
    std::string url;
    std::string method = "GET";
    std::vector<std::pair<std::string, std::string>> headers;
    int timeoutMs = 15000;
    bool followRedirects = true;
    bool tlsVerify = true;
    std::string caFile;
    std::string userAgent = "DCM1DM+/0.90 (PS4)";
};

struct HttpResponseHead {
    int status = 0;
    std::string finalUrl;
    std::vector<std::pair<std::string, std::string>> headers;

    const std::string* findHeader(const std::string& name) const
    {
        for (const auto& h : headers) {
            if (h.first.size() != name.size())
                continue;
            bool same = true;
            for (size_t i = 0; i < name.size(); i++) {
                char a = h.first[i], b = name[i];
                if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
                if (a != b) { same = false; break; }
            }
            if (same)
                return &h.second;
        }
        return nullptr;
    }
};

class HttpClient {
public:
    struct Impl;

    HttpClient();
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    // Abre la peticion y deja listo el cuerpo (sigue redirecciones si esta activado).
    bool open(const HttpRequest& req, HttpResponseHead& head, std::string& err);
    // >0 bytes leidos, 0 fin del cuerpo, -1 error.
    long read(char* buf, size_t cap, std::string& err);
    void close();
    bool isOpen() const { return impl_ != nullptr; }

private:
    Impl* impl_ = nullptr;
};

bool httpGlobalInit(std::string& err);
void httpGlobalShutdown();
