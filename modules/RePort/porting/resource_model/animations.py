"""Original, bounded animation interchange for the Season 3 sequence profile.

Format facts were checked against supplied format studies and local declarations;
no converter implementation is imported, executed, or reproduced here.
"""

from dataclasses import dataclass, field
import bisect
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

from .concurrency import memory_byte_budget, INT32_FORMAT_MAX
from .binary import Reader
from .sequence_fixups import read_weight_fixups, validate_weight_fixups
from .format_profiles import studio, studio_shift_from, rseq_field_max


class AnimationError(ValueError):
    pass


def validate_codec_controls(datapoint_basis='preserve', compression_error=None):
    if datapoint_basis not in ('preserve', 'legacy-root-z-minus90'):
        raise AnimationError('Unknown datapoint basis policy')
    if compression_error is not None and (
        type(compression_error) not in (int, float)
        or not math.isfinite(compression_error)
        or not 0 <= compression_error <= 32767
    ):
        raise AnimationError('Compression error must be finite quantized units from0 through32767')


EVENT_POLICIES = ('preserve', 'omit-prop-script-window')
_OMITTED_EVENT_NAMES = frozenset(
    ('AE_CL_CREATE_PROP', 'AE_CL_DESTROY_PROP', 'AE_CL_SCRIPT_ANIM_WINDOW_BEGIN', 'AE_CL_SCRIPT_ANIM_WINDOW_END')
)


def event_policy_name(event_policy):
    """Name of an event policy.

    A policy is a name, or {'policy': name, 'window_settings': [asset keys]} to keep windows whose settings
    asset exists on the S3 target or is packed too. Asset keys follow anim_window_settings.asset_key.
    """
    name = event_policy
    if isinstance(event_policy, dict):
        assets = event_policy.get('window_settings')
        if set(event_policy) != {'policy', 'window_settings'} or not isinstance(assets, list):
            raise AnimationError('Event policy object needs exactly policy and a window_settings list')
        if any(not isinstance(asset, str) for asset in assets):
            raise AnimationError('Event policy window settings must be asset paths')
        name = event_policy['policy']
        if name == 'preserve':
            raise AnimationError('Event policy preserve keeps every window and takes no window settings')
    if not isinstance(name, str) or name not in EVENT_POLICIES:
        raise AnimationError('Unknown event preservation policy')
    return name


def _validate_event_policy(event_policy, conversion_report):
    name = event_policy_name(event_policy)
    if conversion_report is not None and not isinstance(conversion_report, dict):
        raise AnimationError('Event conversion report must be an object')
    if name != 'preserve' and conversion_report is None:
        raise AnimationError('Event filtering requires conversion_report to retain removed records')
    return name


def _resolved_window_events(sequence, window_settings):
    """Indices of window events whose settings asset resolves, with the matching end events."""
    if not window_settings:
        return set()
    from . import shared_scripts  # noqa: F401
    from anim_window_settings import asset_key, begin_settings

    window_settings = set(window_settings)
    kept, names = set(), set()
    ordered = sorted(range(len(sequence.events)), key=lambda i: sequence.events[i].cycle)
    for index in ordered:
        event = sequence.events[index]
        options = bytes(event.options).split(b'\0', 1)[0].decode('latin-1')
        words = options.split(None, 1)
        if event.name == 'AE_CL_SCRIPT_ANIM_WINDOW_BEGIN':
            parts = begin_settings(options)
            if parts and asset_key(parts[2]) in window_settings:
                kept.add(index)
                names.add(words[0])
            elif words:
                names.discard(words[0])
        elif event.name == 'AE_CL_SCRIPT_ANIM_WINDOW_END' and words and words[0] in names:
            kept.add(index)
            names.remove(words[0])
    return kept


def apply_event_policy(sequence, *, event_policy='preserve', conversion_report=None):
    """Explicit optional event omission with bounded complete removal receipts.

    Windows whose settings asset the policy lists are kept; the others are omitted and listed in the receipt.
    """
    policy = event_policy
    event_policy = _validate_event_policy(policy, conversion_report)
    window_settings = policy['window_settings'] if isinstance(policy, dict) else None
    if conversion_report is not None:
        previous = conversion_report.get('event_policy', event_policy)
        if previous != event_policy:
            raise AnimationError('Event policies cannot share one conversion report')
        conversion_report['event_policy'] = event_policy
    if event_policy == 'preserve':
        return
    kept = _resolved_window_events(sequence, window_settings)
    selected = [
        (index, event)
        for index, event in enumerate(sequence.events)
        if event.name in _OMITTED_EVENT_NAMES and index not in kept
    ]
    previous = conversion_report.get('removed_events', [])
    used = conversion_report.get('event_policy_receipt_bytes', 0)
    if not isinstance(previous, list) or type(used) is not int or not 0 <= used:
        raise AnimationError('Removed event receipt exceeds record/resource budget')
    rows = []
    for index, event in selected:
        if not math.isfinite(event.cycle):
            raise AnimationError('Nonfinite filtered event cycle')
        options = bytes(event.options)
        used += 256 + 6 * (len(sequence.name.encode('utf8')) + len(event.name.encode('utf8'))) + 2 * len(options)
        if used > 64 * 1024**2:
            raise AnimationError('Removed event receipt exceeds byte resource budget')
        rows.append(
            {
                'sequence': sequence.name,
                'original_event_index': index,
                'cycle': event.cycle,
                'event': event.event,
                'type': event.type,
                'name': event.name,
                'options_hex': options.hex(),
            }
        )
    conversion_report.setdefault('removed_events', []).extend(rows)
    conversion_report['event_policy_receipt_bytes'] = used
    if window_settings is not None:
        conversion_report['kept_window_events'] = conversion_report.get('kept_window_events', 0) + len(kept)
    removed = {index for index, _ in selected}
    sequence.events = [event for index, event in enumerate(sequence.events) if index not in removed]


def _output_budget(value):
    if type(value) is not int or not 0 <= value <= OUTPUT_BUDGET_MAX:
        raise AnimationError(f'output resource budget must be an integer from 0 to {OUTPUT_BUDGET_MAX} bytes')
    return value


def _selected_source_indices(sequence_indices, count):
    if sequence_indices is None:
        return range(count)
    if isinstance(sequence_indices, (str, bytes, bytearray, bool)):
        raise AnimationError('sequence_indices must contain distinct integer source indices')
    try:
        iterator = iter(sequence_indices)
    except TypeError as error:
        raise AnimationError('sequence_indices must be an iterable of source indices') from error
    selected, seen = [], set()
    for index in iterator:
        if type(index) is not int or not 0 <= index < count or index in seen:
            raise AnimationError('sequence_indices contains an invalid, duplicate or out-of-range source index')
        seen.add(index)
        selected.append(index)
    return selected


# RSEQ lengths/offsets are int32 fields; outputs must also fit in measured memory.
OUTPUT_BUDGET_MAX = memory_byte_budget(INT32_FORMAT_MAX)
# One baked world sample = 3x4 float64 matrix (96 bytes) in memory.
_WORLD_SAMPLE_BYTES = 96


def _count(n, bound=None):
    """Header-declared count. bound: the Reader holding the counted records (each record
    is at least 1 byte, so the count cannot exceed the input size), an int format
    field-width maximum, or None for counts not backed by records (only non-negative)."""
    limit = bound.size if hasattr(bound, "size") else bound
    if type(n) is not int or n < 0 or (limit is not None and n > limit):
        raise AnimationError("animation count does not fit its input")
    return n


def _resource_ledger(reader):
    if not hasattr(reader, '_animation_resource_ledger'):
        reader._animation_resource_ledger = {'strings': 0, 'payloads': 0}
    return reader._animation_resource_ledger


def _animation_string(reader, offset):
    value = reader.cstring(offset)
    ledger = _resource_ledger(reader)
    ledger['strings'] += len(value.encode('utf-8')) + 1
    if ledger['strings'] > OUTPUT_BUDGET_MAX:
        raise AnimationError('animation string expansion resource budget exceeded')
    return value


def _copy_animation_payload(reader, offset, size):
    ledger = _resource_ledger(reader)
    if size > OUTPUT_BUDGET_MAX - ledger['payloads']:
        raise AnimationError('animation encoded payload resource budget exceeded')
    ledger['payloads'] += size
    return reader.slice(offset, size)


def _related_payload_reader(data, owner):
    reader = Reader(data)
    reader._animation_resource_ledger = _resource_ledger(owner)
    return reader


def _charge_auxiliary_resources(state, frames, rules, movement):
    state[0] += rules
    state[1] += frames * (rules * 6 + (4 if movement else 0))
    # Expanded scalars are held as 8-byte floats: bound by the measured memory budget.
    if state[1] * 8 > OUTPUT_BUDGET_MAX:
        raise AnimationError('animation auxiliary expansion resource budget exceeded')


@dataclass
class Event:
    cycle: float
    event: int
    type: int
    options: bytes = b""
    name: str = ""


@dataclass
class AutoLayer:
    guid: int = 0
    sequence: int = -1
    pose: int = -1
    flags: int = 0
    start: float = 0
    peak: float = 0
    tail: float = 0
    end: float = 0


@dataclass
class EncodedAux:
    interval: int
    sections: list[bytes]
    first_section: int = 0


@dataclass(frozen=True)
class RawIKErrors:
    frames: int
    data: bytes


@dataclass(frozen=True)
class MixedIKErrors:
    """Retain both representations; native type3 evaluates raw first."""

    raw: RawIKErrors
    compressed: tuple


def _ik_error_components(value):
    if isinstance(value, MixedIKErrors):
        if not isinstance(value.raw, RawIKErrors) or value.compressed is None:
            raise AnimationError('invalid simultaneous IK error representations')
        return value.raw, value.compressed
    return (value, None) if isinstance(value, RawIKErrors) else (None, value)


def _check_raw_ik_window(frames, first, start, end):
    # The official evaluator measures the array coordinate from influence
    # start; its accessor subtracts iStart again. Preserve that origin field.
    # Only exact integer spans are admitted here: fractional terminal access
    # requires independent evidence of the stored padding extent. Wrapped
    # windows retain their stored end>1 representation and the same span.
    if (
        type(frames) is not int
        or not 1 <= frames <= 1000000
        or type(first) is not int
        or not 0 <= first < frames
        or not all(math.isfinite(value) for value in (start, end))
        or not 0 <= start <= 1
        or not start <= end <= start + 1
    ):
        raise AnimationError('uncompressed IK requires a bounded at-most-one-cycle exact-grid window and valid iStart')
    span = (frames - 1) * (end - start)
    if span != int(span):
        raise AnimationError('uncompressed IK requires an exact-grid terminal sample')
    return int(span) + 1


def _compressed_ik_sample_count(frames, first, start, end):
    if (
        type(frames) is not int
        or not 1 <= frames <= 1000000
        or type(first) is not int
        or not 0 <= first < frames
        or not all(math.isfinite(value) for value in (start, end))
        or not 0 <= start <= 1
        or not start <= end
    ):
        raise AnimationError('unverified wrapping or out-of-range IK error sample span')
    # Mirror only the format's f32 arithmetic boundaries, not its evaluator.
    difference = struct.unpack('<f', struct.pack('<f', end - start))[0]
    # The native S3 consumer clamps against end-start without a one-cycle
    # restriction. An end past 2 cycles only stores samples that no cycle reaches.
    span = struct.unpack('<f', struct.pack('<f', (frames - 1) * difference))[0]
    return _count(math.ceil(span) + 1, 16000000)  # The sample budget of 1 animation, see build_sequences.


def _source_ik_grid_count(frames, first, start, end):
    """Recognize integer source endpoints encoded as f32 cycle fractions.

    Decoding a rounded cycle difference with ceil can read the next stream.
    Only bit-exact roundtrips of both integer endpoints admit this profile.
    The target auxiliary format still receives its conservative endpoint guard.
    """
    target = _compressed_ik_sample_count(frames, first, start, end)
    if frames == 1:
        return target
    last = frames - 1
    a, b = round(start * last), round(end * last)
    f32 = lambda value: struct.pack('<f', value)
    if a == first and f32(a / last) == f32(start) and f32(b / last) == f32(end):
        stored = b - a + 1
        if stored >= 1 and target - stored in (0, 1):
            return stored
    return target


def _ik_aux_shape(frames, first, cycles):
    """S3 signed table coordinates for bounded backwards, inactive windows."""
    start, peak, tail, end = cycles
    if end >= start:
        return _compressed_ik_sample_count(frames, first, start, end), 0
    if (
        type(frames) is not int
        or not 1 <= frames <= 1000000
        or type(first) is not int
        or not 0 <= first < frames
        or not all(math.isfinite(x) and 0 <= x <= 1 for x in cycles)
        or peak > start
        or tail > start
    ):
        raise AnimationError('unverified backwards compressed IK timing profile')
    f32 = lambda x: struct.unpack('<f', struct.pack('<f', x))[0]
    coordinate = f32(f32(f32(end - start) * (frames - 1)) + first)
    index = int(coordinate) - first
    if not -65536 <= index < 0:
        raise AnimationError('backwards IK signed table exceeds bounded profile')
    return 1, index


def _source_ik_native_pair(data, offset, frame):
    """TF2 client layout; no inferred padding.

    Negative frame reads retain the actual original signed16 bytes. The native
    first 1/1 run is constant; a terminator reached after advancing yields zero.
    """
    r = Reader(data)
    valid, total = r.unpack('<BB', offset)
    if not total or not valid or valid > total:
        raise AnimationError('invalid native IK sample run')
    if valid == total == 1:
        value = r.i16(offset + 2)
        return value, value
    steps = 0
    while total <= frame:
        frame -= total
        offset += 2 + valid * 2
        valid, total = r.unpack('<BB', offset)
        steps += 1
        if not total:
            return 0, 0
        if not valid or valid > total or steps > 1000000:
            raise AnimationError('invalid native IK sample progress')
    if valid > frame + 1:
        return r.i16(offset + 2 + 2 * frame), r.i16(offset + 4 + 2 * frame)
    value = r.i16(offset + 2 * valid)
    return value, value if total > frame + 1 else r.i16(offset + 2 * valid + 4)


def _source_ik_native_single(data, offset, frame):
    """TF2 and inline rotation branch; no 1/1 shortcut."""
    r = Reader(data)
    steps = 0
    while True:
        valid, total = r.unpack('<BB', offset)
        if not total:
            if steps:
                return 0
            raise AnimationError('invalid native IK sample run')
        if not valid or valid > total:
            raise AnimationError('invalid native IK sample run')
        if total > frame:
            return r.i16(offset + 2 * (frame + 1 if valid > frame else valid))
        frame -= total
        offset += 2 + valid * 2
        steps += 1
        if steps > 1000000:
            raise AnimationError('invalid native IK sample progress')


def _source_ik_signed_sections(data, base, offsets, first_section, fraction=0.0):
    sections = []
    for index in range(first_section, 1):
        block = bytearray(12)
        for axis, delta in enumerate(offsets):
            pair = (
                _source_ik_native_pair(data, base + delta, index)
                if delta > 0 and index in (first_section, 0)
                else (0, 0)
            )
            if delta > 0 and index in (first_section, 0):
                single = _source_ik_native_single(data, base + delta, index)
                if index == 0 or fraction <= 0:
                    pair = single, single
                elif single != pair[0]:
                    # The source switches decoder at a small positive epsilon.
                    # Do not assume its branch when the two paths disagree.
                    raise AnimationError('signed IK single/interpolated decoder disagreement')
            struct.pack_into('<h', block, 2 * axis, len(block))
            block.extend(encode_channel(list(pair)))
        sections.append(bytes(block))
    return EncodedAux(1, sections, first_section)


def _validate_compressed_ik_errors(value, count, first_section=0):
    try:
        scales, axes = value
        valid = len(scales) == 6 and all(math.isfinite(scale) for scale in scales)
    except (TypeError, ValueError):
        valid = False
    if not valid:
        raise AnimationError('invalid finite six-axis compressed IK scales')
    if isinstance(axes, EncodedAux):
        if (
            type(axes.interval) is not int
            or axes.interval <= 0
            or axes.first_section != first_section
            or (first_section != 0 and (axes.interval != 1 or not -65536 <= first_section < 0))
            or len(axes.sections) != (count - 1) // axes.interval + 1 - first_section
        ):
            raise AnimationError('compressed IK section count differs from its influence window')
        for index, section in enumerate(axes.sections):
            reader = Reader(section)
            desired = min(count - (index + first_section) * axes.interval, axes.interval + 1)
            for delta in reader.unpack('<6h', 0):
                if delta:
                    if delta < 12:
                        raise AnimationError('compressed IK channel overlaps section header')
                    _compressed_end(reader, delta, desired, reader.size)
    elif first_section or len(axes) != 6 or any(len(axis) != count for axis in axes):
        raise AnimationError('compressed IK sample count differs from its influence window')
    return scales, axes


def _validate_raw_ik_payload(payload, frames):
    r = Reader(payload)
    if r.size != frames * 28:
        raise AnimationError('uncompressed IK payload length differs from frame count')
    for frame in range(frames):
        values = r.unpack('<7f', frame * 28)
        if (
            not all(math.isfinite(value) for value in values)
            or abs(sum(value * value for value in values[3:]) - 1) > 0.001
        ):
            raise AnimationError('invalid uncompressed IK position/quaternion sample')
    return payload


def _read_raw_ik_errors(reader, offset, frames, first, start, end):
    count = _check_raw_ik_window(frames, first, start, end)
    payload = _copy_animation_payload(reader, offset, count * 28)
    return RawIKErrors(count, _validate_raw_ik_payload(payload, count))


@dataclass(frozen=True)
class SourceHierarchyRecord:
    """Retained source evidence, usable by an explicit bounded bake policy."""

    bone: int
    new_parent: int
    timing: tuple[float, float, float, float]
    first_frame: int
    record_offset: int
    local_data_offset: int | None
    record_bytes: bytes
    original_parent: int | None = None
    payload_preview: bytes = b''


@dataclass
class Animation:
    name: str
    fps: float
    flags: int
    frames: int
    sections: list[bytes] = field(default_factory=list)
    section_frames: int = 0
    movement: tuple | None = None  # (four scales, four integer sample arrays)
    ik_rules: list = field(default_factory=list)
    legacy_movements: list[tuple] = field(default_factory=list)


@dataclass
class Sequence:
    name: str
    activity_name: str = ""
    # Scalar fields retain their on-disk offsets; relocation fields are excluded.
    scalars: dict[int, int | float] = field(default_factory=dict)
    events: list[Event] = field(default_factory=list)
    layers: list[AutoLayer] = field(default_factory=list)
    modifiers: list[tuple[str, bool]] = field(default_factory=list)
    weights: list[float] = field(default_factory=list)
    pose_keys: list[float] = field(default_factory=list)
    keyvalues: bytes = b""
    animations: list[Animation] = field(default_factory=list)
    blends: list[int] = field(default_factory=list)
    ik_locks: list[tuple] = field(default_factory=list)
    weight_fixups: list[bytes] = field(default_factory=list)


_FLOATS = set(range(32, 56, 4)) | {84, 88, 92, 96, 104, 108, 124, 128, 132}
_SCALARS = [12, 16, 20, *range(32, 56, 4), *range(68, 148, 4), 180, 192, 196]


def _name(r, base, field):
    delta = r.i32(base + field)
    return _animation_string(r, base + delta) if delta else ""


def _validate_ik_lock(record):
    chain, position, rotation, flags = record
    if (
        type(chain) is not int
        or chain < 0
        or type(flags) is not int
        or not all(math.isfinite(value) for value in (position, rotation))
    ):
        raise AnimationError('invalid sequence IK lock')
    return record


