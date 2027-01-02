"""The collision of the models in a finished Season 3 RPAK (v8): what each has, and the collision a model lacks.

A model needs the tree that solid things and players use (selector +536, or the group of a bone) and the one shots use
(+538). A static prop asks for +538 without a fallback. The hulls of a model that has neither are still in the PHY of
its package, so they are added there, in the same file, by the code that ports a model.
"""

from dataclasses import dataclass, field
import struct
import sys

from .bvh import BVHError, bind_model_collision, kept_table
from .collision import HULL_TOLERANCE, CollisionError, CollisionModel, physics_collision, source_collision
from .collision_bvh2 import (
    BVH2Error,
    DecodedSourceBVH2,
    collision_mapping_for_target_query,
    decode_source_bvh2,
    parse_source_bvh2,
    source_faces,
)
from .physics import PhysicsError

HEADER, SLAB, PAGE, PLACE, ASSET = 128, 16, 12, 8, 80
SLAB_TYPE = 3  # slabs of 1 type share 1 allocation; type 0 holds the headers
MODEL_VERSIONS = (9, 10)  # the same header fields
FOLLOWERS = 0x1E8  # in the header: count and place of the list of bones that carry their collision
EMPTY_CHILD = 1  # of a node of a tree
ALIGNMENT = 64  # of a tree, from the start of its model


class PackageError(ValueError):
    pass


@dataclass
class PackedModel:
    name: str
    guid: int
    at: int  # of the studio data in the file
    page: int
    offset: int
    size: int
    checksum: int
    physics: bytes = field(repr=False)
    solid: int  # selectors: the tree of players and solid things, and that of shots
    shot: int
    trees: int
    jointed: int  # bones with a tree of their own
    unfollowed: bool = False  # see lone_bone

    @property
    def state(self):
        """'whole', 'no shot tree' (the selector does not name one), 'no solid tree' (players pass),
        'no bone follower' (they pass too, as nothing carries the tree of its bone), or 'none'."""
        if not self.trees or (self.solid < 0 and self.shot < 0 and not self.jointed):
            return 'none'
        if self.solid < 0 and not self.jointed:
            return 'no solid tree'
        if self.unfollowed:
            return 'no bone follower'
        return 'no shot tree' if self.shot < 0 and self.solid >= 0 else 'whole'


def lone_bone(content):
    """The only bone with collision of a model that has none besides, and that no bone follower carries yet, or None.

    A prop answers traces and players with the tree of the whole model. A tree on a bone needs a bone follower: the
    engine makes 1 for each bone in the list of the header, if the bone has a solid in the physics data. Models with
    trees on several bones are bodies, which the game tests by their hitboxes; they have no list in the game either.
    """
    tree, solid, shot = struct.unpack_from('<i2h', content, 532)
    if not tree or solid >= 0 or shot >= 0 or struct.unpack_from('<i', content, FOLLOWERS)[0]:
        return None
    count, first = struct.unpack_from('<2i', content, 160)
    bones = [i for i in range(count) if struct.unpack_from('<i', content, first + 184 * i + 180)[0] >= 0]
    if len(bones) != 1 or struct.unpack_from('<i', content, first + 184 * bones[0] + 0xA0)[0] < 0:
        return None
    return bones[0]


def with_bone_follower(content):
    """The model with its lone bone in the list of bone followers, or as it was if it needs none."""
    bone = lone_bone(content)
    if bone is None:
        return bytes(content)
    out = bytearray(content) + bytes(-len(content) % 4)
    struct.pack_into('<2i', out, FOLLOWERS, 1, len(out))
    out += struct.pack('<i', bone)
    struct.pack_into('<i', out, 80, len(out))
    return bytes(out)


def _aligned(value, alignment):
    return (value + alignment - 1) & -alignment


