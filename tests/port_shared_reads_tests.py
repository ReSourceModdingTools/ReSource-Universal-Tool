"""The shared reads of the porter and the packer: ordered threads, 1 view of a project, the work cache and sounds ahead."""

import json
import os
import sys
import tempfile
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
        'modules/RePort/porting/packing_tool',
        'modules/RePort/porting/shader_tool',
        'modules/RePort/porting/shader_tool/converter-prototype',
    )
]
import batch_work_cache  # noqa: E402
import manifest_core  # noqa: E402
import port_dedup  # noqa: E402
import port_packages  # noqa: E402
import port_sounds  # noqa: E402
import source_customization  # noqa: E402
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

    def test_a_material_finds_its_camo_color_pass_by_guid_or_name(self):
        metadata = {
            '0x0a': {'name': 'gun', 'shaderType': 'skn', 'glueFlags': '0x40000'},
            '0x0b': {'name': 'gun', 'shaderType': 'fix', 'glueFlags': '0x0'},
            '0x0c': {'name': 'other', 'shaderType': 'skn', 'glueFlags': '0x40000'},
        }
        for reference, found in (('0x0A', ['0x0a']), ('other_skn', ['0x0c']), ('0x0b', []), ('0x0', [])):
            passes = source_customization.color_passes({'$colpassMaterial': reference}, metadata)
            self.assertEqual(list(passes), found)
            # What was found once gives the same answer when it is asked again.
            self.assertEqual(source_customization.color_passes({'$colpassMaterial': reference}, passes), passes)


if __name__ == '__main__':
    unittest.main()
