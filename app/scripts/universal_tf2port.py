"""Port the source-game (TF|2) assets a mod needs on the player's own PC, from the player's own install.

A shared mod carries no TF|2 data. It carries a manifest (source-content.json) that names what it needs. RUT finds the
player's TF|2 install, runs the existing porter on exactly those assets and installs the result as a separate local mod
through ReDeploy, so ReDeploy can roll it back. The shared mod and the stock game files are never changed.

  derive  what a mod needs from TF|2, read from its paks
  share   a copy of the mod without the TF|2 content, with the manifest; only content this PC could make again is removed
  check   is TF|2 installed, what is present, what can be ported, what cannot and why
  port    port the missing assets, build the local mod and optionally install it

Games, folders, routes and porter options are data: modules/ReDeploy/profiles/tf2port/source-content.json.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tempfile

import rut_paths
import universal_redeploy as redeploy
from universal_mod_files import mod_vdf
from universal_transactions import inside, sha256

ROOT = Path(__file__).resolve().parents[2]
PROFILE_FILE = (Path(__file__).resolve().parents[2] / 'modules/ReDeploy/profiles/tf2port/source-content.json')
MANIFEST_SCHEMA = 'resource-source-content-v1'
LOCAL_SCHEMA = 'resource-local-content-v1'
RESULT_SCHEMA = 'resource-source-content-result-v1'
COMMAND_CHARS = 30000  # CreateProcess takes 32,767 characters; long queries are split, never cut


def load_profile(path=None):
    data = json.loads(PROFILE_FILE.read_text(encoding='utf-8'))
    if path:
        data = redeploy._merge(data, json.loads(Path(path).read_text(encoding='utf-8-sig')))
    return data


def say(text):
    print(text, file=sys.stderr, flush=True)


def stage(key, done=0, total=0):
    """1 progress line for a caller that shows it: the step (read, convert, check) and how many source files are through."""
    say(f'tf2port-stage {key} {done} {total}')


def guid_key(value):
    return f'0x{int(str(value), 16):016x}'


def name_guid(name):
    if str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting') not in sys.path:
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting'))
    from resource_model.identity import asset_guid

    return guid_key(hex(asset_guid(name)))


# ---------------------------------------------------------------- the existing tools


class Tools:
    """ReSearch (list, index, locate, export) and the porter, as the commands RUT already has."""

    def __init__(self, cache=None):
        self.cache = (rut_paths.WORKSPACE / 'cache/source-content')

    def _json(self, args):
        done = subprocess.run([str(rut_paths.ROOT / 'build/resource_universal.exe'), *map(str, args)], capture_output=True, text=True, encoding='utf-8', errors='replace')
        try:
            return json.loads(done.stdout[done.stdout.index('{'):])
        except ValueError:
            raise RuntimeError((done.stderr or done.stdout).strip()[-500:] or f'ReSearch stopped with code {done.returncode}') from None

    def list(self, packages, *filters):
        data = self._json(['list', *packages, *filters])
        if data.get('passed') is False:
            raise RuntimeError(data.get('error') or '; '.join(data.get('errors', [])) or 'ReSearch could not list the package')
        return data['assets']

    def index(self, name, folders):
        """Index folders (unchanged packages are reused). Returns the cache file and the packages that could not be read."""
        self.cache.mkdir(parents=True, exist_ok=True)
        key = hashlib.sha256('\n'.join(sorted(str(f).casefold() for f in folders)).encode()).hexdigest()[:16]
        cache = self.cache / f'{name}-{key}.cache'
        data = self._json(['index', *folders, '--cache', cache])
        if not data.get('packages'):
            raise RuntimeError(data.get('error') or 'No package could be indexed')
        return cache, data.get('errors', [])

    def locate(self, cache, *, guids=(), names=()):
        """{guid or name: [candidate]} for exact GUIDs and exact names."""
        out, batch, size = {}, [], 0

        def flush():
            for row in self._json(['locate', '--cache', cache, *batch])['queries'] if batch else ():
                out[row['query']] = row['candidates']

        for flag, value in [('--guid', g) for g in guids] + [('--name-exact', n) for n in names]:
            cost = len(flag) + len(value) + 4
            if size + cost > COMMAND_CHARS:
                flush()
                batch, size = [], 0
            batch += [flag, value]
            size += cost
        flush()
        found = {g: out.get(g[2:], []) for g in guids}
        found.update({n: out.get(n, out.get(n.casefold(), [])) for n in names})
        return found

    def extract(self, package, name, folder):
        """One archive file, decoded, below folder."""
        self._json(['export', package, '--name-exact', name, '--model-format', 'native', '--no-auto-dependencies', '--out', folder])
        path = Path(folder) / name
        if not path.is_file():
            raise RuntimeError(f'{name} could not be read from {Path(package).name}')
        return path

    def porter(self, args):
        """Run one porting command. Returns its JSON result; the porter's own messages go to stderr."""
        command = [sys.executable, str(rut_paths.ROOT / 'app/scripts/universal_worker.py'), 'porting', *map(str, args), '--json']
        done = subprocess.run(command, stdout=subprocess.PIPE, text=True, encoding='utf-8', errors='replace')
        try:
            data = json.loads(done.stdout[done.stdout.index('{'):])
        except ValueError:
            data = {'status': 'failed', 'error': f'The porter stopped with code {done.returncode}'}
        return data


# ---------------------------------------------------------------- the source install


