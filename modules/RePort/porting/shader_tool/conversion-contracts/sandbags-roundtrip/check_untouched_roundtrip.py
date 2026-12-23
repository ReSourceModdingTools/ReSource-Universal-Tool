"""Check an unedited HLSLDecompiler round-trip of exact Apex RGDP physical PS0."""

from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
WORK = ROOT.parents[1]
sys.path.insert(0, str(WORK))
from disassemble_material_shaders import embedded_dxbc


def _newest_fxc():
    """Newest installed Windows SDK fxc.exe, ordered numerically."""
    import os
    import shutil

    kits = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/bin'
    found = sorted(
        kits.glob('*/x64/fxc.exe'),
        reverse=True,
        key=lambda p: tuple(int(x) if x.isdigit() else -1 for x in p.parents[1].name.split('.')),
    )
    on_path = shutil.which('fxc.exe')
    return Path(on_path) if on_path else (found[0] if found else Path('fxc.exe'))


FXC = _newest_fxc()
DECOMPILER = WORK / 'same-base-flatline/hlsl-roundtrip/cmd_Decompiler.exe'
WRAPPER = WORK / 'matched-materials/apex/exported_files/shaderset/0x36627716165FC7DA.msw'
EXPECTED_PS0 = 'e876fca28b8af1b7987dea8e4b9a52cd531c9081745fb6e91d1204bfe5b03d20'


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def run(command, filename):
    # Tool logs may use the console code page; keep undecodable bytes visible.
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, errors='replace')
    (ROOT / filename).write_text(result.stdout + result.stderr, encoding='utf-8')
    return result.returncode


def main():
    native = ROOT / 'sandbags-rgdp-ps0.dxbc'
    source = native.with_suffix('.hlsl')
    rebuilt = ROOT / 'sandbags-rgdp-ps0-untouched.dxbc'
    pixel = next(entry for entry in embedded_dxbc(WRAPPER.read_bytes()) if entry['stage'] == 'pixel')
    assert sha256(pixel['bytecode']).hexdigest() == EXPECTED_PS0
    native.write_bytes(pixel['bytecode'])
    decoder_code = run([str(DECOMPILER), '-D', native.name], 'decompile.log')
    assert decoder_code == 0 and source.is_file()
    compile_code = run(
        [str(FXC), '/nologo', '/T', 'ps_5_0', '/E', 'main', '/Fo', rebuilt.name, source.name], 'compile-untouched.log'
    )
    text = source.read_text(encoding='utf-8')
    report = dict(
        native_shader_sha256=digest(native),
        wrapper_sha256=digest(WRAPPER),
        native_bytecode_bytes=native.stat().st_size,
        native_wrapper_offset=pixel['offset'],
        decompiler_sha256=digest(DECOMPILER),
        unedited_source_sha256=digest(source),
        decompile_exit_code=decoder_code,
        compile_exit_code=compile_code,
        compiled=compile_code == 0,
        structured_declarations=re.findall(r'^StructuredBuffer<.*$', text, re.MULTILINE),
        structured_instruction_count=len(re.findall(r'^\s*ld_structured_indexable', text, re.MULTILINE)),
        invalid_lvalue_count=text.count('shadowmapSampler[]..swiz'),
        suspicious_casts=sorted(set(re.findall(r'\(u?int(?:[5-9]|[1-9]\d+)\)', text))),
        separate_diffuse_swap=re.findall(r'^.*c_separateIndirectDiffuse \?.*$', text, re.MULTILINE),
        fxc_log=(ROOT / 'compile-untouched.log').read_text(encoding="utf-8"),
    )
    (ROOT / 'roundtrip-results.json').write_text(json.dumps(report, indent=2) + '\n', encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
