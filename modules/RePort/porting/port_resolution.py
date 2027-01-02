"""Resolve a VPK model's exact material routes in explicitly supplied RPAKs.

The Universal Tool supplies the bundled ReSource ReSearch. No game-folder/drive search, source
package writes, template substitution, or dependency source code is used here.
"""

from pathlib import Path
import hashlib
import json
import os
import re
import shutil
import tempfile
import uuid

import package_listings
import port_models
import port_packages
import runtime_skins
import rut_scratch
from porting_core import material_route_key, vmt_texture_route
from vmt_recipe_registry import engine_texture


def _selector_valid(value):
    return (type(value) is int and 0 < value <= 0xFFFFFFFFFFFFFFFF) or (
        isinstance(value, str) and value.startswith('name:') and bool(value[5:])
    )


def _export_hashes(export):
    def fingerprint(path):
        return str(path)[start:], _hash(path)

    start = len(str(export)) + 1
    return dict(port_packages._map_io(fingerprint, port_packages.tree_files(export)))


class ResolutionCache:
    """One started batch's package inventories and exact GUID exports.

    Callers own a fresh workspace (normally run/source_cache). Reuse never
    crosses changed package sets, external reader identity, or observed
    container/companion file metadata. Export bytes and evidence are hash-bound
    and checked before reuse; all copying still uses the normal conflict guards.
    Instances are intended for a single batch preparation thread.
    """

    def __init__(self, workspace):
        self.workspace = Path(workspace).resolve()
        _check(not self.workspace.exists(), 'Choose a fresh material-resolution cache workspace.')
        self.workspace.mkdir(parents=True)
        self._inventories = {}
        self._exports = {}
        self._bulk_export_runs = 0
        self._prefetched_guids = 0
        self.stats = {'inventory_runs': 0, 'inventory_hits': 0, 'export_runs': 0, 'export_hits': 0}

    def summary(self):
        return {
            'schema': 'resource-dependency-cache-v1',
            'workspace': str(self.workspace),
            **self.stats,
            'cached_inventory_groups': len(self._inventories),
            'cached_exact_exports': len(self._exports),
            'bulk_export_runs': self._bulk_export_runs,
            'prefetched_guids': self._prefetched_guids,
            'scope': 'One started batch only; resolved supplied package/reader identities and observed '
                'container/companion metadata; immutable hash-checked exported files.',
        }

    def _key(self, rsx_exe, packages):
        reader = Path(rsx_exe).resolve(strict=True)
        supplied = tuple(Path(p).resolve(strict=True) for p in packages)
        _check(all(p.is_file() for p in supplied), 'Missing supplied cache package.')
        # Adjacent containers/streams can provide an explicit package's patch
        # chain or VPK chunks. Fingerprint their metadata, never search/export
        # additional assets from them. Their bytes remain owned by the reader.
        observed = {reader, *supplied}
        for directory in {p.parent for p in supplied}:
            with os.scandir(directory) as entries:
                for entry in entries:
                    if entry.name.casefold().endswith(('.rpak', '.starpak', '.vpk')) and entry.is_file():
                        # The folder is resolved already: only a linked file has another place.
                        observed.add(Path(entry.path).resolve() if entry.is_symlink() else Path(entry.path))
        identities = []
        for path in sorted(observed, key=lambda x: str(x).casefold()):
            stat = path.stat()
            identities.append(
                (str(path).casefold(), stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns, stat.st_dev, stat.st_ino)
            )
        data = {
            'reader': str(reader).casefold(),
            'packages': [str(p).casefold() for p in supplied],
            'containers': identities,
        }
        return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()

    def inventory(self, rsx_exe, packages, *, emit=None, cancel=None):
        _cancel(cancel)
        key = self._key(rsx_exe, packages)
        if key in self._inventories:
            self.stats['inventory_hits'] += 1
            return [dict(row) for row in self._inventories[key]], True
        with rut_scratch.TemporaryDirectory(prefix='rsx-cache-list-') as temporary:
            work = Path(temporary)
            listing = work / 'inventory.csv'
            log = work / 'inventory.log'
            if all(Path(p).suffix.casefold() == '.rpak' for p in packages):
                # The dependencies of each asset come with it, so that an export needs no second listing.
                listing = work / 'inventory.json'

                def read(lacking):
                    # Several parts of the packages are listed side by side: each has its own files.
                    own = Path(rut_scratch.make('lacking-', work))
                    found = own / 'lacking.json'
                    port_packages.run_external(
                        [rsx_exe, 'list', *lacking, '--list', found], own, own / 'inventory.log', emit=emit, cancel=cancel
                    )
                    return json.loads(found.read_bytes())['assets']

                assets = package_listings.listed(rsx_exe, packages, read)
                listing.write_text(
                    json.dumps({'schema': 'resource-explorer-inventory-v1', 'assets': assets}), encoding='utf-8'
                )
            else:
                args = [rsx_exe, '-nogui', '--list', listing, '--listformat', 'csv', *packages]
                port_packages.run_external(args, work, log, emit=emit, cancel=cancel, answer=True)
            rows = port_packages._inventory(listing)
            _check(self._key(rsx_exe, packages) == key, 'Source packages changed during inventory.')
            reports = self.workspace / 'inventories' / key
            reports.mkdir(parents=True)
            for source in (listing, log, *sorted(work.glob('lacking-*/inventory.log'))):
                if source.is_file():
                    shutil.copy2(source, reports / (source.name if source.parent == work else f'{source.parent.name}.log'))
        self._inventories[key] = [dict(row) for row in rows]
        self.stats['inventory_runs'] += 1
        return [dict(row) for row in rows], False

    def prefetch(self, rsx_exe, packages, guids, *, inventory=None, emit=None, cancel=None):
        """Export selected GUIDs and their union closure once per package set.

        Returns unique immutable export roots. The capable external reader and
        adapter implement the multi-GUID operation; no full-package export or
        arbitrary common-package dump is used as a workaround.
        """
        _cancel(cancel)
        identity = self._key(rsx_exe, packages)
        values = list(guids)
        _check(
            all(_selector_valid(value) for value in values),
            'Invalid bulk source selector list.',
        )
        selected = sorted(set(values), key=str)
        roots = {}
        missing = []
        for guid in selected:
            record = self._exports.get((identity, guid))
            if record is None:
                missing.append(guid)
                continue
            export, files = record
            if export not in roots:
                self._validate_export(export, files)
                roots[export] = None
            self.stats['export_hits'] += 1
        if missing:
            export = self.workspace / 'exports' / (identity[:16] + '-bulk-' + uuid.uuid4().hex[:8])
            export.parent.mkdir(parents=True, exist_ok=True)
            inventory = inventory or self._inventories.get(identity)
            port_packages.extract_selections(
                rsx_exe, packages, missing, export, inventory=inventory, emit=emit, cancel=cancel
            )
            _check(self._key(rsx_exe, packages) == identity, 'Source packages changed during bulk export.')
            files = _export_hashes(export)
            for guid in missing:
                self._exports[(identity, guid)] = (export, files)
            roots[export] = None
            self.stats['export_runs'] += 1
            self._bulk_export_runs += 1
            self._prefetched_guids += len(missing)
        return list(roots)

    def _validate_export(self, export, files):
        _check(
            not export.is_symlink()
            and not getattr(export, 'is_junction', lambda: False)()
            and export.resolve().is_relative_to(self.workspace),
            'Cached export root leaves its workspace.',
        )
        current = _export_hashes(export)
        _check(current == files, 'Cached source export changed after extraction.')

    def export(self, rsx_exe, packages, guid, *, emit=None, cancel=None):
        _cancel(cancel)
        identity = self._key(rsx_exe, packages)
        key = (identity, int(guid))
        if key in self._exports:
            export, files = self._exports[key]
            self._validate_export(export, files)
            self.stats['export_hits'] += 1
            return export, True
        export = self.workspace / 'exports' / (identity[:16] + '-' + f'{int(guid):016x}' + '-' + uuid.uuid4().hex[:8])
        export.parent.mkdir(parents=True, exist_ok=True)
        port_packages.extract_selections(
            rsx_exe, packages, [int(guid)], export, inventory=self._inventories.get(identity), emit=emit, cancel=cancel
        )
        _check(self._key(rsx_exe, packages) == identity, 'Source packages changed during export.')
        files = _export_hashes(export)
        self._exports[key] = (export, files)
        self.stats['export_runs'] += 1
        return export, False


