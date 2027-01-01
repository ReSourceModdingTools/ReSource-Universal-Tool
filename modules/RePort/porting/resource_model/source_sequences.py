"""Choose which animations a Source model has: the models it takes them from, and the sequences of an animation library."""

import hashlib
import struct

from .binary import FormatError
from .format_profiles import studio
from .geometry import unpack

# Fields of a sequence that are places relative to the sequence itself.
RELATIVE = (4, 8, 28, 60, 64, 152, 156, 160, 168, 172, 180, 184)
# The same for an animation. Field 32 is a place from version 52 on; the animation data is one when field 52 names no block file.
ANIMATION_RELATIVE = (4, 24, 64, 76, 92)
VERSIONS = (49, 52)
EVENT_BY_NAME = 1024  # the type of an event that its name identifies


def _append(out, raw):
    out.extend(bytes(-len(out) % 16))
    out.extend(raw)
    return len(out) - len(raw)


def _text(data, at):
    return bytes(data[at : data.index(b'\0', at)]).decode('utf-8', 'surrogateescape')


def _finish(out, shift):
    struct.pack_into('<i', out, 76 + shift, len(out))
    return bytes(out)


def set_includes(data, names):
    """The model with its animations from these models, in this order: the first that has a clip or an activity counts."""
    version = unpack(data, 'i', 4)[0]
    if version not in (*VERSIONS, 53):
        raise FormatError(f'The animation models of a version {version} model cannot be set')
    shift, out = 4 if version == 53 else 0, bytearray(data)
    texts = [_append(out, name.encode('utf-8') + b'\0') for name in names]
    table = _append(out, bytes(8 * len(names)))
    for i, at in enumerate(texts):
        record = table + 8 * i
        struct.pack_into('<2i', out, record, at + texts_end(out, at) - record, at - record)
    struct.pack_into('<2i', out, 336 + shift, len(names), table)
    return _finish(out, shift)


def texts_end(data, at):
    """Distance from a text to its closing 0, where an empty label can point."""
    return data.index(b'\0', at) - at


def sequences(data):
    """[(name, activity)] of the sequences in this file, both as the file spells them."""
    version = unpack(data, 'i', 4)[0]
    count, table = unpack(data, '2i', studio('localseq_pair', version))
    stride = studio('seqdesc_stride', version)
    return [tuple(_text(data, base + unpack(data, 'i', base + field)[0]) for field in (4, 8)) for base in range(table, table + count * stride, stride)]


def conditions(data):
    """{clip: what has to hold for the game to choose it for its activity} of the sequences in this file, as {(modifier, negated)}."""
    version = unpack(data, 'i', 4)[0]
    count, table = unpack(data, '2i', studio('localseq_pair', version))
    stride, step = studio('seqdesc_stride', version), studio('seqdesc_activity_modifier_stride', version)
    out = {}
    for (name, _), base in zip(sequences(data), range(table, table + count * stride, stride)):
        at, number = unpack(data, '2i', base + 184)
        rows = range(base + at, base + at + number * step, step)
        out.setdefault(name.casefold(), {(_text(data, p + unpack(data, 'i', p)[0]).casefold(), version != 49 and bool(data[p + 4])) for p in rows})
    return out


def _keep_animations(data, out, wanted, version):
    """Give the file a table of only these animations. Returns {old number: new number}."""
    count, table = unpack(data, '2i', 180)
    stride, moving = studio('animdesc_stride', version), studio('animdesc_framemovement', version)
    order = sorted(wanted)
    if order and not 0 <= order[0] <= order[-1] < count:
        raise FormatError('A sequence names an animation that the model does not have')
    place = _append(out, bytes(stride * len(order)))
    for new, old in enumerate(order):
        was, base = table + old * stride, place + new * stride
        moved = was - base
        out[base : base + stride] = data[was : was + stride]
        struct.pack_into('<i', out, base, -base)
        fields = [*ANIMATION_RELATIVE, *([moving] if moving else [])]
        if not unpack(data, 'i', was + 52)[0]:
            fields.append(56)
        for field in fields:
            if at := unpack(data, 'i', was + field)[0]:
                struct.pack_into('<i', out, base + field, at + moved)
        sections, interval = unpack(data, '2i', was + 80)
        if sections and interval:
            number = (unpack(data, 'i', was + 16)[0] - 1) // interval + 2
            rows = [(block, at if block else at + moved) for block, at in (unpack(data, '2i', was + sections + 8 * i) for i in range(number))]
            copy = _append(out, b''.join(struct.pack('<2i', *row) for row in rows))
            struct.pack_into('<i', out, base + 80, copy - base)
    struct.pack_into('<2i', out, 180, len(order), place)
    return {old: new for new, old in enumerate(order)}


