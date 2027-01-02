"""RePackage worked through its window: lists, adding, settings and builds, with made files. Every result is read from disk.

    python tests/repackage_gui_cases.py EXE [CASE...]     all cases, or the ones named
"""

import json
import msvcrt
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from random import Random

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePackage/repackage/source'))
from smoke_test import Image, compiled_shader, model_files  # noqa: E402

import package_edit_tests  # noqa: E402
import package_save_tests  # noqa: E402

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
    """A picture without compression; no 2 parts of it are equal."""
    words = [124, 0x2100F, height, width, width * 4, 0, mips] + [0] * 11
    words += [32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, 0x1000, 0, 0, 0, 0]
    body = Random(seed).randbytes(4 * sum(max(1, width >> i) * max(1, height >> i) for i in range(mips)))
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


def listing(desk, files, name='case', version=8, **more):
    """A package list, as a person or another program writes it. `files` are paths in the asset folder or entries."""
    types = {'.dds': 'txtr', '.csv': 'dtbl', '.rpak': 'matl'}
    files = [f if isinstance(f, dict) else os.path.relpath(f, desk.assets) for f in files]
    rows = [f if isinstance(f, dict) else {'_type': types[Path(f).suffix], '_path': str(Path(f).with_suffix('.rpak')).replace('\\', '/')} for f in files]
    data = {'name': name, 'version': version, 'keepDevOnly': True, 'assetsDir': slashed(desk.assets), 'outputDir': slashed(desk.out)}
    return {**data, 'files': rows, **more}


def work(desk, data, end='done', *steps):
    """Open a list in a fresh window and build it. `end`: done, failed, or check when Build has to stay off.
    Returns what RUT said about it."""
    path = desk.folder / 'work.json'
    path.write_bytes(data if isinstance(data, bytes) else json.dumps(data).encode())
    shutil.rmtree(desk.workspace, ignore_errors=True)
    opened = [{'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}]
    if end == 'check':
        steps = [{'wait': 3}, {'wait': {'disabled': 'Build RPAK'}}, {'picture': 'problem'}, *steps]
    else:
        steps = [READY, {'click': 'Build RPAK'}, {'wait': {'job': {'tool': 'packing', 'state': end}}, 'timeout': 600}, READY, *steps]  # its process has ended too
    desk.drive(opened, *steps, {'close': True}, {'wait': {'closed': True}, 'timeout': 30})
    state = saved(desk.workspace / 'projects/packing-native/session.json')
    logs = ''.join(p.read_text(encoding='utf-8', errors='replace') for p in desk.workspace.rglob('job.log'))
    return '\n'.join([state.get('status', ''), *state.get('errors', []), *map(str, state.get('messages', [])), logs])


def pictures(desk, name):
    """The pixels of every texture in a pack, read by ReSearch."""
    out = desk.folder / f'read-{time.time_ns()}'
    done = subprocess.run([str(desk.exe), 'export', str(desk.out / f'{name}.rpak'), '--all', '--texture-format', 'dds', '--out', str(out)], capture_output=True, text=True)
    assert not done.returncode, done.stderr[-600:]
    found = [p.read_bytes() for p in out.rglob('*.dds')]
    shutil.rmtree(out)
    return found


def whole(desk, name, *sources):
    """Every source picture is in the pack with all its pixels."""
    bodies = [b[148 if b[84:88] == b'DX10' else 128 :] for b in pictures(desk, name)]
    assert sorted(bodies) == sorted(Path(s).read_bytes()[128:] for s in sources), [len(b) for b in bodies]


def drop(files, on='Add files'):
    return {'drop': {'files': [slashed(f) for f in files], 'on': on}}


def menu(bar, item):
    return [{'click': bar}, {'click': {'label': item}}]


def saved(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def entries(path):
    return sorted((e['_type'], e['_path']) for e in saved(path)['files'])


def save_as_is(path, **more):
    """As save_as, for a list that may have problems."""
    return save_as(path, **more)[:-1] + [{'wait': 1.5}]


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
def a_new_list_has_its_own_page(desk):
    """A1"""
    desk.drive(
        {'picture': 'start'}, {'click': 'New list'}, {'wait': {'text': 'This list is empty'}}, {'picture': 'empty'},
        {'click': 'Start page'}, {'wait': {'widget': 'New list'}}, {'expect': {'widget': 'New list'}},
        {'click': 'New list'}, {'wait': {'text': 'This list is empty'}}, drop(desk.textures(1)), READY, {'wait': {'text': '1 asset, '}},
    )  # fmt: skip


@case
def an_unsaved_list_is_asked_about(desk):
    """A2 A4"""
    files = desk.textures(3)
    other, kept = desk.folder / 'other.json', desk.folder / 'kept.json'
    ask = {'title': 'RePackage', 'text': 'unsaved changes'}
    desk.drive(
        drop(files[:1]), READY, save_as(other), {'keys': 'Ctrl+N'}, {'wait': {'gone': '1 asset, '}},
        drop(files[1:]), READY, {'wait': {'text': '2 assets, '}},
        {'keys': 'Ctrl+N'}, {'answer': {'button': 'Keep editing', **ask}}, {'expect': {'text': '2 assets, '}},
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(other)}},
        {'answer': {'button': 'Keep editing', **ask}}, {'expect': {'text': '2 assets, '}},
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(other)}}, {'answer': {'button': 'Save', **ask}},
        {'answer': {'path': slashed(kept)}}, {'wait': {'file': slashed(kept)}}, {'wait': {'gone': '2 assets, '}}, READY,
        {'wait': {'text': '1 asset, '}},
        drop(files[1:2]), READY, {'wait': {'text': '2 assets, '}},
        menu('Package', 'New list'), {'answer': {'button': 'Discard', **ask}}, {'wait': {'gone': '2 assets, '}},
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


@case
def compression_levels(desk):
    """E6 E7 E8"""
    table = 'title,value\n' + ''.join(f'row {i},{i * i}\n' for i in range(20000)) + 'string,int\n'
    files = [desk.put('datatable/big.csv', table.encode()), desk.put('texture/large.dds', dds(512, 512, 10)), *desk.textures(3)]
    sizes, plain = {}, None
    for level in (0, 1, 3, 19, 22, -5, -1):
        work(desk, listing(desk, files, compressLevel=level, createdTime='2026-01-01T00:00:00Z'))
        data = (desk.out / 'case.rpak').read_bytes()
        sizes[level] = len(data)
        out = desk.folder / f'level{level}'
        done = subprocess.run([str(desk.exe), 'export', str(desk.out / 'case.rpak'), '--all', '--out', str(out)], capture_output=True, text=True)
        assert not done.returncode, done.stderr[-600:]
        content = {p.name: p.read_bytes() for p in out.rglob('*') if p.is_file() and p.name != 'resource-export.json'}
        plain = plain or content
        assert content == plain and len(content) >= 5, level
        shutil.rmtree(out)
    assert all(size < sizes[0] / 2 for level, size in sizes.items() if level), sizes
    assert sizes[22] <= sizes[3] * 1.05, sizes
    for level in (-6, 23, 'high'):
        said = work(desk, listing(desk, files, compressLevel=level), 'failed')
        assert 'compressLevel' in said or 'compression' in said.lower(), said[-600:]


@case
def compression_for_titanfall_2(desk):
    """E9"""
    files = desk.textures(3)
    said = work(desk, listing(desk, files, version=7, compressLevel=3), 'done')
    whole(desk, 'case', *files)
    print('   ', len((desk.out / 'case.rpak').read_bytes()), said.strip().splitlines()[-1][:200])


