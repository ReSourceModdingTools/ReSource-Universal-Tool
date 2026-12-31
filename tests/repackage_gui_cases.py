"""RePackage worked through its window: lists, adding, settings and builds, with made files. Every result is read from disk.

    python tests/repackage_gui_cases.py EXE [CASE...]     all cases, or the ones named
"""

import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePackage/repackage/source'))
from smoke_test import Image  # noqa: E402

EXAMPLES = ROOT / 'app/tutorials/examples/repackage'
CASES = {}
SKIP = {'click': {'tip': 'Skip tutorial'}}
READY = {'wait': {'enabled': 'Build RPAK'}, 'timeout': 60}
BUILT = {'wait': {'job': {'tool': 'packing', 'state': 'done'}}, 'timeout': 600}


def built(desk, name):
    """Build again. The job list still has the build of the last start, so the new pack itself is waited for."""
    shutil.rmtree(desk.out, ignore_errors=True)
    return [READY, {'click': 'Build RPAK'}, {'wait': {'file': slashed(desk.out / f'{name}.rpak')}, 'timeout': 600}, READY]


def case(function):
    CASES[function.__name__] = function
    return function


def slashed(path):
    return str(path).replace('\\', '/')


def dds(width, height, mips=1, seed=0):
    """A picture without compression, every mip filled with a pattern of its own."""
    words = [124, 0x2100F, height, width, width * 4, 0, mips] + [0] * 11
    words += [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, 0x1000, 0, 0, 0, 0]
    body = b''.join(
        struct.pack('<I', (seed * 7919 + i * 65537 + 1) & 0xFFFFFFFF) * (max(1, width >> i) * max(1, height >> i))
        for i in range(mips)
    )
    return b'DDS ' + struct.pack('<31I', *words) + body


class Desk:
    """A folder of its own for 1 case: sources, workspace, outputs."""

    def __init__(self, exe, folder):
        self.exe, self.folder, self.runs = exe, folder, 0
        self.assets, self.out, self.workspace = folder / 'assets', folder / 'packs', folder / 'workspace'
        self.assets.mkdir(parents=True)

    def put(self, path, content):
        target = self.assets / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content if isinstance(content, bytes) else json.dumps(content).encode())
        return slashed(target)

    def textures(self, count, folder='texture/case'):
        return [self.put(f'{folder}/t{i:04}.dds', dds(4, 4, seed=i)) for i in range(count)]

    def drive(self, *steps, passes=True, skip=None):
        """1 start of RUT with these steps. The workspace stays, so a second start sees what the first left."""
        self.runs += 1
        first = not self.workspace.exists() if skip is None else skip
        out = self.folder / f'run{self.runs}'
        out.mkdir()
        script = out / 'script.json'
        flat = [{'module': 'RePackage'}, *([SKIP] if first else [])]
        for step in steps:
            flat.extend(step if isinstance(step, list) else [step])
        script.write_text(json.dumps({'size': [1600, 950], 'steps': flat}), encoding='utf-8')
        command = [self.exe, 'ui-drive', script, '--out', out, '--workspace', self.workspace]
        done = subprocess.run([str(c) for c in command], capture_output=True, text=True, errors='replace', timeout=1200)
        self.report = json.loads((out / 'report.json').read_text(encoding='utf-8'))
        said = '\n'.join(line for line in done.stdout.splitlines() if not line.startswith('ok'))
        assert (done.returncode == 0) == passes, said[-1500:]
        return self.report

    def names(self, name, out=None):
        return [
            {'type': {'into': {'id': 'repackage.package.name'}, 'text': name}},
            {'type': {'into': {'id': 'repackage.package.path.out'}, 'text': slashed(out or self.out)}},
        ]

    def package(self, name):
        return Image(self.out / f'{name}.rpak')

    def listed(self, name):
        done = subprocess.run(
            [str(self.exe), 'list', str(self.out / f'{name}.rpak'), '--format', 'json'], capture_output=True, text=True
        )
        assert not done.returncode, done.stderr[-500:]
        return json.loads(done.stdout)


def drop(files, on='Add files'):
    return {'drop': {'files': [slashed(f) for f in files], 'on': on}}


def menu(bar, item):
    return [{'click': bar}, {'click': {'label': item}}]


