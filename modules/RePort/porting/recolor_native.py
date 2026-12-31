"""The heavy steps of texture_recolor on every texel, done by the native host (modules/RePort/recolor_kernels.cpp).

The host makes exactly what the Python code makes. 1 host stays open per process and answers requests over its pipes.
Every function gives None when there is no host with this command or it cannot do the request: then the Python code,
which stays the reference and tells what is wrong with a request, does the work.
"""

from __future__ import annotations

from array import array
import atexit
from itertools import chain
import os
from pathlib import Path
import struct
import subprocess
import threading

import rut_job_log

DECODE_BC7, BLUR, PIECES, SHARES, SPREADS, APPLY, WRITE, DECODE_BC = range(1, 9)
OFF = 'RUT_RECOLOR_PYTHON'  # set: only the Python code, to compare with

_lock = threading.Lock()
_host, _missing = None, None  # the open host, and the program that turned out not to have the command


def _open():
    global _host
    if os.environ.get(OFF):
        return None
    if _host and _host.poll() is None:
        return _host
    from porting_core import host_executable

    program = Path(host_executable())
    if str(program) == _missing or not program.is_file():
        return None
    _host = subprocess.Popen(
        [str(program), 'texture', 'recolor-kernels'],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        bufsize=0,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    return _host


@atexit.register
def close():
    """End the host; it ends by itself when its input is closed."""
    global _host
    host, _host = _host, None
    if host:
        host.stdin.close()
        host.stdout.close()
        host.wait()


def _send(pipe, data):
    data = memoryview(data).cast('B')
    while data:
        data = data[pipe.write(data) :]


def _receive(pipe, into):
    into = memoryview(into).cast('B')
    while into:
        got = pipe.readinto(into)
        if not got:
            raise EOFError
        into = into[got:]


def _call(operation, name, numbers, *parts, codes):
    """The parts of the reply as arrays of the given types (None: bytes), or None."""
    global _host, _missing
    numbers = array('d', numbers)
    parts = [part if len(part) else b'' for part in (numbers, *parts)]
    with _lock:
        try:
            host = _open()
        except OSError:
            host = None
        if not host:
            return None
        with rut_job_log.timed('recolor step', name):
            try:
                sizes = [memoryview(part).nbytes for part in parts]
                _send(host.stdin, struct.pack(f'<2I{len(sizes)}Q', operation, len(sizes), *sizes))
                for part in parts:
                    if len(part):
                        _send(host.stdin, part)
                head = bytearray(8)
                _receive(host.stdout, head)
                failed, count = struct.unpack('<2I', head)
                sizes = array('Q', bytes(8 * count))
                _receive(host.stdout, sizes)
                reply = []
                for index, size in enumerate(sizes):
                    code = None if failed else codes[min(index, len(codes) - 1)]
                    item = bytearray(size) if code is None else array(code, [0]) * (size // array(code).itemsize)
                    if size:
                        _receive(host.stdout, item)
                    reply.append(item)
                return None if failed else reply
            except (OSError, EOFError):  # an older host without the command, or one that ended
                _missing, broken, _host = str(host.args[0]), host, None
                broken.kill()
                for pipe in broken.stdin, broken.stdout:
                    try:
                        pipe.close()
                    except OSError:
                        pass
                broken.wait()
                return None


# ---------------------------------------------------------------- requests


def decode_bc7(blocks, width, height):
    reply = _call(DECODE_BC7, 'decode', (width, height), blocks, codes='I')
    return reply and reply[0]


def decode_bc(blocks, width, height, kind):
    """BC1 to BC3 as port_vtf_atlas.decode_frame, without a program and files for each picture."""
    reply = _call(DECODE_BC, 'decode', (width, height, kind), blocks, codes='I')
    return reply and reply[0]


def blur(pixels, width, height, radius):
    if not isinstance(radius, int):
        return None
    reply = _call(BLUR, 'blur', (width, height, 1, radius), pixels, codes='I')
    return reply and reply[0]


def pieces(triangles, width, height):
    corners = array('d', chain.from_iterable(chain.from_iterable(triangles)))
    reply = _call(PIECES, 'pieces', (width, height), corners, codes='H')
    return reply and reply[0]


def write(before, after, width, height, blocks, thumbnail, offsets, data):
    """(the file with the new blocks, the level for the thumbnail, the mean color, changed texels)"""
    numbers = width, height, blocks, thumbnail, len(offsets), *offsets
    reply = _call(WRITE, 'encode', numbers, before, after, data, codes=('d', None, 'I'))
    if not reply:
        return None
    (count, w, h, *mean), made, level = reply
    return made, (level, int(w), int(h)) if len(level) else None, mean, int(count)


def _area(rule):
    yield bool(rule.get('all'))
    for key in 'at', 'boxes':
        rows = rule.get(key, ())
        yield len(rows)
        yield from chain.from_iterable(rows)
    shapes = rule.get('shapes', ())
    yield len(shapes)
    for shape in shapes:
        yield len(shape)
        yield from chain.from_iterable(shape)
    yield 'not' in rule
    if 'not' in rule:
        yield from _area(rule['not'])


def _range(rule, key, soft):
    yield key in rule
    if key in rule:
        low, high = rule[key]
        yield from (low, high, rule.get(key + '_soft', soft))


def _key(key):
    yield bool(key)
    if key:
        yield bool(key.get('except'))
        for name, soft in ('light', 4), ('chroma', 4), ('saturation', 0.1), ('hue', 12):
            yield from _range(key, name, soft)


class Mixes:
    """The mixes of parts as the host gives and takes them, and as the Python code reads them."""

    def __init__(self, ends, bits, weights):
        self.arrays = ends, bits, weights

    def __getitem__(self, index):
        ends, bits, weights = self.arrays
        if index >= len(ends):
            raise IndexError(index)
        some = slice(ends[index - 1] if index else 0, ends[index])
        return tuple(zip(bits[some], weights[some]))


def _mixes(mixes):
    if isinstance(mixes, Mixes):
        return mixes.arrays
    ends, bits, weights = array('I'), array('I'), array('d')
    for mix in mixes:
        for bit, weight in mix:
            bits.append(bit)
            weights.append(weight)
        ends.append(len(bits))
    return ends, bits, weights


def shares(parts, label, smooth, dull, soft, width, height):
    """(per texel the number of its mix of parts, the mixes)"""
    numbers = [width, height, *(dull or (0, 0, 0))[1:], *(soft or (0, 0, 0))[1:], len(parts)]
    for part in parts:
        numbers += [*_area(part), *_key(part.get('key')), *_range(part, 'gloss', 0.06)]
        # An empty key takes every reflection, like no key.
        numbers += _key(part.get('shine_key'))
    dull, soft = (values[0] if values else b'' for values in (dull, soft))
    reply = _call(SHARES, 'shares', numbers, label, smooth, dull, soft, codes=(None, 'I', 'I', 'd'))
    if not reply:
        return None
    taken, *mixes = reply
    result = array({1: 'B', 2: 'H', 4: 'I'}[len(taken) // (width * height)])
    result.frombytes(taken)
    return result, Mixes(*mixes)


class Measured:
    """The lightness levels and tones of a Spread."""

    def __init__(self, levels, tones):
        self.levels, self.tones = levels, tones


def spreads(pixels, shares, mixes, members, quantiles):
    """Per group of parts what a Spread holds for the texels that are mostly of that group, or None without any."""
    group = {bit: index for index, bits in enumerate(members) for bit in bits}
    numbers = [len(pixels), 1, len(quantiles), *quantiles, len(members), len(group), *(group[bit] for bit in range(len(group)))]
    reply = _call(SPREADS, 'spreads', numbers, pixels, shares, *_mixes(mixes), codes='d')
    if not reply:
        return None
    levels = len(quantiles)
    return [
        Measured(list(row[:levels]), [list(row[at : at + 3]) for at in range(levels, len(row), 3)]) if len(row) else None
        for row in reply
    ]


def swatch(places, quantiles):
    """(spread of the color, spread of the reflection or None) of places given as (rule, color, reflection or None,
    width, height), or None."""
    colors, shines = [], []
    for place, pixels, shine, width, height in places:
        part = {key: place[key] for key in ('all', 'at', 'boxes', 'shapes', 'not', 'key') if key in place}
        found = shares([part], array('H', bytes(2 * width * height)), pixels, None, None, width, height)
        if not found:
            return None
        colors.append((pixels, *found))
        if shine:
            shines.append((shine, *found))
    color, shine = _pooled(colors, quantiles), _pooled(shines, quantiles) if shines else (None,)
    return (color[0], shine[0]) if color and shine else None


def _pooled(rows, quantiles):
    """The spread of 1 part over several pictures."""
    if len(rows) == 1:
        return spreads(*rows[0], [{0}], quantiles)
    pixels, numbers, ends, bits, weights = array('I'), array('I'), array('I'), array('I'), array('d')
    for picture, taken, mixes in rows:
        first, held = len(ends), len(bits)
        more, own, part = _mixes(mixes)
        pixels += picture
        numbers += array('I', (first + v for v in taken))
        ends += array('I', (held + v for v in more))
        bits += own
        weights += part
    return spreads(pixels, numbers, Mixes(ends, bits, weights), [{0}], quantiles)


def _tones(tones):
    yield len(tones)
    yield from chain.from_iterable(tones)


def _move(move):
    yield bool(move)
    if move:
        yield from (move.tone_only, move.dirt, len(move.knots), *chain.from_iterable(move.knots), *_tones(move.source.tones))
        tones = getattr(move.target, 'tones', None)
        yield tones is None
        yield from (move.target.a, move.target.b, move.target.light) if tones is None else _tones(tones)


def apply(pixels, shares, mixes, moves):
    numbers = [len(pixels), 1, len(moves), *chain.from_iterable(map(_move, moves))]
    reply = _call(APPLY, 'colors', numbers, pixels, shares, *_mixes(mixes), codes='I')
    return reply and reply[0]
