"""Loader for the format layout profiles in <RUT>/profiles/formats.

Byte offsets, record strides and field widths of studio models and RPak
containers live in data (studio-mdl.json, rpak-container.json), not in code.
"""

from functools import lru_cache
import json
from pathlib import Path
import struct

PROFILE_DIR = (Path(__file__).resolve().parents[4] / 'formats/profiles/formats')


@lru_cache(maxsize=None)
def _profile(name):
    return json.loads((PROFILE_DIR / name).read_text(encoding='utf-8'))


def _lookup(table, version, what):
    key = str(version)
    if key in table:
        return table[key]
    if '*' in table:
        return table['*']
    raise ValueError(f'{what} has no layout for version {version}')


def studio(field, version):
    """Offset/size of a studio-model layout field for this MDL (or RSEQ) version."""
    return _lookup(_profile('studio-mdl.json')['fields'][field], version, 'studio field ' + field)


def studio_shift_from(base_version, version):
    """Offset delta from a layout written against base_version to this version's layout."""
    return studio('header_shift', base_version) - studio('header_shift', version)


def rpak_header(field, version):
    return _lookup(_profile('rpak-container.json')['header'][field], version, 'rpak header ' + field)


def limit(name):
    """Largest value the file format or the engine takes; the data says where each one comes from."""
    return _profile('studio-mdl.json')['limits'][name]['value']


def field_max(fmt):
    """Largest value an unsigned integer struct field of this format can store
    (signed formats: largest positive value)."""
    size = struct.calcsize('<' + fmt)
    return (1 << (8 * size - (1 if fmt.islower() else 0))) - 1


def rpak_field_max(section, field):
    return field_max(_profile('rpak-container.json')[section][field]['format'])


def rseq_field_max(field):
    return field_max(_profile('studio-mdl.json')['rseq'][field]['format'])
