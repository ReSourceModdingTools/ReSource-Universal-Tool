"""S3 fixed-width animation-event effect references and native edit receipts.

Only the first effect-name argument in the verified particle event kinds is
rewritten: an effect that is started, stopped or given a control point. Audio, attachment names, timing, animation bytes and relative offsets
remain unchanged. Unsupported/missing effect definitions remain reported.
"""

import functools
import hashlib
import json
from pathlib import Path
import re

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


def checked_aliases(aliases, known_names=()):
    """What rewrite() needs of an alias map: a call that gives (target of each source name, every target).

    All names are checked at the first call and only then, so that the sequences of a project share 1 check."""
    @functools.cache
    def checked():
        mapping = {}
        for source, target in aliases.items():
            source = _name(source).casefold()
            target = _name(target)
            if source in mapping and mapping[source] != target:
                raise ValueError('Ambiguous case-insensitive effect alias')
            mapping[source] = target
        for name in known_names:
            _name(name)
        return mapping, {n.casefold() for n in mapping.values()}

    return checked


def rewrite(data, aliases, known_names=(), *, checked=None):
    if not isinstance(aliases, dict) or not aliases:
        raise ValueError('A non-empty effect alias map is required')
    events = list(_particle_events(data))
    if not events:  # most sequences: checking every name for each of them takes minutes
        return bytes(data), {'changes': [], 'unresolved': []}
    mapping, targets = (checked or checked_aliases(aliases, known_names))()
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


def relink_project(manifest, aliases, known_names=()):
    from resource_model.sequence_edits import edit_sequences

    changes, unresolved, checked = {}, set(), checked_aliases(aliases, known_names)

    def edit(asset, before):
        after, report = rewrite(before, aliases, checked=checked)
        unresolved.update(report['unresolved'])
        changes[asset] = report['changes']
        return after

    scanned, edited = edit_sequences(
        manifest,
        edit,
        stage='effect-reference-relink',
        details={
            'eventPolicy': 'namespace-mapped-particle-events',
            'aliasMapSha256': hashlib.sha256(json.dumps(aliases, sort_keys=True).encode()).hexdigest(),
        },
    )
    rows = [{'asset': asset, 'changes': changes[asset]} for asset in edited]
    return {
        'manifest': str(Path(manifest).resolve()),
        'sequencesScanned': scanned,
        'sequencesEdited': len(edited),
        'eventsRemapped': sum(len(row['changes']) for row in rows),
        'edits': rows,
        'unresolved': sorted(unresolved),
    }
