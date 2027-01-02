"""The rows of a sound project that a bank names by number: its buses and its voice classes.

A play names the buses of its routes by their row in the project and its voice class by the id of the class. Each build
of the game has its own project, with other rows, so a bank made for one project has to be written again for another:
every number becomes the number of the row with the same name. Some projects store no names. For those the names were
measured once against a project that has them, through the stock events both games have (measure()), and are kept as
data in foundation/profiles/reaudition/sound-projects.json. A new game is a new entry there, made by
`python project_rows.py <project> <its bank> <named project> <its bank>`.
"""

from collections import Counter, defaultdict
from pathlib import Path
import json
import struct
import sys

from bank_states import GROUP, event_records, layout_of, misfit, records
from miles_records import u16, u32

TABLES = Path(__file__).resolve().parents[3] / 'foundation/profiles/reaudition/sound-projects.json'
NONE = 0xFFFFFFFF
BUS_ROW, BUS_PARENT = 0x80, 0x38
CLASS_ID, CLASS_WORD, CLASS_COUNT, CLASS_LIST, CLASS_SWITCH = 0x17, 0x4C, 0x35, 0x78, 0x400
MASTER = 0  # the row of the bus every other one ends in: the only one that is its own parent or has none


def _text(project, ref):
    if ref == NONE:
        return None
    at = u32(project, 0x18) + ref
    return bytes(project[at : project.index(0, at)]).decode('latin-1')


def tables():
    return json.loads(TABLES.read_text(encoding='utf-8'))['projects']


def identity(project):
    """What tells the sound project of one build of the game from that of another: the hash in its header."""
    return f'{u32(project, 0x0C):#010x}'


def read(project, known=None):
    """{hash, buses: [{name, parent}], classes: {id: name}} of a sound project (bytes). Names the project does not store
    come from the entry of its hash in the tables (known: tables())."""
    from miles_v40_pack import voice_class_stride

    base, count = u32(project, 0x28), u32(project, 0xE8)
    buses = [{'name': _text(project, u32(project, base + BUS_ROW * i)), 'parent': u16(project, base + BUS_ROW * i + BUS_PARENT)}
             for i in range(count)]
    table, stride = u32(project, 0x80), voice_class_stride(project) if project[0xF3] else 0
    classes = {project[table + stride * i + CLASS_ID]: _text(project, u32(project, table + stride * i)) for i in range(project[0xF3])}
    found = {'hash': identity(project), 'buses': buses, 'classes': classes}
    entry = next((row for row in (tables() if known is None else known) if row['hash'] == found['hash']), None)
    if entry:
        named(found, entry)
    return found


def named(found, entry):
    """Give the rows of read() the names of a table entry where the project has none of its own."""
    if not any(bus['name'] for bus in found['buses']):
        for bus, row in zip(found['buses'], entry['buses']):
            bus['name'] = row.get('name')
    if len({name for name in found['classes'].values()}) < len(found['classes']):  # names that do not tell the classes apart
        found['classes'] = {int(key): name for key, name in entry['voice_classes'].items()}


def source(path, game, known=None):
    """The table entry of the project a bank file of RUT was made for, or None when that is the project of its game.
    A bank has the layout of plays of the build it was made for (bank_states.layout()), and each entry says which it has."""
    if not misfit(path, game):
        return None
    size = layout_of(path)[0]
    rows = [row for row in (tables() if known is None else known) if int(row['group'], 16) == size]
    if len(rows) != 1:
        raise ValueError(f'{Path(path).name} was made for another build of the game, and the sound project of that build is '
                         f'{"not known" if not rows else "one of several"} (foundation/profiles/reaudition/sound-projects.json)')
    return rows[0]


def maps(entry, target):
    """(buses, classes, notes) to write a bank of the project of a table entry for the project `target` (read()).
    buses: {row there: row here}; a bus this project lacks goes to the nearest bus above it that it has, at last to the
    master. classes: {id there: id here}; a class without a name here is not in it and keeps its id.
    notes: {(kind, number, name or None): the name of what it became, None for a class that stays}."""
    here = {}
    for index, bus in enumerate(target['buses']):
        if bus['name']:
            here.setdefault(bus['name'].casefold(), index)
    buses, notes = {}, {}
    for index, bus in enumerate(entry['buses']):
        at, seen = index, set()
        while at not in seen and (entry['buses'][at].get('name') or '').casefold() not in here:
            seen.add(at)
            at = entry['buses'][at]['parent'] if entry['buses'][at]['parent'] < len(entry['buses']) else at
        name = (entry['buses'][at].get('name') or '').casefold()
        buses[index] = here.get(name, MASTER)
        if at != index or name not in here:
            notes['bus', index, bus.get('name')] = target['buses'][buses[index]]['name']
    ids = {name.casefold(): key for key, name in target['classes'].items() if name}
    classes = {}
    for key, name in entry['voice_classes'].items():
        if name and name.casefold() in ids:
            classes[int(key)] = ids[name.casefold()]
        else:
            notes['voice class', int(key), name] = None
    return buses, classes, notes


