"""Break pieces named by a model's PHY property text, for package dependencies and precache lists."""

import re
import struct

# The engine keeps the model name of a piece in 0x200 bytes, end byte included.
VALUE_BYTES = 0x200
MODEL_KEYS = ('model', 'ragdoll')
_TOKEN = re.compile(r'\s*(?://[^\r\n]*|"([^"\r\n]*)"|([{}])|([^\s{}"]+))')


def property_offset(data):
    """Where the property text starts in a loose Apex S3 PHY (header 20, id 1) or Valve PHY (header 16, id 0)."""
    if len(data) < 20:
        raise ValueError('PHY file is shorter than its header')
    header, identity, solids = struct.unpack_from('<3i', data)
    if (header, identity) == (20, 1):
        at = struct.unpack_from('<i', data, 16)[0]
    elif (header, identity) == (16, 0):
        at = header
        for _ in range(solids):
            if at + 4 > len(data):
                raise ValueError('PHY solid table leaves the file')
            size = struct.unpack_from('<i', data, at)[0]
            if size < 0:
                raise ValueError('PHY solid has a negative size')
            at += 4 + size
    else:
        raise ValueError(f'Unknown PHY header {header}, id {identity}')
    if not header <= at < len(data):
        raise ValueError('PHY property text offset leaves the file')
    return at


def property_text(data):
    return data[property_offset(data) :].split(b'\0', 1)[0].decode('latin-1')


def _tokens(text):
    """(value, is a brace, start, end) of each token; the span includes the quotes."""
    at, out = 0, []
    while at < len(text):
        match = _TOKEN.match(text, at)
        if not match:
            if text[at:].strip():
                raise ValueError('Malformed PHY property text')
            break
        at = match.end()
        if match[2]:
            out.append((match[2], True, match.start(2), match.end(2)))
        elif match[1] is not None or match[3] is not None:
            quoted = match[1] is not None
            start, end = match.span(1 if quoted else 3)
            out.append((match[1] if quoted else match[3], False, start - quoted, end + quoted))
    return out


def _blocks(text):
    """(name, [(key, value, value start, value end)]) of each block, in order."""
    tokens, at = _tokens(text), 0
    while at < len(tokens):
        name, brace = tokens[at][:2]
        if brace or at + 1 >= len(tokens) or tokens[at + 1][:2] != ('{', True):
            raise ValueError('PHY property text needs named blocks')
        at += 2
        rows = []
        while at < len(tokens) and tokens[at][:2] != ('}', True):
            if at + 1 >= len(tokens) or tokens[at][1] or tokens[at + 1][1]:
                raise ValueError(f'Malformed entry in PHY block {name}')
            value, _, start, end = tokens[at + 1]
            rows.append((tokens[at][0].casefold(), value, start, end))
            at += 2
        if at >= len(tokens):
            raise ValueError(f'Unterminated PHY block {name}')
        at += 1
        yield name.casefold(), rows


def ragdoll_joints(data):
    """How many joints hold the solids of a PHY together. Zero for a rigid body."""
    solids = struct.unpack_from('<i', data, 8)[0] if len(data) >= 12 else 0
    joints = sum(name == 'ragdollconstraint' for name, _ in _blocks(property_text(data)))
    return joints if solids > 1 else 0


def break_pieces(text):
    """One ordered key dictionary per break block; the last value of a key wins, as in the engine."""
    pieces = []
    for name, rows in _blocks(text):
        if name != 'break':
            continue
        fields = {}
        for key, value, _, _ in rows:
            if key in MODEL_KEYS:
                for other in MODEL_KEYS:
                    fields.pop(other, None)
            fields[key] = value
        pieces.append(fields)
    return pieces


def with_piece_models(data, route):
    """PHY bytes with route(path) in place of each used piece model path; every other byte stays."""
    at, text = property_offset(data), property_text(data)
    out, done = [], 0
    for name, rows in _blocks(text):
        named = [row for row in rows if row[0] in MODEL_KEYS] if name == 'break' else []
        for _, value, start, end in named[-1:]:
            if not value:
                continue
            new = route(value)
            if len(new.encode('latin-1')) >= VALUE_BYTES or any(c in new for c in '"\r\n\0'):
                raise ValueError(f'Break piece path does not fit in {VALUE_BYTES - 1} bytes of PHY text: {new}')
            out += text[done:start], f'"{new}"'
            done = end
    return data[:at] + ''.join((*out, text[done:])).encode('latin-1') + data[at + len(text) :]


def piece_models(data):
    """Model paths of all pieces, in order and without repeats."""
    models = [piece.get('model') or piece.get('ragdoll') for piece in break_pieces(property_text(data))]
    return list(dict.fromkeys(model.replace('\\', '/') for model in models if model))


def package_references(phy, find_model):
    """Models a packed model needs for its pieces, and warnings. The caller reports missing models.

    find_model(path) returns the loose file that would be packed for a piece model.
    """
    references, warnings = [], []
    for model in piece_models(phy.read_bytes()):
        references.append(model)
        source = find_model(model)
        if source.is_file() and not source.with_suffix('.phy').is_file():
            warnings.append(f'Break piece has no physics, so the engine removes it: {model}')
    return references, warnings
