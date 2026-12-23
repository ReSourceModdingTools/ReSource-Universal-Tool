"""Loose TF|2 world materials -> ReShader projects -> a single S3 map package.

--root is an export tree containing materials/<key>.vmt and .vtf, or
material/<key>_wld.json with its original ReShader conversion dependencies.
--profile is a JSON object keyed by lowercase VMT shader. Each recipe supplies
shader (S3 MSW), uber and state (paths relative to the profile), and textures
(a list of {key, slot, role} records, where key is a literal VMT parameter).
A texture record can instead supply dds in place of key. Optional values is
a dictionary of exact remaining VMT parameters covered by this recipe.
Use overrides keyed by surface inside a shader recipe for different states.
No shader equivalence, texture role or parameter translation is inferred.
Sampling state must come from the recipe. engine/texture.cpp exports the mip
chain but does not transfer VTF flags or auxiliary resources to legacy DDS.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from map_naming import is_map_name
from pathlib import Path
import argparse
import hashlib
import ntpath
import os
from concurrent.futures import Future, ProcessPoolExecutor, ThreadPoolExecutor
from contextlib import contextmanager, nullcontext
from functools import lru_cache
from universal_resources import pool_workers
import json
import re
import shutil
import subprocess
import sys

import universal_pipeline as workflow
from universal_map_material_bindings import admit_special_sky, bind, digest, special_sky_materials, pin_world_shaders
from universal_shader_worker import bundled_packer

CREATOR = (Path(__file__).resolve().parents[3] / 'modules/RePort/porting/shader_tool/converter-prototype')


def register(sub):
    p = sub.add_parser(
        'convert-materials',
        help='Convert TF|2 BSP world materials with ReShader and RePackage',
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument('input', help='Decoded TF|2 BSP37')
    p.add_argument('--root', required=True, help='Extracted TF|2 asset root')
    p.add_argument('--work-cache', help='Persistent port work cache (defaults to a sibling of --out)')
    p.add_argument('--profile', help='VMT shader recipes JSON')
    p.add_argument('--map-name', required=True, help='Target map name for private isolation')
    p.add_argument('--provider', action='append', default=[], help='Additional S3 dependency RPak')
    p.add_argument('--out', required=True, help='Fresh output directory')
    p.add_argument('--prepare-only', action='store_true', help='Stop after generating build.json and logical bindings')


def contained(root, relative):
    file = workflow.path(root / relative)
    if not file.is_relative_to(root):
        raise ValueError(f'Asset outside export root: {relative}')
    return file


def _reserved(part):
    if hasattr(ntpath, 'isreserved'):
        return ntpath.isreserved(part)
    return Path(part).is_reserved()


def logical(raw, ext):
    name = raw.lower().replace('\\', '/').removeprefix('materials/').removesuffix(ext)
    if not re.fullmatch(r'[\w-]+(?:/[\w-]+)*', name, re.ASCII) or any(_reserved(part) for part in name.split('/')):
        raise ValueError(f'Unsupported asset name: {raw}')
    return name


# Format fact (formats/profiles/formats/bsp37.json material_sort): BSP37 material-sort
# records index texdata with an unsigned 16-bit field.
BSP37_TEXDATA_LIMIT = json.loads(
    (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/bsp37.json').read_text(encoding='utf-8')
)['material_sort']['texdata_limit']


def surface(raw):
    # modules/ReBuild/map_asset_port.inl collect and modules/ReDesign/map_material_binding.cpp required_key
    name = raw.lower().replace('\\', '/').removeprefix('textures/').removeprefix('material/')
    name = logical(name.removesuffix('.rpak'), '.vmt')
    name = name.removesuffix('_wldc') if name.endswith('_wldc') else name.removesuffix('_wld')
    if (
        not name
        or name.endswith(('/', '_wldu', '_rgdu', '_rgdp', '_rgdc', '_sknu', '_sknp', '_sknc', '_ptcu', '_ptcs'))
        or len(name) + 19 > 1023
    ):
        raise ValueError(f'Invalid world material: {raw}')
    return name


# Literal KeyValues subset from formats/vpk.cpp vmt_tokens/vmt_references.
_TOKEN = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|[{}]|"[^"]*"|[^\s{}"]+', re.S)


def read_vmt(root, file, chain=(), sources=None):
    if sources is not None:
        sources.append(file)
    if file in chain or len(chain) >= 16 or file.stat().st_size > 4 * 1024 * 1024:
        raise ValueError(f'Circular or excessive VMT: {file}')
    text = file.read_text(encoding='utf-8-sig').rstrip('\0')
    tokens = []
    pos = 0
    while pos < len(text):
        match = _TOKEN.match(text, pos)
        if not match or '\0' in match[0]:
            raise ValueError(f'Malformed VMT: {file}')
        token = match[0]
        pos = match.end()
        if token.startswith('/*') and not token.endswith('*/'):
            raise ValueError('Unterminated VMT comment')
        if not token.isspace() and not token.startswith(('//', '/*')):
            tokens.append(token)
    stream = iter(tokens)

    def word(token):
        if token in (None, '{', '}'):
            raise ValueError(f'Expected VMT word in {file}')
        return token.strip('"')

    def block(nested=False):
        result = {}
        while (token := next(stream, None)) != '}':
            key = word(token).lower()
            value = next(stream, None)
            if key in result:
                raise ValueError(f'Duplicate VMT key {key}')
            if value == '{' and not nested and key in ('insert', 'replace'):
                result[key] = block(True)
            else:
                result[key] = word(value)
        return result

    shader = word(next(stream, None)).lower()
    if next(stream, None) != '{':
        raise ValueError('Missing VMT shader block')
    fields = block()
    if next(stream, None) is not None:
        raise ValueError('Multiple VMT shader blocks')
    if shader == 'patch':
        if set(fields) - {'include', 'insert', 'replace'} or not isinstance(fields.get('include'), str):
            raise ValueError('Unsupported VMT patch')
        parent = contained(root, 'materials/' + logical(fields['include'], '.vmt') + '.vmt')
        shader, base = read_vmt(root, parent, chain + (file,), sources)
        for op, changes in fields.items():
            if op == 'include':
                continue
            if not isinstance(changes, dict):
                raise ValueError(f'Expected block for {op}')
            for key, value in changes.items():
                if (key in base) != (op == 'replace'):
                    raise ValueError(f'Ambiguous patch {op} for {key}')
                base[key] = value
        return shader, base
    if any(isinstance(v, dict) for v in fields.values()):
        raise ValueError('Unsupported nested shader parameters')
    return shader, fields


def arguments(root, name, profiles, profile_dir, texture):
    vmt = contained(root, 'materials/' + name + '.vmt')
    exported = contained(root, 'material/' + name + '_wld.json')
    if not vmt.is_file():
        if not exported.is_file() and name == 'debug/debugempty':
            # Engine-owned empty material has no retail package provider.
            # Keep its original identity while using the non-rendering world contract.
            exported = contained(root, 'material/tools/toolsnodraw_wld.json')
        if not exported.is_file():
            raise ValueError(f'No VMT or WLD export for {name}')
        return dict(source=exported), [exported]
    sources = []
    shader, fields = read_vmt(root, vmt, sources=sources)
    if shader not in profiles:
        raise ValueError(f'No S3 recipe for {shader}')
    recipe = profiles[shader]
    recipe = recipe | recipe.get('overrides', {}).get(name, {})
    args = dict(slots={})
    for key in ('shader', 'uber', 'state'):
        args[key] = workflow.path(profile_dir / recipe[key])
    slots, consumed = set(), set()
    for row in recipe['textures']:
        slot = row['slot']
        if type(slot) is not int or slot < 0 or slot in slots or ('key' in row) == ('dds' in row):
            raise ValueError(f'Invalid texture assignment for slot {slot}')
        slots.add(slot)
        if 'dds' in row:
            dds = workflow.path(profile_dir / row['dds'])
        else:
            key = row['key'].lower()
            value = fields[key]
            consumed.add(key)
            if value.startswith(('$', '_')) or value.lower() == 'env_cubemap':
                raise ValueError(f'Dynamic VMT reference {value}')
            dds = texture(logical(value, '.vtf'))
        args['slots'][slot] = (str(row['role']), dds)
    fields = {k: v for k, v in fields.items() if k not in consumed}
    if fields != recipe.get('values', {}):
        raise ValueError(f'Unmatched VMT parameters for {name}: {sorted(fields)}')
    return args, sources


def _project_assets(source):
    """Scan once, including companion files absent from the RePackage manifest."""
    with os.scandir(source) as files:
        for entry in files:
            if entry.is_symlink() or entry.is_junction():
                raise ValueError(f'Linked project asset: {entry.path}')
            if entry.is_dir(follow_symlinks=False):
                yield from _project_assets(entry.path)
            elif entry.is_file(follow_symlinks=False):
                yield Path(entry.path)


def _read_project(item):
    name, project = item
    manifest = project / 'build.json'
    doc = workflow.read(manifest)
    source = contained(project, doc.pop('assetsDir'))
    doc.pop('outputDir', None)
    files = doc.pop('files')
    if doc.get('version') != 8 or not source.is_dir():
        raise ValueError(f'Expected an S3 ReShader asset tree for {name}')
    payloads = [(file.relative_to(source), file) for file in _project_assets(source) if file != manifest]
    return name, doc, files, payloads


def _asset_directory(directory):
    # The merge owns a fresh tree. Check each shared directory once.
    workflow.path(directory)
    directory.mkdir(parents=True, exist_ok=True)


def _copy_asset(item):
    destination, inputs = item
    first = inputs[0]
    if len(inputs) > 1:
        expected = digest(first)
        if any(digest(other) != expected for other in inputs[1:]):
            raise ValueError(f'Conflicting asset payloads for {destination}')
    # Exclusive creation also rejects file aliases and conflicting paths.
    with first.open('rb') as src, destination.open('xb') as dst:
        shutil.copyfileobj(src, dst, length=1024 * 1024)


def merge(projects, out, save):
    # Parallel discovery and copying, with ownership resolved in inventory
    # order. A shared shader has only one writer even across many projects.
    assets = out / 'assets'
    assets.mkdir()
    entries = {}
    payloads = {}
    settings = None
    workers = pool_workers(None, len(projects), worker_mib=64)
    with ThreadPoolExecutor(max_workers=workers) as io:
        for name, doc, files, sources in io.map(_read_project, projects.items()):
            if settings is not None and doc != settings:
                raise ValueError(f'Incompatible RePackage settings for {name}')
            settings = doc
            primary = 'material/' + name + '_wldc.rpak'
            found = False
            for row in files:
                key = row['_path'].replace('\\', '/').lower()
                if key == primary and row['_type'] == 'matl':
                    found = True
                if entries.setdefault(key, row) != row:
                    raise ValueError(f'Conflicting declarations for {key}')
            if not found:
                raise ValueError(f'ReShader did not emit {primary}')
            for relative, src in sources:
                payloads.setdefault(assets / relative, []).append(src)
        for _ in io.map(_asset_directory, dict.fromkeys(path.parent for path in payloads)):
            pass
        for _ in io.map(_copy_asset, payloads.items()):
            pass
    manifest = out / 'build.json'
    save(manifest, dict(settings, assetsDir=str(assets), outputDir=str(out / 'output'), files=list(entries.values())))
    return manifest


@contextmanager
def _converter_modules():
    # The bundled converter and port_jobs use sibling imports, including on spawn.
    previous = sys.path[:]
    sys.path[:0] = [str(CREATOR), str(CREATOR.parents[1])]
    try:
        yield
    finally:
        sys.path[:] = previous


def _create(project, package, name, args, cache):
    from batch_work_cache import worker_scope
    from material_creator import create_custom_project

    # Porting's shared_dds changes logical texture names. Cache the whole original
    # project here, preserving the standalone creator's per-slot routes.
    with worker_scope(cache, share_dds=False):
        if 'source' in args:
            from import_tf2_material import import_material

            import_material(args['source'], project, package, name, policy=None)
        else:
            create_custom_project(
                project,
                package,
                name,
                'wldc',
                args['shader'],
                args['uber'],
                args['slots'],
                json.loads(args['state'].read_bytes()),
            )


def _world_inputs(source, fingerprint):
    from import_tf2_material import find_export_root
    from import_compatible_wld import texture_source
    from shader_contract import source_path

    root = find_export_root(source)
    data = json.loads(source.read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict):
        raise ValueError('Expected an exported material object')
    yield source.with_suffix('.uber')
    try:
        yield source_path(root, data)
    except FileNotFoundError:
        # Legacy named exports lack a GUID filename. Fingerprint possible
        # named companions conservatively until the importer resolves one.
        for path in sorted((root / 'shaderset').glob('*.msw')):
            if path.resolve().parent == (root / 'shaderset').resolve() and path.is_file():
                yield path
    if not isinstance(data.get('$textures'), dict):
        raise ValueError('Expected exported world texture slots')
    for reference in data['$textures'].values():
        path, records = texture_source(root, reference)
        if records and fingerprint(path)[2] != records[0]['sha256']:
            raise ValueError('Original world DDS differs from its export receipt.')
        yield path


def _plan(version, package, name, args, sources, fingerprint):
    if 'source' in args:
        sources.extend(_world_inputs(args['source'], fingerprint))
        recipe = 'convert'
    else:
        sources.extend(args[k] for k in ('shader', 'uber', 'state'))
        for slot, (role, value) in args['slots'].items():
            path = value.result() if isinstance(value, Future) else value
            args['slots'][slot] = role, path
            sources.append(path)
        # Slot order controls which dimensions the creator selects.
        recipe = [(k, role) for k, (role, _) in args['slots'].items()]
    files = [fingerprint(path) for path in sources]
    from batch_work_cache import _identity

    key = _identity('world-material', [version, package, name, recipe, files])[1]
    return key, sum(fingerprint(path)[1] for path in dict.fromkeys(sources))


def _batch(tasks, cache, package, errors):
    from port_jobs import material_groups, project

    for grant, group in material_groups(tasks):
        # The group grant accounts for texture expansion and process limits.
        # Each dispatcher waits for one child, sharing the same job budget.
        workers = min(grant, pool_workers(None, len(group), worker_mib=256))
        # Small VMT authoring jobs only validate and stage existing wrappers.
        # Avoid spawning a pool for them. WLD import also compiles shaders.
        inline = workers == 1 or (len(group) <= 32 and all('source' not in task[2] for task in group))
        with nullcontext() if inline else ProcessPoolExecutor(max_workers=workers) as pool:

            def dispatch(task):
                name, raw, args, job, key, _ = task
                log = job.with_suffix('.log')

                def produce():
                    if pool is None:
                        return _create(job, package, name, args, cache)
                    return pool.submit(_create, job, package, name, args, cache).result()

                try:
                    project(cache, key, job, produce)
                    log.write_text(str(job / 'build.json') + '\n', encoding='utf-8')
                except Exception as exc:
                    message = f"Material {'convert' if 'source' in args else 'create'} failed: {exc}"
                    log.write_text(message + '\n', encoding='utf-8')
                    return raw, message

            with ThreadPoolExecutor(max_workers=workers) as io:
                for error in io.map(dispatch, group):
                    if error:
                        errors[error[0]] = error[1]


def convert(a, native, call, save):
    root, out = workflow.path(a.root), workflow.path(a.out)
    if not root.is_dir() or not is_map_name(a.map_name):
        raise ValueError('Expected an export directory and lowercase mp_ map name')
    profile = workflow.path(a.profile) if a.profile else None
    profiles = workflow.read(profile) if profile else {}
    if not isinstance(profiles, dict):
        raise ValueError('Expected a JSON object keyed by VMT shader')
    packer = bundled_packer()
    if not a.prepare_only and not packer:
        raise ValueError('Bundled RePackage is unavailable')
    out.mkdir()
    with _converter_modules():
        from batch_work_cache import cache_dir, cache_scope

        cache = getattr(a, 'work_cache', None) or cache_dir() or out.parent / '.resource-port-work-cache'
        with cache_scope(cache) as active:
            return _convert(a, native, call, save, root, out, profile, profiles, packer, active)


def _convert(a, native, call, save, root, out, profile, profiles, packer, cache):
    from batch_work_cache import cached_bytes, worker_scope
    from port_jobs import converter_version

    inventory = call(native, ['map-bsp-inventory', workflow.path(a.input)], out / 'inventory.log')
    if (
        inventory.get('source_profile') != 'respawn-tf2-bsp37'
        or inventory.get('source_version') != 37
        or not 1 <= len(inventory['materials']) <= BSP37_TEXDATA_LIMIT
    ):
        raise ValueError('Expected a TF|2 BSP37 inventory with world surfaces')
    save(out / 'inventory.json', inventory)
    sky = special_sky_materials(workflow.path(a.input), inventory['source_sha256'])
    textures = {}

    native_version = None

    @lru_cache(maxsize=None)
    def fingerprint(path):
        return path.name, path.stat().st_size, digest(path)

    def export_texture(key, index):
        src = contained(root, 'materials/' + key + '.vtf')
        if not src.is_file():
            raise ValueError(f'Missing VTF {src}')
        target = contained(out, 'dds/' + key + '.dds')
        log = out / f'texture-{index}.log'

        def export():
            result = call(native, ['texture', src, '--out', target], log)
            if not result.get('passed'):
                raise ValueError(f'DDS export failed for {src}')
            # Verify and return the same bytes: one read of the exported DDS.
            data = target.read_bytes()
            if hashlib.sha256(data).hexdigest() != result['sha256']:
                raise ValueError(f'DDS export failed for {src}')
            return data

        with worker_scope(cache):
            data = cached_bytes('world-vtf', [native_version, digest(src)], export)
        if not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            log.write_text(
                json.dumps(
                    dict(passed=True, bytes=len(data), sha256=hashlib.sha256(data).hexdigest()), separators=(',', ':')
                )
                + '\n',
                encoding='utf-8',
            )
            log.with_suffix('.log.stderr').touch()
        return target

    # Plan in inventory order to keep first-owner indices and log paths stable.
    # A shared VTF has one future even when referenced by multiple projects.
    def texture(key):
        nonlocal native_version
        if not textures and native:
            native_version = digest(Path(native))
        if key not in textures:
            textures[key] = pool.submit(export_texture, key, len(textures))
        return textures[key]

    package = a.map_name + '_materials'
    projects, errors, names = {}, {}, []
    (out / 'projects').mkdir()
    failures = (ValueError, KeyError, TypeError, OSError, RuntimeError, subprocess.SubprocessError)
    pending = {}
    # Threads start lazily for unique VTFs and drain before material workers.
    workers = pool_workers(None, len(inventory['materials']), worker_mib=768)
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for i, raw in enumerate(inventory['materials']):
            try:
                name = surface(raw)
                names.append(name)
                if name not in pending:
                    args = arguments(root, name, profiles, profile.parent if profile else root, texture)
                    pending[name] = i, raw, args
            except failures as exc:
                errors[raw] = str(exc)

    version = (converter_version(), digest(Path(__file__))) if cache and pending else None
    tasks = []
    for name, (i, raw, (args, sources)) in pending.items():
        try:
            key, size = _plan(version, package, name, args, sources, fingerprint)
            job = out / 'projects' / str(i)
            projects[name] = job
            tasks.append((name, raw, args, job, key if cache else None, size))
        except failures as exc:
            errors[raw] = str(exc)
    _batch(tasks, cache, package, errors)
    if errors:
        save(out / 'blocked.json', errors)
        raise ValueError(f'{len(errors)} unresolved surfaces, see {out / "blocked.json"}')

    manifest = merge(projects, out, save)
    logical_inventory = dict(inventory, materials=names)
    bindings = bind(logical_inventory, [manifest])
    if not bindings['complete']:
        raise ValueError('Missing converted world material in merged manifest')
    receipt = None
    if not a.prepare_only:
        # Same creator/packer boundary as universal_shader_worker.py.
        from material_creator import pack_project

        pack_project(manifest, packer)
        packed = out / 'output' / (package + '.rpak')
        isolation = out / 'private'
        args = ['map-isolate-package', packed, '--map-name', a.map_name, '--out', isolation]
        for provider in a.provider:
            args.extend(['--provider', workflow.path(provider)])
        call(native, args, out / 'isolation.log')
        receipt = isolation / 'asset-isolation.json'

        bindings = bind(logical_inventory, [manifest], isolation_receipt=receipt)
    for raw, row in zip(inventory['materials'], bindings['materials'], strict=True):
        row['source_material'] = raw
    admit_special_sky(bindings, sky)
    pin_world_shaders(bindings)
    save(out / 'material-bindings.json', bindings)
    result = dict(
        stage=a.action,
        manifest=str(manifest),
        bindings=str(out / 'material-bindings.json'),
        converted=bindings['converted'],
        textures_exported=len(textures),
        private_package=str(receipt) if receipt else None,
        engine_ready=False,
    )
    save(out / 'stage.json', result)
    print(json.dumps(result))
    return 0 if bindings['complete'] else 1
