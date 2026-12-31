"""A hatch that only 1 of 2 related bodies has opens in the clips of the other when that one's own hatch does."""

import math
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
from resource_model.binary import FormatError  # noqa: E402
from resource_model.driven_bones import DrivenBone, Library, _track, _turned, axes_of, drive_bones, opening, turned_clips  # noqa: E402
from resource_model.format_profiles import studio  # noqa: E402

REST = (0.0, 0.0, 0.0, 1.0)
X = (1.0, 0.0, 0.0)


def model(version, bones, clips=(), interval=0):
    """bones: (name, parent, tilt of its rest around x in degrees). clips: (name, flags, {bone: degrees around x in each frame})."""
    out = bytearray(420)
    struct.pack_into('<4si', out, 0, b'IDST', version)
    stride, step, row = (studio(key, version) for key in ('bone_stride', 'animdesc_stride', 'seqdesc_stride'))

    def add(raw):
        out.extend(raw)
        return len(out) - len(raw)

    table = add(bytes(stride * len(bones)))
    for i, (name, parent, tilt) in enumerate(bones):
        at, half = table + stride * i, math.radians(tilt) / 2
        struct.pack_into('<2i', out, at, add(name.encode() + b'\0') - at, parent)
        struct.pack_into('<4f', out, at + 44, math.sin(half), 0, 0, math.cos(half))
        struct.pack_into('<3f', out, at + 60, math.radians(tilt), 0, 0)
        if version == 53:
            struct.pack_into('<3f', out, at + studio('bone_rotscale', version), *[2 * math.pi / 32767] * 3)
    anims, seqs = add(bytes(step * len(clips))), add(bytes(row * len(clips)))
    for i, (name, flags, turns) in enumerate(clips):
        at, seq, frames = anims + step * i, seqs + row * i, len(next(iter(turns.values())))
        struct.pack_into('<2i', out, at + 12, flags, frames)
        parts = [(first, min(interval + 1, frames - first)) for first in range(0, frames, interval)] + [(frames - 1, 1)] if interval else [(0, frames)]
        places = []
        for first, count in parts:
            tracks = []
            for bone, degrees in turns.items():
                tilt = math.radians(bones[bone][2])
                rest = (math.sin(tilt / 2), 0.0, 0.0, math.cos(tilt / 2))
                track = _track(bone, [_turned(rest, X, math.radians(d)) for d in degrees[first : first + count]], (tilt, 0, 0))
                if track:
                    tracks.append(add(track))
            for one, following in zip(tracks, tracks[1:]):
                struct.pack_into('<i', out, one + 28, following - one)
            places.append(tracks[0] - at if tracks else 0)
        if interval:
            struct.pack_into('<2i', out, at + 52, add(struct.pack(f'<{len(places)}i', *places)) - at, interval)
        else:
            struct.pack_into('<i', out, at + 32, places[0])
        struct.pack_into('<2i', out, seq + 4, add(name.encode() + b'\0') - seq, add(b'\0') - seq)
        struct.pack_into('<2i', out, seq + 56, 1, add(struct.pack('<h', i)) - seq)
        struct.pack_into('<i', out, seq + 156, add(struct.pack(f'<{len(bones)}f', *[0.25 * (b + 1) for b in range(len(bones))])) - seq)
    struct.pack_into('<2i', out, 156 + studio('header_shift', version), len(bones), table)
    struct.pack_into('<2i', out, studio('localanim_pair', version), len(clips), anims)
    struct.pack_into('<2i', out, studio('localseq_pair', version), len(clips), seqs)
    return bytes(out)


THEIRS = [('hull', -1, 0), ('high', 0, 0), ('low', 0, 0), ('arm', 0, 0)]
OPEN = [0, -40, -80, -120, -60, -30, -10]
CLIPS = [
    ('mount', 0, {1: OPEN, 3: [5, 6, 7, 8, 9, 10, 11]}),
    ('climb', 0, {2: [0, 30, 60, 90, 60, 30, 20]}),
    ('walk', 0, {3: [1, 2, 3, 4, 5, 6, 7]}),
    ('lean', 4, {1: [1, 2, 3, 4, 5, 6, 7]}),
]


def turns(library, name, bone):
    (animation,) = library.clips[name]
    rows = library.rotations(animation, [bone]).get(bone)
    return rows and [round(math.degrees(angle)) for angle in opening(rows, library.rest(bone), X)]


