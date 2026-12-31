"""Original Miles 13 bank reader. Names and variable records follow native TF2 Miles consumers."""

from pathlib import Path
import struct

NONE = 0xFFFFFFFF


def u16(d, p):
    return struct.unpack_from('<H', d, p)[0]


def u32(d, p):
    return struct.unpack_from('<I', d, p)[0]


def f32(d, p):
    return struct.unpack_from('<f', d, p)[0]


def sources_of(selector):
    """The source nodes of a selector, at every depth."""
    if 'children' in selector:
        for child in selector['children']:
            yield from sources_of(child)
    elif selector['kind'] != 'silence':
        yield selector


class LegacyBank:
    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        d = self.data
        if u32(d, 4) != 13:
            raise ValueError('Expected Miles version 13')
        self.strings = u32(d, 0x70)
        self.expressions = u32(d, 0x78)
        self.trees = u32(d, 0x80)
        self.filters = u32(d, 0x88)
        self.directory = u32(d, 0x60)
        self.event_data = u32(d, 0x68)
        self.events = {self.name(u32(d, self.directory + 8 * i)).casefold(): i for i in range(u32(d, 0xA8))}
        self.sources = set()
        self.references = set()
        self.controls = None

    def name(self, ref):
        if ref == NONE:
            return None
        if ref & 0x80000000:
            raise ValueError('External Miles name reference')
        p = self.strings + ref
        end = self.data.index(b'\0', p, p + 4096)
        return self.data[p:end].decode('utf-8')

    def records(self, index):
        """(kind, first byte, size) of every action of an event."""
        d = self.data
        p = self.event_data + u32(d, self.directory + 8 * index + 4)
        while p + 4 <= len(d):
            kind = d[p] & 15
            size = 4 if kind == 10 else d[p + 1] * 4
            if not size or p + size > len(d):
                raise ValueError('Invalid native action size')
            yield kind, p, size
            if d[p] & 16:
                return
            p += size
        raise ValueError('Unterminated native event')

    def idle(self, action):
        """Whether a control changes nothing: it resumes what no event pauses, or sets a group to the only value
        that any event gives it."""
        d = self.data
        if self.controls is None:
            self.controls = {}
            for index in self.events.values():
                for kind, p, size in self.records(index):
                    if kind == 1 and size == 12:
                        self.controls.setdefault(u32(d, p + 4), set()).add(u32(d, p + 8))
                    elif kind == 2 and size == 24 and u32(d, p + 12) == 1:
                        self.controls['pause'] = True
        if action['action'] == 'null_child':
            return True
        if action['action'] == 'transport':
            return action['operation'] == 2 and 'pause' not in self.controls
        if action['action'] == 'named_control':
            return len(self.controls[u32(bytes.fromhex(action['nativeBytes']), 4)]) == 1
        return False

    def expression(self, ref):
        if ref == NONE:
            return None
        if ref & 0x80000000:
            raise ValueError('External Miles expression reference')
        p = self.expressions + ref
        d = self.data
        count = d[p]
        length = 8 + 24 * count if count else 16
        return dict(bytes=d[p : p + length].hex(), controller=self.name(u32(d, p + 4)))

    def selector(self, base, offset=0, active=None):
        active = set() if active is None else active
        if offset in active:
            raise ValueError('Cyclic source selector')
        active = active | {offset}
        p = base + offset
        d = self.data
        kind = d[p]
        if kind == 1:
            name = self.name(u32(d, p + 0x20))
            self.sources.add(name)
            if u32(d, p + 0x24) != NONE:
                self.sources.discard(name)
                return dict(
                    kind='dynamic_source',
                    name=name,
                    expression=self.expression(u32(d, p + 0x24)),
                    weight=d[p + 1],
                    nativeBytes=d[p : p + 40].hex(),
                )
            return dict(kind='source', name=name, weight=d[p + 1], nativeBytes=d[p : p + 40].hex())
        if kind == 2:
            return dict(kind='silence', weight=d[p + 1], nativeBytes=d[p : p + 4].hex())
        if kind not in (0, 3):
            raise ValueError(f'Unsupported source selector kind {kind}')
        count = d[p + 3]
        row = dict(
            kind='pool' if kind == 0 else 'switch',
            mode=d[p + 2] & 15,
            flags=d[p + 2] & 0xF0,
            weight=d[p + 1],
            children=[self.selector(base, u32(d, p + 8 + 4 * i), active) for i in range(count)],
            nativeBytes=d[p : p + 8 + 4 * count].hex(),
        )
        if kind == 3:
            row['expression'] = self.expression(u32(d, p + 4))
        return row

    def filter_chain(self, ref):
        if ref == NONE:
            return []
        p = self.filters + ref
        d = self.data
        out = []
        while p + 8 <= len(d):
            count = u16(d, p + 4)
            last = d[p + 6]
            props = []
            for i in range(count):
                at = p + 8 + 12 * i
                expr = u32(d, at + 4)
                props.append(dict(index=u32(d, at), literalWord=u32(d, at + 8), expression=self.expression(expr)))
            out.append(dict(name=self.name(u32(d, p)), properties=props, flags=d[p + 7]))
            p += 8 + 12 * count
            if last:
                return out
        raise ValueError('Unterminated native filter chain')

    def play(self, record):
        flags = u32(record, 0x88)
        d = self.data
        ref = u32(record, 0x3C)
        row = dict(
            prefix=record[:0x8C].hex(),
            selector=self.selector(self.trees + ref),
            expressions={},
            routes=[],
            filters=self.filter_chain(u32(record, 0x44)),
            signalName=self.name(u32(record, 0x74)),
        )
        for off in (0x24, 0x28, 0x2C, 0x30):
            row['expressions'][hex(off)] = self.expression(u32(record, off))
        for bit, off in (
            (1, 0x5C),
            (2, 0x50),
            (4, 0x58),
            (8, 0x6C),
            (16, 0x70),
            (32, 0x54),
            (64, 0x60),
            (128, 0x64),
            (512, 0x68),
        ):
            if flags & bit:
                row['expressions'][hex(off)] = self.expression(u32(record, off))
        p = 0x8C + 8 * record[0x7C]
        for i in range((record[0x3A] & 15) + 1):
            rf = u16(record, p + 2)
            count = rf & 0x3FFF
            route = dict(
                kind=record[p],
                slot=record[p + 1],
                flags=rf & 0xC000,
                bus=self.name(u32(record, p + 4)),
                pairs=[dict(code=u32(record, p + 12 + 8 * j), gain=f32(record, p + 16 + 8 * j)) for j in range(count)],
            )
            if rf & 0x8000:
                route['expression'] = self.expression(u32(record, p + 8))
            else:
                route['gain'] = f32(record, p + 8)
            row['routes'].append(route)
            p += 12 + 8 * count
        return row

    def event(self, name):
        index = self.events[name.casefold()]
        d = self.data
        actions = []
        for kind, p, size in self.records(index):
            if kind == 0:
                actions.append(self.play(d[p : p + size]))
            elif kind == 8 and size == 12:
                child = self.name(u32(d, p + 8))
                if child:
                    child = child.rsplit('/', 1)[-1]
                    self.references.add(child.casefold())
                    actions.append(dict(childEvent=child))
                else:
                    actions.append(dict(action='null_child', nativeBytes=d[p : p + size].hex()))
            elif kind == 10:
                actions.append(dict(action='marker', nativeBytes=d[p : p + size].hex()))
            elif kind == 1 and size == 12:
                actions.append(
                    dict(
                        action='named_control',
                        name=self.name(u32(d, p + 4)),
                        value=self.name(u32(d, p + 8)),
                        nativeBytes=d[p : p + size].hex(),
                    )
                )
            elif kind == 2 and size == 24:
                ref = u32(d, p + 4)
                flags = u32(d, p + 8)
                operation = u32(d, p + 12)
                target = self.name(ref) if flags & 0x40 or (not flags and not operation) else None
                row = dict(
                    action='stop' if operation == 0 and flags == 0x40 and target else 'transport',
                    target=target,
                    reference=ref,
                    flags=flags,
                    operation=operation,
                    fade_ms=f32(d, p + 16),
                    operand=f32(d, p + 20),
                    nativeBytes=d[p : p + size].hex(),
                )
                if not flags and not operation and target and not row['operand']:
                    row['action'] = 'stop_bus'
                actions.append(row)
            else:
                raise ValueError(f'Unsupported Miles13 action opcode {kind}')
        return dict(name=self.name(u32(d, self.directory + 8 * index)), actions=actions)