def _inventory(rsx_exe, packages, *, work, stem, cache=None, emit=None, cancel=None):
    if cache is not None:
        return cache.inventory(rsx_exe, packages, emit=emit, cancel=cancel)[0]
    listing = work / (stem + '.csv')
    log = work / (stem + '.log')
    args = [rsx_exe, '-nogui', '--list', listing, '--listformat', 'csv']

    port_packages.run_external(args + list(packages), work, log, emit=emit, cancel=cancel, answer=True)
    return port_packages._inventory(listing)


def _bulk_exports(rsx_exe, packages, guids, work, stem, cache=None, emit=None, cancel=None, inventory=None):
    if cache is not None:
        before = cache.stats['export_runs']
        exports = cache.prefetch(rsx_exe, packages, guids, inventory=inventory, emit=emit, cancel=cancel)
        return exports, cache.stats['export_runs'] == before
    export = work / stem
    port_packages.extract_selections(
        rsx_exe, packages, sorted(set(guids), key=str), export, inventory=inventory, emit=emit, cancel=cancel
    )
    return [export], False


def _raw_files(exports, extension):
    routes = {}
    for export in exports:
        for path in export.rglob('*' + extension):
            route = path.relative_to(export).as_posix().casefold()
            routes.setdefault(route, []).append(path)
    return routes, port_models.route_suffixes(routes)


def _exact_raw_file(index, route):
    direct, suffixes = index
    files = [*direct.get(route, ()), *suffixes.get(route, ())]
    _check(files, 'ReSource ReSearch did not export the exact original route: ' + route)
    first = files[0]
    if len(files) > 1:
        fingerprint = _hash(first)
        _check(all(_hash(p) == fingerprint for p in files[1:]), 'Conflicting bulk original export: ' + route)
    return first


def _local_index(root, extensions):
    """Index chosen staged files only; preserve complete paths and ambiguity."""
    result = {}
    root = Path(root).resolve()
    # A link is refused, so every file is at its real place.
    for path in port_packages.tree_files(root, without={'.port-reports'}):
        if path.suffix.casefold() in extensions:
            result.setdefault(path.relative_to(root).as_posix().casefold(), set()).add(path)
    return result, port_models.route_suffixes(result)


def _local_lookup(index, routes):
    direct, suffixes = index
    return {path for route in routes for path in direct.get(route, ())} or {
        path for route in routes for path in suffixes.get(route, ())
    }