def routes(play):
    """The places of the bus numbers of a play."""
    at = 4 * u16(play, 0x6E)
    for _ in range((play[6] & 15) + 1):
        yield at + 4
        at += 16 + 8 * (u16(play, at + 2) & 0xFFF)


def class_places(play):
    """(place, bytes) of the voice class ids of a play: the one it has, or the ones it chooses from."""
    if u32(play, 0x7C) & CLASS_SWITCH:
        at = 4 * u16(play, CLASS_LIST)
        return [(at + i, 1) for i in range(play[CLASS_COUNT])]
    return [(CLASS_WORD, 4)]


def fitted(raw, buses, classes, used):
    """The actions of an event (plays as bank_states.GROUP) with the numbers of maps(). used counts (kind, number) it met."""
    raw = bytearray(raw)
    for at, opcode, size in records(bytes(raw)):
        if opcode:
            continue
        play = raw[at : at + size]
        for place in routes(play):
            number = u32(play, place)
            used['bus', number] += 1
            struct.pack_into('<I', raw, at + place, buses.get(number, MASTER))
        for place, width in class_places(play):
            number = int.from_bytes(play[place : place + width], 'little')
            used['voice class', number] += 1
            if number in classes:
                raw[at + place : at + place + width] = classes[number].to_bytes(width, 'little')
    return bytes(raw)


def _plays(bank):
    """{event name: [play, ...]} of a bank file, each play as bank_states.GROUP."""
    import mmap
    from bank_states import fitted_play

    have = layout_of(bank)
    with Path(bank).open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        strings, out = u32(data, 0x80), {}
        for ref, raw in event_records(data):
            name = bytes(data[strings + ref : data.find(b'\0', strings + ref)]).decode('latin-1')
            out[name] = [fitted_play(raw[at : at + size], have, GROUP) for at, opcode, size in records(raw) if opcode == 0]
    return out


BUS_NAME, BUS_DATA, BUS_LINKS = (0x00, 0x04), (0x30, 0x38), (0x38, 0x3A, 0x3C, 0x3E)  # a row: name, 2 places of data, 4 bus numbers
CONTROLLER_ROW, CONTROLLER_BUS, CONTROLLER_KIND, BUS_LEVEL = 0x2C, 0x24, 0x27, 3


def _bus_facts(project):
    """Per bus of a project what does not depend on its number: (settings, bus numbers it names, controllers that read it).
    settings: the bytes of its row without its name and its bus numbers; of the 2 places of data only whether it has them."""
    base, count = u32(project, 0x28), u32(project, 0xE8)
    read_by = defaultdict(set)
    for i in range(u32(project, 0xE4)):
        at = u32(project, 0x10) + CONTROLLER_ROW * i
        if project[at + CONTROLLER_KIND] == BUS_LEVEL:
            read_by[u16(project, at + CONTROLLER_BUS)].add(_text(project, u32(project, at)))
    facts = []
    for i in range(count):
        row = project[base + BUS_ROW * i : base + BUS_ROW * (i + 1)]
        has = tuple(u32(row, at) != NONE for at in range(*BUS_DATA, 4))
        facts.append(((row[BUS_NAME[1] : BUS_DATA[0]], has, row[BUS_LINKS[-1] + 2 :], frozenset(read_by[i])),
                      tuple(u16(row, at) for at in BUS_LINKS)))
    return facts


