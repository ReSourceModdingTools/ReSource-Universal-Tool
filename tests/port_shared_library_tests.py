"""An animation library that several models share lies on the drive once and is kept once, and linking reads each file once."""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / part)
    for part in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype')
]
import port_jobs  # noqa: E402
from resource_model import project_execution, receipts, validation  # noqa: E402
from resource_model.bundle import publish_bundle  # noqa: E402

LIBRARY = {f'assets/animseq/shared/{n}.rseq': bytes([n]) * 5000 for n in range(20)}


class SharedLibrary(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.cache = self.root / 'cache'
        self.made = []

    def model(self, name, owner=None, run='run', library=LIBRARY):
        """Convert a model that takes its library from the job of owner."""
        job = self.root / run / name

        def produce():
            self.made.append(name)
            own = {f'assets/mdl/{name}.rmdl': name.encode() * 100}
            held = {file: self.root / run / owner / file for file in library} if owner else None
            publish_bundle({**library, **own}, job, held)
            return {'name': name}

        before = [(self.root / run / owner, owner)] if owner else ()
        result, hit = port_jobs.project(self.cache, name, job, produce, before=before)
        self.assertEqual({'name': name}, result)
        for file, raw in library.items():
            self.assertEqual(raw, (job / file).read_bytes())
        self.assertEqual(name.encode() * 100, (job / f'assets/mdl/{name}.rmdl').read_bytes())
        return job, hit

    def kept(self, name):
        with ZipFile(self.cache / 'jobs' / (name + '.bin')) as archive:
            return sorted(n for n in archive.namelist() if n.endswith('.rseq'))

    def test_a_used_library_is_checked_without_writing_it_again(self):
        source = self.root / 'core.mdl'
        source.write_bytes(b'source')
        sha = hashlib.sha256(b'source').hexdigest()
        job = dict(identity='core.mdl', role='library', source=str(source), source_sha256=sha, companions={}, dependencies=[])
        plan = SimpleNamespace(jobs=[job], profile={})
        rows = [dict(path=f'animseq/{n}.rseq', guid=f"{validation.asset_guid(f'animseq/{n}.rseq'):016X}", kind='authored-sequence', source_index=n) for n in range(20)]
        outputs = {'animrig/core.rrig': b'rig'} | {row['path']: row['path'].encode() for row in rows}
        receipt = {
            'rig': 'animrig/core.rrig', 'inputs': {str(source): sha}, 'sequences': rows,
            'outputs': {name: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for name, raw in outputs.items()},
            'packaging_contract': {'rig': {'$sequences': [row['path'] for row in rows]}},
        }
        proof = {
            'schema': 1, 'target': 'Apex Season 3', 'writer_fingerprint': project_execution.writer_fingerprint(), 'plan': vars(plan),
            'effective_options': {}, 'output_map': {'core.mdl': receipt['rig']}, 'jobs': {'core.mdl': receipt}, 'outputs': receipt['outputs'],
        }

        def admit(converted):
            entry = {'outputs': converted, 'receipt': receipt, 'project_receipt': proof}
            return project_execution._admit_reuse('core.mdl', entry, plan, proof['output_map'], {})

        bones = mock.Mock(return_value=SimpleNamespace(bones=[]))
        wrong = AssertionError('a file or folder was made')
        with (
            mock.patch.object(project_execution, 'model_sequence_names', return_value=rows),
            mock.patch.object(project_execution, 'parse_skeleton', bones),
            mock.patch.object(validation, 'parse_skeleton', bones),
            mock.patch.object(validation, 'parse_rseq') as checked,
            mock.patch.object(Path, 'write_bytes', side_effect=wrong),
            mock.patch.object(Path, 'mkdir', side_effect=wrong),
        ):
            self.assertEqual(outputs, admit(outputs)[0])
            self.assertEqual(20, checked.call_count)
            with self.assertRaisesRegex(ValueError, 'hash/size mismatch'):
                admit(outputs | {'animseq/3.rseq': b'damaged'})
            checked.side_effect = validation.FormatError('damaged motion')
            with self.assertRaisesRegex(ValueError, 'damaged motion'):
                admit(outputs)

    def test_the_library_is_stored_once(self):
        jobs = [self.model('a')[0], self.model('b', 'a')[0], self.model('c', 'b')[0]]
        for file in LIBRARY:
            self.assertEqual(1, len({(job / file).stat().st_ino for job in jobs}))
        self.assertEqual(sorted(LIBRARY), self.kept('a'))
        self.assertEqual([[], []], [self.kept('b'), self.kept('c')])

    def test_a_kept_model_comes_back_whole(self):
        self.model('a'), self.model('b', 'a'), self.model('c', 'b')
        self.made.clear()
        self.assertTrue(self.model('c', run='later')[1])
        self.assertEqual([], self.made)

    def test_a_model_whose_library_is_gone_or_changed_is_made_again(self):
        kept = self.cache / 'jobs/a.bin'
        changed = {**LIBRARY, 'assets/animseq/shared/3.rseq': bytes(5000)}
        for at, harm in enumerate((kept.unlink, lambda: self.write(kept, changed))):
            port_jobs.remove(self.cache) if self.cache.exists() else None
            self.model('a', run=f'first{at}'), self.model('b', 'a', run=f'first{at}')
            harm()
            self.made.clear()
            self.assertFalse(self.model('b', run=f'later{at}')[1])
            self.assertEqual(['b'], self.made)

    def write(self, path, files):
        with ZipFile(path, 'w') as archive:
            for name, raw in files.items():
                archive.writestr(name, raw)

    def test_a_changed_file_of_1_model_leaves_the_others(self):
        first, second = self.model('a')[0], self.model('b', 'a')[0]
        name = next(iter(LIBRARY))
        fresh = second / 'fresh'
        fresh.write_bytes(b'changed')
        fresh.replace(second / name)
        self.assertEqual(LIBRARY[name], (first / name).read_bytes())

    def test_linking_reads_each_file_once(self):
        folder = self.root / 'bundle'
        files = {**{name.removeprefix('assets/'): raw for name, raw in LIBRARY.items()}, 'mdl/a.rmdl': b'model'}
        publish_bundle({'assets/' + name: raw for name, raw in files.items()}, folder)
        root = folder / 'assets'
        outputs = {name: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for name, raw in files.items()}
        (root / 'conversion.json').write_text(json.dumps({'schema': 1, 'outputs': outputs, 'report': {'bones': 1}}), encoding='utf-8')
        reads, read_bytes = [], Path.read_bytes

        def counted(path):
            reads.append(path.name)
            return read_bytes(path)

        def again(path, **_):
            reads.append(Path(path).name)
            return read_bytes(Path(path))

        with (
            mock.patch.object(Path, 'read_bytes', counted),
            mock.patch.object(validation, 'read_input', again),
            mock.patch.object(receipts, 'parse_skeleton'),
            mock.patch.object(validation, 'parse_skeleton'),
            mock.patch.object(validation, 'parse_rseq'),
        ):
            receipts.record_native_edits(root, ['mdl/a.rmdl'], stage='material-relink')
        assets = [name for name in reads if name.endswith(('.rseq', '.rmdl'))]
        self.assertEqual(len(files), len(assets), 'a file was read more than once')


if __name__ == '__main__':
    unittest.main()
