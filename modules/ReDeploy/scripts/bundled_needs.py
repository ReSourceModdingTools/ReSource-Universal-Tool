"""What each bundled mod really needs of the others (universal_worker.py bundled needs), against what its mod.json says.

Everything is read from files: the mods as RUT made them in a game folder, with our own files of today over them, and the assets of
their packages. A need has one of these facts behind it:

    scripts, #base, names   see universal_mod_uses
    assets                  an asset of its packages is made of one that only the other mod brings
    asked                   a script or a setting names an asset that only the other mod brings
    callbacks               a settings file names a function that only the other mod brings. The game ends with an error then
    texts                   a script or a menu names a text that only the other mod brings
    slots                   a widget reads a font that only the other mod brings
    recipe                  its recipe reads the installed files of the other mod
    requires                its resource_requirements.json, which RUT writes with what it ports, names the plugin of the other one
    plugin                  a script calls a function of the plugin that the other one installs
    usedBy                  the other one's mod.json says which files or numbers of a mod need it

What the scripts and settings of the game itself name too is no link. A need can also hold for a reason that no file shows, such as
a mod that takes away what the other one gives back; "needsWhy" of the mod.json then says it, and the list shows it.
The other way round, "worksWithout": {mod: why} says that the scripts ask whether the other mod is there before they use what it brings.
"nowhere" lists the names of assets that neither the game nor any bundled mod has. With --scripts it also compiles every mod alone with
only its needs, and lists each script, function, enum entry, constant, weapon and settings file that is then missing.

Only weapon and NPC names in texts ("names") are no proof: a list can hold what is not there. They stand under "by_name" unless a need
covers them. A call through SafeCallFunction works without the other mod, but the game prints a line each time: "loose", unless
"worksWithout" says why the call never comes then.
"""

import argparse
import ast
from collections import Counter, defaultdict
from concurrent.futures import as_completed
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402

import universal_mod_uses as mod_uses  # noqa: E402

CALL = re.compile(r'\bSafeCallFunction\w*\s*\(\s*"([A-Za-z_]\w*)')
CALLED = re.compile(r'(?<![\w.:])([A-Za-z_]\w*)\s*\(')
LOCAL = re.compile(r'\bfunction\s+([A-Za-z_]\w*)')
REQUIREMENTS = 'resource_requirements.json'
SOFT = {'names'}  # links that a mod can have without needing the other one
TOKEN = re.compile(r'(?m)^\s*"([^"\n]+)"\s+"')
HASHED = re.compile(r'"#([^"\n]+)"')
LITERAL = re.compile(r'"([A-Za-z_]\w{4,})"')
SOURCE = ('.cpp', '.hpp', '.inl', '.h')


def closure(needs, ident):
    """Every mod that this one pulls in."""
    out, open_ = set(), [ident]
    while open_:
        for need in needs.get(open_.pop(), ()):
            if need not in out:
                out.add(need)
                open_.append(need)
    return out - {ident}


def compare(declared, facts, stated=()):
    """({(mod, need)} without a fact, {(mod, need)} with a fact that no need covers). facts: {(mod, other)} that a mod cannot do without.
    stated: needs that hold by their own word."""
    unused = {(mod, need) for mod, needs in declared.items() for need in needs} - set(facts) - set(stated)
    missing = {(mod, other) for mod, other in facts if other != mod and other not in closure(declared, mod)}
    return unused, missing


def _calls(node):
    """The calls that a function always makes, without those in a branch."""
    for child in ast.iter_child_nodes(node):
        if isinstance(child, (ast.If, ast.IfExp, ast.Try)):
            continue
        if isinstance(child, ast.Call):
            yield child
        yield from _calls(child)


