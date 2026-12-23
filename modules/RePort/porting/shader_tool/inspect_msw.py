"""Read MSWv3 wrapper descriptors using the credited r-ex/Amos format definitions."""

from pathlib import Path
import struct
import hashlib


def bytecode_stage(bytecode):
    """Stage from the DXBC program chunk's version token, or None without one."""
    names = ('pixel', 'vertex', 'geometry', 'hull', 'domain', 'compute')
    for (chunk,) in struct.iter_unpack('<I', bytecode[32 : 32 + 4 * struct.unpack_from('<I', bytecode, 28)[0]]):
        if bytecode[chunk : chunk + 4] in (b'SHDR', b'SHEX'):
            kind = struct.unpack_from('<I', bytecode, chunk + 8)[0] >> 16
            return names[kind] if kind < len(names) else None
    return None


def inspect(path):
    path = Path(path)
    data = path.read_bytes()
    # Byte 4 is the wrapper kind: 0 = one shader, its stage body follows directly;
    # 1 = shader set, GUIDs, resource counts and two stage body offsets follow.
    assert data[:4] == b'MSW\x03' and data[4] in (0, 1)
    result = dict(path=str(path), sha256=hashlib.sha256(data).hexdigest(), kind=('shader', 'shader_set')[data[4]])
    if data[4]:
        ps, vs, ntps, ntvs, nsam, first, nr, poff, voff = struct.unpack_from('<QQHHHBBII', data, 5)
        result.update(
            pixel_guid=f'{ps:016X}',
            vertex_guid=f'{vs:016X}',
            pixel_textures=ntps,
            vertex_textures=ntvs,
            samplers=nsam,
            first_resource=first,
            resources=nr,
        )
        bodies = [('pixel', poff), ('vertex', voff)]
    else:
        bodies = [(None, 5)]  # The format has no stage field; the bytecode names it.
    result['stages'] = []
    for stage, at in bodies:
        if not at:
            continue
        assert at + 16 <= len(data)
        feature_count, name_length, name_offset = struct.unpack_from('<QII', data, at)
        count = feature_count >> 56
        assert at + 16 + count * 24 <= len(data)
        name = None
        if name_length:
            assert name_offset + name_length <= len(data) and data[name_offset + name_length - 1] == 0
            name = data[name_offset : name_offset + name_length - 1].decode('utf-8')
        entries = []
        for i in range(count):
            desc = at + 16 + i * 24
            size_or_ref, relative, flags0, flags1 = struct.unpack_from('<IIQQ', data, desc)
            rec = dict(index=i, input_flags=[f'{flags0:016X}', f'{flags1:016X}'])
            if size_or_ref == relative == 0xFFFFFFFF:
                rec['kind'] = 'null'
            elif relative == 0:
                assert size_or_ref < count
                rec.update(kind='reference', reference_index=size_or_ref)
            else:
                start = desc + relative
                assert start + size_or_ref <= len(data)
                bytecode = data[start : start + size_or_ref]
                assert bytecode[:4] == b'DXBC'
                assert struct.unpack_from('<I', bytecode, 24)[0] == size_or_ref
                stage = stage or bytecode_stage(bytecode)
                rec.update(
                    kind='standard',
                    bytes=size_or_ref,
                    file_offset=start,
                    bytecode_sha256=hashlib.sha256(bytecode).hexdigest(),
                )
            entries.append(rec)
        result['stages'].append(
            dict(
                stage=stage,
                header_offset=at,
                name=name,
                features_hex=f'{feature_count & 0x00ffffffffffffff:014X}',
                descriptor_count=count,
                entries=entries,
            )
        )
    return result
