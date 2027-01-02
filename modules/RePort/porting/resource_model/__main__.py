"""Command line entry point for the original native converter."""

import argparse
import hashlib
import json
import sys
from pathlib import Path
from .bundle import convert_bundle, publish_bundle
from .sequence_bundle import convert_sequence_bundle
from .rig_bundle import convert_rig_bundle
from .project import plan_project, verify_plan
from .validation import validate_bundle
from .project_execution import execute_project
from .apex_bundle import convert_apex8_bundle
from .project_cache import execute_cached_project
from .concurrency import parse_workers
from .input_files import read_control, read_input, decode_control
from .inspection import inspect_source_model


def _bundle_destination(output, source):
    """Resolve where a bundle is published; publish_bundle always receives a new directory.

    An omitted output becomes a fresh folder under the selected project's
    converted folder (RESOURCE_UNIVERSAL_PROJECT, set by the worker) or beside
    the source. An existing folder receives a fresh subfolder named after the
    source, so a folder picked in a file dialog is a valid destination."""
    import os, time

    stem = Path(source).stem or 'model'
    if output:
        parent = Path(output).absolute()
        if not parent.is_dir():
            return parent
        base = parent / stem
    else:
        project = os.environ.get('RESOURCE_UNIVERSAL_PROJECT')
        parent = (Path(project).absolute().parent if project else Path(source).absolute().parent) / 'converted'
        base = parent / (stem + time.strftime('-%Y%m%d-%H%M%S'))
    candidate, index = base, 1
    while candidate.exists():
        index += 1
        candidate = base.with_name(f'{base.name}-{index}')
    return candidate


def _publish(outputs, output, source, receipt):
    """Publish and declare the resolved bundle root in the printed report."""
    destination = _bundle_destination(output, source)
    publish_bundle(outputs, destination)
    report = receipt.get('report') if isinstance(receipt, dict) else None
    if isinstance(report, dict):
        report['output'] = str(destination)
    print(f'Output: {destination}', file=sys.stderr, flush=True)
    # The app reads this line: the folder is not always the one asked for.
    print(json.dumps({'schema': 'resource-conversion-output-v1', 'output': str(destination)}), file=sys.stderr, flush=True)
    return destination


