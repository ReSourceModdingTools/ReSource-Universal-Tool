"""Mods that come with RUT: valid manifests, order of installs, and install and removal. Usage: python tests/bundled_mods_tests.py"""

from pathlib import Path
import io
import functools
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import bundled_complete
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
            (bundled.bundled_made, 'run', self.made_here),
        ):
            patch = mock.patch.object(owner, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def made_here(self, mod, game, chosen, place, running, report, started):
        """Like the program that makes 1 of several mods, in a thread of this one: another program does not have these patches."""
        from unittest.mock import Mock

        started(Mock())
        with tempfile.TemporaryDirectory(dir=self.top) as work:
            output = bundled.make(mod, game, {name: self.source for name in mod['sources']}, Path(work), report)
            bundled.bundled_made.publish(output.parent, place, game)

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

    def test_a_made_mod_takes_the_place_of_its_older_ones_only(self):
        """`bundled make --into a/titan-systems` deleted a/titan-basics: both names end at a '-'."""
        publish, made = bundled.bundled_made.publish, f'titan-systems-{"c" * 32}'
        stay = [f'titan-basics-{"a" * 32}', f'titan-basics-{"a" * 16}', f'titan-systems-{"a" * 20}', 'titan-basics', 'titan-notes', 'my files']
        for name in (f'titan-systems-{"a" * 16}', f'titan-systems-{"b" * 32}', *stay):
            self.write(self.top / 'places' / name / 'output/mods/A/mod.vdf', name)
        for name in ('titan-maps', made):  # a folder the user chose, and a kept one
            self.write(self.top / 'new/output/mods/A/mod.vdf', name)
            publish(self.top / 'new', self.top / 'places' / name, self.game)
            self.assertEqual(f'titan-systems-{"a" * 16}' in {p.name for p in (self.top / 'places').iterdir()}, name != made)
        self.assertEqual({p.name for p in (self.top / 'places').iterdir()} - {'.in-use'}, {*stay, 'titan-maps', made})

    def own_recipe(self, name, text='', **extra):
        """A mod that a recipe makes, which notes each of its runs."""
        self.add(name, recipe='recipe.py', **extra)
        self.write(self.mods / name.lower() / 'recipe.py',
                   f"import time\n\n\ndef build(job):\n    with open({str(self.top / 'runs.txt')!r}, 'a') as out:\n        out.write('{name}\\n')\n{text}")

    def nothing_kept(self):
        """The result of the last make is not looked at: that reads all of RUT, and here only who makes and deletes counts."""
        patch = mock.patch.object(bundled.bundled_kept, 'whole', lambda mod, game, sources, output, report, addition, make: make(report))
        patch.start()
        self.addCleanup(patch.stop)

    def runs(self):
        return sorted((self.top / 'runs.txt').read_text().split())

    def other_program(self, text):
        code = ('import sys\nfrom pathlib import Path\nsys.path.insert(0, sys.argv[1])\nimport bundled_mods_tests as t\n'
                'case = t.Catalog("setUp")\ncase.top = Path(sys.argv[2])\ncase.patch()\ncase.nothing_kept()\n' + text)
        child = subprocess.Popen([sys.executable, '-u', '-c', code, str(ROOT / 'tests'), str(self.top)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.addCleanup(child.stdout.close)
        self.addCleanup(child.wait)
        self.addCleanup(child.kill)
        return child

    def wait_for(self, ready, child):
        end = time.monotonic() + 60
        while not ready():
            if child.poll() is not None or time.monotonic() > end:
                child.kill()
                self.fail(child.communicate()[0])
            time.sleep(0.05)

    def test_an_install_leaves_the_made_mods_of_another_one(self):
        """The Pilots install ended and deleted the fonts that the Titan install beside it had made and not installed yet."""
        self.nothing_kept()
        self.own_recipe('Shared')
        self.own_recipe('Quick', needs=['shared'])
        self.own_recipe('Slow', f"    while not Path({str(self.top / 'go')!r}).exists():\n        time.sleep(0.05)\n")
        self.write(self.mods / 'slow/recipe.py', 'from pathlib import Path\n' + (self.mods / 'slow/recipe.py').read_text())
        store, other = bundled.bundled_made.store(), self.top / 'other game'
        shutil.copytree(self.game, other)
        made = lambda: {p.name for p in store.glob('shared-*') if (p / 'output').is_dir()}  # noqa: E731
        slow = self.other_program('value = t.bundled.install(case.top / "other game", ["shared", "slow"], report=print)\nprint(value)\nsys.exit(not value["ok"])\n')
        self.wait_for(made, slow)
        kept = made()
        value = bundled.install(self.game, ['shared', 'quick'], report=lambda text: None)
        self.assertTrue(value['ok'], value)
        self.assertEqual(kept, made())
        self.write(self.top / 'go', '')
        told = slow.communicate(timeout=60)[0]
        self.assertEqual(0, slow.returncode, told)
        self.assertEqual(['Quick', 'Shared', 'Shared', 'Slow'], self.runs())
        self.assertNotIn('is gone', told)
        for game, names in ((self.game, ('Shared', 'Quick')), (other, ('Shared', 'Slow'))):
            self.assertEqual([True, True], [(game / 'mods' / name / 'mod.vdf').is_file() for name in names])
        self.assertEqual(['.in-use'], [p.name for p in store.iterdir()])  # each cleans up its own
        self.assertEqual([], list((store / '.in-use').iterdir()))

    def test_a_stopped_install_holds_no_made_mod(self):
        place = bundled.bundled_made.store() / f'shared-{"a" * 32}'
        self.write(place / 'output/a', '')
        child = self.other_program('uses = t.bundled.bundled_made.Uses()\nuses.add(Path(sys.argv[2]) / "cache/made-mods" / ("shared-" + "a" * 32))\n'
                                   'print("held", flush=True)\n__import__("time").sleep(60)\n')
        self.assertEqual('held', child.stdout.readline().strip())
        self.assertFalse(bundled.bundled_made.drop(place, 'test'))
        self.assertTrue(place.is_dir())
        child.kill()
        child.wait()
        self.assertTrue(bundled.bundled_made.drop(place, 'test'))
        self.assertFalse(place.exists())

    def test_only_a_made_mod_that_is_gone_is_made_again(self):
        self.nothing_kept()
        for name in ('ModOne', 'ModTwo', 'ModThree'):
            self.own_recipe(name)
        lines, store = [], bundled.bundled_made.store()

        def report(text):
            lines.append(text)
            if text == 'ModThree':  # all are made, none is in the game
                shutil.rmtree(next(store.glob('modtwo-*')))

        value = bundled.install(self.game, ['modone', 'modtwo', 'modthree'], report=report)
        self.assertTrue(value['ok'], value)
        self.assertEqual(['modone', 'modtwo', 'modthree'], [row['id'] for row in value['installed']])
        self.assertEqual(['ModOne', 'ModThree', 'ModTwo', 'ModTwo'], self.runs())
        self.assertTrue((self.game / 'mods/ModTwo/mod.vdf').is_file())
        self.assertEqual(1, sum('is gone' in text for text in lines))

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

    def test_every_script_fault_is_known_before_a_mod_is_made(self):
        for name in ('Worst', 'Wrong', 'Good'):
            self.add(name, recipe='recipe.py')
            fault = '' if name == 'Good' else f"\n\ndef scripts(job):\n    raise ValueError('{name} does not fit')\n"
            self.write(self.mods / name.lower() / 'recipe.py', f"def build(job):\n    job.report('making {name}')\n{fault}")
        lines = []
        value = bundled.install(self.game, ['worst', 'wrong', 'good'], report=lines.append)
        self.assertEqual([row['id'] for row in value['installed']], ['good'])
        self.assertEqual({'worst': 'Worst does not fit', 'wrong': 'Wrong does not fit'}, value['not_installed'])
        self.assertNotIn('making Worst', lines)
        self.assertLess(max(n for n, text in enumerate(lines) if 'does not fit' in text and 'Warning' in text), lines.index('making Good'))

    def test_a_program_of_rut_that_is_gone_or_broken_is_named(self):
        import bundled_preflight
        rows = [{'path': 'bin/gone.exe', 'says': 'x'},
                {'path': 'tool.py', 'with': 'bin/also gone.exe', 'says': 'x'}]
        self.assertEqual(3, len(bundled_preflight.program_faults(self.top, rows)))
        self.write(self.top / 'tool.py', 'print("You must install .NET")')
        row = {'path': 'tool.py', 'with': sys.executable, 'says': 'my tool'}
        self.assertIn('You must install .NET', bundled_preflight.program_faults(self.top, [row])[0])
        self.assertEqual([], bundled_preflight.program_faults(self.top, [{**row, 'says': 'must install'}]))
        self.assertEqual([], bundled_preflight.program_faults())  # those of this RUT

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

    def group(self):
        """3 mods that change the same script of the game."""
        lines = [f'line {n}\n' for n in range(30)]
        self.write(self.game / 'platform/scripts/vscripts/own.nut', ''.join(lines))
        for at, name in enumerate(('ModOne', 'ModTwo', 'ModThree')):
            self.add(name)
            self.write(self.mods / name.lower() / f'payload/mods/{name}/overrides/scripts/vscripts/own.nut',
                       ''.join([*lines[:at * 10 + 2], f'of {name}\n', *lines[at * 10 + 2:]]))

    def held(self):
        """{file: content} of the game without its history. The lines of the status list have no order for the game."""
        out = {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
               if p.is_file() and redeploy.BACKUP_DIR not in p.relative_to(self.game).as_posix()}
        out['mods/mods.vdf'] = sorted(line for line in out['mods/mods.vdf'].splitlines()
                                      if line.split() != [b'"ReSource.MergedOverrides"', b'"0"'])  # left by a merge that is no longer needed
        return out

    def test_a_group_goes_in_at_once_and_as_it_does_1_by_1(self):
        self.group()
        fresh = self.top / 'fresh'
        shutil.copytree(self.game, fresh)
        for name in ('modone', 'modtwo', 'modthree'):
            bundled.install(self.game, [name])
        want = self.held()
        self.assertTrue(any(all(f'of {n}'.encode() in data for n in ('ModOne', 'ModTwo', 'ModThree')) for data in want.values() if isinstance(data, bytes)))
        shutil.rmtree(self.game)
        fresh.rename(self.game)
        with mock.patch.object(redeploy, 'rebase_plan', side_effect=redeploy.rebase_plan) as whole:
            value = bundled.install(self.game, ['modone', 'modtwo', 'modthree'])
        self.assertEqual((value['ok'], whole.call_count), (True, 1))
        self.assertEqual(self.held(), want)
        self.assertEqual(sorted(bundled._receipt(self.game)), ['modone', 'modthree', 'modtwo'])

    def test_the_last_mod_of_a_group_fails_and_the_others_are_merged(self):
        self.group()
        fresh = self.top / 'fresh'
        shutil.copytree(self.game, fresh)
        for name in ('modone', 'modtwo'):
            bundled.install(self.game, [name])
        want = self.held()
        put, make = redeploy.install, bundled.make

        def install(game, source, **options):
            if (Path(source) / 'mods/ModThree').is_dir():
                raise ValueError('no place for it')
            return put(game, source, **options)

        def build(mod, *rest):
            if mod['id'] == 'modthree':
                raise ValueError('no place for it')
            return make(mod, *rest)

        for how, patch in (('its files', mock.patch.object(redeploy, 'install', install)), ('its build', mock.patch.object(bundled, 'make', build))):
            with self.subTest(how=how):
                shutil.rmtree(self.game)
                shutil.copytree(fresh, self.game)
                with patch, mock.patch.object(redeploy, 'rebase_plan', side_effect=redeploy.rebase_plan) as whole:
                    value = bundled.install(self.game, ['modone', 'modtwo', 'modthree'])
                self.assertEqual((sorted(r['id'] for r in value['installed']), list(value['not_installed'])), (['modone', 'modtwo'], ['modthree']))
                self.assertIn('no place for it', value['errors'][0]['message'])
                self.assertEqual(whole.call_count, 1)
                self.assertEqual(redeploy.due(self.game), [])
                self.assertEqual(self.held(), want)

    def counted(self):
        """Counts how often the work on the whole game is done."""
        patch = mock.patch.object(redeploy, 'rebase_plan', side_effect=redeploy.rebase_plan)
        self.addCleanup(patch.stop)
        return patch.start()

    def test_changes_in_a_batch_are_merged_once_and_as_1_by_1(self):
        self.group()
        fresh = self.top / 'fresh'
        shutil.copytree(self.game, fresh)
        outputs = [self.mods / f'{name}/payload' for name in ('modone', 'modtwo', 'modthree')]

        def change():
            for output in outputs:
                redeploy.install(self.game, output, replace=True)
            redeploy.set_enabled(self.game, 'ModTwo', False)
            redeploy.uninstall(self.game, ['ModThree'])

        whole = self.counted()
        change()
        want = self.held()
        self.assertEqual(whole.call_count, 5)
        shutil.rmtree(self.game)
        fresh.rename(self.game)
        whole.reset_mock()
        with redeploy.batch(self.game), redeploy.batch(self.game):  # 1 in the other is the same
            change()
            self.assertEqual(whole.call_count, 0)
        self.assertEqual(whole.call_count, 1)
        self.assertEqual(self.held(), want)
        self.assertEqual(redeploy.due(self.game), [])

    def test_a_batch_that_stops_still_merges_what_is_in(self):
        self.group()
        whole = self.counted()
        for error in (ValueError('refused'), KeyboardInterrupt()):
            with self.subTest(error=error), self.assertRaises(type(error)), redeploy.batch(self.game):
                redeploy.install(self.game, self.mods / 'modone/payload', replace=True)
                raise error
            self.assertEqual((whole.call_count, redeploy.due(self.game)), (1, []))
            whole.reset_mock()

    def needing(self):
        """A mod that reads a file of another one, both installed. Gives (the file, what went in for a further install, what was said)."""
        self.add('Base', recipe='recipe.py', holds=['parts.json'])
        self.write(self.mods / 'base/recipe.py', 'def build(job):\n    pass\n')
        self.write(self.mods / 'base/payload/mods/Base/parts.json', '{}')
        self.add('Topmost', needs=['base'])
        self.add('Next', needs=['base'])
        said = []

        def install(name):
            said.clear()
            return [row['id'] for row in bundled.install(self.game, [name], report=said.append)['installed']]
        self.assertEqual(install('topmost'), ['base', 'topmost'])
        return self.game / 'mods/Base/parts.json', install, said

    def old_receipt(self, **change):
        path = bundled._receipt_path(self.game)
        rows = json.loads(path.read_text(encoding='utf-8'))
        for name, value in change.items():
            rows['base'].pop(name) if value is None else rows['base'].update({name: value})
        path.write_text(json.dumps(rows), encoding='utf-8')

    def test_a_needed_mod_that_is_whole_is_not_made_again(self):
        _, install, _ = self.needing()
        row = bundled._receipt(self.game)['base']
        self.assertIn('parts.json', row['mod_files']['Base'])
        with mock.patch.object(bundled_complete, 'sha256', side_effect=AssertionError('read again')) as read:
            self.assertEqual(bundled_complete.changed(bundled_complete.folders(redeploy.scan(self.game)['mods'], {'mods': ['Base']}), row), [])
        read.assert_not_called()
        self.assertEqual(install('next'), ['next'])

    def test_a_needed_mod_with_a_missing_file_is_made_again_first(self):
        file, install, said = self.needing()
        file.unlink()
        self.assertEqual(install('next'), ['base', 'next'])
        self.assertTrue(file.is_file())
        self.assertIn('parts.json', ' '.join(said))

    def test_a_needed_mod_of_an_older_recipe_is_made_again_first(self):
        _, install, said = self.needing()
        self.old_receipt(recipe='0' * 64)
        self.assertEqual(install('next'), ['base', 'next'])
        self.assertIn('older RUT', ' '.join(said))

    def test_an_old_receipt_is_checked_by_what_the_folder_must_hold(self):
        file, install, _ = self.needing()
        self.old_receipt(mod_files=None, recipe=None)
        self.assertEqual(install('next'), ['next'])
        self.assertIn('mod_files', bundled._receipt(self.game)['base'])
        self.add('Third', needs=['base'])
        self.old_receipt(mod_files=None)
        file.unlink()
        self.assertEqual(install('third'), ['base', 'third'])
        self.assertTrue(file.is_file())

    def test_a_file_the_user_changed_is_no_fault(self):
        file, install, _ = self.needing()
        file.write_text('{"mine": 1}', encoding='utf-8')
        self.assertEqual(install('next'), ['next'])
        self.assertEqual(file.read_text(encoding='utf-8'), '{"mine": 1}')

    def test_only_the_missing_file_comes_from_a_finished_copy(self):
        file, _, _ = self.needing()
        made = self.top / 'finished/base/output/mods/Base/parts.json'
        self.write(made, file.read_text(encoding='utf-8'))
        file.unlink()
        done = bundled.install(self.game, ['next'], kept=self.top / 'finished')
        self.assertEqual([row['id'] for row in done['installed']], ['next'])
        self.assertTrue(file.is_file())

    def test_the_voices_of_a_batch_are_made_once_after_the_merge(self):
        """Once for the plugin, once for the merge and once for the batch made them 3 times, each for a sound project that changed again."""
        self.group()
        replug, hashes, order = bundled.replug, iter(('before', *['after'] * 20)), []
        with mock.patch.object(replug, '_bundled', lambda key: {'label': key}), \
                mock.patch.object(replug, '_voice_rules', lambda info: ['rules.json']), \
                mock.patch.object(replug, 'bundled_plugins', lambda: ([{'label': 'npc.dll'}], [])), \
                mock.patch.object(replug, 'voices_misfit', lambda game: False), \
                mock.patch.object(replug, '_voices_present', lambda game, rules: False), \
                mock.patch.object(replug, '_add_voices', lambda game, rules, ahead=None: order.append('voices') or {'status': 'installed', 'detail': ''}), \
                mock.patch.object(redeploy, '_project_hash', lambda game: next(hashes)), \
                mock.patch.object(redeploy, '_whole', wraps=redeploy._whole, side_effect=lambda *a: order.append('merge') or mock.DEFAULT):
            with redeploy.batch(self.game) as due:
                replug._sync_voices(self.game, set(), {'npc.dll'})
                for name in ('modone', 'modtwo'):
                    redeploy.install(self.game, self.mods / f'{name}/payload', replace=True)
                self.assertEqual((order, redeploy.due(self.game, 'voices')), ([], ['rules.json']))
                value = due.settle()
            self.assertEqual(order, ['merge', 'voices'])
            self.assertEqual([row['plugin'] for row in value['voices']], ['npc.dll'])
            self.assertEqual(redeploy.due(self.game, 'voices'), [])
            replug._sync_voices(self.game, set(), {'npc.dll'})  # outside a batch they come at once
            self.assertEqual(order, ['merge', 'voices', 'voices'])

    def test_a_program_that_was_ended_in_a_batch_is_made_good_at_the_next_start(self):
        self.group()
        redeploy.install(self.game, self.mods / 'modone/payload', replace=True)
        for name in ('modtwo', 'modthree'):
            redeploy.install(self.game, self.mods / f'{name}/payload', replace=True)
        want = self.held()
        redeploy.uninstall(self.game, ['ModTwo', 'ModThree'])
        program = (f'import os, sys\nsys.path[:0] = {[p for p in sys.path if p]!r}\nimport universal_redeploy as r\n'
                   'r._game_closed = lambda game: None\nr.refresh_voices = lambda *a: []\n'
                   f'with r.batch({str(self.game)!r}):\n'
                   f'    for name in ("modtwo", "modthree"):\n        r.install({str(self.game)!r}, {str(self.mods)!r} + "/" + name + "/payload", replace=True)\n'
                   '    os._exit(7)\n')
        done = subprocess.run([sys.executable, '-c', program], capture_output=True, text=True)
        self.assertEqual(done.returncode, 7, done.stderr)
        self.assertEqual(len(redeploy.due(self.game)), 2)
        self.assertNotEqual(self.held(), want)
        whole = self.counted()
        self.assertEqual(len(redeploy.renew(self.game)['due']), 2)
        self.assertEqual((whole.call_count, redeploy.due(self.game), self.held()), (1, [], want))
        self.assertFalse(redeploy.renew(self.game)['changed'])

    def test_installs_of_several_programs_merge_once_with_the_last(self):
        """As ReDeploy's window does it, which starts 1 install for each mod that was picked."""
        self.group()
        names = ('modone', 'modtwo', 'modthree')
        for name in names:
            redeploy.install(self.game, self.mods / f'{name}/payload', replace=True)
        want = self.held()
        redeploy.uninstall(self.game, ['ModOne', 'ModTwo', 'ModThree'])
        whole = self.counted()

        def install(name, *more):
            opts = ['install', '--game', str(self.game), '--source', str(self.mods / name / 'payload'), '--replace', *more]
            self.assertTrue(redeploy.run(redeploy.parser().parse_args(opts))['ok'])

        install('modone', '--merge-later')
        install('modtwo', '--merge-later')
        self.assertEqual((whole.call_count, len(redeploy.due(self.game))), (0, 2))
        self.assertEqual(len([row for row in redeploy.scan(self.game)['older_scripts'] if row.startswith('changed in')]), 2)
        install('modthree')
        self.assertEqual((whole.call_count, redeploy.due(self.game), self.held()), (1, [], want))
        install('modone', '--merge-later')  # the picking ends here: the window asks for the rest
        self.assertTrue(redeploy.renew(self.game)['due'])
        self.assertEqual((redeploy.due(self.game), self.held()), ([], want))

    def test_undoing_1_change_of_a_batch_takes_its_part_of_the_merged_files_too(self):
        self.group()
        redeploy.install(self.game, self.mods / 'modone/payload', replace=True)
        redeploy.install(self.game, self.mods / 'modtwo/payload', replace=True)
        want = self.held()
        with keeping(True), redeploy.batch(self.game):
            last = redeploy.install(self.game, self.mods / 'modthree/payload', replace=True)
        self.assertNotEqual(self.held(), want)
        whole = self.counted()
        redeploy.rollback(self.game, last['transaction'])
        self.assertEqual((self.held(), whole.call_count, redeploy.due(self.game)), (want, 1, []))

    def test_the_same_file_with_other_content_goes_in_after_the_first(self):
        ready = []
        for name in ('one', 'two'):
            self.write(self.top / f'made/{name}/output/audio/ship/shared.mbnk', name)
            ready.append(bundled.Ready(name, name, {'id': name, 'needs': [], 'label': name, 'required': False}, self.top / f'made/{name}/output'))
        putting = bundled.Putting(self.game, {one.ident: one.mod for one in ready}, [], {}, False, None, None, None, {}, None)
        self.assertEqual([[one.ident for one in lot] for lot in putting.lots(ready)], [['one'], ['two']])

    def test_a_finished_mod_is_kept_until_it_is_in_the_game(self):
        self.add('TopMod', sources=['other'], recipe='recipe.py')
        self.write(self.mods / 'topmod/recipe.py', RECIPE)
        with mock.patch.object(redeploy, 'install', side_effect=ValueError('the disk is full')):
            self.assertRaisesRegex(ValueError, 'the disk is full', bundled.install, self.game, ['topmod'])
        kept = lambda: [p for p in (self.top / 'cache/made-mods').iterdir() if p.name != bundled.bundled_made.IN_USE]  # noqa: E731
        self.assertEqual(len(kept()), 1)
        with mock.patch.object(bundled, 'make', side_effect=AssertionError('built again')):
            self.assertTrue(bundled.install(self.game, ['topmod'])['ok'])
        self.assertEqual((self.game / 'mods/TopMod/scripts/a.txt').read_text(), 'made from game')
        self.assertEqual(kept(), [])

    def test_a_kept_mod_is_made_again_when_its_source_changed(self):
        self.add('TopMod', sources=['other'], recipe='recipe.py')
        self.write(self.mods / 'topmod/recipe.py', RECIPE)
        with mock.patch.object(redeploy, 'install', side_effect=ValueError('the disk is full')):
            self.assertRaises(ValueError, bundled.install, self.game, ['topmod'])
        self.write(self.source / 'a.txt', 'now made from ')
        bundled.install(self.game, ['topmod'])
        self.assertEqual((self.game / 'mods/TopMod/scripts/a.txt').read_text(), 'now made from game')

    def test_what_a_recipe_can_tell_ahead_is_known_before_a_mod_is_made(self):
        self.add('TopMod', sources=['other'], recipe='recipe.py')
        self.write(self.mods / 'topmod/recipe.py', "def check(job):\n    raise ValueError('a name that nothing has')\n\n\ndef build(job):\n    pass\n")
        mods, _ = bundled.catalog()
        self.assertRaisesRegex(ValueError, 'a name that nothing has', bundled.change_scripts, mods['topmod'], self.game, {'other': self.source}, self.top / 'check')

    def test_a_mod_that_the_files_of_the_game_ask_for_goes_in_first_and_stops_no_other(self):
        row = {'about': 'Too few slots', 'file': 'game.exe', 'bytes': 'B8 ?? 10', 'unlessText': 'slots fixed', 'in': ['*.dll']}
        self.add('Engine', neededWhen=[row])
        self.add('Other')
        self.add('OnEngine', needs=['engine'])
        needed = lambda: bundled.for_game(self.game, bundled.catalog()[0])['engine']['required']  # noqa: E731
        self.assertFalse(needed())
        (self.game / 'game.exe').write_bytes(b'x\xb8\x0a\x10x')
        self.assertTrue(needed())
        self.write(self.game / 'sdk.dll', 'slots fixed')
        self.assertFalse(needed())
        (self.game / 'sdk.dll').unlink()
        (self.mods / 'engine/recipe.py').write_bytes(b"def build(job):\n    raise ValueError('not built')\n")
        self.add('Engine', neededWhen=[row], recipe='recipe.py')
        value = bundled.install(self.game, ['other', 'onengine'])
        self.assertEqual((list(value['not_installed']), [r['id'] for r in value['installed']]), (['engine', 'onengine'], ['other']))
        self.assertIn('not built. The game still has: Too few slots', value['errors'][0]['message'])
        self.add('Engine', neededWhen=[row])
        self.assertEqual([r['id'] for r in bundled.install(self.game, ['onengine'])['installed']], ['engine', 'onengine'])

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

    def made(self):
        """A finished mod in a folder of made ones."""
        self.add('First')
        self.write(self.mods / 'first/payload/mods/First/scripts/bank.txt', 'sound')
        work = self.top / 'kept/first'
        work.mkdir(parents=True)
        bundled.make(bundled.catalog()[0]['first'], self.game, {}, work, lambda text: None)
        return work

    def test_a_made_mod_is_seen_only_when_it_is_whole(self):
        self.add('First', recipe='recipe.py')
        self.write(self.mods / 'first/recipe.py', 'def build(job):\n    (job.output / "half.txt").write_text("1")\n'
                   '    assert not (job.output.parents[1] / "output").exists()\n    raise ValueError("stopped")\n')
        work = self.top / 'kept/first'
        work.mkdir(parents=True)
        with self.assertRaisesRegex(ValueError, 'stopped'):
            bundled.make(bundled.catalog()[0]['first'], self.game, {}, work, lambda text: None)
        self.assertFalse((work / 'output').exists())
        self.assertIn('not finished', bundled_complete.unfinished(work))

    def install_made(self, work):
        """(what was told, how often a mod was made) of an install that takes this made mod."""
        said, real = [], bundled._fill
        with mock.patch.object(bundled, '_fill', side_effect=real) as fill:
            self.assertTrue(bundled.install(self.game, ['first'], update=True, kept=work.parent, report=said.append)['ok'])
        return ' '.join(said), fill.call_count

    def test_of_a_made_mod_only_the_wrong_files_are_made_again(self):
        """For 2 scripts that were not in its list a whole mod was made again, 27 minutes."""
        work, there = self.made(), self.game / 'mods/First/scripts'
        shutil.rmtree(work / 'work')  # as the program that makes it leaves it
        bank, before = work / 'output/mods/First/scripts/bank.txt', (self.top / 'kept/first/made.json').read_bytes()
        for spoil, text in ((lambda: bank.write_text('tone!'), '1 files made new: mods/First/scripts/bank.txt'),
                            (lambda: bank.write_text('longer than before'), '1 files made new: mods/First/scripts/bank.txt'),
                            (bank.unlink, '1 files made new: mods/First/scripts/bank.txt'),
                            (lambda: self.write(bank.with_name('more.txt'), 'x'), 'mods/First/scripts/more.txt'),
                            (lambda: (work / 'made.json').unlink(), 'files stay as they were made'),
                            (lambda: (work / 'made.json').write_text('{'), 'files stay as they were made')):
            spoil()
            said, made = self.install_made(work)
            self.assertIn(text, said)
            self.assertEqual(made, 0, said)
            self.assertEqual((there / 'bank.txt').read_text(), 'sound')
            self.assertFalse((there / 'more.txt').exists())
            bank.with_name('more.txt').unlink(missing_ok=True)
            bank.write_text('sound')
            (work / 'made.json').write_bytes(before)

    def test_a_package_that_is_not_as_it_was_made_is_never_installed(self):
        self.add('First')
        self.write(self.mods / 'first/payload/mods/First/big.bin', 'a\0b')
        work = self.made()
        (work / 'output/mods/First/big.bin').write_bytes(b'half')
        said, made = self.install_made(work)
        self.assertIn('no copy of them is kept, first mods/First/big.bin', said)
        self.assertEqual(made, 1)
        self.assertEqual((self.game / 'mods/First/big.bin').read_bytes(), b'a\0b')

    def test_an_older_mod_stays_when_what_it_was_made_with_is_the_same(self):
        self.add('First')
        mod = {**bundled.catalog()[0]['first'], 'recipe': 'recipe.py'}
        self.write(mod['folder'] / 'recipe.py', 'def build(job):\n    pass\n')
        used = {'own': bundled_complete.own_files(mod), 'used': {'files': {}, 'folders': {}, 'lacking': [], 'versions': {}}}
        row = {'recipe': 'an older one'}
        self.assertIsNone(bundled_complete.older(row, mod, used))
        self.assertIn('not known', bundled_complete.older(row, mod))
        self.assertIn('no/such.py is another', bundled_complete.older(row, mod, {**used, 'used': {**used['used'], 'files': {'no/such.py': 'x'}}}))
        self.write(mod['folder'] / 'more.txt', 'other')
        self.assertIn('the files of this mod', bundled_complete.older(row, mod, used))

    def test_only_what_a_make_used_has_an_installed_need_made_again(self):
        """Another "needs" in its mod.json, or any changed file of RUT that a recipe can reach, had a whole mod made again, 11 minutes."""
        self.nothing_kept()
        self.add('Base')
        self.own_recipe('Need')
        self.add('User', needs=['need'])
        install = functools.partial(bundled.install, self.game, kept=None)
        self.assertTrue(install(['need'])['ok'])
        self.assertEqual(self.runs(), ['Need'])
        self.own_recipe('Need', needs=['base'], about='another text', order=7, needsWhy={'base': 'its fonts'})
        self.assertTrue(install(['user'])['ok'])
        self.assertEqual(self.runs(), ['Need'])
        mod = bundled.catalog()[0]['need']
        record = {'own': bundled_complete.own_files(mod), 'used': {'files': {}, 'folders': {}, 'lacking': [], 'versions': {}}}
        with mock.patch.object(bundled_complete, 'recipe_version', return_value='code that it can reach is another'):
            with mock.patch.object(bundled, '_used', return_value=record):
                self.assertTrue(install(['user'], update=True)['ok'])
                self.assertEqual(self.runs(), ['Need'])
            with mock.patch.object(bundled, '_used', return_value={**record, 'used': {**record['used'], 'files': {'no/such.py': 'x'}}}):
                self.assertTrue(install(['user'], update=True)['ok'])
        self.assertEqual(self.runs(), ['Need', 'Need'])
        self.own_recipe('Need', needs=['base'], sounds='other')  # what the make does read
        self.assertTrue(install(['user'], update=True)['ok'])
        self.assertEqual(self.runs(), ['Need'] * 3)

    def test_a_finished_mod_needs_the_programs_of_rut_before_the_first_step(self):
        """It failed after 20 s with "The system cannot find the file specified", without the name of the file."""
        work, gone = self.made(), self.top / 'no/such/program.exe'
        tools = mock.patch.object(bundled.tf2port, 'Tools', return_value=mock.Mock(host=gone))
        with tools, mock.patch.object(redeploy, 'install', side_effect=AssertionError('a step was done')):
            with self.assertRaises(ValueError) as stopped:
                bundled.install(self.game, ['first'], kept=work.parent)
        self.assertIn(f'{gone} is missing', str(stopped.exception))
        self.assertIn('Unpack RUT again', str(stopped.exception))

    def test_a_finished_mod_keeps_the_version_of_the_recipe_that_made_it(self):
        """The version of now was noted, so an old copy counted as new, and working it out took 40 s of an install."""
        work = self.made()
        listed = json.loads((work / 'made.json').read_text())
        for known, kept in (('the one that made it', 'the one that made it'), (None, None)):
            (work / 'made.json').write_text(json.dumps({**listed, 'recipe': known}))
            first = {**bundled.catalog()[0]['first'], 'recipe': 'recipe.py'}
            with mock.patch.object(bundled_complete, '_recipe_version', side_effect=AssertionError('worked out')):
                self.assertEqual(bundled_complete.made_by(first, work / 'output'), kept)

    def test_the_version_of_a_recipe_is_read_once_until_a_file_changes(self):
        self.add('First')
        mod = bundled.catalog()[0]['first']
        before = bundled_complete.recipe_version(mod)
        with mock.patch.object(bundled_complete, '_recipe_version', side_effect=AssertionError('read again')):
            self.assertEqual(bundled_complete.recipe_version(mod), before)
        self.write(mod['folder'] / 'more.txt', 'other')
        self.assertNotEqual(bundled_complete.recipe_version(mod), before)

    def test_an_install_waits_for_a_mod_that_is_being_made(self):
        work, said = self.made(), []
        os.rename(work / 'output', work / 'later')
        stream = (work / 'making.lock').open('a+b')
        bundled.rut_scratch.hold(stream)

        def told(text):
            said.append(text)
            if 'Waiting for its end' in text:
                os.rename(work / 'later', work / 'output')
                stream.close()
        self.assertEqual([row['id'] for row in bundled.install(self.game, ['first'], kept=work.parent, report=told)['installed']], ['first'])
        self.assertTrue((self.game / 'mods/First/scripts/bank.txt').is_file())
        self.assertIn('Waiting for its end', ' '.join(said))

    def test_a_file_that_did_not_arrive_is_named_and_put_right_by_the_next_install(self):
        work, real = self.made(), redeploy.install

        def lose(game, *args, **options):
            value = real(game, *args, **options)
            (Path(game) / 'mods/First/scripts/bank.txt').unlink()
            return value
        with mock.patch.object(redeploy, 'install', lose):
            value = bundled.install(self.game, ['first'], kept=work.parent)
        self.assertFalse(value['ok'])
        self.assertIn('mods/First/scripts/bank.txt', str(value['errors']))
        self.assertFalse(bundled.check_made(self.game, work.parent)['ok'])
        self.assertTrue(bundled.install(self.game, ['first'], kept=work.parent)['ok'])
        self.assertTrue((self.game / 'mods/First/scripts/bank.txt').is_file())
        self.assertTrue(bundled.check_made(self.game, work.parent)['ok'])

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

    def test_a_game_started_before_the_last_merge_is_waited_for_and_undoes_nothing(self):
        """The waste this is against: 17 mods went in, out and in again as 2 halves, because a game was open for a moment."""
        from universal_map_delivery_run import GameRunning

        self.group()
        told, real, running = [], redeploy.rebase_plan, []

        def plan(game):
            running[:] = [True]  # the game starts while the merge is planned
            return real(game)

        def closed(game):
            if running and running.pop():
                raise GameRunning('The game is running')
        with mock.patch.object(redeploy, '_game_closed', closed), mock.patch.object(redeploy, 'rebase_plan', plan), \
                mock.patch.object(bundled, '_take_back', wraps=bundled._take_back) as undone:
            value = bundled.install(self.game, ['modone', 'modtwo'], report=told.append)
        self.assertEqual({row['id'] for row in value['installed']} >= {'modone', 'modtwo'}, True)
        self.assertEqual(undone.call_count, 0)
        self.assertIn('Ready to install. Waiting until the game is closed', told)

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

    def retried(self, answer, count=8, whole=False):
        """answer(names, mode, asked) is what the porter says; asked: the runs so far, this one too."""
        port = self.port({})[0]
        port.whole, port.asked = whole, []

        def run(units, mode, pack, name, number, extra):
            port.asked.append((len(units), mode))
            return {'visual_only': set(), **answer([u['name'] for u in units], mode, port.asked)}

        port.run = run
        units = [{'type': 'mdl_', 'name': f'm{i}', 'source': f'models/m{i}.mdl', 'file': f'x/m{i}.mdl', 'packages': [], 'materials': []} for i in range(count)]
        return port, port.make(units, 'p')

    def test_an_error_of_rut_is_tried_1_more_time_and_then_ends_the_port(self):
        broken = {'status': 'failed', 'cause': 'program', 'error': 'Refusing to replace existing output: lacking.json'}
        asked = []

        def answer(names, mode, runs):
            asked.append(len(names))
            return broken

        with self.assertRaisesRegex(RuntimeError, 'lacking.json'):
            self.retried(answer)
        self.assertEqual(asked, [8, 8])

    def test_an_error_of_rut_that_passes_costs_1_run(self):
        port, (_, ported, blocked) = self.retried(
            lambda names, mode, asked: {'status': 'failed', 'cause': 'program', 'error': 'in use'} if len(asked) == 1 else {'status': 'complete', 'manifest': 'm', 'rpak': 'one.rpak'})
        self.assertEqual((port.asked, len(ported), blocked), ([(8, 'map')] * 2, 8, []))

    def test_an_error_of_a_program_that_names_a_model_is_about_the_model(self):
        _, (_, ported, blocked) = self.retried(
            lambda names, mode, asked: {'status': 'failed', 'cause': 'program', 'error': 'cannot read m3.mdl'} if 'm3' in names else {'status': 'complete', 'manifest': 'm', 'rpak': None})
        self.assertEqual((len(ported), [u['name'] for u in blocked]), (7, ['m3']))

    def test_models_the_porter_names_are_tried_again_together_and_the_others_are_kept(self):
        def answer(names, mode, asked):
            bad = [n for n in names if mode == 'map' and n in ('m1', 'm4', 'm6')]
            rows = [{'path': f'x/{n}.mdl', 'reason': 'odd collision'} for n in bad]
            return {'status': 'partial' if bad else 'complete', 'failed': rows, 'manifest': 'm', 'rpak': None}

        port, (_, ported, blocked) = self.retried(answer)
        # 1 group is packed by its own run, so the good ones are made once more without that.
        self.assertEqual(sorted(port.asked), [(3, 'omit'), (5, 'map'), (8, 'map')])
        self.assertEqual((len(ported), blocked), (8, []))

    def test_every_model_refused_is_1_more_run(self):
        def answer(names, mode, asked):
            if mode == 'omit':
                return {'status': 'complete', 'manifest': 'm', 'rpak': None}
            return {'status': 'failed', 'error': 'No asset could be ported', 'failed': [{'path': f'x/{n}.mdl', 'reason': 'odd'} for n in names]}

        port, (_, ported, blocked) = self.retried(answer)
        self.assertEqual((port.asked, len(ported), blocked), ([(8, 'map'), (8, 'omit')], 8, []))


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