def saved(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def entries(path):
    return sorted((e['_type'], e['_path']) for e in saved(path)['files'])


def save_as(path, **more):
    """Save under a new name, and wait until the program that writes it has ended."""
    return [
        *menu('Package', 'Save list...'),
        {'answer': {'path': slashed(path), **more}},
        {'wait': {'file': slashed(path)}, 'timeout': 30},
        READY,
    ]


@case
def list_is_the_same_after_it_was_opened(desk):
    """A3 A5 A10 A12"""
    files = desk.textures(3)
    first, second = desk.folder / 'first.json', desk.folder / 'second.json'
    desk.drive(drop(files), READY, desk.names('three'), save_as(first))
    own = saved(first)
    assert len(own['files']) == 3, own
    own.update({'createdTime': '2026-01-01T00:00:00Z', 'keepClientOnly': True, 'compressWorkers': 3})
    own['files'][0]['$guid'] = '0x1234'
    first.write_text(json.dumps(own), encoding='utf-8')
    desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(first)}}, READY, {'wait': {'text': '3 assets, '}}, save_as(second))
    again = saved(second)
    assert {k: v for k, v in again.items() if 'Dir' not in k} == {k: v for k, v in own.items() if 'Dir' not in k}, again
    third = desk.folder / 'third.json'
    desk.drive(drop([second]), {'wait': 1}, READY, {'wait': {'text': '3 assets, '}}, save_as(third))
    assert third.read_bytes() == second.read_bytes(), 'saved again, the file is another one'


@case
def an_unsaved_list_is_asked_about(desk):
    """A2 A4"""
    files = desk.textures(3)
    other, kept = desk.folder / 'other.json', desk.folder / 'kept.json'
    ask = {'title': 'RePackage', 'text': 'unsaved changes'}
    desk.drive(
        drop(files[:1]), READY, save_as(other), {'keys': 'Ctrl+N'}, {'wait': {'gone': '1 asset, '}},
        drop(files[1:]), READY, {'wait': {'text': '2 assets, '}},
        {'keys': 'Ctrl+N'}, {'answer': {'button': 'Cancel', **ask}}, {'expect': {'text': '2 assets, '}},
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(other)}},
        {'answer': {'button': 'Cancel', **ask}}, {'expect': {'text': '2 assets, '}},
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(other)}}, {'answer': {'button': 'Yes', **ask}},
        {'answer': {'path': slashed(kept)}}, {'wait': {'file': slashed(kept)}}, {'wait': {'gone': '2 assets, '}}, READY,
        {'wait': {'text': '1 asset, '}},
        drop(files[1:2]), READY, {'wait': {'text': '2 assets, '}},
        menu('Package', 'New list'), {'answer': {'button': 'No', **ask}}, {'wait': {'gone': '2 assets, '}},
    )  # fmt: skip
    assert len(saved(kept)['files']) == 2 and len(saved(other)['files']) == 1


@case
def an_unsaved_list_comes_back(desk):
    """A13"""
    files = desk.textures(3)
    before, after = desk.folder / 'before.json', desk.folder / 'after.json'
    desk.drive(
        drop(files), READY, desk.names('back'), save_as(before),
        {'type': {'into': {'id': 'repackage.package.name'}, 'text': 'changed'}}, READY,
        {'close': True}, {'wait': {'closed': True}, 'timeout': 30},
    )  # fmt: skip
    desk.drive({'wait': {'text': '3 assets, '}}, READY, save_as(after))
    was, now = saved(before), saved(after)
    assert now['name'] == 'changed' and now['files'] == was['files'], now


@case
def a_list_with_a_lost_file_is_kept(desk):
    """A7"""
    files = desk.textures(2)
    path, again = desk.folder / 'lost.json', desk.folder / 'again.json'
    desk.drive(drop(files), READY, save_as(path))
    Path(files[0]).unlink()
    desk.drive(
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': {'text': '2 assets, '}},
        {'wait': {'disabled': 'Build RPAK'}, 'picture': 'problem'},
        {'keys': 'Ctrl+S'}, {'answer': {'path': slashed(again)}}, {'wait': {'file': slashed(again)}},
    )  # fmt: skip
    assert entries(again) == entries(path)


@case
def a_list_with_its_folder_moves(desk):
    """A8 A9 C16"""
    files = desk.textures(2, 'texture/größe und 名前')
    path = desk.folder / 'assets/lists/deep/meine Liste ü 名.json'
    path.parent.mkdir(parents=True)
    desk.drive(drop(files), READY, desk.names('moved', desk.folder / 'Ausgabe für 名'), save_as(path))
    moved = desk.folder / 'moved to here'
    desk.assets.rename(moved)
    found = slashed(moved / 'lists/deep' / path.name)
    desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': found}}, READY, {'wait': {'text': '2 assets, '}}, {'click': 'Build RPAK'}, BUILT)
    packs = [p for p in desk.folder.rglob('moved.rpak')]
    assert len(packs) == 1, packs