@case
def streams(desk):
    """E10 E11 E12 E13 E14 E15 E16 E17 E18"""
    large, small = desk.put('texture/large.dds', dds(2048, 2048, 12)), desk.put('texture/small.dds', dds(1024, 1024, 11, seed=1))
    twin = desk.put('texture/twin.dds', Path(large).read_bytes())
    main, high = desk.out / 'case.starpak', desk.out / 'case.opt.starpak'
    names = {'streamFileMandatory': 'paks/Win64/case.starpak', 'streamFileOptional': 'paks/Win64/case.opt.starpak'}
    for version in (7, 8):
        shutil.rmtree(desk.out, ignore_errors=True)
        work(desk, listing(desk, [large, small], version=version, **names))
        whole(desk, 'case', large, small)
        assert main.stat().st_size > 256 * 256 * 4, (version, main.stat().st_size)
    assert high.stat().st_size > 2048 * 2048 * 4, 'the largest mip is not in the high resolution file'
    work(desk, listing(desk, [large, twin], **names))
    whole(desk, 'case', large, twin)
    assert high.stat().st_size < 2 * 2048 * 2048 * 4, 'equal pictures are stored twice'
    entry = {'_type': 'txtr', '_path': 'texture/large.rpak', '$disableStreaming': True}
    work(desk, listing(desk, [entry], **names))
    whole(desk, 'case', large)
    assert not main.exists() and not high.exists(), 'stream files of the build before are left: ' + str(list(desk.out.iterdir()))
    work(desk, listing(desk, [large], 'none'))
    whole(desk, 'none', large)
    own = {'streamFileMandatory': 'paks/Win64/own_a.starpak', 'streamFileOptional': 'paks/Win64/own_b.starpak'}
    shutil.rmtree(desk.out)
    work(desk, listing(desk, [large], **own))
    assert {p.name for p in desk.out.glob('*.starpak')} == {'own_a.starpak', 'own_b.starpak'}, list(desk.out.iterdir())
    whole(desk, 'case', large)


@case
def own_identity(desk):
    """E20"""
    files = desk.textures(2)
    work(desk, listing(desk, [{'_type': 'txtr', '_path': 'texture/case/t0000.rpak', '$guid': '0x1122334455667788'}, files[1]]))
    assert '0x1122334455667788' in json.dumps(desk.listed('case')).lower()
    twins = [{'_type': 'txtr', '_path': f'texture/case/t000{i}.rpak', '$guid': '0x1122334455667788'} for i in range(2)]
    said = work(desk, listing(desk, twins), 'check')  # C11
    assert 'guid' in said.lower() or 'same' in said.lower(), said


@case
def names_that_clash_by_case(desk):
    """C12"""
    desk.textures(1)
    rows = [{'_type': 'txtr', '_path': p} for p in ('texture/case/t0000.rpak', 'Texture\\Case\\T0000.rpak')]
    said = work(desk, listing(desk, rows), 'check')
    print('   ', said.strip()[:200])


@case
def package_names(desk):
    """C15"""
    files = desk.textures(1)
    for name in ('a', 'n' * 120):
        work(desk, listing(desk, files, name))
        whole(desk, name, *files)
    for name in ('n' * 121, 'CON', 'größe', 'a.b', '', 'a/b', '..'):
        said = work(desk, listing(desk, files, name), 'check')
        assert 'name' in said.lower(), (name, said)


@case
def the_shown_assets_are_selected_and_removed(desk):
    """B13 B15"""
    files = [*desk.textures(12), *(desk.put(f'datatable/d{i}.csv', b'a\n%d\nint\n' % i) for i in range(3))]
    path = desk.folder / 'left.json'
    find = lambda text: {'type': {'into': {'id': '##pk-filter'}, 'text': text}}  # noqa: E731
    plate = lambda n: {'contains': f't{n:04}', 'kind': 'widget'}  # noqa: E731
    desk.drive(
        drop(files), READY, find('t000'), *menu('Select', 'Select all'), *menu('Assets', 'Remove selected'), READY, find(''),
        {'wait': {'text': 't0010'}}, save_as(path),
    )  # fmt: skip
    assert entries(path) == sorted([('txtr', f'texture/case/t{i:04}.rpak') for i in (10, 11)] + [('dtbl', f'datatable/d{i}.rpak') for i in range(3)])
    assert all(Path(f).is_file() for f in files)
    desk.drive({'click': plate(10)}, {'keys': 'Delete'}, READY, {'right_click': plate(11)}, {'click': 'Remove from package'}, READY,
               save_as(path, overwrite=True))  # fmt: skip
    assert entries(path) == [('dtbl', f'datatable/d{i}.rpak') for i in range(3)], entries(path)
    desk.drive(*menu('Select', 'Select all'), {'keys': 'Delete'}, {'wait': 2}, {'expect': {'no_text': 'Error'}})
    assert not saved(desk.workspace / 'projects/packing-native/session.json')['entries']


@case
def the_list_is_edited_as_text(desk):
    """C18"""
    path, again = desk.folder / 'text.json', desk.folder / 'again.json'
    data = listing(desk, desk.textures(2))
    path.write_text(json.dumps(data), encoding='utf-8')
    session = desk.workspace / 'projects/packing-native/session.json'

    def edit(text):
        return [{'click': [1304, 287]}, {'clipboard': text},
                {'click': [1410, 500]}, {'keys': 'Ctrl+A'}, {'keys': 'Ctrl+V'}, {'click': 'Apply'}, {'wait': 2}]  # fmt: skip

    good = json.dumps({**data, 'name': 'from_text', 'files': data['files'][:1], 'compressLevel': 3}, indent=2)
    desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}, READY, {'click': 'Advanced'},
               edit(good.replace('"files":', '"files"')), {'picture': 'broken'}, {'list': {}})  # fmt: skip
    assert len(saved(session)['entries']) == 2 and saved(session)['name'] == 'case'
    desk.drive({'click': 'Advanced'}, edit(good), READY, {'picture': 'applied'}, save_as(again))
    result = saved(again)
    assert (result['name'], result['compressLevel'], len(result['files'])) == ('from_text', 3, 1), result


@case
def linked_files_are_found(desk):
    """C1 C6"""
    shutil.copytree(EXAMPLES / 'links', desk.assets, dirs_exist_ok=True)
    material, lost = desk.assets / 'material/tutorial/crate.json', desk.assets / 'texture/tutorial/crate_nml.dds'
    held = lost.read_bytes()
    lost.unlink()
    path = desk.folder / 'linked.json'
    desk.drive(drop([material]), {'wait': 2}, {'click': {'text': 'Find linked files', 'nth': 1}}, {'wait': 2}, {'picture': 'one-lost'}, {'list': {}}, save_as_is(path))
    assert [e for e in entries(path) if e[0] == 'txtr'] == [('txtr', 'texture/tutorial/crate_col.rpak')], entries(path)
    lost.write_bytes(held)
    desk.drive({'click': {'text': 'Find linked files', 'nth': 1}}, {'wait': 2}, {'click': {'text': 'Find linked files', 'nth': 1}}, {'wait': 2}, {'picture': 'found'}, save_as_is(path, overwrite=True))
    assert [e for e in entries(path) if e[0] == 'txtr'] == [('txtr', f'texture/tutorial/crate_{n}.rpak') for n in ('col', 'nml')], entries(path)


@case
def other_files_are_named(desk):
    """B4 B17 I2 I7"""
    files = desk.textures(2)
    strange = [desk.put(f'other/thing{end}', b'VBSP' + bytes(60)) for end in ('.bsp', '.vtf', '.mdl', '.wav', '.png', '.vpk')]
    path = desk.folder / 'other.json'
    session = desk.workspace / 'projects/packing-native/session.json'
    desk.drive(drop([desk.assets]), {'wait': 2}, {'picture': 'folder'}, save_as_is(path))
    assert entries(path) == [('txtr', f'texture/case/t{i:04}.rpak') for i in range(2)], entries(path)
    for one in strange:
        desk.drive(drop([one]), {'wait': 1.5}, {'picture': Path(one).suffix[1:]})
        state = saved(session)
        said = ' '.join(map(str, [state.get('status'), *state.get('messages', []), *state.get('errors', [])]))
        print('   ', Path(one).suffix, '|', said[:230])
        assert len(state['entries']) == len(files) and 'thing' in said, said
    desk.drive({'click': 'TF|2'}, {'wait': 2}, {'picture': 'other-game'}, {'click': 'Apex Season 3'}, READY, save_as(path, overwrite=True))
    assert saved(path)['version'] == 8 and len(entries(path)) == 2


