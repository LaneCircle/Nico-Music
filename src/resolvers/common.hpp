// Shared helpers for the source resolvers.
//
// Text and URI handling live here as inline code; the few platform-specific
// pieces (session storage, clock, environment) are declared here and supplied
// by common_win.cpp / common_android.cpp.
#pragma once

#include "json.hpp"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace res {

struct Failure {
    std::string code;
    std::string message;
};

[[noreturn]] inline void fail(const char* code, const char* message) {
    throw Failure{code, message};
}
[[noreturn]] inline void fail(const char* code, const std::string& message) {
    throw Failure{code, message};
}

// ---------------------------------------------------------------- text

inline std::string trim(const std::string& s) {
    auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return std::string();
    auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

inline std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

inline bool startsWithNoCase(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && lower(text.substr(0, prefix.size())) == lower(prefix);
}

inline bool endsWithNoCase(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() &&
           lower(text.substr(text.size() - suffix.size())) == lower(suffix);
}

inline bool isDigits(const std::string& s, std::size_t minCount, std::size_t maxCount) {
    if (s.size() < minCount || s.size() > maxCount) return false;
    if (s[0] < '1' || s[0] > '9') return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// Decodes the first UTF-8 code point of s; width receives the byte length.
inline unsigned decode(const std::string& s, std::size_t at, std::size_t& width) {
    unsigned char c = static_cast<unsigned char>(s[at]);
    if (c < 0x80) { width = 1; return c; }
    if ((c >> 5) == 0x6 && at + 1 < s.size()) {
        width = 2;
        return ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[at + 1]) & 0x3F);
    }
    if ((c >> 4) == 0xE && at + 2 < s.size()) {
        width = 3;
        return ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[at + 1]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[at + 2]) & 0x3F);
    }
    if ((c >> 3) == 0x1E && at + 3 < s.size()) {
        width = 4;
        return ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[at + 1]) & 0x3F) << 12) |
               ((static_cast<unsigned char>(s[at + 2]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[at + 3]) & 0x3F);
    }
    width = 1;
    return c;
}

inline std::size_t codePoints(const std::string& s) {
    std::size_t count = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++count;
    return count;
}

inline std::string truncateCodePoints(const std::string& s, std::size_t limit) {
    std::size_t count = 0, i = 0;
    while (i < s.size()) {
        std::size_t width = 1;
        decode(s, i, width);
        if (count == limit) break;
        i += width;
        ++count;
    }
    return s.substr(0, i);
}

// Same set as .NET char.IsWhiteSpace, which the plugins' Trim() used.
inline bool isSpace(unsigned cp) {
    return (cp >= 0x09 && cp <= 0x0D) || cp == 0x20 || cp == 0x85 || cp == 0xA0 ||
           cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 ||
           cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

// .NET \p{Cc}: C0 and C1 control characters.
inline bool isControl(unsigned cp) { return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F); }

// Mirrors the plugins' Label(): control characters become spaces, the result is
// trimmed of Unicode whitespace, then cut to a code-point limit.
inline std::string labelText(const std::string& text, std::size_t limit,
                             bool collapseControls = false) {
    std::string cleaned;
    bool pendingSpace = false;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t width = 1;
        unsigned cp = decode(text, i, width);
        if (isControl(cp)) {
            if (!collapseControls) cleaned += ' ';
            else pendingSpace = true;
        } else {
            if (pendingSpace) { cleaned += ' '; pendingSpace = false; }
            cleaned.append(text, i, width);
        }
        i += width;
    }
    std::size_t begin = 0, end = cleaned.size();
    while (begin < end) {
        std::size_t width = 1;
        if (!isSpace(decode(cleaned, begin, width))) break;
        begin += width;
    }
    while (end > begin) {
        std::size_t i = end - 1;
        while (i > begin && (static_cast<unsigned char>(cleaned[i]) & 0xC0) == 0x80) --i;
        std::size_t width = 1;
        if (!isSpace(decode(cleaned, i, width))) break;
        end = i;
    }
    std::string trimmed = cleaned.substr(begin, end - begin);
    return codePoints(trimmed) <= limit ? trimmed : truncateCodePoints(trimmed, limit);
}

inline std::string label(const json::Value* row, const char* key, std::size_t limit) {
    std::string text;
    if (row && row->value(key)) text = row->value(key)->str();
    return labelText(text, limit);
}

// ---------------------------------------------------------------- URI

struct Uri {
    bool ok = false;
    std::string scheme;
    std::string host;
    std::string path;      // path only
    std::string query;     // without '?'
    std::string fragment;  // without '#'

    std::string route() const { // path + query, which is what the plugins matched
        return path + (query.empty() ? "" : "?" + query);
    }
};

// The resolvers only accept plain http(s) URLs without credentials or custom
// ports, so this covers what the .NET Uri checks enforced.
inline Uri parseUri(const std::string& input) {
    Uri uri;
    auto colon = input.find("://");
    if (colon == std::string::npos) return uri;
    uri.scheme = lower(input.substr(0, colon));
    if (uri.scheme != "http" && uri.scheme != "https") return uri;

    std::string rest = input.substr(colon + 3);
    auto authorityEnd = rest.find_first_of("/?#");
    std::string authority = rest.substr(0, authorityEnd);
    if (authority.empty() || authority.find('@') != std::string::npos ||
        authority.find(':') != std::string::npos)
        return uri;
    uri.host = lower(authority);

    rest = authorityEnd == std::string::npos ? std::string() : rest.substr(authorityEnd);
    auto hash = rest.find('#');
    if (hash != std::string::npos) {
        uri.fragment = rest.substr(hash + 1);
        rest.resize(hash);
    }
    auto question = rest.find('?');
    if (question != std::string::npos) {
        uri.query = rest.substr(question + 1);
        rest.resize(question);
    }
    uri.path = rest.empty() ? "/" : rest;
    uri.ok = true;
    return uri;
}

inline std::string percentDecode(const std::string& s) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += char(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        out += s[i] == '+' ? ' ' : s[i];
    }
    return out;
}

inline std::string queryValue(const std::string& query, const char* key) {
    std::size_t start = 0;
    while (start <= query.size()) {
        auto end = query.find('&', start);
        std::string part = query.substr(start, end == std::string::npos ? std::string::npos : end - start);
        auto equals = part.find('=');
        if (equals != std::string::npos && part.substr(0, equals) == key)
            return percentDecode(part.substr(equals + 1));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return std::string();
}

// ---------------------------------------------------------------- platform

// Environment variable, empty when unset.
std::string environment(const char* name);
// 100-ns ticks since 0001-01-01, matching DateTime.Ticks.
std::string ticks();

// Per-user session storage. Windows uses DPAPI; Android will use Keystore.
bool readSecret(const std::string& path, const std::string& entropy, std::string& out);
void writeSecret(const std::string& path, const std::string& entropy, const std::string& data);
bool fileExists(const std::string& path);
void removeFile(const std::string& path);

} // namespace res
