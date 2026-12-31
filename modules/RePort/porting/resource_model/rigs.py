"""Original bounded studio skeleton conversion; see docs/rig-format-evidence.md."""

from dataclasses import dataclass
import itertools
import math
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from .format_profiles import studio, studio_shift_from, field_max


def _bone_index_limit():
    """Bone count admitted by the vertex bone-index field (count of distinct index values)."""
    return field_max(studio('bone_index_format', '*')) + 1


class RigError(ValueError):
    pass


def _get(data, fmt, at):
    n = struct.calcsize('<' + fmt)
    if at < 0 or at + n > len(data):
        raise RigError(f'Rig read outside input at 0x{at:x} ({n} bytes)')
    return struct.unpack_from('<' + fmt, data, at)


def _raw(data, at, n):
    if at < 0 or n < 0 or at + n > len(data):
        raise RigError(f'Rig range outside input: 0x{at:x}+{n}')
    return bytes(data[at : at + n])


def _text(data, at):
    if at < 0 or at >= len(data):
        raise RigError(f'String outside input: 0x{at:x}')
    end = data.find(b'\0', at)
    if end < 0:
        raise RigError(f'Unterminated string at 0x{at:x}')
    return bytes(data[at:end])


def _relative_text(data, base, field):
    (offset,) = _get(data, 'i', base + field)
    return _text(data, base + offset) if offset else b''


@dataclass
class Bone:
    name: bytes
    surface: bytes
    target_record: bytes
    position: tuple
    rotation: tuple
    scale: tuple
    posscale: tuple
    rotscale: tuple
    scalescale: tuple
    procedure: bytes = b''
    source_collision_index: int = 0
    source_collision_count: int = 0


@dataclass
class Skeleton:
    source: bytes
    version: int
    bones: list
    name: bytes
    left_out: tuple = ()


def _native_rule(data, bone, kind, relative, bones, attachments):
    """Relocate payload fields verified by native S3 procedure dispatch."""
    if kind == 7:
        if relative:
            raise RigError('Twist slave has unexpected stored procedure data')
        return b''
    if not relative:
        raise RigError(f'Procedure type {kind} requires a stored descriptor')
    at = bone + relative

    def bone_ref(value):
        if not 0 <= value < bones:
            raise RigError(f'Procedure type {kind}: bone reference {value} outside skeleton')

    def finite(offset, count):
        if not all(math.isfinite(v) for v in _get(data, f'{count}f', offset)):
            raise RigError(f'Procedure type {kind}: nonfinite descriptor values')

    if kind == 1:
        control, axis = _get(data, 'ii', at)
        bone_ref(control)
        if not 0 <= axis <= 2:
            raise RigError('Axis-interpolation procedure axis outside0..2')
        finite(at + 8, 42)
        return _raw(data, at, 176)
    if kind == 2:
        control, count, offset = _get(data, 'iii', at)
        bone_ref(control)
        if not 1 <= count <= 64:
            raise RigError('Quaternion-interpolation trigger count outside verified1..64 profile')
        records = _raw(data, at + offset, count * 48)
        finite(at + offset, count * 12)
        return struct.pack('<iii', control, count, 12) + records
    if kind in (3, 4):
        parent, aim = _get(data, 'ii', at)
        bone_ref(parent)
        if kind == 3:
            bone_ref(aim)
        elif not 0 <= aim < attachments:
            raise RigError('Aim-at-attachment procedure index outside preserved attachment table')
        finite(at + 8, 9)
        return _raw(data, at, 44)
    if kind == 6:
        header = bytearray(_raw(data, at, 48))
        parent = _get(data, 'i', at + 16)[0]
        child, count, offset = _get(data, 'iii', at + 36)
        bone_ref(parent)
        bone_ref(child)
        if count < 0 or count > _bone_index_limit():
            raise RigError('Twist target count exceeds the bone-index field width')
        finite(at + 4, 3)
        finite(at + 20, 4)
        records = _raw(data, at + offset, count * 36) if count else b''
        for i in range(count):
            bone_ref(_get(data, 'i', at + offset + i * 36)[0])
            finite(at + offset + i * 36 + 4, 8)
        struct.pack_into('<i', header, 44, 48 if count else 0)
        return bytes(header) + records
    raise RigError(f'Unknown native procedure type {kind}')


