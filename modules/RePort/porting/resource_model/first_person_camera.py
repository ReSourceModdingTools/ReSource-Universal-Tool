"""The camera of first person animations.

A first person animation draws the world from its camera bone. Titanfall 2 has first person moves that were never shown:
their camera bone holds the flight around the body that the third person move of the same name has, while body and hands
are right. Played as they are, they show the third person view. Such a move gets its camera back where the skeleton has
it in its rest pose: at the eyes, moving with the head.

Many cinematic moves have a camera away from the body on purpose, and the data of the animation does not tell the two apart.
The caller names the moves that its source game never showed: see pilots/first_person_moves.py.
"""

import math
from .animations import (
    AnimationError,
    _combine_sampled_chunks,
    _name,
    _quaternion_euler,
    _quaternion_from_euler,
    _quaternion_product,
    _sampled_sections,
    decode_rle_section,
    declares_viewmodel,
)
from .binary import Reader
from .format_profiles import studio, studio_shift_from

VIEW = 'camera'  # the attachment that the engine looks from
ADDITIVE = 4


def _conjugate(q):
    return -q[0], -q[1], -q[2], q[3]


def _rotate(q, v):
    x, y, z, _ = _quaternion_product(_quaternion_product(q, (*v, 0.0)), _conjugate(q))
    return x, y, z


def _compose(parent, local):
    """The place of a child in the space of its parent's parent."""
    return tuple(a + b for a, b in zip(parent[0], _rotate(parent[1], local[0]))), _quaternion_product(parent[1], local[1])


def _inside(parent, place):
    """The place in the space of the parent."""
    turn = _conjugate(parent[1])
    return _rotate(turn, tuple(a - b for a, b in zip(place[0], parent[0]))), _quaternion_product(turn, place[1])


def _chain(parents, bone):
    chain = []
    while bone >= 0:
        chain.append(bone)
        bone = parents[bone]
    return chain[::-1]


def _attached(r, version, bones):
    """The bone that the engine's view attachment is on, or None."""
    count, table = r.unpack('<2i', 244 - studio_shift_from(54, version))
    stride = studio('ikchain_stride', version)
    r.slice(table, count * stride)
    for at in range(table, table + count * stride, stride):
        if _name(r, at, 0).casefold() == VIEW:
            bone = r.i32(at + 8)
            return bone if 0 <= bone < bones else None
    return None


def _hung_camera(parents):
    """The camera of a skeleton that lacks the attachment, as that of an animation library.

    It hangs beside the body: a bone at the end of a base of its own, and nothing else is on that base.
    """
    children = {}
    for bone, parent in enumerate(parents):
        children.setdefault(parent, []).append(bone)
    found = []
    for base in (bone for root in children[-1] for bone in children.get(root, ())):
        end = base
        while len(children.get(end, ())) == 1:
            end = children[end][0]
        if end != base and end not in children:
            found.append(end)
    return found[0] if len(found) == 1 else None


def _head(rest, parents, camera):
    """The end of the limb that the camera is at in the rest pose, or None for a camera that is a part of the body."""
    places = []
    for row, parent in zip(rest, parents):
        local = row['position'], row['quaternion']
        places.append(_compose(places[parent], local) if parent >= 0 else local)
    chain = _chain(parents, camera)
    children = {}
    for bone, parent in enumerate(parents):
        children.setdefault(parent, []).append(bone)
    if len(chain) < 2 or any(len(children[bone]) > 1 for bone in chain[1:-1]) or camera in children:
        return None
    body = [bone for bone in range(len(parents)) if bone not in chain and parents[bone] >= 0]
    body = [bone for bone in body if bone in children or parents[bone] != chain[0]]  # a bare bone on the root is a mark
    if not body:
        return None
    head = min(body, key=lambda bone: math.dist(places[bone][0], places[camera][0]))
    while len(children.get(head, ())) == 1:
        head = children[head][0]
    return head