def readers(folders):
    """{'module.function': {folder name}} for functions that read an installed mod: packs.real(game, CONSTANT) in them or in what they call."""
    reads, calls = defaultdict(set), {}
    for path in (p for folder in folders for p in Path(folder).rglob('*.py')):
        try:
            tree = ast.parse(path.read_text(encoding='utf-8', errors='replace'))
        except SyntaxError:
            continue
        constants = {t.id: n.value.value for n in tree.body if isinstance(n, ast.Assign) and isinstance(n.value, ast.Constant) and isinstance(n.value.value, str)
                     for t in n.targets if isinstance(t, ast.Name)}
        for node in (n for n in tree.body if isinstance(n, ast.FunctionDef)):
            name = f'{path.stem}.{node.name}'
            calls[name] = set()
            for call in _calls(node):
                function = ast.unparse(call.func)
                if function == 'packs.real' and len(call.args) > 1:
                    value = call.args[1]
                    text = constants.get(value.id) if isinstance(value, ast.Name) else value.value if isinstance(value, ast.Constant) else None
                    if isinstance(text, str):
                        reads[name].add(text.split('/')[-1])
                else:
                    calls[name].add(function if '.' in function else f'{path.stem}.{function}')
    changed = True
    while changed:
        changed = False
        for name, used in calls.items():
            more = set().union(*(reads[u] for u in used if u in reads)) - reads.get(name, set())
            if more:
                reads[name] |= more
                changed = True
    return {name: found for name, found in reads.items() if found}


def recipe_reads(path, folders, known):
    """{mod id: [what in the recipe reads it]}. folders: {folder name: mod id}, known: readers()."""
    out = defaultdict(set)
    tree = ast.parse(path.read_text(encoding='utf-8'))
    for node in ast.walk(tree):
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            for part in node.value.split('/'):
                if part in folders:
                    out[folders[part]].add(node.value)
        elif isinstance(node, ast.Attribute) and (name := ast.unparse(node)) in known:
            for folder in known[name] & folders.keys():
                out[folders[folder]].add(name)
    return {k: sorted(v) for k, v in out.items()}


def plugin_functions(folder):
    """The names in the sources of a plugin that can be functions for scripts."""
    return {name for p in Path(folder).rglob('*') if p.suffix in SOURCE for name in LITERAL.findall(p.read_text(encoding='utf-8', errors='replace'))}


def plugin_files(folder):
    """The names of the files that a plugin of RUT installs."""
    path = Path(folder) / 'plugin.json'
    return {str(f).rsplit('/', 1)[-1].casefold() for f in json.loads(path.read_text(encoding='utf-8-sig')).get('files', ()) if isinstance(f, str)} if path.is_file() else set()


def plugin_mods(folder):
    """The names of the mod folders that a plugin of RUT brings with it."""
    path = Path(folder) / 'plugin.json'
    rows = json.loads(path.read_text(encoding='utf-8-sig')).get('data', ()) if path.is_file() else ()
    return {row['to'].split('/')[1] for row in rows if row.get('to', '').startswith('mods/')}


def slots(assets, stock, unread):
    """{(mod, other): {what reads an engine slot, such as a font, that neither the mod nor the game fills}}."""
    sys.path.append(str(rut_paths.ROOT / 'modules/ReInterface/rui'))
    from resource_model.concurrency import ProgramPool
    from rui_engine_slots import package_slots

    paks = sorted({(ident, str(r['package'])) for ident, rows in assets.items() for r in rows if r['type'] in ('ui', 'font')}
                  | {('', str(r['package'])) for r in stock if r['type'] == 'font'})
    fills, asks = defaultdict(set), defaultdict(set)

    def one(row):
        try:
            return package_slots(Path(row[1]), rut_paths.HOST)
        except (ValueError, OSError, RuntimeError) as error:
            unread.append(f'{Path(row[1]).name}: {error}')
            return {}

    with ProgramPool(name='engine slots of a package', size=lambda row: Path(row[1]).stat().st_size) as pool:
        for (ident, _), found in zip(paks, pool.map(one, paks)):
            for kind, row in found.items():
                for slot in row['provides']:
                    fills[(kind, slot)].add(ident)
                for slot, users in row['requires'].items():
                    asks[(kind, slot)] |= {(ident, user) for user in users}
    out = defaultdict(set)
    for slot, users in asks.items():
        for ident, user in users:
            if fills[slot] and not fills[slot] & {ident, ''}:
                out[(ident, min(fills[slot]))].add(f'{slot[0]} {slot[1]} ({user})')
    return out


def own_places(rule, base):
    """What the game's own content takes of each limit: a file that is only loaded when it is used counts by its use."""
    return {**base, **{kind: min(base.get(kind, 0), used) for kind, used in rule.get('ownInUse', {}).items()}}


