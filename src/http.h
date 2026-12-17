#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

HttpResponse HttpGet(const std::string& url, const std::string& accept);

// Downloads to dest. Resumes from dest + ".part" when the server allows it.
bool HttpDownload(const std::string& url, const std::wstring& dest,
                  const std::function<void(uint64_t done, uint64_t total)>& onProgress,
                  const std::atomic<bool>& cancel, std::string& error);
