// NetEase Cloud Music resolver for NicoMusic.
//
// Command line contract (identical to the .NET helper it replaces):
//   netease.exe play|meta|collection <target>   -> one line of UTF-8 JSON on stdout
//   netease.exe credential-status|save|clear    -> exit code 20/21/22/23, cookie on stdin
//
// Only https requests to music.163.com carry the saved session. Nothing secret
// travels through argv or stdout.

#include "http.hpp"
#include "json.hpp"

#include <windows.h>
#include <dpapi.h>

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

using std::string;

const char* const Origin = "https://music.163.com/";
const char* const OriginHost = "music.163.com";
const char* const Entropy = "NicoMusic/netease/session/v1";
const char* const LoginNeeded = "请在「设置 → 插件」导入网易云音乐 Cookie";
const char* const LoginExpired = "网易云登录已失效，请重新导入 Cookie";
const std::size_t MaxCookieInput = 16384;

struct Failure {
    string code;
    string message;
};

[[noreturn]] void fail(const char* code, const char* message) { throw Failure{code, message}; }
[[noreturn]] void fail(const char* code, const string& message) { throw Failure{code, message}; }
[[noreturn]] void badLink() { fail("resolve_failed", "请粘贴网易云音乐单曲链接，而不是歌单或专辑链接"); }

// ---------------------------------------------------------------- text utils

string trim(const string& s) {
    auto first = s.find_first_not_of(" \t\r\n");
    if (first == string::npos) return string();
    auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

string lower(string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool endsWithNoCase(const string& text, const string& suffix) {
    if (text.size() < suffix.size()) return false;
    return lower(text.substr(text.size() - suffix.size())) == lower(suffix);
}

bool isDigits(const string& s, std::size_t minCount, std::size_t maxCount) {
    if (s.size() < minCount || s.size() > maxCount) return false;
    if (s[0] < '1' || s[0] > '9') return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// Length in Unicode code points, used to truncate titles like the .NET helper.
std::size_t codePoints(const string& s) {
    std::size_t count = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++count;
    return count;
}

string truncateCodePoints(const string& s, std::size_t limit) {
    std::size_t count = 0, i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t width = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
        if (count == limit) break;
        i += width;
        ++count;
    }
    return s.substr(0, i);
}

// ---------------------------------------------------------------- URI parsing
// The resolver only accepts plain https URLs without credentials or custom
// ports, so a small parser covers what the .NET Uri checks enforced.

struct Uri {
    bool ok = false;
    string scheme;
    string host;
    string path;      // path only, no query or fragment
    string query;     // without '?'
    string fragment;  // without '#'
};

bool hasPort(const string& authority) {
    // IPv6 literals are irrelevant here; a ':' after the host means a port.
    return authority.find(':') != string::npos;
}

Uri parse(const string& input) {
    Uri uri;
    auto colon = input.find("://");
    if (colon == string::npos) return uri;
    uri.scheme = lower(input.substr(0, colon));
    if (uri.scheme != "http" && uri.scheme != "https") return uri;

    string rest = input.substr(colon + 3);
    auto authorityEnd = rest.find_first_of("/?#");
    string authority = rest.substr(0, authorityEnd);
    if (authority.empty() || authority.find('@') != string::npos || hasPort(authority)) return uri;
    uri.host = lower(authority);

    rest = authorityEnd == string::npos ? string() : rest.substr(authorityEnd);
    auto hash = rest.find('#');
    if (hash != string::npos) {
        uri.fragment = rest.substr(hash + 1);
        rest.resize(hash);
    }
    auto question = rest.find('?');
    if (question != string::npos) {
        uri.query = rest.substr(question + 1);
        rest.resize(question);
    }
    uri.path = rest.empty() ? "/" : rest;
    uri.ok = true;
    return uri;
}

string percentDecode(const string& s) {
    string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += char(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        if (s[i] == '+') out += ' ';
        else out += s[i];
    }
    return out;
}

// Returns the first value of ?key= in a query string.
string queryValue(const string& query, const char* key) {
    std::size_t start = 0;
    while (start <= query.size()) {
        auto end = query.find('&', start);
        string part = query.substr(start, end == string::npos ? string::npos : end - start);
        auto equals = part.find('=');
        if (equals != string::npos && part.substr(0, equals) == key)
            return percentDecode(part.substr(equals + 1));
        if (end == string::npos) break;
        start = end + 1;
    }
    return string();
}

// ---------------------------------------------------------------- session I/O

string environment(const char* name) {
    DWORD size = GetEnvironmentVariableA(name, nullptr, 0);
    if (size == 0) return string();
    string value(size, '\0');
    DWORD written = GetEnvironmentVariableA(name, value.data(), size);
    value.resize(written);
    return value;
}

string homeDirectory() {
    string home = environment("NICOMUSIC_HOME");
    if (!home.empty()) return home;
    string base = environment("LOCALAPPDATA");
    if (base.empty()) base = ".";
    string current = base + "\\NicoMusic";
    string legacy = base + "\\BiliMusic";
    DWORD attributes = GetFileAttributesA(current.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesA(legacy.c_str()) != INVALID_FILE_ATTRIBUTES)
        return legacy;
    return current;
}

string sessionFile() { return homeDirectory() + "\\source-data\\netease\\session.bin"; }

bool readSession(string& value) {
    string path = sessionFile();
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    if (size.QuadPart <= 0 || size.QuadPart > 65536) {
        CloseHandle(file);
        return false;
    }
    std::vector<unsigned char> blob(std::size_t(size.QuadPart));
    DWORD read = 0;
    bool ok = ReadFile(file, blob.data(), DWORD(blob.size()), &read, nullptr) != FALSE;
    CloseHandle(file);
    if (!ok || read != blob.size()) return false;

    DATA_BLOB input{read, blob.data()};
    DATA_BLOB entropy{DWORD(std::strlen(Entropy)), reinterpret_cast<BYTE*>(const_cast<char*>(Entropy))};
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, 0, &plain)) return false;
    value.assign(reinterpret_cast<char*>(plain.pbData), plain.cbData);
    LocalFree(plain.pbData);
    return true;
}

