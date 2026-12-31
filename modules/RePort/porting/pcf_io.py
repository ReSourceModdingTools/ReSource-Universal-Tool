"""Original bounded reader for DMX binary5 / PCF2 particle documents.

Data only: no eval, executable loading, pickle or source-script execution.
Element identities, typed attributes and links are retained without defaults.
"""

from dataclasses import dataclass
import math
import re
from pathlib import Path
import struct
import uuid


@dataclass(frozen=True)
class Reference:
    index: int | None = None
    external: str | None = None


@dataclass
class Element:
    type: str
    name: str
    id: str
    attributes: dict


@dataclass
class Document:
    elements: list

    def dereference(self, value):
        if not isinstance(value, Reference):
            raise ValueError('Expected an element reference')
        if value.external is not None:
            raise ValueError('External DMX reference is unresolved: ' + value.external)
        return None if value.index is None else self.elements[value.index]


class Reader:
    def __init__(self, data):
        self.raw = bytes(data)
        self.data = memoryview(self.raw)
        self.pos = 0
        self.strings = []
        self.elements = 0

    def take(self, size):
        if size < 0 or size > len(self.data) - self.pos:
            raise ValueError('PCF read leaves its declared file')
        p = self.pos
        self.pos += size
        return self.data[p : self.pos]

    def number(self, fmt):
        return struct.unpack('<' + fmt, self.take(struct.calcsize('<' + fmt)))

    def integer(self, min_width=1):
        n = self.number('i')[0]
        if not 0 <= n <= (len(self.data) - self.pos) // min_width:
            raise ValueError('PCF count exceeds remaining file extent')
        return n

    def string(self):
        end = self.raw.find(0, self.pos)
        if end < 0:
            raise ValueError('Unterminated PCF string')
        value = self.take(end - self.pos).tobytes().decode('utf-8')
        self.take(1)
        return value

    def symbol(self):
        i = self.number('i')[0]
        if not 0 <= i < len(self.strings):
            raise ValueError('PCF dictionary index is invalid')
        return self.strings[i]

    def reference(self):
        i = self.number('i')[0]
        if i == -1:
            return Reference()
        if i == -2:
            text = self.string()
            return Reference(external=str(uuid.UUID(text)))
        if not 0 <= i < self.elements:
            raise ValueError('PCF element reference is invalid')
        return Reference(index=i)

    def scalar(self, kind):
        if kind == 1:
            return self.reference()
        if kind in (2, 7):
            return self.number('i')[0]
        if kind == 3:
            value = self.number('f')[0]
        elif kind == 4:
            value = self.number('B')[0]
            if value > 1:
                raise ValueError('PCF bool is neither zero nor one')
            return bool(value)
        elif kind == 5:
            return self.symbol()
        elif kind == 6:
            return self.take(self.integer()).tobytes()
        elif kind == 8:
            return self.number('4B')
        elif kind in (9, 10, 11, 12, 13, 14):
            value = self.number('f' * {9: 2, 10: 3, 11: 4, 12: 3, 13: 4, 14: 16}[kind])
        else:
            raise ValueError('Unsupported PCF attribute type ' + str(kind))
        numbers = value if isinstance(value, tuple) else (value,)
        if not all(math.isfinite(x) for x in numbers):
            raise ValueError('Nonfinite PCF value')
        return value


def _elements(data):
    """The reader behind the element table, and the elements without their attributes."""
    r = Reader(data)
    header = b'<!-- dmx encoding binary 5 format pcf 2 -->\n\0'
    if not data:
        raise ValueError('The file is empty')
    if not r.raw.startswith(header):
        found = re.match(rb'<!-- dmx encoding (\w+ \d+) format (\w+ \d+) -->', r.raw)
        raise ValueError(
            'This file is DMX %s, format %s. RUT reads binary 5, format pcf 2' % tuple(x.decode() for x in found.groups())
            if found
            else 'This is not a PCF: it has no DMX header'
        )
    r.take(len(header))
    r.strings = [r.string() for _ in range(r.integer())]
    r.elements = r.integer(28)
    if not r.elements:
        raise ValueError('PCF document has no root element')
    elements = []
    ids = set()
    for i in range(r.elements):
        kind, name = r.symbol(), r.symbol()
        identity = str(uuid.UUID(bytes_le=r.take(16).tobytes()))
        if identity in ids:
            raise ValueError('Duplicate PCF element identity')
        ids.add(identity)
        elements.append(Element(kind, name, identity, {}))
    return r, elements


def system_names(data):
    """The names of the particle systems of a file. The attributes, nearly all of the file, are not read."""
    return {e.name for e in _elements(data)[1] if e.type == 'DmeParticleSystemDefinition'}


def loads(data):
    r, elements = _elements(data)
    for element in elements:
        for i in range(r.integer(6)):
            name = r.symbol()
            kind = r.number('B')[0]
            if name in element.attributes:
                raise ValueError('Duplicate PCF attribute')
            if 15 <= kind <= 28:
                count = r.integer()
                if kind == 19:
                    # String arrays are literal strings in this encoding.
                    value = [r.string() for _ in range(count)]
                else:
                    value = [r.scalar(kind - 14) for _ in range(count)]
            else:
                value = r.scalar(kind)
            element.attributes[name] = (kind, value)
    if r.pos != len(r.data):
        raise ValueError('Unclaimed bytes after PCF document')
    return Document(elements)


def load(path):
    path = Path(path)
    return loads(path.read_bytes())
