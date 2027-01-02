"""Packs: several installed mods as 1, and back. Usage: python tests/mod_packs_tests.py"""

import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReDeploy/scripts'), str(ROOT / 'app/scripts')]
import universal_mod_packs as packs  # noqa: E402
import universal_mod_uses as mod_uses  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{1}"\n\t"author"\t"a"\n\t"description"\t"d"\n\t"version"\t"1"\n{2}}}\n'
SCRIPTS = 'When: "{0}"\nScripts:\n[\n\t{1}\n]\n'
START = 'global function {0}\nvoid function {0}()\n{{\n}}\n'


def catalog(folder):
    value = {
        'format': packs.FORMAT, 'author': 'a', 'version': '1', 'leave_out': ['*.bak'],
        'combine': [{'files': 'paks/*/preload.rson', 'how': 'arrays'}, {'files': 'needs.json', 'how': 'json'}, {'files': 'aliases.txt', 'how': 'lines'}],
        'while_playing': ['left.rson'], 'one_per_mod': ['scripts/audio/banks.rson', 'mods/*/scripts/levels/settings/*'],
        'packs': [{'id': 'Test.Pack', 'folder': 'MPack', 'label': 'The pack', 'about': 'Parts.', 'parts': [
            {'bundled': 'one'}, {'mod': 'Part.Two', 'label': 'Two'}, {'mod': 'Part.Three'}, {'mod': 'Part.Gone'}]}],
    }
    (folder / 'one').mkdir(parents=True)
    (folder / 'one/mod.json').write_text(json.dumps({'label': 'One', 'mods': ['Part.One']}))
    (folder / 'packs.json').write_text(json.dumps(value))
    return folder / 'packs.json'