def keep_sequences(data, names, silent=()):
    """The library with only these sequences and the ones they are layered with. Those lose an activity that is in silent.

    Animations that no kept sequence plays leave the tables too: a port keeps every animation it finds there.
    """
    version = unpack(data, 'i', 4)[0]
    if version not in VERSIONS:
        raise FormatError(f'The sequences of a version {version} model cannot be chosen')
    pair, stride = studio('localseq_pair', version), studio('seqdesc_stride', version)
    count, table = unpack(data, '2i', pair)
    listed, names, silent = sequences(data), {n.casefold() for n in names}, {a.casefold() for a in silent}

    def layers(i):
        base = table + i * stride
        n, at = unpack(data, '2i', base + 148)
        return [base + at + j * studio('seqdesc_autolayer_stride', version) for j in range(n)]

    kept, waiting = set(), [i for i, (name, _) in enumerate(listed) if name.casefold() in names]
    while waiting:
        if (i := waiting.pop()) not in kept:
            kept.add(i)
            waiting += [unpack(data, 'h', p)[0] for p in layers(i)]
    order = sorted(kept)
    number, out = {old: new for new, old in enumerate(order)}, bytearray(data)

    def blends(i):
        base = table + i * stride
        n, at = unpack(data, '2i', base + 56)
        return unpack(data, f'{n}h', base + at) if n else ()

    animation = _keep_animations(data, out, {a for i in order for a in blends(i)}, version)
    place, empty = _append(out, bytes(stride * len(order))), _append(out, b'\0')
    for new, old in enumerate(order):
        was, base = table + old * stride, place + new * stride
        out[base : base + stride] = data[was : was + stride]
        struct.pack_into('<i', out, base, -base)
        for field in RELATIVE:
            if at := unpack(data, 'i', was + field)[0]:
                struct.pack_into('<i', out, base + field, at + was - base)
        if grid := [animation[a] for a in blends(old)]:
            struct.pack_into('<i', out, base + 60, _append(out, struct.pack(f'<{len(grid)}h', *grid)) - base)
        if listed[old][1].casefold() in silent:
            struct.pack_into('<i', out, base + 8, empty - base)
            struct.pack_into('<2i', out, base + 16, -1, 0)
        following = unpack(data, 'i', was + 136)[0]
        struct.pack_into('<i', out, base + 136, number.get(following, 0) if following > 0 else following)
        for p in layers(old):
            struct.pack_into('<h', out, p, number[unpack(data, 'h', p)[0]])
    struct.pack_into('<2i', out, pair, len(order), place)
    return _finish(out, 0)


