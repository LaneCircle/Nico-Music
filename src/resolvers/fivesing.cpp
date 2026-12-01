// 5sing resolver for NicoMusic.
//
// Command line contract (identical to the .NET helper it replaces):
//   [0m5sing meta|play <target>   -> one line of UTF-8 JSON on stdout
//   any other argument list      -> exit code 2 without output
//
// The request URL is signed with MD5 over a fixed public web-app key; no user
// credential is involved and nothing secret is printed.

#include "common.hpp"
#include "http.hpp"
#include "json.hpp"
#include "md5.hpp"
#include "resolver.hpp"

#include <cstdio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

using namespace res;
using std::string;

namespace {

const char* const Origin = "https://5sing.kugou.com";
const char* const Api = "https://5sservice.kugou.com/song/getsongurl";
// Public web-player request format, not a user credential.
const char* const WebAppKey = "5uytoxQewcvIc1gn1PlNF0T2jbbOzRl5";
const std::size_t ResponseLimit = 65536;

string errorJson(const char* code, const char* message) {
    return "{\"error\":" + json::quote(code) + ",\"message\":" + json::quote(message) + "}";
}

string uuidHex() {
    // 32 lowercase hex digits, matching Guid.NewGuid().ToString("N").
    unsigned long long seed = 0;
    for (char c : ticks()) seed = seed * 131 + static_cast<unsigned char>(c);
    static const char* digits = "0123456789abcdef";
    string out;
    out.reserve(32);
    unsigned long long state = seed ^ 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < 32; ++i) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        out += digits[(state >> 33) & 0xF];
    }
    return out;
}

string requestUrl(const string& kind, const string& id) {
    string session = uuidHex();
    long long millis = (std::stoll(ticks()) - 621355968000000000LL) / 10000;
    // SortedDictionary with an ordinal comparer: compare code units.
    const char* keys[] = {"appid", "clienttime", "clientver", "dfid",
                          "mid",   "songid",     "songtype",  "uuid", "version"};
    string values[] = {"2918",   std::to_string(millis), "1000", "-",
                       session, id,                      kind,   session, "6.6.72"};

    // The signature covers the parameters concatenated without separators,
    // while the query joins them with '&'.
    string joined, concatenated;
    for (int i = 0; i < 9; ++i) {
        string pair = string(keys[i]) + "=" + values[i];
        if (i) joined += '&';
        joined += pair;
        concatenated += pair;
    }
    string signature = hash::md5Hex(string(WebAppKey) + concatenated + WebAppKey);
    return string(Api) + "?" + joined + "&signature=" + signature;
}

// Accepts http(s) URLs on a kugou host; upgrades the scheme to https.
string httpsMedia(const json::Value* value) {
    if (!value) return string();
    string text = value->str();
    if (text.empty() || text.size() > 2048) return string();
    for (unsigned char c : text)
        if (c <= 0x20 || c == 0x7F || c == '\\') return string();
    Uri uri = parseUri(text);
    if (!uri.ok) return string();
    if (!endsWithNoCase(uri.host, ".kugou.com")) return string();
    return "https://" + uri.host + uri.path + (uri.query.empty() ? "" : "?" + uri.query);
}

// https?://5sing.kugou.com/(yc|fc|bz)/<id>.html with an optional ?query/#fragment
bool parseSongPage(const string& target, string& kind, string& id) {
    if (target.size() > 8192) return false;
    Uri uri = parseUri(target);
    if (!uri.ok || uri.host != "5sing.kugou.com") return false;
    for (char c : uri.query + uri.fragment)
        if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) == 0x7F)
            return false;
    const string& path = uri.path;
    std::size_t slash = path.find('/', 1);
    if (slash == string::npos) return false;
    kind = lower(path.substr(1, slash - 1));
    if (kind != "yc" && kind != "fc" && kind != "bz") return false;
    string rest = path.substr(slash + 1);
    const string suffix = ".html";
    if (rest.size() <= suffix.size() ||
        rest.compare(rest.size() - suffix.size(), suffix.size(), suffix) != 0)
        return false;
    id = rest.substr(0, rest.size() - suffix.size());
    return isDigits(id, 1, 10);
}