def _available_material_routes(root, requested):
    index = _local_index(root, {'.json', '.vmt'})
    found = {}
    for key, name in requested.items():
        base = port_models._canonical_material(name)
        matches = _local_lookup(index, {'material/' + key + '.json'})
        if not matches:
            matches = _local_lookup(index, {'material/' + base + '.json', 'materials/' + base + '.vmt'})
        _check(len(matches) <= 1, 'Ambiguous selected loose material: ' + base)
        if matches:
            found[key] = next(iter(matches))
    return found


def _vpk_routes(reader, packages, wanted, work, cache, emit, cancel):
    if not packages:
        return {}, [], {}
    inventory = _inventory(reader, packages, work=work, stem='inventory', cache=cache, emit=emit, cancel=cancel)
    by_name = {}
    for package in packages:
        by_name.setdefault(package.name.casefold(), []).append(package)
    providers = {}
    for row in inventory:
        route = row['asset_name'].replace('\\', '/').casefold()
        if route in wanted:
            candidates = by_name.get(row['file_name'].casefold(), [])
            _check(len(candidates) == 1, 'Ambiguous original VPK route: ' + route)
            if candidates[0] not in providers.setdefault(route, []):
                providers[route].append(candidates[0])
    return {route: 'name:' + route for route in sorted(providers)}, inventory, providers


def _vpk_exports(reader, selected, providers, inventory, work, cache, emit, cancel):
    """Export each route from every VPK that holds it, 1 folder per VPK. _exact_raw_file() refuses copies that differ."""
    exports, hits = [], []
    for index, package in enumerate(dict.fromkeys(p for route in selected for p in providers[route])):
        names = [selector for route, selector in selected.items() if package in providers[route]]
        rows = [row for row in inventory if row['file_name'].casefold() == package.name.casefold()]
        found, hit = _bulk_exports(reader, [package], names, work, f'export-{index}', cache, emit, cancel, inventory=rows)
        exports += found
        hits.append(hit)
    return exports, all(hits)


def _packed_materials(inventory, wanted):
    """The materials of a package listing that have one of these keys: key -> {guid: package file}.

    A patch package lists the assets of its base again, so 1 GUID in several packages is 1 material.
    """
    candidates = {}
    for row in inventory:
        if row["type"].casefold() != "matl":
            continue
        try:
            key = port_models._canonical_material(row["asset_name"])
            guid = int(row["guid"], 16)
        except (ValueError, TypeError):
            continue
        if key in wanted:
            _check(0 < guid <= 0xFFFFFFFFFFFFFFFF, "Invalid material GUID in ReSource ReSearch inventory")
            candidates.setdefault(key, {})[guid] = row["file_name"]
    return candidates


def installed_source_games(work='.'):
    """The loose files in the archives of each source game on this PC. What is taken out of them lies below work."""
    import universal_tf2port as tf2port
    from weapons.source_files import SourceFiles

    tools, profile = tf2port.Tools(), tf2port.load_profile()
    for ident in dict.fromkeys(row['id'] for row in profile['sources'].values()):
        if root := tf2port.find_source(profile, ident):
            source = tf2port.Source(tools, profile, ident, root)
            if not source.loose:
                yield SourceFiles(tools, source, Path(work, ident))


def installed_source_packages(rows):
    """The archives of the source games on this PC that hold a file which these rows still miss."""
    routes = {route['file'] for row in rows if row.get('missing_dependencies') for route in (row.get('_packaged_routes') or {}).values()}
    if not routes:
        return []
    found = {}
    for game in installed_source_games():
        found.update({route: game.names[route][0] for route in routes - found.keys() if route in game.names})
        if not routes - found.keys():
            break
    return sorted({archive for archive in found.values() if not Path(archive).is_dir()})


def mark_packaged_dependencies(rows, packages, rsx_exe, emit=None, cancel=None):
    """Take what the source packages hold off the missing list of each inspected row.

    A started port exports those files; an inspection only reads the listings of the packages, so that the queue says
    what is missing in fact. row['packaged_dependencies'] names each file and its package.
    """
    lacking = [row for row in rows if row.get('missing_dependencies') and row.get('_packaged_routes')]
    supplied = list(dict.fromkeys(Path(p).resolve(strict=True) for p in packages))
    if not lacking or not supplied:
        return
    _check(rsx_exe and Path(rsx_exe).is_file(), 'Locate ReSource ReSearch before the source packages can be searched.')
    routes = [route for row in lacking for route in row['_packaged_routes'].values()]
    materials = {route['material'] for route in routes if 'material' in route}
    files = {route['file'] for route in routes}
    holders = {}
    with rut_scratch.TemporaryDirectory(prefix='rpt-listed-') as temporary:
        cache = ResolutionCache(Path(temporary) / 'cache')
        for suffix in ('.rpak', '.vpk'):
            if not (some := [p for p in supplied if p.suffix.casefold() == suffix]):
                continue
            inventory = _inventory(rsx_exe, some, work=Path(temporary), stem='listed', cache=cache, emit=emit, cancel=cancel)
            if suffix == '.rpak':
                for key, found in _packed_materials(inventory, materials).items():
                    if len(found) == 1:
                        ((_, holders['material', key]),) = found.items()
            else:
                for item in inventory:
                    if (name := item['asset_name'].replace('\\', '/').casefold()) in files:
                        holders.setdefault(('file', name), item['file_name'])
    for row in lacking:
        packaged = {}
        for issue, route in row['_packaged_routes'].items():
            if package := next((holders[item] for item in route.items() if item in holders), None):
                packaged[issue] = {'name': route['file'], 'package': package}
        if not packaged:
            continue
        row['missing_dependencies'] = [issue for issue in row['missing_dependencies'] if issue not in packaged]
        row['packaged_dependencies'] = sorted(packaged.values(), key=lambda item: item['name'])
        count, held = len(packaged), sorted({Path(item['package']).name for item in packaged.values()})
        row['note'] = row['note'].split(' Missing references: ')[0] + (
            f' {count} {"file comes" if count == 1 else "files come"} from {", ".join(held)}.')
        if row['missing_dependencies']:
            row['note'] += ' Missing references: ' + ', '.join(row['missing_dependencies'])


