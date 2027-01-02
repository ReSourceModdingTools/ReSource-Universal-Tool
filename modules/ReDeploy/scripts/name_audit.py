"""Whether the mods of a game folder can be given to others: every private name must be the one that RUT makes on any other PC.

names: each name of a converted asset is made again from the source game and compared. Equal means that a build on another PC has it
too. different has the right name, the cause and everything that uses the old one. undecidable says what is missing to make it again.
Names that only a conversion gives (textures, shaders, materials) are compared with a second build of the same mods (--again), made from
the same sources into another folder. What else cannot be made again is decided by it too.
references: each asset that a script or a setting of the mods names has to be in a mod or in the game.
Which generator makes which names is data: foundation/profiles/redeploy/name-generators.json. The game is only read.
"""

import argparse
import functools
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

import rut_paths

for place in ('modules/RePort/porting', 'modules/ReInterface/rui', 'modules/ReBuild/ai_authoring'):
    if str(rut_paths.ROOT / place) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / place))
import effect_identity  # noqa: E402
import npc_mods  # noqa: E402
import package_listings  # noqa: E402
import port_check  # noqa: E402
import port_native_converter  # noqa: E402
import replaced_names  # noqa: E402
import rut_scratch  # noqa: E402
import rui_universal_port  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from port_models import included_routes  # noqa: E402
from weapons import assets, lacking  # noqa: E402
from weapons.source_files import SourceFiles, slashes  # noqa: E402

GENERATORS = rut_paths.ROOT / 'foundation/profiles/redeploy/name-generators.json'
EQUAL, DIFFERENT, UNDECIDABLE = 'equal', 'different', 'undecidable'
NAMING = ('.mdl', '.ani', '.phy')  # the files of a model that its name and those of its animations are made from


def generators(path=GENERATORS):
    rows = json.loads(Path(path).read_text(encoding='utf-8'))['generators']
    return [{**row, 'match': re.compile(row['pattern'], re.I).fullmatch} for row in rows]


def maker(row, rules):
    """(the generator of this asset, the match of its name), or (None, None)."""
    name = (row.get('name') or '').replace('\\', '/')
    return next(((rule, match) for rule in rules if row['type'] in rule.get('types', [row['type']]) and (match := rule['match'](name))), (None, None))



class Game:
    """A source game, from which the names are made again."""

    def __init__(self, tools, profile, source_id, root, work):
        self.source = tf2port.Source(tools, profile, source_id, root)
        self.files = SourceFiles(tools, self.source, Path(work) / 'files')
        self.source_id, self.id, self.label = source_id, self.source.data.get('id', source_id), self.source.data['label']


def _with_includes(files, names):
    """The paths of these models of a game, unpacked with every animation model they include and the files beside them."""
    waiting, done, beside = {slashes(n).casefold() for n in names}, set(), defaultdict(list)
    for route in files.names:
        beside[route.rpartition('.')[0]].append(route)
    roots = sorted(waiting)
    while waiting:
        paths = files.unpack(sorted({route for name in waiting for route in beside[name.removesuffix('.mdl')] if route.endswith(NAMING)}))
        done |= waiting
        included = {slashes(n).casefold() for name in waiting if name in paths for n in included_routes(paths[name].read_bytes())}
        waiting = {n for n in included if n in files.names} - done
    return [files.work / name for name in roots if (files.work / name).is_file()]


def _port_names(path):
    """(model route, [library routes], problem) of a port of this model, for both ways in which a port treats collision."""
    model = port_native_converter._port_name(path, path.read_bytes())[2]
    try:
        return model, sorted({route for mode in ('omit', 'preserve') for route in port_native_converter.library_names(path, mode).values()}), None
    except (ValueError, OSError) as error:
        return model, [], str(error)


