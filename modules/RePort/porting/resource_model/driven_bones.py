"""Bones that only 1 of 2 related bodies has, moved in the clips of the other by the bones that do the same work there.

A body that takes the clips of its counterpart keeps still where it has bones the counterpart lacks: no clip turns them. A
hatch is such a part, with other hinges on every body. Each of these bones is a hinge: its place, its axis and how far it
opens come from the body and the clips of its own game, and when it opens comes from the clip.
"""

import math
import struct

from .animations import (
    _legacy_section, _quaternion_euler, _quaternion_from_euler, _quaternion_product, decode_source_frame_section,
)
from .binary import FormatError
from .format_profiles import field_max, studio
from .geometry import unpack
from .source_sequences import _append, _finish, _text, sequences

STILL = math.radians(0.5)  # less than this is rounding of the stored angles
TRACK_HEAD = 32
ANI_BLOCKS = 352  # in the header: their number and table
ADDITIVE, ALL_ZEROS, FRAME_MAJOR = 4, 32, 64
RAW_ROTATION, NO_ROTATION = 4, 16
TURN_STEP = 2 * math.pi / field_max('h')  # Euler angles minus those of the rest pose


def bone_names(data):
    version = unpack(data, 'i', 4)[0]
    count, table = unpack(data, '2i', 156 + studio('header_shift', version))
    return [_text(data, at + unpack(data, 'i', at)[0]) for at in range(table, table + count * studio('bone_stride', version), studio('bone_stride', version))]


class Library:
    """The animations of a Source model, with the turns of single bones. ani: its file of frames, when it has one."""

    def __init__(self, data, ani=None):
        self.data, self.ani, self._blocks = data, ani, {}
        self.version = unpack(data, 'i', 4)[0]
        shift = studio('header_shift', self.version)
        self.count, self.table = unpack(data, '2i', 156 + shift)
        self.stride, self.names = studio('bone_stride', self.version), bone_names(data)
        self.index = {name.casefold(): i for i, name in enumerate(self.names)}
        total, table = unpack(data, '2i', studio('localanim_pair', self.version))
        self.animations = [table + i * studio('animdesc_stride', self.version) for i in range(total)]
        self.clips = {}
        number, table = unpack(data, '2i', studio('localseq_pair', self.version))
        for i, (name, _) in enumerate(sequences(data)):
            base = table + i * studio('seqdesc_stride', self.version)
            blends, at = unpack(data, '2i', base + 56)
            self.clips.setdefault(name.casefold(), [self.animations[x] for x in unpack(data, f'{blends}h', base + at)] if blends else [])

    def bone(self, name):
        """The place in the file of the bone's record."""
        return self.table + self.index[name.casefold()] * self.stride

    def rest(self, name):
        return unpack(self.data, '4f', self.bone(name) + 44)

    def flags(self, animation):
        return unpack(self.data, 'i', animation + 12)[0]

    def _block(self, number):
        """The part of the file of frames with this number; 0 is the model."""
        if not number:
            return self.data
        if number not in self._blocks:
            count, table = unpack(self.data, '2i', ANI_BLOCKS + studio('header_shift', self.version))
            if self.ani is None or not 0 < number < count:
                raise FormatError('The file with the frames of this animation is absent, or has no such part')
            start, end = unpack(self.data, '2i', table + number * 8)
            self._blocks[number] = self.ani[start:end]
        return self._blocks[number]

    def sections(self, animation):
        """(place of the field that names the data, number of its block, the data or None, first frame, frames to read) of each part of an animation."""
        frames = unpack(self.data, 'i', animation + 16)[0]
        at, table, field, step = (32, 52, 0, 4) if self.version == 53 else (56, 80, 4, 8)
        start, interval = unpack(self.data, '2i', animation + table)
        rows = [(animation + at, 0, frames)]
        if interval:
            parts = [(first, min(interval + 1, frames - first)) for first in range(0, frames, interval)]
            # The last frame is there once more, on its own: the game reads it from there.
            rows = [(animation + start + step * i + field, *part) for i, part in enumerate([*parts, (frames - 1, 1)])]
        for place, first, count in rows:
            block = 0 if self.version == 53 else unpack(self.data, 'i', place - 4)[0]
            offset = unpack(self.data, 'i', place)[0]
            yield place, block, offset if block else animation + offset if offset else None, first, count

    def chain(self, start, block=0):
        """[(bone, place)] of the tracks from start."""
        rows, data = [], self._block(block)
        bone_at, step_at, kind = (4, 28, 'i') if self.version == 53 else (0, 2, 'h')
        while start is not None:
            bone, step = data[start + bone_at], unpack(data, kind, start + step_at)[0]
            if bone < self.count:
                rows.append((bone, start))
            start = start + step if step else None
        return rows

    def _one_track(self, block, at, count, additive, decoded):
        """Read 1 track, from a copy of what it can reach: its values start within a 16 bit offset. Its link to the next one is cut."""
        reach = at + TRACK_HEAD + field_max('H') + 2 * struct.calcsize('h') * count
        copy = bytearray(self._block(block)[at:reach])
        link = slice(28, 32) if self.version == 53 else slice(2, 4)
        copy[link] = bytes(link.stop - link.start)
        _legacy_section(bytes(copy), 0, count, self.version, self.count, self.table, additive, self.data, source_samples=decoded)

    def rotations(self, animation, names):
        """{bone: its rotation from its parent in every frame} of those that this animation turns."""
        frames, wanted, found = unpack(self.data, 'i', animation + 16)[0], {self.index[n.casefold()]: n for n in names if n.casefold() in self.index}, {}
        flags = self.flags(animation)
        if flags & ALL_ZEROS or not wanted:
            return {}
        for _, block, start, first, count in self.sections(animation):
            decoded = {}
            if start is None:
                continue
            if self.version != 53 and flags & FRAME_MAJOR:
                poses = [{'position': unpack(self.data, '3f', at + 32), 'quaternion': unpack(self.data, '4f', at + 44), 'scale': (1.0, 1.0, 1.0)}
                         for at in range(self.table, self.table + self.count * self.stride, self.stride)]
                decoded = decode_source_frame_section(self._block(block), start, count, self.version, self.count, rest_pose=poses, additive=bool(flags & ADDITIVE))
            else:
                for bone, at in self.chain(start, block):
                    if bone in wanted:
                        self._one_track(block, at, count, bool(flags & ADDITIVE), decoded)
            for bone, name in wanted.items():
                if turned := decoded.get(bone, {}).get('rotation'):
                    found.setdefault(name, [self.rest(name)] * frames)[first : first + count] = map(_quaternion_from_euler, turned)
        return found


