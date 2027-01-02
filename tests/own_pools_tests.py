"""All work in the program shares 1 list of ready jobs, so a worker with nothing to do takes any other job. A pool of its own beside
that list fails here, with the place to use instead. Work that is mostly Python runs in worker processes, in order and with its errors."""

import ast
import json
import os
import shutil
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in (
    'app/scripts', 'foundation/scripts', 'formats/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype')]
import universal_resources  # noqa: E402

TOPS = 'app', 'blender', 'engine', 'formats', 'foundation', 'modules'
POOLS = 'ThreadPoolExecutor', 'ProcessPoolExecutor'
HELP = 'use file_threads(), python_jobs() or program_jobs() of universal_resources'
WAITS = 'its threads only wait for jobs of the shared list or for programs that ask for their own memory and cores'
BESIDE = '1 or 2 threads for work beside the one that gives it'
# {file: (how many, why it does not use the shared list)}. A row whose pool is gone fails too.
STAY = {
    'app/scripts/tfc_resume.py': (1, BESIDE),
    'app/scripts/universal_pipeline.py': (1, WAITS),
    'blender/resource_weapon_rig_tools/game_rigs.py': (2, 'runs inside Blender, whose Python has no worker processes of RUT'),
    'foundation/runtime_diagnostics/runtime_diagnostics.py': (1, 'each thread waits for 1 program that is asked for its state'),
    'foundation/scripts/step_graph.py': (1, WAITS),
    'modules/ReAudition/audio_authoring/reaudition_hierarchy.py': (1, BESIDE),
    'modules/ReAudition/audio_authoring/reaudition_stock_preload.py': (2, BESIDE),
    'modules/ReBuild/scripts/universal_map_tf2_materials.py': (2, WAITS),
    'modules/ReDeploy/scripts/bundled_made.py': (1, WAITS),
    'modules/ReEngineer/scripts/native_investigation.py': (2, WAITS),
    'modules/ReInterface/rui/rui_retail_converter.py': (1, BESIDE),
    'modules/RePort/porting/efct_validate.py': (1, BESIDE),
    'modules/RePort/porting/native_feature_audit.py': (1, 'runs in a Python without the folders of RUT, which cannot load the shared list'),
    'modules/RePort/porting/port_sounds.py': (1, WAITS),
    'modules/RePort/porting/porting_core.py': (2, WAITS),
    'modules/RePort/porting/research_adapter.py': (1, BESIDE),
    'modules/RePort/porting/resource_model/ready_jobs.py': (1, 'the shared list itself'),
    'modules/RePort/porting/shader_tool/converter-prototype/convert_reflection.py': (1, BESIDE),
    'modules/RePort/porting/weapons/assets.py': (1, WAITS),
    'modules/RePort/porting/weapons/build.py': (1, WAITS),
    'modules/RePort/porting/weapons/stand_ins.py': (1, BESIDE),
}
# Still to be moved. This list only becomes shorter.
OPEN = {
    'app/tools/build_objects.py': 1,
    'app/tools/reader_version.py': 1,
    'modules/ReInterface/rui/rui_batch.py': 1,
    'modules/RePort/porting/shader_tool/converter-prototype/convert_batch.py': 1,
}


def pools(path):
    """How many pools of Python a file makes."""
    tree = ast.parse(path.read_bytes())
    names = {alias.asname or alias.name: alias.name for node in ast.walk(tree) if isinstance(node, ast.ImportFrom) for alias in node.names}
    made = 0
    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            name = node.func.attr if isinstance(node.func, ast.Attribute) else getattr(node.func, 'id', None)
            made += names.get(name, name) in POOLS
    return made


def square(number):
    if number < 0:
        raise ValueError(f'{number} is below 0')
    return number * number, os.getpid()


class OwnPools(unittest.TestCase):
    def test_no_work_has_a_pool_of_its_own(self):
        found = Counter()
        for top in TOPS:
            for path in (ROOT / top).rglob('*.py'):
                if count := pools(path):
                    found[path.relative_to(ROOT).as_posix()] = count
        allowed = Counter({name: count for name, (count, _) in STAY.items()}) + Counter(OPEN)
        self.assertEqual({}, dict(found - allowed), f'These places make their own pool: {HELP}')
        gone = {name: count for name, count in (allowed - found).items() if (ROOT / name).is_file()}
        self.assertEqual({}, gone, 'These pools are gone: take them off the list')

    def test_python_jobs_are_in_order_and_in_other_processes(self):
        rows = universal_resources.python_jobs(square, range(20))
        self.assertEqual([n * n for n in range(20)], [row[0] for row in rows])
        self.assertNotIn(os.getpid(), [row[1] for row in rows])

    def test_an_error_of_a_python_job_reaches_its_caller(self):
        with self.assertRaisesRegex(ValueError, '-1 is below 0'):
            universal_resources.python_jobs(square, [1, -1, 2])

    def test_one_job_starts_no_process(self):
        self.assertEqual(os.getpid(), universal_resources.python_jobs(square, [3])[0][1])


class InWorkers(unittest.TestCase):
    """The places that were moved into worker processes still answer for each file, also for one they cannot read."""

    def setUp(self):
        self.folder = Path(tempfile.mkdtemp(dir=os.environ.get('RUT_WORKSPACE')))
        self.addCleanup(shutil.rmtree, self.folder, True)

    def test_the_catalog_of_programs(self):
        import native_catalog

        game = self.folder / 'game'
        game.mkdir()
        shutil.copy(sys.executable, game / 'one.exe')
        shutil.copy(sys.executable, game / 'two.dll')
        (game / 'bad.dll').write_bytes(b'MZ' + bytes(200))
        native_catalog.catalog(game, self.folder / 'out')
        kept = ''.join(path.read_text('utf-8') for path in (self.folder / 'out').rglob('*.json'))
        rows = {row['path']: row for row in native_catalog_rows(json.loads((self.folder / 'out/catalog.json').read_text('utf-8')))}
        self.assertEqual({'one.exe': 'cataloged', 'two.dll': 'cataloged'}, {n: r['status'] for n, r in rows.items() if r['status'] == 'cataloged'}, kept[:300])

    def test_the_effects_that_models_name(self):
        import model_effect_refs

        paths = [self.folder / f'{n}.mdl' for n in range(3)]
        for path in paths:
            path.write_bytes(b'IDST' + bytes(40))
        report = model_effect_refs.inventory(paths, ['P_one'])
        self.assertEqual([False] * 3, [row['passed'] for row in report['files']])

    def test_a_batch_of_materials(self):
        import material_cli
        from unittest import mock

        rows = [dict(id=f'm{n}', source=str(self.folder / 'none'), material=f'a/{n}') for n in range(3)]
        (self.folder / 'ask.json').write_text(json.dumps(dict(schema='resource-material-batch-v1', materials=rows)), 'utf-8')
        out = self.folder / 'materials'
        with mock.patch.object(sys, 'argv', ['material_cli.py', 'batch', '--request', str(self.folder / 'ask.json'), '--output', str(out)]):
            try:
                material_cli.main()
            except SystemExit:
                pass
        text = ''.join(path.read_text('utf-8') for path in out.glob('*.json'))
        self.assertEqual(3, text.count('"blocked",'), text[:300])


def native_catalog_rows(document):
    return next(value for value in document.values() if isinstance(value, list) and value and isinstance(value[0], dict) and 'path' in value[0])


if __name__ == '__main__':
    unittest.main()
