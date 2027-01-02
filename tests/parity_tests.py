"""Does every operation of RUT work on a game as it does on another game and as it did in another build of RUT?

    parity_tests.py measure NAME --game FOLDER --out FILE.json [--host EXE] [--tree FOLDER] [--scratch FOLDER] [--only TEXT]
    parity_tests.py table OUT.md BASE.json NOW.json OTHER.json [--json FILE]

measure runs every row of parity_operations.json on the files of 1 game and writes what was tried, what worked and every
distinct error. The settings are fresh and name only this game, so nothing of another install can help. The game is only
read. table puts 3 measurements side by side: BASE and NOW are 2 builds on 1 game, OTHER is the present build on another.
"""
import argparse
import fnmatch
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts')]
from universal_resources import WorkerPool, pool_workers  # noqa: E402

TABLE = ROOT / 'tests/parity_operations.json'
GUIDS_PER_RUN = 400  # A Windows command line holds 32,767 characters, and the names of the packages are on it too.


def plain(text):
    text = re.sub(r'[A-Za-z]:[\\/][^"\n]*[\\/]', '', str(text))
    return re.sub(r'0x[0-9a-fA-F]+|\d{3,}', '#', text).strip()[:240]


def order(name):
    return hashlib.md5(str(name).lower().encode()).digest()


class Side:
    """1 build of RUT on 1 game."""

    def __init__(self, options):
        self.game, self.host = Path(options.game).resolve(), Path(options.host).resolve()
        self.worker = Path(options.tree).resolve() / 'app/scripts/universal_worker.py'
        self.scratch = Path(options.scratch).resolve()
        self.paks = self.game / 'paks/Win64'
        self.keep = Path(options.keep).resolve() if options.keep else None
        self.copy = Path(options.copy).resolve() if options.copy else None
        workspace = self.scratch / 'workspace'
        for folder in (workspace, self.scratch / 'local', self.scratch / 'out', self.scratch / 'tmp'):
            folder.mkdir(parents=True, exist_ok=True)
        settings = {'dependencies': {'gamePaks': str(self.game)}, 'milesFolders': [], 'keepInstallBackups': False, 'sourceGames': {}}
        (workspace / 'universal-settings.json').write_text(json.dumps(settings), encoding='utf-8')
        self.env = {
            **{k: v for k, v in os.environ.items() if k != 'RUT_SETTINGS'},
            'RUT_WORKSPACE': str(workspace),
            'LOCALAPPDATA': str(self.scratch / 'local'),
            'TEMP': str(self.scratch / 'tmp'),
            'TMP': str(self.scratch / 'tmp'),
            'RESOURCE_RESEARCH_HOST': str(self.host),
            'PYTHONDONTWRITEBYTECODE': '1',
            'PYTHONUTF8': '1',
        }

    def run(self, command, cwd=None):
        done = subprocess.run(
            list(map(str, command)), cwd=cwd or self.scratch, env=self.env, capture_output=True, stdin=subprocess.DEVNULL
        )
        out, err = (x.decode('utf-8', 'replace') for x in (done.stdout, done.stderr))
        return done.returncode, out, err

    def native(self, *args):
        return self.run([self.host, *args], self.paks)

    def folder(self, *parts):
        path = self.scratch / 'out' / hashlib.md5('|'.join(map(str, parts)).encode()).hexdigest()[:12]
        shutil.rmtree(path, ignore_errors=True)
        return path


def reason(code, out, err):
    """The sentence a failed run gives."""
    for text in (out, err):
        for line in reversed(text.strip().splitlines()):
            try:
                said = json.loads(line)
            except ValueError:
                continue
            if isinstance(said, dict) and (said.get('error') or said.get('errors')):
                found = said.get('error') or said['errors']
                return plain(found[0] if isinstance(found, list) else found)
    try:
        said = json.loads(out)
        if said.get('error') or said.get('errors'):
            found = said.get('error') or said['errors']
            return plain(found[0] if isinstance(found, list) else found)
    except (ValueError, AttributeError):
        pass
    lines = (err.strip() or out.strip()).splitlines()
    return plain(lines[-1]) if lines else f'exit code {code} without a message'


def chunks(rows, size):
    return [rows[at : at + size] for at in range(0, len(rows), size)]


def guid_args(rows):
    return [x for row in rows for x in ('--guid', row['guid'])]