def _turn(rotation, rest):
    """The turn from rest to rotation around the axes of the parent: (axis times the sine of half of it, its cosine)."""
    x, y, z, w = _quaternion_product(rotation, (-rest[0], -rest[1], -rest[2], rest[3]))
    return (x, y, z, w) if w >= 0 else (-x, -y, -z, -w)


def _angle(turn):
    return 2 * math.atan2(math.hypot(*turn[:3]), turn[3])


def hinge(clips, rest):
    """The axis that most of these rotations turn around, on the side of the largest. None when nothing turns."""
    turns = [turn for clip in clips for rotation in clip if _angle(turn := _turn(rotation, rest)) > STILL]
    if not turns:
        return None
    widest = max(turns, key=_angle)
    total = [0.0, 0.0, 0.0]
    for turn in turns:
        side = 1 if sum(a * b for a, b in zip(turn, widest[:3])) >= 0 else -1
        total = [a + side * b for a, b in zip(total, turn)]
    size = math.hypot(*total)
    return tuple(a / size for a in total)


def opening(clip, rest, axis):
    """How far the hinge is turned in each frame. A turn past half a circle goes on, and does not start again from behind."""
    found, last = [], 0.0
    for rotation in clip:
        turn = _turn(rotation, rest)
        angle = 2 * math.atan2(sum(a * b for a, b in zip(turn, axis)), turn[3])
        angle += 2 * math.pi * round((last - angle) / (2 * math.pi))
        found.append(angle)
        last = angle
    return found


def _turned(rest, axis, angle):
    half = math.sin(angle / 2)
    return _quaternion_product((*(a * half for a in axis), math.cos(angle / 2)), rest)