void writeSession(const string& value) {
    DATA_BLOB input{DWORD(value.size()), reinterpret_cast<BYTE*>(const_cast<char*>(value.data()))};
    DATA_BLOB entropy{DWORD(std::strlen(Entropy)), reinterpret_cast<BYTE*>(const_cast<char*>(Entropy))};
    DATA_BLOB sealed{};
    if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, 0, &sealed)) {
        fail("resolve_failed", "无法保存当前用户的登录状态");
    }
    string path = sessionFile();
    std::size_t slash = path.find_last_of('\\');
    if (slash != string::npos) {
        string directory = path.substr(0, slash);
        for (std::size_t i = 1; i <= directory.size(); ++i) {
            if (i == directory.size() || directory[i] == '\\') {
                string piece = directory.substr(0, i);
                if (!piece.empty()) CreateDirectoryA(piece.c_str(), nullptr);
            }
        }
    }
    HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    bool ok = file != INVALID_HANDLE_VALUE &&
              WriteFile(file, sealed.pbData, sealed.cbData, &written, nullptr) != FALSE &&
              written == sealed.cbData;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    LocalFree(sealed.pbData);
    if (!ok) fail("resolve_failed", "无法保存当前用户的登录状态");
}

bool hasSavedSession() {
    return GetFileAttributesA(sessionFile().c_str()) != INVALID_FILE_ATTRIBUTES;
}

void clearSession() { DeleteFileA(sessionFile().c_str()); }

