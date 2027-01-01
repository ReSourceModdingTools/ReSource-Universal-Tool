"""Materials that a script names and Season 3 lacks, although it has the same material under another name.

Both games come from one tree: where 2 materials of the source game draw the same and the target game has one of them, the
target's own version is what the other one looks like there. It is added under the name that the script asks for. Its textures,
shaders and depth passes stay those of the game.
"""

from functools import cached_property, lru_cache
import json
from pathlib import Path
import re
import shutil

import material_identity
import port_materials
import private_names
import rut_paths
import universal_tf2port as tf2port

# Of a rope: how its curve is divided, and a hint for the smoothing over time. Neither is part of what the surface draws.
GEOMETRY = {'$catmullromspline', '$tsaaresponsive'}
ROUTE = re.compile(r'material/(.+)_([a-z]{4})\.rpak')
QUOTED = re.compile(r'\$"([^"\n]+)"')  # an asset in a script
PASSES = re.compile(r'_(?:colpass|shadow|prepass|vsm|tightshadow)$')


def drawn(text):
    """What a source material draws, to compare it with another one."""
    parsed = port_materials.parse_vmt(text)
    values = {k: re.sub(r'[\\/]+', '/', v).casefold().strip() for k, v in parsed['values'].items() if k not in GEOMETRY}
    return json.dumps([parsed['shader'], values, parsed['proxies'], parsed['other_blocks']], sort_keys=True)


def base(route):
    """cable/zipline for material/cable/zipline_rgdu.rpak, which is how a script names it. None for its depth passes."""
    match = ROUTE.fullmatch((route or '').replace('\\', '/').casefold())
    return match[1] if match and not PASSES.search(match[1]) else None


def stock(tools, game):
    """The rows of the materials that the target game has loaded for every map."""
    import universal_redeploy as redeploy
    from weapons.assets import CLIENT

    paks = sorted({p for kind in redeploy.PAKS['always_loaded'] for p in Path(game, redeploy.PAKS['dir'], CLIENT).glob(kind)})
    return [row for row in tools.listed(paks) if row['type'] == 'matl' and row['name']]


def plain(name):
    return re.sub(r'\.vmt$', '', name.replace('\\', '/').casefold())


def find(wanted, files, rows):
    """{name: row of the target game that looks the same}. rows: its materials that are always loaded. files: those of the source game."""
    have = {}
    for row in rows:
        if name := base(row['name']):
            have.setdefault(name, row)
    source = {re.sub(r'^materials/|\.vmt$', '', n.casefold()): n for n in files.names if n.casefold().startswith('materials/') and n.casefold().endswith('.vmt')}
    lost = sorted({plain(n) for n in wanted} & source.keys() - have.keys())
    if not lost:
        return {}
    shared = sorted(have.keys() & source.keys())
    looks = {}
    for path in files.unpack([source[n] for n in (*lost, *shared)]).items():
        looks[re.sub(r'^materials/|\.vmt$', '', path[0].casefold())] = path[1]
    same = {}
    for name in shared:
        same.setdefault(look(looks[name]), have[name])
    return {name: same[key] for name in lost if (key := look(looks[name])) in same}


def look(path):
    try:
        return drawn(Path(path).read_text(encoding='utf-8', errors='replace'))
    except ValueError:  # a file that the source game cannot read either
        return str(path)


def own_names(twins):
    """{name that a script asks for: name of the copy}. It says of which material it is a copy, so mods with another one keep theirs."""
    return {name: material_identity.own_name(name, private_names.digest(row['name'].replace('\\', '/').casefold())) for name, row in twins.items()}


def renamed(text, names):
    """A script with the names of the copies."""
    return QUOTED.sub(lambda m: f'$"{names[name]}"' if (name := plain(m[1])) in names else m[0], text)


def make(tools, twins, work, name):
    """A package with a copy of each found material under its name of own_names(), or None. All else it uses stays in the game's own."""
    work, assets, entries, names = Path(work), Path(work, 'assets'), [], own_names(twins)
    for index, (wanted, row) in enumerate(sorted(twins.items())):
        route, taken = Path(row['name'].replace('\\', '/')), work / f'taken{index}'
        tools._json(['export', row['package'], '--guid', row['guid'], '--no-auto-dependencies', '--out', taken])
        wanted = names[wanted]
        new = Path('material', wanted + route.stem[-len('_rgdu'):])  # the family of its shaders stays the end of its name
        (assets / new).parent.mkdir(parents=True, exist_ok=True)
        body = json.loads((taken / route.with_suffix('.json')).read_text(encoding='utf-8-sig'))
        (assets / new.with_suffix('.json')).write_text(json.dumps({**body, 'name': wanted}) + '\n', encoding='utf-8', newline='\n')
        shutil.copyfile(taken / route.with_suffix('.uber'), assets / new.with_suffix('.uber'))
        entries.append({'_type': 'matl', '_path': new.with_suffix('.rpak').as_posix()})
    if not entries:
        return None
    manifest = port_materials._write_build(work, name, entries)
    made = tools.porter(['merge', manifest, '--output', work / 'pak', '--name', name, '--pack', '--link', '--allow-external'])
    if made.get('status') != 'complete':
        raise ValueError(f'The materials that scripts name could not be packed: {tf2port.porter_reason(made)}')
    return Path(made['rpak'])


