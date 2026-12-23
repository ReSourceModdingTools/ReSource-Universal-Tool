"""Compose existing native TF|2 scene extensions in source-package order.

Water binding JSON (resource-source-environment-water-v1) contains source_sha256
and records. Each record supplies source_index (BSP37 cell +6), texture_data_index
and material (exact BSP47 texture row and name), surface_height (exact float32)
and opaque_word (unsigned 32-bit). This is a worker contract, not a TF2 row ABI.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import hashlib
import json
import math

import universal_pipeline as workflow


def _fog_properties(properties):
    # S3 registers both controls using mixed case.
    names = {'forceontosky': 'forceOntoSky', 'minfadetime': 'minFadeTime'}
    return [[names.get(k.casefold(), k), v] for k, v in properties]


def register(sub):
    parser = sub.add_parser(
        'convert-environment', help='Route TF|2 environment, sky and grading on a collision-ready S3 world'
    )
    parser.add_argument('input')
    for flag in ('spawn-sidecar', 'bootstrap', 'source-bsp', 'attributes', 'serialization', 'model-bindings', 'out'):
        parser.add_argument('--' + flag, required=True)
    parser.add_argument('--environment-assets')
    parser.add_argument('--water-bindings', help=__doc__)
    parser.add_argument(
        '--defer-color-correction',
        action='store_true',
        help='Prepare LUT controls for assembly after audio and particles',
    )
    parser.add_argument(
        '--color-correction-assets', help='Genuine LUT asset receipt for authored color_correction entities'
    )
    parser.add_argument('--halfspace-error-budget', type=float)


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def convert(args, native, call, save, schema):
    from universal_map_color_correction import prepare

    def file(value):
        path = workflow.path(value)
        if not path.is_file():
            raise ValueError('Missing environment input ' + str(path))
        return path

    world, spawn, bootstrap, source, attrs, serialization, models = map(
        file,
        (
            args.input,
            args.spawn_sidecar,
            args.bootstrap,
            args.source_bsp,
            args.attributes,
            args.serialization,
            args.model_bindings,
        ),
    )
    root = workflow.path(args.out)
    if root.exists() or not root.parent.is_dir():
        raise ValueError('Environment conversion needs a fresh output directory')
    if source.stat().st_size > 256 * 1024**2 or world.stat().st_size > 512 * 1024**2:
        raise ValueError('Environment BSP exceeds native input budget')
    original_bootstrap = bootstrap
    inventory = workflow.read(bootstrap)
    sha = digest(source)
    if (
        inventory.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or inventory.get('source_sha256') != sha
        or inventory.get('environment_preserved')
    ):
        raise ValueError('Use the minimal bootstrap for this BSP with environment entities deferred')
    rows = inventory['deferred_entities']
    grading = [row for row in rows if row['classname'] == 'color_correction']
    env_options, sky_options = [], []
    budget = args.halfspace_error_budget
    if budget is not None:
        if not math.isfinite(budget) or budget < 0:
            raise ValueError('Invalid environment halfspace budget')
        env_options.extend(['--halfspace-error-budget', str(budget)])
    profile = {}
    if args.environment_assets:
        assets = file(args.environment_assets)
        env_options.extend(['--environment-assets', assets])
        profile['environment_asset_contract'] = str(assets)
    if args.water_bindings:
        sky_options.extend(['--water-bindings', file(args.water_bindings)])
    lut = file(args.color_correction_assets) if args.color_correction_assets else None
    if lut and not grading:
        raise ValueError('No deferred color_correction controls for the supplied LUT assets')

    root.mkdir()
    # Native assembly consumes source_properties and the server census flag.
    # Adapt its input only. Keep the scene's pinned bootstrap intact.
    level = set()
    adapted = False
    for row in rows:
        if row['classname'] in ('env_fog_controller', 'color_correction'):
            # Both point controllers are native even with a server-only census.
            row['native_factory_registered'] = True
            adapted = True
        if row['classname'] == 'env_fog_controller':
            fog = _fog_properties(row['source_properties'])
            # S3 otherwise adds its default volumetric sun pass to legacy fog.
            if not any(k.casefold().startswith('vl_') for k, _ in fog):
                fog.append(['vl_intensity', '0'])
            row['source_properties'] = fog
        elif row['classname'] == 'sky_camera' and any(
            k.casefold() == 'targetname' and v.casefold() == 'skybox_cam_level' for k, v in row['source_properties']
        ):
            level.add(row['entity'])
    if level or adapted:
        # S3 selects the last emitted camera. Preserve source order otherwise.
        rows.sort(key=lambda row: row['entity'] in level)
        bootstrap = root / 'environment-bootstrap.json'
        # Keep the native sky reader's bounded input compact.
        with bootstrap.open('x', encoding='utf-8') as stream:
            json.dump(inventory, stream, separators=(',', ':'), ensure_ascii=False)
    controls = prepare(bootstrap, lut, root / 'controls', original_bootstrap=original_bootstrap) if lut else None

    def stage(name, bsp, inputs, options, previous=None):
        destination = root / name
        report = call(
            native,
            ['map-source-' + ('sky-routing' if name == 'sky' else name), bsp, *inputs, destination, *options],
            root / (name + '.log'),
        )
        if report['source_sha256'] != sha or report['input_sha256'] != digest(bsp):
            raise ValueError('Environment stage input changed during ' + name)
        for item in [dict(path=report['output'], sha256=report['sha256']), *report['sidecars']]:
            if digest(file(item['path'])) != item['sha256']:
                raise ValueError('Environment stage output differs from receipt during ' + name)
        receipt = dict(
            schema=schema,
            stage='assemble-' + name,
            engine_ready=False,
            source_sha256=sha,
            input=str(bsp),
            input_sha256=report['input_sha256'],
            native=report,
        )
        if previous:
            receipt.update(input_stage=str(previous), input_stage_sha256=digest(previous))
        path = destination / 'stage.json'
        save(path, receipt)
        profile[name.replace('-', '_') + '_stage'] = str(path)
        return report, path

    env, prior = stage('environment', world, [spawn, bootstrap, source], env_options)
    spawns = [item['path'] for item in env['sidecars'] if item['suffix'] == '_spawn.ent']
    if len(spawns) != 1:
        raise ValueError('Environment assembly needs 1 generated spawn partition for sky routing')
    sky, terminal = stage(
        'sky',
        file(env['output']),
        [file(spawns[0]), bootstrap, source, attrs, serialization, models],
        sky_options,
        prior,
    )
    final = sky
    if controls:
        control = file(controls['output'])
        profile['color_correction_contract'] = str(control)
    if controls and not getattr(args, 'defer_color_correction', False):
        final, terminal = stage(
            'color-correction', file(sky['output']), [control], ['--input-stage', terminal], terminal
        )

    # Environment assembly deliberately leaves cameras to sky routing.
    cameras = {item['source_entity'] for item in sky['cameras']}
    pending = [item for item in env['deferred_environment_entities'] if item['source_entity'] not in cameras]
    pending.extend(item for item in sky['cameras'] if not item['emitted'])
    pending.extend(
        controls['deferred_entities']
        if controls
        else [dict(entity=row['entity'], reason='No LUT assets supplied') for row in grading]
    )
    skipped = {item['source_entity'] for item in env['deferred_environment_entities']}
    fog = [
        row['entity']
        for row in rows
        if row['classname'] in ('env_fog_controller', 'fog_controller') and row['entity'] not in skipped
    ]
    result = dict(
        schema='resource-map-direct-environment-v1',
        source_sha256=sha,
        profile_fields=profile,
        terminal_stage=str(terminal),
        output=final['output'],
        sha256=final['sha256'],
        sidecars=final['sidecars'],
        deferred_entities=pending,
        unresolved_cloud_masks=env['cloudmask_references'],
        volume_count=env['volume_count'],
        fog_controller_source_ids=fog,
        render_references=sky['render_references'],
        prop_references=sky['prop_references'],
        cameras=sky['cameras'],
        mapped_source_water_cells=sky['mapped_source_water_cells'],
        deferred_source_water_cells=sky['deferred_source_water_cells'],
        color_correction_entities=final.get('color_correction_entities', 0),
        shadow_environment_streams_converted=env['shadow_environment_streams_converted'],
        engine_ready=False,
    )
    save(root / 'conversion.json', result)
    return result