void importCookie(const string& input) {
    const char* invalidMessage =
        "未找到有效的 MUSIC_U。请复制网易云网页的 MUSIC_U 值或单行 Cookie 请求头";
    if (input.empty() || input.size() > MaxCookieInput ||
        input.find_first_of("\r\n\0") != string::npos)
        fail("invalid_cookie", invalidMessage);
    string text = trim(input);
    bool header = lower(text.substr(0, 7)) == "cookie:";
    if (header) text = trim(text.substr(7));

    string value;
    bool found = false;
    std::size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find(';', start);
        string part = text.substr(start, end == string::npos ? string::npos : end - start);
        auto equals = part.find('=');
        if (equals != string::npos && trim(part.substr(0, equals)) == "MUSIC_U") {
            if (found) fail("invalid_cookie", invalidMessage); // never pick between two accounts
            value = trim(part.substr(equals + 1));
            found = true;
        }
        if (end == string::npos) break;
        start = end + 1;
    }
    if (!found && !header && text.find(';') == string::npos && text.find('=') == string::npos)
        value = text;
    if (value.empty() || value.size() > 4096) fail("invalid_cookie", invalidMessage);
    for (unsigned char c : value) {
        if (!(c == 0x21 || (c >= 0x23 && c <= 0x2B) || (c >= 0x2D && c <= 0x3A) ||
              (c >= 0x3C && c <= 0x5B) || (c >= 0x5D && c <= 0x7E)))
            fail("invalid_cookie", invalidMessage);
    }
    writeSession(value);
}

// ---------------------------------------------------------------- service API

string ticks() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    // 100-ns ticks since 0001-01-01, same unit as DateTime.Ticks.
    unsigned long long result = value.QuadPart + 504911232000000000ULL;
    return std::to_string(result);
}

json::Value api(const string& path, const string* session, std::size_t maxChars) {
    string url = string(Origin) + path + (path.find('?') != string::npos ? "&" : "?") + "t=" + ticks();
    http::Request request;
    request.url = url;
    request.referer = Origin;
    request.timeoutMs = 5000;
    request.maxBody = maxChars;
    if (session && !session->empty()) request.cookie = "MUSIC_U=" + *session;

    http::Response response = http::get(request);
    if (response.error == http::Error::Timeout) fail("timeout", "连接网易云超时");
    if (response.error == http::Error::TooLarge) fail("resolve_failed", "网易云响应过大，无法完整读取");
    if (response.error != http::Error::None) fail("network", "无法连接网易云音乐，请检查网络后重试");
    if (response.status == 401) fail("auth_required", LoginExpired);
    if (response.status != 200) fail("network", "网易云接口未返回成功响应");

    try {
        return json::parse(response.body);
    } catch (const json::ParseError&) {
        fail("resolve_failed", "处理网易云响应或保存本地状态失败，请重试");
    }
}

string mediaUrl(const string& url) {
    Uri uri = parse(url);
    if (!uri.ok) return string();
    if (!endsWithNoCase(uri.host, ".music.126.net") && !endsWithNoCase(uri.host, ".music.163.com"))
        return string();
    // Always upgrade to https; the audio endpoints accept it and mpv then needs no
    // extra transport configuration.
    string out = "https://" + uri.host + uri.path;
    if (!uri.query.empty()) out += "?" + uri.query;
    return out;
}

bool loginRejected(const string& code) { return code == "301" || code == "401"; }
bool accessDenied(const string& code) { return code == "-110" || code == "403"; }

// Decodes the first UTF-8 code point of s; width receives the byte length.
unsigned decode(const string& s, std::size_t at, std::size_t& width) {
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

// Same set as .NET char.IsWhiteSpace, which the plugin's Trim() used.
bool isSpace(unsigned cp) {
    return (cp >= 0x09 && cp <= 0x0D) || cp == 0x20 || cp == 0x85 || cp == 0xA0 ||
           cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 ||
           cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

// .NET \p{Cc}: C0 and C1 control characters.
bool isControl(unsigned cp) { return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F); }

// Mirrors the plugin's Label(): control characters become spaces, the result is
// trimmed of Unicode whitespace, then cut to a code-point limit.
string labelText(const string& text, std::size_t limit) {
    string cleaned;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t width = 1;
        unsigned cp = decode(text, i, width);
        if (isControl(cp)) cleaned += ' ';
        else cleaned.append(text, i, width);
        i += width;
    }
    std::size_t begin = 0, end = cleaned.size();
    while (begin < end) {
        std::size_t width = 1;
        if (!isSpace(decode(cleaned, begin, width))) break;
        begin += width;
    }
    while (end > begin) {
        // Walk back one code point: skip continuation bytes.
        std::size_t i = end - 1;
        while (i > begin && (static_cast<unsigned char>(cleaned[i]) & 0xC0) == 0x80) --i;
        std::size_t width = 1;
        if (!isSpace(decode(cleaned, i, width))) break;
        end = i;
    }
    string trimmed = cleaned.substr(begin, end - begin);
    return codePoints(trimmed) <= limit ? trimmed : truncateCodePoints(trimmed, limit);
}

