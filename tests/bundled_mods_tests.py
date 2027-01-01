"""Mods that come with RUT: valid manifests, order of installs, and install and removal. Usage: python tests/bundled_mods_tests.py"""

from pathlib import Path
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_bundled_mods as bundled  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
from universal_transactions import keeping  # noqa: E402

RECIPE = '''
def build(job):
    text = (job.sources["other"] / "a.txt").read_text()
    path = job.output / "mods/TopMod/scripts/a.txt"
    path.parent.mkdir(parents=True)
    path.write_text(text + job.game.name)
'''


class Shipped(unittest.TestCase):
    def test_every_manifest_is_valid(self):
        mods, _ = bundled.catalog()
        plugins = {p['id'] for p in replug.bundled_plugins()[0]}
        for mod in mods.values():
            with self.subTest(mod=mod['id']):
                self.assertNotRegex((mod['label'] + mod['about']).replace('TF|2', ''), r'[\u00b7\u2022\u2014|]|TF2')
                self.assertLessEqual(set(mod['plugins']), plugins)
                self.assertLessEqual(set(mod['sources']), set(bundled.tf2port.load_profile()['sources']))

    def test_the_game_loads_every_mod(self):
        for mod in bundled.catalog()[0].values():
            if mod['payload']:
                with self.subTest(mod=mod['id']):
                    bundled._check_settings(mod['folder'] / mod['payload'])


