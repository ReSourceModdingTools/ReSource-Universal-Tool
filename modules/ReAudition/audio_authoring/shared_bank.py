"""Several sound banks written as 1 bank, with the same events.

The SDK opens at most 32 audio files and each bank takes 3 of them, so the banks of many mods do not fit side by side.
Every table of a bank refers to others by offset or by name (writer: miles_v40_pack.py). Here each event is walked, and
each reference in it is written again for the tables of the new bank. Season 3 plays an event from the bank loaded last
when several have it (r5apex 0x1409AFB70), so the last member wins here too.
"""

from collections import Counter
from itertools import accumulate, batched
from pathlib import Path
import hashlib
import os
import struct

from bank_states import EXTERNAL, GROUP, NONE, event_records, fitted, free_start, game_layout, is_authored, layout, moved, references
from bank_states import states as states_of
from miles_records import u32
import project_rows
import rut_scratch
from miles_v40_pack import add_bank_row, align, append, bank_file, bank_tables, stream_header

SOURCE_ROW, STREAM_HEAD = 0x48, 0x20
PROJECT_BODY = 8
LOT = 8 << 20  # bytes of sounds that 1 job reads


def with_row(project, name):
    """The sound project (bytes) with a row for the bank of this name, and that row: (bytes, slot, hash)."""
    from reaudition_stock_catalog import read_project

    rows = read_project(Path(project))[2]
    data = bytearray(Path(project).read_bytes())
    for slot, (known, bank_hash) in enumerate(rows):
        if known.casefold() == name.casefold():
            return bytes(data), slot, bank_hash
    trailer = data[u32(data, PROJECT_BODY) :]
    del data[u32(data, PROJECT_BODY) :]
    slot, bank_hash = add_bank_row(data, name, rows)
    append(data, b'', 16)
    struct.pack_into('<I', data, PROJECT_BODY, len(data))
    return bytes(data + trailer), slot, bank_hash


class Bank:
    def __init__(self, path, group=None):
        self.path, self.name = Path(path), Path(path).stem
        self.key = self.name  # another one in a merge() that has 2 banks of this name
        if not is_authored(path):
            raise ValueError(f'{self.path.name} was not made by RUT')
        data = self.data = self.path.read_bytes()
        self.stream = self.path.with_name(self.name + '_stream.mstr')
        with self.stream.open('rb') as stream:
            head = stream.read(STREAM_HEAD)
        self.resident = u32(head, 0x08)
        self.build_tag = u32(data, 0x10)
        if u32(data, 0xAC) != 1 or head[:4] != b'RTSC' or u32(head, 0x10) != self.build_tag:
            raise ValueError(f'{self.path.name} and its stream do not belong together')
        rows, first = u32(data, 0x48), u32(data, 0x50)
        self.sources = {}
        for i in range(u32(data, 0xA8)):
            ref, index = struct.unpack_from('<II', data, rows + 8 * i)
            at = first + SOURCE_ROW * index
            self.sources[self.text(ref)] = data[at : at + SOURCE_ROW]
        # A bank is written as RUT writes plays (GROUP) or as the game it is for has them (group); here its events are walked as GROUP.
        have = group if group and layout(data)[0] == group[0] else GROUP
        self.events = {self.text(ref): fitted(raw, have, GROUP) for ref, raw in event_records(data)}
        self.by_name = {name.casefold(): name for name in self.events}

    def text(self, ref):
        at = u32(self.data, 0x80) + ref
        return self.data[at : self.data.index(b'\0', at)].decode('ascii')

    def expression(self, ref):
        at = u32(self.data, 0x88) + ref
        return self.data[at : at + 8 + (24 * self.data[at] or 8)]

    def target(self, ref):
        """(bank, event) a reference to an event names; the bank is None when it names no bank."""
        parts = self.text(ref).removeprefix('/').split('/')
        return (parts[0], parts[1]) if len(parts) == 2 else (None, parts[-1])


def _digest_rows(bank):
    path = bank.path.with_suffix('.mbnk_digest')
    data = path.read_bytes() if path.is_file() else b''
    if data[:4] != b'FDMR':
        return {}
    count, names = u32(data, 8), 0x18 + 20 * u32(data, 8)
    rows = (struct.unpack_from('<IIIff', data, 0x18 + 20 * i) for i in range(count))
    return {data[names + at : data.index(b'\0', names + at)].decode('ascii'): rest for at, _, _, *rest in rows}


def _parts(bank, row):
    """(bank, offset, size) of the 2 parts of a sound in the stream of its bank: the resident one and the rest."""
    size, (prefix, _, prefix_at, tail_at) = u32(row, 8), struct.unpack_from('<IIQQ', row, 0x20)
    return [(bank.key, prefix_at, prefix), (bank.key, bank.resident + tail_at, max(size - prefix, 0))]