class Packs(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game, self.mods = Path(folder.name, 'game'), Path(folder.name, 'game/mods')
        (self.game / 'platform/scripts').mkdir(parents=True)
        self.closed = mock.patch.object(redeploy, '_game_closed').start()
        mock.patch.object(redeploy, 'refresh_voices', return_value=[]).start()
        mock.patch.object(packs, 'CATALOG', catalog(Path(folder.name, 'bundled'))).start()
        self.addCleanup(mock.patch.stopall)
        self.mod('BOne', 'Part.One', {
            'scripts/vscripts/scripts.rson': SCRIPTS.format('SERVER || CLIENT', 'one.gnut'), 'scripts/vscripts/one.gnut': START.format('CodeCallback_Part_One_ModInit'),
            'aliases.txt': 'a b\n', 'needs.json': '{"plugins": [1]}', 'paks/Win64/one.starpak': 'stream', 'old.txt.bak': 'x',
            'mods/BOne/scripts/levels/settings/mp_x.json': '{}', 'paks/Win64/preload.rson': 'Paks:\n[\n\tone.rpak\n]\n', 'paks/Win64/one.rpak': 'pak',
            'resource/one.txt': 'text', 'same.txt': 'one'}, '\t"LocalizationFiles"\n\t{\n\t\t"resource/one.txt"\t"1"\n\t}\n')
        self.mod('CTwo', 'Part.Two', {
            'scripts/vscripts/scripts.rson': SCRIPTS.format('UI', 'two.nut'), 'scripts/vscripts/two.nut': START.format('UICodeCallback_Part_Two_ModInit'),
            'aliases.txt': 'a b\nc d\n', 'needs.json': '{"plugins": [1, 2]}', 'overrides/x.txt': 'two', 'resource/two.txt': 'text'},
            '\t"overridePriority"\t"50"\n\t"LocalizationFiles"\n\t{\n\t\t"resource/two.txt"\t"1"\n\t}\n')
        self.mod('ZThree', 'Part.Three', {'scripts/three.txt': '3'}, on=False)
        self.mod('Own', 'User.Own', {'same.txt': 'own', 'overrides/x.txt': 'own'})
        self.flat = self.files()
        self.parts = packs.parts_folder(self.mods, 'MPack')

    def mod(self, folder, ident, files, more='', on=True):
        for name, data in {'mod.vdf': VDF.format(folder, ident, more), **files}.items():
            path = self.mods / folder / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data.encode())
        listed = self.mods / 'mods.vdf'
        listed.write_bytes(redeploy.status_text(listed.read_text() if listed.is_file() else None, ident, on).encode())

    def files(self):
        return {p.relative_to(self.mods).as_posix(): p.read_bytes() for p in self.mods.rglob('*') if p.is_file()}

    def view(self):
        root = self.mods / 'MPack'
        return {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}

    def said(self):
        return redeploy._status_values((self.mods / 'mods.vdf').read_text())

    def test_dry_run_writes_nothing(self):
        out = redeploy.run(redeploy.parser().parse_args(['pack', '--dry-run', '--game', str(self.game)]))
        self.assertEqual((out['mods_before'], out['mods_after'], out['transaction']), (4, 2, None))
        self.assertEqual(self.files(), self.flat)
        self.closed.assert_not_called()

    def test_pack_and_undo(self):
        out = packs.pack(self.game)
        self.assertEqual(sorted(p.name for p in self.mods.iterdir()), ['MPack', 'Own', 'mods.vdf'])
        self.assertEqual(self.said(), {'user.own': '1', 'test.pack': '1'})
        self.assertLessEqual({'scripts/vscripts/one.gnut', 'scripts/vscripts/two.nut', 'paks/Win64/one.rpak', 'mods/BOne/paks/Win64/one.starpak',
                              'mods/MPack/scripts/levels/settings/mp_x.json', 'overrides/x.txt', 'same.txt'}, self.view())
        self.assertFalse({'scripts/three.txt', 'old.txt.bak'} & self.view())
        pack = self.mods / 'MPack'
        self.assertTrue((pack / 'paks/Win64/one.rpak').samefile(self.parts / 'BOne/paks/Win64/one.rpak'))
        self.assertEqual((pack / 'aliases.txt').read_text(), 'a b\nc d\n')
        self.assertEqual(json.loads((pack / 'needs.json').read_text()), {'plugins': [1, 2]})
        fields, problems, words, *_ = redeploy._settings(pack)
        self.assertEqual((fields['id'], fields['overridepriority'], problems, words), ('Test.Pack', '50', [], ['resource/one.txt', 'resource/two.txt']))
        start = (pack / 'scripts/vscripts/resource_start_test_pack.gnut').read_text()
        for side, call, other in (('SERVER', 'CodeCallback_Part_One', 'Part_Two'), ('UI', 'UICodeCallback_Part_Two', 'Part_One')):
            body = packs.active_text(start, {side: True})
            self.assertIn(call + '_ModInit()', body)
            self.assertNotIn(other, body)
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), self.flat)

    def test_a_pack_copied_without_its_parts_says_what_it_holds(self):
        """A plugin that brings a script mod must not put it beside the pack that has it: the game would load its scripts twice."""
        import types
        import universal_replug as replug
        packs.pack(self.game)
        self.assertEqual(packs.inside(self.mods), {})
        shutil.rmtree(self.parts)
        self.assertEqual(packs.inside(self.mods), {'bone': 'MPack', 'ctwo': 'MPack'})
        layout = types.SimpleNamespace(root=self.game, rel=lambda p: 'plugins', target=lambda name: self.game / 'plugins' / name)
        rows = [{'to': f'mods/{name}/mod.vdf', 'beside': False} for name in ('BOne', 'Other')]
        with mock.patch.object(replug, '_bundled', return_value={'data': rows}):
            self.assertEqual([row['to'] for row in replug._data_files(layout, 'x.dll')], ['mods/Other/mod.vdf'])

    def test_scan_shows_the_parts(self):
        before = redeploy.scan(self.game)
        packs.pack(self.game)
        after = redeploy.scan(self.game)
        said = lambda value: [(m['folder'], m['id'], m['load_state'], m['ownership']['bytes']) for m in value['mods']]  # noqa: E731
        self.assertEqual(said(after), said(before))
        self.assertEqual([m['pack'] for m in after['mods']], ['Test.Pack', 'Test.Pack', None, 'Test.Pack'])
        self.assertEqual([(p['folder'], p['on']) for p in after['packs'][0]['parts']], [('BOne', True), ('CTwo', True), ('ZThree', False)])
        self.assertEqual(packs.real(self.game, 'mods/BOne/same.txt'), self.parts / 'BOne/same.txt')

    def test_switch_a_part_and_the_pack(self):
        (self.mods / 'BOne/paks/Win64/one.rpak').unlink()  # not a real package
        packs.pack(self.game)
        redeploy.set_enabled(self.game, 'ZThree', True)
        self.assertIn('scripts/three.txt', self.view())
        redeploy.set_enabled(self.game, 'CTwo', False)
        self.assertNotIn('overrides/x.txt', self.view())
        redeploy.set_enabled(self.game, 'Test.Pack', False)
        self.assertEqual(self.said()['test.pack'], '0')
        self.assertFalse(any(m['enabled'] for m in redeploy.scan(self.game)['mods'] if m['pack']))
        redeploy.set_enabled(self.game, 'Test.Pack', True)
        self.assertEqual({m['folder']: m['enabled'] for m in redeploy.scan(self.game)['mods']}, {'BOne': True, 'CTwo': False, 'Own': True, 'ZThree': True})

    def test_what_needs_a_mod_is_off_as_long_as_it_is(self):
        (self.mods / 'BOne/paks/Win64/one.rpak').unlink()  # not a real package
        folder = packs.CATALOG.parent
        for name, ident, needs in (('three', 'Part.Three', []), ('own', 'User.Own', ['one', 'three', 'not-there-yet']), ('not-there-yet', 'No.Such', [])):
            (folder / name).mkdir()
            (folder / name / 'mod.json').write_text(json.dumps({'label': name.title(), 'mods': [ident], 'needs': needs}))
        on = lambda: {m['folder'] for m in redeploy.scan(self.game)['mods'] if m['enabled']}  # noqa: E731
        switch = lambda name, value: redeploy.set_enabled(self.game, name, value)  # noqa: E731
        packs.pack(self.game)
        switch('ZThree', True)
        self.assertEqual(on(), {'BOne', 'CTwo', 'Own', 'ZThree'})
        value = switch('ZThree', False)
        self.assertEqual(on(), {'BOne', 'CTwo'})
        self.assertIn('Own is off as long as Three is off, which it needs', value['warnings'])
        self.assertEqual(self.said()['user.own'], '0')
        self.assertIn('Own is off as long as Three is off, which it needs', switch('Own', True)['warnings'])
        self.assertEqual(on(), {'BOne', 'CTwo'})
        switch('Test.Pack', False)
        switch('ZThree', True)
        self.assertEqual(on(), {'ZThree'})  # One is still off
        switch('BOne', True)
        self.assertEqual(on(), {'BOne', 'Own', 'ZThree'})
        switch('ZThree', False)
        self.assertTrue(switch('Own', False)['changed'])  # by the user: it does not come back by itself
        switch('ZThree', True)
        self.assertEqual(on(), {'BOne', 'ZThree'})

    def test_a_part_put_there_by_hand_counts_everywhere(self):
        packs.pack(self.game, ['mpack'])
        home = packs._home(self.game) / packs.FLAT
        home.write_bytes(redeploy.without_status(home.read_text(), 'Part.Two').encode())
        self.assertNotIn('part.two', redeploy._status_values(home.read_text()))
        self.assertEqual(redeploy._status_values(redeploy.decoded(packs.status(self.game)))['part.two'], redeploy.STATUS['write_enabled'])
        self.assertIn('Part.Two', [m['id'] for m in redeploy._mounted(self.game, redeploy.decoded(packs.status(self.game)))])
        self.assertTrue(next(r for r in packs._rows(self.game, []) if r['id'] == 'Part.Two')['on'])

    def test_what_the_game_writes_is_kept(self):
        packs.pack(self.game)
        (self.mods / 'mods.vdf').write_text('"ModList"\n{\n\t"Test.Pack"\t"0"\n\t"User.Own"\t"0"\n\t"New.Mod"\t"1"\n}\n')
        said = redeploy._status_values(redeploy.decoded(packs.status(self.game)))
        self.assertEqual(said, {'part.one': '0', 'part.two': '0', 'part.three': '0', 'user.own': '0', 'new.mod': '1'})
        (self.mods / 'mods.vdf').write_text('"ModList"\n{\n\t"Test.Pack"\t"1"\n\t"User.Own"\t"0"\n}\n')
        with packs.flat(self.game):
            self.assertEqual(self.said()['part.one'], '1')
            self.assertEqual(self.said()['part.three'], '0')

    def test_edits_in_a_pack(self):
        packs.pack(self.game)
        pack = self.mods / 'MPack'
        new = pack / 'new.tmp'
        new.write_text('changed')
        new.replace(pack / 'scripts/vscripts/one.gnut')
        (pack / 'aliases.txt').write_text('mine')
        (pack / 'added.txt').write_text('added')
        (pack / 'left.rson').write_text('of a game that crashed')
        packs.unpack_packs(self.game)
        self.assertEqual((self.mods / 'BOne/scripts/vscripts/one.gnut').read_text(), 'changed')
        self.assertEqual({p.name: p.read_text() for p in (packs._home(self.game) / 'kept/MPack').iterdir()}, {'aliases.txt': 'mine', 'added.txt': 'added'})

    def put(self, path, text, later=0):
        new = path.with_name('new.tmp')
        new.write_bytes(text.encode())
        if later:
            os.utime(new, ns=(path.stat().st_mtime_ns + later,) * 2)
        new.replace(path)

    def test_a_change_in_a_part_is_not_undone_by_the_pack(self):
        packs.pack(self.game)
        self.put(self.parts / 'BOne/scripts/vscripts/one.gnut', 'new part')
        (self.parts / 'CTwo/resource/two.txt').unlink()
        said = packs.unpack_packs(self.game)
        self.assertEqual((self.mods / 'BOne/scripts/vscripts/one.gnut').read_text(), 'new part')
        self.assertFalse((self.mods / 'CTwo/resource/two.txt').exists())
        self.assertTrue(any('one.gnut' in line for line in said['warnings']), said)

    def test_a_change_on_both_sides_keeps_both(self):
        for noted in (True, False):  # False: a pack made before the times were noted
            with self.subTest(noted=noted):
                packs.pack(self.game)
                receipt = self.mods / 'MPack/pack.json'
                if not noted:
                    receipt.write_text(json.dumps({k: v for k, v in json.loads(receipt.read_text()).items() if k != 'stamps'}))
                self.put(self.parts / 'BOne/scripts/vscripts/one.gnut', 'part', 10 ** 10)
                self.put(self.mods / 'MPack/scripts/vscripts/one.gnut', 'pack', 2 * 10 ** 10)
                said = packs.unpack_packs(self.game)
                self.assertEqual((self.mods / 'BOne/scripts/vscripts/one.gnut').read_text(), 'pack')
                self.assertEqual([p.read_text() for p in (packs._home(self.game) / 'kept').rglob('one.gnut')], ['part'])
                self.assertTrue(any('one.gnut' in line for line in said['warnings']), said)
                shutil.rmtree(packs._home(self.game) / 'kept')

    def test_a_copied_game_with_new_times_changes_nothing(self):
        packs.pack(self.game)
        for path in list((self.mods / 'MPack').rglob('*')):
            if path.is_file():
                self.put(path, path.read_bytes().decode(), 10 ** 10)
        packs.unpack_packs(self.game)
        self.assertEqual(self.files(), self.flat)

    def test_a_part_that_does_not_fit_stays_a_mod(self):
        (self.mods / 'CTwo/paks/Win64').mkdir(parents=True)
        (self.mods / 'CTwo/paks/Win64/one.rpak').write_text('another')
        out = packs.pack(self.game)
        self.assertEqual(list(out['packs'][0]['left_out']), ['CTwo'])
        self.assertIn('paks/Win64/one.rpak', out['packs'][0]['left_out']['CTwo'])
        self.assertTrue((self.mods / 'CTwo/mod.vdf').is_file())
        self.assertTrue((self.mods / 'MPack/scripts/vscripts/one.gnut').is_file())
        self.assertEqual(self.said()['part.two'], '1')

    def test_the_folder_of_a_pack_is_taken(self):
        self.mod('mPACK', 'User.Same', {})
        out = packs.pack(self.game, dry_run=True)
        self.assertEqual(out['mods_before'], out['mods_after'])
        self.assertIn('mods/mPACK is there already', out['packs'][0]['left_out']['BOne'])

    def test_a_pack_that_fails_stays_separate(self):
        with mock.patch.object(packs, '_check', side_effect=ValueError('broken')):
            out = packs.pack(self.game)
        self.assertEqual(out['not_made'], ['The pack'])
        self.assertEqual(self.files(), self.flat)

    def test_a_reader_that_lets_go_soon(self):
        """A virus scanner that still reads a file of a part when the pack comes apart delays it and does not stop it."""
        packs.pack(self.game)
        reader = (self.parts / 'BOne/old.txt.bak').open('rb')
        timer = threading.Timer(0.4, reader.close)
        timer.start()
        self.addCleanup(timer.join)
        packs.unpack(self.game)
        self.assertEqual(self.files(), self.flat)

    def test_a_run_that_was_stopped(self):
        packs.pack(self.game)
        stage = packs._home(self.game) / 'building/MPack'
        stage.parent.mkdir()
        (self.mods / 'MPack').rename(stage)
        (self.parts / 'BOne').rename(self.mods / 'BOne')
        packs.unpack(self.game)
        self.assertEqual(self.files(), self.flat)

    def test_install_over_a_part(self):
        (self.mods / 'BOne/paks/Win64/one.rpak').unlink()  # not a real package
        packs.pack(self.game)
        source = self.game.parent / 'new/BOne'
        source.mkdir(parents=True)
        (source / 'mod.vdf').write_text(VDF.format('BOne', 'Part.One', ''))
        (source / 'fresh.txt').write_text('fresh')
        plan = redeploy.install(self.game, source, replace=True, dry_run=True)
        self.assertIn('mods/BOne/same.txt', plan['files']['remove'])
        redeploy.install(self.game, source, replace=True)
        self.assertIn('fresh.txt', self.view())
        self.assertNotIn('scripts/vscripts/one.gnut', self.view())
        self.assertFalse((self.mods / 'BOne').exists())

    def test_files_left_at_the_place_of_a_part_do_not_take_it_over(self):
        """A sound list alone at mods/<part> once put 17 whole parts aside."""
        packs.pack(self.game)
        left = self.mods / 'BOne/scripts/audio/banks.rson'
        left.parent.mkdir(parents=True)
        left.write_text('left')
        warnings = packs.unpack(self.game)
        self.assertTrue((self.mods / 'BOne/mod.vdf').is_file())
        self.assertFalse(left.exists())
        self.assertTrue(any('so it is no mod' in text for text in warnings))

    def test_the_order_of_assets(self):
        rows = [{'folder': 'A', 'pack': None}, {'folder': 'B', 'pack': {'folder': 'ZPack'}}, {'folder': 'C', 'pack': None}]
        assets = {'B': ({'guid'}, set()), 'C': (set(), {'guid'})}
        self.assertEqual(list(packs._late(rows, assets, {})), ['B'])
        self.assertEqual(packs._late([{**r, 'pack': None} for r in rows], assets, {}), {})

    def test_the_data_of_rut(self):
        value = packs.catalog(ROOT / 'mods/packs.json')
        for rule in value['combine']:
            self.assertIn(rule['how'], packs.COMBINE)
        for pack in value['packs']:  # a part this RUT does not have yet is named, and nothing else of the pack depends on it
            self.assertEqual(len(pack['absent']) + len({m['bundled'] or i for i, m in pack['members'].items()}), len(pack['parts']), pack['id'])