class Sounds(unittest.TestCase):
    """A port whose recipe made no sound bank still brings the sounds that its animations name."""

    def made(self, *files, sounds=None):
        with tempfile.TemporaryDirectory() as folder:
            top = Path(folder)
            for name in files:
                (top / name).parent.mkdir(parents=True, exist_ok=True)
                (top / name).touch()
            job = bundled.Job(top / 'game', {'other': top / 'other'}, top, top / 'work', lambda text: None)
            with mock.patch.object(bundled.mod_banks, 'add_bank') as add, mock.patch.object(bundled.port_sounds, 'messages', lambda report: ()):
                bundled._sounds({'id': 'a-port', 'mods': ['A'], 'sounds': sounds, 'game_scripts': ['*own*']}, job)
            self.scripts = [p.relative_to(top).as_posix() for c in add.call_args_list for p in c.kwargs['scripts']]
            return [(c.args[1].relative_to(top).as_posix(), c.args[4], [p.name for p in c.kwargs['packages']]) for c in add.call_args_list]

    def test_a_recipe_only_runs_where_its_sounds_are_made(self):
        with tempfile.TemporaryDirectory() as folder:
            top = Path(folder)
            (top / 'recipe.py').write_text("def build(job):\n    (job.output / 'made').touch()\n")
            job = bundled.Job(top, {}, top, top)
            with self.assertRaises(RuntimeError):
                job.output
            mod = {'id': 'a-port', 'folder': top, 'payload': None, 'recipe': 'recipe.py', 'sources': []}
            with mock.patch.object(bundled, '_sounds') as sounds:
                output = bundled.make(mod, top, {}, top, lambda text: None)
            self.assertTrue((output / 'made').is_file())
            sounds.assert_called_once()

    def test_packages_without_a_bank_get_their_sounds(self):
        self.assertEqual(self.made('mods/A/paks/Win64/a.rpak'), [('mods/A', 'resource_a_port', ['a.rpak'])])
        self.assertEqual(self.made('mods/A/paks/Win64/a.rpak', sounds='shared')[0][1], 'shared')

    def test_a_folder_does_not_have_to_have_the_name_of_the_mod(self):
        self.assertEqual(self.made('mods/B/paks/Win64/a.rpak'), [('mods/B', 'resource_a_port', ['a.rpak'])])

    def test_the_scripts_of_the_game_that_a_mod_makes_run_are_read(self):
        scripts = 'game/platform/scripts/vscripts/'
        self.made('mods/A/paks/Win64/a.rpak', scripts + 'client/cl_own.nut', scripts + 'other.nut')
        self.assertEqual(self.scripts, ['mods/A', scripts + 'client/cl_own.nut'])

    def test_texts_without_a_package_get_their_sounds(self):
        self.assertEqual(self.made('mods/A/scripts/a.txt'), [('mods/A', 'resource_a_port', [])])

    def test_a_mod_without_a_recipe_gets_its_sounds(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(bundled, '_sounds') as sounds:
            bundled.make({'id': 'a-port', 'payload': None, 'recipe': None, 'sources': []}, Path(folder), {}, Path(folder), None)
        sounds.assert_called_once()

    def test_a_mod_with_a_bank_or_that_says_nothing_is_left_alone(self):
        self.assertEqual(self.made('mods/A/paks/Win64/a.rpak', 'audio/ship/own.mbnk'), [])
        self.assertEqual(self.made('mods/A/models/a.rmdl'), [])


class Catalog(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name).resolve()
        self.patch()
        self.write(self.mods / 'categories.json', '[{"id": "one", "label": "One"}]')
        self.write(self.game / 'mods/mods.vdf', '"ModList"\n{\n}\n')
        self.write(self.source / 'a.txt', 'made from ')

    def patch(self):
        self.game, self.source, self.mods = self.top / 'game', self.top / 'other', self.top / 'bundled'
        find = lambda names, chosen=None: {n: self.source if self.source.is_dir() else None for n in names}  # noqa: E731
        for owner, name, value in (
            (bundled, 'FOLDER', self.mods), (bundled, '_sources', find), (bundled, '_sounds', lambda mod, job: None),
            (bundled.tf2port, 'load_profile', lambda: {'sources': {'other': {'label': 'Other game'}}}),
            (bundled.rut_paths, 'WORKSPACE', self.top), (redeploy, '_game_closed', lambda game: None),
            (replug, 'listing', lambda game: {'bundled': [], 'plugins': []}),
        ):
            patch = mock.patch.object(owner, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def add(self, name, **extra):
        ident = name.lower()
        value = {'format': bundled.FORMAT, 'label': name, 'about': 't', 'category': 'one', 'mods': [name], 'payload': 'payload', **extra}
        self.write(self.mods / ident / 'mod.json', json.dumps(value))
        self.write(self.mods / ident / f'payload/mods/{name}/mod.vdf',
                   f'"Mod"\n{{\n"id" "{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')

    def test_widgets_need_every_font_they_read(self):
        output = self.top / 'output'
        self.write(output / 'mods/New/paks/Win64/widgets.rpak', '')
        self.write(self.game / 'paks/Win64/ui.rpak', '')
        self.write(self.game / 'mods/Fonts/paks/Win64/fonts.rpak', '')
        row = lambda fills, reads: {'font': {'provides': dict.fromkeys(fills, ''), 'requires': {n: ['a'] for n in reads}, 'unread': []}}  # noqa: E731
        slots = {'widgets.rpak': row([], [1, 2]), 'ui.rpak': row([1], []), 'fonts.rpak': row([2], [])}
        mods = [{'folder': 'Fonts', 'path': str(self.game / 'mods/Fonts'), 'valid': True, 'enabled': False}]
        with mock.patch('rui_engine_slots.package_slots', lambda path, decoder=None: slots[path.name]), \
                mock.patch.object(redeploy, 'scan', lambda game: {'mods': mods}):
            self.assertRaisesRegex(ValueError, 'font 2, which a uses', bundled._check_slots, self.game, output)
            mods[0]['enabled'] = True
            bundled._check_slots(self.game, output)

    def test_order_circle_and_unknown(self):
        self.add('LastMod', needs=['midmod'])
        self.add('MidMod')
        self.add('FirstMod', required=True)
        mods, _ = bundled.catalog()
        self.assertEqual(bundled.resolve(mods, ['lastmod']), ['firstmod', 'midmod', 'lastmod'])
        self.add('MidMod', needs=['lastmod'])
        self.assertRaisesRegex(ValueError, 'circle', bundled.catalog)
        self.add('MidMod', needs=['nothing'])
        self.assertRaisesRegex(ValueError, 'nothing', bundled.catalog)

    def test_install_and_remove(self):
        self.add('BaseMod')
        self.write(self.mods / 'basemod/payload/cfg/own.cfg', 'x')
        self.add('TopMod', needs=['basemod'], sources=['other'], recipe='recipe.py')
        self.write(self.mods / 'topmod/recipe.py', RECIPE)
        value = bundled.install(self.game, ['topmod'])
        self.assertEqual([r['id'] for r in value['installed']], ['basemod', 'topmod'])
        self.assertEqual((self.game / 'mods/TopMod/scripts/a.txt').read_text(), 'made from game')
        self.assertEqual([m['installed'] for m in bundled.listing(self.game)['mods']], [True, True])
        self.assertEqual(bundled.install(self.game, ['topmod'])['installed'], [])
        self.assertRaisesRegex(ValueError, 'needed by TopMod', bundled.remove, self.game, 'basemod')
        bundled.remove(self.game, 'topmod')
        bundled.remove(self.game, 'basemod')
        self.assertFalse((self.game / 'cfg/own.cfg').exists())
        self.assertEqual([p.name for p in (self.game / 'mods').iterdir()], ['mods.vdf'])
        self.assertEqual([m['installed'] for m in bundled.listing(self.game)['mods']], [False, False])

    def test_no_install_leaves_temporary_files(self):
        """One that ends well, one that fails, and one whose process is stopped halfway: the next one cleans up after it."""
        self.add('Good')
        for name, text in (('Bad', "raise ValueError('bad')"), ('Stopped', 'import os; os._exit(3)')):
            self.add(name, payload=None, recipe='recipe.py')
            self.write(self.mods / name.lower() / 'recipe.py',
                       f"def build(job):\n    (job.output / 'big').write_bytes(bytes(1000))\n    {text}\n")
        temp = self.top / 'temp'
        temp.mkdir()
        code = (
            'import sys, unittest\nfrom pathlib import Path\nsys.path.insert(0, sys.argv[1])\n'
            'import bundled_mods_tests as t\ncase = t.Catalog("setUp")\ncase.top = Path(sys.argv[2])\ncase.patch()\n'
            't.bundled.install(case.game, [sys.argv[3]])\n'
        )

        def run(name):
            done = subprocess.run(
                [sys.executable, '-c', code, str(ROOT / 'tests'), str(self.top), name], capture_output=True, text=True,
                env={**os.environ, 'TEMP': str(temp), 'TMP': str(temp), 'RUT_WORKSPACE': str(self.top)})
            staged = [p for p in self.game.rglob('*') if '.rut-staged-' in p.name]
            return done, [*self.top.glob('bundled-*'), *temp.iterdir(), *staged]

        done, left = run('stopped')
        self.assertEqual(done.returncode, 3, done.stderr)
        self.assertEqual(len(left), 1)
        done, left = run('bad')
        self.assertIn('ValueError: bad', done.stderr)
        self.assertEqual(left, [])
        run('stopped')
        done, left = run('good')
        self.assertEqual((done.returncode, left), (0, []), done.stderr)
        self.assertTrue((self.game / 'mods/Good/mod.vdf').is_file())

    def test_a_mod_that_fails_stops_only_what_needs_it(self):
        for name, extra in (('Damaged', {'recipe': 'recipe.py'}), ('OnBad', {'needs': ['damaged']}), ('OnThat', {'needs': ['onbad']}), ('Good', {})):
            self.add(name, **extra)
        self.write(self.mods / 'damaged/recipe.py', "def build(job):\n    raise ValueError('this one is damaged')\n")
        said = []
        value = bundled.install(self.game, ['onthat', 'good'], report=said.append)
        self.assertEqual((value['ok'], [r['id'] for r in value['installed']]), (False, ['good']))
        self.assertEqual(list(value['not_installed']), ['damaged', 'onbad', 'onthat'])
        self.assertIn('this one is damaged', value['errors'][0]['message'])
        self.assertIn('it needs Damaged', value['errors'][1]['message'])
        self.assertIn('it needs OnBad', value['errors'][2]['message'])
        self.assertTrue(any('this one is damaged' in text for text in said))
        self.assertEqual(sorted(p.name for p in (self.game / 'mods').iterdir()), ['Good', 'mods.vdf'])
        self.assertEqual(list(bundled._receipt(self.game)), ['good'])

    def test_what_a_failed_update_leaves_behind_is_named(self):
        self.add('Older')
        self.add('Newer')
        self.write(self.mods / 'older/payload/mods/Older/scripts/part.txt', 'x')
        bundled.install(self.game, ['newer', 'older'])
        self.write(self.mods / 'newer/payload/mods/Newer/scripts/part.txt', 'x')  # the part moves from Older to Newer
        (self.mods / 'older/payload/mods/Older/scripts/part.txt').unlink()
        value = bundled.install(self.game, ['newer', 'older'], update=True)
        self.assertTrue(value['ok'])
        self.write(self.mods / 'newer/payload/mods/Newer/scripts/two.txt', 'x')
        self.write(self.game / 'mods/Older/scripts/two.txt', 'x')
        self.add('Older', recipe='recipe.py')
        self.write(self.mods / 'older/recipe.py', "def build(job):\n    raise ValueError('this one is damaged')\n")
        names = [{'mod': 'Older', 'id': 'Older', 'file': 'a.txt', 'line': 2, 'old': 'gone_name', 'new': 'new_name', 'made_by_rut': True},
                 {'mod': 'User', 'id': 'User', 'file': 'a.txt', 'line': 2, 'old': 'user_name', 'new': '', 'made_by_rut': True}]
        real = redeploy.install
        with mock.patch.object(redeploy, 'install', lambda *a, **k: {**real(*a, **k), 'replaced_later': names}), \
                mock.patch.object(redeploy, 'check_effect_names', mock.Mock(side_effect=ValueError('too many effects'))) as check:
            check.side_effect = [None, ValueError('too many effects')]
            value = bundled.install(self.game, ['newer', 'older'], update=True)
        texts = [row['message'] for row in value['errors']]
        self.assertEqual((value['ok'], [r['id'] for r in value['installed']], len(texts)), (False, ['newer'], 4), texts)
        self.assertIn('this one is damaged', texts[0])
        self.assertTrue(texts[1].startswith('Newer and Older: Same file') and texts[1].endswith('scripts/two.txt'), texts)
        self.assertEqual(texts[2:], ['too many effects', 'Older, a.txt line 2: gone_name becomes new_name'])

    def test_a_plugin_goes_back_when_the_files_of_its_mod_fail(self):
        plugin, history = self.game / 'plug.dll', replug.HISTORY
        state = {**bundled._state(self.game), 'plugins': {'plug': {'installed': True, 'sources': ['plug.dll'], 'files': [], 'problem': None}}}

        def put(game, sources):
            with history.begin(game, 'install', 'plug') as change:
                change.change('plug.dll', b'new')
            return {'transaction': change.id}

        def back(game, transaction):
            return history.rollback(game, transaction, lambda game: None)

        self.add('PlugMod', plugins=['plug'])
        self.add('Other')
        fail = mock.patch.object(redeploy, 'install', mock.Mock(side_effect=ValueError('no room')))
        for keep in (True, False):
            with self.subTest(keep), keeping(keep), mock.patch.object(bundled, '_state', lambda game: state), \
                    mock.patch.object(replug, 'install', put), mock.patch.object(replug, 'rollback', back):
                with history.begin(self.game, 'install', 'plug') as first:  # RUT's own file: without a backup nothing of it would stay
                    first.change('plug.dll', b'old')
                with fail:
                    self.assertRaisesRegex(ValueError, '^no room$', bundled.install, self.game, ['plugmod'], update=True)
                self.assertEqual(plugin.read_bytes(), b'old')
                with fail, mock.patch.object(replug, 'rollback', mock.Mock(side_effect=ValueError('it changed'))):
                    self.assertRaisesRegex(ValueError, 'no room. The plugin plug could not be put back as it was: it changed',
                                           bundled.install, self.game, ['plugmod'], update=True)
                plugin.write_bytes(b'old')
                value = bundled.install(self.game, ['plugmod'], update=True)
                self.assertEqual(plugin.read_bytes(), b'new')
                self.assertEqual(history.can_undo(self.game, value['installed'][0]['plugins'][0]), keep)

    def test_a_plugin_pack_goes_in_once_and_stays_while_another_mod_uses_a_part(self):
        row = lambda ident, **more: {'id': ident, 'label': ident, 'files': [ident + '.dll'], 'installed': False, 'sources': ['Pack.dll'], **more}
        state = {'mods': {'othermod'}, 'plugins': {'one': row('one'), 'two': row('two'), 'pack': row('pack', parts=[{'id': 'one'}, {'id': 'two'}])}}
        self.add('PackMod', plugins=['one', 'two'])
        self.add('OtherMod', plugins=['two'])
        put = mock.Mock(return_value={'transaction': None})
        with mock.patch.object(bundled, '_state', lambda game: state), mock.patch.object(replug, 'install', put):
            bundled.install(self.game, ['packmod'], update=True)
        self.assertEqual([call.args[1] for call in put.call_args_list], [['Pack.dll']])
        for info in state['plugins'].values():
            info['installed'] = True
        for name in ('one', 'two'):  # a part has no update of its own while the pack runs it, the pack has
            state['plugins'][name]['inside'] = ['pack.dll']
        for source, calls in (('one.dll', 0), ('Pack.dll', 1)):
            put.reset_mock()
            state['plugins']['one']['sources'] = state['plugins']['two']['sources'] = [source]
            with mock.patch.object(bundled, '_state', lambda game: state), mock.patch.object(replug, 'install', put):
                bundled.install(self.game, ['packmod'], update=True)
            self.assertEqual(put.call_count, calls)
        out = mock.Mock()
        with mock.patch.object(replug, 'listing', lambda game: {'plugins': [{'name': 'Pack.dll', 'installed_by_rut': True}]}), \
                mock.patch.object(replug, 'remove', out), mock.patch.object(bundled, '_state', lambda game: state):
            for used in (True, False):
                if not used:
                    state['mods'].clear()
                    bundled.install(self.game, ['packmod'])
                self.assertEqual(bundled.remove(self.game, 'packmod')['plugins'], [] if used else ['Pack.dll'])
        out.assert_called_once()

    def test_mods_are_made_while_the_game_runs_and_wait_for_its_end(self):
        from universal_map_delivery_run import GameRunning

        self.add('First')
        self.add('Second')
        runs, told, seen = [True, True], [], []

        def closed(game):
            if runs:
                seen.append([p.name for p in (self.game / 'mods').iterdir()])
                runs.pop()
                raise GameRunning('The game is running')

        with mock.patch.object(redeploy, '_game_closed', closed), mock.patch.object(redeploy.time, 'sleep'):
            value = bundled.install(self.game, ['first', 'second'], report=told.append)
        self.assertEqual(seen, [['mods.vdf']] * 2)
        self.assertEqual([row['id'] for row in value['installed']], ['first', 'second'])
        self.assertEqual(sum('Waiting until the game is closed' in text for text in told), 1)

    def test_a_mod_that_is_made_already_is_not_built_again(self):
        self.add('First')
        kept = self.top / 'kept/first'
        kept.mkdir(parents=True)
        mods, _ = bundled.catalog()
        bundled.make(mods['first'], self.game, {}, kept, lambda text: None)
        before = sorted(p.relative_to(kept) for p in kept.rglob('*'))
        with mock.patch.object(bundled, 'make', side_effect=AssertionError('built again')):
            value = bundled.install(self.game, ['first'], kept=kept.parent)
        self.assertEqual([row['id'] for row in value['installed']], ['first'])
        self.assertEqual(sorted(p.relative_to(kept) for p in kept.rglob('*')), before)

    def test_a_game_started_again_before_the_change_is_waited_for_again(self):
        from universal_map_delivery_run import GameRunning

        self.add('First')
        answers, told = [False, True, True, False], []  # the wait, the check of the change, the 2nd wait, its end

        def closed(game):
            if answers and answers.pop(0):
                raise GameRunning('The game is running')

        with mock.patch.object(redeploy, '_game_closed', closed), mock.patch.object(redeploy.time, 'sleep'):
            value = bundled.install(self.game, ['first'], report=told.append)
        self.assertEqual([row['id'] for row in value['installed']], ['first'])
        self.assertIn('The game was started again', told)

    @keeping(True)
    def test_a_rollback_takes_the_list_of_installed_mods_along(self):
        def files():
            return {ident: set(row['files']) for ident, row in bundled._receipt(self.game).items()}

        self.add('BaseMod')
        self.write(self.mods / 'basemod/payload/cfg/own.cfg', 'x')
        first = bundled.install(self.game, ['basemod'])['installed'][0]['transaction']
        self.assertEqual(files(), {'basemod': {'cfg/own.cfg'}})
        self.write(self.mods / 'basemod/payload/cfg/new.cfg', 'y')
        second = bundled.install(self.game, ['basemod'], update=True)['installed'][0]['transaction']
        self.assertEqual(files(), {'basemod': {'cfg/own.cfg', 'cfg/new.cfg'}})
        undo = redeploy.rollback(self.game, second)['transaction']
        self.assertEqual(files(), {'basemod': {'cfg/own.cfg'}})
        redeploy.rollback(self.game, undo)  # the update is back
        self.assertEqual(files(), {'basemod': {'cfg/own.cfg', 'cfg/new.cfg'}})
        gone = bundled.remove(self.game, 'basemod')['transaction']
        self.assertEqual(files(), {})
        redeploy.rollback(self.game, gone)
        self.assertEqual(files(), {'basemod': {'cfg/own.cfg', 'cfg/new.cfg'}})
        shutil.rmtree(self.game / redeploy.BACKUP_DIR / first)
        bundled._record(self.game, 'basemod', {'files': {}}, second)
        row = json.loads((self.game / redeploy.BACKUP_DIR / bundled.RECEIPT).read_text())['basemod']
        self.assertEqual(files(), {'basemod': set()})
        self.assertNotIn('before', row['before'].get('before') or {})

    def test_a_mod_the_game_would_leave_out_is_refused_before_its_recipe(self):
        self.add('Top1Mod', recipe='recipe.py', sources=['other'])
        self.write(self.mods / 'top1mod/recipe.py', 'def build(job):\n    raise SystemExit("ran")\n')
        mod = bundled.catalog()[0]['top1mod']
        with tempfile.TemporaryDirectory() as work, self.assertRaisesRegex(ValueError, 'Top1Mod: Mod id may contain only'):
            bundled.make(mod, self.game, {'other': self.source}, Path(work), print)

    def test_nothing_changes_when_something_is_missing(self):
        self.add('BaseMod')
        self.add('TopMod', needs=['basemod'], sources=['other'], recipe='recipe.py')
        self.assertRaisesRegex(ValueError, 'recipe.py is not in', bundled.install, self.game, ['topmod'])
        self.write(self.mods / 'topmod/recipe.py', RECIPE)
        self.source.rename(self.top / 'gone')
        self.assertRaisesRegex(ValueError, 'Other game was not found', bundled.install, self.game, ['topmod'])
        self.assertFalse((self.game / 'mods/BaseMod').exists())

    def test_a_mod_says_which_plugin_is_missing_or_off(self):
        dll = 'ResourceRePaintCompanion.dll'
        profile = next(g for g in json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()
                       if g.get('pluginListing') and g.get('pluginLoader'))
        loader, plugins = profile['pluginLoader'], self.game / profile['pluginDir']
        self.write(self.game / profile['executable'], '')
        self.write(self.game / loader['dir'] / loader['file'], '')
        self.write(plugins / profile['pluginListing'], '')
        self.add('Camos')
        source = self.mods / 'camos/payload/mods/Camos'
        self.write(source / 'resource_requirements.json',
                   json.dumps({'format': 'resource-mod-requirements-v1', 'plugins': [{'file': dll, 'contract': 1}]}))
        needs = lambda rows: [r['message'] for r in rows if r['kind'] == 'needs_plugin']  # noqa: E731
        missing = 'Needs the plugin RePaintCompanion, which is not installed. Install it in ReDeploy.'
        plan = redeploy.install_plan(self.game, source)
        self.assertEqual((plan['ok'], needs(plan['collisions'])), (True, [missing]))
        self.assertEqual(redeploy.install(self.game, source, enable=False)['warnings'], ['Camos: ' + missing])
        self.write(plugins / dll, '')
        off = missing.replace('not installed', 'installed but switched off')
        self.assertEqual(redeploy.set_enabled(self.game, 'Camos', False)['warnings'], [])
        self.assertEqual(redeploy.set_enabled(self.game, 'Camos', True)['warnings'], ['Camos: ' + off])
        self.write(plugins / profile['pluginListing'], dll + '\n')
        self.assertEqual(needs(redeploy.scan(self.game)['mods'][0]['issues']), [])

    def test_an_update_leaves_a_mod_off_that_was_turned_off(self):
        self.add('BaseMod')
        status = lambda: redeploy.scan(self.game)['mods'][0]['load_state']  # noqa: E731
        bundled.install(self.game, ['basemod'])
        self.assertEqual(status(), 'enabled')
        redeploy.set_enabled(self.game, 'BaseMod', False)
        bundled.install(self.game, ['basemod'], update=True)
        self.assertEqual(status(), 'disabled')
        redeploy.set_enabled(self.game, 'BaseMod', True)
        bundled.install(self.game, ['basemod'], update=True)
        self.assertEqual(status(), 'enabled')

    def test_new_assets_go_where_the_installed_ones_are(self):
        self.add('BaseMod')
        self.write(self.mods / 'basemod/payload/mods/BaseMod/scripts/a.txt', 'new')
        paks = self.mods / 'basemod/payload/mods/BaseMod/paks/Win64'
        for name in ('own', 'moved'):
            self.write(paks / f'{name}.rpak', 'new ' + name)
        self.write(paks / 'moved.starpak', 'new stream')
        self.write(paks / 'preload.rson', 'Paks:\n[\n    own.rpak\n    moved.rpak\n]\n')
        self.assertRaisesRegex(ValueError, 'BaseMod', bundled.install, self.game, ['basemod'], assets_only=True)
        for folder, names in (('BaseMod', ['own', 'older']), ('Holder', ['first', 'moved'])):
            self.write(self.game / f'mods/{folder}/mod.vdf', f'"Mod"\n{{\n"id" "Id{folder}"\n"name" "{folder}"\n"author" "somebody"\n"version" "1"\n"description" "t"\n}}\n')
            self.write(self.game / f'mods/{folder}/scripts/a.txt', 'old')
            self.write(self.game / f'mods/{folder}/paks/Win64/preload.rson', 'Paks:\n[\n' + ''.join(f'    {n}.rpak\n' for n in names) + ']\n')
            for name in names:
                self.write(self.game / f'mods/{folder}/paks/Win64/{name}.rpak', 'old')
        self.write(self.game / 'mods/mods.vdf', '"ModList"\n{\n"IdBaseMod" "1"\n"IdHolder" "1"\n}\n')
        followed = []
        rows = lambda *a, **k: []  # noqa: E731
        with mock.patch.object(bundled.tf2port, 'follow_streams', lambda target, name: followed.append((target.name, name))), \
                mock.patch.object(redeploy, 'rpak_info', lambda path: {'streams': []}), mock.patch.object(bundled.replaced_names, 'find', rows), \
                mock.patch.object(redeploy, 'check_images', rows), mock.patch.object(redeploy, 'check_effect_names', rows), \
                mock.patch.object(bundled, '_check_slots', rows):
            bundled.install(self.game, ['basemod'], assets_only=True)
        self.assertEqual(followed, [('Holder', 'BaseMod')])
        read = lambda route: (self.game / 'mods' / route).read_text()  # noqa: E731
        self.assertEqual([read(f'BaseMod/paks/Win64/{n}.rpak') for n in ('own', 'older')], ['new own', 'old'])
        self.assertEqual([read(f'Holder/paks/Win64/{n}') for n in ('first.rpak', 'moved.rpak', 'moved.starpak')], ['old', 'new moved', 'new stream'])
        self.assertEqual(read('Holder/paks/Win64/preload.rson').split()[2:-1], ['first.rpak', 'moved.rpak'])
        self.assertFalse((self.game / 'mods/BaseMod/paks/Win64/moved.rpak').exists())
        self.assertEqual((read('BaseMod/scripts/a.txt'), read('Holder/scripts/a.txt')), ('old', 'old'))
        self.assertIn('IdBaseMod', read('BaseMod/mod.vdf'))

    def test_game_files_are_not_replaced(self):
        self.add('BaseMod')
        self.write(self.mods / 'basemod/payload/cfg/game.cfg', 'mod')
        self.write(self.game / 'cfg/game.cfg', 'game')
        self.assertRaisesRegex(ValueError, 'already in the game', bundled.install, self.game, ['basemod'])
        self.assertEqual((self.game / 'cfg/game.cfg').read_text(), 'game')


class SharedBank(unittest.TestCase):
    """2 mods can bring 1 sound bank. The later one may replace it only when it has every sound of the earlier one."""

    def claims(self, installed, new, receipt=None, again=False, stock=()):
        with tempfile.TemporaryDirectory() as folder:
            game, output = Path(folder, 'game'), Path(folder, 'output')
            for root, events in ((game, installed), (output, new)):
                ship = root / bundled.mod_banks.SHIP
                ship.mkdir(parents=True)
                for name in ('shared_audio.mbnk', 'shared_audio.mbnk_digest', 'shared_audio_stream.mstr'):
                    (ship / name).write_text(' '.join(events))
            read = lambda bank: set(Path(bank).read_text().split()) if Path(bank).is_file() else set()
            with mock.patch.object(bundled.mod_banks, 'replaced_events', read), \
                    mock.patch.object(bundled.mod_banks, 'stock_banks', lambda game: list(stock)):
                return bundled._claims(game, 'any', output, receipt or {}, again)

    def test_a_bank_that_keeps_every_event_replaces_the_installed_one(self):
        self.assertEqual(3, len(self.claims(['a', 'b'], ['a', 'b', 'c'])))

    def test_a_bank_that_loses_an_event_is_refused(self):
        with self.assertRaises(ValueError):
            self.claims(['a', 'b'], ['b', 'c'])

    def test_a_bank_from_before_the_records_is_the_installed_mods_own(self):
        self.assertEqual(3, len(self.claims(['a', 'b'], ['b', 'c'], again=True)))

    def test_a_bank_of_the_game_or_of_another_mod_is_refused(self):
        with self.assertRaises(ValueError):
            self.claims(['a', 'b'], ['b', 'c'], again=True, stock=['shared_audio'])
        other = {'other': {'files': {'audio/ship/shared_audio.mbnk': 'x'}}}
        with self.assertRaises(ValueError):
            self.claims(['a', 'b'], ['b', 'c'], again=True, receipt=other)


class ProjectHistory(unittest.TestCase):
    """Files a mod port makes and deletes again stay out of the user's project; any other port is recorded."""

    def run_port(self, env):
        import universal_worker as worker
        import universal_project_hooks as hooks
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict('os.environ', env), \
                mock.patch.object(worker, '_dispatch', return_value=0) as ran, \
                mock.patch.object(hooks, 'invoke', side_effect=lambda project, tool, args, run: run()) as recorded:
            project = Path(folder).resolve() / 'user.resource-project.json'
            self.assertEqual(worker.main(['--project', str(project), 'porting', 'port', 'a.mdl']), 0)
            self.assertEqual(ran.call_count, 1)
            return recorded.call_count

    def test_only_work_in_progress_is_left_out(self):
        self.assertEqual(self.run_port({'RESOURCE_PROJECT_RECORD': 'off'}), 0)
        self.assertEqual(self.run_port({'RESOURCE_PROJECT_RECORD': ''}), 1)

    def test_the_mod_porter_asks_for_it(self):
        port = bundled.tf2port
        with mock.patch.object(port.subprocess, 'Popen', side_effect=OSError) as started, self.assertRaises(OSError):
            port.Tools().porter(['plan', 'a.mdl'])
        self.assertEqual(started.call_args.kwargs['env']['RESOURCE_PROJECT_RECORD'], 'off')


class InstallProgress(unittest.TestCase):
    """The bar of an install: measured times in, parts and seconds left out."""

    def run_build(self, folder, plan=None, at=0, pace=1.0, extra=()):
        import bundled_progress

        now, out = [0.0], io.StringIO()
        progress = bundled_progress.Progress(out, folder, 'X:/work', plan, at, lambda: now[0])
        for text in ('Reading X:/work/a', 'Converting', *extra, 'Converting', 'Packing'):
            now[0] += 10 * pace
            progress.write(text + '\n')
        told = [tuple(map(int, x.split()[1:])) for x in out.getvalue().splitlines() if x.startswith(bundled_progress.TAG)]
        return progress, told, out.getvalue()

    def test_measured_build(self):
        import bundled_progress

        with tempfile.TemporaryDirectory() as folder:
            first, told, text = self.run_build(folder)
            self.assertEqual(told[-1], (1, 1, -1, -1))  # never measured: no number is made up
            self.assertIn('Converting\n', text)
            (Path(folder) / bundled_progress.FILE).write_text(json.dumps(first.timeline()), encoding='utf-8')
            self.assertEqual([t[2] for t in self.run_build(folder)[1]], [0, 250, 500, 750, 1000])
            slow = self.run_build(folder, pace=2, extra=['A new line'])[1]
            self.assertEqual([t[2] for t in slow], sorted(t[2] for t in slow))
            self.assertGreater(slow[3][3], 10)  # a slower PC is told a longer time
            second = self.run_build(folder, plan=[40, 40], at=1)[1]
            self.assertEqual((second[0][:3], second[-1][:3]), ((2, 2, 500), (2, 2, 1000)))
            self.assertEqual(self.run_build(folder, plan=[None, 40], at=1)[1][-1][2:], (-1, -1))


class PortRetries(unittest.TestCase):
    """1 bad file in a batch is found in few runs, and the files that convert stay converted."""

    def port(self, bad, count=64, whole=False, modes=('map', 'omit')):
        port = bundled.tf2port.Port.__new__(bundled.tf2port.Port)
        port.profile, port.change, port.whole, port.runs = {'port': {'collision': list(modes)}}, None, whole, 0
        port.checked = port.outside = False
        port.source = mock.Mock(cockpits=lambda: set())
        port.tools = mock.Mock(porter=mock.Mock(return_value={'status': 'complete', 'rpak': 'merged.rpak'}))
        port.work = Path('work')
        port.prepare = lambda units: (units, [])
        port.groups = lambda units: [{'collision': 'map', 'units': units}]
        port.asked = []

        def run(units, mode, pack, name, number, extra):
            port.asked.append((len(units), mode))
            failed = [u['name'] for u in units if mode in bad.get(u['name'], ())]
            if failed:
                return {'status': 'failed', 'error': 'cannot convert ' + failed[0]}
            return {'status': 'complete', 'manifest': 'm.json', 'rpak': 'one.rpak' if pack else None, 'visual_only': set()}

        port.run = run
        pak, ported, blocked = port.make([{'type': 'mdl_', 'name': f'm{i}', 'source': f'models/m{i}.mdl', 'packages': [], 'materials': []} for i in range(count)], 'p')
        return port, pak, ported, blocked

    def test_a_good_batch_is_1_run(self):
        port, pak, ported, blocked = self.port({})
        self.assertEqual((len(port.asked), str(pak), len(ported), blocked), (1, 'one.rpak', 64, []))

    def test_1_bad_model_costs_few_runs_and_loses_nothing_else(self):
        port, _, ported, blocked = self.port({'m37': ('map', 'omit')})
        self.assertEqual([(u['name'], u['reason']) for u in blocked], [('m37', 'cannot convert m37')])
        self.assertEqual({u['name'] for u in ported}, {f'm{i}' for i in range(64)} - {'m37'})
        self.assertLess(len(port.asked), 16)

    def test_a_model_that_fails_with_collision_is_ported_without(self):
        _, _, ported, blocked = self.port({'m3': ('map',)})
        self.assertEqual((len(ported), blocked), (64, []))
        self.assertEqual([u['name'] for u in ported if u['collision'] == 'omit'], ['m3'])

    def test_a_port_that_needs_every_model_starts_nothing_after_a_bad_one(self):
        everything = {f'm{i}': ('map', 'omit') for i in range(64)}
        port, pak, _, blocked = self.port(everything, whole=True)
        self.assertIsNone(pak)
        self.assertTrue(blocked)
        # Without the stop: 127 runs to take the batch apart, and 64 more without collision.
        self.assertLess(len(port.asked), 127 + 64)


class CamoSlot(unittest.TestCase):
    """A camo replaces the detail texture, whose slot number differs per shader type."""

    def setUp(self):
        bundled.tf2port._porter_modules()

    def test_the_slot_is_the_one_of_the_detail_texture(self):
        import port_camos
        self.assertEqual(port_camos.camo_slot({'$textureTypes': {'0': 'albedoTexture', '8': 'detailTexture'}}), 8)
        self.assertEqual(port_camos.camo_slot({'$textureTypes': {'14': 'detailTexture', '15': 'detailMaskTexture'}}), 14)
        self.assertIsNone(port_camos.camo_slot({'$textureTypes': {'0': 'albedoTexture'}}))


class LooseMaterials(unittest.TestCase):
    def test_a_material_in_a_vpk_is_found_without_any_rpak(self):
        bundled.tf2port._porter_modules()
        import port_resolution as resolution
        with tempfile.TemporaryDirectory() as folder:
            root, vpk, tool = Path(folder) / 'root', Path(folder) / 'a_dir.vpk', Path(folder) / 'rsx.exe'
            root.mkdir(), vpk.write_bytes(b''), tool.write_bytes(b'')
            vmt = Path(folder) / 'a.vmt'
            vmt.write_text('x')
            with mock.patch.object(resolution, '_vpk_routes', side_effect=lambda exe, vpks, wanted, *a: ({r: 1 for r in wanted}, [], {r: [vpk] for r in wanted})), \
                    mock.patch.object(resolution, '_bulk_exports', return_value=([], None)), \
                    mock.patch.object(resolution, '_raw_files'), mock.patch.object(resolution, '_exact_raw_file', return_value=vmt):
                found = resolution.resolve_vpk_materials(None, root, [vpk], tool, _requested={'models/a_rgdc': 'models/a'}, _bulk=True)
            self.assertEqual((found['missing'], len(found['exported'])), ([], 1))


if __name__ == '__main__':
    unittest.main()