class Package:
    """The tables of an unpacked RPAK v8 without patches."""

    def __init__(self, data):
        self.data = data
        read = self.read
        if len(data) < HEADER or bytes(data[:4]) != b'RPak' or read('H', 4)[0] != 8:
            raise PackageError('Not a Season 3 RPAK')
        if read('Q', 24) != read('Q', 48) or read('Q', 48)[0] != len(data):
            raise PackageError('The package is compressed')
        streams, optional, slabs, pages, patch = read('5H', 72)
        if patch:
            raise PackageError('The package is a patch of another one')
        pointers, assets, guids = read('3I', 84)
        self.slab_at = HEADER + streams + optional
        self.page_at = self.slab_at + SLAB * slabs
        self.pointer_at = self.page_at + PAGE * pages
        self.asset_at = self.pointer_at + PLACE * pointers
        self.guid_at = self.asset_at + ASSET * assets
        self.pointers, self.assets, self.guids = pointers, assets, guids
        self.slabs = [read('IIQ', self.slab_at + SLAB * i) for i in range(slabs)]
        self.pages = [read('III', self.page_at + PAGE * i) for i in range(pages)]
        self.start, end = [0] * pages, len(data)
        for i in reversed(range(pages)):
            end -= self.pages[i][2]
            self.start[i] = end
        if self.start and self.start[0] < self.guid_at + PLACE * guids:
            raise PackageError('The package is damaged: its pages overlap its tables')

    def read(self, layout, at):
        return struct.unpack_from('<' + layout, self.data, at)

    def place(self, at):
        """Where the pointer at this place points, in the file. An empty one points at the first byte of page 0."""
        page, offset = self.read('II', at)
        if page >= len(self.pages) or offset > self.pages[page][2]:
            raise PackageError('The package is damaged: a pointer leaves its page')
        return self.start[page] + offset

    def text(self, at):
        return bytes(self.data[at : self.data.find(b'\0', at)])

    def _physics(self, at):
        from . import shared_scripts  # noqa: F401
        from model_break_pieces import property_offset

        if self.read('Q', at)[0] == 0:
            return b''
        at = self.place(at)
        page = max(i for i, start in enumerate(self.start) if start <= at)
        rest = bytes(self.data[at : self.start[page] + self.pages[page][2]])
        text = property_offset(rest)
        return rest[: rest.index(b'\0', text) + 1]

    def models(self):
        for row in range(self.asset_at, self.guid_at, ASSET):
            version, kind = self.read('B3x4s', row + 72)
            if kind != b'mdl_' or version not in MODEL_VERSIONS:
                continue
            header = self.place(row + 16)
            page, offset = self.read('II', header)
            at = self.place(header)
            if self.read('4si', at) != (b'IDST', 54):
                raise PackageError('A model of the package is not a Season 3 model')
            tree, solid, shot = self.read('i2h', at + 532)
            bones, first = self.read('2i', at + 160)
            yield PackedModel(
                name=self.text(self.place(header + 16)).decode('utf-8'),
                guid=self.read('Q', row)[0],
                at=at,
                page=page,
                offset=offset,
                size=self.read('i', at + 80)[0],
                checksum=self.read('I', at + 8)[0],
                physics=self._physics(header + 32),
                solid=solid,
                shot=shot,
                trees=self.read('i', at + tree + 12)[0] if tree else 0,
                jointed=sum(self.read('i', at + first + 184 * i + 180)[0] >= 0 for i in range(bones)) if tree else 0,
                unfollowed=lone_bone(self.data[at : at + self.read('i', at + 80)[0]]) is not None,
            )


def _reserved(slabs, pages):
    """The memory each slab needs for its pages, as the loader places them one behind the other."""
    at, free = [0] * (SLAB_TYPE + 1), [0] * len(slabs)
    begin = list(free)
    for i, (flags, alignment, length) in enumerate(slabs):
        kind = flags & SLAB_TYPE
        begin[i] = free[i] = _aligned(at[kind], alignment)
        at[kind] = free[i] + length
    for slab, alignment, length in pages:
        free[slab] = _aligned(free[slab], alignment) + length
    return [free[i] - begin[i] for i in range(len(slabs))]


