"""Every plugin folder says what it is for, and RePlug shows it. Usage: python tests/plugin_info_tests.py"""

from pathlib import Path
import json
import re
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReDeploy/scripts')]
import rut_paths  # noqa: E402
import universal_replug as replug  # noqa: E402
from universal_transactions import keeping  # noqa: E402


class PluginInfo(unittest.TestCase):
    def test_every_folder_has_valid_info(self):
        # A folder without plugin.json holds code that the plugins share: each of its sources is built into another folder's plugin.
        built = ' '.join(p.read_text(encoding='utf-8') for p in (ROOT / 'plugins').glob('*/build-profile.json')).replace('\\', '/')
        folders = []
        for folder in (p for p in (ROOT / 'plugins').iterdir() if p.is_dir()):
            sources = [p.name for p in folder.glob('*.cpp')]
            if (folder / replug.INFO).is_file() or any(f'{folder.name}/{name}' not in built for name in sources):
                folders.append(folder)
        self.assertTrue(folders)
        owners = {}
        for folder in folders:
            with self.subTest(plugin=folder.name):
                info = replug.read_info(folder / replug.INFO)
                self.assertNotRegex(info['label'] + info['about'], r'[\u00b7\u2022\u2014|]|TF2')
                self.assertNotIn(b'\r', (folder / replug.INFO).read_bytes())
                for name in info['files']:
                    self.assertEqual(name, Path(name).name)
                    self.assertNotIn(name.lower(), owners)
                    owners[name.lower()] = folder.name

    def test_built_dlls_are_described(self):
        for dll in (ROOT / 'plugins').rglob('*.dll'):
            folder = ROOT / 'plugins' / dll.relative_to(ROOT / 'plugins').parts[0]
            names = [f.lower() for f in replug.read_info(folder / replug.INFO)['files']]
            self.assertIn(dll.name.lower(), names)

    def test_listing_describes_installed_and_other_plugins(self):
        profile = next(
            g for g in json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values() if g.get('pluginDir')
        )
        known = next(i for i in replug.bundled_plugins()[0] if i['files'])
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / profile['executable']).parent.mkdir(parents=True, exist_ok=True)
            (root / profile['executable']).touch()
            folder = replug.Layout(root).folder
            folder.mkdir(parents=True, exist_ok=True)
            for name in (known['files'][0].upper(), 'SomebodyElse.dll'):
                (folder / name).touch()
            with mock.patch.object(replug, '_running', return_value=False):
                value = replug.listing(root)
        rows = {p['name'].lower(): p for p in value['plugins']}
        self.assertEqual(rows[known['files'][0].lower()]['about'], known['about'])
        self.assertEqual(rows['somebodyelse.dll']['about'], '')
        self.assertEqual([b['label'] for b in value['bundled'] if b['installed']], [known['label']])
        self.assertEqual(len(value['bundled']), len(list((ROOT / 'plugins').glob('*/' + replug.INFO))))

    def test_plugin_settings_are_named_and_change_in_the_game(self):
        profiles = json.loads(replug.PROFILES.read_text(encoding='utf-8'))
        for row in profiles['components'].values():
            if isinstance(row, dict) and row.get('settings'):
                self.assertEqual(set(row['settings']), set(row['settingLabels']))
        for game in profiles['games'].values():
            for key in game['components']:
                row = profiles['components'][key]
                if not row.get('settings'):
                    continue
                with self.subTest(game=game['label'], plugin=key), tempfile.TemporaryDirectory() as work:
                    root = Path(work)
                    (root / game['executable']).touch()
                    layout, name = replug.Layout(root), Path(row['installPath']).name
                    self.assertEqual(replug._settings_of(layout, name), [])  # it has not run yet
                    path = replug._diagnostics().read_settings(root, key)[0]
                    path.parent.mkdir(parents=True)
                    setting, (low, _) = next(iter(row['settings'].items()))
                    path.write_text(json.dumps({setting: low}), encoding='utf-8')
                    with mock.patch.object(replug, '_running', return_value=False):
                        value = replug.set_settings(root, name, [f'{setting}={low + 1}'])
                        self.assertEqual([s['value'] for s in value['settings']], [low + 1])
                        with self.assertRaises(ValueError):
                            replug.set_settings(root, name, [f'{setting}={low - 1}'])
                    with mock.patch.object(replug, '_running', return_value=True), self.assertRaises(replug.Refused):
                        replug.set_settings(root, name, [f'{setting}={low}'])

    def test_every_component_with_source_can_be_built(self):
        tool = replug._diagnostics()
        dlls = {row[2].lower() for row in tool.COMPONENTS.values()}
        found = {f.lower() for i in replug.bundled_plugins()[0] if replug._can_build(i['files'], i['binaries']) for f in i['files']}
        self.assertEqual(found, dlls)

    def test_build_asks_only_for_the_missing_folder(self):
        game = next(g for g in json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values())
        dll = replug._diagnostics().COMPONENTS['cpu'][2]
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / game['executable']).touch()
            with self.assertRaises(replug.Refused) as caught:
                replug.build(root, [dll], dict(sdk_source=str(root)))
            self.assertEqual(caught.exception.needs, 'sdk-source')

    def test_offered_plugins_install_with_what_they_need(self):
        """Every plugin RUT offers, on an empty copy of every game it fits, with and without the plugin loader."""
        profiles = json.loads(replug.PROFILES.read_text(encoding='utf-8'))
        for game in (g for g in profiles['games'].values() if g.get('pluginDir')):
            loader = game.get('pluginLoader')
            for with_loader in (True, False) if loader else (False,):
                for label in [
                    i['label'] for i in replug.bundled_plugins()[0]
                    if i['binaries'] and not (loader and loader['file'] in i['files'])
                ]:
                    with self.subTest(game=game['label'], loader=with_loader, plugin=label):
                        self.check_offer(game, loader if with_loader else None, label)

    def test_mods_that_come_with_rut_have_their_plugins(self):
        """No bundled mod names a plugin that is not built or that RUT cannot offer."""
        plugins = {i['id']: i for i in replug.bundled_plugins()[0]}

        def built(info):
            return bool(info['binaries']) and all((ROOT / info['binaries'] / file).is_file() for file in info['files'])

        for ident, path in rut_paths.mod_entries().items():
            for name in json.loads(path.read_text(encoding='utf-8')).get('plugins', []):
                with self.subTest(mod=ident, plugin=name):
                    holders = [i for i in plugins.values() if name in [p['id'] for p in i.get('parts', ())]]
                    self.assertTrue(any(map(built, [plugins[name], *holders])), 'Neither the plugin nor a pack with it is built')

    def check_offer(self, game, loader, label):
        with tempfile.TemporaryDirectory() as work, mock.patch.object(replug, '_running', return_value=False):
            root = Path(work)
            for name in [game['executable']] + ([loader['dir'] + '/' + loader['file']] if loader else []):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).touch()

            def files():
                return {p.relative_to(root).as_posix() for p in root.rglob('*')
                        if p.is_file() and replug.STATE not in p.parts and p.name != game.get('pluginListing')}

            def offer():
                return next(b for b in replug.listing(root)['bundled'] if b['label'] == label)

            before, offered = files(), offer()
            if offered.get('pack'):
                self.skipTest('it comes with the plugin it is a part of')
            if not offered['sources']:
                self.skipTest('its DLL is not built, or it is not for this game')
            layout = replug.Layout(root)
            last = Path(offered['sources'][-1]).name
            if layout.needs(last):
                with self.assertRaises(replug.Refused):
                    replug.install(root, offered['sources'][-1:])
                self.assertEqual(files(), before)
            names = [row['name'] for row in replug.install(root, offered['sources'])['installed']]
            self.assertTrue(offer()['installed'])
            self.assertTrue(layout.target(last).is_file())
            rows = {p['name']: p for p in replug.listing(root)['plugins']}
            self.assertEqual(set(rows), set(names))
            self.assertEqual({n.lower() for n in layout.active()},
                             {n.lower() for n in names if layout.listed and not layout.is_nested(n)})
            if len(names) > 1:
                self.assertFalse(rows[names[0]]['removable'])
                with self.assertRaises(replug.Refused):
                    replug.remove(root, names[:1])
            replug.remove(root, names)
            self.assertEqual(files(), before)


