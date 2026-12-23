#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

struct ProcessResult {
    int exitCode = -1;
    std::string output;   // merged stdout and stderr, or stderr only when stdout goes to a file
    bool started = false;
};

// Runs a console program without a window. Each output line is passed to onLine.
// When stdoutFile is set, stdout is written there in binary form and only stderr is captured.
ProcessResult RunProcess(const std::wstring& exe, const std::vector<std::string>& args,
                         const std::function<void(const std::string&)>& onLine = nullptr,
                         const std::wstring& stdoutFile = L"",
                         const std::function<void(uint64_t)>& onBytes = nullptr);

#ifndef __ANDROID__
// Ends all running programs and starts no new ones. Used when the user closes the flasher during a job.
void StopProcesses();
#endif
