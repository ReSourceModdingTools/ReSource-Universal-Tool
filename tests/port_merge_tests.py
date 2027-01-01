"""Merging converted projects: the source projects stay as they are, and only files of the project are taken."""

import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile
import re
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import rut_paths  # noqa: E402,F401
import rut_scratch  # noqa: E402
import port_packages  # noqa: E402,F401
import port_dedup  # noqa: E402
from port_packages import manifest_core  # noqa: E402


class Merge(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name).resolve()

    def test_a_shared_file_that_changes_is_replaced_and_the_source_stays(self):
        import porting_core

        source, staged = self.top / 'source', self.top / 'staged'
        for place, data in (('texture/a.dds', b'same'), ('texture/b.dds', b'same')):
            (source / place).parent.mkdir(parents=True, exist_ok=True)
            (source / place).write_bytes(data)
        text = json.dumps({'$textures': {'0': 'texture/a.rpak', '1': 'texture/b.rpak'}})
        (source / 'material').mkdir()
        (source / 'material/m.json').write_text(text)
        for file in [p for p in source.rglob('*') if p.is_file()]:
            target = staged / file.relative_to(source)
            target.parent.mkdir(parents=True, exist_ok=True)
            porting_core.copy_into(file, target, target.name, link=True)
            self.assertTrue(target.samefile(file))
        entries = [{'_type': 'txtr', '_path': 'texture/a.rpak'}, {'_type': 'txtr', '_path': 'texture/b.rpak'},
                   {'_type': 'matl', '_path': 'material/m.rpak'}]
        kept, report = port_dedup.deduplicate_assets(entries, staged)
        self.assertEqual((len(kept), report['material_files_rewritten']), (2, 1))
        self.assertEqual(json.loads((staged / 'material/m.json').read_text())['$textures'], {'0': 'texture/a.rpak', '1': 'texture/a.rpak'})
        self.assertEqual((source / 'material/m.json').read_text(), text)

    def test_render_passes_that_differ_only_by_name_become_one(self):
        folder = self.top / 'material'
        folder.mkdir()

        def add(name, uber=b'', **data):
            (folder / f'{name}.json').write_text(json.dumps({'name': name, **data}))
            (folder / f'{name}.uber').write_bytes(uber)
            return {'_type': 'matl', '_path': f'material/{name}.rpak'}

        links = lambda name: {'$depthShadowMaterial': f'material/{name}_depth.rpak', '$colpassMaterial': f'material/{name}_colpass.rpak'}
        entries = []
        for name, glue, uber in (('a', '0x1', b'1'), ('b', '0x1', b'1'), ('c', '0x2', b'1'), ('d', '0x1', b'2')):
            shadow = {'$depthShadowMaterial': links(name)['$depthShadowMaterial']}
            entries += [add(f'{name}_depth', uber, glueFlags=glue), add(f'{name}_colpass', **shadow), add(name, **links(name))]
        kept, report = port_dedup.deduplicate_assets(entries, self.top)
        # a and b stay: only a pass has no name anything outside the materials uses.
        self.assertEqual({e['_path'][9:-5] for e in kept}, {'a', 'b', 'c', 'd', 'a_depth', 'c_depth', 'd_depth', 'a_colpass', 'c_colpass', 'd_colpass'})
        self.assertEqual(report['render_pass_duplicates_removed'], 2)
        self.assertEqual({k: v for k, v in json.loads((folder / 'b.json').read_text()).items() if k != 'name'}, links('a'))
        port_dedup.order_entries_for_packing(kept, self.top)

    def test_projects_that_share_a_material_merge_whatever_else_each_of_them_holds(self):
        import porting_core

        def project(name, textures):
            root = self.top / name / 'assets'
            for place, data in {**{f'texture/{t}.dds': b'same' for t in textures},
                                'material/m.json': json.dumps({'$textures': {'0': 'texture/b.rpak'}}).encode()}.items():
                (root / place).parent.mkdir(parents=True, exist_ok=True)
                (root / place).write_bytes(data)
            files = [*({'_type': 'txtr', '_path': f'texture/{t}.rpak'} for t in textures), {'_type': 'matl', '_path': 'material/m.rpak'}]
            path = root.parent / 'build.json'
            path.write_text(json.dumps({'version': 8, 'assetsDir': str(root), 'files': files}))
            return path

        def merged(name, projects, deduplicate):
            (self.top / name).mkdir()
            return porting_core.merge_projects(projects, self.top / name, name, deduplicate=deduplicate, link=True)

        jobs = [project('with_a', 'ab'), project('alone', 'b')]
        # When each run chooses the texture that stays, the runs say 2 things about 1 material.
        chosen = [merged(f'chosen{i}', [job], True)[0] for i, job in enumerate(jobs)]
        with self.assertRaisesRegex(ValueError, 'Conflicting asset output path'):
            merged('conflict', chosen, True)
        left = [merged(f'left{i}', [job], False)[0] for i, job in enumerate(jobs)]
        manifest, data = merged('good', left, True)
        self.assertEqual([f['_path'] for f in data['files'] if f['_type'] == 'txtr'], ['texture/a.rpak'])
        self.assertEqual(json.loads((manifest.parent / 'assets/material/m.json').read_text())['$textures'], {'0': 'texture/a.rpak'})

    def test_the_merge_links_the_decals_of_every_project(self):
        import porting_core

        def project(name, **more):
            root = self.top / name / 'assets'
            (root / 'material').mkdir(parents=True)
            (root / 'material/art_skn.json').write_text(json.dumps({'name': 'art', 'glueFlags': '0x2'}))
            path = root.parent / 'build.json'
            path.write_text(json.dumps({'version': 8, 'assetsDir': str(root), **more,
                                        'files': [{'_type': 'matl', '_path': 'material/art_skn.rpak', '$guid': '0x9'}]}))
            return path

        # Only the model of 1 project wears the material as a decal. Both hold the material.
        jobs = [project('plain'), project('worn', decals=[{'base': 7, 'material': 9, 'skinMod': 'decal2'}])]
        (self.top / 'done').mkdir()
        manifest, _ = porting_core.merge_projects(jobs, self.top / 'done', 'done', link=True)
        made = json.loads((manifest.parent / 'assets/material/art_skn.json').read_text())
        self.assertEqual((made['skinModBase'], made['skinMod']), ('0x0000000000000007', 'decal2'))
        self.assertNotIn('skinMod', json.loads((self.top / 'worn/assets/material/art_skn.json').read_text()))

    def test_a_finished_run_keeps_what_the_merge_and_later_runs_read(self):
        import porting_core

        run = self.top / 'run'
        kept = ['report.json', 'assets/a.dds', 'provenance/project-0000.json', 'job_0000/assets/conversion.json', 'job_0000/model-conversion.json',
                'source_inputs/batch/models/a.mdl', 'source_inputs/batch/models/a.vvd', 'source_inputs/batch/models/a.dx11.vtx',
                'source_inputs/batch/.port-reports/source-evidence.json']
        gone = ['job_0001/assets/a.dds', 'source_cache/x/a.dds', 'target_cache/a.dds', 'export_1/a.bin', 'source_inputs/batch/materials/a.dds']
        for name in (*kept, *gone):
            (run / name).parent.mkdir(parents=True, exist_ok=True)
            (run / name).write_bytes(b'x')
        porting_core.leave_for_merge(run, [{'action': 'Convert model'}, {'action': 'Convert material'}])
        self.assertEqual(sorted(kept), sorted(p.relative_to(run).as_posix() for p in run.rglob('*') if p.is_file()))

    def test_a_stored_job_names_its_shared_textures_and_is_made_again_without_them(self):
        import porting_core  # noqa: F401
        import batch_work_cache as cache
        import port_jobs

        root, job, data = self.top / 'cache', self.top / 'job', b'DDS ' * 1000
        digest = hashlib.sha256(data).hexdigest()
        with unittest.mock.patch.object(cache, 'cache_dir', lambda: root), unittest.mock.patch.object(cache.dds_header, 'parse', lambda data: None), unittest.mock.patch.object(cache, 'original_name', lambda data: digest):
            token = cache._SHARE_DDS.set(True)
            try:
                (self.top / 'a.dds').write_bytes(data)
                planned = cache.shared_dds(self.top / 'a.dds')
            finally:
                cache._SHARE_DDS.reset(token)
        made = []

        def produce():
            made.append(1)
            place = job / 'assets/texture/resource_shared'
            place.mkdir(parents=True)
            cache.stage_shared_dds(planned, place / f'{digest}.dds')
            (job / 'assets/own.dds').write_bytes(b'own')
            return {'status': 'complete'}

        def port():
            result = port_jobs.project(root, 'k' * 64, job, produce)
            files = {p.relative_to(job).as_posix(): p.read_bytes() for p in job.rglob('*') if p.is_file()}
            shutil.rmtree(job, onexc=lambda _, path, error: rut_scratch.delete(path))
            return result, files

        first = port()
        self.assertNotIn(data, (root / 'jobs' / ('k' * 64 + '.bin')).read_bytes())
        again = port()
        self.assertEqual((False, True, 1), (first[0][1], again[0][1], len(made)))
        self.assertEqual((first[0][0], first[1]), (again[0][0], again[1]))
        rut_scratch.delete(planned['owned'])
        with self.assertRaises(FileNotFoundError):  # a miss: it is made again, and here nothing gives the texture back
            port()
        self.assertEqual(2, len(made))

    def test_a_shared_texture_does_not_stream_when_1_project_needs_it_whole(self):
        import porting_core

        def project(name, **options):
            root = self.top / name / 'assets'
            (root / 'texture').mkdir(parents=True)
            (root / 'texture/a.dds').write_bytes(b'same')
            path = root.parent / 'build.json'
            path.write_text(json.dumps({'version': 8, 'assetsDir': str(root), 'files': [{'_type': 'txtr', '_path': 'texture/a.rpak', **options}]}))
            return path

        jobs = {'plain': project('plain'), 'whole': project('whole', disableStreaming=True), 'other': project('other', resourceFlags=1)}
        for at, names in enumerate((('plain', 'whole'), ('whole', 'plain'), ('plain', 'whole', 'plain'))):
            (self.top / f'done{at}').mkdir()
            _, data = porting_core.merge_projects([jobs[n] for n in names], self.top / f'done{at}', 'done', link=True)
            self.assertEqual(data['files'], [{'_type': 'txtr', '_path': 'texture/a.rpak', 'disableStreaming': True}])
        (self.top / 'conflict').mkdir()
        with self.assertRaisesRegex(ValueError, 'Conflicting asset declarations'):
            porting_core.merge_projects([jobs['whole'], jobs['other']], self.top / 'conflict', 'conflict', link=True)

    def test_no_material_step_gives_up_when_another_program_reads_the_new_folder(self):
        """Windows does not rename a folder while a scanner has 1 of its files open."""
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype'))
        import material_creator

        tool = Path(material_creator.__file__).parent
        bare = [p.name for p in tool.glob('*.py') if p.stem != 'material_creator' and re.search(r'\b(staged|stage|project)\.rename\(', p.read_text(encoding='utf-8'))]
        self.assertEqual(bare, [])
        staged = self.top / 'staged'
        staged.mkdir()
        rename, tries = Path.rename, []

        def busy_once(path, target):
            tries.append(path)
            if len(tries) == 1:
                error = PermissionError('busy')
                error.winerror = 5
                raise error
            return rename(path, target)

        with unittest.mock.patch.object(Path, 'rename', busy_once):
            material_creator.publish_project(staged, self.top / 'done')
        self.assertTrue((self.top / 'done').is_dir())

    def test_only_files_of_the_project_are_taken(self):
        root = self.top / 'root'
        root.mkdir()
        (root / 'in.json').write_text('{}')
        (self.top / 'out.json').write_text('{}')
        paths = manifest_core.Paths()
        self.assertEqual(paths.inside(root / 'in.json', root), root / 'in.json')
        for bad in (root / '../out.json', root):
            with self.assertRaises(ValueError):
                paths.inside(bad, root)
        with self.assertRaises(FileNotFoundError):
            paths.inside(root / 'none.json', root)


if __name__ == '__main__':
    unittest.main()
