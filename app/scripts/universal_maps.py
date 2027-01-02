"""Map stages for the Universal Tool. Native codecs and converters own formats.

This module coordinates registered native commands; it never parses BSP/RPAK
bytes, launches user-supplied executables, or substitutes map-specific assets.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import universal_pipeline as workflow

SCHEMA = 'resource-map-workflow-stage-v1'
# Bundled native map component shared by every native-backed stage.
NATIVE = (Path(__file__).resolve().parents[2] / 'build/resource_universal.exe')


def parser():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='action', required=True)
    from universal_map_tf2_s3_delivery import register

    register(sub)
    from universal_map_tf2_materials import register

    register(sub)
    import tfc_job

    tfc_job.register(sub)
    import tfc_installed

    tfc_installed.register(sub)
    import universal_map_audio_names

    universal_map_audio_names.register(sub)
    sub.add_parser('capabilities', help='Show connected modules and current stage boundaries')
    a = sub.add_parser(
        'install-published', help='Install an existing published map package without resolving or replaying producers'
    )
    a.add_argument('--package', required=True)
    a.add_argument('--install-dir', required=True)
    a.add_argument('--out', help='Fresh installation receipt file; default is the selected project cache')
    a = sub.add_parser(
        'prepare-editor-preview', help='Bind an editable map to converted materials and models without copying assets'
    )
    a.add_argument('--document', required=True)
    a.add_argument('--profile', required=True)
    a.add_argument('--package', required=True)
    a = sub.add_parser(
        'deliver', help='Resume configured map producers, publish the mod and clean its owned candidate automatically'
    )
    a.add_argument('--profile', help='Configured source-map profile path or shared-project artifact ID')
    a.add_argument(
        '--document',
        help='Selected editable map; otherwise resolved from configured producer ancestry for editor asset aliases',
    )
    a.add_argument('--job', help='Registered source-map producer or previous delivery job ID')
    a.add_argument('--workflow', help='Existing configured cross-module workflow path or artifact ID')
    a.add_argument(
        '--terminal-stage',
        help='Selected final map stage path/artifact; otherwise resolved from the configured job/profile',
    )
    a.add_argument(
        '--out', help='Persistent delivery workspace; default is shared-project cache keyed by the selection'
    )
    a.add_argument('--version', help='Release version; default retains the selected profile version')
    a.add_argument('--folder', help='Published mod folder; default uses the configured folder or ReSource_<map>')
    a.add_argument('--resume', dest='resume', action='store_true', default=True, help='Resume this delivery (default)')
    a.add_argument('--no-resume', dest='resume', action='store_false', help='Start a new delivery workspace')
    a.add_argument(
        '--cache', choices=('auto', 'off', 'refresh'), default='auto', help='Configured workflow producer cache policy'
    )
    a.add_argument('--workers', default='auto', help='Concurrent configured workflow stages')
    for flag in ('cpu-threads', 'memory-mib', 'gpu-workers', 'vram-mib'):
        a.add_argument('--' + flag, default='auto')
    a.add_argument(
        '--timeout',
        type=int,
        default=None,
        help='Per-producer timeout in seconds (default: jobTimeoutSeconds setting, else none)',
    )
    a.add_argument('--keep-candidate', action='store_true', help='Keep the owned generated candidate after publication')
    a.add_argument(
        '--no-editor-preview',
        action='store_true',
        help='Publish without changing the editable map asset companion, for example for an uninstalled diagnostic '
             'package',
    )
    a.add_argument(
        '--install-dir', help='Optionally replace this existing owned, registered map mod only when the game is closed'
    )
    a = sub.add_parser(
        'delivery-profile', help='Link successful project map stages into a fresh reusable delivery profile'
    )
    a.add_argument(
        '--base-profile', help='Existing source profile path/artifactID; required if project has multiple profiles'
    )
    a.add_argument(
        '--isolation-revision',
        help='Native package revision descending from the selected profile provider; retains existing scene and stages',
    )
    a.add_argument('--terminal-stage', help='Final chosen workflow receipt path or registered artifactID')
    a.add_argument('--from-job', help='Successful registered maps producer job supplying the terminal receipt')
    a.add_argument('--registry', help='Shared project override; otherwise active project context is used')
    a.add_argument('--version', help='Explicit release version; default retains the selected profile version')
    a.add_argument('--source-sha256', help='Explicit source identity for legacy collision-only terminal receipts')
    a.add_argument('--out', required=True, help='Fresh delivery profile JSON; existing files are never overwritten')
    a = sub.add_parser(
        'color-correction-assets', help='Recover genuine authored RAW LUTs using native source providers'
    )
    a.add_argument('--bootstrap', required=True)
    a.add_argument('--inventory', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--source-profile')
    a.add_argument('--target-profile')
    a = sub.add_parser(
        'convert-color-correction', help='Convert an authored LUT through explicit measured source/target domains'
    )
    a.add_argument('--input', required=True)
    a.add_argument('--source-profile', required=True)
    a.add_argument('--target-profile', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--cache-dir')
    a = sub.add_parser(
        'prepare-color-correction', help='Preserve authored source grading controls and bind genuine LUT assets'
    )
    a.add_argument('--bootstrap', required=True)
    a.add_argument('--assets', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'assemble-color-correction', help='Append source grading controls without rebuilding world geometry'
    )
    a.add_argument('input')
    a.add_argument('--color-correction', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--input-stage', help='Previous stage retaining latest sidecars when it reused its input BSP')
    a = sub.add_parser(
        'prepare-audio', help='Restore source client audio entities and compile original convex soundscape volumes'
    )
    a.add_argument('--bootstrap', required=True)
    a.add_argument('--out', required=True)
    a.add_argument(
        '--position-tolerance',
        type=float,
        default=0.01,
        help='Explicit source-unit convex displacement budget; native converter default0.01',
    )
    a = sub.add_parser(
        'assemble-particles', help='Refresh source-linked particle sidecars without rebuilding the native world'
    )
    a.add_argument('input')
    a.add_argument('--bootstrap', required=True)
    a.add_argument('--particle-contract', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'assemble-audio', help='Append source audio entities/convex contexts without rebuilding world geometry'
    )
    a.add_argument('input')
    a.add_argument('--audio', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser('cubemap-assets', help='Resolve and export native map runtime cubemap arrays')
    a.add_argument('request')
    a = sub.add_parser('environment-assets', help='Pack and privately bind environment texture dependencies')
    a.add_argument('request')
    a = sub.add_parser('assemble-cubemaps', help='Attach genuine source cube-array sample metadata to target BSP')
    a.add_argument('input')
    a.add_argument('--cubemap-assets', required=True)
    a.add_argument('--out', required=True)
    from universal_map_direct_environment import register

    register(sub)
    a = sub.add_parser('assemble-sky', help='Restore source visibility-cell ownership and projected-sky cameras')
    a.add_argument('--water-bindings', help='Source cell indices bound to explicit S3 leaf-water records')
    a.add_argument('input', help='Final environment/collision BSP')
    for flag in ('spawn-sidecar', 'bootstrap', 'source-bsp', 'attributes', 'serialization', 'model-bindings', 'out'):
        a.add_argument('--' + flag, required=True)
    from universal_map_tf2_s3_entities import register

    register(sub)
    a = sub.add_parser(
        'bootstrap-player-spawns',
        help='Restore original registered human/team spawnpoints using the installed SDK gameplay flow',
    )
    for flag in ('bootstrap', 'map', 'out'):
        a.add_argument('--' + flag, required=True)
    a.add_argument('--playlist', help='A playlist that the game has; no game rules are generated')
    a.add_argument('--game-root', help='Folder of the game, needed with --playlist')
    a = sub.add_parser(
        'bind-source-lighting',
        help='Measure source atlas, directional lighting and vertex/page ownership without claiming target equivalence',
    )
    a.add_argument('input', help='Recovered editable map project')
    for flag in ('attributes', 'source-bsp', 'out'):
        a.add_argument('--' + flag, required=True)
    a = sub.add_parser('prepare-source-test', help='Prepare a generic receipt-bound source-conversion test candidate')
    a.add_argument('--profile', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'package-source-test', help='Publish an explicit source-analysis test mod with native stream relocation'
    )
    a.add_argument(
        '--keep-candidate', action='store_true', help='Retain the generated candidate copy after successful publication'
    )
    for flag in ('candidate', 'profile', 'parent', 'folder', 'map', 'version'):
        a.add_argument('--' + flag, required=True)
    a = sub.add_parser(
        'assemble-scene', help='Attach native private props and preserved source spawn to target render analysis'
    )
    a.add_argument('input', help='Target render BSP')
    for flag in (
        'static-props',
        'serialization',
        'model-bindings',
        'bootstrap-entities',
        'render-receipt',
        'material-bindings',
    ):
        a.add_argument('--' + flag, required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--source-bsp', help='Pinned source BSP for mixed render-category verification')
    a.add_argument(
        '--source-prop-lighting',
        action='store_true',
        help='Bind source spatial prop lighting and world-light referents from the pinned source BSP',
    )
    a = sub.add_parser('assemble-environment', help='Restore source environment regions after world collision assembly')
    a.add_argument('input', help='Final target BSP with world collision')
    for flag in ('spawn-sidecar', 'bootstrap', 'source-bsp', 'out'):
        a.add_argument('--' + flag, required=True)
    a.add_argument(
        '--halfspace-error-budget',
        type=float,
        help='Explicit geometric tolerance for source query volumes; default is exact',
    )
    a.add_argument('--environment-assets', help='Private source environment texture bindings')
    a = sub.add_parser(
        'assemble-render-native32',
        help='Match source-linked world geometry to verified converted WLDC/native32 shaders',
    )
    a.add_argument('input', help='Recovered editable map project')
    for flag in ('attributes', 'material-bindings', 'unlit-base', 'out'):
        a.add_argument('--' + flag, required=True)
    a.add_argument('--source-bsp', help='Pinned source BSP supplying native render-category ranges')
    a.add_argument(
        '--source-sky-only-analysis',
        action='store_true',
        help='Explicit incomplete lighting analysis; requires actual source BSP and does not preserve '
        'realtime lighting',
    )
    a.add_argument(
        '--source-rtl-analysis',
        action='store_true',
        help='Preserve source sky and all four realtime light contributions using native S3 visibility storage',
    )
    a = sub.add_parser(
        'assemble-render', help='Emit source-linked target analysis geometry with converted private material providers'
    )
    a.add_argument('input', help='Recovered editable map project')
    a.add_argument('--attributes', required=True)
    a.add_argument('--material-bindings', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--source-bsp', help='Pinned source BSP supplying native render-category ranges')
    a = sub.add_parser(
        'bind-render', help='Bind source native render records to recovered object and triangle identities'
    )
    a.add_argument('input', help='Recovered editable map project')
    a.add_argument('--attributes', required=True, help='Hash-bound native render sidecar')
    a.add_argument('--out', required=True, help='Fresh output directory')
    a = sub.add_parser(
        'prepare-collision-base',
        help='Prepare hash-bound analysis base with explicit physical materials and native props',
    )
    a.add_argument('input', help='Analysis render/template BSP')
    a.add_argument('--material-names', required=True, help='Source-indexed physical material names JSON')
    a.add_argument('--static-props', help='Native serialized prop dictionary')
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'preserve-render', help='Retain exact source native render records and known lightmap attributes'
    )
    a.add_argument('input', help='Source BSP')
    a.add_argument('--out', required=True, help='Fresh output directory')
    a = sub.add_parser(
        'bootstrap-entities',
        help='Prepare explicit original world/player-start load-test subset, retaining every deferred source entity',
    )
    a.add_argument('--entity-bindings', required=True)
    a.add_argument(
        '--include-environment',
        action='store_true',
        help='Preserve registered source environment KVs for analysis; unresolved compiled bindings remain explicit',
    )
    a.add_argument('--out', required=True, help='Fresh output directory')
    a = sub.add_parser('native-class-facts', help='Recover entity factory registrations from a static target PE')
    a.add_argument('--target-binary', '--input', required=True)
    a.add_argument('--native-analysis', help='Native Analysis rtti JSON for this binary')
    a.add_argument('--out', required=True, help='Fresh JSON file')
    a = sub.add_parser('bind-entities', help='Join preserved source entity KVs with native class and model evidence')
    a.add_argument('--entity-inventory', required=True)
    a.add_argument('--model-bindings', required=True)
    a.add_argument('--native-class-facts', required=True)
    a.add_argument('--entity-schema')
    a.add_argument('--out', required=True)
    a = sub.add_parser('inspect-entities', help='Inspect recovered source entity KVs with the native map codec')
    a.add_argument('input', help='Recovered editable map project')
    a.add_argument('--out', required=True, help='Fresh output directory')
    a = sub.add_parser(
        'serialize-props', help='Serialize source-linked native static props using verified converted model bindings'
    )
    a.add_argument('input', help='TF|2 BSP37 for direct sprp13 conversion or recovered editable map project')
    a.add_argument('--model-bindings', required=True)
    a.add_argument(
        '--preserve-source-render-classes',
        help='Hash-bound recovery receipt for explicit analysis-only source class preservation',
    )
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'isolate-package', help='Privately namespace all converted package assets using the existing typed writer'
    )
    a.add_argument('input', help='Converted native S3 RPAK')
    a.add_argument('--map-name', required=True)
    a.add_argument('--source-package', action='append', default=[], help='Explicit additional dependency provider')
    a.add_argument('--out', required=True)
    a = sub.add_parser('apply-collision', help='Apply an independently validated analysis-only world packet')
    a.add_argument('input', help='S3 render/template BSP bound by packet hashes')
    a.add_argument('--packet', required=True)
    a.add_argument('--source-sha256', required=True)
    a.add_argument('--out', required=True, help='Fresh analysis output folder')
    a.add_argument('--analysis-only', required=True, action='store_true')
    for action in ('inspect', 'recover', 'resolve', 'bind-materials', 'plan-models', 'bind-models'):
        q = sub.add_parser(action)
        q.add_argument('input', help='Compiled source BSP; native codec selects the profile')
        q.add_argument('--out', required=True, help='Fresh isolated output directory')
        q.add_argument(
            '--source-package', action='append', default=[], help='Explicit source provider snapshot; repeat as needed'
        )
        if action == 'bind-materials':
            q.add_argument('--tf2-surfaces', action='store_true', help='Use TF|2 world material naming')
        q.add_argument(
            '--converted-manifest',
            action='append',
            default=[],
            help='Existing converted packing manifest; repeat as needed for binding',
        )
        q.add_argument(
            '--model-resolution', help='Existing exported model providers and porting batch settings as JSON'
        )
        q.add_argument('--recovery-receipt', help='Matching recovery receipt including sidecar model requirements')
        q.add_argument(
            '--native-export-receipt', help='Complete private package native export receipt for model binding'
        )
        q.add_argument(
            '--conversion-receipt', action='append', default=[], help='Exact native converter conversion.json receipt'
        )
        q.add_argument('--isolation-receipt', help='Existing native private package isolation receipt')
        q.add_argument('--partition-root', help='Folder containing decoded declared entity sidecars')
        q.add_argument(
            '--gpu-preview', action='store_true', help='Validate actual source texture bindings on the hardware GPU'
        )
        q.add_argument(
            '--collision-ir',
            action='store_true',
            help='Retain measured source collision tables as neutral IR; no target collision claim',
        )
    return p


def _call(host, args, log):
    # The host path is supplied by the Universal Tool worker, never by a plan.
    with log.open('wb') as stdout, log.with_suffix(log.suffix + '.stderr').open('wb') as stderr:
        result = subprocess.run(
            [str(host), *map(str, args)],
            stdin=subprocess.DEVNULL,
            stdout=stdout,
            stderr=stderr,
            timeout=workflow.configured_timeout('subprocessTimeoutSeconds'),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if result.returncode:
        raise RuntimeError('Universal Tool native map stage failed. See ' + str(log) + ' and ' + str(log) + '.stderr')
    if log.stat().st_size > 512 * 1024 * 1024:
        raise ValueError('Native map-stage JSON exceeds 512 MiB')
    with log.open('rb') as stream:
        data = json.load(stream)
    if not isinstance(data, dict):
        raise ValueError('Native map stage did not return an object')
    return data


def _save(path, value):
    with path.open('x', encoding='utf-8') as stream:
        json.dump(value, stream, indent=2, allow_nan=False)
        stream.write('\n')


def main(argv, host):
    if argv[:1] == ['deliver']:
        from universal_map_delivery_run import run as run_delivery
    a = parser().parse_args(argv)
    if a.action == 'native-class-facts':
        from universal_map_native_classes import derive

        result = derive(a.target_binary, a.native_analysis)
        _save(workflow.path(a.out), result)
        print(json.dumps(dict(output=a.out, binary_sha256=result['binary_sha256'], count=len(result['facts']))))
        return 0
    if a.action == 'repair-audio-names':
        from universal_map_audio_names import run as repair_audio_names

        result = repair_audio_names(a)
        print(
            json.dumps(
                dict(
                    mods=[
                        dict(
                            mod=r['mod'],
                            applied=r['applied'],
                            changed_files=r['changed_files'],
                            changes=sum(len(f['changes']) for f in r['files']),
                            problems=len(r['problems']),
                        )
                        for r in result['reports']
                    ]
                ),
                allow_nan=False,
            )
        )
        return 0
    if a.action == 'tf2-s3-delivery':
        from universal_map_tf2_s3_delivery import run

        print(json.dumps(run(a), allow_nan=False))
        return 0
    if a.action == 'convert-tf2-s3-entities':
        from universal_map_tf2_s3_entities import run

        print(json.dumps(run(a, workflow)))
        return 0
    if a.action == 'installed-maps':
        import tfc_installed

        print(json.dumps(tfc_installed.installed_maps(a.source_game)))
        return 0
    if a.action == 'convert-installed':
        import tfc_installed

        return tfc_installed.run(a, host)
    if a.action == 'convert-tf2':
        import tfc_job

        return tfc_job.run(a, host)
    if a.action == 'install-published':
        from universal_map_delivery_run import install_published

        print(json.dumps(install_published(a.package, a.install_dir, a.out), allow_nan=False))
        return 0
    if a.action == 'prepare-editor-preview':
        from universal_map_editor_assets import prepare

        print(json.dumps(prepare(a.document, a.profile, a.package), allow_nan=False))
        return 0
    if a.action == 'deliver':
        result = run_delivery(a, host)
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'assemble-particles':
        from modules.RePort.porting.source_map_particles import assemble_sidecar

        result = assemble_sidecar(a.input, a.bootstrap, a.particle_contract, a.out)
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'delivery-profile':
        from universal_map_delivery import derive

        result = derive(
            output=a.out,
            base_profile=a.base_profile,
            terminal_stage=a.terminal_stage,
            from_job=a.from_job,
            registry=a.registry,
            version=a.version,
            source_sha256=a.source_sha256,
            isolation_revision=a.isolation_revision,
        )
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'color-correction-assets':
        from universal_map_color_correction_assets import prepare

        result = prepare(a.bootstrap, a.inventory, a.out, host, a.source_profile, a.target_profile)
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'convert-color-correction':
        from universal_map_color_correction_conversion import convert

        result = convert(a.input, a.source_profile, a.target_profile, a.out, a.cache_dir)
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'prepare-color-correction':
        from universal_map_color_correction import prepare

        result = prepare(a.bootstrap, a.assets, a.out)
        print(json.dumps(result, allow_nan=False))
        return 0
    if a.action == 'assemble-color-correction':
        native = NATIVE
        inputs = [workflow.path(v) for v in (a.input, a.color_correction)]
        destination = workflow.path(a.out)
        if (
            not native.is_file()
            or native.is_symlink()
            or any(not v.is_file() for v in inputs)
            or destination.exists()
            or not destination.parent.is_dir()
        ):
            raise ValueError('Color-correction assembly requires native component, actual inputs and fresh output')
        arguments = ['map-source-color-correction', *inputs, destination]
        if a.input_stage:
            arguments += ['--input-stage', workflow.path(a.input_stage)]
        report = _call(native, arguments, destination.with_suffix('.log'))
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(inputs[0]),
            input_sha256=report['input_sha256'],
            native=report,
        )
        if a.input_stage:
            prior = workflow.path(a.input_stage)
            with prior.open('rb') as stream:
                stage_sha256 = hashlib.file_digest(stream, 'sha256').hexdigest()
            result.update(input_stage=str(prior), input_stage_sha256=stage_sha256)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'prepare-audio':
        from universal_map_audio import prepare

        report = prepare(a.bootstrap, a.out, position_tolerance=a.position_tolerance)
        print(
            json.dumps(
                dict(
                    schema=SCHEMA,
                    stage=a.action,
                    source_sha256=report['source_sha256'],
                    audio=str(Path(a.out) / 'audio.json'),
                    restored_counts=report['restored_counts'],
                    deferred=len(report['deferred_audio']),
                    sound_assets_converted=False,
                    runtime_verified=False,
                )
            )
        )
        return 0
    if a.action == 'assemble-audio':
        native = NATIVE
        if not native.is_file() or native.is_symlink():
            raise ValueError('Bundled native map component is unavailable')
        inputs = [workflow.path(v) for v in (a.input, a.audio)]
        destination = workflow.path(a.out)
        if any(not v.is_file() for v in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Audio assembly needs regular inputs and a fresh output directory')
        report = _call(native, ['map-source-audio', *inputs, destination], destination.with_suffix('.log'))
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(inputs[0]),
            input_sha256=report['input_sha256'],
            native=report,
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'cubemap-assets':
        import universal_map_cubemaps

        request = json.loads(workflow.path(a.request).read_text(encoding='utf-8-sig'))
        print(json.dumps(universal_map_cubemaps.prepare(request, host), allow_nan=False))
        return 0
    if a.action == 'environment-assets':
        import universal_map_environment_assets

        return universal_map_environment_assets.main([a.request], host)
    if a.action == 'capabilities':
        import universal_project

        selected_project = universal_project.active_project_path()
        export_receipts = universal_project.resolve_export_receipts()
        print(
            json.dumps(
                dict(
                    schema=SCHEMA,
                    implementation='universal-tool-modules',
                    project=str(selected_project) if selected_project else None,
                    inspection_cache=(
                        str(universal_project.cache_path('texture-comparisons')) if selected_project else None
                    ),
                    port_work_cache=str(universal_project.cache_path('port-work')) if selected_project else None,
                    registered_texture_export_receipts=len(export_receipts),
                    stages=[
                        'convert-tf2-s3-entities',
                        'bootstrap-entities',
                        'bind-render',
                        'prepare-collision-base',
                        'preserve-render',
                        'bind-entities',
                        'inspect-entities',
                        'inspect',
                        'recover',
                        'resolve',
                        'bind-materials',
                        'plan-models',
                        'bind-models',
                        'apply-collision',
                        'isolate-package',
                        'serialize-props',
                    ],
                    conversion_modules=[
                        'porting',
                        'models',
                        'materials',
                        'shaders',
                        'shader-native',
                        'material-buffer',
                    ],
                    publication_modules=['packing', 'retriever', 'map-compiler', 'map-mod-packaging'],
                    source_codecs=['respawn-tf2-bsp37'],
                    target_profiles=['apex-s3'],
                    policy='Exact providers, explicit unsupported routes; no map-specific replacements',
                    engine_ready=False,
                )
            )
        )
        return 0
    native = NATIVE
    if not native.is_file() or native.is_symlink():
        raise ValueError('Bundled native map component is unavailable')
    if a.action == 'convert-materials':
        from universal_map_tf2_materials import convert

        return convert(a, native, _call, _save)
    if a.action == 'bind-source-lighting':
        inputs = [workflow.path(v) for v in (a.input, a.attributes, a.source_bsp)]
        destination = workflow.path(a.out)
        if any(not v.is_file() for v in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Source lighting needs regular pinned inputs and a fresh output directory')
        destination.mkdir()
        report = _call(native, ['map-source-lightmap-bindings', *inputs], destination / 'bindings.log')
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'assemble-cubemaps':
        inputs = [workflow.path(v) for v in (a.input, a.cubemap_assets)]
        destination = workflow.path(a.out)
        if any(not v.is_file() for v in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Runtime cube assembly needs regular inputs and a fresh output directory')
        report = _call(native, ['map-source-cubemaps', *inputs, destination], destination.with_suffix('.log'))
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(inputs[0]),
            input_sha256=report['input_sha256'],
            native=report,
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'convert-environment':
        from universal_map_direct_environment import convert

        print(json.dumps(convert(a, native, _call, _save, SCHEMA), allow_nan=False))
        return 0
    if a.action == 'assemble-sky':
        inputs = [
            workflow.path(v)
            for v in (
                a.input,
                a.spawn_sidecar,
                a.bootstrap,
                a.source_bsp,
                a.attributes,
                a.serialization,
                a.model_bindings,
            )
        ]
        destination = workflow.path(a.out)
        if any(not v.is_file() for v in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Sky routing needs regular source inputs and a fresh output directory')
        arguments = ['map-source-sky-routing', *inputs, destination]
        if a.water_bindings:
            arguments += ['--water-bindings', workflow.path(a.water_bindings)]
        report = _call(native, arguments, destination.with_suffix('.log'))
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(inputs[0]),
            input_sha256=report['input_sha256'],
            native=report,
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'assemble-environment':
        inputs = [workflow.path(v) for v in (a.input, a.spawn_sidecar, a.bootstrap, a.source_bsp)]
        destination = workflow.path(a.out)
        if any(not v.is_file() for v in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Environment assembly needs regular inputs and a fresh output directory')
        arguments = ['map-source-environment', *inputs, destination]
        if a.halfspace_error_budget is not None:
            arguments += ['--halfspace-error-budget', str(a.halfspace_error_budget)]
        if a.environment_assets:
            arguments += ['--environment-assets', workflow.path(a.environment_assets)]
        report = _call(native, arguments, destination.with_suffix('.log'))
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(inputs[0]),
            input_sha256=report['input_sha256'],
            native=report,
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'prepare-source-test':
        from universal_map_source_package import prepare_source_test_candidate

        report = prepare_source_test_candidate(a.profile, a.out)
        print(json.dumps(report))
        return 0
    if a.action == 'package-source-test':
        parent = workflow.path(a.parent)
        if not parent.is_dir():
            raise ValueError('Package parent must be an existing directory')
        package_args = [
            'map-package-mod',
            '--candidate',
            workflow.path(a.candidate),
            '--parent',
            parent,
            '--folder',
            a.folder,
            '--map',
            a.map,
            '--version',
            a.version,
            '--source-analysis',
            workflow.path(a.profile),
        ]
        profile = workflow.read(a.profile)
        if profile.get('particle_residency_contract'):
            package_args += ['--particle-contract', workflow.path(profile['particle_residency_contract'])]
        if profile.get('match_script'):
            package_args += ['--match-script', workflow.path(profile['match_script'])]
        report = _call(native, package_args, parent / (a.folder + '.package.log'))
        from universal_map_source_package import prune_published_candidate

        cleanup = prune_published_candidate(
            a.candidate, a.profile, report, keep=a.keep_candidate or profile.get('keep_candidate') is True
        )
        print(
            json.dumps(
                dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report, candidate_cleanup=cleanup)
            )
        )
        return 0
    if a.action == 'assemble-scene':
        inputs = [
            workflow.path(v) for v in (a.input, a.static_props, a.serialization, a.model_bindings, a.bootstrap_entities)
        ]
        destination = workflow.path(a.out)
        if any(not p.is_file() for p in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Scene assembly requires regular inputs and a fresh output folder')
        args = [
            'map-source-scene-assembly',
            *inputs,
            destination,
            '--render-receipt',
            workflow.path(a.render_receipt),
            '--material-bindings',
            workflow.path(a.material_bindings),
        ]
        if a.source_prop_lighting and not a.source_bsp:
            raise ValueError('Source prop lighting requires the actual pinned source BSP')
        if a.source_bsp:
            pinned = workflow.path(a.source_bsp)
            if not pinned.is_file():
                raise ValueError('Pinned source BSP must be a regular input file')
            args.append(pinned)
        if a.source_prop_lighting:
            args.append('--source-prop-lighting')
        report = _call(native, args, destination.parent / (destination.name + '.assemble.log'))
        result = dict(schema=SCHEMA, stage=a.action, analysis_only=True, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'assemble-render-native32':
        inputs = [workflow.path(v) for v in (a.input, a.attributes, a.material_bindings, a.unlit_base)]
        destination = workflow.path(a.out)
        if any(not p.is_file() for p in inputs) or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Native32 assembly requires regular inputs and a fresh output folder')
        args = ['map-source-world-render-native32-analysis', *inputs, destination / 'world-native32-analysis.bsp']
        if a.source_sky_only_analysis and a.source_rtl_analysis:
            raise ValueError('Choose one source lighting transfer mode')
        if (a.source_sky_only_analysis or a.source_rtl_analysis) and not a.source_bsp:
            raise ValueError('Source lighting transfer requires the actual pinned source BSP')
        if a.source_bsp:
            pinned = workflow.path(a.source_bsp)
            if not pinned.is_file():
                raise ValueError('Pinned source BSP must be a regular input file')
            args.append(pinned)
        if a.source_sky_only_analysis:
            args.append('--source-sky-only-analysis')
        if a.source_rtl_analysis:
            args.append('--source-rtl-analysis')
        destination.mkdir()
        report = _call(native, args, destination / 'assemble.log')
        _save(destination / 'render-receipt.json', report)
        result = dict(schema=SCHEMA, stage=a.action, analysis_only=True, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'assemble-render':
        source = workflow.path(a.input)
        attributes = workflow.path(a.attributes)
        materials = workflow.path(a.material_bindings)
        destination = workflow.path(a.out)
        if (
            any(not p.is_file() for p in (source, attributes, materials))
            or destination.exists()
            or not destination.parent.is_dir()
        ):
            raise ValueError('Render assembly requires regular inputs and a fresh output folder')
        args = [
            'map-source-world-render-analysis',
            source,
            attributes,
            materials,
            destination / 'world-render-analysis.bsp',
        ]
        if a.source_bsp:
            pinned = workflow.path(a.source_bsp)
            if not pinned.is_file():
                raise ValueError('Pinned source BSP must be a regular input file')
            args.append(pinned)
        destination.mkdir()
        report = _call(native, args, destination / 'assemble.log')
        _save(destination / 'render-receipt.json', report)
        result = dict(schema=SCHEMA, stage=a.action, analysis_only=True, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'bind-render':
        source = workflow.path(a.input)
        attributes = workflow.path(a.attributes)
        destination = workflow.path(a.out)
        if not source.is_file() or not attributes.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Render binding needs regular project/attribute inputs and a fresh output folder')
        destination.mkdir()
        report = _call(native, ['map-bsp-render-bindings', source, attributes], destination / 'bind.log')
        _save(destination / 'render-bindings.json', report)
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'prepare-collision-base':
        source = workflow.path(a.input)
        names = workflow.path(a.material_names)
        destination = workflow.path(a.out)
        if not source.is_file() or not names.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Collision analysis preparation needs regular inputs and a fresh output folder')
        args = ['map-collision-binding-base', source, names, destination / 'binding-base.bsp']
        if a.static_props:
            args += ['--static-props', workflow.path(a.static_props)]
        destination.mkdir()
        report = _call(native, args, destination / 'prepare.log')
        _save(destination / 'material-name-offsets.json', report)
        result = dict(schema=SCHEMA, stage=a.action, analysis_only=True, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'preserve-render':
        source = workflow.path(a.input)
        destination = workflow.path(a.out)
        if not source.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Render preservation needs a regular source BSP and a fresh output folder')
        destination.mkdir()
        report = _call(
            native, ['map-bsp-render-attributes', source, destination / 'world.rattrs'], destination / 'preserve.log'
        )
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'bootstrap-player-spawns':
        from universal_map_spawns import restore

        report = restore(a.bootstrap, a.out, map_name=a.map, playlist=a.playlist, game=a.game_root)
        print(
            json.dumps(
                dict(
                    schema=SCHEMA,
                    stage=a.action,
                    bootstrap_receipt=str(Path(a.out) / 'bootstrap.json'),
                    restored_human_spawns=report['human_spawn_count'],
                    team_counts=report['human_spawn_team_counts'],
                    engine_ready=False,
                )
            )
        )
        return 0
    if a.action == 'bootstrap-entities':
        from universal_map_entities import build_world_bootstrap_entities

        source = workflow.path(a.entity_bindings)
        destination = workflow.path(a.out)
        if not source.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Entity bootstrap requires a regular receipt and fresh output folder')
        report = build_world_bootstrap_entities(workflow.read(source), include_environment=a.include_environment)
        report['input_receipt_sha256'] = hashlib.sha256(source.read_bytes()).hexdigest()
        destination.mkdir()
        with (destination / 'entities.ent').open('x', encoding='utf-8', newline='\n') as stream:
            stream.write(report['entity_text'])
        _save(destination / 'bootstrap.json', report)
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            engine_ready=False,
            gamemode_parity=False,
            entity_text='entities.ent',
            bootstrap_receipt='bootstrap.json',
            included_entities=report['included_entity_count'],
            deferred_entities=report['deferred_entity_count'],
            entity_text_sha256=report['entity_text_sha256'],
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'bind-entities':
        from universal_map_entities import build_entity_bindings

        destination = workflow.path(a.out)
        if destination.exists() or not destination.parent.is_dir():
            raise ValueError('Entity binding requires a fresh output folder')
        bindings = build_entity_bindings(
            workflow.read(a.entity_inventory),
            workflow.read(a.model_bindings),
            workflow.read(a.native_class_facts),
            workflow.read(a.entity_schema) if a.entity_schema else None,
        )
        destination.mkdir()
        _save(destination / 'entity-bindings.json', bindings)
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, entity_bindings='entity-bindings.json')
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'inspect-entities':
        source = workflow.path(a.input)
        destination = workflow.path(a.out)
        if not source.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Entity inspection needs a regular project and a fresh output folder')
        destination.mkdir()
        report = _call(
            native, ['map-inspect-entities', source, destination / 'entities.json'], destination / 'inspect.log'
        )
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'serialize-props':
        source = workflow.path(a.input)
        bindings = workflow.path(a.model_bindings)
        destination = workflow.path(a.out)
        if not source.is_file() or not bindings.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Static prop serialization needs two regular inputs and a fresh output folder')
        args = ['map-serialize-static-props', source, bindings, destination]
        if a.preserve_source_render_classes:
            args += ['--preserve-source-render-classes', workflow.path(a.preserve_source_render_classes)]
        report = _call(native, args, destination.parent / (destination.name + '.serialize.log'))
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'isolate-package':
        package = workflow.path(a.input)
        destination = workflow.path(a.out)
        if not package.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Package isolation needs a regular package and a fresh output folder')
        args = ['map-isolate-package', package, '--map-name', a.map_name, '--out', destination]
        for path in a.source_package:
            args += ['--provider', workflow.path(path)]
        report = _call(native, args, destination.parent / (destination.name + '.isolation.log'))
        result = dict(schema=SCHEMA, stage=a.action, engine_ready=False, native=report)
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    if a.action == 'apply-collision':
        base = workflow.path(a.input)
        packet = workflow.path(a.packet)
        destination = workflow.path(a.out)
        if not base.is_file() or not packet.is_file() or destination.exists() or not destination.parent.is_dir():
            raise ValueError('Analysis collision stage needs two regular inputs and a fresh output folder')
        if len(a.source_sha256) != 64 or any(c not in '0123456789abcdef' for c in a.source_sha256):
            raise ValueError('A pinned source SHA-256 is required')
        destination.mkdir()
        report = _call(
            native,
            [
                'map-apply-world-collision',
                base,
                packet,
                destination / 'world-collision-analysis.bsp',
                '--source-sha256',
                a.source_sha256,
                '--analysis-only',
            ],
            destination / 'apply.log',
        )
        result = dict(
            schema=SCHEMA,
            stage=a.action,
            source_sha256=a.source_sha256,
            base=str(base),
            packet=str(packet),
            analysis_only=True,
            engine_ready=False,
            native=report,
        )
        _save(destination / 'stage.json', result)
        print(json.dumps(result))
        return 0
    source = workflow.path(a.input)
    if not source.is_file():
        raise ValueError('Map stage requires a regular source file')
    destination = workflow.path(a.out)
    if destination.exists() or destination == source or destination.is_relative_to(source):
        raise ValueError('Map stage requires a fresh output directory')
    if not destination.parent.is_dir():
        raise ValueError('Map stage output parent does not exist')
    packages = [workflow.path(p) for p in a.source_package]
    if len(set(packages)) != len(packages) or any(not p.is_file() for p in packages):
        raise ValueError('Choose distinct regular source provider snapshots')
    if a.action == 'resolve' and not packages:
        raise ValueError('Resolution needs explicit --source-package inputs')
    if a.partition_root and a.action != 'recover':
        raise ValueError('--partition-root belongs to the recovery stage')
    if a.gpu_preview and a.action != 'resolve':
        raise ValueError('--gpu-preview belongs to source material resolution')
    if a.collision_ir and a.action == 'resolve':
        raise ValueError('--collision-ir belongs to inspect/recover')
    if (a.action == 'bind-materials' and not a.converted_manifest) or (
        a.converted_manifest and a.action not in ('bind-materials', 'bind-models')
    ):
        raise ValueError('--converted-manifest is required only for bind-materials')
    if bool(a.model_resolution) != (a.action in ('plan-models', 'bind-models')) or (
        a.recovery_receipt and a.action not in ('plan-models', 'bind-models')
    ):
        raise ValueError('Model resolution settings belong only to plan-models')
    if a.action == 'bind-models' and (not a.conversion_receipt or len(a.converted_manifest) > 1):
        raise ValueError('Model binding requires native converter receipts and at most 1 merged manifest')
    if a.conversion_receipt and a.action != 'bind-models':
        raise ValueError('Conversion receipts belong to bind-models')
    if a.isolation_receipt and a.action not in ('bind-materials', 'bind-models'):
        raise ValueError('Private receipts belong to material/model binding')
    if a.native_export_receipt and a.action != 'bind-models':
        raise ValueError('Native export receipts belong to model binding')
    if a.action == 'bind-models' and bool(a.isolation_receipt) != bool(a.native_export_receipt):
        raise ValueError('Private model binding needs both isolation and native export receipts')
    destination.mkdir()
    # Retain this stage and its logs on failure. Never delete caller inputs.
    source_identity = source.stat()
    inventory_args = ['map-bsp-inventory', source]
    if a.action == 'bind-models' and not a.recovery_receipt:
        inventory_args = ['map-serialize-static-props', '--inventory', source]
    inventory = _call(native, inventory_args, destination / 'inspect.log')
    if inventory.get('schema') != 'resource-map-source-inventory-v1':
        raise ValueError('Native map inventory contract differs')
    _save(destination / 'inventory.json', inventory)
    result = dict(
        schema=SCHEMA,
        stage=a.action,
        source=str(source),
        source_sha256=inventory['source_sha256'],
        source_profile=inventory['source_profile'],
        providers=[str(p) for p in packages],
        native_inventory='inventory.json',
        engine_ready=False,
    )
    if a.action == 'plan-models':
        from universal_map_models import build_map_model_handoff
        from universal_resources import pool_workers

        config = workflow.read(a.model_resolution)
        if a.recovery_receipt:
            recovery = workflow.read(a.recovery_receipt)
            if recovery.get('source_sha256') != inventory['source_sha256']:
                raise ValueError('Model recovery receipt belongs to a different source map')
            inventory = dict(inventory, required_model_paths=recovery['required_model_paths'])
        handoff = build_map_model_handoff(
            inventory,
            config['resolved_models'],
            source_packages=config['source_packages'],
            target_packages=config['target_packages'],
            surface_cache=config['surface_cache'],
            source_surface_cache=config['source_surface_cache'],
            collision_tolerance=config['collision_tolerance'],
            blocked_models=config.get('blocked_models'),
            workers=pool_workers(config.get('workers'), max(1, len(config['resolved_models'])), worker_mib=512),
        )
        _save(destination / 'model-handoff.json', handoff)
        _save(destination / 'model-port-plan.json', handoff['plan'])
        result.update(
            model_handoff='model-handoff.json',
            port_plan='model-port-plan.json',
            resolved_models=sum(row['status'] == 'resolved' for row in handoff['requirements']),
            blocked_models=sum(row['status'] not in ('resolved', 'editor-only') for row in handoff['requirements']),
        )
    if a.action == 'bind-models':
        from universal_map_model_bindings import build_model_bindings

        recovery = workflow.read(a.recovery_receipt) if a.recovery_receipt else inventory
        config = workflow.read(a.model_resolution)
        if recovery.get('source_sha256') != inventory['source_sha256']:
            raise ValueError('Model bindings belong to a different source map')
        bindings = build_model_bindings(
            recovery,
            config['resolved_models'],
            [str(workflow.path(p)) for p in a.conversion_receipt],
            target_manifest=str(workflow.path(a.converted_manifest[0])) if a.converted_manifest else None,
        )
        if a.isolation_receipt:
            from universal_map_model_bindings import bind_private_model_providers

            bindings = bind_private_model_providers(bindings, a.isolation_receipt, a.native_export_receipt)
        _save(destination / 'model-bindings.json', bindings)
        result.update(
            model_bindings='model-bindings.json',
            resolved_model_requirements=sum(row['status'] == 'resolved' for row in bindings['required_models']),
            unresolved_model_requirements=sum(
                row['status'] not in ('resolved', 'editor-only') for row in bindings['required_models']
            ),
        )
    if a.action == 'bind-materials':
        from universal_map_material_bindings import admit_special_sky, bind, special_sky_materials, pin_world_shaders

        if getattr(a, 'tf2_surfaces', False):
            from universal_map_tf2_materials import surface

            logical = dict(inventory, materials=[surface(k) for k in inventory['materials']])
            bindings = bind(logical, a.converted_manifest, isolation_receipt=a.isolation_receipt)
            for raw, row in zip(inventory['materials'], bindings['materials'], strict=True):
                row['source_material'] = raw
        else:
            bindings = bind(inventory, a.converted_manifest, isolation_receipt=a.isolation_receipt)
        if inventory['source_profile'] == 'respawn-tf2-bsp37':
            admit_special_sky(bindings, special_sky_materials(source, inventory['source_sha256']))
            if getattr(a, 'tf2_surfaces', False):
                pin_world_shaders(bindings)
        _save(destination / 'material-bindings.json', bindings)
        result.update(
            material_bindings='material-bindings.json',
            converted_materials=bindings['converted'],
            blocked_materials=bindings['blocked'],
        )
    if a.collision_ir:
        result['source_collision'] = _call(
            host,
            [
                'native-analysis',
                'bsp-collision',
                '--input',
                source,
                '--out',
                destination / 'collision.json',
                '--ir-output',
                destination / 'source-collision.rscm',
            ],
            destination / 'collision.log',
        )
    if a.action == 'recover':
        args = ['map-recover-bsp', source, destination / 'recovered']
        if a.partition_root:
            args += ['--partition-root', workflow.path(a.partition_root)]
        result['recovery'] = _call(native, args, destination / 'recover.log')
    elif a.action == 'resolve':
        args = ['map-material-source-report', source, *packages]
        if a.gpu_preview:
            args += ['--gpu']
        report = _call(native, args, destination / 'resolve.log')
        _save(destination / 'materials.json', report)
        result['material_resolution'] = 'materials.json'
        result['target_conversion'] = (
            'Use the registered material/shader/model modules and their checked profile contracts; source preview does '
            'not certify target compatibility.'
        )
    after = source.stat()
    if (source_identity.st_size, source_identity.st_mtime_ns, source_identity.st_ino) != (
        after.st_size,
        after.st_mtime_ns,
        after.st_ino,
    ):
        raise ValueError('Source BSP changed while the stage was running')
    _save(destination / 'stage.json', result)
    print(json.dumps(result, allow_nan=False))
    return 0