def _metadata(r, base, bones, version):
    seq = Sequence(_name(r, base, 4), _name(r, base, 8))
    seq.scalars = {
        o: (r.f32(base + o) if o in _FLOATS else r.i32(base + o)) for o in _SCALARS if version != 49 or o < 192
    }
    for o, label in [(64, "sequence movement table")]:
        if r.i32(base + o):
            raise AnimationError(f"unsupported nonempty {label}")
    lock_count = _count(r.i32(base + 164), r)
    lock_offset = r.i32(base + 168)
    if lock_count and not lock_offset:
        raise AnimationError('missing sequence IK lock table')
    for i in range(lock_count):
        p = base + lock_offset + i * studio('seqdesc_iklock_stride', version)
        record = r.unpack('<iffi', p)
        if version != 7 and any(r.unpack('<4i', p + 16)):
            raise AnimationError('unsupported nonempty reserved source IK lock fields')
        seq.ik_locks.append(_validate_ik_lock(record))
    if version == 7:
        count, offset = r.i32(base + 204), r.i32(base + 200)
        if count and not offset:
            raise AnimationError("missing table for sequence weight fixups")
        try:
            seq.weight_fixups = read_weight_fixups(r.data, base + offset, count, bones)
        except ValueError as error:
            raise AnimationError(str(error)) from error
    reserved = (
        range(200, 212, 4)  # 192 and 196 are the animation tags, see source_features_left_out.
        if version == 49
        else range(200, 212, 4) if version == 52 else range(200, 232, 4) if version == 53 else ()
    )
    if any(r.i32(base + o) for o in reserved):
        raise AnimationError("unsupported nonzero reserved source sequence metadata")
    for i in range(_count(r.i32(base + 24), r)):
        p = base + r.i32(base + 28) + i * studio('seqdesc_event_stride', version)
        cycle, event, typ = r.unpack("<fii", p)
        size = studio('seqdesc_event_name_size', version)
        options = bytes(r.slice(p + 12, size)).split(b"\0", 1)[0]
        seq.events.append(Event(cycle, event, typ, options, _name(r, p, 12 + size)))
    for i in range(_count(r.i32(base + 148), r)):
        p = base + r.i32(base + 152) + i * studio('seqdesc_autolayer_stride', version)
        if version == 7:
            guid, pose, flags, *timing = r.unpack("<Qii4f", p)
            seq.layers.append(AutoLayer(guid, -1, pose, flags, *timing))
        else:
            seq.layers.append(AutoLayer(0, *r.unpack("<hhi4f", p)))
    p = r.i32(base + 156)
    if p:
        seq.weights = list(r.unpack("<" + "f" * bones, base + p))
    else:
        seq.weights = [1.0] * bones
    p = r.i32(base + 160)
    if p:
        n = _count(r.i32(base + 68) + r.i32(base + 72), r)
        seq.pose_keys = list(r.unpack("<" + "f" * n, base + p))
    n = _count(r.i32(base + 176))
    if n:
        seq.keyvalues = bytes(r.slice(base + r.i32(base + 172), n))
    for i in range(_count(r.i32(base + 188), r)):
        p = base + r.i32(base + 184) + i * studio('seqdesc_activity_modifier_stride', version)
        seq.modifiers.append((_name(r, p, 0), bool(r.u8(p + 4)) if version != 49 else False))
    return seq


def model_sequence_names(data):
    r = Reader(data)
    version = r.i32(4)
    if version not in (48, 49, 52, 53):
        raise AnimationError(f"unsupported animation model version {version}")
    n, table = r.unpack("<ii", studio('localseq_pair', version))
    return [_name(r, table + i * studio('seqdesc_stride', version), 4) for i in range(_count(n, r))]


def source_features_left_out(data):
    """Plain notes on the animation features of a source model that Season 3 has no counterpart for."""
    r = Reader(data)
    if r.i32(4) != 49:
        return ()
    n, table = r.unpack("<ii", studio('localseq_pair', 49))
    tagged = sum(r.i32(table + i * studio('seqdesc_stride', 49) + 196) > 0 for i in range(_count(n, r)))
    return (f'Left out the animation tags of {tagged} sequences: Apex Season 3 has no counterpart.',) if tagged else ()


def model_sequence_events(data):
    """{(event name, event number, options)} of all sequences of a source model."""
    r, found = Reader(data), set()
    version = r.i32(4)
    if version not in (48, 49, 52, 53):
        raise AnimationError(f"unsupported animation model version {version}")
    n, table = r.unpack("<ii", studio('localseq_pair', version))
    stride, size = studio('seqdesc_event_stride', version), studio('seqdesc_event_name_size', version)
    for i in range(_count(n, r)):
        base = table + i * studio('seqdesc_stride', version)
        count, at = r.unpack("<ii", base + 24)
        for j in range(_count(count, r)):
            p = base + at + j * stride
            found.add((_name(r, p, 12 + size), r.i32(p + 4), bytes(r.slice(p + 12, size)).split(b"\0", 1)[0]))
    return found


def inspect_source_hierarchies(data, *, payload_preview_bytes=0):
    """Read bounded source hierarchy headers without guessing payload encoding.

    The original48-byte record, including reserved words, is retained. A local
    data reference remains an absolute source offset; no opaque byte extent
    is invented. Consumers must retain the original source buffer. S3v7 has
    no hierarchy descriptor; only the explicit sampled policy evaluates it.
    """
    r = Reader(data)
    if type(payload_preview_bytes) is not int or not 0 <= payload_preview_bytes <= 4096:
        raise AnimationError('hierarchy payload preview must be an integer from0 to4096')
    if r.slice(0, 4) != b"IDST" or r.i32(4) not in (48, 49, 52, 53):
        raise AnimationError("unsupported hierarchy source profile")
    profile53 = r.i32(4) == 53
    shift = 4 if profile53 else 0
    bones = _count(r.i32(156 + shift), r)
    bone_table = r.i32(160 + shift)
    bone_stride = 244 if profile53 else 216
    r.slice(bone_table, bones * bone_stride)
    parents = [r.i32(bone_table + i * bone_stride + 4) for i in range(bones)]
    if any(parent < -1 or parent >= bones or parent == bone for bone, parent in enumerate(parents)):
        raise AnimationError('invalid original source skeleton parent')
    visited = [0] * bones
    for first in range(bones):
        current, path = first, []
        while current != -1 and visited[current] != 2:
            if visited[current] == 1:
                raise AnimationError('cyclic original source skeleton hierarchy')
            visited[current] = 1
            path.append(current)
            current = parents[current]
        for bone in path:
            visited[bone] = 2
    count, table = r.unpack("<ii", 180 + shift)
    result = {}
    for animation in range(_count(count, r)):
        p = table + animation * (92 if profile53 else 100)
        frames = _count(r.i32(p + 16))
        n, relative = r.unpack("<ii", p + (44 if profile53 else 72))
        records = []
        for i in range(_count(n, r)):
            q = p + relative + 48 * i
            raw = r.slice(q, 48)
            bone, parent, *tail = r.unpack("<ii4fii", q)
            timing, first_frame, local_relative = tuple(tail[:4]), tail[4], tail[5]
            if not 0 <= bone < bones or not -1 <= parent < bones or parent == bone:
                raise AnimationError("invalid source hierarchy bone relationship")
            if not all(math.isfinite(v) for v in timing) or not 0 <= first_frame < frames:
                raise AnimationError("invalid source hierarchy timing")
            local_offset = r.relative(q, local_relative, 1) if local_relative else None
            preview = (
                r.slice(local_offset, min(payload_preview_bytes, r.size - local_offset))
                if local_offset is not None and payload_preview_bytes
                else b''
            )
            records.append(
                SourceHierarchyRecord(bone, parent, timing, first_frame, q, local_offset, raw, parents[bone], preview)
            )
        if records:
            result[animation] = records
    return result