def parse_skeleton(data, source_version=None, *, animation_bank=False):
    data = bytes(data)
    if data[:4] != b'IDST':
        raise RigError('Expected IDST studio model/rig')
    (version,) = _get(data, 'i', 4)
    if source_version is not None and version != source_version:
        raise RigError(f'Input version {version} does not match requested {source_version}')
    if version not in (48, 49, 52, 53, 54):
        raise RigError(
            f'Skeleton version {version} unsupported; select Source48/49, TF|1 52, TF|2 53 or Apex Season 3 54'
        )
    actual_version = version
    if animation_bank and actual_version != 54:
        raise RigError('animation_bank cleanup requires an explicitly selected actual S3 RRIG54 input')
    # Versions48 and49 share the verified physical header/bone declarations.
    # Dispatch the layout explicitly; retain the original input version and bytes.
    version = 49 if version in (48, 52) else version
    shift = studio_shift_from(54, version)
    count, start = _get(data, 'ii', 160 - shift)
    if not 0 <= count <= _bone_index_limit():
        raise RigError(f'The file says it has {count} bones; a model can have {_bone_index_limit()} at most')
    stride = studio('bone_stride', version)
    _raw(data, start, count * stride)
    bones, left_out = [], []
    controllers = actual_version != 54 and _get(data, 'i', 168 - shift)[0]
    for index in range(count):
        at = start + index * stride
        record = bytearray(184)
        record[:72] = _raw(data, at, 72)
        collision_index = collision_count = 0
        if version == 49:
            record[72:84] = struct.pack('<3f', 1, 1, 1)
            record[84:148] = _raw(data, at + 96, 64)
            record[148:176] = _raw(data, at + 160, 28)
            compression = (_get(data, '3f', at + 72), _get(data, '3f', at + 84), (0.0, 0.0, 0.0))
            if actual_version == 52:
                record[72:84] = _raw(data, at + 188, 12)
                compression = (*compression[:2], _get(data, '3f', at + 200))
                if any(_raw(data, at + 212, 4)):
                    raise RigError(f'Bone {index}: nonzero Source52 reserved extension needs interpretation')
            elif any(_raw(data, at + 188, 28)):
                raise RigError(f'Bone {index}: nonzero Source49 reserved extension needs interpretation')
        elif version == 53:
            record[72:84] = _raw(data, at + 72, 12)
            record[84:148] = _raw(data, at + 120, 64)
            record[148:176] = _raw(data, at + 184, 28)
            compression = tuple(_get(data, '3f', at + x) for x in (84, 96, 108))
            collision_index, collision_count = _get(data, 'HH', at + 212)
            if collision_count:
                if collision_index == 65535 or collision_index + collision_count > 65535:
                    raise RigError(f'Bone {index}: invalid source collision range {collision_index}+{collision_count}')
                collision_base = _get(data, 'i', 460)[0]
                if collision_base <= 0:
                    raise RigError(f'Bone {index}: referenced collision range has no section table')
                _raw(data, collision_base + collision_index * 20, collision_count * 20)
            elif collision_index not in (0, 65535):
                raise RigError(f'Bone {index}: source collision index {collision_index} has zero count')
            if any(_raw(data, at + 216, 28)):
                raise RigError(f'Bone {index}: nonzero source reserved extension requires interpretation')
            # The source uint16 no-collision sentinel becomes the target's
            # signed int no-collision sentinel. No collision records are lost.
            if collision_index == 65535:
                struct.pack_into('<i', record, 180, -1)
        else:
            record[:] = _raw(data, at, 184)
            compression = ((0.0, 0.0, 0.0),) * 3
        flags, kind, proc = _get(record, 'Iii', 148)
        procedure = b''
        if kind in (1, 2, 3, 4, 6, 7):
            procedure = _native_rule(data, at, kind, proc, count, _get(data, 'i', 244 - shift)[0])
        elif kind and not (animation_bank and kind == 5):
            if kind != 5 or not proc:
                raise RigError(f'Bone {index}: procedure type {kind} requires a verified target mapping')
            if version == 54:
                procedure = _raw(data, at + proc, 124)
            else:
                (pf,) = _get(data, 'I', at + proc)
                if pf & 128:
                    # Season 3 has no boing (squash and stretch). The other movements of the bone stay.
                    pf &= ~128
                    left_out.append(_relative_text(data, at, 0).decode('utf8', 'replace'))
                if pf & ~127:
                    raise RigError(f'Bone {index}: unsupported Source jiggle flags 0x{pf:x}')
                # S3 inserts a tip-friction scalar after length and tip mass.
                procedure = (
                    struct.pack('<BBH', pf, index, 0)
                    + _raw(data, at + proc + 4, 8)
                    + b'\0' * 4
                    + _raw(data, at + proc + 12, 108)
                )
            pf, goal, *settings = _get(procedure, 'BB2x30f', 0)
            if pf & ~127 or goal >= count or not all(math.isfinite(x) for x in settings):
                raise RigError(f'Bone {index}: invalid S3 jiggle flags/goal/settings')
        if controllers:
            # Only the code of a Source game turns these bones, so their controls are left out.
            record[8:32] = b'\xff' * 24
        surfacefield = {49: 176, 53: 200, 54: 164}[version]
        bones.append(
            Bone(
                _relative_text(data, at, 0),
                _relative_text(data, at, surfacefield),
                bytes(record),
                _get(record, '3f', 32),
                _get(record, '3f', 60),
                _get(record, '3f', 72),
                *compression,
                procedure,
                collision_index,
                collision_count,
            )
        )
    for i, bone in enumerate(bones):
        (parent,) = _get(bone.target_record, 'i', 4)
        if parent < -1 or parent >= count or parent == i:
            raise RigError(f'Bone {i}: invalid parent {parent}')
        seen = {i}
        while parent >= 0:
            if parent in seen:
                raise RigError(f'Bone {i}: hierarchy cycle')
            seen.add(parent)
            (parent,) = _get(bones[parent].target_record, 'i', 4)
    if version == 49:
        name = _raw(data, 12, 64).split(b'\0', 1)[0]
        secondary = _get(data, 'i', 400)[0]
        if secondary:
            full_name = _relative_text(data, secondary, 20)
            if full_name:
                name = full_name
    else:
        name = _relative_text(data, 0, 12)
    notes = ()
    if left_out:
        notes = (f"Left out the squash and stretch of {', '.join(left_out)}: Apex Season 3 has no counterpart. The bones still jiggle.",)
    return Skeleton(data, actual_version, bones, name, notes)


