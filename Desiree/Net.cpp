#include "Net.h"
#include "Util.h"
#include <windows.h>
#include <winhttp.h>
#include <wininet.h>
#include <algorithm>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "wininet.lib")

namespace ds {

UrlParts ParseUrl(const std::string& url) {
    UrlParts p;
    std::string rest = url;
    size_t schemeEnd = rest.find("://");
    if (schemeEnd != std::string::npos) {
        std::string scheme = StringToLower(rest.substr(0, schemeEnd));
        p.https = scheme != "http";
        rest = rest.substr(schemeEnd + 3);
    }
    size_t slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    p.path = slash == std::string::npos ? "/" : rest.substr(slash);
    size_t colon = authority.find(':');
    if (colon == std::string::npos) {
        p.host = authority;
        p.port = p.https ? 443 : 80;
    } else {
        p.host = authority.substr(0, colon);
        p.port = static_cast<unsigned short>(std::atoi(authority.c_str() + colon + 1));
    }
    p.valid = !p.host.empty() && p.port != 0;
    return p;
}

static HttpResult Request(const std::string& url,
                          const std::vector<std::pair<std::string, std::string>>& headers,
                          const std::string& body,
                          bool post,
                          int timeoutMs) {
    HttpResult result;
    UrlParts parts = ParseUrl(url);
    if (!parts.valid) { result.error = "invalid URL: " + url; return result; }

    bool loopback = parts.host == "127.0.0.1" || parts.host == "localhost" || parts.host == "::1";
    HINTERNET session = WinHttpOpen(L"DesireeCore/1.0",
                                    loopback ? WINHTTP_ACCESS_TYPE_NO_PROXY
                                             : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { result.error = "WinHttpOpen failed: " + std::to_string(GetLastError()); return result; }

    DWORD ms = static_cast<DWORD>(std::max(1000, timeoutMs));
    WinHttpSetOption(session, WINHTTP_OPTION_CONNECT_TIMEOUT, &ms, sizeof(ms));
    WinHttpSetOption(session, WINHTTP_OPTION_SEND_TIMEOUT, &ms, sizeof(ms));
    WinHttpSetOption(session, WINHTTP_OPTION_RECEIVE_TIMEOUT, &ms, sizeof(ms));

    HINTERNET connection = WinHttpConnect(session, Utf8ToWide(parts.host).c_str(), parts.port, 0);
    if (!connection) {
        result.error = "cannot reach " + parts.host + " (" + std::to_string(GetLastError()) + ")";
        WinHttpCloseHandle(session);
        return result;
    }

    std::wstring method = post ? L"POST" : L"GET";
    HINTERNET request = WinHttpOpenRequest(connection, method.c_str(), Utf8ToWide(parts.path).c_str(),
                                           nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           parts.https ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        result.error = "WinHttpOpenRequest failed: " + std::to_string(GetLastError());
        WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
        return result;
    }

    // Timeouts set only on the session handle are not reliably inherited by requests.
    WinHttpSetOption(request, WINHTTP_OPTION_CONNECT_TIMEOUT, &ms, sizeof(ms));
    WinHttpSetOption(request, WINHTTP_OPTION_SEND_TIMEOUT, &ms, sizeof(ms));
    WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &ms, sizeof(ms));

    std::wstring headerBlob;
    for (const auto& h : headers) {
        headerBlob += Utf8ToWide(h.first) + L": " + Utf8ToWide(h.second) + L"\r\n";
    }
    LPCWSTR headerPtr = headerBlob.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerBlob.c_str();

    std::string rawBody = post ? body : "";
    LPVOID bodyPtr = post ? static_cast<LPVOID>(rawBody.data()) : WINHTTP_NO_REQUEST_DATA;
    DWORD bodyLen = post ? static_cast<DWORD>(rawBody.size()) : 0;

    if (!WinHttpSendRequest(request, headerPtr, headerBlob.empty() ? 0 : static_cast<DWORD>(headerBlob.size()),
                            bodyPtr, bodyLen, bodyLen, 0)) {
        result.error = "send failed (" + std::to_string(GetLastError()) + ")";
        WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
        return result;
    }
    if (!WinHttpReceiveResponse(request, nullptr)) {
        result.error = "no response (" + std::to_string(GetLastError()) + ")";
        WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
        return result;
    }

    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    result.status = static_cast<unsigned short>(status);

    std::string response;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read)) break;
        response.append(chunk.data(), read);
        if (response.size() > 16 * 1024 * 1024) break;
    }
    result.body = std::move(response);
    result.ok = result.status >= 200 && result.status < 300;
    if (!result.ok && result.error.empty()) {
        result.error = "HTTP " + std::to_string(result.status) + ": " + result.body.substr(0, 300);
    }

    WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
    return result;
}

HttpResult HttpPostJson(const std::string& url,
                        const std::vector<std::pair<std::string, std::string>>& headers,
                        const std::string& jsonBody,
                        int timeoutMs) {
    auto all = headers;
    all.push_back({"Content-Type", "application/json"});
    all.push_back({"Accept", "application/json"});
    return Request(url, all, jsonBody, true, timeoutMs);
}

HttpResult HttpGet(const std::string& url,
                   const std::vector<std::pair<std::string, std::string>>& headers,
                   int timeoutMs) {
    return Request(url, headers, "", false, timeoutMs);
}

bool DetectInternet(const std::string& url, int timeoutMs, std::string* detail) {
    DWORD flags = 0;
    if (!InternetGetConnectedState(&flags, 0)) {
        if (detail) *detail = "Windows reports no network connection";
        return false;
    }
    UrlParts parts = ParseUrl(url);
    if (!parts.valid) { if (detail) *detail = "no valid provider URL configured"; return false; }
    std::string probe = (parts.https ? "https://" : "http://") + parts.host + ":" + std::to_string(parts.port) + "/";
    HttpResult result = HttpGet(probe, {}, timeoutMs);
    // Any HTTP answer proves the network path works; 4xx from the host is still "online".
    if (result.status > 0) {
        if (detail) *detail = "provider host answered HTTP " + std::to_string(result.status);
        return true;
    }
    if (detail) *detail = result.error.empty() ? "provider host did not answer" : result.error;
    return false;
}

} // namespace ds
