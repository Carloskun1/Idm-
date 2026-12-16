#include "browser/html_parser.h"

#include <algorithm>
#include <cctype>

#include "core/url.h"

namespace dcm {

namespace {

constexpr size_t kMaxLinks = 200;

std::string lowerCopy(const std::string& s)
{
    std::string out = s;
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a]))
        a++;
    while (b > a && isSpace(s[b - 1]))
        b--;
    return s.substr(a, b - a);
}

std::string collapseSpaces(const std::string& s)
{
    std::string out;
    bool prevSpace = false;
    for (char c : s) {
        if (isSpace(c)) {
            if (!prevSpace && !out.empty())
                out += ' ';
            prevSpace = true;
        } else {
            out += c;
            prevSpace = false;
        }
    }
    if (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string stripTags(const std::string& html)
{
    std::string out;
    bool inTag = false;
    for (char c : html) {
        if (c == '<') {
            inTag = true;
            continue;
        }
        if (c == '>') {
            inTag = false;
            continue;
        }
        if (!inTag)
            out += c;
    }
    return htmlEntityDecode(out);
}

bool isSkippedScheme(const std::string& ref)
{
    if (ref.empty())
        return true;
    if (ref[0] == '#')
        return true;
    std::string low = lowerCopy(ref);
    const char* skip[] = {"javascript:", "mailto:", "tel:", "data:", "blob:", "about:"};
    for (const char* p : skip) {
        size_t n = 0;
        while (p[n] != '\0')
            n++;
        if (low.size() >= n && low.compare(0, n, p) == 0)
            return true;
    }
    return false;
}

std::string attrValue(const std::string& tag, const std::string& attrName)
{
    std::string low = lowerCopy(tag);
    size_t pos = 0;
    while (pos < low.size()) {
        size_t found = low.find(attrName, pos);
        if (found == std::string::npos)
            return "";
        bool leftOk = found == 0 || isSpace(low[found - 1]) || low[found - 1] == '<';
        size_t after = found + attrName.size();
        bool rightOk = after < low.size() && (low[after] == '=' || isSpace(low[after]));
        if (!leftOk || !rightOk) {
            pos = found + 1;
            continue;
        }
        size_t i = after;
        while (i < low.size() && isSpace(low[i]))
            i++;
        if (i >= low.size() || low[i] != '=') {
            pos = after;
            continue;
        }
        i++;
        while (i < low.size() && isSpace(low[i]))
            i++;
        if (i >= low.size())
            return "";
        char quote = tag[i];
        if (quote == '"' || quote == '\'') {
            i++;
            size_t end = tag.find(quote, i);
            if (end == std::string::npos)
                return tag.substr(i);
            return tag.substr(i, end - i);
        }
        size_t end = i;
        while (end < tag.size() && !isSpace(tag[end]) && tag[end] != '>')
            end++;
        return tag.substr(i, end - i);
    }
    return "";
}

std::string tagNameOf(const std::string& tag)
{
    size_t i = 1;
    while (i < tag.size() && isSpace(tag[i]))
        i++;
    size_t start = i;
    while (i < tag.size() && std::isalnum(static_cast<unsigned char>(tag[i])))
        i++;
    return lowerCopy(tag.substr(start, i - start));
}

void addLink(std::vector<LinkItem>& links, std::vector<std::string>& seen, const std::string& rawUrl,
             const std::string& label, const std::string& base, bool forceMedia)
{
    if (links.size() >= kMaxLinks)
        return;
    std::string ref = trim(rawUrl);
    if (isSkippedScheme(ref))
        return;
    std::string resolved = resolveUrl(base, ref);
    if (!isValidHttpUrl(resolved))
        return;
    for (auto& s : seen) {
        if (s == resolved)
            return;
    }
    seen.push_back(resolved);
    LinkItem item;
    item.url = resolved;
    item.label = label.empty() ? urlFileName(resolved) : label;
    item.isMedia = forceMedia || looksLikeMediaUrl(resolved);
    links.push_back(item);
}

} // namespace

std::string htmlEntityDecode(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '&') {
            size_t semi = text.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                std::string ent = text.substr(i + 1, semi - i - 1);
                std::string low = lowerCopy(ent);
                if (low == "amp") { out += '&'; i = semi; continue; }
                if (low == "lt") { out += '<'; i = semi; continue; }
                if (low == "gt") { out += '>'; i = semi; continue; }
                if (low == "quot") { out += '"'; i = semi; continue; }
                if (low == "apos" || low == "#39") { out += '\''; i = semi; continue; }
                if (low == "nbsp") { out += ' '; i = semi; continue; }
                if (low.size() > 1 && low[0] == '#') {
                    bool hex = low[1] == 'x';
                    unsigned long code = 0;
                    bool ok = true;
                    size_t start = hex ? 2 : 1;
                    if (start >= low.size())
                        ok = false;
                    for (size_t k = start; ok && k < low.size(); k++) {
                        char c = low[k];
                        int d;
                        if (c >= '0' && c <= '9') d = c - '0';
                        else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                        else { ok = false; break; }
                        code = code * (hex ? 16 : 10) + static_cast<unsigned long>(d);
                        if (code > 0x10FFFF)
                            ok = false;
                    }
                    if (ok && code > 0) {
                        if (code < 0x80) {
                            out += static_cast<char>(code);
                        } else if (code < 0x800) {
                            out += static_cast<char>(0xC0 | (code >> 6));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        } else if (code < 0x10000) {
                            out += static_cast<char>(0xE0 | (code >> 12));
                            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        } else {
                            out += static_cast<char>(0xF0 | (code >> 18));
                            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
                            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        }
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out += text[i];
    }
    return out;
}

bool looksLikeMediaUrl(const std::string& url)
{
    std::string path = url;
    size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos)
        path = path.substr(0, cut);
    size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 >= name.size())
        return false;
    std::string ext = lowerCopy(name.substr(dot + 1));
    static const char* kExts[] = {
        "mp4", "mkv", "avi", "mov", "webm", "flv", "wmv", "m4v", "mpg", "mpeg", "ts", "3gp",
        "mp3", "flac", "wav", "aac", "ogg", "m4a", "opus",
        "zip", "rar", "7z", "tar", "gz", "bz2", "xz", "apk", "iso", "img", "pdf", "exe", "bin",
        "dmg", "jpg", "jpeg", "png", "gif", "webp", "bmp"
    };
    for (const char* e : kExts) {
        if (ext == e)
            return true;
    }
    return false;
}