class EyeCamera:
    """The bones of 1 first person skeleton that place its camera and its head."""

    def __init__(self, rest, parents, camera, head):
        self.rest, self.parents, self.camera, self.head = rest, parents, camera, head
        self.chains = {bone: self._chain(bone) for bone in (camera, head)}
        self.bones = sorted({bone for chain in self.chains.values() for bone in chain})
        self.eyes = _inside(self._place(head, {}, 0), self._place(camera, {}, 0))
        self.reach = self._longest_way(head)

    @classmethod
    def of(cls, data):
        """The camera of a first person model of Titanfall 1 or 2, or None when the model has no such view."""
        r = Reader(data)
        version = r.i32(4)
        shift = studio('header_shift', version)
        count, table = r.unpack('<2i', 156 + shift)
        stride = studio('bone_stride', version)
        if not count or not declares_viewmodel(data):
            return None
        rest, parents = [], []
        for bone in range(count):
            at = table + bone * stride
            parents.append(r.i32(at + 4))
            rest.append(
                {'position': r.unpack('<3f', at + 32), 'quaternion': r.unpack('<4f', at + 44), 'scale': (1.0, 1.0, 1.0)}
            )
        for bone, parent in enumerate(parents):
            if parent >= bone:
                raise AnimationError('a bone comes before its parent')
        camera = _attached(r, version, count)
        if camera is None:
            camera = _hung_camera(parents)
        head = None if camera is None else _head(rest, parents, camera)
        return None if head is None else cls(rest, parents, camera, head)

    def _chain(self, bone):
        return _chain(self.parents, bone)

    def _longest_way(self, start):
        """How far the body gets from a bone when every joint is stretched."""
        length = [math.hypot(*row['position']) for row in self.rest]
        ways = {start: 0.0}
        bone = start
        while self.parents[bone] >= 0:  # up from the head
            ways[self.parents[bone]] = ways[bone] + length[bone]
            bone = self.parents[bone]
        root = bone
        body = {bone for bone in ways if bone != root}  # the root is the ground under the body, not a part of it
        for bone, parent in enumerate(self.parents):  # parents come first
            if bone not in ways and parent in body:
                ways[bone] = ways[parent] + length[bone]
                body.add(bone)
        return max(ways[bone] for bone in body)

    def _place(self, bone, samples, frame):
        place = (0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0)
        for part in self.chains[bone]:
            place = _compose(place, self._local(part, samples, frame))
        return place

    def _local(self, bone, samples, frame):
        rest, tracks = self.rest[bone], samples.get(bone, {})
        move = tracks['position'][frame] if 'position' in tracks else (0.0, 0.0, 0.0)
        turn = _quaternion_from_euler(tracks['rotation'][frame]) if 'rotation' in tracks else rest['quaternion']
        return tuple(a + b for a, b in zip(rest['position'], move)), turn

    def _samples(self, anim, bones=None):
        # The last section of a clip in sections is its last frame, and every other one also holds the frame after it.
        chunks, left = [], anim.frames - 1 if anim.section_frames else anim.frames
        for index, section in enumerate(anim.sections):
            more = index < len(anim.sections) - 1
            length = min(anim.section_frames, left) if more else 1 if anim.section_frames else left
            count = length + more
            left -= length if more else 0
            part = section if bones is None else only_bones(section, len(self.rest), bones)
            chunks.append((length, decode_rle_section(part, 0, len(self.rest), count, rest_pose=self.rest)))
        return _combine_sampled_chunks(chunks, anim.frames, self.rest, False)

    def is_outside(self, anim):
        """True when the camera leaves the head further than the body is long: nobody looks out of these eyes."""
        if anim.flags & ADDITIVE or not anim.sections:
            return False
        samples = self._samples(anim, self.bones)
        if self.camera not in samples:
            return False
        return any(
            math.dist(self._place(self.camera, samples, frame)[0], self._place(self.head, samples, frame)[0]) > self.reach
            for frame in range(anim.frames)
        )

    def bring_back(self, anim, *, maximum_bytes):
        """Puts the camera at the eyes when it is outside the body. True when the animation changed."""
        if not self.is_outside(anim):
            return False
        samples = self._samples(anim)
        parent = self.parents[self.camera]
        self.chains.setdefault(parent, self._chain(parent))
        places = []
        for frame in range(anim.frames):
            eyes = _compose(self._place(self.head, samples, frame), self.eyes)
            places.append(_inside(self._place(parent, samples, frame), eyes))
        rest = self.rest[self.camera]['position']
        tracks = {name: values for name, values in samples[self.camera].items() if name == 'scale'}
        tracks['position'] = [tuple(a - b for a, b in zip(place[0], rest)) for place in places]
        tracks['rotation'] = [_quaternion_euler(place[1]) for place in places]
        samples[self.camera] = tracks
        _sampled_sections(anim, len(self.rest), samples, None, codec='first person camera', maximum_bytes=maximum_bytes)
        return True


def only_bones(section, bone_count, wanted):
    """The same section with the tracks of some bones only."""
    r = Reader(section)
    size = ((bone_count + 3) // 2) & ~1
    flags, out, cursor = r.slice(0, size), bytearray(size), size
    for bone in range(bone_count):
        channels = (flags[bone // 2] >> (4 * (bone % 2))) & 15
        if not channels:
            continue
        length = r.u16(cursor) & 8191
        if length < 2:
            raise AnimationError('nonadvancing bone track')
        if bone in wanted:
            out[bone // 2] |= channels << (4 * (bone % 2))
            out += r.slice(cursor, length)
        cursor += length
    return bytes(out)
