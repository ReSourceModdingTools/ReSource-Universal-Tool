"""Noninteractive interface for every asset-porting stage; no GUI imports."""

from __future__ import annotations

import argparse
import json
import math
import re
from pathlib import Path
import signal
import sys
import threading
import time
import traceback
import uuid

import rut_job_log
import porting_core as core
import port_packages as packages

PACKER = Path(__file__).resolve().parents[2] / 'RePackage/repackage/bin/RePackage.exe'  # used unless another one is chosen
DEPENDENCIES = {
    'repak': 'RePackage: RPAK packing',
    'rsx': 'ReSource ReSearch: exact package asset export and final RPAK validation',
}
RUNTIME_PROXY_CONTRACTS = (
    'sknp-optic-charge-v1',
    'sknp-charge-v1',
    'beacon-heat-phase-v1',
    'rgdp-sonar-tint-v1',
    'sknp-lstar-heat-v1',
    'rgdu-projected-impact-v1',
    'sknp-damage-arrow-v1',
    'sknp-camera-monitor-v1',
)


def read_json(path):
    path = Path(path).resolve(strict=True)
    data = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict):
        raise ValueError('JSON control file must contain an object.')
    return data


def dependency_flags(parser):
    parser.add_argument('--deps', metavar='FILE.json', help='Dependency paths JSON object; individual flags override it')
    for key, description in DEPENDENCIES.items():
        parser.add_argument(*(['--repackage', '--repak'] if key == 'repak' else ['--' + key]), dest=key, metavar='FILE.exe', help=argparse.SUPPRESS if key == 'rsx' else description)


def common(parser, target=True, dependencies=True):
    if target:
        from resource_model.concurrency import parse_workers

        parser.add_argument(
            '--model-workers',
            type=parse_workers,
            default=None,
            metavar='auto|N',
            help='Original native model/sequence workers; auto respects CPU and memory limits',
        )
        parser.add_argument(
            '--model-executor',
            choices=('process', 'thread', 'serial'),
            default=None,
            help='Original native conversion executor (default: process)',
        )
        parser.add_argument(
            '--model-collision-map',
            metavar='FILE.json',
            help='Explicit Source53 convex target surface/query mapping and position tolerance for selected model '
                'conversion',
        )
        parser.add_argument(
            '--model-surface-manifest',
            metavar='FILE.txt',
            help='Target scripts/surfaceproperties_manifest.txt for automatic Source53 convex surface IDs',
        )
        parser.add_argument(
            '--model-surface-cache',
            metavar='FILE.json',
            help='Portable Apex Season 3 surface cache instead of original game catalogs',
        )
        parser.add_argument(
            '--model-source-surface-manifest',
            metavar='FILE.txt',
            help='Source surface manifest for nonzero per-triangle surface IDs',
        )
        parser.add_argument(
            '--model-source-surface-cache',
            metavar='FILE.json',
            help='Portable TF2 surface cache for name-based source ID mapping',
        )
        parser.add_argument(
            '--model-collision-tolerance',
            type=float,
            default=None,
            help='Maximum convex vertex displacement with --model-surface-manifest (source units)',
        )
        parser.add_argument('--target', choices=list(core.TARGETS), help='Target profile (default: apex-s3)')
        parser.add_argument(
            '--source-package',
            action='append',
            metavar='FILE.rpak|FILE.vpk',
            help='Source RPAK or VPK containing original material/texture dependencies; repeat for multiple packages',
        )
        parser.add_argument(
            '--target-package',
            action='append',
            metavar='FILE.rpak',
            help='Target S3 RPAK containing verified compatible material/shader templates; repeat as needed',
        )
        parser.add_argument(
            '--physics',
            choices=('omit', 'preserve', 'map'),
            help='TF|2 model collision: omit leaves collision out and keeps ragdolls (default), preserve requires verified data, '
                'map reports unsupported hulls and keeps their visual models',
        )
        parser.add_argument(
            '--material-policy',
            choices=('compatible', 'strict'),
            help='compatible permits recognized, reported target-material approximations (default); strict rejects '
                'them',
        )
        parser.add_argument(
            '--keep-material-names',
            action='store_true',
            help='Materials that are asked for keep their route as name, without the digest of their source: for callers that gave '
                'them a name of their own',
        )
        parser.add_argument(
            '--source-materials-only',
            action='store_true',
            help='Require conversion of original material assets; never replace unsupported profiles with same-name '
                'target-game materials',
        )
        parser.add_argument(
            '--vmt-draw-family',
            choices=('rgdp', 'rgdc', 'rgdu', 'wldu', 'sknp'),
            help='Select the target rendering layout for a loose VMT',
        )
        parser.add_argument(
            '--particle-types',
            metavar='FILE.json',
            help='File with {"material route": ["ptcu", "ptcs"]}: the forms in which particle effects draw each VMT',
        )
        parser.add_argument(
            '--runtime-proxy-contract',
            choices=RUNTIME_PROXY_CONTRACTS,
            help='Compile a named runtime input contract requiring a separate binder.',
        )
    if target:
        parser.add_argument(
            '--deduplicate',
            action=argparse.BooleanOptionalAction,
            default=None,
            help='Plan shared dependency exports and eligible duplicate conversions before execution (default); '
                '--no-deduplicate retains distinct conversion jobs and texture identities',
        )
        parser.add_argument(
            '--skip-texture-comparison',
            action='store_true',
            help='Explicitly skip automatic source/target texture comparison for this porting job',
        )
    if dependencies:
        dependency_flags(parser)
    parser.add_argument(
        '--json', action='store_true', help='Write one machine-readable JSON result to stdout; diagnostics go to stderr'
    )
    parser.add_argument('--verbose', action='store_true', help='Show detailed command and tool logs on stderr')


