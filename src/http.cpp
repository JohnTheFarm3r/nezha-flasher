#include "http.h"

#include <windows.h>
#include <winhttp.h>

#include <vector>

#include "util.h"

namespace {

struct Url {
    std::wstring host, path;
    INTERNET_PORT port = 443;
    bool https = true;
};

bool ParseUrl(const std::string& u, Url& out) {
    std::wstring w = Widen(u);
    URL_COMPONENTS c{};
    c.dwStructSize = sizeof(c);
    wchar_t host[256], path[4096], extra[4096];
    c.lpszHostName = host;
    c.dwHostNameLength = 256;
    c.lpszUrlPath = path;
    c.dwUrlPathLength = 4096;
    c.lpszExtraInfo = extra;
    c.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &c)) return false;
    out.host.assign(c.lpszHostName, c.dwHostNameLength);
    out.path.assign(c.lpszUrlPath, c.dwUrlPathLength);
    out.path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    out.port = c.nPort;
    out.https = c.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

HINTERNET Session() {
    static HINTERNET s = WinHttpOpen(L"LOS-Xiaomi17Ultra-Flasher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    return s;
}

struct Request {
    HINTERNET conn = nullptr, req = nullptr;
    ~Request() {
        if (req) WinHttpCloseHandle(req);
        if (conn) WinHttpCloseHandle(conn);
    }
};

std::wstring QueryHeader(HINTERNET req, DWORD info) {
    DWORD size = 0;
    WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return {};
    std::wstring v(size / sizeof(wchar_t), 0);
    if (!WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, v.data(), &size, WINHTTP_NO_HEADER_INDEX))
        return {};
    v.resize(size / sizeof(wchar_t));
    return v;
}

std::string CustomHeader(HINTERNET req, const wchar_t* name) {
    DWORD size = 0;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return {};
    std::wstring v(size / sizeof(wchar_t), 0);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, v.data(), &size, WINHTTP_NO_HEADER_INDEX)) return {};
    v.resize(size / sizeof(wchar_t));
    return Narrow(v);
}

// Sends one request without following redirects. Returns the status code, 0 on failure.
int Send(Request& r, const std::string& url, const std::string& accept,
         uint64_t rangeFrom, std::string& error, const std::string& ifNoneMatch = "") {
    Url u;
    if (!ParseUrl(url, u)) {
        error = "Invalid address";
        return 0;
    }
    r.conn = WinHttpConnect(Session(), u.host.c_str(), u.port, 0);
    if (!r.conn) {
        error = "No connection to " + Narrow(u.host);
        return 0;
    }
    r.req = WinHttpOpenRequest(r.conn, L"GET", u.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                               WINHTTP_DEFAULT_ACCEPT_TYPES, u.https ? WINHTTP_FLAG_SECURE : 0);
    if (!r.req) {
        error = "Request failed";
        return 0;
    }
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(r.req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    std::wstring headers = L"User-Agent: LOS-Xiaomi17Ultra-Flasher\r\n";
    if (!accept.empty()) headers += L"Accept: " + Widen(accept) + L"\r\n";
    if (u.host == L"api.github.com") headers += L"X-GitHub-Api-Version: 2022-11-28\r\n";
    if (rangeFrom > 0) headers += L"Range: bytes=" + std::to_wstring(rangeFrom) + L"-\r\n";
    if (!ifNoneMatch.empty()) headers += L"If-None-Match: " + Widen(ifNoneMatch) + L"\r\n";
    if (!WinHttpSendRequest(r.req, headers.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r.req, nullptr)) {
        error = "No internet connection or the server did not answer";
        return 0;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(r.req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    return (int)status;
}

bool IsRedirect(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

}  // namespace

HttpResponse HttpGet(const std::string& url, const std::string& accept, const std::string& ifNoneMatch) {
    HttpResponse res;
    std::string cur = url;
    for (int hop = 0; hop < 5; hop++) {
        Request r;
        res.status = Send(r, cur, accept, 0, res.error, hop == 0 ? ifNoneMatch : std::string());
        if (res.status == 0) return res;
        if (IsRedirect(res.status)) {
            cur = Narrow(QueryHeader(r.req, WINHTTP_QUERY_LOCATION));
            continue;
        }
        res.etag = Narrow(QueryHeader(r.req, WINHTTP_QUERY_ETAG));
        if ((res.status == 403 || res.status == 429) && CustomHeader(r.req, L"X-RateLimit-Remaining") == "0") {
            res.rateLimited = true;
            res.rateReset = _strtoi64(CustomHeader(r.req, L"X-RateLimit-Reset").c_str(), nullptr, 10);
        }
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(r.req, &avail) && avail > 0) {
            std::string chunk(avail, 0);
            DWORD read = 0;
            if (!WinHttpReadData(r.req, chunk.data(), avail, &read)) break;
            res.body.append(chunk.data(), read);
        }
        return res;
    }
    res.error = "Too many redirects";
    return res;
}

bool HttpDownload(const std::string& url, const std::wstring& dest,
                  const std::function<void(uint64_t, uint64_t)>& onProgress, const std::atomic<bool>& cancel,
                  std::string& error) {
    std::wstring part = dest + L".part";
    uint64_t have = FileSize(part);
    std::string cur = url;
    for (int hop = 0; hop < 5; hop++) {
        Request r;
        int status = Send(r, cur, "application/octet-stream", have, error);
        if (status == 0) return false;
        if (IsRedirect(status)) {
            cur = Narrow(QueryHeader(r.req, WINHTTP_QUERY_LOCATION));
            continue;
        }
        if (status == 416 && have > 0) {
            // Already complete on disk.
            MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING);
            return true;
        }
        if (status != 200 && status != 206) {
            error = "Download failed (HTTP " + std::to_string(status) + ")";
            return false;
        }
        if (status == 200) have = 0;
        uint64_t total = 0;
        std::wstring len = QueryHeader(r.req, WINHTTP_QUERY_CONTENT_LENGTH);
        if (!len.empty()) total = _wcstoui64(len.c_str(), nullptr, 10) + have;

        HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, have ? OPEN_EXISTING : CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            error = "Cannot write to the download folder";
            return false;
        }
        if (have) {
            LARGE_INTEGER zero{};
            SetFilePointerEx(f, zero, nullptr, FILE_END);
        }
        std::vector<char> buf(1 << 20);
        uint64_t done = have;
        bool ok = true;
        for (;;) {
            if (cancel) {
                error = "Cancelled";
                ok = false;
                break;
            }
            DWORD read = 0;
            if (!WinHttpReadData(r.req, buf.data(), (DWORD)buf.size(), &read)) {
                error = "Connection lost. Start again to resume.";
                ok = false;
                break;
            }
            if (read == 0) break;
            DWORD written = 0;
            if (!WriteFile(f, buf.data(), read, &written, nullptr) || written != read) {
                error = "Disk is full or not writable";
                ok = false;
                break;
            }
            done += read;
            if (onProgress) onProgress(done, total);
        }
        CloseHandle(f);
        if (!ok) return false;
        if (total && done != total) {
            error = "Download incomplete. Start again to resume.";
            return false;
        }
        if (!MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            error = "Cannot finish the download file";
            return false;
        }
        return true;
    }
    error = "Too many redirects";
    return false;
}
