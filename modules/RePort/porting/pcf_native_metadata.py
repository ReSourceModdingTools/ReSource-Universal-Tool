"""Read-only symbolic extraction of native PCF field registration constants.

Interprets a small MOV/LEA/XOR dataflow subset; never executes target code.
Unknown registers and unsupported instructions cannot supply verified constants.
"""

from pathlib import Path
import hashlib
import itertools
import re
import struct
from native_feature_audit import PEImage
from functools import lru_cache


@lru_cache(maxsize=2)
def _snapshot(binary, sha256):
    image = PEImage(binary, sha256)
    data = Path(binary).read_bytes()
    if hashlib.sha256(data).hexdigest() != sha256.lower():
        raise ValueError('Metadata snapshot differs from pinned binary')
    return image, data


def extract_fields(binary, sha256, assembly, names, *, table_index=0):
    image, data = _snapshot(str(Path(binary).resolve()), sha256)
    if hasattr(image, 'stamp') and image.stamp != (image.path.stat().st_size, image.path.stat().st_mtime_ns):
        raise ValueError('Binary changed during metadata extraction')
    registers = {}
    memory = {}
    found = {}
    ignored = []

    def locate(address, size):
        # File offset and section end of the unique section holding [address, address + size).
        matches = [
            (raw + address - image.image_base - rva, raw + n)
            for rva, n, raw, flags in image.sections
            if image.image_base + rva <= address and address - image.image_base - rva + size <= n
        ]
        if len(matches) != 1:
            raise ValueError('Metadata constant leaves unique PE section')
        return matches[0]

    def read(address, size):
        at, _ = locate(address, size)
        return data[at : at + size]

    def string(address):
        # One section lookup and one terminator search instead of a lookup per byte.
        try:
            at, limit = locate(address, 1)
            terminator = data.find(b'\0', at, limit)
            return data[at:terminator].decode('utf-8') if terminator >= 0 else None
        except (ValueError, UnicodeError):
            return None

    def register(name):
        return {'eax': 'rax', 'ecx': 'rcx', 'edx': 'rdx', 'r8d': 'r8', 'r9d': 'r9'}.get(name, name)

    lines = Path(assembly).read_text(encoding='utf-8').splitlines()
    # Leaf getters can be adjacent with no INT3 padding. Do not mix the next
    # getter's return table/defaults into the selected function's registrations.
    if type(table_index) is not int or table_index < 0:
        raise ValueError('Invalid native metadata table index')
    returns = [i for i, line in enumerate(lines) if re.fullmatch(r'[0-9a-f]+: [0-9a-f]+\s+ret\s*', line)]
    if table_index >= len(returns):
        raise ValueError('Selected native metadata getter has no decoded return')
    start = returns[table_index - 1] + 1 if table_index else 0
    lines = lines[start : returns[table_index] + 1]
    for line in lines:
        m = re.fullmatch(r'([0-9a-f]+): ([0-9a-f]+)\s+(\w+) (.+)', line)
        if not m:
            continue
        address = int(m[1], 16)
        encoded = bytes.fromhex(m[2])
        end = address + len(encoded)
        if read(address, len(encoded)) != encoded:
            raise ValueError('Disassembly bytes differ from pinned source')
        command = m[3]
        if command == 'call':
            for name in ('rax', 'rcx', 'rdx', 'r8', 'r9', *(f'xmm{i}' for i in range(6))):
                registers[name] = None
            continue
        if command.startswith('j'):
            registers.clear()
            continue
        args = m[4].split(', ', 1)
        if len(args) != 2:
            continue
        left, right = args

        def source(value):
            at = re.search(r'\[rip ([+-]) (0x[0-9a-f]+)\]', value)
            if at:
                target = end + int(at[2], 16) * (1 if at[1] == '+' else -1)
                if command == 'lea':
                    return struct.pack('<Q', target)
                try:
                    return read(target, 16 if 'xmmword' in value else 8 if 'qword' in value else 4)
                except ValueError:
                    return None
            if register(value) in registers:
                return registers[register(value)]
            try:
                return (int(value, 0) & (2**64 - 1)).to_bytes(8, 'little')
            except ValueError:
                return None

        if command in ('xor', 'xorps', 'pxor') and left == right:
            registers[register(left)] = bytes(16 if 'xmm' in left else 8)
        elif command in ('mov', 'movdqa', 'movaps', 'lea'):
            value = source(right)
            at = re.search(r'\[rip ([+-]) (0x[0-9a-f]+)\]', left)
            if at:
                target = end + int(at[2], 16) * (1 if at[1] == '+' else -1)
                size = 16 if 'xmmword' in left else 8 if 'qword' in left else 4
                for i in range(size):
                    memory[target + i] = value[i] if value and i < len(value) else None
                if value and len(value) >= 8:
                    name = string(int.from_bytes(value[:8], 'little'))
                    if name and (names is None or name in names):
                        found[name] = target
            elif '[' not in left:
                if left.startswith('e') or (left.endswith('d') and left.startswith('r')):
                    value = (value[:4] + bytes(4)) if value else None
                registers[register(left)] = value
        elif '[' not in left and command not in ('cmp', 'test'):
            registers[register(left)] = None
    table_value = registers.get('rax')
    table = int.from_bytes(table_value[:8], 'little') if table_value and len(table_value) >= 8 else None

    def memory_field(address, size):
        try:
            original = read(address, size)
        except ValueError:
            original = bytes(size)
        values = [memory[address + i] if address + i in memory else original[i] for i in range(size)]
        return bytes(values) if None not in values else None

    # Some first rows have link-time name/default pointers: only their other
    # fields are written by the lazy getter. Recover those static descriptors
    # instead of requiring a runtime MOV of every name pointer.
    if table is not None:
        for i in itertools.count():
            address = table + i * 88
            try:
                encoded = memory_field(address, 8)
            except ValueError:
                break
            name = string(int.from_bytes(encoded, 'little')) if encoded else None
            if not name:
                break
            if names is None or name in names:
                found[name] = address
    rows = []
    for name, address in found.items():
        if table is not None and (address < table or (address - table) % 88):
            continue

        def field(offset, size):
            return memory_field(address + offset, size)

        cells = []
        for offset in range(0, 88, 8):
            value = field(offset, 8)
            if value is not None:
                integer = int.from_bytes(value, 'little')
                cells.append(dict(offset=offset, hex=value.hex(), value=integer, string=string(integer)))

        def integer(offset, size):
            value = field(offset, size)
            return int.from_bytes(value, 'little') if value is not None else None

        default_pointer = integer(8, 8)
        rows.append(
            dict(
                name=name,
                address=hex(address),
                cells=cells,
                nativeType=integer(16, 4),
                memberOffset=integer(24, 8),
                memberBytes=integer(32, 4),
                defaultText=string(default_pointer) if default_pointer else None,
            )
        )
    return dict(
        schema='resource-pcf-native-fields-v1',
        binarySha256=sha256,
        assemblySha256=hashlib.sha256(Path(assembly).read_bytes()).hexdigest(),
        tableIndex=table_index,
        returnedTable=hex(table) if table else None,
        fields=rows,
        unresolvedNames=sorted(set(names or []) - {r['name'] for r in rows}),
        scope='Static constant dataflow only; 88-byte descriptor rows constrained to one decoded getter return; field '
            'roles require schema review',
    )


