"""Original bounded artifact readers. No target execution, extraction or REA calls."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import hashlib
from pathlib import Path, PurePosixPath
import struct
import zipfile


def inspect(path, out, hash_members=False):
    from native_analysis import digest, write

    path = Path(path).resolve(strict=True)
    if path.stat().st_size > 1024**3:
        raise ValueError('The file is larger than 1 GiB, the most this check reads')
    with path.open('rb') as f:
        magic = f.read(8)
    result = dict(
        schema='resource-native-artifact-v1',
        path=str(path),
        sha256=digest(path),
        bytes=path.stat().st_size,
        limitations=['Static metadata only; no executable, assembly, script or archive member is loaded or run.'],
    )
    if zipfile.is_zipfile(path):
        result['format'] = 'zip'
        rows = []
        total = 0
        names = set()
        with zipfile.ZipFile(path) as z:
            infos = z.infolist()
            if len(infos) > 20000:
                raise ValueError('Archive exceeds 20000 entries')
            for entry in infos:
                name = entry.filename.replace('\\', '/')
                unsafe = name.startswith('/') or ':' in name or '..' in PurePosixPath(name).parts or '\0' in name
                symlink = (entry.external_attr >> 16) & 0o170000 == 0o120000
                row = dict(
                    name=entry.filename,
                    bytes=entry.file_size,
                    compressedBytes=entry.compress_size,
                    crc32=hex(entry.CRC),
                    unsafePath=unsafe,
                    symlink=symlink,
                    duplicate=name in names,
                    encrypted=bool(entry.flag_bits & 1),
                    contentHash=None,
                )
                names.add(name)
                if hash_members and not entry.is_dir():
                    total += entry.file_size
                    if unsafe or symlink or row['encrypted'] or row['duplicate']:
                        raise ValueError('Unsafe archive member selected for hashing')
                    if (
                        entry.file_size > 64 * 1024**2
                        or total > 256 * 1024**2
                        or entry.file_size > max(entry.compress_size, 1) * 1000
                    ):
                        raise ValueError('Archive expansion exceeds hashing profile')
                    h = hashlib.sha256()
                    actual = 0
                    with z.open(entry) as f:
                        while block := f.read(1024**2):
                            actual += len(block)
                            if actual > entry.file_size:
                                raise ValueError('Member exceeds declared length')
                            h.update(block)
                    if actual != entry.file_size:
                        raise ValueError('Member shorter than declared length')
                    row['contentHash'] = h.hexdigest()
                rows.append(row)
        result['members'] = rows
        result['memberCount'] = len(rows)
        result['limitations'].append('No extraction occurs. Embedded code is not recursively decompiled.')
    elif magic[:2] == b'MZ':
        import native_catalog

        result['format'] = 'pe'
        result['pe'] = native_catalog.inspect(path)
        if result['pe']['managed']:
            data = path.read_bytes()
            pe = struct.unpack_from('<I', data, 60)[0]
            opt = pe + 24
            directory = opt + (112 if result['pe']['bits'] == 64 else 96)
            rva, size = struct.unpack_from('<II', data, directory + 14 * 8)

            def at(rva, size):
                matches = [
                    s['offset'] + rva - s['rva']
                    for s in result['pe']['sections']
                    if s['rva'] <= rva and 0 <= size <= s['bytes'] - (rva - s['rva'])
                ]
                if len(matches) != 1:
                    raise ValueError('CLR metadata outside unique file-backed section')
                return matches[0]

            cli = at(rva, min(size, 72))
            if size < 72:
                raise ValueError('Truncated CLI header')
            meta_rva, meta_size, flags, entry = struct.unpack_from('<4I', data, cli + 8)
            begin = at(meta_rva, meta_size)
            end = begin + meta_size

            def take(pos, size):
                if pos < begin or pos + size > end:
                    raise ValueError('Truncated CLR metadata')
                return data[pos : pos + size]

            if take(begin, 4) != b'BSJB':
                raise ValueError('Invalid CLR metadata signature')
            length = struct.unpack('<I', take(begin + 12, 4))[0]
            if length > 1024:
                raise ValueError('CLR version string too large')
            version = take(begin + 16, length).rstrip(b'\0').decode('utf-8', 'replace')
            pos = begin + 16 + ((length + 3) & ~3)
            _, count = struct.unpack('<HH', take(pos, 4))
            pos += 4
            if count > 64:
                raise ValueError('CLR stream count exceeds profile')
            streams = []
            for _ in range(count):
                offset, size = struct.unpack('<II', take(pos, 8))
                pos += 8
                chars = []
                for i in range(32):
                    b = take(pos + i, 1)
                    if b == b'\0':
                        break
                    chars.append(b)
                else:
                    raise ValueError('CLR stream name too long')
                pos += (i + 1 + 3) & ~3
                take(begin + offset, size)
                streams.append(dict(name=b''.join(chars).decode('ascii', 'replace'), offset=offset, bytes=size))
            result['clr'] = dict(
                runtimeVersion=version, flags=hex(flags), entryToken=hex(entry), streams=streams, tables=[]
            )
            for stream in streams:
                if stream['name'] not in ('#~', '#-'):
                    continue
                pos = begin + stream['offset']
                stream_end = pos + stream['bytes']
                valid = struct.unpack('<Q', take(pos + 8, 8))[0]
                row_at = pos + 24
                for index in range(64):
                    if not valid & (1 << index):
                        continue
                    if row_at + 4 > stream_end:
                        raise ValueError('CLR row counts exceed table stream')
                    count = struct.unpack('<I', take(row_at, 4))[0]
                    row_at += 4
                    if count > 10000000:
                        raise ValueError('CLR table exceeds row budget')
                    result['clr']['tables'].append(dict(id=index, rows=count))
            result['limitations'].append(
                'CLR streams and table counts only; CIL/member/type reconstruction is not implemented.'
            )
    elif magic == b'\0asm\x01\0\0\0':
        data = path.read_bytes()
        if len(data) > 64 * 1024**2:
            raise ValueError('WASM metadata profile is64MiB')
        pos = 8
        sections = []

        def leb():
            nonlocal pos
            value = 0
            for i in range(5):
                if pos >= len(data):
                    raise ValueError('Truncated WASM LEB')
                byte = data[pos]
                pos += 1
                value |= (byte & 127) << (7 * i)
                if not byte & 128:
                    if value > 0xFFFFFFFF:
                        raise ValueError('WASM LEB overflow')
                    return value
            raise ValueError('WASM LEB exceeds 32 bits')

        while pos < len(data):
            identity = data[pos]
            pos += 1
            size = leb()
            begin = pos
            if identity > 13 or size > len(data) - pos:
                raise ValueError('Invalid WASM section')
            row = dict(id=identity, offset=begin, bytes=size)
            if identity == 0:
                n = leb()
                if n > 4096 or pos + n > begin + size:
                    raise ValueError('Invalid WASM custom name')
                row['name'] = data[pos : pos + n].decode('utf-8', 'replace')
            sections.append(row)
            pos = begin + size
            if len(sections) > 10000:
                raise ValueError('WASM section count exceeds profile')
        result.update(format='wasm', sections=sections)
        result['limitations'].append('WASM section inventory only; instruction decompilation is not implemented.')
    elif magic[:4] == b'\x7fELF':
        with path.open('rb') as f:
            data = f.read(64)
        if len(data) < 52:
            raise ValueError('Unsupported ELF header')
        bits = {1: 32, 2: 64}.get(data[4])
        endian = {1: '<', 2: '>'}.get(data[5])
        if not bits or not endian or len(data) < (64 if bits == 64 else 52):
            raise ValueError('Unsupported ELF header')
        typ, machine = struct.unpack_from(endian + 'HH', data, 16)
        entry, ph, sh = struct.unpack_from(endian + ('QQQ' if bits == 64 else 'III'), data, 24)
        result.update(
            format='elf',
            header=dict(
                bits=bits,
                endian=endian,
                type=typ,
                machine=machine,
                entry=hex(entry),
                programHeaderOffset=ph,
                sectionHeaderOffset=sh,
            ),
        )
        result['limitations'].append(
            'ELF header only. The current local Ghidra adapter admits AMD64 PE; ELF code export needs a format-specific extension.'
        )
    else:
        raise ValueError('This file cannot be inspected. Choose a Windows program (EXE or DLL), ZIP, ELF or WASM file.')
    result['passed'] = True
    write(out, result)
    return {k: v for k, v in result.items() if k not in ('members', 'pe', 'clr', 'sections')}