BONE_CONTROLLER_STRIDE = 56  # mstudiobonecontroller_t: 6 fields and 8 unused integers


class _Append:
    def __init__(self, data):
        self.data = data

    def add(self, value):
        self.data.extend(b'\0' * (-len(self.data) % 4))
        at = len(self.data)
        self.data.extend(value)
        return at

    def patch(self, at, fmt, *values):
        struct.pack_into('<' + fmt, self.data, at, *values)

    def string(self, base, field, text):
        if text:
            at = self.add(text + b'\0')
            self.patch(base + field, 'i', at - base)
        else:
            self.patch(base + field, 'i', 0)


def seed_model54(data, source_version=None, *, rig=False, name=None, include_metadata=True, animation_bank=False):
    """Return mutable v54/S3 header+relocated skeleton/common metadata.

    Geometry and sequences are deliberately delegated to their own writers.
    Caller must set length at 80 after appending those sections.
    """
    if animation_bank and not rig:
        raise RigError('Animation-bank cleanup cannot be used for a model output')
    sk = parse_skeleton(data, source_version, animation_bank=animation_bank)
    source = sk.source
    version = 49 if sk.version in (48, 52) else sk.version
    delta = studio_shift_from(54, version)
    # These are independent collision structures, not the external PHY payload.
    # Native bone+180 selects a BVH4 group; Source53's range selects convex
    # section headers, and the old per-triangle tree is BVH2. Copying indexes
    # without rebuilding their referenced structure would create dangling links.
    if not rig and sk.version == 52:
        secondary = _get(source, 'i', 400)[0]
        if secondary and any(_get(source, '3i', secondary + 36)):  # Callers that map or omit the tree clear these.
            raise RigError(
                'Source52 secondary-header per-triangle BVH2 collision (counts at hdr2+0x24/0x28/0x2c) requires a verified BVH4 geometry conversion; external PHY preservation does not preserve this tree'
            )
    elif not rig and sk.version == 53:
        if any(_get(source, '3i', 412)):
            raise RigError(
                'Source53 per-triangle BVH2 collision (counts at 0x19c/0x1a0/0x1a4) requires a verified BVH4 geometry conversion; external PHY preservation does not preserve this tree'
            )
        collision_offset, static_count = _get(source, '2i', 460)
        if collision_offset or static_count:
            from .collision import parse_source53_collision, CollisionError

            try:
                embedded_collision = parse_source53_collision(source)
            except CollisionError as exc:
                raise RigError(f'Source53 embedded convex collision is malformed: {exc}') from exc
            if embedded_collision.sections:
                raise RigError(
                    'Source53 embedded convex collision sections (offset at 0x1cc, static count at 0x1d0) require geometry conversion and per-bone range mapping to native BVH4; direct index relocation is insufficient'
                )
    elif not rig and sk.version == 54 and _get(source, 'i', 532)[0]:
        raise RigError(
            'S3 input contains embedded BVH4 collision; relocating its complete referenced geometry is required before rewriting this model or rig'
        )
    if (
        rig
        and sk.version == 54
        and _get(source, 'i', 532)[0]
        and any(_get(b.target_record, 'i', 180)[0] >= 0 for b in sk.bones)
    ):
        raise RigError(
            'S3 rig output would retain per-bone BVH references after excluding model collision geometry; a verified rig-specific binding policy is required'
        )
    if sk.version == 53 and any(b.source_collision_count for b in sk.bones):
        raise RigError(
            'Source53 per-bone collision ranges require complete native BVH binding before writing a model or rig'
        )
    out = bytearray(548)
    w = _Append(out)
    out[:12] = b'IDST' + struct.pack('<ii', 54, 0 if rig else _get(source, 'i', 8)[0])
    out[84:160] = _raw(source, 84 - delta, 76)
    mass_at = {49: 328, 53: 332, 54: 336}[version]
    out[336:344] = _raw(source, mass_at, 8)
    out[200:204] = _raw(source, 200 - delta, 4)
    if version == 54:
        for lo, hi in ((360, 388), (496, 520)):
            out[lo:hi] = _raw(source, lo, hi - lo)
    elif version == 53:
        out[360:368] = _raw(source, 356, 8)
        out[380:388] = _raw(source, 372, 8)
    else:
        out[360:364] = _raw(source, 376, 4)
        out[380:388] = _raw(source, 392, 8)
        if sk.version == 52:
            out[364:368] = _raw(source, 380, 4)
    # Native model loading resolves surface names only when header+384 is zero.
    # Source cache IDs belong to another catalog and must not suppress lookup.
    if sk.version in (48, 49, 52, 53):
        w.patch(384, 'i', 0)
    actual_name = (name.encode('utf8') if isinstance(name, str) else name) or sk.name
    out[16:80] = actual_name[-63:].ljust(64, b'\0')
    w.string(0, 12, actual_name)
    w.patch(160, 'ii', len(sk.bones), w.add(b''.join(b.target_record for b in sk.bones)))
    start = _get(out, 'i', 164)[0]
    procedural = []
    for i, bone in enumerate(sk.bones):
        at = start + i * 184
        w.string(at, 0, bone.name)
        w.string(at, 164, bone.surface)
        if sk.version in (48, 49, 52, 53):
            w.patch(at + 172, 'i', 0)
        if bone.procedure or (animation_bank and _get(bone.target_record, 'i', 152)[0] == 5):
            kind = _get(bone.target_record, 'i', 152)[0]
            if rig and kind == 5:
                flags = _get(out, 'I', at + 148)[0]
                w.patch(at + 148, 'Iii', flags & ~4, 0, 0)
            else:
                proc = w.add(bone.procedure)
                w.patch(at + 156, 'i', proc - at)
                if kind == 5 and _get(bone.target_record, 'I', 148)[0] & 4:
                    procedural.append(i)
    if procedural:
        if len(procedural) > 128:
            raise RigError('More than 128 procedures exceed signed S3 lookup slots')
        table = w.add(bytes(procedural))
        slots = {v: i for i, v in enumerate(procedural)}
        inverse = w.add(bytes(slots.get(i, 255) for i in range(len(sk.bones))))
        w.patch(408, 'iii', len(procedural), table, inverse)
    order = sorted(range(len(sk.bones)), key=lambda i: sk.bones[i].name.lower())
    w.patch(356, 'i', w.add(bytes(order)))
    if include_metadata:
        _metadata(sk, w)
    w.patch(80, 'i', len(out))
    return out


