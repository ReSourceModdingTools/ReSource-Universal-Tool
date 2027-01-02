"""Compile a desktop Miles v40 bank and a matching Season 3 Apex project."""

import argparse
from array import array
import hashlib
import zlib
import io
import json
import math
from pathlib import Path
import re
import struct
import sys
import wave
import audio_profiles
from bank_states import GROUP, free_start, game_layout, moved, refit, state_size
from miles_v13_mix import write_voice_class
from miles_v40_occlusion import (
    chain_controllers,
    controller_inputs,
    curve_from_json,
    occlusion_axes,
    filters_from_json,
    pack_expression,
    pack_filter_chain,
    shifted_gain,
    stock_occlusion,
)
from miles_v40_switches import (
    CONTAINER_FIELDS,
    build_state_helpers,
    switch_band_edges,
    switch_input_range,
    validate_states,
)

PROJECT_SHA = "0bda5d444da839528fb6dd42d02459adbb69e1fa0f842f761132ec64c8f475a5"
# Bank-format profile (audio_profiles.json bank_format); the packer and importers share these.
_FORMAT = audio_profiles.bank_format()
GAIN_MIN, GAIN_MAX = _FORMAT["gain_db_range"]
DELAY_MS_MAX = _FORMAT["delay_ms_max"]
NAME_MAX = _FORMAT["name_max_chars"]
BANK_RATE_MIN, BANK_RATE_MAX = _FORMAT["bank_rate_range"]
EDITABLE = audio_profiles.editable()
# Native field widths: u8 counts/ids/weights, u16 event length and preview rate.
U8_MAX = 0xFF
U16_MAX = 0xFFFF
EFFECT_BUSES = {"reverb_small": 7, "reverb_large": 8, "convolution": 9}
SETTINGS = struct.pack("<BBHBBH4HI", 13, 1, 5, 0, 0, 8, *([0xFFFF] * 4), 0x7F7FFFFF)
CURVE_SHAPES = {"linear": 0, "step": 2, "quadratic": 3, "cubic": 6}
# Where a Play holds the curves over the distance to the listener.
DISTANCE_CURVES = {"distance_gain_db": 0x20, "distance_lowpass_hz": 0x24, "distance_spread": 0x28}
SELECTION_MODES = {"random": 1, "avoid_last": 2, "sequence": 3, "shuffle": 4, "switch": 5}
CONTAINER_TYPES = ("random", "sequence", "property", "blend", "switch")
PCM_DISTORTION_MODES = {"soft_clip": "Soft saturation", "hard_clip": "Hard clipping"}
PCM_DRIVE_MAX_DB = 36
PCM_DRIVE_DEFAULT_DB = 6
BINK_AUTHORING_CHANNELS = range(1, 9)
# The native decoder has four mono/stereo subdecoder slots (1–8 channels).
BINK_PREVIEW_CHANNELS = tuple(range(1, 9))
PCM_PROCESSING_FIELDS = (
    "fade_in_ms",
    "fade_out_ms",
    "loop_crossfade_ms",
    "lowpass_hz",
    "highpass_hz",
    "peak_dbfs",
    "distortion",
    "drive_db",
)


def align(n, step=8):
    return (n + step - 1) & -step


def append(buffer, data, step=8):
    at = align(len(buffer), step)
    buffer.extend(bytes(at - len(buffer)))
    buffer.extend(data)
    return at


def pcm_info(path, processing=None):
    with wave.open(str(path), "rb") as wav:
        rate, frames, channels = wav.getframerate(), wav.getnframes(), wav.getnchannels()
        if not 0 < rate <= 0xFFFF or (wav.getsampwidth(), wav.getcomptype()) != (2, "NONE") or channels not in (1, 2):
            raise ValueError("Expected mono or stereo signed 16-bit PCM WAVE with a uint16 sample rate")
        raw = wav.readframes(frames) if 0 < frames <= 0xFFFFFFFF else b""
        if not raw or len(raw) != frames * channels * 2:
            raise ValueError("Expected complete PCM with a nonzero uint32 frame count")
    if not processing:
        return path.read_bytes(), frames
    keys(processing, (), PCM_PROCESSING_FIELDS)
    fade_in, fade_out, overlap = (
        round(rate / 1000 * number(processing.get(field, 0), 0, frames * 1000 / rate, field))
        for field in ("fade_in_ms", "fade_out_ms", "loop_crossfade_ms")
    )
    if overlap and (overlap < 2 or overlap * 2 > frames or frames - overlap < 1):
        raise ValueError("Loop crossfade needs at least two frames and can cover at most half the clip")
    if fade_in + fade_out > frames - overlap:
        raise ValueError("The fades must fit within the processed clip duration")
    samples = array("h")
    samples.frombytes(raw)
    if sys.byteorder != "little":
        samples.byteswap()
    for field in ("highpass_hz", "lowpass_hz"):
        if field in processing:
            filter_pcm(
                samples,
                rate,
                number(processing[field], 20, min(20000, (rate - 1) / 2), field),
                channels=channels,
                highpass=field == "highpass_hz",
            )
    if "distortion" in processing:
        mode = processing["distortion"]
        if not isinstance(mode, str) or mode not in PCM_DISTORTION_MODES:
            raise ValueError(f"Unknown PCM distortion mode {mode!r}")
        drive = number(processing.get("drive_db", PCM_DRIVE_DEFAULT_DB), 0, PCM_DRIVE_MAX_DB, "Distortion drive")
        gain = 10 ** (drive / 20)
        if mode == "soft_clip":
            samples = array("h", (round(32767 * math.tanh(sample * gain / 32768)) for sample in samples))
        else:
            samples = array("h", (max(-32768, min(32767, round(sample * gain))) for sample in samples))
    elif "drive_db" in processing:
        raise ValueError("Distortion drive requires a PCM distortion mode.")
    if "peak_dbfs" in processing:
        target = number(processing["peak_dbfs"], -60, 0, "Peak normalization level")
        peak = max(map(abs, samples))
        if peak:
            gain = 32767 * 10 ** (target / 20) / peak
            samples = array("h", (round(value * gain) for value in samples))
    if overlap:
        tail = channels * (frames - overlap)
        for i in range(overlap):
            t = i / (overlap - 1)
            for channel in range(channels):
                head_sample = channels * i + channel
                tail_sample = tail + head_sample
                samples[tail_sample] = round(samples[tail_sample] * (1 - t) + samples[head_sample] * t)
        del samples[: channels * overlap]
        frames -= overlap
    for count, reverse in ((fade_in, False), (fade_out, True)):
        for i in range(count):
            t = i / max(count - 1, 1)
            at = channels * (frames - 1 - i if reverse else i)
            for channel in range(channels):
                samples[at + channel] = round(samples[at + channel] * t)
    if sys.byteorder != "little":
        samples.byteswap()
    result = io.BytesIO()
    with wave.open(result, "wb") as wav:
        wav.setparams((channels, 2, rate, frames, "NONE", "not compressed"))
        wav.writeframes(samples.tobytes())
    return result.getvalue(), frames


def filter_pcm(samples, rate, cutoff, *, highpass, channels=2):
    omega = 2 * math.pi * cutoff / rate
    cosine = math.cos(omega)
    alpha = math.sin(omega) / math.sqrt(2)
    denominator = 1 + alpha
    b0 = (1 + cosine if highpass else 1 - cosine) / (2 * denominator)
    b1 = -2 * b0 if highpass else 2 * b0
    a1, a2 = -2 * cosine / denominator, (1 - alpha) / denominator
    for channel in range(channels):
        x1 = x2 = y1 = y2 = 0.0
        for index in range(channel, len(samples), channels):
            value = samples[index]
            filtered = b0 * (value + x2) + b1 * x1 - a1 * y1 - a2 * y2
            samples[index] = max(-32768, min(32767, round(filtered)))
            x2, x1, y2, y1 = x1, value, y1, filtered


class Recording:
    """An encoded Bink recording inside another file, as a source of build_project(). It is read when it is written."""

    def __init__(self, name, read):
        self.name, self.read = name, read