string resolve(const string& op, const string& target) {
    string kind, id;
    if (!parseSongPage(target, kind, id))
        return errorJson("unavailable", "请使用 5sing 官网的原创、翻唱或伴奏单曲页面链接。");

    http::Request request;
    request.url = requestUrl(kind, id);
    request.referer = string(Origin) + "/";
    request.timeoutMs = 5000;
    request.maxBody = ResponseLimit;
    http::Response response = http::get(request);
    if (!environment("NICOMUSIC_DEBUG").empty()) {
        std::fprintf(stderr, "url=%s\nstatus=%d error=%d\nbody=%s\n", request.url.c_str(),
                     response.status, int(response.error), response.body.c_str());
    }

    // The .NET helper maps these statuses to "not provided" and everything else
    // through the WebException handler.
    if (response.error == http::Error::Timeout)
        return errorJson("timeout", "连接 5sing 超时，请稍后重试。");
    if (response.error == http::Error::TooLarge || response.status == 403 ||
        response.status == 401 || response.status == 404)
        return errorJson("unavailable", "5sing 未提供这首歌的公开播放地址。");
    if (response.error != http::Error::None || response.status != 200)
        return errorJson("network", "无法连接 5sing，请检查网络后重试。");

    json::Value reply;
    try {
        reply = json::parse(response.body);
    } catch (const json::ParseError&) {
        return errorJson("resolve_failed", "5sing 返回了无法识别的播放信息。");
    }

    const json::Value* success = reply.find("success");
    if (!success || success->type != json::Type::Bool)
        return errorJson("resolve_failed", "5sing 返回了无法识别的播放信息。");
    if (!success->boolean)
        return errorJson("unavailable", "5sing 未提供这首歌的公开播放地址。");

    const json::Value* data = reply.value("data");
    if (!data || data->str("songid") != id || data->str("songtype") != kind)
        return errorJson("resolve_failed", "5sing 返回的歌曲与链接不匹配。");

    string title = labelText(data->str("songName"), 0x7FFFFFFF, true);
    const json::Value* user = data->value("user");
    string thumbnail = user ? httpsMedia(user->find("I")) : string();

    if (op == "meta")
        return "{\"title\":" + json::quote(title) + ",\"thumbnail\":" + json::quote(thumbnail) + "}";

    const json::Value* album = data->find("DigitalAlbumID");
    if (album && album->str() != "0")
        return errorJson("unavailable", "此插件不支持数字专辑或需要购买的歌曲。");

    for (const char* quality : {"squrl", "hqurl", "lqurl"}) {
        string stream = httpsMedia(data->find(quality));
        if (stream.empty()) continue;
        Uri parsed = parseUri(stream);
        bool audio = endsWithNoCase(parsed.path, ".mp3") || endsWithNoCase(parsed.path, ".m4a") ||
                     endsWithNoCase(parsed.path, ".aac");
        if (!audio) continue; // the .NET helper checked the URL path, ignoring query
        return "{\"url\":" + json::quote(stream) + ",\"title\":" + json::quote(title) + "}";
    }
    return errorJson("unavailable", "5sing 未提供这首歌的公开播放地址。");
}

} // namespace

int res::fivesingRun(const std::vector<std::string>& args, std::string& reply) {
    // Exactly two arguments, as the .NET helper required.
    if (args.size() != 2) return 2;
    if (args[0] != "meta" && args[0] != "play") return 2;
    try {
        reply = resolve(args[0], args[1]);
    } catch (const Failure& failure) {
        reply = errorJson(failure.code.c_str(), failure.message.c_str());
    } catch (const std::exception&) {
        reply = errorJson("resolve_failed", "5sing 返回了无法识别的播放信息。");
    }
    reply += "\n";
    return 0;
}

// The Android build links these sources into a library and calls the
// entry points above; the standalone helper keeps its main().
#ifndef NICOMUSIC_RESOLVER_AS_LIBRARY
int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    std::string reply;
    int code = res::fivesingRun(args, reply);
    if (!reply.empty()) {
        std::fwrite(reply.data(), 1, reply.size(), stdout);
        std::fflush(stdout);
    }
    return code;
}
#endif // NICOMUSIC_RESOLVER_AS_LIBRARY
