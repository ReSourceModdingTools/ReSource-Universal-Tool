"""Replay the supported prefix of a classic RUI callback as data.

The decoded instructions address inert buffers only. Resource lookup results
remain opaque and calls that require renderer or gameplay state end the trace.
"""

from bisect import bisect_left
from functools import lru_cache
import math
import operator
import re
import struct

_REGS = {name: (name, 8) for name in ('rax', 'rbx', 'rcx', 'rdx', 'rsi', 'rdi', 'rbp', 'rsp')}
_REGS.update({f'r{i}': (f'r{i}', 8) for i in range(8, 16)})
_REGS.update(
    {
        name.replace('r', 'e', 1) if len(name) == 3 and name[1].isalpha() else name + 'd': (name, 4)
        for name in tuple(_REGS)
    }
)
_REGS.update(
    {f'{name}{suffix}': ('r' + name + 'x', width) for name in 'abcd' for suffix, width in (('x', 2), ('l', 1))}
)
_REGS.update(
    {
        f'{name}{suffix}': ('r' + name, width)
        for name in ('si', 'di', 'sp', 'bp')
        for suffix, width in (('', 2), ('l', 1))
    }
)
_REGS.update(
    {f'r{index}{suffix}': (f'r{index}', width) for index in range(8, 16) for suffix, width in (('w', 2), ('b', 1))}
)
_OPERAND = re.compile(r'(?:(byte|word|dword|qword|xmmword) ptr )?\[([^\]]+)\]')
_TERM = re.compile(r'([+-])?\s*(?:([a-z][a-z0-9]*)(?:\*([1248]))?|(0x[0-9a-f]+|\d+))\s*')
_SIZES = {'byte': 1, 'word': 2, 'dword': 4, 'qword': 8, 'xmmword': 16}
_LINE = re.compile(r'^([0-9a-f]+):\s+([0-9a-f]+)\s+(\S+)(?:\s+(.*))?$')
_XMM = frozenset(f'xmm{index}' for index in range(16))
_FLOAT = struct.Struct('<f')
_F32X4 = struct.Struct('<4f')
_VEC = struct.Struct('<4I')
def _ieee_divide(a, b):
    """SSE division: a zero divisor yields a signed infinity or NaN instead of a fault."""
    try:
        return a / b
    except ZeroDivisionError:
        if a == 0 or math.isnan(a):
            return math.nan
        return math.copysign(math.inf, a) * math.copysign(1.0, b)


def _pack_floats(layout, values):
    """Pack float32 lanes; finite doubles beyond the float32 range round to infinity like SSE."""
    try:
        return layout.pack(*values)
    except OverflowError:
        return layout.pack(*(math.copysign(math.inf, v) if abs(v) > 3.4028235677973366e38 else v for v in values))


def _safe_power(base, exponent):
    try:
        return base**exponent if base >= 0 else math.nan
    except OverflowError:
        return math.inf


def _f32(value):
    """Round to float32 as an SSE scalar operation does."""
    try:
        return _FLOAT.unpack(_FLOAT.pack(value))[0]
    except OverflowError:
        return math.copysign(math.inf, value)


def _dot3(a, b):
    """Three-lane dot product in the engine's order: (x + y) + z, float32 throughout."""
    x, y, z = (_f32(p * q) for p, q in zip(a[:3], b[:3]))
    return _f32(_f32(x + y) + z)


def _cross3(a, b):
    return tuple(_f32(_f32(a[i] * b[j]) - _f32(a[j] * b[i])) for i, j in ((1, 2), (2, 0), (0, 1)))


def _project_to_plane(origin, right, down, eye, point):
    """Where the line of sight through a world point meets the widget plane, 0..1 across it.

    The game's handlers of plane topologies. A hit is
    scaled down so neither side passes 4096; a point beside or behind the eye gives its
    direction from the plane centre at that same length.
    """
    limit = 4096.0
    normal = _cross3(right, down)
    sight = [_f32(p - e) for p, e in zip(point, eye)]
    offset = [_f32(o - e) for o, e in zip(origin, eye)]
    along, height = _dot3(normal, sight), _dot3(normal, offset)
    square = _dot3(normal, normal)
    height *= math.copysign(1.0, along)
    hit = 0.0 < height and 0.0 < abs(along)
    if hit:
        t = _f32(_ieee_divide(height, abs(along)))
        flat = [_f32(_f32(t * d) - o) for d, o in zip(sight, offset)]
    else:
        flat = [
            _f32(_f32(p - o) - _f32(_f32(d + r) * 0.5)) for p, o, r, d in zip(point, origin, right, down)
        ]
    turned = [_f32(_ieee_divide(lane, square)) for lane in _cross3(flat, normal)]
    u, v = -_dot3(turned, down), _dot3(turned, right)
    if hit:
        # 4096 / 2^exponent of each side, formed on the float bits as the engine does.
        scale = 1.0
        for side in (u, v):
            exponent = int.from_bytes(_FLOAT.pack(side), 'little') & 0x7F800000
            step = _FLOAT.unpack((0x85000000 - exponent & _MASK32).to_bytes(4, 'little'))[0]
            scale = scale if scale < step else step
        return _f32(u * scale), _f32(v * scale)
    squares = _f32(u * u), _f32(v * v)
    if not any(1.1920928955078125e-07 < value for value in squares):
        return 0.0, limit
    inverse = _f32(1.0 / math.sqrt(_f32(squares[0] + squares[1])))
    return _f32(inverse * _f32(limit * u)), _f32(inverse * _f32(limit * v))


def _string_hash(text):
    """The engine's 64-bit string hash: case folded, backslash as slash."""
    encoded, mask, state = text.encode('utf-8').replace(b'\\', b'/'), (1 << 64) - 1, 0
    for offset in range(0, len(encoded) + 1, 4):
        word = int.from_bytes(encoded[offset : offset + 4], 'little') & 0xDFDFDFDF
        total = (0x633D5F1 * state + ((0xFB8C4D96501 * word & mask) >> 24)) & mask
        state = total ^ (total >> 61)
    return (total - 0xAE502812AA7333 * len(encoded)) & mask


def _unary(fn):
    def apply(value):
        try:
            return fn(value)
        except (ValueError, ZeroDivisionError):
            return math.nan if not value else math.copysign(math.inf, value)

    return apply


# rcp/rsqrt are table approximations in hardware (relative error under 1.5 * 2**-12); the exact value stands in.
_UNARY = {
    'sqrt': _unary(lambda x: math.sqrt(x) if x >= 0 else math.nan),
    'rcp': _unary(lambda x: 1.0 / x),
    'rsqrt': _unary(lambda x: 1.0 / math.sqrt(x) if x >= 0 else math.nan),
}
_ARITHMETIC = {
    'add': operator.add,
    'sub': operator.sub,
    'mul': operator.mul,
    'div': _ieee_divide,
    'min': lambda a, b: a if a < b else b,
    'max': lambda a, b: a if a > b else b,
}
_PACKED_COMPARE = {'cmpeqps': operator.eq, 'cmpneqps': operator.ne, 'cmpltps': operator.lt, 'cmpleps': operator.le}
_JUMP = {
    'je': lambda z, s, o, c, p: z,
    'jne': lambda z, s, o, c, p: not z,
    'jns': lambda z, s, o, c, p: not s,
    'js': lambda z, s, o, c, p: s,
    'jle': lambda z, s, o, c, p: z or s != o,
    'jl': lambda z, s, o, c, p: s != o,
    'jg': lambda z, s, o, c, p: not z and s == o,
    'jge': lambda z, s, o, c, p: s == o,
    'jbe': lambda z, s, o, c, p: c or z,
    'ja': lambda z, s, o, c, p: not (c or z),
    'jb': lambda z, s, o, c, p: c,
    'jae': lambda z, s, o, c, p: not c,
    'jp': lambda z, s, o, c, p: p,
    'jnp': lambda z, s, o, c, p: not p,
    'jmp': lambda *_: True,
}
_MASK32 = (1 << 32) - 1
_MASK64 = (1 << 64) - 1
_ACCUMULATOR = {32: ('eax', 'edx'), 64: ('rax', 'rdx')}
# printf conversion: flags/width/precision, optional MSVC length modifier, conversion letter.
_FORMAT_SPEC = re.compile(r'%(?:%|([-+ #0]*\d*(?:\.\d+)?)(hh|h|ll|l|L|I64|I32|j|z|t)?([a-zA-Z]))')
# Integer width per length modifier under the Windows x64 (LLP64) ABI.
_FORMAT_BITS = {'hh': 8, 'h': 16, 'll': 64, 'I64': 64, 'j': 64, 'z': 64, 't': 64}


