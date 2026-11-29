#pragma once
#include <string>
#include <vector>
#include <utility>

namespace ds {

struct UrlParts {
    bool valid = false;
    bool https = true;
    std::string host;
    unsigned short port = 443;
    std::string path;
};

struct HttpResult {
    bool ok = false;
    unsigned short status = 0;
    std::string body;
    std::string error;
};

UrlParts ParseUrl(const std::string& url);

HttpResult HttpPostJson(const std::string& url,
                        const std::vector<std::pair<std::string, std::string>>& headers,
                        const std::string& jsonBody,
                        int timeoutMs = 30000);

HttpResult HttpGet(const std::string& url,
                   const std::vector<std::pair<std::string, std::string>>& headers,
                   int timeoutMs = 5000);

// Quick flag plus a real request to the configured provider host.
bool DetectInternet(const std::string& url, int timeoutMs = 3000, std::string* detail = nullptr);

} // namespace ds