class Names:
    """The checks. Each gets {match: asset name} rows of 1 generator and gives {name: (state, right name, cause)}."""

    def __init__(self, games, work, models=()):
        """models: the matches of the model names of all mods, because the animation libraries are those of these models."""
        self.games, self.work, self.models, self.problems = games, Path(work), models, []
        self.routes, self.ported = {}, {}  # {file of a recipe: (mod, source name)}, {(mod, source name): name of the model}

    def model(self, rows):
        """The digest is that of the model file of the source game, or of what a recipe made it from."""
        found, made = self._model_files[0], self._made[0]
        return {m.string: self._digest(m, {d: cause for d, (cause, *_) in found[m['stem'].casefold()].items()} | made.get(m['stem'].casefold(), {}),
                                       'no source game on this PC has a model file of this name') for m in rows}

    @functools.cached_property
    def _model_files(self):
        """({stem: {digest: (what it is, game, its name there)}}, [(game, name) of those that the mods have])"""
        wanted, found = {(m['stem'].casefold(), m['digest'].casefold()) for m in self.models}, defaultdict(dict)
        for game in self.games:
            listed = game.source.models()
            files = [(stem, *row) for stem in {s for s, _ in wanted} for row in dict.fromkeys(listed.get(stem, ()))]
            for (stem, _, name), (_, digest) in zip(files, game.source.files([row[1:] for row in files])):
                found[stem].setdefault(digest[:8], (f'{game.label}: {name}', game, name))
                self.ported[game.source_id, slashes(name).casefold()] = self.ported[game.id, slashes(name).casefold()] = f'mdl/ports/{stem}_{digest[:8]}/{stem}.rmdl'
        return found, [found[stem][digest][1:] for stem, digest in sorted(wanted) if digest in found[stem]]

    @functools.cached_property
    def _made(self):
        """({stem: {digest: what it is}} of the models, {stem: {digest: what it is}} of their animation libraries)

        Both as a port names them: of the models of the mods in their source games, and of the sets that the plans of the included mods
        make of the models of 1 game and the animations of another."""
        models, libraries, files = defaultdict(dict), defaultdict(dict), []
        for game in self.games:
            names = [name for owner, name in self._model_files[1] if owner is game]
            files += [(path, game.label, False) for path in _with_includes(game.files, names)]
        roots = {name: game.source.root for game in self.games for name in (game.source_id, game.id)}
        for plan_file in sorted(rut_paths.MODS.glob('*/edits/models.json')):
            plan, mod = json.loads(plan_file.read_text(encoding='utf-8')), plan_file.parents[1]
            if 'counterparts' not in plan and 'game' not in plan:
                continue
            label = f'the recipe of {mod.name}'
            if missing := [name for name in (plan['game'], plan['other']) if name not in roots]:
                self.problems.append(f'{label}: {", ".join(missing)} is not on this PC')
                continue
            try:
                made = npc_mods.set_with_counterparts(mod, plan_file, roots, self.work / mod.name, names_only=True)[0]
                files += [(path, label, True) for path in sorted((made / 'models').rglob('*.mdl'))]
                self.routes |= {path: (mod.name, path.relative_to(made).as_posix().casefold()) for path, *_ in files if path.is_relative_to(made)}
            except (ValueError, OSError, RuntimeError) as error:
                self.problems.append(f'{label}: {error}')
        named = re.compile(r'(?:mdl|animrig)/ports/(?P<stem>[^/]+)_(?P<digest>[0-9a-f]+)/')
        for (path, label, changed), (model, found, problem) in zip(files, tf2port.side_by_side(_port_names, [path for path, *_ in files], 'names')):
            if problem:
                self.problems.append(f'{label}, {path.name}: {problem}')
            for route, kind in [(model, models)] * changed + [(route, libraries) for route in found]:
                match = named.match(route)
                kind[match['stem'].casefold()][match['digest']] = f'{label}: {path.name}'
            if changed:
                self.ported[self.routes[path]] = model
        return models, libraries

    def _digest(self, match, right, lacking_text):
        digest = match['digest'].casefold()
        if digest in right:
            return EQUAL, match.string, right[digest]
        if not right:
            return UNDECIDABLE, '', lacking_text
        names = [match.string[:match.start('digest')] + new + match.string[match.end('digest'):] for new in right]
        return DIFFERENT, names[0] if len(names) == 1 else '', 'made from another file than ' + ' or '.join(sorted(right.values()))

    def library(self, rows):
        made = self._made[1]
        return {m.string: self._digest(m, made.get(m['stem'].casefold(), {}), 'no model of the mods in a source game on this PC includes it') for m in rows}

    def effect(self, rows):
        out = {}
        for game in self.games:
            ours = [m for m in rows if f'resource/{m["source"]}'.casefold() == effect_identity.prefix(game.source).casefold()]
            known = {n.casefold(): n for n in assets.effect_names(game.files)} if ours else {}
            wanted = {m['name'].casefold(): known[m['name'].casefold()] for m in ours if m['name'].casefold() in known}
            final = self._effects(game, wanted, known) if wanted else {}
            final |= self._world_effects(game, known, {m['name'].casefold() for m in ours})
            for m in ours:
                if right := final.get(m['name'].casefold()):
                    same = right.casefold() == m.string.casefold()
                    out[m.string] = (EQUAL if same else DIFFERENT, right, '' if same else 'converted by another version of RUT, or with options of the mod')
                elif m['name'].casefold() in known:
                    out[m.string] = (UNDECIDABLE, '', f'{game.label} has it, but RUT cannot convert it')
                else:
                    out[m.string] = (UNDECIDABLE, '', f'{game.label} has no effect of this name: the mod made it')
        return {m.string: out.get(m.string, (UNDECIDABLE, '', 'its source game is not on this PC')) for m in rows}

    def _effects(self, game, wanted, known):
        """{name in the source game: final name}"""
        while wanted:
            try:
                document = assets.compiled(game.files, wanted.values(), 'audit', known)
                break
            except ValueError as error:
                lost = {n for n in wanted if re.search(rf'[ ;]{re.escape(n)} \(', str(error).casefold())}
                if not lost:
                    self.problems.append(f'effects of {game.label}: {error}')
                    return {}
                wanted = {n: name for n, name in wanted.items() if n not in lost}
        else:
            return {}
        return {n.rpartition('/')[2]: final for n, final in effect_identity.of_mod(document, game.files)[1].items()}

    def _world_effects(self, game, known, asked):
        """{name of a copy that an included mod makes of an effect: final name}"""
        out = {}
        for rules in worlds():
            made = {rule['name'].rpartition('/')[2].casefold(): rule['sourceEffect'].casefold() for rule in rules['effects'] if rule.get('name')}
            if asked & made.keys() and all(source in known for source in made.values()):
                try:
                    document = assets.compiled(game.files, [known[source] for source in made.values()], rules['namespace'], known)
                    final = effect_identity.of_mod(assets.with_world_effects(document, rules, game.files), game.files)[1]
                    out |= {n.rpartition('/')[2]: name for n, name in final.items() if n.rpartition('/')[2] in made}
                except (ValueError, OSError) as error:
                    self.problems.append(f'effects of {game.label} in the world: {error}')
        return out

    def material(self, rows):
        out = {}
        for game in self.games:
            ours = {m: f'materials/{m["name"]}.vmt'.casefold() for m in rows if f'resource/{m["source"]}'.casefold() == effect_identity.prefix(game.source).casefold()}
            right = game.files.digests(sorted({r for r in ours.values() if r in game.files.names})) if ours else {}
            for m, route in ours.items():
                digests = {right[route][:effect_identity.DIGITS]: f'{game.label}: {route}'} if route in right else {}
                out[m.string] = self._digest(m, digests, f'{game.label} has no material of this name')
        return {m.string: out.get(m.string, (UNDECIDABLE, '', 'its source game is not on this PC')) for m in rows}

    def ported_material(self, rows):
        return {m.string: (UNDECIDABLE, '', 'its digest also covers the options of the port, which the package does not keep') for m in rows}

    def widget(self, rows):
        found = defaultdict(dict)  # {widget: {digest: package}}
        for game in self.games:
            for stem in ('ui', 'ui_mp', 'common', 'common_mp'):
                try:
                    package = game.source.package(stem)
                    digest, guids = rui_universal_port._widgets(package, None)
                except (ValueError, OSError, RuntimeError) as error:
                    self.problems.append(f'widgets of {game.label}, {stem}: {error}')
                    continue
                for widget, guid in guids.items():
                    found[widget.casefold()][rui_universal_port.private_name('', widget, guid, digest)[-8:]] = f'{game.label}: {Path(package).name}'
        made = defaultdict(set)
        for widget, digests in found.items():
            for digest in digests:
                made[digest].add(widget)
        out = {}
        for m in rows:
            name, digest = m['name'].casefold(), m['digest'].casefold()
            # A long name is cut, so the digest says which widget it is.
            if fits := next((w for w in made.get(digest, ()) if name.endswith('_' + w) or any(name.endswith('_' + w[:k]) for k in range(1, len(w)))), None):
                out[m.string] = (EQUAL, m.string, f'{fits} of {found[fits][digest]}')
            else:
                widget = max((w for w in found if name.endswith('_' + w)), key=len, default=None)
                out[m.string] = self._digest(m, found[widget] if widget else {}, 'no source game on this PC has a widget of this name')
        return out

    def again(self, rows):
        return {m.string: (UNDECIDABLE, '', 'only a conversion gives this name: compare with a second build (--again)') for m in rows}


