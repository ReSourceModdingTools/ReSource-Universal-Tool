"""Read MSVC x64 entity dictionary registrations without loading the target."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import hashlib
import re
import struct

from native_analysis import Image
from universal_pipeline import read

_FACTORY = re.compile(rb'\.\?A[UV]\?\$CEntityFactory@[UV](\w{1,256})@@@@\0')
# Windows x64 InstallFactory(this, factory, classname[, native_name]).
# Accept instruction scheduling differences, but only within this argument
# setup, terminated by a call through the dictionary's first virtual slot.
_REGISTER = re.compile(
    rb'\xe8....((?:\x4c\x8d[\x05\x0d]....|\x48\x8d\x15....|'
    rb'\x48\x8b\xc8|\x4c\x8b\x10|\x48\x8b\x00){4,5})'
    rb'(?:\x41\xff\x12|\xff\x10)',
    re.S,
)
_LEA = re.compile(rb'(?:\x4c\x8d[\x05\x0d]|\x48\x8d\x15)....', re.S)


def _factory_types(image, analysis):
    """Native Analysis may cap its class list. Fill gaps from type descriptors."""
    tables = {}
    if analysis:
        report = read(analysis)
        if report.get('schema') != 'resource-native-rtti-v1' or report.get('binarySha256') != image.sha:
            raise ValueError('Expected Native Analysis RTTI for the exact target binary')
        for row in report['classes']:
            match = re.fullmatch(r'\?\$CEntityFactory@[UV](\w{1,256})@@', row['class'], re.ASCII)
            if match:
                for table in row['vtables']:
                    rva = int(table['rva'], 0)
                    image.offset(rva, 8)
                    if tables.setdefault(rva, match[1]) != match[1]:
                        raise ValueError('Conflicting factory RTTI')
    names = set(tables.values())
    for base, size, raw, flags in image.pe.sections:
        if not flags & 0x20000000:
            names.update(m[1].decode() for m in _FACTORY.finditer(image.data, raw, raw + size))
    return names, tables


def _factory_store(image, at, delta, factory, tables):
    # Inlined constructor storing a vptr immediately before the dictionary call.
    data = image.data
    if data[at - 14 : at - 11] != b'\x48\x8d\x05' or data[at - 7 : at - 4] != b'\x48\x89\x05':
        return None
    if at + delta + struct.unpack_from('<i', data, at - 4)[0] != factory:
        return None
    vtable = at + delta - 7 + struct.unpack_from('<i', data, at - 11)[0]
    if vtable in tables:
        return tables[vtable]
    # Follow the same MSVC primary complete-object locator as native_rtti,
    # in reverse to avoid a whole-image search per template specialization.
    pointer = struct.unpack_from('<Q', data, image.offset(vtable - 8, 16))[0]
    locator = pointer - image.pe.image_base
    sig, offset, _, descriptor, _, own = struct.unpack_from('<6I', data, image.offset(locator, 24))
    if (sig, offset, own) == (1, 0, locator):
        match = _FACTORY.fullmatch(image.cstring(descriptor + 16).encode() + b'\0')
        if match:
            return match[1].decode()


def derive(binary, analysis=None):
    image = Image(binary)
    if hashlib.sha256(image.data).hexdigest() != image.sha:
        raise ValueError('Target binary changed during analysis')
    types, tables = _factory_types(image, analysis)
    facts = {}
    for base, size, raw, flags in image.pe.sections:
        if not flags & 0x20000000:
            continue
        delta = base - raw
        for call in _REGISTER.finditer(image.data, raw, raw + size):
            args = {
                m[0][2]: delta + m.end() + struct.unpack_from('<i', m[0], 3)[0]
                for m in _LEA.finditer(image.data, call.start(1), call.end(1))
            }
            if 5 not in args or 21 not in args or b'\x48\x8b\xc8' not in call[1]:
                continue
            try:
                classname = image.cstring(args[5])
                stored = _factory_store(image, call.start(), delta, args[21], tables)
                native = image.cstring(args[13]) if 13 in args else stored
            except ValueError:
                continue
            if not native or native not in types or not re.fullmatch(r'[\w.-]{1,256}', classname, re.ASCII):
                continue
            if stored and stored != native:
                raise ValueError('Registration disagrees with factory RTTI for ' + classname)
            if facts.setdefault(classname, native) != native:
                raise ValueError('Conflicting entity registrations for ' + classname)
    if not facts:
        raise ValueError('No supported factory registrations')
    return dict(
        schema='resource-native-entity-class-facts-v1',
        binary_sha256=image.sha,
        facts=[dict(classname=k, native_class=v) for k, v in sorted(facts.items())],
    )
