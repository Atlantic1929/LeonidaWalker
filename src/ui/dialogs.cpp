// The system's windows for choosing files and folders
#include "app_common.h"

#include <commdlg.h>
#include <shobjidl.h>
#include <vector>

// ============================================================ file dialogs
std::vector<std::wstring> OpenFilesDialog() {
    std::vector<std::wstring> out;
    std::vector<wchar_t> buf(65536, 0);
    OPENFILENAMEW o = {sizeof o}; o.hwndOwner = g_hwnd;
    o.lpstrFilter = L"TTPF texture packs (*.ttpf)\0*.ttpf\0All files\0*.*\0";
    o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size();
    o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    o.lpstrTitle = L"Open .ttpf file";
    if (!GetOpenFileNameW(&o)) return out;
    std::wstring dir = buf.data();
    const wchar_t* p = buf.data() + dir.size() + 1;
    if (!*p) { out.push_back(dir); return out; }
    while (*p) { out.push_back(dir + L"\\" + p); p += wcslen(p) + 1; }
    return out;
}

std::wstring PickFolderDialog(const wchar_t* title) {
    std::wstring res; IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) {
        DWORD fl; d->GetOptions(&fl); d->SetOptions(fl | FOS_PICKFOLDERS); d->SetTitle(title);
        if (SUCCEEDED(d->Show(g_hwnd))) { IShellItem* it; if (SUCCEEDED(d->GetResult(&it))) { PWSTR s; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { res = s; CoTaskMemFree(s); } it->Release(); } }
        d->Release();
    }
    return res;
}

std::wstring SavePngDialog(const std::wstring& def) {
    wchar_t buf[MAX_PATH]; wcsncpy_s(buf, def.c_str(), _TRUNCATE);
    OPENFILENAMEW o = {sizeof o}; o.hwndOwner = g_hwnd; o.lpstrFilter = L"PNG image (*.png)\0*.png\0"; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"png"; o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR; o.lpstrTitle = L"Save as PNG";
    return GetSaveFileNameW(&o) ? std::wstring(buf) : std::wstring();
}