@case
def a_changed_source_is_seen(desk):
    """B11 C13"""
    files = desk.textures(2)
    path = desk.folder / 'seen.json'
    data = listing(desk, files)
    path.write_text(json.dumps(data), encoding='utf-8')
    desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}, READY, {'expect': {'text': '4 x 4'}})  # fmt: skip
    Path(files[0]).write_bytes(dds(64, 32))
    desk.drive({'click': 'Check'}, {'wait': 2}, {'wait': {'text': '64 x 32'}}, {'picture': 'changed'})
    data['files'][1]['_path'] = data['files'][0]['_path']
    said = work(desk, data, 'check')
    print('   ', said[:300])
    assert 't0000' in said, said


@case
def damaged_lists(desk):
    """J13"""
    files = desk.textures(2)
    good = listing(desk, files)
    text = json.dumps(good)
    work(desk, b'\xef\xbb\xbf' + text.encode())
    whole(desk, 'case', *files)
    broken = {
        'cut': text[: len(text) // 2].encode(), 'empty': b'', 'utf16': text.encode('utf-16'), 'list': b'[]', 'number': b'1',
        'files': json.dumps({**good, 'files': 'x'}).encode(), 'null': json.dumps({**good, 'files': [None]}).encode(),
        'type': json.dumps({**good, 'files': [{'_type': 5, '_path': 7}]}).encode(),
        'twice': text.replace('"name": "case"', '"name": "a", "name": "case"').encode(),
        'version': json.dumps({**good, 'version': '8'}).encode(),
    }  # fmt: skip
    first = desk.folder / 'good.json'
    first.write_text(text, encoding='utf-8')
    for name, content in broken.items():
        path = desk.folder / f'{name}.json'
        path.write_bytes(content)
        shutil.rmtree(desk.workspace, ignore_errors=True)
        desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(first)}}, READY, {'wait': {'text': '2 assets, '}}, {'keys': 'Ctrl+O'},
                   {'answer': {'path': slashed(path)}}, {'wait': 3}, {'picture': name}, {'close': True}, {'wait': {'closed': True}, 'timeout': 30})  # fmt: skip
        state = saved(desk.workspace / 'projects/packing-native/session.json')
        print('   ', name, len(state['entries']), '|', state.get('status', '')[:160], '|', str(state.get('errors'))[:160])


@case
def long_and_foreign_source_paths(desk):
    """J16"""
    files = [desk.put('texture/' + '/'.join(['a folder with a long name'] * 9) + f'/{"x" * 40}.dds', dds(4, 4, seed=1)), desk.put('texture/größe 名前/ü.dds', dds(4, 4, seed=2))]
    assert len(files[0]) > 260
    desk.drive(drop(files), {'wait': 1}, READY, desk.names('long'), {'click': 'Build RPAK'}, BUILT)
    whole(desk, 'long', *files)


@case
def failed_build_keeps_the_old_pack(desk):
    """K6 J15"""
    files = [desk.put('texture/large.dds', dds(1024, 1024, 11)), *desk.textures(2)]
    names = {'streamFileMandatory': 'paks/Win64/case.starpak'}
    work(desk, listing(desk, files, **names))
    before = {p.name: p.read_bytes() for p in desk.out.iterdir()}
    whole_file = Path(files[0]).read_bytes()
    Path(files[0]).write_bytes(whole_file[: len(whole_file) // 2])
    said = work(desk, listing(desk, files, **names), 'failed')
    assert 'texture/large' in said, said[-600:]
    assert {p.name: p.read_bytes() for p in desk.out.iterdir()} == before
    Path(files[0]).write_bytes(whole_file)
    with open(files[1], 'rb+') as held:
        msvcrt.locking(held.fileno(), msvcrt.LK_NBLCK, 1000)
        said = work(desk, listing(desk, files, **names), 'check')
        held.seek(0)
        msvcrt.locking(held.fileno(), msvcrt.LK_UNLCK, 1000)
    print('   ', said.strip().splitlines()[0][:300])
    assert {p.name: p.read_bytes() for p in desk.out.iterdir()} == before
    old = desk.out / 'case.rpak'
    os.chmod(old, 0o444)
    said = work(desk, listing(desk, files, **names), 'failed')  # K8
    os.chmod(old, 0o666)
    print('   ', said.strip().splitlines()[0][:300])
    assert {p.name: p.read_bytes() for p in desk.out.iterdir()} == before


@case
def two_windows_build_at_once(desk):
    """K9 K10"""
    files = desk.textures(300)
    other = Desk(desk.exe, desk.folder / 'other')
    with ThreadPoolExecutor(2) as pool:
        for name in ('case', 'second'):
            other.assets, other.out = desk.assets, desk.out
            jobs = [pool.submit(work, d, listing(desk, files, n, compressLevel=19)) for d, n in ((desk, 'case'), (other, name))]
            ends = [job.exception() for job in jobs]
            print('   ', name, [str(e)[:300] for e in ends if e])
            assert not all(ends)
            for made in {'case', name}:
                whole(desk, made, *files)


@case
def stopping_a_build(desk):
    """K3 K4"""
    rng = Random(4)
    lines = [f'{rng.getrandbits(64):x},{i}' for i in range(60000)]
    files = [desk.put(f'datatable/t{k}.csv', ('a,b\n' + '\n'.join(lines[k:]) + '\nstring,int\n').encode()) for k in range(60)]
    work(desk, listing(desk, files[:1]))
    before = {p.name: p.read_bytes() for p in desk.out.iterdir()}
    path = desk.folder / 'slow.json'
    path.write_text(json.dumps(listing(desk, files, compressLevel=22)), encoding='utf-8')
    for stop in ([*menu('Package', 'Cancel build'), {'wait': {'text': 'Build cancelled'}},
                  {'wait': {'job': {'tool': 'packing', 'state': 'cancelled'}}, 'timeout': 30}, READY, {'picture': 'cancelled'}],
                 [{'close': True}, {'answer': {'button': 'Close', 'title': 'Jobs are not finished'}}, {'wait': {'closed': True}, 'timeout': 30}]):  # fmt: skip
        shutil.rmtree(desk.workspace)
        desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1}, READY, {'click': 'Build RPAK'}, {'wait': 1}, stop)
        time.sleep(3)
        assert {p.name: p.read_bytes() for p in desk.out.iterdir()} == before, list(desk.out.iterdir())
        running = subprocess.run(['wmic', 'process', 'where', "name='RePackage.exe'", 'get', 'CommandLine'], capture_output=True, text=True).stdout if shutil.which('wmic') else ''
        assert desk.folder.name not in running, running