def worlds():
    """The rules of the included mods for copies of effects that are drawn in the world."""
    for path in sorted(rut_paths.MODS.glob('*/specs/*.json')):
        if rules := (json.loads(path.read_text(encoding='utf-8')).get('effects') or {}).get('world'):
            yield rules


def audit_names(installed, games, rules, work, second=None):
    """{mod: {generator: {state: count}}}, [what is not equal], [problems]. second: Installed of another build of these mods."""
    twins = {(second.paks[str(row['package'])], row['type'], port_check.key(row['guid'])) for row in second.assets} if second else set()
    rebuilt = {mod['id'] for mod in second.mods} if second else set()
    groups = defaultdict(list)
    for row in installed.assets:
        rule, match = maker(row, rules)
        if rule:
            groups[rule['id']].append((row, match))
    names = Names(games, work, list({m.string: m for rule in rules if rule['check'] == 'model' for _, m in groups[rule['id']]}.values()))
    counts, found = defaultdict(lambda: defaultdict(Counter)), []
    for rule in rules:
        rows = groups[rule['id']]
        made = getattr(names, rule['check'])(list({m.string: m for _, m in rows}.values())) if rows else {}
        for row, match in rows:
            state, right, cause = made[match.string]
            mod = installed.paks[str(row['package'])]
            if state == UNDECIDABLE and mod in rebuilt:
                same = (mod, row['type'], port_check.key(row['guid'])) in twins
                state, right, cause = (EQUAL, match.string, '') if same else (DIFFERENT, '', 'the second build of this mod does not have it')
            counts[mod][rule['id']][state] += 1
            if state != EQUAL:
                found.append({'mod': mod, 'generator': rule['id'], 'scriptable': rule['scriptable'], 'type': row['type'], 'state': state,
                              'old': match.string, 'new': right, 'cause': cause, 'guid': row['guid'], 'package': Path(row['package']).name})
    for row in installed.assets:  # the game finds an asset by the key of its name
        name = (row.get('name') or '').replace('\\', '/')
        route = {'efct': f'effect/{name}.rpak', 'ui': f'ui/{name}.rpak'}.get(row['type'], name)
        if name and not re.search(r'(?:^|/)0x[0-9a-f]+(?:\.rpak)?$', name, re.I) and row['type'] in ('efct', 'ui', 'mdl_', 'arig', 'aseq', 'matl') \
                and port_check.key(tf2port.name_guid(route)) != port_check.key(row['guid']):
            counts[installed.paks[str(row['package'])]]['GUID'][DIFFERENT] += 1
            found.append({'mod': installed.paks[str(row['package'])], 'generator': 'GUID', 'scriptable': True, 'type': row['type'], 'state': DIFFERENT, 'old': name,
                          'new': name, 'cause': 'the GUID is not that of the name', 'guid': row['guid'], 'package': Path(row['package']).name})
    return counts, found, names.problems


