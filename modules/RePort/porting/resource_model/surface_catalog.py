"""Original bounded reader for explicit target RSON surface identities.

Only metadata is returned. Catalog text remains in its original filesystem.
"""

import hashlib
import math
from pathlib import Path
import re

from .collision import CollisionModel
from .input_files import read_input
from .concurrency import memory_byte_budget
import sys


class SurfaceCatalogError(ValueError):
    pass


# Input is bounded by measured memory; tokens and token text cannot exceed the bytes read.
MAX_BYTES = memory_byte_budget()
MAX_TOKENS = MAX_BYTES
MAX_TOKEN_CHARS = MAX_BYTES
# The block parser recurses once per nesting level: stay inside the interpreter's stack.
MAX_DEPTH = sys.getrecursionlimit() // 4


def _tokens(text, budget):
    out = []
    i = 0
    while i < len(text):
        c = text[i]
        if c.isspace():
            i += 1
            continue
        if text.startswith('//', i):
            end = text.find('\n', i + 2)
            i = len(text) if end < 0 else end + 1
            continue
        if text.startswith('/*', i):
            end = text.find('*/', i + 2)
            if end < 0:
                raise SurfaceCatalogError('Unterminated catalog block comment')
            i = end + 2
            continue
        if c in '{}:,[]':
            out.append((c, c))
            i += 1
        elif c == '"':
            i += 1
            value = []
            while i < len(text) and text[i] != '"':
                c = text[i]
                i += 1
                if c == '\\':
                    if i == len(text):
                        raise SurfaceCatalogError('Unterminated catalog escape')
                    c = text[i]
                    i += 1
                    if c not in ('"', '\\', 'n', 'r', 't'):
                        raise SurfaceCatalogError('Unsupported catalog quoted escape')
                    c = {'n': '\n', 'r': '\r', 't': '\t'}.get(c, c)
                value.append(c)
                if len(value) > MAX_TOKEN_CHARS:
                    raise SurfaceCatalogError('Catalog quoted token exceeds its character limit')
            if i == len(text):
                raise SurfaceCatalogError('Unterminated catalog quoted string')
            i += 1
            out.append(('string', ''.join(value)))
        else:
            start = i
            while i < len(text) and not text[i].isspace() and text[i] not in '{}:,[]"':
                if text.startswith('//', i) or text.startswith('/*', i):
                    break
                i += 1
            if i == start:
                raise SurfaceCatalogError('Invalid catalog token')
            if i - start > MAX_TOKEN_CHARS:
                raise SurfaceCatalogError('Catalog token exceeds its character limit')
            out.append(('word', text[start:i]))
        budget[0] -= 1
        if budget[0] < 0:
            raise SurfaceCatalogError('Surface catalog aggregate token limit exceeded')
    return out


def _document(text, budget):
    tokens = _tokens(text, budget)
    at = 0

    def pairs(depth, closing=False):
        nonlocal at
        if depth > MAX_DEPTH:
            raise SurfaceCatalogError('Surface catalog nesting depth limit exceeded')
        rows = []
        while at < len(tokens):
            kind, key = tokens[at]
            if kind == '}':
                if not closing:
                    raise SurfaceCatalogError('Unexpected catalog closing brace')
                at += 1
                return rows
            if kind == ',':
                at += 1
                continue
            if kind not in ('word', 'string'):
                raise SurfaceCatalogError('Expected a catalog key')
            at += 1
            if at < len(tokens) and tokens[at][0] == ':':
                at += 1
            if at == len(tokens):
                raise SurfaceCatalogError('Catalog key has no value')
            token = tokens[at]
            at += 1
            if token[0] == '{':
                value = pairs(depth + 1, True)
            elif token[0] in ('word', 'string'):
                value = token
            else:
                raise SurfaceCatalogError('Catalog value must be a scalar or bounded object')
            rows.append((key, value))
        if closing:
            raise SurfaceCatalogError('Unterminated catalog object')
        return rows

    if tokens and tokens[0][0] == '{':
        at = 1
        rows = pairs(1, True)
    else:
        rows = pairs(0)
    if at != len(tokens):
        raise SurfaceCatalogError('Trailing catalog data after root object')
    return rows


