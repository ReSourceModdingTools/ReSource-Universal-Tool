#include "foundation/dialogs.hpp"
#include <atomic>
#include <cwchar>
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <wrl/client.h>
namespace rsr::dialogs
{
static std::atomic<unsigned> messagesShown;
unsigned messages()
{
    return messagesShown;
}
int message(HWND owner, const wchar_t *text, const wchar_t *title, unsigned flags)
{
    ++messagesShown;
    return MessageBoxW(owner, text, title, flags);
}
int open_file(OPENFILENAMEW *dialog)
{
    return GetOpenFileNameW(dialog);
}
int save_file(OPENFILENAMEW *dialog)
{
    return GetSaveFileNameW(dialog);
}
ITEMIDLIST *browse_folder(BROWSEINFOW *dialog)
{
    return SHBrowseForFolderW(dialog);
}
long create_open(IFileOpenDialog **dialog)
{
    return CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog));
}
long create_open(IFileDialog **dialog)
{
    return CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog));
}
long create_save(IFileSaveDialog **dialog)
{
    return CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog));
}
long create_save(IFileDialog **dialog)
{
    return CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog));
}
static HRESULT ask(const Choice &c, HWND owner, std::vector<std::filesystem::path> &out)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileDialog> dialog;
    HRESULT hr = c.save && !c.folder ? create_save(&dialog) : create_open(&dialog);
    if (FAILED(hr))
        return hr;
    DWORD options = 0;
    if (FAILED(hr = dialog->GetOptions(&options)))
        return hr;
    options |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
    options |= c.folder ? FOS_PICKFOLDERS : c.save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST;
    if (c.multiple && !c.save)
        options |= FOS_ALLOWMULTISELECT;
    if (FAILED(hr = dialog->SetOptions(options)))
        return hr;
    if (c.title)
        dialog->SetTitle(c.title);
    if (!c.folder)
    {
        std::vector<COMDLG_FILTERSPEC> types;
        for (const wchar_t *p = c.types; p && *p;)
        {
            const wchar_t *pattern = p + std::wcslen(p) + 1;
            types.push_back({p, pattern});
            p = pattern + std::wcslen(pattern) + 1;
        }
        if (!types.empty())
            dialog->SetFileTypes(UINT(types.size()), types.data());
        if (c.extension)
            dialog->SetDefaultExtension(c.extension);
    }
    if (!c.start.empty())
    {
        std::error_code ec;
        const bool inside = std::filesystem::is_directory(c.start, ec);
        ComPtr<IShellItem> folder;
        if (const auto at = inside ? c.start : c.start.parent_path();
            !at.empty() && SUCCEEDED(SHCreateItemFromParsingName(at.c_str(), nullptr, IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
        if (!inside && !c.folder)
            dialog->SetFileName(c.start.filename().c_str());
    }
    if (FAILED(hr = dialog->Show(owner)))
        return hr;
    std::vector<ComPtr<IShellItem>> items;
    if (ComPtr<IFileOpenDialog> open; options & FOS_ALLOWMULTISELECT && SUCCEEDED(dialog.As(&open)))
    {
        ComPtr<IShellItemArray> chosen;
        DWORD count = 0;
        if (FAILED(hr = open->GetResults(&chosen)) || FAILED(hr = chosen->GetCount(&count)))
            return hr;
        items.resize(count);
        for (DWORD i = 0; i < count; ++i)
            if (FAILED(hr = chosen->GetItemAt(i, &items[i])))
                return hr;
    }
    else if (FAILED(hr = dialog->GetResult(&items.emplace_back())))
        return hr;
    for (const auto &item : items)
    {
        PWSTR path = nullptr;
        if (FAILED(hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            return hr;
        out.emplace_back(path);
        CoTaskMemFree(path);
    }
    return S_OK;
}
std::vector<std::filesystem::path> choose(const Choice &choice)
{
    const HWND owner = choice.owner ? choice.owner : GetActiveWindow();
    std::vector<std::filesystem::path> out;
    // A thread that has COM already keeps it; the matching call is made only when this one was counted.
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    const HRESULT hr = ask(choice, owner, out);
    if (com)
        CoUninitialize();
    if (SUCCEEDED(hr))
        return out;
    if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
    {
        wchar_t code[16];
        swprintf_s(code, L"0x%08X", unsigned(hr));
        message(owner,
                (std::wstring(L"Windows could not choose the ") + (choice.folder ? L"folder" : L"file") +
                 L". Choose one that is on a disk, or try again.\n\nWindows error " + code)
                    .c_str(),
                choice.title ? choice.title : L"ReSource Universal Tool", MB_OK | MB_ICONERROR);
    }
    return {};
}
std::filesystem::path choose_one(const Choice &choice)
{
    auto one = choice;
    one.multiple = false;
    auto paths = choose(one);
    return paths.empty() ? std::filesystem::path{} : std::move(paths.front());
}
}