def _registry_values(discovery, hives):
    try:
        import winreg
    except ImportError:
        return
    for row in discovery.get('registry', ()):
        for hive in hives:
            for view in (winreg.KEY_WOW64_64KEY, winreg.KEY_WOW64_32KEY):
                try:
                    with winreg.OpenKey(getattr(winreg, hive), row['key'], 0, winreg.KEY_READ | view) as key:
                        for value in row['values']:
                            yield winreg.QueryValueEx(key, value)[0]
                except OSError:
                    continue


def _steam_install(source_id):
    sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReAudition/audio_authoring'))
    try:
        import audio_profiles
        import reaudition_tf2

        row = audio_profiles.profile(source_id)
        known = source_id in (row['id'], *row.get('aliases', ()))
        return reaudition_tf2.steam_install(row['steam_app']) if known and row.get('steam_app') else None
    finally:
        sys.path.pop(0)


def find_source(profile, source_id, chosen=None):
    """The install folder of the source game, or None. A folder counts only when it holds the game and its content."""
    source = profile['sources'][source_id]
    games = json.loads((ROOT / profile['game_profiles']).read_text(encoding='utf-8-sig'))
    game = games['games'][source_id]

    def valid(folder):
        return (folder / game['executable']).is_file() and any((folder / c).is_dir() for c in source['content'])

    if chosen:
        if not valid(Path(chosen)):
            raise ValueError(f'{source["label"]} is not in {chosen}')
        return Path(os.path.abspath(chosen))

    def candidates():
        if steam := _steam_install(source_id):
            yield steam
        discovery = game.get('discovery', {})
        yield from map(Path, _registry_values(discovery, games['discovery']['registryHives']))
        for store in games['discovery']['storeRoots']:
            if base := os.environ.get(store['env']):
                for name in discovery.get('folderNames', ()):
                    yield Path(base) / store['path'] / name

    return next((Path(os.path.abspath(c)) for c in candidates() if valid(c)), None)


class Source:
    """Lookups in one source install. The full index is made only when a recorded location does not answer."""

    def __init__(self, tools, profile, source_id, root):
        self.tools, self.root, self.data = tools, Path(root), profile['sources'][source_id]
        self._cache = self._models = None
        self._contents = {}
        self.unreadable = []

    def _index(self):
        if self._cache is None:
            say(f'Reading the {self.data["label"]} packages. The first time takes a minute or more.')
            folders = [self.root / c for c in self.data['content'] if (self.root / c).is_dir()]
            self._cache, self.unreadable = self.tools.index('source', folders)
        return self._cache

    def rel(self, package):
        return Path(package).relative_to(self.root).as_posix()

    def holders(self, guids):
        """{guid: [package]} from the index."""
        found = self.tools.locate(self._index(), guids=sorted(guids)) if guids else {}
        return {g: sorted({str(c['package']) for c in rows}) for g, rows in found.items()}

    def packages_with(self, names):
        """{material name: [package]} by GUID, which is the hash of the name."""
        keys = {n: name_guid(n) for n in names}
        found = self.holders(set(keys.values()))
        return {n: found[k] for n, k in keys.items()}

    def contents(self, packages):
        """{package: {guid: dependencies}}, read from the packages themselves."""
        for package in packages:
            if package not in self._contents:
                self._contents[package] = {guid_key(a['guid']): {guid_key(d) for d in a.get('dependencies', ())} for a in self.tools.list([package]) if a.get('guid')}
        return {p: self._contents[p] for p in packages}

    def models(self):
        """{file stem as the porter spells it: [(archive, name)]}"""
        if self._models is None:
            archives, self._models = sorted(self.root.glob(self.data['model_archives'])), {}
            for row in self.tools.list(archives, '--type', self.data['model_type']) if archives else ():
                stem = porter_stem(PurePosixPath(row['name'].replace('\\', '/')).stem)
                self._models.setdefault(stem, []).append((row['package'], row['name']))
        return self._models

    def find_model(self, stem, digest, hint=None):
        """(archive, name, SHA-256) of the model whose content starts with digest, else None."""
        rows = list(dict.fromkeys(self.models().get(stem, ())))
        if hint:
            rows.sort(key=lambda r: (self.rel(r[0]) != hint[0], r[1] != hint[1]))
        for archive, name in rows:
            with tempfile.TemporaryDirectory() as folder:
                found = sha256(self.tools.extract(archive, name, Path(folder) / 'x'))
            if found.startswith(digest):
                return archive, name, found
        return None


def porter_stem(stem):
    return re.sub('[^a-z0-9_]', '_', stem.casefold()).strip('_')


# ---------------------------------------------------------------- what a mod needs


def material_sources(name, rule):
    """Source names a ported material can come from, longest first."""
    folder, _, leaf = name[: -len(rule['extension'])].rpartition('/')
    parts = leaf.split(rule['separator'])
    return [f'{folder}/{rule["separator"].join(parts[:n])}{rule["extension"]}' for n in range(len(parts), 0, -1)]


def mod_paks(folder):
    """{pak file: {guid: asset}} of a mod folder."""
    return sorted(p for p in (Path(folder) / redeploy.PAKS_DIR).rglob('*' + redeploy.PAKS['suffix']) if p.is_file())


