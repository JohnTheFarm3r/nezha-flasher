#pragma once
#include <functional>
#include <string>

struct HWND__;

// File pickers of the system. picked runs on the UI thread, and not at all when the picker is cancelled.
using Picked = std::function<void(const std::wstring&)>;
void PickFile(HWND__* owner, const wchar_t* title, const wchar_t* filterName, const wchar_t* pattern, Picked picked);
void PickFolder(HWND__* owner, const wchar_t* title, Picked picked);
void OpenUrl(const char* url);
void OpenFolder(const std::wstring& path);