def bink_info(path, *, for_preview=False, data=None):
    """(bytes, frames, rate, size of the resident part) of a Bink recording. data: its bytes, when they are read already."""
    if data is None:
        data = path.read_bytes()
    if len(data) < 24 or data[:4] != b"1FCB" or data[4] not in ((0, 1, 2) if for_preview else (2,)):
        raise ValueError(f"Expected a supported Bink Audio source: {path}")
    channels, rate, frames, maximum, _, encoded_size, seek_count, seek_step = struct.unpack_from("<BHIHHIHH", data, 5)
    layouts = BINK_PREVIEW_CHANNELS if for_preview else BINK_AUTHORING_CHANNELS
    if data[4] < 2:
        seek_count = struct.unpack_from("<I", data, 20)[0]
        seek_step = 0
    if (
        channels not in layouts
        or not (0 < rate <= U16_MAX if for_preview else BANK_RATE_MIN <= rate <= BANK_RATE_MAX)
        or not frames
        or encoded_size != len(data)
        or (data[4] == 2 and not seek_step)
    ):
        raise ValueError(f"Invalid Bink Audio metadata: {path}")
    cursor = 24 + 2 * seek_count
    prefix_size = cursor
    packet_count = 0
    while cursor < len(data):
        if cursor + 4 > len(data):
            raise ValueError(f"Truncated Bink Audio packet: {path}")
        sync, payload_size = struct.unpack_from("<HH", data, cursor)
        header_size = 4
        if payload_size == 0xFFFF and cursor + 8 <= len(data):
            (payload_size,) = struct.unpack_from("<H", data, cursor + 4)
            header_size = 8
        packet_size = header_size + payload_size
        if sync != 0x9999 or not 0 < payload_size <= maximum or cursor + packet_size > len(data):
            raise ValueError(f"Invalid Bink Audio packet at byte {cursor}: {path}")
        if seek_step == 1 and (
            packet_count >= seek_count or struct.unpack_from("<H", data, 24 + 2 * packet_count)[0] != packet_size
        ):
            raise ValueError(f"Bink Audio seek table disagrees with packet boundaries: {path}")
        cursor += packet_size
        packet_count += 1
        if packet_count <= 4:
            prefix_size = cursor
    if not packet_count or (seek_step == 1 and packet_count != seek_count):
        raise ValueError(f"Incomplete Bink Audio packet table: {path}")
    return data, frames, rate, prefix_size