def pak_lists(folder):
    """{pak file name in lower case: {platform: {'preload': bool, 'levels': {level: context}}}}"""
    listed, _, _ = redeploy._paks(Path(folder), Path(folder), ())
    out = {}
    for platform, data in listed.items():
        for name in data['preload']:
            out.setdefault(name.casefold(), {}).setdefault(platform, {'preload': False, 'levels': {}})['preload'] = True
        for level, rows in data['levels'].items():
            for row in rows:
                if row['context'] != 'never':
                    out.setdefault(row['pak'].casefold(), {}).setdefault(platform, {'preload': False, 'levels': {}})['levels'][level] = row['context']
    return out


def derive(tools, source, profile, folder=None, requirements=None):
    """The source assets a mod needs: from its own paks and from a list of names it uses but does not carry."""
    rules, assets, holders = profile['evidence'], {}, {}
    for pak in mod_paks(folder) if folder else ():
        for row in tools.list([pak]):
            if row.get('guid'):
                key = guid_key(row['guid'])
                assets.setdefault(key, {**row, 'guid': key, 'dependencies': [guid_key(d) for d in row.get('dependencies', ())]})
                holders.setdefault(key, set()).add(pak.relative_to(folder).as_posix())
    wanted = {}
    for row in (requirements or {}).get('assets', ()):
        kind = profile['requirement_types'].get(row['type'], row['type'])
        name = row['name'].replace('\\', '/').casefold()
        key = name_guid(name)
        wanted[key] = {'guid': key, 'type': kind, 'name': name, 'dependencies': [], 'used_by': row.get('used_by', [])}
    everything = {**wanted, **assets}
    # Materials: the source name is the longest part of the ported name that the source game has.
    tries = {k: material_sources(a['name'], rules['matl']) for k, a in everything.items() if a['type'] == 'matl' and a['name'].endswith(rules['matl']['extension'])}
    known = source.packages_with(sorted({n for names in tries.values() for n in names})) if tries else {}
    origin = {k: found for k, names in tries.items() if (found := next((n for n in names if known[n]), None))}
    units, unknown = [], []
    reached = set()
    for key, asset in sorted(everything.items(), key=lambda kv: kv[1]['name']):
        if asset['type'] != 'mdl_' or not (match := re.match(rules['mdl_']['route'], asset['name'])):
            continue
        model = source.find_model(match['stem'], match['hash'])
        if not model:
            unknown.append({'guid': key, 'type': 'mdl_', 'name': asset['name'], 'reason': f'No model in this {source.data["label"]} install has the content this one was made from'})
            continue
        closure, queue = set(), [key]
        while queue:
            for dep in everything.get(queue.pop(), {}).get('dependencies', ()):
                if dep in everything and dep not in closure:
                    closure.add(dep)
                    queue.append(dep)
        reached |= closure
        units.append({'type': 'mdl_', 'guid': key, 'name': asset['name'], 'source': model[1], 'archive': source.rel(model[0]), 'sha256': model[2],
                      'materials': sorted({origin[k] for k in closure if k in origin}) if key in assets else None, 'used_by': asset.get('used_by', [])})
    lone = {}
    for key, name in origin.items():
        if key not in reached:
            lone.setdefault(name, []).append(key)
    for name, keys in sorted(lone.items()):
        units.append({'type': 'matl', 'guid': keys[0], 'name': everything[keys[0]]['name'], 'source': name, 'materials': [name],
                      'used_by': sorted({u for k in keys for u in everything[k].get('used_by', [])})})
    for key, asset in wanted.items():
        if key not in {u['guid'] for u in units} and key not in origin and key not in {u['guid'] for u in unknown}:
            unknown.append({'guid': key, 'type': asset['type'], 'name': asset['name'], 'reason': f'Its {source.data["label"]} source is not known'})
    return {'units': units, 'unknown': unknown, 'assets': assets, 'holders': holders, 'identified': {u['guid'] for u in units} | set(origin)}


# ---------------------------------------------------------------- porting


def closure(roots, tables):
    """GUIDs the roots use, directly or through other assets, as far as the tables know them."""
    seen, queue = set(roots), list(roots)
    while queue:
        key = queue.pop()
        for table in tables:
            for dep in table.get(key, ()):
                if dep not in seen:
                    seen.add(dep)
                    queue.append(dep)
    return seen


def choose_packages(named, holders, contents, rank, absent):
    """Packages for the materials a model names and for all those materials use, or None.

    A named material needs exactly 1 provider, because the porter refuses 2. What it uses may come from any package.
    holders(guids) gives the packages of each GUID, contents(packages) their tables. GUIDs that no package of the game
    has are added to absent: the porter decides about those.
    """
    chosen, named = {}, set(named)
    while True:
        have = set().union(*chosen.values()) if chosen else set()
        first = named - have
        lacking = first or closure(named, chosen.values()) - have - absent
        if not lacking:
            return list(chosen)
        found = holders(lacking)
        if not first:
            absent |= {g for g in lacking if not found.get(g)}
            lacking -= absent
            if not lacking:
                continue
        tables = contents(sorted({p for g in lacking for p in found.get(g, ())} - chosen.keys()))
        fits = {p: t for p, t in tables.items() if not (named & have & t.keys())}
        if not fits:
            return None
        outside = lambda t: len(closure(named & t.keys(), [t]) - t.keys() - absent) if first else 0  # noqa: E731
        best = max(fits, key=lambda p: (len(fits[p].keys() & lacking), -outside(fits[p]), rank(p)))
        chosen[best] = fits[best]


