"""Sounds keep the falloff their game gave them.

RUT_TEST_GAME (Season 3) and RUT_TEST_TF2 name installed games for the tests against real banks; both are only read.
"""

import mmap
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
sys.path += [str(ROOT / 'modules/ReAudition/audio_authoring'), str(ROOT / 'modules/RePort/porting')]
import miles_v40_occlusion as occlusion  # noqa: E402
import miles_v40_pack as pack  # noqa: E402

NONE = 0xFFFFFFFF
CURVES = pack.DISTANCE_CURVES


def knots(rows, boundary=0):
    """An expression over the distance: rows of (distance, dB, shape)."""
    ends = [row[1] for row in rows[1:]] + [rows[-1][1]]
    raw = struct.pack(f'<BBHI{len(rows)}f', len(rows), 0, 0xFFFF, NONE, *(row[0] for row in rows))
    return raw + b''.join(
        struct.pack('<4fBBH', y, end, 0, 0, shape, boundary, 0) for (_, y, shape), end in zip(rows, ends))


FALLOFF = knots([(0, 0, 0), (0.5, 0, 2), (0.5, 0, 0), (1000.5, -48, 0)], boundary=1)


def written(action):
    """{field: the bytes the writer gave a Play for it}."""
    play, expressions, used = bytearray(b'\xff' * 0x80), bytearray(), set()
    names = {}
    pack.apply_play_authoring(play, action, [], expressions, {}, used, lambda n: names.setdefault(n, len(names)), {}, 0)
    result = {}
    for field, at in CURVES.items():
        ref = pack.u32(play, at)
        if ref != NONE:
            result[field] = bytes(expressions[ref : ref + 8 + (24 * expressions[ref] or 8)])
    return result


def native(raw, controller=None):
    return dict(controller=controller, curve=raw.hex())


class Writer(unittest.TestCase):
    def test_a_curve_of_the_game_is_written_as_it_is(self):
        for action in (dict(spatial={}), {}):
            with self.subTest(action):
                action['native_curves'] = dict(distance_gain_db=native(FALLOFF), distance_spread=native(FALLOFF))
                self.assertEqual(written(action), dict(distance_gain_db=FALLOFF, distance_spread=FALLOFF))

    def test_an_authored_curve_wins(self):
        action = dict(spatial=dict(distance_gain_db=[[0, 0], [10, -9]]), native_curves=dict(distance_gain_db=native(FALLOFF)))
        self.assertEqual(struct.unpack_from('<2f', written(action)['distance_gain_db'], 8), (0, 10))

    def test_a_damaged_curve_is_refused(self):
        with self.assertRaises(ValueError):
            written(dict(spatial={}, native_curves=dict(distance_gain_db=native(FALLOFF[:-4]))))

    def test_events_without_falloff_are_named(self):
        play = dict(layers=['a'])
        spec = dict(events={
            'forgotten': dict(actions=[dict(play, spatial={})]),
            'flat_2d': dict(actions=[play]),
            'authored': dict(actions=[dict(play, spatial=dict(distance_gain_db=[[0, 0]]))]),
            'of_the_game': dict(actions=[dict(play, spatial={}, native_curves=dict(distance_gain_db=native(FALLOFF)))]),
            'stop': dict(actions=[dict(action='stop', target='authored')]),
        })
        self.assertEqual(pack.without_falloff(spec), ['forgotten'])


class MappedBank(unittest.TestCase):
    def test_names_are_read_from_a_mapped_file(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'a'
            path.write_bytes(b'..Occlusion\0..')
            with path.open('rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
                self.assertEqual(occlusion.text(data, 2), 'Occlusion')
                with self.assertRaises(ValueError):
                    occlusion.text(data, 12)


def folder(name):
    if name not in os.environ:
        raise unittest.SkipTest(f'{name} is not set')
    return Path(os.environ[name])


class StockImport(unittest.TestCase):
    def test_no_stock_play_loses_its_falloff(self):
        from reaudition_stock_catalog import load_stock_catalog
        from reaudition_stock_import import EventReader

        ship = folder('RUT_TEST_GAME') / 'audio/ship'
        bank, project = (ship / 'general.mbnk').read_bytes(), (ship / 'audio.mprj').read_bytes()
        reader = EventReader(load_stock_catalog(ship / 'audio.mprj', ship / 'general.mbnk'), bank, project)

        def shape(raw):
            n = raw[0]
            starts = [struct.unpack_from('<f', raw, 8 + 4 * n + 20 * i)[0] for i in range(n)]
            return starts[:1] if len(set(starts)) == 1 else (struct.unpack_from(f'<{n}f', raw, 8), starts)

        known, kept = set(), 0
        for label, play in occlusion.stock_plays(bank):
            refs = tuple(pack.u32(play, at) for at in CURVES.values())
            flat = bool(occlusion.u16(play, 4 * occlusion.u16(play, 0x6E) + 2) & 0x4000)
            if (refs, flat) in known:
                continue
            known.add((refs, flat))
            row = {}
            reader.routes(play, row, [])
            result = written(row)
            for field, ref in zip(CURVES, refs):
                if ref == NONE:
                    continue
                raw = occlusion.expression(bank, ref)[1]
                if field in row.get('native_curves', {}):
                    kept += 1
                    self.assertEqual(result[field], raw, label)
                elif raw[0] and (not flat or field in result):
                    self.assertEqual(shape(result[field]), shape(raw), label)
                elif raw[0]:
                    self.assertEqual((field, shape(raw)), ('distance_gain_db', [0.0]), label)
        self.assertGreater(kept, 0)


class TitanfallImport(unittest.TestCase):
    def test_ported_events_fade_like_the_originals(self):
        from miles_v13_import import LegacyBank, export_map_events, unsupported

        ship, source = folder('RUT_TEST_GAME') / 'audio/ship', folder('RUT_TEST_TF2') / 'r2/sound/general.mbnk'
        bank, names, layouts = LegacyBank(source), [], set()
        for name in sorted(bank.events):
            event = bank.event(name)
            plays = [a for a in event['actions'] if 'selector' in a]
            layout = tuple(tuple((r['kind'], r['flags']) for r in a['routes']) for a in plays)
            if layout in layouts or not plays or len(plays) != len(event['actions']) or unsupported(bank, event):
                continue
            if any(a['expressions'].get('0x28') for a in plays):
                layouts.add(layout)
                names.append(name)
            if len(names) == 8:
                break
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / 'out'
            export_map_events(source, names, ship, 'falloff_test', out)
            made = next(out.rglob('falloff_test.mbnk')).read_bytes()
        got = {}
        for label, play in occlusion.stock_plays(made):
            ref = pack.u32(play, 0x20)
            got.setdefault(label.casefold(), []).append(None if ref == NONE else occlusion.expression(made, ref)[1][8:])
        for name in names:
            curves = [a['expressions'].get('0x28') for a in bank.event(name)['actions'] if 'selector' in a]
            self.assertEqual(got[name.casefold()], [c and bytes.fromhex(c['bytes'])[8:] for c in curves], name)


if __name__ == '__main__':
    unittest.main()
