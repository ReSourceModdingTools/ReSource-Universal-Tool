"""Disassemble already exported local DXBC; write text diagnostics only."""

from pathlib import Path
import ctypes as c
from ctypes import wintypes
import json
import os
import re
import struct
import argparse

dll = c.WinDLL(str(Path(os.environ['SystemRoot']) / 'System32' / 'd3dcompiler_47.dll'))
fn = dll.D3DDisassemble
fn.argtypes = [c.c_void_p, c.c_size_t, c.c_uint, c.c_char_p, c.POINTER(c.c_void_p)]
fn.restype = c.c_int32


def embedded_dxbc(data):
    """Yield bounded, RDEF-identified VS/PS bytecodes physically embedded in a wrapper."""
    at = 0
    while True:
        at = data.find(b'DXBC', at)
        if at < 0:
            return
        start = at
        at += 4
        if start + 32 > len(data):
            continue
        size, count = struct.unpack_from('<II', data, start + 24)
        if size < 32 or start + size > len(data) or 32 + 4 * count > size:
            continue
        bytecode = data[start : start + size]
        for i in range(count):
            off = struct.unpack_from('<I', bytecode, 32 + 4 * i)[0]
            if off + 28 > len(bytecode) or bytecode[off : off + 4] != b'RDEF':
                continue
            stage = {0xFFFF: 'pixel', 0xFFFE: 'vertex'}.get(struct.unpack_from('<H', bytecode, off + 26)[0])
            if stage:
                yield dict(offset=start, stage=stage, bytecode=bytecode)
            break


def disassemble(dxbc):
    src = c.create_string_buffer(dxbc)
    blob = c.c_void_p()
    result = fn(src, len(dxbc), 0, None, c.byref(blob))
    if result < 0 or not blob.value:
        raise RuntimeError(f'D3DDisassemble failed: {result}')
    vtable = c.cast(blob, c.POINTER(c.POINTER(c.c_void_p))).contents
    get_ptr = c.WINFUNCTYPE(c.c_void_p, c.c_void_p)(vtable[3])
    get_size = c.WINFUNCTYPE(c.c_size_t, c.c_void_p)(vtable[4])
    release = c.WINFUNCTYPE(c.c_ulong, c.c_void_p)(vtable[2])
    try:
        text = c.string_at(get_ptr(blob), get_size(blob)).rstrip(b'\0').decode('utf-8')
    finally:
        release(blob)
    return text


def main():
    root = Path(__file__).resolve().parent / 'material-parameters'
    reflection = json.loads((root / 'reflection.json').read_text(encoding="utf-8"))
    parser = argparse.ArgumentParser()
    parser.add_argument('--stage', choices=['pixel', 'vertex'], default='pixel')
    stage = parser.parse_args().stage
    containers = json.loads((root / 'shader-container-inventory.json').read_text(encoding="utf-8"))
    rows = []
    for game, data in reflection.items():
        msw = Path(data['msw']).read_bytes()
        instances = (
            data['pixel_shader_instances']
            if stage == 'pixel'
            else [
                dict(msw_offset=x['offset'], shader_sha256=x['sha256'])
                for x in containers[game]['entries']
                if x['stage_rdef'] == '0xfffe'
            ]
        )
        for index, layout in enumerate(instances):
            off = layout['msw_offset']
            size = struct.unpack_from('<I', msw, off + 24)[0]
            dxbc = msw[off : off + size]
            text = disassemble(dxbc)
            out = root / f'{game}-{stage}-{index}.asm.txt'
            out.write_text(text, encoding='utf-8')
            lines = text.splitlines()
            opcodes = {}
            for line in lines:
                clean = line.strip()
                if not clean or clean.startswith('//') or clean.startswith('dcl_'):
                    continue
                op = clean.split()[0]
                opcodes[op] = opcodes.get(op, 0) + 1
            rows.append(
                dict(
                    game=game,
                    stage=stage,
                    variant=index,
                    shader_sha256=layout['shader_sha256'],
                    output=str(out),
                    opcode_counts=opcodes,
                    declarations=[x.strip() for x in lines if x.strip().startswith('dcl_')],
                )
            )
            print(game, index, 'disassembled', len(text), 'text bytes')
    (root / ('disassembly-index.json' if stage == 'pixel' else 'vertex-disassembly-index.json')).write_text(
        json.dumps(rows, indent=2), encoding='utf-8'
    )


if __name__ == "__main__":
    main()
