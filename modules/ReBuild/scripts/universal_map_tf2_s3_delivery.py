"""Finish an existing TF|2 source profile using RUT's S3 audio and mod writers."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


import rut_paths
from map_naming import is_map_name
from contextlib import nullcontext
import hashlib
import json
import tempfile
import os
from pathlib import Path
import re
import shutil

import universal_mod_rpak_only as rpak_only
import universal_pipeline as workflow
from universal_map_delivery import EXTENSIONS, PROFILE, STAGE


def register(sub):
    p = sub.add_parser('tf2-s3-delivery', help='Restore TF|2 sound entities and publish an offline S3 mod')
    p.add_argument(
        '--profile', required=True, help='Converted source map profile with collision and bootstrap receipts'
    )
    p.add_argument('--out', required=True, help='Fresh delivery directory')
    p.add_argument('--banks', help='Target Miles .mbnk file or directory such as audio/ship')
    mode = p.add_mutually_exclusive_group()
    mode.add_argument(
        '--audio-only', action='store_true', help='Stop after writing the audio stage and updated profile'
    )
    mode.add_argument('--install-dir', help='Replace an existing owned mod for this map with the game closed')


def digest(path):
    with workflow.path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def parallel_digests(paths):
    """SHA-256 of independent files in input order, one worker per usable CPU."""
    paths = list(paths)
    if len(paths) < 2:
        return [digest(p) for p in paths]
    from concurrent.futures import ThreadPoolExecutor
    from universal_resources import cpu_count

    with ThreadPoolExecutor(min(len(paths), cpu_count())) as pool:
        return list(pool.map(digest, paths))


def bank_matches(native, selection, names):
    # modules/ReAudition/audio.cpp open_audio_package validates v40. app/main.cpp inventory_text
    # supplies quoted CSV, which avoids retaining full event JSON or raw samples.
    providers = {name: [] for name in sorted(names)}
    if not selection or not names:
        return providers
    root = workflow.path(selection)
    banks = sorted(root.glob('*.mbnk')) if root.is_dir() else [root]
    if not banks:
        raise ValueError('Select at least one Miles bank')
    from universal_map_audio_names import miles_inventory

    by_name = {}
    for item in banks:
        bank = workflow.path(item)
        if not bank.is_file() or bank.suffix.lower() != '.mbnk' or bank.name in by_name:
            raise ValueError('Expected distinct regular .mbnk files')
        by_name[bank.name] = bank
    # Exact names: Miles resolves events case-sensitively. prepare-audio already
    # rewrote references to the bank spelling (canonical_audio_names), which
    # listed the same banks; the shared inventory reuses that native listing
    # while every bank keeps its size and mtime.
    matches = {name: set() for name in providers}
    try:
        rows = miles_inventory(native, by_name.values())
    except ValueError as error:
        raise ValueError('Miles inventory failed or changed for ' + str(root) + ' ' + str(error)) from error
    for file_name, name in rows:
        if name in matches:
            if file_name not in by_name:
                raise ValueError('Unknown Miles bank in native inventory')
            matches[name].add(by_name[file_name])
    for name, found in matches.items():
        providers[name] = list(map(str, sorted(found)))
    return providers


def canonical_audio_names(native, banks, audio, map_name=None):
    # Shared S3 audio-name canonicalization (universal_map_audio_names): every
    # audio keyvalue takes the target's exact event/soundscape/environment spelling.
    from universal_map_audio_names import (
        Canonicalizer,
        bank_events,
        canonicalize_entities,
        install_root_for,
        namespaces,
    )

    install = install_root_for(banks)
    canon = Canonicalizer(
        namespaces(native, banks, install, map_name) if install else dict(event=bank_events(native, banks))
    )
    changes = canonicalize_entities(audio['entities'], canon)
    renamed = {c['value']: c['canonical'] for c in changes if c['role'] == 'event'}
    if 'event_names' in audio:
        audio['event_names'] = sorted({renamed.get(name, name) for name in audio['event_names']})
    audio['canonical_audio_names'] = changes
    return changes


def references(audio):
    # Field semantics from modules/ReAudition/map_audio_entities.cpp. Only index entities
    # actually restored here. Other partitions may provide position targets.
    from universal_map_audio_point import POINT_NAMES

    events, environments, definitions, targets, volumes = {}, set(), set(), set(), set()
    links = []
    for row in audio['entities']:
        values = dict(row['properties'])
        cls = row['classname']
        if values.get('targetname'):
            targets.add(values['targetname'])
        if cls in ('ambient_generic', 'trigger_soundscape'):
            for key in POINT_NAMES if cls == 'ambient_generic' else ('play_event',):
                event = values.get(key)
                if event:
                    events.setdefault(event, []).append(
                        dict(entity=row['source_entity'], field=key, origin=values.get('origin'))
                    )
            environments.add(values.get('environment'))
        if cls == 'trigger_soundscape' and values.get('link_guid'):
            volumes.add(values['link_guid'])
        if cls in ('env_soundscape', 'env_soundscape_triggerable'):
            definitions.add(values.get('soundscape'))
        for key, value in values.items():
            if value and (
                key in ('MainSoundscapeName', 'soundscape_name', 'link_to_guid_0') or re.fullmatch('position[0-7]', key)
            ):
                links.append(dict(entity=row['source_entity'], field=key, target=value))
    for link in links:
        index = volumes if link['field'] == 'link_to_guid_0' else targets
        link['found_in_audio'] = link['target'] in index
    return dict(
        events=sorted(events),
        event_references=events,
        environments=sorted(filter(None, environments)),
        soundscapes=sorted(filter(None, definitions)),
        links=links,
        deferred=audio['deferred_audio'],
        runtime_verified=False,
        sound_assets_converted=False,
    )


def attach_providers(audio, providers):
    missing = [key for key, banks in providers.items() if not banks]
    audio.update(
        providers=providers,
        unresolved_events=missing,
        unresolved_references=[dict(event=name, **ref) for name in missing for ref in audio['event_references'][name]],
    )


def audio_input(profile, out):
    # Match universal_map_source_package.prepare_source_test_candidate ordering.
    stage = workflow.read(profile['collision_stage'])
    if stage['source_sha256'] != profile['source_sha256']:
        raise ValueError('Collision belongs to another source')
    native = stage['native']
    extended = False
    for action, key in EXTENSIONS.items():
        if action == 'assemble-audio':
            break
        if profile.get(key):
            stage = workflow.read(profile[key])
            if (
                stage['schema'] != STAGE
                or stage['stage'] != action
                or stage['source_sha256'] != profile['source_sha256']
                or stage['input_sha256'] != native['sha256']
            ):
                raise ValueError('Broken scene chain at ' + key)
            native = stage['native']
            extended = True
    # map-source-audio resolves partitions relative to the BSP stem. Collision
    # alone has separate scene sidecars. Keep the original stage immutable.
    base = out / 'input.bsp'
    bsp = workflow.path(native['output'])
    if bsp.stat().st_size > 0x7FFFFFFF:
        raise ValueError('Pre-audio BSP exceeds the native signed descriptor input budget')
    # map-source-audio only reads its input: share the stage bytes instead of a second BSP copy.
    base.unlink(missing_ok=True)  # Never write through an older link.
    try:
        os.link(bsp, base)
    except OSError:
        shutil.copyfile(bsp, base)
    if digest(base) != native['sha256']:
        raise ValueError('Pre-audio BSP changed')
    if extended:
        parts = [(r['suffix'], r['path'], r['sha256']) for r in native['sidecars']]
    else:
        scene = workflow.path(profile['scene_bsp'])
        parts = [('_spawn.ent', profile['spawn_sidecar'], None)]
        for path in sorted(scene.parent.glob('*.ent')):
            if path.name.startswith(scene.stem + '_') and path.is_file():
                suffix = path.name[len(scene.stem) :]
                if suffix.casefold() != '_spawn.ent':
                    parts.append((suffix, path, None))
    for suffix, source, expected in parts:
        if not re.fullmatch(r'_[a-zA-Z0-9_-]+[.]ent', suffix):
            raise ValueError('Unsafe entity partition path')
        dest = out / ('input' + suffix)
        if dest.exists():
            raise ValueError('Duplicate entity partition')
        shutil.copyfile(workflow.path(source), dest)
        if expected and digest(dest) != expected:
            raise ValueError('Changed entity partition ' + suffix)
    return base


def restore(profile, native, out, *, checkpoints=None, banks=None):
    from universal_map_audio import prepare
    from universal_maps import _save

    bootstrap = workflow.path(profile['bootstrap_receipt'])
    if profile.get('audio_stage'):
        stage = workflow.read(profile['audio_stage'])
        report = stage['native']
        if (
            stage['schema'] != STAGE
            or stage['stage'] != 'assemble-audio'
            or stage['source_sha256'] != profile['source_sha256']
            or digest(report['audio']) != report['audio_sha256']
        ):
            raise ValueError('Existing audio stage or audio receipt changed')
        audio = workflow.read(report['audio'])
        validate_audio(audio, profile, bootstrap)
    else:
        step = (
            checkpoints.stage(
                'prepare-audio',
                [out / 'entities'],
                argv=['prepare-audio', str(banks or '')],
                code=[
                    'universal_map_audio.py',
                    'universal_map_audio_names.py',
                    'universal_map_audio_point.py',
                    Path(__file__).name,
                ],
            )
            if checkpoints
            else nullcontext(True)
        )
        with step as run_stage:
            if run_stage:
                audio = prepare(bootstrap, out / 'entities')
                if banks and audio['entities']:
                    canonical_audio_names(native, banks, audio, profile.get('map_name'))
                    # prepare() already wrote the receipt; replace it with the canonical names.
                    from universal_cleanup import atomic

                    atomic(out / 'entities/audio.json', audio)
            else:
                audio = workflow.read(out / 'entities/audio.json')
            validate_audio(audio, profile, bootstrap)
    if not checkpoints:
        return assemble_audio(profile, native, out, audio)
    outputs = [out / 'audio-references.json']
    if audio['entities'] and not profile.get('audio_stage'):
        outputs.extend([out / 'audio', out / 'input.bsp'])
    clean = [
        out / 'assembly.log',
        *(out / ('input_' + part + '.ent') for part in ('env', 'fx', 'script', 'snd', 'spawn')),
    ]
    with checkpoints.stage('assemble-audio', outputs, clean=clean, code=[Path(__file__).name]) as run_stage:
        if run_stage:
            refs = assemble_audio(profile, native, out, audio)
            _save(outputs[0], refs)
        if (out / 'audio') in outputs:
            profile['audio_stage'] = str(out / 'audio/stage.json')
    return workflow.read(outputs[0])


def validate_audio(audio, profile, bootstrap):
    if (
        audio['schema'] != 'resource-map-source-audio-v1'
        or audio['source_sha256'] != profile['source_sha256']
        or audio['bootstrap_sha256'] != digest(bootstrap)
    ):
        raise ValueError('Audio bootstrap differs from profile')


def assemble_audio(profile, native, out, audio):
    from universal_maps import _call, _save

    if profile.get('audio_stage'):
        report = workflow.read(profile['audio_stage'])['native']
    if audio['entities'] and not profile.get('audio_stage'):
        if profile.get('particles_stage') or profile.get('color_correction_stage'):
            raise ValueError('Restore audio before particles and color correction, then replay those stages')
        base = audio_input(profile, out)
        destination = out / 'audio'
        report = _call(
            native, ['map-source-audio', base, out / 'entities/audio.json', destination], out / 'assembly.log'
        )
        stage = dict(
            schema=STAGE,
            stage='assemble-audio',
            engine_ready=False,
            source_sha256=report['source_sha256'],
            input=str(base),
            input_sha256=report['input_sha256'],
            native=report,
        )
        _save(destination / 'stage.json', stage)
        profile['audio_stage'] = str(destination / 'stage.json')
        # Retain the input BSP and companion partitions together for replay.
    if profile.get('audio_stage'):
        sounds = [r for r in report['sidecars'] if r['suffix'] == '_snd.ent']
        if (
            report['schema'] != 'resource-source-audio-assembly-v1'
            or report['source_sha256'] != profile['source_sha256']
            or len(sounds) != 1
            or digest(sounds[0]['path']) != sounds[0]['sha256']
        ):
            raise ValueError('Missing or changed native sound partition')
        for key in ('particles_stage', 'color_correction_stage'):
            if profile.get(key):
                later = workflow.read(profile[key])['native']['sidecars']
                if not any(r['suffix'] == '_snd.ent' and r['sha256'] == sounds[0]['sha256'] for r in later):
                    raise ValueError('Sound partition changed after audio assembly in ' + key)
    return references(audio)


def relocate_scene_streams(package, profile):
    # Older hosts can leave these streams relative to the base game.
    # Preserve native publication byte-for-byte when it already relocated them.
    from modules.RePort.porting.mod_stream_paths import relocate
    from universal_cleanup import atomic

    names = {
        Path(row['path']).name.casefold()
        for key in ('environment_asset_contract', 'cubemap_assets_contract')
        if profile.get(key)
        for row in workflow.read(profile[key]).get('files', [])
        if row['path'].lower().endswith('.rpak')
    }
    marker = package / 'ReSourceMapMod.json'
    manifest = workflow.read(marker)
    changed, unresolved = {}, {}
    from modules.RePort.porting.shader_tool.rpak_view import model_depth_graph
    from rut_scratch import TemporaryDirectory

    isolated = set()
    for entry in manifest['files']:
        if re.fullmatch(r'asset-isolation(?:-[0-9]+)?[.]json', entry['path']):
            proof = workflow.read(package / entry['path'])
            isolated.update(
                item['path'].casefold() for item in proof['files'] if item['path'].lower().endswith('.rpak')
            )
    for row in manifest['files']:
        leaf = Path(row['path']).name
        if row['path'] != 'paks/Win64/' + leaf:
            continue
        path = package / row['path']
        if leaf.casefold() in isolated:
            with TemporaryDirectory(dir=path.parent) as temp:
                candidate = Path(temp) / leaf
                audit = model_depth_graph(path, candidate)
                if audit.get('unresolved'):
                    unresolved[leaf] = audit['unresolved']
                if audit['repairs']:
                    if model_depth_graph(candidate)['repairs']:
                        raise ValueError('Unresolved model depth references after repair')
                    rut_scratch.replace(candidate, path)
                    row.update(bytes=path.stat().st_size, sha256=digest(path))
                    changed[leaf.casefold()] = dict(bytes=row['bytes'], sha256=row['sha256'])
        if leaf.casefold() not in names:
            continue
        data = path.read_bytes()
        supplied = [p.name for p in path.parent.iterdir() if p.suffix.casefold() == '.starpak']
        updated, streams = relocate(data, 'mods/' + package.name + '/paks/Win64', supplied)
        if streams['newReferences'] and data != updated:
            with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
                tmp.write(updated)
            rut_scratch.replace(tmp.name, path)
            row.update(bytes=len(updated), sha256=hashlib.sha256(updated).hexdigest())
            changed[leaf.casefold()] = dict(bytes=row['bytes'], sha256=row['sha256'])
    if not changed:
        return unresolved
    # Keep packaged isolation metadata consistent with the rewritten bytes.
    # Source receipts remain pinned to the original, unrelocated assets.
    for row in manifest['files']:
        if not re.fullmatch(r'asset-isolation(?:-[0-9]+)?[.]json', row['path']):
            continue
        path = package / row['path']
        isolation = workflow.read(path)
        updates = [item for item in isolation['files'] if item['path'].casefold() in changed]
        if updates:
            for item in updates:
                item.update(changed[item['path'].casefold()])
            atomic(path, isolation)
            row.update(bytes=path.stat().st_size, sha256=digest(path))
    atomic(marker, manifest)
    return unresolved


def verify_package(package, profile):
    # modules/ReBuild/map_mod_package.cpp archives the map, ENT files and named VTFs in the VPK, or in an RPAK
    # when that was chosen and the mod relies on the plugin that serves files from RPAKs (requires_plugins),
    # the lists of the packages every map needs and of those only this map needs, and optional particle scripts.
    manifest = workflow.read(package / 'ReSourceMapMod.json')
    name = profile['map_name']
    if (
        manifest['schema'] != 'resource-map-mod-v1'
        or manifest['map'] != name
        or manifest['map_version'] != profile['map_version']
    ):
        raise ValueError('Published map identity differs from delivery profile')
    files = {r['path']: r for r in manifest['files']}
    required = {'maps/' + name + '.bsp', 'mod.vdf'}
    if manifest.get('requires_plugins'):
        required.update(('resource_requirements.json', 'paks/Win64/' + name + '.rpak'))
        if any(p.startswith('vpk/') for p in files):
            raise ValueError('Published map has VPK files besides its RPAK files')
    else:
        required.add('vpk/enable.txt')
        for context in ('client', 'server'):
            stem = context + '_' + name + '.bsp.pak000_'
            required.update(('vpk/english' + stem + 'dir.vpk', 'vpk/' + stem + '000.vpk'))
    if profile.get('audio_stage'):
        required.add('maps/' + name + '_snd.ent')
    scripts = sorted(p for p in files if p.startswith('scripts/vscripts/'))
    if profile.get('particle_residency_contract') or profile.get('match_script'):
        required.add('scripts/vscripts/scripts.rson')
        if not any(p.endswith('.gnut') for p in scripts):
            raise ValueError('Published particle precache script missing')
    # Files in RPAKs have no loose copy; packed_files checks that the packages hold what the requirements list.
    carried, tied = set(), set()
    if manifest.get('requires_plugins'):
        carried = {member for _, member, _, _ in rpak_only.packed_files(package)}
        tied = {'paks/Win64/' + row['pak'] for row in rpak_only.requirements(package)['files'] if row.get('with')}
        required = (required - carried) | tied
    # The map-named level package is opened by the engine itself, and the plugin reads packages tied to it: neither
    # is preloaded.
    level = 'paks/Win64/' + name + '.rpak'
    rpaks = [p for p in files if p.startswith('paks/Win64/') and p.lower().endswith('.rpak') and p not in {level, *tied}]
    preload = 'paks/Win64/preload.rson'
    every_map = manifest.get('every_map_paks', [Path(p).name for p in rpaks])  # without the field all are for every map
    of_map = [Path(p).name for p in rpaks if Path(p).name not in every_map]
    # The mod's own place; the reason is in foundation/map_pak_lists.hpp.
    level_list = 'mods/' + package.name + '/scripts/levels/settings/' + name + '.kv'
    if every_map:
        required.add(preload)
    if of_map:
        required.add(level_list)
    if len(files) != len(manifest['files']) or not required.issubset(files):
        raise ValueError('Duplicate or missing package routes ' + str(sorted(required - files.keys())))
    rpak_paths = set(rpaks)
    hashed = {}
    for path in sorted(required.union(scripts, rpaks)):
        file = workflow.path(package / path)
        if not file.is_relative_to(package) or file.stat().st_size != files[path]['bytes']:
            raise ValueError('Invalid package route or size ' + path)
        if path not in rpak_paths and not path.endswith('.bsp'):
            hashed[path] = file
    # Independent files hash concurrently (hashlib releases the GIL on large reads).
    for path, value in zip(hashed, parallel_digests(hashed.values())):
        if value != files[path]['sha256']:
            raise ValueError('Changed package file ' + path)
    if every_map:
        expected = 'Paks:\n[\n' + ''.join('    "' + p + '"\n' for p in every_map) + ']\n'
        if (package / preload).read_text(encoding='utf-8') != expected:
            raise ValueError('RPAK preload order differs from publication')
    if of_map:
        expected = '"LevelSet"\n{\n\t"PakList"\n\t{\n' + ''.join('\t\t"' + p + '" "1"\n' for p in of_map) + '\t}\n}\n'
        if (package / level_list).read_text(encoding='utf-8') != expected:
            raise ValueError('RPAK list of the map differs from publication')
    return dict(rpaks=rpaks, scripts=scripts, vpk_mounts=sorted(p for p in required if p.endswith('.vpk')))


def compare_textures(request, *args, **kwargs):
    try:
        from modules.RePort.porting.texture_delivery import compare_delivery
    except ModuleNotFoundError as error:
        if request is not None or error.name not in ('modules.porting', 'modules.porting.texture_delivery'):
            raise ValueError('Texture comparison requires the RUT porting module') from error
        return dict(status='unavailable', reason='RUT texture comparison module missing')
    return compare_delivery(request, *args, **kwargs)


def run(options, *, before_prepare=None, checkpoints=None):
    from universal_maps import _call, _save
    from universal_map_source_package import prepare_source_test_candidate, prune_published_candidate

    native = (Path(__file__).resolve().parents[3] / 'build/resource_universal.exe')
    if not native.is_file() or native.is_symlink():
        raise ValueError('Bundled native map component is unavailable')
    profile = workflow.read(options.profile)
    if profile.get('schema') != PROFILE or not is_map_name(profile.get('map_name', '')):
        raise ValueError('Select a converted source map test profile')
    name = profile['map_name']
    out = workflow.path(options.out)
    if options.install_dir and out.is_relative_to(workflow.path(options.install_dir)):
        raise ValueError('Keep delivery output outside the installed mod')
    out.mkdir(exist_ok=checkpoints is not None)
    audio = restore(profile, native, out, checkpoints=checkpoints, banks=options.banks)
    if before_prepare:
        before_prepare(profile)
    from universal_map_environment_assets import ensure_vtf_contract as environment_vtf
    from universal_map_cubemaps import ensure_vtf_contract as cube_vtf

    for key, target, derive in (
        ('environment_asset_contract', 'environment_vtf_contract', environment_vtf),
        ('cubemap_assets_contract', 'cubemap_vtf_contract', cube_vtf),
    ):
        if profile.get(key) and not profile.get(target):
            contract = derive(profile[key], out / 'named-textures')
            if contract:
                profile[target] = str(contract)
    profile_path = out / 'profile.json'
    candidate = out / 'candidate'
    folder = 'ReSource_' + name
    package = out / folder
    prepared_path = out / 'prepared.json'
    comparison = out / 'candidate-texture-comparison'
    step = nullcontext(True)
    if checkpoints:
        step = checkpoints.stage(
            'prepare-source-test',
            [profile_path, out / 'references.json', prepared_path],
            argv=['prepare-source-test', profile],
            clean=[comparison],
            temporary=(candidate, out / 'candidate.cleanup.json'),
            code=[
                Path(__file__).name,
                'universal_map_source_package.py',
                'universal_map_environment_assets.py',
                'universal_map_cubemaps.py',
            ],
        )
    with step as run_stage:
        if run_stage:
            _save(profile_path, profile)
            providers = bank_matches(native, options.banks, audio['events'])
            attach_providers(audio, providers)
            _save(out / 'references.json', audio)
            result = dict(
                schema='resource-tf2-s3-delivery-v1',
                profile=str(profile_path),
                references=str(out / 'references.json'),
                unresolved_events=len(audio['unresolved_events']),
                deferred=len(audio['deferred']),
                engine_ready=False,
            )
            if options.audio_only:
                return result
            version = profile.get('map_version')
            if not version:
                raise ValueError('Publication requires map_version in the profile')
            prepared = prepare_source_test_candidate(profile_path, candidate, compare_delivery=compare_textures)
            if checkpoints:
                _save(prepared_path, dict(result=result, prepared=prepared))
        else:
            saved = workflow.read(prepared_path)
            result, prepared = saved['result'], saved['prepared']
            version = profile['map_version']
    result['texture_comparison'] = prepared['texture_comparison']
    args = [
        'map-package-mod',
        '--candidate',
        candidate,
        '--parent',
        out,
        '--folder',
        folder,
        '--map',
        name,
        '--version',
        version,
        '--source-analysis',
        profile_path,
        '--vpk',
        '1',
    ]  # map, ENT files and named VTFs are archived in the mounted VPK
    if profile.get('particle_residency_contract'):
        args.extend(['--particle-contract', workflow.path(profile['particle_residency_contract'])])
    if profile.get('match_script'):
        args.extend(['--match-script', workflow.path(profile['match_script'])])
    step = nullcontext(True)
    if checkpoints:
        step = checkpoints.stage(
            'package-source-test',
            [package, out / 'publication.json'],
            clean=[out / 'publication.log', out / 'candidate.cleanup.json'],
            code=[
                Path(__file__).name,
                'universal_map_source_package.py',
                'modules/RePort/porting/mod_stream_paths.py',
                'modules/RePort/porting/shader_tool/rpak_view.py',
            ],
        )
    with step as run_stage:
        if run_stage:
            # Successful publication normally prunes this disposable staging copy.
            if checkpoints and not candidate.exists():
                checkpoints.clear(comparison)
                prepared = prepare_source_test_candidate(profile_path, candidate, compare_delivery=compare_textures)
                result['texture_comparison'] = prepared['texture_comparison']
            published = _call(native, args, out / 'publication.log')
            if not published.get('published') or workflow.path(published['output']) != package:
                raise ValueError('Unexpected native publication result')
            result['package'] = str(package)
            # Model materials the depth repair could not link; publication is partial.
            result['depth_unresolved'] = relocate_scene_streams(package, profile) or {}
            result['partial'] = bool(result['depth_unresolved'])
            result['contents'] = verify_package(package, profile)
            result['cleanup'] = prune_published_candidate(
                candidate, profile_path, published, keep=profile.get('keep_candidate') is True
            )
            _save(out / 'publication.json', result)
        else:
            result = workflow.read(out / 'publication.json')
    if options.install_dir:
        if result['unresolved_events'] or result['deferred']:
            raise ValueError(
                'Published offline only. Review missing Miles events or deferred audio in '
                + str(out / 'references.json')
            )
        if result.get('depth_unresolved'):
            raise ValueError(
                'Published offline only. Model materials without depth passes: '
                + json.dumps(result['depth_unresolved'])[:2000]
            )
        from universal_map_delivery_run import install_published

        result['installation'] = install_published(package, options.install_dir, out / 'installation.json')
    return result