def _kind(label, row):
    """What 2 sounds have in common when they can be the same one, all but the sound itself."""
    return label.casefold(), row[4:0x13], row[0x14:0x28], row[0x40:]


def _in_lots(rows, size):
    """Rows in groups of about LOT bytes each, in their order."""
    lots, room = [], 0
    for row in rows:
        if room <= 0:
            lots.append([])
            room = LOT
        lots[-1].append(row)
        room -= size(row)
    return lots


def _digests(banks):
    """{(bank, source): hash of its sound} of those that another one can be the same as. The others need no reading."""
    from universal_resources import file_threads

    kinds = Counter(_kind(label, row) for bank in banks for label, row in bank.sources.items())
    wanted = [(bank, label, _parts(bank, row)) for bank in banks for label, row in bank.sources.items() if kinds[_kind(label, row)] > 1]
    wanted.sort(key=lambda one: (one[0].key, one[2][1][1]))

    def read(lot):
        out, streams = {}, {}
        try:
            for bank, label, parts in lot:
                if bank.key not in streams:
                    streams[bank.key] = bank.stream.open('rb')
                digest = hashlib.sha256()
                for _, at, length in parts:
                    streams[bank.key].seek(at)
                    digest.update(streams[bank.key].read(length))
                out[bank.key, label] = digest.digest()
        finally:
            for stream in streams.values():
                stream.close()
        return out

    found = {}
    with file_threads() as pool:
        for rows in pool.map(read, _in_lots(wanted, lambda one: sum(part[2] for part in one[2]))):
            found.update(rows)
    return found


def _write_stream(banks, files, header, moves, resident, target):
    """The sounds of the new bank. 1 bank whose sounds all stay where they are keeps its file: target is then a link to it."""
    parts = [(base + at, part) for base, side in ((0, moves[0]), (resident, moves[1])) for at, part in side]
    size = max([resident, *(at + part[2] for at, part in parts)])
    if len(banks) == 1 and all(at == part[1] for at, part in parts) and os.stat(banks[0].stream).st_size == size:
        file = files[banks[0].key]
        file.seek(0)
        if file.read(len(header)) == header:
            rut_scratch.link_files([(banks[0].stream, target)], 'sound streams')
            return
    from universal_resources import file_threads

    streams = {bank.key: bank.stream for bank in banks}

    def read(lot):
        opened = {}
        try:
            out = []
            for at, (owner, start, length) in lot:
                if owner not in opened:
                    opened[owner] = streams[owner].open('rb')
                opened[owner].seek(start)
                out.append((at, opened[owner].read(length)))
            return out
        finally:
            for file in opened.values():
                file.close()

    # Read at many places at once, written in order: a file made as large as it gets first would be filled with 0 once for nothing.
    with file_threads() as pool, target.open('wb') as stream:
        stream.write(header)
        for lots in batched(_in_lots(parts, lambda row: row[1][2]), pool._max_workers):  # so many are in memory
            for rows in pool.map(read, lots):
                for at, sound in rows:
                    stream.write(bytes(at - stream.tell()))
                    stream.write(sound)
        stream.write(bytes(size - stream.tell()))


