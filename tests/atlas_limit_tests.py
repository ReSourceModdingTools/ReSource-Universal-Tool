"""UI Image Limit moves the table of all UI images, so no game code may keep reading the old one.

Usage: atlas_limit_tests.py GAME SDK_SOURCE

Searches the whole game code for instructions that address the stock table and checks that the plugin knows each of
them. A missed one draws a wrong picture: with the lookups of the ellipse job missing, every ring of every UI lost its
shape. Then builds the plugin in a temporary folder and runs its own offline test. The game is only read.
"""

import ctypes
import json
import re
import struct
import subprocess
import sys
import tempfile
from argparse import Namespace
from bisect import bisect_right
from pathlib import Path

import capstone
from capstone import x86

ROOT = Path(__file__).resolve().parents[1]
PLUGIN = ROOT / 'plugins/s3-atlas-limit'
sys.path.insert(0, str(ROOT / 'foundation/runtime_diagnostics'))
import runtime_diagnostics  # noqa: E402

# The table, its hash slots, and the state that points to both.
ITEMS, STATE = 0xC03F298, 0xC05F298


def table_references(exe):
    """(rva, bytes) of every instruction that addresses the stock tables, found through the function list."""
    data = exe.read_bytes()
    pe = struct.unpack_from('<I', data, 60)[0]
    base = struct.unpack_from('<Q', data, pe + 24 + 24)[0]
    first = pe + 24 + struct.unpack_from('<H', data, pe + 20)[0]
    sections = {}
    for i in range(struct.unpack_from('<H', data, pe + 6)[0]):
        name, _, rva, size, raw = struct.unpack_from('<8sIIII', data, first + i * 40)
        sections[name.rstrip(b'\0')] = rva, data[raw : raw + size]
    start, code = sections[b'.text']
    functions = sorted(f[:2] for f in struct.iter_unpack('<III', sections[b'.pdata'][1][: len(sections[b'.pdata'][1]) // 12 * 12]) if f[0])  # fmt: skip
    starts = [f[0] for f in functions]
    found = set()
    for shift in range(4):
        for i, (value,) in enumerate(struct.iter_unpack('<i', code[shift : shift + (len(code) - shift) // 4 * 4])):
            at = start + shift + i * 4
            # From the image base, or from the end of the instruction, which an immediate can follow.
            if ITEMS <= value < STATE or ITEMS <= at + 4 + value < STATE or ITEMS <= at + 8 + value < STATE:
                j = bisect_right(starts, at) - 1
                if j >= 0 and at < functions[j][1]:
                    found.add(functions[j])
    engine = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    engine.detail = True
    for low, high in sorted(found):
        for ins in engine.disasm(code[low - start : high - start], base + low):
            for op in ins.operands:
                if op.type == x86.X86_OP_MEM:
                    relative = op.mem.base == x86.X86_REG_RIP
                    target = ins.address + ins.size + op.mem.disp - base if relative else op.mem.disp
                    if ITEMS <= target < STATE:
                        yield low, ins.address - base, ins.bytes.hex()


def main():
    game, sdk = Path(sys.argv[1]), sys.argv[2]
    profile = json.loads((PLUGIN / 'profile.json').read_text(encoding='utf-8'))
    source = (PLUGIN / 'profile.inl').read_text(encoding='utf-8')
    known = {(int(s['rva'], 16), s['before']) for s in profile['imageSites']}
    listed = {(int(a, 16), b) for a, b in re.findall(r'\{(0x[0-9a-f]+), "([0-9a-f]+)", \d+\}', source)}
    init = int(profile['uiInitRva'], 16)
    used = {(rva, code) for function, rva, code in table_references(game / 'r5apex.exe') if function != init}
    failed = 0
    for text, good in (
        ('the plugin code and its description name the same instructions', known == listed),
        (f'all {len(used)} instructions that address the stock image table are known: missing '
         f'{sorted(hex(a) for a, _ in used - known)}, unknown to the game {sorted(hex(a) for a, _ in known - used)}',
         bool(used) and used == known),
    ):  # fmt: skip
        failed += not good
        print('PASS' if good else 'FAIL', text)
    args = Namespace(sdk_source=sdk, msvc_root=None, windows_sdk_root=None, windows_sdk_version=None)
    _, compiler, env = runtime_diagnostics.toolchain(args)
    with tempfile.TemporaryDirectory(prefix='rut-atlas-limit-') as folder:
        built = subprocess.run(
            [str(compiler), '/nologo', '/W4', '/std:c++20', '/O2', '/EHsc', '/MT', '/utf-8', '/LD',
             f'/I{Path(sdk) / "src/thirdparty/detours/include"}', f'/I{ROOT}',
             str(PLUGIN / 'atlas_limit.cpp'), str(ROOT / 'foundation/plugin_output.cpp'), f'/Fo{folder}/',
             f'/Fe{folder}/plugin.dll', '/link', str(Path(sdk) / 'lib/libdetours/Release/libdetours.lib'),
             'kernel32.lib', 'user32.lib', 'advapi32.lib', 'bcrypt.lib'],
            cwd=folder, env=env, capture_output=True, text=True, errors='replace',
        )  # fmt: skip
        if built.returncode:
            sys.exit(f'FAIL the plugin does not compile\n{built.stdout[-3000:]}')
        library = ctypes.CDLL(f'{folder}/plugin.dll')
        library.ReSourceAtlas_SelfTest.restype = ctypes.c_bool
        library.ReSourceAtlas_GetStatus.restype = ctypes.c_char_p
        good = library.ReSourceAtlas_SelfTest()
        failed += not good
        print('PASS' if good else 'FAIL', library.ReSourceAtlas_GetStatus().decode())
        ctypes.WinDLL('kernel32').FreeLibrary(ctypes.c_void_p(library._handle))
    return failed != 0


if __name__ == '__main__':
    sys.exit(main())
