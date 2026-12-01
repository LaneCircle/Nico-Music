// Bilibili resolver for NicoMusic.
//
// The upstream plugin shells out to yt-dlp for this source. This resolver talks
// to the same public web APIs so the Android client (and, later, the PC build)
// no longer needs a Python runtime:
//   bilibili play|meta|collection <target>   -> one line of UTF-8 JSON on stdout
//
// play returns the shape the plugin's Lua expected from yt-dlp
// ({"url", "title", "http_headers"}), so the adapter only has to forward it.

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

const char* const ApiOrigin = "https://api.bilibili.com";
const char* const Referer = "https://www.bilibili.com/";
const char* const UserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/120.0.0.0 Safari/537.36";

[[noreturn]] void badLink() { fail("resolve_failed", "请粘贴 B 站视频链接"); }

json::Value getApi(const string& path, std::size_t maxChars) {
    http::Request request;
    request.url = string(ApiOrigin) + path;
    request.referer = Referer;
    request.timeoutMs = 8000;
    request.maxBody = maxChars;
    http::Response response = http::get(request);
    if (!environment("NICOMUSIC_DEBUG").empty()) {
        std::fprintf(stderr, "url=%s\nstatus=%d error=%d\nbody=%.600s\n", request.url.c_str(),
                     response.status, int(response.error), response.body.c_str());
    }
    if (response.error == http::Error::Timeout) fail("timeout", "连接 B 站超时，请稍后重试");
    if (response.error == http::Error::TooLarge) fail("resolve_failed", "B 站响应过大，无法完整读取");
    if (response.error != http::Error::None) fail("network", "无法连接 B 站，请检查网络后重试");
    if (response.status != 200) fail("network", "B 站接口未返回成功响应");
    try {
        return json::parse(response.body);
    } catch (const json::ParseError&) {
        fail("resolve_failed", "处理 B 站响应失败，请重试");
    }
}

// Checks code/message before any field access; B 站 returns code 0 on success.
const json::Value& apiData(const json::Value& reply) {
    string code = reply.str("code");
    if (code != "0") {
        if (code == "-404" || code == "-400") fail("unavailable", "B 站未找到该视频，可能已删除或需要登录");
        if (code == "-403") fail("auth_required", "B 站拒绝了请求，请在设置中导入 Cookie");
        fail("unavailable", "B 站未返回该视频的信息");
    }
    const json::Value* data = reply.value("data");
    if (!data) fail("resolve_failed", "B 站未返回该视频的信息");
    return *data;
}

struct VideoRef {
    string bvid;   // empty when only an aid is known
    string aid;
    int page = 1;
};

bool isBvid(const string& s) {
    if (s.size() != 12 || (s[0] != 'B' || s[1] != 'V')) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
            return false;
    return true;
}

VideoRef parseVideoUrl(const string& input) {
    if (input.size() > 8192) badLink();
    string current = input;
    for (int redirects = 0; redirects <= 3; ++redirects) {
        Uri uri = parseUri(current);
        if (!uri.ok) badLink();
        if (uri.host == "b23.tv") {
            if (redirects == 3) badLink();
            http::Request request;
            request.url = string("https://b23.tv") + uri.path;
            request.timeoutMs = 8000;
            http::Response response = http::get(request);
            if (response.error != http::Error::None || response.status < 300 || response.status >= 400)
                fail("unavailable", "无法展开 B 站短链，请直接粘贴完整视频地址");
            current = response.location;
            continue;
        }
        if (uri.host != "www.bilibili.com" && uri.host != "bilibili.com" &&
            uri.host != "m.bilibili.com")
            badLink();

        // /video/BVxxxxxxxxxx or /video/av12345
        const string prefix = "/video/";
        if (uri.path.compare(0, prefix.size(), prefix) != 0) badLink();
        string rest = uri.path.substr(prefix.size());
        if (!rest.empty() && rest.back() == '/') rest.pop_back();
        VideoRef ref;
        if (isBvid(rest)) {
            ref.bvid = rest;
        } else if (rest.size() > 2 && lower(rest.substr(0, 2)) == "av" &&
                   isDigits(rest.substr(2), 1, 19)) {
            ref.aid = rest.substr(2);
        } else {
            badLink();
        }
        string page = queryValue(uri.query, "p");
        if (isDigits(page, 1, 5)) ref.page = std::stoi(page);
        if (ref.page < 1 || ref.page > 9999) ref.page = 1;
        return ref;
    }
    badLink();
}

string viewPath(const VideoRef& ref) {
    return string("/x/web-interface/view?") + (ref.bvid.empty() ? "aid=" + ref.aid : "bvid=" + ref.bvid);
}

