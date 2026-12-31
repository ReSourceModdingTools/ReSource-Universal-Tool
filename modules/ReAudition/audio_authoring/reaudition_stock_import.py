"""Editable projection of selected Miles v40 bank events.

The retained Native Analysis layout and reader in native_miles_v40.py and
native_miles_fixture.py supply the format. This adapter emits only established
ReAudition manifest fields and keeps native records for unsupported behavior.
"""

from dataclasses import dataclass
import math
import mmap
import re
import struct
from collections import OrderedDict
from threading import RLock

_DIRECTORY_CACHE = OrderedDict()
_DIRECTORY_LOCK = RLock()


def seed_directory(bank, events, sources):
    stat = bank.stat()
    key = (str(bank.resolve()), stat.st_mtime_ns, stat.st_size)
    entry = {
        "events": {name.casefold(): i for i, name in enumerate(events)},
        "sources": {name.casefold(): i for name, i in sources},
        "lock": RLock(),
    }
    with _DIRECTORY_LOCK:
        if key not in _DIRECTORY_CACHE:
            _DIRECTORY_CACHE[key] = entry
        elif _DIRECTORY_CACHE[key]['sources'] is None:
            _DIRECTORY_CACHE[key]['sources'] = entry['sources']
        _DIRECTORY_CACHE.move_to_end(key)
        while len(_DIRECTORY_CACHE) > 4:
            _DIRECTORY_CACHE.popitem(last=False)


def shared_directory(catalog):
    stat = catalog.bank.stat()
    key = (str(catalog.bank.resolve()), stat.st_mtime_ns, stat.st_size)
    with _DIRECTORY_LOCK:
        entry = _DIRECTORY_CACHE.get(key)
        if entry is None:
            entry = {
                "events": {name.casefold(): i for i, name in enumerate(catalog.events)},
                "sources": None,
                "lock": RLock(),
            }
            _DIRECTORY_CACHE[key] = entry
            while len(_DIRECTORY_CACHE) > 4:
                _DIRECTORY_CACHE.popitem(last=False)
        _DIRECTORY_CACHE.move_to_end(key)
        return entry


from miles_records import expand_event, extent, f32, u16, u32
from miles_v40_pack import CURVE_SHAPES, DISTANCE_CURVES, EDITABLE, NAME_MAX, SELECTION_MODES, SETTINGS
from miles_v13_mix import voice_class
from miles_v40_occlusion import expression, filter_chain, filters_to_json
from reaudition_stock_catalog import StockCatalog, text_at

NONE = 0xFFFFFFFF
CURVE_BY_CODE = {value: name for name, value in CURVE_SHAPES.items()}
SELECTION_BY_CODE = {value: name for name, value in SELECTION_MODES.items() if name != "switch"}
SOURCE_FIELDS = struct.Struct("<IhHIH")


@dataclass(frozen=True)
class StockSource:
    name: str
    directory_index: int
    descriptor_offset: int
    language: int
    patch: int
    codec: int
    storage_mode: int
    location_mode: int
    total_bytes: int
    resident_bytes: int
    decoded_frames: int
    sample_rate: int
    prefix_offset: int
    stream_offset: int
    prefix_bytes: int
    expected_stream_hash: int


@dataclass(frozen=True)
class StockImport:
    root_event: str
    events: dict[str, dict]
    sources: dict[str, StockSource]
    unsupported: tuple[dict, ...]
    event_names: dict[str, str]


class Aliases(dict):
    """{alias: name} that knows its aliases without case."""

    def __init__(self):
        super().__init__()
        self.folded = set()

    def __setitem__(self, alias, name):
        super().__setitem__(alias, name)
        self.folded.add(alias.casefold())


def safe_alias(original, aliases, *, source=False):
    """A free alias. aliases: those in use; of sources they are lower case already."""
    preferred = original.lower() if source else original
    preferred = re.sub(r"[^A-Za-z0-9_]", "_", preferred)
    if not preferred or not preferred[0].isalpha():
        preferred = ("source_" if source else "event_") + preferred
    if source:
        aliases_folded = aliases
    else:
        aliases_folded = aliases.folded if isinstance(aliases, Aliases) else {name.casefold() for name in aliases}
    stem = preferred[:NAME_MAX]
    index = 2
    while stem.casefold() in aliases_folded:
        suffix = f"_{index}"
        stem = preferred[: NAME_MAX - len(suffix)] + suffix
        index += 1
    return stem


