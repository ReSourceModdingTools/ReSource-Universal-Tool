"""Several sound banks written as 1 bank, with the same events.

The SDK opens at most 32 audio files and each bank takes 3 of them, so the banks of many mods do not fit side by side.
Every table of a bank refers to others by offset or by name (writer: miles_v40_pack.py). Here each event is walked, and
each reference in it is written again for the tables of the new bank. Season 3 plays an event from the bank loaded last
when several have it (r5apex 0x1409AFB70), so the last member wins here too.
"""

from itertools import accumulate
from pathlib import Path
import hashlib
import struct

from bank_states import EXTERNAL, NONE, event_records, free_start, is_authored, moved, references
from bank_states import states as states_of
from miles_records import u32
from miles_v40_pack import add_bank_row, align, append, bank_file, bank_tables, stream_header

SOURCE_ROW, STREAM_HEAD = 0x48, 0x20
PROJECT_BODY = 8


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
    def __init__(self, path):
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
        self.events = {self.text(ref): raw for ref, raw in event_records(data)}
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


def merge(paths, name, slot, bank_hash, languages, out, found=None):
    """Write the banks at paths, in load order, as the bank `name` of project row `slot` into out. Returns a report.

    languages: those of the project, in its order. found: see bank_states.free_start(). 2 of the banks can have the same name:
    each was made without the other. What one of them says about that name is about itself.
    """
    from miles_s3_mod import write_bank_digest

    banks, out = [Bank(path) for path in paths], Path(out)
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
        size, (prefix, _, prefix_at, tail_at) = u32(row, 8), struct.unpack_from('<IIQQ', row, 0x20)
        digest, parts = hashlib.sha256(), []
        for at, length in ((prefix_at, prefix), (bank.resident + tail_at, size - prefix)):
            files[bank.key].seek(at)
            digest.update(files[bank.key].read(length))
            parts.append((bank.key, at, length))
        content = label.casefold(), digest.digest(), row[4:0x13], row[0x14:0x28], row[0x40:]
        if content not in by_content:
            new, number = label, 2
            while new.casefold() in used_names:
                new, number = f'{label}_{bank.key}' + (f'_{number}' if number > 2 else ''), number + 1
            used_names[new.casefold()] = new
            by_content[content] = new, bank, row, parts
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
            for _, number, size in states_of(bytes(raw)):
                sizes[number] = max(size, sizes.get(number, 0))
            blobs[new_names[bank.key, label]] = raw
        starts = [0, *accumulate(sizes[number] for number in range(len(states)))]
        for raw in blobs.values():
            for at, number, _ in list(states_of(bytes(raw))):
                struct.pack_into('<I', raw, at, starts[number])
        directory, data = bytearray(), bytearray()
        for label in sorted(blobs, key=str.casefold):
            directory += struct.pack('<II', intern(label), len(data))
            data += struct.pack('<HH', len(blobs[label]), len(blobs[label])) + blobs[label]
        first_state = free_start(banks[0].path.parent, name, max(1, starts[-1]), found)
        data = moved(directory, data, first_state)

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
        with (out / f'{name}_stream.mstr').open('wb') as stream:
            stream.write(stream_header(-1, resident, build_tag))
            for base, side in ((0, moves[0]), (resident, moves[1])):
                for at, (owner, start, length) in side:
                    stream.write(bytes(base + at - stream.tell()))
                    files[owner].seek(start)
                    stream.write(files[owner].read(length))
                if not base:
                    stream.write(bytes(resident - stream.tell()))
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
    return {'bank': name, 'events': len(blobs), 'sources': len(by_content), 'kept_under_new_name': kept}
