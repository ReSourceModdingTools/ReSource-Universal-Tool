"""The skins that Titanfall 2 adds to its models when it loads them, on the converted models.

Usage: python tests/runtime_skins_tests.py
"""

from pathlib import Path
import json
import sys
import tempfile
import unittest
from unittest import mock

import bundled_npc_tests

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting')]
import model_states  # noqa: E402
import port_camos  # noqa: E402
import runtime_skins  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

LIST = {'data': [{'camo_skins': ['none', 'camo_a']},
                 {'Body.mdl': {'skinMaterialSlots': 1, 'skins': ['a', 'a_warpaint'], 'decals': []}},
                 {'body.mdl': {'skinMaterialSlots': 1, 'skins': ['other']}}]}


class List(unittest.TestCase):
    def test_the_first_entry_of_a_model_counts(self):
        self.assertEqual(runtime_skins.registry(LIST)['body.mdl']['skins'], ['a', 'a_warpaint'])

    def test_the_last_patch_of_the_package_is_read(self):
        self.assertEqual(runtime_skins.newest(['x/common.rpak', 'x/common(02).rpak', 'x/common(11).rpak']), 'x/common(11).rpak')

    def test_the_list_is_read_1_time_from_the_game(self):
        class Tools:
            exports = 0

            def export(self, package, guid, folder):
                self.exports += 1
                (Path(folder) / 'x.structured.json').write_text(json.dumps(LIST), encoding='utf-8')

        source = tf2port.Source.__new__(tf2port.Source)
        source.tools, source._skins, source._reading_skins = Tools(), None, tf2port.threading.Lock()
        with mock.patch.object(tf2port.Source, 'holders', lambda self, guids: {guids[0]: ['common.rpak']}):
            self.assertEqual(list(source.runtime_skins()), ['body.mdl'])
        self.assertEqual(source.tools.exports, 1)


