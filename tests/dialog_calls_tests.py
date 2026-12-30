"""Every message box and file dialog of RUT goes through foundation/dialogs.hpp, so "ui-drive" can answer it.

Fails with the file and line of each call that opens a Windows dialog directly.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHARED = {'engine/dialogs.cpp'}  # the calls themselves
FOLDERS = ('app', 'engine', 'formats', 'foundation', 'modules')
SOURCES = {'.c', '.cpp', '.h', '.hpp', '.inl'}
# A call written object.Name( belongs to a script for another program, such as Blender, and is not RUT's.
DIRECT = re.compile(
    r'(?<![\w.])(?:'
    r'(?:MessageBox(?:Ex|Indirect|Timeout)?|ShellMessageBox|GetOpenFileName|GetSaveFileName|SHBrowseForFolder|'
    r'ChooseColor|ChooseFont|FindText|ReplaceText|PageSetupDlg|PrintDlg(?:Ex)?|'
    r'(?:DialogBox|CreateDialog)(?:Param|Indirect|IndirectParam)?|CredUIPromptFor\w+?)[AW]?\s*\('
    r'|(?:TaskDialog(?:Indirect)?|SHOpenWithDialog|SHPromptForConnection)\s*\('
    r'|CLSID_File(?:Open|Save)Dialog\b|__uuidof\s*\(\s*File(?:Open|Save)Dialog\s*\))')


def direct_calls(text):
    for number, line in enumerate(text.splitlines(), 1):
        code = line.split('//', 1)[0]
        if DIRECT.search(code):
            yield number, line.strip()


def main():
    known_bad = ['MessageBoxW(a, b, c, d);', 'return GetSaveFileNameW (&o);', 'TaskDialogIndirect(&c, 0, 0, 0);',
                 'CoCreateInstance(CLSID_FileOpenDialog, nullptr, x, y);', '::MessageBoxA(0, "", "", 0);']
    known_good = ['rsr::dialogs::message(a, b, c, d);', '// MessageBoxW(', 'ctypes.windll.user32.MessageBoxW(None)',
                  'rsr::dialogs::create_open(&dialog);']
    for line in known_bad:
        if not list(direct_calls(line)):
            raise SystemExit('FAIL the check does not see: ' + line)
    for line in known_good:
        if list(direct_calls(line)):
            raise SystemExit('FAIL the check wrongly reports: ' + line)
    print('PASS the check tells direct calls from shared ones')

    found, read = [], 0
    for folder in FOLDERS:
        for path in sorted((ROOT / folder).rglob('*')):
            name = path.relative_to(ROOT).as_posix()
            if path.suffix not in SOURCES or name in SHARED or name.startswith('engine/ui_drive'):
                continue
            read += 1
            found += [f'{name}:{number}: {line}'
                      for number, line in direct_calls(path.read_text(encoding='utf-8', errors='replace'))]
    if not read:
        raise SystemExit('FAIL no source files were read')
    for line in found:
        print('FAIL direct Windows dialog, use rsr::dialogs from foundation/dialogs.hpp:', line)
    if found:
        return 1
    print(f'PASS no direct Windows dialog in {read} source files')
    return 0


if __name__ == '__main__':
    sys.exit(main())
