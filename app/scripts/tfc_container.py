"""Decoded TF|2 input and internal S3 output. See modules/ReBuild/map_bsp_import.cpp,
modules/ReBuild/map_bsp_import_apex.cpp (ApexLumps), modules/ReBuild/map_bsp_container.cpp.
External-first lookup is a RUT import policy applied to TF2 exports here.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from dataclasses import dataclass
from concurrent.futures import ThreadPoolExecutor
from universal_resources import pool_workers
from hashlib import sha256
from pathlib import Path
from struct import Struct
import json

HEADER = Struct('<4sIII')
ENTRY = Struct('<IIII')


def _format(name):
    return json.loads(((Path(__file__).resolve().parents[2] / 'formats/profiles/formats') / name).read_text(encoding='utf-8'))


# Source (TF|2 rBSP37) and target (S3 rBSP47) layouts come from the format profiles.
SOURCE_FORMAT = _format('bsp37.json')
TARGET_FORMAT = _format('rbsp47.json')
COUNT = SOURCE_FORMAT['header']['lump_count']
if TARGET_FORMAT['header']['lump_count'] != COUNT:
    raise ValueError(
        'Source and target BSP profiles disagree on lump count; slot-preserving conversion needs equal tables'
    )
START = HEADER.size + COUNT * ENTRY.size
# Model (dmodel) lump id and record strides of both formats.
SOURCE_MODELS = SOURCE_FORMAT['lumps']['models']
TARGET_MODELS = TARGET_FORMAT['lumps']['models']
MAX = 0x7FFFFFFF  # signed BSP offsets and lengths


@dataclass(frozen=True)
class Lump:
    data: bytes
    version: int = 0


@dataclass(frozen=True)
class Source:
    path: Path
    revision: int
    lumps: tuple[Lump, ...]
    offsets: tuple[int, ...]
    external: tuple[Path | None, ...]
    digest: str


def siblings(path, folder=None):
    root = Path(folder).expanduser().resolve(strict=True) if folder else path.parent
    if not root.is_dir():
        raise ValueError('Expected a decoded lump directory')
    result = {}
    for i in range(COUNT):
        file = root / f'{path.name}.{i:04x}.bsp_lump'
        if file.is_symlink() or (file.exists() and not file.is_file()):
            raise ValueError(f'Invalid external lump {file}')
        if file.is_file():
            result[i] = file
    return result


def read_source(path, folder=None):
    path = Path(path).expanduser().resolve(strict=True)
    if path.suffix.lower() != '.bsp' or not START <= path.stat().st_size <= MAX:
        raise ValueError('Expected a BSP between 2064 bytes and INT32_MAX bytes')
    files = siblings(path, folder)
    lumps, offsets, ranges = [], [], []

    def read_external(file, length):
        with file.open('rb') as external:
            return external.read(length + 1)

    workers = pool_workers(None, len(files), worker_mib=8) or 1
    with path.open('rb') as stream, ThreadPoolExecutor(max_workers=workers) as pool:
        pending = []
        header = stream.read(START)
        if len(header) != START:
            raise ValueError('Short BSP header')
        magic, version, revision, last = HEADER.unpack_from(header)
        if (magic, version, last) != (SOURCE_FORMAT['magic'].encode(), SOURCE_FORMAT['version'], COUNT - 1):
            raise ValueError(f"Requires {SOURCE_FORMAT['magic']}{SOURCE_FORMAT['version']} with {COUNT} descriptors")
        digest = sha256(header)
        size = stream.seek(0, 2)
        remaining = MAX - START
        for i, (offset, length, ver, four) in enumerate(ENTRY.iter_unpack(header[16:])):
            if four or max(offset, ver) > 0x7FFFFFFF or length > remaining:
                raise ValueError(f'Lump {i:#04x} compressed, negative or over budget')
            offsets.append(offset)
            data = b''
            if i in files:
                file = files[i]
                # Retail layout: the sibling file is authoritative, as in the
                # engine and map_bsp_import_apex.cpp ApexLumps (retail VPKs can
                # ship a lump shorter than its stale header descriptor).
                length = file.stat().st_size
                if i == 3 and ver == 0 and length % 12:
                    raise ValueError('Partial external TF|2 position record')
                if length > remaining:
                    raise ValueError(f'External lump over budget at {file}')
                data = pool.submit(read_external, file, length)
            elif length:
                if offset < START or offset % 4 or offset + length > size:
                    raise ValueError(f'Lump {i:#04x} invalid internal range or missing .bsp_lump')
                ranges.append((offset, offset + length, i))
                stream.seek(offset)
                data = stream.read(length)
            remaining -= length
            pending.append((data, length, ver))
        for i, (data, length, ver) in enumerate(pending):
            if i in files:
                data = data.result()
            if len(data) != length:
                raise ValueError(f'Lump {i:#04x} length changed during read')
            digest.update(data)
            lumps.append(Lump(data, ver))
    ranges.sort()
    for a, b in zip(ranges, ranges[1:]):
        if a[1] > b[0]:
            raise ValueError(f'Overlapping internal lumps {a[2]} and {b[2]}')
    return Source(
        path, revision, tuple(lumps), tuple(offsets), tuple(files.get(i) for i in range(COUNT)), digest.hexdigest()
    )


def encode(lumps):
    """Return a packed analysis container. Stage game data uses relative offset 20."""
    out = bytearray(START)
    HEADER.pack_into(
        out,
        0,
        TARGET_FORMAT['magic'].encode(),
        TARGET_FORMAT['version'],
        TARGET_FORMAT['header']['container_revision'],
        COUNT - 1,
    )
    for i in sorted(lumps):
        lump = lumps[i]
        if (
            type(i) is not int
            or not 0 <= i < COUNT
            or type(lump.version) is not int
            or not 0 <= lump.version <= 0x7FFFFFFF
            or type(lump.data) is not bytes
        ):
            raise ValueError('Invalid target descriptor')
        offset, length = len(out), len(lump.data)
        padding = -length % 4
        if offset + length + padding > MAX:
            raise ValueError('S3 image exceeds analysis budget')
        ENTRY.pack_into(out, 16 + i * 16, offset if length else 0, length, lump.version, 0)
        out.extend(lump.data)
        if i == 0x23 and length:
            # static_prop_payload / encode_container. Other game directories unknown.
            if (
                length < 40
                or ENTRY.unpack_from(out, offset) != (1, 0x73707270, 47 << 16, 20)
                or int.from_bytes(lump.data[16:20], 'little') != length - 20
            ):
                raise ValueError('Expected canonical single S3 sprp v47 directory')
            out[offset + 12 : offset + 16] = (offset + 20).to_bytes(4, 'little')
        out.extend(bytes(padding))
    return out


def consolidated(source):
    """Materialize effective BSP37 payloads for whole-file receipt producers."""
    out = bytearray(START)
    HEADER.pack_into(out, 0, SOURCE_FORMAT['magic'].encode(), SOURCE_FORMAT['version'], source.revision, COUNT - 1)
    for slot, lump in enumerate(source.lumps):
        offset = len(out)
        size = len(lump.data)
        if offset + size + (-size % 4) > MAX:
            raise ValueError('Consolidated source exceeds BSP budget')
        ENTRY.pack_into(out, 16 + 16 * slot, offset if size else 0, size, lump.version, 0)
        out.extend(lump.data)
        if slot == 35 and size:
            count = int.from_bytes(lump.data[:4], 'little')
            directory = 4 + 16 * count
            if count > 64 or directory > size:
                raise ValueError('Malformed source game directory')
            for n in range(count):
                at = offset + 4 + n * 16
                ident, flags, address, length = ENTRY.unpack_from(out, at)
                if not length:
                    continue
                relative = address - source.offsets[slot]
                if not directory <= relative <= size - length:
                    raise ValueError('Game payload outside effective source lump')
                ENTRY.pack_into(out, at, ident, flags, offset + relative, length)
        out.extend(bytes(-size % 4))
    return out