string label(const json::Value* row, const char* key, std::size_t limit) {
    string text;
    if (row && row->value(key)) text = row->value(key)->str();
    return labelText(text, limit);
}

string identifier(const json::Value* row, const char* key) {
    string id = row ? row->str(key) : string();
    if (!isDigits(id, 1, 19)) fail("resolve_failed", "网易云返回的编号无效");
    return id;
}

string streamUrl(const json::Value& response, bool session) {
    const json::Value* row = response.value("data") ? response.value("data")->at(0) : nullptr;
    string code = row ? row->str("code") : string();
    string apiCode = response.str("code");
    if (loginRejected(apiCode) || loginRejected(code))
        fail("auth_required", session ? LoginExpired : LoginNeeded);
    bool trial = row && row->value("freeTrialInfo") != nullptr;
    bool denied = accessDenied(code) || accessDenied(apiCode);
    if (!session && (denied || trial)) fail("auth_required", LoginNeeded);
    if (!denied && (apiCode != "200" || row == nullptr))
        fail("resolve_failed", "网易云未返回播放信息");
    string url = row ? mediaUrl(row->str("url")) : string();
    if (!denied && code == "200" && !url.empty() && !trial) return url;
    fail("unavailable", "网易云未提供完整播放地址（可能已下架、限区或需要会员）");
}

// Some public tracks need a different CDN address. Only a confirmed 403 on a
// one-byte probe counts; mpv handles everything else itself.
bool cdnRejected(const string& url) {
    http::Request request;
    request.url = url;
    request.referer = Origin;
    request.timeoutMs = 2000;
    request.range = "0-0";
    http::Response response = http::get(request);
    return response.error == http::Error::None && response.status == 403;
}

string preferWorkingStream(const string& url, const json::Value* publicReply, bool session) {
    if (!cdnRejected(url)) return url;
    if (session && publicReply) {
        try {
            string alternate = streamUrl(*publicReply, false);
            if (!alternate.empty() && alternate != url && !cdnRejected(alternate)) return alternate;
        } catch (const Failure&) {
            // Fall through to the explicit error below.
        }
    }
    fail("unavailable", "网易云音频服务器拒绝了播放请求（HTTP 403），请在网易云音乐中确认此曲目是否可播放");
}

string songId(const string& input) {
    if (input.size() > 8192) badLink();
    string current = input;
    for (int redirects = 0; redirects <= 3; ++redirects) {
        Uri uri = parse(current);
        if (!uri.ok) badLink();
        if (uri.host == "163cn.tv") {
            if (redirects == 3) badLink();
            string path = uri.path;
            if (path.size() < 2 || path.size() > 82) badLink();
            for (std::size_t i = 1; i < path.size(); ++i) {
                char c = path[i];
                bool valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                             (c >= '0' && c <= '9') || c == '_' || c == '-';
                if (!valid && !(c == '/' && i + 1 == path.size())) badLink();
            }
            if (path[0] != '/') badLink();

            http::Request request;
            request.url = "https://163cn.tv" + path;
            request.timeoutMs = 5000;
            http::Response response = http::get(request);
            if (response.error == http::Error::Timeout) fail("timeout", "连接网易云超时");
            if (response.error != http::Error::None) fail("network", "无法连接网易云音乐，请检查网络后重试");
            if (response.status < 300 || response.status >= 400 || response.location.empty()) badLink();
            if (response.location.rfind("http", 0) == 0) {
                current = response.location;
            } else {
                string base = "https://163cn.tv";
                current = base + (response.location[0] == '/' ? "" : "/") + response.location;
            }
            continue;
        }
        if (uri.host != "music.163.com" && uri.host != "y.music.163.com") badLink();
        string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0
                           ? uri.fragment
                           : uri.path + (uri.query.empty() ? "" : "?" + uri.query);
        auto question = route.find('?');
        if (question == string::npos) badLink();
        string routePath = route.substr(0, question);
        string query = route.substr(question + 1);
        string normalized = routePath;
        if (normalized == "/song" || normalized == "/song/") {
            // ok
        } else if (normalized == "/m/song" || normalized == "/m/song/") {
            // ok
        } else {
            badLink();
        }
        string id = queryValue(query, "id");
        if (!isDigits(id, 1, 19)) badLink();
        return id;
    }
    badLink();
}

