#pragma once

#include <string>

namespace dcm {

struct UrlParts {
    std::string scheme;
    std::string host;
    std::string path; // incluye query
    int port = 0;
    bool tls = false;
    bool valid = false;

    std::string authority() const; // host[:puerto]
};

UrlParts parseUrl(const std::string& url);
bool isValidHttpUrl(const std::string& url);
std::string resolveUrl(const std::string& base, const std::string& ref);
std::string urlDecode(const std::string& s);
std::string urlFileName(const std::string& url);

} // namespace dcm
