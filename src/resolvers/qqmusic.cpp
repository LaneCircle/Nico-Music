// QQ Music resolver for NicoMusic.
//
// Command line contract (identical to the .NET helper it replaces):
//   qqmusic play|meta|collection <target>   -> one line of UTF-8 JSON on stdout
//   qqmusic credential-status|save|clear    -> exit code 20/21/22/23, cookie on stdin
//
// Only https requests to y.qq.com / c.y.qq.com / u.y.qq.com carry the saved
// session. Nothing secret travels through argv or stdout.

#include "common.hpp"
#include "http.hpp"
#include "json.hpp"
#include "resolver.hpp"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

using namespace res;
using std::string;

namespace {

const char* const Origin = "https://y.qq.com/";
const char* const Entropy = "NicoMusic/qqmusic/session/v1";
const char* const LoginNeeded = "请在「设置 → 插件」导入 QQ 音乐 Cookie";
const char* const LoginExpired = "QQ 音乐登录已失效，请重新导入 Cookie";
const std::size_t MaxCookieInput = 16384;

[[noreturn]] void badLink() { fail("resolve_failed", "请粘贴 QQ 音乐单曲或歌单链接"); }

bool isSongMid(const string& s) {
    if (s.size() < 11 || s.size() > 14) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
            return false;
    return true;
}

// ---------------------------------------------------------------- session I/O

string homeDirectory() {
    string home = environment("NICOMUSIC_HOME");
    if (!home.empty()) return home;
    string base = environment("LOCALAPPDATA");
    if (base.empty()) base = ".";
    return base + "\\NicoMusic";
}

string sessionFile() { return homeDirectory() + "\\source-data\\qqmusic\\session.bin"; }

// The whole pasted line is stored and sent verbatim: QQ Music's login state
// spans several cookies, and reducing it to uin+qm_keyst was rejected by the
// service with a live session.
string cookieHeader() {
    string raw;
    if (!readSecret(sessionFile(), Entropy, raw)) return string();
    try {
        json::Value saved = json::parse(raw);
        return saved.str("raw");
    } catch (const json::ParseError&) {
        return string();
    }
}

bool hasSavedSession() { return !cookieHeader().empty(); }

void clearSession() { removeFile(sessionFile()); }

string uinDigits() {
    string header = cookieHeader();
    if (header.empty()) return "0";
    std::size_t start = 0;
    while (start <= header.size()) {
        auto end = header.find(';', start);
        string part = header.substr(start, end == string::npos ? string::npos : end - start);
        auto equals = part.find('=');
        if (equals != string::npos && trim(part.substr(0, equals)) == "uin") {
            string value = trim(part.substr(equals + 1));
            if (startsWithNoCase(value, "o")) value = value.substr(1);
            for (char c : value)
                if (c < '0' || c > '9') return "0";
            return value.empty() || value.size() > 20 ? "0" : value;
        }
        if (end == string::npos) break;
        start = end + 1;
    }
    return "0";
}

void importCookie(const string& input) {
    const char* invalidMessage =
        "未找到有效的 QQ 音乐 Cookie。请在登录 y.qq.com 后，从任意 musicu.fcg 请求的请求标头复制整行 Cookie（需含 uin 与 qm_keyst）";
    if (input.empty() || input.size() > MaxCookieInput || input.find('\0') != string::npos)
        fail("invalid_cookie", invalidMessage);

    // DevTools copies sometimes wrap the value across lines; fold them back.
    string text;
    for (std::size_t i = 0; i < input.size();) {
        if (input[i] == '\r' || input[i] == '\n') {
            if (input[i] == '\r' && i + 1 < input.size() && input[i + 1] == '\n') ++i;
            text += "; ";
            ++i;
            continue;
        }
        text += input[i++];
    }
    text = trim(text);
    if (startsWithNoCase(text, "Cookie:")) text = trim(text.substr(7));
    if (text.find('\r') != string::npos || text.find('\n') != string::npos)
        fail("invalid_cookie", invalidMessage);

    string uin, keyst;
    bool haveUin = false, haveKeyst = false;
    std::size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find(';', start);
        string part = text.substr(start, end == string::npos ? string::npos : end - start);
        auto equals = part.find('=');
        if (equals != string::npos) {
            string name = trim(part.substr(0, equals));
            string value = trim(part.substr(equals + 1));
            if (name == "uin" && !haveUin) {
                uin = value;
                haveUin = true;
            } else if (name == "qm_keyst" && !haveKeyst) {
                keyst = value;
                haveKeyst = true;
            }
        }
        if (end == string::npos) break;
        start = end + 1;
    }
    if (!haveUin || !haveKeyst) fail("invalid_cookie", invalidMessage);