def in_range(value, minimum, maximum, label):
    if not math.isfinite(value) or not minimum <= value <= maximum:
        raise ValueError(f"{label} is outside the editable range.")
    return value


class EventReader:
    def __init__(self, catalog, data, project):
        self.catalog, self.data, self.project = catalog, data, project
        self.strings = u32(data, 0x80)
        self.language_index = catalog.languages.index(catalog.language)
        self.directory = shared_directory(catalog)
        self.event_index = self.directory["events"]
        self.source_index = self.directory["sources"]
        self.aliases, self.event_names, self.events = {}, Aliases(), {}
        self.sources, self.source_aliases = {}, {}
        # Several threads compare the sounds of 1 bank through the same reader. A name is looked up and taken in 1 step.
        self.naming = RLock()
        self.unsupported = []
        self.active = set()

    def name(self, ref):
        if ref & 0x80000000:
            raise ValueError("An external or absent string reference cannot be imported.")
        return text_at(self.data, self.strings + ref, "Miles string")

    def source(self, name):
        with self.naming:
            return self._source_alias(name)

    def _source_alias(self, name):
        if self.catalog.format_version == 13:
            from reaudition_tf2 import SourceReader

            reader = SourceReader(self.catalog, self.data)
            alias = reader.source(name)
            self.sources.update(reader.sources)
            return alias
        folded = name.casefold()
        if folded in self.source_aliases:
            return self.source_aliases[folded]
        base = u32(self.data, 0x48)
        if self.source_index is None:
            with self.directory['lock']:
                if self.directory['sources'] is None:
                    extent(self.data, base, 8 * self.catalog.source_count)
                    names = {}
                    for index in range(self.catalog.source_count):
                        ref = u32(self.data, base + 8 * index)
                        if not ref & 0x80000000:
                            names[self.name(ref).casefold()] = index
                    self.directory['sources'] = names
                self.source_index = self.directory['sources']
        if folded not in self.source_index:
            raise ValueError(f"Source {name!r} is absent from the bank directory.")
        index = self.source_index[folded]
        ref, tag = struct.unpack_from("<II", self.data, base + 8 * index)
        name = self.name(ref)
        flags = tag & 0x80000000
        descriptor_number = tag & 0x7FFFFFFF
        local_count = u32(self.data, 0xA4)
        if flags:
            if descriptor_number >= local_count:
                raise ValueError(f"Localized source {name!r} is missing the selected descriptor.")
            start = u32(self.data, 0xC0) + self.language_index * local_count * 0x48
        else:
            if descriptor_number >= self.catalog.source_count - local_count:
                raise ValueError(f"The descriptor for source {name!r} is outside the source directory.")
            start = u32(self.data, 0x50)
        at = start + 0x48 * descriptor_number
        extent(self.data, at, 0x48)
        _, language, patch, total, rate = SOURCE_FIELDS.unpack_from(self.data, at)
        flag = self.data[at + 0x12]
        resident, frames, prefix, tail = struct.unpack_from("<IIQQ", self.data, at + 0x20)
        stream_count = len(self.catalog.languages) + 1
        if language not in (-1, self.language_index) or patch >= len(self.catalog.patches):
            raise ValueError(f"The descriptor for {name!r} refers to an unavailable stream.")
        stream_at = u32(self.data, 0x98) + 8 * (patch * stream_count + language + 1)
        prefix_bytes, expected = struct.unpack_from("<II", self.data, stream_at)
        alias = safe_alias(name, self.sources, source=True)
        self.sources[alias] = StockSource(
            name,
            index,
            at,
            language,
            patch,
            (flag >> 2) & 7,
            flag & 3,
            flag >> 6,
            total,
            resident,
            frames,
            rate,
            prefix,
            tail,
            prefix_bytes,
            expected,
        )
        self.source_aliases[folded] = alias
        return alias

    def event_alias(self, index):
        with self.naming:
            if index not in self.aliases:
                name = self.catalog.events[index]
                alias = safe_alias(name, self.event_names)
                self.aliases[index] = alias
                self.event_names[alias] = name
            return self.aliases[index]

    def event_reference(self, ref):
        name = self.name(ref)
        if "/" in name:
            parts = name.removeprefix("/").split("/")
            if len(parts) != 2 or parts[0].casefold() != self.catalog.bank_name.casefold():
                raise ValueError(f"Event {name!r} is outside this bank.")
            name = parts[1]
        index = self.event_index.get(name.casefold())
        if index is None:
            raise ValueError(f"Event {name!r} is absent from this bank.")
        return index

    def raw_event(self, index):
        directory = u32(self.data, 0x68)
        position = u32(self.data, 0x70) + u32(self.data, directory + 8 * index + 4)
        extent(self.data, position, 4)
        unpacked, stored = struct.unpack_from("<HH", self.data, position)
        if not 0 < stored <= unpacked:
            raise ValueError("Invalid stored and expanded event lengths.")
        extent(self.data, position + 4, stored)
        compressed = self.data[position + 4 : position + 4 + stored]
        return compressed if stored == unpacked else expand_event(compressed, unpacked)

    def curve(self, reference, domain, limits, controller):
        if reference & 0x80000000:
            raise ValueError("An external or empty curve cannot be imported.")
        base = u32(self.data, 0x88) + reference
        limit = u32(self.data, 0x90)
        if base + 8 > limit:
            raise ValueError("Curve is outside the expression section.")
        count = self.data[base]
        name_ref = u32(self.data, base + 4)
        if controller is True and name_ref == NONE or controller is False and name_ref != NONE:
            raise ValueError("The curve driver does not match the editable control.")
        name = self.name(name_ref) if name_ref != NONE else None
        if name is not None:
            domain = self.controller_domain(name)
        if count == 0:
            if controller is None and name is None and base + 16 <= limit:
                low, high = struct.unpack_from("<ff", self.data, base + 8)
                if low == high:
                    return in_range(low, *limits, "Static expression")
            raise ValueError("A random range or non-curve expression is not editable here.")
        if not 1 <= count <= 32 or base + 8 + 24 * count > limit:
            raise ValueError("Expression is not an editable knot curve.")
        knots = list(struct.unpack_from(f"<{count}f", self.data, base + 8))
        segments = [struct.unpack_from("<4fBBH", self.data, base + 8 + 4 * count + 20 * i) for i in range(count)]
        for i, (a, b) in enumerate(zip(knots, knots[1:])):
            if (
                a > b
                or a == b
                and not (
                    segments[i][0] == segments[i][1] == segments[i + 1][0] and segments[i][4] == CURVE_SHAPES["step"]
                )
            ):
                raise ValueError("Unsorted or discontinuous repeated curve input.")
        if (
            name is None
            and all(row[0] == segments[0][0] and row[1] == segments[0][0] for row in segments)
            and len({row[5] for row in segments}) <= 2
            and all(row[5] in (0, 1) for row in segments)
        ):
            # Stock neutral distance profiles may contain redundant step knots.
            return [[knots[0], in_range(segments[0][0], *limits, "Curve output")]]
        points = []
        for i, (x, row) in enumerate(zip(knots, segments)):
            y, end, shape_start, shape_end, shape, boundary, _ = row
            expected_end = segments[min(i + 1, count - 1)][0]
            if shape not in CURVE_BY_CODE or boundary or shape_start or shape_end or end != expected_end:
                raise ValueError("Curve boundary or interpolation is outside the editable profile.")
            points.append(
                [in_range(x, *domain, "Curve input"), in_range(y, *limits, "Curve output"), CURVE_BY_CODE[shape]]
            )
        return {"controller": name, "points": points} if name else points

    def native_curve(self, reference):
        """A curve no control can show, as the bank has it."""
        base, limit = u32(self.data, 0x88) + reference, u32(self.data, 0x90)
        if reference & 0x80000000 or base + 8 > limit or base + 8 + (24 * self.data[base] or 8) > limit:
            raise ValueError("Curve is outside the expression section.")
        name, raw = expression(self.data, reference)
        return dict(controller=name, curve=raw.hex())

    def controller_domain(self, name):
        strings, base, count = u32(self.project, 0x18), u32(self.project, 0x10), u32(self.project, 0xE4)
        extent(self.project, base, count * 0x2C)
        for row in range(count):
            at = base + row * 0x2C
            ref = u32(self.project, at)
            if ref != NONE and text_at(self.project, strings + ref, "project controller").casefold() == name.casefold():
                return struct.unpack_from("<ff", self.project, at + 4)
        raise ValueError(f"Controller {name!r} is absent from the selected project.")

    def selector(self, record, pointer):
        extent(record, pointer, 8)
        mode = record[pointer]
        if mode == 0:
            return {"source": self.source(self.name(u32(record, pointer + 4)))}
        if mode not in SELECTION_BY_CODE:
            raise ValueError("A timed, expression-based, or unknown source selector cannot be flattened.")
        count = u16(record, pointer + 2)
        if not 1 <= count <= EDITABLE["random_pool_max" if mode == 1 else "ordered_pool_max"]:
            raise ValueError("A source selector exceeds the editable pool limit.")
        extent(record, pointer + 12, count * 2)
        pool = []
        for child in range(count):
            leaf = pointer + 4 * u16(record, pointer + 12 + 2 * child)
            extent(record, leaf, 8)
            if record[leaf] or not record[leaf + 1]:
                raise ValueError("A nested or disabled variant cannot be represented as a flat pool.")
            pool.append((self.source(self.name(u32(record, leaf + 4))), record[leaf + 1]))
        if len({name for name, _ in pool}) != count:
            raise ValueError("Duplicate variants cannot be represented in the editable pool.")
        return dict(
            variants=[name for name, _ in pool],
            weights=[weight for _, weight in pool],
            selection=SELECTION_BY_CODE[mode],
        )

    def play(self, record, reasons):
        extent(record, 0, 0x80)
        group_table = 4 * u16(record, 0x7A)
        group_base, layer_base, tree_base = (4 * u16(record, offset) for offset in (0x72, 0x74, 0x76))
        if record[0x61] != 1:
            raise ValueError("Multiple native subgroups cannot become one editable Play action.")
        group = group_base + 4 * u16(record, group_table)
        extent(record, group, 0x7C)
        if u16(record, group + 0x10):
            raise ValueError("A controller switches this action's active subgroup.")
        if record[group + 8] > record[group + 7] + 1:
            reasons.append("Native subgroup transitions are retained in the raw record.")
        layers = record[group + 4]
        if not 1 <= layers <= EDITABLE["layers_max"]:
            raise ValueError("The Play action has no editable layers or exceeds the layer limit.")
        first_layer = layer_base + 4 * record[group + 6]
        extent(record, first_layer, 0x20 * layers)
        editable = []
        for i in range(layers):
            at = first_layer + i * 0x20
            selector = u32(record, at)
            if selector == NONE:
                reasons.append(f"Layer {i+1} has no source selector.")
                continue
            layer = self.selector(record, tree_base + 4 * selector)
            flags = u16(record, at + 4)
            if flags & ~3:
                reasons.append(f"Layer {i+1} has unmapped parameter flags {flags:#x}.")
            if not flags & 1:
                level = f32(record, at + 8)
                if level:
                    layer["gain_db"] = in_range(level, -96, 12, "Layer gain")
            rtpc = {}
            for field, offset, flag, limits in (("gain_db", 8, 1, (-96, 12)), ("pitch_st", 0x10, 2, (-30, 30))):
                if flags & flag:
                    self.try_field(
                        rtpc, field, lambda: self.curve(u32(record, at + offset), (0, 0), limits, True), reasons
                    )
            if rtpc:
                layer["rtpc"] = rtpc
            editable.append(layer.get("source") if set(layer) == {"source"} else layer)
        if not editable:
            raise ValueError("No layer in the Play action has an editable source.")
        plays = u32(record, group + 0x40)
        if plays > EDITABLE["plays_max"]:
            raise ValueError("Repeat count exceeds the editable range.")
        row = dict(layers=editable, plays=plays or "forever")
        flags = u32(record, 0x7C)
        if flags & ~5:
            reasons.append(f"Play action has additional native parameter flags {flags & ~5:#x}.")
        if not flags & 1:
            self.try_field(row, "gain_db", lambda: in_range(f32(record, 0x3C), -96, 12, "Action gain"), reasons)
        else:
            row["gain_db"] = 0
        rtpc = {}
        for key, offset, flag, limits in (("gain_db", 0x3C, 1, (-96, 12)), ("pitch_st", 0x38, 4, (-30, 30))):
            if flags & flag:
                try:
                    value = self.curve(u32(record, offset), (0, 0), limits, None)
                    if isinstance(value, dict):
                        rtpc[key] = value
                    elif isinstance(value, (int, float)) and key == "pitch_st":
                        row["pitch_st"] = value
                    elif isinstance(value, (int, float)):
                        row["gain_db"] = value
                    else:
                        raise ValueError("A controllerless multi-knot expression needs native evaluation.")
                except ValueError as error:
                    reasons.append(f"Action {key}: {error}")
        if rtpc:
            row["rtpc"] = rtpc
        # The subgroup has a delay of its own and the fades of the sound (delay +0x3C bit2, fade in +0x34 bit1, fade out +0x78).
        subgroup = u16(record, group + 0x12)
        delay = (0 if flags & 32 else f32(record, 0x50)) + (0 if subgroup & 4 else f32(record, group + 0x3C))
        if subgroup & 4:
            reasons.append("The start delay of the subgroup follows an expression.")
        if subgroup & 2 or f32(record, group + 0x34) or record[group + 0x70] & 0x20 or f32(record, group + 0x78):
            reasons.append("The fades of the subgroup have no editable action field.")
        for field, value, bounds in (("pitch_random_st", f32(record, 0x0C), (0, 24)), ("start_delay_ms", delay, (0, 600_000))):
            if value:
                self.try_field(row, field, lambda: in_range(value, *bounds, field), reasons)
        if f32(record, 8):
            reasons.append("Native gain randomization has no editable action field.")
        row["native_scalar_words"] = {hex(at): u32(record, at) for at in (0x10, 0x14, 0x18, 0x2C, 0x34, 0x40)}
        voice = voice_class(record, self.data)
        if isinstance(voice, tuple):
            row["native_voice_choice"] = dict(classes=list(voice[0]), controller=voice[1][0], curve=voice[1][1].hex())
        else:
            row["native_scalar_words"]["0x4c"] = voice
        row["filters"] = filters_to_json(filter_chain(self.data, u32(record, 0x30)))
        self.routes(record, row, reasons)
        return row

    @staticmethod
    def try_field(fields, key, get, reasons):
        try:
            fields[key] = get()
        except ValueError as error:
            reasons.append(f"{key}: {error}")

    def routes(self, record, row, reasons):
        at = 4 * u16(record, 0x6E)
        count = (record[6] & 15) + 1
        if count > EDITABLE["route_sends_max"]:
            reasons.append("The native route list exceeds the editable send limit.")
        main_3d = False
        sends = []
        seen = set()
        for i in range(count):
            extent(record, at, 0x10)
            kind, _, flags, bus, gain, delay = struct.unpack_from("<BBHIII", record, at)
            pairs_at = at + 0x10
            pair_count = flags & 0xFFF
            extent(record, pairs_at, 8 * pair_count)
            matrix = [
                {"code": u32(record, pairs_at + 8 * j), "gain": f32(record, pairs_at + 8 * j + 4)}
                for j in range(pair_count)
            ]
            at += 0x10 + 8 * pair_count
            if bus >= u32(self.project, 0xE8) or bus in seen:
                reasons.append(f"Route {i+1} has a dynamic, missing, or repeated bus destination.")
                continue
            seen.add(bus)
            if kind not in (0, 1, 2) or delay:
                reasons.append(f"Route {i+1} uses native route kind, flags, or delay outside the editable profile.")
            spatial = not bool(flags & 0x4000)
            target = row if i == 0 else {"bus": bus, "gain_db": 0, "spatial": spatial}
            target["route_kind"] = kind
            if flags & 0x3000:
                target["route_mode_flags"] = flags & 0x3000
            if matrix:
                target["channel_matrix"] = matrix
            if i == 0:
                row["bus"] = bus
                main_3d = spatial
            gain_key = "route_gain_db" if i == 0 else "gain_db"
            curve_key = "route_gain_rtpc" if i == 0 else "gain_rtpc"
            if flags & 0x8000:
                self.try_field(target, curve_key, lambda: self.curve(gain, (0, 0), (-96, 12), True), reasons)
            else:
                linear = struct.unpack("<f", struct.pack("<I", gain))[0]
                if not math.isfinite(linear) or linear < 0:
                    reasons.append(f"Route {i+1} gain is outside the editable profile.")
                else:
                    value = -96 if linear == 0 else 20 * math.log10(linear)
                    self.try_field(target, gain_key, lambda: in_range(value, -96, 12, "Route gain"), reasons)
            if i and i < 8:
                if spatial and not main_3d:
                    reasons.append(f"Send {i} uses 3D routing on a non-spatial main route.")
                    target["spatial"] = False
                sends.append(target)
        if sends:
            row["sends"] = sends
        spatial_fields, native_curves = {}, {}
        for field, offset, limits in (
            ("distance_gain_db", DISTANCE_CURVES["distance_gain_db"], (-96, 12)),
            ("distance_lowpass_hz", DISTANCE_CURVES["distance_lowpass_hz"], (50, 24000)),
            ("distance_spread", DISTANCE_CURVES["distance_spread"], (0, 1)),
        ):
            ref = u32(record, offset)
            if ref == NONE:
                continue
            try:
                spatial_fields[field] = self.curve(ref, (0, 1_000_000), limits, False)
            except ValueError as error:
                native_curves[field] = self.native_curve(ref)
                reasons.append(f"{field}: {error} The curve of the game is kept as it is.")
        if main_3d:
            row["spatial"] = spatial_fields
        else:
            row["force_2d"] = True
            if any(
                field != "distance_gain_db" or any(point[1] for point in points)
                for field, points in spatial_fields.items()
            ):
                for field, offset in DISTANCE_CURVES.items():
                    if field in spatial_fields:
                        native_curves[field] = self.native_curve(u32(record, offset))
                reasons.append("The distance curves of a 2D route are kept as they are.")
        if native_curves:
            row["native_curves"] = native_curves

    def target_action(self, record):
        extent(record, 0, 24)
        ref, flags, mode, repeats, operation, start, end = struct.unpack_from("<IBBhIff", record, 4)
        if (
            (operation, flags, mode, repeats, end) == (0, 0, 0, 0, 0)
            and ref < u32(self.project, 0xE8)
            and (start >= 0 or start == -1)
        ):
            return {"action": "stop_bus", "bus": ref, "fade_ms": start}
        if (operation, flags) in ((1, 0), (2, 0)) and mode == 0 and repeats == 0 and start == end == 0:
            if ref >= u32(self.project, 0xE8):
                raise ValueError("Bus enable/disable refers to a dynamic or missing bus.")
            return {"action": "bus_disable" if operation == 1 else "bus_enable", "bus": ref}
        if not flags & 0x40:
            raise ValueError("The native target filter is outside the editable profile.")
        target_index = self.event_reference(ref)
        target = self.event_alias(target_index)
        if (operation, flags, record[1], mode, repeats, end) == (0, 0x40, 0, 0, 0, 0):
            row = dict(action="stop", target=target, fade_ms=in_range(start, 0, 600_000, "Stop fade"))
        elif (operation, flags, record[1], mode, repeats, end) == (3, 0x40, 2, 0, 0, 0):
            row = dict(action="seek", target=target, time_ms=in_range(start, 0, 600_000, "Seek time"))
        elif (operation, flags, record[1], mode, repeats, start, end) == (4, 0x60, 0, 0, 1, 0, 0):
            row = dict(action="break", target=target)
        elif (operation, flags, record[1], mode) == (4, 0x66, 2, 2) and 0 <= repeats <= 255:
            in_range(start, 0, 600_000, "Loop start")
            in_range(end, 0, 600_000, "Loop end")
            if start >= end:
                raise ValueError("Loop end must be after its start.")
            row = dict(action="loop_range", target=target, start_ms=start, end_ms=end, plays=repeats or "forever")
        else:
            raise ValueError("The native target operand or action is outside the editable profile.")
        if target_index not in self.active:
            self.import_event(target_index)
            if not self.events[target]["actions"]:
                raise ValueError(f"Target event {target!r} has no editable actions.")
        return row

    def action(self, opcode, record, reasons):
        if opcode == 0:
            return self.play(record, reasons)
        if opcode == 2:
            return self.target_action(record)
        if opcode == 8:
            extent(record, 0, 12)
            count, expression = record[4:6]
            index = u32(record, 8)
            if expression or index >= count:
                raise ValueError("A conditional or unresolved nested event cannot be flattened.")
            child_index = self.event_reference(u32(record, 12 + 4 * index))
            child = self.import_event(child_index)
            if not self.events[child]["actions"]:
                raise ValueError(f"Nested event {child!r} has no editable actions.")
            return {"event": child}
        if (
            opcode == 9
            and len(record) == 24
            and not record[1]
            and u32(record, 4) == u32(record, 8) == u32(record, 0x14) == 0
        ):
            controller = self.name(u32(record, 0x10))
            domain = self.controller_domain(controller)
            return dict(
                action="set_controller",
                controller=controller,
                value=in_range(f32(record, 0x0C), *domain, "Controller value"),
            )
        if opcode == 10 and len(record) == 4 and not record[1]:
            return {"action": "marker"}
        if opcode == 11:
            return None  # The compiler regenerates controller declarations for editable actions.
        if opcode == 13:
            baseline = bytearray(SETTINGS)
            baseline[0] = record[0]
            if len(record) > 5:
                baseline[5] = record[5]
            if len(record) == len(baseline) and 0 <= f32(record, 16) <= 3.4028234663852886e38:
                baseline[1] = record[1]
                baseline[16:20] = record[16:20]
            if record != baseline:
                reasons.append("Native event settings differ from the editable event header.")
            return None
        raise ValueError(f"Native opcode {opcode} is outside the editable action profile.")

    def report(self, index, opcode, offset, record, reasons, imported):
        self.unsupported.append(
            dict(
                event=self.catalog.events[index],
                event_index=index,
                opcode=opcode,
                offset=offset,
                raw_hex=record.hex(),
                reasons=reasons,
                imported=imported,
            )
        )

    def import_event(self, index):
        alias = self.event_alias(index)
        if index in self.active:
            raise ValueError("Nested event dependency has a cycle.")
        if alias in self.events:
            return alias
        record_data = self.raw_event(index)
        self.active.add(index)
        rows = []
        try:
            offset = 0
            marked_end = False
            while offset < len(record_data):
                try:
                    extent(record_data, offset, 4)
                    kind = record_data[offset]
                    opcode = kind & 15
                    size = u16(record_data, offset + 2) * 4
                    if size < 4:
                        raise ValueError("An event action has an invalid zero length.")
                    extent(record_data, offset, size)
                except ValueError as error:
                    self.report(index, None, offset, record_data[offset:], [str(error)], False)
                    break
                record = record_data[offset : offset + size]
                reasons = []
                action = None
                try:
                    action = self.action(opcode, record, reasons)
                    if action is not None and len(rows) == 16:
                        action = None
                        reasons.append("The editable event already contains sixteen actions.")
                except (ValueError, struct.error) as error:
                    reasons.append(str(error))
                if action is not None:
                    rows.append(action)
                if reasons:
                    self.report(index, opcode, offset, record, reasons, action is not None)
                offset += size
                if kind & 0x10:
                    marked_end = True
                    break
            if not marked_end or offset < len(record_data):
                self.report(
                    index,
                    None,
                    offset,
                    record_data[offset:],
                    ["The native action stream has an absent end marker or extra trailing bytes."],
                    False,
                )
        finally:
            self.active.remove(index)
        self.events[alias] = {"actions": rows}
        if (
            len(record_data) >= len(SETTINGS)
            and record_data[0] & 15 == 13
            and u16(record_data, 2) * 4 == len(SETTINGS)
            and 0 <= f32(record_data, 16) <= 3.4028234663852886e38
            and (record_data[1] != SETTINGS[1] or record_data[16:20] != SETTINGS[16:20])
        ):
            self.events[alias]["native_settings"] = dict(mode=record_data[1], range=f32(record_data, 16))
        return alias


