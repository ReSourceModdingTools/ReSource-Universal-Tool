"""Resolve installed TF|2 particles through the existing typed PCF, EFCT and S3 planners."""

from collections import Counter
from pathlib import Path
import json
import re
import sys
import threading
from rut_scratch import TemporaryDirectory

from tfc_installed_source import _retrieve, source_vpks
from universal_cleanup import atomic
from universal_pipeline import read


def names_in_pcfs(folder, names):
    # Binary DMX stores NUL-terminated strings. Only the typed parser below can
    # establish a definition. This filter avoids parsing every unrelated graph.
    tokens = [name.casefold().encode('utf-8') + b'\0' for name in names]
    for path in sorted(folder.rglob('*.pcf')):
        data = path.read_bytes().lower()
        if any(token in data for token in tokens):
            yield path


def build(host, game, name, bootstrap, out, requested, verbose=False):
    from modules.RePort.porting.source_map_particles import material_key, prepare, verify_providers, emit_bootstrap
    from efct_pack import material_types
    from pcf_pipeline import parse_batch
    from pcf_to_efct import convert
    from universal_maps import _call
    from universal_worker import with_dependencies
    import porting_cli

    archives = source_vpks(game, name, include_frontend=True)
    libraries = [path for path in archives if 'client_frontend.' in path.name.casefold()]
    if not libraries:
        raise ValueError('Missing client frontend PCF archive')
    with TemporaryDirectory(dir=out, prefix='fx-') as tmp:
        scratch = Path(tmp)
        pcfs = scratch / 'pcfs'
        export = _retrieve(host, 'export', *libraries, '--match', '.pcf', '--no-auto-dependencies', '--out', pcfs)
        if not export.get('passed'):
            raise RuntimeError('Incomplete PCF export')
        paths = list(names_in_pcfs(pcfs, requested))
        if not paths:
            raise ValueError('No matching source PCF definitions')
        if verbose:
            print('[RUT] Particle libraries:', ', '.join(p.name for p in paths), file=sys.stderr, flush=True)
        compiled = convert(parse_batch(paths), namespace='ports/particles/' + name, systems=sorted(requested))
        atomic(out / 'compiled.json', compiled)
        if not compiled.get('effects'):
            raise ValueError('No complete source particle effects. See compiled.json')
        forms = {}
        for element in (e for effect in compiled['effects'] for e in effect['elements'] if e.get('material')):
            forms.setdefault('materials/' + material_key(element['material']) + '.vmt', set()).update(material_types(element))
        materials = sorted(forms)
        if not materials:
            raise ValueError('No supported source particle material providers')
        selectors = [arg for path in materials for arg in ('--name-exact', path)]
        source = scratch / 'vmts'
        export = _retrieve(host, 'export', *archives, *selectors, '--with-dependencies', '--out', source)
        if not export.get('passed'):
            raise RuntimeError('Incomplete particle material export')
        # Pass only material roots. Each material consumes its VTF companions.
        # Passing the folder also ports every VTF as an unrelated standalone
        # texture, which fails native publication's exact dependency closure.
        roots = [source / path for path in materials]
        if not all(path.is_file() for path in roots):
            raise ValueError('Missing source particle material inputs')
        atomic(scratch / 'particle_types.json', {route: sorted(kinds) for route, kinds in forms.items()})
        args = with_dependencies(
            ['port', *map(str, roots), '--particle-types', str(scratch / 'particle_types.json'), '--pack', '--keep-material-names', '--output', str(scratch / 'port')]
        )
        with (out / 'materials.log').open('x', encoding='utf-8') as log:

            def emit(event):
                print(json.dumps(event, default=str), file=log, flush=True)
                if verbose and event.get('message'):
                    print('[RUT] Particle material:', str(event['message']), file=sys.stderr, flush=True)

            result, code = porting_cli.execute(porting_cli.parser().parse_args(args), emit, threading.Event())
        if code or not result.get('rpak'):
            raise RuntimeError('Particle material port failed. See materials.log')
        _call(
            host,
            ['map-isolate-package', result['rpak'], '--map-name', name + '_particles', '--out', out / 'private'],
            out / 'isolation.log',
        )
    bundle = out / 'effects/source-particle-assets.json'
    report = prepare(bootstrap, out / 'compiled.json', out / 'private/asset-isolation.json', out / 'effects')
    if not report['provider_candidate_entities']:
        raise ValueError('No resident particle candidates. See effects/source-particle-assets.json')
    ready = verify_providers(bundle, name, None, out / 'providers')
    actual = {p['guid'] for p in ready['native']['providers']}
    material = read(out / 'private/asset-isolation.json')
    if any(entry['private_guid'] not in actual for entry in material['identities']):
        raise ValueError('Particle material package exceeds the verified dependency closure')
    return emit_bootstrap(bootstrap, bundle, out / 'providers/provider-readiness.json', out / 'bootstrap')