def merge(paths, name, slot, bank_hash, languages, out, found=None, group=None, project=None):
    """Write the banks at paths, in load order, as the bank `name` of project row `slot` into out. Returns a report.

    languages: those of the project, in its order. found: see bank_states.free_start(). 2 of the banks can have the same name:
    each was made without the other. What one of them says about that name is about itself.
    group: bank_states.game_layout() of the game the bank is for, when its own banks are not in the folder of the first bank.
    project: the sound project of that game, when it is not in that folder. A bank made for the project of another build
    gets the buses and voice classes of this one (project_rows.py); the report names what had no match: 'rows'.
    """
    from miles_s3_mod import write_bank_digest

    want = group or game_layout(Path(paths[0]).parent)  # the game reads the plays of every bank as those of its own
    banks, out = [Bank(path, want) for path in paths], Path(out)
    project = Path(project or Path(paths[0]).parent / 'audio.mprj')
    entries, used, notes = [project_rows.source(bank.path, want) if project.is_file() else None for bank in banks], Counter(), {}
    target = project_rows.read(project.read_bytes()) if any(entries) else None
    for bank, entry in zip(banks, entries):
        bank.rows = project_rows.maps(entry, target) if entry else None
        notes.update(bank.rows[2] if entry else {})
    build_tag = banks[0].build_tag
    if any(bank.build_tag != build_tag for bank in banks):
        raise ValueError('The banks were made for different sound projects')
    members, keys = {}, set()
    for bank in banks:
        number = 2
        while bank.key.casefold() in keys:
            bank.key, number = f'{bank.name}_{number}', number + 1
        keys.add(bank.key.casefold())
        members[bank.name.casefold()] = bank

    def member(bank, owner):
        return bank if owner is None or owner.casefold() == bank.name.casefold() else members.get(owner.casefold())

    winner = {key: bank for bank in banks for key in bank.by_name}
    # An event that lost its name is kept under another one while an event of its own bank calls it.
    new_names, queue = {}, [(bank, bank.by_name[key]) for key, bank in winner.items()]
    taken = set(winner)
    for bank, event in queue:
        new_names[bank.key, event] = event

    def renamed(bank, event):
        if (bank.key, event) not in new_names:
            label, number = f'{event}_{bank.key}', 2
            while label.casefold() in taken:
                label, number = f'{event}_{bank.key}_{number}', number + 1
            taken.add(label.casefold())
            new_names[bank.key, event] = label
            queue.append((bank, event))
        return new_names[bank.key, event]

    strings, refs = bytearray(), {}

    def intern(text):
        if text not in refs:
            refs[text] = len(strings)
            strings.extend(text.encode('ascii') + b'\0')
        return refs[text]

    intern(name)
    expressions, chains, placed = bytearray(), bytearray(), {}
    sources, by_content, used_names = {}, {}, {}
    # Only the states of events that stay, so a bank does not grow when a mod is installed again. Their sizes come from what
    # uses them, not from the gaps in the members, so a member whose numbers lie too close comes out right.
    states, sizes = {}, {}
    digests = _digests(banks) if len(banks) > 1 else {}  # only another bank can bring the same sound once more
    files = {bank.key: bank.stream.open('rb') for bank in banks}

    def expression(bank, ref):
        raw = bytearray(bank.expression(ref))
        if u32(raw, 4) not in (NONE,) and not u32(raw, 4) & EXTERNAL:
            struct.pack_into('<I', raw, 4, intern(bank.text(u32(raw, 4))))
        raw = bytes(raw)
        if raw not in placed:
            placed[raw] = append(expressions, raw, 4)
        return placed[raw]

    def chain(bank, ref):
        at, raw, last = u32(bank.data, 0x90) + ref, bytearray(), False
        while not last:
            label, count, last, flags = struct.unpack_from('<IHBB', bank.data, at)
            raw += struct.pack('<IHBB', intern(bank.text(label)), count, last, flags)
            for index, value, literal in struct.iter_unpack('<3I', bank.data[at + 8 : at + 8 + 12 * count]):
                raw += struct.pack('<3I', index, value if value & EXTERNAL else expression(bank, value), literal)
            at += 8 + 12 * count
        key = 'chain', bytes(raw)
        if key not in placed:
            placed[key] = append(chains, raw, 4)
        return placed[key]

    def source(bank, ref):
        label, text = bank.text(ref), None
        if label not in bank.sources:  # the full name of a source of another bank
            owner, other = bank.target(ref)
            holder = member(bank, owner or '')
            if holder is None or other not in holder.sources:
                return intern(label)
            bank, label, text = holder, other, f'/{name}/'
        return intern((text or '') + _source(bank, label))

    def _source(bank, label):
        if (bank.key, label) in sources:
            return sources[bank.key, label]
        row = bank.sources[label]
        content = _kind(label, row), digests.get((bank.key, label))
        if content not in by_content:
            new, number = label, 2
            while new.casefold() in used_names:
                new, number = f'{label}_{bank.key}' + (f'_{number}' if number > 2 else ''), number + 1
            used_names[new.casefold()] = new
            by_content[content] = new, bank, row, _parts(bank, row)
        sources[bank.key, label] = by_content[content][0]
        return sources[bank.key, label]

    def event(bank, ref, played=False):
        """A call plays the event of the bank it names; a stop or a seek acts on what the game plays under the name."""
        owner, child = bank.target(ref)
        other = member(bank, owner)
        text = bank.text(ref)
        if other is None or child.casefold() not in other.by_name:
            return intern(text)
        if played:
            other = winner[child.casefold()]
        new = renamed(other, other.by_name[child.casefold()])
        return intern(new if owner is None else f"{'/' * text.startswith('/')}{name}/{new}")

    writers = {
        'name': lambda bank, ref: intern(bank.text(ref)), 'source': source, 'event': event,
        'target': lambda bank, ref: event(bank, ref, True), 'expression': expression, 'chain': chain,
        'state': lambda bank, ref: states.setdefault((bank.key, ref), len(states)),
    }
    # Both constants every bank starts with stay at the start: a play that sets no curve refers to offset 0.
    expression(banks[0], 0)
    try:
        blobs = {}
        for bank, label in queue:
            raw = bytearray(bank.events[label])
            for at, kind in list(references(bytes(raw))):
                value = u32(raw, at)
                if not value & EXTERNAL:
                    struct.pack_into('<I', raw, at, writers[kind](bank, value))
            if bank.rows:
                raw = bytearray(project_rows.fitted(raw, *bank.rows[:2], used))
            for _, number, size in states_of(bytes(raw)):
                sizes[number] = max(size, sizes.get(number, 0))
            blobs[new_names[bank.key, label]] = raw
        starts = [0, *accumulate(sizes[number] for number in range(len(states)))]
        for raw in blobs.values():
            for at, number, _ in list(states_of(bytes(raw))):
                struct.pack_into('<I', raw, at, starts[number])
        lost = Counter()
        blobs = {label: fitted(bytes(raw), GROUP, want, lost) for label, raw in blobs.items()}
        directory, data = bytearray(), bytearray()
        for label in sorted(blobs, key=str.casefold):
            directory += struct.pack('<II', intern(label), len(data))
            data += struct.pack('<HH', len(blobs[label]), len(blobs[label])) + blobs[label]
        first_state = free_start(banks[0].path.parent, name, max(1, starts[-1]), found)
        data = moved(directory, data, first_state, want)

        out.mkdir(parents=True, exist_ok=True)
        source_directory, source_data, moves = bytearray(), bytearray(), ([], [])
        ends = [STREAM_HEAD, 0]
        for index, (label, bank, row, parts) in enumerate(sorted(by_content.values(), key=lambda value: value[0])):
            row = bytearray(row)
            places = [0, 0]
            for side, part in enumerate(parts):
                if part[2]:
                    places[side] = align(ends[side], 16)
                    moves[side].append((places[side], part))
                    ends[side] = places[side] + part[2]
            if ends[0] > NONE:
                raise ValueError('The resident part of the sounds exceeds the stream format')
            ref = intern(label)
            struct.pack_into('<I', row, 0, ref)
            struct.pack_into('<QQ', row, 0x28, *places)
            row[0x13] = slot
            if u32(row, 0x3C) != NONE:
                struct.pack_into('<I', row, 0x3C, intern(bank.text(u32(row, 0x3C))))
            source_directory += struct.pack('<II', ref, index)
            source_data += row
        resident = align(ends[0], 16)
        _write_stream(banks, files, stream_header(-1, resident, build_tag), moves, resident, out / f'{name}_stream.mstr')
    finally:
        for file in files.values():
            file.close()
    tables = bank_tables(source_directory, source_data, directory, data, strings, expressions, chains, resident, len(languages))
    bank_data = bank_file(name, slot, bank_hash, build_tag, tables, len(by_content), len(blobs), 4 * (first_state + max(1, starts[-1])))
    (out / f'{name}.mbnk').write_bytes(bank_data)
    for index, language in enumerate(languages):
        (out / f'{name}_{language}.mstr').write_bytes(stream_header(index, STREAM_HEAD, build_tag))
    rows, digests = [], {bank.key: _digest_rows(bank) for bank in banks}
    for (owner, label), new in new_names.items():
        if label in digests[owner]:
            rows.append((new, *digests[owner][label]))
    write_bank_digest(out / f'{name}.mbnk_digest', sorted(rows, key=lambda row: row[0].casefold()))
    kept = {f'{owner}/{old}': new for (owner, old), new in new_names.items() if new != old}
    rows = [f'{kind} {number}{f" ({was})" if was else ""} of the project the bank was made for: {used[kind, number]} plays '
            + (f'go to {now}' if now else 'keep it, this project has no class of that name')
            for (kind, number, was), now in sorted(notes.items(), key=lambda row: (row[0][0], row[0][1])) if used[kind, number]]
    rows += [f'{kind} {number}: {count} plays go to the master bus, the project the bank was made for has no such bus'
             for (kind, number), count in sorted(used.items()) if kind == 'bus' and any(b.rows and number not in b.rows[0] for b in banks)]
    rows += [f'{count} groups of sounds are written without their {what}: the sound library of this game has no such setting'
             for what, count in sorted(lost.items())]
    return {'bank': name, 'events': len(blobs), 'sources': len(by_content), 'kept_under_new_name': kept, 'rows': rows,
            'fitted': sum(used[key] for key in used if key[0] == 'bus')}
