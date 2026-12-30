#include "foundation/dialogs.hpp"
#include <atomic>
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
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
}