def technique(rule, folders, counts, base):
    """Why a mod needs one that says so in "usedBy": {"files": [patterns in the mod folder], "over": {asset type, "all" or a pattern of files: most the game can hold},
    "ownInUse": {the same: how many of the game's own take a place, where not every file does}}."""
    why, base = [], own_places(rule, base)
    for pattern in rule.get('files', ()):
        hits = [p for folder in folders for p in folder.glob(pattern) if p.is_file()]
        why += [f'{len(hits)} files {pattern}'] if hits else []
    for kind, most in rule.get('over', {}).items():
        total = counts.get(kind, 0) + base.get(kind, 0)
        why += [f'{total:,} {kind} with the game\'s own, limit {most:,}'] if total > most else []
    return why


def foreign(rows, near):
    """The uses between mods, without the names that a mod which is there anyway brings too. near: {mod: every mod it pulls in}."""
    makers = defaultdict(set)
    for row in rows:
        for name in row['names']:
            makers[(row['from'], row['kind'], name)].add(row['to'])
    return [row if row['to'] in near[row['from']] else
            {**row, 'names': [n for n in row['names'] if not makers[(row['from'], row['kind'], n)] & near[row['from']]]} for row in rows]


def _names(pattern, roots):
    return {p.name.casefold() for root in roots for p in root.glob(pattern) if p.is_file()}


def _listed(rows):
    counts = Counter(row['type'] for row in {(r['type'], r['guid']): r for r in rows if r.get('guid')}.values())
    return {**counts, 'all': sum(counts.values())}


def mod_places(game):
    """The folders below which a game has its mods: on their own, and as parts of packs."""
    import universal_mod_packs as modpacks
    import universal_redeploy as redeploy
    mods = Path(game) / redeploy.MODS_DIR
    return [folder for folder in (modpacks.parts_folder(mods, '.'), mods) if folder.is_dir()]


def _side_by_side(roots, home):
    """A folder in which every mod below these folders is a mod of its own, also the parts of a pack. Nothing is copied."""
    import _winapi
    import universal_redeploy as redeploy
    top = Path(home) / redeploy.MODS_DIR
    top.mkdir(parents=True)
    for at, folder in enumerate(sorted({str(f.resolve()) for f in made_folders(roots, lambda text: None).values()})):
        name = Path(folder).name
        _winapi.CreateJunction(folder, str(top / (name if not (top / name).exists() else f'{name}-{at}')))
    return Path(home)


class Facts:
    """The mods of a game folder by the bundled mod that brings them."""

    def __init__(self, game, mods, home, built=()):
        """home: an empty folder, which gets a link to every mod."""
        import universal_tf2port as tf2port
        import port_check
        self.game, self.mods = Path(game), mods
        self.tools = tf2port.Tools()
        self.port_check, self.tf2port = port_check, tf2port
        self.installed = port_check.Installed(self.tools, game, [_side_by_side(built or mod_places(game), home)])
        self.unread = self.installed.unread
        by_name = {name: ident for ident, m in mods.items() for name in (*m['mods'], *(n for p in m['plugins'] for n in plugin_mods(rut_paths.ROOT / 'plugins' / p)))}
        self.folders, self.owner = {ident: [] for ident in mods}, {}
        for mod in self.installed.mods:
            if ident := by_name.get(mod['id']):
                self.folders[ident].append(Path(mod['path']))
                self.owner[mod['id']] = ident
        self.payload = {ident: sorted((m['folder'] / m['payload'] / 'mods').glob('*')) if m['payload'] and (m['folder'] / m['payload'] / 'mods').is_dir() else []
                        for ident, m in mods.items()}
        self.names = {f.name: ident for rows in (self.folders, self.payload) for ident, found in rows.items() for f in found}

    def texts(self, ident):
        """{path: file} of the scripts and settings, ours of today in place of the made ones."""
        found = mod_uses.paths(self.folders[ident])
        return found | mod_uses.paths(self.payload[ident])

    def asset_owners(self):
        """{GUID: {mod}} and {mod: [asset]}, without what the game has."""
        key = self.port_check.key
        stock = {key(row['guid']) for row in self.installed.stock if row.get('guid')}
        owners, rows = defaultdict(set), defaultdict(list)
        for row in self.installed.assets:
            if ident := self.owner.get(self.installed.paks[str(row['package'])]):
                rows[ident].append(row)
                if row.get('guid') and key(row['guid']) not in stock:
                    owners[key(row['guid'])].add(ident)
        return owners, rows