def users(installed, found):
    """Adds to every different name what uses it: texts of all mods, and assets of other paks."""
    changed = [row for row in found if row['state'] == DIFFERENT]
    wanted, asked = defaultdict(list), defaultdict(list)
    for row in changed:
        row['used_by'] = []
        asked[port_check.key(row['guid'])].append(row)
        if row['scriptable']:
            for text in filter(None, replaced_names.written(row['type'], row['old'])):
                wanted[text.casefold()].append(row)
    for mod in installed.mods if wanted else ():
        for file, line, text in replaced_names._in_texts(Path(mod['path']), wanted.keys(), installed.unread_texts):
            for row in wanted[text.casefold()]:
                row['used_by'].append(f'{mod["id"]}: {file}:{line}')
    for asset in installed.assets:
        for guid in map(port_check.key, asset['dependencies'] or ()):
            for row in asked.get(guid, ()):
                if Path(asset['package']).name != row['package']:
                    row['used_by'].append(f'{installed.paks[str(asset["package"])]}: {Path(asset["package"]).name}: {asset["name"]}')


TABLE_KEY = re.compile(r'\[\s*\$"[^"\n]*"\s*\](?=\s*(?:<-|=(?!=)))')

CASE = re.compile(r'\bcase\s*\$"([^"\n]+)"\s*:')  # a mod that compares a name puts its own asset in its place