def parser():
    result = argparse.ArgumentParser(description='ReSource Asset Porting Tool — experimental, noninteractive CLI')
    commands = result.add_subparsers(dest='command', required=True)
    command = commands.add_parser(
        'weapon', help='Port a weapon config, original UI/mod bindings and shared runtime with converted assets'
    )
    command.add_argument('--request', metavar='FILE.json', required=True, help='resource-weapon-port-v1 source/config/runtime request')
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Fresh installable weapon package directory')
    command.add_argument('--verbose', action='store_true', help='Show detailed progress')
    command.add_argument('--json', action='store_true', help='Print the result as JSON')
    command = commands.add_parser(
        'privatize', help='Assign private GUIDs to a complete normalized S3 package graph without reconversion'
    )
    command.add_argument(
        '--package',
        required=True,
        action='append',
        metavar='FILE.rpak',
        help='One physical owner per asset; repeat for the complete dependency graph',
    )
    command.add_argument(
        '--manifest',
        action='append',
        default=[],
        metavar='FILE.json',
        help='Optional original build manifest for readable typed routes',
    )
    command.add_argument('--namespace', required=True, help='Private slash-separated asset namespace')
    command.add_argument(
        '--route-overrides',
        metavar='FILE.json',
        help='Explicit old GUID to typed private route mapping for runtime name families',
    )
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Destination distinct from source packages')
    common(command, target=False, dependencies=False)
    command = commands.add_parser(
        'compare-textures', help='Batch native source/target decoded RGBA, alpha and metadata comparison'
    )
    command.add_argument('--request', metavar='FILE.json', required=True, help='Mapped providers or source export/isolation receipt JSON')
    command.add_argument('--output', metavar='FOLDER', required=True, help='Fresh comparison output directory')
    command.add_argument('--cache', metavar='FOLDER', required=True, help='Reusable content/version keyed decoded comparison cache')
    common(command, target=False)
    for name in ('inspect', 'plan'):
        command = commands.add_parser(name, help='Detect asset types and versions without converting any files')
        command.add_argument(
            'inputs', nargs='*', metavar='PATH', help='Loose files or folders (folders are inspected recursively)'
        )
        command.add_argument(
            '--request',
            metavar='FILE.json',
            help='ReSource ReSearch selection descriptor; package export waits until porting',
        )
        if name == 'plan':
            command.add_argument(
                '--save', metavar='NEW_FILE.json', help='Save a reusable plan; actions are re-detected when it is run'
            )
        common(command)
    command = commands.add_parser('port', help='Convert and validate selected inputs, optionally packing an RPAK')
    command.add_argument(
        '--events',
        action='store_true',
        help='Write progress, stage and finished asset lines as JSON to stderr while the job runs',
    )
    command.add_argument('inputs', nargs='*', metavar='PATH')
    group = command.add_mutually_exclusive_group()
    group.add_argument('--request', metavar='FILE.json', help='ReSource ReSearch selection descriptor')
    group.add_argument('--plan', metavar='FILE.json', help='Saved plan; source files are inspected again before running')
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Parent output folder; each run uses a new subfolder')
    command.add_argument('--name', default='ported_assets', help='Package/run name')
    command.add_argument(
        '--pack', action='store_true', help='Pack an RPAK and validate it with bundled ReSource ReSearch'
    )
    command.add_argument(
        '--merged-later',
        action='store_true',
        help='The output goes into a merge, which checks all packing inputs and joins identical textures. Skip both here',
    )
    command.add_argument('--check-inputs', action='store_true', help='Check the packing inputs here too when --merged-later is given')
    command.add_argument('--work-cache', metavar='FOLDER', help='Persistent port work directory outside disposable stage outputs')
    command.add_argument(
        '--map-material-fallback',
        action='store_true',
        help='Use Basic model defaults for direct map materials absent from source packages',
    )
    command.add_argument(
        '--camo-list',
        metavar='FILE',
        help='Ordered list of the source camo patterns; found in the source packages when omitted',
    )
    command.add_argument(
        '--reuse-animation-project',
        action='append',
        default=[],
        metavar='FILE.json',
        help='Reuse matching original-converter animation libraries after source, profile and output receipt '
            'verification; repeatable',
    )
    command.add_argument(
        '--allow-external',
        action='store_true',
        help='Rejected for porting: locate missing dependency files or remove their affected jobs before conversion',
    )
    common(command)
    command.add_argument(
        '--sounds',
        action=argparse.BooleanOptionalAction,
        default=True,
        help='Export sounds that ported animations use and the target game lacks (default)',
    )
    command = commands.add_parser(
        'sounds', help='Find or export the sounds that existing RPAKs and script folders use and Season 3 lacks'
    )
    command.add_argument('inputs', nargs='+', metavar='PATH', help='RPAK files, or mod folders with their packages')
    command.add_argument('--name', required=True, help='Name of the audio bank')
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Fresh folder for the installable audio mod. Input files that must say a new sound name are copied to OUTPUT_renamed')
    command.add_argument('--game', metavar='FOLDER', help='Season 3 install; found from the inputs when omitted')
    command.add_argument('--source-game', metavar='FOLDER', help='Source game install; detected when omitted')
    command.add_argument('--report-only', action='store_true', help='List missing sounds without exporting them')
    command.add_argument('--verbose', action='store_true', help='Show detailed progress')
    command.add_argument('--json', action='store_true', help='Print the result as JSON')
    command = commands.add_parser(
        'recolor', help='Make an extra skin for Source models from the colors of other materials, as a rules file says'
    )
    command.add_argument('rules', metavar='FILE.json', help='Rules file (texture-recolor-v1)')
    command.add_argument('--source', metavar='FOLDER', required=True, help='Folder that holds the models and materials folders; only read')
    command.add_argument('--variant', action='append', help='Look to make; repeat for more, leave out for all in the rules')
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Folder for the new textures, materials and skin.json')
    command.add_argument('--json', action='store_true', help='Print the result as JSON')
    command = commands.add_parser('validate', help='Validate target-native loose files, a build manifest, or an RPAK')
    command.add_argument('inputs', nargs='*', metavar='PATH')
    group = command.add_mutually_exclusive_group()
    group.add_argument('--rpak', metavar='FILE.rpak', help='Validate a created RPAK using ReSource ReSearch')
    group.add_argument('--manifest', metavar='FILE.json', help='Validate an output build manifest and required companions')
    command.add_argument('--report-dir', metavar='FOLDER', help='Fresh RPAK validation report directory')
    common(command)
    command = commands.add_parser(
        'pack', help='Pack and validate an existing output manifest without reconverting assets'
    )
    command.add_argument('--manifest', required=True, metavar='FILE.json', help='Validated RePackage build manifest')
    command.add_argument('-o', '--output', metavar='FOLDER', help='Fresh package destination; defaults to the manifest outputDir')
    command.add_argument(
        '--report-dir', metavar='FOLDER', help='Fresh directory for normalized build map, logs and ReSource ReSearch validation'
    )
    command.add_argument(
        '--allow-external',
        action='store_true',
        help='Allow unresolved external RPAK dependencies only when matching target packages will supply them',
    )
    common(command, target=False)
    command = commands.add_parser(
        'merge', help='Merge converted S3 build manifests, deduplicate, optionally pack and validate one RPAK'
    )
    command.add_argument(
        'manifests',
        nargs='+',
        metavar='FILE.json',
        help='Existing source-inclusive S3 RePackage build maps; original sources remain unchanged',
    )
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Fresh nonexistent merged-project directory')
    command.add_argument('--name', default='merged_assets', help='Name of the combined package')
    command.add_argument(
        '--link',
        action='store_true',
        help='Share the files with the source projects instead of copying them, for projects nobody edits by hand',
    )
    command.add_argument(
        '--pack', action='store_true', help='Pack the merged manifest and validate with bundled ReSource ReSearch'
    )
    command.add_argument(
        '--deduplicate',
        action=argparse.BooleanOptionalAction,
        default=True,
        help='Plan shared dependency exports and eligible duplicate conversions before execution (default); '
            '--no-deduplicate retains distinct conversion jobs and texture identities',
    )
    command.add_argument(
        '--allow-external',
        action='store_true',
        help='Allow unresolved references only when matching target packages supply them',
    )
    common(command, target=False)
    command = commands.add_parser(
        'extract', help='Export selected ReSource ReSearch package assets without converting them'
    )
    command.add_argument(
        '--request', required=True, metavar='FILE.json', help='ReSource ReSearch package selection descriptor'
    )
    command.add_argument('-o', '--output', metavar='FOLDER', required=True, help='Fresh extraction directory')
    common(command)
    command = commands.add_parser('dependencies', help='List external tools and their configured paths')
    common(command, target=False)
    command = commands.add_parser('capabilities', help='List supported targets, formats, and automation commands')
    common(command, target=False, dependencies=False)
    return result