CRITICAL_BOXES = re.compile(rb'"?crit_data"?\s*\{([^{}]*)\}', re.I)
CRITICAL_BOX = re.compile(rb'"?hitbox\d+"?\s+"?(\d+)"?', re.I)


def critical_boxes(keyvalues):
    """The numbers of the weak spots in the first hitbox set. Titanfall 1 lists them in the key values of the model; later
    versions have a flag in each box instead."""
    return {int(box) for block in CRITICAL_BOXES.findall(keyvalues) for box in CRITICAL_BOX.findall(block)}


def _turned_box(raw):
    """(low, high) of the box around a turned box or a capsule of a version 49 hitbox; None for a plain box.

    Season 3 hitboxes are plain boxes along the axes of their bone. raw is the 68-byte source record.
    """
    low, high = _get(raw, '3f', 8), _get(raw, '3f', 20)
    pitch, yaw, roll, radius = _get(raw, '4f', 36)
    if not all(map(math.isfinite, (*low, *high, pitch, yaw, roll, radius))):
        raise RigError('Hitbox with invalid numbers')
    radius = max(radius, 0.0)
    if not (pitch or yaw or roll or radius):
        return None
    # A capsule runs between its 2 points; a box has 8 corners.
    points = [low, high] if radius else list(itertools.product(*zip(low, high)))
    (sp, cp), (sy, cy), (sr, cr) = ((math.sin(math.radians(a)), math.cos(math.radians(a))) for a in (pitch, yaw, roll))
    rows = (
        (cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy),
        (cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy),
        (-sp, sr * cp, cr * cp),
    )
    axes = [[sum(k * v for k, v in zip(row, point)) for point in points] for row in rows]
    return tuple(min(axis) - radius for axis in axes), tuple(max(axis) + radius for axis in axes)


