"""Run the registered TF|2 receipt producers in an offline workspace."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


from map_naming import is_map_name
import contextlib
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

from tfc_pipeline import STAGES
from universal_map_delivery import PROFILE
from universal_map_tf2_s3_delivery import digest
from universal_pipeline import FORBIDDEN, OUTPUTS, read


def model_export_args(options, source, partition_root=None):
    """Keep ReSearch providers and export settings, replacing all root filters."""
    from tfc_gameplay import _read
    from tfc_scene import static_prop_models

    roots = {name.decode('utf-8') for name in static_prop_models(source)}
    rows, _ = _read(source, partition_root)
    for _, pairs in rows:
        for key, value in pairs:
            if key.lower() == 'model':
                name = value.replace('\\', '/').lower()
                if name.startswith('models/') and name.endswith('.mdl'):
                    roots.add(name)
    if not roots:
        raise ValueError('No model references for model-export')

    selectors = {'--match', '--exportfilter', '--name-exact', '--guid', '--exportguid', '--type', '--exporttypes'}
    args = []
    tokens = iter(options)
    for token in tokens:
        flag, equals, _ = token.partition('=')
        if flag in selectors:
            if not equals and next(tokens, None) is None:
                raise ValueError('Missing model selector value for ' + flag)
        elif flag != '--all':
            args.append(token)
    for name in sorted(roots):
        args.extend(['--name-exact', name])
    return args


def model_port_args(options, models):
    """Share the model plan's providers with the dependency-first port batch."""
    args = list(options)
    for role in ('source', 'target'):
        packages = models.get(role + '_packages', [])
        if not isinstance(packages, list) or not all(isinstance(p, str) for p in packages):
            raise ValueError('Expected a list of model ' + role + ' packages')
        for package in packages:
            args.extend(['--' + role + '-package', package])
    if models.get('source_packages'):
        args.append('--map-material-fallback')
    return args


def _model_collision_flags(argv):
    flags = {}
    for i, token in enumerate(argv):
        key, equals, value = token.partition('=')
        if key in (
            '--physics',
            '--plan',
            '--model-collision-map',
            '--model-collision-tolerance',
            '--model-surface-cache',
            '--model-source-surface-cache',
            '--model-surface-manifest',
            '--model-source-surface-manifest',
        ):
            if not equals and i + 1 == len(argv):
                raise ValueError('Missing value for ' + key)
            flags[key] = value if equals else argv[i + 1]
    return flags


def model_collision_args(argv, models, catalogs):
    """Apply the map policy before conversion. plan-models runs after porting."""
    flags = _model_collision_flags(argv)
    # A saved port plan owns its own conversion policy.
    if '--plan' not in flags:
        if '--physics' not in flags:
            argv.extend(['--physics', 'preserve' if '--model-collision-map' in flags else 'map'])
        if flags.get('--physics') != 'omit' and '--model-collision-map' not in flags:
            for prefix, field in (('--model-', 'surface_cache'), ('--model-source-', 'source_surface_cache')):
                if prefix + 'surface-manifest' not in flags and prefix + 'surface-cache' not in flags:
                    argv.extend([prefix + 'surface-cache', str(catalogs[field])])
            if '--model-collision-tolerance' not in flags:
                argv.extend(['--model-collision-tolerance', str(models.get('collision_tolerance', 0.001))])


def _route_values(recipe, source, root, source_sha):
    return dict(
        source=str(source),
        out=str(root),
        map=recipe.get('map', source.stem),
        sha256=source_sha or digest(source),
        document=recipe.get('document', str(root / 'recover/recovered' / (source.stem + '.rmap'))),
        attributes=recipe.get('attributes', str(root / 'preserve-render/world.rattrs')),
    )