def asked(route, text):
    """What a text needs. The key of a table row is only looked up, so the table can hold what this game lacks."""
    return lacking.named(route, TABLE_KEY.sub('[]', text) if route.endswith('nut') else text)


def audit_references(tools, installed, work, others=(), everywhere=False):
    """[{mod, kind, name, files}] of what scripts and settings of the mods name and no mod and not the game has.

    What the texts of the game name too is its own and left out. others: assets of mods that are there besides.
    everywhere: also name what the game loads for some of its maps only, with the packages that have it in 'only_in'."""
    game = installed.game
    icons = sorted({Path(row['package']) for rows in (installed.stock, installed.assets, others) for row in rows if row['type'] == 'uimg'})
    stock = {str(row['package']) for row in installed.stock}
    always = {str(p) for p in package_listings.opened(game / tf2port.redeploy.PAKS_DIR / port_check.PLATFORM, *lacking.ALWAYS)}
    images, resident = {}, {}
    for at, package in enumerate(icons):
        try:
            found = lacking.atlas_catalog([package], Path(work) / 'images' / str(at))
            images |= found
            resident |= found if str(package) in always or str(package) not in stock else {}
        except (ValueError, OSError, RuntimeError) as error:
            installed.unread.append(f'{package.name}: {error}')
    texts = {mod['id']: lacking.files(mod['path'], '') for mod in installed.mods}
    tables = {lacking.table_name(p.as_posix()) for p in (game / 'platform/scripts/impacts').rglob('*.txt')}
    tables |= {lacking.table_name(route) for contents in texts.values() for route in contents if 'scripts/impacts/' in route}
    # PrecacheWeapon takes the name of a weapon file as an asset too.
    weapons = {Path(route).stem.casefold() for contents in texts.values() for route in contents if 'scripts/weapons/' in route}
    weapons |= {p.stem.casefold() for p in (game / 'platform/scripts/weapons').glob('*.txt')}
    rows = [*installed.stock, *installed.assets, *others]

    def holds(rows, images):
        return lacking.Have((tf2port.guid_key(row['guid']) for row in rows if row.get('guid')), images, tables, (),
                            (row['name'] for row in rows if row['type'] == 'matl' and row['name']), (row['name'] for row in rows if row['type'] == 'efct' and row['name']))

    have = holds(rows, images)
    stays = holds([*(row for row in installed.stock if str(row['package']) in always), *installed.assets, *others], resident) if everywhere else have
    stock_names = set()
    for path in (game / 'platform/scripts').rglob('*'):
        if path.suffix in ('.txt', '.nut', '.gnut'):
            stock_names |= {(kind, name.casefold()) for kind, name in asked(path.as_posix(), lacking.texts.decode(path.read_bytes())[0])}
    found = []
    for mod, contents in texts.items():
        where = defaultdict(list)
        compared = {name.casefold() for route, text in contents.items() if route.endswith('nut') for name in CASE.findall(text)}
        for route, text in contents.items():
            for row in asked(route, text):
                where[row].append(route)
        for (kind, name), files in sorted(where.items()):
            if kind == 'script function' or kind == 'asset' and name.casefold() in weapons | compared or (kind, name.casefold()) in stock_names or stays(kind, name):
                continue
            row = {'mod': mod, 'kind': kind, 'name': name, 'files': sorted(files)}
            found.append({**row, 'only_in': _packages(installed.stock, kind, name)} if have(kind, name) else row)
    return found