    string digits = startsWithNoCase(uin, "o") ? uin.substr(1) : uin;
    if (digits.empty() || digits.size() > 20) fail("invalid_cookie", invalidMessage);
    for (char c : digits)
        if (c < '0' || c > '9') fail("invalid_cookie", invalidMessage);
    if (keyst.size() < 8 || keyst.size() > 4096) fail("invalid_cookie", invalidMessage);
    for (unsigned char c : keyst)
        if (c <= 0x20 || c == 0x7F || c == ';' || c == ',' || c == '\\')
            fail("invalid_cookie", invalidMessage);
    if (text.size() > MaxCookieInput) fail("invalid_cookie", invalidMessage);

    string payload = "{\"raw\":" + json::quote(text) + ",\"uin\":" + json::quote(digits) + "}";
    writeSecret(sessionFile(), Entropy, payload);
}

// ---------------------------------------------------------------- service API

bool trustedHost(const string& host) {
    return host == "qq.com" || endsWithNoCase(host, ".qq.com");
}

json::Value parseReply(const http::Response& response, const char* tooLarge, const char* failed) {
    if (response.error == http::Error::Timeout) fail("timeout", "连接 QQ 音乐超时");
    if (response.error == http::Error::TooLarge) fail("resolve_failed", tooLarge);
    if (response.error != http::Error::None) fail("network", "无法连接 QQ 音乐，请检查网络后重试");
    if (response.status == 401) fail("auth_required", LoginExpired);
    if (response.status != 200) fail("network", "QQ 音乐接口未返回成功响应");
    try {
        return json::parse(response.body);
    } catch (const json::ParseError&) {
        fail("resolve_failed", failed);
    }
}

json::Value getJson(const string& pathAndQuery, const string* cookie, std::size_t maxChars) {
    http::Request request;
    request.url = string("https://c.y.qq.com") + pathAndQuery;
    request.referer = Origin;
    request.timeoutMs = 5000;
    request.maxBody = maxChars;
    if (cookie && !cookie->empty()) request.cookie = *cookie;
    return parseReply(http::get(request), "QQ 音乐响应过大，无法完整读取",
                      "处理 QQ 音乐响应或保存本地状态失败，请重试");
}

json::Value postMusicu(const string& payload, const string* cookie, std::size_t maxChars) {
    http::Request request;
    request.url = "https://u.y.qq.com/cgi-bin/musicu.fcg";
    request.referer = Origin;
    request.timeoutMs = 5000;
    request.maxBody = maxChars;
    request.body = payload;
    request.contentType = "application/json";
    if (cookie && !cookie->empty()) request.cookie = *cookie;
    return parseReply(http::get(request), "QQ 音乐响应过大，无法完整读取",
                      "处理 QQ 音乐响应或保存本地状态失败，请重试");
}

string mediaUrl(const string& url) {
    Uri uri = parseUri(url);
    if (!uri.ok) return string();
    bool trusted = endsWithNoCase(uri.host, ".stream.qqmusic.qq.com") ||
                   uri.host == "aqqmusic.tc.qq.com" || uri.host == "y.gtimg.cn";
    if (!trusted) return string();
    return "https://" + uri.host + uri.path + (uri.query.empty() ? "" : "?" + uri.query);
}

// ---------------------------------------------------------------- link parsing