def _is_file(name, folders):
    return any((Path(f) / name).is_file() for f in folders)


def stock_uses(folders):
    """(functions, texts) that the game's own files define and name, from the copies that made mods carry. A text that the game's
    own script names already is the game's affair, whether it has the text or not."""
    import universal_mod_rebase as modrebase
    rows = [raw.decode('utf-8', 'replace') for folder in folders for raw in modrebase.read_bases(folder).values()]
    return ({name for text in rows for name in mod_uses.defined(text)}, {f'#{t.casefold()}' for text in rows for t in HASHED.findall(text)})


def callbacks(found, own, closures):
    """([(mod, other mod, function, file)], [(mod, function, file)]): the functions that settings files name and neither the game, the
    mod nor its needs have; first those that another mod brings, then those that nothing brings."""
    keys = mod_uses.callback_keys({row for rows in own['rows'].values() for row in rows}, own['globals'])
    game = own['globals'] | {value for rows in own['rows'].values() for key, value in rows if key.casefold() in keys}
    linked, nowhere = set(), set()
    for ident, one in found.items():
        near = game.union(one['globals'], *(found[o]['globals'] for o in closures[ident] if o in found))
        for rel, rows in one['rows'].items():
            for name in {value for key, value in rows if key.casefold() in keys} - near:
                there = sorted(o for o in found if o != ident and name in found[o]['globals'])
                (linked.add((ident, there[0], name, rel)) if there else nowhere.add((ident, name, rel)))
    return sorted(linked), sorted(nowhere)


def _first(rows, count=5):
    rows = sorted(rows)
    return rows[:count] + ([f'and {len(rows) - count} more'] if len(rows) > count else [])


def check(game, mods, built=(), report=lambda text: None):
    """See _check(). The links to the mods are gone afterwards."""
    with rut_scratch.TemporaryDirectory(prefix='rut-needs-mods-') as home:
        try:
            return _check(game, mods, home, built, report)
        finally:
            for link in Path(home).glob('*/*'):
                link.rmdir()  # only the link, never what it shows