def main(argv=None):
    parser = argparse.ArgumentParser(description='Original ReSource model bundle converter (development)')
    parser.add_argument('source', metavar='FILE', help='Studio model or loose .rseq')
    parser.add_argument(
        '--output',
        metavar='FOLDER',
        help='Output directory for the converted bundle; an existing folder receives a new subfolder named after the source, an omitted one becomes a new folder under the selected project\'s converted folder (or beside the source)',
    )
    parser.add_argument('--asset-name', help='Target relative mdl/...rmdl identity')
    parser.add_argument(
        '--normal-tangent-profile',
        choices=('packed', 'float32'),
        default='packed',
        help='Native VG frame layout; float32 requires matching float NORMAL/TANGENT material shaders',
    )
    parser.add_argument('--omit-physics', action='store_true', help='Explicitly allow omission of embedded physics')
    parser.add_argument('--input-season', type=int, help='Explicit loose RSEQ input season; never guessed')
    parser.add_argument('--bones', type=int, help='Required skeleton bone count for loose RSEQ')
    parser.add_argument('--external', metavar='FILE', help='External encoded RSEQ section file')
    parser.add_argument('--material-map', metavar='FILE.json', help='JSON object mapping exact source material identities to target paths')
    parser.add_argument(
        '--rig-only',
        action='store_true',
        help='Convert skeleton and sequences as an animation library, without geometry',
    )
    parser.add_argument(
        '--inspect-geometry',
        action='store_true',
        help='Inspect source53 indexed geometry and invalid normal provenance without converting',
    )
    parser.add_argument(
        '--inspect-convex-precision',
        action='store_true',
        help='Report native type8 power2/tight-float precision for source models; no conversion',
    )
    parser.add_argument(
        '--plan',
        action='store_true',
        help='Print dependency-first project plan and verify input hashes; do not convert',
    )
    parser.add_argument(
        '--additional-source', metavar='FILE', action='append', default=[], help='Additional model source for --plan (repeatable)'
    )
    parser.add_argument('--library-map', metavar='FILE.json', help='JSON object of full include identities to source files for --plan')
    parser.add_argument(
        '--adapt-slide',
        action='store_true',
        help='Opt in to semantic Apex Season 3 viewmodel two-handed slide adaptation',
    )
    parser.add_argument(
        '--validate',
        action='store_true',
        help='Treat source as a published bundle directory; verify hashes and native structures',
    )
    parser.add_argument(
        '--verify-sources', action='store_true', help='Also verify original input hashes with --validate'
    )
    parser.add_argument('--project', action='store_true', help='Execute dependency-first model/library project')
    parser.add_argument(
        '--output-map', metavar='FILE.json', help='JSON declared identity to target model/rig route; required with --project'
    )
    parser.add_argument(
        '--source-profile',
        choices=['source', 'apex8', 'apex10', 'apex12.1'],
        default='source',
        help='Explicit model profile; apex12.1 converts a modern RMDL/VG pair, apex10 supports embedded bank extraction',
    )
    parser.add_argument(
        '--modern-model-batch', action='store_true', help='Convert a bounded original-modern-model-batch-v1 plan'
    )
    parser.add_argument(
        '--model-vg', metavar='FILE.vg', help='Explicit matching VG path for --source-profile apex12.1; defaults to the adjacent .vg'
    )
    parser.add_argument(
        '--modern-rig-season',
        type=int,
        choices=range(7, 29),
        help='Explicit input season for modern loose RRIG metadata conversion',
    )
    parser.add_argument(
        '--native-rig-profile',
        choices=['apex-s3-arig4'],
        help='Assemble an already-native S3 rig with its authoritative external sequence ownership',
    )
    parser.add_argument(
        '--native-rig-rson', metavar='FILE.rson', help='Original ReSearch dependency RSON proving ordered native rig sequence references'
    )
    parser.add_argument(
        '--native-asset-manifest', metavar='FILE.json', help='ReSearch asset ownership report proving native asset identities and versions'
    )
    parser.add_argument(
        '--native-sequence-root', metavar='FOLDER', help='Selected raw export root containing the exact referenced native sequence paths'
    )
    parser.add_argument(
        '--native-sequence-map',
        metavar='FILE.json',
        help='JSON object mapping exact native sequence asset paths to files or path/external file pairs',
    )
    parser.add_argument(
        '--inspect-rig-contract',
        action='store_true',
        help='Inspect source dependency RSON plus native asset manifest without assembling a bundle',
    )
    parser.add_argument(
        '--rig-contract-asset-version',
        type=int,
        choices=[4, 5, 6, 7],
        default=4,
        help='Explicit ARIG asset version for contract inspection; raw rig codecs still require a source profile/season',
    )
    parser.add_argument(
        '--inspect-model-contract',
        action='store_true',
        help='Inspect MODEL-owned ordered rig/direct-sequence references from source RSON and native asset manifest',
    )
    parser.add_argument(
        '--external-model-contract',
        metavar='FILE.json',
        help='Source-bound MODEL animation ownership contract JSON for declared modern model conversion',
    )
    parser.add_argument(
        '--rig-sequence-order',
        metavar='FILE.json',
        help='JSON sequence_order list of original indices in output order; external GUID ownership remains separate',
    )
    parser.add_argument(
        '--external-rig-contract', metavar='FILE.json', help='Source-bound external ARIG sequence contract JSON for modern rig conversion'
    )
    parser.add_argument(
        '--rig-sequence-root',
        metavar='FOLDER',
        help='Selected modern raw export root; convert the complete referenced sequence/layer closure with its rig',
    )
    parser.add_argument(
        '--rig-sequence-map',
        metavar='FILE.json',
        help='JSON exact modern sequence asset paths to file/external pairs for complete rig conversion',
    )
    parser.add_argument(
        '--allow-unresolved-rig-sequences',
        action='store_true',
        help='Explicitly emit modern rig metadata with unresolved external sequence indices',
    )
    parser.add_argument(
        '--rig-position-error', type=float, default=0.01, help='Maximum added rest-position error for modern rig output'
    )
    parser.add_argument(
        '--rig-angle-error',
        type=float,
        default=0.001,
        help='Maximum added angular error in radians for modern rig output',
    )
    parser.add_argument('--animation-data', metavar='FILE.json', help='JSON hexadecimal animation-data GUID to local ASQD payload path')
    parser.add_argument('--cache-dir', metavar='FOLDER', help='Verified project cache directory; --project only')
    parser.add_argument('--rest-rig', metavar='FILE', help='Explicit source/S3 rest skeleton for sampled datapoint decoding')
    parser.add_argument(
        '--datapoint-basis',
        choices=['preserve', 'legacy-root-z-minus90'],
        default='preserve',
        help='Explicit absolute bone0 quarter-turn policy for nonadditive DP tracks',
    )
    parser.add_argument(
        '--compression-error',
        type=float,
        default=None,
        help='Opt-in maximum added signed16 sample error for newly generated sampled tracks; default keeps literal encoding',
    )
    parser.add_argument(
        '--event-policy',
        choices=['preserve', 'omit-prop-script-window'],
        default='preserve',
        help='Explicitly omit the four prop/script-window event names from converted clips, retaining removed records in receipts',
    )
    parser.add_argument(
        '--window-settings',
        metavar='FOLDER',
        help='Folder with structured stlt and stgs exports of the S3 target; omitting windows then keeps those whose '
        'settings asset is in it',
    )
    parser.add_argument(
        '--datapoint-mode',
        choices=['reject', 'sampled'],
        default='reject',
        help='Explicitly permit frame sampling of modern datapoint tracks',
    )
    parser.add_argument('--native-physics', metavar='FILE.phy', help='Bind matching already-native S3 PHY to a converted model')
    parser.add_argument(
        '--collision-map', metavar='FILE.json', help='JSON explicit Source53 convex target surface/query mapping and quantization tolerance'
    )
    parser.add_argument(
        '--collision-maps', metavar='FILE.json', help='JSON exact source model identities to convex collision mappings; --project only'
    )
    parser.add_argument(
        '--surface-manifest',
        metavar='FILE.txt',
        help='Target scripts/surfaceproperties_manifest.txt for automatic Source53 convex surface-ID mapping',
    )
    parser.add_argument(
        '--surface-cache', metavar='FILE.json', help='Portable Apex Season 3 surface cache; conversion reads no original catalog files'
    )
    parser.add_argument(
        '--source-surface-manifest',
        metavar='FILE.txt',
        help='Original source surface manifest for mapping nonzero per-triangle surface IDs',
    )
    parser.add_argument('--source-surface-cache', metavar='FILE.json', help='Portable Titanfall 2 surface cache for source-material mapping')
    parser.add_argument(
        '--cache-surfaces',
        choices=['apex-s3', 'titanfall2'],
        help='Create a portable surface cache from source manifest; output is a JSON file',
    )
    parser.add_argument(
        '--refresh-cache',
        action='store_true',
        help='With --cache-surfaces, explicitly refresh an existing matching cache',
    )
    parser.add_argument(
        '--inspect-surface-cache',
        action='store_true',
        help='Inspect a portable cache without reading its original game files',
    )
    parser.add_argument(
        '--resolve-tf2-surface-ids',
        action='store_true',
        help='Apply the verified bounded native TF2 registration policy using only an existing cache',
    )
    parser.add_argument(
        '--collision-tolerance',
        type=float,
        default=0.001,
        help='Maximum convex vertex displacement with --surface-manifest (source units)',
    )
    parser.add_argument(
        '--inspect-physics',
        choices=['apex-s3-phy20-id1', 'valve-phy16-id0-vphy256'],
        help='Read the explicitly selected physics profile without conversion',
    )
    parser.add_argument(
        '--convert-physics',
        action='store_true',
        help='Convert admitted Valve single-group rigid PHY into native S3 PHY',
    )
    parser.add_argument(
        '--physics-units', choices=['metres', 'inches'], help='Explicit source units for --convert-physics'
    )
    parser.add_argument(
        '--physics-basis',
        metavar='FILE.json',
        help='Optional JSON object containing an explicit orthonormal 3x3 matrix for --convert-physics',
    )
    parser.add_argument(
        '--convert-geometry', choices=['apex-v12.1-vg2'], help='Convert an explicit modern VG geometry-only profile'
    )
    parser.add_argument(
        '--bone-remap', metavar='FILE', help='Actual matching model bone-palette byte file for geometry-only conversion'
    )
    parser.add_argument(
        '--mesh-metadata', metavar='FILE', help='Actual matching shared 48-byte mesh metadata records for geometry-only conversion'
    )
    parser.add_argument(
        '--metadata-source', metavar='FILE.rmdl', help='Matching original RMDL file whose hash records the caller-declared geometry pairing'
    )
    parser.add_argument(
        '--metadata-profile',
        choices=['zeroed-shared-vg-mesh48', 's3-texture-streaming-mesh48'],
        help='Explicit verified matching mesh metadata interpretation; preserve source texture-streaming records with s3-texture-streaming-mesh48',
    )
    parser.add_argument(
        '--geometry-weight-profile',
        choices=['packed-three', 'packed-extended'],
        help='Explicit shared geometry skin interpretation',
    )

    def worker_count(value):
        try:
            return parse_workers(value)
        except ValueError as error:
            raise argparse.ArgumentTypeError(str(error)) from error

    parser.add_argument(
        '--workers',
        type=worker_count,
        default=None,
        help='Parallel project workers: auto (default) or a positive count',
    )
    parser.add_argument(
        '--executor',
        choices=['process', 'thread', 'serial'],
        default='process',
        help='Project execution backend; processes use multiple CPU cores',
    )
    parser.add_argument(
        '--target-season',
        type=int,
        choices=[3, 21],
        default=3,
        help='Loose RSEQ or explicit modern RRIG output season; model geometry remains S3',
    )
    parser.add_argument(
        '--section-mode',
        choices=['preserve', 'sampled'],
        default='preserve',
        help='Opt in to sampled conversion of admitted stall/resection layouts',
    )
    parser.add_argument(
        '--datapoint-profile',
        choices=['converter', 'template'],
        default='converter',
        help='Explicit datapoint addressing profile; never inferred',
    )
    parser.add_argument(
        '--datapoint-tail',
        choices=['reject', 'logical', 'padded'],
        default='reject',
        help='Explicit partial datapoint section layout',
    )
    parser.add_argument(
        '--datapoint-movement',
        choices=['dense', 'sparse-hold'],
        default='dense',
        help='Explicit datapoint root-motion key schedule',
    )
    parser.add_argument(
        '--inspect', action='store_true', help='Read source model metadata/dependencies without converting'
    )
    parser.add_argument(
        '--preserve-compatible-physics',
        action='store_true',
        help='Preserve validated native/Valve PHY through the verified S3 model compatibility path',
    )
    parser.add_argument(
        '--hierarchy-mode',
        choices=['reject', 'valve2013-full-weight-sampled', 'valve2013-ramp-sampled'],
        default='reject',
        help='Explicit source local-hierarchy baking policy',
    )
    parser.add_argument(
        '--hierarchy-position-error', type=float, default=0.01, help='Maximum baked hierarchy world-position error'
    )
    parser.add_argument(
        '--hierarchy-angle-error', type=float, default=0.001, help='Maximum baked hierarchy angular error in radians'
    )
    args = parser.parse_args(argv)
    try:
        if args.window_settings:
            if args.event_policy == 'preserve':
                parser.error('--window-settings needs --event-policy omit-prop-script-window; preserve keeps every window')
            from . import shared_scripts  # noqa: F401
            import anim_window_settings

            found = anim_window_settings.settings(d for _, d in anim_window_settings.scan(args.window_settings))
            if not found:
                parser.error('--window-settings has no animation window settings: ' + args.window_settings)
            # From here the policy itself carries the assets, so every conversion route treats it alike.
            args.event_policy = {'policy': args.event_policy, 'window_settings': sorted(found)}
            args.window_settings = None
        if args.inspect_geometry:
            allowed = {'source', 'output', 'inspect_geometry', 'source_profile', 'model_vg', 'additional_source'}
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Geometry inspection accepts only source and optional fresh output JSON')
            if args.source_profile == 'apex10':
                if len(args.additional_source) > 1:
                    parser.error('Native geometry inspection permits at most one comparison source')
                from .inspection import inspect_native_s3_geometry

                report = inspect_native_s3_geometry(
                    args.source,
                    vg_path=args.model_vg,
                    compare_source=args.additional_source[0] if args.additional_source else None,
                )
            else:
                if args.source_profile != 'source' or args.model_vg or args.additional_source:
                    parser.error('These geometry inspection controls require explicit --source-profile apex10')
                from .inspection import inspect_source_geometry

                report = inspect_source_geometry(args.source)
            if args.output:
                with Path(args.output).open('x', encoding='utf-8') as target:
                    json.dump(report, target, indent=2)
                print(
                    json.dumps(
                        {
                            'report': str(Path(args.output).resolve()),
                            'bad_normal_vertices': report.get('bad_normal_vertices'),
                            'source_geometry_exact': report.get('source_geometry_exact'),
                        }
                    )
                )
            else:
                print(json.dumps(report, indent=2))
            return 0
        if args.inspect_convex_precision:
            allowed = {'source', 'additional_source', 'output', 'inspect_convex_precision'}
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error(
                    'Convex precision inspection accepts source models, additional-source and optional fresh output JSON only'
                )
            from .collision import physics_file, source_collision
            from .bvh import inspect_convex_precision

            sources = [args.source, *args.additional_source]
            rows = []
            total = 0
            hulls = 0
            for filename in sources:
                data = read_input(filename)
                total += len(data)
                decoded = source_collision(data, physics_file(filename, data))
                hulls += len(decoded.sections)
                rows.append(
                    {
                        'source': str(Path(filename).resolve()),
                        'source_sha256': hashlib.sha256(data).hexdigest(),
                        'hulls': inspect_convex_precision(decoded.sections),
                    }
                )
            report = {
                'schema': 'resource-convex-precision-v1',
                'models': rows,
                'hulls': hulls,
                'target_consumer': '1402dac90 arbitrary float32 leaf scale; separately rounded native multiply/add',
                'runtime_validation': 'not performed',
            }
            if args.output:
                with Path(args.output).open('x', encoding='utf-8') as target:
                    json.dump(report, target, indent=2)
                print(json.dumps({'report': str(Path(args.output).resolve()), 'models': len(rows), 'hulls': hulls}))
            else:
                print(json.dumps(report, indent=2))
            return 0
        if args.modern_model_batch:
            allowed = {'source', 'output', 'workers', 'executor', 'modern_model_batch'}
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Modern model batch accepts only plan, output and worker controls')
            from .modern_model_batch import convert_modern_model_batch

            outputs, receipt = convert_modern_model_batch(args.source, workers=args.workers, backend=args.executor)
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if args.cache_surfaces or args.inspect_surface_cache or args.resolve_tf2_surface_ids:
            allowed = {
                'source',
                'output',
                'cache_surfaces',
                'refresh_cache',
                'inspect_surface_cache',
                'resolve_tf2_surface_ids',
            }
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Surface cache actions do not accept model/animation conversion controls')
            if (
                sum(bool(v) for v in (args.cache_surfaces, args.inspect_surface_cache, args.resolve_tf2_surface_ids))
                != 1
            ):
                parser.error('Choose one surface-cache action')
            from .surface_cache import create_surface_cache, refresh_surface_cache, load_surface_cache

            if args.resolve_tf2_surface_ids:
                if args.refresh_cache:
                    parser.error('Cache ID resolution does not refresh original catalog inputs')
                from .surface_cache import resolve_titanfall2_surface_cache

                catalog = resolve_titanfall2_surface_cache(args.source, destination=args.output)
            elif args.inspect_surface_cache:
                if args.output or args.refresh_cache:
                    parser.error('Cache inspection accepts only the cache path')
                catalog = load_surface_cache(args.source)
            else:
                if not args.output:
                    parser.error('--cache-surfaces requires an output JSON file')
                operation = refresh_surface_cache if args.refresh_cache else create_surface_cache
                catalog = operation(args.source, args.output, engine_profile=args.cache_surfaces)
            print(
                json.dumps(
                    {
                        'engine_profile': catalog['engine_profile'],
                        'definitions': len(catalog['material_definitions']),
                        'numeric_ids': len(catalog['surfaces']),
                        'id_policy': catalog['id_policy'],
                        'cache': catalog['cache'],
                        'operational_inputs': catalog['inputs'],
                    },
                    indent=2,
                )
            )
            return 0
        if args.refresh_cache:
            parser.error('--refresh-cache requires --cache-surfaces')
        if args.inspect_model_contract:
            allowed = {'source', 'asset_name', 'native_asset_manifest', 'inspect_model_contract'}
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Model-contract inspection takes source RSON, asset-name and native-asset-manifest only')
            if not args.asset_name or not args.native_asset_manifest:
                parser.error('Model-contract inspection requires --asset-name and --native-asset-manifest')
            from .model_contracts import load_external_model_contract

            proof = load_external_model_contract(
                args.source, owner_name=args.asset_name, asset_manifest=args.native_asset_manifest
            )
            print(json.dumps(proof, indent=2))
            return 0
        if args.rig_contract_asset_version != 4 and not args.inspect_rig_contract:
            parser.error('--rig-contract-asset-version requires --inspect-rig-contract')
        if args.native_rig_profile or args.inspect_rig_contract:
            allowed = {
                'source',
                'output',
                'asset_name',
                'native_rig_profile',
                'native_rig_rson',
                'native_asset_manifest',
                'native_sequence_root',
                'native_sequence_map',
                'inspect_rig_contract',
                'rig_contract_asset_version',
            }
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Native rig assembly does not accept model, animation-codec or worker conversion controls')
            if not args.asset_name or not args.native_asset_manifest:
                parser.error('Native rig ownership requires --asset-name and --native-asset-manifest')
            if args.inspect_rig_contract:
                if (
                    args.native_rig_profile
                    or args.output
                    or args.native_rig_rson
                    or args.native_sequence_root
                    or args.native_sequence_map
                ):
                    parser.error(
                        'Rig-contract inspection takes the source RSON, asset-name and native-asset-manifest only'
                    )
                from .rig_contracts import load_external_rig_contract

                result = load_external_rig_contract(
                    args.source,
                    asset_manifest=args.native_asset_manifest,
                    owner_name=args.asset_name,
                    asset_versions=(args.rig_contract_asset_version,),
                )
                print(json.dumps(result, indent=2))
                return 0
            if not args.native_rig_rson:
                parser.error('Native rig assembly requires --native-rig-rson')
            if bool(args.native_sequence_root) == bool(args.native_sequence_map):
                parser.error('Choose one --native-sequence-root or --native-sequence-map for complete payload closure')
            from .native_s3_rig_bundle import convert_native_rig_bundle

            controls = {}
            if args.native_sequence_map:
                control = Path(args.native_sequence_map).resolve()
                raw = read_input(control)
                selected = decode_control(raw)
                controls[control] = raw
            else:
                selected = args.native_sequence_root
            outputs, receipt = convert_native_rig_bundle(
                args.source,
                asset_name=args.asset_name,
                source_profile=args.native_rig_profile,
                dependency_rson=args.native_rig_rson,
                asset_manifest=args.native_asset_manifest,
                sequence_files=selected,
            )
            for control, raw in controls.items():
                if read_input(control, len(raw)) != raw:
                    raise ValueError('Native sequence control changed during assembly')
                receipt['inputs'][str(control)] = hashlib.sha256(raw).hexdigest()
            outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if args.native_rig_rson or args.native_asset_manifest or args.native_sequence_root or args.native_sequence_map:
            parser.error('Native rig ownership controls require --native-rig-profile or --inspect-rig-contract')
        if args.modern_rig_season is not None:
            complete = bool(args.rig_sequence_root or args.rig_sequence_map)
            allowed = {
                'source',
                'output',
                'asset_name',
                'modern_rig_season',
                'rig_sequence_order',
                'allow_unresolved_rig_sequences',
                'target_season',
                'rig_position_error',
                'rig_angle_error',
                'external_rig_contract',
                'rig_sequence_root',
                'rig_sequence_map',
            }
            if complete:
                allowed.update(
                    {
                        'workers',
                        'executor',
                        'datapoint_mode',
                        'section_mode',
                        'datapoint_profile',
                        'datapoint_tail',
                        'datapoint_movement',
                        'animation_data',
                        'event_policy',
                        'datapoint_basis',
                        'compression_error',
                    }
                )
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error(
                    'Modern rig metadata conversion does not accept model, geometry, sequence-codec or worker controls'
                )
            controls = {}
            common = dict(
                input_season=args.modern_rig_season,
                output_season=args.target_season,
                asset_name=args.asset_name,
                sequence_order_file=args.rig_sequence_order,
                external_contract_file=args.external_rig_contract,
                position_tolerance=args.rig_position_error,
                angular_tolerance=args.rig_angle_error,
            )
            if complete:
                if not args.external_rig_contract or args.allow_unresolved_rig_sequences:
                    parser.error(
                        'Complete modern rig conversion requires --external-rig-contract and resolved sequence ownership'
                    )
                if args.rig_sequence_root and args.rig_sequence_map:
                    parser.error('Choose --rig-sequence-root or --rig-sequence-map, not both')

                def control_value(file):
                    path = Path(file).resolve()
                    raw = read_input(path)
                    controls[path] = raw
                    return decode_control(raw)

                selected = control_value(args.rig_sequence_map) if args.rig_sequence_map else args.rig_sequence_root
                assets = control_value(args.animation_data) if args.animation_data else None
                from .modern_rig_project import convert_modern_rig_project

                outputs, receipt = convert_modern_rig_project(
                    args.source,
                    **common,
                    sequence_files=selected,
                    workers=args.workers,
                    backend=args.executor,
                    datapoint_mode=args.datapoint_mode,
                    section_mode=args.section_mode,
                    datapoint_profile=args.datapoint_profile,
                    datapoint_tail=args.datapoint_tail,
                    datapoint_movement=args.datapoint_movement,
                    animation_data=assets,
                    event_policy=args.event_policy,
                    datapoint_basis=args.datapoint_basis,
                    compression_error=args.compression_error,
                )
            else:
                from .modern_rig_bundle import convert_modern_rig_bundle

                outputs, receipt = convert_modern_rig_bundle(
                    args.source, **common, allow_unresolved_sequences=args.allow_unresolved_rig_sequences
                )
            for control, raw in controls.items():
                if read_input(control, len(raw)) != raw:
                    raise ValueError('Modern sequence control changed during conversion')
                receipt['inputs'][str(control)] = hashlib.sha256(raw).hexdigest()
            outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if (
            args.rig_sequence_order
            or args.external_rig_contract
            or args.rig_sequence_root
            or args.rig_sequence_map
            or args.allow_unresolved_rig_sequences
            or args.rig_position_error != 0.01
            or args.rig_angle_error != 0.001
        ):
            parser.error('Modern rig controls require --modern-rig-season')
        if args.source_profile == 'apex12.1':
            allowed = {
                'source',
                'output',
                'source_profile',
                'asset_name',
                'model_vg',
                'external',
                'material_map',
                'native_physics',
                'external_model_contract',
                'metadata_profile',
                'geometry_weight_profile',
                'event_policy',
                'datapoint_basis',
                'compression_error',
                'collision_map',
            }
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error(
                    'Modern model conversion accepts explicit model/VG, external animation, material and ownership controls only'
                )
            from .modern_model_bundle import convert_modern_model_bundle

            outputs, receipt = convert_modern_model_bundle(
                args.source,
                vg=args.model_vg,
                asset_name=args.asset_name,
                external=args.external,
                material_map_file=args.material_map,
                native_physics=args.native_physics,
                event_policy=args.event_policy,
                datapoint_basis=args.datapoint_basis,
                compression_error=args.compression_error,
                surface_mapping_file=args.collision_map,
                external_model_contract_file=args.external_model_contract,
                weight_profile=args.geometry_weight_profile or 'packed-three',
                metadata_profile=args.metadata_profile or 's3-texture-streaming-mesh48',
            )
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if args.model_vg or args.external_model_contract:
            parser.error('--model-vg and --external-model-contract require --source-profile apex12.1')
        if args.convert_geometry:
            allowed = {
                'source',
                'output',
                'asset_name',
                'convert_geometry',
                'bones',
                'bone_remap',
                'mesh_metadata',
                'metadata_source',
                'metadata_profile',
                'geometry_weight_profile',
            }
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('Geometry-only conversion does not accept model, animation, physics or worker controls')
            if not args.metadata_source or not args.metadata_profile or not args.geometry_weight_profile:
                parser.error(
                    'Geometry-only conversion requires metadata-source, metadata-profile and geometry-weight-profile; remap/mesh records are extracted from that RMDL unless both explicit files are supplied'
                )
            from .geometry_bundle import convert_geometry_bundle

            outputs, receipt = convert_geometry_bundle(
                args.source,
                source_profile=args.convert_geometry,
                bone_count=args.bones,
                bone_remap=args.bone_remap,
                mesh_metadata=args.mesh_metadata,
                metadata_source=args.metadata_source,
                metadata_profile=args.metadata_profile,
                weight_profile=args.geometry_weight_profile,
                asset_name=args.asset_name,
            )
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if (
            args.bone_remap
            or args.mesh_metadata
            or args.metadata_source
            or args.metadata_profile
            or args.geometry_weight_profile
        ):
            parser.error('Geometry metadata controls require --convert-geometry')
        if args.convert_physics:
            allowed = {'source', 'output', 'asset_name', 'convert_physics', 'physics_units', 'physics_basis'}
            if any(value != parser.get_default(key) for key, value in vars(args).items() if key not in allowed):
                parser.error('--convert-physics accepts only output, asset name, explicit units and optional basis')
            if not args.physics_units:
                parser.error('--convert-physics requires --physics-units')
            basis = 'native-ivp-to-source'
            if args.physics_basis:
                control = read_control(args.physics_basis)
                if set(control) != {'matrix'}:
                    parser.error('Physics basis JSON must contain only matrix')
                basis = control['matrix']
            from .physics_bundle import convert_physics_bundle

            outputs, receipt = convert_physics_bundle(
                args.source, asset_name=args.asset_name, source_units=args.physics_units, basis=basis
            )
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if args.physics_units or args.physics_basis:
            parser.error('Physics unit/basis controls require --convert-physics')
        if args.collision_map and (
            args.plan
            or args.project
            or args.rig_only
            or args.validate
            or args.inspect
            or args.inspect_physics
            or args.source.lower().endswith('.rseq')
            or args.source_profile != 'source'
        ):
            parser.error('--collision-map applies to standalone Source53 model conversion only')
        if args.collision_maps and not args.project:
            parser.error('--collision-maps requires --project')
        target_catalog = args.surface_manifest or args.surface_cache
        if args.surface_manifest and args.surface_cache:
            parser.error('Choose target manifest or portable cache')
        if args.source_surface_manifest and args.source_surface_cache:
            parser.error('Choose source manifest or portable cache')
        if (args.source_surface_manifest or args.source_surface_cache) and not target_catalog:
            parser.error('Source surface catalog requires a selected target surface catalog')
        if target_catalog and (
            args.collision_map
            or args.collision_maps
            or args.plan
            or args.rig_only
            or args.validate
            or args.inspect
            or args.inspect_physics
            or args.source.lower().endswith('.rseq')
            or args.source_profile != 'source'
        ):
            parser.error(
                'Surface catalogs apply to source model/project conversion and exclude explicit collision maps'
            )
        if args.collision_tolerance != 0.001 and not target_catalog:
            parser.error('--collision-tolerance requires a target surface manifest or cache')
        hierarchy_controls = (
            args.hierarchy_mode != 'reject'
            or args.hierarchy_position_error != 0.01
            or args.hierarchy_angle_error != 0.001
        )
        if hierarchy_controls and (
            args.plan
            or args.inspect
            or args.validate
            or args.inspect_physics
            or args.source.lower().endswith('.rseq')
            or args.source_profile != 'source'
        ):
            parser.error('Hierarchy controls apply to source model/library/project conversion only')
        if args.normal_tangent_profile != 'packed' and (
            args.rig_only
            or args.validate
            or args.inspect
            or args.inspect_physics
            or args.source.lower().endswith('.rseq')
            or args.source_profile != 'source'
        ):
            parser.error(
                'Float TBN applies only to original Source model or project conversion with matching material shaders'
            )
        if args.preserve_compatible_physics and (
            args.omit_physics
            or args.rig_only
            or args.plan
            or args.validate
            or args.inspect
            or args.inspect_physics
            or args.source.lower().endswith('.rseq')
            or args.source_profile != 'source'
        ):
            parser.error('Physics preservation applies to source model/project conversion and conflicts with omission')
        if args.inspect:
            if any(
                value != parser.get_default(key)
                for key, value in vars(args).items()
                if key not in ('source', 'inspect')
            ):
                parser.error('--inspect accepts only the source model path')
            result = inspect_source_model(args.source)
            print(json.dumps(result, indent=2))
            return 0 if result['supported'] else 2
        if (
            args.datapoint_profile != 'converter'
            or args.datapoint_tail != 'reject'
            or args.datapoint_movement != 'dense'
        ) and (
            not args.source.lower().endswith('.rseq')
            or args.plan
            or args.project
            or args.validate
            or args.inspect_physics
        ):
            parser.error('Datapoint layout policies apply to loose RSEQ conversion only')
        if args.section_mode != 'preserve' and (
            not args.source.lower().endswith('.rseq')
            or args.plan
            or args.project
            or args.validate
            or args.inspect_physics
        ):
            parser.error('--section-mode sampled applies to loose RSEQ conversion only')
        if args.target_season != 3 and (
            not args.source.lower().endswith('.rseq')
            or args.plan
            or args.project
            or args.validate
            or args.inspect_physics
        ):
            parser.error('--target-season 21 applies to loose RSEQ conversion only')
        standalone_parallel = (
            not args.plan
            and not args.validate
            and not args.inspect_physics
            and not args.source.lower().endswith('.rseq')
            and args.source_profile == 'source'
        )
        if not args.project and not standalone_parallel and (args.workers is not None or args.executor != 'process'):
            parser.error('Worker controls apply to source model/library or --project conversions')
        from .animations import validate_codec_controls

        validate_codec_controls(args.datapoint_basis, args.compression_error)
        if (
            args.event_policy != 'preserve' or args.datapoint_basis != 'preserve' or args.compression_error is not None
        ) and args.validate:
            parser.error('Event policy applies to conversion, not validation')
        if args.inspect_physics:
            if (
                args.output
                or args.plan
                or args.project
                or args.validate
                or args.rig_only
                or args.asset_name
                or args.omit_physics
                or args.material_map
                or args.library_map
                or args.additional_source
                or args.adapt_slide
                or args.bones is not None
                or args.input_season is not None
                or args.external
                or args.animation_data
                or args.output_map
                or args.cache_dir
                or args.verify_sources
                or args.native_physics
                or args.rest_rig
                or args.datapoint_mode != 'reject'
                or args.event_policy != 'preserve'
                or args.datapoint_basis != 'preserve'
                or args.compression_error is not None
                or args.source_profile != 'source'
            ):
                parser.error('--inspect-physics accepts only a source file and explicit profile')
            from .physics import parse_s3_physics, parse_valve_physics

            reader = parse_s3_physics if args.inspect_physics == 'apex-s3-phy20-id1' else parse_valve_physics
            print(json.dumps(reader(read_input(args.source)), indent=2))
            return 0
        if (args.rest_rig or args.datapoint_mode != 'reject') and (
            not args.source.lower().endswith('.rseq') or args.plan or args.project or args.validate
        ):
            parser.error('Rest rig and datapoint policies apply to loose RSEQ conversion only')
        if args.native_physics and (
            args.source.lower().endswith('.rseq')
            or args.plan
            or args.project
            or args.validate
            or args.rig_only
            or args.source_profile != 'source'
        ):
            parser.error('--native-physics applies to standalone source model conversion only')
        if args.validate:
            if args.cache_dir:
                parser.error('--cache-dir requires --project')
            if (
                args.output
                or args.plan
                or args.project
                or args.output_map
                or args.source_profile != 'source'
                or args.animation_data
                or args.rig_only
                or args.asset_name
                or args.omit_physics
                or args.material_map
                or args.library_map
                or args.additional_source
                or args.adapt_slide
                or args.bones is not None
                or args.input_season is not None
                or args.external
            ):
                parser.error('--validate accepts a directory and optional --verify-sources only')
            print(json.dumps(validate_bundle(args.source, verify_sources=args.verify_sources), indent=2))
            return 0
        if args.verify_sources:
            parser.error('--verify-sources requires --validate')
        if args.project:
            if args.plan or not args.output_map:
                parser.error('--project requires --output-map and excludes --plan')
            if (
                args.rig_only
                or args.material_map
                or args.asset_name
                or args.bones is not None
                or args.input_season is not None
                or args.external
                or args.animation_data
                or args.source_profile != 'source'
            ):
                parser.error('Standalone model/sequence options do not apply to --project')
            planner = plan_project
            catalog_options = {}
            if target_catalog:
                from .project_surfaces import plan_with_surface_catalog

                planner = plan_with_surface_catalog
                catalog_options = {
                    'surface_manifest': args.surface_manifest,
                    'surface_cache': args.surface_cache,
                    'source_surface_manifest': args.source_surface_manifest,
                    'source_surface_cache': args.source_surface_cache,
                    'position_tolerance': args.collision_tolerance,
                }
            plan = planner(
                [args.source, *args.additional_source],
                **catalog_options,
                library_sources=read_control(args.library_map) if args.library_map else None,
                profile={
                    'target': 'apex-s3',
                    'writer_schema': 1,
                    'omit_physics': args.omit_physics,
                    'adapt_slide': args.adapt_slide,
                    'preserve_compatible_physics': args.preserve_compatible_physics,
                    'normal_tangent_profile': args.normal_tangent_profile,
                    'collision_maps': read_control(args.collision_maps) if args.collision_maps else {},
                    'datapoint_basis': args.datapoint_basis,
                    'compression_error': args.compression_error,
                    'event_policy': args.event_policy,
                    'hierarchy_mode': args.hierarchy_mode,
                    'hierarchy_position_tolerance': args.hierarchy_position_error,
                    'hierarchy_angular_tolerance': args.hierarchy_angle_error,
                },
            )
            mapping = read_control(args.output_map)
            if args.cache_dir:
                outputs, receipt, hit = execute_cached_project(
                    plan, mapping, args.cache_dir, workers=args.workers, backend=args.executor
                )
            else:
                outputs, receipt = execute_project(plan, mapping, workers=args.workers, backend=args.executor)
            _publish(outputs, args.output, args.source, receipt)
            print(json.dumps(receipt['report'], indent=2))
            return 0
        if args.output_map:
            parser.error('--output-map requires --project')
        if args.cache_dir:
            parser.error('--cache-dir requires --project')
        if args.plan:
            if (
                args.rig_only
                or args.material_map
                or args.asset_name
                or args.omit_physics
                or args.bones is not None
                or args.input_season is not None
                or args.external
                or args.adapt_slide
                or args.animation_data
                or args.source_profile != 'source'
            ):
                parser.error('--plan accepts only sources and --library-map')
            plan = plan_project(
                [args.source, *args.additional_source],
                library_sources=read_control(args.library_map) if args.library_map else None,
                profile={
                    'target': 'apex-s3',
                    'writer_schema': 1,
                    'datapoint_basis': args.datapoint_basis,
                    'compression_error': args.compression_error,
                    'event_policy': args.event_policy,
                },
            )
            print(json.dumps(plan.to_dict(), indent=2))
            verify_plan(plan)
            return 0
        if args.additional_source or args.library_map:
            parser.error('--additional-source and --library-map require --plan')
        if args.source.lower().endswith('.rseq'):
            if args.bones is None or args.input_season is None:
                parser.error('Loose RSEQ requires --bones and --input-season')
            if (
                args.omit_physics
                or args.material_map
                or args.rig_only
                or args.adapt_slide
                or args.source_profile != 'source'
            ):
                parser.error('Model/rig options cannot be used with loose RSEQ')
            outputs, receipt = convert_sequence_bundle(
                args.source,
                bone_count=args.bones,
                input_season=args.input_season,
                external=args.external,
                asset_name=args.asset_name,
                rest_rig=args.rest_rig,
                datapoint_mode=args.datapoint_mode,
                event_policy=args.event_policy,
                datapoint_basis=args.datapoint_basis,
                compression_error=args.compression_error,
                output_season=args.target_season,
                section_mode=args.section_mode,
                datapoint_profile=args.datapoint_profile,
                datapoint_tail=args.datapoint_tail,
                datapoint_movement=args.datapoint_movement,
                animation_data=read_control(args.animation_data) if args.animation_data else None,
            )
        else:
            if args.bones is not None or args.input_season is not None or args.external or args.animation_data:
                parser.error('Sequence profile options apply to .rseq inputs only')
            if args.rig_only and args.source_profile != 'source':
                if args.omit_physics or args.material_map or args.adapt_slide:
                    parser.error('Embedded target bank extraction does not accept source geometry/slide policies')
                outputs, receipt = convert_rig_bundle(
                    args.source,
                    asset_name=args.asset_name,
                    embedded_profile=args.source_profile,
                    event_policy=args.event_policy,
                    datapoint_basis=args.datapoint_basis,
                    compression_error=args.compression_error,
                )
            elif args.source_profile == 'apex8':
                if (
                    args.rig_only
                    or args.adapt_slide
                    or args.material_map
                    or args.omit_physics
                    or args.event_policy != 'preserve'
                    or args.datapoint_basis != 'preserve'
                    or args.compression_error is not None
                ):
                    parser.error('Apex8 geometry preserves all model bytes; rewrite/omission options do not apply')
                outputs, receipt = convert_apex8_bundle(args.source, asset_name=args.asset_name)
            elif args.source_profile == 'apex10':
                parser.error('Explicit apex10 profile currently requires --rig-only bank extraction')
            elif args.rig_only:
                if args.omit_physics or args.material_map:
                    parser.error('Geometry policies do not apply to --rig-only')
                outputs, receipt = convert_rig_bundle(
                    args.source,
                    asset_name=args.asset_name,
                    adapt_slide=args.adapt_slide,
                    workers=args.workers,
                    backend=args.executor,
                    hierarchy_mode=args.hierarchy_mode,
                    hierarchy_position_tolerance=args.hierarchy_position_error,
                    hierarchy_angular_tolerance=args.hierarchy_angle_error,
                    event_policy=args.event_policy,
                    datapoint_basis=args.datapoint_basis,
                    compression_error=args.compression_error,
                )
            else:
                outputs, receipt = convert_bundle(
                    args.source,
                    asset_name=args.asset_name,
                    collision_mapping=read_control(args.collision_map) if args.collision_map else None,
                    surface_manifest=args.surface_manifest,
                    collision_tolerance=args.collision_tolerance,
                    surface_cache=args.surface_cache,
                    source_surface_manifest=args.source_surface_manifest,
                    source_surface_cache=args.source_surface_cache,
                    omit_physics=args.omit_physics,
                    adapt_slide=args.adapt_slide,
                    native_physics=args.native_physics,
                    preserve_compatible_physics=args.preserve_compatible_physics,
                    normal_tangent_profile=args.normal_tangent_profile,
                    hierarchy_mode=args.hierarchy_mode,
                    hierarchy_position_tolerance=args.hierarchy_position_error,
                    hierarchy_angular_tolerance=args.hierarchy_angle_error,
                    workers=args.workers,
                    backend=args.executor,
                    event_policy=args.event_policy,
                    datapoint_basis=args.datapoint_basis,
                    compression_error=args.compression_error,
                    material_map=read_control(args.material_map) if args.material_map else None,
                )
        _publish(outputs, args.output, args.source, receipt)
    except (ValueError, OSError) as error:
        print(f'Conversion refused: {error}', file=sys.stderr)
        return 2
    print(json.dumps(receipt['report'], indent=2))
    return 0


if __name__ == '__main__':
    sys.exit(main())
