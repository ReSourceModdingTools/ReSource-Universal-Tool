"""A change of RUT makes only the steps again that used the changed file."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUN = '''
import importlib, json, os, subprocess, sys
from pathlib import Path
sys.path[:0] = [r"{root}/foundation/scripts", r"{root}/app/scripts"]
top = Path(sys.argv[1])
import rut_paths
import rut_reads
import universal_tf2port as tf2port
tf2port._porter_modules()
rut_paths.ROOT, rut_paths.WORKSPACE, rut_paths.HOST = top / 'rut', top / 'ws', top / 'host.exe'
if sys.argv[2] != 'unnoted':
    rut_reads.start()
sys.path.append(str(top / 'rut/modules'))
ran = []

def sounds():
    ran.append('sounds')
    import sound_porter
    return [sound_porter.NAME]

def models():
    ran.append('models')
    child = "import sys; sys.path.append(sys.argv[1]); import model_porter; print(model_porter.NAME)"
    done = subprocess.run([sys.executable, '-c', child, str(top / 'rut/modules')], capture_output=True, text=True, check=True)
    assert not done.stderr, done.stderr  # the notes say nothing in the output of a program
    name = done.stdout.strip()
    return [name, *sorted(p.name for p in (top / 'rut/modules/models.d').iterdir()), json.loads((top / 'rut/modules/sizes.json').read_text())]

def mod():
    ran.append('mod')
    found = {{}}
    for step in (sounds, models):
        found[step.__name__] = tf2port.kept_folder(tf2port.Tools(), made / step.__name__, [], [], lambda: fill(step), ('modules',), step.__name__, (top / 'rut', 'mod'))
    return found

def fill(step):
    (made / step.__name__).mkdir(parents=True)
    return step()

made = top / f'out{{os.getpid()}}'
found = tf2port.kept_folder(tf2port.Tools(), made / 'mod', [], [], lambda: [(made / 'mod').mkdir(parents=True), mod()][1], ('modules',), 'whole', (top / 'rut', 'mod'))
print(json.dumps([ran, found]))
'''


class Used(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.top, self.time = Path(folder.name), int(time.time()) - 1000
        for route, text in {'host.exe': 'x', 'run.py': RUN.format(root=ROOT.as_posix()), 'rut/modules/sound_porter.py': 'NAME = "s"', 'rut/modules/model_porter.py': 'NAME = "m"',
                            'rut/modules/sizes.json': '1', 'rut/modules/models.d/a.txt': 'a', 'rut/modules/other.py': 'X = 1', 'rut/modules/other.json': '1'}.items():
            self.write(route, text)

    def write(self, route, text):
        (path := self.top / route).parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        self.time += 2  # Python sees a change of a script by its size and its time in whole seconds
        os.utime(path, (self.time, self.time))

    def run_it(self, how='noted'):
        """(the steps that ran, what came out)"""
        env = {**os.environ, 'RUT_SETTINGS': str(self.top / 'none.json'), 'PYTHONDONTWRITEBYTECODE': '1'}
        done = subprocess.run([sys.executable, '-X', 'utf8', str(self.top / 'run.py'), str(self.top), how], capture_output=True, text=True, encoding='utf-8', env=env)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout.splitlines()[-1])

    def test_only_the_steps_that_used_a_changed_file_run_again(self):
        whole = ['mod', 'sounds', 'models']
        self.assertEqual(self.run_it()[0], whole)
        self.assertEqual(self.run_it()[0], [])
        for route, text in (('rut/modules/other.py', 'X = 2'), ('rut/modules/other.json', '2'), ('rut/modules/new.py', '')):
            self.write(route, text)
            self.assertEqual(self.run_it()[0], [], route)
        for route, text in (('rut/modules/model_porter.py', 'NAME = "n"'), ('rut/modules/sizes.json', '2'), ('rut/modules/models.d/b.txt', '')):
            self.write(route, text)  # used by a child program, opened, listed
            self.assertEqual(self.run_it()[0], ['mod', 'models'], route)
            self.assertEqual(self.run_it()[0], [], route)
        self.write('rut/modules/sound_porter.py', 'NAME = "t"')
        ran, found = self.run_it()
        self.assertEqual(ran[:2], ['mod', 'sounds'])
        self.assertEqual(found, {'sounds': ['t'], 'models': ['n', 'a.txt', 'b.txt', 2]})
        self.assertEqual(self.run_it()[0], [])

    def test_a_module_that_python_has_compiled_before_counts(self):
        self.run_it()  # compiles the modules
        shutil.rmtree(self.top / 'ws/cache/source-content')
        self.assertIn('sounds', self.run_it()[0])  # this time Python takes them without opening the scripts
        self.write('rut/modules/sound_porter.py', 'NAME = "t"')
        self.assertEqual(self.run_it()[1]['sounds'], ['t'])

    def test_the_kept_mod_knows_what_its_kept_steps_used(self):
        self.run_it()
        self.write('rut/modules/sizes.json', '2')
        self.run_it()  # the sounds are taken over and never loaded
        self.write('rut/modules/sound_porter.py', 'NAME = "t"')
        ran, found = self.run_it()
        self.assertIn('sounds', ran)
        self.assertEqual(found['sounds'], ['t'])

    def test_a_part_of_a_module_that_did_not_run_changes_nothing(self):
        text = """import json
