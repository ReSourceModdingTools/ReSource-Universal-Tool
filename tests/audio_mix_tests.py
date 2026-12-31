"""Sounds of Titanfall 2 keep their bus, volume, voice class and fade in Season 3.

RUT_TEST_GAME (Season 3) and RUT_TEST_TF2 name installed games for the test against real banks; both are only read.
"""

import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path += [str(ROOT / 'modules/ReAudition/audio_authoring')]
import miles_v13_mix as mix  # noqa: E402
from miles_records import f32, u16, u32  # noqa: E402

NONE = 0xFFFFFFFF
GAME, TF2 = os.environ.get('RUT_TEST_GAME'), os.environ.get('RUT_TEST_TF2')


def bus(index, parent, gain=0.0, name=None, effects=(), outputs=()):
    return dict(index=index, parent=parent, name=name, route_gain_db=gain, submix_gain_db=0.0,
                effects=[dict(processor=e) for e in effects], additional_outputs=[dict(bus=b, gain_db=g) for b, g in outputs])


LEGACY = [bus(0, 0, name='Master'), bus(1, 0, 4, 'guns'), bus(2, 1, 8, 'rifle'), bus(3, 1, 0, 'pistol'),
          bus(4, 0, 2, 'room', ['Reverb']), bus(5, 4, 3, 'room send'), bus(6, 0, 0, 'lonely')]
TARGET = [bus(0, 0), bus(1, 0, -2), bus(2, 1, 3), bus(3, 0, 9, effects=['Reverb']), bus(4, 3), bus(5, 0, -96, outputs=[(1, 1)])]
PAIRS = [(['rifle', 'room send'], [2, 4], 26, False)] * 3 + [(['rifle'], [1], 25, False), (['rifle'], [], 4, True)]
EVENTS = {'rifle_loop': [4, 4], 'rifle_shot': [26, 7, 26]}


class SharedReader(unittest.TestCase):
    def test_threads_that_ask_at_the_same_time_get_1_name_for_each_event(self):
        import reaudition_stock_import as stock
        from concurrent.futures import ThreadPoolExecutor
        from threading import RLock
        from types import SimpleNamespace

        reader = stock.EventReader.__new__(stock.EventReader)
        names = [f'a.{i // 2}' if i % 2 else f'a_{i // 2}' for i in range(1200)]
        reader.catalog = SimpleNamespace(events=names)
        reader.aliases, reader.event_names, reader.naming = {}, {}, RLock()
        old, _ = sys.getswitchinterval(), sys.setswitchinterval(1e-6)
        try:
            with ThreadPoolExecutor(16) as pool:
                found = list(pool.map(reader.event_alias, [i for i in range(len(names)) for _ in range(3)]))
        finally:
            sys.setswitchinterval(old)
        self.assertEqual(len(set(found)), len(names))
        self.assertEqual({reader.event_names[alias] for alias in found}, set(names))


class Buses(unittest.TestCase):
    def setUp(self):
        self.map = mix.BusMap(LEGACY, TARGET, PAIRS, EVENTS)

    def test_the_events_both_games_have_decide(self):
        self.assertEqual((self.map.place('rifle'), self.map.voice('rifle', False)), (2, 26))
        self.assertEqual(self.map.place('room send'), 4)

    def test_a_bus_without_an_event_goes_where_its_relatives_went(self):
        self.assertEqual(self.map.place('guns'), 1)
        self.assertEqual((self.map.place('pistol'), self.map.voice('pistol', False)), (1, 26))

    def test_a_sound_has_the_voice_class_of_its_own_event(self):
        self.assertEqual(self.map.voice('rifle', False, 'Rifle_Loop', 4, 5), 4)  # other layers in Season 3
        self.assertEqual(self.map.voice('rifle', False, 'rifle_shot', 1, 3), 7)

    def test_a_loop_only_titanfall_2_has_is_not_in_the_class_of_the_shots(self):
        self.assertEqual(self.map.voice('rifle', True, 'new_loop'), 4)
        self.assertEqual(self.map.voice('rifle', False, 'new_shot'), 26)
        self.assertEqual(self.map.voice('pistol', True, 'new_loop'), 4)

    def test_the_volume_the_buses_differ_by_is_given_back(self):
        self.assertEqual(self.map.lift('rifle', 2), 12 - 1)
        self.assertEqual(self.map.lift('pistol', 1), 4 - -2)
        self.assertEqual(self.map.lift('lonely', 5), 0 - (1 - 2))  # shut upwards, heard through its other output

    def test_a_send_to_a_reverb_keeps_its_volume(self):
        self.assertEqual(self.map.lift('room send', 4), 0)
        self.assertEqual(self.map.lift('rifle', 4), 0)


