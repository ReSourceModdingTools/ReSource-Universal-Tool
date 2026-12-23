"""Original safe implementation of ReSource's asset-name identifier contract.

The wire-format identifier is a 64-bit polynomial over normalized four-byte
words. Constants and normalization are format facts, not borrowed code.
"""

from .binary import FormatError

_MASK = (1 << 64) - 1
_WORD_FACTOR = 0xFB8C4D96501
_STATE_FACTOR = 0x633D5F1
_LENGTH_FACTOR = 0xAE502812AA7333


def asset_guid(name):
    if not isinstance(name, str) or not name or len(name) > 4096 or '\0' in name:
        raise FormatError('Asset name must be a nonempty bounded NUL-free string')
    try:
        source = name.encode('ascii')
    except UnicodeEncodeError as error:
        raise FormatError('Native asset names require ASCII') from error
    # Slash normalization precedes the native byte-level case fold. This fold
    # intentionally affects punctuation/digits too; str.upper is not equivalent.
    normalized = bytes((47 if value == 92 else value) & 0xDF for value in source)
    words, tail = divmod(len(normalized), 4)
    state = 0
    for index in range(words):
        word = int.from_bytes(normalized[index * 4 : index * 4 + 4], 'little')
        contribution = ((word * _WORD_FACTOR) & _MASK) >> 24
        combined = (state * _STATE_FACTOR + contribution) & _MASK
        state = combined ^ (combined >> 61)
    remainder = int.from_bytes(normalized[words * 4 :], 'little') if tail else 0
    return (state * _STATE_FACTOR + (((remainder * _WORD_FACTOR) & _MASK) >> 24) - len(source) * _LENGTH_FACTOR) & _MASK


def material_guid(path):
    route = path.replace('\\', '/').strip('/')
    if route.startswith('material/'):
        route = route[len('material/') :]
    if route.endswith('.rpak'):
        route = route[:-5]
    return asset_guid('material/' + route + '.rpak')
