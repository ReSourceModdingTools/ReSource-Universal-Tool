"""Titanfall 2 Miles project, bank, stream and native event metadata."""

from pathlib import Path
from functools import lru_cache
import math, mmap, struct

import audio_profiles

TF2_STEAM_APP = audio_profiles.profile('tf2')['steam_app']


def steam_install(app=TF2_STEAM_APP):
    """Locate an installed Steam app from the Steam registry path and every library folder."""
    import re, os

    roots = []
    try:
        import winreg

        for hive, key, name in (
            (winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam', 'SteamPath'),
            (winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\WOW6432Node\Valve\Steam', 'InstallPath'),
        ):
            try:
                with winreg.OpenKey(hive, key) as handle:
                    roots.append(Path(winreg.QueryValueEx(handle, name)[0]))
            except OSError:
                pass
    except ImportError:
        pass
    libraries = []
    for root in roots:
        vdf = root / 'steamapps' / 'libraryfolders.vdf'
        if vdf.is_file():
            text = vdf.read_text(encoding='utf-8', errors='replace')
            libraries += [Path(m.replace('\\\\', '\\')) for m in re.findall(r'"path"\s+"([^"]+)"', text)]
        libraries.append(root)
    for library in dict.fromkeys(libraries):
        manifest = library / 'steamapps' / f'appmanifest_{app}.acf'
        if manifest.is_file():
            found = re.search(r'"installdir"\s+"([^"]+)"', manifest.read_text(encoding='utf-8', errors='replace'))
            if found and (library / 'steamapps' / 'common' / found.group(1)).is_dir():
                return library / 'steamapps' / 'common' / found.group(1)
    return None


DEFAULT_ROOT = steam_install() or Path.home()
NONE = 0xFFFFFFFF


def version(path):
    with Path(path).open('rb') as f:
        header = f.read(8)
    return struct.unpack_from('<I', header, 4)[0] if len(header) == 8 else None


def u16(d, p):
    return struct.unpack_from('<H', d, p)[0]


def u32(d, p):
    return struct.unpack_from('<I', d, p)[0]


def f32(d, p):
    return struct.unpack_from('<f', d, p)[0]


def text(d, p):
    if not 0 <= p < len(d):
        raise ValueError('Titanfall 2 string lies outside its section.')
    end = d.find(b'\0', p, min(p + 4096, len(d)))
    if end < 0:
        raise ValueError('Unterminated Titanfall 2 Miles string.')
    return d[p:end].decode('utf-8')


def read_project(path):
    d = Path(path).read_bytes()
    if d[:8] != b'JRPC\r\0\0\0':
        raise ValueError('Expected a Titanfall 2 Miles project.')
    strings = u32(d, 0x10)
    languages = tuple(text(d, strings + u32(d, u32(d, 0x80) + 4 * i)) for i in range(u32(d, 0x88)))
    banks = tuple((text(d, strings + u32(d, u32(d, 0x60) + 4 * i)), 0) for i in range(u32(d, 0x9C)))
    return u32(d, 0xA0), languages, banks


def read_bank(path, build_tag, language_count, expected_banks):
    path = Path(path)
    with path.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as d:
        if d[:8] != b'KNBC\r\0\0\0':
            raise ValueError('Expected a Titanfall 2 Miles bank.')
        if u32(d, 0xBC) != build_tag:
            raise ValueError('Titanfall 2 project and bank build tags differ.')
        name = path.stem
        slot = next((i for i, (n, _) in enumerate(expected_banks) if n.casefold() == name.casefold()), None)
        if slot is None:
            raise ValueError('The selected project does not declare this bank.')
        events = tuple(text(d, u32(d, 0x70) + u32(d, u32(d, 0x60) + 8 * i)) for i in range(u32(d, 0xA8)))
        metadata = tuple(tuple((0, 0) for _ in range(language_count + 1)) for _ in range(u32(d, 0xA4)))
        return name, u32(d, 0xC), slot, u32(d, 0xA0), events, metadata


def stream_file(folder, bank_name, stem, language, patch, build_tag, expected, inspect_header=True):
    path = Path(folder) / (bank_name + '_' + stem + (f'_patch_{patch}' if patch else '') + '.mstr')
    if not path.is_file():
        return None
    if inspect_header:
        with path.open('rb') as f:
            h = f.read(32)
        if (
            len(h) != 32
            or h[:6] != b'RTSC\x02\0'
            or struct.unpack_from('<h', h, 6)[0] != language
            or u32(h, 12) != patch
            or u32(h, 16) != build_tag
        ):
            raise ValueError(f'{path.name} does not match the Titanfall 2 project and language.')
    return path


def project_hierarchy(path):
    build, languages, banks = read_project(path)
    d = Path(path).read_bytes()
    strings = u32(d, 0x10)
    name = lambda ref: None if ref == NONE else text(d, strings + ref)
    buses = []
    for i in range(u32(d, 0x98)):
        at = u32(d, 0x20) + i * 0xB0
        effects = []
        ref = u32(d, at + 0x30)
        if ref != NONE:
            cursor = u32(d, 0x40) + ref
            while True:  # ends on the chain's last flag
                if cursor + 8 > len(d):
                    raise ValueError('Unterminated Titanfall 2 DSP chain.')
                processor, count, last, flags = struct.unpack_from('<IHBB', d, cursor)
                properties = [
                    dict(id=prop, reference=expr, literal=value)
                    for prop, expr, value in struct.iter_unpack('<IIf', d[cursor + 8 : cursor + 8 + 12 * count])
                ]
                effects.append(dict(processor=name(processor), properties=properties, native_flags=flags))
                cursor += 8 + 12 * count
                if last:
                    break
        sends = [
            dict(bus=u16(d, at + 0x42 + 2 * j), gain_db=f32(d, at + 0x54 + 4 * j))
            for j in range(7)
            if u16(d, at + 0x42 + 2 * j) != 0xFFFF
        ]
        buses.append(
            dict(
                index=i,
                name=name(u32(d, at)),
                parent=u16(d, at + 0x40),
                alias=bool(d[at + 0xAD]),
                channels=d[at + 4],
                route_gain_db=f32(d, at + 0x74),
                submix_gain_db=f32(d, at + 0x50),
                additional_outputs=sends,
                effects=effects,
                effect_controller_offset=u32(d, at + 0x38),
            )
        )
    controllers = []
    for i in range(u32(d, 0x94)):
        at = u32(d, 8) + i * 0x1C
        controllers.append(
            dict(
                index=i,
                name=name(u32(d, at)),
                minimum=f32(d, at + 4),
                maximum=f32(d, at + 8),
                default=f32(d, at + 12),
                native_type=d[at + 0x1B],
            )
        )
    # The legacy priority/mix-state tables are not v40 voice-class records.
    voices = []
    mix_states = []
    for i in range(u32(d, 0x90)):
        entry = u32(d, 0x50) + 8 * i
        mix_states.append(dict(index=i, name=name(u32(d, entry)), native_offset=u32(d, entry + 4)))
    return dict(
        path=str(path),
        build_tag=build,
        languages=languages,
        banks=banks,
        buses=buses,
        controllers=controllers,
        voices=voices,
        format_version=13,
        mix_states=mix_states,
    )


def source_names(path):
    with Path(path).open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as d:
        base, strings = u32(d, 0x40), u32(d, 0x70)
        return tuple((text(d, strings + u32(d, base + i * 8)), i) for i in range(u32(d, 0xA0)))


class SourceReader:
    def __init__(self, catalog, data, project=None):
        self.catalog = catalog
        self.data = data
        self.sources = {}
        self.source_index = None

    def source(self, name):
        from reaudition_stock_import import StockSource, safe_alias

        d = self.data
        c = self.catalog
        base = u32(d, 0x40)
        if self.source_index is None:
            self.source_index = {n.casefold(): i for n, i in source_names(c.bank)}
        index = self.source_index[name.casefold()]
        ref, tag = struct.unpack_from('<II', d, base + 8 * index)
        locale = c.languages.index(c.language) if tag & 0x80000000 else -1
        local = u32(d, 0x9C)
        pool = u32(d, 0x48)
        if locale >= 0:
            pool += ((locale - 1) * local + u32(d, 0xA0)) * 0x58
        at = pool + (tag & 0x7FFFFFFF) * 0x58
        name = text(d, u32(d, 0x70) + ref)
        total, resident, frames = u32(d, at + 0x28), u32(d, at + 0x30), u32(d, at + 0x34)
        prefix, tail = struct.unpack_from('<QQ', d, at + 0x38)
        alias = safe_alias(name, self.sources, source=True)
        self.sources[alias] = StockSource(
            name,
            index,
            at,
            locale,
            u16(d, at + 0x52),
            d[at + 0x19],
            d[at + 0x18],
            0,
            total,
            resident,
            frames,
            u16(d, at + 0x14),
            prefix,
            tail,
            0,
            0,
        )
        return alias


def extract_source(catalog, descriptor, output, for_preview=False):
    suffix = '.bcf' if descriptor.codec == 2 else '.wav'
    output = Path(output).with_suffix(suffix)
    if output.exists():
        raise FileExistsError(output)
    candidates = []
    if not 0 <= descriptor.patch < len(catalog.patches):
        raise ValueError('Titanfall 2 source refers to an unavailable stream patch.')
    for pair in (catalog.patches[descriptor.patch],):
        path = pair.base if descriptor.language == -1 else pair.localized
        if path is None:
            continue
        with path.open('rb') as f:
            header = f.read(32)
            resident_extent = u32(header, 8)
            if descriptor.prefix_offset + descriptor.resident_bytes > resident_extent:
                continue
            f.seek(descriptor.prefix_offset)
            head = f.read(24)
            if descriptor.codec == 2 and (
                head[:4] != b'1FCB'
                or u16(head, 6) != descriptor.sample_rate
                or u32(head, 8) != descriptor.decoded_frames
                or u32(head, 16) != descriptor.total_bytes
            ):
                continue
            if descriptor.codec == 1 and head[:4] != b'RIFF':
                continue
            f.seek(descriptor.prefix_offset)
            data = f.read(descriptor.resident_bytes)
            if len(data) < descriptor.total_bytes:
                f.seek(resident_extent + descriptor.stream_offset)
                data += f.read(descriptor.total_bytes - len(data))
            if len(data) == descriptor.total_bytes and data not in candidates:
                candidates.append(data)
    if len(candidates) != 1:
        raise ValueError(f'{descriptor.name}: cannot uniquely resolve its complete Titanfall 2 stream payload.')
    output.write_bytes(candidates[0])
    return output


def inspect_event(catalog, event_name):
    from miles_v13_import import LegacyBank
    from reaudition_stock_import import StockImport, safe_alias

    legacy = LegacyBank(catalog.bank)
    data = legacy.data
    reader = SourceReader(catalog, data)
    project = project_hierarchy(catalog.project)
    bus_names = {b['name']: b['index'] for b in project['buses']}
    events = {}
    names = {}
    notes = []
    pending = [event_name]

    def selector(node):
        if node['kind'] == 'silence':
            return dict(selection='silence', native=node)
        if node['kind'] == 'dynamic_source':
            return dict(
                selection='dynamic_source', source_name=node['name'], expression=node['expression'], native=node
            )
        if node['kind'] == 'source':
            alias = reader.source(node['name'])
            return dict(selection='source', source=alias, source_name=node['name'])
        return dict(
            selection=(
                'switch'
                if node['kind'] == 'switch'
                else {0: 'random', 1: 'avoid_last', 2: 'sequence', 3: 'shuffle'}.get(node.get('mode'), 'native')
            ),
            children=[selector(n) for n in node.get('children', [])],
            native=node,
        )

    while pending:
        name = pending.pop()
        index = legacy.events.get(name.casefold())
        if index is None:
            continue
        actual = catalog.events[index]
        alias = safe_alias(actual, names)
        if actual in names.values():
            continue
        names[alias] = actual
        actions = []
        events[alias] = dict(actions=actions)
        p = legacy.event_data + u32(data, legacy.directory + 8 * index + 4)
        start = p
        while True:  # ends on the record's last flag; every action advances at least 4 bytes
            if p >= len(data):
                raise ValueError('Unterminated Titanfall 2 event record.')
            kind = data[p] & 15
            last = data[p] & 16
            size = 4 if kind == 10 else data[p + 1] * 4
            if size < 4 or p + size > len(data):
                raise ValueError('Invalid Titanfall 2 event record extent.')
            record = data[p : p + size]
            row = dict(action='native_action', native_opcode=kind, native_offset=p - start, raw_hex=record.hex())
            try:
                if kind == 0:
                    original = legacy.play(record)
                    routes = []
                    for ri, r in enumerate(original['routes']):
                        route = dict(
                            bus=bus_names.get(r['bus']),
                            bus_name=r['bus'],
                            route_index=ri,
                            route_kind=r['kind'],
                            spatial=not bool(r['flags'] & 0x4000),
                            channel_matrix=r['pairs'],
                        )
                        if 'gain' in r:
                            route.update(
                                linear_gain=r['gain'], gain_db=20 * math.log10(r['gain']) if r['gain'] > 0 else None
                            )
                        if 'expression' in r:
                            route['gain_expression'] = r['expression']
                        routes.append(route)
                    row.update(
                        action='play',
                        groups=[dict(index=0, layers=[dict(index=0, selector=selector(original['selector']))])],
                        routes=routes,
                        effects=original['filters'],
                        native=original,
                    )
                elif kind == 8 and size >= 12:
                    child = legacy.name(u32(record, 8)).rsplit('/', 1)[-1]
                    pending.append(child)
                    row.update(action='nested_event', events=[child])
                elif kind == 1:
                    row.update(
                        action='set_mix_state',
                        group=legacy.name(u32(record, 4)),
                        state=legacy.name(u32(record, 8)),
                        parameter_count=struct.unpack_from('<H', record, 2)[0],
                    )
                elif kind == 2:
                    row.update(
                        action={0: 'stop', 1: 'target_control', 2: 'target_control', 3: 'seek', 4: 'loop_range'}.get(
                            u32(record, 12), 'target_control'
                        ),
                        target=legacy.name(u32(record, 4)),
                        operation=u32(record, 12),
                        flags=record[8],
                        start_mode=record[2],
                        end_mode=record[3],
                        start_value=struct.unpack_from('<f', record, 16)[0],
                        end_value=struct.unpack_from('<f', record, 20)[0],
                    )
                elif kind == 9:
                    row.update(
                        action='set_controller',
                        controller=legacy.name(u32(record, 16)),
                        delay=struct.unpack_from('<f', record, 4)[0],
                        duration=struct.unpack_from('<f', record, 8)[0],
                        value=struct.unpack_from('<f', record, 12)[0],
                        event_relative=bool(record[2]),
                    )
                elif kind == 10:
                    row['action'] = 'marker'
                else:
                    row['action'] = {
                        1: 'native_settings',
                        2: 'native_target_control',
                        3: 'native_control',
                        4: 'native_control',
                        5: 'native_control',
                        6: 'native_control',
                        7: 'native_control',
                        9: 'set_controller',
                    }.get(kind, 'native_action')
            except (ValueError, IndexError, struct.error) as error:
                notes.append(
                    dict(event=actual, opcode=kind, offset=p - start, reasons=[str(error)], raw_hex=record.hex())
                )
            actions.append(row)
            p += size
            if last:
                break
    root = next((key for key, name in names.items() if name.casefold() == event_name.casefold()), None)
    if root is None:
        raise ValueError('The Titanfall 2 event was not found.')
    return StockImport(root, events, reader.sources, tuple(notes), names)
