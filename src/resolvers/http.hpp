// Minimal blocking HTTP GET used by the source resolvers.
// The Windows build uses WinHTTP; the Android build supplies a libcurl version
// of the same interface (http_curl.cpp) so resolver code stays platform free.
#pragma once

#include <cstddef>
#include <string>

namespace http {

enum class Error {
    None,
    Timeout,
    Network,   // DNS, connect, TLS, reset
    TooLarge,  // body exceeded the caller's limit
};

struct Request {
    std::string url;
    std::string referer;
    std::string cookie;              // value for the Cookie header; empty to omit
    std::string range;               // value for the Range header; empty to omit
    std::string body;                // non-empty switches the request to POST
    std::string contentType;         // used with body
    int timeoutMs = 5000;
    bool followRedirect = false;
    std::size_t maxBody = 1024 * 1024;
};

struct Response {
    Error error = Error::None;
    int status = 0;                  // HTTP status when error == None
    std::string body;                // empty for redirects and 1-byte range probes
    std::string location;            // Location header when not following redirects
};

// Performs one GET. Never throws; failures are reported through Response::error.
Response get(const Request& request);

} // namespace http