def _compressed_end(r, cursor, frames, limit):
    samples = 0
    while samples < frames:
        typ, total = r.unpack("<BB", cursor)
        if not total or typ > 19:
            raise AnimationError("invalid channel compression block")
        if typ < 2:
            size = 2 + (total * 2 if typ == 0 else ((total + 2) & ~1))
        else:
            residual, degree = divmod(typ - 2, 6)
            bits = (0, 2, 4)[residual]
            size = 2 + 2 * (degree + 1) + 2 * ((total * bits + 15) // 16)
        if cursor + size > limit:
            raise AnimationError("compressed channel exceeds owning track")
        r.slice(cursor, size)
        cursor += size
        samples += total
    return cursor


def _read_rle_values(r, offset, frames, limit):
    """Decode declared literal/base-delta/polynomial and bit-residual blocks."""
    values = []
    cursor = offset
    while len(values) < frames:
        typ, total = r.unpack('<BB', cursor)
        if not total:
            raise AnimationError('nonadvancing sampled RLE compression block')
        end = _compressed_end(r, cursor, total, limit)
        if typ == 0:
            block = r.unpack('<' + 'h' * total, cursor + 2)
        elif typ == 1:
            base = r.i16(cursor + 2)
            block = [base] + [base + v for v in r.unpack('<' + 'b' * (total - 1), cursor + 4)]
        else:
            mode, degree = divmod(typ - 2, 6)
            coefficients = r.unpack('<' + 'h' * (degree + 1), cursor + 2)
            bits = (0, 2, 4)[mode]
            residual_offset = cursor + 2 + 2 * (degree + 1)
            block = []
            for frame in range(total):
                t = frame / (total - 1) if total > 1 else 0.0
                value = 0.0
                for coefficient in reversed(coefficients):
                    value = value * t + coefficient
                if bits:
                    word = r.u16(residual_offset + (frame * bits // 16) * 2)
                    correction = (word >> (frame * bits % 16)) & ((1 << bits) - 1)
                    value += 2 * correction - ((1 << bits) - 1)
                block.append(value)
        values.extend(block)
        cursor = end
    return values[:frames]


def decode_rle_section(data, offset, bone_count, frames, *, rest_pose=None, additive=False):
    """Decode target-relative RLE coordinates for explicit sampled resection."""
    r = Reader(data)
    _count(bone_count)  # 4 bits of flags each, bounded where they are read
    if rest_pose is not None and len(rest_pose) != bone_count:
        raise AnimationError('rest_pose bone count differs from animation')
    if frames < 1 or frames * bone_count > 16000000:
        raise AnimationError('RLE sample budget exceeded')
    _section_bytes(r, offset, bone_count, frames)
    flag_size = ((bone_count + 3) // 2) & ~1
    flags = r.slice(offset, flag_size)
    cursor = offset + flag_size
    result = {}
    for bone in range(bone_count):
        channels = (flags[bone // 2] >> (4 * (bone % 2))) & 15
        if not channels:
            continue
        header = r.u16(cursor)
        end = cursor + (header & 8191)
        p = cursor + 2
        decoded = {}
        for name, bit, animated in [('position', 1, 0x8000), ('rotation', 2, 0x4000), ('scale', 4, 0x2000)]:
            if not channels & bit:
                continue
            if header & animated:
                unit = r.f32(p) if name == 'position' else 0.00019175345 if name == 'rotation' else 0.0030518509
                if name == 'position':
                    p += 4
                word, y, z = r.unpack('<HBB', p)
                mask = word >> 13
                base_rot = (0.0, 0.0, 0.0)
                if name == 'rotation' and mask != 7 and not additive:
                    _, q, _ = _rest_bone(rest_pose, bone, required=True)
                    base_rot = _quaternion_euler(q)
                axes = []
                for axis, index in enumerate((0, y, z)):
                    axes.append(
                        [v * unit for v in _read_rle_values(r, p + (word & 8191) + 2 * index, frames, end)]
                        if mask & (4 >> axis)
                        else [base_rot[axis] if name == 'rotation' else 0.0] * frames
                    )
                decoded[name] = list(zip(*axes))
                p += 4
            elif name == 'rotation':
                word = r.u64(p)
                xyz = [(((word >> shift) & 2097151) - 1048576) / 1048576.5 for shift in (0, 21, 42)]
                magnitude = sum(v * v for v in xyz)
                if magnitude > 1.0001:
                    raise AnimationError('invalid constant quaternion in sampled RLE')
                q = tuple(xyz) + (math.sqrt(max(0.0, 1 - magnitude)) * (-1 if word >> 63 else 1),)
                decoded[name] = [_quaternion_euler(q)] * frames
                p += 8
            else:
                value = r.unpack('<3e', p)
                if not all(math.isfinite(v) for v in value):
                    raise AnimationError('nonfinite constant sampled RLE vector')
                p += 6
                if name == 'scale' or not additive:
                    base_pos, _, base_scale = _rest_bone(rest_pose, bone, required=True)
                    base = base_scale if name == 'scale' else base_pos
                    value = tuple(v - b for v, b in zip(value, base))
                decoded[name] = [value] * frames
        result[bone] = decoded
        cursor = end
    return result


def _movement_records(r, offset, count, frames):
    records = []
    previous = -1
    for i in range(_count(count, r)):
        record = r.unpack("<ii9f", offset + 44 * i)
        if not previous <= record[0] < frames or record[0] < 0 or not all(math.isfinite(v) for v in record[2:]):
            raise AnimationError("invalid legacy movement record")
        previous = record[0]
        records.append(record)
    return records


def _section_bytes(r, p, bones, frames=1):
    """Measure a self-contained S3 bone block without decoding its channels."""
    flag_size = ((bones + 3) // 2) & ~1
    flags = bytes(r.slice(p, flag_size))
    end = p + flag_size
    for bone in range(bones):
        channels = (flags[bone // 2] >> (4 * (bone % 2))) & 15
        if channels > 7:
            raise AnimationError("reserved bone channel bit")
        if channels:
            header = r.u16(end)
            size = header & 8191
            if size < 2:
                raise AnimationError("nonadvancing bone track")
            r.slice(end, size)
            cursor = end + 2
            for channel, animated, raw_size in [(1, 0x8000, 6), (2, 0x4000, 8), (4, 0x2000, 6)]:
                if not channels & channel:
                    if header & animated:
                        raise AnimationError("animated flag without bone channel")
                    continue
                if header & animated:
                    if channel == 1:
                        scale = r.f32(cursor)
                        if not math.isfinite(scale) or scale <= 0:
                            raise AnimationError("invalid encoded position scale")
                        cursor += 4
                    word, y, z = r.unpack("<HBB", cursor)
                    delta, flags_mask = word & 8191, word >> 13
                    for axis, index in enumerate((0, y, z)):
                        if flags_mask & (4 >> axis):
                            target = cursor + delta + index * 2
                            if target < cursor + 4:
                                raise AnimationError("encoded channel overlaps pointer record")
                            _compressed_end(r, target, frames, end + size)
                    cursor += 4
                else:
                    cursor += raw_size
                if cursor > end + size:
                    raise AnimationError("bone channel header exceeds owning track")
            end += size
    return _copy_animation_payload(r, p, end - p)


def _aux_sections(r, base, table, interval, channels, frames, *, compact=False, first_section=0):
    if interval <= 0:
        raise AnimationError("invalid auxiliary section interval")
    sections = []
    if first_section and (compact or interval != 1 or channels != 6 or frames != 1 or not -65536 <= first_section < 0):
        raise AnimationError('unsupported signed auxiliary section table')
    for section in range(first_section, (frames - 1) // interval + 1):
        p = base + (_compact_offset(r.u16(table + section * 2)) if compact else r.i32(table + section * 4))
        end = p + channels * 2
        offsets = r.unpack("<" + "h" * channels, p)
        desired = min(frames - section * interval, interval + 1)
        for delta in offsets:
            if not delta:
                continue
            if delta < channels * 2:
                raise AnimationError("auxiliary track overlaps offset table")
            cursor = _compressed_end(r, p + delta, desired, r.size)
            end = max(end, cursor)
        sections.append(_copy_animation_payload(r, p, end - p))
    return EncodedAux(interval, sections, first_section)


def _compact_offset(word):
    """Decode the profile's even displacement or16x displacement form."""
    magnitude = word // 2
    return magnitude * (32 if word % 2 else 2)


def _compact_name(r, base, field):
    word = r.u16(base + field)
    return _animation_string(r, base + _compact_offset(word)) if word else ""


def _rest_bone(rest_pose, bone, *, required):
    if rest_pose is None:
        if required:
            raise AnimationError("datapoint conversion requires rest_pose position/quaternion/scale")
        return (0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0), (1.0, 1.0, 1.0)
    try:
        item = rest_pose[bone]
        get = item.__getitem__ if isinstance(item, dict) else lambda key: getattr(item, key)
        position, quaternion, scale = tuple(get('position')), tuple(get('quaternion')), tuple(get('scale'))
    except (IndexError, KeyError, AttributeError, TypeError) as error:
        raise AnimationError("invalid datapoint rest_pose record") from error
    if (
        len(position) != 3
        or len(quaternion) != 4
        or len(scale) != 3
        or not all(math.isfinite(v) for v in (*position, *quaternion, *scale))
    ):
        raise AnimationError("invalid datapoint rest_pose dimensions/values")
    norm = math.sqrt(sum(v * v for v in quaternion))
    if not 0.999 <= norm <= 1.001:
        raise AnimationError("rest_pose quaternion must be normalized")
    return position, tuple(v / norm for v in quaternion), scale


def _quaternion_product(a, b):
    # Hamilton product written as a vector cross product plus scalar terms.
    av, bv = a[:3], b[:3]
    cross = (av[1] * bv[2] - av[2] * bv[1], av[2] * bv[0] - av[0] * bv[2], av[0] * bv[1] - av[1] * bv[0])
    return tuple(a[3] * bv[i] + b[3] * av[i] + cross[i] for i in range(3)) + (
        a[3] * b[3] - sum(av[i] * bv[i] for i in range(3)),
    )


def _quaternion_euler(q):
    x, y, z, w = q
    return (
        math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)),
        math.asin(max(-1.0, min(1.0, 2 * (w * y - z * x)))),
        math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)),
    )


def _quaternion_from_euler(euler):
    x, y, z = (value / 2 for value in euler)
    axes = (
        (math.sin(x), 0.0, 0.0, math.cos(x)),
        (0.0, math.sin(y), 0.0, math.cos(y)),
        (0.0, 0.0, math.sin(z), math.cos(z)),
    )
    return _quaternion_product(axes[2], _quaternion_product(axes[1], axes[0]))


def bake_rigid_world_pose_samples(
    world_frames, parents, rest_pose, *, position_tolerance=1e-5, angular_tolerance=1e-5, conversion_report=None
):
    """Bake authoritative rigid world samples into the original local hierarchy.

    This backend does not evaluate Source hierarchy payloads, timing curves,
    layers or IK. Its input must already contain their authoritative result.
    Only exact unit scales are admitted, avoiding unrepresented matrix shear.
    Output is unquantized target-relative position plus absolute Euler tracks;
    callers must separately report serialization and subframe sampling losses.
    """
    for value in (position_tolerance, angular_tolerance):
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
            raise AnimationError('world-pose bake tolerances must be finite nonnegative numbers')
    try:
        frame_count, bones = len(world_frames), len(parents)
    except TypeError as error:
        raise AnimationError('world-pose bake requires bounded frame and parent sequences') from error
    _count(bones)
    if (
        frame_count < 1
        or not bones
        or frame_count * bones * _WORLD_SAMPLE_BYTES > OUTPUT_BUDGET_MAX
        or rest_pose is None
        or len(rest_pose) != bones
    ):
        raise AnimationError('world-pose bake has invalid dimensions or sample budget')
    if any(
        type(parent) is not int or parent < -1 or parent >= bones or parent == bone
        for bone, parent in enumerate(parents)
    ):
        raise AnimationError('world-pose bake has invalid original parents')
    visited, order = [0] * bones, []
    for first in range(bones):
        current, path = first, []
        while current != -1 and visited[current] != 2:
            if visited[current] == 1:
                raise AnimationError('world-pose bake original parents contain a cycle')
            visited[current] = 1
            path.append(current)
            current = parents[current]
        for bone in reversed(path):
            visited[bone] = 2
            order.append(bone)
    rests = [_rest_bone(rest_pose, bone, required=True) for bone in range(bones)]
    if any(scale != (1.0, 1.0, 1.0) for _, _, scale in rests):
        raise AnimationError('world-pose bake supports only unit-scale rigid transforms')
    tracks = {bone: {'position': [], 'rotation': []} for bone in range(bones)}
    max_position_error, max_angular_error = 0.0, 0.0

    def rotate(q, vector):
        inverse = tuple(-v for v in q[:3]) + (q[3],)
        return _quaternion_product(_quaternion_product(q, tuple(vector) + (0.0,)), inverse)[:3]

    def from_euler(euler):
        x, y, z = (value / 2 for value in euler)
        qx, qy, qz = (
            (math.sin(x), 0.0, 0.0, math.cos(x)),
            (0.0, math.sin(y), 0.0, math.cos(y)),
            (0.0, 0.0, math.sin(z), math.cos(z)),
        )
        return _quaternion_product(qz, _quaternion_product(qy, qx))

    for frame in world_frames:
        if len(frame) != bones:
            raise AnimationError('world-pose frame differs from original skeleton bone count')
        worlds = [_rest_bone(frame, bone, required=True) for bone in range(bones)]
        if any(scale != (1.0, 1.0, 1.0) for _, _, scale in worlds):
            raise AnimationError('world-pose bake supports only unit-scale rigid transforms')
        reconstructed = {}
        for bone in order:
            position, quaternion, _ = worlds[bone]
            parent = parents[bone]
            if parent == -1:
                local_position, local_quaternion = position, quaternion
            else:
                pp, pq, _ = worlds[parent]
                inverse = tuple(-v for v in pq[:3]) + (pq[3],)
                local_position = rotate(inverse, tuple(a - b for a, b in zip(position, pp)))
                local_quaternion = _quaternion_product(inverse, quaternion)
            euler = _quaternion_euler(local_quaternion)
            relative = tuple(a - b for a, b in zip(local_position, rests[bone][0]))
            tracks[bone]['position'].append(relative)
            tracks[bone]['rotation'].append(euler)
            # Verify the emitted Euler/local-position representation by
            # recomposing it through the original parent tree.
            local_q = from_euler(euler)
            emitted_position = tuple(a + b for a, b in zip(relative, rests[bone][0]))
            if parent == -1:
                rebuilt_p, rebuilt_q = emitted_position, local_q
            else:
                rp, rq = reconstructed[parent]
                rebuilt_p = tuple(a + b for a, b in zip(rp, rotate(rq, emitted_position)))
                rebuilt_q = _quaternion_product(rq, local_q)
            reconstructed[bone] = rebuilt_p, rebuilt_q
            position_error = math.sqrt(sum((a - b) ** 2 for a, b in zip(position, rebuilt_p)))
            dot = abs(sum(a * b for a, b in zip(quaternion, rebuilt_q)))
            angular_error = 2 * math.acos(max(-1.0, min(1.0, dot)))
            max_position_error = max(max_position_error, position_error)
            max_angular_error = max(max_angular_error, angular_error)
            if position_error > position_tolerance or angular_error > angular_tolerance:
                raise AnimationError('world-pose bake exceeds requested reconstruction tolerance')
    if conversion_report is not None:
        conversion_report.setdefault('rigid_world_pose_bakes', []).append(
            {
                'frames': frame_count,
                'bones': bones,
                'maximum_world_position_error': max_position_error,
                'maximum_world_angular_error_radians': max_angular_error,
                'source_evaluation': 'Caller-supplied authoritative world transforms; no Source hierarchy payload/timing evaluation.',
                'serialization': 'Unquantized sampled coordinates; target serialization and subframe fidelity must be assessed separately.',
            }
        )
    return tracks


def _quaternion_lerp(a, b, t):
    dot = sum(x * y for x, y in zip(a, b))
    if dot < 0:
        b, dot = tuple(-v for v in b), -dot
    if dot > 0.9995:
        q = tuple(x + (y - x) * t for x, y in zip(a, b))
    else:
        angle = math.acos(max(-1.0, min(1.0, dot)))
        weights = math.sin((1 - t) * angle) / math.sin(angle), math.sin(t * angle) / math.sin(angle)
        q = tuple(weights[0] * x + weights[1] * y for x, y in zip(a, b))
    norm = math.sqrt(sum(v * v for v in q))
    if norm < 1e-12:
        raise AnimationError("degenerate datapoint quaternion interpolation")
    return tuple(v / norm for v in q)


def _dp_samples(times, values, frames, *, quaternions=False):
    if not times or times[0] < 0 or any(b <= a for a, b in zip(times, times[1:])) or times[-1] >= frames:
        raise AnimationError("invalid datapoint frame index table")
    result = []
    for frame in range(frames):
        left = max(0, bisect.bisect_right(times, frame) - 1)
        if left == len(times) - 1 or frame <= times[left]:
            value = values[left]
        else:
            t = (frame - times[left]) / (times[left + 1] - times[left])
            value = (
                _quaternion_lerp(values[left], values[left + 1], t)
                if quaternions
                else tuple(a + (b - a) * t for a, b in zip(values[left], values[left + 1]))
            )
        result.append(value)
    return result


def decode_datapoint_section(
    data, offset, bone_count, frames, *, rest_pose=None, additive=False, datapoint_profile='converter'
):
    """Decode ordinary4-bit DP bone records at integer stored-frame times.

    Returned position/scale values are target-relative; rotations are target
    Euler coordinates. This does not promise identical subframe interpolation.
    """
    r = Reader(data)
    if datapoint_profile not in ('converter', 'template'):
        raise AnimationError('datapoint_profile must be converter or template')
    bones = _count(bone_count)  # 4 bits of flags each, bounded where they are read
    if rest_pose is not None and len(rest_pose) != bones:
        raise AnimationError('rest_pose bone count differs from animation')
    if frames < 1 or frames * bones > 16000000:
        raise AnimationError("datapoint sample budget exceeded")
    flag_size = ((bones + 3) // 2) & ~1
    flags = r.slice(offset, flag_size)
    cursor = offset + flag_size
    result = {}
    for bone in range(bones):
        channels = (flags[bone // 2] >> (4 * (bone % 2))) & 15
        if not channels:
            continue
        if channels & 8 and not channels & 1:
            raise AnimationError("virtual datapoint position flag without position")
        size = r.u16(cursor) & 8191
        if size < 2:
            raise AnimationError("nonadvancing datapoint bone record")
        end = cursor + size
        r.slice(cursor, size)
        p = cursor + 2
        base_pos, base_q, base_scale = _rest_bone(rest_pose, bone, required=not additive or bool(channels & 4))
        decoded = {}
        # DP payload ordering differs from RLE: rotation precedes position.
        for name, bit in [('rotation', 2), ('position', 1), ('scale', 4)]:
            if not channels & bit:
                continue
            packed = name == 'rotation' or (name == 'position' and not channels & 8)
            if packed:
                valid, total = r.unpack('<BB', p)
                p += 2
                if not total:
                    if valid:
                        raise AnimationError("datapoint packed count without samples")
                    if name == 'rotation':
                        raise AnimationError('empty datapoint rotation track')
                    decoded[name] = [(0.0, 0.0, 0.0)] * frames
                    continue
            else:
                total = r.u8(p)
                p += 1
                valid = total
            if not total or valid < 1 or valid > total or total > frames:
                raise AnimationError("invalid datapoint stored sample counts")
            virtual_scale = None
            if name == 'position' and channels & 8:
                virtual_scale = r.unpack('<e', p)[0] / 127
                p += 2
                if not math.isfinite(virtual_scale):
                    raise AnimationError("invalid virtual datapoint scale")
            has_indices = valid < frames if packed and datapoint_profile == 'template' else total < frames
            times = list(r.unpack('<' + 'B' * total, p)) if has_indices else list(range(total))
            if has_indices:
                p += total
            if packed:
                width = 4 if name == 'rotation' else 8
                records = [r.slice(p + i * width, width) for i in range(valid)]
                p += valid * width
                fixups = [r.unpack('<3b', p + i * 3) for i in range(total)]
                p += total * 3
                spans = []
                for raw in records:
                    word = int.from_bytes(raw, 'little')
                    spans.append((word >> 26) + 1 if name == 'rotation' else (word >> 57) + 1)
                if sum(spans) < total or sum(spans[:-1]) >= total:
                    raise AnimationError("datapoint packed spans disagree with sample count")
                values = []
                record_index, remaining = 0, spans[0]
                for i in range(total):
                    if not remaining:
                        record_index += 1
                        remaining = spans[record_index]
                    raw = records[record_index]
                    correction = fixups[i]
                    if name == 'position':
                        x, y, z, word = struct.unpack('<3hH', raw)
                        multiplier = (word & 511) + 1
                        values.append(
                            tuple((v + adjustment / 100) * multiplier for v, adjustment in zip((x, y, z), correction))
                        )
                    else:
                        word = int.from_bytes(raw, 'little')
                        sf, omitted = (word >> 21) & 7, (word >> 24) & 3
                        components = []
                        for axis in range(3):
                            signed = (word >> (axis * 7)) & 127
                            signed = signed - 128 if signed & 64 else signed
                            step = math.sqrt(0.5) / (64 if sf else 128)
                            components.append((signed + 0.5) * step + correction[axis] * (2**sf) * 0.000021924432)
                        magnitude = sum(v * v for v in components)
                        if magnitude > 1.0001:
                            raise AnimationError("invalid packed datapoint quaternion")
                        components.insert(omitted, math.sqrt(max(0.0, 1 - magnitude)))
                        values.append(tuple(components))
                    remaining -= 1
            elif name == 'position':
                values = [tuple(v * virtual_scale for v in r.unpack('<3b', p + i * 3)) for i in range(total)]
                p += total * 3
            else:
                values = [r.unpack('<3e', p + i * 6) for i in range(total)]
                p += total * 6
                if not all(math.isfinite(v) for value in values for v in value):
                    raise AnimationError("nonfinite datapoint scale")
            if p > end:
                raise AnimationError("datapoint channels exceed owning bone record")
            decoded[name] = _dp_samples(times, values, frames, quaternions=name == 'rotation')
        target = {}
        for name, values in decoded.items():
            if name == 'position' and not additive:
                inverse = tuple(-v for v in base_q[:3]) + (base_q[3],)
                target[name] = [
                    _quaternion_product(_quaternion_product(base_q, tuple(v) + (0.0,)), inverse)[:3] for v in values
                ]
            elif name == 'rotation':
                target[name] = [_quaternion_euler(v if additive else _quaternion_product(base_q, v)) for v in values]
            elif name == 'scale':
                target[name] = [tuple(v[i] - base_scale[i] for i in range(3)) for v in values]
            else:
                target[name] = values
        result[bone] = target
        cursor = end
    return result


def _sampled_sections(
    anim, bones, samples, report, *, codec='datapoint', maximum_bytes=OUTPUT_BUDGET_MAX, compression_error=None
):
    """Quantize decoded target-relative samples into independently sized RLE."""
    interval = 61 if anim.frames > 61 else 0
    count = (anim.frames - 1) // interval + 2 if interval else 1
    output = []
    retained_bytes = 0
    maximum_errors = {'position': 0.0, 'rotation': 0.0, 'scale': 0.0}
    compression_bounds = {'position': 0.0, 'rotation': 0.0, 'scale': 0.0}
    for section in range(count):
        start = (
            (anim.frames - 1 if section == count - 1 else min(section * interval, anim.frames - 1)) if interval else 0
        )
        end = (
            (anim.frames if section == count - 1 else min(anim.frames, start + interval + 1))
            if interval
            else anim.frames
        )
        channels = {}
        for bone, tracks in samples.items():
            encoded = {}
            for name, values in tracks.items():
                subset = values[start:end]
                magnitude = max(abs(v) for value in subset for v in value)
                unit = (
                    max(magnitude / 32767, 1 / 32767)
                    if name == 'position'
                    else 0.00019175345 if name == 'rotation' else 0.0030518509
                )
                try:
                    unit = struct.unpack('<f', struct.pack('<f', unit))[0]
                except (OverflowError, struct.error) as error:
                    raise AnimationError('sampled channel scale exceeds target float32 range') from error
                axes = [[round(value[axis] / unit) for value in subset] for axis in range(3)]
                decoded_unit = 0.00019175345 if name == 'rotation' else 0.0030518509 if name == 'scale' else unit
                if compression_error is not None:
                    compression_bounds[name] = max(compression_bounds[name], compression_error * decoded_unit)
                maximum_errors[name] = max(
                    maximum_errors[name],
                    max(
                        abs(value[axis] - axes[axis][i] * decoded_unit)
                        for i, value in enumerate(subset)
                        for axis in range(3)
                    ),
                )
                encoded[name] = (unit, axes)
            channels[bone] = encoded
        encoded_section = encode_bone_section(
            bones, channels, compression_error=compression_error, compression_report=report
        )
        if len(encoded_section) > maximum_bytes - retained_bytes:
            raise AnimationError('sampled animation section resource budget exceeded')
        output.append(encoded_section)
        retained_bytes += len(encoded_section)
    anim.flags &= ~0x200000
    anim.section_frames, anim.sections = interval, output
    if report is not None:
        report.setdefault('sampled_datapoints' if codec == 'datapoint' else 'sampled_resections', []).append(
            {
                'animation': anim.name,
                'frames': anim.frames,
                'source_codec': codec,
                'maximum_component_quantization_error': maximum_errors,
                'added_sample_compression_component_error_bound': compression_bounds,
                'combined_component_error_bound': {
                    key: maximum_errors[key] + compression_bounds[key] for key in maximum_errors
                },
                'position_vector_error_bound': math.sqrt(3) * maximum_errors['position'],
                'scale_vector_error_bound': math.sqrt(3) * maximum_errors['scale'],
                'rotation_angular_error_bound_radians': 3 * maximum_errors['rotation'] + 1e-12,
                'interpolation': 'Integer stored frames sampled; target subframe quaternion interpolation may differ.',
            }
        )


def _combine_sampled_chunks(chunks, frames, rest_pose, additive):
    union = {}
    for _, tracks in chunks:
        for bone, channels in tracks.items():
            union.setdefault(bone, set()).update(channels)
    combined = {bone: {name: [] for name in names} for bone, names in union.items()}
    for length, tracks in chunks:
        for bone, channels in combined.items():
            for name, values in channels.items():
                if name in tracks.get(bone, {}):
                    values.extend(tracks[bone][name][:length])
                else:
                    default = (0.0, 0.0, 0.0)
                    if name == 'rotation' and not additive:
                        _, q, _ = _rest_bone(rest_pose, bone, required=True)
                        default = _quaternion_euler(q)
                    values.extend([default] * length)
    if sum(length for length, _ in chunks) != frames or any(
        len(values) != frames for channels in combined.values() for values in channels.values()
    ):
        raise AnimationError('source sections do not cover every declared frame')
    return combined


def _decode_dense_dp_movement(r, base, frames, report, name, mode):
    """Decode the source's dense16-bit-count DP root-motion form."""
    source_scales = r.unpack('<4f', base)
    if not all(math.isfinite(v) for v in source_scales) or r.i32(base + 16) != frames:
        raise AnimationError('datapoint movement requires one verified dense frame section')
    prefix = r.u16(base + 20)
    if prefix not in (0, 22):
        raise AnimationError('unverified datapoint movement section prefix')
    p = base + 22
    valid, total = r.unpack('<HH', p)
    p += 4
    if total:
        if mode == 'dense' and (total != frames or valid != total):
            raise AnimationError('sparse or shared-record datapoint movement requires fixture evidence')
        if valid < 1 or valid > total or total > frames:
            raise AnimationError('invalid datapoint movement sample counts')
        indices = list(r.unpack('<' + 'H' * total, p)) if total < frames else list(range(total))
        if total < frames:
            p += 2 * total
        records = [r.unpack('<3hH', p + i * 8) for i in range(valid)]
        p += valid * 8
        fixups = [r.unpack('<3b', p + i * 3) for i in range(total)]
        p += total * 3
        spans = [(record[3] >> 9) + 1 for record in records]
        if sum(spans) < total or sum(spans[:-1]) >= total:
            raise AnimationError('datapoint movement packed spans disagree with sample count')
        keys = []
        record_index, remaining = 0, spans[0]
        for fixup in fixups:
            if not remaining:
                record_index += 1
                remaining = spans[record_index]
            record = records[record_index]
            if mode == 'dense' and record[3] >> 9:
                raise AnimationError('dense datapoint movement has shared-record span')
            multiplier = (record[3] & 511) + 1
            keys.append(tuple((value + correction / 100) * multiplier for value, correction in zip(record[:3], fixup)))
            remaining -= 1
        if not indices or indices[0] < 0 or indices[-1] >= frames or any(b <= a for a, b in zip(indices, indices[1:])):
            raise AnimationError('invalid datapoint movement position indices')
        positions = [keys[max(0, bisect.bisect_right(indices, frame) - 1)] for frame in range(frames)]
    elif valid:
        raise AnimationError('datapoint movement packed count without samples')
    else:
        positions = [(0.0, 0.0, 0.0)] * frames
    total = r.u16(p)
    p += 2
    if mode == 'dense' and total not in (0, frames):
        raise AnimationError('sparse datapoint movement yaw requires fixture evidence')
    if total > frames:
        raise AnimationError('datapoint movement yaw count exceeds frame count')
    indices = list(r.unpack('<' + 'H' * total, p)) if total and total < frames else list(range(total))
    if total and total < frames:
        p += 2 * total
    keys = r.unpack('<' + 'e' * total, p) if total else []
    if total and (indices[-1] >= frames or any(b <= a for a, b in zip(indices, indices[1:]))):
        raise AnimationError('invalid datapoint movement yaw indices')
    yaw = (
        [keys[max(0, bisect.bisect_right(indices, frame) - 1)] for frame in range(frames)] if total else [0.0] * frames
    )
    if not all(math.isfinite(value) for value in yaw):
        raise AnimationError('nonfinite datapoint movement yaw')
    floats = [[value[axis] for value in positions] for axis in range(3)] + [list(yaw)]
    scales, axes, errors = [], [], []
    for values in floats:
        unit = max(max(abs(v) for v in values) / 32767, 1 / 32767)
        unit = struct.unpack('<f', struct.pack('<f', unit))[0]
        integers = [round(v / unit) for v in values]
        scales.append(unit)
        axes.append(integers)
        errors.append(max(abs(v - q * unit) for v, q in zip(values, integers)))
    if report is not None:
        report.setdefault('sampled_datapoint_movements', []).append(
            {
                'animation': name,
                'frames': frames,
                'maximum_component_quantization_error': errors,
                'source_scale_fields': list(source_scales),
                'source_key_sampling': 'left-key hold',
                'datapoint_movement': mode,
                'interpolation': 'Dense integer stored frames retained; target subframe interpolation may differ.',
            }
        )
    return tuple(scales), axes


def required_animation_data_guids(data, *, input_season):
    """Return distinct v12.1 ASQD identities for caller receipt accounting."""
    if input_season not in (3, *range(7, 29)):
        raise AnimationError(f"unsupported RSEQ input season {input_season}")
    if input_season < 27:
        return set()
    r = Reader(data)
    r.slice(0, 116)
    count = r.u16(40)
    table = _compact_offset(r.u16(42))
    result = set()
    for reference in r.unpack('<' + 'H' * count, table):
        p = _compact_offset(reference)
        r.slice(p, 48)
        if r.i32(p + 4) & 0x20000:
            result.add(r.u64(p + 24))
    return result


def _parse_compact_rseq(
    data,
    bones,
    season,
    external,
    animation_data,
    rest_pose,
    datapoint_mode,
    conversion_report,
    section_mode,
    datapoint_profile,
    datapoint_tail,
    datapoint_movement,
    datapoint_basis,
    compression_error,
):
    r = Reader(data)
    latest = season >= 27
    r.slice(0, 116 if latest else 112)
    seq = Sequence(_compact_name(r, 0, 0), _compact_name(r, 0, 2))
    if season >= 24 and 32768 <= r.u16(8) < 65535:
        raise AnimationError("ambiguous signed compact activity field")
    if 24 <= season <= 26 and r.u16(10) >= 32768:
        raise AnimationError("ambiguous signed compact activity weight")
    seq.scalars = {
        12: r.i32(4),
        16: -1 if r.u16(8) == 65535 else r.u16(8),
        20: r.u16(10),
        68: r.u8(84),
        72: r.u8(85),
        76: r.i16(44),
        80: r.i16(46),
        112: r.u16(72),
        116: r.u16(74),
        144: r.u16(76),
        180: r.u16(94),
        192: r.i32(100),
        196: r.i32(104),
    }
    for source, target, count in [(16, 32, 6), (48, 84, 4), (64, 104, 2)]:
        for i in range(count):
            seq.scalars[target + i * 4] = r.f32(source + i * 4)
    if r.u16(92):
        raise AnimationError("unsupported compact sequence metadata")
    lock_count, lock_offset = r.unpack('<2H', 88)
    if lock_count and not lock_offset:
        raise AnimationError('missing compact sequence IK lock table')
    for i in range(lock_count):
        chain, flags, position, rotation = r.unpack('<HHff', _compact_offset(lock_offset) + i * 12)
        seq.ik_locks.append(_validate_ik_lock((chain, position, rotation, flags)))
    fixup_count, fixup_offset = r.u16(110), r.u16(108)
    if fixup_count and not fixup_offset:
        raise AnimationError("missing table for compact sequence weight fixups")
    try:
        seq.weight_fixups = read_weight_fixups(data, _compact_offset(fixup_offset), fixup_count, bones)
    except ValueError as error:
        raise AnimationError(str(error)) from error
    if latest and r.u16(114):
        raise AnimationError("unsupported compact no-interpolation frame ranges")
    event_table = _compact_offset(r.u16(14))
    for i in range(r.u16(12)):
        p = event_table + 20 * i
        if r.i32(p + 12):
            raise AnimationError("unsupported nonzero compact event metadata")
        options_word = r.u16(p + 16)
        options = (
            r.cstring(p + _compact_offset(options_word), maximum=256, encoding='latin-1').encode('latin-1')
            if options_word
            else b''
        )
        seq.events.append(Event(*r.unpack('<fii', p), options, _compact_name(r, p, 18)))
    layer_table = _compact_offset(r.u16(80))
    for i in range(r.u16(78)):
        guid, pose, flags, *timing = r.unpack('<Qii4f', layer_table + 32 * i)
        if not -32768 <= pose <= 32767:
            raise AnimationError("compact layer pose exceeds target field range")
        seq.layers.append(AutoLayer(guid, -1, pose, flags, *timing))
    weights = r.u16(82)
    seq.weights = (
        [1.0] * bones if weights in (0, 1, 3, 5) else list(r.unpack('<' + 'f' * bones, _compact_offset(weights)))
    )
    if r.u16(86):
        n = seq.scalars[68] + seq.scalars[72]
        seq.pose_keys = list(r.unpack('<' + 'f' * n, _compact_offset(r.u16(86))))
    modifier_table = _compact_offset(r.u16(96))
    for i in range(r.u16(98)):
        p = modifier_table + 4 * i
        negate = r.u8(p + 2)
        if negate > 1 or r.u8(p + 3):
            raise AnimationError("unsupported compact modifier metadata")
        seq.modifiers.append((_compact_name(r, p, 0), bool(negate)))
    n = r.u16(40)
    if n and (not seq.scalars[68] or not seq.scalars[72] or seq.scalars[68] * seq.scalars[72] != n):
        raise AnimationError("compact blend grid disagrees with blend count")
    refs = r.unpack('<' + 'H' * n, _compact_offset(r.u16(42)))
    unique = {}
    auxiliary_resources = [0, 0]
    for reference in refs:
        p = _compact_offset(reference)
        if p in unique:
            seq.blends.append(unique[p])
            continue
        r.slice(p, 48 if latest else 40)
        fps, flags, frames = r.unpack('<fii', p)
        if frames < 1 or frames * bones > 16000000 or not math.isfinite(fps) or fps <= 0:
            raise AnimationError("invalid compact animation duration/sample budget")
        is_datapoint = bool(flags & 0x200000)
        if is_datapoint and flags & 0x20000 and datapoint_mode != 'sampled':
            raise AnimationError("unsupported compact datapoint animation codec")
        interval = r.u16(p + (46 if latest else 38))
        table_word = r.u16(p + (42 if latest else 34))
        stall = r.u16(p + (44 if latest else 36))
        if stall and section_mode != 'sampled':
            raise AnimationError("unsupported compact stall section")
        if stall and (not interval or stall >= frames):
            raise AnimationError('invalid compact stall interval')
        if r.u16(p + (40 if latest else 32)) or r.u64(p + (32 if latest else 24)):
            raise AnimationError("unsupported compact animation descriptor extension")
        if latest and table_word and not interval:
            raise AnimationError("v12.1 section table without section interval")
        if is_datapoint and interval and (frames - stall) % interval and datapoint_tail == 'reject':
            raise AnimationError("partial datapoint section requires independent fixture evidence")
        if latest and r.slice(p + 18, 4) != bytes(4):
            raise AnimationError("unsupported compact animation reserved bytes")
        anim = Animation(_compact_name(r, p, 12), fps, flags, frames, [], interval)
        _charge_auxiliary_resources(auxiliary_resources, frames, r.u16(p + (16 if latest else 20)), bool(r.u16(p + 14)))
        if r.u16(p + 14):
            q = p + _compact_offset(r.u16(p + 14))
            if is_datapoint:
                anim.movement = _decode_dense_dp_movement(
                    r, q, frames, conversion_report, anim.name, datapoint_movement
                )
            else:
                anim.movement = (
                    r.unpack('<4f', q),
                    _aux_sections(r, q, q + 20, r.i32(q + 16), 4, frames, compact=True),
                )
        ik_count = r.u16(p + (16 if latest else 20))
        ik_word = r.u16(p + 22)
        if ik_count:
            if ik_word in (0, 1, 3, 5):
                raise AnimationError("compact IK count without rule records")
            for i in range(ik_count):
                q = p + _compact_offset(ik_word) + 112 * i
                r.slice(q, 112)
                chain, bone, typ, slot, aux_interval = r.unpack('<hhbbH', q)
                metadata = [
                    (0, '5i', (i, typ, chain, bone, slot)),
                    (20, '3f', (r.f32(q + 68), r.f32(q + 76), r.f32(q + 80))),
                    (32, '7f', r.unpack('<7f', q + 84)),
                    (92, 'i', (r.i16(q + 34),)),
                    (100, '7f', r.unpack('<7f', q + 40)),
                    (132, 'f', (r.f32(q + 72),)),
                ]
                errors = None
                raw_word = r.u16(q + 36)
                if raw_word:
                    errors = _read_raw_ik_errors(
                        r, q + _compact_offset(raw_word), frames, r.i16(q + 34), r.f32(q + 40), r.f32(q + 52)
                    )
                if aux_interval:
                    compressed = (
                        r.unpack('<6f', q + 8),
                        _aux_sections(
                            r,
                            q,
                            q + _compact_offset(r.u16(q + 32)),
                            aux_interval,
                            6,
                            _compressed_ik_sample_count(frames, r.i16(q + 34), r.f32(q + 40), r.f32(q + 52)),
                            compact=True,
                        ),
                    )
                    errors = MixedIKErrors(errors, compressed) if errors is not None else compressed
                elif r.u16(q + 32):
                    raise AnimationError("compact IK error pointer without section interval")
                anim.ik_rules.append((metadata, _compact_name(r, q, 38), errors))
        if not flags & 0x20000:
            anim.section_frames = 0
            anim.sections = [bytes(((bones + 3) // 2) & ~1)]
            unique[p] = len(seq.animations)
            seq.blends.append(unique[p])
            seq.animations.append(anim)
            continue
        if latest:
            guid = r.u64(p + 24)
            if flags & 0x20000:
                if animation_data is None or guid not in animation_data:
                    raise AnimationError(f"ASQD animation asset required: {guid:016x}")
                sections_reader = _related_payload_reader(animation_data[guid], r)
                payload_offset = 0
            elif guid:
                raise AnimationError("ASQD reference on animation without valid flag")
            else:
                sections_reader, payload_offset = None, 0
        else:
            delta = r.i32(p + 16)
            if is_datapoint and datapoint_profile == 'converter':
                if not 0 <= delta <= 65535:
                    raise AnimationError(
                        'converter datapoint animindex must be encoded16; select template profile for i32'
                    )
                delta = _compact_offset(delta)
            sections_reader, payload_offset = r, p + delta
        if is_datapoint and interval:
            remaining = frames - stall
            lengths = (
                ([stall] if stall else [])
                + [interval] * (remaining // interval)
                + ([remaining % interval] if remaining % interval else [])
            )
        elif stall:
            remaining = frames - 1 - stall
            lengths = [stall] + [interval] * (remaining // interval) + [remaining % interval, 1]
        else:
            remaining = frames - 1
            lengths = ([interval] * (remaining // interval) + [remaining % interval, 1]) if interval else [frames]
        count = len(lengths)
        _count(count, r)
        if interval and not table_word:
            raise AnimationError("compact animation missing section table")
        sampled_chunks = []
        physical_frames = []
        for s in range(count):
            sample_count = lengths[s] + (s != count - 1 and not is_datapoint) if interval else frames
            if is_datapoint and interval and s == count - 1 and lengths[s] < interval and datapoint_tail == 'padded':
                sample_count = interval
            physical_frames.append(sample_count)
            if interval:
                # v12.1 stores the first block atASQD0, so its table contains
                # only the remaining blocks. Count logical sections from full
                # frame coverage rather than treating table count as total.
                if latest and s == 0:
                    reader, offset = sections_reader, 0
                    delta = None
                else:
                    table_delta = (
                        table_word if is_datapoint and datapoint_profile == 'converter' else _compact_offset(table_word)
                    )
                    delta = r.i32(p + table_delta + (s - 1 if latest else s) * 4)
                if delta is not None and delta < 0:
                    if external is None:
                        raise AnimationError("external compact sequence data required")
                    reader, offset = _related_payload_reader(external, r), -1 - delta
                elif delta is not None:
                    reader, offset = (sections_reader, delta) if latest else (r, p + delta)
            else:
                reader, offset = sections_reader, payload_offset
            if flags & 0x20000:
                if is_datapoint:
                    sampled = decode_datapoint_section(
                        reader.data,
                        offset,
                        bones,
                        sample_count,
                        rest_pose=rest_pose,
                        additive=bool(flags & 4),
                        datapoint_profile=datapoint_profile,
                    )
                    sampled_chunks.append((lengths[s], sampled))
                elif stall:
                    sampled_chunks.append(
                        (
                            lengths[s],
                            decode_rle_section(
                                reader.data, offset, bones, sample_count, rest_pose=rest_pose, additive=bool(flags & 4)
                            ),
                        )
                    )
                else:
                    anim.sections.append(_section_bytes(reader, offset, bones, sample_count))
            else:
                if not latest and r.i32(p + 16):
                    raise AnimationError("bone data pointer on compact animation without valid flag")
                anim.sections.append(bytes(((bones + 3) // 2) & ~1))
        if is_datapoint:
            combined = _combine_sampled_chunks(sampled_chunks, frames, rest_pose, bool(flags & 4))
            if datapoint_basis != 'preserve' and not flags & 4:
                from .datapoint_basis import apply_datapoint_basis

                base_pos, base_q, _ = _rest_bone(rest_pose, 0, required=True)
                root = combined.setdefault(0, {})
                root.setdefault('position', [(0.0, 0.0, 0.0)] * frames)
                root.setdefault('rotation', [_quaternion_euler(base_q)] * frames)
                combined, basis_report = apply_datapoint_basis(
                    combined, profile=datapoint_basis, positions='target-relative', rest_positions=[base_pos]
                )
            else:
                basis_report = {
                    'profile': datapoint_basis,
                    'applied': False,
                    'additive': bool(flags & 4),
                    'bone_index': None,
                }
            if conversion_report is not None:
                conversion_report.setdefault('datapoint_basis', []).append(dict(basis_report, animation=anim.name))
            _sampled_sections(anim, bones, combined, conversion_report, compression_error=compression_error)
            if conversion_report is not None:
                conversion_report['sampled_datapoints'][-1].update(
                    {'source_section_frames': interval, 'source_stall_frames': stall}
                )
                conversion_report['sampled_datapoints'][-1].update(
                    {
                        'datapoint_profile': datapoint_profile,
                        'datapoint_tail': datapoint_tail,
                        'source_physical_section_frames': physical_frames,
                        'padding_frames_excluded': sum(physical_frames) - frames,
                    }
                )
        elif stall:
            if not flags & 0x20000:
                raise AnimationError('stall sections on animation without valid samples')
            combined = _combine_sampled_chunks(sampled_chunks, frames, rest_pose, bool(flags & 4))
            _sampled_sections(
                anim,
                bones,
                combined,
                conversion_report,
                codec='RLE stall sections',
                compression_error=compression_error,
            )
            if conversion_report is not None:
                conversion_report['sampled_resections'][-1].update(
                    {'source_stall_frames': stall, 'source_section_frames': interval}
                )
        unique[p] = len(seq.animations)
        seq.blends.append(unique[p])
        seq.animations.append(anim)
    return seq


def parse_rseq(
    data,
    bone_count,
    *,
    external=None,
    input_season=3,
    animation_data=None,
    rest_pose=None,
    datapoint_mode='reject',
    conversion_report=None,
    base=0,
    section_mode='preserve',
    datapoint_profile='converter',
    datapoint_tail='reject',
    datapoint_movement='dense',
    datapoint_basis='preserve',
    compression_error=None,
):
    """Parse admitted ordinary encoded subsets of S3 and season7–28 profiles.

    Compact27–28 inputs require caller-supplied ASQD bytes indexed by asset
    GUID. Unsupported codecs, stall sections and nonzero unknown metadata are
    rejected rather than flattened or guessed; see ANIMATION_FORMATS.md.
    """
    validate_codec_controls(datapoint_basis, compression_error)
    if datapoint_mode not in ('reject', 'sampled'):
        raise AnimationError("datapoint_mode must be reject or sampled")
    if datapoint_basis not in ('preserve', 'legacy-root-z-minus90'):
        raise AnimationError('invalid explicit datapoint basis profile')
    if section_mode not in ('preserve', 'sampled'):
        raise AnimationError('section_mode must be preserve or sampled')
    if (
        datapoint_profile not in ('converter', 'template')
        or datapoint_tail not in ('reject', 'logical', 'padded')
        or datapoint_movement not in ('dense', 'sparse-hold')
    ):
        raise AnimationError('invalid explicit datapoint encoding profile/tail/movement mode')
    if input_season in range(15, 29):
        if base:
            raise AnimationError("embedded compact sequence profile is not admitted")
        return _parse_compact_rseq(
            data,
            _count(bone_count),
            input_season,
            external,
            animation_data,
            rest_pose,
            datapoint_mode,
            conversion_report,
            section_mode,
            datapoint_profile,
            datapoint_tail,
            datapoint_movement,
            datapoint_basis,
            compression_error,
        )
    if input_season not in (3, *range(7, 15)):
        raise AnimationError(f"unsupported RSEQ input season {input_season}")
    later = input_season != 3
    bones = _count(bone_count)
    r = Reader(data)
    r.slice(base, 208)
    seq = _metadata(r, base, bones, 7)
    n = blend_grid_size(data, base)
    refs = r.unpack("<" + "i" * n, base + r.i32(base + 60)) if n else ()
    if not r.i32(base + 56) and all(not ref or not r.i32(base + ref + 16) for ref in refs):
        refs = ()  # a sequence without an animation: its descriptor has 0 frames
    unique = {}
    auxiliary_resources = [0, 0]
    for relative in refs:
        p = base + relative
        if p in unique:
            seq.blends.append(unique[p])
            continue
        r.slice(p, 72 if input_season in (7, 8) else 64 if later else 52)
        frames = _count(r.i32(p + 16))
        stall = r.i32(p + 48) if later else 0
        if stall and section_mode != 'sampled':
            raise AnimationError("unsupported nonzero RSEQ stall section")
        if later and (r.i32(p + 56) or r.i32(p + 60) or (input_season in (7, 8) and r.u64(p + 64))):
            raise AnimationError("unsupported nonzero RSEQ descriptor extension")
        interval = _count(r.i32(p + (52 if later else 48)))
        if stall and (stall < 0 or stall >= frames or not interval):
            raise AnimationError('invalid RSEQ stall section interval')
        fps = r.f32(p + 8)
        if frames < 1 or not math.isfinite(fps) or fps <= 0:
            raise AnimationError("invalid animation duration")
        anim = Animation(_name(r, p, 4), fps, r.i32(p + 12), frames, [], interval)
        _charge_auxiliary_resources(auxiliary_resources, frames, _count(r.i32(p + 36), r), bool(r.i32(p + 28)))
        if r.i32(p + 20):
            anim.legacy_movements = _movement_records(r, p + r.i32(p + 24), r.i32(p + 20), frames)
        if r.i32(p + 28):
            q = p + r.i32(p + 28)
            anim.movement = (r.unpack("<4f", q), _aux_sections(r, q, q + 20, r.i32(q + 16), 4, frames))
        for i in range(_count(r.i32(p + 36), r)):
            q = p + r.i32(p + 40) + 136 * i
            r.slice(q, 136)
            metadata = [
                (0, "5i", r.unpack("<5i", q)),
                (20, "10f", r.unpack("<10f", q + 20)),
                (92, "i", (r.i32(q + 92),)),
                (100, "7f", r.unpack("<7f", q + 100)),
                (132, "f", (r.f32(q + 132),)),
            ]
            error_data = None
            if r.i32(q + 96):
                error_data = _read_raw_ik_errors(
                    r, q + r.i32(q + 96), frames, r.i32(q + 92), r.f32(q + 100), r.f32(q + 112)
                )
            if r.i32(q + 84):
                aux_count, first_section = _ik_aux_shape(frames, r.i32(q + 92), r.unpack('<4f', q + 100))
                if first_section and input_season != 3:
                    raise AnimationError('signed IK table is verified only for Season 3')
                compressed = (
                    r.unpack("<6f", q + 60),
                    _aux_sections(r, q, q + r.i32(q + 88), r.i32(q + 84), 6, aux_count, first_section=first_section),
                )
                error_data = MixedIKErrors(error_data, compressed) if error_data is not None else compressed
            elif r.i32(q + 88):
                # Existing writers may leave an unused pointer with zero interval.
                pass
            anim.ik_rules.append((metadata, _name(r, q, 128), error_data))
        if not anim.flags & 0x20000:
            # Native ALLZEROS descriptors may intentionally point at the next
            # descriptor instead of owning a bone block. The valid bit is the
            # authority; reading that pointer as BFA would invent tracks.
            anim.section_frames = 0
            anim.sections = [bytes(((bones + 3) // 2) & ~1)]
            unique[p] = len(seq.animations)
            seq.blends.append(unique[p])
            seq.animations.append(anim)
            continue
        if stall:
            remaining = frames - 1 - stall
            lengths = [stall] + [interval] * (remaining // interval) + [remaining % interval, 1]
        else:
            lengths = ([interval] * ((frames - 1) // interval) + [(frames - 1) % interval, 1]) if interval else [frames]
        count = len(lengths)
        _count(count, r)
        if frames * bones > 16000000:
            raise AnimationError("animation sample budget exceeded")
        if interval and not r.i32(p + 44):
            raise AnimationError("missing animation section table")
        chunks = []
        for s in range(count):
            section_frames = lengths[s] + (s != count - 1) if interval else frames
            table_entry = p + r.i32(p + 44) + s * (8 if later else 4)
            delta = r.i32(table_entry) if interval else r.i32(p + 32)
            is_external = bool(r.i32(table_entry + 4)) if later and interval else delta < 0
            if is_external:
                if external is None:
                    raise AnimationError("external sequence data required")
                reader, section_offset = _related_payload_reader(external, r), delta if later else -1 - delta
            else:
                reader, section_offset = r, p + delta
            if stall:
                chunks.append(
                    (
                        lengths[s],
                        decode_rle_section(
                            reader.data,
                            section_offset,
                            bones,
                            section_frames,
                            rest_pose=rest_pose,
                            additive=bool(anim.flags & 4),
                        ),
                    )
                )
            else:
                anim.sections.append(_section_bytes(reader, section_offset, bones, section_frames))
        if stall:
            combined = _combine_sampled_chunks(chunks, frames, rest_pose, bool(anim.flags & 4))
            _sampled_sections(
                anim,
                bones,
                combined,
                conversion_report,
                codec='RLE stall sections',
                compression_error=compression_error,
            )
            if conversion_report is not None:
                conversion_report['sampled_resections'][-1].update(
                    {'source_stall_frames': stall, 'source_section_frames': interval}
                )
        unique[p] = len(seq.animations)
        seq.blends.append(unique[p])
        seq.animations.append(anim)
    return seq


def convert_rseq(
    data,
    bone_count,
    *,
    input_season=3,
    external=None,
    animation_data=None,
    rest_pose=None,
    datapoint_mode='reject',
    conversion_report=None,
    output_season=3,
    section_mode='preserve',
    datapoint_profile='converter',
    datapoint_tail='reject',
    datapoint_movement='dense',
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
):
    _validate_event_policy(event_policy, conversion_report)
    seq = parse_rseq(
        data,
        bone_count,
        input_season=input_season,
        external=external,
        animation_data=animation_data,
        rest_pose=rest_pose,
        datapoint_mode=datapoint_mode,
        conversion_report=conversion_report,
        section_mode=section_mode,
        datapoint_profile=datapoint_profile,
        datapoint_tail=datapoint_tail,
        datapoint_movement=datapoint_movement,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
    )
    apply_event_policy(seq, event_policy=event_policy, conversion_report=conversion_report)
    return write_rseq(seq, output_season=output_season)


def embedded_sequence_names(data, *, source_profile):
    if source_profile not in ('apex8', 'apex10'):
        raise AnimationError("embedded studio54 bank requires explicit apex8/apex10 profile")
    r = Reader(data)
    r.slice(0, 548)
    if r.slice(0, 4) != b'IDST' or r.i32(4) != 54:
        raise AnimationError("embedded sequence bank requires studio54 model")
    count, table = r.unpack('<ii', 192)
    _count(count, r)
    r.slice(table, count * 208)
    return [_name(r, table + i * 208, 4) for i in range(count)]


def convert_embedded_model_sequences(
    data,
    *,
    source_profile,
    external=None,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
    conversion_report=None,
):
    validate_codec_controls(datapoint_basis, compression_error)
    if conversion_report is not None:
        conversion_report['codec_controls'] = {
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'scope': 'DP and parser-sampled resection output only; Source translated and opaque imported RLE remain unchanged',
        }
    """Detach explicit S3 studio54 per-sequence banks using original bases."""
    _validate_event_policy(event_policy, conversion_report)
    names = embedded_sequence_names(data, source_profile=source_profile)
    r = Reader(data)
    bones = _count(r.i32(160), r)
    if r.i32(184):
        raise AnimationError("unsupported studio54 global animation descriptor bank")
    table = r.i32(196)
    result = {}
    for i, name in enumerate(names):
        key = name + '.rseq'
        if key in result:
            raise AnimationError("duplicate embedded sequence identity")
        seq = parse_rseq(
            data,
            bones,
            base=table + i * 208,
            external=external,
            datapoint_basis=datapoint_basis,
            compression_error=compression_error,
            conversion_report=conversion_report,
        )
        apply_event_policy(seq, event_policy=event_policy, conversion_report=conversion_report)
        result[key] = write_rseq(seq)
    return result


@rut_job_log.tracked('animation', name=lambda seq, **k: seq.name, note=lambda r, *a, **k: f'{len(r)} bytes')
def blend_grid_size(data, base=0):
    """Entries in the blend grid of a sequence. Models store 0 as the count of their bind pose sequence, the
    game reads the grid by its width and height."""
    r = Reader(data)
    count, grid = r.unpack('<2i', base + 56)
    if not count and grid:
        count = _count(r.i32(base + 68)) * _count(r.i32(base + 72))
    return _count(count, r)


def write_rseq(seq, *, output_season=3, maximum_bytes=OUTPUT_BUDGET_MAX):
    """Allocate independently sized records, then resolve all relative references."""
    maximum_bytes = _output_budget(maximum_bytes)
    if output_season == 21:
        return _write_compact21(seq, maximum_bytes=maximum_bytes)
    if output_season != 3:
        raise AnimationError(f"unsupported RSEQ output season {output_season}")
    if maximum_bytes < 208:
        raise AnimationError('animation output resource budget is smaller than its header')
    out = bytearray(208)
    strings = []

    def pack(fmt, p, *values):
        struct.pack_into("<" + fmt, out, p, *values)

    def append(data, align=4):
        padding = (-len(out)) % align
        if padding + len(data) > maximum_bytes - len(out):
            raise AnimationError('animation output resource budget exceeded')
        out.extend(b"\0" * padding)
        p = len(out)
        out.extend(data)
        return p

    def string(base, field, value):
        if "\0" in value:
            raise AnimationError("embedded NUL in name")
        strings.append((base, field, value.encode("utf-8") + b"\0"))

    def auxiliary(base, interval, axes):
        if isinstance(axes, EncodedAux):
            table = append(bytes(len(axes.sections) * 4))
            written = {}
            for s, payload in enumerate(axes.sections):
                if payload not in written:
                    written[payload] = append(payload) - base
                pack("i", table + s * 4, written[payload])
            return table - axes.first_section * 4
        frames = len(axes[0])
        count = (frames - 1) // interval + 1
        table = append(bytes(count * 4))
        for s in range(count):
            start = s * interval
            end = min(frames, start + interval + 1)
            payload = bytearray(len(axes) * 2)
            for axis, values in enumerate(axes):
                struct.pack_into("<h", payload, axis * 2, len(payload))
                payload.extend(encode_channel(values[start:end]))
            pack("i", table + s * 4, append(payload) - base)
        return table

    string(0, 4, seq.name)
    string(0, 8, seq.activity_name)
    for o, value in seq.scalars.items():
        if o not in _SCALARS:
            raise AnimationError(f"unsupported scalar offset {o}")
        pack("f" if o in _FLOATS else "i", o, value)
    if seq.weights:
        pack("i", 156, append(struct.pack("<" + "f" * len(seq.weights), *seq.weights)))
        # The weight list has no count. Respawn's modifier table always follows it, also when it is empty, so the
        # distance between the 2 tells how many bones the sequence has.
        pack("i", 184, len(out))
    modifiers = append(bytes(8 * len(seq.modifiers)))
    if seq.modifiers:
        pack("ii", 184, modifiers, len(seq.modifiers))
    for i, record in enumerate(seq.modifiers or ()):
        string(modifiers + i * 8, 0, record[0])
        pack("B", modifiers + i * 8 + 4, record[1])
    if seq.pose_keys:
        pack("i", 160, append(struct.pack("<" + "f" * len(seq.pose_keys), *seq.pose_keys)))
    if seq.keyvalues:
        pack("ii", 172, append(seq.keyvalues), len(seq.keyvalues))
    if seq.weight_fixups:
        try:
            fixups = validate_weight_fixups(seq.weight_fixups, len(seq.weights) if seq.weights else None)
        except ValueError as error:
            raise AnimationError(str(error)) from error
        pack("ii", 200, append(b"".join(fixups)), len(fixups))
    if seq.ik_locks:
        records = [_validate_ik_lock(record) for record in seq.ik_locks]
        pack('ii', 164, len(records), append(b''.join(struct.pack('<iffi', *record) for record in records)))
    for count_off, offset_off, records, size in [
        (24, 28, seq.events, 272),
        (148, 152, seq.layers, 32),
    ]:
        if not records:
            continue
        p = append(bytes(size * len(records)))
        pack("i", count_off, len(records))
        pack("i", offset_off, p)
        for i, record in enumerate(records):
            q = p + size * i
            if size == 272:
                if len(record.options) > 255 or b"\0" in record.options:
                    raise AnimationError("event options exceed fixed field or contain NUL")
                pack("fii", q, record.cycle, record.event, record.type)
                out[q + 12 : q + 12 + len(record.options)] = record.options
                string(q, 268, record.name)
            else:
                pack(
                    "Qii4f",
                    q,
                    record.guid,
                    record.pose,
                    record.flags,
                    record.start,
                    record.peak,
                    record.tail,
                    record.end,
                )
    grid = seq.scalars.get(68, 0) * seq.scalars.get(72, 0)
    blend_table = append(bytes(4 * (len(seq.blends) or grid)))
    pack("ii", 56, len(seq.blends), blend_table)
    if not seq.blends and grid:
        # The game reads the grid by its width and height, so it needs a descriptor with 0 frames there.
        pack(f"{grid}i", blend_table, *[append(bytes(52))] * grid)
    positions = []
    for anim in seq.animations:
        if anim.frames < 1 or anim.fps <= 0 or not math.isfinite(anim.fps):
            raise AnimationError("invalid animation duration")
        expected = (anim.frames - 1) // anim.section_frames + 2 if anim.section_frames else 1
        if len(anim.sections) != expected:
            raise AnimationError("section count disagrees with animation duration")
        p = append(bytes(52))
        positions.append(p)
        string(p, 4, anim.name)
        pack("fii", p + 8, anim.fps, anim.flags, anim.frames)
        pack("i", p + 48, anim.section_frames)
        section_table = append(bytes(4 * expected)) if anim.section_frames else None
        if section_table is not None:
            pack("i", p + 44, section_table - p)
        for i, section in enumerate(anim.sections):
            start = append(section)
            if i == 0:
                pack("i", p + 32, start - p)
            if section_table is not None:
                pack("i", section_table + i * 4, start - p)
        if anim.legacy_movements:
            q = append(b"".join(struct.pack("<ii9f", *record) for record in anim.legacy_movements))
            pack("ii", p + 20, len(anim.legacy_movements), q - p)
        if anim.movement:
            scales, axes = anim.movement
            aux_interval = axes.interval if isinstance(axes, EncodedAux) else 128
            q = append(struct.pack("<4fi", *scales, aux_interval))
            pack("i", p + 28, q - p)
            auxiliary(q, aux_interval, axes)
        if anim.ik_rules:
            q = append(bytes(136 * len(anim.ik_rules)))
            pack("ii", p + 36, len(anim.ik_rules), q - p)
            pack("i", 144, max(len(anim.ik_rules), struct.unpack_from("<i", out, 144)[0]))
            for i, rule in enumerate(anim.ik_rules):
                t = q + i * 136
                # Record stores nonpointer metadata at its verified target offsets.
                for offset, fmt, values in rule[0]:
                    pack(fmt, t + offset, *values)
                string(t, 128, rule[1])
                raw_errors, compressed_errors = _ik_error_components(rule[2])
                if raw_errors is not None:
                    count = _check_raw_ik_window(
                        anim.frames,
                        struct.unpack_from('<i', out, t + 92)[0],
                        struct.unpack_from('<f', out, t + 100)[0],
                        struct.unpack_from('<f', out, t + 112)[0],
                    )
                    if raw_errors.frames != count:
                        raise AnimationError('uncompressed IK sample count differs from its influence window')
                    payload = _validate_raw_ik_payload(raw_errors.data, count)
                    pack('i', t + 96, append(payload) - t)
                if compressed_errors is not None:
                    count, first_section = _ik_aux_shape(
                        anim.frames, struct.unpack_from('<i', out, t + 92)[0], struct.unpack_from('<4f', out, t + 100)
                    )
                    if first_section and output_season != 3:
                        raise AnimationError('signed IK table is verified only for Season 3')
                    scales, axes = _validate_compressed_ik_errors(compressed_errors, count, first_section)
                    aux_interval = axes.interval if isinstance(axes, EncodedAux) else 128
                    pack("6fi", t + 60, *scales, aux_interval)
                    table = auxiliary(t, aux_interval, axes)
                    pack("i", t + 88, table - t)
    for i, index in enumerate(seq.blends):
        if not 0 <= index < len(positions):
            raise AnimationError("blend references absent animation")
        pack("i", blend_table + i * 4, positions[index])
    for base, offset, value in strings:
        pack("i", base + offset, append(value, 1) - base)
    return bytes(out)


def _write_compact21(seq, *, maximum_bytes=OUTPUT_BUDGET_MAX):
    """Write the declared experimental season21 v11 ordinary-RLE profile."""
    absent = (100, 120, 124, 128, 132, 136, 140)
    if any(seq.scalars.get(offset, 0) for offset in absent) or seq.keyvalues:
        raise AnimationError("sequence metadata has no season21 representation")
    if maximum_bytes < 112:
        raise AnimationError('animation output resource budget is smaller than its header')
    out = bytearray(112)
    strings = []

    def pack(fmt, offset, *values):
        try:
            struct.pack_into('<' + fmt, out, offset, *values)
        except (struct.error, OverflowError) as error:
            raise AnimationError('value outside season21 field range') from error

    def append(payload, *, base=0, encoded=False):
        padding = (-len(out)) % 4
        if encoded and len(out) + padding - base > 65534:
            padding += (-(len(out) + padding - base)) % 32
        if padding + len(payload) > maximum_bytes - len(out):
            raise AnimationError('animation output resource budget exceeded')
        out.extend(bytes(padding))
        p = len(out)
        out.extend(payload)
        return p

    def reference(base, target):
        delta = target - base
        if 0 <= delta <= 65534 and not delta % 2:
            return delta
        if 0 <= delta <= 1048544 and not delta % 32:
            return delta // 16 + 1
        raise AnimationError('relative reference exceeds season21 encoding range')

    def string(base, field, value):
        value = value.encode('utf-8') if isinstance(value, str) else value
        if b'\0' in value:
            raise AnimationError('embedded NUL in season21 string')
        strings.append((base, field, value + b'\0'))

    def auxiliary(base, axes):
        if isinstance(axes, EncodedAux):
            if axes.first_section:
                raise AnimationError('compact signed IK tables require separate native proof')
            interval, sections = axes.interval, axes.sections
        else:
            interval = 128
            frames = len(axes[0])
            sections = []
            for start in range(0, frames, interval):
                end = min(frames, start + interval + 1)
                block = bytearray(2 * len(axes))
                for i, axis in enumerate(axes):
                    struct.pack_into('<h', block, 2 * i, len(block))
                    block.extend(encode_channel(axis[start:end]))
                sections.append(bytes(block))
        table = append(bytes(2 * len(sections)), base=base, encoded=True)
        for i, section in enumerate(sections):
            target = append(section, base=base, encoded=True)
            pack('H', table + 2 * i, reference(base, target))
        return interval, table

    string(0, 0, seq.name)
    string(0, 2, seq.activity_name)
    activity = seq.scalars.get(16, 0)
    pack('iHH', 4, seq.scalars.get(12, 0), 65535 if activity == -1 else activity, seq.scalars.get(20, 0))
    pack('6f', 16, *(seq.scalars.get(p, 0.0) for p in range(32, 56, 4)))
    pack('hh', 44, seq.scalars.get(76, -1), seq.scalars.get(80, -1))
    pack('6f', 48, *(seq.scalars.get(p, 0.0) for p in (84, 88, 92, 96, 104, 108)))
    pack('HH', 72, seq.scalars.get(112, 0), seq.scalars.get(116, 0))
    pack('BB', 84, seq.scalars.get(68, 1), seq.scalars.get(72, 1))
    pack('H', 94, seq.scalars.get(180, 0))
    pack('ii', 100, seq.scalars.get(192, 0), seq.scalars.get(196, 0))
    if seq.weights:
        p = append(struct.pack('<' + 'f' * len(seq.weights), *seq.weights), encoded=True)
        pack('H', 82, reference(0, p))
    if seq.pose_keys:
        p = append(struct.pack('<' + 'f' * len(seq.pose_keys), *seq.pose_keys), encoded=True)
        pack('H', 86, reference(0, p))
    if seq.weight_fixups:
        try:
            fixups = validate_weight_fixups(
                seq.weight_fixups,
                len(seq.weights) if seq.weights else None,
                maximum_count=rseq_field_max('compact_weight_fixup_count'),
            )
        except ValueError as error:
            raise AnimationError(str(error)) from error
        p = append(b"".join(fixups), encoded=True)
        pack("HH", 108, reference(0, p), len(fixups))
    if seq.ik_locks:
        p = append(bytes(12 * len(seq.ik_locks)), encoded=True)
        pack('HH', 88, len(seq.ik_locks), reference(0, p))
        for i, record in enumerate(seq.ik_locks):
            chain, position, rotation, flags = _validate_ik_lock(record)
            pack('HHff', p + i * 12, chain, flags, position, rotation)
    for count_field, offset_field, records, width in [
        (12, 14, seq.events, 20),
        (78, 80, seq.layers, 32),
        (98, 96, seq.modifiers, 4),
    ]:
        if not records:
            continue
        p = append(bytes(len(records) * width), encoded=True)
        pack('H', count_field, len(records))
        pack('H', offset_field, reference(0, p))
        for i, record in enumerate(records):
            q = p + i * width
            if width == 20:
                pack('fii', q, record.cycle, record.event, record.type)
                string(q, 16, record.options)
                string(q, 18, record.name)
            elif width == 32:
                if not record.guid:
                    raise AnimationError('season21 layer requires a resolved GUID')
                pack(
                    'Qii4f',
                    q,
                    record.guid,
                    record.pose,
                    record.flags,
                    record.start,
                    record.peak,
                    record.tail,
                    record.end,
                )
            else:
                string(q, 0, record[0])
                pack('B', q + 2, record[1])
    table = append(bytes(2 * len(seq.blends)), encoded=True)
    if seq.blends and seq.scalars.get(68, 1) * seq.scalars.get(72, 1) != len(seq.blends):
        raise AnimationError('season21 blend grid disagrees with blend count')
    pack('HH', 40, len(seq.blends), reference(0, table))
    descriptors = []
    maximum_rules = seq.scalars.get(144, 0)
    for anim in seq.animations:
        if anim.legacy_movements:
            raise AnimationError('legacy movement tables have no season21 descriptor field')
        if anim.flags & 0x200000:
            raise AnimationError('season21 writer requires decoded ordinary RLE samples')
        expected = (anim.frames - 1) // anim.section_frames + 2 if anim.section_frames else 1
        if anim.frames < 1 or anim.fps <= 0 or not math.isfinite(anim.fps) or len(anim.sections) != expected:
            raise AnimationError('invalid season21 animation sections/duration')
        p = append(bytes(40), encoded=True)
        descriptors.append(p)
        string(p, 12, anim.name)
        pack('fii', p, anim.fps, anim.flags, anim.frames)
        pack('H', p + 38, anim.section_frames)
        section_table = append(bytes(expected * 4), base=p, encoded=True) if anim.section_frames else None
        if section_table is not None:
            pack('H', p + 34, reference(p, section_table))
        for i, section in enumerate(anim.sections):
            target = append(section)
            if not i:
                pack('i', p + 16, target - p)
            if section_table is not None:
                pack('i', section_table + i * 4, target - p)
        if anim.movement:
            scales, axes = anim.movement
            q = append(struct.pack('<4fi', *scales, 0), base=p, encoded=True)
            pack('H', p + 14, reference(p, q))
            interval, _ = auxiliary(q, axes)
            pack('i', q + 16, interval)
        if anim.ik_rules:
            q = append(bytes(112 * len(anim.ik_rules)), base=p, encoded=True)
            pack('HH', p + 20, len(anim.ik_rules), reference(p, q))
            maximum_rules = max(maximum_rules, len(anim.ik_rules))
            for i, rule in enumerate(anim.ik_rules):
                target = q + i * 112
                source = bytearray(136)
                for field, fmt, values in rule[0]:
                    struct.pack_into('<' + fmt, source, field, *values)
                get = lambda fmt, offset: struct.unpack_from('<' + fmt, source, offset)
                _, typ, chain, bone, slot = get('5i', 0)
                pack('hhbb', target, chain, bone, typ, slot)
                pack('h', target + 34, *get('i', 92))
                pack('7f', target + 40, *get('7f', 100))
                pack('4f', target + 68, *get('f', 20), *get('f', 132), *get('f', 24), *get('f', 28))
                pack('7f', target + 84, *get('7f', 32))
                string(target, 38, rule[1])
                raw_errors, compressed_errors = _ik_error_components(rule[2])
                if raw_errors is not None:
                    count = _check_raw_ik_window(anim.frames, *get('i', 92), *get('f', 100), *get('f', 112))
                    if raw_errors.frames != count:
                        raise AnimationError('uncompressed IK sample count differs from its influence window')
                    payload = _validate_raw_ik_payload(raw_errors.data, count)
                    pack('H', target + 36, reference(target, append(payload, base=target, encoded=True)))
                if compressed_errors is not None:
                    count = _compressed_ik_sample_count(anim.frames, *get('i', 92), *get('f', 100), *get('f', 112))
                    scales, axes = _validate_compressed_ik_errors(compressed_errors, count)
                    pack('6f', target + 8, *scales)
                    interval, aux_table = auxiliary(target, axes)
                    pack('H', target + 6, interval)
                    pack('H', target + 32, reference(target, aux_table))
    pack('H', 76, maximum_rules)
    for i, index in enumerate(seq.blends):
        if not 0 <= index < len(descriptors):
            raise AnimationError('season21 blend references missing animation')
        pack('H', table + 2 * i, reference(0, descriptors[index]))
    for base, field, value in strings:
        target = append(value, base=base, encoded=True)
        pack('H', base + field, reference(base, target))
    return bytes(out)


def source_rle_values(data, offset, frames):
    """Decode legacy explicit/repeated signed samples with bounded progress."""
    r = Reader(data)
    result = []
    while len(result) < _count(frames):
        valid, total = r.unpack("<BB", offset)
        if not total or not valid or valid > total:
            raise AnimationError("invalid legacy sample run")
        samples = r.unpack("<" + "h" * valid, offset + 2)
        result.extend(samples)
        result.extend([samples[-1]] * (total - valid))
        offset += 2 + 2 * valid
    return result[:frames]


def decode_source_hierarchy_payload(data, record, frames):
    """Decode the official Valve record-relative six-axis compressed payload.

    Only integer frames starting at iStart0 are admitted here. No ramp, runtime
    layer evaluation or Respawn-specific behavior is inferred by this reader.
    """
    if record.first_frame != 0:
        raise AnimationError('hierarchy payload requires iStart0 and a local compressed record')
    return _decode_source_hierarchy_stream(data, record, frames)


def _decode_source_hierarchy_stream(data, record, frames):
    if record.local_data_offset is None:
        raise AnimationError('hierarchy payload requires a local compressed record')
    _count(frames)
    if frames < 1:
        raise AnimationError('hierarchy payload has no frames')
    r = Reader(data)
    p = record.local_data_offset
    scales = r.unpack('<6f', p)
    offsets = r.unpack('<6h', p + 24)
    if not all(math.isfinite(v) for v in scales):
        raise AnimationError('nonfinite hierarchy payload scale')
    axes = []
    for scale, offset in zip(scales, offsets):
        if offset > 0 and offset < 36:
            raise AnimationError('hierarchy channel overlaps compressed payload header')
        integers = source_rle_values(data, p + offset, frames) if offset > 0 else [0] * frames
        axes.append([value * scale for value in integers])
    return {'position': list(zip(*axes[:3])), 'rotation': list(zip(*axes[3:])), 'scales': scales, 'offsets': offsets}


def _hierarchy_influence(timing, frame, frames):
    """Return no-op outside a verified nonwrapping Valve2013 window."""
    start, peak, tail, end = timing
    if tail - peak >= 1:
        return 1.0
    if frames < 2 or not 0 <= start <= peak <= tail <= end <= 1:
        raise AnimationError('hierarchy ramp profile requires ordered nonwrapping timing and multiple frames')
    cycle = frame / (frames - 1)
    if not start <= cycle < end:
        return None
    phase = min(
        1.0, (cycle - start) / (peak - start) if cycle < peak else (end - cycle) / (end - tail) if cycle > tail else 1.0
    )
    return phase * phase * (3 - 2 * phase)


def _hierarchy_slerp(first, last, weight):
    dot = sum(a * b for a, b in zip(first, last))
    if dot < 0:
        last = tuple(-value for value in last)
        dot = -dot
    if dot > 1 - 1e-10:
        values = tuple(a + (b - a) * weight for a, b in zip(first, last))
    else:
        angle = math.acos(min(1.0, dot))
        divisor = math.sin(angle)
        a, b = math.sin((1 - weight) * angle) / divisor, math.sin(weight * angle) / divisor
        values = tuple(a * x + b * y for x, y in zip(first, last))
    norm = math.sqrt(sum(value * value for value in values))
    return tuple(value / norm for value in values)


def _bake_source_full_weight_hierarchy(
    data,
    version,
    bone_table,
    bones,
    seq,
    anim,
    records,
    report,
    position_tolerance,
    angular_tolerance,
    base_samples=None,
    *,
    ramp=False,
):
    if anim.frames * bones > 250000:
        raise AnimationError('hierarchy sampled world-pose budget exceeded')
    if not records or len(records) > bones or len(seq.blends) != 0 or len(seq.animations) != 0:
        raise AnimationError('hierarchy profile requires bounded rules and one sequence animation')
    for record in records:
        if any(struct.unpack_from('<4i', record.record_bytes, 32)):
            raise AnimationError('hierarchy full-weight profile requires empty reserved fields')
        if record.timing[2] - record.timing[1] < 1:
            if not ramp:
                raise AnimationError('hierarchy ramp semantics are outside the full-weight profile')
            _hierarchy_influence(record.timing, 0, anim.frames)
    if (
        anim.flags & 4
        or seq.layers
        or seq.ik_locks
        or seq.scalars.get(144, 0)
        or anim.ik_rules
        or anim.movement
        or anim.legacy_movements
        or any(weight != 1 for weight in seq.weights)
    ):
        raise AnimationError(
            'hierarchy full-weight profile requires unlayered nonadditive rigid clip without IK/movement'
        )
    r = Reader(data)
    if r.i32(studio('bonecontroller_count', version)):
        raise AnimationError('hierarchy full-weight profile does not evaluate bone controllers')
    if r.i32(studio('ikautoplaylock_pair', version)):
        raise AnimationError('hierarchy full-weight profile does not evaluate autoplay IK locks')
    stride = studio('bone_stride', version)
    rest, parents = [], []
    for bone in range(bones):
        p = bone_table + stride * bone
        if r.i32(p + studio('bone_proctype', version)) or r.i32(p + studio('bone_flags', version)) & 4:
            raise AnimationError('hierarchy full-weight profile does not evaluate procedural bones')
        rest.append(
            {
                'position': r.unpack('<3f', p + 32),
                'quaternion': r.unpack('<4f', p + 44),
                'scale': r.unpack('<3f', p + studio('bone_scale', version)) if version in (52, 53) else (1.0, 1.0, 1.0),
            }
        )
        parents.append(r.i32(p + 4))
    for bone in range(bones):
        if _rest_bone(rest, bone, required=True)[2] != (1.0, 1.0, 1.0):
            raise AnimationError('hierarchy full-weight profile requires unit rest scales')
    # Source channel floats are captured before ordinary S3 requantization.
    # Static unaffected blocks may be retained verbatim; animated bases need
    # explicit resection and are checked against the original sampled worlds.
    base_section = anim.sections[0]
    sr = Reader(base_section)
    flag_size = ((bones + 3) // 2) & ~1
    flag_bytes, cursor = sr.slice(0, flag_size), flag_size
    # Multiple sections require re-encoding the whole sampled base; retaining
    # first-section blocks would repeat their motion after the boundary.
    animated_base = bool(anim.section_frames or len(anim.sections) > 1)
    for bone in range(bones):
        if (flag_bytes[bone // 2] >> (4 * (bone % 2))) & 15:
            word = sr.u16(cursor)
            animated_base |= bool(word & 0xE000)
            cursor += word & 8191
    base_tracks = (
        base_samples
        if base_samples is not None
        else decode_rle_section(base_section, 0, bones, anim.frames, rest_pose=rest)
    )

    def local_samples(index):
        local = []
        for bone in range(bones):
            position, quaternion, scale = _rest_bone(rest, bone, required=True)
            channels = base_tracks.get(bone, {})
            if 'position' in channels:
                position = tuple(a + b for a, b in zip(position, channels['position'][index]))
            if 'rotation' in channels:
                quaternion = _quaternion_from_euler(channels['rotation'][index])
            if 'scale' in channels and channels['scale'][index] != (0.0, 0.0, 0.0):
                raise AnimationError('hierarchy full-weight profile requires unit base scales')
            local.append((position, quaternion))
        return local

    def rotate(q, v):
        inverse = tuple(-x for x in q[:3]) + (q[3],)
        return _quaternion_product(_quaternion_product(q, tuple(v) + (0.0,)), inverse)[:3]

    def compose(a, b):
        return tuple(x + y for x, y in zip(a[0], rotate(a[1], b[0]))), _quaternion_product(a[1], b[1])

    def inverse(pose):
        q = tuple(-x for x in pose[1][:3]) + (pose[1][3],)
        return rotate(q, tuple(-x for x in pose[0])), q

    def worlds(locals):
        output = [None] * bones
        for first in range(bones):
            bone, path = first, []
            while bone != -1 and output[bone] is None:
                path.append(bone)
                bone = parents[bone]
            for bone in reversed(path):
                output[bone] = locals[bone] if parents[bone] == -1 else compose(output[parents[bone]], locals[bone])
        return output

    children = [[] for _ in range(bones)]
    for bone, parent in enumerate(parents):
        if parent != -1:
            children[parent].append(bone)
    all_affected, subtrees = set(), []
    for record in records:
        affected, pending = set(), [record.bone]
        while pending:
            bone = pending.pop()
            if bone in all_affected:
                raise AnimationError('hierarchy full-weight rules require disjoint affected subtrees')
            affected.add(bone)
            pending.extend(children[bone])
        all_affected.update(affected)
        subtrees.append(affected)
    if any(record.new_parent in all_affected for record in records):
        raise AnimationError('hierarchy new parent lies inside an affected subtree')
    payloads = []
    for record in records:
        if not ramp or record.first_frame == 0:
            payloads.append(decode_source_hierarchy_payload(data, record, anim.frames))
            continue
        active = [
            frame for frame in range(anim.frames) if _hierarchy_influence(record.timing, frame, anim.frames) is not None
        ]
        if not active or not 0 <= record.first_frame <= active[0]:
            raise AnimationError('hierarchy first frame must precede all active sampled frames')
        stream = _decode_source_hierarchy_stream(data, record, active[-1] - record.first_frame + 1)
        selected = set(active)
        payloads.append(
            {
                name: [
                    stream[name][frame - record.first_frame] if frame in selected else (0.0, 0.0, 0.0)
                    for frame in range(anim.frames)
                ]
                for name in ('position', 'rotation')
            }
        )
    desired_frames = []
    for index in range(anim.frames):
        local_frame = local_samples(index)
        base_world = worlds(local_frame)
        frame_world = list(base_world)
        for record, payload, affected in zip(records, payloads, subtrees):
            influence = _hierarchy_influence(record.timing, index, anim.frames) if ramp else 1.0
            if influence is None:
                continue
            wanted = payload['position'][index], _quaternion_from_euler(payload['rotation'][index])
            if record.new_parent != -1:
                wanted = compose(base_world[record.new_parent], wanted)
            if influence != 1:
                parent = parents[record.bone]
                target_local = compose(inverse(base_world[parent]), wanted) if parent != -1 else wanted
                original = local_frame[record.bone]
                # The official position path interpolates wanted toward base;
                # orientation uses the opposite endpoints. Keep that quirk
                # explicit instead of substituting conventional pose blending.
                blended = (
                    tuple(a * (1 - influence) + b * influence for a, b in zip(target_local[0], original[0])),
                    _hierarchy_slerp(original[1], target_local[1], influence),
                )
                wanted = compose(base_world[parent], blended) if parent != -1 else blended
            displacement = compose(wanted, inverse(base_world[record.bone]))
            for bone in affected:
                frame_world[bone] = compose(displacement, base_world[bone])
        frame = [{'position': p, 'quaternion': q, 'scale': (1.0, 1.0, 1.0)} for p, q in frame_world]
        desired_frames.append(frame)
    tracks = bake_rigid_world_pose_samples(desired_frames, parents, rest, conversion_report=report)
    roots = {record.bone for record in records}
    _sampled_sections(
        anim,
        bones,
        tracks if animated_base else {bone: tracks[bone] for bone in roots},
        report,
        codec='Valve2013 full-weight hierarchy',
    )

    def blocks(section):
        reader = Reader(section)
        flags = reader.slice(0, flag_size)
        output, cursor = [], flag_size
        for bone in range(bones):
            channels = (flags[bone // 2] >> (4 * (bone % 2))) & 15
            size = (reader.u16(cursor) & 8191) if channels else 0
            output.append((channels, reader.slice(cursor, size)))
            cursor += size
        return output

    original_blocks = blocks(base_section)
    preserved = []
    for section in anim.sections:
        current = blocks(section)
        merged = bytearray(flag_size)
        for bone in range(bones):
            channels, payload_bytes = current[bone] if animated_base or bone in roots else original_blocks[bone]
            merged[bone // 2] |= channels << (4 * (bone % 2))
            merged.extend(payload_bytes)
        preserved.append(bytes(merged))
    anim.sections = preserved
    lengths = (
        (
            [anim.section_frames] * ((anim.frames - 1) // anim.section_frames)
            + [(anim.frames - 1) % anim.section_frames, 1]
        )
        if anim.section_frames
        else [anim.frames]
    )
    chunks = [
        (
            length,
            decode_rle_section(
                section, 0, bones, length + (i != len(lengths) - 1) if anim.section_frames else length, rest_pose=rest
            ),
        )
        for i, (length, section) in enumerate(zip(lengths, anim.sections))
    ]
    decoded = _combine_sampled_chunks(chunks, anim.frames, rest, False)
    max_position, max_angle = 0.0, 0.0
    for frame_index, wanted in enumerate(desired_frames):
        locals = []
        for bone in range(bones):
            position, q, _ = _rest_bone(rest, bone, required=True)
            channels = decoded.get(bone, {})
            if 'position' in channels:
                position = tuple(a + b for a, b in zip(position, channels['position'][frame_index]))
            if 'rotation' in channels:
                q = _quaternion_from_euler(channels['rotation'][frame_index])
            locals.append((position, q))
        for (position, q), target in zip(worlds(locals), wanted):
            max_position = max(max_position, math.sqrt(sum((a - b) ** 2 for a, b in zip(position, target['position']))))
            max_angle = max(
                max_angle, 2 * math.acos(min(1.0, abs(sum(a * b for a, b in zip(q, target['quaternion'])))))
            )
    if max_position > position_tolerance or max_angle > angular_tolerance:
        raise AnimationError('serialized hierarchy bake exceeds requested world-pose tolerance')
    if report is not None:
        report.setdefault('source_hierarchy_bakes', []).append(
            {
                'animation': anim.name,
                'profile': 'valve2013-ramp-sampled' if ramp else 'valve2013-full-weight-sampled',
                'source_record_offset': records[0].record_offset,
                'source_header_hex': records[0].record_bytes.hex(),
                'source_record_offsets': [record.record_offset for record in records],
                'source_header_hexes': [record.record_bytes.hex() for record in records],
                'rule_count': len(records),
                'maximum_serialized_world_position_error': max_position,
                'maximum_serialized_world_angular_error_radians': max_angle,
                'position_tolerance': position_tolerance,
                'angular_tolerance': angular_tolerance,
                'constant_base_bone_blocks_preserved': 0 if animated_base else bones - len(roots),
                'ramp_position_policy': 'wanted toward base; full influence directly selects wanted' if ramp else None,
                'animated_base': animated_base,
                'source_base_sampling': 'Original decoded channel floats before S3 quantization.',
                'scope': 'Disjoint independent rules with unaffected new parents; unlayered rigid base sampled at integer frames. Respawn runtime/transition behavior is not established.',
            }
        )


def encode_channel(values, *, compression_error=None, compression_report=None):
    validate_codec_controls('preserve', compression_error)
    if compression_error is not None:
        from .rle_compression import compress_rle_values

        payload, details = compress_rle_values(values, max_error=compression_error)
        if compression_report is not None:
            summary = compression_report.setdefault(
                'compression',
                {
                    'scope': 'newly generated signed16 sampled channels; opaque imported RLE unchanged',
                    'maximum_error_quantized_units': compression_error,
                    'channels': 0,
                    'output_bytes': 0,
                    'literal_bytes': 0,
                    'added_max_sample_error': 0.0,
                },
            )
            summary['channels'] += 1
            for key in ('output_bytes', 'literal_bytes'):
                summary[key] += details[key]
            summary['added_max_sample_error'] = max(
                summary['added_max_sample_error'], details['added_max_sample_error']
            )
        return payload
    """S3 literal blocks: deliberately no heuristic compressor or polynomial fit."""
    out = bytearray()
    for start in range(0, len(values), 255):
        block = values[start : start + 255]
        if not all(-32768 <= v <= 32767 for v in block):
            raise AnimationError("channel sample exceeds signed 16-bit range")
        out.extend(struct.pack("<BB" + "h" * len(block), 0, len(block), *block))
    return bytes(out)


def encode_bone_section(bone_count, channels, *, compression_error=None, compression_report=None):
    """Encode position/rotation/scale integer sample triplets per bone.

    channels maps bone -> {'position': (scale,[x,y,z]), 'rotation':
    (None,[x,y,z]), 'scale': (None,[x,y,z])}. Samples already use target units.
    """
    out = bytearray(((bone_count + 3) // 2) & ~1)
    for bone in sorted(channels):
        if not 0 <= bone < bone_count:
            raise AnimationError("bone track index outside skeleton")
        block = bytearray(2)
        pointers = []
        bits = 0
        header_flags = 0
        for name, bit, flag in [("position", 1, 0x8000), ("rotation", 2, 0x4000), ("scale", 4, 0x2000)]:
            if name not in channels[bone]:
                continue
            bits |= bit
            if isinstance(channels[bone][name], bytes):
                raw = channels[bone][name]
                if len(raw) != (8 if name == "rotation" else 6):
                    raise AnimationError("invalid constant channel width")
                block.extend(raw)
                continue
            header_flags |= flag
            scale, axes = channels[bone][name]
            if len(axes) != 3 or len({len(axis) for axis in axes}) != 1 or not axes[0]:
                raise AnimationError("inconsistent channel sample counts")
            if len(axes[0]) == 1:
                # The last section of a clip is its last frame. The engine reads a frame and the next one from a track.
                axes = [[*axis, *axis] for axis in axes]
            if name == "position":
                if not math.isfinite(scale) or scale <= 0:
                    raise AnimationError("invalid position quantization scale")
                block.extend(struct.pack("<f", scale))
            pointer = len(block)
            block.extend(bytes(4))
            pointers.append((pointer, axes))
        for pointer, axes in pointers:
            offsets = []
            for axis in axes:
                offsets.append(len(block))
                block.extend(
                    encode_channel(axis, compression_error=compression_error, compression_report=compression_report)
                )
            delta = offsets[0] - pointer
            y = (offsets[1] - offsets[0]) // 2
            z = (offsets[2] - offsets[0]) // 2
            if delta > 8191 or max(y, z) > 255:
                raise AnimationError("track requires smaller animation sections")
            struct.pack_into("<HBB", block, pointer, delta | 0xE000, y, z)
        if len(block) > 8191 or not bits:
            raise AnimationError("invalid or oversized bone block")
        struct.pack_into("<H", block, 0, len(block) | header_flags)
        out[bone // 2] |= bits << (4 * (bone % 2))
        out.extend(block)
    return bytes(out)


def quaternion48_to64(payload):
    """Requantize the three stored coordinates and preserve the omitted-W sign.

    Coordinates have unsigned midpoint coding; the third 48-bit coordinate
    uses15 bits and the top bit is the sign of reconstructed W. Conversion
    operates on represented coordinates, independently of Euler conventions.
    """
    words = Reader(payload).unpack("<3H", 0)
    coordinates = [(words[0] - 32768) / 32768.5, (words[1] - 32768) / 32768.5, ((words[2] & 32767) - 16384) / 16384.5]
    if sum(v * v for v in coordinates) > 1.0001:
        raise AnimationError("invalid Quaternion48 coordinate magnitude")
    target = [max(0, min(2097151, round(value * 1048576.5) + 1048576)) for value in coordinates]
    bits = target[0] | (target[1] << 21) | (target[2] << 42) | ((words[2] >> 15) << 63)
    return bits.to_bytes(8, "little")


def _frame_quaternion(reader, offset, compact):
    words = reader.unpack('<3H', offset)
    if compact:
        first = ((words[0] >> 15) << 1) | (words[1] >> 15)
        q = [0.0, 0.0, 0.0, 0.0]
        for i, word in enumerate(words):
            q[(first + i) % 4] = ((word & 32767) - 16384) / 23168.0
        omitted = (first + 3) % 4
        sign = -1 if words[2] >> 15 else 1
    else:
        q = [(words[0] - 32768) / 32768.5, (words[1] - 32768) / 32768.5, ((words[2] & 32767) - 16384) / 16384.5, 0.0]
        omitted, sign = 3, (-1 if words[2] >> 15 else 1)
    magnitude = sum(v * v for v in q)
    if magnitude > 1.0001:
        raise AnimationError('invalid frame-animation quaternion')
    q[omitted] = sign * math.sqrt(max(0.0, 1 - magnitude))
    return tuple(q)


def decode_source_frame_section(data, offset, frames, version, bone_count, *, rest_pose, additive=False):
    """Read verified Source49 or Titanfall52 frame-major pose channels.

    This owns its addressing plan rather than relying on an external template
    interpreter. Noncanonical lookup layouts and unknown reserved data fail.
    Returned values use target-relative position/scale and absolute Euler
    rotation, before target channel quantization.
    """
    if version not in (49, 52):
        raise AnimationError('unverified source frame-animation version')
    if frames < 1 or bone_count < 1 or frames * bone_count > 16000000 or len(rest_pose) != bone_count:
        raise AnimationError('frame-animation sample resource budget exceeded')
    r = Reader(data)
    constants, frame_data, stride, marker, lookup, reserved = r.unpack('<6i', offset)
    if reserved or (version != 52 and (marker or lookup)) or (version == 52 and marker not in (0, 1337)):
        raise AnimationError('unsupported frame-animation reserved fields or flag marker')
    flags = r.slice(offset + 24, bone_count)
    header_end = 24 + bone_count
    if lookup:
        if lookup < header_end:
            raise AnimationError('frame-animation lookup overlaps header')
        r.slice(offset + lookup, bone_count * 4)
        header_end = max(header_end, lookup + bone_count * 4)
    plans, constant_size, frame_size = [], 0, 0
    for bone, flag in enumerate(flags):
        if version == 52:
            if flag & 128:
                raise AnimationError('unsupported Titanfall frame-animation bone flag')
            wide = bool(flag & 64)
            specs = [('rotation', 2, 16, 6), ('position', 1, 8, 12 if wide else 6), ('scale', 4, 32, 12 if wide else 6)]
        else:
            if (flag & 0x21) == 0x21 or (flag & 0x14) == 0x14 or (flag & 0x42) == 0x42 or (flag & 0x88) == 0x88:
                raise AnimationError('conflicting Source frame-animation channel widths')
            specs = [('position', 0x21, 0x14, 12 if flag & 0x30 else 6), ('rotation', 0x42, 0x88, 6)]
        if lookup:
            fo, co = r.unpack('<2H', offset + lookup + bone * 4)
            if (fo, co) != (frame_size, constant_size):
                raise AnimationError('noncanonical frame-animation bone lookup is unsupported')
        channels = []
        for name, constant_bit, animated_bit, size in specs:
            const, animated = bool(flag & constant_bit), bool(flag & animated_bit)
            if const and animated:
                raise AnimationError('conflicting constant and animated frame channel')
            if not const and not animated:
                continue
            if version == 52:
                compact = wide and name == 'rotation'
            else:
                compact = name == 'rotation' and bool(flag & (64 if const else 128))
            cursor = constant_size if const else frame_size
            channels.append((name, const, size, cursor, compact))
            if const:
                constant_size += size
            else:
                frame_size += size
        plans.append(channels)
    if stride != frame_size or constants < 0 or frame_data < 0:
        raise AnimationError('frame-animation stride differs from declared channels')
    if constant_size:
        if constants < header_end:
            raise AnimationError('frame-animation constants overlap header')
        r.slice(offset + constants, constant_size)
    if frame_size:
        if frame_data < header_end:
            raise AnimationError('frame-animation frames overlap header')
        r.slice(offset + frame_data, frames * frame_size)
    if (
        constant_size
        and frame_size
        and max(constants, frame_data) < min(constants + constant_size, frame_data + frames * frame_size)
    ):
        raise AnimationError('frame-animation constant/frame payloads overlap')
    result = {}
    for bone, channels in enumerate(plans):
        if not channels:
            continue
        base_position, _, base_scale = _rest_bone(rest_pose, bone, required=True)
        decoded = {}
        for name, const, size, cursor, compact in channels:
            values = []
            for frame in range(1 if const else frames):
                p = offset + (constants if const else frame_data + frame * stride) + cursor
                if name == 'rotation':
                    sample = _quaternion_euler(_frame_quaternion(r, p, compact))
                else:
                    vector = r.unpack('<3f' if size == 12 else '<3e', p)
                    base = base_scale if name == 'scale' else (0.0, 0.0, 0.0) if additive else base_position
                    sample = tuple(a - b for a, b in zip(vector, base))
                if not all(math.isfinite(value) for value in sample):
                    raise AnimationError('nonfinite frame-animation channel')
                values.append(sample)
            decoded[name] = values * frames if const else values
        result[bone] = decoded
    return result


def _legacy_section(data, offset, frames, version, bones, bone_table, additive, bone_data=None, *, source_samples=None):
    r = Reader(data)
    br = Reader(bone_data) if bone_data is not None else r
    tracks = {}
    seen = set()
    while True:
        if version == 53:
            r.slice(offset, 32)
            bone, flags = r.unpack("<BB", offset + 4)
            next_delta = r.i32(offset + 28)
            fields = {"position": offset + 16, "rotation": offset + 8, "scale": offset + 22}
            raw_bits = {"position": 2, "rotation": 4, "scale": 8}
            active = {"position": True, "rotation": not (flags & 16), "scale": True}
            if flags & ~31:
                raise AnimationError(f"unsupported TF|2 bone channel flags 0x{flags:x} at 0x{offset:x}")
        else:
            bone, flags, next_delta = r.unpack("<BBh", offset)
            if flags & ~(0xFF if version == 52 else 0x3F):
                raise AnimationError("unsupported Source49 bone channel flags")
            fields = {}
            cursor = offset + 4
            layout = [("rotation", 32, 8), ("rotation", 2, 6), ("position", 1, 6)]
            if version == 52:
                layout.append(("scale", 64, 6))
            layout.extend([("rotation", 8, 6), ("position", 4, 6)])
            if version == 52:
                layout.append(("scale", 128, 6))
            for name, bit, size in layout:
                if flags & bit:
                    if name in fields:
                        raise AnimationError("conflicting legacy channel flags")
                    fields[name] = cursor
                    cursor += size
            raw_bits = {"position": 1, "rotation": 34, "scale": 64}
            active = {key: True for key in fields}
        if bone == 255 and not next_delta:
            break
        if bone >= bones or bone in seen:
            raise AnimationError(f"invalid or duplicate bone {bone} in legacy track chain at 0x{offset:x}")
        seen.add(bone)
        rest = bone_table + bone * studio('bone_stride', version)
        values = {}
        original_values = {}
        for name, enabled in active.items():
            if not enabled:
                continue
            pointer = fields[name]
            if flags & raw_bits.get(name, 0):
                if version in (49, 52) and name == "rotation" and flags & 2:
                    values[name] = quaternion48_to64(r.slice(pointer, 6))
                else:
                    values[name] = r.slice(pointer, 8 if name == "rotation" else 6)
                if source_samples is not None:
                    if name == 'rotation':
                        if version in (49, 52) and flags & 2:
                            x, y, z = r.unpack('<3H', pointer)
                            xyz = ((x - 32768) / 32768.5, (y - 32768) / 32768.5, ((z & 32767) - 16384) / 16384.5)
                            sign = -1 if z & 32768 else 1
                        else:
                            word = r.u64(pointer)
                            xyz = tuple((((word >> shift) & 2097151) - 1048576) / 1048576.5 for shift in (0, 21, 42))
                            sign = -1 if word >> 63 else 1
                        magnitude = sum(v * v for v in xyz)
                        if magnitude > 1.0001:
                            raise AnimationError('invalid hierarchy base quaternion')
                        sample = _quaternion_euler(xyz + (sign * math.sqrt(max(0.0, 1 - magnitude)),))
                    else:
                        vector = r.unpack('<3e', pointer)
                        base = (
                            br.unpack('<3f', rest + 32)
                            if name == 'position'
                            else br.unpack('<3f', rest + studio('bone_scale', version))
                        )
                        sample = tuple(a - b for a, b in zip(vector, base))
                    if not all(math.isfinite(v) for v in sample):
                        raise AnimationError('nonfinite hierarchy base sample')
                    original_values[name] = [sample] * frames
                continue
            offsets = r.unpack("<3H", pointer)
            if not any(offsets):
                continue
            if name == "position":
                scales = (r.f32(offset),) * 3 if version == 53 else br.unpack("<3f", rest + 72)
                bases = (0, 0, 0)
            elif name == "rotation":
                scales = br.unpack("<3f", rest + studio('bone_rotscale', version))
                bases = (0, 0, 0) if additive else br.unpack("<3f", rest + 60)
            else:
                scales = br.unpack("<3f", rest + studio('bone_scalescale', version))
                bases = (0, 0, 0)
            axes = []
            for i, delta in enumerate(offsets):
                integers = source_rle_values(data, pointer + delta, frames) if delta else [0] * frames
                axes.append([bases[i] + value * scales[i] for value in integers])
            if source_samples is not None:
                original_values[name] = list(zip(*axes))
            if name == "position":
                magnitude = max(abs(v) for axis in axes for v in axis)
                unit = max(magnitude / 32767, 1 / 32767)
            else:
                unit = 0.00019175345 if name == "rotation" else 0.0030518509
            values[name] = (unit, [[round(v / unit) for v in axis] for axis in axes])
        if values:
            tracks[bone] = values
        if source_samples is not None and original_values:
            source_samples[bone] = original_values
        if not next_delta:
            break
        if next_delta < studio('anim_track_header_size', version):
            raise AnimationError("nonadvancing legacy bone track chain")
        offset += next_delta
    return encode_bone_section(bones, tracks)


def convert_model_sequences(
    data,
    bone_count=None,
    *,
    sequence_prefix="",
    external_ani=None,
    layer_guids=None,
    sequence_indices=None,
    hierarchy_mode='reject',
    conversion_report=None,
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    output_budget_bytes=OUTPUT_BUDGET_MAX,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
):
    validate_codec_controls(datapoint_basis, compression_error)
    if conversion_report is not None:
        conversion_report['codec_controls'] = {
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'scope': 'DP and parser-sampled resection output only; Source translated and opaque imported RLE remain unchanged',
        }
    """Convert admitted Source48/49/52 and TF|2 MDL53 animation data into S3.

    Compressed IK and legacy movement tables are retained; TF|2 frame movement
    is translated. Ambiguous raw IK windows and general hierarchy contexts
    remain fail-closed; one explicit sampled full-weight Valve2013 policy is
    available for the documented rigid sampled subset with independent rules.
    layer_guids maps local source sequence indices to final asset GUIDs.
    """
    _validate_event_policy(event_policy, conversion_report)
    output_budget_bytes = _output_budget(output_budget_bytes)
    r = Reader(data)
    if hierarchy_mode not in ('reject', 'valve2013-full-weight-sampled', 'valve2013-ramp-sampled'):
        raise AnimationError('unsupported explicit hierarchy profile')
    for tolerance in (hierarchy_position_tolerance, hierarchy_angular_tolerance):
        if (
            isinstance(tolerance, bool)
            or not isinstance(tolerance, (int, float))
            or not math.isfinite(tolerance)
            or tolerance < 0
        ):
            raise AnimationError('hierarchy tolerances must be finite nonnegative numbers')
    if r.slice(0, 4) != b"IDST":
        raise AnimationError("expected IDST studio model")
    version = r.i32(4)
    if version not in (48, 49, 52, 53):
        raise AnimationError(f"unsupported animation model version {version}")
    # The supplied48/49 declarations have the same physical animation records;
    # offset28 differs in meaning but both profiles require it empty here.
    version = 49 if version == 48 else version
    shift = studio('header_shift', version)
    bones = _count(r.i32(156 + shift), r)
    if bone_count is not None and bone_count != bones:
        raise AnimationError("sequence and rig bone counts disagree")
    bone_table = r.i32(160 + shift)
    r.slice(bone_table, bones * studio('bone_stride', version))
    anim_count, anim_table, seq_count, seq_table = r.unpack("<4i", 180 + shift)
    _count(anim_count, r)
    _count(seq_count, r)
    selected = _selected_source_indices(sequence_indices, seq_count)
    r.slice(anim_table, anim_count * studio('animdesc_stride', version))
    r.slice(seq_table, seq_count * studio('seqdesc_stride', version))
    result = {}
    retained_output_bytes = 0
    hierarchy_records = None
    frame_rest = None

    def ani_block(block):
        if external_ani is None:
            raise AnimationError("external ANI data required")
        count, table = r.unpack("<ii", 352)
        if not 0 < block < _count(count, r):
            raise AnimationError("external ANI block index outside model block table")
        start, end = r.unpack("<ii", table + block * 8)
        if end < start:
            raise AnimationError("inverted external ANI block extent")
        return Reader(external_ani).slice(start, end - start)

    for index in selected:
        base = seq_table + index * studio('seqdesc_stride', version)
        seq = _metadata(r, base, bones, version)
        if seq.scalars.get(12, 0) & 32:
            raise AnimationError("unresolved override sequence")
        for layer in seq.layers:
            if layer_guids is None or (
                layer.sequence not in layer_guids
                if isinstance(layer_guids, dict)
                else not 0 <= layer.sequence < len(layer_guids)
            ):
                raise AnimationError("autolayer needs a resolved final sequence GUID")
            layer.guid = layer_guids[layer.sequence]
        # Minus-prefixed source modifiers carry negation in some TF|2 compilers.
        seq.modifiers = [
            (name[1:] if name.startswith("-") else name, negate or name.startswith("-"))
            for name, negate in seq.modifiers
        ]
        n = _count(r.i32(base + 56), r)
        refs = r.unpack("<" + "h" * n, base + r.i32(base + 60))
        unique = {}
        auxiliary_resources = [0, 0]
        section_bytes = 0
        for ref in refs:
            if not 0 <= ref < anim_count:
                raise AnimationError("blend references absent source animation")
            if ref in unique:
                seq.blends.append(unique[ref])
                continue
            p = anim_table + ref * studio('animdesc_stride', version)
            if version == 53:
                reject = (44, 48, *range(60, 92, 4))
                data_offset, section_offset, interval = r.i32(p + 32), r.i32(p + 52), r.i32(p + 56)
            else:
                reject = (28, *range(studio('animdesc_unused_start', version), 52, 4), 72, 76)
                data_offset, section_offset, interval = r.i32(p + 56), r.i32(p + 80), r.i32(p + 84)
            hierarchy_count_field = studio('animdesc_hierarchy_count', version)
            hierarchy_count = _count(r.i32(p + hierarchy_count_field), r)
            if hierarchy_count and hierarchy_mode != 'reject':
                reject = tuple(
                    field for field in reject if field not in (hierarchy_count_field, hierarchy_count_field + 4)
                )
                if n != 1 or seq.scalars.get(68) != 1 or seq.scalars.get(72) != 1:
                    raise AnimationError('hierarchy profile requires one animation and no pose blend grid')
                if hierarchy_records is None:
                    hierarchy_records = inspect_source_hierarchies(data)
            if any(r.i32(p + o) for o in reject):
                raise AnimationError("unsupported nonempty source movement/IK/hierarchy data")
            frames = _count(r.i32(p + 16))
            source_flags = r.i32(p + 12)
            # ALLZEROS owns no bone data, whichever codec it names: a delta that changes nothing.
            frame_codec = bool(source_flags & 64) and not source_flags & 32
            if frame_codec and r.i32(4) not in (49, 52):
                raise AnimationError('unverified frame-animation version')
            flags = (source_flags & ~(32 | 64)) | (0 if source_flags & 32 else 0x20000) | (seq.scalars.get(12, 0) & 4)
            anim = Animation(_name(r, p, 4), r.f32(p + 8), flags, frames, [], interval)
            if frames < 1 or interval < 0:
                raise AnimationError("invalid source animation frame count")
            if frames * bones > 16000000:
                raise AnimationError("animation sample budget exceeded")
            if hierarchy_count and frames * bones > 250000:
                raise AnimationError('hierarchy sampled world-pose budget exceeded')
            ik_count_offset = studio('animdesc_ikrule_count', version)
            frame_movement_field = studio('animdesc_framemovement', version)
            _charge_auxiliary_resources(
                auxiliary_resources,
                frames,
                _count(r.i32(p + ik_count_offset), r),
                frame_movement_field is not None and bool(r.i32(p + frame_movement_field)),
            )
            if r.i32(p + 20):
                anim.legacy_movements = _movement_records(r, p + r.i32(p + 24), r.i32(p + 20), frames)
            if frame_movement_field is not None and r.i32(p + frame_movement_field):
                q = p + r.i32(p + frame_movement_field)
                scales = r.unpack("<4f", q)
                offsets = r.unpack("<4h", q + 16)
                axes = [source_rle_values(data, q + delta, frames) if delta else [0] * frames for delta in offsets]
                anim.movement = (scales, axes)
            if version in (49, 52, 53):
                ik_count_offset, ik_table_offset, ik_stride = (36, 40, 140) if version == 53 else (60, 64, 152)
                ik_table, model_reader, rule_data = p + r.i32(p + ik_table_offset), r, data
                if version == 49 and r.i32(p + ik_count_offset) and not r.i32(p + 64) and r.i32(p + 52):
                    # The rules lie in the .ani file with the frames, and all their offsets are relative to themselves.
                    rule_data = ani_block(r.i32(p + 52))
                    ik_table, r = r.i32(p + 68), Reader(rule_data)
                for i in range(_count(model_reader.i32(p + ik_count_offset), model_reader)):
                    q = ik_table + i * ik_stride
                    r.slice(q, ik_stride)
                    start_frame_offset, error_offset = (64, 68) if version == 53 else (68, 72)
                    cycle_offset, attachment_offset = (72, 100) if version == 53 else (76, 120)
                    if version in (49, 52) and any(
                        r.i32(q + o)
                        for o in (64, 92, 108, 112, 116, *range(studio('ikrule_unused_start', version), 152, 4))
                    ):
                        raise AnimationError("unsupported nonzero reserved Source49 IK fields")
                    if version == 53 and any(r.i32(q + o) for o in range(108, 140, 4)):
                        raise AnimationError("unsupported nonzero reserved TF|2 IK fields")
                    metadata = [
                        (0, "5i", r.unpack("<5i", q)),
                        (20, "10f", r.unpack("<10f", q + 20)),
                        (92, "i", (r.i32(q + start_frame_offset),)),
                        (100, "4f", r.unpack("<4f", q + cycle_offset)),
                        (116, "3f", r.unpack("<3f", q + studio('ikrule_pos', version))),
                        (132, "f", (r.f32(q + 104) if version == 53 else r.f32(q + 124) if version == 52 else 0.0,)),
                    ]
                    attachment = _name(r, q, attachment_offset)
                    error_data = None
                    if r.i32(q + error_offset):
                        error_data = _read_raw_ik_errors(
                            r,
                            q + r.i32(q + error_offset),
                            frames,
                            r.i32(q + start_frame_offset),
                            r.f32(q + cycle_offset),
                            r.f32(q + cycle_offset + 12),
                        )
                    if r.i32(q + 60):
                        h = q + r.i32(q + 60)
                        scales = r.unpack("<6f", h)
                        offsets = r.unpack("<6h", h + 24)
                        begin = r.i32(q + start_frame_offset)
                        start_cycle, end_cycle = r.f32(q + cycle_offset), r.f32(q + cycle_offset + 12)
                        if not all(math.isfinite(value) for value in scales):
                            raise AnimationError('nonfinite compressed IK scale')
                        if version in (52, 53) and end_cycle < start_cycle:
                            _, first_section = _ik_aux_shape(frames, begin, r.unpack('<4f', q + cycle_offset))
                            f32 = lambda x: struct.unpack('<f', struct.pack('<f', x))[0]
                            coordinate = f32(f32(f32(end_cycle - start_cycle) * (frames - 1)) + begin)
                            axes = _source_ik_signed_sections(
                                rule_data, h, offsets, first_section, coordinate - int(coordinate)
                            )
                            if conversion_report is not None:
                                conversion_report.setdefault('source_ik_signed_tables', []).append(
                                    {
                                        'source_rule_offset': q,
                                        'source_payload_offset': h,
                                        'first_section': first_section,
                                        'interval': 1,
                                        'scope': 'original timing retained; native signed sample addressing',
                                        'source_consumer': 'TF2 client 0x18061f350 / 0x180623520',
                                        'target_consumer': 'S3 0x1401ccb30; signed table indices',
                                    }
                                )
                            compressed = (scales, axes)
                            error_data = MixedIKErrors(error_data, compressed) if error_data is not None else compressed
                            anim.ik_rules.append((metadata, attachment, error_data))
                            continue
                        count = _compressed_ik_sample_count(frames, begin, start_cycle, end_cycle)
                        stored_count = _source_ik_grid_count(frames, begin, start_cycle, end_cycle)
                        axes = []
                        for delta in offsets:
                            samples = (
                                source_rle_values(rule_data, h + delta, stored_count)
                                if delta and stored_count
                                else [0] * stored_count
                            )
                            if stored_count < count:
                                samples.extend([samples[-1]] * (count - stored_count))
                            axes.append(samples)
                        if stored_count < count and conversion_report is not None:
                            conversion_report.setdefault('source_ik_grid_endpoints', []).append(
                                {
                                    'source_rule_offset': q,
                                    'stored_samples': stored_count,
                                    'target_samples': count,
                                    'terminal_guard': 'repeat final source sample',
                                    'endpoint_proof': 'bit-exact f32 integer-frame cycle roundtrip',
                                }
                            )
                        compressed = (scales, axes)
                        error_data = MixedIKErrors(error_data, compressed) if error_data is not None else compressed
                    anim.ik_rules.append((metadata, attachment, error_data))
                r = model_reader
            section_count = (frames - 1) // interval + 2 if interval else 1
            remaining = frames - 1
            hierarchy_base_samples = None
            hierarchy_chunks = []
            frame_chunks = []
            if (frame_codec or hierarchy_count) and frame_rest is None:
                frame_rest = []
                for bone in range(bones):
                    bone_base = bone_table + bone * studio('bone_stride', version)
                    frame_rest.append(
                        {
                            'position': r.unpack('<3f', bone_base + 32),
                            'quaternion': r.unpack('<4f', bone_base + 44),
                            'scale': r.unpack('<3f', bone_base + 188) if version == 52 else (1.0, 1.0, 1.0),
                        }
                    )
            for s in range(section_count):
                block = r.i32(p + 52) if version in (49, 52) else 0
                if interval:
                    if not section_offset:
                        raise AnimationError("missing source section table")
                    if version in (49, 52):
                        block, delta = r.unpack("<ii", p + section_offset + s * 8)
                    else:
                        delta = r.i32(p + section_offset + s * 4)
                    length = 1 if s == section_count - 1 else min(interval, remaining)
                    remaining -= length if s < section_count - 1 else 0
                    sample_count = length + (s < section_count - 1)
                else:
                    delta, sample_count = data_offset, frames
                if hierarchy_count and not delta and not block:
                    raise AnimationError('hierarchy profile requires an available base animation section')
                if frame_codec:
                    if not delta and not block:
                        raise AnimationError('missing source frame-animation payload')
                    buffer, offset = (ani_block(block), delta) if block else (data, p + delta)
                    decoded = decode_source_frame_section(
                        buffer, offset, sample_count, version, bones, rest_pose=frame_rest, additive=bool(flags & 4)
                    )
                    frame_chunks.append((length if interval else frames, decoded))
                    continue
                section_samples = {} if hierarchy_count else None
                if source_flags & 32 or (not delta and not block):
                    section = bytes(((bones + 3) // 2) & ~1)
                else:
                    if block:
                        section = _legacy_section(
                            ani_block(block),
                            delta,
                            sample_count,
                            version,
                            bones,
                            bone_table,
                            bool(flags & 4),
                            data,
                            source_samples=section_samples,
                        )
                    else:
                        section = _legacy_section(
                            data,
                            p + delta,
                            sample_count,
                            version,
                            bones,
                            bone_table,
                            bool(flags & 4),
                            source_samples=section_samples,
                        )
                if hierarchy_count:
                    hierarchy_chunks.append((length if interval else frames, section_samples))
                section_bytes += len(section)
                if section_bytes > output_budget_bytes - retained_output_bytes:
                    raise AnimationError('animation encoded section resource budget exceeded')
                anim.sections.append(section)
            if frame_codec:
                samples = _combine_sampled_chunks(frame_chunks, frames, frame_rest, bool(flags & 4))
                hierarchy_base_samples = samples if hierarchy_count else None
                _sampled_sections(
                    anim,
                    bones,
                    samples,
                    conversion_report,
                    codec='Source frame-animation',
                    maximum_bytes=output_budget_bytes - retained_output_bytes - section_bytes,
                )
                section_bytes += sum(map(len, anim.sections))
                if section_bytes > output_budget_bytes - retained_output_bytes:
                    raise AnimationError('animation encoded section resource budget exceeded')
                if conversion_report is not None:
                    conversion_report.setdefault('source_frame_animations', []).append(
                        {
                            'source_animation_index': ref,
                            'source_version': r.i32(4),
                            'animation': anim.name,
                            'frames': frames,
                            'source_sections': section_count,
                            'target_sections': len(anim.sections),
                            'source_codec_flag': 64,
                            'output_codec': 'S3 sampled RLE',
                            'scope': 'Stored integer frames; target quaternion subframe interpolation may differ.',
                        }
                    )
            if hierarchy_count:
                if source_flags & 32:
                    raise AnimationError('hierarchy profile requires an available base animation')
                if not frame_codec:
                    hierarchy_base_samples = _combine_sampled_chunks(
                        hierarchy_chunks, frames, frame_rest, bool(flags & 4)
                    )
                _bake_source_full_weight_hierarchy(
                    data,
                    version,
                    bone_table,
                    bones,
                    seq,
                    anim,
                    hierarchy_records.get(ref, []),
                    conversion_report,
                    hierarchy_position_tolerance,
                    hierarchy_angular_tolerance,
                    hierarchy_base_samples,
                    ramp=hierarchy_mode == 'valve2013-ramp-sampled',
                )
            unique[ref] = len(seq.animations)
            seq.blends.append(unique[ref])
            seq.animations.append(anim)
        output_name = sequence_prefix + seq.name + ".rseq"
        if output_name in result:
            raise AnimationError("duplicate sequence output label")
        apply_event_policy(seq, event_policy=event_policy, conversion_report=conversion_report)
        encoded = write_rseq(seq, maximum_bytes=output_budget_bytes - retained_output_bytes)
        if len(encoded) > output_budget_bytes - retained_output_bytes:
            raise AnimationError('total animation output resource budget exceeded')
        result[output_name] = encoded
        retained_output_bytes += len(encoded)
    return result


# Activity-enum family that the Source/Apex activity list reserves for
# first-person viewmodel sequences. A model is a viewmodel when it declares one.
VIEWMODEL_ACTIVITY_PREFIX = 'ACT_VM_'


def source_sequence_activities(data):
    """Activity names declared by an admitted source studio model's local sequences."""
    r = Reader(data)
    if r.slice(0, 4) != b'IDST' or r.i32(4) not in (48, 49, 52, 53):
        raise AnimationError('sequence activity read requires an admitted source studio model')
    version = r.i32(4)
    shift = studio('header_shift', version)
    seq_count, seq_table = r.unpack('<2i', 188 + shift)
    seq_stride = studio('seqdesc_stride', version)
    if seq_count < 0:
        raise AnimationError('negative source sequence count')
    r.slice(seq_table, seq_count * seq_stride)
    return [_name(r, seq_table + i * seq_stride, 8) for i in range(seq_count)]


def declares_viewmodel(data):
    """True when the source model's own sequences use viewmodel activities."""
    prefix = VIEWMODEL_ACTIVITY_PREFIX.casefold()
    return any(name.casefold().startswith(prefix) for name in source_sequence_activities(data))


def inspect_source_animation_references(data):
    """Account for every original descriptor, including unreferenced clips.

    Orphans have no authored sequence metadata. They are not assigned invented
    activities or sequence identities; callers must retain their original
    source/dependencies or explicitly refuse a conversion that omits them.
    """
    r = Reader(data)
    if r.slice(0, 4) != b'IDST' or r.i32(4) not in (48, 49, 52, 53):
        raise AnimationError('animation reference audit requires an admitted source studio model')
    version = r.i32(4)
    shift = studio('header_shift', version)
    anim_count, anim_table, seq_count, seq_table = r.unpack('<4i', 180 + shift)
    _count(anim_count, r)
    _count(seq_count, r)
    anim_stride, seq_stride = (92, 232) if version == 53 else (100, 212)
    r.slice(anim_table, anim_count * anim_stride)
    r.slice(seq_table, seq_count * seq_stride)
    references = [set() for _ in range(anim_count)]
    reference_count = 0
    for index in range(seq_count):
        p = seq_table + index * seq_stride
        count = _count(r.i32(p + 56), r)
        reference_count += count
        if reference_count > 16000000:
            raise AnimationError('animation reference audit resource budget exceeded')
        for ref in r.unpack('<' + 'h' * count, p + r.i32(p + 60)):
            if not 0 <= ref < anim_count:
                raise AnimationError('sequence references absent source animation')
            references[ref].add(index)
    descriptors = [
        {
            'index': i,
            'name': _name(r, anim_table + i * anim_stride, 4),
            'descriptor_offset': anim_table + i * anim_stride,
            'referenced_by_sequence_indices': sorted(refs),
        }
        for i, refs in enumerate(references)
    ]
    return {
        'source_version': version,
        'animation_count': anim_count,
        'sequence_count': seq_count,
        'referenced_animation_indices': [i for i, refs in enumerate(references) if refs],
        'unreferenced_animation_indices': [i for i, refs in enumerate(references) if not refs],
        'animations': descriptors,
    }


def _orphan_animation_labels(data, audit):
    existing = set(model_sequence_names(data))
    rows = []
    for index in audit['unreferenced_animation_indices']:
        if index > 32767:
            raise AnimationError('orphan animation index cannot fit a signed source blend reference')
        label = '__orphan_animation_%05d' % index
        while label in existing:
            label += '_'
        existing.add(label)
        rows.append(
            {
                'source_animation_index': index,
                'original_animation_name': audit['animations'][index]['name'],
                'output_label': label,
            }
        )
    return rows


def unreferenced_model_animation_labels(data):
    """Return exact orphan provenance/labels without decoding any tracks."""
    return _orphan_animation_labels(data, inspect_source_animation_references(data))


def convert_unreferenced_model_animations(
    data,
    bone_count=None,
    *,
    external_ani=None,
    output_budget_bytes=OUTPUT_BUDGET_MAX,
    hierarchy_mode='reject',
    conversion_report=None,
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
):
    validate_codec_controls(datapoint_basis, compression_error)
    if conversion_report is not None:
        conversion_report['codec_controls'] = {
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'scope': 'DP and parser-sampled resection output only; Source translated and opaque imported RLE remain unchanged',
        }
    """Wrap orphan global clips without inventing authored sequence metadata.

    Synthetic descriptors exist only in a bounded temporary buffer. All source
    animation-relative references keep their original addresses. Returned rows
    explicitly distinguish these wrappers from authored source sequences.
    """
    _validate_event_policy(event_policy, conversion_report)
    budget = _output_budget(output_budget_bytes)
    audit = inspect_source_animation_references(data)
    indices = audit['unreferenced_animation_indices']
    if not indices:
        return []
    version = audit['source_version']
    shift = studio('header_shift', version)
    stride = studio('seqdesc_stride', version)
    rows = _orphan_animation_labels(data, audit)
    labels = [row['output_label'] for row in rows]
    table = (len(data) + 3) & ~3
    extra = len(indices) * stride + sum(2 + len(label.encode('utf-8')) + 1 for label in labels)
    if table + extra > OUTPUT_BUDGET_MAX:
        raise AnimationError('orphan wrapper temporary source resource budget exceeded')
    temporary = bytearray(data)
    temporary.extend(bytes(table + len(indices) * stride - len(temporary)))
    struct.pack_into('<2i', temporary, 188 + shift, len(indices), table)
    r = Reader(data)
    for i, (index, label) in enumerate(zip(indices, labels)):
        base = table + i * stride
        ref = len(temporary)
        temporary.extend(struct.pack('<h', index))
        name = len(temporary)
        temporary.extend(label.encode('utf-8') + b'\0')
        descriptor = audit['animations'][index]
        flags = r.i32(descriptor['descriptor_offset'] + 12) & 5
        for offset, value in (
            (4, name - base),
            (12, flags),
            (16, -1),
            (56, 1),
            (60, ref - base),
            (68, 1),
            (72, 1),
            (76, -1),
            (80, -1),
        ):
            struct.pack_into('<i', temporary, base + offset, value)
    struct.pack_into('<i', temporary, 80, len(temporary))
    encoded = convert_model_sequences(
        temporary,
        bone_count,
        external_ani=external_ani,
        output_budget_bytes=budget,
        hierarchy_mode=hierarchy_mode,
        conversion_report=conversion_report,
        event_policy=event_policy,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
        hierarchy_position_tolerance=hierarchy_position_tolerance,
        hierarchy_angular_tolerance=hierarchy_angular_tolerance,
    )
    for row in rows:
        row['rseq'] = encoded[row['output_label'] + '.rseq']
    return rows


def preflight_model_animation_resources(data, *, sequence_indices=None, include_unreferenced=False):
    """Conservative header-only pool admission estimate; no track decoding.

    Constant tracks are deliberately charged as if expanded. This is a safety
    allowance, not measured allocation or a claim about required fidelity.
    """
    r = Reader(data)
    if type(include_unreferenced) is not bool:
        raise AnimationError('include_unreferenced must be a boolean')
    if r.slice(0, 4) != b'IDST' or r.i32(4) not in (48, 49, 52, 53):
        raise AnimationError('animation preflight requires an admitted source studio model')
    version = r.i32(4)
    shift = studio('header_shift', version)
    bones = _count(r.i32(156 + shift), r)
    anim_count, anim_table, seq_count, seq_table = r.unpack('<4i', 180 + shift)
    _count(anim_count, r)
    _count(seq_count, r)
    anim_stride, seq_stride = (92, 232) if version == 53 else (100, 212)
    r.slice(anim_table, anim_count * anim_stride)
    r.slice(seq_table, seq_count * seq_stride)
    selected = _selected_source_indices(sequence_indices, seq_count)
    references = set()
    sequence_references = []
    total_references = 0
    for index in selected:
        p = seq_table + seq_stride * index
        count = _count(r.i32(p + 56), r)
        total_references += count
        if total_references > 16000000:
            raise AnimationError('animation preflight reference resource budget exceeded')
        local = set()
        for ref in r.unpack('<' + 'h' * count, p + r.i32(p + 60)):
            if not 0 <= ref < anim_count:
                raise AnimationError('preflight blend references absent source animation')
            references.add(ref)
            local.add(ref)
        sequence_references.append(local)
    authored_references = len(references)
    orphans = []
    if include_unreferenced:
        orphans = inspect_source_animation_references(data)['unreferenced_animation_indices']
        references.update(orphans)
        # Each preservation wrapper has exactly one clip; auxiliary expansion
        # is not summed across distinct serial wrapper outputs.
        sequence_references.extend({index} for index in orphans)
    maximum_frames, maximum_samples, neutral = 0, 0, 0
    auxiliary = {}
    for index in references:
        p = anim_table + index * anim_stride
        frames = _count(r.i32(p + 16))
        if frames < 1:
            raise AnimationError('preflight animation has invalid frame count')
        rules = _count(r.i32(p + studio('animdesc_ikrule_count', version)), r)
        movement = bool(r.i32(p + 28)) if version == 53 else bool(r.i32(p + 32)) if version == 52 else False
        auxiliary[index] = (rules, frames * (rules * 6 + (4 if movement else 0)))
        if r.i32(p + 12) & 32:
            neutral += 1
            continue
        samples = frames * bones
        if samples > 16000000:
            raise AnimationError('animation sample resource budget exceeded')
        maximum_frames, maximum_samples = max(maximum_frames, frames), max(maximum_samples, samples)
    maximum_auxiliary, maximum_rules = 0, 0
    for refs in sequence_references:
        rules = sum(auxiliary[index][0] for index in refs)
        scalars = sum(auxiliary[index][1] for index in refs)
        if scalars * 8 > OUTPUT_BUDGET_MAX:
            raise AnimationError('animation auxiliary expansion resource budget exceeded')
        maximum_auxiliary, maximum_rules = max(maximum_auxiliary, scalars), max(maximum_rules, rules)
    return {
        'source_bytes': r.size,
        'bone_count': bones,
        'selected_sequence_count': len(selected),
        'referenced_animation_count': authored_references,
        'unreferenced_animation_count': len(orphans),
        'admitted_animation_count': len(references),
        'allzeros_animation_count': neutral,
        'maximum_non_allzeros_frames': maximum_frames,
        'maximum_bone_frames': maximum_samples,
        'maximum_auxiliary_scalars': maximum_auxiliary,
        'maximum_ik_rules': maximum_rules,
        'estimated_peak_decode_bytes': maximum_samples * 192 + maximum_auxiliary * 32 + maximum_rules * 2048,
        'estimate_basis': 'Conservative 192 bytes per expanded bone-frame, 32 per auxiliary scalar and 2048 per IK rule; constant tracks overestimated; not measured allocation.',
    }


def adapt_s3_slide_sequences(sequences, node_names, *, viewmodel):
    """Return a semantic S3 two-handed slide selector, with independent motion.

    node_names is ordered by the rig's one-based node IDs. Existing transitions
    must be remapped by sequence identity when the final rig list is sorted.
    """
    import copy

    if not viewmodel:
        return list(sequences)
    positive = lambda seq: [(n, neg) for n, neg in seq.modifiers]
    if any(
        seq.activity_name == 'ACT_VM_RAISE_FROM_SPRINT' and ('sliding', False) in positive(seq) for seq in sequences
    ):
        return list(sequences)
    candidates = [
        s
        for s in sequences
        if s.activity_name == 'ACT_VM_ONEHANDED_RAISE_FROM_SPRINT' and positive(s) == [('sliding', False)]
    ]
    if not candidates:
        return list(sequences)
    if len(candidates) != 1 or node_names.count('twohanded') != 1:
        raise AnimationError("ambiguous S3 sliding activity/node contract")
    node = node_names.index('twohanded') + 1
    ordinary = [
        s
        for s in sequences
        if s.activity_name == 'ACT_VM_RAISE_FROM_SPRINT'
        and not s.modifiers
        and s.scalars.get(112) == node
        and s.scalars.get(116) == node
    ]
    if not ordinary:
        raise AnimationError("missing ordinary two-handed sprint transition contract")
    clone = copy.deepcopy(candidates[0])
    clone.name += '_s3_twohanded_slide'
    if any(seq.name == clone.name for seq in sequences):
        raise AnimationError("generated slide label already exists")
    clone.activity_name = 'ACT_VM_RAISE_FROM_SPRINT'
    # Engine activity IDs are reset so activity name lookup supplies the target ID.
    clone.scalars[16] = 0
    clone.scalars[112] = clone.scalars[116] = node
    return list(sequences) + [clone]