def compile_play(row, intern, expressions, state_index, used_controllers, chains, axes):
    """Rehouse an original one-voice v13 Play in v40 action/subgroup/layer tables.

    Routing destinations are resolved by the caller's source-project bus adapter.
    Curves retain their native knots, range endpoints, interpolation and boundaries.
    """
    from miles_v13_mix import route_layout, write_voice_class
    from miles_v40_occlusion import partial_occlusion, shifted_gain
    from miles_v40_pack import play_action, append

    prefix = bytes.fromhex(row['prefix'])
    flags = u32(prefix, 0x88)

    def expr(value, lift=0.0):
        if value is None:
            return NONE
        raw = bytearray.fromhex(value['bytes'])
        name = value['controller']
        if lift:
            raw = bytearray(shifted_gain((name, raw), lift)[1])
        if name == 'AutoDistance':
            # Season 3 has no such controller: its own distance curves carry no name.
            struct.pack_into('<I', raw, 4, NONE)
        elif name is not None:
            struct.pack_into('<I', raw, 4, intern(name))
            raw = partial_occlusion(raw, axes.get(name.casefold()))
            used_controllers.add(name)
        return append(expressions, raw, 4)

    def source_node(node):
        if node['kind'] == 'source':
            return intern(node['name']), node['weight']
        # v13 flag 0x80 and v40 bit 3: every pool of the event draws from 1 random number.
        mode = node['mode'] + 1 | (8 if node['flags'] & 0x80 else 0)
        return [source_node(child) for child in node['children']], node['weight'], mode

    refs, *_, mode = source_node(row['selector'])
    if not isinstance(refs, list):
        refs, mode = [source_node(row['selector'])], 0
    routes = [(r['targetBus'], 0) for r in row['routes']]
    settings = [dict(route_kind=route_layout(r['kind'], 0, r['pairs'])[0], channel_matrix=r['pairs']) for r in row['routes']]
    play, next_state = play_action([(refs, 0, mode, None, 1)], routes, u16(prefix, 0x38), 0, state_index, {}, settings)
    group = 4 * u16(play, 0x72)
    layer = 4 * u16(play, 0x74)
    # The moved scalar fields are paired in native Play consumers
    # TF2 and S3 curves share the same knot ABI.
    for src, dst in (
        (8, 8),
        (12, 12),
        (0x18, 0x10),
        (0x1C, 0x14),
        (0x20, 0x18),
        (0x40, 0x2C),
        (0x4C, 0x34),
        (0x58, 0x38),
        (0x5C, 0x3C),
        (0x60, 0x40),
        (0x64, 0x44),
        (0x68, 0x48),
        (0x74, 0x54),
        (0x78, 0x58),
    ):
        play[dst : dst + 4] = prefix[src : src + 4]
    play[4] = prefix[3]
    # Source gain/pitch rate factors and repeats remain independent.
    play[layer + 8 : layer + 12] = prefix[0x50:0x54]
    struct.pack_into('<f', play, layer + 12, 0)
    play[group + 0x34 : group + 0x38] = prefix[0x6C:0x70]
    # The fade-out is that of the group's transition row, the one a stop or the end takes (row at +0x58, its fade at
    # +0x20, read at 0x3917c; bit 0x20 of its byte +0x18: the fade is an expression).
    play[group + 0x78 : group + 0x7C] = prefix[0x70:0x74]
    if flags & 16:
        play[group + 0x70] |= 0x20
    # Native subgroup parameter flags: incoming fade bit1, delay bit2.
    gf = 2 if flags & 8 else 0
    # The delay is that of the group, and with a random part it is a range.
    delay, spread = f32(prefix, 0x54), f32(prefix, 0x10)
    if flags & 32:
        gf |= 4
        play[group + 0x30 : group + 0x34] = prefix[0x10:0x14]
    elif spread:
        gf |= 4
        raw = struct.pack('<BBHIff', 0, 0, 1, NONE, delay - spread, delay + spread)
        struct.pack_into('<I', play, group + 0x3C, append(expressions, raw, 4))
    else:
        struct.pack_into('<f', play, group + 0x3C, delay)
    struct.pack_into('<H', play, group + 0x12, gf)
    lf = 1 if flags & 2 else 0
    # The random part of the source gain, up and down (v13 0x2ee0e). A v40 layer only has it as a range.
    if spread := f32(prefix, 0x14):
        level = f32(prefix, 0x50)
        raw = struct.pack('<BBHIff', 0, 0, 1, NONE, level - spread, level + spread)
        struct.pack_into('<I', play, layer + 8, append(expressions, raw, 4))
        lf |= 1
    struct.pack_into('<H', play, layer + 4, lf)
    target_flags = flags & ~(2 | 8 | 16 | 32)
    if not flags & 4 and f32(prefix, 0x58):
        value = f32(prefix, 0x58)
        raw = struct.pack('<BBHIff', 0, 0, 1, NONE, value, value)
        struct.pack_into('<I', play, 0x38, append(expressions, raw, 4))
        target_flags |= 4
    if 'targetVoiceClass' not in row:
        raise ValueError('A source-backed voice-budget class mapping is required')
    struct.pack_into('<I', play, 0x7C, target_flags)
    for src, dst in ((0x24, 0x1C), (0x28, 0x20), (0x2C, 0x24), (0x30, 0x28)):
        struct.pack_into('<I', play, dst, expr(row['expressions'].get(hex(src))))
    for bit, src, dst in (
        (1, 0x5C, 0x3C),
        (4, 0x58, 0x38),
        (64, 0x60, 0x40),
        (128, 0x64, 0x44),
        (512, 0x68, 0x48),
    ):
        if flags & bit:
            struct.pack_into('<I', play, dst, expr(row['expressions'][hex(src)]))
    for bit, src, dst in (
        (2, 0x50, layer + 8),
        (8, 0x6C, group + 0x34),
        (16, 0x70, group + 0x78),
        (32, 0x54, group + 0x3C),
    ):
        if flags & bit:
            struct.pack_into('<I', play, dst, expr(row['expressions'][hex(src)]))
    if u32(prefix, 0x74) != NONE:
        struct.pack_into('<I', play, 0x54, intern(row['signalName']))
    # Both versions retain the exact 8-byte filter header/12-byte property ABI. A chain is read from the filter
    # section (bank +0x90, mileswin64 0x42e47), the curves of its properties from the expression section.
    filters = bytearray()
    for i, fil in enumerate(row['filters']):
        filters.extend(
            struct.pack(
                '<IHBB', intern(fil['name']), len(fil['properties']), int(i == len(row['filters']) - 1), fil['flags']
            )
        )
        for prop in fil['properties']:
            filters.extend(struct.pack('<III', prop['index'], expr(prop['expression']), prop['literalWord']))
    struct.pack_into('<I', play, 0x30, append(chains, filters, 4) if filters else NONE)
    pos = 4 * u16(play, 0x6E)
    for route in row['routes']:
        # v13 bit14 marks non-spatial routing; v40 retains this bit, while
        # channel-pair count narrows from14 to12 bits.
        rf = route_layout(route['kind'], route['flags'], route['pairs'])[1] | len(route['pairs'])
        struct.pack_into('<H', play, pos + 2, rf)
        lift = route.get('lift', 0.0)
        if 'expression' in route:
            struct.pack_into('<I', play, pos + 8, expr(route['expression'], lift))
        else:
            struct.pack_into('<f', play, pos + 8, route['gain'] * 10 ** (lift / 20))
        pos += 16 + 8 * len(route['pairs'])
    write_voice_class(play, row['targetVoiceClass'], lambda v: expr(dict(controller=v[0], bytes=v[1].hex())))
    return play, next_state


