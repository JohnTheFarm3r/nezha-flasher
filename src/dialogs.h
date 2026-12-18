#pragma once
#include <string>

struct HWND__;

// Windows file pickers. Return an empty string when cancelled.
std::wstring PickFile(HWND__* owner, const wchar_t* title, const wchar_t* filterName, const wchar_t* pattern);
std::wstring PickFolder(HWND__* owner, const wchar_t* title);
void OpenUrl(const char* url);
void OpenFolder(const std::wstring& path);
