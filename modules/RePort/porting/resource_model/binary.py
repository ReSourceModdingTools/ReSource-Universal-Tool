"""Original bounded binary I/O primitives; standard library only."""

from functools import cached_property, lru_cache
import math
import struct


class FormatError(ValueError):
    def __init__(self, message, *, offset=None, field=None):
        suffix = '' if offset is None else ' at 0x%x' % offset
        if field:
            suffix += ' (' + field + ')'
        super().__init__(str(message) + suffix)
        self.offset, self.field = offset, field


@lru_cache(maxsize=None)
def _layout(fmt):
    """The struct of a format of this package, little endian unless it says otherwise."""
    return struct.Struct(fmt if fmt and fmt[0] in '<>!' else '<' + fmt)


class Reader:
    def __init__(self, data, *, maximum=None):
        # maximum: optional caller-declared size (e.g. the container entry size); no fixed cap.
        if not isinstance(data, (bytes, bytearray, memoryview)) or (maximum is not None and len(data) > maximum):
            raise FormatError('Input is not a bounded binary buffer')
        self.data = memoryview(data).toreadonly()
        self.size = len(self.data)

    @cached_property
    def _bytes(self):
        """Searchable input for terminator scans. Only these need a copy of a view, and a reader is made for each small part of a file."""
        return self.data.obj if isinstance(self.data.obj, bytes) and len(self.data.obj) == self.size else self.data.tobytes()

    def range(self, offset, size, field=None):
        if (
            type(offset) is not int
            or type(size) is not int
            or offset < 0
            or size < 0
            or offset > self.size
            or size > self.size - offset
        ):
            raise FormatError('Binary range outside input', offset=offset if type(offset) is int else None, field=field)
        return offset

    def slice(self, offset, size, field=None):
        self.range(offset, size, field)
        return bytes(self.data[offset : offset + size])

    bytes = slice

    def unpack(self, fmt, offset, field=None):
        layout = _layout(fmt)
        self.range(offset, layout.size, field)
        return layout.unpack_from(self.data, offset)

    def u8(self, offset):
        return self.unpack('B', offset)[0]

    def u16(self, offset):
        return self.unpack('H', offset)[0]

    def i16(self, offset):
        return self.unpack('h', offset)[0]

    def u32(self, offset):
        return self.unpack('I', offset)[0]

    def i32(self, offset):
        return self.unpack('i', offset)[0]

    def u64(self, offset):
        return self.unpack('Q', offset)[0]

    def f32(self, offset):
        return self.unpack('f', offset)[0]

    def array(self, offset, count, stride, *, maximum=None, field=None):
        # Bounded by the data itself (range check below); maximum is a format-declared bound when one exists.
        if (
            type(count) is not int
            or type(stride) is not int
            or count < 0
            or (maximum is not None and count > maximum)
            or stride <= 0
        ):
            raise FormatError('Invalid array count/stride', offset=offset, field=field)
        self.range(offset, count * stride, field)
        return range(offset, offset + count * stride, stride)

    def count(self, value, stride=1, offset=0, field=None):
        """Header-declared element count bounded by the data: value records of at least
        stride bytes must fit between offset and the end of the input."""
        if type(value) is not int or value < 0 or value * max(stride, 1) > self.size - min(max(offset, 0), self.size):
            raise FormatError('Declared count does not fit the input', offset=offset, field=field)
        return value

    def relative(self, base, relative, size=0, field=None):
        if type(base) is not int or type(relative) is not int:
            raise FormatError('Invalid relative reference', field=field)
        return self.range(base + relative, size, field)

    def cstring(self, offset, *, maximum=None, encoding='utf-8'):
        # Strings run to their terminator inside the data; maximum is a format-declared field width when one exists.
        self.range(offset, 1)
        stop = self.size if maximum is None else min(self.size, offset + maximum)
        end = self._bytes.find(b'\0', offset, stop)
        if end < 0:
            raise FormatError('Unterminated/oversized string', offset=offset)
        try:
            return self._bytes[offset:end].decode(encoding)
        except UnicodeError as error:
            raise FormatError('Invalid string encoding', offset=offset) from error

    def finite(self, offset, count, *, field=None):
        values = self.unpack(str(count) + 'f', offset, field)
        if not all(math.isfinite(value) for value in values):
            raise FormatError('Nonfinite floating-point field', offset=offset, field=field)
        return values


# Output offsets/sizes in the written formats are int32 fields: that field width is the only size bound.
OUTPUT_INT32_MAX = (1 << 31) - 1


class Builder:
    def __init__(self, header_size=0, *, maximum=OUTPUT_INT32_MAX):
        self.maximum = maximum
        self.data = bytearray(header_size)

    def align(self, alignment=4):
        if alignment < 1 or alignment & (alignment - 1):
            raise FormatError('Alignment must be a positive power of two')
        count = (-len(self.data)) % alignment
        self.append(bytes(count))
        return len(self.data)

    def append(self, data, *, alignment=1):
        if alignment != 1:
            self.align(alignment)
        if len(data) > self.maximum - len(self.data):
            raise FormatError('Output exceeds binary size budget')
        offset = len(self.data)
        self.data.extend(data)
        return offset

    def reserve(self, size, *, alignment=4):
        if type(size) is not int or size < 0 or size > self.maximum - len(self.data):
            raise FormatError('Invalid output reservation')
        return self.append(bytes(size), alignment=alignment)

    def pack(self, offset, fmt, *values):
        if fmt and fmt[0] not in '<>!':
            fmt = '<' + fmt
        if offset < 0 or offset + struct.calcsize(fmt) > len(self.data):
            raise FormatError('Output patch outside allocated data', offset=offset)
        try:
            struct.pack_into(fmt, self.data, offset, *values)
        except (struct.error, OverflowError) as error:
            raise FormatError('Unrepresentable output field', offset=offset) from error

    def string(self, text, *, base=0):
        encoded = text.encode('utf-8')
        if b'\0' in encoded:
            raise FormatError('Embedded NUL in output string')
        at = self.append(encoded + b'\0')
        relative = at - base
        if not -(1 << 31) <= relative < (1 << 31):
            raise FormatError('Relative string reference exceeds int32')
        return relative

    def finish(self):
        return bytes(self.data)