def reshaped_hitboxes(data):
    """How many hitboxes of a source model are turned boxes or capsules."""
    if _get(data, 'i', 4)[0] != 49:
        return 0
    count, sets = _get(data, 'ii', 172)
    found = 0
    for at in range(sets, sets + 12 * count, 12):
        boxes, relative = _get(data, 'ii', at + 4)
        found += sum(_turned_box(_raw(data, at + relative + 68 * i, 68)) is not None for i in range(boxes))
    return found


def check_metadata(skeleton):
    """Read the hitboxes, attachments, IK, poses and controllers of a source model as its conversion does, without a result.

    A file that says it has more of them than it holds is refused here, before a port starts.
    """
    if skeleton.version != 54:
        version = 49 if skeleton.version in (48, 52) else skeleton.version
        field = 168 - studio_shift_from(54, version)
        count, at = _get(skeleton.source, 'ii', field)
        if count < 0 or count and (at < 0 or at + count * BONE_CONTROLLER_STRIDE > len(skeleton.source)):
            raise RigError(f'Bone controllers: the file has no room for {count} records')
    _metadata(skeleton, _Append(bytearray(548)))


def _metadata(sk, w):
    data = sk.source
    version = 49 if sk.version in (48, 52) else sk.version
    d = studio_shift_from(54, version)

    def room(at, count, stride, what):
        if count < 0 or count and (at < 0 or at + count * stride > len(data)):
            raise RigError(f'{what}: the file has no room for {count} records')

    def pair(target, source, stride):
        n, at = _get(data, 'ii', source)
        room(at, n, stride, f'Metadata at 0x{source:x}')
        raw = _raw(data, at, n * stride) if n else b''
        dest = w.add(raw)
        w.patch(target, 'ii', n, dest if n else 0)
        return n, at, dest

    n, src = _get(data, 'ii', 176 - d)
    room(src, n, 12, 'Hitbox sets')
    dst = w.add(b'\0' * (12 * n))
    w.patch(176, 'ii', n, dst if n else 0)
    critical = set()
    if version == 49:
        text, size = _get(data, 'ii', studio('keyvalues_pair', version))
        critical = critical_boxes(_raw(data, text, size)) if size > 0 else critical
    for i in range(n):
        a = src + i * 12
        b = dst + i * 12
        _, count, relative = _get(data, 'iii', a)
        room(a + relative, count, studio('hitbox_stride', version), f'Hitbox set {i}')
        boxes = w.add(b'\0' * (44 * count))
        w.patch(b + 4, 'ii', count, boxes - b if count else 0)
        w.string(b, 0, _relative_text(data, a, 0))
        if i == 0 and critical and max(critical) >= count:
            raise RigError(f'The weak spot {max(critical)} is not one of the {count} hitboxes')
        for j in range(count):
            x = a + relative + j * studio('hitbox_stride', version)
            y = boxes + j * 44
            w.data[y : y + 36] = _raw(data, x, 36)
            bone_index = _get(data, 'i', x)[0]
            if bone_index < 0 or bone_index >= len(sk.bones):
                raise RigError(f'Hitbox {i}/{j}: invalid bone {bone_index}')
            if version != 49:
                w.data[y + 36 : y + 40] = _raw(data, x + 36, 4)
                w.string(y, 40, _relative_text(data, x, 40))
            elif i == 0 and j in critical:
                w.data[y + 36 : y + 40] = struct.pack('<i', 1)
            if version != 54:
                reserved = studio('hitbox_reserved', version)
                if version == 49:
                    reserved = 52
                    if turned := _turned_box(_raw(data, x, 68)):
                        w.data[y + 8 : y + 32] = struct.pack('<6f', *turned[0], *turned[1])
                if any(_raw(data, x + reserved, 68 - reserved)):
                    raise RigError(
                        f'Hitbox {i}/{j}: unknown data after the box'
                    )
            w.string(y, 32, _relative_text(data, x, 32))
    # Source auxiliary fields move by 4 beyond its stripped flex-descriptor slot.
    iksrc = studio('ikchain_pair', version)
    posesrc = studio('localposeparam_pair', version)
    locksrc = studio('ikautoplaylock_pair', version)
    # Source49/53 attachments have 32 reserved bytes beyond the 60-byte v8 record.
    n, src = _get(data, 'ii', 244 - d)
    room(src, n, studio('ikchain_stride', version), 'Attachments')
    dst = w.add(b'\0' * (60 * n))
    w.patch(244, 'ii', n, dst if n else 0)
    for i in range(n):
        a = src + i * studio('ikchain_stride', version)
        b = dst + i * 60
        _raw(data, a, 60)
        bone_index = _get(data, 'i', a + 8)[0]
        if bone_index < 0 or bone_index >= len(sk.bones):
            raise RigError(f'Attachment {i}: invalid bone {bone_index}')
        w.data[b : b + 60] = _raw(data, a, 60)
        if version != 54 and any(_raw(data, a + 60, 32)):
            raise RigError(f'Attachment {i}: nonzero reserved source fields need interpretation')
        w.string(b, 0, _relative_text(data, a, 0))
    n, src, dst = pair(308, posesrc, 20)
    for i in range(n):
        w.string(dst + i * 20, 0, _relative_text(data, src + i * 20, 0))
    # IK chain arrays must advance by each chain's own link count.
    chainstride = {49: 16, 53: 32, 54: 20}[version]
    n, src = _get(data, 'ii', iksrc)
    room(src, n, chainstride, 'IK chains')
    dst = w.add(b'\0' * (20 * n))
    w.patch(292, 'ii', n, dst if n else 0)
    for i in range(n):
        a = src + i * chainstride
        b = dst + i * 20
        _, kind, count, relative = _get(data, '4i', a)
        if count < 0 or count > _bone_index_limit():
            raise RigError(f'IK chain {i}: invalid link count')
        w.patch(b + 4, 'ii', kind, count)
        if version != 49:
            w.data[b + 16 : b + 20] = _raw(data, a + 16, 4)
        links = []
        for j in range(count):
            link = a + relative + j * studio('iklink_stride', version)
            links.append(_raw(data, link, 16))
            if version != 54 and any(_raw(data, link + 16, 12)):
                raise RigError(f'IK chain {i} link {j}: nonzero unsupported source fields')
        linkat = w.add(b''.join(links))
        w.patch(b + 12, 'i', linkat - b if count else 0)
        w.string(b, 0, _relative_text(data, a, 0))
    lock_count, lock_start = _get(data, 'ii', locksrc)
    lock_stride = studio('seqdesc_iklock_stride', version)
    room(lock_start, lock_count, lock_stride, 'IK locks')
    locks = []
    for i in range(lock_count):
        at = lock_start + i * lock_stride
        chain, position_weight, rotation_weight, flags = _get(data, 'iffi', at)
        if not 0 <= chain < n:
            raise RigError(f'Global autoplay IK lock {i}: chain {chain} outside preserved IK chains')
        if not all(math.isfinite(v) for v in (position_weight, rotation_weight)):
            raise RigError(f'Global autoplay IK lock {i}: nonfinite weight')
        if version != 54 and any(_raw(data, at + 16, 16)):
            raise RigError(f'Global autoplay IK lock {i}: nonzero source reserved fields require verified mapping')
        locks.append(_raw(data, at, 16))
    lock_output = w.add(b''.join(locks))
    w.patch(328, 'ii', lock_count, lock_output if lock_count else 0)
    incsrc = {49: 336, 53: 340, 54: 344}[version]
    if version == 54 and _get(data, 'i', incsrc)[0] == -1:
        raise RigError(
            'Packed S3 include marker -1 requires external virtual-model/ARIG ownership; raw RMDL does not provide a verified inline include string table to relocate'
        )
    n, src, dst = pair(344, incsrc, 8)
    for i in range(n):
        for field in (0, 4):
            w.string(dst + i * 8, field, _relative_text(data, src + i * 8, field))
    if version in (53, 54):
        field = studio('named100_count', version)
        n, src, dst = pair(392, field, 100)
        for i in range(n):
            w.string(dst + i * 100, 0, _relative_text(data, src + i * 100, 0))
        w.data[400:404] = _raw(data, studio('named100_trailer', version), 4)
    else:
        secondary = _get(data, 'i', 400)[0]
        if secondary:
            n, src = _get(data, 'ii', secondary)
            room(src, n, 100, 'Source bone transforms')
            payload = _raw(data, src, n * 100) if n else b''
            dst = w.add(payload)
            w.patch(392, 'ii', n, dst if n else 0)
            for i in range(n):
                w.string(dst + i * 100, 0, _relative_text(data, src + i * 100, 0))
            w.data[400:404] = _raw(data, secondary + 8, 4)
    surface = studio('surfaceprop_index', version)
    w.string(0, 316, _relative_text(data, 0, surface))


