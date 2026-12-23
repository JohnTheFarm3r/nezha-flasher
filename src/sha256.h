#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

// Lower-case hex SHA-256 of a file, empty on error or when cancel is set.
std::string Sha256File(const std::wstring& path, const std::function<void(uint64_t)>& onProgress = nullptr,
                       const std::atomic<bool>* cancel = nullptr);

// Lower-case hex SHA-1, for checksums that are only published as SHA-1.
std::string Sha1File(const std::wstring& path);
