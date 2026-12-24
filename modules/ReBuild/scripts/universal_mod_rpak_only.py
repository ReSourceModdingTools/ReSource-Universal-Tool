"""Files a mod carries in RPAKs for the plugin that serves them (resource_requirements.json).

A WRAP asset holds only the hash of its path, so the names come from the requirements file RUT writes next to the
packages (modules/ReBuild/map_mod_rpak_only.cpp). RUT writes these packages uncompressed (formats/wrap.cpp).
"""

import json
import struct
from pathlib import Path

import rut_paths

rut_paths.bootstrap()

from formats.localization.language_text import string_to_guid  # noqa: E402

REQUIREMENTS = 'resource_requirements.json'
PAK_FOLDER = 'paks/Win64'


def requirements(mod):
    """The parsed requirements file, or {} when the mod has none."""
    path = Path(mod) / REQUIREMENTS
    if not path.is_file():
        return {}
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('format') != 'resource-mod-requirements-v1':
        raise ValueError(f'{path} is in a format this version of RUT does not know')
    return data


def wrap_payloads(pak):
    """{guid: (offset in the file, size)} of every inline WRAP asset of an uncompressed RPak v8."""
    with open(pak, 'rb') as stream:
        header = stream.read(128)
        if len(header) < 128 or header[:4] != b'RPak' or struct.unpack_from('<H', header, 4)[0] != 8:
            raise ValueError(f'{pak} is not a version 8 RPAK')
        stored, expanded = struct.unpack_from('<Q', header, 24)[0], struct.unpack_from('<Q', header, 48)[0]
        length = Path(pak).stat().st_size
        if stored != expanded or length != expanded:
            raise ValueError(f'{pak} is compressed; RUT writes packages with files uncompressed')
        streams, optional, segments, pages, _ = struct.unpack_from('<5H', header, 72)
        pointers, assets, uses, dependents = struct.unpack_from('<4I', header, 84)
        stream.seek(128 + streams + optional + segments * 16)
        sizes = [row[2] for row in struct.iter_unpack('<iiI', stream.read(pages * 12))]
        stream.seek(pointers * 8, 1)
        rows = stream.read(assets * 80)
        # The pages follow the tables. Other data can follow the pages, so their place is not counted from the end.
        starts, at = [], stream.tell() + uses * 8 + dependents * 4
        for size in sizes:
            starts.append(at)
            at += size
        out = {}
        for row in range(0, len(rows), 80):
            if rows[row + 76 : row + 80] != b'wrap':
                continue
            page, offset = struct.unpack_from('<2I', rows, row + 16)
            stream.seek(starts[page] + offset)
            size, _, data_page, data_offset = struct.unpack('<4I', stream.read(16))
            if data_offset + size > sizes[data_page]:
                raise ValueError(f'{pak} has a file that runs past its page')
            out[struct.unpack_from('<Q', rows, row)[0]] = (starts[data_page] + data_offset, size)
        return out


def packed_files(mod):
    """(package path, file name, offset, size) of every file the mod's packages carry."""
    for package in requirements(mod).get('files', []):
        pak = Path(mod) / PAK_FOLDER / package['pak']
        payloads = wrap_payloads(pak)
        for name in package['paths']:
            place = payloads.get(string_to_guid(name))
            if place is None:
                raise ValueError(f'{pak} does not hold {name}, which {REQUIREMENTS} lists')
            yield pak, name, *place


def mod_file(mod, name):
    """The bytes of a file of the mod, loose or in a package; None when it has neither."""
    loose = Path(mod) / name
    if loose.is_file():
        return loose.read_bytes()
    for pak, member, offset, size in packed_files(mod):
        if member.lower() == name.lower():
            return read_payload(pak, offset, size)
    return None


def read_payload(pak, offset, size):
    with open(pak, 'rb') as stream:
        stream.seek(offset)
        return stream.read(size)
