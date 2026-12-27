"""Every section of a compiled animation covers the samples its readers ask for. Needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
HAS_ANIMATION, SECTION = 0x20000, 61
NODES = 'version 1\nnodes\n0 "root" -1\n1 "tip" 0\nend\nskeleton\n'


def skeleton(frames):
    return NODES + ''.join(f'time {i}\n0 0 0 {i * .25} 0 0 {i * .01}\n1 8 0 0 0 {i * .02} 0\n' for i in range(frames)) + 'end\n'


def tracks(data, at, bones):
    """Samples of every track in 1 section."""
    u16 = lambda place: struct.unpack_from('<H', data, place)[0]
    cursor = at + ((((4 * bones + 7) // 8) + 1) & ~1)
    for bone in range(bones):
        flags = data[at + bone // 2] >> (4 * (bone % 2)) & 15
        if not flags & 7:
            continue
        size, animated, field = u16(cursor) & 0x1fff, u16(cursor) >> 13, cursor + 2
        for present, moving, skipped, fixed in ((1, 4, 4, 6), (2, 2, 0, 8), (4, 1, 0, 6)):
            if flags & present and animated & moving:
                pointer = field + skipped
                first = pointer + (u16(pointer) & 0x1fff)
                for track in (first, first + 2 * data[pointer + 2], first + 2 * data[pointer + 3]):
                    yield data[track + 1]
                field += skipped + 4
            elif flags & present:
                field += fixed
        cursor += size


class LongAnimation(unittest.TestCase):
    def test_sections(self):
        for frames in (62, 63, 122, 123, 241):
            with self.subTest(frames=frames), tempfile.TemporaryDirectory() as temporary:
                folder = Path(temporary)
                (folder / 'rig.smd').write_text(skeleton(1))
                (folder / 'move.smd').write_text(skeleton(frames))
                (folder / 'a.qc').write_text('$modelname "a.mdl"\n$rig "rig.smd"\n$sequence "move" "move.smd" { fps 30 }\n')
                subprocess.run([REMDL, 'compile-animation', '--out', folder / 'out', folder / 'a.qc'], check=True, capture_output=True)
                data = next((folder / 'out').rglob('*.rseq')).read_bytes()
                i32 = lambda place: struct.unpack_from('<i', data, place)[0]
                at = next(place for place in range(0, len(data) - 52, 4) if i32(place + 12) & HAS_ANIMATION
                          and i32(place + 16) == frames and i32(place + 48) == SECTION)
                count = (frames - 1) // SECTION + 2
                for section in range(count):
                    last = 1 if section == count - 1 else min(SECTION, frames - 1 - section * SECTION)
                    found = list(tracks(data, at + i32(at + i32(at + 44) + 4 * section), 2))
                    self.assertTrue(found and min(found) >= last + 1, f'section {section}: {found}')


if __name__ == '__main__':
    unittest.main()
