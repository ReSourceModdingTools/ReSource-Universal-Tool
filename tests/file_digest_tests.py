"""The hash of a file is read once, and never kept for a file that changed."""
import hashlib
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('foundation/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype'):
    sys.path.insert(0, str(ROOT / folder))
import file_facts
import port_packages


class Digest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.file = Path(self.folder.name) / 'a.bin'

    def wait(self):
        time.sleep(3 * port_packages._file_clock_tick() / 1e9)

    def reads(self, path):
        with mock.patch.object(file_facts.hashlib, 'file_digest', wraps=hashlib.file_digest) as made:
            value = port_packages._sha256(path)
        self.assertEqual(hashlib.sha256(Path(path).read_bytes()).hexdigest(), value)
        return made.call_count

    def test_moved_and_linked_files_are_read_once(self):
        self.file.write_bytes(b'one')
        self.wait()
        self.assertEqual(1, self.reads(self.file))
        other = self.file.with_name('b.bin')
        os.link(self.file, other)
        self.assertEqual(0, self.reads(other))
        self.assertEqual(0, self.reads(self.file.rename(self.file.with_name('c.bin'))))

    def test_a_changed_file_is_read_again(self):
        self.file.write_bytes(b'one')
        self.wait()
        self.reads(self.file)
        self.file.write_bytes(b'two')
        self.assertEqual(1, self.reads(self.file))

    def test_quick_rewrites_of_the_same_size_are_never_missed(self):
        for number in range(300):
            self.file.write_bytes(b'%04d' % number)
            self.reads(self.file)

    def counted(self):
        """(hashlib that counts, [each file that was hashed])"""
        made = []

        def digest(stream, kind):
            made.append(stream.name)
            return hashlib.file_digest(stream, kind)

        return mock.Mock(wraps=hashlib, file_digest=digest), made

    def test_many_files_are_read_once_and_not_those_just_written(self):
        from resource_model.concurrency import model_batch
        files = [self.file.with_name(f'{number}.bin') for number in range(40)]
        for number, file in enumerate(files):
            file.write_bytes(b'%d' % number * 100)
        self.wait()
        module, sizes = self.counted()
        written = {files[0]: hashlib.sha256(files[0].read_bytes()).hexdigest()}
        with model_batch(), mock.patch.object(file_facts, 'hashlib', module), \
                mock.patch('resource_model.concurrency.MeasuredPool', side_effect=AssertionError('a worker process was started')):
            port_packages.hash_ahead(files, written)
            self.assertEqual(39, len(sizes))
            found = [port_packages._sha256(file) for file in files]
            self.assertEqual(39, len(sizes))
        self.assertEqual([hashlib.sha256(file.read_bytes()).hexdigest() for file in files], found)

    def test_a_worker_process_reads_no_file_that_its_parent_hashed(self):
        self.file.write_bytes(b'one')
        self.wait()
        self.assertIsNone(port_packages.digest_record(self.file))
        value = port_packages._sha256(self.file)
        record = port_packages.digest_record(self.file)
        with mock.patch.dict(port_packages._DIGESTS, clear=True):
            port_packages.learn_digest(record)
            self.assertEqual(0, self.reads(self.file))
            self.assertEqual(value, port_packages._sha256(self.file))
            self.file.write_bytes(b'two')  # the same size: only its time tells
            self.assertEqual(1, self.reads(self.file))

    def test_an_inspected_file_with_a_receipt_is_not_read_for_its_hash(self):
        import porting_core
        self.file.write_bytes(b'one')
        self.wait()
        receipt = {str(self.file.resolve()): {'sha256': port_packages._sha256(self.file)}}
        root = self.file.parent
        module, made = self.counted()
        with mock.patch.object(file_facts, 'hashlib', module):
            rows = list(porting_core._inspect_all([(self.file, root, receipt, {})] * 3, 'apex-s3', {}, {}, None))
        self.assertEqual((3, 0), (len(rows), len(made)))

    def test_a_texture_gets_its_old_header_without_a_second_reading_of_its_hash(self):
        import research_interchange
        root, count = Path(self.folder.name).resolve(), 12
        header = bytearray(148)
        header[:4] = b'DDS '
        for at, value in ((4, 124), (8, 0x1007), (12, 4), (16, 4), (28, 1), (76, 32), (80, 4), (108, 0x1000), (128, 71), (132, 3), (140, 1)):
            header[at : at + 4] = value.to_bytes(4, 'little')
        header[84:88] = b'DX10'
        names = [f'{number}.dds' for number in range(count)]
        for number, name in enumerate(names):
            (root / name).write_bytes(header + bytes([number]) * 8)
        module, read = self.counted()
        sizes = []

        class Counted:
            def __init__(self, data=b''):
                self.own, self.size = hashlib.sha256(data), len(data)

            def update(self, data):
                self.own.update(data)
                self.size += len(data)

            def hexdigest(self):
                sizes.append(self.size)
                return self.own.hexdigest()

        with mock.patch.object(research_interchange, 'hashlib', mock.Mock(wraps=hashlib, sha256=Counted)), mock.patch.object(file_facts, 'hashlib', module):
            rows = research_interchange.normalize_textures(root, [{'type': 'txtr', 'generated_files': names}])
            self.assertEqual(names, [row['path'] for row in rows])
            self.wait()
            port_packages.hash_ahead([root / name for name in names], {root / row['path']: row['interchangeSha256'] for row in rows})
            self.assertEqual(rows[3]['interchangeSha256'], port_packages._sha256(root / names[3]))
        self.assertEqual([136] * count + [156] * count, sorted(sizes))  # before and after, each once
        self.assertEqual([], read)
        for number, (name, row) in enumerate(zip(names, rows)):
            data = (root / name).read_bytes()
            self.assertEqual((b'DXT1', bytes([number]) * 8, 136), (data[84:88], data[128:], len(data)))
            self.assertEqual(hashlib.sha256(data).hexdigest(), row['interchangeSha256'])

    def test_processes_share_what_they_know_of_a_file(self):
        self.file.write_bytes(b'one')
        self.wait()
        shared, asked = self.file.parent / 'cache', []

        def size(data):
            asked.append(len(data))
            return len(data)

        for _ in range(3):  # each time as another process, which knows nothing itself
            with mock.patch.dict(file_facts.DIGESTS, clear=True), mock.patch.dict(file_facts._FACTS, clear=True):
                file_facts.sha256(self.file, shared)
                self.assertEqual(3, file_facts.fact(self.file, 'size', size, shared))
        self.assertEqual([3], asked)
        self.assertEqual(2, len(list((shared / 'facts').iterdir())))
        self.assertEqual(0, file_facts.drop_gone(shared))
        self.file.write_bytes(b'two')
        with mock.patch.dict(file_facts.DIGESTS, clear=True):
            self.assertEqual(hashlib.sha256(b'two').hexdigest(), file_facts.sha256(self.file, shared))
        self.file.unlink()
        file_facts.drop_gone(shared)
        self.assertEqual([], list((shared / 'facts').iterdir()))


    def test_a_texture_is_planned_by_many_processes_and_read_once(self):
        """Every material worker read and hashed each texture of its materials, and the kept copy of it, again."""
        import batch_work_cache as store
        header = bytearray(148)
        header[:4] = b'DDS '
        for at, value in ((4, 124), (8, 0x1007), (12, 4), (16, 4), (28, 1), (76, 32), (80, 4), (108, 0x1000), (128, 71), (132, 3), (140, 1)):
            header[at : at + 4] = value.to_bytes(4, 'little')
        header[84:88] = b'DX10'
        self.file.write_bytes(header + bytes(8))
        self.wait()
        cache, reads, plans, each = self.file.parent.resolve() / 'cache', [], [], []
        whole, digest = Path.read_bytes, hashlib.file_digest

        def read(path):
            if path.suffix in ('.bin', '.dds'):
                reads.append(path.name)
            return whole(path)

        def hashed(stream, kind):
            reads.append(stream.name)
            return digest(stream, kind)

        with mock.patch.object(Path, 'read_bytes', read), mock.patch.object(hashlib, 'file_digest', hashed), store.worker_scope(cache):
            for _ in range(3):
                with mock.patch.dict(file_facts.DIGESTS, clear=True), mock.patch.dict(file_facts._FACTS, clear=True), \
                        mock.patch.dict(store._VERIFIED, clear=True):
                    plans.append(store.shared_dds(self.file))
                each.append(len(reads))
                self.wait()
        self.assertEqual(plans[0], plans[1])
        self.assertEqual(plans[0], plans[2])
        # The kept copy is as new as its first use, so only the next process can note its hash for the others.
        self.assertEqual(each[1], each[2], (each, reads))
        self.assertEqual(hashlib.sha256(whole(self.file)).hexdigest(), plans[0]['sha256'])


if __name__ == '__main__':
    unittest.main()