def _signed(value, bits):
    sign = 1 << (bits - 1)
    return (value ^ sign) - sign


def _truncate_signed(value, bits):
    limit = 1 << (bits - 1)
    if not math.isfinite(value) or not -limit <= int(value) < limit:
        return limit
    return int(value) & ((1 << bits) - 1)


@lru_cache(maxsize=None)
def _operand(operand):
    """Parse a memory operand once; listings repeat the same operands every replay."""
    match = _OPERAND.fullmatch(operand)
    if not match:
        raise ValueError(f'Unsupported callback operand: {operand}')
    width, body = match.groups()
    registers, displacement, at = [], 0, 0
    while at < len(body):
        term = _TERM.match(body, at)
        if not term or (at and not term[1]):
            raise ValueError(f'Unsupported callback operand: {operand}')
        if term[2]:
            if term[1] == '-':
                raise ValueError(f'Unsupported callback operand: {operand}')
            registers.append((term[2], int(term[3] or 1)))
        else:
            displacement += int(term[4], 0) * (-1 if term[1] == '-' else 1)
        at = term.end()
    return tuple(registers), displacement, _SIZES.get(width)


def viewport_slot(arguments, defaults):
    """Only specialize a unique float2 slot using the native unset-size sentinel."""
    slots = [
        at
        for at, row in arguments.items()
        if row.get('kind') == 6
        and 0 <= at <= len(defaults) - 8
        and struct.unpack_from('<2f', defaults, at) == (-1.0, -1.0)
    ]
    return slots[0] if len(slots) == 1 else None


# v30 (TF|2) utility-table slot index to its v39 (S3) role slot index. S3 inserted
# localization, formatting, colour and trigonometric services; roles 0..6 kept
# their slots (plugins/rui_retail_bridge/rui_retail_bridge.cpp utilitySlots). v30 slot 2 reports
# an authored error and leaves the instance undrawn; slot 11 is the engine sine.
_V30_ROLE = (0, 1, 'error', 3, 4, 5, 6, 8, 9, 10, 12, 'sine', 14, 15, 16, 18, 19, 20, 21, 22, 23)
_API_BYTES = 0x400  # address span reserved for the utility table inside the replay
_NAN_VECTOR = int.from_bytes(struct.pack('<4f', math.nan, math.nan, math.nan, math.nan), 'little')


