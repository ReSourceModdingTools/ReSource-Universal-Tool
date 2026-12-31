"""Builds the test program of each part of Engine Capacity and runs it on the game's own code. The game is only read.

Usage: engine_capacity_tests.py GAME SDK_SOURCE [NAME...]

A test program belongs here when it includes a header of plugins/engine_capacity, so a new one needs no entry.
"""

import subprocess
import sys
import tempfile
from argparse import Namespace
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/runtime_diagnostics'))
import runtime_diagnostics  # noqa: E402


def main():
    game, sdk, wanted = Path(sys.argv[1]), sys.argv[2], sys.argv[3:]
    args = Namespace(sdk_source=sdk, msvc_root=None, windows_sdk_root=None, windows_sdk_version=None)
    _, compiler, env = runtime_diagnostics.toolchain(args)
    sources = [
        p for p in sorted((ROOT / 'tests').glob('*_tests.cpp'))
        if 'plugins/engine_capacity/' in p.read_text(encoding='utf-8') and (not wanted or p.stem in wanted)
    ]  # fmt: skip
    if not sources:
        sys.exit('No test program found.')
    banks = next((game / 'audio').rglob('*.mbnk_digest'), None)
    failed = 0
    with tempfile.TemporaryDirectory(prefix='rut-engine-capacity-') as folder:
        for source in sources:
            program = Path(folder) / f'{source.stem}.exe'
            built = subprocess.run(
                [str(compiler), '/nologo', '/W4', '/std:c++20', '/O2', '/EHsc', '/MT', '/utf-8', str(source),
                 f'/Fo{folder}/', f'/Fe{program}', '/link', 'kernel32.lib', 'user32.lib', 'advapi32.lib', 'bcrypt.lib',
                 'psapi.lib'],
                cwd=folder, env=env, capture_output=True, text=True, errors='replace',
            )  # fmt: skip
            if built.returncode:
                failed += 1
                print(f'FAIL {source.stem} does not compile\n{built.stdout[-3000:]}')
                continue
            command = [str(program), str(game / 'r5apex.exe')]
            if 'argv[2]' in source.read_text(encoding='utf-8'):
                if not banks:
                    print(f'SKIP {source.stem}: the game has no sound bank digests')
                    continue
                command.append(str(banks.parent))
            run = subprocess.run(command, capture_output=True, text=True, errors='replace')
            bad = run.returncode != 0
            failed += bad
            print(f'{"FAIL" if bad else "PASS"} {source.stem}' + (f'\n{run.stdout[-3000:]}{run.stderr}' if bad else ''))
    return failed != 0


if __name__ == '__main__':
    sys.exit(main())
