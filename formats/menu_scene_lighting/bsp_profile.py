"""Named rBSP format profile (formats/profiles/formats/rbsp47.json) shared by the menu lighting builders."""

import json
import struct
from pathlib import Path
from types import SimpleNamespace

PROFILE_PATH = (Path(__file__).resolve().parents[2] / 'formats/profiles/formats/rbsp47.json')


def _ns(value):
    if isinstance(value, dict):
        return SimpleNamespace(**{k: _ns(v) for k, v in value.items()})
    return value


def load(path=PROFILE_PATH):
    raw = json.loads(Path(path).read_text(encoding='utf-8'))
    return _ns(raw)


BSP = load()
L = BSP.lumps
HANDLE = BSP.encoded_world_light_handle


def lump_name(lump_id, suffix_owner):
    """External lump file name for a lump id: '<bsp>.<id:04x>.bsp_lump'."""
    return str(suffix_owner) + BSP.external_lump_suffix.format(id=lump_id)


def entry_offset(lump_id):
    return BSP.header.lump_table_offset + lump_id * BSP.header.lump_entry_size


def read_entry(header, lump_id):
    return struct.unpack_from(BSP.header.lump_entry_format, header, entry_offset(lump_id))


def check_header(header):
    if (
        len(header) < max(4, BSP.header.version_offset + 4)
        or bytes(header[:4]) != BSP.magic.encode()
        or struct.unpack_from('<I', header, BSP.header.version_offset)[0] != BSP.version
    ):
        raise ValueError('Target must use the %s%d profile' % (BSP.magic, BSP.version))


def field(lump, name):
    return getattr(lump.fields, name)


def get(lump, name, data, at=0):
    f = field(lump, name)
    values = struct.unpack_from(f.format, data, at + f.offset)
    return values[0] if len(values) == 1 else values


def put(lump, name, data, at, *values):
    f = field(lump, name)
    struct.pack_into(f.format, data, at + f.offset, *values)


def records(lump, data):
    return range(0, len(data), lump.stride)


def check_stride(lump, *blobs):
    for blob in blobs:
        if len(blob) % lump.stride:
            name = next((k for k, v in vars(L).items() if v is lump), 'lump')
            raise ValueError('Invalid native %s stride' % name)


MENU = load(Path(__file__).resolve().parent / 'menu_scene_profile.json')