class VoiceClass(unittest.TestCase):
    def test_a_choice_of_classes_survives_a_copy(self):
        play = bytearray(0x100)
        struct.pack_into('<BBH', play, 0, 0, 0, len(play) // 4)
        choice = bytes([26, 25]), ('Enmity', b'curve')
        mix.write_voice_class(play, choice, lambda curve: 0x8B08 if curve == choice[1] else None)
        self.assertEqual(4 * u16(play, 2), len(play))
        self.assertTrue(u32(play, 0x7C) & mix.VOICE_SWITCH)
        self.assertEqual((u32(play, 0x4C), play[0x35]), (0x8B08, 2))
        self.assertEqual(bytes(play[4 * u16(play, 0x78) :][:2]), choice[0])
        mix.write_voice_class(play, 7, None)
        self.assertEqual((mix.voice_class(play, b''), play[0x35]), (7, 0))

    def test_an_event_of_the_game_keeps_its_choice_in_the_editor(self):
        import miles_v40_pack as pack
        import reaudition_stock_import as stock

        raw = struct.pack('<BBHI2f', 0, 0, 1, NONE, 0, 1)
        action = dict(native_voice_choice=dict(classes=[26, 25], controller='Enmity', curve=raw.hex()))
        play, expressions, used, names = bytearray(b'\xff' * 0x80), bytearray(), set(), []
        pack.apply_play_authoring(play, action, [], expressions, {}, used, lambda n: names.append(n) or 0, {}, 0)
        ref = u32(play, 0x4C)
        self.assertEqual((play[4 * u16(play, 0x78) :][:2], names, used), (bytes([26, 25]), ['Enmity'], {'Enmity'}))
        self.assertEqual(expressions[ref + 8 : ref + 16], raw[8:])
        self.assertIs(stock.voice_class, mix.voice_class)

    def test_season_3_has_no_route_of_kind_0(self):
        self.assertEqual(mix.route_layout(0, 0, []), (2, 0x2000))
        self.assertEqual(mix.route_layout(2, 0x4000, [1]), (2, 0x4000))
        self.assertEqual(mix.route_layout(1, 0, []), (1, 0))


def plain(voice):
    """A voice class without where its bank keeps the name of the controller (+4 of an expression)."""
    if isinstance(voice, tuple):
        choices, (controller, raw) = voice
        return choices, controller, raw[:4] + raw[8:]
    return voice


@unittest.skipUnless(GAME and TF2, 'RUT_TEST_GAME and RUT_TEST_TF2 name the games')
class RealBanks(unittest.TestCase):
    def test_converted_events_match_the_originals(self):
        import shared_bank
        from bank_states import event_records, records
        from miles_v13_import import LegacyBank, export_map_events, unsupported
        from miles_v40_occlusion import text
        from reaudition_stock_catalog import read_project

        ship, bank = Path(GAME) / 'audio/ship', Path(TF2) / 'r2/sound/general.mbnk'
        source = LegacyBank(bank)
        fades = [n for n in source.events if any('prefix' in a and f32(bytes.fromhex(a['prefix']), 0x70) for a in source.event(n)['actions'])
                 and not unsupported(source, source.event(n))]
        names, (_, languages, _) = sorted(fades)[::8], read_project(ship / 'audio.mprj')
        self.assertTrue(names)
        general = (ship / 'general.mbnk').read_bytes()
        own = {text(general, u32(general, 0x80) + ref).casefold(): [plain(mix.voice_class(raw[at : at + size], general)) for at, kind, size
               in records(raw) if not kind] for ref, raw in event_records(general)}
        with tempfile.TemporaryDirectory(dir=rut_paths.WORKSPACE) as folder:
            made = export_map_events(bank, names, ship, 'rut_mix_test', Path(folder) / 'mod')
            buses = u32((Path(folder) / 'mod/audio/ship/audio.mprj').read_bytes(), 0xE8)  # with those the export added
            _, slot, bank_hash = shared_bank.with_row(ship / 'audio.mprj', 'rut_mix_merged')
            (merged := Path(folder) / 'merged').mkdir()
            shared_bank.merge([Path(folder) / 'mod/audio/ship/rut_mix_test.mbnk'], 'rut_mix_merged', slot, bank_hash, languages, merged)
            data = (merged / 'rut_mix_merged.mbnk').read_bytes()
        rows = {text(data, u32(data, 0x80) + ref).casefold(): raw for ref, raw in event_records(data)}
        self.assertEqual(rows.keys(), {n.casefold() for n in made['events']})
        for name in names:
            before = [bytes.fromhex(a['prefix']) for a in source.event(name)['actions'] if 'prefix' in a]
            after = [rows[name.casefold()][at : at + size] for at, kind, size in records(rows[name.casefold()]) if not kind]
            self.assertEqual(len(before), len(after), name)
            for old, new in zip(before, after):
                group, voice = 4 * u16(new, 0x72), mix.voice_class(new, data)
                self.assertEqual(old[0x70:0x74], new[group + 0x78 : group + 0x7C], name)
                if stock := own.get(name.casefold()):
                    self.assertIn(plain(voice), stock, name)
                for one in voice[0] if isinstance(voice, tuple) else [voice]:
                    self.assertLess(one, 0x100, name)
                for kind, _, target in mix.routes_of(new):
                    self.assertTrue(kind and target < buses, name)


if __name__ == '__main__':
    unittest.main()