def own_hinge(libraries, bone, clips):
    """(axis, least, most) of a bone in the clips of its own game: those of these names, or all when none of them turns it."""
    for wanted in (clips, None):
        moved, rest = [], None
        for library in libraries:
            if bone.casefold() not in library.index:
                continue
            rest = library.rest(bone)
            for animation in dict.fromkeys(a for name, rows in library.clips.items() if wanted is None or name in wanted for a in rows):
                if not library.flags(animation) & ADDITIVE:
                    moved += library.rotations(animation, [bone]).values()
        if moved and (axis := hinge(moved, rest)):
            angles = [angle for clip in moved for angle in opening(clip, rest, axis)]
            return axis, min(0.0, *angles), max(0.0, *angles)
    return None


def _samples(values):
    """Numbers as runs: how many are written, how many frames they last, then the numbers. The last one is held."""
    out, at, most = bytearray(), 0, field_max('B')
    while at < len(values):
        written = 1
        while at + written < len(values) and written < most and values[at + written : at + written + 3] != [values[at + written - 1]] * 3:
            written += 1
        held = written
        while at + held < len(values) and held < most and values[at + held] == values[at + written - 1]:
            held += 1
        out += struct.pack(f'<2B{written}h', written, held, *values[at : at + written])
        at += held
    return bytes(out)


def _track(bone, rotations, rest_euler):
    """A track of version 53 that only turns the bone, or none when it stays at rest."""
    axes = [[round((angle - base + math.pi) % (2 * math.pi) / TURN_STEP - math.pi / TURN_STEP) for angle in column]
            for column, base in zip(zip(*map(_quaternion_euler, rotations)), rest_euler)]
    if not any(map(any, axes)):
        return None
    head, runs, offsets = bytearray(TRACK_HEAD), bytearray(), []
    for axis in axes:
        offsets.append(24 + len(runs) if any(axis) else 0)
        runs += _samples(axis) if any(axis) else b''
    if max(offsets) > field_max('H'):
        raise FormatError('An animation is too long for the track of a driven bone')
    struct.pack_into('<3H', head, 8, *offsets)
    struct.pack_into('<B', head, 4, bone)
    return bytes(head + runs)


class DrivenBone:
    """A bone of a body for clips that lack it. by: the bones of those clips that turn it; the one turned furthest counts."""

    def __init__(self, bone, by, body, own, clips):
        self.name, self.by = bone, by
        self.record = body.data[body.bone(bone) : body.bone(bone) + body.stride]
        parent = unpack(self.record, 'i', 4)[0]
        self.parent = body.names[parent] if parent >= 0 else None
        self.surface = _text(body.data, body.bone(bone) + unpack(self.record, 'i', 176)[0]) if body.version == 52 else ''
        self.rest, self.version = body.rest(bone), body.version
        self.range = own_hinge(own, bone, clips)


def turned_clips(libraries, bones):
    """The names of the clips in which 1 of these bones turns."""
    found = set()
    for library in libraries:
        for name, animations in library.clips.items():
            for animation in animations:
                if not library.flags(animation) & ADDITIVE and any(
                    _angle(_turn(rotation, library.rest(bone))) > STILL for bone, rows in library.rotations(animation, bones).items() for rotation in rows
                ):
                    found.add(name)
    return found


def axes_of(libraries, bones):
    """{bone: its axis in the clips of all these libraries}."""
    found = {}
    for bone in bones:
        moved, rest = [], None
        for library in libraries:
            if bone.casefold() in library.index:
                rest = library.rest(bone)
                moved += [row for a in library.animations if not library.flags(a) & ADDITIVE for row in library.rotations(a, [bone]).values()]
        if moved and (axis := hinge(moved, rest)):
            found[bone] = axis
    return found


