"""A fresh copy of the source compiles only what differs (app/tools/build_objects.py). Counts the sources left to compile."""
import json, os, shutil, subprocess, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'app/tools/build_objects.py'
EPOCH = 621355968000000000
SOURCES = {'a/one.cpp': ['a/one.hpp', 'a/all.hpp'], 'a/two.cpp': ['a/all.hpp'], 'a/place.cpp': [], 'a/plain.c': [],
           'a/asks.cpp': []}
TEXT = {'a/one.hpp': '1', 'a/all.hpp': '2', 'a/one.cpp': 'x', 'a/two.cpp': 'y', 'a/plain.c': 'z',
        'a/place.cpp': 'const char *p = __FILE__;', 'a/asks.cpp': '#if __has_include("a/extra.h")\n#endif'}


def ticks():
    return time.time_ns() // 100 + EPOCH


def make(project, compiled):
    """A copy of the source; compiled: with objects, as cl leaves them."""
    objects = project / 'build/product-obj'
    (objects / 'deps').mkdir(parents=True)
    for name, text in TEXT.items():
        (project / name).parent.mkdir(exist_ok=True)
        (project / name).write_text(text)
    (objects / 'rut_pch.cpp').write_text('pch')
    if compiled:
        time.sleep(0.05)
        for name, includes in SOURCES.items():
            write(project, project / name, [project / i for i in includes])
        write(project, objects / 'rut_pch.cpp', [project / 'a/all.hpp'])
        (objects / 'rut_pch.pch').write_bytes(b'header of ' + str(project).encode())
    return project


def write(project, source, includes):
    objects = project / 'build/product-obj'
    (objects / (source.stem + '.obj')).write_bytes(b'object ' + source.name.encode() + str(project).encode())
    record = {'Version': '1.2', 'Data': {'Source': str(source).lower(), 'ProvidedModule': '', 'PCH': 'x',
                                         'Includes': [str(i).lower() for i in includes]}}
    (objects / 'deps' / (source.name + '.json')).write_text(json.dumps(record))


def run(action, project, current, option='/O2', stale=()):
    objects, now = project / 'build/product-obj', ticks()
    job = {'project': str(project), 'objects': str(objects), 'compiler': sys.executable,
           'options': [option, '/I"' + str(project) + '"'],
           'pch': {'source': str(objects / 'rut_pch.cpp'), 'ticks': now if current else 0},
           'sources': [{'source': str(project / s), 'kind': 'c' if s.endswith('.c') else 'cxx',
                        'ticks': now if current and s not in stale else 0} for s in SOURCES]}
    (project / 'job.json').write_text(json.dumps(job))
    done = subprocess.run([sys.executable, '-I', '-B', str(TOOL), action, str(project / 'job.json')], capture_output=True,
                          text=True)
    assert done.returncode == 0, done.stderr
    return json.loads(done.stdout)


def left(project, **options):
    taken = {Path(t).name for t in run('take', project, False, **options)['taken']}
    return sorted(Path(s).name for s in SOURCES if Path(s).name not in taken)


def main():
    work = Path(tempfile.mkdtemp(prefix='rut_build_objects_'))
    os.environ['RUT_OBJECT_STORE'] = str(work / 'store')
    try:
        first = make(work / 'first', True)
        assert len(run('keep', first, True)['kept']) == len(SOURCES) + 1
        # The same bytes in another folder, written later: only the source that asks for its own path is compiled.
        second = make(work / 'second', False)
        assert left(second) == ['place.cpp'], left(second)
        objects = second / 'build/product-obj'
        assert (objects / 'rut_pch.pch').exists() and (objects / 'one.obj').exists()
        named = json.loads((objects / 'deps/one.cpp.json').read_text())['Data']
        assert all(Path(p).is_relative_to(second) for p in [named['Source'], *named['Includes']]), named
        # 2 folders, each with a precompiled header of its own: what one compiles the other takes over, with the header.
        others = [make(work / name, True) for name in ('one header', 'other header')]
        for other in others:
            for name in ('a/one.cpp', 'a/two.cpp'):
                (other / name).write_text('new')
        time.sleep(0.05)
        for name in ('a/one.cpp', 'a/two.cpp'):
            write(others[0], others[0] / name, [others[0] / i for i in SOURCES[name]])
        run('keep', others[0], True)
        answer = run('take', others[1], True, stale=('a/one.cpp', 'a/two.cpp'))
        assert answer['pch'] and {'one.cpp', 'two.cpp'} <= {Path(t).name for t in answer['taken']}, answer
        # 1 changed header: only what includes it.
        changed = make(work / 'changed', False)
        (changed / 'a/one.hpp').write_text('other')
        assert left(changed) == ['one.cpp', 'place.cpp']
        # A file that __has_include would now find, and other options.
        asks = make(work / 'asks', False)
        (asks / 'a/extra.h').write_text('')
        assert left(asks) == ['asks.cpp', 'place.cpp']
        assert len(left(make(work / 'options', False), option='/Od')) == len(SOURCES)
        # An object that is compiled anew in 1 copy leaves the shared one as it was.
        (objects / 'two.obj').unlink()
        (objects / 'two.obj').write_bytes(b'new')
        assert left(make(work / 'third', False)) == ['place.cpp']
        # A file that was changed after the compiler started is not kept as what it compiled.
        late = make(work / 'late', True)
        os.utime(late / 'a/two.cpp', (time.time() + 60,) * 2)
        assert [Path(p).name for p in run('keep', late, True)['unclear']] == ['two.cpp']
        # The same when it was replaced by an older one meanwhile.
        older = make(work / 'older', True)
        run('take', older, False)
        for name, includes in SOURCES.items():
            write(older, older / name, [older / i for i in includes])
        (older / 'a/two.cpp').write_text('older')
        os.utime(older / 'a/two.cpp', (time.time() - 3600,) * 2)
        assert [Path(p).name for p in run('keep', older, True)['unclear']] == ['two.cpp']
        # Every build that shares goes through here, and deletes its object before it compiles.
        script = (ROOT / 'build.ps1').read_text('utf-8')
        assert "Invoke-SharedObjects 'take'" in script and "Invoke-SharedObjects 'keep'" in script
        assert '[IO.File]::Delete((Join-Path $productObjects $objectName))' in script
        print('build objects: passed, a fresh copy compiles 1 of', len(SOURCES), 'sources')
    finally:
        shutil.rmtree(work, ignore_errors=True)


main()