def relabel_sequences(data, labels, events=None):
    """A library with these sequences under other activities: labels {name: activities}. The motion stays as it is.

    events: {name: [(cycle, event name)]} to add, for what the game waits for when it plays the sequence that way.
    """
    version = unpack(data, 'i', 4)[0]
    labels = {name.casefold(): list(rows) for name, rows in labels.items()}
    events = {name.casefold(): rows for name, rows in (events or {}).items()}
    data = keep_sequences(data, labels, {activity for _, activity in sequences(data)})
    pair, stride, event_stride = studio('localseq_pair', version), studio('seqdesc_stride', version), 80
    count, table = unpack(data, '2i', pair)
    listed = sequences(data)
    rows = [(i, None) for i in range(count)] + [(i, activity) for i, (name, _) in enumerate(listed) for activity in labels.get(name.casefold(), ())]
    out = bytearray(data)
    place = _append(out, bytes(stride * len(rows)))
    for new, (old, activity) in enumerate(rows):
        was, base = table + old * stride, place + new * stride
        out[base : base + stride] = data[was : was + stride]
        struct.pack_into('<i', out, base, -base)
        for field in RELATIVE:
            if at := unpack(data, 'i', was + field)[0]:
                struct.pack_into('<i', out, base + field, at + was - base)
        if activity is None:
            continue
        name = listed[old][0]
        for field, text in ((4, f'{name}_{activity}'), (8, activity)):
            struct.pack_into('<i', out, base + field, _append(out, text.encode('utf-8') + b'\0') - base)
        struct.pack_into('<2i', out, base + 16, -1, 1)
        if added := events.get(name.casefold()):
            number, at = unpack(data, '2i', was + 24)
            total = number + len(added)
            copy = _append(out, bytes(event_stride * total))
            for i in range(number):
                source, target = was + at + i * event_stride, copy + i * event_stride
                out[target : target + event_stride] = data[source : source + event_stride]
                if text := unpack(data, 'i', source + 76)[0]:
                    struct.pack_into('<i', out, target + 76, text + source - target)
            for i, (cycle, text) in enumerate(added, number):
                target = copy + i * event_stride
                struct.pack_into('<f2i', out, target, cycle, 0, EVENT_BY_NAME)
                struct.pack_into('<i', out, target + 76, _append(out, text.encode('utf-8') + b'\0') - target)
            struct.pack_into('<2i', out, base + 24, total, copy - base)
    struct.pack_into('<2i', out, pair, len(rows), place)
    return _finish(out, 0)


def rename_events(data, change):
    """The model with other texts in the events of its sequences. change(event name, event number, text) returns the new text."""
    version = unpack(data, 'i', 4)[0]
    count, table = unpack(data, '2i', studio('localseq_pair', version))
    stride, size = studio('seqdesc_event_stride', version), studio('seqdesc_event_name_size', version)
    out = bytearray(data)
    for base in range(table, table + count * studio('seqdesc_stride', version), studio('seqdesc_stride', version)):
        number, at = unpack(data, '2i', base + 24)
        for place in range(base + at, base + at + number * stride, stride):
            old = bytes(data[place + 12 : place + 12 + size]).split(b'\0', 1)[0].decode('utf-8', 'surrogateescape')
            name = unpack(data, 'i', place + 12 + size)[0]
            new = change(_text(data, place + name) if name else '', unpack(data, 'i', place + 4)[0], old)
            if new != old:
                raw = new.encode('utf-8', 'surrogateescape')
                if len(raw) >= size:
                    raise FormatError(f'The text {new} of an event has room for {size - 1} characters')
                out[place + 12 : place + 12 + size] = raw.ljust(size, b'\0')
    return bytes(out)


def rename_model(data, name, materials):
    """The model with this name of its own and with its materials under other names: {name in the model: path without folder and ending}."""
    version = unpack(data, 'i', 4)[0]
    if version not in (*VERSIONS, 53):
        raise FormatError(f'A version {version} model cannot get a name of its own')
    shift, out = 4 if version == 53 else 0, bytearray(data)
    raw, place, size = name.encode('utf-8'), 12 + shift, 64
    if len(raw) >= size:  # The header has no room for it. A cut name could be that of another model, a digest of it cannot.
        raw = f'{hashlib.sha256(raw).hexdigest()[:32]}.mdl'.encode()
    out[place : place + size] = raw.ljust(size, b'\0')
    if shift:
        struct.pack_into('<i', out, 12, _append(out, name.encode('utf-8') + b'\0'))
    count, table = unpack(data, '2i', 204 + shift)
    stride = studio('texture_stride', version)
    for at in range(table, table + count * stride, stride):
        if new := materials.get(_text(data, at + unpack(data, 'i', at)[0])):
            struct.pack_into('<i', out, at, _append(out, new.encode('utf-8') + b'\0') - at)
    # The new names say the whole path. The old folders stay behind it for a material that the game itself lacks.
    old = list(unpack(data, f'{unpack(data, "i", 212 + shift)[0]}i', unpack(data, 'i', 216 + shift)[0]))
    folders = [_append(out, b'\0'), *old]
    struct.pack_into('<2i', out, 212 + shift, len(folders), _append(out, struct.pack(f'<{len(folders)}i', *folders)))
    return _finish(out, shift)