class Games(unittest.TestCase):
    """The packs of a game work with every pack of the other game off. Only a pack without a game may be needed by both."""
    bundled = ROOT / 'mods'

    def setUp(self):
        self.packs = packs.catalog(self.bundled / 'packs.json')['packs']
        self.game = {pack['id']: pack.get('game') for pack in self.packs}
        self.shared = [i for i, game in self.game.items() if not game]

    def between(self, groups, stock):
        return [row for row in mod_uses.uses(groups, stock, self.shared)
                if self.game[row['to']] and self.game[row['from']] != self.game[row['to']]]

    def test_no_part_needs_one_of_the_other_game(self):
        of = {part['bundled']: pack['id'] for pack in self.packs for part in pack['parts'] if 'bundled' in part}
        crossing = [(part, need) for part, needs in mod_uses.needs(self.bundled, of).items() for need in needs
                    if need in of and self.game[of[need]] and self.game[of[need]] != self.game[of[part]]]
        self.assertEqual(crossing, [])

    def test_the_weapons_a_mod_names_for_a_plugin_are_joined(self):
        import universal_tf2port as tf2port
        with tempfile.TemporaryDirectory() as temp:
            rows = []
            for name, weapon in (('A', 'Mp_One'), ('B', 'mp_two')):
                (Path(temp) / name / 'scripts/weapons').mkdir(parents=True)
                (Path(temp) / name / f'scripts/weapons/{weapon}.txt').touch()
                tf2port.require_plugin(Path(temp) / name, 'Some.dll')
                tf2port.name_weapons(Path(temp) / name, 'ordnanceWeapons')
                rows.append(({'folder': name}, Path(temp) / name / 'resource_requirements.json'))
            value = json.loads(packs.COMBINE['json'](None, rows))
        self.assertEqual(value['ordnanceWeapons'], ['mp_one', 'mp_two'])
        self.assertEqual(len(value['plugins']), 1)

    def test_the_files_that_are_kept_use_none_of_the_other_game(self):
        groups = {pack['id']: [mod for part in pack['parts'] if 'bundled' in part
                               for mod in sorted((self.bundled / part['bundled'] / 'payload/mods').glob('*'))] for pack in self.packs}
        self.assertTrue(any(groups.values()))
        self.assertEqual(self.between(groups, self.bundled / 'none'), [])

    def test_a_use_of_the_other_game_is_found_in_both_directions(self):
        one, two = (next(i for i, game in self.game.items() if game == name) for name in ('tf1', 'tf2'))
        with tempfile.TemporaryDirectory() as temp:
            root, groups = Path(temp), {}
            for pack, name, other in ((one, 'One', 'Two'), (two, 'Two', 'One'), (self.shared[0], 'Core', 'One')):
                scripts = root / name / 'scripts/vscripts'
                scripts.mkdir(parents=True)
                (scripts / (name + '.gnut')).write_text(f'global function {name}_Run\nvoid function {name}_Run()\n{{\n\t{other}_Run()\n}}\n', encoding='utf-8')
                groups[pack] = [root / name]
            found = {(r['from'], r['to'], *r['names']) for r in self.between(groups, root / 'none')}
        self.assertEqual(found, {(one, two, 'Two_Run'), (two, one, 'One_Run'), (self.shared[0], one, 'One_Run')})


if __name__ == '__main__':
    unittest.main()