// Splits a shared link into the song reference. byId marks the numeric id that
// WeChat/mobile shares carry instead of the mid.
string songRef(const string& input, bool& byId) {
    byId = false;
    if (input.size() > 8192) badLink();
    string current = input;
    for (int redirects = 0; redirects <= 3; ++redirects) {
        Uri uri = parseUri(current);
        if (!uri.ok || !trustedHost(uri.host)) badLink();
        string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0 ? uri.fragment : uri.route();
        auto question = route.find('?');
        string path = question == string::npos ? route : route.substr(0, question);
        string query = question == string::npos ? string() : route.substr(question + 1);

        for (const char* marker : {"playlist", "playsquare", "taoge", "album", "toplist", "singer", "mv"})
            if (path.find(marker) != string::npos) badLink();

        // /song/<mid>, /songDetail/<mid>, with optional n/ryqq or n/yqq prefix.
        string rest;
        for (const char* prefix : {"/n/ryqq/songDetail/", "/n/ryqq/song/", "/n/yqq/songDetail/",
                                   "/n/yqq/song/", "/ryqq/songDetail/", "/ryqq/song/",
                                   "/yqq/songDetail/", "/yqq/song/"}) {
            string p = prefix;
            if (path.compare(0, p.size(), p) == 0) {
                rest = path.substr(p.size());
                break;
            }
        }
        if (!rest.empty()) {
            if (rest.size() > 5 && rest.compare(rest.size() - 5, 5, ".html") == 0)
                rest.resize(rest.size() - 5);
            if (!rest.empty() && rest.back() == '/') rest.pop_back();
            if (isSongMid(rest)) return rest;
            badLink();
        }
        if (const string mid = queryValue(query, "songmid"); isSongMid(mid)) return mid;
        string id = queryValue(query, "songid");
        if (isDigits(id, 1, 19)) {
            byId = true;
            return id;
        }
        // c6.y.qq.com short links redirect to a song page.
        if (redirects < 3 && uri.host == "c6.y.qq.com") {
            string shortPath = path;
            if (shortPath.size() > 1 && shortPath.back() == '/') shortPath.pop_back();
            if (shortPath == "/base/fcgi-bin/u") {
                http::Request request;
                request.url = "https://c6.y.qq.com" + path + (query.empty() ? "" : "?" + query);
                request.referer = Origin;
                request.timeoutMs = 5000;
                http::Response response = http::get(request);
                if (response.error == http::Error::Timeout) fail("timeout", "连接 QQ 音乐超时");
                if (response.error != http::Error::None)
                    fail("network", "无法连接 QQ 音乐，请检查网络后重试");
                if (response.status < 300 || response.status >= 400 || response.location.empty())
                    badLink();
                current = response.location.rfind("http", 0) == 0
                              ? response.location
                              : string("https://c6.y.qq.com") +
                                    (response.location[0] == '/' ? "" : "/") + response.location;
                continue;
            }
        }
        badLink();
    }
    badLink();
}

string playlistId(const string& input) {
    const char* invalidMessage = "歌单链接无效，请复制 QQ 音乐歌单页面的完整地址";
    if (input.size() > 8192) fail("resolve_failed", invalidMessage);
    Uri uri = parseUri(input);
    if (!uri.ok || !trustedHost(uri.host)) fail("resolve_failed", invalidMessage);
    string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0 ? uri.fragment : uri.route();
    auto question = route.find('?');
    string path = question == string::npos ? route : route.substr(0, question);
    string query = question == string::npos ? string() : route.substr(question + 1);

    // /playlist/<id>, /playsquare/<id>, with optional n/ryqq or n/yqq prefix.
    string pathId;
    for (const char* prefix : {"/n/ryqq/playlist/", "/n/ryqq/playsquare/", "/n/yqq/playlist/",
                               "/n/yqq/playsquare/", "/ryqq/playlist/", "/ryqq/playsquare/",
                               "/yqq/playlist/", "/yqq/playsquare/"}) {
        string p = prefix;
        if (path.compare(0, p.size(), p) == 0) {
            pathId = path.substr(p.size());
            break;
        }
    }
    if (!pathId.empty()) {
        if (pathId.size() > 5 && pathId.compare(pathId.size() - 5, 5, ".html") == 0)
            pathId.resize(pathId.size() - 5);
        if (!pathId.empty() && pathId.back() == '/') pathId.pop_back();
    }

    string queryId;
    bool htmlPage = path.size() > 5 &&
                    (path.compare(path.size() - 5, 5, ".html") == 0);
    if (htmlPage && (path.find("taoge") != string::npos || path.find("playlist") != string::npos))
        queryId = queryValue(query, "id");
    else if (!pathId.empty()) {
        string extra = queryValue(query, "id");
        if (!extra.empty() && extra != pathId) fail("resolve_failed", invalidMessage);
    }

    string id = pathId.empty() ? queryId : pathId;
    if (!isDigits(id, 1, 19)) fail("resolve_failed", invalidMessage);
    return id;
}

// ---------------------------------------------------------------- playback

const json::Value* first(const json::Value* list) { return list ? list->at(0) : nullptr; }

json::Value songInfo(const string& reference, bool byId) {
    json::Value reply = getJson(
        string("/v8/fcg-bin/fcg_play_single_song.fcg?") + (byId ? "songid=" : "songmid=") +
            reference + "&format=json", nullptr, 1024 * 1024);
    const json::Value* row = first(reply.value("data"));
    if (!row) fail("resolve_failed", "QQ 音乐未返回该歌曲的信息（可能已下架或链接有误）");
    return *row;
}