string playlistId(const string& input) {
    const char* invalidMessage = "歌单链接无效，请复制网易云歌单页面的完整地址";
    if (input.size() > 8192) fail("resolve_failed", invalidMessage);
    Uri uri = parse(input);
    if (!uri.ok || (uri.host != "music.163.com" && uri.host != "y.music.163.com"))
        fail("resolve_failed", invalidMessage);
    string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0
                       ? uri.fragment
                       : uri.path + (uri.query.empty() ? "" : "?" + uri.query);
    auto question = route.find('?');
    string routePath = question == string::npos ? route : route.substr(0, question);
    string query = question == string::npos ? string() : route.substr(question + 1);

    // /playlist[/<id>] with the mobile aliases seen in shared links.
    string candidate;
    bool shapeOk = false;
    for (const char* prefix : {"/playlist", "/m/playlist", "/my/m/music/playlist"}) {
        string p = prefix;
        if (routePath == p || routePath == p + "/") {
            shapeOk = true;
            break;
        }
        if (routePath.size() > p.size() + 1 && routePath.compare(0, p.size(), p) == 0 &&
            routePath[p.size()] == '/' &&
            (routePath.back() != '/' || routePath.size() == p.size() + 2)) {
            string tail = routePath.substr(p.size() + 1);
            if (!tail.empty() && tail.back() == '/') tail.pop_back();
            if (isDigits(tail, 1, 19)) {
                candidate = tail;
                shapeOk = true;
                break;
            }
        }
    }
    if (!shapeOk) fail("resolve_failed", invalidMessage);

    string queryId = queryValue(query, "id");
    string id = candidate.empty() ? queryId : candidate;
    if (!candidate.empty() && !queryId.empty() && queryId != candidate)
        fail("resolve_failed", invalidMessage);
    if (!isDigits(id, 1, 19)) fail("resolve_failed", invalidMessage);
    return id;
}

void checkApi(const json::Value& data) {
    string code = data.str("code");
    if (loginRejected(code)) fail("auth_required", LoginExpired);
    if (code != "200") fail("unavailable", "网易云未允许读取此歌单");
}

string collection(const json::Value& data) {
    checkApi(data);
    const json::Value* playlist = data.value("playlist");
    const json::Value* ids = playlist ? playlist->value("trackIds") : nullptr;
    if (!playlist || !ids || !ids->isArray()) fail("resolve_failed", "处理网易云响应或保存本地状态失败，请重试");
    double total = 0;
    if (const json::Value* field = playlist->value("trackCount")) total = field->num();
    if (total <= 0 && ids->items.empty()) fail("unavailable", "这个歌单还没有歌曲");
    if (total > 9999 || ids->items.size() > 9999)
        fail("unavailable", "单次最多导入 9999 首，请先在网易云拆分歌单");
    if (double(ids->items.size()) != total)
        fail("unavailable", "网易云未返回完整曲目列表，未导入");
    if (total == 0) fail("unavailable", "这个歌单还没有歌曲");

    std::vector<std::pair<string, string>> titles;
    if (const json::Value* tracks = playlist->value("tracks"))
        if (tracks->isArray())
            for (const json::Value& song : tracks->items)
                titles.emplace_back(identifier(&song, "id"), label(&song, "name", 180));

    string rows;
    for (const json::Value& song : ids->items) {
        string id = identifier(&song, "id");
        string title;
        for (const auto& entry : titles)
            if (entry.first == id) title = entry.second;
        if (!rows.empty()) rows += '\n';
        rows += "https://music.163.com/song?id=" + id + "\t" + title;
    }
    return rows;
}