@case
def a_key_works_again_after_its_dialog(desk):
    """A3 again with the keyboard: the key that opened a dialog is let go while the dialog has the keyboard."""
    path = desk.folder / 'keys.json'
    path.write_text(json.dumps(listing(desk, desk.textures(2))), encoding='utf-8')
    opened = [{'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}, READY]
    desk.drive(opened, opened)


@case
def thousands_of_assets(desk):
    """K1"""
    files = [desk.put(f'texture/many/s{i // 100:03}/t{i:05}.dds', dds(4, 4, seed=i)) for i in range(5000)]
    report = desk.drive(drop([desk.assets / 'texture']), {'wait': {'text': '5000 assets, '}, 'timeout': 300}, READY, desk.names('many'),
                        {'wheel': {'on': [800, 500], 'up': -30}}, {'picture': 'scrolled'}, {'click': 'Build RPAK'}, BUILT)  # fmt: skip
    whole(desk, 'many', *files)
    print('   ', [(s['step'], s['ms']) for s in report['steps'] if s['ms'] > 1500][:8] if 'steps' in report else list(report))


def links(desk):
    """The example material with its 2 textures, opened as a list, the material last."""
    shutil.copytree(EXAMPLES / 'links', desk.assets, dirs_exist_ok=True)
    texture = [slashed(p) for p in sorted((desk.assets / 'texture').rglob('*.dds'))]
    material = next((desk.assets / 'material').rglob('*.json'))
    rows = [{'_type': 'matl', '_path': os.path.relpath(material, desk.assets).replace('\\', '/').replace('.json', '.rpak')}]
    path = desk.folder / 'links.json'
    path.write_text(json.dumps({**listing(desk, texture), 'files': listing(desk, texture)['files'] + rows}), encoding='utf-8')
    return texture, material, [{'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}, {'wait': {'gone': 'Working'}}]


@case
def an_asset_gets_another_path(desk):
    """B10 C8"""
    texture, material, opened = links(desk)
    path = desk.folder / 'renamed.json'
    plate = {'contains': 'crate_col', 'kind': 'widget'}
    desk.drive(opened, {'click': plate}, {'expect': {'text': 'Used by'}}, {'click': {'id': 'repackage.asset_path'}}, {'keys': 'Ctrl+A'},
               {'clipboard': 'texture/renamed/new_col.rpak'}, {'keys': 'Ctrl+V'}, {'keys': 'Enter'}, {'wait': 2}, {'picture': 'renamed'}, save_as(path), desk.names('renamed'), {'click': 'Build RPAK'}, BUILT)  # fmt: skip
    assert ('txtr', 'texture/renamed/new_col.rpak') in entries(path)
    packed = [b[148:] for b in pictures(desk, 'renamed')]
    for s in texture:
        pixels = bytearray(Path(s).read_bytes()[128:])
        pixels[0::4], pixels[2::4] = pixels[2::4], pixels[0::4]  # The source is BGRA, the pack RGBA.
        assert bytes(pixels) in packed, s
    found = desk.listed('renamed')['assets']
    textures = {r['guid'] for r in found if r['type'] == 'txtr'}
    used = next(r for r in found if r['type'] == 'matl')['dependencies']
    assert len(textures) == 3 and set(used[-2:]) <= textures, 'the material lost a texture'


@case
def an_asset_is_packed_another_way(desk):
    """B7 B9"""
    files = desk.textures(1)
    raw, back = desk.folder / 'raw.json', desk.folder / 'back.json'
    plate = {'contains': 't0000', 'kind': 'widget'}
    kind = {'id': 'repackage.asset_type'}
    before = Path(files[0]).read_bytes()
    desk.drive(drop(files), READY, desk.names('raw'), {'click': plate}, {'click': kind}, {'click': 'Pack the file unchanged'}, {'wait': 2}, READY,
               save_as(raw), {'click': 'Build RPAK'}, BUILT, {'click': 'Back to assets'}, {'click': plate}, {'click': kind}, {'click': 'Detect it from the file'}, {'wait': 2}, READY, save_as(back))  # fmt: skip
    assert [e['_type'] for e in saved(raw)['files']] == ['wrap'] and [e['_type'] for e in saved(back)['files']] == ['txtr']
    assert Path(files[0]).read_bytes() == before and [r['type'].strip() for r in desk.listed('raw')['assets']] == ['wrap']
    desk.drive({'click': 'TF|2'}, {'wait': 2}, {'click': plate}, {'click': kind}, {'wait': 0.5}, {'expect': {'no_text': 'Pack the file unchanged'}})


@case
def extra_settings_are_applied(desk):
    """C14"""
    files = desk.textures(1)
    path = desk.folder / 'set.json'
    plate = {'contains': 't0000', 'kind': 'widget'}

    def fields(text):
        return [{'click': plate}, {'click': 'Extra settings'}, {'wait': 0.5}, {'picture': 'fields'}, {'clipboard': text}, {'click': [1390, 690]},
                {'keys': 'Ctrl+A'}, {'keys': 'Ctrl+V'}, {'click': 'Apply settings'}, {'wait': 2}]  # fmt: skip

    desk.drive(drop(files), READY, desk.names('set'), fields('{"$guid": "0x1122334455667788"}'), READY, save_as(path), {'click': 'Build RPAK'}, BUILT)
    assert saved(path)['files'][0]['$guid'] == '0x1122334455667788'
    assert int(desk.listed('set')['assets'][0]['guid'], 16) == 0x1122334455667788


@case
def the_packer_is_chosen(desk):
    """C17"""
    files = desk.textures(1)
    data = listing(desk, files, repackageExe='C:/nowhere/RePackage.exe')
    print('   ', work(desk, data, 'check')[:300])


@case
def a_picture_is_exported(desk):
    """D4 D5"""
    import zlib

    name = desk.put('texture/case/wide.dds', dds(48, 20, seed=9))
    target = desk.folder / 'wide.png'
    desk.drive(drop([name]), READY, {'click': {'contains': 'wide', 'kind': 'widget'}}, {'wait': 1}, {'click': [1180, 266]}, {'click': 'PNG of mip 0'},
               {'answer': {'path': slashed(target)}}, {'wait': {'file': slashed(target)}, 'timeout': 20}, {'wait': 1})  # fmt: skip
    data, at, packed = target.read_bytes(), 8, b''
    while at < len(data):
        size, tag = struct.unpack_from('>I4s', data, at)
        if tag == b'IHDR':
            width, height, _, colour = struct.unpack_from('>IIBB', data, at + 8)
        packed += data[at + 8 : at + 8 + size] if tag == b'IDAT' else b''
        at += 12 + size
    step = {2: 3, 6: 4}[colour]
    lines, body, above = zlib.decompress(packed), bytearray(), bytes(width * step)
    for y in range(height):
        kind, row = lines[y * (width * step + 1)], bytearray(lines[y * (width * step + 1) + 1 :][: width * step])
        for x in range(len(row)):
            a, b, c = row[x - step] if x >= step else 0, above[x], above[x - step] if x >= step else 0
            near = min((a, b, c), key=lambda v: abs(a + b - c - v))
            row[x] = (row[x] + (0, a, b, (a + b) // 2, near)[kind]) & 255
        body += row
        above = row
    source = Path(name).read_bytes()[128:]
    assert (width, height) == (48, 20)
    wrong = sum(body[i * step : i * step + 3] != source[i * 4 : i * 4 + 3] for i in range(width * height))
    assert not wrong, f'{wrong} pixels differ'


@case
def texture_bytes_without_a_name_stay(desk):
    """B6: what the header keeps after its mip counts comes back through a DDS with its settings."""
    kept = list(range(3, 16))
    folder, name = desk.assets / 'texture/case', desk.put('texture/case/kept.dds', dds(64, 64, mips=7))
    Path(name).with_suffix('.json').write_text(json.dumps({'mipInfo': kept}))
    packs = []
    for turn in ('first', 'second'):
        desk.drive(drop([folder.parents[1]]), READY, desk.names(turn), built(desk, turn))
        pack = (desk.out / f'{turn}.rpak').read_bytes()
        assert bytes(kept) in pack, turn
        packs.append(pack[pack.index(bytes(kept)) - 35 :][:48])
        out = desk.folder / f'read-{turn}'
        done = subprocess.run([str(desk.exe), 'export', str(desk.out / f'{turn}.rpak'), '--all', '--texture-format', 'dds', '--out', str(out)],
                              capture_output=True, text=True)
        assert not done.returncode, done.stderr[-600:]
        made = [p for p in out.rglob('*.dds')]
        assert len(made) == 1 and json.loads(made[0].with_suffix('.json').read_text())['mipInfo'] == kept
        shutil.rmtree(folder.parents[1])
        shutil.copytree(out, folder.parents[1])
        shutil.rmtree(desk.workspace, ignore_errors=True)
    assert packs[0][16:] == packs[1][16:], 'the header changed'


@case
def the_packer_ends_by_itself(desk):
    """K5"""
    files = [desk.put(f'texture/case/big{i}.dds', dds(2048, 2048, seed=i)) for i in range(4)]
    path = desk.folder / 'work.json'
    path.write_text(json.dumps(listing(desk, files, 'ended', compressLevel=22)), encoding='utf-8')
    shot = "Get-CimInstance Win32_Process -Filter \"Name='RePackage.exe'\" | Where-Object { $_.CommandLine -like '*%s*' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force; $_.ProcessId }" % desk.folder.name
    with ThreadPoolExecutor(1) as pool:

        def stop():
            until = time.time() + 60
            while time.time() < until:
                if subprocess.run(['powershell.exe', '-NoProfile', '-Command', shot], capture_output=True, text=True).stdout.strip():
                    return True
            return False

        stopped = pool.submit(stop)
        opened = [{'keys': 'Ctrl+O'}, {'answer': {'path': slashed(path)}}, {'wait': 1.5}, READY]
        desk.drive(opened, {'click': 'Build RPAK'}, {'wait': {'job': {'tool': 'packing', 'state': 'failed'}}, 'timeout': 300}, {'wait': 2}, {'picture': 'ended'})
        assert stopped.result(), 'the packer was never seen'
    state = saved(desk.workspace / 'projects/packing-native/session.json')
    print('   ', state.get('status'), state.get('errors'))
    assert not list(desk.out.iterdir()) and len(state['entries']) == 4
    data = listing(desk, desk.textures(1), 'next')
    work(desk, data)
    assert len(desk.listed('next')['assets']) == 1


@case
def finished_and_foreign_files(desk):
    """E25 I1 I3"""
    files = [desk.put('a/pack.rpak', b'RPak' + bytes(300)), desk.put('a/pack.starpak', b'SRPk' + bytes(300)), desk.put('a/fx.efct', bytes(64)), desk.put('a/fx.rpsk', bytes(64)), desk.put('a/fx.pcf', b'<!-- dmx encoding binary 2 format pcf 1 -->\n\0' + bytes(9))]
    session = desk.workspace / 'projects/packing-native/session.json'
    for one in files:
        desk.drive(drop([one]), {'wait': 1.5}, {'picture': Path(one).suffix[1:]})
        state = saved(session)
        said = ' '.join(map(str, [state.get('status'), *state.get('messages', []), *state.get('errors', [])]))
        print('   ', Path(one).suffix, '|', len(state['entries']), said[:230])


@case
def files_are_added_through_the_dialog(desk):
    """B1 B2 B3 B16 A1 A6"""
    files = [*desk.textures(5), *(desk.put(f'datatable/d{i}.csv', b'a\n%d\nint\n' % i) for i in range(4)), desk.put('settings/plain.txt', b'text')]
    path = desk.folder / 'added.json'
    fixed = '2026-01-01T00:00:00Z'
    desk.drive({'click': 'Add files'}, {'answer': {'path': files[0]}}, READY, {'wait': {'text': '1 asset, '}},
               menu('Assets', 'Add files...'), {'answer': {'paths': files[1:5]}}, READY, {'wait': {'text': '5 assets, '}}, drop(files[5:9]), READY,
               {'wait': {'text': '9 assets, '}}, menu('Assets', 'Add files unchanged...'), {'answer': {'path': files[9]}}, READY,
               {'wait': {'text': '10 assets, '}}, desk.names('order'), {'keys': 'Ctrl+S'}, {'answer': {'path': slashed(path)}},
               {'wait': {'file': slashed(path)}})  # fmt: skip
    data = saved(path)
    assert len(data['files']) == 10 and len(set(entries(path))) == 10 and entries(path)[-1][0] == 'wrap', data
    packs = []
    for order in (data['files'], data['files'][::-1]):
        work(desk, {**data, 'assetsDir': slashed(desk.assets), 'outputDir': slashed(desk.out), 'files': order, 'createdTime': fixed})
        packs.append(sorted((a['guid'], a['type'], str(a['dependencies'])) for a in desk.listed('order')['assets']))
    assert packs[0] == packs[1] and len(packs[0]) == 10


@case
def commands_are_found_by_name(desk):
    """B18 D8 D9"""
    files = desk.textures(2)

    def find(name):
        return [{'keys': 'F3'}, {'wait': 0.3}, {'clipboard': name}, {'keys': 'Ctrl+V'}, {'wait': 0.5}, {'keys': 'Enter'}, {'wait': 0.5}]

    path = desk.folder / 'found.json'
    desk.drive(drop(files), READY, desk.names('found'), {'click': [800, 860]}, find('Select all assets'), {'keys': 'Escape'}, find('Save list'), {'answer': {'path': slashed(path)}},
               {'wait': {'file': slashed(path)}}, find('Show Advanced'), {'expect': {'text': 'Live'}}, {'picture': 'advanced'},
               {'click': [800, 860]}, {'keys': 'Tab'}, {'wait': 0.5}, {'expect': {'widget': {'id': 'repackage.package.name'}}},
               {'right_click': {'contains': 't0001', 'kind': 'widget'}}, {'click': 'Copy asset path'}, {'expect': {'clipboard': 'texture/case/t0001.rpak'}},
               menu('Package', 'RePackage guide'), {'wait': 0.5}, {'picture': 'guide'}, {'keys': 'Escape'}, menu('Package', 'Credits'), {'wait': 0.5},
               {'picture': 'credits'}, {'keys': 'Escape'}, find('Build RPAK'), BUILT, {'expect': {'text': 'Last build'}},
               {'click': 'Show build log'}, {'wait': 0.5}, {'picture': 'log'})  # fmt: skip
    assert len(saved(path)['files']) == 2 and len(desk.listed('found')['assets']) == 2


@case
def the_table_shows_the_assets(desk):
    """D2 D3 D7 B12"""
    files = [*desk.textures(3), *(desk.put(f'datatable/d{i}.csv', b'a\n%d\nint\n' % i) for i in range(2))]
    desk.put('texture/case/not_added.dds', dds(4, 4, seed=77))
    path = desk.folder / 'table.json'
    desk.drive(drop(files), READY, {'click': 'Table'}, {'wait': 0.5}, {'picture': 'table'}, {'click': 'Asset path'}, {'wait': 0.5}, {'click': 'Asset path'},
               {'wait': 0.5}, {'picture': 'sorted'}, {'click': {'id': '##missing'}}, {'wait': 1}, {'picture': 'on-disk'}, {'list': {}}, save_as(path))  # fmt: skip


@case
def own_stream_names_stay(desk):
    """C19"""
    files = desk.textures(1)
    path, first = desk.folder / 'own.json', desk.folder / 'work.json'
    first.write_text(json.dumps(listing(desk, files, streamFileMandatory='paks/Win64/mine.starpak', streamFileOptional='paks/Win64/case.opt.starpak')), encoding='utf-8')
    desk.drive({'keys': 'Ctrl+O'}, {'answer': {'path': slashed(first)}}, {'wait': 1.5}, READY, desk.names('second'), {'wait': 1}, save_as(path))
    now = saved(path)
    assert (now['streamFileMandatory'], now['streamFileOptional']) == ('paks/Win64/mine.starpak', 'paks/Win64/second.opt.starpak'), now


@case
def client_and_developer_data_are_left_out(desk):
    """E19"""
    files = [*desk.textures(2), desk.put('datatable/d.csv', b'a\n1\nint\n')]
    kinds = lambda: sorted(a['type'].strip() for a in desk.listed('case')['assets'])  # noqa: E731
    work(desk, listing(desk, files))
    assert kinds() == ['dtbl', 'txtr', 'txtr'], kinds()
    work(desk, listing(desk, files, keepClientOnly=False))
    assert kinds() == ['dtbl'], kinds()
    names = []
    for keep in (True, False):
        work(desk, listing(desk, files[:2], version=7, keepDevOnly=keep))
        assert kinds() == ['txtr', 'txtr'], kinds()
        names.append(b't0000' in (desk.out / 'case.rpak').read_bytes())
    assert names == [True, False], names


@case
def the_case_is_empty_when_nothing_matches(desk):
    """D1"""
    files = [*desk.textures(3), desk.put('datatable/d.csv', b'a\n1\nint\n')]
    find = lambda text: [{'click': {'id': '##pk-filter'}}, {'keys': 'Ctrl+A'}, {'clipboard': text}, {'keys': 'Ctrl+V'}, {'wait': 1}]  # noqa: E731
    path = desk.folder / 'case.json'
    desk.drive(drop(files), READY, {'click': 'Case'}, {'wait': 0.5}, {'picture': 'all'}, find('nothing is named so'), {'picture': 'none'},
               {'click': 'Table'}, {'wait': 0.5}, {'click': 'Case'}, {'wait': 0.5}, find('t0001'), {'picture': 'one'}, desk.names('case'), save_as(path))  # fmt: skip
    assert len(saved(path)['files']) == 4


def ruip(transforms=2):
    """A Titanfall 2 RUI as ReSearch exports it: text defaults, 1 argument, 1 style, all 3 kinds of render job, a curve."""
    texts = b'first\0second\0'
    values = struct.pack('<2Q4f', 0, 6, 1, 2, 3, 4)
    program = bytes([1, 1, 0, 0, 3, 1, *range(10)])
    parts = {
        8: b'case\0',
        72: b'label\0',
        80: struct.pack('<9H', *range(1, 10)),
        88: struct.pack('<2B3H', 1, 0, 0, 0, 0x1234),
        96: bytes(range(52)),
        104: b''.join(struct.pack('<H', kind) + bytes([kind + 1]) * (size - 2) for kind, size in enumerate((18, 42, 26))),
        112: struct.pack('<I2H', 2, 1, 1) + struct.pack('<6f', *range(6)),
        120: program,
        128: values,
        136: texts,
        144: struct.pack('<2H', 0, 8),
    }
    head = bytearray(160)
    struct.pack_into('<4s2H', head, 0, b'RUIP', 1, 30)
    struct.pack_into('<4f', head, 16, 128, 64, 1 / 128, 1 / 64)
    struct.pack_into('<11H', head, 32, len(values), len(values) + 8, 1, 3 + transforms, 3, 1, 1, 1, len(program), 5, 2)
    struct.pack_into('<3I', head, 56, 6, len(parts[104]), len(parts[112]))
    struct.pack_into('<Q', head, 152, len(texts))
    body = b''
    for field, data in parts.items():
        struct.pack_into('<Q', head, field, 160 + len(body))
        body += data
    return bytes(head) + body


@case
def titanfall_2_widgets(desk):
    """F32 G32 H14"""
    source = ruip()
    path = desk.put('ui/case.ruip', source)
    kept = desk.folder / 'ui.json'
    desk.drive(drop([path]), {'click': 'TF|2'}, READY, desk.names('widget'), save_as(kept), {'click': 'Build RPAK'}, BUILT, {'picture': 'built'})
    assert entries(kept) == [('ui', 'ui/case.rpak')]
    told = saved(desk.workspace / 'projects/packing-native/session.json')['messages']
    assert any('widget.dll beside this pack' in m for m in told), told
    pack = desk.out / 'widget.rpak'
    assert struct.unpack_from('<2H', pack.read_bytes(), 4) == (7, 1), 'the pack says that it has a DLL'
    out = desk.folder / 'again'
    subprocess.run([str(desk.exe), 'export', str(pack), '--all', '--out', str(out)], check=True, capture_output=True)
    (again,) = [p.read_bytes() for p in out.rglob('*.ruip')]
    # The transform program is the last table of its page there, so zeros may follow it.
    size = struct.unpack_from('<H', source, 48)[0]
    more = struct.unpack_from('<H', again, 48)[0] - size
    at = struct.unpack_from('<Q', again, 120)[0] + size
    assert 0 <= more < 16 and again[at : at + more] == bytes(more)
    again = bytearray(again[:at] + again[at + more :])
    struct.pack_into('<H', again, 48, size)
    for field in (128, 136, 144):
        struct.pack_into('<Q', again, field, struct.unpack_from('<Q', again, field)[0] - more)
    assert bytes(again) == source
    for field, value, said in ((6, 39, 'version 30'), (44, 3, 'argument-slot'), (56, 1 << 20, 'argument names')):
        broken = bytearray(source)
        struct.pack_into('<I' if value > 65535 else '<H', broken, field, value)
        desk.put('ui/case.ruip', bytes(broken))
        error = work(desk, saved(kept), 'failed')
        assert said in error and 'ui/case' in error, error[-500:]
    assert 'cannot be packed for the chosen game' in work(desk, {**saved(kept), 'version': 8}, 'check')


@case
def files_that_do_not_belong_together(desk):
    """J10 J14"""
    studio, group, physics = model_files([10, 20])
    model = desk.put('mdl/one.rmdl', studio)
    desk.put('mdl/one.phy', physics)
    data = listing(desk, [{'_type': 'mdl_', '_path': 'mdl/one.rmdl'}], streamFileMandatory='paks/Win64/case.starpak')
    for other, end, said in (
        (group, 'done', ''),
        (model_files([10])[1], 'failed', 'it has 1 meshes and the model has 2'),
        (model_files([10, 21])[1], 'failed', 'mesh 1 has 21 vertices and the model has 20'),
        (model_files([10, 20], palette=(0, 9))[1], 'failed', 'it uses bone 9 and the model has 4'),
    ):
        Path(model).with_suffix('.vg').write_bytes(other)
        told = work(desk, data, end)
        assert said in told and ('one.vg' in told or not said) and 'made for another version' not in told, told[-600:]
    Path(model).with_suffix('.vg').write_bytes(group)
    desk.put('mdl/one.phy', bytes(80))
    assert 'is not a PHY file' in work(desk, data, 'failed')
    desk.put('mdl/one.phy', model_files([10, 20], checksum=0x52)[2])
    assert 'one.phy was made for another version of its model' in work(desk, data)


@case
def a_damaged_shader(desk):
    """F28"""
    code = bytearray(compiled_shader(bytes(range(32))))
    head = b'MSW\3\0' + bytes([1, 0, 0, 0, 0, 0, 0, 1]) + bytes(8) + struct.pack('<2I16x', len(code), 24)
    data = listing(desk, [{'_type': 'shdr', '_path': 'shader/one.rpak'}])
    desk.put('shader/one.msw', head + bytes(code))
    work(desk, data)
    code[-1] ^= 1
    desk.put('shader/one.msw', head + bytes(code))
    told = work(desk, data, 'failed')
    assert 'does not fit its checksum' in told and 'shader/one' in told, told[-600:]


def small_files():
    """1 file of each type that is saved as JSON, the way ReSearch writes it."""
    numbers = 'pixelScaleX1 pixelScaleX2 pixelScaleY brightness contrast waveOffset waveScale waveSpeed wavePeriod bloomAdd pixelFlicker'
    head = {'schema': 'resource-companion-v1', 'guid': '0x1111111111111111'}
    return {
        'rlcd': {**head, 'type': 'rlcd', 'version': 0, 'data': {**dict.fromkeys(numbers.split(), 0.5), 'doBloomLuminance': False}},
        'txls': {**head, 'type': 'txls', 'version': 1, 'guid': '0x2222222222222222',
                 'data': {'columns': ['Index', 'Name', 'GUID'], 'rows': [['0', 'case_a', '0x000000000000000a'], ['1', 'case_b', '0x000000000000000b']]}},
        'rson': {'schema': 'resource-structured-asset-v1', 'asset_type': 'rson', 'version': 1, 'guid': '0x3333333333333333', 'data': ['one', 'two']},
        'mt4a': {'_type': 'mt4a', 'materials': ['0x000000000000000c'] + [None] * 9},
        'hsys': {'_type': 'hsys', 'version': 5, 'slots': ['0x0000000000000000'] * 26},
    }


@case
def a_wrong_field_is_named(desk):
    """F9 F13 F15 F19 F20 F21"""
    good = small_files()
    paths = {t: desk.put(f'small/{t}.json', data) for t, data in good.items()}
    kept = desk.folder / 'small.json'
    desk.drive(drop(list(paths.values())), READY, desk.names('small'), save_as(kept), {'click': 'Build RPAK'}, BUILT)
    data = saved(kept)
    assert sorted(t for t, _ in entries(kept)) == sorted(good)
    assert sorted(a['type'] for a in desk.listed('small')['assets']) == sorted(good)
    # Check names every one of these at once: they are in the files themselves.
    wrong = {
        'rlcd': ({'version': 7}, 'This rlcd is version 7. The chosen game reads version 0'),
        'txls': ({'data': {'columns': ['Index', 'Name', 'GUID'], 'rows': 1}}, "says it is txls, but 'data/rows' is missing or wrong"),
        'rson': ({'guid': 'none'}, "'guid' is no GUID: none"),
        'mt4a': ({'materials': 'none'}, "says it is mt4a, but 'materials' is missing or wrong"),
        'hsys': ({'version': 2}, 'This hsys is version 2. The chosen game reads version 5'),
    }
    for t, (change, _) in wrong.items():
        desk.put(f'small/{t}.json', {**good[t], **change})
    told = work(desk, data, 'check')
    for t, (_, said) in wrong.items():
        assert any(said in line and f'{t}.json' in line for line in told.splitlines()), (t, told[-1500:])
    # A damaged file that is dropped is listed with its error and does not take the others with it.
    shutil.rmtree(desk.workspace)
    desk.drive(drop(list(paths.values())), {'wait': 4}, {'wait': {'disabled': 'Build RPAK'}}, {'picture': 'damaged'})
    session = saved(desk.workspace / 'projects/packing-native/session.json')
    assert len(session['entries']) == len(good), session
    # Subtitles are a table next to their .json from ReSearch. The row is named, and not the .json.
    table = desk.put('subtitles/case.csv', b'"hash","subtitle"\n"0000000a","One"\n"nohash","Two"\n')
    desk.put('subtitles/case.json', {'type': 'subt', 'guid': '0x4444444444444444', 'columns': ['hash', 'subtitle'], 'rows': []})
    shutil.rmtree(desk.workspace)
    desk.drive(drop([table]), {'wait': 4}, {'picture': 'subtitles'})
    state = saved(desk.workspace / 'projects/packing-native/session.json')
    assert any('case.csv' in line and 'Subtitle 2 needs a hash' in line for line in state['errors']), state
    # What only the packer can tell ends the build with the file and the field.
    for t, data_of, said in (
        ('rlcd', {**good['rlcd'], 'data': {**good['rlcd']['data'], 'contrast': 'high'}}, "'contrast' requires"),
        ('txls', {**good['txls'], 'data': {**good['txls']['data'], 'rows': [['0', 'case_a']]}}, 'Row 0 of the texture list needs 3 values'),
        ('mt4a', {**good['mt4a'], 'materials': [-1]}, 'A GUID must be'),
        ('hsys', {**good['hsys'], 'slots': []}, 'has exactly 26 slots; found 0'),
    ):
        for other, content in good.items():
            desk.put(f'small/{other}.json', data_of if other == t else content)
        told = work(desk, data, 'failed')
        assert any(said in line and f'({t})' in line for line in told.splitlines()), (t, told[-800:])


@case
def assets_with_the_same_stored_name(desk):
    """G of a pack with 2 materials that hold 1 name: the files of both come out, and pack to the same GUIDs again."""
    shutil.copytree(EXAMPLES / 'links', desk.assets, dirs_exist_ok=True)
    material = desk.assets / 'material/tutorial/crate.json'
    for part in ('.json', '.uber'):
        material.with_name('other' + part).write_bytes(material.with_suffix(part).read_bytes())
    desk.drive(drop([desk.assets]), READY, desk.names('same'), {'click': 'Build RPAK'}, BUILT)
    guids = {a['guid'] for a in desk.listed('same')['assets'] if a['type'] == 'matl'}
    assert len(guids) == 2
    again = Desk(desk.exe, desk.folder / 'again')
    subprocess.run([str(desk.exe), 'export', str(desk.out / 'same.rpak'), '--type', 'matl', '--out', str(again.assets / 'x')], check=True, capture_output=True)
    names = sorted(p.stem for p in again.assets.rglob('*.json') if p.parent.name == 'tutorial')
    assert len(names) == 2 and names[0].startswith('0x') and names[0] in guids, names
    again.drive(drop([again.assets / 'x']), READY, again.names('same'), {'click': 'Build RPAK'}, BUILT)
    assert {a['guid'] for a in again.listed('same')['assets'] if a['type'] == 'matl'} == guids


class Game:
    """A made-up game with 1 package of its own and 1 mod, and a list with the source files of that package."""

    def __init__(self, desk):
        self.rut, self.packer = package_save_tests.Rut(desk.exe), ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
        package_edit_tests.small(self.packer, desk.folder / 'source')
        self.source = desk.folder / 'source/built'
        self.stock, self.mod = desk.folder / 'game/paks/Win64', desk.folder / 'game/mods/My.Mod/paks/Win64'
        self.stock.mkdir(parents=True)
        self.mod.mkdir(parents=True)
        for path in self.source.glob('first*'):
            shutil.copy2(path, self.stock)
        package_save_tests.catalogue(self.packer, self.stock, 8, {'ui.rpak': 3})
        self.pack = self.stock / 'first.rpak'
        self.before = package_save_tests.tree(self.stock)
        self.list = desk.folder / 'source/build.json'
        self.assets = self.held(self.pack)

    def held(self, path):
        done = subprocess.run([str(self.rut.exe), 'list', str(path), '--format', 'json'], capture_output=True, text=True)
        assert not done.returncode, done.stderr[-500:]
        return {int(a['guid'], 16): a['type'] for a in package_save_tests.assets_of(json.loads(done.stdout))}

    def of_a_level(self):
        """The game loads the package with a level, after it has read the patch lists of mods."""
        settings = self.stock.parents[1] / 'platform/scripts/levels/settings'
        settings.mkdir(parents=True)
        (settings / 'mp_any.kv').write_text('"LevelSet"\n{\n\t"PakList"\n\t{\n\t\t"first.rpak" "2"\n\t}\n}\n')


def folder_answer(path):
    Path(path).mkdir(exist_ok=True)
    return {'answer': {'path': slashed(path)}}


@case
def a_list_goes_into_a_package(desk):
    """E23"""
    game = Game(desk)
    second = game.held(game.source / 'second.rpak')
    put = lambda how: [*menu('Change an RPAK', 'Put the list into an RPAK'), {'click': {'label': how}}]  # noqa: E731
    copy, next_file, over = 'Save patched copy...', 'Save next patch file...', 'Overwrite original (with backup)...'
    done = [{'wait': 1}, READY]
    copies, early, stock = (desk.folder / n for n in ('copies', 'early', 'stock'))
    own = desk.folder / 'own.rpak'
    shutil.copy2(game.pack, own)
    for path in game.source.glob('first*.starpak'):
        shutil.copy2(path, desk.folder)
    pack = {'answer': {'path': slashed(game.pack)}}
    ask = {'title': 'Save next patch file', 'text': 'before it reads the patch files of mods'}
    desk.drive(
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(game.list)}}, READY,
        put(copy), pack, folder_answer(copies), done, {'picture': 'saved'},
        put(next_file), pack, folder_answer(game.mod), {'answer': {'button': 'Cancel', **ask}}, done,
        put(next_file), pack, folder_answer(early), {'answer': {'button': 'OK', **ask}}, done,
        put(over), pack, {'answer': {'button': 'OK', 'text': 'belongs to the game'}}, folder_answer(stock), done,
        put(over), {'answer': {'path': slashed(own)}}, {'answer': {'button': 'OK', 'text': 'A backup is written'}}, done,
    )  # fmt: skip
    results = [next(folder.glob('first_patched_*/first.rpak')) for folder in (copies, early, stock)]
    for path in [*results, own]:
        assert game.held(path) == {**game.assets, **second}, path
    assert [*desk.folder.glob('own.rpak.bak-*')][0].read_bytes() == game.pack.read_bytes()
    assert package_save_tests.tree(game.stock) == game.before and not [*game.mod.iterdir()]
    game.of_a_level()
    desk.drive({'wait': 1}, READY, put(next_file), pack, folder_answer(game.mod), done, {'picture': 'saved'})
    patch = game.mod / 'first(01).rpak'
    joined = Path(game.rut('flatten', patch, '--out', desk.folder / 'joined')['output'])
    package_save_tests.same(joined, results[0])
    assert package_save_tests.tree(game.stock) == game.before and (game.mod / 'preload.rson').is_file()


@case
def assets_are_taken_out_of_a_package(desk):
    """E24"""
    game = Game(desk)
    data = saved(game.list)
    data['files'] = [{**f, '_path': f['_path'].replace('two', 'one').replace('large', 'big').replace('second', 'first')} for f in data['files']]
    game.list.write_text(json.dumps(data), encoding='utf-8')
    find = lambda text: {'type': {'into': {'id': '##pk-filter'}, 'text': text}}  # noqa: E731
    take = [*menu('Change an RPAK', 'Take the selected out of an RPAK'), {'click': {'label': 'Save patched copy...'}},
            {'answer': {'path': slashed(game.pack)}}, folder_answer(desk.folder / 'copies')]  # fmt: skip
    desk.drive(
        {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(game.list)}}, READY,
        find('big'), *menu('Select', 'Select all'), take, {'wait': 1}, READY, {'picture': 'taken'},
    )  # fmt: skip
    path = next((desk.folder / 'copies').glob('first_patched_*/first.rpak'))
    left = game.held(path)
    assert set(game.assets) - set(left) and [game.assets[g] for g in set(game.assets) - set(left)] == ['txtr'], left
    shutil.rmtree(path.parent)
    # The image still uses its picture.
    desk.drive({'wait': 1}, READY, find('texture/one'), *menu('Select', 'Select all'), take,
               {'wait': 1}, READY, {'picture': 'refused'})  # fmt: skip
    said = json.dumps(saved(desk.workspace / 'projects/packing-native/session.json'))
    assert not [*(desk.folder / 'copies').iterdir()], said[:900]
    assert 'texture/one.rpak is still used by uimg ui/first.rpak' in said, said[:900]
    assert package_save_tests.tree(game.stock) == game.before


@case
def research_changes_a_package(desk):
    """E23 E24 in ReSearch: a changed field and changed assets, whole, over the file and as the next patch file."""
    game = Game(desk)
    game.of_a_level()
    kinds = {}
    for guid, kind in game.assets.items():
        kinds.setdefault(kind, []).append(guid)
    table, (used, free) = kinds['dtbl'][0], kinds['txtr']
    row = lambda guid: {'contains': f'0x{guid:016x}', 'kind': 'widget', 'nth': 0}  # noqa: E731
    save = lambda how: {'click': {'label': how}}  # noqa: E731
    copy, next_file, over = 'Save patched copy...', 'Save next patch file...', 'Overwrite original (with backup)...'
    ended = {'answer': {'button': 'No', 'title': 'Package saved'}}
    source = [{'module': 'ReSearch'}, {'keys': 'Ctrl+O'}, {'answer': {'path': slashed(game.pack)}}, {'wait': {'text': '5 assets'}}]
    # The same package with other pictures.
    donor = desk.folder / 'donor'
    shutil.copytree(desk.folder / 'source', donor)
    shutil.rmtree(donor / 'built')
    for path in (donor / 'texture').glob('*.dds'):
        path.write_bytes(path.read_bytes()[:128] + Random(5).randbytes(path.stat().st_size - 128))
    data = saved(game.list)
    data['files'] = [{**f, '_path': f['_path'].replace('two', 'one').replace('large', 'big').replace('second', 'first')} for f in data['files']]
    data.update(name='donor', streamFileMandatory='donor.starpak', streamFileOptional='donor.opt.starpak')
    (donor / 'build.json').write_text(json.dumps(data), encoding='utf-8')
    subprocess.run([str(game.packer), str(donor / 'build.json')], check=True, capture_output=True)
    copies, taken, stock = (desk.folder / n for n in ('copies', 'taken', 'stock'))
    desk.drive(
        source, {'click': {'contains': f'0x{table:016X}', 'nth': 0}},
        {'type': {'into': {'id': 'research.cell.0.0'}, 'text': '7'}},
        {'click': {'contains': 'Save patched'}}, {'picture': 'menu'}, save(next_file), folder_answer(game.mod), ended,
        {'close': True}, {'wait': {'closed': True}, 'timeout': 30},
    )  # fmt: skip
    patch = game.mod / 'first(01).rpak'
    fields = json.loads(subprocess.run([str(desk.exe), 'patch', str(patch)], capture_output=True, text=True, check=True).stdout)['fields']
    assert [f['value'] for f in fields if f['guid'].lower() == f'0x{table:016x}'][0] == '7', fields
    # Assets, from the menu of the list.
    desk.drive(
        source, {'right_click': row(free)}, {'click': 'Replace from a package'}, save(copy),
        {'answer': {'path': slashed(donor / 'built/donor.rpak')}}, folder_answer(copies), ended,
        {'right_click': row(free)}, {'click': 'Take out of the package'}, save(over),
        {'answer': {'button': 'OK', 'text': 'belongs to the game'}}, folder_answer(taken), ended,
        {'right_click': {'id': 'research.package.first.rpak'}}, {'click': 'Add assets of a package'}, {'picture': 'add'}, save(copy),
        {'answer': {'path': slashed(game.source / 'second.rpak')}}, folder_answer(stock), ended,
        {'right_click': row(used)}, {'click': 'Take out of the package'}, save(copy), folder_answer(taken), {'wait': 3}, {'picture': 'refused'},
    )  # fmt: skip
    replaced, without, more = (next(folder.glob('first_patched_*/first.rpak')) for folder in (copies, taken, stock))
    assert game.held(replaced) == game.assets and (replaced.parent / 'donor.starpak').is_file()
    old, new, other = (package_edit_tests.Package(path).load() for path in (game.pack, replaced, donor / 'built/donor.rpak'))
    package_edit_tests.same_asset(other, free, new, free)
    package_edit_tests.same_asset(old, used, new, used)
    assert game.held(without) == {g: t for g, t in game.assets.items() if g != free}
    assert game.held(more) == {**game.assets, **game.held(game.source / 'second.rpak')}
    assert len([*taken.iterdir()]) == 1, 'the refused one left something'
    assert package_save_tests.tree(game.stock) == game.before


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
        except Exception as error:  # noqa: BLE001 the other cases still run
            failed += 1
            print(f'FAIL {name} ({CASES[name].__doc__}): {type(error).__name__} {str(error)[:1500]}', flush=True)
            if os.environ.get('KEEP_FAILED'):
                print('  kept', folder, flush=True)
                continue
        shutil.rmtree(folder, ignore_errors=True)
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