def reconstruct_stock_event(catalog: StockCatalog, event_name: str) -> StockImport:
    """Read one selected authored event and its representable dependencies."""
    with catalog.bank.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        reader = EventReader(catalog, data, catalog.project.read_bytes())
        index = reader.event_index.get(event_name.casefold())
        if index is None:
            raise ValueError(f"{event_name!r} is absent from the authored event directory.")
        try:
            root = reader.import_event(index)
        except (ValueError, struct.error) as error:
            root = reader.event_alias(index)
            reader.events[root] = {"actions": []}
            blob = b""
            directory = u32(data, 0x68)
            at = u32(data, 0x70) + u32(data, directory + 8 * index + 4)
            if at + 4 <= len(data):
                declared = u16(data, at + 2)
                blob = data[at : min(len(data), at + 4 + declared)]
            reader.report(index, None, 0, blob, [str(error)], False)
        used_sources = set()
        for event in reader.events.values():
            for action in event["actions"]:
                for layer in action.get("layers", ()):
                    if isinstance(layer, str):
                        used_sources.add(layer)
                    elif "source" in layer:
                        used_sources.add(layer["source"])
                    else:
                        used_sources.update(layer.get("variants", ()))
        sources = {key: value for key, value in reader.sources.items() if key in used_sources}
        return StockImport(root, reader.events, sources, tuple(reader.unsupported), reader.event_names)
