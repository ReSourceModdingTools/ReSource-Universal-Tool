"""ReDeploy: which conflicts are a choice, letting a mod win, and removing a mod. Usage: python tests/redeploy_choice_tests.py"""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_bundled_mods as bundled  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
from universal_transactions import keeping  # noqa: E402

VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{1}"\n\t"author"\t"a"\n\t"description"\t"d"\n\t"version"\t"1"\n}}\n'


class Choices(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        (self.game / 'platform/scripts').mkdir(parents=True)
        for patch in (mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'refresh_voices', return_value=[])):
            patch.start()
            self.addCleanup(patch.stop)

    def mod(self, folder, files, ident=None):
        ident = ident or 'Test.' + folder
        root = self.game / 'mods' / folder
        for name, data in {'mod.vdf': VDF.format(folder, ident), **files}.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data.encode() if isinstance(data, str) else data)
        listed = self.game / 'mods/mods.vdf'
        text = redeploy.status_text(listed.read_text() if listed.is_file() else None, ident, True)
        listed.write_bytes(text.encode())

    def choices(self):
        return {c['key']: (c['decide'], c['winner']) for c in redeploy.scan(self.game)['conflicts'] if c['decide']}

    def files(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
                if p.is_file() and 'RUT-backups' not in p.parts}

    def test_the_chosen_game_is_used_before_it_has_a_mod(self):
        library = self.game / 'library'
        for folder in (self.game / 'chosen', library / 'other'):
            (folder / 'paks').mkdir(parents=True)
            (folder / 'game.exe').touch()
        (library / 'other/mods').mkdir()
        import universal_worker

        for named, answer in (({'dependencies': {'gamePaks': str(self.game / 'chosen/paks')}}, 'chosen'), ({}, 'library/other')):
            with mock.patch.object(universal_worker, 'settings', return_value=named), mock.patch.dict(redeploy.os.environ, {redeploy.GAME_ENV: ''}), \
                    mock.patch.object(redeploy, 'game_profile', return_value={'executable': 'game.exe'}), \
                    mock.patch.object(redeploy.game_libraries, 'roots', return_value=[library]):
                self.assertEqual(redeploy.game_root(), redeploy._home(self.game / answer))

    def test_only_files_the_game_reads_and_that_differ_are_a_choice(self):
        same = {'scripts/same.txt': 'x', 'notes/build.json': '1', 'vpk/enable.txt': '1', 'readme.txt': 'a'}
        self.mod('A', {**same, 'scripts/other.txt': 'a'})
        self.mod('B', {**same, 'scripts/other.txt': 'b', 'notes/build.json': '2', 'vpk/enable.txt': '0', 'readme.txt': 'b'})
        self.assertEqual(self.choices(), {'scripts/other.txt': ('file', 'A')})

    def test_shared_file(self):
        self.mod('A', {'scripts/x.txt': 'a', 'scripts/own.txt': 'a'})
        self.mod('B', {'scripts/x.txt': 'b'})
        before = self.files()
        self.assertFalse(redeploy.prefer(self.game, 'A', ['B'])['changed'])
        out = redeploy.prefer(self.game, 'B', ['A'])
        self.assertEqual(out['files_out'], ['mods/A/scripts/x.txt'])
        self.assertEqual(self.choices(), {})
        self.assertEqual({k: v for k, v in before.items() if k != 'mods/A/scripts/x.txt'}, self.files())
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    def test_changed_game_file(self):
        self.mod('A', {'overrides/materials/x.vmt': b'\x00a'})
        self.mod('B', {'overrides/materials/x.vmt': b'\x00b'})
        before = self.files()
        settled = lambda: [c['settled'] for c in redeploy.scan(self.game)['conflicts'] if c['decide']]
        self.assertEqual((self.choices(), settled()), ({'materials/x.vmt': ('priority', 'B')}, [False]))
        out = redeploy.prefer(self.game, 'A', ['B'])
        self.assertEqual((self.choices(), settled()), ({'materials/x.vmt': ('priority', 'A')}, [True]))
        redeploy.prefer(self.game, 'B', ['A'])
        self.assertEqual(self.choices(), {'materials/x.vmt': ('priority', 'B')})
        self.assertEqual((self.game / 'mods/B/mod.vdf').read_text().count('overridePriority'), 1)
        with self.assertRaises(FileNotFoundError):
            redeploy.rollback(self.game, 'redeploy-0')
        redeploy.rollback(self.game, redeploy.history(self.game)['transactions'][0]['id'])
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    @keeping(True)
    def test_remove(self):
        self.mod('A', {'scripts/x.txt': 'a'})
        self.mod('B', {'scripts/x.txt': 'b'})
        before = self.files()
        out = redeploy.remove(self.game, 'A')
        self.assertFalse((self.game / 'mods/A').exists())
        self.assertEqual([m['folder'] for m in redeploy.scan(self.game)['mods']], ['B'])
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    def test_a_mod_that_comes_and_goes_leaves_every_file_as_it_was(self):
        for take_out in (redeploy.remove, lambda game, ident: redeploy.uninstall(game, ['Test.' + ident])):
            for folder in ('A', 'B'):
                self.mod(folder, {'overrides/scripts/x.txt': f'"x"\n{{\n\t"{folder}"\t"1"\n}}\n', 'overrides/scripts/own.txt': '"x"\n{\n\t"own"\t"1"\n}\n'})
            redeploy.merge(self.game)
            before = self.files()
            self.mod('C', {'overrides/scripts/x.txt': '"x"\n{\n\t"C"\t"1"\n}\n', 'overrides/scripts/new.txt': '"x"\n{\n\t"C"\t"1"\n}\n'})
            redeploy.merge(self.game)
            self.assertNotEqual(self.files(), before)
            take_out(self.game, 'C')
            self.assertEqual(self.files(), before)

    def test_remove_of_a_second_copy_keeps_the_first_on(self):
        self.mod('A', {}, 'Test.Same')
        self.mod('B', {}, 'Test.Same')
        self.assertEqual(self.choices(), {'Test_Same': ('remove', 'A')})
        redeploy.remove(self.game, 'B')
        self.assertEqual([(m['folder'], m['load_state']) for m in redeploy.scan(self.game)['mods']], [('A', 'enabled')])

    def test_remove_of_a_mod_that_comes_with_rut_takes_all_of_it(self):
        self.mod('A', {})
        row = {'id': 'own', 'mods': ['Test.A']}
        with (mock.patch.object(bundled, '_receipt', return_value={'own': {'files': {}}}),
              mock.patch.object(bundled, 'catalog', return_value=({'own': row}, [])),
              mock.patch.object(bundled, 'remove', return_value={'ok': True}) as remove):
            redeploy.remove(self.game, 'A')
        remove.assert_called_once_with(self.game.resolve(), 'own')

    def test_only_the_assets_of_an_installed_mod_are_updated(self):
        def paks(*names, data='old'):
            return {'paks/Win64/preload.rson': 'Paks:\n[\n' + ''.join(f'\t"{n}"\n' for n in names) + ']\n', **{f'paks/Win64/{n}': data for n in names}}

        self.mod('A', {'scripts/vscripts/own.gnut': 'mine', 'scripts/vscripts/both.gnut': 'mine', **paks('first.rpak', 'robots.rpak', 'last.rpak')})
        source = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(mock.patch.object(redeploy, 'rpak_info', lambda path: {'streams_known': True, 'streams': [], 'decompressed_bytes': 1}))
        self.enterContext(mock.patch.object(redeploy, 'models_past_memory', lambda path: ()))
        files = {'mod.vdf': VDF.format('A', 'Test.A').replace('"author"\t"a"', '"author"\t"b"'), 'scripts/vscripts/both.gnut': 'new', 'scripts/vscripts/new.gnut': 'new',
                 'overrides/scripts/x.txt': 'new', **paks('robots.rpak', 'effects.rpak', data='new')}
        for name, data in files.items():
            (source / 'A' / name).parent.mkdir(parents=True, exist_ok=True)
            (source / 'A' / name).write_text(data)
        self.assertFalse(redeploy.install_plan(self.game, source / 'A', replace=True, assets_only=True)['ok'])
        plan = redeploy.install_plan(self.game, source / 'A', replace=True, assets_only=True, take_over=['A'])
        self.assertTrue(plan['ok'])
        self.assertEqual(plan['files']['remove'], [])
        self.assertEqual(sorted(rel for _, rel in plan['_writes']), ['mods/A/paks/Win64/effects.rpak', 'mods/A/paks/Win64/robots.rpak'])
        self.assertEqual(plan['_lists']['mods/A/paks/Win64/preload.rson'].decode().split(), ['Paks:', '[', 'first.rpak', 'robots.rpak', 'effects.rpak', 'last.rpak', ']'])
        with self.assertRaisesRegex(ValueError, 'Only an installed mod'):
            redeploy.install_plan(self.game, source / 'A', folder='New', replace=True, assets_only=True)

    def test_a_pak_that_reads_a_stream_of_a_folder_that_is_not_there_is_refused(self):
        source = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'A'
        for name, data in {'mod.vdf': VDF.format('A', 'Test.A'), 'paks/Win64/a.rpak': 'pak', 'paks/Win64/a.starpak': 'data'}.items():
            (source / name).parent.mkdir(parents=True, exist_ok=True)
            (source / name).write_text(data)
        self.enterContext(mock.patch.object(redeploy, 'models_past_memory', lambda path: ()))
        for ref, right in (('mods/A/paks/Win64/a.starpak', True), ('mods/Old/paks/Win64/a.starpak', False), ('paks/Win64/pc_all.starpak', True)):
            with mock.patch.object(redeploy, 'rpak_info', lambda path: {'streams_known': True, 'streams': [{'ref': ref, 'optional': False}], 'decompressed_bytes': 1}):
                plan = redeploy.install_plan(self.game, source)
            self.assertEqual((plan['ok'], [c['kind'] for c in plan['collisions'] if c['blocking']]), (right, [] if right else ['missing_stream']))

    def test_a_folder_or_a_pak_name_of_another_mod_is_refused(self):
        paks = lambda name: {'paks/Win64/preload.rson': f'Paks:\n[\n\t"{name}"\n]\n', f'paks/Win64/{name}': 'data'}
        self.mod('A', {'scripts/old.txt': 'mine', **paks('a.rpak')})
        self.mod('B', paks('b.rpak'))
        source = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(mock.patch.object(redeploy, 'rpak_info', lambda path: {'streams_known': True, 'streams': [], 'decompressed_bytes': 1}))
        self.enterContext(mock.patch.object(redeploy, 'models_past_memory', lambda path: ()))
        self.enterContext(mock.patch.object(redeploy, 'old_paks', lambda *_: ({}, [])))

        def kinds(folder, ident, pak, author='a', **more):
            new = source / f'{folder}-{ident}-{pak}-{author}' / folder
            for name, data in {'mod.vdf': VDF.format(folder, ident).replace('"author"\t"a"', f'"author"\t"{author}"'), **paks(pak)}.items():
                (new / name).parent.mkdir(parents=True, exist_ok=True)
                (new / name).write_text(data)
            plan = redeploy.install_plan(self.game, new, replace=True, **more)
            found = {c['kind'] for c in plan['collisions'] if c['blocking']}
            self.assertEqual(plan['ok'], not found)
            return found

        self.assertEqual(kinds('A', 'Test.A', 'a.rpak'), set())
        self.assertEqual(kinds('A', 'Test.A', 'a.rpak', author='b'), {'other_mod'})
        self.assertEqual(kinds('A', 'Test.X', 'a.rpak'), {'other_mod'})
        self.assertEqual(kinds('A', 'Test.X', 'a.rpak', take_over=['A']), set())
        self.assertEqual(kinds('A', 'Test.A', 'b.rpak'), {'other_pak'})
        self.assertEqual(kinds('A', 'Test.A', 'b.rpak', without=['B']), set())
        self.assertEqual(kinds('C', 'Test.C', 'c.rpak'), set())
        self.assertTrue((self.game / 'mods/A/scripts/old.txt').is_file())

    def test_an_update_keeps_the_paks_whose_models_it_does_not_have(self):
        paks = {}  # pak name: (streams, assets)

        def add(name, *assets, streams=()):
            paks[name] = (streams, [{'type': kind, 'guid': guid, 'name': title, 'dependencies': list(needs)} for kind, guid, title, *needs in assets])

        def files(*names):
            streams = [s for n in names for s in paks[n][0]]
            return {'paks/Win64/preload.rson': 'Paks:\n[\n' + ''.join(f'\t"{n}"\n' for n in names) + ']\n',
                    **{f'paks/Win64/{n}': n for n in (*names, *streams)}}

        add('own.rpak', ('mdl_', '0x1', 'old_a'), ('matl', '0x2', 'm'), streams=['own.starpak'])
        add('shared.rpak', ('mdl_', '0x3', 'old_b'), ('matl', '0x4', 'both'))
        add('needs.rpak', ('mdl_', '0x5', 'old_c', '0x6'))
        add('materials.rpak', ('matl', '0x6', 'goes'))
        add('new.rpak', ('mdl_', '0x7', 'new_a'), ('matl', '0x4', 'both'))
        self.mod('A', files('own.rpak', 'shared.rpak', 'needs.rpak', 'materials.rpak'))
        source = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'A'
        for name, data in {'mod.vdf': VDF.format('A', 'Test.A'), **files('new.rpak')}.items():
            (source / name).parent.mkdir(parents=True, exist_ok=True)
            (source / name).write_text(data)
        info = lambda path: {'streams_known': True, 'streams': [{'ref': 'paks/Win64/' + s} for s in paks[Path(path).name][0]], 'decompressed_bytes': 1}
        listed = lambda host, packages, *_, **__: [{**row, 'package': str(Path(p).resolve())} for p in packages for row in paks[Path(p).name][1]]
        import package_listings

        self.enterContext(mock.patch.object(redeploy, 'rpak_info', info))
        self.enterContext(mock.patch.object(redeploy, 'models_past_memory', lambda path: ()))
        self.enterContext(mock.patch.object(package_listings, 'listed', listed))
        before, folder = self.files(), self.game / 'mods/A/paks/Win64'
        for _ in range(2):  # The second time the installed mod is the updated one.
            plan = redeploy.install_plan(self.game, source, replace=True)
            notes = {c['kind']: c['message'] for c in plan['collisions']}
            self.assertIn('own.rpak', notes['kept_models'])
            if _ == 0:
                self.assertEqual(notes['lost_models'].split(': ')[1], 'old_b, old_c')
                with mock.patch.object(redeploy, 'check_images'), mock.patch.object(redeploy, 'check_effect_names'):
                    out = redeploy.install(self.game, source, replace=True)
            self.assertEqual({p.name for p in folder.iterdir()}, {'own.rpak', 'own.starpak', 'new.rpak', 'preload.rson'})
            self.assertEqual(redeploy._rson_arrays(folder / 'preload.rson')['Paks'], ['own.rpak', 'new.rpak'])
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)


if __name__ == '__main__':
    unittest.main()