class Port:
    """Port units with the existing porter: 1 run for units that share packages and collision mode, then 1 merged pak."""

    def __init__(self, tools, source, profile, targets, work, surfaces=None):
        self.tools, self.source, self.profile, self.targets, self.work, self.surfaces = tools, source, profile, targets, Path(work), surfaces
        self.runs = 0
        patch = re.compile(source.data['patch_suffix'])
        self.rank = lambda p: (int(m[1]) if (m := patch.search(Path(p).stem)) else 0, str(p).casefold())

    def prepare(self, units):
        """Find every source file. Returns (ready units, blocked units with a reason)."""
        ready, blocked = [], []
        for at, unit in enumerate(units):
            stage('read', at, len(units))
            unit = dict(unit)
            if unit['type'] == 'mdl_':
                stem = porter_stem(PurePosixPath(unit['source']).stem)
                found = self.source.find_model(stem, unit['sha256'], (unit['archive'], unit['source']))
                if not found:
                    blocked.append({**unit, 'reason': f'This {self.source.data["label"]} install has a different version of the model'})
                    continue
                folder = self.work / 'models' / hashlib.sha256(found[1].encode()).hexdigest()[:16]
                unit['file'] = folder / found[1] if (folder / found[1]).is_file() else self.tools.extract(found[0], found[1], folder)
                if unit.get('materials') is None:
                    unit['materials'] = self.model_materials(unit['file'])
            ready.append(unit)
        out = []
        for unit in ready:
            named = {name_guid(m) for m in unit['materials']}
            absent = set(unit.get('absent', ()))
            packages = self.recorded(unit, named, absent)
            if packages is None:
                absent = set()
                packages = choose_packages(named, self.source.holders, self.source.contents, self.rank, absent)
            if packages is None:
                gone = [g for g, where in self.source.holders(named).items() if not where]
                label = self.source.data['label']
                blocked.append({**unit, 'reason': f'{len(gone)} of its materials are not in this {label} install' if gone else f'RUT found no set of {label} packages that holds each of its materials exactly once'})
            else:
                out.append({**unit, 'packages': sorted(map(self.source.rel, packages)), 'absent': sorted(absent)})
        return out, blocked

    def recorded(self, unit, named, absent):
        """The packages the author's PC used, when this install has them and they still answer. Needs no index."""
        paths = [self.source.root / p for p in unit.get('packages', ())]
        if not all(p.is_file() and inside(p, self.source.root) for p in paths) or (named and not paths):
            return None
        tables = self.source.contents(list(map(str, paths)))
        if any(sum(g in t for t in tables.values()) != 1 for g in named):
            return None
        lacking = closure(named, tables.values()) - set().union(*tables.values()) - absent
        return None if lacking else list(tables)

    def model_materials(self, path):
        """Source materials of a model known by name only: the porter says which ones it looks for."""
        plan = self.tools.porter(['plan', path, '--physics', 'omit'])
        asked = [m.rpartition('missing material ')[2] for r in plan.get('rows', plan.get('assets', ())) for m in r.get('missing_dependencies', ()) if 'missing material ' in m]
        names = {m: [f'material/{m}{s}.rpak'.replace('\\', '/').casefold().replace('material/material/', 'material/') for s in ('', *self.source.data['material_suffixes'])] for m in asked}
        known = self.source.packages_with(sorted({n for v in names.values() for n in v})) if names else {}
        return sorted(next((n for n in v if known[n]), v[0]) for v in names.values())

    def run(self, units, mode, pack, name):
        self.runs += 1
        out, options = self.work / f'run{self.runs}', self.profile['port']
        request = {'schema': 'resource-port-selection-v1', 'source_reader': 'resource-retriever', 'files': [str(u['file']) for u in units if u['type'] == 'mdl_'],
                   'packages': [str(self.source.root / p) for p in sorted({p for u in units for p in u['packages']})],
                   'assets': [{'guid': name_guid(u['source']), 'name': u['source'], 'type': 'matl', 'container_type': 'RPAK'} for u in units if u['type'] == 'matl']}
        path = self.work / f'run{self.runs}.json'
        path.write_text(json.dumps(request), encoding='utf-8')
        args = ['port', '--request', path, '--output', out, '--name', name, '--target', self.source.data['target'], '--physics', mode,
                '--material-policy', options['material_policy'], '--deduplicate', '--work-cache', self.work / 'cache']
        # The archive of a model also holds the loose materials that are in no RPAK.
        for package in [*request['packages'], *sorted({str(self.source.root / u['archive']) for u in units if u['type'] == 'mdl_'})]:
            args += ['--source-package', package]
        for package in self.targets:
            args += ['--target-package', package]
        if self.surfaces and mode == 'map':
            args += ['--model-surface-manifest', self.surfaces]
        result = self.tools.porter(args + (['--pack'] if pack else []))
        # Mode map can still make a model without collision. The porter records the mode it used for each model.
        records = [json.loads(p.read_text(encoding='utf-8')) for p in out.glob('*/job_*/model-conversion.json')]
        result['visual_only'] = {r['source_sha256'] for r in records if r['physics']['mode'] == 'omit'}
        return result

    def groups(self, units):
        """Units whose packages can be used together: no material of the group has 2 providers."""
        groups = []
        for unit in units:
            for group in groups:
                packages = {p for u in (*group['units'], unit) for p in u['packages']}
                named = {name_guid(m) for u in (*group['units'], unit) for m in u['materials']}
                tables = self.source.contents([str(self.source.root / p) for p in sorted(packages)]).values()
                if group['collision'] == unit['collision'] and all(sum(g in t for t in tables) == 1 for g in named):
                    group['units'].append(unit)
                    break
            else:
                groups.append({'collision': unit['collision'], 'units': [unit]})
        return groups

    def port(self, units, name):
        """(pak or None, ported units, blocked units)."""
        ready, blocked = self.prepare(units)
        modes = self.profile['port']['collision']
        ready = [{**u, 'collision': u['collision'] if u.get('collision') in modes else modes[0] if u['type'] == 'mdl_' else modes[-1]} for u in ready]
        done, single = [], []
        groups = self.groups(ready)
        stage('convert', 0, len(ready))
        for group in groups:
            result = self.run(group['units'], group['collision'], len(groups) == 1, name)
            if result.get('status') == 'complete':
                done.append((result, group['units']))
                stage('convert', sum(len(us) for _, us in done), len(ready))
            else:
                single += [(u, result) for u in group['units']]
        # A run stops at its first problem, so its units are tried alone to find which ones cannot be ported.
        passed = []
        for unit, failure in single:
            for mode in [unit['collision'], *(m for m in modes if m != unit['collision'])] if unit['type'] == 'mdl_' else [unit['collision']]:
                if len(single) > 1 or mode != unit['collision']:
                    failure = self.run([unit], mode, False, name)
                if failure.get('status') == 'complete':
                    passed.append({**unit, 'collision': mode})
                    break
            else:
                blocked.append({**unit, 'reason': porter_reason(failure)})
        regrouped = self.groups(passed)
        for group in regrouped:
            result = self.run(group['units'], group['collision'], not done and len(regrouped) == 1, name)
            if result.get('status') == 'complete':
                done.append((result, group['units']))
            else:
                blocked += [{**u, 'reason': porter_reason(result)} for u in group['units']]
        if not done:
            return None, [], blocked
        ported = [{**u, 'collision': 'omit'} if u.get('sha256') in r['visual_only'] else u for r, us in done for u in us]
        if len(done) == 1 and done[0][0].get('rpak'):
            return Path(done[0][0]['rpak']), ported, blocked
        merged = self.tools.porter(['merge', *(r['manifest'] for r, _ in done), '--output', self.work / 'merged', '--name', name, '--pack'])
        if merged.get('status') != 'complete':
            return None, [], blocked + [{**u, 'reason': porter_reason(merged)} for u in ported]
        return Path(merged['rpak']), ported, blocked