// Picks the cid of the requested page from a view reply.
string pageCid(const json::Value& data, const VideoRef& ref) {
    if (ref.page > 1) {
        if (const json::Value* pages = data.value("pages"))
            if (pages->isArray())
                for (const json::Value& page : pages->items)
                    if (int(page.num()) == ref.page) return page.str("cid");
        fail("unavailable", "B 站未找到该分 P，请检查链接");
    }
    return data.str("cid");
}

string thumbnail(const json::Value& data) {
    string pic = data.str("pic");
    if (pic.rfind("http://", 0) == 0) pic = "https://" + pic.substr(7);
    return pic;
}

string collection(const json::Value& data) {
    const json::Value* season = data.value("ugc_season");
    const json::Value* sections = season ? season->value("sections") : nullptr;
    if (!sections || !sections->isArray() || sections->items.empty())
        fail("unavailable", "这个视频不属于合集，无法导入");

    string rows;
    int count = 0;
    for (const json::Value& section : sections->items) {
        const json::Value* episodes = section.value("episodes");
        if (!episodes || !episodes->isArray()) continue;
        for (const json::Value& episode : episodes->items) {
            string bvid = episode.str("bvid");
            if (!isBvid(bvid)) continue;
            string title = label(&episode, "title", 180);
            if (!rows.empty()) rows += '\n';
            rows += "https://www.bilibili.com/video/" + bvid + "\t" + title;
            if (++count >= 9999) fail("unavailable", "单次最多导入 9999 首，请先拆分合集");
        }
    }
    if (rows.empty()) fail("unavailable", "这个合集还没有视频");
    return rows;
}

string run(const std::vector<string>& args) {
    if (args.size() != 2) badLink();
    const string& op = args[0];
    VideoRef ref = parseVideoUrl(args[1]);

    if (op == "collection") {
        json::Value reply = getApi(viewPath(ref), 4 * 1024 * 1024);
        return "{\"rows\":" + json::quote(collection(apiData(reply))) + "}";
    }
    if (op != "meta" && op != "play") badLink();

    json::Value reply = getApi(viewPath(ref), 4 * 1024 * 1024);
    const json::Value& data = apiData(reply);
    string title = label(&data, "title", 180);

    if (op == "meta")
        return "{\"title\":" + json::quote(title) +
               ",\"thumbnail\":" + json::quote(thumbnail(data)) + "}";

    string cid = pageCid(data, ref);
    if (cid.empty()) fail("resolve_failed", "B 站未返回该视频的分集标识");

    // fnval=16 asks for DASH audio/video streams separately.
    string path = "/x/player/playurl?" + (ref.bvid.empty() ? "avid=" + ref.aid : "bvid=" + ref.bvid) +
                  "&cid=" + cid + "&fnval=16&fourk=1";
    json::Value playReply = getApi(path, 4 * 1024 * 1024);
    const json::Value& play = apiData(playReply);

    string url;
    if (const json::Value* dash = play.value("dash"))
        if (const json::Value* audio = dash->value("audio"))
            if (audio->isArray()) {
                double best = -1;
                for (const json::Value& stream : audio->items) {
                    const json::Value* bandwidthField = stream.value("bandwidth");
                    double value = bandwidthField ? bandwidthField->num() : 0;
                    if (value <= best) continue;
                    string candidate = stream.str("baseUrl");
                    if (candidate.empty()) candidate = stream.str("base_url");
                    if (candidate.empty()) continue;
                    best = value;
                    url = candidate;
                }
            }
    if (url.empty())
        if (const json::Value* durl = play.value("durl"))
            if (durl->isArray() && !durl->items.empty()) url = durl->items[0].str("url");
    if (url.empty()) fail("unavailable", "B 站未提供可播放的音频流（可能需要登录或大会员）");
    if (url.rfind("http://", 0) == 0) url = "https://" + url.substr(7);

    // Mirrors what yt-dlp reported, so the plugin adapter can forward it as is.
    return "{\"url\":" + json::quote(url) + ",\"title\":" + json::quote(title) +
           ",\"http_headers\":{\"Referer\":" + json::quote(Referer) +
           ",\"User-Agent\":" + json::quote(UserAgent) + "}}";
}

} // namespace

int res::bilibiliRun(const std::vector<std::string>& args, std::string& reply) {
    try {
        try {
            reply = run(args);
        } catch (const Failure& failure) {
            reply = "{\"error\":" + json::quote(failure.code) +
                    ",\"message\":" + json::quote(failure.message) + "}";
        } catch (const std::exception&) {
            reply = "{\"error\":\"resolve_failed\",\"message\":" +
                    json::quote("处理 B 站响应失败，请重试") + "}";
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
    int code = res::bilibiliRun(args, reply);
    if (!reply.empty()) {
        std::fwrite(reply.data(), 1, reply.size(), stdout);
        std::fflush(stdout);
    }
    return code;
}
#endif // NICOMUSIC_RESOLVER_AS_LIBRARY
