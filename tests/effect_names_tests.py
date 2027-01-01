"""The table of particle effect names: what a mod needs a name for, and the refusal when the enabled mods need too many."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import effect_names  # noqa: E402
import effect_registration  # noqa: E402
import universal_replug  # noqa: E402

OWN = effect_registration.profile()['own_names']
ROOM = effect_registration.profile()['names']


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)

    def mod(self, name, texts, sequences=b''):
        for route, text in texts.items():
            path = self.home / name / route
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8')
        pak = self.home / name / 'paks/a.rpak'
        pak.parent.mkdir(parents=True, exist_ok=True)
        pak.write_bytes(sequences)
        return self.home / name, [pak]


class Needed(Case):
    def test_only_what_the_game_starts_by_name_needs_an_entry(self):
        folder, paks = self.mod('A', {
            'scripts/weapons/w.txt': 'WeaponData\n{\n"fx_muzzle_flash_view" "p/flash"\n"pre_ignition_trail_effect" "p/trail"\n}\n',
            'scripts/impacts/i.txt': 'impact\n{\n"fx" "p/impact"\n}\n',
            'scripts/vscripts/s.gnut': 'PrecacheParticleSystem( $"p/script" ) // $"p/comment"\n',
        }, b'\0P/Event follow_attachment muzzle\0p/child\0')
        names = {'p/flash', 'p/trail', 'p/impact', 'p/script', 'p/comment', 'p/event', 'p/child'}
        self.assertEqual(effect_names.of_mod(folder, paks, names), {'p/flash', 'p/trail', 'p/script', 'p/event'})

    def test_an_event_between_2_blocks_is_found(self):
        _, (pak,) = self.mod('A', {}, b'\0' * 20 + b'p/event follow_attachment\0')
        for size in range(1, 40):
            with self.subTest(size), mock.patch.object(effect_names, 'BLOCK', size):
                self.assertEqual(effect_names.of_sequences(pak, {'p/event'}), {'p/event'})

    def test_paks_without_models_are_not_searched(self):
        folder, paks = self.mod('A', {}, b'p/event follow_attachment\0')
        rows = [{'name': 'p/event', 'type': 'efct', 'package': str(paks[0])}]
        self.assertEqual(effect_names.needed({'A': (folder, paks)}, rows), {'A': set()})
        rows.append({'name': 'm', 'type': 'mseq', 'package': str(paks[0])})
        self.assertEqual(effect_names.needed({'A': (folder, paks)}, rows), {'A': {'p/event'}})


class Refusal(Case):
    def names(self, count, start=0):
        return {f'e{i}' for i in range(start, start + count)}

    def test_a_full_table_fits_and_1_more_does_not(self):
        self.assertEqual(effect_names.message({'A': self.names(ROOM - OWN)}, ROOM, ''), '')
        text = effect_names.message({'A': self.names(ROOM - OWN + 1), 'B': self.names(3)}, ROOM, 'Room Maker')
        for part in (f'room for {ROOM} ', f'about {ROOM + 1} ', f'A ({ROOM - OWN + 1}), B (3)', 'newest Room Maker plugin'):
            self.assertIn(part, text)
        self.assertNotIn('plugin', effect_names.message({'A': self.names(ROOM)}, ROOM, ''))

    def test_check_counts_exactly_only_when_everything_would_not_fit(self):
        folder, paks = self.mod('A', {'scripts/vscripts/s.nut': '\n'.join(f'F( $"{name}" )' for name in self.names(ROOM - OWN))})
        for held, room, counted in ((ROOM - OWN, 0, False), (ROOM, ROOM * 4, False), (ROOM, ROOM, True)):
            rows = [{'name': name, 'type': 'efct', 'package': str(paks[0])} for name in self.names(held)]
            with self.subTest(held=held, room=room), mock.patch.object(effect_names, 'limit', return_value=(room, '')), \
                    mock.patch.object(effect_names, 'needed', wraps=effect_names.needed) as needed:
                effect_names.check(self.home, {'A': (folder, paks)}, lambda _: rows)
                self.assertEqual(needed.called, counted)
        with mock.patch.object(effect_names, 'limit', return_value=(ROOM - 1, '')), self.assertRaisesRegex(ValueError, 'Turn off a mod'):
            effect_names.check(self.home, {'A': (folder, paks)}, lambda _: rows)

    def test_the_same_effect_in_2_mods_counts_once(self):
        same = self.names(ROOM - OWN)
        self.assertEqual(effect_names.message({'A': same, 'B': same}, ROOM, ''), '')
        self.assertTrue(effect_names.message({'A': same, 'B': self.names(ROOM - OWN, 9999)}, ROOM, ''))

    def test_the_plugin_counts_only_when_the_game_loads_a_file_with_the_larger_table(self):
        row = effect_registration.profile()['raised'][0]
        file = self.home / row['plugin']

        def limit(data, loads):
            file.write_bytes(data)
            layout = mock.Mock(loads=lambda _: loads, target=lambda _: file, file=lambda _: file)
            info = [{'label': 'Room Maker', 'files': [row['plugin']]}]
            with mock.patch.object(universal_replug, 'Layout', return_value=layout), \
                    mock.patch.object(universal_replug, 'bundled_plugins', return_value=(info, [])):
                return effect_names.limit(self.home)

        self.assertEqual(limit(row['text'].encode(), True), (row['names'], ''))
        self.assertEqual(limit(row['text'].encode(), False), (ROOM, 'Room Maker'))
        self.assertEqual(limit(b'an older build', True), (ROOM, 'Room Maker'))


if __name__ == '__main__':
    unittest.main()