def package_size(row):
    return Path(row['package']).stat().st_size, row['package']


class LooseFiles:
    """Source materials that lie in a folder, for find(). What the folder lacks comes from the installed game, if one is given."""

    def __init__(self, root, names, game=None):
        self.root, self.game = Path(root), game
        self.names = {name for name in names if (self.root / name).is_file() or game and name in game.names}

    def unpack(self, names):
        packed = [name for name in names if not (self.root / name).is_file()]
        return {name: self.root / name for name in names} | (self.game.unpack(packed) if packed else {})


class TargetGame:
    def __init__(self, tools, root):
        self.tools, self.root = tools, Path(root)

    @cached_property
    def rows(self):
        """The material rows of the packages that the game loads for every map."""
        return stock(self.tools, self.root)

    @cached_property
    def by_name(self):
        """{name without folder material/ and shader family: {family: row}}"""
        found = {}
        for row in self.rows:
            if name := base(row['name']):
                family = ROUTE.fullmatch(row['name'].replace('\\', '/').casefold())[2]
                found.setdefault(name, {}).setdefault(family, row)
        return found

    def materials(self, names):
        """{name: (family, row)} of the materials that the game has, as a loose material is made: for a model first.

        One that is not always loaded comes from the smallest package that has it.
        """
        import universal_redeploy as redeploy
        from weapons.assets import CLIENT

        held = {name: self.by_name[name] for name in names if name in self.by_name}
        known = json.loads((rut_paths.ROOT / 'foundation/profiles/rebuild/material-names.json').read_text(encoding='utf-8'))
        families = {*known['shader_families'], *(family for rows in self.by_name.values() for family in rows)}
        asked = {tf2port.name_guid('material\\' + name.replace('/', '\\') + f'_{family}.rpak'): (name, family)
                 for name in names if name not in held for family in families}
        if asked:
            index, _ = self.tools.index('target', [self.root / redeploy.PAKS['dir'] / CLIENT])
            for guid, found in self.tools.locate(index, guids=sorted(asked)).items():
                if found:
                    name, family = asked[guid]
                    held.setdefault(name, {})[family] = min(found, key=package_size)
        made = {}
        for name, rows in held.items():
            family = next((family for family in port_materials.USES if family in rows), min(rows))
            made[name] = family, rows[family]
        return made

    def with_dependencies(self, packages, guids):
        """The packages, and those of the game that hold what these assets use and the packages lack, such as the stages of a shader."""
        import universal_redeploy as redeploy
        from weapons.assets import CLIENT

        packages = [str(Path(p)) for p in packages]
        while True:
            held = {tf2port.guid_key(row['guid']): row.get('dependencies') or () for row in self.tools.listed(packages)}
            used, pending = set(), {tf2port.guid_key(guid) for guid in guids}
            while pending:
                used |= pending
                pending = {tf2port.guid_key(guid) for asset in pending for guid in held.get(asset, ())} - used
            index, _ = self.tools.index('target', [self.root / redeploy.PAKS['dir'] / CLIENT])
            places = self.tools.locate(index, guids=sorted(used - held.keys())).values()
            found = {str(Path(min(rows, key=package_size)['package'])) for rows in places if rows}
            if not (found := found - set(packages)):
                return packages
            packages += sorted(found)

    def twins(self, wanted, root):
        """{name: row} for the wanted materials below the source folder root that look like one the game has under another name."""
        import port_resolution
        import rut_scratch

        names = [f'materials/{name}.vmt' for name in {*self.by_name, *wanted}]
        found = find(wanted, LooseFiles(root, names), self.rows)
        with rut_scratch.TemporaryDirectory(prefix='rpt-twins-') as work:
            for game in port_resolution.installed_source_games(work):
                if not (lost := set(wanted) - found.keys()):
                    break
                found |= find(lost, LooseFiles(root, names, game), self.rows)
        return found


@lru_cache(maxsize=1)
def installed():
    """The Season 3 game that RUT knows of on this PC, or None."""
    import universal_redeploy as redeploy

    try:
        return TargetGame(tf2port.Tools(), redeploy.game_root())
    except ValueError:
        return None