def exported(side, packages, rows, args, folder, cwd=None):
    """({guid: files with hash}, {guid: error}, error of the whole run)"""
    code, out, err = side.run(
        [side.host, 'export', *packages, *guid_args(rows), *args, '--out', folder], cwd or side.paks
    )
    report = folder / 'resource-export.json'
    if not report.is_file():
        return {}, {}, reason(code, out, err)
    report = json.loads(report.read_text(encoding='utf-8'))
    files, bad = {}, {}
    for asset in report['assets']:
        names = asset.get('generated_files') or []
        if asset.get('skipped') or not names and not asset.get('deduplicated'):
            bad[asset['guid']] = plain(asset.get('skipReason') or 'no file')
        else:
            files[asset['guid']] = names
    return files, bad, ''


def read_with(folder, names, held):
    """The assets of the same package that the exported files of an asset name: they show their names, code or pictures."""
    found = set()
    for path in (folder / x for x in names if held):
        data = path.read_bytes() if path.is_file() else b''
        if path.suffix == '.json':
            found |= {f'0x{x.lower()}' for x in re.findall(r'"(?:0x)?([0-9a-fA-F]{16})"', data.decode('utf-8', 'replace'))}
        elif len(data) < 1 << 16:
            found |= {f'0x{int.from_bytes(data[i : i + 8], "little"):016x}' for i in range(len(data) - 7)}
    return sorted(found & set(held))


def same_header(a, b):
    """Raw header bytes as hex. Page addresses (page, offset) move in another package, all of 1 page by the same way."""
    if len(a) != len(b) or len(a) % 8 or not re.fullmatch('[0-9a-fA-F]*', a + b):
        return False
    x, y = (struct.unpack(f'<{len(t) // 8}I', bytes.fromhex(t)) for t in (a, b))
    moved, at = {}, 0
    while at < len(x):
        if x[at] == y[at] and (at + 1 == len(x) or x[at + 1] == y[at + 1] or x[at] > 0xFFFF):
            at += 1
            continue
        if at + 1 == len(x) or max(x[at], y[at]) > 0xFFFF:
            return False
        way = (y[at], y[at + 1] - x[at + 1])
        if moved.setdefault(x[at], way) != way:
            return False
        at += 2
    return True


