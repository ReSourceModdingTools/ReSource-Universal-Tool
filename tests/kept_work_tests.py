"""Finished work is used again: recolored textures come back while nothing they were made from changed, and the version of the
porting code changes only with code that the work can reach. Jobs in a pool report by themselves."""

import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype')]

import code_version
import texture_recolor


def texture(color):
    """A 16 x 16 BC1 texture of 1 color."""
    pixels = struct.pack('<HHI', color, color, 0) * 16
    return struct.pack('<4s7I44x2I4s5I5I', b'DDS ', 124, 0x81007, 16, 16, len(pixels), 0, 1, 32, 4, b'DXT1', 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0) + pixels


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.addCleanup(lambda: [p.chmod(stat.S_IREAD | stat.S_IWRITE) for p in self.root.rglob('*.*')])


class Recolors(Folder):
    def setUp(self):
        super().setUp()
        self.source, self.count = self.root / 'source', 0
        self.write(0x8410)
        material = self.source / 'material/models/a_sknp.json'
        material.parent.mkdir(parents=True)
        slot = texture_recolor.SLOTS[texture_recolor.COLOR]
        material.write_text(json.dumps({'name': 'models/a', '$textures': {slot: 'texture/a.rpak'}}))
        self.rules = {'materials': {'models/a': {'parts': [{'part': 'body', 'boxes': [[0, 0, 16, 16]]}]}},
                      'variants': {'red': {'palette': {'body': {'color': [160, 32, 32]}}}}}

    def write(self, color):
        path = self.source / 'texture/a.dds'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(texture(color))

    def make(self, version='1'):
        """What came out, and if it had to be made."""
        self.count += 1
        out, real = self.root / f'out{self.count}', texture_recolor.recolor_material
        with mock.patch.object(texture_recolor, 'recolor_material', side_effect=real) as made:
            result = texture_recolor.recolor_kept(version, self.root / 'cache', self.source, self.rules, 'red', 'models/a', [], out, '_red')
        files = {p.relative_to(out).as_posix(): p.read_bytes() for p in out.rglob('*') if p.is_file()}
        return (result, files), made.called

    def test_nothing_changed(self):
        first, made = self.make()
        self.assertTrue(made)
        self.assertEqual(['material/models/a_red.json', 'texture/models/a_red_col.dds'], sorted(first[1]))
        again, made = self.make()
        self.assertFalse(made)
        self.assertEqual(first, again)

    def test_a_part_without_a_choice_keeps_its_colors(self):
        rule = self.rules['materials']['models/a']['parts']
        rule.append({'part': 'trim', 'boxes': [[0, 0, 8, 16]]})
        whole = self.make()[0]
        self.rules['variants']['red']['palette']['trim'] = None
        self.assertEqual(whole, self.make()[0])

    def test_the_name_goes_by_the_inputs_and_not_by_the_code(self):
        named = self.make()[0][0]['made_from']
        self.assertEqual(self.make(version='2')[0][0]['made_from'], named)
        self.write(0x4208)
        self.assertNotEqual(self.make()[0][0]['made_from'], named)

    def test_each_input_counts(self):
        self.make()
        self.write(0x4208)
        self.assertTrue(self.make()[1])
        self.rules['variants']['red']['palette']['body']['color'] = [32, 32, 160]
        self.assertTrue(self.make()[1])
        self.assertTrue(self.make('2')[1])
        self.assertFalse(self.make('2')[1])