def attach(game, profile, jobs, root, host, checkpoints):
    base = Path(profile['bootstrap_receipt'])
    rows = [r for r in read(base)['deferred_entities'] if r['classname'] == 'info_particle_system']
    if not rows:
        return
    out = root / 'prepare-particles'
    marker = out / 'coverage.json'
    with checkpoints.stage(
        'prepare-particles',
        [out],
        tool='porting',
        argv=['port', str(game), profile['map_name']],
        code=[
            'tfc_installed_particles.py',
            'tfc_installed_source.py',
            'universal_worker.py',
            'universal_maps.py',
            base,
        ],
    ) as run:
        if run:
            out.mkdir()
            requested = {dict(row['source_properties']).get('effect_name', '') for row in rows}
            coverage = dict(source=len(rows), systems=sorted(requested), emitted=0, pending=len(rows))
            try:
                if not all(requested):
                    raise ValueError("Particle missing effect_name")
                composed = build(host, game, profile['map_name'], base, out, requested, checkpoints.verbose)
            except (RuntimeError, ValueError, FileNotFoundError) as exc:
                # Preserve the unmodified bootstrap, so all source rows still
                # reach entity coverage as pending when no closure was proved.
                coverage['error'] = str(exc)
            else:
                emitted = composed['particle_entity_count']
                coverage.update(emitted=emitted, pending=len(rows) - emitted)
            atomic(marker, coverage)
    coverage = read(marker)
    print(
        f"[RUT] Particle entities {coverage['emitted']}/{coverage['source']}."
        f" Pending {coverage['pending']}. {coverage.get('error', '')}",
        file=sys.stderr,
        flush=True,
    )
    if not coverage['emitted']:
        return
    folder = out / 'bootstrap'
    profile['bootstrap_receipt'] = str(folder / 'bootstrap.json')
    profile['particle_residency_contract'] = str(folder / 'particle-residency-contract.json')
    for stage, _, args in jobs:
        if stage == 'assemble-scene':
            args[args.index('--bootstrap-entities') + 1] = str(folder / 'entities.ent')
        if stage == 'convert-environment':
            args[args.index('--bootstrap') + 1] = profile['bootstrap_receipt']
    atomic(root / 'commands.json', jobs)


def verify_emission(profile, root):
    """Check the final FX partition rather than trusting a bootstrap count."""
    composed = read(profile['bootstrap_receipt'])
    effects = Counter(
        dict(row['properties'])['effect_name']
        for row in composed['entities']
        if row['classname'] == 'info_particle_system'
    )
    native = read(root / 'assemble-entities/stage.json')['native']
    paths = [Path(row['path']) for row in native['sidecars'] if row['suffix'] == '_fx.ent']
    if len(paths) != 1:
        raise ValueError('Missing or duplicated source particle partition')
    names = Counter(re.findall(r'(?m)^"effect_name"\s+"([^"]+)"', paths[0].read_text(encoding='utf-8')))
    if not effects or any(names[effect] != count for effect, count in effects.items()):
        raise ValueError('Source particle partition differs from verified provider coverage')
    report = root / 'assemble-entities/coverage.json'
    coverage = read(report)
    coverage['particles'] = read(root / 'prepare-particles/coverage.json')
    coverage['emitted'].extend(
        dict(entity=row['entity'], classname='info_particle_system', partition='fx')
        for row in composed['entities']
        if row['classname'] == 'info_particle_system'
    )
    atomic(report, coverage)
