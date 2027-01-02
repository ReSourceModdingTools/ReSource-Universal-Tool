"""What each bundled mod needs of the others: needs are compared with facts, and every mod is checked with nothing but its needs."""

import concurrent.futures
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/ReDeploy/scripts')]
import rut_paths  # noqa: E402,F401
import universal_bundled_mods as bundled  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import bundled_needs as needs  # noqa: E402
import kept_results  # noqa: E402
from resource_model import concurrency  # noqa: E402

LIST = 'When: "SERVER || CLIENT"\nScripts:\n[\n\t%s\n]\n'


class Needs(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        for patch in (mock.patch.object(kept_results, 'folder', lambda: self.root / 'kept'),
                      mock.patch.object(concurrency, 'worker_pool', lambda: concurrent.futures.ThreadPoolExecutor(4))):
            patch.start()
            self.addCleanup(patch.stop)
        self.game, self.mods = self.root / 'game', {}
        base = self.game / redeploy.OVERRIDES['merge']['base_roots'][0] / 'scripts/vscripts'
        self.write(base / 'scripts.rson', LIST % 'stock.nut')
        self.write(base / 'stock.nut', 'global function Stock\nvoid function Stock()\n{\n\tGameOnly()\n}\n')

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')

    def add(self, name, calls, *wanted):
        for top in (self.game / redeploy.MODS_DIR, self.root / 'ours' / name / 'mods'):
            self.write(top / name / 'mod.vdf', f'"mod"\n{{\n\t"id"\t"{name}"\n}}\n')
            self.write(top / name / 'scripts/vscripts/scripts.rson', LIST % f'{name}.nut')
            self.write(top / name / f'scripts/vscripts/{name}.nut', f'global function Of{name}\nvoid function Of{name}()\n{{\n\t{calls}()\n}}\n')
        self.mods[name] = {'folder': self.root / 'ours' / name, 'payload': '.', 'mods': [name], 'needs': list(wanted)}

    def alone(self, only=()):
        said = []
        with contextlib.redirect_stderr(io.StringIO()):
            return needs.alone([(self.game,)], self.mods, said.append, only), said

    def test_a_name_of_a_mod_that_is_no_need_is_found_in_1_run(self):
        self.add('base', 'Stock')
        self.add('good', 'Ofbase', 'base')
        self.add('bad', 'Ofbase')
        self.add('worse', 'NobodyHasThis', 'base')
        value, said = self.alone()
        self.assertFalse(value['ok'])
        self.assertEqual(value['checked'], 4)
        found = {row['mod']: ' '.join(row['faults']) for row in value['faults']}
        self.assertEqual(set(found), {'bad', 'worse', 'all mods together'})
        self.assertIn('Ofbase', found['bad'])
        for mod in ('worse', 'all mods together'):
            self.assertIn('NobodyHasThis', found[mod])
            self.assertNotIn('GameOnly', found[mod])  # a fault of the game itself is none of a mod
        self.assertEqual(sum('nothing defines' in line for line in said), 5)  # each told when it is ready

    def test_the_scripts_of_today_are_read_and_the_game_is_left_alone(self):
        self.add('mine', 'Stock')
        before = kept_results.tree(self.game)
        self.assertTrue(self.alone(['mine'])[0]['ok'])
        self.write(self.root / 'ours/mine/mods/mine/scripts/vscripts/mine.nut', 'void function New()\n{\n\tNobodyHasThis()\n}\n')
        self.assertFalse(self.alone(['mine'])[0]['ok'])
        self.assertEqual(kept_results.tree(self.game), before)

    def test_a_place_that_no_recipe_filled_is_found(self):
        place = 'global function Ofmine\nconst array<string> A = [ %s ] // @comment@\nvoid function Ofmine()\n{\n\tprint( "@text@" )\n}\n'
        self.add('mine', 'Stock')
        self.add('other', 'Stock')
        ours, made = self.root / 'ours/mine/mods/mine/scripts/vscripts/mine.nut', self.game / redeploy.MODS_DIR / 'mine/scripts/vscripts/mine.nut'
        self.write(ours, place % '@labels@')
        self.write(made, place % '"a"')
        found = [fault for row in self.alone()[0]['faults'] for fault in row['faults']]
        self.assertFalse([fault for fault in found if '@' in fault])  # the recipe filled it in the made one
        self.write(made, place % '@labels@')
        value = self.alone()[0]
        self.assertFalse(value['ok'])
        places = {row['mod']: [fault for fault in row['faults'] if '@' in fault] for row in value['faults']}
        self.assertEqual(set(places), {'mine', 'all mods together'})
        for faults in places.values():
            self.assertEqual(len(faults), 2)  # SERVER and CLIENT load it
            self.assertTrue(all('unfilled @labels@' in fault and 'mine.nut' in fault for fault in faults), faults)

    def test_the_game_is_read_once_for_all_mods(self):
        """The waste this is against: the scripts of the game checked again for each of 74 selections."""
        for at in range(6):
            self.add(f'mod{at}', 'Stock')
        with mock.patch.object(needs, '_stock', wraps=needs._stock) as stock:
            self.assertTrue(self.alone()[0]['ok'])
        self.assertEqual(stock.call_count, 1)

    def test_needs_against_facts(self):
        declared = {'a': ['b'], 'b': ['c'], 'c': [], 'd': ['c']}
        self.assertEqual(needs.closure(declared, 'a'), {'b', 'c'})
        unused, missing = needs.compare(declared, {('a', 'c'), ('b', 'c'), ('c', 'd')})
        self.assertEqual((unused, missing), ({('a', 'b'), ('d', 'c')}, {('c', 'd')}))

    def test_a_limit_of_files_counts_each_name_once(self):
        """255 weapon types fit in the game: a mod that replaces one of them brings none."""
        for place in ('game/scripts/weapons/_base.txt', 'game/scripts/weapons/a.txt', 'mod/scripts/weapons/b.txt', 'mod/overrides/scripts/weapons/B.txt'):
            self.write(self.root / place, '')
        rule = 'scripts/weapons/[!_]*.txt'
        self.assertEqual(needs._names(rule, [self.root / 'game']), {'a.txt'})
        new = len(needs._names(rule, [self.root / 'mod', self.root / 'mod/overrides']) - {'a.txt'})
        self.assertEqual(new, 1)
        self.assertEqual(needs.technique({'over': {rule: 2}}, [], {rule: new}, {rule: 1}), [])
        self.assertEqual(len(needs.technique({'over': {rule: 1}}, [], {rule: new}, {rule: 1})), 1)
        # A weapon file of the game takes a place only when the game uses it.
        self.assertEqual(needs.technique({'over': {rule: 4}, 'ownInUse': {rule: 2}}, [], {rule: new}, {rule: 9}), [])
        self.assertEqual(len(needs.technique({'over': {rule: 2}, 'ownInUse': {rule: 2}}, [], {rule: new}, {rule: 9})), 1)

    def test_what_a_needed_mod_brings_too_is_no_need_of_another(self):
        rows = [{'from': 'hud', 'to': to, 'kind': 'scripts', 'file': 'a.nut', 'names': names} for to, names in (('parts', ['Both']), ('titans', ['Both', 'Only']))]
        self.assertEqual([r['names'] for r in needs.foreign(rows, {'hud': {'parts'}})], [['Both'], ['Only']])
        self.assertEqual([r['names'] for r in needs.foreign(rows, {'hud': set()})], [['Both'], ['Both', 'Only']])

    def test_a_function_that_a_settings_file_names_is_a_need(self):
        """Which settings name a function is learned from the game's own files."""
        def one(functions, rows):
            return {'globals': set(functions), 'rows': {'scripts/weapons/a.txt': set(rows)}}
        own = one({'Stock'}, {('OnFire', 'Stock'), ('OnZoom', 'InTheEngine'), ('model', 'a')})
        found = {'rifle': one({'Mine'}, {('onfire', 'Mine'), ('OnFire', 'Far'), ('OnFire', 'Near'), ('OnFire', 'Nobody'), ('OnFire', 'Stock'), ('model', 'Far')}),
                 'titans': one({'Far'}, ()), 'base': one({'Near'}, ())}
        with mock.patch.object(needs.mod_uses, 'callback_keys', wraps=needs.mod_uses.callback_keys) as learned:
            linked, nowhere = needs.callbacks(found, own, {'rifle': {'base'}, 'titans': set(), 'base': set()})
        self.assertEqual(linked, [('rifle', 'titans', 'Far', 'scripts/weapons/a.txt')])
        self.assertEqual(nowhere, [('rifle', 'Nobody', 'scripts/weapons/a.txt')])
        self.assertEqual(learned.call_count, 1)  # once for all mods

    def test_what_the_games_own_file_names_is_no_need(self):
        import zipfile
        folder = self.root / 'made'
        folder.mkdir()
        with zipfile.ZipFile(folder / 'game_files.zip', 'w') as held:
            held.writestr('scripts/vscripts/a.nut', 'global function Stock\nvoid function Stock()\n{\n\tShow( "#NO_TEXT" )\n}\n')
        self.assertEqual(needs.stock_uses([folder, self.root / 'without']), ({'Stock'}, {'#no_text'}))

    def test_it_is_a_command_of_rut(self):
        with mock.patch.object(needs, 'main', return_value=0) as main:
            self.assertEqual(bundled.main(['needs', '--brief']), 0)
        main.assert_called_once_with(['--brief'])

    def test_every_need_of_a_bundled_mod_is_a_bundled_mod(self):
        mods = bundled.catalog()[0]
        self.assertEqual({n for m in mods.values() for n in m['needs']} - mods.keys(), set())


if __name__ == '__main__':
    unittest.main()