def porter_reason(result):
    """The porter's own reason without the working folder it names."""
    return re.sub(r'^\S+ \([A-Za-z]:[^)]*\): ', '', str(result.get('error') or 'The porter gave no reason'))


def pack_name(mod_id, source_id):
    return f'{source_id}_local_{hashlib.sha256(redeploy.normalized_id(mod_id).encode()).hexdigest()[:16]}'


def made(tools, pak):
    return {guid_key(a['guid']): a for a in tools.list([pak]) if a.get('guid')} if pak else {}


# ---------------------------------------------------------------- share


def _drop_entries(path, names, kind):
    """Remove pak names from preload.rson or a level's settings, keeping the rest of the file as it is."""
    raw = path.read_bytes()
    text = redeploy._text(path)
    for name in names:
        token = re.escape(name)
        if kind == 'preload':
            text = re.sub(rf'(?im)(?:^[ \t]*"?{token}"?[ \t]*,?[ \t]*(?:\r?\n|$))|(?<=[\s,\[])"?{token}"?(?=[\s,\]])[ \t]*,?', '', text)
        else:
            text = re.sub(rf'(?im)^[ \t]*"{token}"[ \t]+"[^"]*"[ \t]*(?:\r?\n|$)|"{token}"[ \t]+"[^"]*"', '', text)
    path.write_bytes(redeploy._encode_like(raw, text))


