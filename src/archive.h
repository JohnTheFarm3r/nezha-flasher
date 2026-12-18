#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Extracts the named entries from a ZIP archive stored as one file or as raw split volumes
// (name.zip.001, name.zip.002, ...). Entries with any other name, or with a path, are refused.
bool ExtractArchive(const std::vector<std::wstring>& volumes, const std::vector<std::string>& wanted,
                    const std::wstring& destDir,
                    const std::function<void(const std::string& entry, uint64_t done, uint64_t total)>& onProgress,
                    const std::atomic<bool>& cancel, std::string& error);

// Reads one small entry of a single ZIP file into memory.
bool ReadArchiveEntry(const std::wstring& zip, const std::string& name, std::string& out, std::string& error);

// Joins split volumes into one file.
bool JoinVolumes(const std::vector<std::wstring>& volumes, const std::wstring& dest,
                 const std::function<void(uint64_t done, uint64_t total)>& onProgress, const std::atomic<bool>& cancel,
                 std::string& error);

// Lists plain file entries of a single ZIP file.
bool ListArchive(const std::wstring& zip, std::vector<std::string>& names, std::string& error);