def same_value(a, b):
    if isinstance(a, dict) and isinstance(b, dict):
        if 'guid' in a and 'resolved' in a and a.get('resolved') != b.get('resolved'):
            return a['guid'] == b.get('guid')  # Only the names come from the package that holds the other asset.
        return a.keys() == b.keys() and all(same_value(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(map(same_value, a, b))
    return a == b or isinstance(a, str) and isinstance(b, str) and same_header(a, b)


def same_rows(data, made, end):
    """The same lines or rows in another order: for a type that is a table the game looks up by key."""
    if end == '.json':
        a, b = json.loads(data), json.loads(made)
        plain_rows = lambda x: sorted(json.dumps(row, sort_keys=True) for row in x)  # noqa: E731
        return a.keys() == b.keys() and all(
            plain_rows(a[k]) == plain_rows(b[k]) if isinstance(a[k], list) else same_value(a[k], b[k]) for k in a
        )
    return sorted(data.splitlines()) == sorted(made.splitlines())


def differing(folder, names, second, again, any_order=False):
    """The endings of the files that do not say the same. Names may differ: some come from the package."""
    found, left = set(), sorted(again)
    for name in sorted(names):
        end = Path(name).suffix.lower()
        alike = [x for x in left if Path(x).suffix.lower() == end]
        data = (folder / name).read_bytes() if (folder / name).is_file() else None
        for other in alike:
            made = (second / other).read_bytes() if (second / other).is_file() else None
            try:
                if data is not None and (data == made or made and end == '.json' and same_value(json.loads(data), json.loads(made))) or (
                    any_order and data and made and same_rows(data, made, end)
                ):
                    left.remove(other)
                    break
            except ValueError:
                pass
        else:
            found.add(end if alike else f'{end} (not written)')
    return sorted(found | {Path(x).suffix.lower() for x in left})


def assets_job(side, op, kind, rows, base, needs):
    """Assets in 1 run. When the whole run is refused, each asset is tried alone, and the refusal is a cell of its own."""
    result = assets_run(side, op, kind, rows, base, needs)
    name, kind, tried, good, errors, seconds, _ = result
    packages = sorted({row['package'] for row in rows})
    if 0 < good < tried and len(packages) > 1 and op['do'] in ('put', 'build'):
        # 2 packages can hold the same asset with other content: 1 package at a time compares the right pair.
        return [assets_run(side, op, kind, [row for row in rows if row['package'] == package], base, needs) for package in packages]
    if good or len(rows) < 2:
        return [result]
    cells = [assets_run(side, op, kind, [row], base, needs) for row in rows]
    return [(f'{name}, all in 1 run', *result[1:])] + cells


def assets_run(side, op, kind, rows, base, needs):
    provider = sorted({row['package'] for row in rows})  # As a user does: RUT finds the other packages itself.
    began, tried, good, errors, notes = time.time(), len(rows), 0, Counter(), []
    what, args = op['do'], list(op.get('args', []))
    if what == 'build':
        args += op.get('export', {}).get(kind, [])
    folder = side.folder(op['id'], kind, rows[0]['guid'])
    try:
        files, bad, failure = exported(side, provider, rows, args, folder / 'a')
        wanted = {row['guid'] for row in rows}
        errors.update(text for guid, text in bad.items() if guid in wanted)
        if failure:
            errors[failure] += tried
        elif what == 'export':
            good = len(wanted & files.keys())
        elif what in ('put', 'take'):
            by_package = defaultdict(list)
            for row in rows:
                together = by_package[row['package']]
                together += [row['guid'], *read_with(folder / 'a', files.get(row['guid'], []), needs.get(row['package'], ()))]
            puts = [x for package, guids in by_package.items() for x in ('--put', f'{side.paks / package}|{",".join(dict.fromkeys(guids))}')]
            code, out, err = side.native('patch', side.paks / base, *puts, '--out', folder / 'p')
            made = list((folder / 'p').rglob('*.rpak'))
            if what == 'take' and not code and made:
                made = [made[0]]
                takes = [x for row in rows for x in ('--take', row['guid'])]
                code, out, err = side.native('patch', made[0], *takes, '--out', folder / 't')
                made = list((folder / 't').rglob('*.rpak'))
            if code or not made:
                errors[reason(code, out, err)] += tried
            elif what == 'take':
                code, out, err = side.native('list', made[0], '--no-auto-dependencies')
                left = {a['guid'] for a in json.loads(out)['assets']} if not code else wanted
                good = len(wanted - left)
                if good < tried:
                    errors[reason(code, out, err) if code else 'still in the package'] += tried - good
            else:
                good = compare(side, folder, files, made[0], rows, args, errors, provider)
        elif what == 'build':
            good = build(side, folder, files, kind, rows, errors, notes, provider)
    except Exception as error:  # 1 cell that breaks is a result, the others go on
        errors[plain(f'harness: {type(error).__name__}: {error}')] += tried
    finally:
        if side.keep and good:  # For a test in the game.
            for path in [p for p in (folder / 'p').rglob('*') if p.suffix in ('.rpak', '.starpak')]:
                goal = side.keep / f'{re.sub(r"[^a-z]+", "_", op["id"].lower())}_{kind}'.rstrip('_') / rows[0]['guid'] / path.name
                goal.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, goal)
        shutil.rmtree(folder, ignore_errors=True)
    return finished(op, kind, tried, good, errors, time.time() - began, notes)


def finished(op, kind, tried, good, errors, seconds, notes=()):
    """1 row of results. An asset that holds nothing the operation is about was no try."""
    for text in [text for text in errors if re.search(op.get('absent', r'(?!)'), text)]:
        tried -= errors.pop(text)
    return op['id'], kind, tried, good, dict(errors), seconds, list(notes)


def compare(side, folder, files, package, rows, args, errors, provider):
    """How many assets give the same files from the new package as from the one of the game."""
    again, bad, failure = exported(side, [package, *provider], rows, [*args, '--primary-package', str(package)], folder / 'b')
    if failure:  # Without the others, for a type that needs nothing else.
        again, bad, failure = exported(side, [package], rows, args, folder / 'c')
        second = folder / 'c'
    else:
        second = folder / 'b'
    if failure:
        errors['read back: ' + failure] += len(rows)
        return 0
    good = 0
    for row in rows:
        guid = row['guid']
        if guid not in files:
            continue
        if guid not in again:
            errors['read back: ' + bad.get(guid, 'not in the new package')] += 1
        elif differs := differing(
            folder / 'a', files[guid], second, again[guid], row['type'] in side.any_order
        ):
            errors['read back: other content in ' + ' '.join(differs)] += 1
        else:
            good += 1
    return good


def build(side, folder, files, kind, rows, errors, notes, provider):
    source = folder / 'a'
    state = {
        'name': 'parity', 'version': 8, 'assetsDir': str(source), 'outputDir': str(folder / 'p'), 'keepDevOnly': True,
        'starpakPath': 'paks/Win64/parity.starpak', 'optStarpakPath': '', 'entries': [], 'status': '', 'messages': [],
        'extra': {}, 'repackageExe': '',
    }
    state_file, request = folder / 'state.json', folder / 'request.json'
    names = [str(p) for p in source.rglob('*') if p.is_file() and p.name != 'resource-export.json']
    start = [side.worker, '--host', side.host, 'packing']
    first, out, err = side.run([sys.executable, *start, 'new', '--state', state_file])
    if state_file.is_file():
        state = {**json.loads(state_file.read_text(encoding='utf-8')), **{k: state[k] for k in ('name', 'assetsDir', 'outputDir')}}
        state.update({k: v.replace('untitled', 'parity') for k, v in state.items() if isinstance(v, str) and v.endswith('.starpak')})
    state_file.write_text(json.dumps(state), encoding='utf-8')
    request.write_text(json.dumps({'paths': names}), encoding='utf-8')
    for action in ('add', 'build'):
        code, out, err = side.run([sys.executable, *start, action, '--state', state_file, '--request', request])
        if code:
            break
    made = list((folder / 'p').rglob('*.rpak'))
    if code or not made:
        errors[reason(code, '', err or out)] += len(rows)
        return 0
    return compare(side, folder, files, made[0], rows, [], errors, provider)


def words(step):
    """{rut} stands for a command of 1 of RUT's modules."""
    return ['{python}', '{worker}', '--host', '{host}', *step[1:]] if step[0] == '{rut}' else step


def filled(word, values, folder):
    """A word of a command. 'find:' is the first file under the output folder that fits the pattern."""
    if not word.startswith('find:'):
        return word.format_map(values)
    found = sorted(folder.glob(word[5:]))
    if not found:
        raise FileNotFoundError(f'the step before wrote no {word[5:]}')
    return found[0]


def files_job(side, op, source, kind='', guid=''):
    """The steps of 1 row with 1 file, or with 1 asset of a package."""
    kind = kind or op['type']
    began, folder = time.time(), side.folder(kind, op['id'], source, guid)
    folder.mkdir(parents=True)
    source, text = Path(source), ''
    values = {**constants(side), 'file': source, 'stem': source.stem, 'dir': source.parent, 'out': folder, 'guid': guid}
    try:
        for step in op['steps']:
            code, out, err = side.run([filled(x, values, folder) for x in words(step)])
            if code:
                text = reason(code, out, err)
                break
        if not text and op.get('same') and (folder / op['same']).read_bytes() != source.read_bytes():
            text = 'other content after writing'
    except Exception as error:
        text = plain(f'harness: {type(error).__name__}: {error}')
    shutil.rmtree(folder, ignore_errors=True)
    return finished(op, kind, 1, int(not text), {text: 1} if text else {}, time.time() - began)


def packages_job(side, op, package):
    began, folder, text = time.time(), side.folder(op['id'], package), ''
    try:
        if op['do'] == 'flatten':
            code, out, err = side.native('flatten', package, '--out', folder)
            made = list(folder.rglob('*.rpak')) if folder.is_dir() else []
            if code or not made:
                text = reason(code, out, err)
            else:
                known, new = (
                    {(a['type'], a['guid']) for a in json.loads(side.native('list', x, '--no-auto-dependencies')[1])['assets']}
                    for x in (package, made[0])
                )
                text = '' if known == new else f'{len(known - new)} assets missing, {len(new - known)} more'
        else:
            code, out, err = side.native('export', package, '--all', '--out', folder)
            report = folder / 'resource-export.json'
            if not report.is_file():
                text = reason(code, out, err)
            else:
                skipped = [a for a in json.loads(report.read_text(encoding='utf-8'))['assets'] if a.get('skipped')]
                text = plain(skipped[0].get('skipReason')) if skipped else ''
    except Exception as error:
        text = plain(f'harness: {type(error).__name__}: {error}')
    shutil.rmtree(folder, ignore_errors=True)
    return op['id'], 'RPAK', 1, int(not text), {text: 1} if text else {}, time.time() - began, []


def constants(side):
    return {'host': side.host, 'python': sys.executable, 'worker': side.worker, 'game': side.game, 'copy': side.copy}


def game_job(side, op, paks, vpks):
    began, folder = time.time(), side.folder('game', op['type'], op['id'])
    folder.mkdir(parents=True)
    values, command, cwd = {**constants(side), 'out': folder}, [], None
    for word in words(op['run']):
        if word in ('{paks}', '{vpks}'):
            command += paks if word == '{paks}' else vpks
            cwd = side.paks if word == '{paks}' else side.game / 'vpk'
        else:
            command.append(word.format_map(values))
    code, out, err = side.run(command, cwd)
    shutil.rmtree(folder, ignore_errors=True)
    return op['id'], op['type'], 1, int(not code), {reason(code, out, err): 1} if code else {}, time.time() - began, []


def vpk_samples(side, rows):
    """The files of the packages the rows ask for, extracted once. {row number: [file]}"""
    folder, found = side.scratch / 'vpk', defaultdict(list)
    vpks = sorted(p.name for p in (side.game / 'vpk').glob('*_dir.vpk'))
    code, out, err = side.run([side.host, 'list', *vpks, '--no-auto-dependencies'], side.game / 'vpk')
    listed = json.loads(out)['assets']
    for number, op in enumerate(rows):
        if 'vpk' not in op:
            continue
        match = sorted({(a['package'], a['name']) for a in listed if fnmatch.fnmatch(a['name'].lower(), op['vpk'])}, key=lambda x: order(x[1]))
        if 'packages' in op:
            def size(package):
                stem = re.sub(r'^[a-z]+(?=client_|server_)', '', Path(package).name).replace('_dir.vpk', '')
                return sum(p.stat().st_size for p in (side.game / 'vpk').glob(stem + '_*.vpk'))
            keep = sorted({package for package, _ in match}, key=size)[: op['packages']]
            match = [x for x in match if x[0] in keep]
        else:
            seen = set()
            match = [x for x in match if x[1] not in seen and not seen.add(x[1])][: op['sample']]
        groups = defaultdict(list)
        for package, name in match:
            # A file with parts beside it has them in every package of its map: the client's holds some, the server's the rest.
            beside = {a['package'] for a in listed if a['name'].startswith(name)} if 'with' in op else {package}
            groups[tuple(sorted(beside)), name + op['with'] if 'with' in op else op['vpk']].append(name)
        for (packages, pattern), names in groups.items():
            target = folder / hashlib.md5('|'.join([*packages, pattern]).encode()).hexdigest()[:10]
            if not target.is_dir():
                for part, package in enumerate(packages):  # Alone: the client and the server may hold another file of 1 name.
                    side.run([side.host, 'export', package, '--match', pattern, '--no-auto-dependencies', '--out', f'{target}_{part}'])
                    for path in [x for x in Path(f'{target}_{part}').rglob('*') if x.is_file()]:
                        goal = target / path.relative_to(f'{target}_{part}')
                        goal.parent.mkdir(parents=True, exist_ok=True)
                        if not goal.exists():
                            path.replace(goal)
            found[number] += [str(target / name) for name in names]
    return found


def state_of(game):
    """Size and time of every file of the game: a measurement only reads them."""
    found = {}
    for folder, _, names in os.walk(game):
        for name in names:
            path = os.path.join(folder, name)
            try:
                info = os.stat(path)
            except OSError:
                continue
            found[os.path.relpath(path, game)] = (info.st_size, info.st_mtime_ns)
    return found


def measure(options):
    side, rows, results = Side(options), json.loads(Path(options.table).read_text(encoding='utf-8')), {}
    side.any_order = rows.get('any_order', [])
    only = options.only.lower()
    chosen = lambda op, kind='': not only or only in f'{op["id"]} {kind} {op.get("type", "")}'.lower()  # noqa: E731
    began = time.time()

    before = state_of(side.game)

    def record(row):
        name, kind, tried, good, errors, seconds, notes = row
        cell = results.setdefault(f'{kind}|{name}', {'tried': 0, 'ok': 0, 'errors': {}, 'seconds': 0})
        cell['tried'] += tried
        cell['ok'] += good
        cell['seconds'] = round(cell['seconds'] + seconds, 1)
        for text, count in errors.items():
            cell['errors'][text] = cell['errors'].get(text, 0) + count
        Path(options.out).write_text(json.dumps({'name': options.name, 'host': str(side.host), 'game': str(side.game), 'cells': results}, indent=1), encoding='utf-8')
        print(f'{time.time() - began:6.0f}s {kind:16} {name:36} {good}/{tried} ' + '; '.join(f'{n}x {t[:110]}' for t, n in list(errors.items())[:2]), flush=True)

    paks = sorted(p.name for p in side.paks.glob('*.rpak'))
    start = time.time()
    code, out, err = side.native('list', *paks)
    listing = json.loads(out)
    assets, unread = listing['assets'], listing.get('unread', [])
    for asset in assets:
        asset['package'] = Path(asset['package'].replace('\\', '/')).name
    per_package = defaultdict(Counter)
    for asset in assets:
        per_package[asset['package']][asset['nativeExport']] += 1
    readable = [p for p in paks if per_package[p][True] or not per_package[p] and p not in {Path(u['package'].replace('\\', '/')).name for u in unread}]
    record(('list', 'RPAK', len(paks), len(paks) - len(unread), dict(Counter(plain(u['error']) for u in unread)), time.time() - start, []))
    held = defaultdict(set)
    for asset in assets:
        held[asset['package']].add(asset['guid'])
    kinds = defaultdict(list)
    for asset in assets:
        kinds[asset['type']].append(asset)
    places = Counter(a['guid'] for a in assets if a['package'] in set(readable))
    smallest = sorted((p for p in readable if per_package[p][True]), key=lambda p: (side.paks / p).stat().st_size)
    base = next(p for p in smallest if '(' not in p and len(per_package[p]) == 1)
    packable = {row['type'] for row in json.loads((ROOT / 'formats/profiles/formats/rpak-repackage.json').read_text(encoding='utf-8'))['types'] if 8 in row.get('versions', [])}

    def sample(kind, count):
        by_version = defaultdict(list)
        for asset in kinds[kind]:
            if asset['nativeExport']:
                by_version[asset['version']].append(asset)
        taken = []
        for found in by_version.values():
            single = [a for a in found if places[a['guid']] == 1] or list({a['guid']: a for a in found}.values())
            taken += sorted(single, key=lambda a: order(a['guid']))[:count]
        return taken

    jobs = []
    for op in rows['assets']:
        for kind in sorted(kinds):
            types = op.get('types')
            if types == 'packable' and kind not in packable or isinstance(types, list) and kind not in types or not chosen(op, kind):
                continue
            if op['do'] == 'list':
                good = sum(a['nativeExport'] for a in kinds[kind])
                record((op['id'], kind, len(kinds[kind]), good, dict(Counter(plain(a['blocker']) for a in kinds[kind] if not a['nativeExport'])), 0, []))
                continue
            if op['do'] == 'validate':
                if kind == min(kinds):  # Every package at once needs much memory: 1 run for all types, before the others.
                    record(payload_job(side, op, readable))
                continue
            picked = sample(kind, op.get('sample_of', {}).get(kind, op.get('sample', rows['sample'])))
            if op['do'] == 'steps':
                jobs += [(files_job, (side, op, side.paks / x['package'], kind, x['guid'])) for x in picked]
                continue
            groups = [[x] for x in picked] if op.get('each') else chunks(picked, GUIDS_PER_RUN)
            needs = {x['package']: held[x['package']] for x in picked} if kind in rows['read_with'] else {}
            jobs += [(assets_job, (side, op, kind, group, base, needs)) for group in groups]
    for op in rows['packages']:
        pool = [p for p in smallest if (re.search(r'\(\d+\)', p) is not None) == (op['pick'] == 'patched')]
        if chosen(op, 'RPAK'):
            jobs += [(packages_job, (side, op, package)) for package in pool[: op['sample']]]
    vpks = sorted(p.name for p in (side.game / 'vpk').glob('*_dir.vpk'))
    jobs += [(game_job, (side, op, readable, vpks)) for op in rows['game'] if chosen(op)]
    wanted = [op for op in rows['files'] if chosen(op)]
    if not side.copy:
        for op in [op for op in wanted if '{copy}' in json.dumps(op['steps'])]:
            wanted.remove(op)
            record((op['id'], op['type'], 0, 0, {'not measured: it writes into a game and needs --copy': 0}, 0, []))
    extracted = vpk_samples(side, wanted) if any('vpk' in op for op in wanted) else {}
    for number, op in enumerate(wanted):
        files = list(extracted.get(number, []))
        if 'once' in op:
            files.append(str(side.game))
        if 'glob' in op:
            fits = (str(p) for p in side.game.glob(op['glob']) if 'holds' not in op or re.search(op['holds'], p.read_text(encoding='utf-8', errors='replace')))
            files += sorted(fits, key=order)[: op.get('sample')]
        if 'pak_type' in op:
            holders = Counter(a['package'] for a in kinds[op['pak_type']] if a['package'] in set(readable))
            files += [str(side.paks / p) for p, _ in holders.most_common(op['packages'])]
        if not files:
            record((op['id'], op['type'], 0, 0, {'the game has no such file': 0}, 0, []))
        jobs += [(files_job, (side, op, file)) for file in files]
    if jobs:
        with WorkerPool(pool_workers(options.threads, len(jobs), worker_mib=3000)) as pool:
            running = [(pool.submit(work, *args), args) for work, args in jobs]
            for done, args in running:
                try:
                    rows_done = done.result()
                    for row in rows_done if isinstance(rows_done, list) else [rows_done]:
                        record(row)
                except Exception as error:  # The program of 1 run ended; the other cells still count.
                    op, kind = args[1], args[2] if isinstance(args[2], str) and args[2] in kinds else args[1].get('type', 'RPAK')
                    record((op['id'], kind, 1, 0, {plain(f'harness: {type(error).__name__}: {error}'): 1}, 0, []))
    shutil.rmtree(side.scratch / 'vpk', ignore_errors=True)
    after = state_of(side.game)
    changed = sorted(name for name in {*before, *after} if before.get(name) != after.get(name))
    record(('files of the game left as they were', 'game', len(after), len(after) - len(changed), dict.fromkeys(changed, 1), 0, []))
    print(f'{len(results)} cells, {len(jobs)} runs, {time.time() - began:.0f} s')


def payload_job(side, op, packages):
    began, kind = time.time(), 'RPAK'
    code, out, err = side.native('validate', *packages, '--payloads')
    try:
        said = json.loads(out)
        checked, errors = said['assetPayloadsChecked'], Counter(map(plain, said['errors']))
    except (ValueError, KeyError):
        return op['id'], kind, 1, 0, {reason(code, out, err): 1}, time.time() - began, []
    return op['id'], kind, checked + sum(errors.values()), checked, dict(errors), time.time() - began, []


def rate(cell):
    return cell['ok'] / cell['tried'] if cell and cell['tried'] else None


def show(cell):
    return '-' if not cell or not cell['tried'] else f'{cell["ok"]:,}/{cell["tried"]:,}'


def usable(side):
    """A patch left over from another build of its package is no content of the game: it counts as 1 package, not by its assets."""
    left = {}
    for key, cell in side['cells'].items():
        for text in [t for t in cell['errors'] if key.endswith('|list') and ' is a patch for another ' in t]:
            cell['tried'] -= cell['errors'].pop(text)
            left[text.split(' is a patch')[0]] = text
    packages = side['cells'].get('RPAK|list')
    if packages:
        side['cells']['RPAK|packages that belong to this build'] = {
            'tried': packages['tried'], 'ok': packages['tried'] - len(left), 'errors': dict.fromkeys(left.values(), 1), 'seconds': 0}
    return side


RUNS = {  # what the rows without written steps call
    'list': ['list'], 'validate': ['validate'], 'export': ['export'], 'export-all': ['export'], 'put': ['patch'],
    'take': ['patch'], 'flatten': ['flatten'], 'build': ['packing'],
}


def commands(rows, host):
    """Every command of RUT: those of the written list and those the program names itself, with the rows that call it."""
    text = (ROOT / 'docs/manual/lists/commands.md').read_text(encoding='utf-8')
    names = [re.sub(r'\s+', ' ', name) for name in re.findall(r'^\| `([^`]+)` \|', text, re.M)]
    said = subprocess.run([host, 'help'], capture_output=True, encoding='utf-8', errors='replace').stdout
    for line in said.split('Module groups:')[0].splitlines():
        first = re.match(r'  ([a-z][\w|-]*)', line)
        names += first[1].split('|') if first else []
    groups = {name.split()[0] for name in names if ' ' in name}
    found = {name: [] for name in names if name != 'maps'}
    for op in [*rows['assets'], *rows['packages'], *rows['game'], *rows['files']]:
        called = [[name] for name in RUNS.get(op.get('do'), [])]
        for step in [*op.get('steps', []), *([op['run']] if 'run' in op else [])]:
            step = words(step)
            called.append(step[4:] if step[0] == '{python}' else step[1:])
        for step in called:
            name = ' '.join(step[:2]) if step[0] in groups and len(step) > 1 else step[0]
            name = name if name in found else step[0]
            if name in found and op not in found[name]:
                found[name].append(op)
    return found


def command_lines(rows, sides):
    """1 line per command: what its rows gave on each side, or why no row calls it."""
    lines, count = [], Counter()
    for name, ops in sorted(commands(rows, sides[1]['host']).items()):
        shown, rates = [], []
        for side in sides:
            cells = [c for key, c in side['cells'].items() if any(
                key.endswith('|' + op['id']) and ('type' not in op or key == f'{op["type"]}|{op["id"]}') for op in ops)]
            total = {'tried': sum(c['tried'] for c in cells), 'ok': sum(c['ok'] for c in cells)}
            shown.append(show(total))
            rates.append(rate(total))
        base, now, other = rates
        why = next((why for rule, why in rows['not_measured'].items() if re.fullmatch(rule, name)), '')
        if base is now is other is None:
            state = 'not measured: ' + (why or 'no row calls it')
        elif (base is not None and (now is None or now < base)) or (now is not None and (other is None or other < now)):
            state = 'gives less'
        else:
            state = 'same' if other == 1 else 'same, not complete'
        count[state.split(':')[0]] += 1
        lines.append(f'| `{name}` | {" | ".join(shown)} | {state} |')
    print('commands', dict(count))
    return lines, count


def table(options):
    base, now, other = (usable(json.loads(Path(p).read_text(encoding='utf-8'))) for p in (options.base, options.now, options.other))
    rows = []
    for key in sorted({*base['cells'], *now['cells'], *other['cells']}):
        cells = [side['cells'].get(key) for side in (base, now, other)]
        kind, name = key.split('|')
        b, n, o = map(rate, cells)
        state = 'worse than before' if b is not None and (n is None or n < b) else ''
        if not state and o is not None and o < 1:
            state = 'fails on both' if n is not None and n <= o else 'worse than the other game'
        if not state and n is not None and n < 1:
            state = 'fails on the first game only'
        rows.append({'type': kind, 'operation': name, 'state': state, 'base': cells[0], 'now': cells[1], 'other': cells[2]})
    ranks = ['worse than before', 'worse than the other game', 'fails on the first game only', 'fails on both', '']
    rows.sort(key=lambda r: (ranks.index(r['state']), rate(r['other']) or 0, r['type'], r['operation']))
    lines = [
        '# What RUT can do, measured', '',
        f'Worked / tried. Before: `{base["host"]}` on `{base["game"]}`. Now: `{now["host"]}` on the same game. {other["name"]}: the same build on `{other["game"]}`.', '',
        f'| Type | Operation | {base["name"]} | {now["name"]} | {other["name"]} | State | Most frequent error |', '|---|---|---|---|---|---|---|',
    ]
    for row in rows:
        cell = row['other'] if row['state'] != 'worse than before' else row['now']
        errors = (cell or row['now'] or {}).get('errors', {}) if row['state'] else {}
        text = '; '.join(f'{n}x {t}' for t, n in sorted(errors.items(), key=lambda x: -x[1])[:2]).replace('|', '/')
        lines.append(f'| {row["type"]} | {row["operation"]} | {show(row["base"])} | {show(row["now"])} | {show(row["other"])} | {row["state"] or "ok"} | {text} |')
    by_command, count = command_lines(json.loads(Path(options.table).read_text(encoding='utf-8')), (base, now, other))
    lines += [
        '', '## By command', '',
        f'{sum(count.values())} commands: ' + ', '.join(f'{n} {state}' for state, n in count.most_common()) + '.', '',
        f'| Command | {base["name"]} | {now["name"]} | {other["name"]} | State |', '|---|---|---|---|---|', *by_command,
    ]
    Path(options.markdown).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    if options.json:
        Path(options.json).write_text(json.dumps(rows, indent=1), encoding='utf-8', newline='\n')
    print(Counter(r['state'] or 'ok' for r in rows))
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    actions = parser.add_subparsers(dest='action', required=True)
    one = actions.add_parser('measure')
    one.add_argument('name')
    one.add_argument('--game', required=True)
    one.add_argument('--out', required=True)
    one.add_argument('--host', default=str(ROOT / 'build/resource_universal.exe'))
    one.add_argument('--tree', default=str(ROOT))
    one.add_argument('--scratch', required=True)
    one.add_argument('--only', default='')
    one.add_argument('--keep', help='keeps the packages that were made, for a test in the game')
    one.add_argument('--copy', help='a test copy of the game: rows that write into a game use it')
    one.add_argument('--table', default=str(TABLE), help='the operations to measure')
    one.add_argument('--threads', type=int, default=6)
    two = actions.add_parser('table')
    for name in ('markdown', 'base', 'now', 'other'):
        two.add_argument(name)
    two.add_argument('--json')
    two.add_argument('--table', default=str(TABLE), help='the operations that were measured')
    options = parser.parse_args()
    return measure(options) if options.action == 'measure' else table(options)


if __name__ == '__main__':
    raise SystemExit(main())
