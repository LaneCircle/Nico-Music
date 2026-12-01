// NetEase Cloud Music resolver for NicoMusic.
//
// Command line contract (identical to the .NET helper it replaces):
//   netease play|meta|collection <target>   -> one line of UTF-8 JSON on stdout
//   netease credential-status|save|clear    -> exit code 20/21/22/23, cookie on stdin
//
// Only https requests to music.163.com carry the saved session. Nothing secret
// travels through argv or stdout.

#include "common.hpp"
#include "http.hpp"
#include "json.hpp"
#include "resolver.hpp"

#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

using namespace res;
using std::string;

namespace {

const char* const Origin = "https://music.163.com/";
const char* const Entropy = "NicoMusic/netease/session/v1";
const char* const LoginNeeded = "请在「设置 → 插件」导入网易云音乐 Cookie";
const char* const LoginExpired = "网易云登录已失效，请重新导入 Cookie";
const std::size_t MaxCookieInput = 16384;

[[noreturn]] void badLink() { fail("resolve_failed", "请粘贴网易云音乐单曲链接，而不是歌单或专辑链接"); }

// ---------------------------------------------------------------- session I/O

string homeDirectory() {
    string home = environment("NICOMUSIC_HOME");
    if (!home.empty()) return home;
    string base = environment("LOCALAPPDATA");
    if (base.empty()) base = ".";
    string current = base + "\\NicoMusic";
    string legacy = base + "\\BiliMusic";
    if (!fileExists(current) && fileExists(legacy)) return legacy;
    return current;
}

string sessionFile() { return homeDirectory() + "\\source-data\\netease\\session.bin"; }

bool readSession(string& value) { return readSecret(sessionFile(), Entropy, value); }

bool hasSavedSession() { return fileExists(sessionFile()); }

void clearSession() { removeFile(sessionFile()); }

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
    writeSecret(sessionFile(), Entropy, value);
}

// ---------------------------------------------------------------- service API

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
    Uri uri = parseUri(url);
    if (!uri.ok) return string();
    if (!endsWithNoCase(uri.host, ".music.126.net") && !endsWithNoCase(uri.host, ".music.163.com"))
        return string();
    return "https://" + uri.host + uri.path + (uri.query.empty() ? "" : "?" + uri.query);
}

bool loginRejected(const string& code) { return code == "301" || code == "401"; }
bool accessDenied(const string& code) { return code == "-110" || code == "403"; }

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
        Uri uri = parseUri(current);
        if (!uri.ok) badLink();
        if (uri.host == "163cn.tv") {
            if (redirects == 3) badLink();
            string path = uri.path;
            if (path.size() < 2 || path.size() > 82 || path[0] != '/') badLink();
            for (std::size_t i = 1; i < path.size(); ++i) {
                char c = path[i];
                bool valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                             (c >= '0' && c <= '9') || c == '_' || c == '-';
                if (!valid && !(c == '/' && i + 1 == path.size())) badLink();
            }
            http::Request request;
            request.url = "https://163cn.tv" + path;
            request.timeoutMs = 5000;
            http::Response response = http::get(request);
            if (response.error == http::Error::Timeout) fail("timeout", "连接网易云超时");
            if (response.error != http::Error::None) fail("network", "无法连接网易云音乐，请检查网络后重试");
            if (response.status < 300 || response.status >= 400 || response.location.empty()) badLink();
            current = response.location.rfind("http", 0) == 0
                          ? response.location
                          : string("https://163cn.tv") + (response.location[0] == '/' ? "" : "/") +
                                response.location;
            continue;
        }
        if (uri.host != "music.163.com" && uri.host != "y.music.163.com") badLink();
        string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0 ? uri.fragment : uri.route();
        auto question = route.find('?');
        if (question == string::npos) badLink();
        string routePath = route.substr(0, question);
        string normalized = routePath;
        if (normalized.size() > 1 && normalized.back() == '/') normalized.pop_back();
        if (normalized != "/song" && normalized != "/m/song") badLink();
        string id = queryValue(route.substr(question + 1), "id");
        if (!isDigits(id, 1, 19)) badLink();
        return id;
    }
    badLink();
}

string playlistId(const string& input) {
    const char* invalidMessage = "歌单链接无效，请复制网易云歌单页面的完整地址";
    if (input.size() > 8192) fail("resolve_failed", invalidMessage);
    Uri uri = parseUri(input);
    if (!uri.ok || (uri.host != "music.163.com" && uri.host != "y.music.163.com"))
        fail("resolve_failed", invalidMessage);
    string route = uri.path == "/" && uri.fragment.rfind("/", 0) == 0 ? uri.fragment : uri.route();
    auto question = route.find('?');
    string routePath = question == string::npos ? route : route.substr(0, question);
    string query = question == string::npos ? string() : route.substr(question + 1);

    string candidate;
    bool shapeOk = false;
    for (const char* prefix : {"/playlist", "/m/playlist", "/my/m/music/playlist"}) {
        string p = prefix;
        if (routePath == p || routePath == p + "/") {
            shapeOk = true;
            break;
        }
        if (routePath.size() > p.size() + 1 && routePath.compare(0, p.size(), p) == 0 &&
            routePath[p.size()] == '/') {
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
    if (!candidate.empty() && !queryId.empty() && queryId != candidate)
        fail("resolve_failed", invalidMessage);
    string id = candidate.empty() ? queryId : candidate;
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
    if (!playlist || !ids || !ids->isArray())
        fail("resolve_failed", "处理网易云响应或保存本地状态失败，请重试");
    double total = 0;
    if (const json::Value* field = playlist->value("trackCount")) total = field->num();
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

CredentialResult res::neteaseCredential(const std::string& action, const std::string& value) {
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

int res::neteaseRun(const std::vector<std::string>& args, std::string& reply) {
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
                    json::quote("处理网易云响应或保存本地状态失败，请重试") + "}";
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
    int code = res::neteaseRun(args, reply);
    if (!reply.empty()) {
        std::fwrite(reply.data(), 1, reply.size(), stdout);
        std::fflush(stdout);
    }
    return code;
}
#endif // NICOMUSIC_RESOLVER_AS_LIBRARY
