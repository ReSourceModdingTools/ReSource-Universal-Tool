"""Reusable particle pipeline: bounded parallel PCF parsing to typed JSON.

This stage is source interchange, not EFCT conversion or preview admission.
The converter and JSON packer consume these typed, hash-bound documents.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse
import contextlib
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
import os
from pathlib import Path
import re
import time
from pcf_io import loads, Reference
import private_names

SCHEMA = 'resource-pcf-interchange-v1'


def encode_value(value, document):
    if isinstance(value, Reference):
        return (
            {'element': document.elements[value.index].id}
            if value.index is not None
            else {'external': value.external} if value.external else None
        )
    if isinstance(value, bytes):
        return {'binaryHex': value.hex()}
    if isinstance(value, (tuple, list)):
        return [encode_value(x, document) for x in value]
    return value


def inspect_one(path):
    began = time.perf_counter()
    path = Path(path)
    try:
        initial = path.stat()
        data = path.read_bytes()
        doc = loads(data)
        final = path.stat()
        if (initial.st_size, initial.st_mtime_ns) != (final.st_size, final.st_mtime_ns):
            raise ValueError('Source changed during parsing')
        elements = [
            {
                'id': e.id,
                'type': e.type,
                'name': e.name,
                'attributes': {
                    k: {'type': kind, 'value': encode_value(v, doc)} for k, (kind, v) in e.attributes.items()
                },
            }
            for e in doc.elements
        ]
        systems = [e.id for e in doc.elements if e.type == 'DmeParticleSystemDefinition']
        return dict(
            path=str(path),
            sha256=hashlib.sha256(data).hexdigest(),
            bytes=len(data),
            passed=True,
            root=doc.elements[0].id,
            particleSystems=systems,
            elements=elements,
            seconds=time.perf_counter() - began,
        )
    except (ValueError, OSError, UnicodeError) as error:
        return dict(path=str(path), passed=False, error=str(error), seconds=time.perf_counter() - began)


def collect_inputs(paths):
    found = {}
    for raw in paths:
        p = Path(raw).expanduser().resolve(strict=True)
        candidates = p.rglob('*.pcf') if p.is_dir() else [p]
        for item in candidates:
            if item.is_symlink() or item.is_junction():
                raise ValueError('Reparse points are not particle inputs')
            item = item.resolve(strict=True)
            if item.suffix.lower() != '.pcf':
                raise ValueError('Expected PCF file: ' + str(item))
            found[str(item).casefold()] = item
    result = sorted(found.values(), key=lambda p: str(p).casefold())
    if not result:
        raise ValueError('No PCF files selected')
    return result


def parse_batch(paths, *, workers=0, executor='auto'):
    if type(workers) is not int or workers < 0:
        raise ValueError('Workers must be nonnegative')
    if executor not in {'auto', 'thread', 'process'}:
        raise ValueError('Unknown batch executor')
    began = time.perf_counter()
    inputs = collect_inputs(paths)
    total = sum(p.stat().st_size for p in inputs)
    from universal_resources import WorkerPool, pool_workers

    count = pool_workers(workers, len(inputs))
    mode = (
        ('process' if total >= 8 * 1024 * 1024 and len(inputs) >= 16 else 'thread') if executor == 'auto' else executor
    )
    pool_type = WorkerPool if mode == 'process' else ThreadPoolExecutor
    with pool_type(max_workers=count) as pool:
        rows = list(pool.map(inspect_one, map(str, inputs)))
    failures = [{'source': r['path'], 'stage': 'pcf-parse', 'reason': r['error']} for r in rows if not r['passed']]
    return dict(
        schema=SCHEMA,
        stage='pcf-parse',
        passed=not failures,
        efctConverted=False,
        sourceFormat='DMX binary5 / PCF2',
        documents=rows,
        failures=failures,
        files=len(rows),
        parsedFiles=sum(r['passed'] for r in rows),
        particleSystems=sum(len(r.get('particleSystems', [])) for r in rows),
        elements=sum(len(r.get('elements', [])) for r in rows),
        workers=count,
        executor=mode,
        seconds=time.perf_counter() - began,
    )


def parser():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='action', required=True)
    action = sub.add_parser('inspect', help='Parse PCFs to typed, hash-bound particle JSON')
    action.add_argument('--input', metavar='PATH', action='append', required=True, help='PCF file or directory; repeat for batches')
    action.add_argument('--out', metavar='NEW_FILE.json', required=True, help='New JSON interchange manifest')
    action.add_argument('--workers', type=int, default=0, help='0 uses the available CPU and memory budget')
    action.add_argument('--executor', choices=['auto', 'thread', 'process'], default='auto')
    action = sub.add_parser(
        'native-fields', help='Recover pinned native particle field descriptors without executing target code'
    )
    action.add_argument('--binary', metavar='FILE', required=True)
    action.add_argument('--sha256', required=True)
    action.add_argument('--field', action='append', required=True)
    action.add_argument('--work-dir', metavar='FOLDER', required=True, help='Fresh bounded native-analysis evidence directory')
    action.add_argument('--capstone-wheel', metavar='FILE.whl', required=True)
    action.add_argument('--workers', type=int, default=0, help='0 uses the available CPU and memory budget')
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser('census', help='Measure conversion coverage across every PCF definition and name variant')
    action.add_argument('--manifest', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action.add_argument('--workers', type=int, default=0)
    action.add_argument('--executor', choices=['auto', 'thread', 'process'], default='auto')
    action = sub.add_parser(
        'dependencies', help='Inventory material, model and fallback dependencies of compiled effects'
    )
    action.add_argument('--manifest', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser(
        'model-events', help='Discover particle references in original Source model animation events'
    )
    action.add_argument('--manifest', metavar='FILE.json', required=True, help='Typed PCF inventory used for exact particle-name matching')
    action.add_argument(
        '--model', metavar='FILE', action='append', required=True, help='Original source model file; repeat for batches'
    )
    action.add_argument('--workers', type=int, default=0, help='0 uses the available CPU and memory budget')
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser(
        'link-events', help='Relink validated S3 animation particle events to compiled effect names'
    )
    action.add_argument('--manifest', metavar='FILE.json', required=True, help='Compiled EFCT manifest containing sourceName/name aliases')
    action.add_argument(
        '--native-reference', metavar='FILE.json', help='Native S3 efct-export JSON: reuse original names and undo custom namespaces'
    )
    action.add_argument(
        '--project', metavar='FILE.json', action='append', required=True, help='Validated S3 model build.json; repeat for batches'
    )
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser('pack', help='Pack an explicit compiled EFCT JSON manifest into an S3 RPAK')
    action.add_argument('--manifest', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action.add_argument('--cache', metavar='FOLDER')
    action.add_argument('--renew-cache', action='store_true')
    action = sub.add_parser('validate', help='Batch validate EFCT packages and refresh verified baselines')
    action.add_argument('--rpak', metavar='FILE.rpak', action='append', required=True)
    action.add_argument('--expected-manifest', metavar='FILE.json')
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action.add_argument('--cache', metavar='FOLDER')
    action.add_argument('--renew-cache', action='store_true')
    action.add_argument('--workers', type=int, default=0, help='0 uses every CPU')
    action = sub.add_parser(
        'compile-operators', help='Compile verified operator families and rank all remaining mappings'
    )
    action.add_argument('--manifest', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser('convert', help='Compile complete supported PCF systems to EFCT packing JSON')
    action.add_argument('--manifest', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action.add_argument('--system', action='append')
    action.add_argument('--namespace', help='Private output namespace (default: ports/<name of the PCF>_<digest of what is converted>)')
    action.add_argument(
        '--render-routes', metavar='FILE.json', help='World refraction companion rules JSON, including material shader evidence'
    )
    action.add_argument(
        '--material-profiles', metavar='FILE.json', help='Optional material-name to shader-profile JSON for world render routes'
    )
    action = sub.add_parser(
        'source-map', help='Prepare source-linked selective private effects and safe entity translation candidates'
    )
    action.add_argument('--bootstrap', metavar='FILE.json', required=True)
    action.add_argument('--compiled-effects', metavar='FILE.json', required=True)
    action.add_argument('--material-isolation', metavar='FILE.json', required=True)
    action.add_argument('--model-bindings', metavar='FILE.json')
    action.add_argument('--shared-provider-receipt', metavar='FILE.json', action='append', default=[])
    action.add_argument('--additional-material-isolation', metavar='FILE.json', action='append', default=[])
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser(
        'source-map-providers',
        help='Use native EFCT/dependency and level-init precache planning for an authored private particle bundle',
    )
    action.add_argument('--bundle', metavar='FILE.json', required=True)
    action.add_argument('--map-name', required=True)
    action.add_argument(
        '--mod-id',
        help='Explicit SDK mod identity; default uses the native map publisher identity, never the folder name',
    )
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser(
        'source-map-bootstrap',
        help='Compose admitted source-linked particles with an existing environment/bootstrap entity sidecar',
    )
    action.add_argument('--bootstrap', metavar='FILE.json', required=True)
    action.add_argument('--bundle', metavar='FILE.json', required=True)
    action.add_argument('--readiness', metavar='FILE.json', required=True)
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action = sub.add_parser('port', help='Convert PCFs to a mod with the effects and the materials and models that they draw')
    action.add_argument('--input', metavar='PATH', action='append', required=True, help='PCF file or directory; repeat for batches')
    action.add_argument('--out', metavar='FOLDER', required=True, help='New folder for the RPAK and the reports of the steps')
    action.add_argument('--system', action='append', help='Only this particle system; repeat for more')
    action.add_argument('--game', metavar='FOLDER', help='The game that gets the effects (default: the one of the settings)')
    action.add_argument('--namespace', help='Private output namespace (default: ports/<name of the PCF>_<digest of the PCFs>)')
    action.add_argument('--workers', type=int, default=0, help='0 uses the available CPU and memory budget')
    action = sub.add_parser('compare', help='Compare PCF serialization with native EFCT records in parallel')
    action.add_argument('--manifest', metavar='FILE.json', required=True, help='Typed PCF interchange JSON')
    action.add_argument('--reference', metavar='FILE.json', required=True, help='Native efct-export JSON')
    action.add_argument('--out', metavar='NEW_FILE.json', required=True)
    action.add_argument('--workers', type=int, default=0)
    action.add_argument('--executor', choices=['auto', 'thread', 'process'], default='auto')
    return p


def own_name(source, *options):
    """The name of converted effects that got none: that of the PCF (the first one by name) with a digest of what all PCFs hold
    and of the options that change the result. So 2 PCFs with 1 file name never give effects with 1 name, wherever they are."""
    rows = [row for row in source['documents'] if row['passed']]
    first = min((private_names.leaf(Path(row['path']).stem, 'effects') for row in rows), default='effects')
    return f"{first}_{private_names.digest(sorted(row['sha256'] for row in rows), *options)[:private_names.DIGITS]}"


def _namespace(args, source, *options):
    return getattr(args, 'namespace', None) or 'ports/' + own_name(source, *options)


def explain(rows):
    """What failed and why, for the log of the job: the report file alone is not on the screen."""
    for name, reason in rows:
        print(f'{name}: {reason}', file=sys.stderr)


def port(args, out):
    """The steps from PCFs to a mod folder with the effects and all that they draw, each with its own report in 1 folder. Effects that
    cannot be converted are named and left out; the rest is packed. So is a material or model that no source game has."""
    out.mkdir(parents=True)
    source, compiled = out / 'source.json', out / 'effects.json'
    workers = ['--workers', str(args.workers)]

    def step(*command):
        """1 action of this tool; its answer goes to its report, the log keeps the reasons."""
        with contextlib.redirect_stdout(io.StringIO()):
            return main([str(part) for part in command])

    if step('inspect', *(part for path in args.input for part in ('--input', path)), '--out', source, *workers):
        raise ValueError(f'Some PCF files could not be read. {source} says which and why.')
    name = own_name(json.loads(source.read_text(encoding='utf-8')))
    namespace, package = args.namespace or f'ports/{name}', out / f'{name}.rpak'
    step('census', '--manifest', source, '--out', out / 'coverage.json', *workers)
    step('convert', '--manifest', source, '--out', compiled, '--namespace', namespace,
         *(part for system in args.system or () for part in ('--system', system)))
    converted = json.loads(compiled.read_text(encoding='utf-8'))
    blocked = [effect['name'] for effect in converted['blockedEffects']]
    if not converted['effects']:
        raise ValueError(f'None of the {len(blocked)} effects can be converted. The lines above say why.')
    from effect_mod import complete

    pcfs = [row['path'] for row in json.loads(source.read_text(encoding='utf-8'))['documents'] if row['passed']]
    drawn, mod, lacking = complete(converted, pcfs, namespace, name, out, game=args.game, report=lambda text: print(text, file=sys.stderr, flush=True))
    compiled = out / 'effects-drawn.json'
    compiled.write_text(json.dumps(drawn, indent=2), encoding='utf-8', newline='\n')
    explain((row['name'], f"the {row['kind']} is lacking ({row['reason']}). Drawn without it: {', '.join(row['effects'])}") for row in lacking)
    step('dependencies', '--manifest', compiled, '--out', out / 'dependencies.json')
    report = json.loads((out / 'dependencies.json').read_text(encoding='utf-8'))
    (out / 'dependencies.json').write_text(json.dumps(report | {'dependenciesResolved': not lacking, 'lacking': lacking}, indent=2), encoding='utf-8', newline='\n')
    if step('pack', '--manifest', compiled, '--out', package):
        raise ValueError(f'The package did not pass its check. {package}.validation.json says why.')
    print(json.dumps(dict(package=str(package), effects=len(drawn['effects']), blocked=blocked, lacking=lacking, mod=str(mod), folder=str(out))))
    return 0


def main(argv=None):
    args = parser().parse_args(argv)
    out = Path(args.out).expanduser().resolve()
    if out.exists():
        raise ValueError('Use a new interchange path; existing manifests are immutable')
    if args.action == 'port':
        return port(args, out)
    if args.action == 'source-map':
        from source_map_particles import prepare

        report = prepare(
            args.bootstrap,
            args.compiled_effects,
            args.material_isolation,
            out,
            args.model_bindings,
            args.shared_provider_receipt,
            args.additional_material_isolation,
        )
        print(
            json.dumps(
                {
                    key: report[key]
                    for key in (
                        'source_particle_count',
                        'source_effect_count',
                        'converted_effect_count',
                        'provider_candidate_entities',
                        'serializable_entities',
                        'engine_ready',
                    )
                }
                | {'report': str(out / 'source-particle-assets.json')}
            )
        )
        return 0
    if args.action == 'source-map-providers':
        from source_map_particles import verify_providers

        report = verify_providers(args.bundle, args.map_name, args.mod_id, out)
        print(
            json.dumps(
                {
                    'report': str(out / 'provider-readiness.json'),
                    'providers_ready': report['native']['providers_ready'],
                    'entity_emission_ready': report['entity_emission_ready'],
                    'engine_ready': False,
                }
            )
        )
        return 0
    if args.action == 'source-map-bootstrap':
        from source_map_particles import emit_bootstrap

        report = emit_bootstrap(args.bootstrap, args.bundle, args.readiness, out)
        print(
            json.dumps(
                {
                    'report': str(out / 'bootstrap.json'),
                    'entities': report['included_entity_count'],
                    'particle_entities': report['particle_entity_count'],
                    'engine_ready': False,
                }
            )
        )
        return 0
    if args.action == 'native-fields':
        from pcf_native_metadata import plan_fields, extract_fields
        from native_feature_audit import audit

        if not re.fullmatch('[0-9a-fA-F]{64}', args.sha256):
            raise ValueError('Expected SHA256 hex digest')
        work = Path(args.work_dir).expanduser().resolve()
        if work.exists():
            raise ValueError('Use a fresh native-analysis evidence directory')
        plan = plan_fields(args.binary, args.sha256.lower(), args.field)
        work.mkdir(parents=True)
        (work / 'plan.json').write_text(json.dumps(plan, indent=2), encoding='utf-8')
        native = audit(plan, work, workers=args.workers, capstone_wheel=args.capstone_wheel)
        tables = []
        failures = []
        for row in native['ranges']:
            assembly = work / row['assembly']
            text = assembly.read_text(encoding='utf-8')
            returns = sum(bool(re.search(r'\sret(?:\s|$)', line)) for line in text.splitlines())
            for index in range(returns):
                try:
                    table = extract_fields(args.binary, args.sha256.lower(), assembly, None, table_index=index)
                    table['assembly'] = row['assembly']
                    if table['fields']:
                        tables.append(table)
                except ValueError as error:
                    failures.append(dict(assembly=row['assembly'], tableIndex=index, error=str(error)))
        found = {field['name'] for table in tables for field in table['fields']}
        unresolved = sorted(set(args.field) - found)
        report = dict(
            schema='resource-pcf-native-field-batch-v1',
            binarySha256=args.sha256.lower(),
            requestedFields=sorted(set(args.field)),
            unresolvedFields=unresolved,
            tables=tables,
            analysisPassed=native['analysisPassed'],
            extractionFailures=failures,
            descriptorsRecovered=not unresolved and native['analysisPassed'],
            schemaAdmitted=False,
            scope='Static descriptor constants only; target payload offsets require independent schema review',
        )
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                dict(
                    report=str(out),
                    tables=len(tables),
                    unresolvedFields=unresolved,
                    descriptorsRecovered=report['descriptorsRecovered'],
                )
            )
        )
        return 0 if report['descriptorsRecovered'] else 2
    if args.action == 'link-events':
        from effect_event_links import relink_project
        from pcf_compare import load_manifest

        source, digest = load_manifest(args.manifest)
        aliases = {}
        for effect in source['effects']:
            name = effect['sourceName']
            target = effect['name']
            if name in aliases and aliases[name] != target:
                raise ValueError('Ambiguous compiled effect alias')
            aliases[name] = target
        native_digest = None
        if args.native_reference:
            from effect_event_links import native_aliases

            native, native_digest = load_manifest(args.native_reference)
            aliases = native_aliases(source, native)
        began = time.perf_counter()
        rows = [relink_project(p, aliases) for p in dict.fromkeys(args.project)]
        report = {
            'stage': 'animation-effect-links',
            'sourceManifestSha256': digest,
            'aliases': aliases,
            'projects': rows,
            'eventsRemapped': sum(r['eventsRemapped'] for r in rows),
            'seconds': time.perf_counter() - began,
            'inGameValidated': False,
        }
        report['unresolved'] = sorted({name for row in rows for name in row['unresolved']})
        report['complete'] = not report['unresolved']
        report['mode'] = 'native-s3-reuse' if native_digest else 'compiled-effects'
        if native_digest:
            report['nativeReferenceSha256'] = native_digest
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                {
                    'projects': len(rows),
                    'eventsRemapped': report['eventsRemapped'],
                    'seconds': report['seconds'],
                    'report': str(out),
                }
            )
        )
        return 0 if report['complete'] else 2
    if args.action == 'model-events':
        from model_effect_refs import inventory
        from pcf_compare import load_manifest

        source, digest = load_manifest(args.manifest)
        names = sorted(
            {
                e['name']
                for d in source['documents']
                for e in d.get('elements', [])
                if e['type'] == 'DmeParticleSystemDefinition'
            }
        )
        report = inventory(args.model, names, workers=args.workers)
        report['particleInventorySha256'] = digest
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                {
                    'scanComplete': report['scanComplete'],
                    'models': len(report['files']),
                    'effects': len(report['effects']),
                    'report': str(out),
                }
            )
        )
        return 0 if report['scanComplete'] else 2
    if args.action == 'dependencies':
        from particle_assets import inventory
        from pcf_compare import load_manifest

        source, digest = load_manifest(args.manifest)
        report = inventory(source)
        report['sourceManifestSha256'] = digest
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                {k: report[k] for k in ('effects', 'elements', 'uniqueDependencies', 'passed', 'dependenciesResolved')}
                | {'report': str(out)}
            )
        )
        return 0 if report['passed'] else 2
    if args.action == 'census':
        from pcf_census import census
        from pcf_compare import load_manifest

        source, digest = load_manifest(args.manifest)
        report = census(source, namespace=_namespace(args, source), workers=args.workers, executor=args.executor)
        report['sourceManifestSha256'] = digest
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                {
                    k: report[k]
                    for k in (
                        'files',
                        'parsedFiles',
                        'systems',
                        'convertedSystems',
                        'conversionPercent',
                        'uniqueNames',
                        'uniqueNameCoveragePercent',
                        'censusComplete',
                        'seconds',
                    )
                }
                | {'report': str(out)}
            )
        )
        explain((row['feature'], f"stops {row['systems']} particle systems") for row in report['rankedGaps'])
        # The count is the result: a system that cannot be converted is a finding, not a failed job.
        return 0 if report['censusComplete'] else 2
    if args.action == 'compare':
        from pcf_compare import compare, load_manifest

        source, source_hash = load_manifest(args.manifest)
        reference, reference_hash = load_manifest(args.reference)
        report = compare(source, reference, workers=args.workers, executor=args.executor)
        report['inputs'] = {'pcfSha256': source_hash, 'referenceSha256': reference_hash}
        report['implementationSha256'] = {
            name: hashlib.sha256(Path(__file__).with_name(name).read_bytes()).hexdigest()
            for name in ('pcf_compare.py', 'pcf_operator_codecs.py', 'pcf_to_efct.py')
        }
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
        print(
            json.dumps(
                {
                    k: report[k]
                    for k in (
                        'passed',
                        'systems',
                        'matchedSystems',
                        'equivalentSystems',
                        'operatorResults',
                        'workers',
                        'executor',
                        'seconds',
                    )
                }
                | {'report': str(out)}
            )
        )
        return 0 if report['passed'] else 2
    if args.action == 'convert':
        from pcf_to_efct import convert

        routes = json.loads(Path(args.render_routes).read_text(encoding='utf-8-sig')) if args.render_routes else None
        materials = (
            json.loads(Path(args.material_profiles).read_text(encoding='utf-8-sig')) if args.material_profiles else None
        )
        if materials is not None and routes is None:
            raise ValueError('--material-profiles requires --render-routes')
        source = json.loads(Path(args.manifest).read_text(encoding='utf-8-sig'))
        report = convert(
            source,
            namespace=_namespace(args, source, *(part for part in (routes, materials) if part is not None)),
            systems=args.system,
            render_routes=routes,
            material_profiles=materials,
        )
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2)
        print(
            json.dumps(
                {k: report[k] for k in ('stage', 'passed', 'convertedEffects', 'atomicEffects')}
                | {'blockedEffects': len(report['blockedEffects']), 'manifest': str(out)}
            )
        )
        explain((e['name'], 'not converted, ' + ', '.join(e['features'])) for e in report['blockedEffects'])
        return 0 if report['passed'] else 2
    if args.action == 'compile-operators':
        from pcf_operator_codecs import compile_operator_batch

        report = compile_operator_batch(json.loads(Path(args.manifest).read_text(encoding='utf-8-sig')))
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2)
        print(
            json.dumps(
                {k: report[k] for k in ('stage', 'passed', 'compiledRecords', 'mutedRecords', 'efctConverted')}
                | {'report': str(out)}
            )
        )
        return 0 if report['passed'] else 2
    if args.action in {'pack', 'validate'}:
        from efct_validate import validate_batch
        from porting_core import host_executable

        host = host_executable()
        cache = args.cache or (Path(__file__).resolve().parents[3] / 'build/particle-validation-cache')
        if args.action == 'pack':
            from efct_pack import pack_file

            receipt = pack_file(args.manifest, out)
            report = validate_batch(
                [out], host, expected_manifest=args.manifest, cache=cache, renew_cache=args.renew_cache
            )
            receipt['validation'] = report
            receipt['nativeValidated'] = report['passed']
            with Path(str(out) + '.validation.json').open('x', encoding='utf-8') as stream:
                json.dump(receipt, stream, indent=2)
            print(
                json.dumps(
                    {k: receipt[k] for k in ('output', 'bytes', 'sha256', 'nativeValidated')}
                    | {
                        'effects': report['effects'],
                        'cacheHit': report['cacheHit'],
                        'cacheRenewed': report['cacheRenewed'],
                        'seconds': report['seconds'],
                        'report': str(out) + '.validation.json',
                    }
                )
            )
            return 0 if report['passed'] else 2
        report = validate_batch(
            args.rpak,
            host,
            expected_manifest=args.expected_manifest,
            cache=cache,
            renew_cache=args.renew_cache,
            workers=args.workers,
        )
        with out.open('x', encoding='utf-8') as stream:
            json.dump(report, stream, indent=2)
        print(
            json.dumps(
                {k: report[k] for k in ('passed', 'effects', 'cacheHit', 'cacheRenewed', 'seconds')}
                | {'report': str(out)}
            )
        )
        return 0 if report['passed'] else 2
    report = parse_batch(args.input, workers=args.workers, executor=args.executor)
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open('x', encoding='utf-8') as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    print(
        json.dumps(
            {
                k: report[k]
                for k in (
                    'stage',
                    'passed',
                    'files',
                    'parsedFiles',
                    'particleSystems',
                    'elements',
                    'workers',
                    'executor',
                    'seconds',
                )
            }
            | {'manifest': str(out)}
        )
    )
    explain((Path(row['source']).name, row['reason']) for row in report['failures'])
    return 0 if report['passed'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