def same_buses(project, other, known):
    """{row of project: row of other} for the buses that are the same bus in 2 builds of the game's sound project, from
    known (rows already matched, for example by name) and from what the rows say: a row is the same bus when exactly 1
    unmatched row of the other project has its settings and names the same buses (parent, side chain), or when its
    parent has as many unmatched rows with those settings in both projects: those keep their order. Repeated until
    nothing more is found; a row that fits no rule is left out (a bus only 1 of the builds has, or a changed one)."""
    mine, theirs, found = _bus_facts(project), _bus_facts(other), dict(known)
    none = 0xFFFF

    def fits(i, j, used):
        if mine[i][0] != theirs[j][0]:
            return False
        for a, b in zip(mine[i][1], theirs[j][1]):
            if (a == none) != (b == none) or a != none and a < len(mine) and (
                    found[a] != b if a in found else a != i and b in used):
                return False
        return True

    while True:
        before, used = len(found), set(found.values())
        for i in range(len(mine)):
            if i not in found:
                fitting = [j for j in range(len(theirs)) if j not in used and fits(i, j, used)]
                if len(fitting) == 1:
                    found[i] = fitting[0]
                    used.add(fitting[0])
        groups, others = defaultdict(list), defaultdict(list)
        for i, (settings, links) in enumerate(mine):
            if i not in found and links[0] in found:
                groups[found[links[0]], settings, tuple(found.get(a, -1) if a != none else none for a in links[1:])].append(i)
        for j, (settings, links) in enumerate(theirs):
            if j not in used:
                others[links[0], settings, links[1:]].append(j)
        for key, rows in groups.items():
            if len(rows) == len(others.get(key, ())):
                found.update(zip(rows, others[key]))
        if len(found) == before:
            return found


def measure(project, bank, named_project, named_bank):
    """The table entry of a project without names: each bus and voice class gets the name of the row of a project with
    names that the most stock events both games have use in its place. agree/of: how many of those events say so.
    A bus no common event uses gets the name of the row that is the same bus by its settings and place (same_buses():
    by = 'row')."""
    there, here = read(Path(project).read_bytes(), ()), read(Path(named_project).read_bytes(), ())
    mine, theirs = _plays(bank), _plays(named_bank)
    votes = {'bus': defaultdict(Counter), 'class': defaultdict(Counter)}
    for name in mine.keys() & theirs.keys():
        if len(mine[name]) != len(theirs[name]):
            continue
        for a, b in zip(mine[name], theirs[name]):
            ra, rb = list(routes(a)), list(routes(b))
            if len(ra) == len(rb):
                for x, y in zip(ra, rb):
                    votes['bus'][u32(a, x)][u32(b, y)] += 1
            ca, cb = class_places(a), class_places(b)
            if len(ca) == len(cb):
                for (x, w), (y, _) in zip(ca, cb):
                    votes['class'][int.from_bytes(a[x : x + w], 'little')][int.from_bytes(b[y : y + w], 'little')] += 1
    buses = []
    for index, bus in enumerate(there['buses']):
        row = {'parent': bus['parent']}
        if seen := votes['bus'].get(index):
            best, count = seen.most_common(1)[0]
            if best < len(here['buses']) and here['buses'][best]['name']:
                row.update(name=here['buses'][best]['name'], agree=count, of=sum(seen.values()))
        buses.append(row)
    names = {bus['name'].casefold(): index for index, bus in reversed(list(enumerate(here['buses']))) if bus['name']}
    known = {index: names[row['name'].casefold()] for index, row in enumerate(buses) if 'name' in row}
    for index, match in same_buses(Path(project).read_bytes(), Path(named_project).read_bytes(), known).items():
        if 'name' not in buses[index] and here['buses'][match]['name']:
            buses[index].update(name=here['buses'][match]['name'], by='row')
    classes, agreed = {}, {}
    for key in sorted(there['classes']):
        if seen := votes['class'].get(key):
            best, count = seen.most_common(1)[0]
            if here['classes'].get(best):
                classes[str(key)] = here['classes'][best]
                agreed[str(key)] = [count, sum(seen.values())]
    return {'hash': there['hash'], 'group': f'{layout_of(bank)[0]:#x}', 'measured_against': here['hash'],
            'common_events': len(mine.keys() & theirs.keys()), 'buses': buses, 'voice_classes': classes, 'voice_class_agree': agreed}


if __name__ == '__main__':
    entry = measure(*sys.argv[1:5])
    try:
        data = json.loads(TABLES.read_text(encoding='utf-8'))
    except OSError:
        data = {'about': 'Names of the buses and voice classes of sound projects that store none, measured by '
                         'modules/ReAudition/audio_authoring/project_rows.py measure(). Read by project_rows.read() and source(). '
                         'hash: the word at 0x0C of audio.mprj. group: the bytes of a group of a play in the banks of that build '
                         '(bank_states.layout()). agree/of: the stock events both games have that use the named row in its place.',
                'projects': []}
    data['projects'] = [row for row in data['projects'] if row['hash'] != entry['hash']] + [entry]
    TABLES.parent.mkdir(parents=True, exist_ok=True)
    TABLES.write_text(json.dumps(data, indent=1) + '\n', encoding='utf-8', newline='\n')
    named_buses = sum('name' in row for row in entry['buses'])
    print(f"{entry['hash']}: {named_buses} of {len(entry['buses'])} buses and {len(entry['voice_classes'])} voice classes named from "
          f"{entry['common_events']} common events")