string run(const std::vector<string>& args) {
    if (args.size() != 2) badLink();
    const string& op = args[0];
    const string& target = args[1];

    if (op == "collection") {
        string session;
        bool has = readSession(session);
        json::Value data = api("api/v6/playlist/detail?n=500&id=" + playlistId(target),
                              has ? &session : nullptr, 8 * 1024 * 1024);
        return "{\"rows\":" + json::quote(collection(data)) + "}";
    }
    if (op != "meta" && op != "play") badLink();

    string id = songId(target);
    string ids = "%5B" + id + "%5D";

    if (op == "meta") {
        json::Value reply = api("api/song/detail/?id=" + id + "&ids=" + ids, nullptr, 1024 * 1024);
        const json::Value* song = reply.value("songs") ? reply.value("songs")->at(0) : nullptr;
        const json::Value* album = song ? song->value("album") : nullptr;
        return "{\"title\":" + json::quote(song ? song->str("name") : string()) +
               ",\"thumbnail\":" + json::quote(album ? mediaUrl(album->str("picUrl")) : string()) + "}";
    }

    string session;
    bool has = readSession(session);
    string path = "api/song/enhance/player/url/v1?ids=" + ids + "&level=standard&encodeType=mp3";
    json::Value info = api(path, has ? &session : nullptr, 1024 * 1024);
    string url;
    try {
        url = streamUrl(info, has);
    } catch (const Failure& failure) {
        // An expired cookie and a valid account without rights both yield an
        // empty URL, so ask the account endpoint before blaming the cookie.
        if (failure.code == "unavailable" && has) {
            json::Value account = api("api/w/nuser/account/get", &session, 1024 * 1024);
            string code = account.str("code");
            if (loginRejected(code) || (code == "200" && account.value("account") == nullptr))
                fail("auth_required", LoginExpired);
        }
        throw;
    }

    json::Value publicReply;
    bool havePublic = false;
    if (has) {
        publicReply = api(path, nullptr, 1024 * 1024);
        havePublic = true;
    }
    return "{\"url\":" + json::quote(preferWorkingStream(url, havePublic ? &publicReply : nullptr, has)) + "}";
}

int credential(const string& op) {
    try {
        if (op == "credential-status") return hasSavedSession() ? 20 : 21;
        if (op == "credential-clear") {
            clearSession();
            return 21;
        }
        if (op == "credential-save") {
            std::vector<char> input(MaxCookieInput + 3);
            int read = int(_read(_fileno(stdin), input.data(), unsigned(input.size())));
            if (read < 0) return 22;
            std::size_t count = std::size_t(read);
            if (count == input.size()) return 22;
            if (count > 0 && input[count - 1] == '\n') {
                --count;
                if (count > 0 && input[count - 1] == '\r') --count;
            }
            importCookie(string(input.data(), count));
            return 20;
        }
        return 23;
    } catch (const Failure&) {
        return 22;
    } catch (...) {
        return 23;
    }
}

} // namespace

int main(int argc, char** argv) {
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);

    try {
        if (argc == 2 && string(argv[1]).rfind("credential-", 0) == 0)
            return credential(argv[1]);

        std::vector<string> args;
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

        string reply;
        try {
            reply = run(args);
        } catch (const Failure& failure) {
            reply = "{\"error\":" + json::quote(failure.code) +
                    ",\"message\":" + json::quote(failure.message) + "}";
        } catch (const std::exception&) {
            reply = "{\"error\":\"resolve_failed\",\"message\":\"处理网易云响应或保存本地状态失败，请重试\"}";
        }
        reply += "\n";
        std::fwrite(reply.data(), 1, reply.size(), stdout);
        std::fflush(stdout);
        return 0;
    } catch (...) {
        return 23;
    }
}