@case
def a_list_and_files_dropped_together(desk):
    """A11"""
    files = desk.textures(3)
    path, result = desk.folder / 'one.json', desk.folder / 'result.json'
    desk.drive(drop(files[:1]), READY, save_as(path), {'keys': 'Ctrl+N'}, {'wait': {'gone': '1 asset, '}},
               drop([path, *files[1:]]), {'wait': 2}, READY, {'picture': 'both'}, {'list': {}}, save_as(result))  # fmt: skip
    assert len(saved(result)['files']) >= 2, saved(result)


@case
def adding_the_same_again(desk):
    """B5 B8"""
    files = desk.textures(4)
    other = desk.put('elsewhere/texture/case/t0000.dds', dds(8, 8, seed=9))
    path = desk.folder / 'list.json'
    desk.drive(drop(files[:2]), drop(files[2:]), {'wait': {'text': '4 assets, '}, 'timeout': 60}, READY,
               drop(files), {'wait': 1}, READY, {'expect': {'text': '4 assets, '}},
               drop([other]), {'wait': 1}, {'wait': {'text': '5 assets, '}}, READY, save_as(path))  # fmt: skip
    assert len(set(entries(path))) == 5, entries(path)


@case
def files_go_in_unchanged(desk):
    """B6"""
    raw = {'scripts/note.txt': b'text\r\n', 'scripts/data.json': b'{"a": 1}', 'scripts/all.bin': bytes(range(256)) * 9000}
    files = [desk.put(path, content) for path, content in raw.items()]
    desk.drive(menu('Assets', 'Add files unchanged...'), {'answer': {'paths': files}}, {'wait': {'text': '3 assets, '}}, READY,
               desk.names('raw'), built(desk, 'raw'))  # fmt: skip
    found = {a['name'].lower() if 'name' in a else str(a): a for a in desk.listed('raw')['assets']}
    assert len(found) == 3, found
    out = desk.folder / 'read'
    done = subprocess.run([str(desk.exe), 'export', str(desk.out / 'raw.rpak'), '--all', '--out', str(out)], capture_output=True, text=True)
    assert not done.returncode, done.stderr[-600:]
    read = sorted(p.read_bytes() for p in out.rglob('*') if p.is_file() and p.name != 'resource-export.json')
    assert read == sorted(raw.values()), [len(b) for b in read]


@case
def the_same_list_makes_the_same_pack(desk):
    """E1 E3 E4 E5"""
    files = [desk.put('texture/case/large.dds', dds(1024, 1024, 11)), *desk.textures(5)]
    files += [desk.put('datatable/case.csv', (EXAMPLES / 'assets/datatable/tutorial_items.csv').read_bytes())]
    path = desk.folder / 'list.json'
    desk.drive(drop(files), READY, desk.names('same'), {'click': 'Build RPAK'}, BUILT, save_as(path))
    names = ['same.rpak', 'same.starpak', 'same.starmap']
    first = {n: (desk.out / n).read_bytes() for n in names if (desk.out / n).exists()}
    assert 'same.starpak' in first, list(desk.out.iterdir())
    time.sleep(1.1)
    desk.drive(built(desk, 'same'))
    second = {n: (desk.out / n).read_bytes() for n in first}
    for name in first:
        a, b = bytearray(first[name]), bytearray(second[name])
        if name.endswith('.rpak'):
            assert a[8:16] != b[8:16], 'the second build did not happen'
            a[8:16] = b[8:16] = bytes(8)
        assert a == b, name
    settings = saved(path)
    results = []
    for workers in (1, 16):
        settings.update(createdTime='2026-01-01T00:00:00Z', compressLevel=3, compressWorkers=workers)
        path.write_text(json.dumps(settings), encoding='utf-8')
        shutil.rmtree(desk.workspace)
        desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1}, built(desk, 'same'))
        results.append({n: (desk.out / n).read_bytes() for n in first})
    assert results[0] == results[1], 'the number of workers changes the pack'


def main():
    exe = Path(sys.argv[1]).resolve(strict=True)
    chosen = sys.argv[2:] or list(CASES)
    failed = 0
    for name in chosen:
        folder = Path(tempfile.mkdtemp(prefix='rut-gui-'))
        started = time.time()
        try:
            CASES[name](Desk(exe, folder))
            print(f'PASS {name} ({CASES[name].__doc__}) {time.time() - started:.1f} s', flush=True)
        except AssertionError as error:
            failed += 1
            print(f'FAIL {name} ({CASES[name].__doc__}): {str(error)[:1500]}', flush=True)
            if os.environ.get('KEEP_FAILED'):
                print('  kept', folder, flush=True)
                continue
        shutil.rmtree(folder, ignore_errors=True)
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