class Hatches(unittest.TestCase):
    def drive(self, by=('high', 'low'), interval=0, reach=-90, tilt=20):
        theirs = Library(model(53, THEIRS, CLIPS, interval))
        body = Library(model(52, [('hull', -1, 0), ('hatch', 0, tilt)]))
        own = Library(model(53, [('hull', -1, 0), ('hatch', 0, tilt)], [('mount', 0, {1: [0, reach / 2, reach]}), ('odd', 0, {1: [0, 170, 0]})]))
        names = turned_clips([theirs], ['high', 'low'])
        self.assertEqual(names, {'mount', 'climb'})
        bone = DrivenBone('hatch', list(by), body, [own], names)
        return theirs, Library(drive_bones(theirs.data, [bone], axes_of([theirs], ['high', 'low'])))

    def test_it_opens_with_the_bone_that_drives_it_as_far_as_in_its_own_game(self):
        for interval in (0, 2, 3, 4):
            with self.subTest(interval=interval):
                old, new = self.drive(interval=interval)
                self.assertEqual(new.names, [*old.names, 'hatch'])
                self.assertEqual(turns(new, 'mount', 'hatch'), [0, -40, -80, -90, -60, -30, -10])
                # The other way round for the other bone: it is how far that is turned, not to which side.
                self.assertEqual(turns(new, 'climb', 'hatch'), [0, -30, -60, -90, -60, -30, -20])
                for clip in ('walk', 'lean'):
                    self.assertIsNone(turns(new, clip, 'hatch'))
                for clip, _, moved in CLIPS:
                    for bone in moved:
                        self.assertEqual(turns(new, clip, THEIRS[bone][0]), turns(old, clip, THEIRS[bone][0]))

    def test_the_last_frame_that_is_stored_on_its_own_has_it_too(self):
        _, new = self.drive(interval=3)
        (animation,) = new.clips['mount']
        *_, (_, block, start, first, count) = new.sections(animation)
        self.assertEqual((first, count), (len(OPEN) - 1, 1))
        self.assertIn(new.index['hatch'], [bone for bone, _ in new.chain(start, block)])

    def test_it_counts_as_much_as_its_driver_and_hangs_on_its_own_parent(self):
        _, new = self.drive(by=('low',))
        base = struct.unpack_from('<i', new.data, studio('localseq_pair', 53) + 4)[0]
        weights = struct.unpack_from('<5f', new.data, base + struct.unpack_from('<i', new.data, base + 156)[0])
        self.assertEqual(weights, (0.25, 0.5, 0.75, 1.0, 0.75))
        self.assertEqual(struct.unpack_from('<i', new.data, new.bone('hatch') + 4)[0], 0)
        self.assertAlmostEqual(new.rest('hatch')[0], math.sin(math.radians(10)), 6)
        self.assertIsNone(turns(new, 'mount', 'hatch'))

    def test_a_bone_the_clips_have_is_turned_like_its_driver_instead(self):
        theirs = Library(model(53, [*THEIRS[:3], ('hatch', 0, 0)], [('mount', 0, {1: OPEN, 3: [-114] * 7})]))
        body = Library(model(52, [('hull', -1, 0), ('hatch', 0, 0)]))
        own = Library(model(53, [('hull', -1, 0), ('hatch', 0, 0)], [('mount', 0, {1: [0, -150]})]))
        bone = DrivenBone('hatch', ['high'], body, [own], {'mount'})
        new = Library(drive_bones(theirs.data, [bone], axes_of([theirs], ['high'])))
        self.assertEqual(new.names, theirs.names)
        self.assertEqual(turns(new, 'mount', 'hatch'), OPEN)

    def test_clips_in_which_nothing_opens_stay_as_they_are(self):
        data = model(53, THEIRS, CLIPS[2:3])
        body = Library(model(52, [('hull', -1, 0), ('hatch', 0, 0)]))
        own = Library(model(53, [('hull', -1, 0), ('hatch', 0, 0)], [('mount', 0, {1: [0, -90]})]))
        self.assertIs(drive_bones(data, [DrivenBone('hatch', ['high'], body, [own], {'mount'})], {'high': X}), data)

    def test_a_parent_the_clips_lack_is_named(self):
        body = Library(model(52, [('frame', -1, 0), ('hatch', 0, 0)]))
        own = Library(model(53, [('frame', -1, 0), ('hatch', 0, 0)], [('mount', 0, {1: [0, -90]})]))
        with self.assertRaisesRegex(FormatError, 'frame'):
            drive_bones(model(53, THEIRS, CLIPS), [DrivenBone('hatch', ['high'], body, [own], {'mount'})], {'high': X})


if __name__ == '__main__':
    unittest.main()