class GameFolder(unittest.TestCase):
    """Game folders made for the test. The DLLs of others are stand-ins."""

    def setUp(self):
        games = json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()
        self.profile = next((g for g in games if g.get('pluginLoader')), None)
        info = self.profile and replug._bundled(self.profile['pluginLoader']['file'])
        if not info:
            self.skipTest('no game loads plugins through a loader')
        self.dll = ROOT / info['binaries'] / info['files'][0]
        if not self.dll.is_file():
            self.skipTest('the loader is not built')
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name).resolve() / 'game'
        self.other = Path(work.name).resolve() / 'Other.dll'
        self.write(self.other, b'other')
        self.write(self.root / self.profile['executable'], b'')
        self.layout = replug.Layout(self.root)
        real = replug._check_plugin
        for name, value in (
            ('_running', lambda root: False),
            ('_check_plugin', lambda layout, dll: real(layout, dll) if layout.is_loader(dll.name) else None),
        ):
            patcher = mock.patch.object(replug, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    @staticmethod
    def write(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def files(self):
        return {p.relative_to(self.root).as_posix(): p.read_bytes() for p in self.root.rglob('*')
                if p.is_file() and replug.STATE not in p.parts}

    def active(self):
        return replug.Layout(self.root).active()


class Loader(GameFolder):
    """The plugin loader RUT comes with."""

    def test_empty_game(self):
        before = self.files()
        replug.install(self.root, [self.dll])
        self.assertTrue(self.layout.loader.is_file())
        self.assertEqual(self.active(), [])
        replug.install(self.root, [self.other])
        self.assertEqual(self.active(), ['Other.dll'])
        replug.remove(self.root, ['Other.dll', self.dll.name])
        self.assertEqual(self.files(), before)

    def test_direct_plugin_keeps_loading(self):
        self.write(self.layout.direct / 'Mine.dll', b'mine')
        self.write(self.layout.direct / 'Mine.json', b'settings')
        before = self.files()
        value = replug.install(self.root, [self.dll])
        self.assertEqual([p.name for p in self.layout.direct.glob('*.dll')], [self.dll.name])
        self.assertEqual((self.layout.managed / 'Mine.dll').read_bytes(), b'mine')
        self.assertEqual((self.layout.managed / 'Mine.json').read_bytes(), b'settings')
        self.assertEqual(self.active(), ['Mine.dll'])
        self.assertEqual(len(value['moved']), 2)
        replug.remove(self.root, [self.dll.name])
        self.assertEqual(self.files(), before)

    def test_direct_plugin_of_rut_keeps_its_record(self):
        replug.install(self.root, [self.other])
        before = self.files()
        with self.assertRaisesRegex(replug.Refused, 'loads only 1'):
            second = self.other.with_name('Second.dll')
            self.write(second, b'second')
            replug.install(self.root, [second])
        self.assertEqual(self.files(), before)
        replug.install(self.root, [self.dll, second])
        self.assertEqual(sorted(self.active()), ['Other.dll', 'Second.dll'])
        with self.assertRaisesRegex(replug.Refused, 'Remove those first'):
            replug.remove(self.root, [self.dll.name])
        replug.remove(self.root, ['Second.dll', self.dll.name])
        self.assertEqual(self.files(), before)
        replug.remove(self.root, ['Other.dll'])
        self.assertEqual(list(self.files()), [self.profile['executable']])

    def test_foreign_loader_stays_and_counts(self):
        self.write(self.layout.loader, b'from elsewhere')
        before = self.files()
        with self.assertRaisesRegex(replug.Refused, 'from elsewhere'):
            replug.install(self.root, [self.dll])
        self.assertEqual(self.files(), before)
        row = next(b for b in replug.listing(self.root)['bundled'] if self.dll.name in b['files'])
        self.assertEqual((row['installed'], row['sources']), (True, []))
        replug.install(self.root, [self.other])
        self.assertEqual(self.active(), ['Other.dll'])
        with self.assertRaisesRegex(replug.Refused, 'RUT did not install it'):
            replug.remove(self.root, [self.dll.name])

    def test_standalone_installer_record_is_taken_over(self):
        self.write(self.layout.loader, b'older')
        record = self.root / '.resource-plugin-installer/installed.json'
        target = self.layout.rel(self.layout.loader).replace('/', '\\')
        self.write(record, json.dumps(dict(Files=[dict(Target=target), dict(Target='keep.txt')])).encode())
        replug.install(self.root, [self.dll])
        self.assertEqual(json.loads(record.read_text(encoding='utf-8'))['Files'], [dict(Target='keep.txt')])
        replug.remove(self.root, [self.dll.name])
        self.assertEqual(self.layout.loader.read_bytes(), b'older')

    @keeping(True)
    def test_rollback(self):
        self.write(self.layout.direct / 'Mine.dll', b'mine')
        before = self.files()
        installed = replug.install(self.root, [self.dll])['transaction']
        after = self.files()
        removed = replug.remove(self.root, [self.dll.name])['transaction']
        replug.rollback(self.root, removed)
        self.assertEqual(self.files(), after)
        replug.rollback(self.root, installed)
        self.assertEqual(self.files(), before)

    def test_listed_first(self):
        rows = json.loads(replug.PROFILES.read_text(encoding='utf-8'))['components'].values()
        first = next(r['installPath'] for r in rows if isinstance(r, dict) and r.get('listFirst'))
        self.write(self.other.with_name(Path(first).name), b'first')
        replug.install(self.root, [self.dll, self.other])
        replug.install(self.root, [self.other.with_name(Path(first).name)])
        self.assertEqual(self.active(), [Path(first).name, 'Other.dll'])

    def test_made_file(self):
        script = self.other.with_name('maker.py')
        self.write(script, b"WITHOUT = 'No game.'\nbody = b'made'\ndef make():\n    return body\n")
        data = [dict(source=script, to='Other.data', make=True, beside=True)]
        with mock.patch.object(replug, '_bundled', lambda name: dict(data=[dict(d) for d in data], voices=None)):
            replug.install(self.root, [self.other])
            made = self.layout.direct / 'Other.data'
            self.assertEqual(made.read_bytes(), b'made')
            self.write(script, script.read_bytes().replace(b"b'made'", b'None'))
            value = replug.install(self.root, [self.other])
            self.assertIn('No game.', value['notes'][0]['detail'])
        self.assertEqual(made.read_bytes(), b'made')
        replug.remove(self.root, ['Other.dll'])
        self.assertFalse(made.is_file())


class Packs(GameFolder):
    """A plugin made of others takes their place. Every pack that comes with RUT, with stand-ins for the DLLs."""

    @classmethod
    def packs(cls):
        return [i for i in replug.bundled_plugins()[0] if i['parts']]

    def setUp(self):
        super().setUp()
        for name, value in (('_add_voices', None), ('_remove_voices', None)):
            patcher = mock.patch.object(replug, name, lambda *a, value=value, **k: value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.write(self.layout.loader, b'loader')
        self.layout = replug.Layout(self.root)

    def dll_of(self, name, body=None):
        path = self.other.with_name(name)
        self.write(path, body or name.encode())
        return path

    def each(self):
        for info in self.packs():
            for path in sorted(self.root.rglob('*'), reverse=True):
                path.unlink() if path.is_file() else path.rmdir()
            self.write(self.root / self.profile['executable'], b'')
            self.write(self.layout.loader, b'loader')
            self.layout = replug.Layout(self.root)
            yield info

    def made(self):
        """Data files that are made from the user's games are not made here."""
        def without(name, data, work):
            for entry in data:
                if entry['make'] or not entry['source'].is_file():
                    entry['source'] = None
            return []
        return mock.patch.object(replug, '_make_data', without)

    @keeping(True)
    def test_takes_the_place_of_its_parts(self):
        for info in self.each():
            with self.made():
                self.write(self.layout.listing, b'# order\nBefore.dll\n')
                self.write(self.layout.managed / 'Before.dll', b'x')
                names = self.old_listed(info)
                off = names[-1]
                # The last one is switched off: in the folder, not in the list.
                text = self.layout.listing_text().replace(off + '\n', '')
                self.write(self.layout.listing, (text + 'After.dll\n').encode())
                self.write(self.layout.managed / 'After.dll', b'x')
                for name in info['replaces']:
                    self.write(self.layout.managed / name, b'older')
                before, data = self.files(), set(self.data())
                value = replug.install(self.root, [self.dll_of(info['files'][0])])
            pack = info['files'][0]
            first = self.layout.lists_first(pack)
            self.assertEqual(self.active(), [pack, 'Before.dll', 'After.dll'] if first else ['Before.dll', pack, 'After.dll'])
            left = {p.name for p in self.layout.managed.glob('*.dll')}
            self.assertEqual(left, {pack, 'Before.dll', 'After.dll'})
            self.assertEqual(set(self.data()), data)
            states = {p['name']: p['on'] for p in replug._parts_of(replug.Layout(self.root), pack)}
            self.assertEqual(states, {name: name != off for name in names})
            layout = replug.Layout(self.root)
            self.assertEqual([layout.loads(name) for name in names], [name != off for name in names])
            receipt = replug._receipt(layout)
            self.assertEqual(set(receipt), {pack.lower()})
            with self.assertRaisesRegex(replug.Refused, 'inside'):
                replug.install(self.root, [self.dll_of(names[0])])
            replug.set_parts(self.root, pack, [names[0] + '=off', off + '=on'])
            states = {p['name']: p['on'] for p in replug._parts_of(layout, pack)}
            self.assertEqual((states[names[0]], states[off]), (False, True))
            again = self.files()
            with self.made():
                replug.install(self.root, [self.dll_of(pack)])
            self.assertEqual(self.files(), again)
            for row in replug.history(self.root)['transactions']:  # the newest first
                replug.rollback(self.root, row['id'])
                if row['id'] == value['transaction']:
                    break
            self.assertEqual(self.files(), before)

    def old_listed(self, info):
        names = [part['file'] for part in info['parts']]
        # A plugin that needs another one comes after it.
        for name in sorted(names, key=lambda name: len(self.layout.needs(name))):
            replug.install(self.root, [self.dll_of(name)])
        return names

    def data(self):
        return [name for name in self.files() if not name.endswith(('.dll', '.txt', '.exe'))]

    def test_what_rut_did_not_install_comes_back(self):
        for info in self.each():
            names = [part['file'] for part in info['parts']]
            for name in [*names, *info['replaces']]:
                self.write(self.layout.target(name), b'by hand ' + name.encode())
            listed = [name for name in names if self.layout.lists(name)]
            self.write(self.layout.listing, ''.join(name + '\r\n' for name in ['Mine.dll', *listed, 'Last.dll']).encode())
            before = self.files()
            with self.made():
                replug.install(self.root, [self.dll_of(info['files'][0])])
            self.assertFalse(any(self.layout.target(name).exists() for name in names))
            states = replug.Layout(self.root).part_states()
            self.assertEqual([name for name in names if states.get(replug._part_name(name)) is False], [])
            value = replug.remove(self.root, [info['files'][0]])
            self.assertEqual(set(value['restored']), {*names, *info['replaces']})
            after = self.files()
            listing = self.layout.rel(self.layout.listing)
            self.assertEqual(sorted(after.pop(listing).split()), sorted(before.pop(listing).split()))
            self.assertEqual(after, before)

    def test_new_install_and_removal_leave_nothing(self):
        for info in self.each():
            before = self.files()
            with self.made():
                value = replug.install(self.root, [self.dll_of(info['files'][0])])
            self.assertEqual(value['replaced'], [])
            self.assertFalse((self.layout.managed / replug.PART_STATES).exists())
            replug.remove(self.root, info['files'])
            self.assertEqual(self.files(), before)

    def test_a_changed_part_stops_the_change(self):
        for info in self.each():
            with self.made():
                name = self.old_listed(info)[0]
            self.write(self.layout.target(name), b'changed')
            before = self.files()
            with self.made(), self.assertRaisesRegex(replug.Refused, 'changed after'):
                replug.install(self.root, [self.dll_of(info['files'][0])])
            self.assertEqual(self.files(), before)


class Reading(unittest.TestCase):
    def test_missing_binaries_are_not_offered(self):
        info = dict(label='A', about='B', files=['Missing.dll'], binaries='plugins', voices=None)
        with mock.patch.object(replug, 'bundled_plugins', return_value=([info], [])), \
                mock.patch.object(replug, '_running', return_value=False), tempfile.TemporaryDirectory() as work:
            game = next(iter(json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()))
            (Path(work) / game['executable']).touch()
            row = replug.listing(work)['bundled'][0]
        self.assertEqual((row['sources'], row['not_built']), ([], True))

    def test_unreadable_info_is_reported(self):
        with tempfile.TemporaryDirectory() as work:
            (Path(work) / 'broken').mkdir()
            (Path(work) / 'broken' / replug.INFO).write_text('{', encoding='utf-8')
            with mock.patch.object(replug, 'BUNDLED', Path(work)):
                plugins, problems = replug.bundled_plugins()
        self.assertEqual(plugins, [])
        self.assertRegex(problems[0], re.escape(replug.INFO))


if __name__ == '__main__':
    unittest.main()