def _check(game, mods, home, built, report):
    """The needs of all bundled mods from their files. One that cannot be read is listed with its cause; the others are still checked."""
    from weapons import lacking
    import name_audit
    import universal_redeploy as redeploy
    from port_check import process_pool

    facts = Facts(game, mods, home, built)
    declared = {ident: m['needs'] for ident, m in mods.items()}
    report(f'{len(mods)} bundled mods, {len(facts.owner)} made mods of them in {game}')
    why, optional, unread = defaultdict(lambda: defaultdict(set)), [], list(facts.unread)
    texts = {ident: facts.texts(ident) for ident in mods}
    pool, _ = process_pool(None)
    own, *read = pool.map(mod_uses.read_files, [mod_uses.paths([facts.game / 'platform']), *texts.values()])
    found = dict(zip(texts, read))
    said, spoken = set().union(*own['texts'].values()), set().union(*own['words'].values())
    for row in foreign(mod_uses.between(found, own), {ident: closure(declared, ident) for ident in mods}):
        names = set(row['names']) - (spoken if row['kind'] == 'scripts' else said if row['kind'] == 'names' else set())
        why[(row['from'], row['to'])][row['kind']] |= {f'{n} ({row["file"].rsplit("/", 1)[-1]})' for n in names}
    linked, lost = callbacks(found, own, {ident: closure(declared, ident) for ident in mods})
    for ident, other, name, rel in linked:
        why[(ident, other)]['callbacks'].add(f'{name} ({rel.rsplit("/", 1)[-1]})')
    brought = defaultdict(set)
    for ident, one in found.items():
        for name in one['globals'] - own['globals']:
            brought[name].add(ident)

    report('scripts and settings read')
    plugins = {ident: set().union(*(plugin_functions(rut_paths.ROOT / 'plugins' / p) for p in m['plugins'])) for ident, m in mods.items() if m['plugins']}
    scripts = {ident: {rel: mod_uses.COMMENT.sub('', mod_uses._read(files[-1])) for rel, files in rows.items()} for ident, rows in texts.items()}
    given = brought.keys() | own['globals'] | spoken
    # The game's own files that the overrides were made from: what these define is there without any mod.
    stock_names, stock_texts = stock_uses(folder for ident in mods for folder in facts.folders[ident])
    for ident, rows in scripts.items():
        for rel, text in rows.items():
            if not rel.endswith(mod_uses.SCRIPTS):
                continue
            for name in CALL.findall(text):
                if name not in stock_names and (others := brought.get(name, set()) - {ident}):
                    optional.append({'from': ident, 'to': sorted(others), 'file': rel, 'name': name})
            called = set(CALLED.findall(mod_uses.TEXT.sub('""', text))) - given - set(LOCAL.findall(text))
            for other, names in plugins.items():
                if other != ident and (hit := (called & names) - plugins.get(ident, set())):
                    why[(ident, other)]['plugin'] |= {f'{n} ({rel.rsplit("/", 1)[-1]})' for n in hit}

    owners, assets = facts.asset_owners()
    key = facts.port_check.key
    for ident, rows in assets.items():
        for row in rows:
            for guid in map(key, row['dependencies'] or ()):
                there = owners.get(guid, set())
                if there and ident not in there:
                    why[(ident, min(there, key=lambda o: (o not in declared[ident], o)))]['assets'].add(f'{facts.installed.known[guid].get("name") or guid} in {row["name"]}')
    report(f'{sum(map(len, assets.values())):,} assets of packages compared')

    guids = defaultdict(set)
    for guid, there in owners.items():
        guids[guid] = there
    images = {}
    with rut_scratch.TemporaryDirectory(prefix='rut-needs-') as work:
        for at, (ident, package) in enumerate(sorted({(i, str(r['package'])) for i, rows in assets.items() for r in rows if r['type'] == 'uimg'})):
            try:
                images.setdefault(ident, {}).update(lacking.atlas_catalog([Path(package)], Path(work) / str(at)))
            except (ValueError, OSError, RuntimeError) as error:
                unread.append(f'{Path(package).name}: {error}')
    guid_key = facts.tf2port.guid_key

    def have(rows, pictures, tables=()):
        return lacking.Have((guid_key(r['guid']) for r in rows if r.get('guid')), pictures, tables, (),
                            (r['name'] for r in rows if r['type'] == 'matl' and r['name']), (r['name'] for r in rows if r['type'] == 'efct' and r['name']))

    def tables(files):
        return {lacking.table_name(rel) for rel in files if 'scripts/impacts/' in rel}

    stock = have(facts.installed.stock, {}, tables(own['files']))
    holds = {ident: have(assets.get(ident, ()), images.get(ident, {}), tables(found[ident]['files'])) for ident in mods}
    settings = {ident: {f.rsplit('/', 1)[-1].rsplit('.', 1)[0] for f in found[ident]['files']} for ident in mods}
    made = {ident: '\n'.join(facts_text(f).casefold() for files in mod_uses.paths(facts.folders[ident]).values() for f in files) for ident in mods}
    everything, nowhere = set().union(*settings.values()), [{'mod': i, 'kind': 'script function', 'name': n, 'files': [rel]} for i, n, rel in lost]  # names that neither the game nor any bundled mod has
    for ident, rows in scripts.items():
        where = defaultdict(set)
        for rel, text in rows.items():
            for row in name_audit.asked(rel, text):
                where[row].add(rel.rsplit('/', 1)[-1])
        for (kind, name), files in where.items():
            if kind == 'script function' or name.casefold() in settings[ident] | said or holds[ident](kind, name) or stock(kind, name):
                continue
            there = [o for o in mods if o != ident and holds[o](kind, name)]
            if there:
                why[(ident, min(there, key=lambda o: (o not in declared[ident], o)))]['asked'].add(f'{kind} {name} ({min(files)})')
            # A recipe can give our own text its final names, so only what the made mod still says counts.
            elif name.casefold() not in everything and (not made[ident] or name.casefold() in made[ident]) and not _is_file(name, [*facts.folders[ident], *facts.payload[ident], facts.game / 'platform']):
                nowhere.append({'mod': ident, 'kind': kind, 'name': name, 'files': sorted(files)})
    report('names of assets compared')

    keys = {}
    for ident in mods:
        keys[ident] = {t.casefold() for folder in [*facts.folders[ident], *facts.payload[ident]] for p in folder.glob('resource/**/*.txt')
                       for t in TOKEN.findall(facts_text(p))}
    for ident, one in found.items():
        for rel, words in one['texts'].items():
            for token in {w[1:] for w in words - said - stock_texts if w.startswith('#')} - keys[ident]:
                if there := [o for o in mods if o != ident and token in keys[o]]:
                    why[(ident, min(there, key=lambda o: (o not in declared[ident], o)))]['texts'].add(f'#{token} ({rel.rsplit("/", 1)[-1]})')

    files = {f: ident for ident, m in mods.items() for p in m['plugins'] for f in plugin_files(rut_paths.ROOT / 'plugins' / p)}
    for ident in mods:
        for path in (f / REQUIREMENTS for f in facts.folders[ident] if (f / REQUIREMENTS).is_file()):
            for row in json.loads(path.read_text(encoding='utf-8')).get('plugins', ()):
                if (other := files.get(row['file'].casefold())) and other != ident:
                    why[(ident, other)]['requires'].add(f'{row["file"]} ({path.parent.name})')

    for (ident, other), names in slots(assets, facts.installed.stock, unread).items():
        why[(ident, other)]['slots'] |= names

    reads = readers([rut_paths.ROOT / 'modules', rut_paths.ROOT / 'app/scripts'])
    for ident, m in mods.items():
        if m['recipe']:
            try:
                for other, names in recipe_reads(m['folder'] / m['recipe'], facts.names, reads).items():
                    if other != ident:
                        why[(ident, other)]['recipe'] |= set(names)
            except (OSError, SyntaxError) as error:
                unread.append(f'{ident} recipe: {error}')

    import package_listings
    always = {str(p) for p in package_listings.opened(facts.game / facts.tf2port.redeploy.PAKS_DIR / facts.port_check.PLATFORM, *lacking.ALWAYS)}
    base = _listed([row for row in facts.installed.stock if str(row['package']) in always])
    counts = {ident: _listed(rows) for ident, rows in assets.items()}
    patterns = {kind for m in mods.values() for kind in m.get('usedBy', {}).get('over', ()) if '/' in kind}
    home = [facts.game / root for root in redeploy.OVERRIDES['merge']['base_roots']]
    own_files = {pattern: _names(pattern, home) for pattern in patterns}
    base |= {pattern: len(names) for pattern, names in own_files.items()}
    for ident in mods:
        roots = [top for folder in (*facts.folders[ident], *facts.payload[ident]) for top in (folder, folder / redeploy.OVERRIDES['dir'])]
        counts[ident] = {**counts.get(ident, {}), **{pattern: len(_names(pattern, roots) - own_files[pattern]) for pattern in patterns}}
    for other, m in mods.items():
        if rule := m.get('usedBy'):
            for ident in mods:
                if ident != other and (reason := technique(rule, [*facts.folders[ident], *facts.payload[ident]], counts.get(ident, {}), base)):
                    why[(ident, other)]['usedBy'] |= set(reason)

    links = {pair: {kind: _first(names) for kind, names in kinds.items() if names} for pair, kinds in why.items()}
    links = {pair: kinds for pair, kinds in links.items() if kinds}
    for ident, m in mods.items():
        for other, text in m.get('needsWhy', {}).items():
            links.setdefault((ident, other), {})['needsWhy'] = [text]
        for other, text in m.get('worksWithout', {}).items():
            links.setdefault((ident, other), {})['worksWithout'] = [text]
    hard = {pair for pair, kinds in links.items() if kinds.keys() - SOFT and 'worksWithout' not in kinds}
    unmade = [ident for ident, m in mods.items() if m['mods'] and not facts.folders[ident]]
    together = {kind: own_places(m['usedBy'], base).get(kind, 0) + sum(c.get(kind, 0) for c in counts.values()) for m in mods.values() for kind in m.get('usedBy', {}).get('over', ())}
    # Limits that only several mods reach together: a need on what raises them is no fault, and neither is its lack.
    shared = {(ident, other) for other, m in mods.items() if any(together[k] > most for k, most in m.get('usedBy', {}).get('over', {}).items()) for ident in mods}
    unused, missing = compare(declared, hard, {pair for pair in links if pair not in hard and pair[1] in declared[pair[0]]} | shared)
    # Mods that were not made in this game are judged by our own files only, so a need of theirs is never called unused.
    unsure = {(a, b) for a, b in unused if a in unmade}
    pulls = {ident: sorted(closure(declared, ident)) for ident in mods}
    loose = [row for row in optional if not set(row['to']) & {*pulls[row['from']], *mods[row['from']].get('worksWithout', {})}]

    def shown(pairs):
        return [{'mod': a, 'needs': b, 'why': links.get((a, b), {})} for a, b in sorted(pairs)]

    return {'ok': not unused - unsure and not missing and not loose and not lost, 'game': str(facts.game), 'checked': len(mods), 'unused': shown(unused - unsure), 'missing': shown(missing),
            'loose': sorted(loose, key=str), 'nowhere': sorted(nowhere, key=str), 'by_name': shown(p for p in set(links) - hard if p[1] not in pulls[p[0]]), 'needed': shown(hard - missing), 'pulls': pulls,
            'assets': counts, 'together': together, 'not_made': unmade, 'unsure': shown(unsure), 'unread': sorted(set(unread))}


