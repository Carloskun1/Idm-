#pragma once

#include <string>
#include <vector>

#include "browser/html_parser.h"
#include "config/config.h"

namespace dcm {

struct GrabResult {
    bool ok = false;
    int status = 0;
    std::string title;
    std::string finalUrl;
    std::vector<LinkItem> links;
    std::string error;
};

GrabResult grabPage(const Config& cfg, const std::string& url);

} // namespace dcm
