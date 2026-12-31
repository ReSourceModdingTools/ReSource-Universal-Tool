#include "foundation/dialogs.hpp"
#include <algorithm>
#include <atomic>
#include <cwchar>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <vector>
#include <wrl/client.h>
namespace rsr::dialogs
{
static std::atomic<unsigned> messagesShown;
unsigned messages()
{
    return messagesShown;
}
// Shows a message with named buttons. Looked up at run time: only version 6 of the Windows controls has it, and "ui-drive"
// answers it here instead of showing it.
decltype(&TaskDialogIndirect) task_dialog = [] {
    const HMODULE controls = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return controls ? reinterpret_cast<decltype(&TaskDialogIndirect)>(GetProcAddress(controls, "TaskDialogIndirect"))
                    : nullptr;
}();
static std::vector<int> message_answers(unsigned flags)
{
    switch (flags & MB_TYPEMASK)
    {
    case MB_OKCANCEL:
        return {IDOK, IDCANCEL};
    case MB_ABORTRETRYIGNORE:
        return {IDABORT, IDRETRY, IDIGNORE};
    case MB_YESNOCANCEL:
        return {IDYES, IDNO, IDCANCEL};
    case MB_YESNO:
        return {IDYES, IDNO};
    case MB_RETRYCANCEL:
        return {IDRETRY, IDCANCEL};
    case MB_CANCELTRYCONTINUE:
        return {IDCANCEL, IDTRYAGAIN, IDCONTINUE};
    default:
        return {IDOK};
    }
}
int message(HWND owner, const wchar_t *text, const wchar_t *title, unsigned flags,
            std::initializer_list<const wchar_t *> labels)
{
    ++messagesShown;
    const auto answers = message_answers(flags);
    if (labels.size() != answers.size() || !task_dialog)
        return MessageBoxW(owner, text, title, flags);
    std::vector<TASKDIALOG_BUTTON> buttons;
    for (const wchar_t *label : labels)
        buttons.push_back({answers[buttons.size()], label});
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = owner;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    if (std::find(answers.begin(), answers.end(), IDCANCEL) != answers.end())
        config.dwFlags |= TDF_ALLOW_DIALOG_CANCELLATION;
    config.pszWindowTitle = title;
    config.pszContent = text;
    config.pButtons = buttons.data();
    config.cButtons = UINT(buttons.size());
    const unsigned first = (flags & MB_DEFMASK) / MB_DEFBUTTON2; // MB_DEFBUTTON1 is 0, each next one adds the same
    config.nDefaultButton = answers[first < answers.size() ? first : 0];
    switch (flags & MB_ICONMASK)
    {
    case MB_ICONQUESTION: // the only one a task dialog has no name for
        config.dwFlags |= TDF_USE_HICON_MAIN;
        config.hMainIcon = LoadIconW(nullptr, IDI_QUESTION);
        break;
    case MB_ICONWARNING:
        config.pszMainIcon = TD_WARNING_ICON;
        break;
    case MB_ICONERROR:
        config.pszMainIcon = TD_ERROR_ICON;
        break;
    case MB_ICONINFORMATION:
        config.pszMainIcon = TD_INFORMATION_ICON;
        break;
    }
    int answer = 0;
    return SUCCEEDED(task_dialog(&config, &answer, nullptr, nullptr)) ? answer : MessageBoxW(owner, text, title, flags);
}
int ask_unsaved(HWND owner, const wchar_t *text, const wchar_t *title)
{
    return message(owner, text, title, MB_YESNOCANCEL | MB_ICONQUESTION, {L"&Save", L"&Discard", L"&Keep editing"});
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
