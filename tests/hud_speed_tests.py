"""The conversion of interface widgets reads and searches once what all widgets share. Counts only, no seconds."""

import json
import os
import sys
import tempfile
import threading
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path[:0] = [str(rut_paths.ROOT / p) for p in ('modules/ReInterface/rui', 'formats/resource_kv')]
import native_analysis  # noqa: E402
import rui_argument_hash  # noqa: E402
import rui_preview_bindings  # noqa: E402
import rui_universal_port  # noqa: E402
import vpk_reader  # noqa: E402


def first_places(entries, size):
    """The search as it is defined: the first addend, then the first multiplier, that gives every argument its own place."""
    for addend in range(256):
        for multiplier in range(1, 256):
            places = {}
            for name, row in entries:
                hashed = rui_argument_hash.argument_hash(name, row[1], multiplier, addend, False)
                if hashed & (size - 1) in places:
                    break
                places[hashed & (size - 1)] = (*row[:4], (hashed >> 4) & 65535)
            else:
                return multiplier, addend, places
    return None


class ArgumentPlaces(unittest.TestCase):
    def test_same_first_hit(self):
        found = []
        for count, size in ((1, 1), (3, 4), (7, 8), (9, 16), (14, 32), (30, 64), (12, 8)):
            entries = [(f'arg{"x" * (n % 5)}{n * 7919 % 101}_{n}', (n, n % 3, n * 4, 1)) for n in range(count)]
            expected = first_places(entries, size)
            self.assertEqual(rui_argument_hash._free_places(entries, size), expected)
            found.append(expected is not None)
        self.assertIn(True, found)
        self.assertIn(False, found)  # more arguments than places: the caller takes a larger table


class SharedProgram(unittest.TestCase):
    def test_read_once(self):
        """All widgets of a package have their callbacks in 1 program, and a changed program is read again."""
        with mock.patch.object(native_analysis, 'Image') as image:
            rui_preview_bindings._program.cache_clear()
            self.addCleanup(rui_preview_bindings._program.cache_clear)
            for _ in range(5):
                rui_preview_bindings._program(Path('ui.dll'), (10, 1))
            self.assertEqual(image.call_count, 1)
            self.assertEqual(image.return_value.inventory.call_count, 1)
            rui_preview_bindings._program(Path('ui.dll'), (10, 2))
            self.assertEqual(image.call_count, 2)


class WidgetJobs(unittest.TestCase):
    def test_each_kind_goes_to_the_runner(self):
        """Widgets never follow one another on 1 core: 1 list of jobs for the whole batch, in the order that was asked."""
        given = []

        def jobs(function, items):
            given.append((function.__name__, len(items)))
            return [row[1].name for row in items]

        def extract(package, name, catalog, index):
            return {}, {'name': name}

        with mock.patch.object(rui_universal_port, 'python_jobs', jobs), mock.patch.object(
            rui_universal_port, 'open_native_package'
        ) as opened, mock.patch.object(
            rui_universal_port, 'extract_native', extract
        ), mock.patch.object(rui_universal_port, 'native_catalog') as catalog, mock.patch.object(rui_universal_port, 'native_index') as index:
            opened.return_value.__enter__.return_value = mock.Mock(data=b''), 0
            rows = list(rui_universal_port.retail_projects(Path('ui.rpak'), ['b', 'a', 'c'], Path('out'), Path('host')))
        self.assertEqual(rows, [('b', 'b'), ('a', 'a'), ('c', 'c')])
        self.assertEqual(given, [('_retail_project', 3)])
        self.assertEqual((opened.call_count, catalog.call_count, index.call_count), (1, 1, 1))

    def test_atlases_side_by_side(self):
        both = threading.Barrier(2, timeout=30)

        def run(command, **_options):
            both.wait()  # passes only when 2 programs run at once
            job = json.loads(Path(command[-1]).read_text())
            (Path(job['outputDir']) / (job['name'] + '.rpak')).write_bytes(b'x')
            return mock.Mock(returncode=0, stdout='', stderr='')

        with tempfile.TemporaryDirectory(dir=rut_paths.ROOT / 'tests') as folder:
            output = Path(folder)
            (output / 'paks/Win64').mkdir(parents=True)
            rows = []
            for n in range(2):
                (output / f'{n}.dds').write_bytes(bytes(148))
                rows.append(output / f'{n}.json')
                sheet = dict(atlas=f'{n}.x', images=[dict(path=f'image{n}')])
                rows[n].write_text(json.dumps(dict(assetsDir=str(output), files=[sheet])))
            with mock.patch.object(rui_universal_port, 'consolidate_atlas_recipes', lambda *_: dict(manifests=rows)), mock.patch.object(
                rui_universal_port.subprocess, 'run', run
            ):
                self.assertEqual(rui_universal_port.pack_atlases([], output, 'hud'), ['hud_images_0.rpak', 'hud_images_1.rpak'])


class JoinedTexts(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp(dir=rut_paths.ROOT / 'tests'))
        self.addCleanup(vpk_reader.rut_scratch.remove, self.folder)
        self.runs, self.files = 0, 0

    def host(self, args):
        """The export of the host for the small packages of this test, whose 'compressed' chunks are zlib ones."""
        self.runs += 1
        package, out = Path(args[1]), Path(args[4])
        data = package.read_bytes()
        entries, embedded = vpk_reader.package_entries(package, lambda _folder, _suffix: True)
        for entry in entries:
            whole = entry['preload']
            try:
                for _, offset, stored, size in entry['chunks']:
                    part = data[embedded + offset : embedded + offset + stored]
                    whole += part if stored == size else zlib.decompress(part)
            except zlib.error:
                raise ValueError('damaged') from None
            if zlib.crc32(whole) != entry['crc']:
                raise ValueError('damaged')
            target = out / entry['name']
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(whole)
            self.files += 1

    def entries(self):
        rows = {}
        for n in range(200):
            head, parts = b'' if n % 3 else b'head%d' % n, [(b'%d ' % n) * (40 + n), (b'z%d ' % n) * 60][: 1 + n % 2]
            stored = [zlib.compress(part) for part in parts]
            rows[n] = dict(crc=zlib.crc32(head + b''.join(parts)), preload=head, stored=stored,
                           chunks=[(0, 0, len(a), len(b)) for a, b in zip(stored, parts)])  # fmt: skip
            rows[n]['text'] = head + b''.join(parts)
        return rows

    def test_one_file(self):
        rows = self.entries()
        with mock.patch.object(vpk_reader, 'run_host', self.host):
            decoded, error = vpk_reader.decode_entries(rows, self.folder)
        self.assertIsNone(error)
        self.assertEqual(decoded, {n: row['text'] for n, row in rows.items()})
        self.assertEqual((self.runs, self.files), (1, 1))

    def test_damaged_one_costs_only_itself(self):
        rows = self.entries()
        rows[199]['stored'][0] = b'\0' + rows[199]['stored'][0][1:]
        with mock.patch.object(vpk_reader, 'run_host', self.host):
            decoded, error = vpk_reader.decode_entries(rows, self.folder)
        self.assertEqual(error, 'damaged')
        self.assertEqual(decoded, {n: row['text'] for n, row in rows.items() if n != 199})

    def test_joined_crc(self):
        for a, b in ((b'', b'x'), (b'abc', b''), (b'abc', b'd' * 70000)):
            self.assertEqual(vpk_reader._joined_crc(zlib.crc32(a), zlib.crc32(b), len(b)), zlib.crc32(a + b))


if __name__ == '__main__':
    unittest.main()