def dependencies(args):
    values = {key: '' for key in DEPENDENCIES}
    values['repak'] = str(PACKER) if PACKER.is_file() else ''
    if getattr(args, 'deps', None):
        data = read_json(args.deps)
        data = data.get('dependencies', data)
        if not isinstance(data, dict):
            raise ValueError('Dependencies JSON must be an object.')
        for key in values:
            value = data.get(key, '')
            if not isinstance(value, str):
                raise ValueError('Dependency path must be text: ' + key)
            values[key] = value
    for key in values:
        value = getattr(args, key, None)
        if value is not None:
            values[key] = value
        if values[key]:
            values[key] = str(Path(values[key]).expanduser().resolve())
    return values


def need_packing_tools(deps):
    """Error that names every program lacking to pack and check an RPAK, and where it was looked for."""
    lacking = [f'{name} ({deps[key] or "no path set"})' for key, name in (('repak', 'RePackage'), ('rsx', 'ReSearch')) if not deps[key] or not Path(deps[key]).is_file()]
    if lacking:
        raise ValueError('Locate ' + ' and '.join(lacking) + ' before packing and validation.')


def inputs_and_target(args):
    target = getattr(args, 'target', None)
    inputs = list(getattr(args, 'inputs', []))
    request = getattr(args, 'request', None)
    plan_file = getattr(args, 'plan', None)
    if plan_file:
        if inputs:
            raise ValueError('Choose either input paths or --plan, not both.')
        plan = read_json(plan_file)
        if plan.get('schema') != 'resource-port-plan-v1':
            raise ValueError('Unsupported port plan schema.')
        inputs = plan.get('inputs', [])
        request = plan.get('request')
        target = target or plan.get('target')
        # A plan is data, never an executable recipe. Saved actions, rows and
        # dependency executable paths are intentionally ignored during replay.
    target = target or 'apex-s3'
    if target not in core.TARGETS:
        raise ValueError('Unsupported target profile: ' + str(target))
    if not isinstance(inputs, list) or not all(isinstance(p, str) for p in inputs):
        raise ValueError('Plan inputs must be a list of paths.')
    if request is not None and not isinstance(request, str):
        raise ValueError('ReSource ReSearch request path must be text.')
    if inputs and request:
        raise ValueError('Choose input paths or a ReSource ReSearch request, not both.')
    if not inputs and not request:
        raise ValueError('Choose at least one loose file/folder, --request, or --plan.')
    return [str(Path(p).expanduser().resolve(strict=True)) for p in inputs], request, target