class Versions(Folder):
    FILES = {'work.py': 'import tools\nfrom shapes import *\nLEVEL = 3\ndef run(x):\n    return tools.cut(x, LEVEL) + area(x)\ndef other():\n    return tools.report()\n',
             'tools.py': 'import load\nDEEP = 1\ndef cut(x, n):\n    return load.by_name("extra").trim(x)\ndef report():\n    return 1\n',
             'load.py': 'import importlib\ndef by_name(name):\n    return importlib.import_module(name)\n',
             'shapes.py': 'def area(x):\n    return x\n', 'extra.py': 'def trim(x):\n    return x\ndef unused():\n    return 1\n'}

    def version(self, **changes):
        for name, text in self.FILES.items():
            old, new = changes.get(name[:-3], ('', ''))
            self.assertIn(old, text)
            (self.root / name).write_text(text.replace(old, new, 1) if old else text)
        return code_version.code_version([(self.root / 'work.py', 'run')], self.root.glob('*.py'))

    def test_only_reached_code_counts(self):
        base = self.version()
        for changes in ({'tools': ('return 1', 'return 2')}, {'work': ('tools.report()', 'None')}, {'extra': ('return 1', 'return 22')},
                        {'work': ('LEVEL = 3', '# a comment\nLEVEL = 3')}, {'tools': ('DEEP = 1', 'DEEP = 22')}):
            self.assertEqual(base, self.version(**changes), changes)
        for changes in ({'work': ('LEVEL = 3', 'LEVEL = 44')}, {'shapes': ('return x', 'return x * 2')}, {'extra': ('return x', 'return x * 2')},
                        {'load': ('import_module(name)', 'import_module(name + "")')}):
            self.assertNotEqual(base, self.version(**changes), changes)

    def test_the_converter(self):
        import port_jobs

        self.assertEqual(port_jobs.converter_version(), port_jobs.converter_version())


class Progress(unittest.TestCase):
    def test_pools_report_without_a_job_log(self):
        for kind, name in (('ThreadPoolExecutor', 'make texture'), ('ProcessPoolExecutor', 'sleep')):
            code = f'''
import sys, time
sys.path.insert(0, {str(ROOT / 'foundation/scripts')!r})
import rut_job_log
from concurrent.futures import {kind}
def make_texture(n):
    time.sleep(n)
if __name__ == '__main__':
    rut_job_log.BEAT = 0.3
    with {kind}(2) as pool:
        list(pool.map({'make_texture' if kind[0] == 'T' else 'time.sleep'}, [0.5] * 6))
'''
            with self.subTest(kind):
                ran = subprocess.run([sys.executable, '-c', code], capture_output=True, text=True, timeout=30)
                self.assertEqual((0, ''), (ran.returncode, ran.stdout), ran.stderr)
                self.assertRegex(ran.stderr, rf'Working: {name}: \d of 6 ready, 2 at work, ')

    def test_a_job_ends_with_its_times(self):
        code = f"""
import sys, time
sys.path.insert(0, {str(ROOT / 'foundation/scripts')!r})
import rut_job_log as log
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
def make_texture(name, n):
    time.sleep(n)
if __name__ == '__main__':
    with log.job('porting', ['x'], listed=True):
        log.step('Textures', 5)
        for kind in (ThreadPoolExecutor, ProcessPoolExecutor):
            with kind(2) as pool:
                for n in range(5):
                    pool.submit(make_texture, f'{{kind.__name__[0]}}{{n}}.dds', 1.0 if n == 3 else 0.2)
        log.step('Packing')
        with log.timed('sound bank', 'a.mbnk'):
            time.sleep(0.3)
        time.sleep(2)
"""
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
            script = Path(folder, 'times_job.py')  # a pool of processes needs a file
            script.write_text(code, encoding='utf-8')
            ran = subprocess.run([sys.executable, str(script)], capture_output=True, text=True, timeout=40, env={**os.environ, 'RUT_WORKSPACE': folder})
            self.assertEqual(0, ran.returncode, ran.stderr)
            (path,) = Path(folder).glob('logs/*/times.json')
            times = json.loads(path.read_text())
            text = path.with_name('job.log').read_text(encoding='utf-8')
        self.assertEqual({'step', 'make texture', 'sound bank'}, set(times))
        made = times['make texture']
        self.assertEqual((10, 2, 1), (made['count'], times['step']['count'], times['sound bank']['count']))
        self.assertEqual({'P3.dds', 'T3.dds'}, {row['name'] for row in made['slowest'][:2]})
        self.assertAlmostEqual(0.36, made['average_seconds'], delta=0.1)
        self.assertAlmostEqual(0.32, made['standard_deviation_seconds'], delta=0.1)
        slow = made['slowest'][0]
        self.assertAlmostEqual(100 * (slow['seconds'] / made['average_seconds'] - 1), slow['percent_from_average'], delta=0.5)
        self.assertAlmostEqual(2, slow['deviations_from_average'], delta=0.3)
        self.assertRegex(text, r'make texture: 10 in .*average .*standard deviation .*%')
        self.assertRegex(text, r'"[PT]3.dds": \+\d+% from the average, \+\d\.\d standard deviations')


if __name__ == '__main__':
    unittest.main()