def _packages(stock, kind, name):
    """The packages of the game that hold what a text calls by this name."""
    groups = defaultdict(list)
    for row in stock:
        groups[Path(row['package']).name].append(row)
    return sorted(package for package, rows in groups.items() if lacking.Have(
        (tf2port.guid_key(row['guid']) for row in rows if row.get('guid')), (), (), (), (row['name'] for row in rows if row['type'] == 'matl' and row['name']),
        (row['name'] for row in rows if row['type'] == 'efct' and row['name']))(kind, name))


def missing(game, built=()):
    """What the mods of a game folder name or need and neither they nor the game have. Only this game is read.

    missing: names in scripts and settings that are nowhere. some_maps: those that the game loads only for the maps of 'only_in'.
    assets: what assets of the mods are made of and no package has. built: folders of built mods to check instead of the installed ones."""
    tools = tf2port.Tools()
    installed = port_check.Installed(tools, game, built)
    there = port_check.Installed(tools, game) if built else None
    checked = {mod['id'] for mod in installed.mods}
    others = [row for row in there.assets if there.paks[str(row['package'])] not in checked] if there else []
    with rut_scratch.TemporaryDirectory(prefix='rut-missing-') as work:
        names = audit_references(tools, installed, work, others, everywhere=True)
    known = installed.known.keys() | {port_check.key(row['guid']) for row in others if row.get('guid')}
    needs = defaultdict(set)
    for row in installed.assets:
        for guid in map(port_check.key, row['dependencies'] or ()):
            if guid not in known:
                needs[(installed.paks[str(row['package'])], Path(row['package']).name, guid)].add(row['name'] or row['guid'])
    assets = [{'mod': mod, 'package': package, 'guid': f'0x{guid:016x}' if isinstance(guid, int) else guid, 'needed_by': sorted(users)}
              for (mod, package, guid), users in sorted(needs.items(), key=str)]
    nowhere = [row for row in names if 'only_in' not in row]
    return {'ok': not nowhere and not assets, 'game': str(installed.game), 'mods': sorted(checked), 'missing': nowhere,
            'some_maps': [row for row in names if 'only_in' in row], 'assets': assets, 'unread': installed.unread}


def source_games(tools, sources, work):
    """The source games on this PC. sources: {source game: folders} of those that are elsewhere."""
    profile, games, seen = tf2port.load_profile(), [], set()
    for number, source_id in enumerate(profile['sources']):
        real = profile['sources'][source_id].get('id', source_id)
        root = None if real in seen else tf2port.find_source(profile, source_id, (sources or {}).get(source_id))
        if root is not None:
            seen.add(real)
            games.append(Game(tools, profile, source_id, root, Path(work) / str(number)))
    return games


def written_names(sources=None, write=False, root=rut_paths.ROOT):
    """[(file, old name, right name or '', cause)] of the private names in files of RUT that do not fit their source.

    <name>.sources.json beside such a file says of which source models it has the names, and who ports each: a source game or an
    included mod. write: puts the right names into the files."""
    found, lists = [], [(p, json.loads(p.read_text(encoding='utf-8'))) for p in sorted((Path(root) / 'plugins').glob('*/profile/*.sources.json'))]
    named = re.compile(r'mdl/ports/(?P<stem>[^/"]+)_(?P<digest>[0-9a-f]{8})/(?P=stem)\.rmdl')
    texts = {p: (p.parent / row['file']).read_text(encoding='utf-8') for p, row in lists}
    matches = {m.string[m.start():m.end()]: m for text in texts.values() for m in named.finditer(text)}
    with rut_scratch.TemporaryDirectory(prefix='rut-name-audit-') as work:
        names = Names(source_games(tf2port.Tools(), sources, work), Path(work) / 'sets', list(matches.values()))
        names._made  # finds every name
        for path, row in lists:
            right = {Path(model).stem.casefold(): (model, names.ported.get((owner, model.casefold()))) for owner, models in row['models'].items() for model in models}

            def put(match):
                model, name = right.get(match['stem'].casefold(), (None, None))
                if name != match[0]:
                    found.append((path.parent / row['file'], match[0], name or '', f'{model} was not found' if model and not name else '' if name else 'no source is listed for it'))
                return name or match[0]

            text = named.sub(put, texts[path])
            if write and text != texts[path]:
                (path.parent / row['file']).write_text(text, encoding='utf-8', newline='\n')
    return found, names.problems


