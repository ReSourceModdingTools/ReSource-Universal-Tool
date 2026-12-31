"""S3 fixed-width animation-event effect references and native edit receipts.

Only the first effect-name argument in the verified particle event kinds is
rewritten: an effect that is started, stopped or given a control point. Audio, attachment names, timing, animation bytes and relative offsets
remain unchanged. Unsupported/missing effect definitions remain reported.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

EVENTS = {'AE_CL_CREATE_PARTICLE_EFFECT', 'AE_CL_STOP_PARTICLE_EFFECT', 'AE_CL_ADD_PARTICLE_EFFECT_CP'}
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


def started_effects(data):
    """The effects that the sequences of a source model start or stop, as they name them."""
    from resource_model.animations import model_sequence_events

    found = set()
    for event, _, options in model_sequence_events(data):
        if event in EVENTS and (match := TOKEN.match(options.decode('utf-8'))):
            found.add(match[3].replace('\\', '/'))
    return found


def _particle_events(data):
    """(index, place, event, options, their effect or None) of every particle event of an S3 sequence."""
    from resource_model.animations import Reader, _name as read_name

    if len(data) < 208:
        raise ValueError('S3 sequence is truncated')
    r = Reader(data)
    count, offset = r.unpack('<ii', 24)
    if count < 0 or (count and offset < 208):
        raise ValueError('Invalid S3 particle event table')
    r.slice(offset, count * 272)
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
        yield index, at, event, text, match if match and match[2] == match[4] else None


def sequence_effects(data):
    """The effects that an S3 sequence starts, stops or gives a control point."""
    return {match[3].replace('\\', '/') for *_, match in _particle_events(data) if match}


def rewrite(data, aliases, known_names=()):
    if not isinstance(aliases, dict) or not aliases:
        raise ValueError('A non-empty effect alias map is required')
    events = list(_particle_events(data))
    if not events:  # most sequences: checking every name for each of them takes minutes
        return bytes(data), {'changes': [], 'unresolved': []}
    mapping = {}
    for source, target in aliases.items():
        source = _name(source).casefold()
        target = _name(target)
        if source in mapping and mapping[source] != target:
            raise ValueError('Ambiguous case-insensitive effect alias')
        mapping[source] = target
    known = {_name(n).casefold() for n in known_names}
    targets = {n.casefold() for n in mapping.values()}
    output = bytearray(data)
    changes = []
    unresolved = []
    for index, at, event, text, match in events:
        if not match:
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


def merged_receipts(root):
    """{path: receipt} of a project merged from several models: the merge keeps the receipt of each model beside the assets."""
    found = sorted((root.parent / 'provenance').glob('project-*.json'))
    if not found:
        raise ValueError(f'{root.parent.name} has no conversion receipt')
    return {path: json.loads(path.read_text(encoding='utf-8')) for path in found}


def relink_project(manifest, aliases, known_names=()):
    from resource_model.receipts import record_native_edits
    from resource_model.validation import validate_bundle

    manifest = Path(manifest).resolve()
    build = json.loads(manifest.read_text(encoding='utf-8-sig'))
    root = Path(build['assetsDir']).resolve()
    single = root / 'conversion.json'
    receipts = {single: json.loads(single.read_text(encoding='utf-8-sig'))} if single.is_file() else merged_receipts(root)
    if any(
        receipt.get('target') not in ('Apex Season 3', 'Apex ' + 'S3')
        or receipt.get('report', {}).get('output_season', 3) != 3
        for receipt in receipts.values()
    ):
        raise ValueError('Effect event relinking requires a validated S3 native project')
    if single in receipts:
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
    edits = {}
    rows = []
    unresolved = set()
    for path in files:
        before = path.read_bytes()
        if single not in receipts:
            name, digest = path.relative_to(root).as_posix(), hashlib.sha256(before).hexdigest()
            if not any(r['outputs'].get(name, {}).get('sha256') == digest for r in receipts.values()):
                raise ValueError('No receipt of this project has the sequence ' + name)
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
            rut_scratch.replace(temp, path)
        finally:
            Path(temp).unlink(missing_ok=True)

    try:
        for path, (_, after) in edits.items():
            write(path, after)
        stage, names = 'effect-reference-relink', [p.relative_to(root).as_posix() for p in edits]
        details = {
            'eventPolicy': 'namespace-mapped-particle-events',
            'aliasMapSha256': hashlib.sha256(json.dumps(aliases, sort_keys=True).encode()).hexdigest(),
        }
        if edits and single in receipts:
            record_native_edits(root, names, stage=stage, details=details)
        elif edits:
            for path, receipt in receipts.items():
                own = {n: p for n, p in zip(names, edits) if n in receipt['outputs']}
                for name, file in own.items():
                    data = edits[file][1]
                    current = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                    for outputs in (receipt['outputs'], *(j.get('outputs', {}) for j in receipt.get('jobs', {}).values())):
                        if name in outputs:
                            outputs[name] = current
                if own:
                    receipt.setdefault('edit_stages', []).append({'stage': stage, 'assets': sorted(own), 'details': details})
                    write(path, json.dumps(receipt, indent=2).encode())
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
