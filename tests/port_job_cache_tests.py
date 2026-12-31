"""A kept porting job names the textures that the shared part of the cache holds, and gets them back from there."""

from pathlib import Path
import stat
import struct
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype')]

import batch_work_cache as work_cache
import port_jobs


def texture(fill):
    """A 64 x 64 BC1 texture with 1 level."""
    pixels = bytes([fill]) * 2048
    header = struct.pack('<4s7I44x2I4s5I5I', b'DDS ', 124, 0x81007, 64, 64, len(pixels), 0, 1, 32, 4, b'DXT1', 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
    return header + pixels


class JobCache(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.addCleanup(self.unlock)
        self.cache = self.root / 'cache'
        self.made = 0

    def unlock(self):
        for path in self.root.rglob('*.*'):
            path.chmod(stat.S_IREAD | stat.S_IWRITE)

    def port(self, name):
        job = self.root / name

        def produce():
            self.made += 1
            source = self.root / 'source.dds'
            source.write_bytes(texture(7))
            (job / 'texture').mkdir(parents=True)
            with work_cache.cache_scope(self.cache):
                work_cache.stage_shared_dds(work_cache.shared_dds(source), job / 'texture/shared.dds')
            (job / 'texture/own.dds').write_bytes(texture(9))
            (job / 'project.json').write_text('{}')
            return {'project': str(job / 'project.json')}

        result, hit = port_jobs.project(self.cache, 'key', job, produce)
        self.assertEqual({'project': str(job / 'project.json')}, result)
        self.assertEqual(texture(7), (job / 'texture/shared.dds').read_bytes())
        self.assertEqual(texture(9), (job / 'texture/own.dds').read_bytes())
        return hit

    def test_a_shared_texture_is_kept_once_and_comes_back(self):
        self.assertFalse(self.port('first'))
        with ZipFile(self.cache / 'jobs/key.bin') as kept:
            self.assertNotIn('texture/shared.dds', kept.namelist())
            self.assertIn('texture/own.dds', kept.namelist())
        self.assertTrue(self.port('second'))
        self.assertEqual(1, self.made)

    def test_a_job_whose_shared_texture_is_gone_or_changed_is_made_again(self):
        self.port('first')
        for n, spoil in enumerate((lambda p: p.unlink(), lambda p: p.write_bytes(b'other'))):
            (blob,) = (self.cache / 'dds').glob('*.bin')
            data = blob.read_bytes()
            blob.chmod(stat.S_IREAD | stat.S_IWRITE)
            blob.unlink()
            blob.write_bytes(data)  # its own file now, the finished jobs keep theirs
            spoil(blob)
            self.assertFalse(self.port(f'again{n}'))
        self.assertEqual(3, self.made)


if __name__ == '__main__':
    unittest.main()
