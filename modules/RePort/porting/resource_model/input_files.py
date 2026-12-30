"""Inert file/control reads; never evaluate control-file contents."""

import json
from pathlib import Path
from .binary import FormatError


def read_input(path, maximum=None):
    """The whole file. maximum: the size the file is known to have, or the largest its format can hold."""
    path = Path(path)
    if not path.is_file():
        raise FormatError('Input is missing or not a regular file: ' + str(path))
    size = path.stat().st_size
    if maximum is not None and size > maximum:
        raise FormatError(f'Input has {size} bytes, more than the {maximum} expected: {path}')
    with path.open('rb') as stream:
        result = stream.read(size + 1)
    if len(result) != size:
        raise FormatError('Input size changed while being read')
    return result


def decode_control(data):
    if not isinstance(data, (bytes, bytearray)):
        raise FormatError('JSON control data must be a byte buffer')

    def pairs(items):
        result = {}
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
    return decode_control(read_input(path))
