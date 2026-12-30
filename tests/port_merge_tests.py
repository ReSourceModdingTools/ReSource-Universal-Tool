"""Merging converted projects: the source projects stay as they are, and only files of the project are taken."""

import json
from pathlib import Path
import sys
import tempfile
import re
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import rut_paths  # noqa: E402,F401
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