def share(tools, source, profile, source_id, folder, out, targets, work, requirements=None, surfaces=None):
    """A copy of a mod that holds no recognised source content, with the manifest of what it needs."""
    folder, out = Path(folder).resolve(), Path(out).resolve()
    if (folder / profile['local_marker']).is_file():
        raise ValueError(f'This mod holds {source.data["label"]} content made on this PC. It cannot be shared.')
    if out.exists():
        raise ValueError('Choose an output folder that does not exist')
    if inside(out, folder) or inside(folder, out):
        raise ValueError('The output folder must be outside the mod folder')
    fields, problems, *_ = redeploy._settings(folder)
    if problems:
        raise ValueError('; '.join(problems))
    mod_id = fields[redeploy.ID_KEY.casefold()]
    need = derive(tools, source, profile, folder, requirements)
    result = {'schema': RESULT_SCHEMA, 'mod': mod_id, 'unknown': need['unknown'], 'out': None}
    if not need['units']:
        return {**result, 'ok': True, 'needs': 0, 'message': f'No {source.data["label"]} content was recognised in this mod. Share it as it is.'}
    pak, ported, blocked = Port(tools, source, profile, targets, work, surfaces).port(need['units'], pack_name(mod_id, source_id))
    again = made(tools, pak)
    remove, mixed, kept_unknown = [], [], 0
    for path in mod_paks(folder):
        rel = path.relative_to(folder).as_posix()
        held = {k for k, h in need['holders'].items() if rel in h}
        if held and held <= again.keys():
            remove.append(path)
        elif held & need['identified']:
            mixed.append({'pak': rel, 'recognised': len(held & need['identified']), 'cannot_be_made_again': [need['assets'][k]['name'] for k in sorted(held - again.keys())]})
        else:
            kept_unknown += len(held)
    result.update(needs=len(ported), blocked=[public(u) for u in blocked], unrecognised_assets=kept_unknown)
    if mixed:
        return {**result, 'ok': False, 'mixed': mixed, 'errors': [{'message': f'{len(mixed)} paks mix {source.data["label"]} content with content that cannot be made again on another PC. Pack the 2 kinds separately, then share.'}]}
    lists = pak_lists(folder)
    load = {}
    for path in remove:
        for platform, row in lists.get(path.name.casefold(), {}).items():
            if path.relative_to(folder).parts[1] == platform:
                target = load.setdefault(platform, {'preload': False, 'levels': {}})
                target['preload'] |= row['preload']
                for level, context in row['levels'].items():
                    target['levels'][level] = context if target['levels'].get(level, context) == context else redeploy.PAKS['contexts'][-1]
    streams = lambda paths: {Path(s['ref']).name.casefold() for p in paths for s in redeploy.rpak_info(p).get('streams', ())}  # noqa: E731
    orphans = streams(remove) - streams([p for p in mod_paks(folder) if p not in remove])
    skip = set(remove) | {p for r in remove for p in r.parent.iterdir() if p.name.casefold() in orphans}
    guids = {k for k, h in need['holders'].items() if any(p.relative_to(folder).as_posix() in h for p in remove)}
    manifest = {
        'schema': MANIFEST_SCHEMA, 'source': source_id, 'mod': mod_id, 'load': load,
        'units': [public(u) for u in ported],
        'assets': [{'guid': k, 'type': need['assets'][k]['type'], 'name': need['assets'][k]['name']} for k in sorted(guids)],
    }
    staged = out.with_name(out.name + '.partial')
    try:
        shutil.copytree(folder, staged, ignore=lambda d, names: [n for n in names if Path(d) / n in skip])
        names = {p.name for p in remove}
        for listing in (staged / redeploy.PAKS_DIR).rglob(redeploy.PAKS['preload_list']):
            here = {p.name for p in remove if p.parent.name == listing.parent.name}
            _drop_entries(listing, here, 'preload')
            left = redeploy._rson_arrays(listing)
            if {n.casefold() for n in left.get(redeploy.PAKS['preload_key'], ())} & {n.casefold() for n in here}:
                raise RuntimeError(f'{listing.name} could not be edited')
            if not any(left.values()):
                listing.unlink()
        for settings in (staged / redeploy.PAKS['level_settings_dir']).glob('*' + redeploy.PAKS['level_settings_suffix']):
            _drop_entries(settings, names, 'level')
        (staged / profile['manifest']).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        os.replace(staged, out)
    finally:
        shutil.rmtree(staged, ignore_errors=True)
    return {**result, 'ok': True, 'out': str(out), 'removed': [p.relative_to(folder).as_posix() for p in remove], 'assets': len(guids),
            'message': f'{len(guids)} assets from {source.data["label"]} were left out. Players make them from their own install.'}


def public(unit):
    """A unit as it is written to a manifest or a report: names and hashes, no local paths."""
    return {k: v for k, v in unit.items() if k != 'file'}


# ---------------------------------------------------------------- check and port


def read_manifest(path, profile):
    path = Path(path)
    data = json.loads((path / profile['manifest'] if path.is_dir() else path).read_text(encoding='utf-8-sig'))
    if data.get('schema') != MANIFEST_SCHEMA or data.get('source') not in profile['sources']:
        raise ValueError('Not a list of needed game content that this RUT version can read')
    for unit in data['units']:
        for value in (unit['source'], unit.get('archive', ''), *unit.get('packages', ())):
            parts = PurePosixPath(value.replace('\\', '/'))
            if parts.is_absolute() or ':' in value or '..' in parts.parts:
                raise ValueError('The list of needed game content names a file outside the game: ' + value)
    for platform, row in data['load'].items():
        for name in (platform, *row['levels']):
            if not re.fullmatch(r'[A-Za-z0-9_.-]+', name) or set(name) == {'.'}:
                raise ValueError('The list of needed game content has an invalid folder or level name: ' + name)
    return data


def installed_guids(tools, game):
    """GUIDs of the paks of the enabled mods. Stock paks cannot hold ported content: its GUIDs were free there."""
    found, unread = set(), []
    for mod in redeploy.scan(game)['mods']:
        if mod['load_state'] not in redeploy.PAKS['resident_load_states']:
            continue
        root = Path(game) / redeploy.MODS_DIR / mod['folder']
        listed = pak_lists(root)
        for pak in mod_paks(root):
            if pak.name.casefold() in listed:
                try:
                    found |= made(tools, pak).keys()
                except (RuntimeError, OSError) as exc:
                    unread.append({'pak': f'{mod["folder"]}/{pak.name}', 'message': str(exc)})
    return found, unread