def plan_fields(binary, sha256, names):
    """Find RIP-relative metadata references once and batch their leaf bodies."""
    image = PEImage(binary, sha256)
    data = Path(binary).read_bytes()
    targets = {}
    names = set(names)
    for name in names:
        if not isinstance(name, str) or not name:
            raise ValueError('Invalid native field name')
        needle = name.encode() + b'\0'
        p = 0
        while True:
            p = data.find(needle, p)
            if p < 0:
                break
            for rva, size, raw, flags in image.sections:
                if raw <= p < raw + size:
                    targets[rva + p - raw] = name
                    break
            p += len(needle)
    bodies = {}
    unresolved = set(names)
    for rva, size, raw, flags in image.sections:
        if not flags & 0x20000000:
            continue
        pos = raw + 1
        end = raw + size
        while True:
            pos = data.find(b'\x8d', pos, end)
            if pos < 0:
                break
            if pos + 6 < end and 0x48 <= data[pos - 1] <= 0x4F and data[pos + 1] & 0xC7 == 5:
                at = pos - 1
                target = rva + at - raw + 7 + struct.unpack_from('<i', data, at + 3)[0]
                if target in targets:
                    # The enclosing body runs from the nearest INT3 padding to the nearest RET + padding.
                    begin = data.rfind(b'\xcc' * 4, raw, at)
                    finish = data.find(b'\xc3\xcc\xcc\xcc', at, end)
                    if begin >= 0 and finish >= 0:
                        while begin < at and data[begin] == 0xCC:
                            begin += 1
                        finish += 1
                        key = rva + begin - raw
                        bodies.setdefault((key, finish - begin), set()).add(targets[target])
                        unresolved.discard(targets[target])
            pos += 1
    # Several references can select the same start with different end bounds.
    # Keep distinct bounded bodies uniquely named so one duplicate ID cannot
    # truncate the rest of the native-analysis batch.
    ranges = [
        {'id': f'field-table-{rva:x}-{size:x}', 'rva': hex(rva), 'bytes': size, 'fieldAnchors': sorted(fields)}
        for (rva, size), fields in sorted(bodies.items())
    ]
    return {
        'schema': 'resource-native-analysis-plan-v1',
        'binaries': [{'id': 'source-client', 'path': str(Path(binary).resolve()), 'sha256': sha256, 'ranges': ranges}],
        'features': [
            {'id': name, 'status': 'needs-native-proof', 'reason': 'No metadata leaf reference found', 'evidence': []}
            for name in sorted(unresolved)
        ],
        'requestedFields': sorted(names),
    }
