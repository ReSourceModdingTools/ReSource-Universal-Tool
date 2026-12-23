"""Every plugin folder says what it is for, and RePlug shows it. Usage: python tests/plugin_info_tests.py"""

from pathlib import Path
import json
import re
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePlug/scripts'))
import universal_replug as replug  # noqa: E402


class PluginInfo(unittest.TestCase):
    def test_every_folder_has_valid_info(self):
        folders = [p for p in (ROOT / 'plugins').iterdir() if p.is_dir()]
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

    def test_offered_plugins_install_with_what_they_need(self):
        """Every plugin RUT offers, on an empty copy of every game it fits, with and without the plugin loader."""
        profiles = json.loads(replug.PROFILES.read_text(encoding='utf-8'))
        for game in (g for g in profiles['games'].values() if g.get('pluginDir')):
            loader = game.get('pluginLoader')
            for with_loader in (True, False) if loader else (False,):
                for label in [i['label'] for i in replug.bundled_plugins()[0] if i['binaries']]:
                    with self.subTest(game=game['label'], loader=with_loader, plugin=label):
                        self.check_offer(game, loader if with_loader else None, label)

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

    def test_missing_binaries_are_not_offered(self):
        info = dict(label='A', about='B', files=['Missing.dll'], binaries='plugins')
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
