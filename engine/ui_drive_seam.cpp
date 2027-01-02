// The driver's seam between the shell and Windows: file, folder and message dialogs are answered by the script, the pointer
// and the keyboard are the script's own, and files or folders the shell would open are only noted. Every call the shell
// makes goes through the import table of this program, so 1 place covers every dialog of every module, also new ones.
#include "engine/ui_drive_internal.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <mmsystem.h>
#include <mutex>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace rsr::dialogs
{
extern decltype(&TaskDialogIndirect) task_dialog; // engine/dialogs.cpp
}
namespace rsr::ui_drive
{
std::wstring wide(std::string_view text)
{
    std::wstring out(std::size_t(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()));
    return out;
}
std::string narrow(std::wstring_view text)
{
    std::string out(
        std::size_t(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}
std::filesystem::path full_path(const std::filesystem::path &path)
{
    std::filesystem::path clean = path.lexically_normal().make_preferred();
    return clean.has_filename() || clean == clean.root_path() ? clean : clean.parent_path();
}
namespace seam
{
namespace
{
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
struct Dialog
{
    unsigned long long number = 0;
    enum Kind
    {
        OpenFile,
        SaveFile,
        Folder,
        Message
    } kind = OpenFile;
    bool ui_thread = false, multi = false, must_exist = true, ask_overwrite = false;
    std::string title, message;
    std::wstring extension, folder, name;
    std::vector<std::pair<std::wstring, std::wstring>> filters;
    std::vector<std::pair<std::string, int>> buttons;
    bool answered = false, cancelled = false;
    std::vector<std::wstring> paths;
    std::size_t room = 0; // letters the caller can take, 0: any number
    int button = 0;
};
std::mutex lock;
std::condition_variable changed;
std::vector<std::shared_ptr<Dialog>> open;
unsigned long long count = 0;
std::vector<std::string> given; // paths and links given to Windows
DWORD ui_thread = 0;
HWND shell = nullptr;
POINT cursor{};
BYTE keys[256]{};

std::string described(const Dialog &d)
{
    const char *kind = d.kind == Dialog::Message ? "message box"
                       : d.kind == Dialog::Folder ? "folder dialog"
                       : d.kind == Dialog::SaveFile ? "save dialog"
                                                    : "file dialog";
    std::string text = std::string(kind) + " '" + d.title + "'";
    if (!d.message.empty())
        text += ": " + d.message;
    return text;
}
// Blocks like the real dialog does. The windows of this thread still get their messages, as under a modal dialog.
void ask(const std::shared_ptr<Dialog> &d)
{
    d->ui_thread = GetCurrentThreadId() == ui_thread;
    // A real dialog takes the keyboard from the window under it, which then lets go of every key it held.
    const HWND under = !d->ui_thread ? nullptr : GetFocus() ? GetFocus() : shell;
    if (under)
        SendMessageW(under, WM_KILLFOCUS, 0, 0);
    {
        const std::lock_guard hold(lock);
        d->number = ++count;
        open.push_back(d);
    }
    changed.notify_all();
    for (;;)
    {
        {
            std::unique_lock hold(lock);
            if (changed.wait_for(hold, std::chrono::milliseconds(15), [&] { return d->answered; }))
                break;
        }
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
        {
            if (m.message == WM_QUIT)
            {
                PostQuitMessage(int(m.wParam));
                break;
            }
            DispatchMessageW(&m);
        }
    }
    if (under && IsWindow(under))
        SendMessageW(under, WM_SETFOCUS, 0, 0);
}
// Name|pattern pairs of the old dialogs: name\0pattern\0...\0\0
void read_filters(const wchar_t *f, Dialog &d)
{
    while (f && *f)
    {
        std::wstring name = f;
        f += name.size() + 1;
        std::wstring pattern = f;
        f += pattern.size() + 1;
        d.filters.emplace_back(std::move(name), std::move(pattern));
    }
}
BOOL old_file_dialog(OPENFILENAMEW *o, bool save)
{
    auto d = std::make_shared<Dialog>();
    d->kind = save ? Dialog::SaveFile : Dialog::OpenFile;
    d->title = o->lpstrTitle ? narrow(o->lpstrTitle) : save ? "Save As" : "Open";
    d->multi = !save && (o->Flags & OFN_ALLOWMULTISELECT);
    d->must_exist = !save && (o->Flags & OFN_FILEMUSTEXIST);
    d->ask_overwrite = save && (o->Flags & OFN_OVERWRITEPROMPT);
    d->room = o->lpstrFile ? o->nMaxFile : 0;
    if (o->lpstrDefExt)
        d->extension = o->lpstrDefExt;
    if (o->lpstrInitialDir)
        d->folder = o->lpstrInitialDir;
    if (o->lpstrFile)
        d->name = o->lpstrFile;
    read_filters(o->lpstrFilter, *d);
    ask(d);
    if (d->cancelled || d->paths.empty())
        return FALSE;
    std::wstring out = d->paths.front();
    if (d->paths.size() > 1)
    {
        const fs::path folder = fs::path(out).parent_path();
        out = folder.wstring();
        o->nFileOffset = WORD(out.size() + 1);
        for (const auto &p : d->paths)
            out += L'\0' + fs::path(p).filename().wstring();
        out += L'\0';
        o->nFileExtension = 0;
    }
    else
    {
        o->nFileOffset = WORD(out.size() - fs::path(out).filename().wstring().size());
        const auto dot = out.rfind(L'.');
        o->nFileExtension = dot == std::wstring::npos || dot < o->nFileOffset ? 0 : WORD(dot + 1);
    }
    if (!o->lpstrFile || out.size() + 1 > o->nMaxFile)
        return FALSE; // the real dialog refuses it too (FNERR_BUFFERTOOSMALL)
    std::copy(out.begin(), out.end(), o->lpstrFile);
    o->lpstrFile[out.size()] = 0;
    if (o->nFilterIndex == 0 && !d->filters.empty())
        o->nFilterIndex = 1;
    return TRUE;
}
BOOL WINAPI get_open(OPENFILENAMEW *o)
{
    return old_file_dialog(o, false);
}
BOOL WINAPI get_save(OPENFILENAMEW *o)
{
    return old_file_dialog(o, true);
}
PIDLIST_ABSOLUTE item_list(const std::wstring &path)
{
    if (auto *list = ILCreateFromPathW(path.c_str()))
        return list;
#pragma warning(suppress : 4995 4996)
    return SHSimpleIDListFromPath(path.c_str()); // a file that does not exist yet
}
PIDLIST_ABSOLUTE WINAPI browse_folder(BROWSEINFOW *b)
{
    auto d = std::make_shared<Dialog>();
    d->kind = Dialog::Folder;
    d->title = b->lpszTitle ? narrow(b->lpszTitle) : "Browse For Folder";
    ask(d);
    return d->cancelled || d->paths.empty() ? nullptr : item_list(d->paths.front());
}
int WINAPI message_box(HWND, LPCWSTR text, LPCWSTR title, UINT type)
{
    auto d = std::make_shared<Dialog>();
    d->kind = Dialog::Message;
    d->title = title ? narrow(title) : "Error";
    d->message = text ? narrow(text) : "";
    switch (type & MB_TYPEMASK)
    {
    case MB_OKCANCEL:
        d->buttons = {{"OK", IDOK}, {"Cancel", IDCANCEL}};
        break;
    case MB_ABORTRETRYIGNORE:
        d->buttons = {{"Abort", IDABORT}, {"Retry", IDRETRY}, {"Ignore", IDIGNORE}};
        break;
    case MB_YESNOCANCEL:
        d->buttons = {{"Yes", IDYES}, {"No", IDNO}, {"Cancel", IDCANCEL}};
        break;
    case MB_YESNO:
        d->buttons = {{"Yes", IDYES}, {"No", IDNO}};
        break;
    case MB_RETRYCANCEL:
        d->buttons = {{"Retry", IDRETRY}, {"Cancel", IDCANCEL}};
        break;
    case MB_CANCELTRYCONTINUE:
        d->buttons = {{"Cancel", IDCANCEL}, {"Try Again", IDTRYAGAIN}, {"Continue", IDCONTINUE}};
        break;
    default:
        d->buttons = {{"OK", IDOK}};
        break;
    }
    ask(d);
    return d->button;
}
// The same with named buttons.
HRESULT WINAPI message_with_labels(const TASKDIALOGCONFIG *c, int *button, int *, BOOL *)
{
    auto d = std::make_shared<Dialog>();
    d->kind = Dialog::Message;
    d->title = c->pszWindowTitle ? narrow(c->pszWindowTitle) : "";
    d->message = c->pszContent ? narrow(c->pszContent) : "";
    for (UINT i = 0; i < c->cButtons; ++i)
    {
        std::wstring label = c->pButtons[i].pszButtonText;
        std::erase(label, L'&'); // marks the letter that presses it
        d->buttons.emplace_back(narrow(label), c->pButtons[i].nButtonID);
    }
    ask(d);
    *button = d->button;
    return S_OK;
}

// ---- the common item dialog (IFileOpenDialog, IFileSaveDialog)
class ItemArray final : public IShellItemArray
{
  public:
    explicit ItemArray(std::vector<ComPtr<IShellItem>> found) : items(std::move(found)) {}
    IFACEMETHODIMP QueryInterface(REFIID id, void **out) override
    {
        if (id != IID_IUnknown && id != IID_IShellItemArray)
            return *out = nullptr, E_NOINTERFACE;
        *out = static_cast<IShellItemArray *>(this);
        return AddRef(), S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        const auto left = InterlockedDecrement(&refs);
        if (!left)
            delete this;
        return ULONG(left);
    }
    IFACEMETHODIMP BindToHandler(IBindCtx *, REFGUID, REFIID, void **) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetPropertyStore(GETPROPERTYSTOREFLAGS, REFIID, void **) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetPropertyDescriptionList(REFPROPERTYKEY, REFIID, void **) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetAttributes(SIATTRIBFLAGS, SFGAOF, SFGAOF *) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetCount(DWORD *n) override { return *n = DWORD(items.size()), S_OK; }
    IFACEMETHODIMP GetItemAt(DWORD i, IShellItem **out) override
    {
        return i < items.size() ? items[i].CopyTo(out) : E_INVALIDARG;
    }
    IFACEMETHODIMP EnumItems(IEnumShellItems **) override { return E_NOTIMPL; }

  private:
    volatile LONG refs = 1;
    std::vector<ComPtr<IShellItem>> items;
};
std::wstring item_path(IShellItem *item)
{
    wchar_t *text = nullptr;
    std::wstring out;
    if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &text)))
        out = text;
    CoTaskMemFree(text);
    return out;
}
template <class Interface> class ItemDialog : public Interface
{
  public:
    IFACEMETHODIMP QueryInterface(REFIID id, void **out) override
    {
        if (id != IID_IUnknown && id != IID_IModalWindow && id != IID_IFileDialog && id != __uuidof(Interface))
            return *out = nullptr, E_NOINTERFACE;
        *out = static_cast<Interface *>(this);
        return AddRef(), S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        const auto left = InterlockedDecrement(&refs);
        if (!left)
            delete this;
        return ULONG(left);
    }
    IFACEMETHODIMP Show(HWND) override
    {
        auto d = std::make_shared<Dialog>();
        d->kind = (options & FOS_PICKFOLDERS) ? Dialog::Folder : save ? Dialog::SaveFile : Dialog::OpenFile;
        d->title = narrow(title.empty() ? (save ? L"Save As" : L"Open") : title);
        d->multi = options & FOS_ALLOWMULTISELECT;
        d->must_exist = !save && (options & (FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST));
        d->ask_overwrite = save && (options & FOS_OVERWRITEPROMPT);
        d->extension = extension;
        d->folder = folder;
        d->name = name;
        d->filters = filters;
        ask(d);
        if (d->cancelled || d->paths.empty())
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        results.clear();
        for (const auto &path : d->paths)
        {
            ComPtr<IShellItem> item;
            auto *list = item_list(path);
            const HRESULT hr = list ? SHCreateItemFromIDList(list, IID_PPV_ARGS(&item)) : E_FAIL;
            ILFree(list);
            if (FAILED(hr))
                return hr;
            results.push_back(item);
        }
        return S_OK;
    }
    IFACEMETHODIMP SetFileTypes(UINT n, const COMDLG_FILTERSPEC *types) override
    {
        filters.clear();
        for (UINT i = 0; i < n; ++i)
            filters.emplace_back(types[i].pszName ? types[i].pszName : L"", types[i].pszSpec ? types[i].pszSpec : L"");
        return S_OK;
    }
    IFACEMETHODIMP SetFileTypeIndex(UINT i) override { return type = i, S_OK; }
    IFACEMETHODIMP GetFileTypeIndex(UINT *i) override { return *i = type, S_OK; }
    IFACEMETHODIMP Advise(IFileDialogEvents *, DWORD *cookie) override { return *cookie = 1, S_OK; }
    IFACEMETHODIMP Unadvise(DWORD) override { return S_OK; }
    IFACEMETHODIMP SetOptions(FILEOPENDIALOGOPTIONS o) override { return options = o, S_OK; }
    IFACEMETHODIMP GetOptions(FILEOPENDIALOGOPTIONS *o) override { return *o = options, S_OK; }
    IFACEMETHODIMP SetDefaultFolder(IShellItem *i) override
    {
        if (folder.empty())
            folder = item_path(i);
        return S_OK;
    }
    IFACEMETHODIMP SetFolder(IShellItem *i) override { return folder = item_path(i), S_OK; }
    IFACEMETHODIMP GetFolder(IShellItem **out) override { return *out = nullptr, E_NOTIMPL; }
    IFACEMETHODIMP GetCurrentSelection(IShellItem **out) override { return GetResult(out); }
    IFACEMETHODIMP SetFileName(LPCWSTR n) override { return name = n ? n : L"", S_OK; }
    IFACEMETHODIMP GetFileName(LPWSTR *out) override
    {
        const std::wstring text = results.empty() ? name : item_path(results.front().Get());
        const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        *out = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
        return *out ? (std::memcpy(*out, text.c_str(), bytes), S_OK) : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP SetTitle(LPCWSTR t) override { return title = t ? t : L"", S_OK; }
    IFACEMETHODIMP SetOkButtonLabel(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP SetFileNameLabel(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP GetResult(IShellItem **out) override
    {
        return results.empty() ? (*out = nullptr, E_UNEXPECTED) : results.front().CopyTo(out);
    }
    IFACEMETHODIMP AddPlace(IShellItem *, FDAP) override { return S_OK; }
    IFACEMETHODIMP SetDefaultExtension(LPCWSTR e) override { return extension = e ? e : L"", S_OK; }
    IFACEMETHODIMP Close(HRESULT) override { return S_OK; }
    IFACEMETHODIMP SetClientGuid(REFGUID) override { return S_OK; }
    IFACEMETHODIMP ClearClientData() override { return S_OK; }
    IFACEMETHODIMP SetFilter(IShellItemFilter *) override { return S_OK; }

  protected:
    explicit ItemDialog(bool saves, FILEOPENDIALOGOPTIONS defaults) : save(saves), options(defaults) {}
    virtual ~ItemDialog() = default;
    volatile LONG refs = 1;
    const bool save;
    FILEOPENDIALOGOPTIONS options;
    UINT type = 1;
    std::wstring title, extension, folder, name;
    std::vector<std::pair<std::wstring, std::wstring>> filters;
    std::vector<ComPtr<IShellItem>> results;
};
class OpenDialog final : public ItemDialog<IFileOpenDialog>
{
  public:
    OpenDialog() : ItemDialog(false, FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR) {}
    IFACEMETHODIMP GetResults(IShellItemArray **out) override
    {
        return *out = new ItemArray(results), S_OK;
    }
    IFACEMETHODIMP GetSelectedItems(IShellItemArray **out) override { return GetResults(out); }
};
class SaveDialog final : public ItemDialog<IFileSaveDialog>
{
  public:
    SaveDialog() : ItemDialog(true, FOS_OVERWRITEPROMPT | FOS_NOREADONLYRETURN | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR) {}
    IFACEMETHODIMP SetSaveAsItem(IShellItem *i) override
    {
        const fs::path path = item_path(i);
        folder = path.parent_path().wstring();
        name = path.filename().wstring();
        return S_OK;
    }
    IFACEMETHODIMP SetProperties(IPropertyStore *) override { return S_OK; }
    IFACEMETHODIMP SetCollectedProperties(IPropertyDescriptionList *, BOOL) override { return S_OK; }
    IFACEMETHODIMP GetProperties(IPropertyStore **out) override { return *out = nullptr, E_NOTIMPL; }
    IFACEMETHODIMP ApplyProperties(IShellItem *, IPropertyStore *, HWND, IFileOperationProgressSink *) override
    {
        return S_OK;
    }
};
// Sounds play for as long as they would, from a buffer of zeros. The volume and the mute of the program stay as they are:
// Windows keeps them for the next start, also for a person.
std::map<const WAVEHDR *, std::vector<char>> silence;
decltype(&waveOutPrepareHeader) real_prepare = nullptr; // read before the import table is changed
MMRESULT WINAPI prepare_silence(HWAVEOUT device, LPWAVEHDR header, UINT size)
{
    {
        const std::lock_guard hold(lock);
        auto &zeros = silence[header];
        zeros.assign(header->dwBufferLength, 0);
        header->lpData = zeros.data();
    }
    return real_prepare(device, header, size);
}
decltype(&CoCreateInstance) real_create = nullptr; // read before the import table is changed
HRESULT WINAPI create_instance(REFCLSID type, LPUNKNOWN outer, DWORD context, REFIID id, void **out)
{
    IUnknown *made = nullptr;
    if (type == CLSID_FileOpenDialog)
        made = new OpenDialog;
    else if (type == CLSID_FileSaveDialog)
        made = new SaveDialog;
    else
        return real_create(type, outer, context, id, out);
    const HRESULT hr = made->QueryInterface(id, out);
    made->Release();
    return hr;
}

// ---- opening files, folders and links
void note_opened(const wchar_t *verb, const wchar_t *file, const wchar_t *arguments)
{
    std::wstring line = file ? file : L"";
    if (arguments && *arguments)
        line += std::wstring(L" ") + arguments;
    if (verb && *verb && _wcsicmp(verb, L"open"))
        line = std::wstring(verb) + L" " + line;
    const std::lock_guard hold(lock);
    given.push_back(narrow(line));
}
HINSTANCE WINAPI shell_execute(HWND, LPCWSTR verb, LPCWSTR file, LPCWSTR arguments, LPCWSTR, INT)
{
    note_opened(verb, file, arguments);
    return reinterpret_cast<HINSTANCE>(INT_PTR(33)); // above 32: it was opened
}
BOOL WINAPI shell_execute_ex(SHELLEXECUTEINFOW *info)
{
    note_opened(info->lpVerb, info->lpFile, info->lpParameters);
    info->hInstApp = reinterpret_cast<HINSTANCE>(INT_PTR(33));
    info->hProcess = nullptr;
    return TRUE;
}

// ---- pointer, keyboard and window order: this program's own, never the user's
BOOL WINAPI get_cursor(POINT *p)
{
    const std::lock_guard hold(lock);
    *p = cursor;
    return TRUE;
}
BOOL WINAPI set_cursor(int x, int y)
{
    const std::lock_guard hold(lock);
    cursor = {x, y};
    return TRUE;
}
BOOL WINAPI clip_cursor(const RECT *)
{
    return TRUE;
}
SHORT WINAPI key_state(int vk)
{
    const std::lock_guard hold(lock);
    return vk >= 0 && vk < 256 ? SHORT((keys[vk] & 0x80) ? 0x8000 : 0) : SHORT(0);
}
BOOL WINAPI keyboard_state(BYTE *out)
{
    const std::lock_guard hold(lock);
    std::copy(std::begin(keys), std::end(keys), out);
    return TRUE;
}
HWND WINAPI foreground()
{
    return shell ? GetAncestor(shell, GA_ROOT) : nullptr;
}
BOOL WINAPI set_foreground(HWND)
{
    return TRUE;
}
BOOL WINAPI track_mouse(TRACKMOUSEEVENT *)
{
    return TRUE; // the real pointer is never over this window, so it never "leaves" it
}
template <class F> void *address(F *f)
{
    return reinterpret_cast<void *>(f);
}
} // namespace

void install()
{
    ui_thread = GetCurrentThreadId();
    real_create = &CoCreateInstance;
    real_prepare = &waveOutPrepareHeader;
    rsr::dialogs::task_dialog = &message_with_labels;
    const std::map<std::string_view, void *> own{
        {"GetOpenFileNameW", address(&get_open)},        {"GetSaveFileNameW", address(&get_save)},
        {"SHBrowseForFolderW", address(&browse_folder)}, {"MessageBoxW", address(&message_box)},
        {"CoCreateInstance", address(&create_instance)}, {"ShellExecuteW", address(&shell_execute)},
        {"ShellExecuteExW", address(&shell_execute_ex)}, {"GetCursorPos", address(&get_cursor)},
        {"SetCursorPos", address(&set_cursor)},          {"ClipCursor", address(&clip_cursor)},
        {"GetKeyState", address(&key_state)},            {"GetAsyncKeyState", address(&key_state)},
        {"GetKeyboardState", address(&keyboard_state)},  {"GetForegroundWindow", address(&foreground)},
        {"SetForegroundWindow", address(&set_foreground)}, {"TrackMouseEvent", address(&track_mouse)},
        {"waveOutPrepareHeader", address(&prepare_silence)}};
    auto *base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const auto &imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress)
        return;
    for (auto *d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + imports.VirtualAddress); d->Name; ++d)
    {
        if (!d->OriginalFirstThunk)
            continue;
        const auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
        auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto *entry = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
            const auto it = own.find(reinterpret_cast<const char *>(entry->Name));
            if (it == own.end())
                continue;
            DWORD before = 0;
            if (!VirtualProtect(slots, sizeof *slots, PAGE_READWRITE, &before))
                throw Fail(std::string("Windows did not let the driver answer ") + std::string(it->first));
            slots->u1.Function = reinterpret_cast<ULONG_PTR>(it->second);
            VirtualProtect(slots, sizeof *slots, before, &before);
        }
    }
}
void window(HWND w)
{
    shell = w;
}
bool pending(Pending *out)
{
    const std::lock_guard hold(lock);
    if (open.empty())
        return false;
    if (out)
    {
        // The one the window itself waits for blocks more than one of a worker.
        const Dialog *d = open.front().get();
        for (const auto &o : open)
            if (o->ui_thread)
                d = o.get();
        *out = {d->number, d->ui_thread, described(*d)};
    }
    return true;
}
void describe(Value &out, Json &json)
{
    const std::lock_guard hold(lock);
    out.SetArray();
    for (const auto &d : open)
    {
        Value o(rapidjson::kObjectType);
        put(o, "kind", d->kind == Dialog::Message ? "message" : d->kind == Dialog::Folder ? "folder"
                       : d->kind == Dialog::SaveFile ? "save" : "open", json);
        put(o, "title", d->title, json);
        if (!d->message.empty())
            put(o, "text", d->message, json);
        if (!d->folder.empty())
            put(o, "folder", narrow(d->folder), json);
        if (!d->name.empty())
            put(o, "name", narrow(d->name), json);
        if (d->multi)
            put(o, "several", Value(true), json);
        Value list(rapidjson::kArrayType);
        for (const auto &b : d->buttons)
            list.PushBack(json_text(b.first, json), json.GetAllocator());
        for (const auto &f : d->filters)
            list.PushBack(json_text(narrow(f.first + L": " + f.second), json), json.GetAllocator());
        put(o, d->kind == Dialog::Message ? "buttons" : "types", std::move(list), json);
        out.PushBack(o, json.GetAllocator());
    }
}
void opened(Value &out, Json &json)
{
    const std::lock_guard hold(lock);
    out.SetArray();
    for (const auto &g : given)
        out.PushBack(json_text(g, json), json.GetAllocator());
}
void answer(const Value &spec, Json &json)
{
    std::shared_ptr<Dialog> d;
    {
        const std::lock_guard hold(lock);
        if (open.empty())
            throw Fail("no dialog is open");
        d = open.front();
        for (const auto &o : open)
            if (o->ui_thread)
                d = o;
    }
    put(json, "dialog", described(*d), json);
    if (const auto expected = text_at(spec, "title"); !expected.empty() && d->title.find(expected) == std::string::npos)
        throw Fail("the open dialog is another one: " + described(*d));
    if (const auto expected = text_at(spec, "text"); !expected.empty() && d->message.find(expected) == std::string::npos)
        throw Fail("the open dialog says something else: " + described(*d));
    bool cancel = bool_at(spec, "cancel", false);
    std::vector<std::wstring> paths;
    int button = 0;
    if (d->kind == Dialog::Message)
    {
        const auto wanted = cancel ? std::string("Cancel") : spec.IsString() ? text_of(spec) : text_at(spec, "button");
        std::string offered;
        for (const auto &b : d->buttons)
        {
            if (cancel ? b.second == IDCANCEL : !_stricmp(b.first.c_str(), wanted.c_str()))
                button = b.second;
            offered += (offered.empty() ? "" : ", ") + b.first;
        }
        if (!button && cancel && d->buttons.size() == 1)
            button = d->buttons.front().second; // Esc closes a box that has OK alone
        if (!button)
            throw Fail("the " + described(*d) + " has no button '" + wanted + "'; it has " + offered);
    }
    else if (!cancel)
    {
        const auto add = [&](const Value &v) {
            if (v.IsString())
                paths.push_back(full_path(wide(text_of(v))).wstring());
        };
        if (spec.IsString())
            add(spec);
        else if (const auto *p = member(spec, "path"))
            add(*p);
        if (const auto *list = spec.IsArray() ? &spec : member(spec, "paths"); list && list->IsArray())
            for (const auto &p : list->GetArray())
                add(p);
        if (paths.empty())
            throw Fail("the " + described(*d) + " needs \"path\", \"paths\" or \"cancel\": true");
        if (paths.size() > 1 && !d->multi)
            throw Fail("the " + described(*d) + " takes 1 " + (d->kind == Dialog::Folder ? "folder" : "file"));
        for (auto &path : paths)
        {
            std::error_code ec;
            const fs::path p(path);
            if (!p.is_absolute())
                throw Fail("the path must be a full one: " + narrow(path));
            if (d->kind == Dialog::Folder && !fs::is_directory(p, ec))
                throw Fail("the folder does not exist: " + narrow(path));
            if (d->kind == Dialog::OpenFile && d->must_exist && !fs::exists(p, ec))
                throw Fail("the file does not exist: " + narrow(path));
            if (d->kind == Dialog::SaveFile)
            {
                if (!p.has_extension() && !d->extension.empty())
                    path += L'.' + d->extension;
                if (!fs::is_directory(fs::path(path).parent_path(), ec))
                    throw Fail("the folder does not exist: " + narrow(fs::path(path).parent_path().wstring()));
                if (d->ask_overwrite && fs::exists(path, ec) && !bool_at(spec, "overwrite", false))
                    throw Fail("the file exists and the dialog asks to replace it; say \"overwrite\": true: " +
                               narrow(path));
            }
            auto *item = item_list(path);
            if (!item)
                throw Fail("Windows knows no such path: " + narrow(path));
            ILFree(item);
        }
        std::size_t letters = 1;
        for (const auto &path : paths)
            letters += path.size() + 1;
        if (d->room && letters > d->room)
            throw Fail("the " + described(*d) + " has room for " + std::to_string(d->room) +
                       " letters of file names; these are " + std::to_string(letters));
    }
    {
        const std::lock_guard hold(lock);
        d->cancelled = cancel;
        d->paths = std::move(paths);
        d->button = button;
        d->answered = true;
        std::erase(open, d);
    }
    changed.notify_all();
}
void pointer(POINT p)
{
    const std::lock_guard hold(lock);
    cursor = p;
}
POINT pointer()
{
    const std::lock_guard hold(lock);
    return cursor;
}
void key(int vk, bool down)
{
    const std::lock_guard hold(lock);
    const auto set = [&](int k) { keys[k & 255] = down ? 0x80 : 0; };
    set(vk);
    if (vk == VK_CONTROL)
        set(VK_LCONTROL);
    if (vk == VK_SHIFT)
        set(VK_LSHIFT);
    if (vk == VK_MENU)
        set(VK_LMENU);
}
bool key(int vk)
{
    return key_state(vk) != 0;
}
void apply_keyboard()
{
    BYTE copy[256];
    keyboard_state(copy);
    SetKeyboardState(copy);
}
} // namespace seam
} // namespace rsr::ui_drive