@rut_job_log.tracked('rig', name='name')
def convert_rig(data, source_version=None, *, name=None, animation_bank=False):
    sk = parse_skeleton(data, source_version, animation_bank=animation_bank)
    d = 4 if sk.version in (48, 49, 52) else 0
    # Sequence/node contracts require external conversion and cannot be erased.
    for field, label in ((192 - d, 'sequences'), (252 - d, 'transition nodes')):
        if _get(sk.source, 'i', field)[0]:
            raise RigError(
                f'Rig contains {label}; supply the sequence/transition integration before exporting standalone rig'
            )
    return bytes(seed_model54(data, source_version, rig=True, name=name, animation_bank=animation_bank))


def engine_sequence_order(paths):
    """Return the indices of paths in the order the engine searches a rig's clips.

    It searches by halves and compares ASCII letters without regard to case.
    """
    return sorted(range(len(paths)), key=lambda i: paths[i].encode('utf-8').lower())


def attach_sequences(seed, source_data, source_version, original_order, output_order):
    """Attach native S3 nodes, remapping sequence indices by original identity.

    Sequence references are external arig asset metadata (`$sequences`), so the
    caller must use exactly output_order when constructing that metadata.
    Additional generated output sequences are permitted. No stored sequence is
    permitted to disappear. Returns a copy and never changes seed or input.
    """
    data = bytes(source_data)
    source_version = 49 if source_version in (48, 52) else source_version
    if len(set(original_order)) != len(original_order) or len(set(output_order)) != len(output_order):
        raise RigError('Duplicate sequence identities prevent unambiguous transition mapping')
    positions = {identity: i for i, identity in enumerate(output_order)}
    missing = [identity for identity in original_order if identity not in positions]
    if missing:
        raise RigError(f'Sequences missing from output order: {missing[:8]}')
    if len(output_order) > field_max(studio('transition_sequence_index_format', '*')) + 1:
        raise RigError('S3 transition indices exceed their field width')
    d = studio_shift_from(54, source_version)
    count, _, names_at = _get(data, 'iii', 252 - d)
    if count < 0 or count * 4 > len(data):
        raise RigError('Invalid source transition node count')
    nodes = [_text(data, _get(data, 'i', names_at + i * 4)[0]) for i in range(count)]
    transitions = [[] for _ in range(count)]
    if source_version in (49, 53):
        n, seq_at = _get(data, 'ii', 192 - d)
        if n != len(original_order):
            raise RigError('Source sequence order length does not match studio descriptor count')
        stride = studio('seqdesc_stride', source_version)
        for i in range(n):
            entry, exit, flags = _get(data, 'iii', seq_at + i * stride + 112)
            if entry < 0 or exit < 0 or entry > count or exit > count:
                raise RigError(f'Sequence {i}: transition node outside 0..{count}')
            if entry != exit:
                if entry == 0:
                    raise RigError(f'Sequence {i}: transitioning from unspecified node zero is unsupported')
                transitions[entry - 1].append((exit, positions[original_order[i]]))
    elif source_version == 54:
        table = _get(data, 'i', 268)[0]
        for i in range(count):
            at = _get(data, 'i', table + i * 4)[0]
            n = _get(data, 'i', at)[0]
            if n < 0 or n > count * count:
                raise RigError(f'Node {i}: invalid transition count')
            for j in range(n):
                target, sequence = _get(data, 'HH', at + 4 + j * 4)
                if target > count or sequence >= len(original_order):
                    raise RigError(f'Node {i}: invalid target/sequence')
                transitions[i].append((target, positions[original_order[sequence]]))
    else:
        raise RigError(f'Unsupported transition source version {source_version}')
    out = bytearray(seed)
    w = _Append(out)
    names = w.add(b'\0' * (count * 4))
    table = w.add(b'\0' * (count * 4))
    w.patch(252, 'iiiii', count, 0, names if count else 0, 0, table if count else 0)
    for i, node in enumerate(nodes):
        name_at = w.add(node + b'\0')
        w.patch(names + i * 4, 'i', name_at)
        records = struct.pack('<i', len(transitions[i])) + b''.join(struct.pack('<HH', *row) for row in transitions[i])
        at = w.add(records)
        w.patch(table + i * 4, 'i', at)
    w.patch(192, 'ii', 0, 0)
    w.patch(80, 'i', len(out))
    return out
