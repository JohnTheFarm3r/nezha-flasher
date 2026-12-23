#include "dialogs.h"

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>

static std::wstring Run(HWND owner, const wchar_t* title, bool folder, const wchar_t* filterName, const wchar_t* pattern) {
    std::wstring result;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    dlg->SetTitle(title);
    if (!folder && pattern) {
        COMDLG_FILTERSPEC spec{filterName, pattern};
        dlg->SetFileTypes(1, &spec);
    }
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

void PickFile(HWND__* owner, const wchar_t* title, const wchar_t* filterName, const wchar_t* pattern, Picked picked) {
    std::wstring f = Run((HWND)owner, title, false, filterName, pattern);
    if (!f.empty()) picked(f);
}

void PickFolder(HWND__* owner, const wchar_t* title, Picked picked) {
    std::wstring f = Run((HWND)owner, title, true, nullptr, nullptr);
    if (!f.empty()) picked(f);
}

void OpenUrl(const char* url) { ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL); }

void OpenFolder(const std::wstring& path) { ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