class _Replay:
    _STACK, _CONTEXT, _INSTANCE, _API, _DIMENSIONS = 0x10000, 0x30000, 0x40000, 0x60000, 0x70000
    _TEXTS = 0x79000000  # texts the engine services return, after 1 empty one
    _STRINGS = 0x500000000  # text of the string arguments, above every callback module's low half
    # A service whose effect the replay cannot represent ends the trace.
    _BOUNDARIES = ()

    def __init__(
        self,
        binary,
        instance,
        clock,
        previous=None,
        curves=None,
        reads=None,
        palette=None,
        callees=None,
        game_time=None,
        version=39,
        measures=None,
        canvas=None,
        screen=None,
        context=None,
        strings=None,
        language=None,
        colours=None,
    ):
        self.version = version
        self.colours = colours or ((1.0, 1.0, 1.0),)  # the game's palette rows, linear
        self.language = language  # localization key to text, or None when it has no plain text
        self.tail = False  # the running service was tail-jumped to
        # Text of the string arguments, where the instance points for each.
        self.strings = strings or b''
        self.canvas = canvas
        self.dead = False
        # Measured text and bounds fed back by the renderer: {'text': {job byte: 4 floats},
        # 'bounds': {'first,end': 4 floats}, 'nested': {job byte: ...}, 'nested_rendered':
        # {input offset: ...}}. Without them a measure stays symbolic.
        self.measures = measures or {}
        # The renderer found a widget for these inputs, so they hold a handle; the offset stands for it.
        for offset in map(int, self.measures.get('nested_rendered', {})):
            if 0 <= offset <= len(instance) - 4:
                struct.pack_into('<I', instance, offset, offset)
        self.provenance = {}
        self.symbolic = {}
        self.transform_calls = []
        self.transform_runs = []
        self.unmeasured = False
        self.error = None
        self.words = set()
        self.binary = binary
        self.instance = instance
        self.reads = reads
        self.palette = palette
        self.stack = bytearray(16384)
        self.context = bytearray(1024)
        self.dimensions = bytearray(1024 * _F32X4.size)
        # Callback context: wall clock at +0x90 (v39 as stored here; v30 counts microseconds,
        # in the engine), game time in seconds at +0x98, screen size in pixels at +0x48.
        struct.pack_into('<Qf', self.context, 0x90, clock // 1000 if version == 30 else clock, clock / 1e9)
        self.screen = screen
        if screen:
            struct.pack_into('<2f', self.context, 0x48, *screen)
            # World to screen pixels in 3 rows, then the eye in that space: the screen centre
            # and the focal length in pixels, negative (as TF|2 does).
            # A standalone widget has no camera, so the view stands 1 unit in front of
            # the world origin, looking along +X with the game's 70 degree 4:3 field of view;
            # a caller names a real camera through `context`.
            half = screen[0] / 2, screen[1] / 2
            eye = (-1.0, 0.0, 0.0)
            tangent = math.tan(math.radians(70.0) / 2) * (screen[0] / screen[1]) / (4 / 3)
            focal = -half[0] / tangent
            struct.pack_into('<4f', self.context, 0x00, 0.0, -1.0, 0.0, half[0] + eye[1])
            struct.pack_into('<4f', self.context, 0x10, 0.0, 0.0, -1.0, half[1] + eye[2])
            struct.pack_into('<4f', self.context, 0x20, 1.0, 0.0, 0.0, focal - eye[0])
            struct.pack_into('<3f', self.context, 0x30, *half, focal)
            struct.pack_into('<3f', self.context, 0x3C, *eye)
        # Game state the engine writes each frame. +0xA8 is "local player alive" in both
        # engines; a live HUD is previewed with the player alive unless the caller says otherwise.
        struct.pack_into('<I', self.context, 0xA8, 1)
        for offset, value in (context or {}).items():
            if 0 <= offset <= len(self.context) - 4:
                struct.pack_into('<f' if type(value) is float else '<I', self.context, offset, value)
        # Current game time, which callbacks compare with their GameTime arguments.
        if game_time is not None:
            struct.pack_into('<f', self.context, 0x98, game_time)
        self.callees = callees
        self.hidden = False
        self.way, self.forced = [], ()  # the conditional jumps of the run, and which way the first ones must go
        self.texts = {}
        self.text_handles = {}
        self.curves = curves or {}
        self.buffers = (
            (self._STACK, self.stack),
            (self._CONTEXT, self.context),
            (self._INSTANCE, instance),
            (self._DIMENSIONS, self.dimensions),
            (self._STRINGS, self.strings),
        )
        self.reg = dict(
            rsp=self._STACK + len(self.stack) // 2,
            rcx=self._API,
            rdx=self._CONTEXT,
            r8=self._CONTEXT,
            r9=self._INSTANCE,
        )
        self.flags = (False,) * 5
        self.scalars = set()
        self.geometry = set()
        self.handles = dict(previous.handles) if previous else {}
        self.images = dict(previous.images) if previous else {}
        # A reproducible seed for the native per-instance random stream.
        self.random_state = (1, 2, 3)
        self.next = 0

    def _memory(self, operand):
        registers, displacement, width = _operand(operand)
        address = displacement
        for name, scale in registers:
            if name == 'rip':
                address += self.next
            elif name in _REGS:
                address += self._read(name) * scale
            else:
                raise ValueError(f'Unsupported callback operand: {operand}')
        return address & ((1 << 64) - 1), width

    def _width(self, operand):
        if operand in _REGS:
            return _REGS[operand][1]
        if operand in _XMM:
            return 16
        width = self._memory(operand)[1]
        if width is None:
            raise ValueError(f'Callback operand has no size: {operand}')
        return width

    def _read(self, operand, count=None):
        if operand in _REGS or operand in _XMM:
            value = self.reg.get(_REGS.get(operand, (operand,))[0], 0)
            return value & ((1 << (8 * min(self._width(operand), count or 16))) - 1)
        if '[' not in operand:
            return int(operand, 0)
        address, size = self._memory(operand)
        size = count or size
        if size is None:
            raise ValueError(f'Callback memory read has no size: {operand}')
        if size == 8 and 0 <= address - self._API < _API_BYTES:
            return address
        for base, data in self.buffers:
            if 0 <= address - base <= len(data) - size:
                if data is self.instance and self.reads is not None:
                    self.reads.update(range(address - base, address - base + size, 4))
                return int.from_bytes(data[address - base : address - base + size], 'little')
        if address == self._TEXTS:
            return 0
        for start, text in self.text_handles.items():
            if start <= address <= start + len(data := text.encode()):
                return int.from_bytes(data[address - start : address - start + size], 'little')
        if '[rip' not in operand and not 0 <= address - self.binary.pe.image_base <= _MASK32:
            raise ValueError('Callback read is outside the replay buffers')
        offset = self.binary.offset(address - self.binary.pe.image_base, size)
        return int.from_bytes(self.binary.data[offset : offset + size], 'little')

    def _write(self, operand, value, count=None, scalar=False):
        size = count or self._width(operand)
        value &= (1 << (size * 8)) - 1
        if operand in _REGS or operand in _XMM:
            register = _REGS.get(operand, (operand,))[0]
            if operand in _REGS and size < 4:
                value |= self.reg.get(register, 0) & ~((1 << (size * 8)) - 1)
            self.reg[register] = value
            self.provenance.pop(register, None)
            return
        address, _ = self._memory(operand)
        self.provenance.pop(address, None)
        for base, data in self.buffers:
            start = address - base
            if 0 <= start <= len(data) - size:
                data[start : start + size] = value.to_bytes(size, 'little')
                if data is self.instance:
                    for at in range(start, start + size, 4):
                        self.images.pop(at, None)
                        self.texts.pop(at, None)
                        if scalar:
                            self.scalars.add(at)
                            self.words.discard(at)
                        else:
                            self.scalars.discard(at)
                            self.words.add(at)
                    if size == 8 and value in self.text_handles:
                        self.texts[start] = self.text_handles[value]
                    elif (
                        size == 8
                        and value >> 32
                        and (literal := self._binary_string(value)) is not None
                        and not (literal.startswith('#') and self._held_string(value) is not None)
                    ):
                        # A text output set to a literal of the callback module or to a string
                        # argument; an argument's localization token is resolved by the typed tracer.
                        self.texts[start] = literal
                    if size == 4 and value in self.handles:
                        self.images[start] = self.handles[value]
                        self.scalars.discard(start)
                elif data is self.dimensions:
                    if start % _F32X4.size or size != _F32X4.size:
                        raise ValueError('Partial write to an RUI dimensions record')
                    self.geometry.add(start)
                    self.symbolic.pop(start, None)
                return
        raise ValueError('Callback write is outside the replay buffers')

    def _integer(self, op, dst, src):
        size = self._width(dst)
        bits = size * 8
        left, right = self._read(dst, size), self._read(src, size) & ((1 << bits) - 1)
        if op not in ('cmp', 'test') and (left in self.handles or right in self.handles):
            # Comparing a handle with the invalid-image constant is ordinary; arithmetic is not.
            raise ValueError('Callback interprets an opaque image handle')
        if op == 'add':
            raw = left + right
        elif op in ('sub', 'cmp'):
            raw = left - right
        elif op == 'xor':
            raw = left ^ right
        elif op == 'or':
            raw = left | right
        else:
            raw = left & right
        value = raw & ((1 << bits) - 1)
        signed = (
            _signed(left, bits) + _signed(right, bits)
            if op == 'add'
            else _signed(left, bits) - _signed(right, bits) if op in ('sub', 'cmp') else _signed(value, bits)
        )
        self.flags = (
            value == 0,
            bool(value >> (bits - 1)),
            signed != _signed(value, bits),
            raw != value,
            (value & 255).bit_count() % 2 == 0,
        )
        if op not in ('cmp', 'test'):
            self._write(dst, value, size)

    def _sse(self, op, dst, src=None, *rest):
        if src is None:
            raise ValueError(f'Unsupported callback instruction: {op}')
        read = self._read
        write = self._write
        if op in ('movaps', 'movups', 'movdqa', 'movdqu', 'movss', 'movd', 'movq'):
            size = {'movss': 4, 'movd': 4, 'movq': 8}.get(op, 16)
            value = read(src, size)
            if op == 'movss' and src in _XMM and dst in _XMM:
                value |= read(dst) & ~_MASK32
                size = 16
            # A whole measure result keeps its origin through register and stack copies.
            origin = self.provenance.get(self._place(src)) if size == 16 and op != 'movss' else None
            write(dst, value, size, scalar=src in _XMM)
            if origin is not None:
                place = self._place(dst)
                if isinstance(place, int) and 0 <= place - self._DIMENSIONS < len(self.dimensions):
                    self.symbolic[place - self._DIMENSIONS] = origin
                elif place is not None:
                    self.provenance[place] = origin
        elif op in ('xorps', 'pxor', 'andps', 'andnps', 'orps'):
            left, right = read(dst, 16), read(src, 16)
            combine = {
                'xorps': operator.xor,
                'pxor': operator.xor,
                'andps': operator.and_,
                'andnps': lambda a, b: ~a & b,
                'orps': operator.or_,
            }
            write(dst, combine[op](left, right), 16)
        elif op in ('shufps', 'pshufd', 'unpcklps', 'unpckhps', 'movlhps', 'movhlps'):
            left = _VEC.unpack(read(dst, 16).to_bytes(16, 'little'))
            right = _VEC.unpack(read(src, 16).to_bytes(16, 'little'))
            if op.startswith('unpck'):
                start = 0 if op == 'unpcklps' else 2
                lanes = left[start], right[start], left[start + 1], right[start + 1]
            elif op == 'movlhps':
                lanes = left[:2] + right[:2]
            elif op == 'movhlps':
                lanes = right[2:] + left[2:]
            else:
                selector = int(rest[0], 0)
                lanes = [(left if op == 'shufps' and i < 2 else right)[(selector >> (2 * i)) & 3] for i in range(4)]
            write(dst, int.from_bytes(_VEC.pack(*lanes), 'little'), 16)
        elif op == 'cvtsi2ss':
            size = self._width(src)
            bits = int.from_bytes(_FLOAT.pack(_signed(read(src, size), size * 8)), 'little')
            write(dst, read(dst, 16) & ~_MASK32 | bits, 16)
        elif op in ('cvtdq2ps', 'cvttps2dq'):
            vector = read(src, 16).to_bytes(16, 'little')
            if op == 'cvtdq2ps':
                result = _F32X4.pack(*(_signed(lane, 32) for lane in _VEC.unpack(vector)))
            else:
                result = _VEC.pack(*(_truncate_signed(lane, 32) for lane in _F32X4.unpack(vector)))
            write(dst, int.from_bytes(result, 'little'), 16)
        elif op == 'cvtps2pd':
            lanes = _F32X4.unpack(read(src, 16 if src in _XMM else 8).to_bytes(16, 'little'))[:2]
            write(dst, int.from_bytes(struct.pack('<2d', *lanes), 'little'), 16)
        elif op == 'cvttss2si':
            lane = _FLOAT.unpack(read(src, 4).to_bytes(4, 'little'))[0]
            write(dst, _truncate_signed(lane, self._width(dst) * 8))
        elif op in _PACKED_COMPARE:
            left, right = (_F32X4.unpack(read(item, 16).to_bytes(16, 'little')) for item in (dst, src))
            predicate = _PACKED_COMPARE[op]
            result = _VEC.pack(*(_MASK32 if predicate(a, b) else 0 for a, b in zip(left, right)))
            write(dst, int.from_bytes(result, 'little'), 16)
        elif op == 'movmskps':
            lanes = _VEC.unpack(read(src, 16).to_bytes(16, 'little'))
            write(dst, sum((lane >> 31) << i for i, lane in enumerate(lanes)))
        elif op in ('comiss', 'ucomiss'):
            a, b = (_FLOAT.unpack(read(item, 4).to_bytes(4, 'little'))[0] for item in (dst, src))
            unordered = math.isnan(a) or math.isnan(b)
            self.flags = (unordered or a == b, False, False, unordered or a < b, unordered)
        elif op[-2:] in ('ss', 'ps') and op[:-2] in _UNARY:
            size = 4 if op.endswith('ss') else 16
            layout = _FLOAT if size == 4 else _F32X4
            lanes = layout.unpack(read(src, size).to_bytes(size, 'little'))
            vector = int.from_bytes(_pack_floats(layout, [_UNARY[op[:-2]](x) for x in lanes]), 'little')
            write(dst, vector | (read(dst, 16) & ~_MASK32 if size == 4 else 0), 16)
        elif op == 'cvtss2sd':
            lane = _FLOAT.unpack(read(src, 4).to_bytes(4, 'little'))[0]
            low = int.from_bytes(struct.pack('<d', lane), 'little')
            write(dst, read(dst, 16) & ~((1 << 64) - 1) | low, 16)
        elif op[-2:] in ('ss', 'ps') and op[:-2] in _ARITHMETIC:
            size = 4 if op.endswith('ss') else 16
            layout = _FLOAT if size == 4 else _F32X4
            left = layout.unpack(read(dst, size).to_bytes(size, 'little'))
            right = layout.unpack(read(src, size).to_bytes(size, 'little'))
            fn = _ARITHMETIC[op[:-2]]
            vector = int.from_bytes(_pack_floats(layout, [fn(a, b) for a, b in zip(left, right)]), 'little')
            write(dst, vector | (read(dst, 16) & ~_MASK32 if size == 4 else 0), 16)
        else:
            raise ValueError(f'Unsupported callback instruction: {op}')

    def _place(self, operand):
        """Where a 16-byte value lives: an XMM register name or a memory address."""
        if operand in _XMM:
            return operand
        if '[' in operand:
            return self._memory(operand)[0]
        return None

    def _service(self, slot, scalar_prefix=False):
        """Run one utility-table call. True ends the trace."""
        role = slot
        if self.version == 30:
            index = slot // 8
            role = _V30_ROLE[index] if slot % 8 == 0 and 0 <= index < len(_V30_ROLE) else None
            if isinstance(role, int):
                role *= 8
        if role is None:
            raise ValueError(f'Unsupported native RUI call at slot {slot:#x} in replay')
        for index in range(6):  # volatile under the Windows x64 ABI
            self.provenance.pop(f'xmm{index}', None)
        if role in self._BOUNDARIES or (scalar_prefix and role == 0x18):
            return True
        if role == 0:
            # Hides the instance for good: it is never evaluated again.
            self.hidden = self.dead = True
            return False
        argument = [_signed(self.reg.get(name, 0) & _MASK32, 32) for name in ('rdx', 'r8', 'r9')]
        if role in (0x08, 0x10):
            # Hide this frame (the engine fills both slots).
            self.hidden = True
        elif role == 'error':
            self.hidden = True
            self.error = self._binary_string(self.reg.get('rdx', 0)) or ''
        elif role == 'sine':
            phase = _FLOAT.unpack((self.reg.get('xmm0', 0) & _MASK32).to_bytes(4, 'little'))[0]
            # The phase is in turns (TF|2).
            value = math.sin(_f32(phase * _f32(2 * math.pi))) if math.isfinite(phase) else math.nan
            self.reg['xmm0'] = int.from_bytes(_FLOAT.pack(value), 'little')
        elif role in (0x30, 0x38):
            # Runs the transform program up to this end byte (+0x38: in pixel space); its
            # results stay in the renderer.
            self.transform_calls.append(argument[0])
            self.transform_runs.append([argument[0], int(role == 0x38)])
        elif role == 0x60:
            # sRGB to linear on a float4 passed by address; alpha is kept.
            lanes = _F32X4.unpack(self._read('xmmword ptr [rcx]', 16).to_bytes(16, 'little'))
            linear = [
                _f32(c * 0.0773994) if c <= 0.04045 else _f32(_safe_power(_f32(_f32(c + 0.055) * 0.9478673), 2.4))
                for c in lanes[:3]
            ]
            self.reg['xmm0'] = int.from_bytes(_pack_floats(_F32X4, (*linear, lanes[3])), 'little')
        elif role == 0x68:
            pass  # an empty stub in the engine
        elif role == 0x78:
            # World point on the widget surface: rows from the caller, the widget lying on the
            # screen plane in pixels (TF|2).
            if not self.screen or not all(self.screen):
                raise ValueError('RUI screen size is unknown to the replay')
            rows = [
                _F32X4.unpack(self._read(f'xmmword ptr [rdx + {at:#x}]', 16).to_bytes(16, 'little'))
                for at in (0x00, 0x10, 0x20)
            ]
            eye = struct.unpack('<3f', self._read('xmmword ptr [rdx + 0x30]', 16).to_bytes(16, 'little')[:12])
            world = _F32X4.unpack(self._read('xmmword ptr [r8]', 16).to_bytes(16, 'little'))
            point = [
                _f32(
                    _f32(_f32(row[2] * world[2]) + row[3])
                    + _f32(_f32(row[0] * world[0]) + _f32(row[1] * world[1]))
                )
                for row in rows
            ]
            width, height = (_f32(side) for side in self.screen)
            place = _project_to_plane((0.0, 0.0, 0.0), (width, 0.0, 0.0), (0.0, height, 0.0), eye, point)
            self.reg['xmm0'] = int.from_bytes(_pack_floats(_F32X4, (*place, 0.0, 0.0)), 'little')
        elif role == 0xC8:
            # String hash folded to 5 bits in the low word; the engine leaves the rest of rax
            # as the full hash had it.
            address = self.reg.get('rcx', 0)
            text = self._binary_string(address)
            if text is None:
                raise ValueError('The hashed RUI string is unknown to the replay')
            full = _string_hash(text)
            self.reg['rax'] = (full & ~0xFFFF) | ((full ^ (full >> 11)) & 0x1F)
        elif role == 0xD8:
            # Canvas to 1920 factor.
            if not self.canvas or not all(self.canvas):
                raise ValueError('RUI canvas size is unknown to the replay')
            width, height = (_f32(side) for side in self.canvas)
            ninth = _f32(height / 9.0)
            factor = _f32(1920.0 / _f32(ninth * 16.0)) if ninth < _f32(width / 16.0) else _f32(1920.0 / width)
            self.reg['xmm0'] = int.from_bytes(_FLOAT.pack(factor), 'little')
        elif role in (0x20, 0x28, 0x88, 0xC0):
            if role in (0x88, 0xC0):
                # Size of a nested widget: authored (+0x88, by job byte) or as last rendered (+0xC0, by
                # the handle, which __init__ sets to the input offset). Only the renderer holds the
                # nested instance, so without its measure the result stays symbolic.
                origin = ('nested_size' if role == 0x88 else 'nested_rendered', argument[0])
                fed = self.measures.get(origin[0].replace('_size', ''), {}).get(str(argument[0] & _MASK32))
            elif role == 0x20:
                origin = ('text_job', argument[0])
                fed = self.measures.get('text', {}).get(str(argument[0]))
            else:
                first, end = argument[:2]
                origin = ('bounds', (first, end, first if self.version == 30 else argument[2]))
                fed = self.measures.get('bounds', {}).get(f'{first},{end}')
            if fed is not None and len(fed) == 4 and all(type(x) in (int, float) and math.isfinite(x) for x in fed):
                self.reg['xmm0'] = int.from_bytes(_pack_floats(_F32X4, fed), 'little')
            else:
                # Stored whole it stays symbolic; used as a number it is unknown.
                self.reg['xmm0'] = _NAN_VECTOR
                self.unmeasured = True
            # The transform phase the measure follows: end byte of the last run, 0 before any.
            self.provenance['xmm0'] = (*origin, self.transform_calls[-1] if self.transform_calls else 0)
        elif role == 0x80:
            # Padding that centres a w x h box of the canvas aspect (TF|2).
            if not self.canvas or not all(self.canvas):
                raise ValueError('RUI canvas size is unknown to the replay')
            width, height = self.canvas
            w, h = (
                _FLOAT.unpack((self.reg.get(name, 0) & _MASK32).to_bytes(4, 'little'))[0] for name in ('xmm1', 'xmm2')
            )
            pad = (
                _f32(max(0.0, _f32(_f32(_ieee_divide(_f32(h * width), height)) - w)) * 0.5),
                _f32(max(0.0, _f32(_f32(_ieee_divide(_f32(w * height), width)) - h)) * 0.5),
            )
            self.reg['xmm0'] = int.from_bytes(_pack_floats(_F32X4, (*pad, 0.0, 0.0)), 'little')
        elif scalar_prefix and role == 0x90:
            # Preserve scalar-only viewport inference if packed replay fails.
            self.reg['rax'] = 0
        else:
            self._api_call(role)
        return False

    def _api_call(self, slot):
        if slot == 0x18:
            self.reg['rax'] = self._DIMENSIONS
        elif slot in (0xA0, 0xA8, 0xB0, 0xB8):  # curve sample by channel count
            row = self.curves.get(self.reg.get('rdx', 0) & _MASK32)
            sample = _FLOAT.unpack((self.reg.get('xmm2', 0) & _MASK32).to_bytes(4, 'little'))[0]
            if not row or not math.isfinite(sample):
                raise ValueError('Missing authored RUI curve for preview')
            # Engine solver, float32 throughout: at or before the first key and at or after the
            # last one the end value holds; of two keys with one time the earlier segment wins.
            keys = row['keys']
            times = [_f32(key['time']) for key in keys]
            sample = _f32(sample)
            if len(keys) == 1 or sample <= times[0]:
                first, last, fraction, width = keys[0], keys[min(1, len(keys) - 1)], 0.0, 0.0
            elif sample >= times[-1]:
                first, last, fraction, width = keys[-2], keys[-1], 1.0, 1.0
            else:
                index = bisect_left(times, sample)
                first, last = keys[index - 1], keys[index]
                width = _f32(times[index] - times[index - 1])
                fraction = _f32(_ieee_divide(_f32(sample - times[index - 1]), width))
            if row.get('interpolation') == 'Hermite':
                double, under = _f32(fraction + fraction), _f32(fraction - 1.0)
                under2, fraction2 = _f32(under * under), _f32(fraction * fraction)
                w0, w1 = _f32(_f32(double + 1.0) * under2), _f32(_f32(3.0 - double) * fraction2)
                w2, w3 = _f32(_f32(under2 * width) * fraction), _f32(_f32(fraction2 * width) * under)
                values = [
                    _f32(_f32(_f32(_f32(a * w0) + _f32(m * w2)) + _f32(b * w1)) + _f32(n * w3))
                    for a, b, m, n in zip(first['values'], last['values'], first['tangents'], last['tangents'])
                ]
            else:
                rest = _f32(1.0 - fraction)
                values = [
                    _f32(_f32(a * rest) + _f32(b * fraction)) for a, b in zip(first['values'], last['values'])
                ]
            lanes = (values[:4] + [0.0] * 4)[:4]
            self.reg['xmm0'] = int.from_bytes(_F32X4.pack(*lanes), 'little')
        elif slot == 0xD0:
            # Palette row base + offset, row 0 when out of range. Without the
            # game's table the only row is white, which leaves authored tint multipliers intact.
            if self.palette is not None:
                self.palette.add((self.reg.get('rdx', 0), self.reg.get('r8', 0)))
            row = sum(max(0, _signed(self.reg.get(name, 0) & _MASK32, 32)) for name in ('rdx', 'r8'))
            colour = self.colours[row if row < len(self.colours) else 0]
            self.reg['xmm0'] = int.from_bytes(_F32X4.pack(*colour, 1.0), 'little')
        elif slot == 0x70:
            # S3 v39 utility +0x70 updates three unsigned 32-bit lanes
            # and uses 23 bits from their sum as a float mantissa.
            lanes = []
            for state, multiplier, rotation in zip(
                self.random_state, (0x9DD9234B, 0x2E1D2995, 0x6D5E1711), (18, 16, 15)
            ):
                value = state * multiplier & _MASK32
                lanes.append(((value << rotation) | (value >> (32 - rotation))) & _MASK32)
            self.random_state = tuple(lanes)
            sample = ((sum(lanes) & _MASK32) >> 9) / (1 << 23)
            self.reg['xmm0'] = int.from_bytes(_FLOAT.pack(sample), 'little')
        elif slot == 0x90:
            name = self._binary_string(self.reg.get('rdx', 0))
            if not name:
                # The typed tracer tracks strings passed in from the game.
                self.reg['rax'] = 0
                return
            if len(name) > 512 or any(ord(char) < 32 for char in name):
                raise ValueError('Unrecognized image name in RUI callback')
            handle = next((known for known, held in self.handles.items() if held == name), None)
            if handle is None:
                handle = 0x78000000 + len(self.handles)
                self.handles[handle] = name
            self.reg['rax'] = handle
        elif slot in (0x40, 0x48, 0x50) and (
            text := self._format_text()
            if slot == 0x40
            else self._localized()
            if slot == 0x48
            else (self._text(self.reg.get('rdx', 0)) or '').upper() or None
        ) is not None:
            handle = next((known for known, held in self.text_handles.items() if held == text), None)
            if handle is None:
                # Where the text would lie in memory: callbacks also read its characters.
                handle = max((at + len(held.encode()) + 1 for at, held in self.text_handles.items()), default=self._TEXTS + 1)
                self.text_handles[handle] = text
            self.reg['rax'] = handle
        elif slot in (0x40, 0x48, 0x50, 0x58):
            # Localization, case and number formatting are resolved by the typed tracer. The engine
            # never returns null here, so callbacks read the text without a check.
            self.reg['rax'] = self._TEXTS
        else:
            raise ValueError(f'Unsupported native RUI call at slot {slot:#x} in replay')

    def _held_string(self, address):
        start = address - self._STRINGS
        if not 0 <= start < len(self.strings):
            return None
        return self.strings[start : self.strings.index(b'\0', start)].decode('utf-8', 'replace')

    def _binary_string(self, address):
        """Read a callback literal or string argument; other game values are not addresses here."""
        if (held := self._held_string(address)) is not None:
            return held
        if address < self.binary.pe.image_base:
            return None
        try:
            return self.binary.cstring(address - self.binary.pe.image_base)
        except ValueError:
            return None

    def _text(self, value):
        """Text a handle or pointer stands for, or None when only the game or the typed tracer knows it."""
        return self.text_handles.get(value) if value in self.text_handles else self._binary_string(value)

    def _more_arguments(self, count):
        """Arguments after rdx: r8, r9, then the caller's stack (one slot further after a tail jump)."""
        yield from (self.reg.get('r8', 0) & _MASK64, self.reg.get('r9', 0) & _MASK64)
        for index in range(count - 2):
            yield self._read(f'qword ptr [rsp + {0x20 + 8 * self.tail + 8 * index:#x}]')

    def _format_text(self):
        """Apply an authored printf format to numbers and texts."""
        pattern = self._text(self.reg.get('rdx', 0))
        if pattern is None or len(pattern) > 512:
            return None
        specs = [match for match in _FORMAT_SPEC.finditer(pattern) if match[3]]
        values = []
        for spec, raw in zip(specs, self._more_arguments(len(specs))):
            flags, length, kind = spec.groups()
            if any(int(width) > 512 for width in re.findall(r'\d+', flags)):
                return None
            if kind in 'fFeEgG':
                value = struct.unpack('<d', raw.to_bytes(8, 'little'))[0]
                if not math.isfinite(value) or abs(value) >= 1e18:
                    return None
            elif kind in 'diouxX':
                # C reads the vararg at the modifier's width; only d/i are signed.
                bits = _FORMAT_BITS.get(length, 32)
                value = raw & ((1 << bits) - 1)
                if kind in 'di':
                    value = _signed(value, bits)
            elif kind == 's':
                value = self._text(raw)
                if value is None:
                    return None
            else:
                return None
            values.append(value)
        if not values:
            return None
        # Python's % has no C length modifiers; rebuild each spec without it.
        return _FORMAT_SPEC.sub(
            lambda match: f'%{match[1]}{match[3]}' if match[3] else '%%', pattern
        ) % tuple(values)

    def _localized(self):
        """The language's text for a key with its %s1 to %s5 filled in; the renderer reads the other markup."""
        text = self._text(self.reg.get('rdx', 0))
        if text and text.startswith('#'):
            # A key with no plain text in this install stands for itself.
            text = (self.language(text) if self.language else None) or text
        if not text:
            return None
        parts = [self._text(value) for value in self._more_arguments(5)]
        return re.sub(
            r'%%|%s([1-5])', lambda match: (parts[int(match[1]) - 1] or '') if match[1] else '%', text
        )

    @staticmethod
    @lru_cache(maxsize=None)
    def _parse(listing):
        return {
            int(m[1], 16): (len(m[2]) // 2, m[3], (m[4] or '').split(', '))
            for line in listing.splitlines()
            if (m := _LINE.fullmatch(line.strip()))
        }

    def _enter(self, code, target):
        """Make a function reached by a direct branch available for replay."""
        if target not in code:
            if self.callees is None:
                raise ValueError('Direct callback call without native code')
            code.update(self._parse(self.callees(target)))
        return target

    def run(self, listing, *, scalar_prefix=False):
        code = dict(self._parse(listing))
        pc = min(code)
        depth = 0
        for _ in range(16384):
            if pc not in code:
                # Control reached code outside the listing: another fragment of this module.
                self._enter(code, pc)
            length, op, operands = code[pc]
            self.next = pc + length
            dst, *args = operands
            if op == 'call' and '[' not in dst and dst not in _REGS:
                self.reg['rsp'] -= 8
                self._write('qword ptr [rsp]', self.next)
                pc = self._enter(code, int(dst, 0))
                depth += 1
                continue
            if op == 'ret' and depth:
                pc = self._read('qword ptr [rsp]')
                self.reg['rsp'] += 8
                depth -= 1
                continue
            if op == 'ret':
                return
            if op in ('call', 'jmp') and (dst in _REGS or '[' in dst):
                # A utility-table service, called or tail-jumped to.
                address = self._read(dst) if dst in _REGS else self._memory(dst)[0]
                slot = address - self._API
                self.tail = op == 'jmp'
                if not 0 <= slot < _API_BYTES:
                    raise ValueError('Indirect callback branch leaves the utility table')
                if self._service(slot, scalar_prefix) or op == 'jmp':
                    if depth and op == 'jmp':
                        # The service returns to the caller of this helper.
                        pc = self._read('qword ptr [rsp]')
                        self.reg['rsp'] += 8
                        depth -= 1
                        continue
                    return
            elif op in _JUMP:
                taken = _JUMP[op](*self.flags)
                if op != 'jmp':
                    if len(self.way) < len(self.forced):
                        taken = self.forced[len(self.way)]
                    self.way.append((pc, taken))
                if taken:
                    pc = self._enter(code, int(dst, 0))
                    continue
            elif op in ('mov', 'lea', 'movabs'):
                self._write(dst, self._memory(args[0])[0] if op == 'lea' else self._read(args[0], self._width(dst)))
            elif op in ('movzx', 'movsx', 'movsxd'):
                width = self._width(args[0])
                value = self._read(args[0], width)
                self._write(dst, value if op == 'movzx' else _signed(value, width * 8))
            elif op in ('cmp', 'test', 'add', 'sub', 'xor', 'and', 'or'):
                self._integer(op, dst, args[0])
            elif op.startswith('cmov') and (condition := 'j' + op[4:]) in _JUMP:
                value = self._read(args[0], self._width(dst))
                if _JUMP[condition](*self.flags):
                    self._write(dst, value)
            elif op.startswith('set') and (condition := 'j' + op[3:]) in _JUMP:
                self._write(dst, int(_JUMP[condition](*self.flags)))
            elif op in ('shl', 'sal', 'shr', 'sar'):
                bits = self._width(dst) * 8
                count = (self._read(args[0], 1) if args else 1) & (63 if bits == 64 else 31)
                if count:
                    value = self._read(dst)
                    source = _signed(value, bits) if op == 'sar' else value
                    carry = (value >> (bits - count)) & 1 if op in ('shl', 'sal') else (source >> (count - 1)) & 1
                    result = (value << count if op in ('shl', 'sal') else source >> count) & ((1 << bits) - 1)
                    self.flags = (
                        result == 0,
                        bool(result >> (bits - 1)),
                        False,
                        bool(carry),
                        (result & 255).bit_count() % 2 == 0,
                    )
                    self._write(dst, result)
            elif op in ('inc', 'dec', 'neg', 'not'):
                bits = self._width(dst) * 8
                value = self._read(dst)
                if op == 'not':
                    self._write(dst, ~value)
                else:
                    step = {'inc': value + 1, 'dec': value - 1, 'neg': -value}[op]
                    result = step & ((1 << bits) - 1)
                    exact = {'inc': _signed(value, bits) + 1, 'dec': _signed(value, bits) - 1}.get(
                        op, -_signed(value, bits)
                    )
                    self.flags = (
                        result == 0,
                        bool(result >> (bits - 1)),
                        exact != _signed(result, bits),
                        bool(value) if op == 'neg' else self.flags[3],
                        (result & 255).bit_count() % 2 == 0,
                    )
                    self._write(dst, result)
            elif op == 'imul':
                bits = self._width(dst) * 8
                if not args:
                    exact = _signed(self._read(_ACCUMULATOR[bits][0]), bits) * _signed(self._read(dst), bits)
                    self._write(_ACCUMULATOR[bits][0], exact)
                    self._write(_ACCUMULATOR[bits][1], exact >> bits)
                else:
                    left = self._read(dst) if len(args) == 1 else self._read(args[0], bits // 8)
                    exact = _signed(left, bits) * _signed(self._read(args[-1], bits // 8) & ((1 << bits) - 1), bits)
                    self._write(dst, exact)
                overflow = exact != _signed(exact & ((1 << bits) - 1), bits)
                self.flags = (self.flags[0], self.flags[1], overflow, overflow, self.flags[4])
            elif op in ('idiv', 'div'):
                bits = self._width(dst) * 8
                low, high = _ACCUMULATOR[bits]
                dividend = self._read(high) << bits | self._read(low)
                divisor = self._read(dst)
                if op == 'idiv':
                    dividend, divisor = _signed(dividend, bits * 2), _signed(divisor, bits)
                if not divisor:
                    raise ArithmeticError('Callback divides by zero')
                quotient = abs(dividend) // abs(divisor) * (1 if (dividend < 0) == (divisor < 0) else -1)
                self._write(low, quotient)
                self._write(high, dividend - quotient * divisor)
            elif op in ('cdq', 'cqo', 'cdqe'):
                if op == 'cdqe':
                    self._write('rax', _signed(self._read('eax'), 32))
                else:
                    low, high = _ACCUMULATOR[32 if op == 'cdq' else 64]
                    self._write(high, -(self._read(low) >> (31 if op == 'cdq' else 63)))
            elif op == 'bt':
                bits = self._width(dst) * 8
                carry = bool(self._read(dst) >> (self._read(args[0], 1) % bits) & 1)
                self.flags = (*self.flags[:3], carry, self.flags[4])
            elif op == 'push':
                self.reg['rsp'] -= 8
                self._write('qword ptr [rsp]', self._read(dst))
            elif op == 'pop':
                self._write(dst, self._read('qword ptr [rsp]'))
                self.reg['rsp'] += 8
            elif op != 'nop':
                self._sse(op, dst, *args)
            pc = self.next
        raise ValueError('Native RUI callback replay exceeded its instruction budget')


def _held_strings(instance, strings):
    """Points each string argument at its text, as the game does, and returns those bytes."""
    held, places = bytearray(), {}
    for offset, text in (strings or {}).items():
        if 0 <= offset <= len(instance) - 8:
            if text not in places:
                places[text] = _Replay._STRINGS + len(held)
                held += text.encode('utf-8').replace(b'\0', b'') + b'\0'
            struct.pack_into('<Q', instance, offset, places[text])
    return bytes(held) + bytes(16)  # a callback may read past the end in one 16-byte load


def replay_parameters(
    listing,
    binary,
    defaults,
    instance_size,
    size_input=None,
    overrides=None,
    mapping_records=(),
    reads=None,
    palette=None,
    callees=None,
    game_time=None,
    state=None,
    version=39,
    canvas=None,
    screen=None,
    strings=None,
    language=None,
    colours=None,
):
    if not len(defaults) <= instance_size <= 65535:
        return {}, {}, {}
    data = bytearray(instance_size)
    data[: len(defaults)] = defaults
    if size_input:
        slot, viewport = size_input
        struct.pack_into('<2f', data, slot, *viewport)
    for offset, value in (overrides or {}).items():
        if 0 <= offset <= instance_size - len(value):
            data[offset : offset + len(value)] = value
    held = _held_strings(data, strings)
    surface = dict(canvas=canvas, screen=screen, strings=held, language=language, colours=colours)
    curves = {
        row['offset'] // 16: row
        for row in mapping_records
        if row.get('keys') and row.get('interpolation') in ('Linear', 'Hermite')
    }
    modes = (False, True) if size_input else (False,)
    for scalar_prefix in modes:
        candidate = bytearray(data)
        try:
            # The first pass initializes callback timers. The second samples
            # the steady state after wall-time transitions.
            initial = _Replay(
                binary,
                candidate,
                0,
                curves=curves,
                reads=reads,
                palette=palette,
                callees=callees,
                game_time=game_time,
                version=version,
                **surface,
            )
            initial.run(listing, scalar_prefix=scalar_prefix)
            replay = _Replay(
                binary,
                candidate,
                1_000_000_000,
                initial,
                curves,
                reads,
                palette,
                callees,
                game_time,
                version,
                **surface,
            )
            replay.run(listing, scalar_prefix=scalar_prefix)
        except (ValueError, KeyError, IndexError, struct.error, ArithmeticError):
            continue
        written = {
            at: _FLOAT.unpack_from(candidate, at)[0] for at in sorted(replay.scalars) if at + 4 <= len(candidate)
        }
        scalars = {at: value for at, value in written.items() if math.isfinite(value)}
        geometry, records = _dimension_records(replay)
        if state is not None:
            state.update(
                text=replay.texts,
                hidden=replay.hidden,
                dimensions=records,
                transform_calls=replay.transform_calls,
                transform_runs=replay.transform_runs,
            )
        return scalars, replay.images, geometry
    return {}, {}, {}


def shown_geometry(listing, binary, defaults, instance_size, mapping_records=(), callees=None, version=39, canvas=None, strings=None):
    """The dimension entries of a callback that hides the widget with these values, from a way through it that shows the widget.

    Each side of a conditional jump is tried once, the ones next to the hiding first, so the values stay those of the defaults as far as
    possible. {} when no way shows it."""
    data = bytes(defaults) + bytes(instance_size - len(defaults))
    curves = {row['offset'] // 16: row for row in mapping_records if row.get('keys') and row.get('interpolation') in ('Linear', 'Hermite')}
    seen, ways = set(), [()]
    while ways:
        candidate = bytearray(data)
        surface = dict(canvas=canvas, screen=canvas, strings=_held_strings(candidate, strings))
        replay = _Replay(binary, candidate, 1_000_000_000, curves=curves, callees=callees, version=version, **surface)
        replay.forced = ways.pop()
        try:
            replay.run(listing)
        except (ValueError, KeyError, IndexError, struct.error, ArithmeticError):
            replay.hidden = True
        geometry, _ = _dimension_records(replay)
        if geometry and not replay.hidden:
            return geometry
        seen.update(replay.way)
        taken = tuple(side for _, side in replay.way)
        for index, (jump, side) in enumerate(replay.way):
            if index >= len(replay.forced) and (jump, not side) not in seen:
                seen.add((jump, not side))
                ways.append((*taken[:index], not side))
    return {}


def frame_random(game_time, seed):
    """The per-instance random stream, seeded anew every frame (TF|2)."""
    full = (1 << 64) - 1
    k = (max(0, int(_f32(_f32(game_time) * 1000.0))) * 0x7A13F07499D0A92D + seed) & full
    low = k & _MASK32
    return (
        (((low << 20) & 0xF00000 | (k >> 43) & 0xFFFFF) + 0x2BD84418) & _MASK32,
        (((low << 8) & 0xF0000 | (k >> 12) & 0xFFFF) + 0x61CC1B32) & _MASK32,
        (((k >> 28) & 0x7FFF | (low << 11) & 0x78000) + 0x1CB794A6) & _MASK32,
    )


def _dimension_records(replay):
    """Dimension records a callback wrote: symbolic measures, sizes, and the raw floats."""
    geometry, records = {}, {}
    for at in sorted(replay.geometry):
        index = at // _F32X4.size
        origin = replay.symbolic.get(at)
        if origin:
            geometry[index] = {origin[0]: list(origin[1]) if origin[0] == 'bounds' else origin[1], 'at': origin[2]}
            continue
        raw = _F32X4.unpack_from(replay.dimensions, at)
        if not all(math.isfinite(x) for x in raw):
            continue
        records[index] = list(raw)
        if raw[0] == raw[1] and raw[2] == raw[3] and all(0 <= x for x in raw):
            geometry[index] = {'size': [raw[0], raw[2]]}
    return geometry, records


class Simulation:
    """One live RUI instance: its data persists and the callback runs once per frame, as in game."""

    _FAILURES = (ValueError, KeyError, IndexError, struct.error, ArithmeticError)

    def __init__(
        self,
        listing,
        binary,
        defaults,
        instance_size,
        size_input=None,
        overrides=None,
        mapping_records=(),
        callees=None,
        version=39,
        canvas=None,
        screen=None,
        seed=0,
        strings=None,
        language=None,
        colours=None,
    ):
        self.language = language
        self.colours = colours
        # canvas: the widget's design size; screen: the display in pixels; seed: the
        # instance's random seed (the game takes the time-stamp counter at creation).
        self.canvas, self.screen, self.seed = canvas, screen, seed
        # Context fields by byte offset (float or unsigned), written after the engine defaults.
        self.context = {}
        self.reads = None  # a set collects the instance bytes the callback reads
        if not len(defaults) <= instance_size <= 65535:
            raise ValueError('Invalid native RUI instance size')
        data = bytearray(instance_size)
        data[: len(defaults)] = defaults
        self.arguments_size = len(defaults)
        if size_input:
            slot, viewport = size_input
            struct.pack_into('<2f', data, slot, *viewport)
        for offset, value in (overrides or {}).items():
            if 0 <= offset <= instance_size - len(value):
                data[offset : offset + len(value)] = value
        self.strings = _held_strings(data, strings)
        self.initial = bytes(data)
        self.listing, self.binary, self.callees, self.version = listing, binary, callees, version
        self.modes = (False, True) if size_input else (False,)
        self.curves = {
            row['offset'] // 16: row
            for row in mapping_records
            if row.get('keys') and row.get('interpolation') in ('Linear', 'Hermite')
        }
        # Script sets on the live instance: ascending (game time, {offset: bytes}).
        self.changes = []
        self.snapshots, self.frames = {}, {}
        self._restore(None)

    def set_changes(self, changes):
        """Replace the scripted sets; frames simulated at or after the first difference are redone."""
        changes = sorted(changes, key=lambda change: change[0])
        same = 0
        while same < min(len(changes), len(self.changes)) and changes[same] == self.changes[same]:
            same += 1
        if same == len(changes) == len(self.changes):
            return
        differ = min(change[same][0] for change in (changes, self.changes) if same < len(change))
        self.changes = changes
        self.frames = {at: frame for at, frame in self.frames.items() if at < differ}
        self.snapshots = {at: state for at, state in self.snapshots.items() if at < differ}
        if self.time is not None and self.time >= differ:
            self._restore(max(self.snapshots) if self.snapshots else None)

    def _state(self):
        return (
            bytes(self.instance),
            self.dead,
            dict(self.handles),
            dict(self.images),
            dict(self.texts),
            dict(self.text_handles),
            frozenset(self.scalars),
            frozenset(self.words),
            self.mode,
            self.applied,
        )

    def _restore(self, time):
        if time is None:
            state = (self.initial, False, {}, {}, {}, {}, (), (), None, 0)
            self.snapshots, self.frames = {}, {}
        else:
            state = self.snapshots[time]
        self.instance = bytearray(state[0])
        self.dead = state[1]
        self.handles, self.images, self.texts, self.text_handles = (dict(item) for item in state[2:6])
        self.scalars, self.words, self.mode, self.applied = set(state[6]), set(state[7]), state[8], state[9]
        self.time = time

    def resume(self, earlier):
        """Go on from another instance of the same RUI: its calculated state, with these arguments."""
        state = list(earlier._state())
        state[0] = self.initial[: self.arguments_size] + state[0][self.arguments_size :]
        state[-1] = 0
        self.snapshots, self.frames = {earlier.time: tuple(state)}, {}
        self._restore(earlier.time)

    def forget_past(self):
        """Keep only the newest frame's state, for an instance that never goes back in time."""
        self.frames = {}
        self.snapshots = {at: state for at, state in self.snapshots.items() if at == self.time}

    def _run(self, time, measures=None):
        """One callback invocation at a game time; a failed replay leaves the instance untouched."""
        while self.applied < len(self.changes) and self.changes[self.applied][0] <= time:
            for offset, value in self.changes[self.applied][1].items():
                if 0 <= offset <= len(self.instance) - len(value):
                    self.instance[offset : offset + len(value)] = value
            self.applied += 1
        for mode in self.modes if self.mode is None else (self.mode,):
            candidate = bytearray(self.instance)
            clock = max(0, int(round(time * 1e9)))
            replay = _Replay(
                self.binary,
                candidate,
                clock,
                curves=self.curves,
                callees=self.callees,
                game_time=time,
                version=self.version,
                measures=measures,
                canvas=self.canvas,
                screen=self.screen,
                context=self.context,
                strings=self.strings,
                language=self.language,
                colours=self.colours,
                reads=self.reads,
            )
            replay.handles, replay.images = dict(self.handles), dict(self.images)
            replay.texts, replay.text_handles = dict(self.texts), dict(self.text_handles)
            replay.scalars, replay.words = set(self.scalars), set(self.words)
            replay.random_state = frame_random(time, self.seed)
            try:
                replay.run(self.listing, scalar_prefix=mode)
            except self._FAILURES as error:
                self.failure = str(error)
                continue
            self.instance, self.mode, self.dead = candidate, mode, replay.dead
            self.handles, self.images = replay.handles, replay.images
            self.texts, self.text_handles = replay.texts, replay.text_handles
            self.scalars, self.words = replay.scalars, replay.words
            return replay
        return None

    def frame(self, time, step=None, measures=None):
        """The instance as the game shows it at `time`, simulating every frame since the last one."""
        if not measures and time in self.frames:
            return self.frames[time]
        if self.time is not None and time <= self.time:
            earlier = [at for at in self.snapshots if at < time]
            self._restore(max(earlier) if earlier else None)
        if self.time is not None and step and step > 0:
            start = self.time
            for index in range(1, int(math.floor((time - start) / step - 1e-6)) + 1):
                self._run(start + index * step)
        if self.dead:
            # Hidden for good: the engine no longer evaluates the instance.
            self.time = time
            return {'time': time, 'evaluated': True, 'hidden': True}
        replay = self._run(time, measures)
        result = {'time': time, 'evaluated': replay is not None}
        if replay is None:
            result['error'] = getattr(self, 'failure', '')
            return result
        size = len(self.instance)
        values = {at: _FLOAT.unpack_from(self.instance, at)[0] for at in sorted(self.scalars) if at + 4 <= size}
        text_words = {at + part for at in self.texts for part in (0, 4)}
        geometry, records = _dimension_records(replay)
        result.update(
            hidden=replay.hidden,
            scalars={at: value for at, value in values.items() if math.isfinite(value)},
            words={
                at: int.from_bytes(self.instance[at : at + 4], 'little')
                for at in sorted(self.words)
                if at + 4 <= size and at not in self.images and at not in text_words
            },
            images=dict(self.images),
            text=dict(self.texts),
            geometry=geometry,
            dimensions=records,
            transform_calls=list(replay.transform_calls),
            transform_runs=list(replay.transform_runs),
        )
        if replay.error is not None:
            result['error'] = replay.error
        if replay.unmeasured and any(math.isnan(value) for value in values.values()):
            result['approximate'] = ['measure']
        self.time = time
        self.snapshots[time] = self._state()
        if not measures:
            self.frames[time] = result
        return result