string vkeyFilename(const json::Value& song) {
    string mediaMid;
    if (const json::Value* file = song.value("file")) mediaMid = file->str("media_mid");
    bool valid = !mediaMid.empty() && mediaMid.size() <= 64;
    for (char c : mediaMid) {
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
            valid = false;
            break;
        }
    }
    if (!valid) mediaMid = song.str("mid");
    return "M500" + mediaMid + ".mp3";
}

// The web gateway also reads the aliased cookies; append them unless the pasted
// line already carries them or has no qm_keyst (nothing to alias).
string vkeyCookieHeader(const string& line, const string& uin) {
    if (line.empty() || uin.empty() || uin == "0" || lower(line).find("qqmusic_uin=") != string::npos)
        return line;
    string keyst;
    std::size_t start = 0;
    while (start <= line.size()) {
        auto end = line.find(';', start);
        string part = line.substr(start, end == string::npos ? string::npos : end - start);
        auto equals = part.find('=');
        if (equals != string::npos && trim(part.substr(0, equals)) == "qm_keyst") {
            if (keyst.empty()) keyst = trim(part.substr(equals + 1));
        }
        if (end == string::npos) break;
        start = end + 1;
    }
    if (keyst.empty()) return line;
    return line + "; qqmusic_uin=" + uin + "; qqmusic_key=" + keyst;
}

string streamUrl(const json::Value& reply, bool session) {
    const json::Value* req = reply.value("req");
    string code = req ? req->str("code") : string();
    if (code == "500003") fail("auth_required", session ? LoginExpired : LoginNeeded);
    const json::Value* data = req ? req->value("data") : nullptr;
    const json::Value* info = data ? first(data->value("midurlinfo")) : nullptr;
    if (!req || !data || !info)
        fail(session ? "auth_required" : "resolve_failed",
             session ? LoginExpired : "QQ 音乐未返回播放信息");
    string purl = info->str("purl");
    if (purl.empty())
        fail("auth_required", session
                                  ? "QQ 音乐登录已失效或账号无权限播放此曲，请重新导入 Cookie 或检查会员状态"
                                  : LoginNeeded);

    string sip;
    if (const json::Value* sips = data->value("sip"))
        if (sips->isArray())
            for (const json::Value& candidate : sips->items) {
                string value = candidate.str();
                if (startsWithNoCase(value, "https://")) {
                    sip = value;
                    break;
                }
            }
    if (sip.empty()) sip = "https://isure.stream.qqmusic.qq.com/";
    string url = mediaUrl(sip + purl);
    if (url.empty()) fail("resolve_failed", "QQ 音乐返回的播放地址无效");
    return url;
}

// ---------------------------------------------------------------- collection

string pageUrl(const string& id, int begin) {
    return "/qzone/fcg-bin/fcg_ucc_getcdinfo_byids_cp.fcg?type=1&format=json&utf8=1&disstid=" + id +
           "&song_begin=" + std::to_string(begin) + "&song_num=100";
}

string trackTitle(const json::Value& song) {
    string name = label(&song, "songname", 180);
    const json::Value* singers = song.value("singer");
    const json::Value* singer = singers && singers->isArray() ? singers->at(0) : nullptr;
    string who = singer ? label(singer, "name", 60) : string();
    return who.empty() ? name : name + " - " + who;
}

string collection(const string& id) {
    string rows;
    int count = 0;
    bool useCookie = false;
    string cookie;
    int total = -1;
    for (int begin = 0; begin < 9999 && count < 9999; begin += 100) {
        json::Value reply = getJson(pageUrl(id, begin), useCookie ? &cookie : nullptr, 8 * 1024 * 1024);
        const json::Value* cd = first(reply.value("cdlist"));
        if (!cd && !useCookie && hasSavedSession()) {
            // Some lists are only readable with a session; retry once.
            cookie = cookieHeader();
            useCookie = true;
            reply = getJson(pageUrl(id, begin), &cookie, 8 * 1024 * 1024);
            cd = first(reply.value("cdlist"));
        }
        if (!cd) fail("unavailable", "QQ 音乐未允许读取此歌单，请确认链接或稍后重试");
        if (total < 0) {
            const json::Value* field = cd->value("total_song_num");
            total = field ? int(field->num()) : 0;
            if (total > 9999) fail("unavailable", "单次最多导入 9999 首，请先在 QQ 音乐拆分歌单");
        }
        const json::Value* songs = cd->value("songlist");
        if (!songs || !songs->isArray() || songs->items.empty()) break;
        for (const json::Value& song : songs->items) {
            string mid = song.str("songmid");
            if (!isSongMid(mid)) fail("resolve_failed", "QQ 音乐返回的曲目编号无效，未导入");
            if (!rows.empty()) rows += '\n';
            rows += "https://y.qq.com/n/ryqq/songDetail/" + mid + "\t" + trackTitle(song);
            ++count;
        }
        if (songs->items.size() < 100) break;
    }
    if (rows.empty()) fail("unavailable", "这个歌单还没有歌曲");
    return rows;
}

