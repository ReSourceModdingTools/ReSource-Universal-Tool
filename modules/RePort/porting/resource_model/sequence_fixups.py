"""Pointer-free, native 24-byte sequence weight-fixup records.

The original bytes remain authoritative, including signed zero. See the native
field-consumption evidence in docs/sequence-weight-fixups.md.
"""

import math
import struct

STRIDE = 24


def validate_weight_fixups(records, bone_count=None, *, maximum_count=None):
    """maximum_count: width of the output format's fixup-count field (None = no format bound)."""
    if (
        (maximum_count is not None and (type(maximum_count) is not int or maximum_count < 0))
        or not isinstance(records, (list, tuple))
        or (maximum_count is not None and len(records) > maximum_count)
    ):
        raise ValueError('sequence weight fixup count exceeds bounded profile')
    if bone_count is not None and (type(bone_count) is not int or bone_count < 0):
        raise ValueError('invalid sequence weight fixup bone ownership')
    result = []
    for record in records:
        if not isinstance(record, (bytes, bytearray, memoryview)) or len(record) != STRIDE:
            raise ValueError('sequence weight fixup record must contain exactly 24 bytes')
        raw = bytes(record)
        if len(raw) != STRIDE:
            raise ValueError('sequence weight fixup record must contain exactly 24 bytes')
        weight, bone, start, peak, tail, end = struct.unpack('<fi4f', raw)
        if not all(math.isfinite(value) for value in (weight, start, peak, tail, end)):
            raise ValueError('nonfinite sequence weight fixup scalar')
        # Native code treats any negative selector as global; nonnegative
        # selectors index the owning skeleton's virtual-model bone remap.
        if bone >= 0 and (bone_count is None or bone >= bone_count):
            raise ValueError('sequence weight fixup bone selector exceeds known owner')
        result.append(raw)
    return result


def read_weight_fixups(data, table, count, bone_count):
    # The count is bounded by the table having to fit in the input (checked below).
    if type(count) is not int or count < 0:
        raise ValueError('invalid sequence weight fixup count')
    if not count:
        return []
    if type(table) is not int or table < 0 or table % 4 or count * STRIDE > len(data) - table:
        raise ValueError('sequence weight fixup table exceeds aligned input extent')
    return validate_weight_fixups(
        [bytes(data[table + i * STRIDE : table + (i + 1) * STRIDE]) for i in range(count)], bone_count
    )