class Skins(unittest.TestCase):
    def studio(self):
        holder = next(c for c in vars(bundled_npc_tests).values() if isinstance(c, type) and 'studio' in vars(c))
        return holder.studio(None, 2), lambda s: holder.rows(None, s)

    def test_skins_keep_their_numbers_and_weak_spots_come_behind_them(self):
        studio, rows = self.studio()
        new = runtime_skins.with_skins(studio, ['a'], [['a'], ['a_paint'], ['a_camo']], lambda name, kind: True)
        self.assertEqual(model_states.skin_names(new), ['', 'skin1', 'skin2'])
        self.assertEqual(rows(new), [(0, 1), (2, 1), (3, 1)])
        lit = model_states.with_states(new, [('weakspot_red', {2: ('b_red', 3)})])
        self.assertEqual(model_states.skin_names(lit)[:4], ['', 'skin1', 'skin2', 'weakspot_red'])
        self.assertEqual(rows(lit)[3:], [(0, 4), (2, 4), (3, 4)])

    def test_a_skin_without_a_fitting_material_keeps_the_default_look(self):
        studio, rows = self.studio()
        new = runtime_skins.with_skins(studio, ['a'], [['a'], ['a_paint'], ['a_camo']], lambda name, kind: name == 'a_camo')
        self.assertEqual(rows(new), [(0, 1), (0, 1), (2, 1)])
        self.assertEqual([name for name, _ in model_states.textures(new)], ['a', 'b', 'a_camo'])

    def test_skins_for_another_model_are_refused(self):
        with self.assertRaises(ValueError):
            runtime_skins.with_skins(self.studio()[0], ['z'], [['z']], lambda name, kind: True)

    def test_only_materials_that_the_model_does_not_have_are_added(self):
        with tempfile.TemporaryDirectory() as folder:
            model = Path(folder) / 'body.mdl'
            self.assertEqual(runtime_skins.materials(model), [])
            placed = {'schema': runtime_skins.SCHEMA, 'slots': ['a'], 'skins': [['a'], [None], ['A_Paint']], 'others': [],
                      'decals': ['b', None, 'B_Art']}
            model.with_suffix(runtime_skins.SUFFIX).write_text(json.dumps(placed))
            self.assertEqual(runtime_skins.materials(model), ['A_Paint', 'B_Art'])

    def test_paks_with_2_materials_for_1_skin_mod_are_found(self):
        import struct
        import port_packages

        def pak(path, rows):
            headers = b''.join(bytes(136) + struct.pack('<I', 0x2000) + bytes(116) for _ in rows)
            data = b''.join(bytes(16) + struct.pack('<QH', base, mod) + bytes(6) for _, base, mod in rows)
            table = b''.join(struct.pack('<QQ4i', guid, 0, 0, at * 256, 1, at * 32) + bytes(40) + struct.pack('<I', 15) + b'matl'
                             for at, (guid, *_) in enumerate(rows))
            head = bytearray(128)
            head[:8] = b'RPak' + struct.pack('<HH', 8, 0)
            struct.pack_into('<5H', head, 72, 0, 0, 0, 2, 0)
            struct.pack_into('<6i', head, 84, 0, len(rows), 0, 0, 0, 0)
            pages = struct.pack('<iiI', 0, 16, len(headers)) + struct.pack('<iiI', 0, 16, len(data))
            path.write_bytes(bytes(head) + pages + table + headers + data)
            return path

        with tempfile.TemporaryDirectory() as folder:
            one = pak(Path(folder) / 'one.rpak', [(1, 7, 5), (2, 7, 6), (3, 8, 5)])
            same = pak(Path(folder) / 'same.rpak', [(1, 7, 5)])
            other = pak(Path(folder) / 'other.rpak', [(4, 7, 6)])
            self.assertEqual(port_packages.skin_mods(one), [(1, 7, 5), (2, 7, 6), (3, 8, 5)])
            self.assertEqual(port_packages.doubled_skin_mods([one, same]), [])
            self.assertEqual(port_packages.doubled_skin_mods([one, other]), [(other, 4, one, 2)])

    def test_a_paint_that_other_models_have_for_other_vertices_is_known(self):
        import port_models

        own = {b'body': ['a'], b'cockpit': ['a_paint'], b'other': ['a_same']}
        frames = {b'body': 'float32', b'cockpit': 'packed', b'other': 'float32'}
        entry = {'body.mdl': {'skinMaterialSlots': 1, 'skins': ['a', 'a_paint', 'a_same', 'a_free', 'a_gone']}}
        with (
            tempfile.TemporaryDirectory() as folder,
            mock.patch.object(port_models, '_source_metadata', lambda d: {'materials': own[d[8:]]}),
            mock.patch.object(port_models, 'required_model_frame_profile', lambda d, path, **faces: frames[d[8:]]),
            mock.patch.object(runtime_skins, 'source_skins', lambda d, e: (['a'], [[n] for n in e['skins']])),
            mock.patch.object(runtime_skins, 'route', lambda d, n: n),
        ):
            for name in own:
                (Path(folder) / f'{name.decode()}.mdl').write_bytes(b'IDST\x35\0\0\0' + name)
            models = sorted(Path(folder).glob('*.mdl'))
            placed = runtime_skins.place(models, entry, lambda routes: set(routes) - {'a_gone'})
            self.assertEqual(placed, {Path(folder) / 'body.mdl': ['a', 'a_free', 'a_paint', 'a_same']})
            self.assertEqual(runtime_skins.of_others(Path(folder) / 'body.mdl'), {'a_paint'})
            self.assertEqual(runtime_skins.read(Path(folder) / 'body.mdl')[1][-1], [None])
            self.assertEqual(runtime_skins.frame_profile(Path(folder) / 'body.mdl', b''), 'float32')
            self.assertEqual(runtime_skins.of_others(Path(folder) / 'other.mdl'), set())

    def test_a_model_whose_faces_give_its_missing_normals_shows_the_paints_of_other_models(self):
        import port_models

        with (
            tempfile.TemporaryDirectory() as folder,
            mock.patch.object(port_models, '_source_metadata', lambda d: {'materials': [d[8:].decode()]}),
            mock.patch.object(port_models, 'required_model_frame_profile',
                              lambda d, path, normals_from_faces=False: 'float32' if d[8:] == b'a' and not normals_from_faces else 'packed'),
            mock.patch.object(runtime_skins, 'source_skins', lambda d, e: (['a'], [[n] for n in e['skins']])),
            mock.patch.object(runtime_skins, 'route', lambda d, n: n),
        ):
            for name in ('a', 'a_paint'):
                (Path(folder) / f'{name}.mdl').write_bytes(b'IDST\x35\0\0\0' + name.encode())
            body = Path(folder) / 'a.mdl'
            models = sorted(Path(folder).glob('*.mdl'))
            for listed, frame in ((['a', 'a_paint'], 'packed'), (['a', 'a_new'], 'float32')):
                runtime_skins.place(models, {'a.mdl': {'skinMaterialSlots': 1, 'skins': listed}}, set)
                self.assertEqual(runtime_skins.frame_profile(body, b''), frame)
                self.assertEqual(runtime_skins.of_others(body), set())

    def test_the_decals_of_a_model_are_in_the_folder_of_its_own_one(self):
        import port_models

        with mock.patch.object(port_models, '_source_metadata', lambda d: {'materials': ['x/body', 'x\\art\\v00\\n0']}):
            self.assertEqual(runtime_skins.source_decals(b'', {'decals': ['v00\\n0', 'v02\\n2']}), ['x\\art\\v00\\n0', 'x\\art\\v02\\n2'])
            self.assertEqual(runtime_skins.source_decals(b'', {'decals': ['z', 'y']}), [])
            self.assertEqual(runtime_skins.source_decals(b'', {}), [])

    def test_a_decal_becomes_a_skin_mod_of_its_name(self):
        with tempfile.TemporaryDirectory() as folder:
            source, model = Path(folder) / 'body.mdl', Path(folder) / 'body.rmdl'
            source.with_suffix(runtime_skins.SUFFIX).write_text(json.dumps({'schema': runtime_skins.SCHEMA, 'decals': ['b', None, 'art', 'gone'], 'decalMods': ['b', 'a1', 'art', 'gone']}))
            model.write_bytes(self.studio()[0])
            guids = {'b': 7, 'art': 9}
            found = runtime_skins.decals(source, model, lambda name, kind: guids.get(name) and {'guid': guids[name]})
            self.assertEqual(found, [{'base': 7, 'material': 9, 'skinMod': 'art'}])

            art = Path(folder) / 'material/art_skn.json'
            art.parent.mkdir()
            art.write_text(json.dumps({'name': 'art', 'glueFlags': '0x2'}))
            data = {'assetsDir': folder, 'files': [{'_type': 'matl', '_path': 'material/art_skn.rpak', '$guid': '0x9'}]}
            runtime_skins.link_decals(data, found * 2)
            self.assertEqual(json.loads(art.read_text()), {'name': 'art', 'glueFlags': '0x2', 'skinModBase': '0x0000000000000007', 'skinMod': 'art'})
            with self.assertRaises(ValueError):
                runtime_skins.link_decals(data, [*found, {**found[0], 'skinMod': 'decal3'}])
            with self.assertRaises(ValueError):  # the game hangs on 2 materials for 1 place
                runtime_skins.link_decals(data, [*found, {**found[0], 'material': 10}])

    def test_a_camo_is_told_from_a_paint_by_its_material(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'm.json'
            for flags, camo in ((0x56000020 | port_camos.FLAG, True), (0x56000020, False)):
                path.write_text(json.dumps({'glueFlags': hex(flags)}))
                self.assertEqual(runtime_skins.shows_camo(path), camo)


if __name__ == '__main__':
    unittest.main()