def check(tools, profile, manifest, game=None, source_root=None, work=None):
    """What the player has, what can be ported and what is skipped without it. Writes nothing to a game."""
    label = profile['sources'][manifest['source']]['label']
    present, unread = installed_guids(tools, game) if game else (set(), [])
    needed = [a for a in manifest['assets'] if a['guid'] not in present]
    root = find_source(profile, manifest['source'], source_root)
    units = [u for u in manifest['units'] if u['guid'] not in present]
    result = {'ok': True, 'schema': RESULT_SCHEMA, 'mod': manifest['mod'], 'source': manifest['source'], 'label': label,
              'source_root': str(root) if root else None, 'needed': len(manifest['assets']), 'present': len(manifest['assets']) - len(needed),
              'unread': unread, 'can_port': [], 'cannot_port': []}
    if needed and not units:
        units = manifest['units']
    if not needed:
        result.update(state='complete', message=f'All {label} content of this mod is installed.')
    elif root is None:
        result.update(state='no_source', cannot_port=[{**public(u), 'reason': f'{label} is not installed'} for u in units],
                      message=f'This mod needs {len(needed)} assets from {label}. {label} was not found on this PC.')
    else:
        with tempfile.TemporaryDirectory(dir=work) as folder:
            ready, blocked = Port(tools, Source(tools, profile, manifest['source'], root), profile, (), folder).prepare(units)
        result.update(can_port=[public(u) for u in ready], cannot_port=[public(u) for u in blocked], state='offer' if ready else 'blocked')
        result['message'] = (f'This mod needs {len(needed)} assets from {label}. RUT can port them from your install.' if not blocked else
                             f'This mod needs {len(needed)} assets from {label}. RUT can port {len(ready)} of {len(units)} source files from your install.')
    if needed:
        skipped = sorted({a['name'] for a in needed if a['type'] in ('mdl_', 'matl')})
        result['if_declined'] = {'message': f'The mod still works. {len(needed)} assets from {label} are missing, so models that use them show the game\'s error model.', 'assets': skipped}
    return result


def port(tools, profile, manifest, out, *, game=None, source_root=None, targets=(), install=False, dry_run=False, work=None, surfaces=None):
    """Port the needed content into a local mod folder and optionally install it with ReDeploy."""
    root = find_source(profile, manifest['source'], source_root)
    label = profile['sources'][manifest['source']]['label']
    if root is None:
        raise ValueError(f'{label} was not found on this PC')
    out = Path(out).resolve()
    if out.exists():
        raise ValueError('Choose an output folder that does not exist')
    if inside(out, root) or (game and inside(out, game)):
        raise ValueError('The output folder must be outside the game folders')
    if install and not dry_run:
        redeploy._game_closed(Path(game))
    mod_id = manifest['mod'] + profile['local_id_suffix']
    name = pack_name(manifest['mod'], manifest['source'])
    with tempfile.TemporaryDirectory(dir=work) as folder:
        pak, ported, blocked = Port(tools, Source(tools, profile, manifest['source'], root), profile, targets, folder, surfaces).port(manifest['units'], name)
        stage('check')
        content = made(tools, pak)
        wanted = {a['guid']: a for a in manifest['assets']}
        absent = [wanted[k] for k in sorted(wanted.keys() - content.keys())]
        result = {'ok': bool(pak) and len(absent) < len(wanted), 'schema': RESULT_SCHEMA, 'mod': manifest['mod'], 'local_mod': mod_id, 'ported': len(wanted) - len(absent),
                  'needed': len(wanted), 'cannot_port': [public(u) for u in blocked], 'missing': absent, 'out': None, 'transaction': None,
                  'without_collision': [u['name'] for u in ported if u['type'] == 'mdl_' and u['collision'] == 'omit']}
        if not result['ok']:
            return {**result, 'errors': [{'message': f'No {label} content could be ported. The mod works without it.'}]}
        staged = Path(folder) / 'mod'
        streams = [pak.parent / Path(s['ref']).name for s in redeploy.rpak_info(pak).get('streams', ())]
        for platform, load in manifest['load'].items():
            target = staged / redeploy.PAKS_DIR / platform
            target.mkdir(parents=True)
            for file in (pak, *streams):
                shutil.copyfile(file, target / file.name)
            if load['preload']:
                (target / redeploy.PAKS['preload_list']).write_text(f'{redeploy.PAKS["preload_key"]}:\n[\n    {pak.name}\n]\n', encoding='utf-8')
        levels = {}
        for load in manifest['load'].values():
            for level, context in load['levels'].items():
                levels[level] = context if levels.get(level, context) == context else redeploy.PAKS['contexts'][-1]
        for level, context in levels.items():
            path = staged / redeploy.PAKS['level_settings_dir'] / (level + redeploy.PAKS['level_settings_suffix'])
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f'"{level}"\n{{\n    "{redeploy.PAKS["level_pak_key"]}"\n    {{\n        "{pak.name}" "{redeploy.PAKS["contexts"].index(context)}"\n    }}\n}}\n', encoding='utf-8')
        (staged / redeploy.SETTINGS_FILE).write_text(mod_vdf({
            'name': f'{manifest["mod"]} local content', 'id': mod_id, 'author': 'ReSource Universal Tool', 'version': '1.0.0',
            'description': f'Content made on this PC from its own {label} install. Do not share this folder.'}), encoding='utf-8')
        files = [{'path': p.relative_to(staged).as_posix(), 'bytes': p.stat().st_size, 'sha256': sha256(p)} for p in sorted(staged.rglob('*')) if p.is_file()]
        (staged / profile['local_marker']).write_text(json.dumps({'schema': LOCAL_SCHEMA, 'source': manifest['source'], 'mod': manifest['mod'], 'redistribute': False, 'files': files}, indent=2) + '\n', encoding='utf-8')
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(staged, out)
    result['out'] = str(out)
    if install or dry_run:
        done = redeploy.install(game, out, replace=True, enable=True, dry_run=dry_run)
        result.update(ok=done['ok'], install=done, transaction=done.get('transaction'), errors=done.get('errors', []))
    result['message'] = f'{result["ported"]} of {result["needed"]} assets were ported from {label}.' + (
        f' Models without collision: {len(result["without_collision"])}.' if result['without_collision'] else '')
    return result


