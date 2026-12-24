// Phase H-a: HTTPS GET over WinHTTP (a Windows system library, no new dependency). Hosts are fixed
// and redirects refused, so an API response can not point the engine anywhere else.

#include "yunreal/asset/polyhaven.hpp"

#include <format>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

namespace yr::asset::polyhaven {

namespace {

constexpr std::array<std::string_view, 2> kHosts = {"api.polyhaven.com", "dl.polyhaven.org"};

#ifdef _WIN32
struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

[[nodiscard]] std::wstring widen(std::string_view s) { // the allowed URLs are ASCII
    return std::wstring(s.begin(), s.end());
}
#endif

} // namespace

bool url_allowed(std::string_view url) noexcept {
    constexpr std::string_view scheme = "https://";
    if (!url.starts_with(scheme) || url.size() > 2048) return false;
    for (const char c : url) {
        if (c <= ' ' || c > '~' || c == '\\' || c == '#') return false;
    }
    url.remove_prefix(scheme.size());
    const usize slash = url.find('/');
    if (slash == std::string_view::npos) return false;
    const std::string_view host = url.substr(0, slash); // no user@ and no port: exact match
    for (const std::string_view allowed : kHosts) {
        if (host == allowed) return true;
    }
    return false;
}

Result<std::string> http_get(const std::string& url, u64 max_bytes) {
    if (!url_allowed(url)) {
        return make_error(ErrorCode::InvalidArgument, "Poly Haven URL not allowed: " + url);
    }
#ifdef _WIN32
    const auto fail = [&url](std::string_view what) {
        return make_error(ErrorCode::IoError,
                          std::format("{} failed (WinHTTP {}): {}", what, GetLastError(), url));
    };
    const usize host_begin = sizeof("https://") - 1;
    const usize path_begin = url.find('/', host_begin);
    const std::wstring host = widen(std::string_view(url).substr(host_begin, path_begin - host_begin));
    const std::wstring path = widen(std::string_view(url).substr(path_begin));

    Handle session{WinHttpOpen(widen(kUserAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) return fail("WinHttpOpen");
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
    Handle connection{WinHttpConnect(session.h, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.h) return fail("WinHttpConnect");
    Handle request{WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request.h) return fail("WinHttpOpenRequest");
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects))) {
        return fail("WinHttpSetOption");
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return fail("HTTPS request");
    }
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return fail("WinHttpQueryHeaders");
    }
    if (status != 200) {
        return make_error(status == 404 ? ErrorCode::NotFound : ErrorCode::IoError,
                          std::format("HTTP {}: {}", status, url));
    }
    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) return fail("WinHttpQueryDataAvailable");
        if (available == 0) break;
        if (body.size() + available > max_bytes) {
            return make_error(ErrorCode::InvalidArgument,
                              std::format("Download larger than {} bytes: {}", max_bytes, url));
        }
        const usize at = body.size();
        body.resize(at + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, body.data() + at, available, &read)) return fail("WinHttpReadData");
        body.resize(at + read);
    }
    return body;
#else
    (void)max_bytes;
    return make_error(ErrorCode::UnsupportedFeature, "Poly Haven downloads need Windows (WinHTTP).");
#endif
}

} // namespace yr::asset::polyhaven
