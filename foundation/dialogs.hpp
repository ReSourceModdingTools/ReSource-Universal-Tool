#pragma once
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
int message(HWND__ *owner, const wchar_t *text, const wchar_t *title, unsigned flags);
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
}