LIMIT = 1
OTHER = 1
class Row:
    size = 1
def _inner():
    return LIMIT + Row.size
def never():
    return OTHER
if True:
    def name():
        return f's{_inner()}'
NAME = name()
"""
        self.write('rut/modules/sound_porter.py', text)
        self.assertEqual(self.run_it()[1]['sounds'], ['s2'])
        for old, new in (('return OTHER', 'return OTHER + 1'), ('def never', '# a comment\ndef never')):
            text = text.replace(old, new)
            self.write('rut/modules/sound_porter.py', text)
            self.assertEqual(self.run_it()[0], [], new)
        for old, new, found in (('OTHER = 1', 'OTHER = 2', 's2'), ('LIMIT = 1', 'LIMIT = 2', 's3'), ('size = 1', 'size = 2', 's4'), ('LIMIT +', '1 + LIMIT +', 's5'), ("f's{", "f't{", 't5')):
            text = text.replace(old, new)
            self.write('rut/modules/sound_porter.py', text)
            ran, out = self.run_it()
            self.assertIn('sounds', ran, new)
            self.assertEqual(out['sounds'], [found], new)
            self.assertEqual(self.run_it()[0], [], new)

    def test_a_result_kept_under_a_version_of_code_counts_by_that_version(self):
        self.write('rut/modules/sound_porter.py', """from pathlib import Path
import code_version
def work():
    return 1
def other():
    return 1
NAME = code_version.code_version([(Path(__file__), 'work')], [Path(__file__)])[:4]
""")
        first = self.run_it()[1]['sounds']
        text = (self.top / 'rut/modules/sound_porter.py').read_text(encoding='utf-8')
        self.write('rut/modules/sound_porter.py', text.replace('def other():\n    return 1', 'def other():\n    return 2'))
        self.assertEqual(self.run_it()[0], [])
        self.write('rut/modules/sound_porter.py', text.replace('def work():\n    return 1', 'def work():\n    return 2'))
        ran, found = self.run_it()
        self.assertIn('sounds', ran)
        self.assertNotEqual(found['sounds'], first)

    def test_without_a_record_every_file_counts(self):
        self.run_it('unnoted')
        self.assertEqual(self.run_it('unnoted')[0], [])
        self.write('rut/modules/other.py', 'X = 2')
        self.assertEqual(self.run_it('unnoted')[0], ['mod', 'sounds', 'models'])


if __name__ == '__main__':
    unittest.main()
