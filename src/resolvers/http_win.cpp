// WinHTTP implementation of the resolver HTTP interface.
#include "http.hpp"

#include <windows.h>
#include <winhttp.h>

#include <vector>

namespace {

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring wide(std::size_t(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), wide.data(), size);
    return wide;
}

std::string narrow(const wchar_t* text, int length) {
    if (!text || length <= 0) return std::string();
    int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    std::string utf8(std::size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, length, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

struct Handle {
    HINTERNET value = nullptr;
    Handle() = default;
    explicit Handle(HINTERNET h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value) WinHttpCloseHandle(value); }
    explicit operator bool() const { return value != nullptr; }
};

struct Parts {
    bool ok = false;
    bool https = false;
    std::wstring host;
    std::wstring path;   // path + query
    INTERNET_PORT port = 0;
};

Parts split(const std::string& url) {
    Parts parts;
    std::wstring wide = widen(url);
    URL_COMPONENTS c{};
    c.dwStructSize = sizeof c;
    c.dwSchemeLength = DWORD(-1);
    c.dwHostNameLength = DWORD(-1);
    c.dwUrlPathLength = DWORD(-1);
    c.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(wide.c_str(), DWORD(wide.size()), 0, &c)) return parts;
    if (c.nScheme != INTERNET_SCHEME_HTTP && c.nScheme != INTERNET_SCHEME_HTTPS) return parts;
    parts.ok = true;
    parts.https = c.nScheme == INTERNET_SCHEME_HTTPS;
    parts.host.assign(c.lpszHostName, c.dwHostNameLength);
    parts.path.assign(c.lpszUrlPath, c.dwUrlPathLength);
    if (c.dwExtraInfoLength)
        parts.path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    parts.port = c.nPort;
    return parts;
}

http::Error classify(DWORD code) {
    switch (code) {
    case ERROR_WINHTTP_TIMEOUT:
        return http::Error::Timeout;
    default:
        return http::Error::Network;
    }
}

} // namespace

namespace http {

Response get(const Request& request) {
    Response out;
    Parts parts = split(request.url);
    if (!parts.ok) {
        out.error = Error::Network;
        return out;
    }

    Handle session(WinHttpOpen(L"NicoMusic/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        out.error = Error::Network;
        return out;
    }
    int timeout = request.timeoutMs;
    WinHttpSetTimeouts(session.value, timeout, timeout, timeout, timeout);

    Handle connection(WinHttpConnect(session.value, parts.host.c_str(), parts.port, 0));
    if (!connection) {
        out.error = Error::Network;
        return out;
    }

    DWORD flags = parts.https ? WINHTTP_FLAG_SECURE : 0;
    const wchar_t* method = request.body.empty() ? L"GET" : L"POST";
    Handle handle(WinHttpOpenRequest(connection.value, method, parts.path.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!handle) {
        out.error = Error::Network;
        return out;
    }
    if (!request.followRedirect) {
        DWORD disable = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(handle.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable);
    }

    std::wstring headers;
    headers += L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) NicoMusic\r\n";
    headers += L"Accept: */*\r\n";
    headers += L"Accept-Language: zh-CN,zh;q=0.9,en;q=0.8\r\n";
    if (!request.referer.empty()) headers += L"Referer: " + widen(request.referer) + L"\r\n";
    if (!request.cookie.empty()) headers += L"Cookie: " + widen(request.cookie) + L"\r\n";
    if (!request.range.empty()) headers += L"Range: bytes=" + widen(request.range) + L"\r\n";
    std::string body = request.body;
    if (!body.empty()) {
        headers += L"Content-Type: " +
                   widen(request.contentType.empty() ? "application/json" : request.contentType) +
                   L"\r\n";
    }

    if (!WinHttpSendRequest(handle.value, headers.c_str(), DWORD(headers.size()),
                            body.empty() ? WINHTTP_NO_REQUEST_DATA : body.data(), DWORD(body.size()),
                            DWORD(body.size()), 0) ||
        !WinHttpReceiveResponse(handle.value, nullptr)) {
        out.error = classify(GetLastError());
        return out;
    }

    DWORD status = 0;
    DWORD size = sizeof status;
    if (!WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        out.error = Error::Network;
        return out;
    }
    out.status = int(status);

    if (!request.followRedirect && status >= 300 && status < 400) {
        std::vector<wchar_t> buffer(2048);
        size = DWORD(buffer.size() * sizeof(wchar_t));
        if (WinHttpQueryHeaders(handle.value, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                buffer.data(), &size, WINHTTP_NO_HEADER_INDEX))
            out.location = narrow(buffer.data(), int(size / sizeof(wchar_t)));
        return out;
    }

    if (request.range == "0-0") return out; // the probe only needs the status

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(handle.value, &available)) {
            out.error = classify(GetLastError());
            return out;
        }
        if (!available) break;
        if (out.body.size() + available > request.maxBody) {
            out.error = Error::TooLarge;
            return out;
        }
        std::size_t offset = out.body.size();
        out.body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(handle.value, out.body.data() + offset, available, &read)) {
            out.error = classify(GetLastError());
            return out;
        }
        out.body.resize(offset + read);
        if (!read) break;
    }
    return out;
}

} // namespace http