def commands(recipe, source, root, source_sha=None, *, decoded=None):
    """Expand stage options without accepting shell commands or executable paths."""
    import universal_maps

    name = recipe.get('map', source.stem)
    if not is_map_name(name) or not recipe.get('version'):
        raise ValueError('Expected a profile map name (foundation/profiles/map-naming.json) and release version')
    opts = recipe['options']
    if not isinstance(opts, dict) or set(opts) - set(STAGES):
        raise ValueError('Unknown receipt stage options')
    recovery_dir = root / 'recover/recovered'
    recover = 'document' not in recipe
    if recover:
        recipe = dict(
            recipe, document=str(recovery_dir / (source.stem + '.rmap')), recovery=str(recovery_dir / 'recovery.json')
        )
    values = _route_values(recipe, source, root, source_sha)

    def expand(v):
        if isinstance(v, str):
            return v.format_map(values)
        if isinstance(v, list):
            return [expand(x) for x in v]
        if isinstance(v, dict):
            return {k: expand(x) for k, x in v.items()}
        return v

    profile = expand(recipe.get('profile', {}))
    for key in ('navigation_root', 'ai_graph_root', 'bake_ai_graph', 'generate_navigation', 'traversal_activities'):
        if key in recipe:
            profile[key] = expand(recipe[key])
    profile.setdefault('generate_navigation', 'auto')
    profile.setdefault('isolation_receipt', str(root / 'convert-materials/private/asset-isolation.json'))
    profile.update(
        schema=PROFILE,
        map_name=name,
        map_version=recipe['version'],
        source_sha256=values['sha256'],
        pinned_source_bsp=str(source),
    )
    render = 'assemble-render-native32'
    profile['source_lighting_mode'] = 'source-realtime'
    s = str(source)
    model = str(root / 'bind-models/model-bindings.json')
    materials = str(root / 'bind-materials/material-bindings.json')
    serialization = str(root / 'serialize-props/serialization.json')
    bootstrap_dir = root / ('particle-bootstrap' if recipe.get('particles') else 'bootstrap-player-spawns')
    bootstrap = str(bootstrap_dir / 'bootstrap.json')
    if recipe.get('particles'):
        profile['particle_residency_contract'] = str(bootstrap_dir / 'particle-residency-contract.json')
    attrs = ['{document}', '--attributes', '{attributes}']
    pinned = ['--source-bsp', s]
    target = ['--material-bindings', materials]
    models = ['--model-bindings', model]
    profile.update(
        scene_receipt=str(root / 'assemble-scene/assembly.json'),
        scene_bsp=str(root / 'assemble-scene/scene.bsp'),
        spawn_sidecar=str(root / 'assemble-scene/scene_spawn.ent'),
        bootstrap_receipt=bootstrap,
        model_bindings=model,
        material_bindings=materials,
        serialization_receipt=serialization,
        render_receipt=str(root / render / 'render-receipt.json'),
        collision_stage=str(root / 'apply-collision/stage.json'),
    )
    supplied = expand(recipe.get('surface_mapping'))
    scene_ir = [
        '--scene-from-ir',
        '{out}/collision.rscm',
        '--expected-source-sha256',
        '{sha256}',
        '--expected-ir-sha256',
        '@ir-sha256',
        '--surface-mapping',
        recipe['surface_mapping'] if supplied and Path(supplied).is_file() else '{out}/surface-mapping.json',
    ]
    base = '{out}/prepare-collision-base/binding-base.bsp'
    defaults = {
        'recover': [s],
        'convert-materials': [s, '--root', '{out}/troot', '--map-name', name],
        'bind-materials': [
            s,
            '--tf2-surfaces',
            '--converted-manifest',
            '{out}/convert-materials/build.json',
            '--isolation-receipt',
            '{out}/convert-materials/private/asset-isolation.json',
        ],
        'plan-models': [s],
        'bind-models': [s],
        'serialize-props': [s, *models],
        'preserve-render': [s],
        'bind-render': attrs,
        'bind-source-lighting': [*attrs, *pinned],
        'assemble-render': [*attrs, *target, *pinned],
        'assemble-render-native32': [
            *attrs,
            *target,
            *pinned,
            '--unlit-base',
            '{out}/assemble-render/world-render-analysis.bsp',
            '--source-rtl-analysis',
        ],
        'inspect-entities': ['{document}'],
        'convert-tf2-s3-entities': [
            '--minimal-bootstrap',
            '--entity-inventory',
            '{out}/inspect-entities/entities.json',
            *models,
            '--map',
            name,
        ],
        'bootstrap-player-spawns': ['--bootstrap', '{out}/convert-tf2-s3-entities/bootstrap.json', '--map', name],
        'assemble-scene': [
            str(root / render / 'world-native32-analysis.bsp'),
            '--static-props',
            '{out}/serialize-props/sprp.bin',
            '--serialization',
            serialization,
            *models,
            '--bootstrap-entities',
            str(bootstrap_dir / 'entities.ent'),
            '--render-receipt',
            profile['render_receipt'],
            *target,
            *pinned,
        ],
        'collision-ir': ['--input', s, '--ir-output', '{out}/collision.rscm'],
        'collision-brushes': [
            *scene_ir,
            '--source-surface-names-output',
            '{out}/surface-names.json',
            '--experimental-brush-components',
            '{out}/brushes.bin',
        ],
        'prepare-collision-base': [profile['scene_bsp'], '--material-names', '{out}/surface-names.json'],
        'bsp-collision': [
            *scene_ir,
            '--world-binding-base',
            base,
            '--world-binding-name-map',
            '{out}/prepare-collision-base/material-name-offsets.json',
            '--world-brush-components',
            '{out}/brushes.bin',
            '--instance-serialization',
            serialization,
            '--instance-model-bindings',
            model,
            '--canonical-sprp',
            '{out}/serialize-props/sprp.bin',
            # Prop bounds are authored from the converted models; the native EA8
            # query parity is still unmeasured, matching apply-collision's analysis mode.
            '--allow-unverified-instance-bounds',
            '--allow-partial-world-analysis',
            '--experimental-target-components',
            '{out}/components.bin',
            '--experimental-world-packet',
            '{out}/world.packet',
        ],
        'apply-collision': [base, '--packet', '{out}/world.packet', '--analysis-only', '--source-sha256', '{sha256}'],
        'convert-environment': [
            '{out}/apply-collision/world-collision-analysis.bsp',
            '--spawn-sidecar',
            profile['spawn_sidecar'],
            '--bootstrap',
            bootstrap,
            '--defer-color-correction',
            *pinned,
            '--attributes',
            '{attributes}',
            '--serialization',
            serialization,
            *models,
        ],
    }
    if 'recovery' in recipe:
        for stage in ('plan-models', 'bind-models'):
            defaults[stage].extend(['--recovery-receipt', recipe['recovery']])
    if 'models' in recipe:
        for stage in ('plan-models', 'bind-models'):
            defaults[stage].extend(['--model-resolution', '{out}/model-resolution.json'])
    if 'isolate-package' in opts:
        isolation = str(root / 'isolate-package/asset-isolation.json')
        defaults['private-model-export'] = ['@private-package', '--type', 'mdl_', '--all', '--model-format', 'native']
        defaults['bind-models'].extend(
            [
                '--isolation-receipt',
                isolation,
                '--native-export-receipt',
                '{out}/private-model-export/resource-export.json',
            ]
        )
    external = {
        'private-model-export': ('retriever', 'export'),
        'troot': ('retriever', 'export'),
        'model-export': ('retriever', 'export'),
        'porting': ('porting', 'port'),
        'bsp-collision': ('native-analysis', 'bsp-collision'),
    }
    for key in ('collision-ir', 'collision-brushes'):
        external[key] = external['bsp-collision']
    jobs = []
    entities = 'convert-tf2-s3-entities'
    if not any(a.split('=', 1)[0] == '--native-class-facts' for a in opts.get(entities, [])):
        if recipe.get('native_class_facts'):
            defaults[entities].extend(['--native-class-facts', recipe['native_class_facts']])
        elif recipe.get('target_binary'):
            facts = str(root / 'native-class-facts.json')
            args = ['native-class-facts', '--target-binary', expand(recipe['target_binary']), '--out', facts]
            if recipe.get('native_analysis'):
                args.extend(['--native-analysis', expand(recipe['native_analysis'])])
            jobs.append(('native-class-facts', 'maps', args))
            defaults[entities].extend(['--native-class-facts', facts])
    parser = universal_maps.parser()
    partition_root = None
    for stage in STAGES:
        if stage in (
            'prepare-audio',
            'assemble-audio',
            'prepare-source-test',
            'package-source-test',
            'tf2-s3-delivery',
            'assemble-entities',
        ):
            if stage in opts:
                raise ValueError('Automatic delivery stage takes no options: ' + stage)
            continue
        if stage == 'private-model-export' and stage not in defaults:
            continue
        if stage == 'recover' and not recover:
            continue
        if stage == 'preserve-render' and 'attributes' in recipe:
            continue
        if stage in ('bind-render', 'isolate-package', 'assemble-particles') and stage not in opts:
            continue
        extra = expand(opts.get(stage, []))
        if not isinstance(extra, list) or not all(isinstance(a, str) for a in extra):
            raise ValueError('Expected argument array for ' + stage)
        if any(a.split('=', 1)[0] in FORBIDDEN | OUTPUTS for a in extra):
            raise ValueError('Output and executable overrides are disabled for ' + stage)
        tool, action = external.get(stage, ('maps', stage))
        output = root / stage
        if tool == 'native-analysis':
            output = root / (stage + '.json')
            if any(
                a.split('=', 1)[0]
                in (
                    '--allow-partial-world-analysis',
                    '--ir-output',
                    '--scene-output',
                    '--source-surface-names-output',
                    '--experimental-world-packet',
                    '--experimental-brush-components',
                    '--experimental-target-components',
                )
                for a in extra
            ):
                raise ValueError('Collision producers require complete workspace-owned outputs')
        if stage in external and stage not in defaults and not extra:
            raise ValueError('Missing provider or conversion options for ' + stage)
        if stage == 'model-export':
            from tfc_container import read_source

            extra = model_export_args(extra, decoded or read_source(source), partition_root)
        if stage == 'porting' and 'models' in recipe:
            extra = model_port_args(extra, expand(recipe['models']))
            model_collision_args(extra, recipe['models'], model_surface_caches(recipe, root, prepare=False))
        args = [
            action,
            *expand(defaults.get(stage, [])),
            *extra,
            '--output' if stage == 'porting' else '--out',
            str(output),
        ]
        if stage == 'porting':
            # Keep immutable work outside the checkpoint's disposable output tree.
            args.extend(['--work-cache', str(root / '.resource-port-work-cache')])
        if tool == 'maps':
            parsed = parser.parse_args(args)
            if stage == 'recover':
                partition_root = parsed.partition_root
            if stage in ('plan-models', 'bind-models') and not parsed.model_resolution:
                raise ValueError('Provide model resolution settings before starting exports')
            if stage == 'isolate-package':
                profile.setdefault('additional_isolation_receipts', []).append(
                    dict(path=isolation, map_scope=parsed.map_name)
                )
            if stage == 'assemble-scene':
                profile['source_prop_lighting'] = profile['allow_source_prop_lighting'] = parsed.source_prop_lighting
        jobs.append((stage, tool, args))
    return jobs, profile


