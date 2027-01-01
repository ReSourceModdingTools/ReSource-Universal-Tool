"""Names and IDs that RUT makes up are equal on every PC and never equal for 2 different things.

1. The shared digest equals the one in C++ (tests/guid_tests.cpp has the same values).
2. Each generator is run in new processes with other folders, hash seeds, orders of the input and worker counts.
3. Source check: private_names_allowed.json lists every file that uses a random value, the time or a process ID for text, with
   the reason. A new use fails until it is replaced by foundation/private_names or listed.
"""

import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / part) for part in (
    'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype', 'modules/ReInterface/rui', 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import private_names  # noqa: E402
import rut_pack_time  # noqa: E402

ALLOWED = json.loads((ROOT / 'tests/private_names_allowed.json').read_text(encoding='utf-8'))
MATERIAL = b'"UnlitGeneric"\n{\n"$basetexture" "dev/%s"\n}\n'


def pcf(name, radius):
    """A small PCF with 1 particle system."""
    strings = ['DmeElement', 'root', 'DmeParticleSystemDefinition', name, 'particleSystemDefinitions', 'radius']
    return b''.join((
        b'<!-- dmx encoding binary 5 format pcf 2 -->\n\0',
        struct.pack('<i', len(strings)), *(text.encode() + b'\0' for text in strings),
        struct.pack('<i', 2), struct.pack('<2i', 0, 1), bytes([1]) * 16, struct.pack('<2i', 2, 3), bytes([2]) * 16,
        struct.pack('<iiBii', 1, 4, 15, 1, 1),  # the root lists the system
        struct.pack('<iiBf', 1, 5, 3, radius),
    ))


def names(folder, reverse, workers):
    """What each generator calls the files of a folder. Runs in a process of its own."""
    import effect_identity
    import pcf_pipeline
    import port_native_converter
    import rui_universal_port

    folder = Path(folder)
    order = (lambda rows: sorted(rows, reverse=reverse))
    effects = order(folder.glob('*.pcf'))
    source = pcf_pipeline.parse_batch(effects, workers=workers)
    found = {'effects': pcf_pipeline.own_name(source), 'effects with options': pcf_pipeline.own_name(source, {'b': 1, 'a': 2})}
    for path in order(folder.glob('*.mdl')):
        found['model ' + path.name] = port_native_converter._port_name(path, path.read_bytes())[1:]
    for path in order(folder.glob('*.rpak')):
        found['package ' + path.name] = private_names.package_digest(path.read_bytes())
        found['rui ' + path.name] = rui_universal_port.private_name(
            'hud', 'health', '0x1', hashlib.sha256(path.read_bytes()).hexdigest()
        )
    files = {path.name: path.read_bytes() for path in order(folder.glob('*.vmt'))}
    found['effect digest'] = effect_identity.digest(dict(order((k, v.decode()) for k, v in files.items())), b'x')
    return dict(sorted(found.items()))


class SharedDigest(unittest.TestCase):
    def test_equals_the_one_in_cpp(self):
        self.assertEqual(private_names.digest('ab', 'c'), '43ee655579de01ca739b3f95c1c2d3f46d353b2c0df818064ea594506cdb2617')
        self.assertEqual(private_names.digest('a', 'bc'), '9a8acca1b6c6c0befd3fbc756aed625da998c998f7252e738c4ef061906b9b21')
        self.assertEqual(private_names.digest(b'', b'\xff'), '13aa82a3cf689215e928731c016ee3cdc7d3a3768cc5b180947d4e3404d79bf9')
        package = bytes(range(64))
        self.assertEqual(private_names.package_digest(package), 'f7a25541c60b1ebfaf251d80a6b84677b9cfb5852d7f6fadc02db74c041ed63b')

    def test_a_package_is_what_it_holds(self):
        at, package = rut_pack_time.OFFSET, bytearray(range(64))
        named = private_names.package_digest(package)
        package[at:at + 8] = b'another!'
        self.assertEqual(private_names.package_digest(package), named)
        package[at + 8] ^= 1
        self.assertNotEqual(private_names.package_digest(package), named)


class Generators(unittest.TestCase):
    def made(self, folder, files, seed, reverse=False, workers=1):
        folder.mkdir(parents=True)
        for name, data in sorted(files.items(), reverse=reverse):
            (folder / name).write_bytes(data)
        code = (
            f'import sys, json; sys.path.insert(0, {str(ROOT / "tests")!r}); import private_names_tests as t; '
            f'print("NAMES " + json.dumps(t.names({str(folder)!r}, {reverse}, {workers})))'
        )
        run = subprocess.run(
            [sys.executable, '-c', code], capture_output=True, text=True, env={**os.environ, 'PYTHONHASHSEED': str(seed)}
        )
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        return json.loads(next(line for line in run.stdout.splitlines() if line.startswith('NAMES '))[6:])

    def test_equal_everywhere_and_different_for_different_content(self):
        files = {
            'fire.pcf': pcf('fire', 5), 'smoke.pcf': pcf('smoke', 7), 'crate.mdl': b'IDST crate', 'barrel.mdl': b'IDST barrel',
            'hud.rpak': b'RPak' + bytes(60), 'a.vmt': MATERIAL % b'a', 'b.vmt': MATERIAL % b'b',
        }
        with tempfile.TemporaryDirectory() as home:
            home = Path(home)
            first = self.made(home / 'one', files, 1)
            self.assertEqual(self.made(home / 'another user/deep er', files, 77, reverse=True, workers=4), first)
            self.assertTrue(first['effects'].startswith('fire_'), first)
            self.assertNotEqual(first['effects'], first['effects with options'])
            # The same file names with other content, as a second user has them.
            other = self.made(home / 'two', {name: data[:-1] + bytes([data[-1] ^ 1]) for name, data in files.items()
                                             if name.endswith(('.mdl', '.rpak'))}
                              | {'fire.pcf': pcf('fire', 6), 'smoke.pcf': files['smoke.pcf'],
                                 'a.vmt': MATERIAL % b'c', 'b.vmt': files['b.vmt']}, 1)
        self.assertEqual(other.keys(), first.keys())
        self.assertEqual([key for key in first if first[key] == other[key]], [])

    def material(self, home, files, options=None, **row):
        import port_preflight
        import porting_core

        for name, data in files.items():
            path = home / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        row = {'id': '1', '_root': str(home), 'path': str(home / 'materials/models/gun.vmt'), 'action': 'Convert material', '_drawn_by_model': True, **row}
        named = [port_preflight.deduplicate_conversion_rows([row], {'deduplicate': on, **(options or {})})[0][0] for on in (True, False)]
        found = {porting_core.own_material_name('models/gun', row) for row in named}
        self.assertEqual(len(found), 1, 'the name depends on a switch of the run')
        return found.pop()

    def test_materials_of_models_with_other_files_under_one_route(self):
        files = {'materials/models/gun.vmt': b'"VertexLitGeneric"\n{\n"$basetexture" "models/gun_col"\n}\n', 'materials/models/gun_col.vtf': b'VTF one'}
        with tempfile.TemporaryDirectory() as home:
            home = Path(home).resolve()
            first = self.material(home / 'one', files)
            self.assertRegex(first, r'^models/gun_[0-9a-f]{8}$')
            self.assertEqual(self.material(home / 'another user/deep er', dict(reversed(files.items()))), first)
            others = [self.material(home / 'two', files | {'materials/models/gun_col.vtf': b'VTF two'}),
                      self.material(home / 'three', {name: data for name, data in files.items() if name.endswith('.vmt')}),
                      self.material(home / 'four', files | {'materials/models/gun.vmt': files['materials/models/gun.vmt'] + b' '})]
            self.assertEqual(len({first, *others}), 4)
            # Also one that no model draws or that a plugin drives. Only a caller that gave it a name of its own keeps that.
            self.assertEqual(self.material(home / 'five', files, _drawn_by_model=False), first)
            self.assertEqual(self.material(home / 'six', files, _runtime_proxy_contract='c'), first)
            self.assertEqual(self.material(home / 'seven', files, {'keep_material_names': True}, _drawn_by_model=False), 'models/gun')
            self.assertEqual(self.material(home / 'eight', files, {'keep_material_names': True}), first)

    def test_texts_get_the_final_names_of_materials(self):
        import material_identity

        rows = [{'type': 'matl', 'name': f'material/{name}_sknp.rpak'} for name in ('a/gun_0123abcd', 'a/gun_0123abcd_colpass', 'a/stock', 'a/two_0123abcd', 'a/two_4567abcd')]
        with tempfile.TemporaryDirectory() as home:
            script = Path(home, 'a.gnut')
            script.write_text('"material/a/Gun_sknp.rpak" "material/a/stock_sknp.rpak" "material/a/none_sknp.rpak"')
            material_identity.name_scripts(home, rows)
            self.assertEqual(script.read_text(), '"material/a/gun_0123abcd_sknp.rpak" "material/a/stock_sknp.rpak" "material/a/none_sknp.rpak"')
            script.write_text('"material/a/gun_sknp.rpak"')
            material_identity.name_scripts(home, rows, [{"type": "matl", "name": "material/a/gun_sknp.rpak"}])
            self.assertEqual(script.read_text(), '"material/a/gun_0123abcd_sknp.rpak"')  # its own package comes first
            script.write_text('"material/a/two_sknp.rpak"')
            with self.assertRaises(ValueError):
                material_identity.name_scripts(home, rows)

    def test_a_shared_folder_name_is_never_a_default(self):
        """A tool that needs an owner for its names asks for it."""
        import private_guid
        import source_customization
        from weapons import build as weapons

        with unittest.mock.patch('sys.stderr') as said:
            self.assertRaises(SystemExit, weapons.main, ['mp_weapon_r97', '--game', 'a', '--out', 'b'])
            self.assertIn('--name', ''.join(str(call) for call in said.method_calls))
        for main, args in ((private_guid.main, [['--input', 'a', '--output', 'b', '--rut-root', 'c']]),
                           (source_customization.main, [])):
            with self.subTest(main.__module__), unittest.mock.patch.object(
                sys, 'argv', ['x', 'model', '--source', 'a', '--metadata', 'b', '--layers', '1', '--output', 'c']
            ), unittest.mock.patch('sys.stderr') as said:
                self.assertRaises(SystemExit, main, *args)
                self.assertIn('--namespace', ''.join(str(call) for call in said.method_calls))


class Textures(unittest.TestCase):
    """A texture is named by its original file and what was done to it, never by the bytes a converter wrote."""

    def setUp(self):
        import batch_work_cache

        home = tempfile.TemporaryDirectory()
        self.addCleanup(home.cleanup)
        self.home, self.cache = Path(home.name), batch_work_cache

    def planned(self, folder, pixels, *made_from):
        from port_vmt_surface_model import RGBA8_SRGB, _dds

        path = self.home / folder / 'work.dds'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(_dds(4, 4, 1, RGBA8_SRGB, pixels * 64))
        if made_from:
            self.cache.made_dds(path, *made_from)
        with self.cache.worker_scope(self.home / 'cache'):
            return self.cache.shared_dds(path)

    def test_a_converted_texture_is_named_by_its_source_and_options(self):
        first = self.planned('one', b'a', 'vtf', b'source')['route']
        self.assertEqual(self.planned('another user/deep', b'a', 'vtf', b'source')['route'], first)
        self.assertEqual(self.planned('other encoder', b'b', 'vtf', b'source')['route'], first)
        others = [self.planned(f'other{at}', b'a', *made)['route'] for at, made in enumerate((
            ('vtf', b'other source'), ('vtf linear', b'source'), ('vtf', b'source', True), ()))]
        self.assertEqual(len({first, *others}), 5)

    def test_an_original_is_named_by_its_pixels_and_not_by_its_header(self):
        planned = self.planned('one', b'a')
        data = (self.home / 'one/work.dds').read_bytes()
        self.assertEqual(Path(planned['route']).stem, self.cache.original_name(data))
        spelled = data[:20] + bytes(4) + data[24:32] + b'RUT!' + data[36:]  # no pitch, and a mark of another exporter
        self.assertEqual(self.cache.original_name(spelled), self.cache.original_name(data))
        for at in (128, 12, 148):  # format, height, pixels
            self.assertNotEqual(self.cache.original_name(data[:at] + bytes([data[at] + 1]) + data[at + 1:]), self.cache.original_name(data))
        # A file that took the place of a converted one is not named after that.
        self.planned('two', b'b', 'vtf', b'source')
        self.assertEqual(self.planned('two', b'a')['route'], planned['route'])

    def test_2_contents_under_1_name_are_an_error(self):
        target = self.home / 'target.dds'
        self.cache.stage_shared_dds(self.planned('one', b'a', 'vtf', b'source'), target)
        self.cache.stage_shared_dds(self.planned('two', b'a', 'vtf', b'source'), target)
        with self.assertRaisesRegex(ValueError, '2 different textures'):
            self.cache.stage_shared_dds(self.planned('three', b'b', 'vtf', b'source'), target)

    def test_jobs_that_disagree_about_a_name_are_not_merged(self):
        import porting_core

        jobs = []
        for name, data in (('a', b'1'), ('b', b'1'), ('c', b'2')):
            place = self.home / name / 'assets/texture'
            place.mkdir(parents=True)
            (place / 'scanline.dds').write_bytes(data)
            jobs.append(place.parents[1] / 'build.json')
            jobs[-1].write_text(json.dumps({'version': 8, 'name': name, 'assetsDir': str(place.parent),
                                            'files': [{'_type': 'txtr', '_path': 'texture/scanline.rpak'}]}))
        for name in ('right', 'wrong'):
            (self.home / name).mkdir()
        porting_core.merge_projects(jobs[:2], self.home / 'right', 'right')
        with self.assertRaisesRegex(ValueError, 'Conflicting asset output path'):
            porting_core.merge_projects([jobs[0], jobs[2]], self.home / 'wrong', 'wrong')

    def test_the_maps_of_a_lit_material_are_named_by_their_files(self):
        from port_vmt_surface_model import _made_from

        for name in 'ab':
            (self.home / name).write_bytes(name.encode())
        profile = {'alpha': False, 'maps': {'color': 'a', 'specular': 'b', 'emissive': 'a'}}
        made = _made_from(profile, self.home.joinpath)
        self.assertEqual(made['0'], made['4'])  # the same file, converted the same way
        self.assertNotEqual(made['2'], made['3'])  # the alpha and the color of 1 file
        self.assertNotEqual(_made_from(profile | {'alpha': True}, self.home.joinpath)['0'], made['0'])


def uses():
    """{kind: {file: count of uses}} in the code of RUT, without those that the lines around them show to be harmless."""
    tracked = subprocess.run(
        ['git', 'ls-files', '--cached', '--others', '--exclude-standard'], cwd=ROOT, capture_output=True, text=True, check=True
    ).stdout.splitlines()
    endings, skipped = tuple(ALLOWED['files']), re.compile(ALLOWED['skipped'])
    kinds = {kind: (re.compile(rule['pattern']), tuple(rule.get('files', endings)),
                    [re.compile(harmless) for harmless in rule.get('harmless', {}).values()]) for kind, rule in ALLOWED['kinds'].items()}
    found = {kind: {} for kind in kinds}
    for name in tracked:
        if not name.endswith(endings) or skipped.search(name) or not (ROOT / name).is_file():
            continue
        text = (ROOT / name).read_text(encoding='utf-8-sig', errors='replace')
        lines = text.split('\n')
        for kind, (pattern, kind_endings, harmless) in kinds.items():
            if not name.endswith(kind_endings):
                continue
            places = (text.count('\n', 0, match.start()) for match in pattern.finditer(text))
            around = ('\n'.join(lines[max(0, at - 3):at + 3]) for at in places)
            if count := sum(1 for part in around if not any(rule.search(part) for rule in harmless)):
                found[kind][name] = count
    return found


class Sources(unittest.TestCase):
    def test_no_name_is_made_from_chance_or_time(self):
        for kind, found in uses().items():
            listed = {}
            for reason, files in ALLOWED['kinds'][kind]['allowed'].items():
                self.assertTrue(reason.strip())
                self.assertFalse(listed.keys() & files.keys(), 'listed twice')
                listed.update(files)
            wrong = [f'{name}: {found.get(name, 0)} uses, {listed.get(name, 0)} listed'
                     for name in sorted(found.keys() | listed.keys()) if found.get(name, 0) != listed.get(name, 0)]
            self.assertEqual(wrong, [], f'\n{kind}: make a name that is installed or shared with foundation/private_names. Anything else '
                                        'is listed with its reason in tests/private_names_allowed.json.')

    def test_the_check_sees_new_uses(self):
        for kind, rule in ALLOWED['kinds'].items():
            for line in rule['examples']:
                self.assertRegex(line, rule['pattern'], kind)


if __name__ == '__main__':
    unittest.main()
