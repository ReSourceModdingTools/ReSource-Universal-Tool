"""Sounds of Titanfall 2 keep their bus, volume, voice class and fade in Season 3.

RUT_TEST_GAME (Season 3) and RUT_TEST_TF2 name installed games for the test against real banks; both are only read.
"""

import math
import os
import struct
import subprocess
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


class Programs(unittest.TestCase):
    def test_every_sound_program_finds_its_modules(self):
        """Started by its file, from any folder, with the Python that ReAudition brings along."""
        folder = ROOT / 'modules/ReAudition/audio_authoring'
        for path in sorted(folder.glob('*.py')):
            if '__main__' in path.read_text(encoding='utf-8'):
                with self.subTest(path.name):
                    done = subprocess.run([str(folder / 'runtime/python.exe'), '-B', str(path), '--help'], cwd=tempfile.gettempdir(),
                                          stdin=subprocess.DEVNULL, capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
                    self.assertNotIn('ModuleNotFoundError', done.stderr)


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


def decibels(gain):
    return 20 * math.log10(gain) if gain > 0 else mix.SILENCE


def compiled(row, axes=None):
    """(Play, its expressions) of a v13 Play whose routes and voice class have their targets."""
    from miles_v13_import import compile_play

    names, expressions = {}, bytearray()
    play, _ = compile_play(row, lambda name: names.setdefault(name, len(names)), expressions, 0, set(), bytearray(), axes or {})
    return play, expressions


def knots_of(raw):
    """(all but the controller and the levels, the levels) of an expression."""
    count, raw = raw[0], bytearray(raw)
    raw[4:8] = b'\0' * 4
    places = [8 + 4 * count + 20 * k + 4 * end for k in range(count) for end in (0, 1)] or [8, 12]
    levels = [f32(raw, at) for at in places]
    for at in places:
        raw[at : at + 4] = b'\0' * 4
    return bytes(raw), levels


def added_level(play, expressions):
    """The dB that the layer of a v40 Play adds to its volume; a curve or a range counts with its farthest value from 0."""
    layer = 4 * u16(play, 0x74)
    if u16(play, layer + 4) & 1:
        ref = u32(play, layer + 8)
        return max(knots_of(expressions[ref : ref + 8 + (24 * expressions[ref] or 8)])[1], key=abs)
    return f32(play, layer + 8)


def heard(old, play, expressions, buses, axes):
    """{'level': [dB too loud, per route], 'falloff': same?, 'bus': same?} of a converted Play against its v13 one."""
    from miles_v40_occlusion import partial_occlusion

    def curve(ref):
        return expressions[ref : ref + 8 + (24 * expressions[ref] or 8)]

    def original(value):
        return partial_occlusion(bytes.fromhex(value['bytes']), axes.get((value['controller'] or '').casefold()))

    def apart(a, b):
        a, b = knots_of(a), knots_of(b)
        return max((x - y for x, y in zip(a[1], b[1])), key=abs) if a[0] == b[0] else math.inf

    prefix, curves = bytes.fromhex(old['prefix']), old['expressions']
    level = added_level(play, expressions) + decibels(f32(play, 0x10)) - decibels(f32(prefix, 0x18))
    if u32(play, 0x7C) & 1:
        level += apart(curve(u32(play, 0x3C)), original(curves['0x5c']))
    else:
        level += f32(play, 0x3C) - f32(prefix, 0x5C)
    levels, places, at = [], True, 4 * u16(play, 0x6E)
    for route in old['routes']:
        flags, target = u16(play, at + 2), u32(play, at + 4)
        own = buses.names[route['bus']]
        dry = buses.source.reverb(own) or buses.target.reverb(target)
        ways = 0.0 if dry else buses.target.level(target) - buses.source.level(own)
        if flags & 0x8000:
            ways += apart(curve(u32(play, at + 8)), original(route['expression']))
        elif route['gain'] or f32(play, at + 8):
            ways += decibels(f32(play, at + 8)) - decibels(route['gain'])
        else:  # shut in both, on every bus
            ways = -level
        levels.append(level + ways)
        places &= buses.place(route['bus']) in (None, target)
        at += 16 + 8 * (flags & 0xFFF)
    falloff = True
    for source, to in (('0x24', 0x1C), ('0x28', 0x20), ('0x2c', 0x24), ('0x30', 0x28)):
        ref, value = u32(play, to), curves.get(source)
        falloff &= ref == NONE if value is None else ref != NONE and curve(ref)[:4] + curve(ref)[8:] == original(value)[:4] + original(value)[8:]
    return dict(level=levels, falloff=falloff, bus=places)


def whole_bank(source, buses, axes):
    """(event, v13 Play, v40 Play, its expressions) of every Play that the writer can carry."""
    from miles_v13_import import unsupported

    for name in sorted(source.events):
        event = source.event(name)
        if unsupported(source, event):
            continue
        plays = [a for a in event['actions'] if 'routes' in a]
        for i, row in enumerate(plays):
            row['targetVoiceClass'] = buses.voice(row['routes'][0]['bus'], mix.fades_out(row), name, i, len(plays)) or 0
            for route in row['routes']:
                target = buses.place(route['bus'])
                route['targetBus'] = 0 if target is None else target
                route['lift'] = buses.lift(route['bus'], route['targetBus'])
            yield name, row, *compiled(row, axes)


class LayerVolume(unittest.TestCase):
    """v13 0x50 is the LFE level of a sample. As the volume of a Season 3 layer it made sounds up to 24 dB louder or mute."""

    def play(self, level=0.0, spread=0.0, curve=None):
        prefix = bytearray(0x8C)
        struct.pack_into('<3f', prefix, 0x18, 1, 1, 1)
        struct.pack_into('<f', prefix, 0x14, spread)
        struct.pack_into('<f', prefix, 0x50, level)
        struct.pack_into('<f', prefix, 0x5C, -6)
        struct.pack_into('<I', prefix, 0x74, NONE)
        struct.pack_into('<I', prefix, 0x88, 2 if curve else 0)
        return dict(prefix=prefix.hex(), selector=dict(kind='source', name='a', weight=100), filters=[], targetVoiceClass=1,
                    expressions={'0x50': dict(controller='Speed', bytes=curve.hex())} if curve else {},
                    routes=[dict(kind=2, flags=0, bus='x', pairs=[], targetBus=1, gain=1.0)])

    def test_an_lfe_level_is_no_volume(self):
        ranged = struct.pack('<BBHIff', 0, 0, 1, NONE, -3, 9)
        for case in (dict(level=24.0), dict(level=-96.0), dict(spread=2.5), dict(level=5.0, curve=ranged)):
            with self.subTest(case):
                play, expressions = compiled(self.play(**case))
                self.assertEqual(added_level(play, expressions), 0)
                self.assertEqual(f32(play, 0x3C), -6)
                self.assertEqual(bytes(expressions), b'')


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

    def games(self):
        from miles_v13_import import LegacyBank
        from miles_v40_occlusion import occlusion_axes

        ship, bank = Path(GAME) / 'audio/ship', Path(TF2) / 'r2/sound/general.mbnk'
        buses = mix.bus_map(bank, ship / 'general.mbnk', ship / 'audio.mprj')
        return LegacyBank(bank), buses, occlusion_axes((ship / 'audio.mprj').read_bytes()), (ship / 'general.mbnk').read_bytes()

    def test_every_sound_is_as_loud_as_its_original(self):
        source, buses, axes, _ = self.games()
        wrong, count = {}, 0
        for name, old, play, expressions in whole_bank(source, buses, axes):
            got, count = heard(old, play, expressions, buses, axes), count + 1
            if not got['falloff'] or not got['bus'] or any(abs(level) > 0.01 for level in got['level']):
                wrong.setdefault(name, got)
        self.assertTrue(count)
        self.assertEqual(wrong, {})

    def test_every_field_is_the_one_respawn_moved_it_to(self):
        """What the writer puts into a Play of an event that both games have is what Respawn's own bank has there."""
        from bank_states import event_records, records
        from miles_v40_occlusion import text

        source, buses, axes, bank = self.games()
        own = {text(bank, u32(bank, 0x80) + ref).casefold(): [raw[at : at + size] for at, kind, size in records(raw) if not kind]
               for ref, raw in event_records(bank)}
        ours = {}
        for name, _, play, _ in whole_bank(source, buses, axes):
            if name.casefold() in own:
                ours.setdefault(name.casefold(), []).append(play)
        fields = {}
        for name, plays in ours.items():
            if len(plays) != len(own[name]):
                continue
            for new, stock in zip(plays, own[name]):
                parts = [(0, 0x60), *((4 * u16(new, at), size) for at, size in ((0x72, 0x7C), (0x74, 0x10)))]
                others = [0, *(4 * u16(stock, at) for at in (0x72, 0x74))]
                for part, ((start, size), other) in enumerate(zip(parts, others)):
                    for at in range(8, size, 4):
                        if new[start + at : start + at + 4] not in (b'\0' * 4, b'\xff' * 4):
                            there = stock[other + at : other + at + 4] not in (b'\0' * 4, b'\xff' * 4)
                            fields.setdefault((part, hex(at)), []).append(there)
        self.assertTrue(fields)
        self.assertEqual({field: len(seen) for field, seen in fields.items() if not any(seen)}, {})

    def test_the_volume_of_an_authored_layer_is_a_volume(self):
        from reaudition_tf2_compile import compile_bank
        from miles_v13_import import LegacyBank, sources_of

        bank = Path(TF2) / 'r2/sound/general.mbnk'
        project = next(p for p in bank.parent.glob('*.mprj'))
        source = LegacyBank(bank)
        used = next(a for a in source.event(min(source.events))['actions'] if 'routes' in a)
        name, target = next(sources_of(used['selector']))['name'], used['routes'][0]['bus']
        action = dict(bus=target, gain_db=-2, layers=[dict(source=name, gain_db=-6)])
        spec = dict(sources={name: ''}, events={'rut_authored': dict(actions=[action])})
        with tempfile.TemporaryDirectory(dir=rut_paths.WORKSPACE) as folder:
            (made := Path(folder) / 'general.mbnk').write_bytes(compile_bank(project, bank, spec, Path(folder))[0])
            row = LegacyBank(made).event('rut_authored')['actions'][0]
        prefix = bytes.fromhex(row['prefix'])
        self.assertEqual(f32(prefix, 0x50), 0)
        self.assertAlmostEqual(f32(prefix, 0x5C) + decibels(f32(prefix, 0x18)), -8, places=4)

if __name__ == '__main__':
    unittest.main()