def play_action(layers, routes, plays, gain_db, state_index, container_states, route_settings=None):
    route_settings = route_settings or [{} for _ in routes]
    route_bytes = sum(16 + 8 * len(row.get("channel_matrix", [])) for row in route_settings)
    layer_at = (max(0x100, 0x80 + route_bytes) + 15) & ~15
    group_at = layer_at + 0x20 * len(layers)
    group_index_at = group_at + 0x7C
    nodes_at = group_index_at + 4
    nodes = bytearray()
    node_offsets = []
    selector_state = state_index + state_size()

    def source_pool(children, weight, mode, container_name, expression, root):
        """Write one pool. A child is (source, weight) or (children, weight, mode); offsets count from the root pool."""
        nonlocal selector_state
        count = len(children)
        state_ref = 0
        if mode & 7 != SELECTION_MODES["switch"]:
            state_ref = container_states.get(container_name)
            if state_ref is None:
                state_ref = selector_state
                selector_state += state_size(mode & 7, count)
                if container_name is not None:
                    container_states[container_name] = state_ref
        nodes.extend(struct.pack("<BBHII", mode, weight, count, expression, state_ref))
        table = len(nodes)
        nodes.extend(bytes(align(2 * count, 4)))
        for i, child in enumerate(children):
            struct.pack_into("<H", nodes, table + 2 * i, (len(nodes) - root) // 4)
            if isinstance(child[0], list):
                source_pool(*child, None, 1, root)
            else:
                nodes.extend(struct.pack("<BBHI", 0, child[1], 0, child[0]))

    for source_refs, _, mode, container_name, expression in layers:
        node_offsets.append(len(nodes) // 4)
        if len(source_refs) > 1 or isinstance(source_refs[0][0], list):
            source_pool(source_refs, 100, mode, container_name, expression, len(nodes))
        else:
            nodes.extend(struct.pack("<BBHI", 0, source_refs[0][1], 0, source_refs[0][0]))
    play = bytearray(nodes_at) + nodes
    struct.pack_into("<BBHBBBB", play, 0, 0, 1, len(play) // 4, 0, 0xFF, len(routes) - 1, 0)
    # Opaque defaults are the observed scalar bit patterns from the simple UI action.
    # Inactive optional references use the observed all-ones sentinel.
    defaults = {
        0x10: 0x3F2C824B,
        0x14: 0x3F800000,
        0x18: 0x3F800000,
        0x1C: 0xFFFFFFFF,
        0x24: 0xFFFFFFFF,
        0x28: 0xFFFFFFFF,
        0x30: 0xFFFFFFFF,
        0x34: 0x00030000,
        0x3C: 0xC1000000,
        0x40: 0x3F490FD0,
        0x48: 0x3F800000,
        0x4C: 25,
        0x54: 0xFFFFFFFF,
        0x5C: 4,
        0x68: 0xFFFFFFFF,
    }
    for offset, word in defaults.items():
        struct.pack_into("<I", play, offset, word)
    struct.pack_into("<f", play, 0x3C, gain_db)
    struct.pack_into("<BBHI", play, 0x60, 0, 1, len(play) // 4, state_index)
    struct.pack_into(
        "<8H",
        play,
        0x6C,
        0xFFFF,
        0x20,
        layer_at // 4,
        group_at // 4,
        layer_at // 4,
        nodes_at // 4,
        len(play) // 4,
        group_index_at // 4,
    )
    route_at = 0x80
    for index, ((bus, db), settings) in enumerate(zip(routes, route_settings)):
        linear = 0.0 if db == GAIN_MIN else 10 ** (db / 20)
        matrix = settings.get("channel_matrix", [])
        kind = integer(settings.get("route_kind", 1), 0, 2, "Route kind")
        if not isinstance(matrix, list) or len(matrix) > 4095:
            raise ValueError("Invalid route channel matrix")
        struct.pack_into("<BBHIfI", play, route_at, kind, index, 0x4000 | len(matrix), bus, linear, 0)
        for pair_index, pair in enumerate(matrix):
            keys(pair, ("code", "gain"), ())
            code = integer(pair["code"], 0, 0xFFFFFFFF, "Channel matrix code")
            gain = number(pair["gain"], -16, 16, "Channel matrix gain")
            struct.pack_into("<If", play, route_at + 16 + 8 * pair_index, code, gain)
        route_at += 16 + 8 * len(matrix)
    for index, (_, level, _, _, _) in enumerate(layers):
        at = layer_at + index * 0x20
        struct.pack_into("<I", play, at, node_offsets[index])
        struct.pack_into("<f", play, at + 8, level)
        struct.pack_into("<2I", play, at + 0x18, 0xFFFFFFFF, 0x7F7FFFFF)
    # The first word is the name of the group: the first name of the bank (a word that is no start of a name of this bank
    # would be read from the middle of another one).
    struct.pack_into("<4I", play, group_at, 0, len(layers), 1, 0x01000000)
    struct.pack_into("<I", play, group_at + 0x2C, 0xFFFFFFFF)
    struct.pack_into("<2I", play, group_at + 0x40, plays, 1)
    struct.pack_into("<5IH", play, group_at + 0x58, *([0xFFFFFFFF] * 5), 0xFFFF)
    struct.pack_into("<H", play, group_at + 0x70, 0xFF04)
    return play, selector_state


def event_blob(actions, controller_refs=(), native_settings=None):
    actions[-1][0] |= 0x10
    settings = bytearray(SETTINGS)
    if native_settings is not None:
        keys(native_settings, ("mode", "range"), ())
        settings[1] = integer(native_settings["mode"], 0, U8_MAX, "Event settings mode")
        struct.pack_into(
            "<f", settings, 16, number(native_settings["range"], 0, 3.4028234663852886e38, "Event settings range")
        )
    reference_count = len(controller_refs)
    if reference_count > U8_MAX:
        raise ValueError("Event controller count exceeds the declaration byte")
    settings[5] = reference_count
    declaration = b""
    if controller_refs:
        declaration = struct.pack(f"<BBH{reference_count}I", 11, reference_count, reference_count + 1, *controller_refs)
    event = settings + declaration + b"".join(actions)
    if len(event) > U16_MAX:
        raise ValueError("Serialized event exceeds Miles 16-bit length")
    return struct.pack("<HH", len(event), len(event)) + event


def u32(buffer, offset):
    return struct.unpack_from("<I", buffer, offset)[0]


def checked_name(name):
    if not isinstance(name, str) or not re.fullmatch(rf"[a-z][a-z0-9_]{{0,{NAME_MAX - 1}}}", name):
        raise ValueError(f"Expected a lowercase ASCII identifier, got {name!r}")
    return name


def checked_event_name(name):
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9_]+", name):
        raise ValueError(f"Expected an ASCII event identifier, got {name!r}")
    return name


def keys(row, required, optional=()):
    if not isinstance(row, dict) or set(row) - set(required) - set(optional) or set(required) - set(row):
        raise ValueError(f"Expected keys {', '.join(required)} and optional {', '.join(optional)} in {row!r}")


def number(value, lower, upper, label):
    if type(value) not in (int, float) or not lower <= value <= upper:
        raise ValueError(f"{label} must be a number from {lower} to {upper}")
    return float(value)


def integer(value, lower, upper, label):
    if type(value) is not int or not lower <= value <= upper:
        raise ValueError(f"{label} must be an integer from {lower} to {upper}")
    return value


def project_name(project, strings, ref):
    if ref == 0xFFFFFFFF:
        return ""
    at = strings + ref
    return project[at : project.index(0, at)].decode("ascii")


def install_controllers(project, definitions):
    if not isinstance(definitions, dict):
        raise ValueError("Controllers must be an object with 1 definition per name")
    table, count, strings = (u32(project, p) for p in (0x10, 0xE4, 0x18))
    rows = bytearray(project[table : table + 0x2C * count])
    layout = {}
    for i in range(count):
        at = i * 0x2C
        name = project_name(project, strings, u32(rows, at))
        layout[name.casefold()] = (name, *struct.unpack_from("<ff", rows, at + 4))
    for name, entry in sorted(definitions.items()):
        if not re.fullmatch(r"[A-Za-z0-9_]+", name) or name.casefold() in layout:
            raise ValueError(f"Expected a new controller identifier, got {name!r}")
        keys(entry, ("min", "max", "default"))
        minimum = number(entry["min"], -100000, 100000, "Controller minimum")
        maximum = number(entry["max"], minimum, 100000, "Controller maximum")
        if struct.pack("<f", minimum) == struct.pack("<f", maximum):
            raise ValueError("Controller minimum and maximum must be distinct")
        initial = number(entry["default"], minimum, maximum, "Controller default")
        ref = append(project, name.encode("ascii") + b"\0", 1) - strings
        row = bytearray(0x2C)
        struct.pack_into("<Ifff", row, 0, ref, minimum, maximum, initial)
        struct.pack_into("<IH", row, 0x20, 0xFFFFFFFF, 0xFFFF)
        rows.extend(row)
        layout[name.casefold()] = (name, minimum, maximum)
    if definitions:
        struct.pack_into("<Q", project, 0x10, append(project, rows))
        struct.pack_into("<I", project, 0xE4, len(rows) // 0x2C)
    return layout


def overflow_flag(value):
    if value not in ("virtualize", "stop"):
        raise ValueError("Voice overflow must be 'virtualize' or 'stop'")
    return int(value == "virtualize")


def voice_class_stride(project):
    """Bytes per voice class of a sound project. Builds of the game differ (0x40 and 0x44), and the project does not state it, so the rows do:
    the smallest row with an id of its own and a readable name in every row."""
    table, strings, count = u32(project, 0x80), u32(project, 0x18), project[0xF3]
    if not count:
        raise ValueError("The sound project has no voice class")

    def named(ref):
        at = strings + ref
        return ref == 0xFFFFFFFF or (at < len(project) and 32 <= project[at] < 127)

    for stride in range(0x18, (len(project) - table) // count + 1, 4):
        rows = range(table, table + stride * count, stride)
        if len({project[at + 0x17] for at in rows}) == count and all(named(u32(project, at)) for at in rows):
            return stride
    raise ValueError("The voice classes of the sound project are not readable")


def install_voice_classes(project, voices):
    keys(voices, (), ("physical_limit", "virtual_limit", "overflow", "classes"))
    if "physical_limit" in voices:
        project[0xF5] = integer(voices["physical_limit"], 0, U8_MAX, "Project physical voices")
    if "virtual_limit" in voices:
        struct.pack_into("<H", project, 0xF8, integer(voices["virtual_limit"], 0, 65534, "Project virtual voices"))
    if "overflow" in voices:
        project[0xF6] = overflow_flag(voices["overflow"])
    definitions = voices.get("classes", {})
    if not isinstance(definitions, dict):
        raise ValueError("Voice classes must be an object with 1 definition per name")
    if not definitions:
        return {}
    table, strings, count = u32(project, 0x80), u32(project, 0x18), project[0xF3]
    stride = voice_class_stride(project)
    rows = bytearray(project[table : table + stride * count])
    ids = {rows[i * stride + 0x17] for i in range(count)}
    names = {project_name(project, strings, u32(rows, i * stride)).casefold() for i in range(count)}
    authored = {}
    free = iter(sorted(set(range(U8_MAX)) - ids))
    for name, spec in sorted(definitions.items()):
        checked_name(name)
        if name in names:
            raise ValueError(f"Voice class {name} already exists in the stock project")
        keys(spec, ("physical_limit", "virtual_limit"), ("overflow", "inherit_index"))
        parent = integer(spec.get("inherit_index", 62), 0, count - 1, "Stock voice class index")
        slot = next(free, None)
        if slot is None or count + len(authored) >= U8_MAX:
            raise ValueError(f"A sound project holds up to {U8_MAX} voice classes: {count} are its own, so {name} has no place")
        row = bytearray(rows[parent * stride : (parent + 1) * stride])
        ref = append(project, name.encode("ascii") + b"\0", 1) - strings
        struct.pack_into("<I", row, 0, ref)
        struct.pack_into(
            "<HBB",
            row,
            0x10,
            integer(spec["virtual_limit"], 0, 65534, "Class virtual voices"),
            integer(spec["physical_limit"], 0, U8_MAX, "Class physical voices"),
            overflow_flag(spec.get("overflow", "virtualize")),
        )
        row[0x17] = slot
        rows.extend(row)
        authored[name] = slot
    if authored:
        struct.pack_into("<Q", project, 0x80, append(project, rows))
        project[0xF3] = len(rows) // stride
    return authored


def curve(expressions, points, domain, limits, label, name_ref=0xFFFFFFFF, offset_db=0):
    if not isinstance(points, list) or not 1 <= len(points) <= U8_MAX:  # a curve has its number of points in 1 byte
        raise ValueError(f"{label} needs 1 to {U8_MAX} [input, output] points")
    inputs, outputs, shapes = [], [], []
    for pair in points:
        if not isinstance(pair, list) or len(pair) not in (2, 3):
            raise ValueError(f"Each {label} point must be [input, output] or [input, output, shape]")
        shape = pair[2] if len(pair) == 3 else "linear"
        if not isinstance(shape, str) or shape not in CURVE_SHAPES:
            raise ValueError(f"Unknown curve shape {shape!r}")
        x = number(pair[0], *domain, f"{label} input")
        x = struct.unpack("<f", struct.pack("<f", x))[0]
        y = number(pair[1], *limits, f"{label} output")
        y = number(y + offset_db, *limits, f"{label} output including base gain")
        if inputs and (
            x < inputs[-1] or x == inputs[-1] and not (y == outputs[-1] and shapes[-1] == CURVE_SHAPES["step"])
        ):
            raise ValueError(f"{label} inputs must increase except repeated keys at a constant step")
        inputs.append(x)
        outputs.append(y)
        shapes.append(CURVE_SHAPES[shape])
    block = bytearray(struct.pack(f"<BBHI{len(inputs)}f", len(inputs), 0, 0xFFFF, name_ref, *inputs))
    for first, last, shape in zip(outputs, outputs[1:] + outputs[-1:], shapes):
        block.extend(struct.pack("<4fBBH", first, last, 0, 0, shape, 0, 0))
    return append(expressions, block, 4)


def bind_curve(expressions, binding, controllers, used, intern, limits, label, offset_db=0):
    keys(binding, ("controller", "points"))
    name = binding["controller"]
    if not isinstance(name, str) or name.casefold() not in controllers:
        raise ValueError(f"Unregistered controller {name!r}")
    name, low, high = controllers[name.casefold()]
    used.add(name)
    return curve(expressions, binding["points"], (low, high), limits, label, intern(name), offset_db)


def project_buses(project):
    base, strings, count = u32(project, 0x28), u32(project, 0x18), u32(project, 0xE8)
    names = {}
    for index in range(count):
        ref = u32(project, base + 0x80 * index)
        if ref != 0xFFFFFFFF:
            pos = strings + ref
            name = project[pos : project.index(0, pos)].decode("ascii").casefold()
            names.setdefault(name, []).append(index)
    return count, names


def bus_index(bus, count, names):
    if type(bus) is int and 0 <= bus < count:
        return bus
    if isinstance(bus, str):
        matches = names.get(bus.casefold(), [])
        if len(matches) == 1:
            return matches[0]
    raise ValueError(f"{bus!r} does not identify a unique project bus")


def audio_defaults(spec, item):
    parents = spec.get("audio_parents", {})
    records = spec.get("audio_properties", {})
    chain = []
    seen = set()
    while item:
        if item in seen:
            raise ValueError("Audio folders cannot contain a cycle")
        seen.add(item)
        chain.append(records.get(item, {}))
        parent = parents.get(item)
        item = f"folder:{parent}" if parent else None
    result = {}
    for record in reversed(chain):
        if record.get("force_2d"):
            result.pop("spatial", None)
        elif "spatial" in record:
            result.pop("force_2d", None)
        for key, value in record.items():
            if key in ("gain_db", "pitch_st"):
                result[key] = result.get(key, 0) + value
            elif key != "notes":
                result[key] = value
    return result


def play_with_audio_defaults(spec, action):
    layers = action["layers"]
    item = None
    if isinstance(layers, list) and len(layers) == 1:
        layer = layers[0]
        if isinstance(layer, str):
            item = f"source:{layer}"
        elif isinstance(layer, dict):
            if "source" in layer:
                item = f"source:{layer['source']}"
            elif "container" in layer:
                item = f"container:{layer['container']}"
    defaults = audio_defaults(spec, item)
    resolved = {**defaults, **action}
    if "gain_db" in defaults:
        resolved["gain_db"] = defaults["gain_db"] + number(action.get("gain_db", -8), GAIN_MIN, GAIN_MAX, "Action gain")
    if "pitch_st" in defaults:
        resolved["pitch_st"] = defaults["pitch_st"] + number(action.get("pitch_st", 0), -30, 30, "Action pitch")
    force_2d = action.get("force_2d", "spatial" not in action and defaults.get("force_2d", False))
    resolved.pop("force_2d", None)
    if force_2d:
        resolved.pop("spatial", None)
        if "sends" in resolved:
            resolved["sends"] = [
                dict(send, spatial=False) if isinstance(send, dict) else send for send in resolved["sends"]
            ]
    return resolved


def without_falloff(spec):
    """The events with a 3D Play that nobody gave a distance gain: it is as loud far away as it is close."""
    names = []
    for name, event in spec["events"].items():
        plays = (play_with_audio_defaults(spec, action) for action in event["actions"] if "layers" in action)
        if any(
            "spatial" in play and "distance_gain_db" not in {**play["spatial"], **play.get("native_curves", {})}
            for play in plays
        ):
            names.append(name)
    return sorted(names)


def container_layers(raw_layers, containers, controllers, event_name):
    for layer in raw_layers:
        if not isinstance(layer, dict) or "container" not in layer:
            yield {"source": layer} if isinstance(layer, str) else layer, None, None
            continue
        keys(layer, ("container",), ("gain_db", "rtpc"))
        name = checked_name(layer["container"])
        if name not in containers:
            raise ValueError(f"{event_name} references missing audio container {name}")
        pool = containers[name]
        sources = pool["variants"]
        if not sources:
            raise ValueError(f"Add sounds to {name} before exporting {event_name}")
        kind = pool.get("kind", "random")
        modifiers = {key: layer[key] for key in ("gain_db", "rtpc") if key in layer}
        controller, low, high = None, 0, 0
        if kind in ("blend", "switch"):
            name_ref = pool.get("controller", "CodeValue")
            if not isinstance(name_ref, str) or name_ref.casefold() not in controllers:
                raise ValueError(f"Unregistered controller {name_ref!r} on {name}")
            profile = controllers[name_ref.casefold()]
            controller = profile[0]
            low, high = switch_input_range(pool, profile, number, name)
        if kind in ("property", "blend"):
            if len(sources) > EDITABLE["layers_max"]:
                raise ValueError(f"{name} supports up to {EDITABLE['layers_max']} simultaneous sounds")
            for index, source in enumerate(sources):
                item = {"source": source, **modifiers}
                if kind == "property":
                    item["gain_db"] = pool.get("gain_db", 0) + layer.get("gain_db", 0)
                elif len(sources) > 1:
                    rtpc = dict(item.get("rtpc", {}))
                    if "gain_db" in rtpc:
                        raise ValueError(f"{name} already controls its layer gains")
                    # Interpolate gain across adjacent sounds in the authored order.
                    steps = 4 * (len(sources) - 1)
                    base_gain = layer.get("gain_db", 0)
                    points = []
                    for step in range(-4, 5):
                        position = 4 * index + step
                        if 0 <= position <= steps:
                            x = low + (high - low) * position / steps
                            gain = max(
                                GAIN_MIN, GAIN_MIN - base_gain, 20 * math.log10(max(1e-5, math.cos(math.pi * step / 8)))
                            )
                            points.append([x, gain])
                    rtpc["gain_db"] = {"controller": controller, "points": points}
                    item["rtpc"] = rtpc
                yield item, None, None
            continue
        selection = pool.get("selection", "random") if kind == "random" else kind
        bindings = None
        if kind == "switch" and len(sources) > 1:
            if len(sources) > EDITABLE["ordered_pool_max"]:
                raise ValueError(f"{name} supports up to {EDITABLE['ordered_pool_max']} switch choices")
            edges = switch_band_edges(low, high, len(sources))
            bindings = {
                "controller": controller,
                "points": [[edge, index, "step"] for index, edge in enumerate(edges[:-1], 1)],
            }
        yield {
            "variants": sources,
            "selection": selection,
            "weights": pool.get("weights", [100] * len(sources)),
            **modifiers,
        }, name, bindings


def used_by_play(action, controllers):
    """Registered names of the controllers an authored Play binds."""
    names, open_values = set(), [action]
    while open_values:
        value = open_values.pop()
        if isinstance(value, dict):
            name = value.get("controller")
            if isinstance(name, str) and name.casefold() in controllers:
                names.add(name)
            open_values.extend(value.values())
        elif isinstance(value, list):
            open_values.extend(value)
    return names


def compile_events(spec, project, intern, expressions, controllers, voice_classes, chains, ship, project_path):
    bank_name, sources, events = spec["bank"], spec["sources"], spec["events"]
    from miles_v40_copy import EventCopies

    containers = spec.get("containers", {})
    bus_count, bus_names = project_buses(project)
    controller_names = {row[0] for row in controllers.values()}
    state_words = 0
    container_states = {}
    children = {}
    event_inputs = {}
    declared = controller_inputs(project)
    axes = occlusion_axes(project)
    event_actions = {}
    copies, wanted, stops = {}, [], []
    taken = {name.casefold() for name in events}

    def copy_of(owner, name):
        key = owner.casefold(), name.casefold()
        if key not in copies:
            copies[key] = f"{bank_name}_{name}"
            if copies[key].casefold() in taken:
                raise ValueError(f"Two events of the bank would have the name {copies[key]}")
            taken.add(copies[key].casefold())
            wanted.append((owner, name))
        return intern(f"/{bank_name}/{copies[key]}")

    for event_name in sorted(events, key=str.casefold):
        event = events[event_name]
        keys(event, ("actions",), ("pre_delay_ms", "notes", "included", "native_settings"))
        pre_delay = number(event.get("pre_delay_ms", 0), 0, DELAY_MS_MAX, "Event playback pre-delay (ms)")
        children[event_name] = []
        actions = []
        used_controllers = set()
        event_inputs[event_name] = used_controllers
        if not isinstance(event["actions"], list) or not event["actions"]:
            raise ValueError(f"{event_name} must contain at least one action")
        from miles_v13_import import LegacyPlay, compile_play

        for action in event["actions"]:
            if isinstance(action, LegacyPlay):
                play, state_words = compile_play(
                    action, intern, expressions, state_words, used_controllers, chains, axes
                )
                actions.append(play)
                continue
            if isinstance(action, dict) and "action" in action:
                from miles_v40_event_controls import compile_authored_action

                compiled_action = compile_authored_action(
                    action,
                    bank_name,
                    events,
                    intern,
                    lambda bus: bus_index(bus, bus_count, bus_names),
                    controller_names,
                )
                actions.append(compiled_action)
                if "bank" in action:
                    stops.append((actions, compiled_action, action))
                continue
            if isinstance(action, dict) and "event" in action:
                keys(action, ("event",), ("bank", "inputs"))
                child = checked_event_name(action["event"])
                if "bank" in action:
                    # An event of another bank cannot be started from this one, so this bank gets a copy of it.
                    inputs = {name for name in action.get("inputs", ()) if name.casefold() in declared}
                    used_controllers.update(inputs)
                    qualified = copy_of(checked_name(action["bank"]), child)
                    actions.append(bytearray(struct.pack("<BBHBBHII", 8, 0, 4, 1, 0, 0, 0, qualified)))
                    continue
                if child not in events:
                    raise ValueError(f"{event_name} references missing child event {child}")
                children[event_name].append(child)
                qualified = intern(f"/{bank_name}/{child}")
                actions.append(bytearray(struct.pack("<BBHBBHII", 8, 0, 4, 1, 0, 0, 0, qualified)))
                continue
            keys(
                action,
                ("layers",),
                (
                    "bus",
                    "gain_db",
                    "plays",
                    "sends",
                    "spatial",
                    "rtpc",
                    "start_delay_ms",
                    "pitch_random_st",
                    "route_gain_rtpc",
                    "priority_class",
                    "pitch_st",
                    "route_gain_db",
                    "force_2d",
                    "notes",
                    "route_kind",
                    "channel_matrix",
                    "route_mode_flags",
                    "native_scalar_words",
                    "native_curves",
                    "native_voice_choice",
                    "filters",
                ),
            )
            action = play_with_audio_defaults(spec, action)
            raw_layers = action["layers"]
            if not isinstance(raw_layers, list) or not 1 <= len(raw_layers) <= EDITABLE["layers_max"]:
                raise ValueError(f"Each play action needs 1 to {EDITABLE['layers_max']} layers")
            default_plays = 1
            if len(raw_layers) == 1 and isinstance(raw_layers[0], dict) and "container" in raw_layers[0]:
                container_name = checked_name(raw_layers[0]["container"])
                default_plays = containers.get(container_name, {}).get("plays", 1)
            plays = action.get("plays", default_plays)
            if plays == "forever":
                plays = 0
            elif type(plays) is not int or not 1 <= plays <= EDITABLE["plays_max"]:
                raise ValueError(f"plays must be 1..{EDITABLE['plays_max']} or 'forever'")
            layers = []
            layer_settings = []
            for layer, container_name, bindings in container_layers(raw_layers, containers, controllers, event_name):
                keys(layer, (), ("source", "variants", "gain_db", "rtpc", "selection", "weights"))
                if ("source" in layer) == ("variants" in layer):
                    raise ValueError("A layer needs either one source or a list of variants")
                choices = layer.get("variants", [layer.get("source")])
                if not isinstance(choices, list) or not 1 <= len(choices) <= EDITABLE["random_pool_max"]:
                    raise ValueError(f"A layer needs 1 to {EDITABLE['random_pool_max']} sources")
                selection = layer.get("selection", "random")
                if not isinstance(selection, str) or selection not in SELECTION_MODES:
                    raise ValueError(f"{event_name} has an unknown selection mode")
                if selection == "switch" and container_name is None:
                    raise ValueError("Switch selection requires a named Switch Container")
                if ("selection" in layer or "weights" in layer) and "variants" not in layer:
                    raise ValueError("Selection and weights require a variant pool")
                if selection != "random" and len(choices) > EDITABLE["ordered_pool_max"]:
                    raise ValueError(f"{selection} selection supports up to {EDITABLE['ordered_pool_max']} sources")
                weights = layer.get("weights", [100] * len(choices))
                if not isinstance(weights, list) or len(weights) != len(choices):
                    raise ValueError(f"{event_name} needs one weight per source")
                refs = []
                for source, weight in zip(choices, weights):
                    source = checked_name(source)
                    if source not in sources:
                        raise ValueError(f"{event_name} references missing source {source}")
                    refs.append((intern(source), integer(weight, 1, U8_MAX, "Variant weight")))
                if "selection" in layer and len({ref for ref, _ in refs}) != len(refs):
                    raise ValueError("Each source can appear only once in a random container")
                expression = (
                    1
                    if bindings is None
                    else bind_curve(
                        expressions, bindings, controllers, used_controllers, intern, (1, len(refs)), "Switch choice"
                    )
                )
                layers.append(
                    (
                        refs,
                        number(layer.get("gain_db", 0), GAIN_MIN, GAIN_MAX, "Layer gain"),
                        SELECTION_MODES[selection],
                        container_name,
                        expression,
                    )
                )
                layer_settings.append(layer)
            if len(layers) > EDITABLE["layers_max"]:
                raise ValueError(f"{event_name} expands to more than {EDITABLE['layers_max']} simultaneous layers")
            main_bus = bus_index(action.get("bus", 23), bus_count, bus_names)
            primary = {"gain_db": number(action.get("route_gain_db", 0), GAIN_MIN, GAIN_MAX, "Output bus gain")}
            for field in ("route_kind", "channel_matrix", "route_mode_flags"):
                if field in action:
                    primary[field] = action[field]
            if "route_gain_rtpc" in action:
                primary["gain_rtpc"] = action["route_gain_rtpc"]
            authored_routes = [(main_bus, primary)]
            sends = action.get("sends", [])
            if not isinstance(sends, list) or len(sends) > 7:
                raise ValueError("Each play action allows up to 7 auxiliary sends")
            for send in sends:
                keys(
                    send,
                    ("gain_db",),
                    ("bus", "effect", "spatial", "gain_rtpc", "route_kind", "channel_matrix", "route_mode_flags"),
                )
                if ("bus" in send) == ("effect" in send):
                    raise ValueError("Each send needs exactly one bus or effect")
                if "effect" in send:
                    effect = send["effect"]
                    if not isinstance(effect, str) or effect not in EFFECT_BUSES:
                        raise ValueError(f"Unknown stock effect {effect!r}")
                    bus = EFFECT_BUSES[effect]
                else:
                    bus = bus_index(send["bus"], bus_count, bus_names)
                number(send["gain_db"], GAIN_MIN, GAIN_MAX, "Send gain")
                authored_routes.append((bus, send))
            routes = [(bus, route["gain_db"]) for bus, route in authored_routes]
            if len({bus for bus, _ in routes}) != len(routes):
                raise ValueError("Route destinations must be distinct within a play action")
            gain_db = number(action.get("gain_db", -8), GAIN_MIN, GAIN_MAX, "Action gain")
            play, state_words = play_action(
                layers, routes, plays, gain_db, state_words, container_states, [row for _, row in authored_routes]
            )
            struct.pack_into(
                "<f", play, 0x0C, number(action.get("pitch_random_st", 0), 0, 24, "Pitch variation (semitones)")
            )
            delay = number(action.get("start_delay_ms", 0), 0, DELAY_MS_MAX, "Start delay (ms)")
            struct.pack_into(
                "<f", play, 0x50, number(delay + pre_delay, 0, DELAY_MS_MAX, "Combined playback delay (ms)")
            )
            apply_play_authoring(
                play,
                action,
                [route for _, route in authored_routes],
                expressions,
                controllers,
                used_controllers,
                intern,
                voice_classes,
                gain_db,
            )
            if "filters" in action:
                chain, gain = filters_from_json(action["filters"]), None
            elif "spatial" in action and not any(
                "Occlusion" in declared[name.casefold()] for name in used_by_play(action, controllers)
            ):
                chain, gain = stock_occlusion(ship, project_path, routes[0][0])
            else:
                chain, gain = (), None
            struct.pack_into("<I", play, 0x30, pack_filter_chain(chain, intern, expressions, chains, append))
            used_controllers.update(chain_controllers(chain))
            if gain and "gain_rtpc" not in authored_routes[0][1]:
                gain = shifted_gain(gain, authored_routes[0][1].get("gain_db", 0))
                flags = struct.unpack_from("<H", play, 0x82)[0]
                struct.pack_into("<H", play, 0x82, flags | 0x8000)
                struct.pack_into("<I", play, 0x88, pack_expression(gain, intern, expressions, append))
                used_controllers.add(gain[0])
            for i, (layer, (_, base, _, _, _)) in enumerate(zip(layer_settings, layers)):
                rtpc = layer.get("rtpc", {})
                keys(rtpc, (), ("gain_db", "pitch_st"))
                at = 4 * struct.unpack_from("<H", play, 0x74)[0] + i * 0x20
                flags = 0
                for field, offset, flag, limits, shift in (
                    ("gain_db", 8, 1, (GAIN_MIN, GAIN_MAX), base),
                    ("pitch_st", 0x10, 2, (-30, 30), 0),
                ):
                    if field in rtpc:
                        ref = bind_curve(
                            expressions,
                            rtpc[field],
                            controllers,
                            used_controllers,
                            intern,
                            limits,
                            f"Layer {i+1} {field}",
                            shift,
                        )
                        struct.pack_into("<I", play, at + offset, ref)
                        flags |= flag
                struct.pack_into("<H", play, at + 4, flags)
            actions.append(play)
        event_actions[event_name] = actions

    from graphlib import TopologicalSorter, CycleError

    try:
        for event in TopologicalSorter(children).static_order():
            for child in children[event]:
                event_inputs[event].update(event_inputs[child])
    except CycleError as error:
        raise ValueError(f"Nested events contain a cycle: {error.args[-1]}") from error
    compiled = bytearray()
    directory = bytearray()
    copied, banks = {}, {}
    while wanted:
        owner, name = wanted.pop()
        if owner not in banks:
            banks[owner] = EventCopies(Path(ship) / f"{owner}.mbnk", intern, expressions, chains, append)
        records, _, state_words = banks[owner].copy(name, lambda child: copy_of(owner, child), state_words)
        copied[copies[owner.casefold(), name.casefold()]] = b"".join(records)
    # What acts on an event of another bank also acts on the copy that this bank plays.
    for actions, compiled_action, row in stops:
        if name := copies.get((row["bank"].casefold(), row["target"].casefold())):
            again = {**{k: v for k, v in row.items() if k != "bank"}, "target": name}
            actions.insert(
                actions.index(compiled_action),
                compile_authored_action(
                    again, bank_name, copied, intern, lambda bus: bus_index(bus, bus_count, bus_names), controller_names
                ),
            )
    for event_name in sorted([*event_actions, *copied], key=str.casefold):
        if event_name in copied:
            directory += struct.pack("<II", intern(event_name), len(compiled))
            compiled += struct.pack("<HH", *[len(copied[event_name])] * 2) + copied[event_name]
            continue
        actions = event_actions[event_name]
        unknown = {name for name in event_inputs[event_name] if name.casefold() not in declared}
        if unknown:
            raise ValueError(f"{event_name} uses values the audio project does not have: {', '.join(sorted(unknown))}")
        names = event_inputs[event_name] = set().union(
            *(declared[name.casefold()] for name in event_inputs[event_name])
        )
        directory += struct.pack("<II", intern(event_name), len(compiled))
        compiled += event_blob(
            actions, [intern(name) for name in sorted(names)], events[event_name].get("native_settings")
        )
    return bytes(directory), bytes(compiled), max(4, state_words * 4), event_inputs, sorted(banks)


def apply_play_authoring(play, action, routes, expressions, controllers, used, intern, classes, gain_db):
    spatial = "spatial" in action
    settings = action.get("spatial", {})
    native_curves = action.get("native_curves", {})
    keys(settings, (), DISTANCE_CURVES)
    keys(native_curves, (), DISTANCE_CURVES)
    for field, limits in (
        ("distance_gain_db", (GAIN_MIN, GAIN_MAX)),
        ("distance_lowpass_hz", (50, 24000)),
        ("distance_spread", (0, 1)),
    ):
        if field in settings:
            ref = curve(expressions, settings[field], (0, 1000000), limits, field)
        elif field in native_curves:
            value = curve_from_json(native_curves[field], field)
            used.update({value[0]} - {None})
            ref = pack_expression(value, intern, expressions, append)
        elif spatial and field == "distance_gain_db":
            ref = curve(expressions, [[0, 0]], (0, 1000000), limits, field)
        else:
            continue
        struct.pack_into("<I", play, DISTANCE_CURVES[field], ref)

    rtpc = action.get("rtpc", {})
    keys(rtpc, (), ("gain_db", "pitch_st"))
    flags = 0
    pitch = number(action.get("pitch_st", 0), -30, 30, "Pitch")
    for field, offset, flag, limits, base in (
        ("gain_db", 0x3C, 1, (GAIN_MIN, GAIN_MAX), gain_db),
        ("pitch_st", 0x38, 4, (-30, 30), pitch),
    ):
        if field in rtpc:
            ref = bind_curve(expressions, rtpc[field], controllers, used, intern, limits, field, base)
            struct.pack_into("<I", play, offset, ref)
            flags |= flag
    if pitch and "pitch_st" not in rtpc:
        # A controllerless expression uses two range endpoints instead of curve knots.
        ref = append(expressions, struct.pack("<BBHIff", 0, 0, 1, 0xFFFFFFFF, pitch, pitch), 4)
        struct.pack_into("<I", play, 0x38, ref)
        flags |= 4
    struct.pack_into("<I", play, 0x7C, flags)

    if "priority_class" in action:
        name = action["priority_class"]
        if not isinstance(name, str) or name not in classes:
            raise ValueError(f"Unknown custom voice class {name!r}")
        struct.pack_into("<I", play, 0x4C, classes[name])

    # These are scalar words only, never pointers, indices, or expression references.
    for offset, value in action.get("native_scalar_words", {}).items():
        offset = int(offset, 0)
        if offset not in (0x10, 0x14, 0x18, 0x2C, 0x34, 0x40, 0x4C):
            raise ValueError("Unsupported native scalar word")
        struct.pack_into("<I", play, offset, integer(value, 0, 0xFFFFFFFF, "Native scalar word"))
    if "priority_class" not in action and (choice := action.get("native_voice_choice")):
        keys(choice, ("classes", "controller", "curve"), ())
        value = curve_from_json(choice, "the voice class")
        used.update({value[0]} - {None})
        write_voice_class(play, (bytes(choice["classes"]), value), lambda v: pack_expression(v, intern, expressions, append))
    at = 0x80
    for i, route in enumerate(routes):
        route_spatial = route.get("spatial", spatial)
        if type(route_spatial) is not bool or route_spatial and not spatial:
            raise ValueError("A spatial send requires a spatial play action")
        route_flags = (0 if route_spatial else 0x4000) | len(route.get("channel_matrix", []))
        mode = integer(route.get("route_mode_flags", 0), 0, 0x3000, "Route mode flags")
        if mode & ~0x3000:
            raise ValueError("Invalid route mode flags")
        route_flags |= mode
        if "gain_rtpc" in route:
            ref = bind_curve(
                expressions,
                route["gain_rtpc"],
                controllers,
                used,
                intern,
                (GAIN_MIN, GAIN_MAX),
                "Route gain",
                route.get("gain_db", 0),
            )
            struct.pack_into("<I", play, at + 8, ref)
            route_flags |= 0x8000
        struct.pack_into("<H", play, at + 2, route_flags)
        at += 16 + 8 * len(route.get("channel_matrix", []))


def stream_header(language, initial_read, build_tag):
    return struct.pack("<4sHhIIIIII", b"RTSC", 2, language, initial_read, 0, build_tag, 0, 0, 0)


def bank_tables(sources, descriptors, events, event_data, strings, expressions, chains, initial_read, language_count):
    """The body of a bank after its header, and the header field of every table: ({field: offset}, bytes)."""
    bank = bytearray(0xC8)
    at = {0x48: append(bank, sources), 0x50: append(bank, descriptors), 0x68: append(bank, events)}
    at[0x70] = append(bank, event_data)
    at[0x18] = at[0x80] = append(bank, strings)
    at[0x38] = append(bank, bytes(0x20))
    at[0x40] = append(bank, bytes(0x20))
    metadata = struct.pack("<II", initial_read, 0) + struct.pack("<II", 0x20, 0) * language_count
    at[0x98] = append(bank, metadata)
    at[0x58] = at[0x60] = at[0x78] = append(bank, bytes(0x10))
    at[0x88] = append(bank, expressions)
    at[0x90] = append(bank, chains or bytes(0x10))
    bank.extend(bytes(max(0, 0x10000 - len(bank))))
    return at, bank


def bank_file(name, slot, bank_hash, build_tag, tables, source_count, event_count, selection_bytes):
    at, bank = tables
    bank_id = zlib.crc32(("ReVerberate/" + name).encode())
    struct.pack_into("<4s5I", bank, 0, b"KNBC", 40, len(bank), bank_id, build_tag, bank_hash)
    for field, offset in at.items():
        struct.pack_into("<Q", bank, field, offset)
    bank[0xA0] = slot
    struct.pack_into("<4I", bank, 0xA4, 0, source_count, 1, event_count)
    struct.pack_into("<2I", bank, 0xC0, len(bank), selection_bytes)
    return bank


def add_bank_row(project, bank_name, existing_banks):
    """Give the bank the next row of the project (a bytearray, without what follows its body); returns (slot, hash)."""
    bank_slot, body_size = len(existing_banks), len(project)
    if bank_slot >= U8_MAX:
        raise ValueError("Miles project bank directory is full")
    first_bank = u32(project, 0x68)
    base_string_table = u32(project, 0x18)
    bank_name_bytes = bank_name.encode() + b"\0"
    extra_name = append(project, bank_name_bytes)
    bank_hash = zlib.crc32(bank_name.encode())
    existing_hashes = {value for _, value in existing_banks}
    while bank_hash in existing_hashes:
        bank_hash = (bank_hash + 1) & 0xFFFFFFFF
    if first_bank + bank_slot * 8 > body_size:
        raise ValueError("Bank directory extends beyond the project body")
    tables = bytes(project[first_bank : first_bank + bank_slot * 8]) + struct.pack(
        "<II", extra_name - base_string_table, bank_hash
    )
    struct.pack_into("<Q", project, 0x68, append(project, tables))
    project[0xF2] = bank_slot + 1
    return bank_slot, bank_hash


def build_project(ship, spec, base, out, *, legacy_source_event=None, stock_project=None):
    keys(
        spec,
        ("bank", "sources", "events"),
        (
            "audio_folders",
            "audio_parents",
            "source_kinds",
            "audio_properties",
            "containers",
            "source_processing",
            "dsp",
            "controllers",
            "voices",
            "game_bindings",
            "color_tags",
        ),
    )
    bank_name = checked_name(spec["bank"])
    if bank_name == "general":
        raise ValueError("Choose a custom name distinct from the installed general bank")
    for dictionary, validate_name in ((spec["sources"], checked_name), (spec["events"], checked_event_name)):
        if not isinstance(dictionary, dict) or not 1 <= len(dictionary) <= 0xFFFFFFFF:
            raise ValueError("Expected nonempty named sources and events fitting uint32 counts")
        for name in dictionary:
            validate_name(name)
    if len({name.casefold() for name in spec["events"]}) != len(spec["events"]):
        raise ValueError("Event names must be distinct when compared without case")
    omitted = set()
    for name, event in spec["events"].items():
        keys(event, ("actions",), ("pre_delay_ms", "notes", "included", "native_settings"))
        if type(event.get("included", True)) is not bool:
            raise ValueError(f"{name} inclusion must be a checkbox value")
        if not event.get("included", True):
            omitted.add(name)
    if omitted:
        spec = {**spec, "events": {name: event for name, event in spec["events"].items() if name not in omitted}}
        if "game_bindings" in spec:
            spec["game_bindings"] = {
                name: binding for name, binding in spec["game_bindings"].items() if name not in omitted
            }
        if not spec["events"]:
            raise ValueError("Include at least one event in the bank")
    containers = spec.get("containers", {})
    if not isinstance(containers, dict):
        raise ValueError("Expected an object of named audio containers")
    for name, pool in containers.items():
        checked_name(name)
        keys(pool, ("variants",), CONTAINER_FIELDS)
        if pool.get("kind", "random") not in CONTAINER_TYPES:
            raise ValueError(f"Unknown audio container type for {name}")
        if not isinstance(pool["variants"], list) or any(not isinstance(variant, str) for variant in pool["variants"]):
            raise ValueError(f"{name} needs a list of source names")
        validate_states(name, pool)
        if "gain_db" in pool:
            number(pool["gain_db"], GAIN_MIN, GAIN_MAX, "Container gain")
        if pool.get("plays", 1) != "forever":
            integer(pool.get("plays", 1), 1, EDITABLE["plays_max"], "Container plays")
    processing = spec.get("source_processing", {})
    if not isinstance(processing, dict) or processing.keys() - spec["sources"].keys():
        raise ValueError("Source processing must reference audio sources in the project")
    properties = spec.get("audio_properties", {})
    parents = spec.get("audio_parents", {})
    if not isinstance(properties, dict) or not isinstance(parents, dict):
        raise ValueError("Audio properties and parent assignments must be objects")
    for item, row in properties.items():
        keys(
            row,
            (),
            ("gain_db", "pitch_st", "route_gain_db", "bus", "sends", "spatial", "force_2d", "priority_class", "notes"),
        )
        for field, lower, upper in (
            ("gain_db", GAIN_MIN, GAIN_MAX),
            ("pitch_st", -30, 30),
            ("route_gain_db", GAIN_MIN, GAIN_MAX),
        ):
            if field in row:
                number(row[field], lower, upper, f"{item} {field}")
    for settings in processing.values():
        keys(settings, (), PCM_PROCESSING_FIELDS)
    from reaudition_stock_catalog import read_project

    project_path = Path(stock_project or ship / "audio.mprj")
    project = bytearray(project_path.read_bytes())
    if len(project) < 0x100 or project[:8] != b"JRPC\x28\0\0\0":
        raise ValueError("Audio authoring requires a complete Miles v40 project")
    _, _, existing_banks = read_project(project_path)
    if bank_name.casefold() in {name.casefold() for name, _ in existing_banks}:
        raise ValueError("Bank already exists in destination project")
    project_body_size = u32(project, 8)
    if not 0x100 <= project_body_size <= len(project):
        raise ValueError("Invalid Miles project body size")
    trailer = bytes(project[project_body_size:])
    del project[project_body_size:]
    bank_slot, bank_hash = add_bank_row(project, bank_name, existing_banks)
    custom_buses, ir_slots, parallel_routes, dsp_outputs = {}, {}, {}, {}
    if "dsp" in spec:
        from miles_v40_dsp import install_chains

        custom_buses, ir_slots, parallel_routes, dsp_outputs = install_chains(
            project,
            spec["dsp"],
            base,
            ship.parent.parent / "mileswin64.dll",
            append=append,
            u32=u32,
            keys=keys,
            number=number,
            name=checked_name,
            bus_index=bus_index,
            buses=project_buses,
        )
    controllers = install_controllers(project, spec.get("controllers", {}))
    voice_classes = install_voice_classes(project, spec.get("voices", {}))
    append(project, b"", 16)
    struct.pack_into("<I", project, 8, len(project))
    project += trailer

    build_tag = u32(project, 0xFC)
    language_count = u32(project, 0xD8)
    language_table = u32(project, 0x98)
    language_names = []
    for index in range(language_count):
        pos = u32(project, 0x18) + u32(project, language_table + index * 4)
        language_names.append(project[pos : project.index(0, pos)].decode("ascii"))
    strings = bytearray()
    refs = {}

    def intern(name):
        if name not in refs:
            refs[name] = len(strings)
            strings.extend(name.encode("ascii") + b"\0")
        return refs[name]

    intern(bank_name)
    for event in sorted(spec["events"]):
        intern(event)
    stream = bytearray(0x20)
    stream_tail = bytearray()
    source_directory, source_data = bytearray(), bytearray()
    source_results = {}
    for index, (name, wav) in enumerate(sorted(spec["sources"].items())):
        inside = isinstance(wav, Recording)
        if not inside and (not isinstance(wav, str) or not wav):
            raise ValueError(f"Source {name} must name a WAVE or Bink Audio file")
        wav_spec = wav.name if inside else base / wav
        is_bink = inside or wav_spec.suffix.lower() == ".bcf"
        size_limit = 0xFFFFFFFF
        if not inside and (not wav_spec.is_file() or wav_spec.stat().st_size > size_limit):
            raise ValueError(f"Missing audio source or source exceeds supported size: {wav_spec}")
        if is_bink:
            if processing.get(name):
                raise ValueError(f"{name} needs a PCM WAV for fades or loop crossfades")
            audio_data, frame_count, rate, prefix_size = bink_info(wav_spec, data=wav.read() if inside else None)
        else:
            audio_data, frame_count = pcm_info(wav_spec, processing.get(name))
            with wave.open(io.BytesIO(audio_data), "rb") as audio:
                rate, prefix_size = audio.getframerate(), len(audio_data)
        if align(len(stream), 16) + prefix_size > 0xFFFFFFFF:
            raise ValueError("Resident audio payload exceeds the uint32 stream size")
        prefix_at = append(stream, audio_data[:prefix_size], 16)
        tail_at = 0
        if prefix_size < len(audio_data):
            if align(len(stream_tail), 16) + len(audio_data) - prefix_size > 0xFFFFFFFFFFFFFFFF:
                raise ValueError("Streamed audio payload exceeds uint64 offsets")
            tail_at = append(stream_tail, audio_data[prefix_size:], 16)
        source_ref = intern(name)
        source = bytearray(0x48)
        struct.pack_into("<IhHIH", source, 0, source_ref, -1, 0, len(audio_data), rate)
        source[0x12], source[0x13] = (9 if is_bink else 4), bank_slot
        struct.pack_into("<f", source, 0x14, 1)
        if is_bink:
            struct.pack_into("<HH", source, 0x0E, 0x400, 0x3D)
            struct.pack_into("<4H", source, 0x18, 0, 100, 150, 100)
        struct.pack_into("<IIQQ", source, 0x20, prefix_size, frame_count, prefix_at, tail_at)
        associated_event = intern(legacy_source_event) if legacy_source_event else 0xFFFFFFFF
        struct.pack_into("<2I", source, 0x38, 0xFFFFFFFF, associated_event)
        struct.pack_into("<I", source, 0x44, frame_count)
        source_directory += struct.pack("<II", source_ref, index)
        source_data += source
        source_results[name] = dict(frames=frame_count, encodedBytes=len(audio_data))
    append(stream, b"", 16)
    expressions = bytearray(struct.pack("<BBHI4f", 4, 0, 0xFFFF, 0xFFFFFFFF, 0.0, 0.5, 1000.0, 1000.5))
    expressions.extend(
        b"".join(
            struct.pack("<4fBBH", 0.0, 0.0, 0.0, 0.0, kind, edge, 0) for kind, edge in ((0, 1), (2, 0), (0, 0), (0, 0))
        )
    )
    chains = bytearray()
    event_directory, event_data_bytes, selection_bytes, event_inputs, source_banks = compile_events(
        spec, project, intern, expressions, controllers, voice_classes, chains, ship, project_path
    )
    scripts = []
    if "game_bindings" in spec:
        from miles_v40_game_bindings import build_script

        game_script = build_script(bank_name, spec["game_bindings"], event_inputs, keys=keys, number=number)
        if spec["game_bindings"]:
            scripts.append(game_script)
    switch_script, switch_states = build_state_helpers(
        bank_name, spec["events"], containers, controllers, number=number
    )
    if switch_script:
        scripts.append(switch_script)
    if legacy_source_event:
        selection_bytes = 4
    state_start = free_start(ship, bank_name, selection_bytes // 4)
    event_data_bytes = moved(event_directory, event_data_bytes, state_start)
    event_directory, event_data_bytes = refit(event_directory, event_data_bytes, GROUP, game_layout(ship))  # as the game's own plays
    selection_bytes += 4 * state_start
    initial_read = len(stream)
    stream[:0x20] = stream_header(-1, initial_read, build_tag)
    stream.extend(stream_tail)
    tables = bank_tables(
        source_directory, source_data, event_directory, event_data_bytes, strings, expressions, chains, initial_read,
        language_count,
    )
    bank = bank_file(
        bank_name, bank_slot, bank_hash, build_tag, tables, len(source_results), len(event_directory) // 8, selection_bytes
    )
    out.mkdir(parents=True, exist_ok=True)
    payloads = {f"{bank_name}.mbnk": bank, f"{bank_name}_stream.mstr": stream, "audio.mprj": project}
    if scripts:
        payloads[f"{bank_name}_game_audio.nut"] = "\n".join(scripts).encode("ascii")
    for index, language in enumerate(language_names):
        payloads[f"{bank_name}_{language}.mstr"] = stream_header(index, 0x20, build_tag)
    if any((out / name).exists() for name in payloads):
        raise FileExistsError("Output directory already contains a generated bank file")
    for name, data in payloads.items():
        with (out / name).open("xb") as file:
            file.write(data)
    result = dict(
        bank=bank_name,
        bankId=u32(bank, 0x0C),
        events={
            strings[ref : strings.index(0, ref)].decode("ascii"): i
            for i, (ref, _) in enumerate(struct.iter_unpack("<II", event_directory))
        },
        sources=source_results,
        sourceBanks=source_banks,
    )
    if no_falloff := without_falloff(spec):
        result["noFalloff"] = no_falloff
    if custom_buses:
        result.update(dspBuses=custom_buses, dspOutputBuses=dsp_outputs, irSlots=ir_slots)
    if parallel_routes:
        result["parallelDspRoutes"] = parallel_routes
    if voice_classes:
        result["voiceClassIds"] = voice_classes
    if scripts:
        result["gameScript"] = f"{bank_name}_game_audio.nut"
    if switch_states:
        result["switchStates"] = switch_states
    return result


def build(ship, wave_path, out, event, bank_name="custom_foley"):
    source = audio_profiles.fit_name(checked_name(event), "_pcm")
    spec = dict(
        bank=bank_name, sources={source: str(wave_path.resolve())}, events={event: {"actions": [{"layers": [source]}]}}
    )
    result = build_project(ship, spec, Path.cwd(), out, legacy_source_event=event)
    return dict(
        bank=bank_name, event=event, source=source, bankId=result["bankId"], selector=0, **result["sources"][source]
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ship", type=Path, required=True, help="Installed S3 audio/ship")
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--wave", type=Path)
    inputs.add_argument("--manifest", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--event", default="custom_pcm_proof")
    parser.add_argument("--bank", default="custom_foley")
    args = parser.parse_args()
    try:
        result = (
            build_project(
                args.ship, json.loads(args.manifest.read_text(encoding="utf-8-sig")), args.manifest.parent, args.out
            )
            if args.manifest
            else build(args.ship, args.wave, args.out, args.event, args.bank)
        )
    except (OSError, ValueError, wave.Error) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
