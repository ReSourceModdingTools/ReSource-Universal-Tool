"""S3 fixed-width animation-event effect references and native edit receipts.

Only the first effect-name argument in the two verified particle event kinds is
rewritten. Audio, attachment names, timing, animation bytes and relative offsets
remain unchanged. Unsupported/missing effect definitions remain reported.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import tempfile

EVENTS = {'AE_CL_CREATE_PARTICLE_EFFECT', 'AE_CL_STOP_PARTICLE_EFFECT'}
TOKEN = re.compile(r'^(\s*)("?)([A-Za-z0-9_./\\-]+)("?)(?=\s|$)')
NAME = re.compile(r'[A-Za-z0-9_./-]{1,255}')


def _name(value):
    if not isinstance(value, str):
        raise ValueError('Effect name must be a string')
    value = value.replace('\\', '/')
    if not NAME.fullmatch(value) or value.startswith('/') or any(p in ('', '.', '..') for p in value.split('/')):
        raise ValueError('Unsafe or overlong effect name')
    return value


def native_aliases(compiled, native):
    """Use a native reader export to undo custom namespaces and reuse S3 assets.

    Matching is exact apart from case. Missing or ambiguous identities fail
    before editing any model; fuzzy names and guessed operator substitutions
    are deliberately excluded. Native behavior may differ from the R2 source.
    """
    if any(d.get('schema') != 'resource-efct-pack-v1' for d in (compiled, native)):
        raise ValueError('Compiled and native EFCT manifests are required')
    if not native.get('effects'):
        raise ValueError('The native EFCT manifest has no effects')
    names = {}
    aliases = {}
    for effect in native['effects']:
        name = _name(effect['name'])
        key = name.casefold()
        if key in names:
            raise ValueError('Ambiguous native effect name')
        if not effect.get('elements'):
            raise ValueError('Native effect has no validated elements')
        names[key] = name
        aliases[name] = name
    for effect in compiled['effects']:
        source = _name(effect['sourceName'])
        target = names.get(source.casefold())
        if target is None:
            raise ValueError('Native effect is absent: ' + source)
        for alias in (source, _name(effect['name'])):
            if alias in aliases and aliases[alias] != target:
                raise ValueError('Conflicting native effect alias')
            aliases[alias] = target
    return aliases


def rewrite(data, aliases, known_names=()):
    from resource_model.animations import Reader, _name as read_name

    if not isinstance(aliases, dict) or not aliases:
        raise ValueError('A non-empty effect alias map is required')
    mapping = {}
    for source, target in aliases.items():
        source = _name(source).casefold()
        target = _name(target)
        if source in mapping and mapping[source] != target:
            raise ValueError('Ambiguous case-insensitive effect alias')
        mapping[source] = target
    known = {_name(n).casefold() for n in known_names}
    targets = {n.casefold() for n in mapping.values()}
    if len(data) < 208:
        raise ValueError('S3 sequence is truncated')
    r = Reader(data)
    count, offset = r.unpack('<ii', 24)
    if count < 0 or (count and offset < 208):
        raise ValueError('Invalid S3 particle event table')
    r.slice(offset, count * 272)
    output = bytearray(data)
    changes = []
    unresolved = []
    for index in range(count):
        at = offset + index * 272
        event = read_name(r, at, 268)
        if event not in EVENTS:
            continue
        field = bytes(r.slice(at + 12, 256))
        if b'\0' not in field:
            raise ValueError('Unterminated particle event options')
        text = field.split(b'\0', 1)[0].decode('utf-8')
        match = TOKEN.match(text)
        if not match or match[2] != match[4]:
            raise ValueError('Unsupported particle effect argument syntax')
        source = match[3].replace('\\', '/')
        target = mapping.get(source.casefold())
        if target is None:
            if source.casefold() not in targets:
                unresolved.append(source)
            continue
        replaced = text[: match.start(3)] + target + text[match.end(3) :]
        encoded = replaced.encode('utf-8')
        if len(encoded) >= 256:
            raise ValueError('Namespaced particle event exceeds fixed S3 option capacity')
        output[at + 12 : at + 268] = encoded + bytes(256 - len(encoded))
        if replaced != text:
            changes.append({'eventIndex': index, 'event': event, 'source': source, 'target': target})
    return bytes(output), {'changes': changes, 'unresolved': sorted(set(unresolved))}


def relink_project(manifest, aliases, known_names=()):
    from resource_model.receipts import record_native_edits
    from resource_model.validation import validate_bundle

    manifest = Path(manifest).resolve()
    build = json.loads(manifest.read_text(encoding='utf-8-sig'))
    root = Path(build['assetsDir']).resolve()
    receipt = json.loads((root / 'conversion.json').read_text(encoding='utf-8-sig'))
    if (
        receipt.get('target') not in ('Apex Season 3', 'Apex ' + 'S3')
        or receipt.get('report', {}).get('output_season', 3) != 3
    ):
        raise ValueError('Effect event relinking requires a validated S3 native project')
    validate_bundle(root)
    files = []
    for asset in build['files']:
        if asset['_type'] != 'aseq':
            continue
        path = (root / asset['_path']).resolve()
        if not path.is_relative_to(root) or path.suffix.casefold() != '.rseq':
            raise ValueError('Sequence asset leaves native project')
        files.append(path)
    files = sorted(set(files))
    from porting_core import fits_in_memory

    if not fits_in_memory(max((p.stat().st_size for p in files), default=0)):
        raise ValueError('A sequence does not fit in available memory')
    edits = {}
    rows = []
    unresolved = set()
    for path in files:
        before = path.read_bytes()
        after, report = rewrite(before, aliases, known_names)
        unresolved.update(report['unresolved'])
        if before != after:
            edits[path] = (before, after)
            rows.append({'asset': path.relative_to(root).as_posix(), 'changes': report['changes']})

    def write(path, data):
        fd, temp = tempfile.mkstemp(prefix='effect-events-', suffix='.tmp', dir=path.parent)
        try:
            with os.fdopen(fd, 'wb') as stream:
                stream.write(data)
            os.replace(temp, path)
        finally:
            Path(temp).unlink(missing_ok=True)

    try:
        for path, (_, after) in edits.items():
            write(path, after)
        if edits:
            record_native_edits(
                root,
                [p.relative_to(root).as_posix() for p in edits],
                stage='effect-reference-relink',
                details={
                    'eventPolicy': 'namespace-mapped-particle-events',
                    'aliasMapSha256': hashlib.sha256(json.dumps(aliases, sort_keys=True).encode()).hexdigest(),
                },
            )
    except Exception:
        for path, (before, _) in edits.items():
            write(path, before)
        raise
    return {
        'manifest': str(manifest),
        'sequencesScanned': len(files),
        'sequencesEdited': len(edits),
        'eventsRemapped': sum(len(row['changes']) for row in rows),
        'edits': rows,
        'unresolved': sorted(unresolved),
    }
