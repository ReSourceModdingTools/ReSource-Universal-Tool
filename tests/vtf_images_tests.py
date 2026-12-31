"""Every frame, face, slice and mip of a VTF arrives in the DDS, on made up data; with folders as arguments also on
the real files below them that hold more than 1 image or an uncommon format."""

from pathlib import Path
import os
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import porting_core  # noqa: E402
from port_vtf_atlas import _decode_bc_python  # noqa: E402
from vtf_mips import NOMIP  # noqa: E402

sys.path.append(str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype'))
from import_spline_vmt import vtf_to_dds  # noqa: E402

PIXEL_BYTES = {0: 4, 1: 4, 2: 3, 3: 3, 8: 1, 12: 4, 24: 8}
BLOCK_BYTES = {13: 8, 14: 16, 15: 16, 20: 8, 34: 16, 35: 8}


def extent(fmt, width, height):
    if fmt in BLOCK_BYTES:
        return (width + 3) // 4 * ((height + 3) // 4) * BLOCK_BYTES[fmt]
    return width * height * PIXEL_BYTES[fmt]


def vtf(fmt, width, height, mips, frames=1, cube=False, depth=1, faces=None, minor=5, first=0, tail=b'', flags=0):
    """A VTF whose every byte differs from its neighbours, and its images as {(frame, face, slice, mip): bytes}."""
    header = {0: 64, 1: 64, 2: 80}.get(minor, 88)
    head = bytearray(header)
    head[:4] = b'VTF\0'
    struct.pack_into('<III', head, 4, 7, minor, header)
    struct.pack_into('<HHIHH', head, 16, width, height, flags | (0x4000 if cube else 0), frames, first)
    struct.pack_into('<I', head, 52, fmt)
    head[56] = mips
    struct.pack_into('<IBB', head, 57, 0xFFFFFFFF, 0, 0)
    if minor >= 2:
        struct.pack_into('<H', head, 63, depth)
    if minor >= 3:
        struct.pack_into('<I', head, 68, 1)
        struct.pack_into('<4sI', head, 80, b'\x30\0\0\0', header)
    images, out, seed = {}, bytearray(head), 1
    for mip in reversed(range(mips)):
        for frame in range(frames):
            for face in range(faces or (6 if cube else 1)):
                for z in range(max(1, depth >> mip)):
                    size = extent(fmt, max(1, width >> mip), max(1, height >> mip))
                    seed += 1
                    images[frame, face, z, mip] = bytes((at * 7 + seed * 31 + (at >> 8)) & 0xFF for at in range(size))
                    out += images[frame, face, z, mip]
    return bytes(out) + tail, images


def as_stored(fmt, data, decoded=False, width=0, height=0):
    """The bytes Season 3 has to hold for these source bytes."""
    if decoded:
        return bytes(_decode_bc_python(data, width, height, fmt))
    order = {1: (3, 2, 1, 0), 2: (0, 1, 2), 3: (2, 1, 0)}.get(fmt)
    if not order:
        return data
    step = PIXEL_BYTES[fmt]
    return b''.join(
        bytes(data[at + i] for i in order) + (b'' if step == 4 else b'\xff') for at in range(0, len(data), step)
    )


def compare(case, source, images, folder):
    """Convert all parts and compare them with the source images; returns the parts' descriptions."""
    info = porting_core.inspect_vtf(source)
    fmt, found, seen = info['fmt'], [], set()
    for part, (first, frames) in enumerate(porting_core.vtf_parts(info)):
        path = porting_core.convert_vtf(source, porting_core.vtf_part_path(folder / 'out.dds', part), part)
        dds, data = porting_core.validate_dds(path), path.read_bytes()
        at = dds.offset
        for frame in range(first, first + frames):
            for face in range(6 if info['cube'] else 1):
                for mip in range(info['mips']):
                    for z in range(max(1, info['depth'] >> mip)):
                        size = max(1, info['width'] >> mip), max(1, info['height'] >> mip)
                        want = as_stored(fmt, images[frame, face, z, mip], info['depth'] > 1 and fmt in BLOCK_BYTES, *size)
                        case.assertTrue(data[at : at + len(want)] == want, (source, frame, face, z, mip))
                        at += len(want)
                        seen.add((frame, face, z, mip))
        case.assertEqual(at, len(data), source)
        found.append(dds)
    case.assertEqual(seen, {key for key in images if key[1] < 6 and key[3] < info['mips']})
    case.assertEqual(info['mips'], 1 if source.read_bytes()[21] & 1 else max(key[3] for key in images) + 1)
    return found


class VtfImages(unittest.TestCase):
    def check(self, *args, **kwargs):
        with tempfile.TemporaryDirectory() as folder:
            data, images = vtf(*args, **kwargs)
            source = Path(folder) / 'a.vtf'
            source.write_bytes(data)
            return compare(self, source, images, Path(folder)), porting_core.vtf_note(porting_core.inspect_vtf(source))

    def test_every_format_as_a_still_image(self):
        for fmt in (*PIXEL_BYTES, *BLOCK_BYTES):
            for minor in (0, 2, 5):
                (dds,), note = self.check(fmt, 16, 8, 5, minor=minor)
                self.assertEqual((dds.array, dds.misc, dds.depth, note), (1, 0, 1, ''))

    def test_frames_become_slices(self):
        for fmt in (0, 2, 13, 15):
            (dds,), note = self.check(fmt, 16, 16, 5, frames=45)
            self.assertEqual((dds.array, dds.misc, dds.mips), (45, 0, 5))
            self.assertIn('45 animation frames', note)

    def test_more_frames_than_a_texture_holds_are_split(self):
        found, note = self.check(8, 4, 4, 3, frames=600)
        self.assertEqual([dds.array for dds in found], [255, 255, 90])
        self.assertIn('split over 3 textures', note)

    def test_cubemaps_keep_their_faces(self):
        (dds,), note = self.check(24, 8, 8, 4, cube=True)
        self.assertEqual((dds.images, dds.misc, dds.format), (6, 4, 10))
        (dds,), note = self.check(24, 8, 8, 4, cube=True, faces=7, minor=4)
        self.assertEqual(dds.images, 6)
        self.assertIn('sphere map', note)
        (dds,), note = self.check(13, 8, 8, 4, cube=True, minor=4, first=0xFFFF)
        self.assertNotIn('sphere map', note)
        found, note = self.check(0, 4, 4, 3, cube=True, frames=50)
        self.assertEqual([dds.images for dds in found], [252, 48])

    def test_volumes_keep_their_slices(self):
        (dds,), note = self.check(0, 8, 8, 4, depth=8)
        self.assertEqual((dds.depth, dds.dimension, dds.mips), (8, 4, 4))
        (dds,), note = self.check(15, 8, 8, 4, depth=4)
        self.assertEqual(dds.format, 28)
        self.assertIn('RGBA8', note)
        found, _ = self.check(0, 4, 4, 3, depth=4, frames=3)
        self.assertEqual(len(found), 3)

    def test_a_texture_the_game_draws_without_mips_gets_none(self):
        """NOMIP: a color ramp with mips is read from the small ones where the brightness jumps, in blocks of pixels."""
        for make in (dict(), dict(frames=3), dict(cube=True), dict(cube=True, faces=7, minor=4), dict(depth=4)):
            (dds, *_), _ = self.check(0, 16, 16, 5, flags=NOMIP, **make)
            self.assertEqual(dds.mips, 1)
        data, images = vtf(13, 256, 16, 9, flags=NOMIP)
        dds = vtf_to_dds(data)
        self.assertEqual((struct.unpack_from('<I', dds, 28)[0], dds[148:]), (1, images[0, 0, 0, 0]))
        self.assertEqual(struct.unpack_from('<I', vtf_to_dds(vtf(13, 256, 16, 9)[0]), 28)[0], 9)

    def test_a_cut_file_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / 'a.vtf'
            source.write_bytes(vtf(13, 16, 16, 5, frames=4)[0][:-1])
            with self.assertRaises(ValueError):
                porting_core.inspect_vtf(source)

    def test_a_use_of_1_image_refuses_more(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / 'a.vtf'
            source.write_bytes(vtf(13, 16, 16, 5, frames=4)[0])
            with self.assertRaises(ValueError):
                porting_core.inspect_still_vtf(source)


def real_images(path):
    """The images of a real file, read on their own from its header."""
    data = path.read_bytes()
    minor, header = struct.unpack_from('<II', data, 8)
    width, height, flags, frames, _ = struct.unpack_from('<HHIHH', data, 16)
    fmt, mips = struct.unpack_from('<I', data, 52)[0], data[56]
    at = header
    if minor >= 3:
        rows = (struct.unpack_from('<4sI', data, 80 + i * 8) for i in range(struct.unpack_from('<I', data, 68)[0]))
        at = next(value for tag, value in rows if tag == b'\x30\0\0\0')
    elif data[61]:
        at += (data[61] + 3) // 4 * ((data[62] + 3) // 4) * 8
    images = {}
    for mip in reversed(range(mips)):
        for frame in range(frames):
            for face in range(6 if flags & 0x4000 else 1):
                size = extent(fmt, max(1, width >> mip), max(1, height >> mip))
                images[frame, face, 0, mip] = data[at : at + size]
                at += size
    return images, at == len(data)


def real(folders):
    case, count, whole = unittest.TestCase(), 0, 0
    for folder in folders:
        for base, _, names in os.walk(folder):
            for name in names:
                path = Path(base, name)
                if path.suffix.lower() != '.vtf':
                    continue
                with path.open('rb') as stream:
                    head = stream.read(64)
                if head[:4] != b'VTF\0' or len(head) < 64:
                    continue
                flags, frames = struct.unpack_from('<IH', head, 20)
                fmt = struct.unpack_from('<I', head, 52)[0]
                if frames == 1 and not flags & 0x4000 and fmt not in {1, 8, 24}:
                    continue
                images, ends = real_images(path)
                with tempfile.TemporaryDirectory() as work:
                    compare(case, path, images, Path(work))
                count, whole = count + 1, whole + ends
    print(f'{count} real files, every image equal; {whole} of them end with their last image')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        real(sys.argv[1:])
    else:
        unittest.main()
