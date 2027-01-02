"""The shared reads of the porter and the packer: ordered threads, 1 view of a project, the work cache and sounds ahead."""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / part)
    for part in (
        'foundation/scripts',
        'app/scripts',
        'modules/RePort/porting',
        'modules/RePackage/packing',
        'modules/RePort/porting/shader_tool',
        'modules/RePort/porting/shader_tool/converter-prototype',
    )
]
import batch_work_cache  # noqa: E402
import file_facts  # noqa: E402
import manifest_core  # noqa: E402
import port_dedup  # noqa: E402
import port_packages  # noqa: E402
import port_sounds  # noqa: E402
from resource_model.project import ProjectError, _identity  # noqa: E402


class IncludeNames(unittest.TestCase):
    def test_a_doubled_separator_is_1_separator(self):
        self.assertEqual(_identity('models/\\robots\\x\\x_anims.mdl'), 'models/robots/x/x_anims.mdl')

    def test_a_name_outside_the_game_is_refused(self):
        for name in ('', '/x.mdl', '\\\\x\\y.mdl', 'models/../x.mdl', 'c:/x.mdl'):
            self.assertRaises(ProjectError, _identity, name)


class SharedReads(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name).resolve()

    def test_threads_keep_the_order_for_every_count(self):
        for count in (0, 1, 7, 8, 9, 255, 256, 257, 1000):
            self.assertEqual(list(port_packages._map_io(lambda x: x * 2, iter(range(count)))), [x * 2 for x in range(count)])

    def test_the_first_error_in_order_is_raised_after_the_results_before_it(self):
        def work(x):
            if x in (40, 300, 41):
                raise ValueError(str(x))
            return x

        seen = []
        with self.assertRaisesRegex(ValueError, '^40$'):
            for value in port_packages._map_io(work, range(1000)):
                seen.append(value)
        self.assertEqual(seen, list(range(40)))

    def test_material_order_reads_each_file_once_through_the_view(self):
        folder = self.folder / 'material'
        folder.mkdir()
        (folder / 'a_rgdp.json').write_text(json.dumps({'$depthShadowMaterial': 'material/b_rgdp.rpak'}), 'utf-8')
        (folder / 'b_rgdp.json').write_text('{}', 'utf-8')
        entries = [{'_type': 'matl', '_path': f'material/{name}_rgdp.rpak'} for name in 'ab']
        view = manifest_core.View()
        ordered = port_dedup.order_entries_for_packing(entries, self.folder, view=view)
        self.assertEqual(ordered, entries[::-1])
        self.assertEqual(ordered, port_dedup.order_entries_for_packing(entries, self.folder))
        with mock.patch.object(manifest_core, 'read_json', side_effect=AssertionError('read twice')):
            self.assertIn('$depthShadowMaterial', view.read_json(folder / 'a_rgdp.json'))

    def test_view_knows_links(self):
        (self.folder / 'file').write_bytes(b'x')
        view = manifest_core.View()
        self.assertFalse(view.is_link(self.folder / 'file'))
        self.assertFalse(view.is_link(self.folder / 'missing'))
        try:
            os.symlink(self.folder / 'file', self.folder / 'link')
        except OSError:
            self.skipTest('no right to make links')
        self.assertTrue(manifest_core.View().is_link(self.folder / 'link'))

    def test_a_damaged_cache_entry_is_made_again_and_its_links_stay_as_they_were(self):
        with batch_work_cache.worker_scope(self.folder / 'cache'):
            self.assertEqual(batch_work_cache.cached_bytes('shader', b'key', lambda: b'good'), b'good')
            blob = next((self.folder / 'cache/shader').glob('*.bin'))
            blob.chmod(0o600)
            blob.write_bytes(b'torn')
            os.link(blob, self.folder / 'project')
            self.assertEqual(batch_work_cache.cached_bytes('shader', b'key', lambda: b'good'), b'good')
            self.assertEqual((blob.read_bytes(), (self.folder / 'project').read_bytes()), (b'good', b'torn'))
            blob.chmod(0o600)

    def test_sounds_compared_ahead_are_used_only_for_the_same_question(self):
        bank = mock.Mock(path='bank')
        with mock.patch.object(port_sounds, 'compare', return_value=('same', {'a': 'other'})) as compare:
            ahead = port_sounds.Ahead()
            self.assertEqual(ahead.compare(bank, {'a', 'b'}, {}, 'ship', ['x'], 'p'), ('same', {'a': 'other'}))
            self.assertEqual(ahead.compare(bank, {'b'}, {}, 'ship', ['x'], 'p'), ('same', {}))
            self.assertEqual(compare.call_count, 1)
            ahead.compare(bank, {'c'}, {}, 'ship', ['x'], 'p')
            ahead.compare(bank, {'c'}, {}, 'ship', ['y'], 'p')
            self.assertEqual(compare.call_count, 3)


class SaidTexts(unittest.TestCase):
    def test_long_run_of_plain_bytes_is_read_once(self):
        # 2 MB of picture data that happens to be printable: read again from each byte, this takes hours.
        data = b'\x01' + b'a' * 2_000_000 + b'\x01Weapon_Fire\0abc\0\x02Pilot_Jump\0'
        self.assertEqual(port_sounds.ended_texts(data, 4), {'Weapon_Fire', 'Pilot_Jump'})


class NothingTwice(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def test_many_threads_list_a_folder_once(self):
        listed = []
        links = port_packages._links
        for name in range(40):
            (self.root / f'{name}.bin').write_bytes(b'x')

        def count(parent):
            listed.append(str(parent))
            time.sleep(0.02)  # so that the others come meanwhile
            return links(parent)

        with mock.patch.object(port_packages, '_links', count):
            paths = [self.root / f'{name}.bin' for name in range(40)]
            real = port_packages.real_paths()
            with ThreadPoolExecutor(16) as pool:
                self.assertEqual(list(pool.map(real, paths)), paths)
        self.assertEqual(len(listed), len(set(listed)))

    def test_what_the_cache_keeps_is_not_read_again_for_its_hash(self):
        with batch_work_cache.cache_scope(self.root) as root:
            made = batch_work_cache.cached_bytes('test', {'of': 1}, lambda: b'made' * 1000)
            blob = next((root / 'test').glob('*.bin'))
            batch_work_cache._VERIFIED.clear()
            file_facts.DIGESTS.clear()  # as in another process of the run
            with mock.patch.object(hashlib, 'file_digest', side_effect=AssertionError('read again')):
                self.assertEqual(batch_work_cache._sha(blob), hashlib.sha256(made).hexdigest())

    def test_a_half_written_fact_is_not_known(self):
        file = self.root / 'a.bin'
        file.write_bytes(b'content')
        file_facts.made(file, 'sha256', 'x' * 64, self.root)
        fact = next((self.root / 'facts').iterdir())
        fact.write_bytes(fact.read_bytes()[:20])
        file_facts.DIGESTS.clear()
        self.assertEqual(file_facts.sha256(file, self.root), hashlib.sha256(b'content').hexdigest())

    def test_plan_has_1_texture_per_content_in_the_order_of_the_materials(self):
        import porting_core

        def texture(path, content):
            return {'path': path, 'sha256': content, 'bytes': 1}

        rows = [
            {'_preflight_texture_bindings': [texture('b.dds', '2'), texture('a.vtf', '3')]},
            {},
            {'_preflight_texture_bindings': [texture('c.DDS', '2'), texture('d.dds', '1')]},
        ]
        self.assertEqual([t['path'] for t in porting_core._textures_to_plan(rows)], ['b.dds', 'd.dds'])


if __name__ == '__main__':
    unittest.main()
