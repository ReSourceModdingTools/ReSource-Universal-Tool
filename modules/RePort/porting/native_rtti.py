"""Read-only MSVC x64 RTTI/vtable inventory for native field discovery.

Targets remain data. No library loading, target execution, process access or
code generation is involved. Addresses refer to the SHA-bound on-disk image.
"""

from pathlib import Path
import struct
from native_feature_audit import PEImage


def inventory(binary, sha256, class_names, *, vtable_slots=None):
    """vtable_slots=None reads each vtable to its actual extent: consecutive pointers into
    executable sections, ending at the first non-code pointer or the end of the section
    holding the table. An int keeps only the first N slots (explicit caller request)."""
    image = PEImage(binary, sha256)
    data = Path(binary).read_bytes()
    if vtable_slots is not None and (type(vtable_slots) is not int or vtable_slots < 1):
        raise ValueError('RTTI vtable slot request must be a positive integer or None')

    def section_end(raw):
        ends = [at + size for base, size, at, flags in image.sections if at <= raw < at + size]
        return ends[0] if len(ends) == 1 else raw

    def rva_or_none(raw):
        rows = [base + raw - at for base, size, at, flags in image.sections if at <= raw < at + size]
        return rows[0] if len(rows) == 1 else None

    def rva(raw):
        value = rva_or_none(raw)
        if value is None:
            raise ValueError('RTTI address outside unique section')
        return value

    code_ranges = [
        (image.image_base + base, image.image_base + base + size)
        for base, size, at, flags in image.sections
        if flags & 0x20000000
    ]

    def executable(address):
        return any(low <= address < high for low, high in code_ranges)

    results = []
    for name in class_names:
        if not isinstance(name, str) or not name or '\0' in name:
            raise ValueError('Invalid native RTTI class name')
        encoded = ('.?AV' + name + '@@\0').encode('ascii')
        start = 0
        tables = []
        while True:
            at = data.find(encoded, start)
            if at < 0:
                break
            start = at + len(encoded)
            descriptor = rva_or_none(at - 16) if at >= 16 else None
            if descriptor is None:  # name bytes outside a mapped section are not a type descriptor
                continue
            needle = struct.pack('<I', descriptor)
            search = 0
            while True:
                ref = data.find(needle, search)
                if ref < 0:
                    break
                search = ref + 4
                locator = ref - 12
                if locator < 0 or locator + 24 > len(data):
                    continue
                signature, offset, cd, typ, tree, self_rva = struct.unpack_from('<6I', data, locator)
                # Coincidental byte matches (headers, padding) are skipped, not fatal.
                if signature != 1 or offset != 0 or self_rva != rva_or_none(locator):
                    continue
                ptr = struct.pack('<Q', image.image_base + self_rva)
                scan = 0
                while True:
                    position = data.find(ptr, scan)
                    if position < 0:
                        break
                    scan = position + 8
                    functions = []
                    end = min(len(data), section_end(position + 8))
                    field = position + 8
                    while field + 8 <= end and (vtable_slots is None or len(functions) < vtable_slots):
                        address = struct.unpack_from('<Q', data, field)[0]
                        if not executable(address):
                            break
                        functions.append(hex(address))
                        field += 8
                    if functions:
                        tables.append({'rva': hex(rva(position + 8)), 'functions': functions})
        results.append({'class': name, 'vtables': tables})
    if image.stamp != (image.path.stat().st_size, image.path.stat().st_mtime_ns):
        raise ValueError('Binary changed during RTTI inventory')
    return {'schema': 'resource-native-rtti-v1', 'binarySha256': image.sha256, 'classes': results}