# ---------------------------------------------------------------- CLI


def templates(profile, game, chosen):
    return list(chosen) or [str(p) for t in profile['port']['templates'] if game and (p := Path(game) / t).is_file()]


def surface_manifest(profile, game):
    """The surface list of the target install: collision hulls get their surface ids from it by name."""
    path = Path(game) / profile['port']['surfaces'] if game else None
    return str(path) if path and path.is_file() else None


def parser():
    p = argparse.ArgumentParser(prog='universal_worker.py tf2port', description='Port the TF|2 assets a mod needs from the TF|2 install on this PC')
    sub = p.add_subparsers(dest='action', required=True)

    def add(name, text, *, mod):
        q = sub.add_parser(name, help=text)
        q.add_argument('--mod', required=mod, help='Mod folder, or for check and port also its source-content.json')
        q.add_argument('--source-root', help='TF|2 folder (default: found from Steam, the registry and the store folders)')
        q.add_argument('--game', help='Season 3 game folder (default: the one ReDeploy uses)')
        q.add_argument('--profile', help='JSON deep-merged over modules/ReDeploy/profiles/tf2port/source-content.json')
        q.add_argument('--work', help='Folder for temporary files (default: the system one)')
        q.add_argument('--cache', help='Folder for the package index (default: cache/source-content)')
        return q

    add('locate', 'Print the TF|2 install RUT would use', mod=False)
    q = add('derive', 'List the TF|2 assets a mod needs, read from its paks', mod=False)
    q.add_argument('--requirements', help='JSON {"assets": [{"type": "model or material", "name": ...}]} of names a map uses but does not carry')
    q = add('share', 'Write a copy of a mod without its TF|2 content, with the list of what it needs', mod=True)
    q.add_argument('--requirements', help='As for derive')
    q.add_argument('--out', required=True, help='New folder')
    q.add_argument('--target-package', action='append', default=[], help='Season 3 RPAK with templates for the porter')
    add('check', 'Is TF|2 installed, what is present, what can be ported', mod=True)
    q = add('port', 'Port what a mod needs into a local mod folder', mod=True)
    q.add_argument('--out', required=True, help='New folder for the local mod; its name is the folder name in the game')
    q.add_argument('--target-package', action='append', default=[], help='Season 3 RPAK with templates for the porter')
    q.add_argument('--install', action='store_true', help='Install the local mod with ReDeploy (undo: redeploy rollback --transaction ID)')
    q.add_argument('--dry-run', action='store_true', help='Port, then only report what the install would change')
    return p


def run(opts, tools=None):
    profile = load_profile(opts.profile)
    tools = tools or Tools(opts.cache)
    source_id = profile['default_source']
    try:
        game = redeploy.game_root(opts.game) if opts.action in ('share', 'check', 'port') else None
    except ValueError:
        if opts.game or getattr(opts, 'install', False) or getattr(opts, 'dry_run', False):
            raise
        game = None
    if opts.action == 'locate':
        root = find_source(profile, source_id, opts.source_root)
        return {'ok': root is not None, 'schema': RESULT_SCHEMA, 'source': source_id, 'source_root': str(root) if root else None}
    if opts.action in ('check', 'port'):
        manifest = read_manifest(opts.mod, profile)
        if opts.action == 'check':
            return check(tools, profile, manifest, game, opts.source_root, opts.work)
        return port(tools, profile, manifest, opts.out, game=game, source_root=opts.source_root, targets=templates(profile, game, opts.target_package), install=opts.install, dry_run=opts.dry_run, work=opts.work, surfaces=surface_manifest(profile, game))
    root = find_source(profile, source_id, opts.source_root)
    if root is None:
        raise ValueError(f'{profile["sources"][source_id]["label"]} was not found on this PC')
    source = Source(tools, profile, source_id, root)
    requirements = json.loads(Path(opts.requirements).read_text(encoding='utf-8-sig')) if opts.requirements else None
    if opts.action == 'share':
        with tempfile.TemporaryDirectory(dir=opts.work) as work:
            return share(tools, source, profile, source_id, opts.mod, opts.out, templates(profile, game, opts.target_package), work, requirements, surface_manifest(profile, game))
    if not opts.mod and not requirements:
        raise ValueError('Give --mod or --requirements')
    need = derive(tools, source, profile, Path(opts.mod).resolve() if opts.mod else None, requirements)
    return {'ok': True, 'schema': RESULT_SCHEMA, 'source': source_id, 'units': need['units'], 'unknown': need['unknown'],
            'recognised': len(need['identified']), 'assets': len(need['assets']), 'unreadable_packages': source.unreadable}


def main(args):
    opts = parser().parse_args(args)
    try:
        result = run(opts)
    except (ValueError, OSError, RuntimeError, KeyError) as exc:
        result = {'ok': False, 'schema': RESULT_SCHEMA, 'errors': [{'message': str(exc)}]}
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