def _explicit_id(value):
    if (
        not isinstance(value, tuple)
        or value[0] != 'word'
        or not re.fullmatch(r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?', value[1])
    ):
        raise SurfaceCatalogError('Surface id must be an explicit unquoted integral number')
    number = float(value[1])
    if not math.isfinite(number) or not number.is_integer() or not 0 <= number <= 255:
        raise SurfaceCatalogError('Surface id must be an integer in0..255')
    return int(number)


def load_surface_catalog(manifest, *, engine_profile='apex-s3'):
    """Read one supplied manifest and its ordered, root-contained RSON files."""
    if engine_profile not in ('apex-s3', 'titanfall2'):
        raise SurfaceCatalogError('Select explicit apex-s3 or titanfall2 surface engine profile')
    manifest = Path(manifest).resolve()
    target_root = manifest.parent.parent.resolve()
    inputs = []
    remaining = MAX_BYTES
    tokens = [MAX_TOKENS]

    def read(path):
        nonlocal remaining
        data = read_input(path, maximum=remaining)
        remaining -= len(data)
        if b'\0' in data:
            raise SurfaceCatalogError('Catalog control files must not contain NUL bytes')
        try:
            text = data.decode('utf-8-sig')
        except UnicodeError as exc:
            raise SurfaceCatalogError('Catalog control files require UTF-8 text') from exc
        inputs.append({'path': str(path), 'sha256': hashlib.sha256(data).hexdigest(), 'size': len(data)})
        return _document(text, tokens)

    declarations = read(manifest)
    if (
        len(declarations) == 1
        and declarations[0][0].casefold() == 'surfaceproperties_manifest'
        and isinstance(declarations[0][1], list)
    ):
        declarations = declarations[0][1]
    if not declarations:
        raise SurfaceCatalogError('Surface manifest requires file declarations')
    files = []
    seen = set()
    for key, value in declarations:
        if key.casefold() != 'file' or not isinstance(value, tuple):
            raise SurfaceCatalogError('Surface manifest admits only scalar file declarations')
        name = value[1].replace('\\', '/')
        parts = name.split('/')
        if (
            not name
            or ':' in name
            or any(p in ('', '.', '..') for p in parts)
            or any(ord(c) < 32 for c in name)
            or not name.casefold().endswith(('.rson', '.txt') if engine_profile == 'titanfall2' else ('.rson',))
        ):
            raise SurfaceCatalogError('Catalog files must use relative traversal-free engine-supported paths')
        path = target_root.joinpath(*parts).resolve()
        if target_root not in path.parents:
            raise SurfaceCatalogError('Catalog file escapes the manifest target root')
        identity = str(path).casefold()
        if identity in seen:
            raise SurfaceCatalogError('Duplicate catalog file in surface manifest')
        seen.add(identity)
        files.append(path)
    surfaces = {}
    ids = {}
    origins = {}
    overrides = []
    definitions = {}
    history = []

    def definition(rows):
        return [
            {
                'key': key,
                'value': (
                    {'type': 'object', 'properties': definition(value)}
                    if isinstance(value, list)
                    else {'type': value[0], 'text': value[1]}
                ),
            }
            for key, value in rows
        ]

    for path in files:
        names = set()
        for name, properties in read(path):
            if not name or any(ord(c) < 32 for c in name) or not isinstance(properties, list):
                raise SurfaceCatalogError('Every catalog surface requires a named object')
            if name in names:
                raise SurfaceCatalogError('Duplicate surface name within one catalog file: ' + name)
            names.add(name)
            values = [value for key, value in properties if key.casefold() == 'id']
            if engine_profile == 'apex-s3' and len(values) != 1:
                raise SurfaceCatalogError('Surface requires exactly one explicit id: ' + name)
            identity = _explicit_id(values[0]) if engine_profile == 'apex-s3' else None
            if identity is not None and identity in ids and ids[identity] != name:
                raise SurfaceCatalogError(
                    f'Surface id {identity} is assigned to different names: {ids[identity]} and {name}'
                )
            if name in surfaces and surfaces[name] != identity:
                raise SurfaceCatalogError('Surface override changes its explicit id: ' + name)
            if name in definitions:
                overrides.append({'name': name, 'id': identity, 'path': str(path), 'previous_path': origins[name]})
            if identity is not None:
                ids[identity] = name
                surfaces[name] = identity
            origins[name] = str(path)
            definitions[name] = definition(properties)
            history.append({'name': name, 'source_path': str(path), 'properties': definitions[name]})
    if not definitions:
        raise SurfaceCatalogError('Surface manifest contains no surface definitions')
    if len(definitions) > 4096:
        raise SurfaceCatalogError('Surface definition count exceeds 4096')
    profile = (
        'apex-s3-explicit-rson-surface-ids'
        if engine_profile == 'apex-s3'
        else 'titanfall2-keyvalues-surface-definitions-unresolved-ids'
    )
    return {
        'schema': 1,
        'profile': profile,
        'engine_profile': engine_profile,
        'id_policy': 'explicit' if engine_profile == 'apex-s3' else 'unresolved',
        'manifest': str(manifest),
        'target_root': str(target_root),
        'surfaces': surfaces,
        'inputs': inputs,
        'overrides': overrides,
        'name_matching': 'exact-case',
        'material_definitions': definitions,
        'definition_sources': dict(origins),
        'definition_history': history,
        'surface_order': list(definitions),
        'runtime_validation': 'not performed',
    }


def collision_mapping_from_catalog(collision, catalog, *, position_tolerance):
    """Select the explicit single-static convex policy using actual target IDs.

    Stock group/surface flags0 and default selector0/fallback-1 are a bounded
    conversion policy, not proof of runtime equivalence for arbitrary models.
    """
    if type(position_tolerance) not in (int, float) or not math.isfinite(position_tolerance) or position_tolerance < 0:
        raise SurfaceCatalogError('Collision position tolerance must be finite and nonnegative')
    if not isinstance(collision, CollisionModel) or len(collision.bindings) != 1 or not collision.sections:
        raise SurfaceCatalogError('Catalog collision policy requires one nonempty static convex binding group')
    binding = collision.bindings[0]
    expected = set(range(collision.static_count))
    indices = [section.source_index for section in collision.sections]
    if (
        binding.bone is not None
        or collision.static_count < 1
        or tuple(binding.section_indices) != tuple(range(collision.static_count))
        or len(indices) != len(set(indices))
        or set(indices) != expected
    ):
        raise SurfaceCatalogError(
            'Per-bone, ambiguous, missing or extra source collision categories require an explicit verified mapping'
        )
    if (
        not isinstance(catalog, dict)
        or catalog.get('profile') != 'apex-s3-explicit-rson-surface-ids'
        or not isinstance(catalog.get('surfaces'), dict)
    ):
        raise SurfaceCatalogError('Expected a parsed explicit target surface catalog')
    try:
        name = binding.surface.decode('utf8')
    except (UnicodeError, AttributeError) as exc:
        raise SurfaceCatalogError('Source collision surface name requires exact UTF-8 identity') from exc
    if not name or name not in catalog['surfaces']:
        raise SurfaceCatalogError(
            'Source collision surface is absent from the exact-case target catalog: ' + repr(name)
        )
    identity = catalog['surfaces'][name]
    if type(identity) is not int or not 0 <= identity < 128:
        raise SurfaceCatalogError(
            'Automatic collision mapping requires target id0..127; native high-id physical-property behavior requires explicit policy'
        )
    return {
        'profile': 'stock-type8-convex',
        'semantics': 'convex-volumes',
        'group_flags': 0,
        'position_tolerance': position_tolerance,
        'surfaces': {name: {'flags': 0, 'surface_id': identity}},
        'selectors': {'default': 0, 'trace_bit2': -1},
    }