def resolve_vmt_textures(root, packages, rsx_exe, emit=None, cancel=None, cache=None):
    """Resolve missing VMT texture routes from explicitly supplied VPKs only."""
    import port_materials

    root = Path(root).resolve(strict=True)
    wanted = set()
    local_textures = _local_index(root, {'.vtf'})
    for source in port_packages.tree_files(root):
        if source.suffix.casefold() != '.vmt':
            continue
        for reference in port_materials.material_texture_references(port_materials.shown_text(source, root)):
            route = vmt_texture_route(reference)
            # As the converters look: below a materials folder or the root, never by the end of a name alone.
            available = local_textures[0].get(route.removeprefix('materials/')) or _local_lookup(local_textures, {route})
            _check(len(available) <= 1, 'Ambiguous selected loose VTF: ' + route)
            if not available:
                if made := engine_texture(reference):
                    (root / route).parent.mkdir(parents=True, exist_ok=True)
                    (root / route).write_bytes(made)
                else:
                    wanted.add(route)
    if not wanted:
        return []
    supplied = list(
        dict.fromkeys(Path(p).resolve(strict=True) for p in packages if Path(p).suffix.casefold() == '.vpk')
    )
    if not supplied:
        return []  # Normal dependency validation explains missing routes.
    _check(rsx_exe and Path(rsx_exe).is_file(), 'Locate ReSource ReSearch to resolve original VPK textures.')
    receipt = []
    with rut_scratch.TemporaryDirectory(prefix='rpt-vmt-') as temporary:
        work = Path(temporary).resolve()
        selected, inventory, providers = _vpk_routes(rsx_exe, supplied, wanted, work, cache, emit, cancel)
        if selected:
            exports, cache_hit = _vpk_exports(rsx_exe, selected, providers, inventory, work, cache, emit, cancel)
            raw_files = _raw_files(exports, '.vtf')
            for route, guid in selected.items():
                source = _exact_raw_file(raw_files, route)
                target = (root / route).resolve()
                _check(target.is_relative_to(root), 'Texture output escapes staging.')
                target.parent.mkdir(parents=True, exist_ok=True)
                _check(not target.exists(), 'Texture output collision: ' + route)
                shutil.copy2(source, target)
                receipt.append(
                    {
                        'path': str(target),
                        'route': route,
                        'source_package': str(providers[route][0]),
                        'source_selector': guid,
                        'sha256': _hash(target),
                        'cache_hit': cache_hit,
                    }
                )
                _emit(emit, 'Resolved original proxy texture: ' + route)
        reports = root / '.port-reports'
        reports.mkdir(exist_ok=True)
        (reports / 'vmt-textures.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
        return receipt


def _check(ok, message):
    if not ok:
        raise ValueError(message)


def _cancel(cancel):
    if cancel is not None and cancel.is_set():
        raise InterruptedError("Port cancelled during material resolution")


def _emit(emit, message):
    if emit:
        emit({"kind": "log", "message": str(message), "verbose": False})


def _hash(file):
    return port_packages._sha256(file)


def _material_names(model):
    """The full material names of a Source model and the family that its draws need."""
    from resource_model.material_search import model_material_names
    from resource_model.model import parse_model

    parsed = parse_model(port_models._read(model))
    # Skins that the source game adds when it loads the model name materials that the model itself does not.
    return model_material_names(parsed, model) + runtime_skins.materials(model), "fix" if parsed.flags & 0x10 else "skn"


def place_runtime_skins(models, packages, rsx_exe, work, emit=None, cancel=None, cache=None):
    """Put the skins that the source game adds to these models beside them, when the packages hold its list of them."""
    models = [m for m in map(Path, models) if m.suffix.casefold() == '.mdl' and not m.with_suffix(runtime_skins.SUFFIX).is_file()]
    supplied = [Path(p) for p in packages if Path(p).suffix.casefold() == '.rpak']
    if not models or not supplied:
        return []
    inventory = _inventory(rsx_exe, supplied, work=work, stem='skins', cache=cache, emit=emit, cancel=cancel)
    guid = port_packages.asset_path_guid(runtime_skins.LIST)
    holders = {row['file_name'].casefold() for row in inventory if int(row['guid'], 16) == guid}
    if not (holders := [p for p in supplied if p.name.casefold() in holders]):
        return []
    export = work / 'runtime-skins'
    port_packages.extract_selections(rsx_exe, [runtime_skins.newest(holders)], [guid], export, emit=emit, cancel=cancel)
    present = {int(row['guid'], 16) for row in inventory}
    return list(runtime_skins.place(models, runtime_skins.registry(runtime_skins.exported(export)),
                                    lambda routes: {r for r in routes if port_packages.asset_path_guid(r) in present}))


def _link(source, target):
    """The same file under a 2nd name, or a copy where the drive has no links."""
    try:
        os.link(source, target)
    except OSError:
        shutil.copyfile(source, target)


def _copy_export(export, root, evidence, merged):
    export, root = export.resolve(), root.resolve()
    copied = []
    real = port_packages.real_paths()

    def inspect_file(file):
        relative = file.relative_to(export)
        target = root / relative
        destination = real(target)
        _check(destination.is_relative_to(root), "Export path leaves the unpacked asset root")
        fingerprint = _hash(file)
        if str(target).casefold() in present:
            _check(
                not target.is_symlink() and target.is_file() and _hash(target) == fingerprint,
                "Conflicting exported dependency: " + relative.as_posix(),
            )
        metadata = evidence.get(str(file))
        if metadata is not None:
            _check(metadata.get("sha256") == fingerprint, "Exported dependency changed after version inspection")
            old = merged.get(str(destination))
            _check(old is None or old == metadata, "Conflicting source-version evidence for " + relative.as_posix())
        return file, target, fingerprint, metadata, destination

    present = {str(path).casefold() for path in port_packages.tree_files(root)}
    # A link in the export is refused, so every file is at its real place.
    plans = list(port_packages._map_io(inspect_file, port_packages.tree_files(export, without={'.port-reports'})))
    # Shader exports can have readable names although material JSON stores only
    # their GUID. Make a second route only when ReSource ReSearch supplied hash-bound identity;
    # never infer a shaderset GUID from a filename or arbitrary shader bytes.
    planned = {}
    for _, _, fingerprint, metadata, destination in plans:
        identity = str(destination).casefold()
        _check(identity not in planned, "Duplicate exported dependency: " + str(destination))
        planned[identity] = fingerprint, metadata
    for file, _, fingerprint, metadata, _ in list(plans):
        if metadata is None or metadata.get("type") != "shds" or file.suffix.casefold() != ".msw":
            continue
        guid = metadata.get("guid")
        guid = int(guid, 0) if isinstance(guid, str) else guid
        _check(type(guid) is int and 0 < guid <= 0xFFFFFFFFFFFFFFFF, "Invalid proven shaderset GUID")
        target = root / "shaderset" / f"0x{guid:016X}.msw"
        destination = target.resolve()
        _check(destination.is_relative_to(root), "Shaderset alias leaves the unpacked root")
        identity = str(destination).casefold()
        if identity in planned:
            old_hash, old_metadata = planned[identity]
            _check(
                old_hash == fingerprint and (old_metadata is None or old_metadata == metadata),
                "Conflicting GUID-named shaderset alias",
            )
            # The original export may already use its canonical GUID name.
            continue
        if target.exists():
            _check(
                not target.is_symlink() and target.is_file() and _hash(target) == fingerprint,
                "Conflicting GUID-named shaderset alias: " + target.name,
            )
        old = merged.get(str(destination))
        _check(old is None or old == metadata, "Conflicting shaderset alias source-version evidence")
        plans.append((file, target, fingerprint, metadata, destination))
        planned[identity] = (fingerprint, metadata)

    # Refuse every known conflict before copying the first file from this export.
    def copy_file(plan):
        file, target, fingerprint, _, _ = plan
        if str(target).casefold() not in present:
            try:
                # The same file under a 2nd name: its bytes were hashed above. RUT replaces files here, it never writes into them.
                os.link(file, target)
            except FileExistsError:
                raise ValueError("Dependency appeared while copying: " + str(target)) from None
            except OSError:
                shutil.copyfile(file, target)
                _check(_hash(target) == fingerprint, "Copied dependency hash differs")

    for folder in {plan[1].parent for plan in plans}:
        folder.mkdir(parents=True, exist_ok=True)
    rut_scratch.by_folder(copy_file, plans, lambda plan: plan[1])
    real = port_packages.real_paths()
    for _, target, _, metadata, destination in plans:
        _check(real(target) == destination, "Merged dependency path changed")
        path = str(destination)
        copied.append(path)
        if metadata is not None:
            merged[path] = dict(metadata)
    return copied


def resolve_vpk_materials(
    model_path, root, packages, rsx_exe, emit=None, cancel=None, cache=None, *, _requested=None, _bulk=False
):
    """Export only exactly matched material GUIDs and their available deps.

    Returns relocated hash-bound evidence, exact missing material routes, and
    merged file paths. All searches are restricted to the supplied package list.
    This function is called during a started port, never during queue review.
    """
    before = dict(cache.stats) if cache is not None else None
    root = Path(root).resolve()
    _check(root.is_dir(), 'Material staging root does not exist.')
    requested = dict(_requested) if _requested is not None else {}
    if _requested is None:
        model = Path(model_path).resolve()
        _check(model.is_relative_to(root), "Model is outside the unpacked asset root")
        names, family = _material_names(model)
        for name in names:
            key = port_models._canonical_material(name) + '_' + family
            requested.setdefault(key, name)
    local = _available_material_routes(root, requested)
    local_evidence = {}
    if (root / '.port-reports/source-evidence.json').is_file():
        local_evidence = port_packages.load_source_evidence(root)
    requested = {key: name for key, name in requested.items() if key not in local}
    if not requested:
        result = {
            "evidence": local_evidence,
            "missing": [],
            "exported": [],
            "local_materials": [str(path) for path in local.values()],
        }
        if cache is not None:
            result['cache'] = {key: cache.stats[key] - before[key] for key in cache.stats}
            result['cache_totals'] = dict(cache.stats)
        return result
    supplied, seen = [], set()
    for item in packages:
        path = Path(item).resolve()
        if path.suffix.casefold() != ".rpak":
            continue
        _check(path.is_file(), "Missing supplied RPAK: " + str(path))
        identity = str(path).casefold()
        if identity not in seen:
            supplied.append(path)
            seen.add(identity)
    if not supplied and not any(Path(p).suffix.casefold() == '.vpk' for p in packages):
        return {"evidence": {}, "missing": ["material/" + key + ".rpak" for key in requested], "exported": []}
    _check(rsx_exe and Path(rsx_exe).is_file(), "Locate ReSource ReSearch before resolving packed materials")
    reports = root / ".port-reports" / ("materials-" + uuid.uuid4().hex[:8])
    reports.mkdir(parents=True)
    _cancel(cancel)
    inventory = []  # stays empty when only VPKs are supplied; their loose materials are searched below
    if supplied:
        _emit(emit, "Looking for the model's materials in the supplied RPAKs.")
        # Native tool/report paths remain short even when the selected run folder
        # is deeply nested. Only this created directory is cleaned automatically.
        with rut_scratch.TemporaryDirectory(prefix="rsx-mi-") as temporary:
            work = Path(temporary).resolve()
            _check(
                work.parent == Path(tempfile.gettempdir()).resolve() and work.name.startswith("rsx-mi-"),
                "Unexpected inventory workspace",
            )
            listing = work / "material-inventory.csv"
            log = work / "material-inventory.log"
            try:
                inventory = _inventory(
                    str(Path(rsx_exe).resolve()),
                    supplied,
                    work=work,
                    stem='material-inventory',
                    cache=cache,
                    emit=emit,
                    cancel=cancel,
                )
            finally:
                for file in (listing, log):
                    if file.is_file():
                        shutil.copyfile(file, reports / file.name)
    candidates = _packed_materials(inventory, requested)
    chosen, missing = {}, []
    for key in requested:
        matches = candidates.get(key, {})
        _check(len(matches) <= 1, "Ambiguous packed material route: material/" + key + ".rpak")
        if not matches:
            missing.append("material/" + key + ".rpak")
        else:
            guid = next(iter(matches))
            chosen[guid] = key
    evidence, exported = dict(local_evidence), set()
    if _bulk and chosen:
        with rut_scratch.TemporaryDirectory(prefix='.mat-bulk-', dir=root.parent) as temporary:
            exports, _ = _bulk_exports(
                rsx_exe, supplied, sorted(chosen), Path(temporary), 'selected', cache, emit, cancel, inventory=inventory
            )
            found = set()
            for index, export in enumerate(exports):
                source_evidence = port_packages.load_source_evidence(export)
                found.update(
                    int(str(meta['guid']), 0) if isinstance(meta.get('guid'), str) else meta['guid']
                    for meta in source_evidence.values()
                    if meta.get('type') == 'matl'
                )
                exported.update(_copy_export(export, root, source_evidence, evidence))
                receipts = export / '.port-reports'
                rut_scratch.link_files(
                    ((file, reports / f'export-bulk-{index}' / os.path.relpath(file, receipts)) for file in rut_scratch.files_in(receipts)),
                    'receipts of the exported materials')
            _check(set(chosen) <= found, 'Bulk material export is missing selected hash-bound identities.')
    else:
        for index, (guid, key) in enumerate(sorted(chosen.items())):
            _cancel(cancel)
            _emit(emit, f"Exporting model material {index + 1}/{len(chosen)} and its dependencies.")
            # Only this newly created sibling directory is automatically removed.
            # Its containment is checked before temporary-directory cleanup occurs.
            with rut_scratch.TemporaryDirectory(prefix=f".mat-{guid:016x}-", dir=root.parent) as temporary:
                export = Path(temporary).resolve()
                _check(
                    export.parent == root.parent and export.name.startswith(f".mat-{guid:016x}-"),
                    "Unexpected material export workspace",
                )
                if cache is not None:
                    export, cache_hit = cache.export(rsx_exe, supplied, guid, emit=emit, cancel=cancel)
                else:
                    port_packages.extract_selection(rsx_exe, supplied, guid, export, emit=emit, cancel=cancel)
                source_evidence = port_packages.load_source_evidence(export)
                found = [
                    meta
                    for meta in source_evidence.values()
                    if meta.get("type") == "matl" and int(str(meta.get("guid")), 0) == guid
                ]
                _check(
                    bool(found), "ReSource ReSearch did not supply source-version evidence for the selected material"
                )
                exported.update(_copy_export(export, root, source_evidence, evidence))
                # Keep operational logs/receipts separate from asset discovery.
                log_target = reports / f"export-{guid:016x}"
                shutil.copytree(export / ".port-reports", log_target)
    # A model can mix native RPAK materials with exact-route legacy VMTs.
    # Search only explicitly supplied VPKs for the remaining names.
    if missing:
        missing = dict.fromkeys(missing)
        wanted = {
            'materials/' + port_models._canonical_material(requested[key]) + '.vmt': key
            for key in requested
            if 'material/' + key + '.rpak' in missing
        }
        with rut_scratch.TemporaryDirectory(prefix='rpt-vmt-material-') as temporary:
            work = Path(temporary)
            vpks = list(
                dict.fromkeys(Path(p).resolve(strict=True) for p in packages if Path(p).suffix.casefold() == '.vpk')
            )
            selected, inventory, providers = _vpk_routes(rsx_exe, vpks, wanted, work, cache, emit, cancel)
            if selected:
                exports, _ = _vpk_exports(rsx_exe, selected, providers, inventory, work, cache, emit, cancel)
                raw_files = _raw_files(exports, '.vmt')
                for route, guid in selected.items():
                    source = _exact_raw_file(raw_files, route)
                    target = (root / route).resolve()
                    _check(target.is_relative_to(root), 'VMT output escapes the staged source root.')
                    target.parent.mkdir(parents=True, exist_ok=True)
                    _check(not target.exists() or _hash(target) == _hash(source), 'Conflicting original VMT.')
                    if not target.exists():
                        shutil.copyfile(source, target)
                    exported.add(str(target))
                    missing.pop('material/' + wanted[route] + '.rpak')
                    _emit(emit, 'Resolved original VPK material: ' + route)
    result = {
        "evidence": evidence,
        "missing": list(missing),
        "exported": sorted(exported),
        "local_materials": [str(path) for path in local.values()],
    }
    if cache is not None:
        result["cache"] = {key: cache.stats[key] - before[key] for key in cache.stats}
        result["cache_totals"] = dict(cache.stats)
    (reports / "resolution.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    _emit(emit, f"Resolved {len(chosen)} packed model materials; {len(missing)} were not found in the supplied packages.")
    return result


def resolve_vpk_materials_batch(model_paths, root, packages, rsx_exe, emit=None, cancel=None, cache=None):
    """Resolve all staged models into one shared source pool before conversion.

    Caller stages every model and loose material in a common fresh root, invokes
    this once, then scans all models with the returned relocated evidence. The
    selected native GUID union is exported once, copied once, and never copied
    wholesale into each model's separate source directory.
    """
    root = Path(root).resolve(strict=True)
    requested = {}
    models = []
    for raw in model_paths:
        model = Path(raw).resolve(strict=True)
        _check(model.is_relative_to(root), 'Batch model is outside the shared source root.')
        models.append(model)
        names, family = _material_names(model)
        for name in names:
            requested.setdefault(port_models._canonical_material(name) + '_' + family, name)
    result = resolve_vpk_materials(None, root, packages, rsx_exe, emit, cancel, cache, _requested=requested, _bulk=True)
    result['models'] = len(models)
    result['requested_material_routes'] = len(requested)
    return result


def resolve_missing_material_files(root, packages, rsx_exe, emit=None, cancel=None, cache=None, material_paths=None):
    """Fill absent consumed native-material inputs; retain every existing file.

    Parent material closures are selected by exact route/GUID in supplied RPAKs,
    bulk-exported once, then only requested missing DDS/MSW/Uber files are copied.
    Regenerated pass-child material recursion is deliberately not requested.
    """
    root = Path(root).resolve(strict=True)
    if material_paths is None:
        models = [p for p in root.rglob('*.mdl') if not p.is_symlink()]
        requested = {}
        for model in models:
            names, family = _material_names(model)
            for name in names:
                requested.setdefault(port_models._canonical_material(name) + '_' + family, name)
        if models:
            materials = [
                p for p in _available_material_routes(root, requested).values() if p.suffix.casefold() == '.json'
            ]
        else:
            materials = []
            for p in root.rglob('*.json'):
                if '.port-reports' in p.relative_to(root).parts:
                    continue
                try:
                    obj = json.loads(p.read_text(encoding='utf-8-sig'))
                except (ValueError, UnicodeError):
                    continue
                if isinstance(obj, dict) and 'shaderType' in obj:
                    materials.append(p)
    else:
        materials = [Path(p).resolve(strict=True) for p in material_paths]
    index = _local_index(root, {'.dds', '.vtf', '.msw', '.uber'})
    result = {'evidence': {}, 'filled': [], 'missing': [], 'parent_materials_exported': 0}
    wanted = []
    documents = {}

    def route(value, extension, prefix=''):
        if type(value) is int:
            value = f'0x{value:016X}'
        _check(isinstance(value, str), 'Non-text native material dependency.')
        if value.casefold() in {'0', '0x0', 'none', 'env_cubemap'}:
            return None, None
        guid = int(value, 16) if re.fullmatch(r'0x[0-9a-fA-F]{1,16}', value) else None
        if guid is not None:
            value = prefix + f'0x{guid:016X}' + extension
        else:
            value = value.replace('\\', '/')
            _check(
                value and not value.startswith('/') and ':' not in value and '..' not in value.split('/'),
                'Unsafe native material dependency route.',
            )
            value = str(Path(value).with_suffix(extension)).replace('\\', '/')
            if prefix and not value.casefold().startswith(prefix):
                value = prefix + value
        return value, guid

    for material in sorted(set(materials), key=lambda p: str(p).casefold()):
        _check(
            material.is_relative_to(root) and not material.is_symlink(), 'Native material leaves selected source root.'
        )
        obj = json.loads(material.read_text(encoding='utf-8-sig'))
        if not isinstance(obj, dict) or 'shaderType' not in obj:
            continue
        documents[material] = obj
        uber = material.with_suffix('.uber')
        if not uber.is_file():
            wanted.append(
                {'material': material, 'kind': 'uber', 'expected': uber.relative_to(root).as_posix(), 'guid': None}
            )
        textures = obj.get('$textures', {})
        _check(isinstance(textures, dict), 'Invalid native material texture slots.')
        for ref in textures.values():
            expected, guid = route(
                ref,
                '.dds',
                'texture/' if type(ref) is int or (isinstance(ref, str) and ref.lower().startswith('0x')) else '',
            )
            if expected and not _local_lookup(index, {expected.casefold()}):
                wanted.append({'material': material, 'kind': 'texture', 'expected': expected, 'guid': guid})
        if obj.get('shaderSet'):
            expected, guid = route(obj['shaderSet'], '.msw', 'shaderset/')
            if expected and not _local_lookup(index, {expected.casefold()}):
                wanted.append({'material': material, 'kind': 'shader', 'expected': expected, 'guid': guid})
    if not wanted:
        return result
    supplied = list(
        dict.fromkeys(Path(p).resolve(strict=True) for p in packages if Path(p).suffix.casefold() == '.rpak')
    )
    if not supplied:
        result['missing'] = [
            {
                'material': str(x['material']),
                'kind': x['kind'],
                'path': x['expected'],
                'reason': 'No supplied RPAK can provide missing native inputs.',
            }
            for x in wanted
        ]
        return result
    _check(rsx_exe and Path(rsx_exe).is_file(), 'Locate ReSource ReSearch to resolve missing native material inputs.')
    with rut_scratch.TemporaryDirectory(prefix='rpt-fill-native-') as temporary:
        work = Path(temporary)
        inventory = _inventory(rsx_exe, supplied, work=work, stem='inventory', cache=cache, emit=emit, cancel=cancel)
        native_rows = {}
        for row in inventory:
            if row['type'].casefold() == 'matl':
                native_rows.setdefault(port_models._canonical_material(row['asset_name']), []).append(row)
        parents = {}
        unmatched = {}
        for material in {item['material'] for item in wanted}:
            obj = documents[material]
            keys = set()
            relative = material.relative_to(root).as_posix().casefold()
            if relative.startswith('material/'):
                keys.add(port_models._canonical_material(relative))
            elif '/material/' in relative:
                keys.add(port_models._canonical_material(relative.split('/material/', 1)[1]))
            name = obj.get('name')
            if isinstance(name, str):
                canonical = port_models._canonical_material(name)
                family = str(obj.get('shaderType', '')).casefold()
                keys.add(canonical if canonical.endswith('_' + family) else canonical + '_' + family)
            matches = {(int(row['guid'], 16), row['file_name']) for key in keys for row in native_rows.get(key, ())}
            _check(len(matches) <= 1, 'Ambiguous source parent material for missing inputs: ' + str(material))
            if matches:
                parents[material] = next(iter(matches))[0]
            else:
                unmatched[material] = 'Matching parent material was not found in supplied RPAKs.'
        exports = []
        if parents:
            exports, _ = _bulk_exports(
                rsx_exe,
                supplied,
                sorted(set(parents.values())),
                work,
                'parents',
                cache,
                emit,
                cancel,
                inventory=inventory,
            )
            result['parent_materials_exported'] = len(set(parents.values()))
        exported = []
        for export in exports:
            metadata = port_packages.load_source_evidence(export)
            identities = {}
            for raw, meta in metadata.items():
                value = meta.get('guid')
                guid = int(value, 0) if isinstance(value, str) else value
                identities.setdefault((meta.get('type'), guid), []).append((Path(raw), meta))
            exported.append((identities, _local_index(export, {'.dds', '.msw', '.uber', '.json'}), metadata))
        # Exported inputs are immutable within this workspace; a texture shared
        # by many materials is hashed once.
        export_hashes = {}

        def export_hash(path):
            if path not in export_hashes:
                export_hashes[path] = _hash(path)
            return export_hashes[path]

        for item in wanted:
            _cancel(cancel)
            material = item['material']
            selected = []
            if material in parents:
                for identities, export_index, metadata in exported:
                    if item['kind'] == 'uber':
                        for path, _ in identities.get(('matl', parents[material]), ()):
                            candidate = path.with_suffix('.uber')
                            if candidate.is_file():
                                selected.append((candidate, None))
                    elif item['guid'] is not None:
                        kind = 'txtr' if item['kind'] == 'texture' else 'shds'
                        selected.extend(identities.get((kind, item['guid']), ()))
                    else:
                        for candidate in _local_lookup(export_index, {item['expected'].casefold()}):
                            selected.append((candidate, metadata.get(str(candidate.resolve()))))
            if not selected:
                result['missing'].append(
                    {
                        'material': str(material),
                        'kind': item['kind'],
                        'path': item['expected'],
                        'reason': unmatched.get(
                            material, 'Selected parent closure did not contain the requested input.'
                        ),
                    }
                )
                continue
            fingerprint = export_hash(selected[0][0])
            _check(
                all(export_hash(p) == fingerprint for p, _ in selected[1:]),
                'Conflicting exported native input: ' + item['expected'],
            )
            source, meta = selected[0]
            if meta is not None:
                _check(meta.get('sha256') == fingerprint, 'Native input changed after export identity inspection.')
            target = (root / item['expected']).resolve()
            _check(target.is_relative_to(root), 'Native input output escapes selected root.')
            if target.exists():
                continue  # Never replace local edits or a file that appeared during discovery.
            target.parent.mkdir(parents=True, exist_ok=True)
            temp = None
            try:
                with tempfile.NamedTemporaryFile(dir=target.parent, prefix='.native-fill-', delete=False) as stream:
                    temp = Path(stream.name)
                shutil.copyfile(source, temp)
                _check(_hash(temp) == fingerprint, 'Native input copy changed bytes.')
                _check(not target.exists(), 'A local native input appeared while copying; preserving it.')
                rut_scratch.replace(temp, target)
            finally:
                if temp is not None:
                    temp.unlink(missing_ok=True)
            if meta is not None:
                result['evidence'][str(target)] = dict(meta)
            result['filled'].append(
                {
                    'material': str(material),
                    'kind': item['kind'],
                    'path': str(target),
                    'parent_guid': f'0x{parents[material]:016X}',
                    'sha256': fingerprint,
                }
            )
    reports = root / '.port-reports'
    reports.mkdir(exist_ok=True)
    (reports / 'native-input-resolution.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    return result
