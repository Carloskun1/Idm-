#pragma once

#include <string>
#include <vector>

namespace dcm {

struct LinkItem {
    std::string url;
    std::string label;
    bool isMedia = false;
};

struct ParsedPage {
    std::string title;
    std::string baseUrl;
    std::vector<LinkItem> links;
};

bool looksLikeMediaUrl(const std::string& url);
std::string htmlEntityDecode(const std::string& text);
ParsedPage parseHtmlPage(const std::string& html, const std::string& pageUrl);

} // namespace dcm