ParsedPage parseHtmlPage(const std::string& html, const std::string& pageUrl)
{
    ParsedPage page;
    page.baseUrl = pageUrl;
    std::vector<std::string> seen;
    std::string low = lowerCopy(html);

    size_t tb = low.find("<title");
    if (tb != std::string::npos) {
        size_t gt = low.find('>', tb);
        size_t te = low.find("</title", gt == std::string::npos ? tb : gt);
        if (gt != std::string::npos && te != std::string::npos && te > gt)
            page.title = collapseSpaces(stripTags(html.substr(gt + 1, te - gt - 1)));
    }

    size_t pos = 0;
    while (pos < html.size()) {
        size_t lt = html.find('<', pos);
        if (lt == std::string::npos)
            break;
        if (lt + 1 < html.size() && (html[lt + 1] == '!' || html[lt + 1] == '?')) {
            size_t gt = html.find('>', lt);
            if (gt == std::string::npos)
                break;
            pos = gt + 1;
            continue;
        }
        size_t gt = html.find('>', lt + 1);
        if (gt == std::string::npos)
            break;
        std::string tag = html.substr(lt, gt - lt + 1);
        std::string name = tagNameOf(tag);

        if (name == "base") {
            std::string href = attrValue(tag, "href");
            if (!href.empty()) {
                std::string resolved = resolveUrl(page.baseUrl, href);
                if (isValidHttpUrl(resolved))
                    page.baseUrl = resolved;
            }
        } else if (name == "a" || name == "area") {
            std::string href = attrValue(tag, "href");
            if (!href.empty()) {
                std::string label;
                size_t closeA = low.find("</a", gt);
                if (closeA != std::string::npos && closeA > gt) {
                    label = collapseSpaces(stripTags(html.substr(gt + 1, closeA - gt - 1)));
                    if (label.size() > 120)
                        label = label.substr(0, 120);
                }
                if (label.empty())
                    label = attrValue(tag, "title");
                addLink(page.links, seen, href, label, page.baseUrl, false);
            }
        } else if (name == "img" || name == "video" || name == "audio" || name == "source" ||
                   name == "embed") {
            bool mediaTag = (name == "video" || name == "audio" || name == "source" || name == "embed");
            const char* attrs[] = {"src", "data-src", "data-url", "href", "poster"};
            for (const char* a : attrs) {
                std::string v = attrValue(tag, a);
                if (v.empty())
                    continue;
                std::string label = attrValue(tag, "alt");
                if (label.empty())
                    label = attrValue(tag, "title");
                addLink(page.links, seen, v, label, page.baseUrl, mediaTag);
            }
        }
        pos = gt + 1;
    }

    // URLs http(s) sueltas en el texto (fuera de las etiquetas HTML).
    std::string textOnly = html;
    bool inTag = false;
    for (char& c : textOnly) {
        if (c == '<') {
            inTag = true;
            c = ' ';
        } else if (c == '>') {
            inTag = false;
            c = ' ';
        } else if (inTag) {
            c = ' ';
        }
    }
    size_t scan = 0;
    while (scan < textOnly.size() && page.links.size() < kMaxLinks) {
        size_t h = textOnly.find("http://", scan);
        size_t hs = textOnly.find("https://", scan);
        size_t found = h;
        if (hs != std::string::npos && (found == std::string::npos || hs < found))
            found = hs;
        if (found == std::string::npos)
            break;
        size_t end = found;
        while (end < textOnly.size()) {
            char c = textOnly[end];
            if (isSpace(c) || c == '"' || c == '\'' || c == '<' || c == '>' || c == ')')
                break;
            end++;
        }
        std::string raw = textOnly.substr(found, end - found);
        while (!raw.empty() && (raw.back() == '.' || raw.back() == ',' || raw.back() == ';' ||
                                raw.back() == ':'))
            raw.pop_back();
        if (!raw.empty())
            addLink(page.links, seen, raw, htmlEntityDecode(raw), page.baseUrl, false);
        scan = end;
        if (end >= textOnly.size())
            break;
    }

    return page;
}

} // namespace dcm