def selection_options(args):
    plan = read_json(args.plan) if getattr(args, 'plan', None) else {}
    options = {}
    from resource_model.concurrency import parse_workers

    requested = getattr(args, 'model_workers', None)
    requested = requested if requested is not None else plan.get('model_workers', 'auto')
    if requested is None:
        requested = 'auto'
    if type(requested) is int:
        requested = str(requested)
    options['model_workers'] = parse_workers(requested)
    options['model_backend'] = getattr(args, 'model_executor', None) or plan.get('model_backend', 'process')
    if options['model_backend'] not in {'process', 'thread', 'serial'}:
        raise ValueError('Unsupported model executor')
    from resource_model.input_files import read_control

    options['model_collision_mapping'] = (
        read_control(args.model_collision_map)
        if getattr(args, 'model_collision_map', None)
        else plan.get('model_collision_mapping')
    )
    if options['model_collision_mapping'] is not None and not isinstance(options['model_collision_mapping'], dict):
        raise ValueError('Model collision mapping must be an object')
    for flag, key in (
        ('model_surface_manifest', 'model_surface_manifest'),
        ('model_surface_cache', 'model_surface_cache'),
        ('model_source_surface_manifest', 'model_source_surface_manifest'),
        ('model_source_surface_cache', 'model_source_surface_cache'),
    ):
        selected = getattr(args, flag, None) or plan.get(key)
        if selected is not None and not isinstance(selected, str):
            raise ValueError(key + ' must be a path')
        options[key] = str(Path(selected).resolve(strict=True)) if selected else None
    tolerance = getattr(args, 'model_collision_tolerance', None)
    tolerance = plan.get('model_collision_tolerance', 0.001) if tolerance is None else tolerance
    if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or not 0 < tolerance <= 1:
        raise ValueError('Model collision tolerance must be finite and between 0 and 1 source units')
    options['model_collision_tolerance'] = float(tolerance)
    for flag, key in (('source_package', 'source_packages'), ('target_package', 'target_packages')):
        values = getattr(args, flag, None)
        if values is None:
            values = plan.get(key, [])
        if not isinstance(values, list) or not all(isinstance(p, str) for p in values):
            raise ValueError(key + ' must be a list of package paths.')
        paths = {}
        for value in values:
            path = Path(value).expanduser().resolve(strict=True)
            suffixes = {'.rpak', '.vpk'} if key == 'source_packages' else {'.rpak'}
            if not path.is_file() or path.suffix.lower() not in suffixes:
                raise ValueError(
                    'Choose an existing '
                    + ('source RPAK or VPK' if key == 'source_packages' else 'target RPAK')
                    + ': '
                    + str(path)
                )
            paths.setdefault(str(path).casefold(), str(path))
        options[key] = list(paths.values())
    choice = getattr(args, 'deduplicate', None)
    options['deduplicate'] = choice if choice is not None else plan.get('deduplicate', True)
    if type(options['deduplicate']) is not bool:
        raise ValueError('deduplicate must be Boolean.')
    camo_list = getattr(args, 'camo_list', None) or plan.get('camo_list')
    if camo_list is not None and not isinstance(camo_list, str):
        raise ValueError('camo_list must be a path')
    options['camo_list'] = str(Path(camo_list).resolve(strict=True)) if camo_list else None
    options['physics_mode'] = getattr(args, 'physics', None) or plan.get('physics_mode', 'omit')
    options['keep_material_names'] = bool(getattr(args, 'keep_material_names', False) or plan.get('keep_material_names'))
    options['material_policy'] = getattr(args, 'material_policy', None) or plan.get('material_policy', 'compatible')
    options['source_materials_only'] = getattr(args, 'source_materials_only', False) or plan.get(
        'source_materials_only', False
    )
    options['vmt_draw_family'] = getattr(args, 'vmt_draw_family', None) or plan.get('vmt_draw_family')
    options['runtime_proxy_contract'] = getattr(args, 'runtime_proxy_contract', None) or plan.get(
        'runtime_proxy_contract'
    )
    options['particle_types'] = (
        particle_types(read_control(args.particle_types))
        if getattr(args, 'particle_types', None)
        else plan.get('particle_types')
    )
    options['texture_comparison'] = (
        False if getattr(args, 'skip_texture_comparison', False) else plan.get('texture_comparison', True)
    )
    for key in ('source_materials_only', 'texture_comparison'):
        if type(options[key]) is not bool:
            raise ValueError(key + ' must be Boolean')
    if options['physics_mode'] not in {'omit', 'preserve', 'map'}:
        raise ValueError('Unsupported physics mode.')
    if options['material_policy'] not in {'compatible', 'strict'}:
        raise ValueError('Unsupported material policy.')
    if options['vmt_draw_family'] not in {None, 'rgdp', 'rgdc', 'rgdu', 'wldu', 'sknp'}:
        raise ValueError('Unsupported VMT draw family.')
    if options['runtime_proxy_contract'] not in (None, *RUNTIME_PROXY_CONTRACTS):
        raise ValueError('Unsupported runtime proxy contract.')
    return options


def particle_types(forms):
    """{material route: [form]} with the routes as the porter compares them."""
    if not isinstance(forms, dict) or not all(isinstance(v, list) and v and set(v) <= {'ptcu', 'ptcs'} for v in forms.values()):
        raise ValueError('Particle types are {"material route": ["ptcu", "ptcs"]}')
    return {core.material_route_key(route, ('.vmt',)): sorted(set(found)) for route, found in forms.items()}


def inspect_selection(inputs, request, target, deps, emit, cancel, options=None):
    if request:
        return core.load_request(request, target, dependencies=deps, emit=emit, cancel=cancel, options=options)
    return core.scan(inputs, target, dependencies=deps, emit=emit, cancel=cancel, options=options)


