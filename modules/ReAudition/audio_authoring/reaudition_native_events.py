"""Read native Miles v40 event structure without imposing authoring limits.

Selector masks, root-relative child links and extended headers follow the retained
Miles export; Play directory offsets follow the v40
writer, as do dispatch and control records.
Unnamed flag bits and unresolved words remain native numeric fields.
"""

import math
import mmap
import struct
from reaudition_stock_import import EventReader, StockImport, NONE, extent, u16, u32, f32

MODES = {0: "source", 1: "random", 2: "avoid_last", 3: "sequence", 4: "shuffle", 5: "switch"}


class NativeEventReader(EventReader):
    def __init__(self, *args):
        super().__init__(*args)
        self.node_count = 0

    def expression(self, reference):
        if reference == NONE:
            return None
        if reference & 0x80000000:
            return {"reference": reference, "external": True}
        at = u32(self.data, 0x88) + reference
        end = u32(self.data, 0x90)
        if not 0 <= at <= end - 8:
            raise ValueError("Expression exceeds the bank expression section.")
        count = self.data[at]
        ref = u32(self.data, at + 4)
        row = {
            "reference": reference,
            "native_flags": list(self.data[at + 1 : at + 4]),
            "controller": None if ref == NONE else self.name(ref),
        }
        if count == 0:
            if at + 16 > end:
                raise ValueError("Range expression exceeds its section.")
            low, high = struct.unpack_from("<ff", self.data, at + 8)
            row.update(kind="constant" if low == high else "range", minimum=low, maximum=high)
        else:
            if at + 8 + 24 * count > end:
                raise ValueError("Curve knots exceed the expression section.")
            knots = struct.unpack_from(f"<{count}f", self.data, at + 8)
            segments = []
            for i, knot in enumerate(knots):
                start, end_value, shape_start, shape_end, shape, boundary, flags = struct.unpack_from(
                    "<4fBBH", self.data, at + 8 + 4 * count + 20 * i
                )
                segments.append(
                    {
                        "input": knot,
                        "start": start,
                        "end": end_value,
                        "shape_start": shape_start,
                        "shape_end": shape_end,
                        "shape_code": shape,
                        "boundary": boundary,
                        "native_flags": flags,
                    }
                )
            row.update(kind="curve", segments=segments)
        return row

    def selector(self, record, pointer, origin=None, active=None):
        if origin is None:
            origin = pointer
            # A selector node takes at least 8 bytes: more visits than the record can hold
            # means shared nodes are being expanded again.
            self.node_budget = len(record) // 8
        active = set() if active is None else active
        if pointer in active:
            raise ValueError("Cyclic source selector.")
        self.node_budget -= 1
        if self.node_budget < 0:
            raise ValueError("Native selector re-expands shared nodes beyond the record's node capacity.")
        extent(record, pointer, 8)
        tag, weight, count = struct.unpack_from("<BBH", record, pointer)
        mode = tag & 7
        if mode not in MODES:
            raise ValueError(f"Unknown native source-selection mode {mode}.")
        row = {
            "selection": MODES[mode],
            "mode": mode,
            "native_flags": tag & ~7,
            "weight": weight,
            "offset": pointer,
            "enabled": bool(weight),
        }
        if mode == 0:
            ref = u32(record, pointer + 4)
            row['source_reference'] = ref
            name = self.name(ref)
            row.update(source=self.source(name), source_name=name)
            return row
        extent(record, pointer, 16 if tag & 0x80 else 12)
        row['control_word'] = u32(record, pointer + 4)
        row['state_reference'] = u32(record, pointer + 8)
        if tag & 0x80:
            row['native_cache_duration'] = u32(record, pointer + 12)
        if mode == 5:
            row['expression'] = self.expression(row['control_word'])
        table = pointer + 12 + (4 if tag & 0x80 else 0)
        extent(record, table, 2 * count)
        active.add(pointer)
        try:
            row['children'] = [
                self.selector(record, origin + 4 * u16(record, table + 2 * i), origin, active) for i in range(count)
            ]
        finally:
            active.remove(pointer)
        return row

    def native_routes(self, record):
        cursor = 4 * u16(record, 0x6E)
        routes = []
        for index in range((record[6] & 15) + 1):
            extent(record, cursor, 16)
            kind, route_index, flags, bus, gain, delay = struct.unpack_from("<BBHIII", record, cursor)
            count = flags & 0xFFF
            extent(record, cursor + 16, count * 8)
            route = {
                "bus": bus,
                "route_index": route_index,
                "route_kind": kind,
                "native_flags": flags,
                "spatial": not bool(flags & 0x4000),
                "delay_native": delay,
                "channel_matrix": [
                    {"code": code, "gain": value}
                    for code, value in struct.iter_unpack("<If", record[cursor + 16 : cursor + 16 + count * 8])
                ],
            }
            if flags & 0x8000:
                route['gain_expression'] = self.expression(gain)
            else:
                linear = struct.unpack("<f", struct.pack("<I", gain))[0]
                route['linear_gain'] = linear
                route['gain_db'] = 20 * math.log10(linear) if linear > 0 and math.isfinite(linear) else None
            routes.append(route)
            cursor += 16 + count * 8
        return routes

    def play(self, record, reasons):
        extent(record, 0, 0x80)
        group_base, layer_base, tree_base, group_table = (
            4 * u16(record, offset) for offset in (0x72, 0x74, 0x76, 0x7A)
        )
        group_count = record[0x61]
        extent(record, group_table, group_count * 2)
        groups = []
        all_layers = []
        for index in range(group_count):
            at = group_base + 4 * u16(record, group_table + 2 * index)
            extent(record, at, 0x58)
            count = record[at + 4]
            first = layer_base + 4 * record[at + 6]
            extent(record, first, count * 0x20)
            layers = []
            for j in range(count):
                layer_at = first + j * 0x20
                ref = u32(record, layer_at)
                flags = u16(record, layer_at + 4)
                layer = {
                    "index": j,
                    "native_flags": flags,
                    "selector": None if ref == NONE else self.selector(record, tree_base + 4 * ref),
                    "native_words": {hex(k): u32(record, layer_at + k) for k in range(0, 0x20, 4)},
                }
                layer['gain_expression' if flags & 1 else 'gain_db'] = (
                    self.expression(u32(record, layer_at + 8)) if flags & 1 else f32(record, layer_at + 8)
                )
                layer['pitch_expression' if flags & 2 else 'pitch_st'] = (
                    self.expression(u32(record, layer_at + 0x10)) if flags & 2 else f32(record, layer_at + 0x10)
                )
                layers.append(layer)
            group = {
                "index": index,
                "layers": layers,
                "plays": u32(record, at + 0x40) or "forever",
                "native_controller_word": u16(record, at + 0x10),
                "native_transition_fields": {"byte_07": record[at + 7], "byte_08": record[at + 8]},
                "native_words": {hex(k): u32(record, at + k) for k in range(0, 0x58, 4)},
            }
            # Preserve optional transition/extension bytes up to the next indexed region.
            boundary = min(
                (value for value in (group_table, tree_base, len(record)) if value > at + 0x58), default=at + 0x58
            )
            group['native_extension_hex'] = record[at + 0x58 : boundary].hex()
            groups.append(group)
            all_layers.extend(layers)
        flags = u32(record, 0x7C)
        routes = self.native_routes(record)
        row = {
            "action": "play",
            "groups": groups,
            "layers": all_layers,
            "routes": routes,
            "native_parameter_flags": flags,
            "native_voice_class_word": u32(record, 0x4C),
            "start_delay_ms": f32(record, 0x50),
            "pitch_random_st": f32(record, 0x0C),
            "gain_random_native": f32(record, 8),
            "native_scalar_words": {
                hex(k): u32(record, k) for k in (0x10, 0x14, 0x18, 0x2C, 0x34, 0x40, 0x48, 0x54, 0x58, 0x5C)
            },
        }
        row['gain_expression' if flags & 1 else 'gain_db'] = (
            self.expression(u32(record, 0x3C)) if flags & 1 else f32(record, 0x3C)
        )
        row['pitch_expression' if flags & 4 else 'pitch_st'] = (
            self.expression(u32(record, 0x38)) if flags & 4 else f32(record, 0x38)
        )
        if routes:
            row.update(
                bus=routes[0]['bus'],
                route_kind=routes[0]['route_kind'],
                spatial=routes[0]['spatial'],
                route_gain_db=routes[0].get('gain_db'),
                sends=routes[1:],
            )
        return row

    def string_reference(self, reference):
        if reference == NONE:
            return None
        if reference & 0x80000000:
            return {"external_string_reference": reference}
        return self.name(reference)

    @staticmethod
    def record_words(record, start=4):
        return {
            hex(at): {"unsigned": u32(record, at), "float": f32(record, at)} for at in range(start, len(record) - 3, 4)
        }

    def target_action(self, record):
        extent(record, 0, 24)
        ref, flags, mode, repeats, operation, start, end = struct.unpack_from("<IBBhIff", record, 4)
        row = {
            "action": {0: "stop", 1: "bus_disable", 2: "bus_enable", 3: "seek", 4: "loop_control"}.get(
                operation, "native_target_control"
            ),
            "operation": operation,
            "native_flags": flags,
            "operand_mode": record[1],
            "end_operand_mode": mode,
            "repeats": repeats,
            "target_reference": ref,
            "start_value": start,
            "end_value": end,
            "start_word": u32(record, 16),
            "end_word": u32(record, 20),
        }
        if ref == NONE:
            row['target_kind'] = "none"
        elif flags & 0x40:
            row.update(target_kind="event", target=self.string_reference(ref))
        else:
            row.update(target_kind="bus", bus=ref, exclude_matching_bus=bool(flags & 1))
        # Control targets are filters on existing voices, not events to execute.
        # Do not import their sources as if they were nested Play dependencies.
        if operation == 0:
            row['fade_ms'] = start
            row['fade_mode'] = "native_default" if start == -1 else "explicit"
        elif operation == 3:
            row['position_operand'] = {"mode": record[1], "word": u32(record, 16), "float": start}
        elif operation == 4:
            row.update(
                update_loop_start=bool(flags & 2), update_loop_end=bool(flags & 4), break_loop=bool(flags & 0x20)
            )
        if len(record) > 24:
            row['native_extension_words'] = self.record_words(record, 24)
        return row

    def action(self, opcode, record, reasons):
        if opcode == 0:
            return self.play(record, reasons)
        if opcode == 1:
            extent(record, 0, 12)
            group, state = u32(record, 4), u32(record, 8)
            return {
                "action": "set_mix_state",
                "mix_group": self.string_reference(group),
                "state": self.string_reference(state),
                "native_flags": record[1],
                "native_transition_parameters": self.record_words(record, 12),
            }
        if opcode == 2:
            return self.target_action(record)
        if opcode in (3, 4, 5, 6, 7, 14, 15):
            # The exact-build native dispatch has no handler for these IDs.
            return {
                "action": "native_noop",
                "opcode": opcode,
                "dispatch_behavior": "Ignored by this Miles build",
                "native_flags": record[1],
                "native_words": self.record_words(record),
            }
        if opcode == 8:
            extent(record, 0, 12)
            count, expression = record[4:6]
            extent(record, 12, 4 * count)
            references = [u32(record, 12 + 4 * i) for i in range(count)]
            children = []
            for ref in references:
                name = self.string_reference(ref)
                if isinstance(name, str):
                    # Cross-bank references remain symbolic when no catalog for
                    # that bank is open. They are valid references, not malformed actions.
                    local_name = name.removeprefix("/").split("/")
                    if len(local_name) == 2 and local_name[0].casefold() != self.catalog.bank_name.casefold():
                        children.append({"bank": local_name[0], "event": local_name[1], "resolution": "external_bank"})
                        continue
                    lookup = local_name[-1]
                    index = self.event_index.get(lookup.casefold())
                    if index is None:
                        children.append({"event": name, "resolution": "runtime_reference"})
                        continue
                    child = self.event_alias(index)
                    if index not in self.active:
                        self.import_event(index)
                    children.append(child)
                else:
                    children.append(name)
            row = {
                "action": "nested_event",
                "events": children,
                "native_flags": record[1],
                "native_expression_flag": expression,
                "selection_word": u32(record, 8),
            }
            if expression:
                row['selection_expression'] = self.expression(u32(record, 8))
            else:
                row['selected_index'] = u32(record, 8)
            return row
        if opcode == 9:
            extent(record, 0, 24)
            return {
                "action": "set_controller",
                "controller": self.string_reference(u32(record, 16)),
                "value": f32(record, 12),
                "transition_duration_native": f32(record, 4),
                "transition_delay_native": f32(record, 8),
                "native_flags": record[1],
                "native_transition_shape": u32(record, 20),
                "native_words": self.record_words(record),
            }
        if opcode == 10:
            return {"action": "marker", "native_flags": record[1]}
        if opcode == 11:
            count = record[1]
            extent(record, 4, 4 * count)
            return {
                "action": "controller_declarations",
                "controllers": [self.string_reference(u32(record, 4 + 4 * i)) for i in range(count)],
                "native_extension_words": self.record_words(record, 4 + 4 * count),
            }
        if opcode == 12:
            extent(record, 0, 16)
            flags = record[1]
            row = {
                "action": "randomize_emitter_position",
                "native_flags": flags,
                "position_space_index": record[4],
                "use_position_space": bool(flags & 4),
                "native_words": self.record_words(record),
            }
            if flags & 1:
                row['position_expression'] = self.expression(u32(record, 8))
            row['radius_expression' if flags & 2 else 'radius'] = (
                self.expression(u32(record, 12)) if flags & 2 else f32(record, 12)
            )
            return row
        if opcode == 13:
            extent(record, 0, 20)
            return {
                "action": "event_settings",
                "native_flags": record[1],
                "native_flag_byte_04": record[4],
                "controller_declaration_count": record[5],
                "native_flag_word_06": u16(record, 6),
                "native_timing_words": [
                    {"value": u16(record, at), "unset": u16(record, at) == 0xFFFF} for at in (8, 10, 12, 14)
                ],
                "native_distance_value": f32(record, 16),
                "native_words": self.record_words(record),
            }
        raise ValueError(f"Opcode {opcode} exceeds the four-bit native dispatch.")

    def import_event(self, index):
        alias = self.event_alias(index)
        if index in self.active:
            return alias
        if alias in self.events:
            return alias
        data = self.raw_event(index)
        self.active.add(index)
        rows = []
        self.events[alias] = {"actions": rows}
        offset = 0
        marked_end = False
        try:
            while offset < len(data):
                extent(data, offset, 4)
                kind = data[offset]
                opcode = kind & 15
                size = 4 if opcode == 10 else u16(data, offset + 2) * 4
                if size < 4:
                    raise ValueError("An event action has zero length.")
                extent(data, offset, size)
                record = data[offset : offset + size]
                reasons = []
                try:
                    action = self.action(opcode, record, reasons)
                except (ValueError, struct.error) as error:
                    action = {"action": "unresolved_native", "opcode": opcode, "raw_hex": record.hex()}
                    reasons.append(str(error))
                if action is not None:
                    action.update(native_opcode=opcode, native_offset=offset, native_record_flags=kind & ~15)
                    rows.append(action)
                if reasons:
                    self.report(index, opcode, offset, record, reasons, action is not None)
                offset += size
                if kind & 0x10:
                    marked_end = True
                    break
            if not marked_end or offset < len(data):
                self.report(
                    index,
                    None,
                    offset,
                    data[offset:],
                    ["Native action stream has no end marker or has trailing data."],
                    False,
                )
        except (ValueError, struct.error) as error:
            self.report(index, None, offset, data[offset:], [str(error)], False)
        finally:
            self.active.remove(index)
        return alias


def inspect_stock_event(catalog, event_name):
    if catalog.format_version == 13:
        from reaudition_tf2 import inspect_event

        return inspect_event(catalog, event_name)
    with catalog.bank.open("rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
        reader = NativeEventReader(catalog, data, catalog.project.read_bytes())
        index = reader.event_index.get(event_name.casefold())
        if index is None:
            raise ValueError(f"{event_name!r} is absent from the bank.")
        root = reader.import_event(index)
        return StockImport(root, reader.events, reader.sources, tuple(reader.unsupported), reader.event_names)
