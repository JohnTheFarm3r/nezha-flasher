#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
    std::string etag;
    bool rateLimited = false;  // GitHub refused the request because the hourly limit is used up
    int64_t rateReset = 0;     // when that limit resets, Unix seconds, 0 if unknown
};

// ifNoneMatch: an ETag from an earlier answer. The server then answers 304 when nothing changed.
HttpResponse HttpGet(const std::string& url, const std::string& accept, const std::string& ifNoneMatch = "");

// Downloads to dest. Resumes from dest + ".part" when the server allows it.
bool HttpDownload(const std::string& url, const std::wstring& dest,
                  const std::function<void(uint64_t done, uint64_t total)>& onProgress,
                  const std::atomic<bool>& cancel, std::string& error);
