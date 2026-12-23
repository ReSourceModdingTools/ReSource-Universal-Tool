"""Bounded inert shader-container extraction through original Tool DXBC readers."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from pathlib import Path
import hashlib
import json
import math
import struct
import sys


def inspect(
    inputs,
    output,
    max_programs=None,
    bytecode_bytes=None,
    resource_name=None,
    float_values=None,
    *,
    texture3d=False,
    list_only=False,
):
    """Find the DXBC programs embedded in the files.

    Every structurally valid, unique program is listed with its resource names. The programs
    the filters select (all of them without a filter) are disassembled: the report holds their
    reflection and assembly, and each assembly is also written as <sha256>.asm next to it.
    list_only skips the disassembly and needs no output folder.
    """
    root = Path(__file__).resolve().parents[2]
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting/shader_tool/converter-prototype'))
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting/shader_tool'))
    from shader_abi import chunks, resources, signature
    from disassemble_material_shaders import disassemble

    if not 1 <= len(inputs) <= 8 or (max_programs is not None and max_programs < 1):
        raise ValueError('Shader-container inspection admits 1..8 files and a positive --max-programs')
    float_values = float_values or []
    if len(float_values) > 32 or any(not math.isfinite(v) or abs(v) > 3.4e38 for v in float_values):
        raise ValueError('Select at most32 finite float32 values')
    out = None
    if output is not None:
        out = Path(output).resolve()
        if out.exists() or not out.parent.is_dir():
            raise ValueError('Shader-container output must be fresh')
    elif not list_only:
        raise ValueError('Shader-container inspection needs --out unless only the list is requested')
    paths = [Path(v).resolve(strict=True) for v in inputs]
    if any(p.stat().st_size > 64 * 1024**2 for p in paths) or sum(p.stat().st_size for p in paths) > 128 * 1024**2:
        raise ValueError('Shader-container inputs exceed128MiB aggregate budget')
    files = []
    programs = []
    inventory = []
    seen = set()
    total_candidates = 0
    for path in paths:
        data = path.read_bytes()
        candidates = 0
        valid = 0
        at = 0
        while True:
            at = data.find(b'DXBC', at)
            if at < 0:
                break
            offset = at
            at += 4
            candidates += 1
            total_candidates += 1
            if total_candidates > 65536:
                raise ValueError('Shader signature candidate budget exceeded')
            if offset + 32 > len(data):
                continue
            size = struct.unpack_from('<I', data, offset + 24)[0]
            if not 32 <= size <= 1024**2 or size > len(data) - offset:
                continue
            code = data[offset : offset + size]
            try:
                decoded = chunks(code)
                bindings, buffers = resources(decoded['RDEF']) if 'RDEF' in decoded else ([], [])
            except (ValueError, KeyError, struct.error, UnicodeError):
                continue
            valid += 1
            digest = hashlib.sha256(code).hexdigest()
            if digest in seen:
                continue
            seen.add(digest)
            if len(seen) > 16384:
                raise ValueError('Unique shader program budget exceeded')
            names = [row['name'] for row in bindings]
            # Resource kind 2 is a texture and dimension 8 a 3D texture in the D3D reflection enums.
            lut = any(row['kind'] == 2 and row['dimension'] == 8 for row in bindings)
            selected = (
                (not bytecode_bytes or size == bytecode_bytes)
                and (not resource_name or resource_name in names)
                and (lut or not texture3d)
            )
            emit = selected and not list_only and (max_programs is None or len(programs) < max_programs)
            inventory.append(
                dict(
                    file=str(path),
                    offset=offset,
                    bytes=size,
                    sha256=digest,
                    resource_names=names,
                    texture3d=lut,
                    selected=selected,
                    disassembled=emit,
                )
            )
            if emit:
                assembly = disassemble(code)
                if len(assembly.encode('utf-8')) > 4 * 1024**2:
                    raise ValueError('Shader disassembly text exceeds 4MiB')
                programs.append(
                    dict(
                        file=str(path),
                        offset=offset,
                        bytes=size,
                        sha256=digest,
                        resources=bindings,
                        constant_buffers=buffers,
                        input_signature=signature(decoded['ISGN']) if 'ISGN' in decoded else [],
                        assembly_file=f'{digest}.asm',
                        assembly=assembly,
                        float32_patterns=[
                            dict(
                                value=value,
                                little_endian_hex=struct.pack('<f', value).hex(),
                                matches=[
                                    dict(
                                        chunk=tag,
                                        dword_offsets=[
                                            i // 4
                                            for i in range(0, len(payload) - 3, 4)
                                            if payload[i : i + 4] == struct.pack('<f', value)
                                        ],
                                    )
                                    for tag, payload in decoded.items()
                                    if tag in ('SHDR', 'SHEX')
                                ],
                            )
                            for value in float_values
                        ],
                    )
                )
        files.append(
            dict(
                path=str(path),
                bytes=len(data),
                sha256=hashlib.sha256(data).hexdigest(),
                header_hex=data[:128].hex(),
                header_u32=list(
                    struct.unpack('<' + 'I' * (min(len(data), 128) // 4), data[: min(len(data), 128) // 4 * 4])
                ),
                dxbc_signatures=candidates,
                valid_containers=valid,
            )
        )
    report = dict(
        schema='resource-native-shader-container-inspection-v1',
        files=files,
        unique_programs=len(seen),
        programs=inventory,
        selected_programs=programs,
        selection=dict(
            texture3d_only=texture3d,
            bytecode_bytes=bytecode_bytes,
            resource_name=resource_name,
            limit=max_programs,
        ),
        target_executed=False,
        scope='Structurally validated embedded DXBC programs; no guessed VCS block decompression',
    )
    summary = dict(
        files=files,
        unique_programs=len(seen),
        selected_programs=sum(row['selected'] for row in inventory),
        disassembled_programs=len(programs),
        target_executed=False,
    )
    if inventory and not summary['selected_programs']:
        summary['note'] = 'No program matched the filters; --list shows every program with its resource names'
    if out is not None:
        out.mkdir()
        for program in programs:
            (out / program['assembly_file']).write_text(program['assembly'], encoding='utf-8')
        result = out / 'shader-containers.json'
        result.write_text(json.dumps(report, indent=2), encoding='utf-8')
        summary = dict(report=str(result), **summary)
    if list_only:
        summary['programs'] = inventory
    return summary
