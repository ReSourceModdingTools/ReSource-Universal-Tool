"""Lossless native Titanfall 2 bank compilation from retained action records.

Original selector, expression, DSP, source and language pools stay intact.
Event directory and action streams are rebuilt with their original references.
"""

from pathlib import Path
from rut_scratch import TemporaryDirectory
from dataclasses import replace
import json, shutil, struct, math, wave
import audio_profiles  # noqa: F401  (finds the shared scripts)
import rut_scratch
from reaudition_tf2 import read_project, read_bank, u32, text, version


def append(buffer, payload, alignment=4):
    buffer.extend(b'\0' * (-len(buffer) % alignment))
    offset = len(buffer)
    buffer.extend(payload)
    return offset


# Native v13 field widths: a 16-bit channel mask, a u16 sample rate, and an action
# length byte counted in 4-byte words.
CHANNEL_MASK_BITS = 16
RATE_FIELD_MAX = 0xFFFF
ACTION_BYTES_MAX = 0xFF * 4


def records(bank, index):
    start = u32(bank, 0x68) + u32(bank, u32(bank, 0x60) + 8 * index + 4)
    cursor = start
    result = []
    while cursor < len(bank):  # ends on the last flag; every action advances at least 4 bytes
        opcode = bank[cursor] & 15
        last = bank[cursor] & 16
        size = 4 if opcode == 10 else bank[cursor + 1] * 4
        if size < 4 or cursor + size > len(bank):
            raise ValueError('Invalid native Titanfall 2 action length.')
        result.append(bytes(bank[cursor : cursor + size]))
        cursor += size
        if last:
            return result
    raise ValueError('Unterminated native Titanfall 2 action stream.')


def source_context(spec, stock_project):
    contexts = {
        (r.get('native13_project'), r.get('native13_bank'))
        for r in spec.get('events', {}).values()
        if r.get('native13_bank')
    }
    if len(contexts) > 1:
        raise ValueError('A native Titanfall 2 bank can retain records from one source bank at a time.')
    if contexts:
        project, bank = next(iter(contexts))
        return Path(project), Path(bank)
    project = Path(stock_project)
    return project, project.parent / 'general.mbnk'