def material_name(row):
    """models/fx/name for the queue row of <root>/materials/models/fx/name.vmt, or None outside of a materials folder."""
    parts = Path(row['path']).with_suffix('').as_posix().casefold().split('/materials/')
    return parts[-1] if len(parts) > 1 else None


def use_game_materials(rows):
    """Let refused source materials use the game's own version, and give a conversion the game's material that it starts from."""
    refused, based = [], []
    for row in rows:
        if Path(row['path']).suffix.casefold() != '.vmt':
            continue
        if row['status'] == 'Unsupported' and row.get('action') == 'Unsupported' and (name := material_name(row)):
            refused.append((name, row))
        elif row.get('_vgui_template') and row['status'] == 'Needs dependency':
            based.append(row)
    if not (refused or based) or (game := installed()) is None:
        return
    for row in based:
        name = re.sub(r'^material/|_[a-z]{4}(?:\.rpak)?$', '', row['_vgui_template'].replace('\\', '/').casefold())
        if held := game.by_name.get(name, {}).get('rgdu'):
            row.update(status='Ready', note=row.pop('_ready_note'), _target_package=held['package'], _target_guid=held['guid'])
    lost, refused = {}, [(name, row) for name, row in refused if not _use_source(name, row)]
    same = game.materials({name for name, _ in refused})
    for name, row in refused:
        if found := same.get(name):
            _use(row, name, *found, 'Season 3 has this material under the same name. Its own version is used, which can look different.')
        else:
            lost.setdefault(row.get('_root') or '', {}).setdefault(name, []).append(row)
    for root, names in lost.items():
        if not root:
            continue
        for name, held in game.twins(names, root).items():
            route = held['name'].replace('\\', '/')
            for row in names[name]:
                _use(row, route[len('material/'):-len('_rgdu.rpak')], route[-len('rgdu.rpak'):-len('.rpak')], held,
                     f'Season 3 has the same material under the name {route[len("material/"):-len("_rgdu.rpak")]}. It is added under this name.',
                     rename=name)


def _use_source(name, row):
    """Let a Subrect use the material that it shows, from the packages of an installed source game."""
    import port_resolution

    cut = port_materials.subrect(row['path'])
    if not cut or cut[1:3] != (0, 0):
        return False
    beside = port_materials.beside(row['path'], cut[0])
    asset = 'material/' + cut[0].replace('/', '\\') + '_wld.rpak'
    for files in port_resolution.installed_source_games():
        if packages := next(iter(files.source.holders({tf2port.name_guid(asset)}).values()), []):
            _use(row, cut[0] + '_wld', 'rgdu', {'package': None, 'guid': None},
                 ' '.join(filter(None, [
                     f'This material shows {cut[0]}. It is converted from {Path(packages[0]).name} of {files.source.data["label"]}.',
                     beside and f'The {cut[0]} beside it has no Season 3 form, so the image can differ.',
                     port_materials.mark_note(row['path'])])), rename=name)
            row.update(_source_material=asset, _source_size=cut[3:], _source_game=files.source.id)
            return True
    return False


def convert_source_materials(rows, work, refuse):
    """Convert what _use_source() found. The rows then take their material from the new package. refuse(row, error) is told of the others."""
    import port_resolution
    import universal_redeploy as redeploy
    from weapons import assets

    for files in port_resolution.installed_source_games(work):
        source = files.source

        def convert(mine, folder):
            pak = assets.native_materials([row['_source_material'] for row in mine], folder, 'source_materials', tools=files.tools,
                                          source=source, profile=tf2port.load_profile(), game=redeploy.game_root())
            made = {}
            for asset in files.tools.list([pak]):
                if match := ROUTE.fullmatch(material_identity.source_route(asset['name'])):
                    made.setdefault(match[1], {})[match[2]] = asset['guid']
            for row in mine:
                forms = made[row['_target_name']]  # the family follows from the shader of the source
                family = next((f for f in port_materials.USES if f in forms), min(forms))
                row.update(_target_package=str(pak), _target_guid=forms[family], _target_family=family)

        if mine := [row for row in rows if row.get('_source_game') == source.id]:
            try:
                convert(mine, Path(work, source.id))
            except Exception as error:
                if len(mine) == 1:
                    refuse(mine[0], error)
                    continue
                for index, row in enumerate(mine):  # 1 of them stopped the others
                    try:
                        convert([row], Path(work, f'{source.id}_{index}'))
                    except Exception as reason:
                        refuse(row, reason)


def _use(row, name, family, held, note, rename=None):
    row.update(
        type='Material (VMT)',
        action='Use target equivalent',
        status='Ready',
        target_version='Material v15',
        note=note,
        _type='matl',
        _target_name=name,
        _target_family=family,
        _target_package=held['package'],
        _target_guid=held['guid'],
        _target_rename=rename,
    )