def require_ready(rows):
    if not rows:
        raise ValueError('No assets were found.')
    blocked = [row for row in rows if str(row.get('status', '')).lower() != 'ready']
    if len(blocked) == len(rows):  # otherwise the port lists these with their reason and makes the others
        raise ValueError(
            'None of the assets can be ported:\n'
            + '\n'.join(str(row.get('path', '?')) + ': ' + str(row.get('note') or row.get('status')) for row in blocked)
        )


def validated_manifest(path):
    """Check actual target source payloads, companions and implicit shader IDs."""
    import manifest_core

    side_by_side = packages._map_io
    state = manifest_core.open_manifest(manifest_core.initial(), Path(path).resolve(strict=True), map_io=side_by_side)
    problems = manifest_core.problems(state, map_io=side_by_side)
    if not state['entries']:
        problems.append('Manifest does not contain any assets.')

    def texture_problem(entry):
        try:
            core.validate_dds(entry['source'])
        except (ValueError, OSError) as error:
            return str(entry['source']) + ': ' + str(error)

    problems += filter(None, side_by_side(texture_problem, [e for e in state['entries'] if e.get('_type') == 'txtr']))
    if problems:
        raise ValueError('Manifest validation failed:\n' + '\n'.join(problems))
    data = manifest_core._manifest_data(state)  # problems() has just checked every entry
    packages.validate_material_texture_slots(data)
    graph, explicit = packages.expected_asset_graph(data)
    return state, data, {'explicit_assets': explicit, 'expected_packed_assets': len(graph)}


def capabilities():
    return {
        'schema': 'resource-port-capabilities-v1',
        'experimental': True,
        'targets': core.TARGETS,
        'commands': list(
            next(a for a in parser()._actions if isinstance(a, argparse._SubParsersAction)).choices
        ),
        'selection_schema': 'resource-port-selection-v1',
        'plan_schema': 'resource-port-plan-v1',
        'dependencies': DEPENDENCIES,
        'automatic_downloads': False,
        'dialogs_required': False,
        'physics_modes': {
            'omit': 'Default: leave TF|2 collision out. Ragdolls are kept, because dead characters need them.',
            'preserve': 'Preserve only verified compatible collision; unsupported payloads are refused.',
            'map': 'Preserve supported collision and report visual-only models with unsupported hulls.',
        },
        'material_policies': {
            'compatible': 'Default recognized target-material conversions with explicit approximation notes.',
            'strict': 'Reject material conversions that cannot preserve verified source behavior.',
        },
        'package_sources': {
            'source_packages': 'Explicit original/source RPAKs or VPKs for material, texture and shader dependencies.',
            'target_packages': 'Explicit Season 3 RPAKs for verified compatible template resources.',
        },
        'vmt_proxies': {
            'shader': 'UnlitTwoTexture',
            'supported': ['AnimatedTexture', 'TextureScroll', 'UniformNoise'],
            'animated_texture_target': '$basetexture / $frame',
            'scroll_target': '$basetexturetransform',
            'noise_target': '$color',
            'numeric_parameters_only': True,
            'uniform_noise': 'Deterministic temporal GPU noise; original per-bind RNG is not reproduced.',
            'texture_frames': 'All frames with all mips, 1 texture array layer per frame.',
        },
        'conversion_scope': {
            'models': 'Source48/49/52/53 model, rig and animation structures through original in-process native '
                'writers; unsupported authored features remain explicit refusals. No external model/animation '
                'converter is required.',
            'textures': 'Supported single-frame 2D VTF 7.x formats to DDS, retaining mipmaps; target-native DDS is '
                'validated and copied.',
            'materials': 'TF|2 VMT/material metadata contracts implemented by the incorporated Shader and Material '
                'Tool; target-native material JSON/uber are validated.',
            'shaders': 'Exact recognized standalone shader contracts to S3 MSW shadersets/stages; unknown contracts '
                'require another supported converter.',
            'native_assets': 'Supported S3 model/rig/sequence, texture, settings, datatable and other RePackage-profile '
                'sources are validated and copied with companions.',
        },
        'unsupported': [
            'Arbitrary target seasons or unknown asset layouts',
            'Standalone animated, cubemap and volume VTF conversion (proxy frame atlases are supported)',
            'Automatic semantic translation of arbitrary VScript/game logic',
            'Unknown shader contracts',
        ],
        'deduplication': {
            'enabled_by_default': True,
            'phase': 'Before dependency execution and conversion; final graph verification remains enabled.',
            'scope': 'Plan shared source dependency requests/exports, equivalent conversion jobs and eligible DDS '
                'aliases before costly work; preserve model, rig, animation and material identities.',
            'opt_out': '--no-deduplicate disables optional job/texture content sharing; required shared-identity '
                'consistency checks remain.',
        },
        'unresolved_dependencies': 'Porting always blocks missing dependencies: locate the files or remove affected '
            'jobs. --allow-external is rejected for port; pack/merge retain their explicit existing-manifest '
            'external-reference option.',
        'features': [
            'recursive loose input discovery',
            'version-aware preflight',
            'explicit conversion profiles',
            'ReSource ReSearch asset selection import',
            'source-preserving output',
            'optional RPAK packing',
            'loose asset validation',
            'ReSource ReSearch RPAK readback validation',
            'Ctrl-C cancellation',
        ],
        'limits': [
            'Apex Season 3 is the initial target.',
            'Unrecognized layouts/contracts are rejected; asset versions are never guessed from names.',
            'Offline validation does not establish in-game compatibility.',
        ],
    }


def execute(args, emit, cancel):
    """Any command, with worker processes for the steps that can use them. They start with the first such step."""
    from resource_model.concurrency import model_batch

    with model_batch():
        return _execute(args, emit, cancel)