def native_authoring(original, project, spec, base):
    """Append authored sources and pools without translating original records."""
    from miles_v40_pack import bink_info, bind_curve

    if spec.get('source_processing'):
        raise ValueError(
            'Titanfall 2 export does not yet compile authored source-processing effects. Original native effects are preserved.'
        )
    if spec.get('dsp', {}).get('buses') or spec.get('dsp', {}).get('irs'):
        raise ValueError(
            'Titanfall 2 export preserves original native bus effects; newly authored DSP buses are not yet supported.'
        )
    if spec.get('game_bindings'):
        raise ValueError('Titanfall 2 script-binding export is not implemented yet.')
    original = bytearray(original)
    project = bytearray(project)

    def pool(data, offset):
        start = u32(data, offset)
        ends = [u32(data, p) for p in range(8, 0x88, 8) if u32(data, p) > start]
        return bytearray(data[start : min(ends, default=len(data))])

    strings = pool(original, 0x70)
    expressions = pool(original, 0x78)
    trees = pool(original, 0x80)
    string_refs = {}
    p = 0
    while p < len(strings):
        end = strings.find(b'\0', p)
        if end < 0:
            break
        try:
            string_refs[strings[p:end].decode('utf-8')] = p
        except UnicodeDecodeError:
            pass
        p = end + 1

    def intern(name):
        if name not in string_refs:
            string_refs[name] = len(strings)
            strings.extend(name.encode('utf-8') + b'\0')
        return string_refs[name]

    count, local = u32(original, 0xA0), u32(original, 0x9C)
    nonlocal_count = count - local
    descriptor_start = u32(original, 0x48)
    descriptors = original[descriptor_start : descriptor_start + nonlocal_count * 0x58]
    local_descriptors = original[
        descriptor_start
        + nonlocal_count * 0x58 : descriptor_start
        + (nonlocal_count + local * u32(project, 0x88)) * 0x58
    ]
    directory = {
        text(original, u32(original, 0x70) + u32(original, u32(original, 0x40) + 8 * i)): u32(
            original, u32(original, 0x40) + 8 * i + 4
        )
        for i in range(count)
    }
    patch = u32(original, 0xA4)
    payload = bytearray(32)
    new_sources = 0
    source_names = {}
    for alias, path in spec.get('sources', {}).items():
        # Native imports use aliases for the authoring tree. Resolve them back
        # to their retained source names before deciding to add a new recording.
        exact = next((n for n in directory if n.casefold() == alias.casefold()), None)
        if exact:
            source_names[alias] = exact
            continue
        file = Path(base) / path
        if file.suffix.casefold() == '.bcf':
            data, frames, rate, _ = bink_info(file, for_preview=True)
            codec = 2
            channels = data[5]
        elif file.suffix.casefold() == '.wav':
            with wave.open(str(file), 'rb') as wav:
                if wav.getsampwidth() != 2:
                    raise ValueError('Titanfall 2 PCM authoring requires signed 16-bit WAVE audio.')
                rate, frames, channels = wav.getframerate(), wav.getnframes(), wav.getnchannels()
            data = file.read_bytes()
            codec = 1
        else:
            raise ValueError('Titanfall 2 authoring accepts WAVE and native Bink Audio sources.')
        if not 1 <= channels <= CHANNEL_MASK_BITS:
            raise ValueError(f'The native source channel mask supports at most {CHANNEL_MASK_BITS} channels.')
        if not 0 < rate <= RATE_FIELD_MAX or not frames:
            raise ValueError('Source exceeds the native Titanfall 2 rate/frame profile.')
        descriptor = bytearray(0x58)
        struct.pack_into(
            '<IHH', descriptor, 0x10, intern(alias), rate, 0xFFFF if channels == 1 else (1 << channels) - 1
        )
        descriptor[0x18:0x1C] = bytes((1, codec, 1, 0))
        struct.pack_into('<I', descriptor, 0x1C, 1000 << 16)
        struct.pack_into('<f', descriptor, 0x20, 1.0)
        struct.pack_into('<IIII', descriptor, 0x28, len(data), 32768, len(data), frames)
        offset = append(payload, data, 16)
        struct.pack_into('<QQ', descriptor, 0x38, offset, 0)
        struct.pack_into('<IIHH', descriptor, 0x48, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFF, patch)
        directory[alias] = nonlocal_count + new_sources
        descriptors.extend(descriptor)
        new_sources += 1
        source_names[alias] = alias
    if new_sources:
        struct.pack_into('<4sHhIIIIII', payload, 0, b'RTSC', 2, -1, len(payload), patch, u32(original, 0xBC), 0, 0, 0)
        source_directory = b''.join(
            struct.pack('<II', intern(name), directory[name]) for name in sorted(directory, key=str.casefold)
        )
        struct.pack_into('<Q', original, 0x40, append(original, source_directory, 8))
        struct.pack_into('<Q', original, 0x48, append(original, descriptors + local_descriptors, 8))
        struct.pack_into('<I', original, 0xA0, count + new_sources)
        metadata = original[u32(original, 0x90) : u32(original, 0x90) + patch * (u32(project, 0x88) + 1) * 4]
        metadata += struct.pack('<I', len(payload)) + b'\0' * (4 * u32(project, 0x88))
        struct.pack_into('<Q', original, 0x30, append(original, b'\0' * ((patch + 1) * 32), 8))
        struct.pack_into('<Q', original, 0x38, append(original, b'\0' * ((patch + 1) * 32), 8))
        struct.pack_into('<Q', original, 0x90, append(original, metadata, 8))
        struct.pack_into('<I', original, 0xA4, patch + 1)
    project_strings = pool(project, 0x10)
    controller_start = u32(project, 8)
    controller_count = u32(project, 0x94)
    controller_rows = bytearray(project[controller_start : controller_start + controller_count * 0x1C])
    controllers = {}
    for i in range(controller_count):
        at = i * 0x1C
        name = text(project, u32(project, 0x10) + u32(controller_rows, at))
        controllers[name.casefold()] = (name, *struct.unpack_from('<ff', controller_rows, at + 4))
    for name, row in spec.get('controllers', {}).items():
        if name.casefold() in controllers:
            raise ValueError(f'Controller {name} already exists in the native project.')
        lo, hi, default = (float(row[k]) for k in ('min', 'max', 'default'))
        if not lo < hi or not lo <= default <= hi or not all(math.isfinite(v) for v in (lo, hi, default)):
            raise ValueError('Invalid native controller range/default.')
        ref = len(project_strings)
        project_strings.extend(name.encode('ascii') + b'\0')
        raw = bytearray(0x1C)
        struct.pack_into('<Ifff', raw, 0, ref, lo, hi, default)
        struct.pack_into('<I', raw, 0x18, 0xFFFF)
        controller_rows.extend(raw)
        controllers[name.casefold()] = (name, lo, hi)
    if spec.get('controllers'):
        struct.pack_into('<Q', project, 8, append(project, controller_rows, 8))
        struct.pack_into('<Q', project, 0x10, append(project, project_strings, 8))
        struct.pack_into('<I', project, 0x94, len(controller_rows) // 0x1C)
    buses = {}
    for i in range(u32(project, 0x98)):
        ref = u32(project, u32(project, 0x20) + i * 0xB0)
        buses[i] = text(project, u32(project, 0x10) + ref)
    used = set()

    def curve(binding, label, offset=0.0):
        return bind_curve(expressions, binding, controllers, used, intern, (-96, 24), label, offset)

    def selector(layer):
        if isinstance(layer, str):
            layer = {'source': layer}
        container = spec.get('containers', {}).get(layer.get('container'))
        if container:
            layer = {**container, **layer}
        variants = layer.get('variants')
        if variants is None:
            source = layer.get('source')
            if source not in source_names:
                raise ValueError(f'Missing source {source}.')
            node = bytearray(40)
            node[0] = 1
            node[1] = 100
            struct.pack_into('<II', node, 0x20, intern(source_names[source]), 0xFFFFFFFF)
            return append(trees, node), layer
        if not 1 <= len(variants) <= 255:
            raise ValueError('A Titanfall 2 random container needs 1 to 255 source choices.')
        start = len(trees)
        mode = {'random': 0, 'avoid_last': 1, 'sequence': 2, 'shuffle': 3}.get(layer.get('selection', 'random'))
        if mode is None:
            raise ValueError('Controller switches require retained native selector records in this compiler.')
        trees.extend(struct.pack('<BBBBI', 0, 100, mode, len(variants), 0) + b'\0' * (4 * len(variants)))
        for i, name in enumerate(variants):
            child, _ = selector({'source': name})
            struct.pack_into('<I', trees, start + 8 + 4 * i, child - start)
            trees[child + 1] = int(layer.get('weights', [100] * len(variants))[i])
        return start, layer

    def compile_action(action):
        if action.get('action') == 'native13':
            return [bytearray.fromhex(action['record_hex'])]
        if 'event' in action:
            return [
                bytearray(
                    struct.pack(
                        '<BBBBII',
                        8,
                        3,
                        0,
                        0,
                        0,
                        intern('/' + text(original, u32(original, 0x10)) + '/' + action['event']),
                    )
                )
            ]
        kind = action.get('action')
        if kind in ('stop', 'seek', 'break', 'loop_range'):
            operation = {'stop': 0, 'seek': 3, 'break': 4, 'loop_range': 4}[kind]
            mode = 2 if kind in ('seek', 'loop_range') else 0
            flags = 0x40 | (0x20 if kind == 'break' else 0x26 if kind == 'loop_range' else 0)
            repeats = action.get('plays', 1)
            repeats = 0 if repeats == 'forever' else repeats
            first = action.get('time_ms', action.get('start_ms', action.get('fade_ms', 0)))
            return [
                bytearray(
                    struct.pack(
                        '<BBBBIBBhIff',
                        2,
                        6,
                        mode,
                        mode,
                        intern('/' + text(original, u32(original, 0x10)) + '/' + action['target']),
                        flags,
                        0,
                        repeats if kind in ('break', 'loop_range') else 0,
                        operation,
                        first,
                        action.get('end_ms', 0),
                    )
                )
            ]
        if kind == 'marker':
            return [bytearray((10, 0, 0, 0))]
        if kind == 'set_controller':
            return [
                bytearray(
                    struct.pack(
                        '<BBBBfffII', 9, 6, 0, 0, 0.0, 0.0, float(action['value']), intern(action['controller']), 0
                    )
                )
            ]
        if kind == 'set_mix_state':
            return [bytearray(struct.pack('<BBHII', 1, 3, 0, intern(action['group']), intern(action['state'])))]
        if kind:
            raise ValueError(
                f'Native authoring for {kind} is not implemented; retain its native13 record for a lossless export.'
            )
        result = []
        for layer in action.get('layers', []):
            source, settings = selector(layer)
            routes = [action, *action.get('sends', [])]
            raw = bytearray(0x8C)
            for off in (0x18, 0x1C, 0x20):
                struct.pack_into('<f', raw, off, 1.0)
            for off in (0x24, 0x28, 0x2C, 0x30, 0x44, 0x74):
                struct.pack_into('<I', raw, off, 0xFFFFFFFF)
            struct.pack_into('<I', raw, 0x3C, source)
            plays = action.get('plays', settings.get('plays', 1))
            plays = 0 if plays == 'forever' else plays
            struct.pack_into('<H', raw, 0x38, plays)
            raw[0x3A] = len(routes) - 1
            # A Play has 1 volume in dB (0x5C) and 1 factor on it (0x18). 0x50 is its LFE level, not a volume.
            level, layer_level = float(action.get('gain_db', 0)), float(settings.get('gain_db', 0))
            level_curve, layer_curve = action.get('rtpc', {}).get('gain_db'), settings.get('gain_rtpc')
            if level_curve and layer_curve:
                raise ValueError('A Titanfall 2 Play has 1 volume curve: give it to the action or to its layer, not to both.')
            struct.pack_into('<f', raw, 0x5C, level)
            if not layer_curve:
                struct.pack_into('<f', raw, 0x18, 10 ** (layer_level / 20))
            struct.pack_into('<f', raw, 0x58, float(action.get('pitch_st', 0)))
            struct.pack_into('<f', raw, 0x54, float(action.get('start_delay_ms', 0)))
            for ri, route in enumerate(routes):
                bus = route.get('bus', 0)
                bus = buses.get(bus, bus)
                if not isinstance(bus, str):
                    raise ValueError('Choose an existing Titanfall 2 bus.')
                pairs = route.get('channel_matrix', [])
                flags = len(pairs) | (0 if route.get('spatial') else 0x4000)
                gain = float(route.get('route_gain_db', 0) if ri == 0 else route.get('gain_db', 0))
                if route.get('gain_rtpc'):
                    raw.extend(
                        struct.pack(
                            '<BBHII',
                            route.get('route_kind', 2),
                            ri,
                            flags | 0x8000,
                            intern(bus),
                            curve(route['gain_rtpc'], 'route gain', gain),
                        )
                    )
                else:
                    raw.extend(
                        struct.pack('<BBHIf', route.get('route_kind', 2), ri, flags, intern(bus), 10 ** (gain / 20))
                    )
                for pair in pairs:
                    raw.extend(struct.pack('<If', pair['code'], pair['gain']))
            parameter_flags = 0
            if level_curve:
                struct.pack_into('<I', raw, 0x5C, curve(level_curve, 'action gain', level))
                parameter_flags |= 1
            elif layer_curve:
                struct.pack_into('<I', raw, 0x5C, curve(layer_curve, 'layer gain', layer_level + level))
                parameter_flags |= 1
            struct.pack_into('<I', raw, 0x88, parameter_flags)
            if len(raw) > ACTION_BYTES_MAX:
                raise ValueError('A native Titanfall 2 Play action exceeds its record length field.')
            raw[0] = 0
            raw[1] = len(raw) // 4
            result.append(raw)
        return result

    native_spec = dict(
        spec,
        events={
            name: dict(
                event,
                actions=[
                    dict(action='native13', record_hex=raw.hex())
                    for action in event.get('actions', [])
                    for raw in compile_action(action)
                ],
            )
            for name, event in spec.get('events', {}).items()
        },
    )
    struct.pack_into('<Q', original, 0x70, append(original, strings, 8))
    struct.pack_into('<Q', original, 0x78, append(original, expressions, 8))
    struct.pack_into('<Q', original, 0x80, append(original, trees, 8))
    return original, project, native_spec, bytes(payload) if new_sources else None, patch


def compile_bank(project, bank, spec, base):
    original = Path(bank).read_bytes()
    build, languages, banks = read_project(project)
    bank_name, _, _, _, names, _ = read_bank(bank, build, len(languages), banks)
    streams = {name: list(records(original, i)) for i, name in enumerate(names)}
    original, project_data, spec, new_stream, patch = native_authoring(original, Path(project).read_bytes(), spec, base)
    strings_at = u32(original, 0x70)
    strings_end = u32(original, 0x78)
    strings = bytearray(original[strings_at:strings_end])
    references = {name: u32(original, u32(original, 0x60) + 8 * i) for i, name in enumerate(names)}
    compiled = []
    for authored, event in spec.get('events', {}).items():
        if not event.get('included', True):
            continue
        target = event.get('native13_event', authored)
        actions = []
        for action in event.get('actions', []):
            if action.get('action') != 'native13':
                raise ValueError(f'{authored}: an action was not compiled to a native Titanfall 2 record.')
            raw = bytearray.fromhex(action['record_hex'])
            if len(raw) < 4 or len(raw) % 4 or (raw[0] & 15 != 10 and raw[1] * 4 != len(raw)):
                raise ValueError(f'{authored}: native action header and record size disagree.')
            if raw[0] & 15 == 10 and len(raw) != 4:
                raise ValueError('A native marker record is four bytes.')
            raw[0] &= ~0x10
            actions.append(raw)
        if not actions:
            raise ValueError(f'{authored}: no native actions were supplied.')
        actions[-1][0] |= 0x10
        streams[target] = actions
        compiled.append(target)
        if target not in references:
            references[target] = len(strings)
            strings.extend(target.encode('utf-8') + b'\0')
    data = bytearray(original)
    event_data = bytearray()
    directory = bytearray()
    for name in sorted(streams, key=str.casefold):
        offset = append(event_data, b''.join(streams[name]))
        directory.extend(struct.pack('<II', references[name], offset))
    struct.pack_into('<Q', data, 0x60, append(data, directory, 8))
    struct.pack_into('<Q', data, 0x68, append(data, event_data, 8))
    struct.pack_into('<Q', data, 0x70, append(data, strings, 8))
    struct.pack_into('<I', data, 0xA8, len(streams))
    struct.pack_into('<I', data, 8, len(data))
    return data, project_data, bank_name, compiled, tuple(sorted(streams, key=str.casefold)), new_stream, patch


def build_project(ship, spec, base, out, stock_project=None, *, copy_streams=True):
    project, bank = source_context(spec, stock_project or Path(ship) / 'titanfall_2.mprj')
    data, project_data, name, compiled, names, new_stream, patch = compile_bank(project, bank, spec, base)
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    target_project = out / project.name
    target_bank = out / (name + '.mbnk')
    if target_project.resolve() == project.resolve() or target_bank.resolve() == bank.resolve():
        raise ValueError('Choose an output directory separate from the original Titanfall 2 installation.')
    for file in (target_project, target_bank):
        if file.exists():
            raise FileExistsError(file)
    target_project.write_bytes(project_data)
    target_bank.write_bytes(data)
    copied = []
    if copy_streams:
        for path in bank.parent.glob(name + '_*.mstr'):
            target = out / path.name
            if target.exists():
                raise FileExistsError(target)
            shutil.copyfile(path, target)
            copied.append(str(target))
    if new_stream:
        target = out / f'{name}_stream_patch_{patch}.mstr'
        target.write_bytes(new_stream)
        copied.append(str(target))
    return dict(
        bank=name,
        project=str(target_project),
        bank_file=str(target_bank),
        events=compiled,
        all_events=names,
        streams=copied,
        original_project=str(project),
        original_bank=str(bank),
        format_version=13,
    )


def prepare_import(catalog, name, directory):
    from reaudition_stock_workspace import PreparedStockImport
    from reaudition_stock_import import safe_alias
    from reaudition_tf2 import inspect_event, extract_source

    reconstructed = inspect_event(catalog, name)
    bank = catalog.bank.read_bytes()
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    destination = rut_scratch.make('tf2-import-', directory)
    # Keep the directory after import: it becomes part of the authored project.
    events = {}
    sources = {}
    lookup = {n.casefold(): i for i, n in enumerate(catalog.events)}
    for alias, actual in reconstructed.event_names.items():
        events[alias] = dict(
            actions=[
                dict(action='native13', record_hex=r.hex(), native_opcode=r[0] & 15)
                for r in records(bank, lookup[actual.casefold()])
            ],
            native13_project=str(catalog.project),
            native13_bank=str(catalog.bank),
            native13_event=actual,
            notes='Original native Titanfall 2 action records; pools and dependencies are retained losslessly on native export.',
        )
    for alias, descriptor in reconstructed.sources.items():
        sources[alias] = str(extract_source(catalog, descriptor, destination / alias))
    report = destination / 'native-import.json'
    report.write_text(
        json.dumps(
            dict(
                profile='Titanfall 2',
                project=str(catalog.project),
                bank=str(catalog.bank),
                events=reconstructed.event_names,
            ),
            indent=2,
        )
    )
    return PreparedStockImport(reconstructed.root_event, events, sources, report, 0)


def build_preview(ship, stock, spec, event, **kwargs):
    from reaudition_stock_catalog import load_stock_catalog
    from reaudition_event_preview import build_stock_preview

    project, bank = source_context(spec, stock)
    original = load_stock_catalog(project, bank, 'english')
    directory = TemporaryDirectory(prefix='reverberate-tf2-preview-')
    try:
        result = build_project(ship, spec, Path.cwd(), directory.name, project, copy_streams=False)
        patches = original.patches
        generated = [Path(p) for p in result['streams'] if '_stream_patch_' in Path(p).name]
        if generated:
            from reaudition_stock_catalog import StreamPair

            patches = (*patches, *(StreamPair(p, None) for p in generated))
        catalog = replace(
            original,
            project=Path(result['project']),
            bank=Path(result['bank_file']),
            events=result['all_events'],
            patches=patches,
        )
        session = build_stock_preview(
            project.parent.parent.parent / 'bin' / 'x64_retail', catalog, silent=kwargs.get('silent', False)
        )
        session.directory = directory
        return session
    except Exception:
        directory.cleanup()
        raise