def unsupported(bank, event):
    """Why the writer cannot carry an event of its own, or None."""
    for action in event['actions']:
        if 'selector' in action:
            kinds = set()
            pending = [action['selector']]
            while pending:
                node = pending.pop()
                kinds.add(node['kind'])
                pending.extend(node.get('children', ()))
            if kinds - {'pool', 'source'}:
                return 'sources chosen by ' + ', '.join(sorted(kinds - {'pool', 'source'}))
            if f32(bytes.fromhex(action['prefix']), 0x14) and u32(bytes.fromhex(action['prefix']), 0x88) & 2:
                return 'a random gain on top of a gain curve'
        elif 'action' in action and action['action'] not in ('stop', 'stop_bus', 'marker') and not bank.idle(action):
            return f"the control {action['action']}"
    return None


def called(event):
    """The events that an event plays or stops."""
    for action in event['actions']:
        if 'childEvent' in action:
            yield action['childEvent']
        elif action.get('action') == 'stop':
            yield action['target'].rsplit('/', 1)[-1]


def export_map_events(
    bank, requested, ship, bank_name, out, *, language=None, side_project=False, stock_project=None, renames=None, stock=None,
    aliases=None
):
    """Build a standalone S3 audio mod for event references from a map inventory. stock_project: used for audio.mprj.

    renames: source event -> its name in the new bank, for a name the target already uses for another sound.
    stock: source event -> (bank, name, inputs) of the same sound in another bank of the target, played or stopped there.
    aliases: name in the new bank -> (bank, name, inputs) of the event of the target that it plays.
    """
    from collections import Counter, defaultdict
    from rut_scratch import TemporaryDirectory
    import re
    from reaudition_legacy_export import export_sources
    from miles_s3_mod import export_mod

    source = LegacyBank(bank)
    renames = {old.casefold(): new for old, new in (renames or {}).items()}
    stock = {old.casefold(): row for old, row in (stock or {}).items()}
    events = {}
    pending = [*requested]
    while pending:
        name = pending.pop()
        if name.casefold() in events or name.casefold() in stock:
            continue
        event = source.event(name)
        if reason := unsupported(source, event):
            raise ValueError(f"{event['name']}: {reason} has no counterpart")
        events[name.casefold()] = event
        event['sourceName'] = event['name']
        event['name'] = renames.get(name.casefold(), event['name'])
        pending.extend(called(event))
    if len({event['name'].casefold() for event in events.values()}) != len(events):
        raise ValueError('Two events of the bank would have the same name')
    from miles_v13_mix import bus_map, fades_out, route_layout, routes_of, voice_class
    from miles_v40_occlusion import stock_plays

    project_path = Path(stock_project or ship / 'audio.mprj')
    project = project_path.read_bytes()
    measured = bus_map(bank, ship / 'general.mbnk', project_path)
    # For a bus that no event of both games shows: the target Plays with the same send layout and the most name words.
    catalog = defaultdict(list)

    def words(name):
        return set(re.findall('[a-z]+', name.casefold()))

    def read_catalog():
        data = (ship / 'general.mbnk').read_bytes()
        for label, play in stock_plays(data):
            rows = list(routes_of(play))
            buses = tuple(bus for *_, bus in rows)
            if max(buses) < u32(project, 0xE8):
                key = tuple((kind, flags & 0x4000) for kind, flags, _ in rows)
                catalog[key].append((words(label), buses, voice_class(play, data)))

    routed = {}

    def route(key, tokens):
        if (key, tokens) not in routed:
            if not catalog:
                read_catalog()
            choices = catalog.get(key)
            if not choices:
                # Preserve source route kinds and matrix data. Infer only the
                # target bus and voice from matching send count and spatiality.
                spatial = tuple(flags for _, flags in key)
                choices = [
                    item
                    for layout, items in catalog.items()
                    if tuple(flags for _, flags in layout) == spatial
                    for item in items
                ]
            if not choices:
                raise ValueError(f'No target route for {key}')
            best = max(len(tokens & w) for w, _, _ in choices)
            votes = Counter((b, v) for w, b, v in choices if len(tokens & w) == best)
            routed[key, tokens] = votes.most_common(1)[0][0]
        return routed[key, tokens]

    def place(play, name, index, count):
        """Write the target bus of every route and the voice class into a Play."""
        rows = play['routes']
        buses = [measured and measured.place(r['bus']) for r in rows]
        voice = measured and measured.voice(rows[0]['bus'], fades_out(play), name, index, count)
        if None in buses or voice is None:
            key = tuple((route_layout(r['kind'], 0, r['pairs'])[0], r['flags'] & 0x4000) for r in rows)
            voted, other = route(key, frozenset(words(name)))
            buses = [own if own is not None else vote for own, vote in zip(buses, voted)]
            voice = other if voice is None else voice
        play['targetVoiceClass'] = voice
        for target, bus in zip(rows, buses):
            target['targetBus'] = bus

    with TemporaryDirectory(dir=out.parent) as temp:
        # Only the sources of the events that go into the bank.
        source.sources = {
            node['name']
            for event in events.values()
            for action in event['actions']
            if 'selector' in action
            for node in sources_of(action['selector'])
        }
        report = export_sources(bank, Path(temp) / 'sources', names=source.sources, language=language)
        recorded = {r['name'].casefold(): r['alias'] for r in report['sources']}
        spec = dict(bank=bank_name, sources={r['alias']: r['file'] for r in report['sources']}, events={})
        for event in events.values():
            actions, plays = [], [row for row in event['actions'] if 'routes' in row]
            for row in event['actions']:
                if 'childEvent' in row:
                    key = row['childEvent'].casefold()
                    if key in stock:
                        owner, name, inputs = stock[key]
                        actions.append(dict(event=name, bank=owner, inputs=sorted(inputs)))
                    else:
                        actions.append(dict(event=events[key]['name']))
                    continue
                if row.get('action') == 'stop_bus':
                    actions.append(dict(action='stop_bus', bus=row['target'].casefold(), fade_ms=row['fade_ms']))
                    continue
                if row.get('action') == 'marker':
                    actions.append(dict(action='marker'))
                    continue
                if row.get('action') == 'stop':
                    key = row['target'].rsplit('/', 1)[-1].casefold()
                    if key in stock:
                        actions.append(dict(action='stop', target=stock[key][1], bank=stock[key][0], fade_ms=row['fade_ms']))
                    else:
                        actions.append(dict(action='stop', target=events[key]['name'], fade_ms=row['fade_ms']))
                    continue
                if 'action' in row:
                    continue
                for node in sources_of(row['selector']):
                    node['name'] = recorded[node['name'].casefold()]
                place(row, event['sourceName'], next(i for i, play in enumerate(plays) if play is row), len(plays))
                actions.append(LegacyPlay(row))
            # An event of nothing but idle controls still exists for the scripts that play it.
            spec['events'][event['name']] = dict(actions=actions or [dict(action='marker')])
        for name, (owner, target, inputs) in (aliases or {}).items():
            if name.casefold() in {event.casefold() for event in spec['events']}:
                raise ValueError(f'Two events of the bank would have the name {name}')
            spec['events'][name] = dict(actions=[dict(event=target, bank=owner, inputs=sorted(inputs))])
        owners = bind_control_buses(spec, project)
        if measured:
            for event in spec['events'].values():
                for target in (r for action in event['actions'] for r in action.get('routes', [])):
                    if target['bus'] in measured.names:
                        bus = target['targetBus']
                        target['lift'] = measured.lift(target['bus'], owners.get(bus, bus))
        return export_mod(ship, spec, Path(temp), out, stock_project=stock_project, side_project=side_project)