def execute(stage, tool, argv, root, host, *, prepare_mapping=None):
    import os
    import universal_maps

    # Native assembly writes its JSON to <output>.log itself.
    suffix = '.worker.log' if stage in ('assemble-color-correction', 'assemble-cubemaps') else '.log'
    log = root / (stage + suffix)
    with log.open('x', encoding='utf-8') as stream:
        if tool == 'native-analysis':
            from map_native_bsp_collision import main

            with contextlib.redirect_stdout(stream):
                code = main(argv[1:], prepare_mapping=prepare_mapping)
        elif tool == 'retriever':
            # Avoid passing the whole model selection through CreateProcess twice.
            from universal_resources import dispatch
            from universal_worker import run_research

            args = list(argv)
            with contextlib.redirect_stdout(stream), dispatch(tool, args):
                code = run_research(host, args, stderr=subprocess.STDOUT)
        elif tool == 'maps':
            with contextlib.redirect_stdout(stream):
                code = universal_maps.main(argv, host)
        else:
            code = subprocess.run(
                [
                    sys.executable,
                    '-B',
                    str(Path(__file__).with_name('universal_worker.py')),
                    '--host',
                    str(host),
                    tool,
                    '--stage-cache',
                    'off',
                    *argv,
                ],
                stdin=subprocess.DEVNULL,
                stdout=stream,
                env={**os.environ, 'RESOURCE_MAP_CHECKPOINT_ROOT': str(root)} if stage == tool == 'porting' else None,
                stderr=subprocess.STDOUT,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            ).returncode
    if code:
        raise RuntimeError(f'{stage} failed, see {log}')


def surface_manifest(base, role):
    candidates = [
        folder / ('surfaceproperties_manifest' + ext)
        for folder in (base, base / 'scripts', base / 'platform/scripts')
        for ext in ('.txt', '.rson')
    ]
    found = [path for path in candidates if path.is_file()]
    if len(found) > 1:
        raise ValueError(f'Specify {role}_surface_manifest to select 1 surface manifest under {base}')
    return next(iter(found), None)


def _target_manifest(recipe):
    if recipe.get('target_surface_manifest'):
        return recipe['target_surface_manifest']
    install = recipe.get('target_install') or recipe.get('target_scripts')
    if not install and recipe.get('target_binary'):
        install = Path(recipe['target_binary']).parent
    manifest = install and surface_manifest(Path(install), 'target')
    if not manifest:
        raise ValueError(
            f'Missing target surfaceproperties_manifest under {install}. '
            'Provide target_install or target_surface_manifest'
        )
    return manifest


