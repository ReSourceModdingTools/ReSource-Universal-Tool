"""A loose material that has no converter of its own is connected to what RUT or Season 3 already has.
Usage: python tests/port_connected_materials_tests.py"""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(p) for p in (ROOT / 'tests', ROOT / 'app/scripts', ROOT / 'foundation/scripts', PORTING, PORTING / 'shader_tool/converter-prototype')]

import port_materials  # noqa: E402
import porting_core  # noqa: E402
import port_resolution  # noqa: E402
from model_material_capabilities import drawn_by_the_game  # noqa: E402
from vtf_images_tests import vtf  # noqa: E402
from weapons import material_twins  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

SPRITE = '"Sprite"\n{{\n"$basetexture" "{}"\n"$additive" "1"\n}}\n'


class Connected(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def vmt(self, name, text):
        path = self.root / 'materials' / f'{name}.vmt'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        return path

    def refused(self, name, text='"NoSuchShader"\n{\n}\n'):
        return {'path': self.vmt(name, text).as_posix(), '_root': str(self.root), 'status': 'Unsupported', 'action': 'Unsupported'}

    def use(self, row, *rows, sources=()):
        game = material_twins.TargetGame(None, self.root)
        game.rows = [{'name': name, 'guid': '0x1', 'package': 'common.rpak'} for name in rows]
        with (
            mock.patch.object(material_twins, 'installed', lambda: game),
            mock.patch.object(port_resolution, 'installed_source_games', lambda work='.': iter(sources)),
            mock.patch.object(game, 'materials', lambda names: {n: next(iter(game.by_name[n].items())) for n in names if n in game.by_name}),
        ):
            material_twins.use_game_materials([row])
        return row

    def test_a_subrect_names_the_part_it_shows(self):
        text = '"Subrect"\n{\n"$material" "Decals\\Mark"\n"$pos" "64 0"\n"$size" "32 16"\n}\n'
        self.assertEqual(port_materials.subrect(self.vmt('cut', text)), ('decals/mark', 64, 0, 32, 16))
        self.assertIsNone(port_materials.subrect(self.vmt('other', '"UnlitGeneric"\n{\n"$basetexture" "white"\n}\n')))
        self.assertIsNone(port_materials.subrect(self.root / 'absent.vmt'))

    def test_a_subrect_of_all_of_the_page_beside_it_draws_the_page(self):
        page = self.vmt('decals/mark', '"LightmappedGeneric"\n{\n"$basetexture" "decals/mark_col"\n"$translucent" "1"\n}\n')
        (page.parent / 'mark_col.vtf').write_bytes(vtf(13, 32, 16, 5)[0])
        text = '"Subrect"\n{{\n"$material" "decals/mark"\n"$pos" "{}"\n"$size" "{}"\n"$decalscale" ".25"\n}}\n'
        cut = self.vmt('decals/cut', text.format('0 0', '32 16'))
        self.assertEqual(port_materials.shown_vmt(cut), page.resolve())
        self.assertEqual(port_materials.shown_vmt(page), page)
        found = port_materials.inspect_material_use(cut, owned=False)
        self.assertEqual((found['supported'], found['draw_family']), (True, 'rgdp'))
        self.assertIn('scale 0.25', ' '.join(found['notes']))
        for place, size in (('16 0', '16 16'), ('0 0', '16 16')):
            part = self.vmt('decals/part', text.format(place, size))
            self.assertEqual(port_materials.shown_vmt(part), part)

    def test_a_subrect_from_the_corner_is_taken_from_the_source_game(self):
        source = mock.Mock(id='some', data={'label': 'Some Game'})
        source.holders = lambda guids: {guid: ['x/world.rpak'] for guid in guids}
        text = '"Subrect"\n{{\n"$material" "decals/mark"\n"$pos" "{} 0"\n"$size" "32 16"\n}}\n'
        row = self.use(self.refused('decals/cut', text.format(0)), sources=[mock.Mock(source=source)])
        self.assertEqual((row['status'], row['_target_rename'], row['_source_size']), ('Ready', 'decals/cut', (32, 16)))
        self.assertIn('converted from world.rpak of Some Game', row['note'])
        self.assertEqual(self.use(self.refused('decals/part', text.format(64)), sources=[mock.Mock(source=source)])['status'], 'Unsupported')

    def test_a_material_of_the_same_name_is_the_one_of_the_game(self):
        row = self.use(self.refused('fx/glow'), 'material/fx/glow_rgdu.rpak')
        self.assertEqual((row['status'], row['_target_name'], row['_target_family'], row['_target_rename']), ('Ready', 'fx/glow', 'rgdu', None))

    def test_a_material_that_looks_the_same_is_added_under_its_own_name(self):
        self.vmt('cable/line', SPRITE.format('cable/line'))
        row = self.use(self.refused('cable/rope', SPRITE.format('cable/line')), 'material/cable/line_rgdu.rpak')
        self.assertEqual((row['status'], row['_target_name'], row['_target_rename']), ('Ready', 'cable/line', 'cable/rope'))

    def test_a_material_that_nothing_looks_like_stays_refused(self):
        self.vmt('cable/line', SPRITE.format('cable/line'))
        row = self.use(self.refused('cable/rope', SPRITE.format('cable/other')), 'material/cable/line_rgdu.rpak')
        self.assertEqual(row['status'], 'Unsupported')

    def test_the_packages_of_what_a_material_uses_come_along(self):
        for name in ('first.rpak', 'second.rpak', 'third.rpak'):
            (self.root / name).write_bytes(b'')
        packages = [str(self.root / name) for name in ('first.rpak', 'second.rpak', 'third.rpak')]
        # material 1 > shader set 2 > stage 3 > 4, which no package has. Material 9 is not asked for.
        listed = {packages[0]: [('1', ['0x2']), ('9', ['0x8'])], packages[1]: [('2', ['0x3'])], packages[2]: [('3', ['0x4']), ('8', [])]}
        tools = mock.Mock()
        tools.index.return_value = 'index', []
        tools.listed = lambda paks: [{'guid': f'0x{guid}', 'dependencies': uses} for pak in paks for guid, uses in listed[pak]]
        where = {material_twins.tf2port.guid_key(guid): pak for pak, rows in listed.items() for guid, _ in rows}
        tools.locate = lambda index, guids: {guid: [{'package': where[guid]}] if guid in where else [] for guid in guids}
        game = material_twins.TargetGame(tools, self.root)
        self.assertEqual(game.with_dependencies(packages[:1], ['0x1']), packages)
        self.assertEqual(game.with_dependencies(packages[:1], ['0x9']), [packages[0], packages[2]])

    def test_a_renamed_material_keeps_its_family_and_loses_its_old_guid(self):
        assets, old = self.root / 'assets', Path('material/cable/line_rgdu.json')
        (assets / old).parent.mkdir(parents=True)
        (assets / old).write_text('{"name": "cable/line", "width": 8}', encoding='utf-8')
        (assets / old.with_suffix('.uber')).write_bytes(b'uber')
        entries = [{'_type': 'matl', '_path': 'material/cable/line_rgdu.rpak', '$guid': '0x1'}]
        port_materials._rename_material(assets, entries, old, 'fx/rope')
        self.assertEqual(entries, [{'_type': 'matl', '_path': 'material/fx/rope_rgdu.rpak'}])
        self.assertEqual(json.loads((assets / 'material/fx/rope_rgdu.json').read_text(encoding='utf-8')), {'name': 'fx/rope', 'width': 8})
        self.assertEqual((assets / 'material/fx/rope_rgdu.uber').read_bytes(), b'uber')
        self.assertFalse((assets / old).exists())

    def test_a_model_shows_a_pattern_for_a_material_without_a_conversion(self):
        row = self.refused('models/dev/ball')
        row['note'] = 'The shader NoSuchShader has no Season 3 conversion.'
        porting_core.use_placeholder(row, 'rgdc')
        self.assertEqual((row['status'], row['action']), ('Ready', 'Placeholder material'))
        self.assertEqual(row['_fallback_materials'], [('models/dev/ball', 'rgdc')])
        warning = porting_core.fallback_warning(row, *row['_fallback_materials'][0])
        self.assertIn('models/dev/ball: The shader NoSuchShader has no Season 3 conversion.', warning)
        self.assertIn('no source material provider', porting_core.fallback_warning({}, 'models/dev/ball', 'rgdc'))

    def panel(self, *lines, shader='UnlitGeneric'):
        keys = ('"$basetexture" "vgui/mark"', '"$translucent" "1"', '"$vertexcolor" "1"', '"$vertexalpha" "1"', '"$ignorez" "1"', *lines)
        found = port_materials.inspect_material(
            self.vmt('vgui/mark', f'"{shader}"\n{{\n' + '\n'.join(keys) + '\n}\n'), self.root, draw_family='rgdu')
        return found.get('parameters') if found['supported'] else None

    def test_an_image_of_a_panel_keeps_its_opacity_and_cutoff(self):
        plain = {'PANEL_LAYERS': 1, 'SINGLE_PANEL': 1, 'opacity': 1}
        self.assertEqual(self.panel(), plain)
        self.assertEqual(self.panel('"$alpha" "0"'), {**plain, 'opacity': 0})
        self.assertEqual(self.panel('"$alphatest" "1"', '"$alphatestreference" "0.1"')['ALPHA_TEST'], 0.1)
        self.assertIsNone(self.panel('"$additive" "1"', '"$bumpmap" "vgui/other"'))

    def test_an_image_of_a_panel_can_turn(self):
        turn = '"TextureTransform"\n{\n"rotateVar" "$angle"\n"%s" "$mark"\n"resultVar" "$basetexturetransform"\n}\n'
        steps = '"$angle" "0"\n"Proxies"\n{\n"LinearRamp"\n{\n"rate" "90"\n"initialValue" "0"\n"resultVar" "$angle"\n}\n%s}'
        found = self.panel(steps % turn.replace('"%s" "$mark"\n', ''))
        self.assertEqual(found['MOVED_0'], 1)
        self.assertIn('LAYER1_ROTATION', found['visual_program']['outputs'])
        self.assertIsNone(self.panel(steps % (turn % 'translateVar')))

    def test_a_panel_draws_every_blend_and_tint_of_its_material(self):
        def found(shader, *lines):
            text = f'"{shader}"\n{{\n"$basetexture" "vgui/mark"\n' + '\n'.join(lines) + '\n}\n'
            return port_materials.inspect_material(self.vmt('vgui/mark', text), self.root, draw_family='rgdu')

        light = found('Basic', '"$additive" "1"', '"$vertexcolor" "1"', '"$vertexalpha" "1"', '"$surfaceprop" "default"')
        self.assertEqual(light['template'], 'vgui/damageindicator_3d')
        self.assertEqual(light['parameters'], {'PANEL_LAYERS': 1, 'SINGLE_PANEL': 1, 'opacity': 1})
        plain = found('Basic', '"$translucent" "1"', '"$additive" "0"', '"$color" "[2 1 1]"')
        self.assertEqual(plain['template'], 'vgui/btn_bg_over')
        self.assertEqual({key: plain['parameters'].get(key) for key in ('NO_VERTEX_COLOR', 'NO_VERTEX_ALPHA', 'tint', 'SOLID')},
                         {'NO_VERTEX_COLOR': 1, 'NO_VERTEX_ALPHA': 1, 'tint': [2, 1, 1], 'SOLID': None})
        self.assertEqual(found('Basic', '"$alphatest" "1"')['parameters']['SOLID'], 1)
        strip = found('UnlitTwoTexture', '"$texture2" "dev/noise"', '"$additive" "1"', '"$speed" "-2"', '"Proxies"\n{',
                      '"AnimatedTexture"\n{\n"animatedTextureVar" "$texture2"\n"animatedTextureFrameNumVar" "$frame2"\n"animatedTextureFrameRate" "30"\n}',
                      '"TextureScroll"\n{\n"textureScrollVar" "$basetexturetransform"\n"textureScrollRate" "$speed"\n"textureScrollAngle" "0"\n}\n}')
        self.assertEqual((strip['parameters']['FRAME_RATE_1'], strip['parameters']['MOVED_0']), (30, 1))
        self.assertEqual(strip['parameters']['visual_program']['instructions'][0], ('linearramp', [-2, 0]))

    def test_a_texture_comes_from_the_game_of_its_material(self):
        first, second = self.root / 'first', self.root / 'second'
        for game, names in ((first, ('both',)), (second, ('both', 'one'))):
            for name in names:
                path = game / 'materials/fx' / f'{name}.vtf'
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'VTF')
        row = {'path': str(second / 'materials/fx/a.vmt'), '_root': str(second)}
        for name in ('both', 'one'):
            found = porting_core.material_texture(row, 'fx/' + name, [first])
            self.assertEqual(found, (second / 'materials/fx' / f'{name}.vtf', second))
        beside = {**row, '_root': str(first / 'materials')}
        self.assertEqual(porting_core.material_texture(beside, 'fx/one', [first])[1], second)
        self.assertIsNone(porting_core.material_texture(row, 'fx/none', [first]))

    def test_a_name_that_starts_with_a_digit_stays(self):
        from material_creator import ASSET_NAME
        self.assertEqual(porting_core.material_name('VGUI/hud/800corner1'), 'vgui/hud/800corner1')
        self.assertTrue(ASSET_NAME.fullmatch('vgui/hud/800corner1'))
        for name in ('a b', '_a', ''):
            made = porting_core.material_name(name)
            self.assertNotEqual(made, name)
            self.assertTrue(ASSET_NAME.fullmatch(made))

    def test_a_file_without_a_folder_is_unpacked(self):
        def export(arguments):
            files = arguments[-1]
            for name in ('Lists.txt', 'scripts/a.txt', 'export-list.json'):
                (files / name).parent.mkdir(parents=True, exist_ok=True)
                (files / name).write_text(name, encoding='utf-8')
            return {'passed': True}

        tools = mock.Mock(_json=export, cache=None)
        tools.list = lambda archives: [{'package': 'game.vpk', 'name': name} for name in ('Lists.txt', 'scripts/a.txt')]
        source = mock.Mock(data={'label': 'Some Game'}, archives=lambda: [Path('game.vpk')])
        work = self.root / 'work'
        found = SourceFiles(tools, source, work).unpack(['lists.txt', 'scripts/a.txt'])
        self.assertTrue(all(path.is_file() for path in found.values()))
        self.assertFalse((work / 'export-list.json').exists())

    def test_a_template_brings_its_texture_animation(self):
        export, files = self.root / 'export', {}
        for name, kind, version in (('material/a.json', 'matl', 15), ('texture_anim/b.txan', 'txan', 1), ('model/c.rmdl', 'mdl_', 10)):
            path = export / name
            path.parent.mkdir(parents=True)
            path.write_text('{}', encoding='utf-8')
            files[str(path)] = {'type': kind, 'version': version, 'guid': hex(len(files) + 1)}
        template = {'material_json': str(export / 'material/a.json'), 'assets_root': str(export)}
        with mock.patch('port_packages.load_source_evidence', lambda root: files):
            with self.assertRaisesRegex(ValueError, 'type mdl_, which has no place in a material'):
                port_materials._copy_native_graph(template, self.root / 'refused')
            files.popitem()
            entries, _, _ = port_materials._copy_native_graph(template, self.root / 'assets')
        self.assertEqual([e['_type'] for e in entries], ['matl', 'txan'])
        self.assertTrue((self.root / 'assets/texture_anim/b.txan').is_file())

    def test_the_game_pairs_a_material_with_its_shader(self):
        header = bytearray(208)
        header[88:96] = (0xAB12).to_bytes(8, 'little')
        stock = {'version': 15, 'nativeHeaderHex': header.hex(), 'shaderSet': '0xAB12'}
        self.assertTrue(drawn_by_the_game(stock))
        self.assertTrue(drawn_by_the_game({**stock, 'shaderSet': '0xab12'}))
        for other in ({'shaderSet': '0xAB13'}, {'shaderSet': 'shaderset/made.rpak'}, {'version': 12}, {'nativeHeaderHex': None}):
            self.assertFalse(drawn_by_the_game({**stock, **other}))

    def test_a_material_without_a_model_is_tried_for_every_use(self):
        tried = []

        def inspect(path, root, policy, **context):
            tried.append((context.get('draw_family'), context.get('runtime_proxy_contract')))
            return {'supported': context.get('draw_family') == 'rgdu', 'notes': [], 'parsed': {'proxies': [], 'values': {}, 'shader': 'x'}}

        path = self.vmt('fx/a', SPRITE.format('white'))
        with mock.patch.object(port_materials, 'inspect_material', inspect), mock.patch.object(port_materials, '_live_inputs', lambda parsed: []):
            found = port_materials.inspect_material_use(path, owned=False)
            self.assertEqual((found['supported'], found['draw_family']), (True, 'rgdu'))
            self.assertIn('made for flat panels and marks', found['notes'][0])
            self.assertEqual({family for family, _ in tried[1:]}, set(port_materials.USES))
            self.assertFalse(port_materials.inspect_material_use(path, owned=True)['supported'])
            self.assertFalse(port_materials.inspect_material_use(path, policy='strict', owned=False)['supported'])

    def test_the_package_of_a_missing_file_is_found_in_the_installed_games(self):
        row = {'missing_dependencies': ['a'], '_packaged_routes': {'a': {'file': 'materials/fx/a.vtf'}, 'b': {'file': 'materials/fx/b.vtf'}}}
        game = mock.Mock(names={'materials/fx/a.vtf': ('x/some.vpk', 1)})
        with mock.patch.object(port_resolution, 'installed_source_games', lambda work='.': iter([game])):
            self.assertEqual(port_resolution.installed_source_packages([row]), ['x/some.vpk'])
            self.assertEqual(port_resolution.installed_source_packages([{**row, 'missing_dependencies': []}]), [])


if __name__ == '__main__':
    unittest.main()
