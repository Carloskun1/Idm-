#pragma once

#include <string>

struct Config {
    int maxConcurrent = 3;        // 1..30 descargas simultaneas
    int segmentsPerDownload = 8;  // 1..32 segmentos por descarga
    int speedLimitKBps = 0;       // 0 = sin limite global
    int maxRetries = 3;           // 0..10
    int timeoutSeconds = 15;      // 5..120
    bool resumeOnStart = true;
    bool tlsVerify = true;
    std::string downloadDir;
    std::string userAgent = "DCM1DM+/0.90 (PS4)";
    std::string caFile; // opcional: CA propia para TLS (tests en host)

    void clamp();
};

std::string configToJson(const Config& cfg);
bool configFromJson(const std::string& json, Config& cfg, std::string& err);
bool configLoad(const std::string& path, Config& cfg, std::string& err);
bool configSave(const std::string& path, const Config& cfg, std::string& err);