def replace_model(data, model, content):
    """The package with this content for the studio data of one model. Everything behind it in its page moves."""
    package = Package(data)
    more = len(content) - model.size
    if more < 0:
        raise PackageError('The new model is smaller than the one in the package')
    grow = _aligned(more, max(ALIGNMENT, package.pages[model.page][1]))
    border, page = model.offset + model.size, model.page
    out = bytearray(data)

    def shift(at):
        number, offset = struct.unpack_from('<II', out, at)
        if number == page and offset >= border:
            struct.pack_into('<I', out, at + 4, offset + grow)

    for i in range(package.pointers):
        row = package.pointer_at + PLACE * i
        if package.read('Q', package.place(row))[0]:
            shift(package.place(row))  # the pointer itself
        shift(row)  # and the row that tells where it is
    for i in range(package.guids):
        shift(package.guid_at + PLACE * i)
    for row in range(package.asset_at, package.guid_at, ASSET):
        shift(row + 16)
        if struct.unpack_from('<I', out, row + 24)[0] != 0xFFFFFFFF:
            shift(row + 24)
    pages = list(package.pages)
    slab, alignment, length = pages[page]
    before = _reserved(package.slabs, pages)
    pages[page] = (slab, alignment, length + grow)
    struct.pack_into('<I', out, package.page_at + PAGE * page + 8, length + grow)
    after = _reserved(package.slabs, pages)
    for i, (_, _, size) in enumerate(package.slabs):  # what a slab states beyond its pages stays (room of the models)
        struct.pack_into('<Q', out, package.slab_at + SLAB * i + 8, size + after[i] - before[i])
    out[model.at : model.at + model.size] = content + bytes(grow - more)
    for field_at in (24, 48):
        struct.pack_into('<Q', out, field_at, len(out))
    return bytes(out)


def add_collision(content, surfaces, *, physics=b'', source=None, source_physics=b'', source_surfaces=None):
    """(the finished model with its collision, what was added), or (None, why there is none).

    source: the model it was ported from, when it is at hand. It alone has the exact faces that shots use.
    """
    if source is not None:
        convex = source_collision(source, source_physics or physics, position_tolerance=sys.float_info.max)
    else:
        convex = physics_collision(content, physics) if physics else CollisionModel((), (), 0, 0)
    kept = kept_table(content)
    if kept and kept.solid >= 0:
        convex = CollisionModel((), (), 0, 0)
    faces = DecodedSourceBVH2((), (), (), 0, b'', 'empty')
    if source is not None and not (kept and kept.shot >= 0):
        faces = source_faces(source)
    if not convex.sections and not faces.present:
        return None, 'its source has none' if source is not None else 'the package has no hull of it'
    tolerance = max([HULL_TOLERANCE, *(section.plane_error for section in convex.sections)])
    mapping = collision_mapping_for_target_query(
        convex, faces, surfaces, position_tolerance=tolerance, source_catalog=source_surfaces
    )
    made, note = bind_model_collision(content, convex, faces, mapping=mapping)
    return with_bone_follower(made), note


def _tree_box(table, index):
    """(least, greatest corner) of a tree of a collision block, from the boxes of its first node."""
    _, nodes, _, _, *origin, scale = struct.unpack_from('<4i4f', table.raw, 16 + 32 * index)
    bounds = struct.unpack_from('<24h', table.raw, nodes)
    kinds = struct.unpack_from('<2I', table.raw, nodes + 56)
    used = [i for i in range(4) if kinds[i // 2] >> 4 * (i % 2) & 15 != EMPTY_CHILD]
    return tuple(
        tuple(pick(bounds[8 * axis + 4 * side + i] for i in used) * 65536 * scale + origin[axis] for axis in range(3))
        for side, pick in enumerate((min, max))
    )


def unturned_shot_tree(content, source):
    """Whether the shot tree of a port lies like the mesh in the file, where the game turns the model with its first sequence."""
    kept = kept_table(content)
    if not kept or kept.shot < 0 or kept.shot == kept.solid:
        return False
    stored, turned = decode_source_bvh2(parse_source_bvh2(source)), source_faces(source)
    if stored.vertices == turned.vertices:
        return False

    def distance(faces):
        points = [faces.vertices[i] for triangle in faces.triangles for i in triangle.indices]
        box = tuple(tuple(pick(p[axis] for p in points) for axis in range(3)) for pick in (min, max))
        return max(abs(a - b) for have, want in zip(_tree_box(kept, kept.shot), box) for a, b in zip(have, want))

    return distance(stored) < distance(turned)


def without_shot_tree(content):
    """The model with no tree named for shots, so that it can get a new one."""
    out = bytearray(content)
    struct.pack_into('<h', out, 538, -1)
    return bytes(out)


def name_shot_tree(content):
    """The model with the tree of solid things named for shots too."""
    out = bytearray(content)
    struct.pack_into('<h', out, 538, struct.unpack_from('<h', out, 536)[0])
    return bytes(out)


ERRORS = (PackageError, CollisionError, BVHError, BVH2Error, PhysicsError, struct.error, ValueError)