FAULT = 'Script fault left on '


def made_folders(roots, report):
    """{ID or folder name of a mod, lower case: its folder} of the made or installed mods below these folders. The first folder that has a mod brings it."""
    import universal_mod_merge as modmerge
    out = {}
    for root in map(Path, roots):
        for path in sorted(root.rglob('mod.vdf')):
            if (path.parent / 'pack.json').is_file():  # its parts are mods of their own
                continue
            try:
                nodes = modmerge.parse_keyvalues(modmerge.decode(path.read_bytes())[0]).nodes
            except (OSError, ValueError) as error:
                report(f'{path} could not be read and is left out: {error}')
                continue
            ident = next((row.value.value for node in nodes for row in node.children if row.key.value.casefold() == 'id' and row.value is not None), None)
            for name in filter(None, (ident, path.parent.name)):
                out.setdefault(name.casefold(), path.parent)
    return out


def _unfilled(path):
    """Whether this script still has places that the recipe of its mod fills: then only the made one is a script."""
    import script_faults
    return any(kind == 'unfilled' for kind, *_ in script_faults.File(script_faults.strip_comments(script_faults.read(path))).faults)


def _today(folders, mod, into):
    """The folders with the texts of 1 bundled mod: as it was made, with our own scripts of today over them.
    Lists and settings stay as they were made, because a recipe adds to them what this game needs, and so does a script whose places it fills."""
    texts = re.compile(r'(?:overrides|scripts|resource)/|mod\.vdf$|game_files\.zip$')
    payload = mod['folder'] / mod['payload'] / 'mods' if mod['payload'] else None
    own = {p.name: p for p in payload.iterdir() if p.is_dir()} if payload and payload.is_dir() else {}
    out = {}
    for name in mod['mods']:
        out[name] = folders.get(name.casefold())
    places = {p.name: [p] for p in out.values() if p}
    for name, path in own.items():
        places.setdefault(name, []).append(path)
    for name, layers in places.items():
        for layer in layers:
            for path in layer.rglob('*'):
                rel = path.relative_to(layer).as_posix()
                if path.is_file() and texts.match(rel):
                    target = into / name / rel
                    if target.is_file() and (not rel.endswith(mod_uses.SCRIPTS) or _unfilled(path)):
                        continue
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(path.read_bytes())
    return [into / name for name in places], [name for name, path in out.items() if path is None]