def _execute(args, emit, cancel):
    if args.command == 'privatize':
        from private_guid import privatize

        core.check_cancel(cancel)
        return (
            privatize(
                args.package,
                args.output,
                rut_root=Path(__file__).resolve().parents[3],
                namespace=args.namespace,
                manifests=args.manifest,
                route_overrides=read_json(args.route_overrides) if args.route_overrides else None,
            ),
            0,
        )
    if args.command == 'sounds':
        from port_sounds import deliver, messages

        inputs = [Path(p).resolve(strict=True) for p in args.inputs]
        folders = [p for p in inputs if p.is_dir()]
        output = Path(args.output).resolve()
        result = deliver(
            args.name,
            output,
            target=[args.game] if args.game else inputs,
            sources=[args.source_game] if args.source_game else [],
            scripts=folders,
            packages=[p for p in inputs if p.is_file()] + [p for f in folders for p in sorted(f.rglob('*.rpak'))],
            apply=not args.report_only,
            copies=(copies := output.with_name(output.name + '_renamed')),  # the inputs are the user's and stay as they are
        )
        for _, text in messages(result):
            emit({'kind': 'log', 'message': text})
        if result.get('changed'):
            emit({'kind': 'log', 'message': f"{len(result['changed'])} files with new sound names were written to {copies}. Use them in place of the originals."})
        return result, 0
    if args.command == 'recolor':
        from texture_recolor import recolor

        return recolor(args.source, args.rules, args.variant, args.output), 0
    if args.command == 'weapon':
        from weapon_port import assemble_weapon

        return assemble_weapon(args.request, args.output, emit=emit, cancel=cancel), 0
    if args.command == 'compare-textures':
        from texture_comparison import compare_batch

        report = compare_batch(read_json(args.request), args.output, args.cache, emit, cancel)
        return report, 3 if report['summary']['failed'] else 0
    if args.command == 'capabilities':
        return capabilities(), 0
    if args.command == 'port' and args.allow_external:
        raise ValueError(
            'Porting cannot bypass missing dependencies. Locate the required files or remove affected jobs, then run '
            'preflight again; --allow-external is not permitted for port.'
        )
    deps = dependencies(args)
    if args.command == 'port' and (args.pack or args.merged_later):
        # A conversion can take many minutes. What it makes is packed here or in a later merge, so the programs for it must be there first.
        need_packing_tools(deps)
    if args.command == 'dependencies':
        return {
            'schema': 'resource-port-dependencies-v1',
            'dependencies': [
                {
                    'id': key,
                    'description': description,
                    'path': deps[key],
                    'exists': bool(deps[key]) and Path(deps[key]).is_file(),
                }
                for key, description in DEPENDENCIES.items()
            ],
        }, 0
    if args.command == 'merge':
        if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_-]{0,63}', args.name):
            raise ValueError(
                'Use a package name starting with a letter, followed by up to 63 letters, digits, underscores or '
                'hyphens.'
            )
        output = Path(args.output).expanduser().resolve()
        if output.exists():
            raise ValueError('Merge output must be a fresh nonexistent directory.')
        sources = []
        for value in args.manifests:
            core.check_cancel(cancel)
            source = Path(value).expanduser().resolve(strict=True)
            data = read_json(source)  # its assets are checked once, in the merged package below
            if data.get('version') != 8:
                raise ValueError('Merge requires S3 RPAK v8 build manifests.')
            asset_root = (source.parent / data['assetsDir']).resolve(strict=True)
            if output.is_relative_to(asset_root):
                raise ValueError('Merged output cannot be inside an input asset directory.')
            if source not in sources:
                sources.append(source)
        if args.pack:
            need_packing_tools(deps)
        output.mkdir(parents=True)
        core.check_cancel(cancel)
        view = packages.manifest_core.View()
        manifest, data = core.merge_projects(
            sources, output, args.name, deduplicate=args.deduplicate, link=args.link, view=view, emit=emit
        )
        if not args.pack:  # pack() checks the same
            packages.prepare_packing_inputs(manifest, data['assetsDir'], view=view)
        report = output / 'deduplication.json'
        result = {
            'schema': 'resource-port-merge-v1',
            'status': 'complete',
            'manifest': str(manifest),
            'source_manifests': list(map(str, sources)),
            'asset_count': len(data['files']),
            'deduplication_report': str(report),
        }
        if report.is_file():
            result['deduplication'] = read_json(report)
        if args.pack:
            package, (validation,) = packages.pack_and_check(
                data,
                deps['repak'],
                manifest,
                deps['rsx'],
                output / 'validation',
                emit=emit,
                cancel=cancel,
                view=view,
                check_textures=True,
            )
            checked = validation.result()
            if checked.get('external_references') and not args.allow_external:
                raise ValueError(
                    'The merged RPAK retains unresolved external dependencies. Use --allow-external only when matching '
                    'target packages will supply them. See '
                    + str(output / 'validation/package-validation.json')
                )
            result.update(rpak=str(package), package_validation=checked)
        (output / 'merge-report.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        return result, 0
    if args.command == 'pack':
        import manifest_core

        source = Path(args.manifest).resolve(strict=True)
        state, data, _ = validated_manifest(source)
        if state.get('version') != 8:
            raise ValueError('The initial packing profile requires an S3 RPAK v8 manifest.')
        # Re-serialize the authored manifest with absolute source/output roots;
        # the original manifest is never handed to a function that rewrites it.
        if args.output:
            state['outputDir'] = str(Path(args.output).expanduser().resolve())
        data = manifest_core._manifest_data(state)  # validated_manifest has checked it
        output = Path(data['outputDir']).resolve()
        reports = (
            Path(args.report_dir).resolve()
            if args.report_dir
            else output.parent / ('pack_validation_' + uuid.uuid4().hex[:8])
        )
        if reports.exists() and any(reports.iterdir()):
            raise ValueError('Packing report directory must be fresh and empty.')
        # Validate dependency configuration before creating control directories.
        need_packing_tools(deps)
        reports.mkdir(parents=True, exist_ok=True)
        package, (validation,) = packages.pack_and_check(
            data, deps['repak'], reports / 'build.json', deps['rsx'], reports / 'validation', emit=emit, cancel=cancel
        )
        checked = validation.result()
        if checked.get('external_references') and not args.allow_external:
            raise ValueError(
                'The packed RPAK retains unresolved external dependencies. Use --allow-external only when matching '
                'target packages will supply them. See '
                + str(reports / 'validation/package-validation.json')
            )
        return {
            'schema': 'resource-port-pack-v1',
            'status': 'complete',
            'rpak': str(package),
            'manifest': str(reports / 'build.json'),
            'package_validation': checked,
        }, 0
    if args.command == 'extract':
        rows = core.load_request(args.request, args.target or 'apex-s3', dependencies=deps, emit=emit, cancel=cancel)
        if not rows or any('_asset' not in row for row in rows):
            raise ValueError('Extract requires a ReSource ReSearch package-asset selection, not loose-file inputs.')
        if not deps['rsx'] or not Path(deps['rsx']).is_file():
            raise ValueError('Bundled ReSource ReSearch is unavailable; repair the Universal Tool installation.')
        guids = [str(row['_asset']['guid']).lower() for row in rows]
        if len(set(guids)) != len(guids):
            raise ValueError('Duplicate selected GUIDs in extraction request.')
        output = Path(args.output).expanduser().resolve()
        if output.exists() and any(output.iterdir()):
            raise ValueError('Extraction output directory must be fresh and empty.')
        output.mkdir(parents=True, exist_ok=True)
        extracted = []
        for row, guid in zip(rows, guids):
            core.check_cancel(cancel)
            destination = packages.extract_selection(
                deps['rsx'], row['_packages'], guid, output / guid, emit=emit, cancel=cancel
            )
            extracted.append({'guid': guid, 'name': row['_asset'].get('name', guid), 'output': str(destination)})
        result = {
            'schema': 'resource-port-extraction-v1',
            'status': 'complete',
            'assets': extracted,
            'note': 'Selected assets and available dependencies exported; no conversion or packing was performed.',
        }
        (output / 'extraction.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        return result, 0
    if args.command == 'validate':
        target = args.target or 'apex-s3'
        if args.rpak:
            if args.inputs:
                raise ValueError('Use either --rpak or loose input paths.')
            report_dir = (
                Path(args.report_dir)
                if args.report_dir
                else Path.cwd() / ('validation_' + Path(args.rpak).stem + '_' + uuid.uuid4().hex[:8])
            )
            report = packages.validate_package(args.rpak, deps['rsx'], report_dir, emit=emit, cancel=cancel)
            return {'schema': 'resource-port-validation-v1', 'valid': True, 'package': report}, 0
        if args.manifest:
            if args.inputs:
                raise ValueError('Use either --manifest or loose input paths.')
            state, _, counts = validated_manifest(args.manifest)
            return {
                'schema': 'resource-port-validation-v1',
                'valid': True,
                'manifest': str(Path(args.manifest).resolve()),
                'asset_count': len(state['entries']),
                **counts,
            }, 0
        if not args.inputs:
            raise ValueError('Validate requires loose input paths, --manifest or --rpak.')
        rows = core.scan(args.inputs, target, deps, emit, cancel)
        issues = []
        for row in rows:
            core.check_cancel(cancel)
            if row.get('action') == 'Companion':
                continue
            if Path(row['path']).suffix.lower() == '.dds':
                try:
                    core.validate_dds(row['path'])
                except (ValueError, OSError) as error:
                    issues.append(row['path'] + ': ' + str(error))
                    continue
            info = packages.inspect_file(row['path'], 8)
            if not info.get('verified') or info.get('output_version') is None:
                issues.append(
                    row['path'] + ': ' + str(info.get('error') or 'Not a validated target-native source format')
                )
        if issues or not rows:
            raise ValueError('Loose asset validation failed:\n' + '\n'.join(issues or ['No assets found.']))
        return {
            'schema': 'resource-port-validation-v1',
            'valid': True,
            'scope': 'structural loose-file inspection',
            'rows': rows,
            'source_folders': core.searched_folders(rows),
        }, 0
    inputs, request, target = inputs_and_target(args)
    options = selection_options(args)
    rows = inspect_selection(inputs, request, target, deps, emit, cancel, options)
    import port_resolution
    port_resolution.mark_packaged_dependencies(rows, options.get('source_packages', []), deps['rsx'], emit, cancel)
    if installed := port_resolution.installed_source_packages(rows):
        # What the chosen files and packages lack is taken from the game that they come from.
        options['source_packages'] = list(dict.fromkeys([*options.get('source_packages', []), *installed]))
        port_resolution.mark_packaged_dependencies(rows, options['source_packages'], deps['rsx'], emit, cancel)
    if args.command in {'inspect', 'plan'}:
        for row in rows:
            if str(row.get('status', '')).lower() != 'ready':
                missing = ', '.join(map(str, row.get('missing_dependencies') or []))
                rut_job_log.error(f'{row["path"]}: {row.get("note") or row.get("status")}' + (f' {missing}' if missing else ''))
        result = {
            'schema': 'resource-port-plan-v1',
            'target': target,
            'inputs': inputs,
            'request': str(Path(request).resolve()) if request else None,
            'ready': bool(rows) and all(str(row.get('status', '')).lower() == 'ready' for row in rows),
            'rows': rows,
            'source_folders': core.searched_folders(rows),
            **options,
        }
        if args.command == 'plan' and args.save:
            destination = Path(args.save).resolve()
            destination.parent.mkdir(parents=True, exist_ok=True)
            if destination.exists():
                raise ValueError('Plan destination already exists; choose a new file.')
            destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
            result['plan_file'] = str(destination)
        return result, 0 if result['ready'] else 3
    require_ready(rows)
    options['map_material_fallback'] = args.map_material_fallback
    options['work_cache'] = args.work_cache
    options['sounds'] = args.sounds
    result = core.run_port(
        rows,
        {
            'target': target,
            'output': args.output,
            'pack': args.pack,
            'merged_later': args.merged_later,
            'check_inputs': args.check_inputs,
            'package_name': args.name,
            'dependencies': deps,
            'verbose': args.verbose,
            'allow_external': False,
            'animation_projects': args.reuse_animation_project,
            **options,
        },
        emit=emit,
        cancel=cancel,
    )
    return result, 0 if result.get('status') == 'complete' else 3


def print_result(result, machine):
    if machine:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    elif result.get('schema') == 'resource-texture-comparison-v1':
        summary = result['summary']
        print(
            f"Textures: {summary['unchanged']} unchanged, {summary['changed']} changed, "
            f"{summary['failed']} failed; {result['cache_hits']} cache hits."
        )
        for row in result['rows']:
            if row['status'] != 'unchanged':
                print(row['status'] + ': ' + row['name'] + (' — ' + row['error'] if row.get('error') else ''))
        print('Offline texture comparison only; runtime rendering was not validated.')
    elif 'rows' in result:
        for row in result['rows']:
            print(
                ' | '.join(
                    str(row.get(key, ''))
                    for key in ('path', 'type', 'source_version', 'target_version', 'action', 'status')
                )
            )
            if row.get('note'):
                print('  ' + str(row['note']))
        if result.get('plan_file'):
            print('Plan: ' + result['plan_file'])
    else:
        print(json.dumps(result, ensure_ascii=False, indent=2))


def main(argv=None):
    native_args = list(sys.argv[1:] if argv is None else argv)
    if native_args and native_args[0] == 'native':
        from resource_model.__main__ import main as native_main

        return native_main(native_args[1:])
    if native_args and native_args[0] == 'weapons':
        from weapons.build import main as weapons_main

        return weapons_main(native_args[1:])
    # Keep machine output deterministic when launched from older Windows Python
    # versions whose redirected console encoding is otherwise locale-dependent.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(encoding='utf-8', errors='replace')
    args = parser().parse_args(argv)
    cancel = threading.Event()
    previous = signal.getsignal(signal.SIGINT)

    def interrupt(_signum, _frame):
        if cancel.is_set():
            raise KeyboardInterrupt
        cancel.set()
        print('Cancelling; waiting for the active tool to stop…', file=sys.stderr, flush=True)

    signal.signal(signal.SIGINT, interrupt)
    dependency_errors = []

    def emit(event):
        if event.get('kind') == 'dependency-error':
            dependency_errors.append(event)
            print(
                'Missing dependencies — port blocked. Locate the files or remove affected jobs.',
                file=sys.stderr,
                flush=True,
            )
            for asset in event.get('assets', []):
                print(
                    str(asset.get('path') or asset.get('id', 'job'))
                    + ': '
                    + ', '.join(map(str, asset.get('missing_dependencies', []))),
                    file=sys.stderr,
                    flush=True,
                )
        if getattr(args, 'events', False) and event.get('kind') in {'progress', 'stage', 'asset', 'asset-converted'}:
            line = {key: event[key] for key in ('kind', 'value', 'stage', 'count', 'id', 'path', 'outputs', 'reason') if key in event}
            if 'status' in event:
                line['state'] = event['status']
            line['time'] = round(time.time(), 3)
            print(json.dumps(line, separators=(',', ':')), file=sys.stderr, flush=True)
        if event.get('kind') == 'log' and (args.verbose or not event.get('verbose')):
            print(event.get('message', ''), file=sys.stderr, flush=True)

    try:
        result, code = execute(args, emit, cancel)
        core.check_cancel(cancel)
        if args.command == 'port' and result.get('failed'):
            print(
                'Not every asset was ported:\n' + '\n'.join(f"{item['path']}: {item['reason']}" for item in result['failed']),
                file=sys.stderr,
            )
        if dependency_errors:
            result['dependency_errors'] = dependency_errors
        print_result(result, args.json)
        return code
    except (KeyboardInterrupt, InterruptedError):
        result = {'status': 'cancelled', 'error': 'Port cancelled.'}
        code = 130
    except (ValueError, OSError, RuntimeError) as error:
        code = 130 if cancel.is_set() else 3 if isinstance(error, ValueError) else 4
        result = {'status': 'cancelled' if code == 130 else 'failed', 'error': str(error)}
        if refused := getattr(error, 'refused', None):
            result['failed'] = refused
        elif code == 4 and not getattr(error, 'of_assets', False):
            result['cause'] = 'program'  # a file, a program or memory, and no asset that was refused
    except Exception as error:
        # No check of a file or a format raises these: the code itself is wrong, so other settings must not hide it.
        traceback.print_exc()
        code = 5
        result = {'status': 'failed', 'fault': True, 'error': f'RePort has a fault: {type(error).__name__}: {error}'}
    finally:
        signal.signal(signal.SIGINT, previous)
    if dependency_errors:
        result['dependency_errors'] = dependency_errors
    if args.json:
        print_result(result, True)
    print(result['error'], file=sys.stderr)
    return code


if __name__ == '__main__':
    raise SystemExit(main())
