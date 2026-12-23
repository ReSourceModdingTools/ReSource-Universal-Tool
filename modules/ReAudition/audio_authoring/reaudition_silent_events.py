"""Find the events of a compiled Miles bank that can never play a sound.

An event is silent only when no play action, pool branch or child event can
reach a sound source. Anything that cannot be read counts as audible. The rules
match audio_silent_events in modules/ReAudition/audio.cpp (miles_v40_play_choices for v40).
"""

from functools import lru_cache
from pathlib import Path
import struct

NONE = 0xFFFFFFFF


def _u16(data, at):
    return struct.unpack_from("<H", data, at)[0]


def _u32(data, at):
    return struct.unpack_from("<I", data, at)[0]


def _text(data, at):
    return data[at : data.index(b"\0", at)].decode("utf-8")


def _key(name):
    return name.rsplit("/", 1)[-1].casefold()


def _legacy_event(data, at, child):
    trees, strings = _u32(data, 0x80), _u32(data, 0x70)
    while True:
        kind, last = data[at] & 15, data[at] & 16
        size = 4 if kind == 10 else data[at + 1] * 4
        if not size:
            return True
        if kind == 0:
            pending, seen = [_u32(data, at + 0x3C)], set()
            while pending:
                offset = pending.pop()
                if offset in seen:
                    continue
                seen.add(offset)
                node = trees + offset
                selector = data[node]
                if selector in (0, 3):  # Child offsets are relative to their parent selector.
                    pending.extend(offset + _u32(data, node + 8 + 4 * i) for i in range(data[node + 3]))
                elif selector != 2:
                    return True
        elif kind == 8 and size == 12 and _u32(data, at + 8) != NONE:
            if child(strings + _u32(data, at + 8)):
                return True
        if last:
            return False
        at += size


def _event(data, at, child):
    from reaudition_stock_import import expand_event

    raw, stored = _u16(data, at), _u16(data, at + 2)
    events = data[at + 4 : at + 4 + stored]
    if raw != stored:
        events = expand_event(events, raw)
    offset = 0
    while offset < raw:
        tag = events[offset]
        length = 4 if tag & 15 == 10 else _u16(events, offset + 2) * 4  # kind 10 is 1 word
        if length < 4 or length > raw - offset:
            return True
        action = events[offset : offset + length]
        if tag & 15 == 0:
            groups, layers, tree, table = (4 * _u16(action, field) for field in (0x72, 0x74, 0x76, 0x7A))
            pending, seen = [], set()
            for index in range(action[0x61]):
                group = groups + 4 * _u16(action, table + 2 * index)
                first = layers + 4 * action[group + 6]
                for layer in range(action[group + 4]):
                    selector = _u32(action, first + 0x20 * layer)
                    if selector != NONE:
                        root = tree + 4 * selector
                        pending.append((root, root))
            while pending:
                node, root = pending.pop()
                if node in seen:
                    continue
                seen.add(node)
                tag_byte = action[node]
                if tag_byte & 7 == 0:
                    if _u32(action, node + 4) != NONE:
                        return True
                elif tag_byte & 7 > 5:  # unknown selection mode: unreadable counts as audible
                    return True
                else:
                    # Children are relative to the layer's selector root; a 0x80 tag adds a 4-byte cache field.
                    children = node + 12 + (4 if tag_byte & 0x80 else 0)
                    pending.extend(
                        (root + 4 * _u16(action, children + 2 * i), root) for i in range(_u16(action, node + 2))
                    )
        elif tag & 15 == 8:
            strings = struct.unpack_from("<Q", data, 0x80)[0]
            for index in range(action[4]):
                if child(strings + _u32(action, 12 + 4 * index)):
                    return True
        offset += length
        if tag & 16:
            break
    return False


@lru_cache(maxsize=16)
def _silent(path, modified, size):
    data = Path(path).read_bytes()
    legacy = _u32(data, 4) == 13
    if legacy:
        directory, base, count, strings = _u32(data, 0x60), _u32(data, 0x68), _u32(data, 0xA8), _u32(data, 0x70)
    else:
        directory, base, count, strings = _u32(data, 0x68), _u32(data, 0x70), _u32(data, 0xB0), _u32(data, 0x80)
    names = [_text(data, strings + _u32(data, directory + 8 * i)) for i in range(count)]
    events = {_key(name): i for i, name in enumerate(names)}
    parents = [[] for _ in names]
    audible = []
    for index in range(count):

        def child(reference, index=index):
            found = events.get(_key(_text(data, reference)))
            if found is None:  # Defined in another bank.
                return True
            parents[found].append(index)
            return False

        try:
            at = base + _u32(data, directory + 8 * index + 4)
            sound = (_legacy_event if legacy else _event)(data, at, child)
        except Exception:  # Unreadable actions count as audible.
            sound = True
        if sound:
            audible.append(index)
    heard = set(audible)
    while audible:
        for parent in parents[audible.pop()]:
            if parent not in heard:
                heard.add(parent)
                audible.append(parent)
    return frozenset(name for i, name in enumerate(names) if i not in heard)


def silent_events(bank):
    """Return the names of the bank's events that play no audio.

    A bank whose directory cannot be read hides nothing.
    """
    try:
        path = Path(bank).resolve()
        stat = path.stat()
        return _silent(str(path), stat.st_mtime_ns, stat.st_size)
    except (OSError, IndexError, ValueError, struct.error):
        return frozenset()