def _source_manifest(recipe, root, host, scratch):
    named = [recipe[key] for key in ('source_install', 'source_scripts', 'source_materials') if recipe.get(key)]
    bases = [Path(p) for value in named for p in ([value] if isinstance(value, (str, Path)) else value)]
    bases.extend([root / 'troot', root / 'model-export'])
    archives = []
    supplied = []
    for value in recipe.get('models', {}).get('source_packages', []):
        path = Path(value)
        if path.suffix.lower() == '.vpk':
            supplied.append(path)
        base = path if path.is_dir() else path.parent
        bases.append(base)
        for folder in (base, *base.parents):
            if folder.name.lower() in ('paks', 'vpk'):
                bases.append(folder.parent)
                if folder.parent.name.lower() == 'r2':
                    bases.append(folder.parent.parent)
                break
    for base in dict.fromkeys(bases):
        manifest = surface_manifest(base, 'source')
        if manifest:
            return manifest
        archives.extend(p for folder in (base / 'vpk', base) for p in sorted(folder.glob('*client_frontend.bsp.pak000_dir.vpk')))

    # ReSearch exports only the surface scripts, preserving the manifest's relative paths.
    candidates = [p for p in dict.fromkeys(archives + supplied) if p.is_file()]
    errors = []
    if candidates:
        if not host:
            raise ValueError('Provide the ReSearch host or source_surface_manifest for TF|2')
        from modules.RePort.porting.research_argv import command

        # Keep the original archive precedence without merging conflicting scripts.
        if len(candidates) > 1:
            args = command(
                [host, 'list', *candidates, '--match', 'scripts/surfaceproperties_manifest', '--format', 'json'],
                scratch / 'sources.argv.json',
            )
            result = subprocess.run(
                args,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            try:
                listed = json.loads(result.stdout)
                rows = listed['assets']
                errors += [f"{row['package']}: {row['error']}" for row in listed.get('unread', [])]
            except (ValueError, KeyError):  # nothing was listed: every archive is asked for the scripts
                errors.append('Surface inventory failed: ' + result.stderr.decode(errors='replace').strip())
                rows = None
            if rows is not None:
                providers = {
                    Path(row['package']).resolve()
                    for row in rows
                    if Path(row['name']).name.lower()
                    in ('surfaceproperties_manifest.txt', 'surfaceproperties_manifest.rson')
                }
                candidates = [p for p in candidates if p.resolve() in providers]
    for index, archive in enumerate(candidates):
        export = scratch / str(index)
        result = subprocess.run(
            [str(host), 'export', str(archive), '--match', 'scripts/surfaceprop', '--out', str(export)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        manifest = surface_manifest(export, 'source') if not result.returncode else None
        if manifest:
            for error in errors:
                print('Not read, so the surfaces come from another archive: ' + error, file=sys.stderr)
            return manifest
        errors.append(f"{archive}: {result.stderr.decode(errors='replace').strip() or 'no surface manifest'}")
    raise ValueError(
        'Missing TF|2 surfaceproperties_manifest in source tree or frontend VPK. '
        'Provide source_surface_manifest or models.source_surface_cache. ' + '; '.join(errors)
    )


def _surface_cache(path, engine, find_manifest):
    from modules.RePort.porting.resource_model.surface_cache import (
        create_surface_cache,
        load_surface_cache,
        resolve_titanfall2_surface_cache,
    )

    if path.is_file():
        catalog = load_surface_cache(path, expected_engine=engine)
    else:
        catalog = create_surface_cache(find_manifest(), path, engine_profile=engine)
    if engine == 'titanfall2' and catalog['id_policy'] == 'unresolved':
        resolve_titanfall2_surface_cache(path)
    return str(path)


def model_surface_caches(recipe, root, host=None, *, prepare=True):
    """Supply portable catalogs independently of the world collision mapping."""
    return dict(
        surface_cache=model_target_surfaces(recipe, root, prepare=prepare),
        source_surface_cache=model_source_surfaces(recipe, root, host, prepare=prepare),
    )


# Format fact: RePort writes RMDL v54 for the S3 engine, so ported models always
# resolve surfaces against the S3 catalog. The world shares it only when the map
# targets that same engine.
MODEL_SURFACE_ENGINE = 'apex-s3'


def _world_engine(recipe):
    return recipe.get('target_profile', MODEL_SURFACE_ENGINE)


def model_target_surfaces(recipe, root, *, prepare=True):
    models = recipe.get('models', {})
    target = models.get('surface_cache') or recipe.get('surface_cache')
    if not target:
        manifest = (
            models.get('surface_manifest') or models.get('target_surface_manifest') or recipe.get('surface_manifest')
        )
        separate = manifest or _world_engine(recipe) != MODEL_SURFACE_ENGINE
        path = root / ('model-surface-catalog.json' if separate else 'surface-catalog.json')
        target = (
            _surface_cache(path, MODEL_SURFACE_ENGINE, lambda: manifest or _target_manifest(recipe))
            if prepare
            else str(path)
        )
    return target


def model_source_surfaces(recipe, root, host, *, prepare=True):
    models = recipe.get('models', {})
    source = models.get('source_surface_cache') or recipe.get('source_surface_cache')
    if not source:
        manifest = models.get('source_surface_manifest') or recipe.get('source_surface_manifest')
        if not prepare:
            return str(root / 'source-surface-catalog.json')
        root.mkdir(parents=True, exist_ok=True)
        with rut_scratch.TemporaryDirectory(dir=root) as scratch:
            source = _surface_cache(
                root / 'source-surface-catalog.json',
                'titanfall2',
                lambda: manifest or _source_manifest(recipe, root, host, Path(scratch)),
            )
    return source


def prepare_surfaces(recipe, root, scene, host=None):
    """Resolve physical providers from the same export tree as convert-materials."""
    from universal_map_tf2_materials import surface, contained
    from universal_maps import _save
    from map_world_collision_target import derive_surface_mapping, resolve_surface_mapping
    from modules.RePort.porting.resource_model.surface_cache import load_surface_cache
    from tfc_collision import BRUSH_POLICY

    engine = _world_engine(recipe)
    if engine == MODEL_SURFACE_ENGINE:
        catalog = model_target_surfaces(recipe, root)
    else:
        catalog = _surface_cache(root / 'surface-catalog.json', engine, lambda: _target_manifest(recipe))

    exports = recipe.get('surface_export_manifest')
    materials = None
    if not exports:
        materials = Path(recipe.get('source_materials', root / 'troot')).resolve()
        exports = root / 'surface-exports.json'
        providers = []
        for key in sorted({surface(s.material_name) for s in scene.surfaces}):
            vmt = contained(materials, 'materials/' + key + '.vmt')
            provider = vmt if vmt.is_file() else contained(materials, 'material/' + key + '_wld.json')
            if provider.is_file():
                providers.append(dict(source=str(provider)))
        _save(exports, providers)
    mapping = derive_surface_mapping(
        scene, exports, catalog, recipe.get('target_surface_flags', 0), material_root=materials, engine_profile=engine
    )
    mapping.update(BRUSH_POLICY)
    if mapping['unresolved_surfaces']:
        source = load_surface_cache(model_source_surfaces(recipe, root, host), expected_engine='titanfall2')
        target = load_surface_cache(catalog, expected_engine=engine)
        resolve_surface_mapping(scene, mapping, source, target, recipe.get('target_surface_flags', 0))
    _save(root / 'surface-mapping.json', mapping)


def _schema1_receipts(tree):
    for path in tree.rglob('conversion.json'):
        try:
            if read(path).get('schema') == 1:
                return True
        except (OSError, ValueError, AttributeError):
            return True  # Unreadable receipts are kept with their payloads.
    return False


def release_stage_scratch(root, stage, checkpoints, recipe):
    """Free a finished producer's bulk intermediates before its checkpoint manifest is taken.

    Loose DDS are recorded (hash, header) in texture-ledger.json and deleted: the packed
    RPak/StarPak is the only payload copy later stages read. Each producer drops the shared
    work cache (outside the stage outputs); porting also drops its private source copies and resolution
    exports; every JSON receipt and every tree holding native model receipts stays."""
    freed = 0
    packed = ('.rpak', '.starpak')
    if stage in ('convert-materials', 'porting'):
        from modules.RePort.porting.map_texture_comparison import release_textures

        freed += release_textures(root / stage)['bytes']
    if stage == 'convert-materials' and (root / stage / 'private/asset-isolation.json').is_file():
        # The isolated private package is the only copy later stages and delivery read.
        for path in [
            p
            for p in (root / stage).rglob('*')
            if p.is_file() and p.suffix.lower() in packed and (root / stage / 'private') not in p.parents
        ]:
            freed += path.stat().st_size
            path.unlink()
    # Exported source textures have exactly one reader each (troot: material conversion,
    # model-export: model porting). Surfaces read VMT/JSON and texture comparison reads the
    # export receipts' digests, so the DDS bytes are dropped once their consumer finished.
    for producer, consumer in (('troot', 'convert-materials'), ('model-export', 'porting')):
        if stage == consumer:
            textures = [p for p in (root / producer).rglob('*') if p.is_file() and p.suffix.lower() == '.dds']
            checkpoints.release(producer, stage_paths(root, producer, recipe), textures, [consumer])
    if stage == 'isolate-package':
        # The isolated copy supersedes the ported package; only isolation read it.
        payloads = [p for p in (root / 'porting').glob('*/output/*') if p.is_file() and p.suffix.lower() in packed]
        checkpoints.release('porting', stage_paths(root, 'porting', recipe), payloads, ['isolate-package'])

    def size(tree):
        return sum(p.stat().st_size for p in tree.rglob('*') if p.is_file())

    if stage in ('convert-materials', 'porting'):
        # The work cache only dedupes conversions inside one producer; its packed output is the
        # payload, so the cached DDS are dropped when each producer finishes.
        cache = root / '.resource-port-work-cache'
        if cache.is_dir():
            freed += size(cache)
            checkpoints.clear(cache)
    if stage == 'porting':
        for tree in [*(root / stage).glob('*/source_inputs'), *(root / stage).glob('*/source_cache')]:
            if not tree.is_dir() or _schema1_receipts(tree):
                continue
            for path in [p for p in tree.rglob('*') if p.is_file() and p.suffix.lower() != '.json']:
                freed += path.stat().st_size
                path.unlink()
    if freed:
        print(
            f'[RUT] {stage} released {freed/2**30:.2f} GiB of intermediates (receipts and packed payloads kept)',
            file=sys.stderr,
            flush=True,
        )


def keep_rebuild_inputs(package, args, recipe, profile, source_sha256=None):
    """Keep the small inputs needed to rebuild a published map beside its package.

    Workspaces are disposable; the package folder itself must list only owned mod files, so the
    recipe, match script and every authored file the recipe names are copied to <package>.rebuild.
    Game/provider containers (RPak, StarPak, VPK, Miles banks, executables) are only recorded,
    because the game installation itself provides them."""
    import shutil

    package = Path(package)
    target = package.with_name(package.name + '.rebuild')
    staging = target.with_name(target.name + '.partial')
    if staging.exists():
        shutil.rmtree(staging)
    (staging / 'files').mkdir(parents=True)
    copied, recorded = {}, {}
    containers = re.compile(r'.*[.](rpak|starpak|vpk|mbnk|mstr|exe|dll)$', re.I)

    def keep(raw):
        try:
            path = Path(raw).expanduser()
            if not path.is_absolute() or not path.exists():
                return
        except (OSError, ValueError, RuntimeError):  # RuntimeError: unresolvable ~user
            return
        path = path.resolve()
        if str(path) in copied or str(path) in recorded:
            return
        if path.is_dir() or containers.fullmatch(path.name):
            info = path.stat()
            recorded[str(path)] = dict(
                kind='directory' if path.is_dir() else 'container', bytes=info.st_size, mtime_ns=info.st_mtime_ns
            )
            return
        name = f'{len(copied):03d}_{path.name}'
        # Hash the bytes while copying them: one read, and the recorded hash is the copy's.
        hasher = hashlib.sha256()
        with path.open('rb') as src, (staging / 'files' / name).open('xb') as dst:
            for block in iter(lambda: src.read(1 << 20), b''):
                hasher.update(block)
                dst.write(block)
        copied[str(path)] = dict(copy='files/' + name, sha256=hasher.hexdigest(), bytes=path.stat().st_size)

    def visit(value):
        if isinstance(value, dict):
            for item in value.values():
                visit(item)
        elif isinstance(value, list):
            for item in value:
                visit(item)
        elif isinstance(value, str) and len(value) < 32768:
            keep(value)

    recipe_path = Path(args.recipe).expanduser().resolve()
    shutil.copyfile(recipe_path, staging / 'recipe.json')
    visit(recipe)
    for key in ('match_script',):
        if profile.get(key):
            keep(profile[key])
    source = Path(args.source).resolve()
    lumps = getattr(args, 'lump_folder', None)
    record = dict(
        schema='resource-map-rebuild-inputs-v1',
        map=profile.get('map_name'),
        command=[
            'maps',
            'convert-tf2',
            '--source',
            str(source),
            *(['--lump-folder', str(lumps)] if lumps else []),
            '--recipe',
            str(recipe_path),
            '--out',
            '<new folder>',
        ],
        recipe=dict(path=str(recipe_path), sha256=digest(recipe_path)),
        # The convert driver already hashed this exact input before conversion.
        source=dict(path=str(source), sha256=source_sha256 or digest(source), bytes=source.stat().st_size),
        files=copied,
        providers=recorded,
        note='The decoded BSP is recorded by hash; game providers by path, size and time.',
    )
    (staging / 'rebuild.json').write_text(json.dumps(record, indent=2) + '\n', encoding='utf-8')
    if target.exists():
        shutil.rmtree(target)
    staging.rename(target)
    return str(target)


def stage_paths(root, stage, recipe):
    if stage == 'native-class-facts':
        return [root / 'native-class-facts.json']
    if stage == 'collision-ir':
        return [root / 'collision-ir.json', root / 'collision.rscm']
    if stage == 'collision-brushes':
        files = ['collision-brushes.json', 'surface-names.json', 'brushes.bin']
        if not Path(recipe.get('surface_mapping') or '').is_file():
            files.append('surface-mapping.json')  # The catalog is shared with model planning.
            if not recipe.get('surface_export_manifest'):
                files.append('surface-exports.json')
        return [root / f for f in files]
    if stage == 'bsp-collision':
        return [root / f for f in ('bsp-collision.json', 'components.bin', 'world.packet')]
    outputs = [root / stage]
    if stage == 'porting' and 'models' in recipe:
        outputs.append(root / 'model-resolution.json')
    if stage == 'assemble-scene' and recipe.get('particles'):
        outputs.append(root / 'particle-bootstrap')
    return outputs


def environment_inputs(recipe, jobs, profile, argv, root, host, checkpoints):
    from tfc_container import ENTRY
    from universal_map_environment_assets import prepare as prepare_environment
    from universal_map_color_correction_assets import prepare as recover_luts, constant_global_grade
    from universal_cleanup import atomic
    from modules.RePort.porting.research_argv import command

    source = Path(profile['pinned_source_bsp'])
    bootstrap = profile['bootstrap_receipt']
    rows = read(bootstrap)['deferred_entities']
    supplied = {arg.partition('=')[0] for arg in argv}
    if profile.get('environment_asset_contract') and '--environment-assets' not in supplied:
        argv.extend(['--environment-assets', profile['environment_asset_contract']])
        supplied.add('--environment-assets')
    names = set()
    clouds = grades = False
    for row in rows:
        values = dict(row['source_properties'])
        if (
            row['classname'] == 'light_environment'
            and values.get('cloudmask')
            and '--environment-assets' not in supplied
        ):
            clouds = True
            names.add('materials/' + values['cloudmask'].replace(chr(92), '/').strip('/') + '.vtf')
        if (
            row['classname'] == 'color_correction'
            and '--color-correction-assets' not in supplied
            and not profile.get('color_correction_contract')
        ):
            grades = True
            names.add(values['filename'])
    with source.open('rb') as stream:
        stream.seek(16 + 40 * ENTRY.size)
        pak, _, samples = ENTRY.iter_unpack(stream.read(3 * ENTRY.size))
    cubes = (
        samples[1]
        and not profile.get('cubemap_stage')
        and not profile.get('cubemap_assets_contract')
        and (pak[1] or recipe.get('inventory'))
    )
    if not (clouds or grades or cubes):
        return None
    values = _route_values(recipe, source, root, profile['source_sha256'])
    if recipe.get('inventory'):
        inventory = Path(recipe['inventory'].format_map(values)).resolve(strict=True)
    else:
        # Restrict ReSearch to configured source archives and authored names.
        packages = {p.format_map(values) for p in recipe.get('models', {}).get('source_packages', [])}
        packages.update(
            p
            for stage, _, args in jobs
            if stage in ('troot', 'model-export')
            for p in args[1:]
            if p.lower().endswith('.vpk')
        )
        archives = sorted(p for p in packages if p.lower().endswith('.vpk'))
        inventory = root / 'environment-inventory.json'
        selectors = [arg for name in sorted(names) for arg in ('--name-exact', name)]
        with checkpoints.stage(
            'environment-inventory', [inventory], tool='retriever', argv=['list', *archives, *selectors]
        ) as run_stage:
            if run_stage:
                if names:
                    if not archives:
                        raise ValueError('Provide a ReSearch inventory or TF|2 source VPKs for the environment')
                    args = command(
                        [host, 'list', *archives, *selectors, '--format', 'json'],
                        root / 'environment-inventory.argv.json',
                    )
                    with inventory.open('xb') as output:
                        subprocess.run(
                            args,
                            stdin=subprocess.DEVNULL,
                            stdout=output,
                            check=True,
                            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                        )
                else:
                    # Embedded BSP cubemaps need no external providers.
                    atomic(inventory, dict(schema='resource-explorer-inventory-v1', assets=[]))
    request = dict(inventory=str(inventory), map=profile['map_name'], bootstrap=bootstrap)
    inputs = [str(inventory), digest(inventory), digest(bootstrap)]
    if clouds:
        output = root / 'environment-assets'
        with checkpoints.stage(
            'environment-assets',
            [output],
            argv=['environment-assets', *inputs],
            code=['universal_map_environment_assets.py'],
        ) as run_stage:
            if run_stage:
                prepare_environment(dict(request, out=str(output)), host)
        argv.extend(['--environment-assets', str(output / 'environment-assets.json')])
    if grades:
        output = root / 'color-correction-assets'
        # HDR grading precedes S3 tone mapping. Preserve legacy blending for
        # animated, local and multi-controller grades.
        profiles = []
        if constant_global_grade(rows):
            profiles = [
                'app/profiles/color-correction/titanfall2-legacy32-default.json',
                'app/profiles/color-correction/apex-s3-hdr33-default-mode4.json',
            ]
        with checkpoints.stage(
            'color-correction-assets',
            [output],
            argv=['color-correction-assets', *inputs, *profiles],
            code=[
                'universal_map_color_correction_assets.py',
                'universal_map_color_correction_conversion.py',
                *profiles,
            ],
        ) as run_stage:
            if run_stage:
                recover_luts(
                    bootstrap, inventory, output, host, *(rut_paths.script(name) for name in profiles)
                )
        # convert-environment runs prepare-color-correction and returns the
        # control contract for assembly after the sound and particle stages.
        argv.extend(['--color-correction-assets', str(output / 'color-correction-assets.json')])
    return request if cubes else None


def attach_cubemaps(request, profile, root, host, checkpoints):
    from universal_map_cubemaps import prepare

    if profile.get('cubemap_stage'):
        stage = read(profile['cubemap_stage'])
        profile.setdefault('cubemap_assets_contract', stage['native']['cubemap_assets'])
        return
    if request:
        output = root / 'cubemap-assets'
        with checkpoints.stage(
            'cubemap-assets',
            [output],
            argv=['cubemap-assets', digest(request['inventory'])],
            code=['universal_map_cubemaps.py'],
        ) as run_stage:
            if run_stage:
                prepare(
                    dict(
                        request,
                        source_bsp=profile['pinned_source_bsp'],
                        source_sha256=profile['source_sha256'],
                        out=str(output),
                    ),
                    host,
                )
        contract = output / 'cubemaps.json'
        if read(contract).get('source_vtf'):
            profile['cubemap_assets_contract'] = str(contract)
    if profile.get('cubemap_assets_contract'):
        output = root / 'assemble-cubemaps'
        assets = profile['cubemap_assets_contract']
        args = [
            'assemble-cubemaps',
            read(profile['sky_stage'])['native']['output'],
            '--cubemap-assets',
            assets,
            '--out',
            str(output),
        ]
        with checkpoints.stage(
            'assemble-cubemaps',
            [output],
            argv=[*args, digest(assets), digest(profile['sky_stage'])],
            clean=[output.with_suffix('.log'), output.with_suffix('.worker.log')],
        ) as run_stage:
            if run_stage:
                execute('assemble-cubemaps', 'maps', args, root, host)
        profile['cubemap_stage'] = str(output / 'stage.json')


def convert(args, host):
    from universal_maps import _save
    from universal_map_tf2_s3_delivery import run
    from types import SimpleNamespace

    source = Path(args.source).resolve(strict=True)
    original = source
    root = Path(args.out or 'preview').absolute()
    if not args.inspect and root.exists() and not getattr(args, 'resume', False):
        raise ValueError(f'Output already exists at {root}. Use --resume or delete the folder.')
    if root.is_symlink() or root.is_junction():
        raise ValueError('Use a delivery directory without redirection')
    root = root.resolve()
    recipe = read(args.recipe)
    from tfc_container import HEADER, siblings

    with source.open('rb') as stream:
        header = stream.read(HEADER.size)
    if len(header) != HEADER.size or HEADER.unpack(header)[:2] != (b'rBSP', 37):
        raise ValueError('Receipt conversion requires a decoded TF|2 BSP37')
    image = None
    source_hash = digest(source)
    if siblings(source, args.lump_folder):
        from tfc_container import consolidated, read_source
        from hashlib import sha256

        decoded = read_source(source, args.lump_folder)
        image = consolidated(decoded)
        if 'document' not in recipe:
            recipe['options'].setdefault('recover', ['--partition-root', str(source.parent)])
        source = root / 'input' / source.name
        jobs, profile = commands(recipe, source, root, sha256(image).hexdigest(), decoded=decoded)
        del decoded
    else:
        jobs, profile = commands(recipe, source, root, source_hash)
    if recipe.get('surface_mapping'):
        values = _route_values(recipe, source, root, profile['source_sha256'])
        recipe = dict(recipe, surface_mapping=recipe['surface_mapping'].format_map(values))
    if args.inspect:
        return dict(commands=jobs, profile=profile, stages=STAGES, engine_ready=False)
    if root.suffix.lower() == '.bsp' or not host:
        raise ValueError('Use the maps worker and a fresh delivery directory for receipt conversion')
    from tfc_resume import Checkpoints
    from universal_cleanup import atomic
    from universal_pipeline import recipe_fingerprint

    if root in original.parents or root in Path(args.recipe).resolve().parents:
        raise ValueError('Keep the source and recipe outside the delivery directory')
    root.mkdir(parents=True, exist_ok=getattr(args, 'resume', False))
    if any(root.iterdir()) and not (root / '.tfc').is_dir():
        # Legacy workspaces have a plan but no trustworthy completion records.
        old = read(root / 'commands.json') if (root / 'commands.json').is_file() else None
        if not (
            isinstance(old, list)
            and old
            and all(
                isinstance(job, list)
                and len(job) == 3
                and job[0] in (*STAGES, 'native-class-facts')
                and isinstance(job[2], list)
                and job[2]
                and isinstance(job[2][-1], str)
                and Path(job[2][-1]).parent == root
                for job in old
            )
        ):
            raise ValueError('Expected an empty directory or a previous conversion workspace')
    info = original.stat()
    inputs = dict(
        source=str(original),
        size=info.st_size,
        mtime_ns=info.st_mtime_ns,
        sha256=source_hash,
        effective=profile['source_sha256'],
        recipe=digest(args.recipe),
    )
    # No driver-code hash here: it made any orchestrator edit rerun every stage (~12 min).
    # Each stage is keyed by its own argv, producer code and predecessor; use --from-stage to force.
    checkpoints = Checkpoints(root, inputs, host, getattr(args, 'from_stage', None))
    if image is not None:
        checkpoints.check(source)
        source.parent.mkdir(exist_ok=True)
        if not source.is_file() or digest(source) != profile['source_sha256']:
            source.unlink(missing_ok=True)
            source.write_bytes(image)
        del image
    checkpoints.verbose = getattr(args, 'verbose', False)
    atomic(root / 'commands.json', jobs)
    port_files = None
    cube_request = None
    auto_particles = (
        recipe.get('auto_particles', getattr(args, 'auto_particles', False))
        and not recipe.get('particles')
        and 'assemble-particles' not in recipe['options']
        and not profile.get('particle_residency_contract')
    )
    for stage, tool, argv in jobs:
        if stage == 'assemble-scene' and auto_particles:
            from tfc_installed_particles import attach

            attach(recipe['source_install'], profile, jobs, root, host, checkpoints)
        if stage == 'assemble-particles':
            continue
        logs = [root / (stage + '.log')]
        suffix = {
            'isolate-package': '.isolation.log',
            'assemble-scene': '.assemble.log',
            'serialize-props': '.serialize.log',
        }.get(stage)
        if suffix:
            logs.append(root / (stage + suffix))
        code = []
        if stage == 'porting':
            code.extend(
                [
                    'modules/RePort/porting/shader_tool/converter-prototype/import_compatible_fix.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/import_float_rgdc.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/import_opaque_fix.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/prepare_rgdc_revision.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/rigid-color-validation/rigid-color-ps.hlsl',
                    'modules/RePort/porting/shader_tool/converter-prototype/source_lighting_features.py',
                ]
            )
        if stage == 'porting' and 'models' in recipe:
            collision_flags = _model_collision_flags(argv)
            settings = dict(recipe['models'])
            settings['collision_tolerance'] = float(
                collision_flags.get('--model-collision-tolerance', settings.get('collision_tolerance', 0.001))
            )
            planned = model_surface_caches(recipe, root, prepare=False)
            for prefix, field in (('--model-', 'surface_cache'), ('--model-source-', 'source_surface_cache')):
                selected = collision_flags.get(prefix + 'surface-cache')
                if selected and selected != str(planned[field]):
                    settings[field] = selected
            catalogs = model_surface_caches(dict(recipe, models=settings), root, host)
            code.extend(
                Path(value).resolve()
                for key, value in collision_flags.items()
                if key not in ('--physics', '--model-collision-tolerance')
            )
        if stage == 'convert-environment':
            cube_request = environment_inputs(recipe, jobs, profile, argv, root, host, checkpoints)
            code.extend(
                [
                    'universal_map_direct_environment.py',
                    'universal_map_color_correction.py',
                    Path(profile['collision_stage']),
                    Path(profile['bootstrap_receipt']),
                ]
            )
            for i, arg in enumerate(argv):
                flag, equals, path = arg.partition('=')
                if flag in ('--environment-assets', '--color-correction-assets'):
                    code.append(Path(path if equals else argv[i + 1]).resolve())
        if stage == 'assemble-scene':
            # Entity stages intervene, so the predecessor alone cannot identify geometry or props.
            code.extend(
                [
                    Path(profile['render_receipt']),
                    Path(profile['serialization_receipt']),
                    Path(profile['model_bindings']),
                    Path(profile['material_bindings']),
                ]
            )
            if recipe.get('particles'):
                code.append('modules/RePort/porting/source_map_particles.py')
        if stage == 'convert-materials':
            code.extend(
                [
                    'modules/RePort/porting/shader_tool/converter-prototype/material_cli.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/material_creator.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/import_compatible_wld.py',
                    'modules/RePort/porting/shader_tool/converter-prototype/import_cut_color_wld.py',
                    'modules/RePort/porting/shader_tool/conversion-contracts/wld-standalone-review/world-decal-indirect-pixel.hlsl',
                ]
            )
        paths = stage_paths(root, stage, recipe)
        if stage == 'collision-brushes':
            code.extend(['tfc_collision.py', 'map_world_collision_target.py'])
            if root / 'surface-mapping.json' not in paths:
                code.append(Path(recipe['surface_mapping']).resolve())
        with checkpoints.stage(stage, paths, tool=tool, argv=argv, clean=logs, code=code) as run_stage:
            if not run_stage:
                continue
            if stage == 'porting' and 'models' in recipe:
                providers = {}
                directory = root / 'model-export'
                for item in read(directory / 'resource-export.json')['files']:
                    route = item['path'].replace(chr(92), '/')
                    if not route.lower().endswith(('.mdl', '.rmdl')):
                        continue
                    actual = (directory / route).resolve(strict=True)
                    if not actual.is_relative_to(directory) or actual.stat().st_size != item['bytes']:
                        raise ValueError('Invalid exported model provider ' + route)
                    providers[route] = str(actual)
                settings.update(catalogs)
                settings['resolved_models'] = providers
                _save(root / 'model-resolution.json', settings)
            need_receipts = stage == 'bind-models' and '--conversion-receipt' not in argv
            if port_files is None and (need_receipts or '@ported-package' in argv):
                port_files = [
                    path
                    for path in (root / 'porting').rglob('*')
                    if path.suffix.lower() == '.rpak' or path.name.lower() == 'conversion.json'
                ]
            if '@ported-package' in argv:
                packages = [path for path in port_files if path.suffix.lower() == '.rpak']
                if len(packages) != 1:
                    raise ValueError('Specify the model package when porting produces multiple RPaks')
                argv[argv.index('@ported-package')] = str(packages[0])
            if stage == 'private-model-export':
                isolated = root / 'isolate-package'
                receipt = read(isolated / 'asset-isolation.json')
                packages = [row['path'] for row in receipt['files'] if row['path'].lower().endswith('.rpak')]
                if len(packages) != 1 or Path(packages[0]).name != packages[0]:
                    raise ValueError('Expected 1 isolated model RPak')
                argv[argv.index('@private-package')] = str(isolated / packages[0])
            if '@ir-sha256' in argv:
                ir = read(root / 'collision-ir.json')
                if ir['source_sha256'] != profile['source_sha256']:
                    raise ValueError('Collision source differs from render BSP37')
                argv[argv.index('@ir-sha256')] = ir['neutral_ir']['sha256']
            if stage == 'assemble-scene' and recipe.get('particles'):
                from modules.RePort.porting.source_map_particles import emit_bootstrap

                fx = recipe['particles']
                emit_bootstrap(
                    root / 'bootstrap-player-spawns/bootstrap.json',
                    fx['bundle'],
                    fx['readiness'],
                    root / 'particle-bootstrap',
                )
            if need_receipts:
                # Material jobs also write conversion.json (shader policy receipts); only native
                # model converter receipts (schema 1) feed model binding.
                receipts = [
                    p
                    for p in sorted(path for path in port_files if path.name.lower() == 'conversion.json')
                    if read(p).get('schema') == 1
                ]
                if not receipts:
                    raise ValueError('No conversion receipts from model porting')
                for receipt in receipts:
                    argv.extend(['--conversion-receipt', str(receipt)])
            if stage == 'collision-brushes' and root / 'surface-mapping.json' in paths:
                execute(
                    stage,
                    tool,
                    argv,
                    root,
                    host,
                    prepare_mapping=lambda scene: prepare_surfaces(recipe, root, scene, host),
                )
            else:
                execute(stage, tool, argv, root, host)
            if stage == 'convert-environment':
                env = read(root / stage / 'conversion.json')
                if not isinstance(env.get('profile_fields'), dict) or env.get('partial'):
                    raise ValueError('Incomplete environment conversion')
            if stage == 'convert-materials' and not (root / stage / 'private/asset-isolation.json').is_file():
                raise ValueError('Material conversion did not produce the required isolation receipt')
            if stage in ('troot', 'model-export', 'private-model-export'):
                receipt = read(root / stage / 'resource-export.json')
                if not receipt.get('passed') or receipt.get('skippedAssetCount') != 0:
                    raise ValueError('Incomplete provider export at ' + str(root / stage))
            if stage in ('bind-materials', 'bind-models', 'plan-models'):
                receipt = read(root / stage / 'stage.json')
                if any(
                    receipt.get(k) for k in ('blocked_materials', 'blocked_models', 'unresolved_model_requirements')
                ):
                    raise ValueError('Incomplete asset coverage at ' + str(root / stage))
            release_stage_scratch(root, stage, checkpoints, recipe)
    env = read(root / 'convert-environment/conversion.json')
    profile.update(env['profile_fields'])
    attach_cubemaps(cube_request, profile, root, host, checkpoints)
    # The assembled scene is authoritative for source static-prop probe lighting; the native
    # packager requires the profile to declare it whenever the scene carries those probes.
    scene = root / 'assemble-scene/assembly.json'
    if scene.is_file() and read(scene).get('probe_lighting_profile') == 'source-static-prop-probes-v1':
        profile['source_prop_lighting'] = profile['allow_source_prop_lighting'] = True
    atomic(root / 'source-profile.json', profile)

    # Delivery already owns audio restoration, prepare-source-test and
    # package-source-test. Use its pre-publication hook to extend that chain.
    def finish(profile):
        for stage, tool, argv in jobs:
            if stage == 'assemble-particles':
                with checkpoints.stage(stage, [root / stage], argv=argv, clean=[root / (stage + '.log')]) as run_stage:
                    if run_stage:
                        execute(stage, tool, argv, root, host)
                profile['particles_stage'] = str(root / stage / 'stage.json')
        if profile.get('color_correction_contract'):
            previous = next(
                profile[k] for k in ('particles_stage', 'audio_stage', 'cubemap_stage', 'sky_stage') if profile.get(k)
            )
            output = root / 'assemble-color-correction'
            with checkpoints.stage(
                'assemble-color-correction',
                [output],
                argv=['assemble-color-correction', digest(previous), digest(profile['color_correction_contract'])],
                clean=[output.with_suffix('.log'), output.with_suffix('.worker.log')],
            ) as run_stage:
                if run_stage:
                    execute(
                        'assemble-color-correction',
                        'maps',
                        [
                            'assemble-color-correction',
                            read(previous)['native']['output'],
                            '--input-stage',
                            previous,
                            '--color-correction',
                            profile['color_correction_contract'],
                            '--out',
                            str(output),
                        ],
                        root,
                        host,
                    )
            profile['color_correction_stage'] = str(output / 'stage.json')
        # Include every selected hull and graph in the delivery resume key.
        if profile.get('navigation_root'):
            from universal_map_source_package import navigation_inputs

            navigation, _ = navigation_inputs(profile)
            profile['navigation_sha256'] = {route: sha for _, route, sha, _ in navigation}
        from tfc_entities import assemble

        with checkpoints.stage(
            'assemble-entities', [root / 'assemble-entities'], code=['tfc_entities.py', 'tfc_inline_brushes.py']
        ) as run_stage:
            if run_stage:
                assemble(root, profile)
                if auto_particles and profile.get('particle_residency_contract'):
                    from tfc_installed_particles import verify_emission

                    verify_emission(profile, root)
            profile['entity_stage'] = str(root / 'assemble-entities/stage.json')

    result = run(
        SimpleNamespace(
            profile=root / 'source-profile.json',
            out=root / 'delivery',
            banks=recipe.get('banks'),
            install_dir=None,
            audio_only=False,
        ),
        before_prepare=finish,
        checkpoints=checkpoints,
    )
    if result.get('package'):
        result['rebuild_inputs'] = keep_rebuild_inputs(result['package'], args, recipe, profile, source_hash)
    with checkpoints.stage(
        'tf2-s3-delivery', [root / 'conversion.json'], complete=lambda: not result['partial']
    ) as run_stage:
        if not run_stage:
            return read(root / 'conversion.json')
        coverage = read(root / 'assemble-entities/coverage.json')
        from tfc_pipeline import REQUIRED
        from tfc_container import ENTRY, HEADER, START
        from universal_mod_rpak_only import mod_file

        package, level = Path(result['package']), 'maps/' + profile['map_name']
        bsp = mod_file(package, level + '.bsp')
        if bsp is None:
            raise ValueError('The published mod has no ' + level + '.bsp')
        header = bsp[:START]
        if len(header) != START or HEADER.unpack_from(header)[:2] != (b'rBSP', 47):
            raise ValueError('Published BSP is not an S3 rBSP version 47 file')
        size = len(bsp)
        present = {
            i
            for i, (off, n, _, four) in enumerate(ENTRY.iter_unpack(header[16:]))
            if n and off >= START and off + n <= size and not four
        }
        missing = sorted(REQUIRED - present)
        if not present.intersection({71, 73}):
            missing.append('71 or 73')
        prepared = read(root / 'delivery/prepared.json')['prepared']
        omitted = prepared.get('omitted_ai_markers', {})
        result.update(
            ai_graph=prepared.get('ai_graph', False),
            omitted_ai_markers=omitted,
            navigation=prepared.get('navigation', {}),
        )
        for row in read(root / 'assemble-entities/stage.json')['native']['sidecars']:
            companion = level + row['suffix']
            data = mod_file(package, companion)
            if data is None:
                raise ValueError('The published mod has no ' + companion)
            published = hashlib.sha256(data).hexdigest()
            if published != row['sha256']:
                # Accepted only when the packaged copy is the assembly minus AI markers (no AI graph packaged).
                if result['ai_graph'] or companion.removeprefix('maps/') not in omitted:
                    raise ValueError('Published partition differs from entity assembly: ' + companion)
                from universal_map_source_package import without_ai_markers

                original = Path(row['path']).read_bytes() if row.get('path') else b''
                if (
                    not original
                    or hashlib.sha256(original).hexdigest() != row['sha256']
                    or hashlib.sha256(without_ai_markers(original)).hexdigest() != published
                ):
                    raise ValueError('Published partition differs from entity assembly: ' + companion)
        bindings = read(profile['model_bindings'])
        visual_only = sorted(
            {row['model'] for row in bindings['required_models'] if (row.get('binding') or {}).get('physics_omitted')}
        )
        failed_textures = (result.get('texture_comparison') or {}).get('summary', {}).get('failed', 0)
        # Placeholder materials stand in for unresolved model materials: report them, never ship silently.
        fallbacks = [
            row
            for report in sorted((root / 'porting').glob('*/report.json'))
            for row in read(report).get('material_fallbacks', [])
        ]
        if fallbacks:
            print(
                f'[RUT] Placeholder model materials: {len(fallbacks)}. See conversion.json model_material_fallbacks.',
                file=sys.stderr,
                flush=True,
            )
        if visual_only or failed_textures:
            print(
                f'[RUT] Omitted model physics: {len(visual_only)}. Failed texture comparisons: {failed_textures}.',
                file=sys.stderr,
                flush=True,
            )
        result.update(
            model_material_fallbacks=fallbacks,
            omitted_model_physics=visual_only,
            output=str(bsp),
            missing_target=missing,
            coverage=str(root / 'assemble-entities/coverage.json'),
            partial=bool(
                fallbacks
                or visual_only
                or failed_textures
                or missing
                or omitted
                or result['navigation'].get('error')
                or not profile.get('match_script')
                or coverage['pending']
                or result['deferred']
                or result['unresolved_events']
                or env['deferred_source_water_cells']
                or env['unresolved_cloud_masks']
            ),
        )
        _save(root / 'conversion.json', result)
    return result