def bind_control_buses(spec, project):
    """Keep stop operations isolated from unrelated sounds on shared target buses.

    Returns {new bus: the stock bus it is in}.
    """
    from collections import Counter
    from miles_v40_pack import project_buses

    count, stock = project_buses(project)
    actions = [action for event in spec['events'].values() for action in event['actions']]
    targets = dict.fromkeys(a['bus'] for a in actions if a.get('action') == 'stop_bus')
    if not targets:
        return {}
    routes = [route for action in actions for route in action.get('routes', []) if route.get('bus')]
    custom = {}
    for target in targets:
        matching = [r for r in routes if r['bus'].casefold() == target]
        indices = stock.get(target, [])
        if len(indices) == 1:
            slot = indices[0]
        elif indices:
            raise ValueError(f'Ambiguous target project bus {target!r}')
        else:
            parents = Counter(r['targetBus'] for r in matching)
            if not parents:
                raise ValueError(f'No project bus or imported Play route for {target!r}')
            slot = count + len(custom)
            custom[target] = dict(parent=parents.most_common(1)[0][0], effects=[])
        for route in matching:
            route['targetBus'] = slot
    if custom:
        spec['dsp'] = dict(buses=custom)
    return {count + i: row['parent'] for i, row in enumerate(custom.values())}


class LegacyPlay(dict):
    """Typed internal adapter, never accepted from an unverified JSON action."""
