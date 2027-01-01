"""Pictures of the running game: the request to the plugin, its answers, and the contact sheet.
Usage: python tests/game_screenshots_tests.py"""

import contextlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from foundation.runtime_diagnostics import runtime_diagnostics as tool  # noqa: E402

PLUGIN = tool.ROOT / 'build' / tool.COMPONENTS['graphics'][2]


def png(path, width, height, color):
    """A picture in 1 color."""
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    rows = (b'\0' + bytes(color) * width) * height
    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def png_size(path):
    data = path.read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    return struct.unpack('>II', data[16:24])


def run(*args):
    """What the command prints on success."""
    text = io.StringIO()
    with contextlib.redirect_stdout(text), contextlib.redirect_stderr(io.StringIO()):
        parsed = tool.build_parser().parse_args([str(a) for a in args])
        parsed.handler(parsed)
    return json.loads(text.getvalue())


class Names(unittest.TestCase):
    def test_numbers_count_as_numbers(self):
        names = ['shot 10.png', 'shot 9.png', '2.png', 'Shot 1.png', '11.png']
        self.assertEqual(['2.png', '11.png', 'Shot 1.png', 'shot 9.png', 'shot 10.png'], sorted(names, key=tool.number_order))


class Screenshot(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory(prefix='rut-shots-')
        self.addCleanup(holder.cleanup)
        self.root = Path(holder.name)
        game = tool.GAMES['apex']
        _, plugins = self.layout(game)
        plugin = tool.installed_path(plugins, 'graphics')
        plugin.parent.mkdir(parents=True, exist_ok=True)
        plugin.write_bytes(b'')
        self.request = self.root / 'platform' / tool.COMPONENTS['graphics'][0] / 'screenshots.request'
        self.order = None

    def layout(self, game):
        """The folder of a game as far as the tool looks at it."""
        for name in (game['executable'] if isinstance(game.get('executable'), list) else [game.get('executable')]):
            if name:
                (self.root / name).write_bytes(b'')
        for folder in ('bin/x64_retail/plugins', 'bin/plugins'):
            (self.root / folder).mkdir(parents=True, exist_ok=True)
        return tool.game_layout('apex', self.root)

    def answer(self, error=''):
        """Stands in for the plugin: takes the request, saves the pictures, then the list of them."""
        def serve():
            limit = time.monotonic() + 10
            while (text := tool.read_finished(self.request)) is None:
                if time.monotonic() > limit:
                    return
                time.sleep(0.005)
            self.order = json.loads(text)
            self.request.unlink()
            out = Path(self.order['folder'])
            out.mkdir(parents=True, exist_ok=True)
            shots = [dict(file=f'{n:06}.png', ms=n * self.order['intervalMs']) for n in range(1, self.order['count'] + 1)]
            for shot in shots:
                png(out / shot['file'], 4, 4, (0, 0, 0))
            done = dict(error=error, sheet='contact-sheet.png' if self.order['sheet'] else '', shots=shots)
            part = out / 'screenshots.part'
            part.write_text(json.dumps(done), encoding='utf-8')
            part.replace(out / 'screenshots.json')

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        self.addCleanup(thread.join)

    def shoot(self, *args):
        return run('screenshot', '--game', 'apex', '--game-root', self.root, *args)

    def test_a_series_reaches_the_plugin_and_comes_back(self):
        self.answer()
        result = self.shoot('--count', 3, '--interval-ms', 0, '--sheet', '--output', self.root / 'out')
        self.assertEqual((3, 0, True), (self.order['count'], self.order['intervalMs'], self.order['sheet']))
        self.assertTrue(all(Path(p['file']).is_file() for p in result['pictures']))
        self.assertEqual(3, len(result['pictures']))
        self.assertEqual(self.root / 'out' / 'contact-sheet.png', Path(result['contactSheet']))

    def test_an_error_of_the_plugin_is_told(self):
        self.answer(error='The drive is full')
        with self.assertRaisesRegex(RuntimeError, 'The drive is full'):
            self.shoot()

    def test_a_game_that_does_not_answer_leaves_no_request(self):
        with self.assertRaisesRegex(RuntimeError, 'did not take the request'):
            self.shoot('--timeout', 1, '--interval-ms', 0)
        self.assertFalse(self.request.exists())

    def test_a_plugin_inside_a_pack_counts_as_installed(self):
        tool.installed_path(tool.game_layout('apex', self.root)[1], 'graphics').unlink()
        with self.assertRaisesRegex(ValueError, 'is not installed'):
            self.shoot()
        self.answer()
        with mock.patch.object(tool, 'carrying_pack', lambda root: lambda component: 'Pack.dll'):
            self.assertEqual(1, len(self.shoot('--output', self.root / 'out')['pictures']))

    def test_a_folder_with_files_is_refused(self):
        out = self.root / 'full'
        out.mkdir()
        (out / 'mine.txt').write_text('mine', encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'not empty'):
            self.shoot('--output', out)


@unittest.skipUnless(PLUGIN.is_file(), 'needs the graphics plugin')
class ContactSheet(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory(prefix='rut-sheet-')
        self.addCleanup(holder.cleanup)
        self.folder = Path(holder.name)

    def test_every_picture_is_on_the_page(self):
        for number in range(1, 6):
            png(self.folder / f'{number}.png', 64, 32, (40 * number, 0, 0))
        result = run('contact-sheet', self.folder, '--columns', 2, '--tile-width', 100)
        self.assertEqual(5, result['pictures'])
        width, height = png_size(Path(result['contactSheet']))
        self.assertGreaterEqual(width, 200)
        self.assertGreaterEqual(height, 3 * 50)
        # The page itself is not taken for a picture when it is made again.
        self.assertEqual(5, run('contact-sheet', self.folder)['pictures'])

    def test_a_damaged_picture_is_told(self):
        (self.folder / 'broken.png').write_bytes(b'not a picture')
        with self.assertRaisesRegex(RuntimeError, 'could not be worked on'):
            run('contact-sheet', self.folder)

    def test_an_empty_folder_is_told(self):
        with self.assertRaisesRegex(ValueError, 'no pictures'):
            run('contact-sheet', self.folder)


if __name__ == '__main__':
    unittest.main()
