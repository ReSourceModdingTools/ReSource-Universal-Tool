#pragma once
#include <filesystem>
#include <initializer_list>
#include <vector>
// The 1 way RUT opens a Windows message box or a file or folder dialog. Take these instead of the Windows calls:
// "ui-drive" answers every one of them from its script, and tests/dialog_calls_tests.py finds a direct call.
struct HWND__;
struct tagOFNW;
struct _browseinfoW;
struct _ITEMIDLIST;
struct IFileOpenDialog;
struct IFileSaveDialog;
struct IFileDialog;
namespace rsr::dialogs
{
// MessageBoxW: the same flags, and the same IDYES, IDNO, IDCANCEL or IDOK back.
// Labels name the buttons after what they do, in the order the flags give them ("&Save": S presses it); the answers
// stay those of the flags.
int message(HWND__ *owner, const wchar_t *text, const wchar_t *title, unsigned flags,
            std::initializer_list<const wchar_t *> labels = {});
// Asks what happens to unsaved work before it is closed or replaced: IDYES to save it, IDNO to discard it, IDCANCEL to
// keep editing.
int ask_unsaved(HWND__ *owner, const wchar_t *text, const wchar_t *title);
// How many message boxes were opened so far.
unsigned messages();
// GetOpenFileNameW and GetSaveFileNameW: nonzero when the person chose a file.
int open_file(tagOFNW *dialog);
int save_file(tagOFNW *dialog);
// SHBrowseForFolderW: free the result with CoTaskMemFree.
_ITEMIDLIST *browse_folder(_browseinfoW *dialog);
// The common item dialog. The result is an HRESULT; Show() is called on the dialog as usual.
long create_open(IFileOpenDialog **dialog);
long create_open(IFileDialog **dialog);
long create_save(IFileSaveDialog **dialog);
long create_save(IFileDialog **dialog);
// Asks for a file or folder. Every module takes this; the calls above are for what it cannot ask.
struct Choice
{
    const wchar_t *title = nullptr;     // empty: the title Windows gives
    const wchar_t *types = nullptr;     // name\0pattern\0 pairs, ended by one more \0; empty: every file
    const wchar_t *extension = nullptr; // added to a saved name that has none
    std::filesystem::path start;        // the folder to open in, or a file: its folder and name
    bool folder = false, save = false, multiple = false;
    HWND__ *owner = nullptr; // empty: the active window of RUT
};
// Nothing when the person cancelled. When Windows cannot show the window or name the choice, it says so in a message.
std::vector<std::filesystem::path> choose(const Choice &choice);
// The same for 1 file or folder: an empty path when the person cancelled.
std::filesystem::path choose_one(const Choice &choice);
}