def audit(game, sources=None, rules=None, built=(), again=()):
    """The whole report. sources: {source game: folders}; the others are looked for on this PC. built: folders of built mods to check
    instead of the installed ones. again: folders of a second build of them."""
    tools = tf2port.Tools()
    installed = port_check.Installed(tools, game, built)
    second = port_check.Installed(tools, game, again) if again else None
    replaced = {mod['id'] for mod in installed.mods}
    there = port_check.Installed(tools, game) if built else None
    others = [row for row in there.assets if there.paks[str(row['package'])] not in replaced] if there else ()
    installed.unread_texts = {}
    with rut_scratch.TemporaryDirectory(prefix='rut-name-audit-') as work:
        games = source_games(tools, sources, work)
        counts, found, problems = audit_names(installed, games, rules or generators(), Path(work) / 'sets', second)
        users(installed, found)
        missing = audit_references(tools, installed, work, others)
    return {'schema': 'rut-name-audit-v1', 'sources': [g.label for g in games], 'mods': counts, 'names': found, 'missing': missing,
            'unread': installed.unread + problems + [f'{path}: {cause}' for path, cause in installed.unread_texts.items()]}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('game', type=Path, nargs='?', help='the game folder; it is only read')
    parser.add_argument('--built', action='append', default=[], metavar='FOLDER', help='check the built mods in this folder instead of the installed ones; repeat it for more')
    parser.add_argument('--again', action='append', default=[], metavar='FOLDER', help='a second build of the same mods, which decides the names that only a conversion gives')
    parser.add_argument('--written', choices=('check', 'write'), help='only the private names in the data files of plugins: compare them with their source models, or write the right ones')
    parser.add_argument('--source', action='append', default=[], metavar='GAME=FOLDER', help='a folder of a source game, for example tf1=FOLDER; repeat it for more')
    parser.add_argument('--out', type=Path, help='a JSON file with every name')
    args = parser.parse_args(argv)
    sources = defaultdict(list)
    for text in args.source:
        name, _, folder = text.partition('=')
        sources[name].append(folder)
    if args.written:
        found, problems = written_names(sources, args.written == 'write')
        for path, old, new, cause in found:
            print(f'{path.name}: {old} -> {new or cause}')
        for text in problems:
            print('Not read:', text, file=sys.stderr)
        return bool(problems or any(not new or args.written == 'check' for _, _, new, _ in found))
    if args.game is None:
        parser.error('name the game folder')
    report = audit(args.game, sources, built=args.built, again=args.again)
    if args.out:
        args.out.write_text(json.dumps(report, indent=1), encoding='utf-8', newline='\n')
    total = Counter()
    for mod, kinds in sorted(report['mods'].items()):
        for kind, states in kinds.items():
            total.update(states)
            print(f'{mod}: {kind}: ' + ', '.join(f'{states[s]} {s}' for s in (EQUAL, DIFFERENT, UNDECIDABLE) if states[s]))
    print('names: ' + ', '.join(f'{total[s]} {s}' for s in (EQUAL, DIFFERENT, UNDECIDABLE)) + f'. Missing: {len(report["missing"])}')
    for text in report['unread']:
        print('Not read:', text, file=sys.stderr)
    return bool(total[DIFFERENT] or total[UNDECIDABLE] or report['missing'] or report['unread'])


if __name__ == '__main__':
    raise SystemExit(main())