def _stock(game, rules):
    """What the scripts of the game alone lack. It is kept, so every later check of the game has it."""
    import universal_redeploy  # noqa: F401  (its paths)
    import script_faults
    script_faults.faults(script_faults.script_set(Path(game), rules))


def _told(job):
    """What the merge tells about the scripts of these mods in this game."""
    import universal_mod_rebase as modrebase
    game, chosen, rules, _ = job
    try:
        return modrebase.plan(Path(game), chosen, rules)['warnings'] if chosen else []
    except (ValueError, OSError, RuntimeError, AssertionError) as error:
        return [f'{FAULT}every side: could not be checked: {error}']


def alone(games, mods, report=lambda text: None, only=()):
    """Each bundled mod with nothing but what it needs, in each of these games: what its scripts name that nothing there defines.

    The scripts are put onto the game's and joined as an install does it, and read as the compiler reads them (universal_mod_rebase.plan),
    so names that stand only in a switched-off branch are no fault. games: (the game folder, then the folders with the mods that were
    made for it; without them those that are installed in it). All mods together are checked too. Nothing is written into a game."""
    import universal_redeploy as redeploy
    from resource_model import concurrency
    rules = {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR}
    needs, rows, unmade, names = {i: m['needs'] for i, m in mods.items()}, [], set(), set()
    with rut_scratch.TemporaryDirectory(prefix='rut-alone-') as work:
        jobs = []
        for at, (game, *made) in enumerate(games):  # what RUT makes of a mod depends on the game, so each game has mods made for it
            folders, places = made_folders(made or mod_places(game), report), {}
            for ident, mod in mods.items():
                places[ident], lacks = _today(folders, mod, Path(work) / str(at) / ident)
                unmade.update(f'{Path(game).name}: {ident}: {name}' for name in lacks)
                names |= set().union(*mod_uses.read(places[ident])['words'].values(), set())
            groups = defaultdict(list)
            for ident in only or mods:
                groups[frozenset(p for i in (ident, *closure(needs, ident)) for p in places[i])].append(ident)
            if not only:
                groups[frozenset(p for found in places.values() for p in found)].append('all mods together')
            jobs += [(str(game), sorted(map(str, chosen), key=lambda p: Path(p).name.casefold()), rules, idents) for chosen, idents in groups.items()]
        jobs.sort(key=lambda job: -len(job[1]))
        with concurrency.worker_pool() as pool:
            for job in [pool.submit(_stock, str(game), rules) for game, *_ in games]:  # once, before every set of mods reads it
                job.result()
            waiting = {pool.submit(_told, job): job for job in jobs}
            for done in as_completed(waiting):
                game, chosen, _, idents = waiting[done]
                told = [f'{FAULT}every side: could not be checked: {done.exception()!r}'] if done.exception() else done.result()
                faults = [text.removeprefix(FAULT) for text in told if text.startswith(FAULT) or 'could not be' in text]
                rows += [{'game': game, 'mod': ident, 'faults': faults} for ident in idents]
                report(f'{Path(game).name}: {", ".join(idents)} with {len(chosen)} mod folders: {len(faults)} names or calls that nothing defines' + ''.join(f'\n    {fault}' for fault in faults))
    return {'ok': not any(row['faults'] for row in rows), 'checked': len(only or mods), 'games': [str(g) for g, *_ in games], 'names': len(names),
            'faults': [row for row in rows if row['faults']], 'not_made': sorted(unmade)}


