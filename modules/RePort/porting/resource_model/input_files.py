"""Bounded inert file/control reads; never evaluate control-file contents."""

import json
from pathlib import Path
from .binary import FormatError
from .concurrency import INT32_FORMAT_MAX, memory_byte_budget


def read_input(path, maximum=None):
    """The whole file. Without a limit of the caller: what the formats can address and what memory has room for."""
    path = Path(path)
    if maximum is None:
        maximum = memory_byte_budget(INT32_FORMAT_MAX)
    size = path.stat().st_size if path.is_file() else maximum + 1
    if size > maximum:
        raise FormatError('Input is missing, not a regular file, or exceeds its byte limit: ' + str(path))
    with path.open('rb') as stream:
        result = stream.read(size + 1)
    if len(result) != size:
        raise FormatError('Input size changed while being read')
    return result


def decode_control(data):
    if not isinstance(data, (bytes, bytearray)) or len(data) > 16 * 1024**2:
        raise FormatError('JSON control data must be a bounded byte buffer')

    def pairs(items):
        result = {}
        if len(items) > 100000:
            raise FormatError('JSON control object has too many entries')
        for key, value in items:
            if key in result:
                raise FormatError('Duplicate JSON control key: ' + key)
            result[key] = value
        return result

    def constant(value):
        raise FormatError('Nonfinite JSON control value: ' + value)

    try:
        result = json.loads(data.decode('utf-8-sig'), object_pairs_hook=pairs, parse_constant=constant)
    except (UnicodeError, RecursionError) as error:
        raise FormatError('Invalid encoding or excessive JSON nesting') from error
    if not isinstance(result, dict):
        raise FormatError('JSON control file must contain an object')
    return result


def read_control(path):
    return decode_control(read_input(path, 16 * 1024**2))