def _with_bones(library, drives):
    """The library with a record for each of these bones. Returns (file, {bone: number})."""
    data, out = library.data, bytearray(library.data)
    fresh = [drive for drive in drives if drive.name.casefold() not in library.index]
    numbers = {drive.name: library.index[drive.name.casefold()] for drive in drives if drive not in fresh}
    count = library.count + len(fresh)
    table = _append(out, data[library.table : library.table + library.count * library.stride] + bytes(library.stride * len(fresh)))
    moved = library.table - table
    for at in range(table, table + library.count * library.stride, library.stride):
        for field in (0, 192, 200):  # name, procedure, surface
            if place := unpack(out, 'i', at + field)[0]:
                struct.pack_into('<i', out, at + field, place + moved)
    for number, drive in enumerate(fresh, library.count):
        if drive.version != 52:
            raise FormatError(f'A bone of a version {drive.version} model cannot be given to other clips')
        if drive.parent is not None and drive.parent.casefold() not in library.index:
            raise FormatError(f'The clips have no bone {drive.parent}, which carries {drive.name}')
        at, numbers[drive.name] = table + number * library.stride, number
        record = bytearray(library.stride)
        record[8:84] = drive.record[8:72] + drive.record[188:200]
        record[84:120] = drive.record[72:96] + drive.record[200:212]
        record[120:184] = drive.record[96:160]
        record[184:212] = drive.record[160:188]
        struct.pack_into('<2i', record, 188, 0, 0)  # what moves it here is the clip
        struct.pack_into('<i', record, 4, library.index[drive.parent.casefold()] if drive.parent is not None else -1)
        struct.pack_into('<H', record, 212, field_max('H'))
        out[at : at + library.stride] = record
        for field, text in ((0, drive.name), (200, drive.surface)):
            struct.pack_into('<i', out, at + field, _append(out, text.encode('utf-8', 'surrogateescape') + b'\0') - at)
    for number in numbers.values():
        struct.pack_into('<3f', out, table + number * library.stride + studio('bone_rotscale', library.version), *[TURN_STEP] * 3)
    struct.pack_into('<2i', out, 156 + studio('header_shift', library.version), count, table)
    return out, numbers


def _weigh(library, out, drives, numbers):
    """In every sequence a driven bone counts as much as the bone that turns it."""
    total, table = unpack(library.data, '2i', studio('localseq_pair', library.version))
    lists = {}
    for base in range(table, table + total * studio('seqdesc_stride', library.version), studio('seqdesc_stride', library.version)):
        if not (at := unpack(library.data, 'i', base + 156)[0]):
            continue
        weights = list(unpack(library.data, f'{library.count}f', base + at))
        weights += [0.0] * (max(numbers.values()) + 1 - library.count)
        for drive in drives:
            weights[numbers[drive.name]] = max(weights[library.index[bone.casefold()]] for bone in drive.by if bone.casefold() in library.index)
        packed = struct.pack(f'<{len(weights)}f', *weights)
        if packed not in lists:
            lists[packed] = _append(out, packed)
        struct.pack_into('<i', out, base + 156, lists[packed] - base)


def drive_bones(data, drives, axes):
    """The library with these bones in its clips, each turned when the bones that drive it are, or the same data when none is.

    axes: see axes_of. Additive clips stay as they are.
    """
    library = Library(data)
    drives = [drive for drive in drives if drive.range and any(bone.casefold() in library.index for bone in drive.by)]
    if not drives:
        return data
    if library.version != 53:
        raise FormatError(f'Bones cannot be given to the clips of a version {library.version} model')
    bones = sorted({bone for drive in drives for bone in drive.by if bone in axes} | {drive.name for drive in drives})
    if not turned_clips([library], bones):
        return data
    out, numbers = _with_bones(library, drives)
    _weigh(library, out, drives, numbers)
    places = {number: drive for drive in drives if (number := numbers[drive.name]) is not None}
    done = {}
    for animation in library.animations:
        flags = library.flags(animation)
        if flags & (ADDITIVE | ALL_ZEROS):
            continue
        frames = unpack(data, 'i', animation + 16)[0]
        moving = {bone: opening(rows, library.rest(bone), axes[bone]) for bone, rows in library.rotations(animation, [b for b in bones if b in axes]).items()}
        poses = {}
        for number, drive in places.items():
            axis, least, most = drive.range
            columns = [moving[bone] for bone in drive.by if bone in moving]
            if columns:
                poses[number] = [_turned(drive.rest, axis, max(least, min(most, max(row, key=abs)))) for row in zip(*columns)]
        for place, _, start, first, count in library.sections(animation):
            kept = [at for bone, at in library.chain(start) if bone not in places]
            if start in done:
                raise FormatError('Animations that share their tracks cannot be given other bones')
            if start is not None:
                done[start] = True
            for number, rows in poses.items():
                if track := _track(number, rows[first : first + count], unpack(places[number].record, '3f', 60)):
                    kept.append(_append(out, track))
            for at, following in zip(kept, [*kept[1:], 0]):
                struct.pack_into('<i', out, at + 28, following - at if following else 0)
            struct.pack_into('<i', out, place, kept[0] - animation if kept else 0)
    return _finish(out, studio('header_shift', library.version))