string run(const std::vector<string>& args) {
    if (args.size() != 2) badLink();
    const string& op = args[0];
    const string& target = args[1];

    if (op == "meta") {
        bool byId = false;
        string reference = songRef(target, byId);
        json::Value song = songInfo(reference, byId);
        string name = label(&song, "name", 180);
        const json::Value* singers = song.value("singer");
        const json::Value* singer = singers && singers->isArray() ? singers->at(0) : nullptr;
        string who = singer ? label(singer, "name", 60) : string();
        const json::Value* album = song.value("album");
        string thumb = mediaUrl("https://y.gtimg.cn/music/photo_new/T002R500x500M000" +
                                (album ? album->str("mid") : string()) + ".jpg");
        return "{\"title\":" + json::quote(who.empty() ? name : name + " - " + who) +
               ",\"thumbnail\":" + json::quote(thumb) + "}";
    }

    if (op == "play") {
        bool byId = false;
        string reference = songRef(target, byId);
        json::Value song = songInfo(reference, byId);
        string mid = song.str("mid");
        if (!isSongMid(mid)) fail("resolve_failed", "QQ 音乐返回的歌曲标识无效");

        string header = cookieHeader();
        if (header.empty()) fail("auth_required", LoginNeeded);
        string uin = uinDigits();

        // A fresh guid per request, as the .NET helper did.
        unsigned long long seed = std::stoull(ticks());
        unsigned guid = 10000000u + unsigned(seed % 90000000ull);

        string payload =
            "{\"comm\":{\"uin\":" + json::quote(uin) +
            ",\"ct\":24,\"cv\":4747474,\"platform\":\"yqq.json\",\"format\":\"json\"},"
            "\"req\":{\"module\":\"music.vkey.GetVkey\",\"method\":\"UrlGetVkey\",\"param\":{"
            "\"uin\":" + json::quote(uin) +
            ",\"filename\":[" + json::quote(vkeyFilename(song)) + "],"
            "\"guid\":" + json::quote(std::to_string(guid)) +
            ",\"songmid\":[" + json::quote(mid) + "],\"songtype\":[0],\"ctx\":0}}}";

        // The web gateway also reads the aliased cookies.
        string vkeyCookie = vkeyCookieHeader(header, uin);
        json::Value reply = postMusicu(payload, &vkeyCookie, 1024 * 1024);
        return "{\"url\":" + json::quote(streamUrl(reply, true)) + "}";
    }

    if (op == "collection") return "{\"rows\":" + json::quote(collection(playlistId(target))) + "}";
    badLink();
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
            int read = int(std::fread(input.data(), 1, input.size(), stdin));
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

CredentialResult res::qqmusicCredential(const std::string& action, const std::string& value) {
    try {
        if (action == "status") return hasSavedSession() ? CredentialResult::Saved : CredentialResult::Empty;
        if (action == "clear") {
            clearSession();
            return CredentialResult::Empty;
        }
        if (action == "save") {
            importCookie(value);
            return CredentialResult::Saved;
        }
        return CredentialResult::Invalid;
    } catch (const Failure&) {
        return CredentialResult::Invalid;
    } catch (...) {
        return CredentialResult::Failed;
    }
}

int res::qqmusicRun(const std::vector<std::string>& args, std::string& reply) {
    try {
        if (args.size() == 1 && args[0].rfind("credential-", 0) == 0)
            return credential(args[0]);

        try {
            reply = run(args);
        } catch (const Failure& failure) {
            reply = "{\"error\":" + json::quote(failure.code) +
                    ",\"message\":" + json::quote(failure.message) + "}";
        } catch (const std::exception&) {
            reply = "{\"error\":\"resolve_failed\",\"message\":" +
                    json::quote("处理 QQ 音乐响应或保存本地状态失败，请重试") + "}";
        }
        reply += "\n";
        return 0;
    } catch (...) {
        return 23;
    }
}

// The Android build links these sources into a library and calls the
// entry points above; the standalone helper keeps its main().
#ifndef NICOMUSIC_RESOLVER_AS_LIBRARY
int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    std::string reply;
    int code = res::qqmusicRun(args, reply);
    if (!reply.empty()) {
        std::fwrite(reply.data(), 1, reply.size(), stdout);
        std::fflush(stdout);
    }
    return code;
}
#endif // NICOMUSIC_RESOLVER_AS_LIBRARY