def facts_text(path):
    raw = path.read_bytes()
    return raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8-sig', 'replace')


def main(args):
    import universal_bundled_mods as bundled
    import universal_redeploy as redeploy

    p = argparse.ArgumentParser(prog='universal_worker.py bundled needs', description='What each bundled mod needs, from its files')
    p.add_argument('--game', help='Game folder with the mods, each on its own or in packs (default: the one ReDeploy uses)')
    p.add_argument('--made', type=Path, action='append', default=[], help='Folder with made mods to read instead of the installed ones')
    p.add_argument('--brief', action='store_true', help='Only the faults and how many mods each one pulls in')
    p.add_argument('--scripts', action='append', nargs='+', metavar='FOLDER', help='Only the scripts: every mod with nothing but its needs in this game folder. After it can come the folders with the mods that were made for that game. Give it once for each game')
    p.add_argument('--mod', action='append', default=[], metavar='ID', help='With --scripts: only this mod. Can be given more than once')
    opts = p.parse_args(args)
    try:
        if opts.scripts:
            value = alone([(redeploy.game_root(g), *made) for g, *made in opts.scripts], bundled.catalog()[0], lambda text: print(text, file=sys.stderr, flush=True), opts.mod)
            print(json.dumps(value))
            return 0 if value['ok'] else 1
        value = check(redeploy.game_root(opts.game), bundled.catalog()[0], opts.made, lambda text: print(text, file=sys.stderr, flush=True))
        if opts.brief:
            value = {k: value[k] for k in ('ok', 'checked', 'unused', 'missing', 'loose', 'nowhere', 'not_made', 'unread', 'together')} | {'pulls': {k: len(v) for k, v in value['pulls'].items()}}
    except (ValueError, OSError, RuntimeError) as error:
        value = redeploy.failed(error)
    print(json.dumps(value))
    return 0 if value['ok'] else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
