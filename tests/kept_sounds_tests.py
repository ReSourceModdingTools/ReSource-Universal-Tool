"""What was worked out about sounds is used again for the same files and code, and only for those."""

from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('foundation/scripts', 'modules/RePort/porting', 'modules/ReAudition/audio_authoring', 'modules/ReBuild/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import rut_paths  # noqa: E402

import kept_sounds  # noqa: E402
import miles_same_sound  # noqa: E402
import port_sounds  # noqa: E402
import reaudition_stock_import  # noqa: E402
import sound_names  # noqa: E402

HERE = [(__file__, 'Kept')]


class Workspace(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name)
        patch = mock.patch.object(rut_paths, 'WORKSPACE', self.top / 'workspace')
        patch.start()
        self.addCleanup(patch.stop)


class Kept(Workspace):
    def test_the_same_is_made_once_and_anything_else_again(self):
        made = mock.Mock(side_effect=lambda: {('a', 1): [b'x', {2, 3}]})
        first = kept_sounds.kept('sound-test', HERE, ['a'], made)
        self.assertEqual(kept_sounds.kept('sound-test', HERE, ['a'], made), first)
        self.assertEqual(made.call_count, 1)
        kept_sounds.kept('sound-test', HERE, ['b'], made)
        with mock.patch.object(kept_sounds, '_version', lambda roots: 'other code'):
            kept_sounds.kept('sound-test', HERE, ['a'], made)
        self.assertEqual(made.call_count, 3)

    def test_an_error_is_not_kept(self):
        with self.assertRaises(OSError):
            kept_sounds.kept('sound-test', HERE, [], mock.Mock(side_effect=OSError))
        self.assertEqual(kept_sounds.kept('sound-test', HERE, [], lambda: 1), 1)

    def test_a_changed_script_is_read_again(self):
        scripts = self.top / 'scripts'
        for folder, sound in (('a', 'one'), ('b', 'two')):
            (scripts / folder).mkdir(parents=True)
            (scripts / folder / f'{folder}.nut').write_text(f'Play( "{sound}" )\n', encoding='ascii')

        def read():
            texts = sound_names.Texts()
            sound_names._loose_texts(texts, scripts)
            whole = sound_names.Texts([scripts])
            self.assertEqual(vars(texts), vars(whole))
            return str(vars(texts))

        self.assertEqual(read(), read())
        (scripts / 'b/b.nut').write_text('Play( "six" )\n', encoding='ascii')
        said = read()
        self.assertIn('six', said)
        self.assertNotIn('two', said)

    def test_a_comparison_that_missed_a_file_is_not_kept(self):
        class Same:
            def __init__(self, *_):
                self.rows, self.failed = {'a': None}, failed

            def basis(self):
                return []

            def why(self, name):
                asked.append(name)
                return 'other recordings'

        asked = []
        with mock.patch.object(miles_same_sound, 'SameSounds', Same):
            for failed in (True, False, False):
                _, differs = port_sounds.compare(None, {'a', 'b'}, {'a': 'A', 'b': 'B'}, None, [], None)
                self.assertEqual(differs, {'a': 'other recordings', 'b': 'bank not readable'})
        self.assertEqual(asked, ['A', 'A'])

    def test_a_package_is_put_together_from_the_installed_recordings(self):
        ship = self.top / 'game/audio/ship'
        ship.mkdir(parents=True)
        bank = self.top / 'source.mbnk'
        for path in (bank, ship / 'general.mbnk', ship / 'audio.mprj'):
            path.write_bytes(b'1')
        made = []

        def export(bank, names, ship, name, out, **_):
            made.append(names)
            (out / 'audio/ship').mkdir(parents=True)
            (out / 'audio/ship/new_stream.mstr').write_bytes(b'recordings')
            (out / 'audio/ship/new.mbnk').write_bytes(b'events')

        def ask(names=('a',)):
            out = self.top / f'out{len(list(self.top.iterdir()))}'
            port_sounds._export(out, bank, list(names), ship, 'new')
            return {p.name: p.read_bytes() for p in out.rglob('*') if p.is_file()}

        with (
            mock.patch('miles_v13_import.export_map_events', export),
            mock.patch('bank_states.ranges', lambda ship: {}),
            mock.patch('reaudition_legacy_export.open_sources', lambda bank: [types.SimpleNamespace(patches=())]),
        ):
            first = ask()
            self.assertEqual((ask(), len(made)), (first, 2))  # not installed
            (ship / 'new_stream.mstr').write_bytes(b'recordings')
            self.assertEqual((ask(), len(made)), (first, 2))
            (ship / 'new_stream.mstr').write_bytes(b'recordingz')
            self.assertEqual((ask(), len(made)), (first, 3))
            ask(['b'])
            self.assertEqual(len(made), 4)
            (ship / 'new_stream.mstr').write_bytes(b'recordings')
            (ship / 'general.mbnk').write_bytes(b'22')
            self.assertEqual((ask(), len(made)), (first, 5))


class Aliases(unittest.TestCase):
    def test_a_kept_set_of_names_gives_the_same_aliases(self):
        names = ['Boom', 'boom', '1x', 'a b', 'A_B', 'boom_2']
        plain, known = {}, reaudition_stock_import.Aliases()
        for name in names:
            for table in (plain, known):
                table[reaudition_stock_import.safe_alias(name, table)] = name
        self.assertEqual(plain, dict(known))


class Recordings(Workspace):
    def test_a_pair_is_decoded_once(self):
        """2 recordings are decoded once, for other events and a later run too; a failure is not kept."""
        from concurrent.futures import ThreadPoolExecutor

        asked = mock.Mock(return_value=False)

        def sounds():
            same = object.__new__(miles_same_sound.SameSounds)
            same.opening, same.pairs, same.alike = miles_same_sound.Lock(), {}, asked
            return same

        pair = (b'a', '.wav', self.top), (b'b', '.wav', self.top)
        same = sounds()
        with ThreadPoolExecutor(8) as pool:
            self.assertEqual([False] * 8, list(pool.map(lambda _: same._heard(*pair), range(8))))
        self.assertIs(False, sounds()._heard(*pair))
        self.assertEqual(1, asked.call_count)
        asked.side_effect = ValueError
        for _ in range(2):
            with self.assertRaises(ValueError):
                same._heard(pair[1], pair[0])
        self.assertEqual(3, asked.call_count)

    def test_another_rate_is_compared_at_the_same_times(self):
        from array import array
        import math

        def tone(rate, pitch, frames):
            return 1, rate, array('h', (round(9000 * math.sin(i * pitch / rate)) for i in range(frames))).tobytes()

        for rate, other in ((47997, 48000), (48000, 47997), (22050, 44100), (44100, 22050)):
            a = tone(rate, 2000, rate)
            self.assertTrue(miles_same_sound.same_audio(a, tone(other, 2000, other)))
            self.assertFalse(miles_same_sound.same_audio(a, tone(other, 2600, other)))
            self.assertFalse(miles_same_sound.same_audio(a, tone(other, 2000, other // 2)))


if __name__ == '__main__':
    unittest.main()
