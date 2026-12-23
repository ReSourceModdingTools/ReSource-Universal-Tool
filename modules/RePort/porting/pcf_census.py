"""Parallel whole-corpus conversion coverage without duplicate-name ambiguity.

Each PCF keeps its own definition scope. Per-definition coverage and conservative
unique-name coverage are separate, so map-specific variants cannot inflate
whole-game support. Successful compilation is not native or in-game validation.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, ProcessPoolExecutor
import os
import time
from pcf_to_efct import convert
from functools import partial


def inspect_document(source, namespace):
    definitions = [e for e in source.get('elements', []) if e['type'] == 'DmeParticleSystemDefinition']
    if not source.get('passed'):
        return {
            'source': source['path'],
            'parsePassed': False,
            'error': source.get('error', 'PCF parse failed'),
            'systems': [],
        }
    try:
        result = convert({'schema': 'resource-pcf-interchange-v1', 'documents': [source]}, namespace=namespace)
        blocked = {e['name'].casefold(): e['features'] for e in result['blockedEffects']}
        passed = {e['sourceName'].casefold() for e in result['effects']}
        systems = [
            {
                'id': e['id'],
                'name': e['name'],
                'converted': e['name'].casefold() in passed,
                'features': blocked.get(e['name'].casefold(), []),
            }
            for e in definitions
        ]
        return {'source': source['path'], 'sha256': source['sha256'], 'parsePassed': True, 'systems': systems}
    except (ValueError, TypeError, KeyError, OverflowError) as error:
        return {
            'source': source['path'],
            'sha256': source['sha256'],
            'parsePassed': True,
            'error': str(error),
            'systems': [
                {'id': e['id'], 'name': e['name'], 'converted': False, 'features': ['file conversion: ' + str(error)]}
                for e in definitions
            ],
        }


def census(document, *, namespace, workers=0, executor='auto'):
    if document.get('schema') != 'resource-pcf-interchange-v1':
        raise ValueError('Typed PCF interchange required')
    if type(workers) is not int or not 0 <= workers:
        raise ValueError('Workers must be 0 (auto) or more')
    if executor not in ('auto', 'thread', 'process'):
        raise ValueError('Unknown census executor')
    sources = document['documents']
    if not isinstance(sources, list) or not sources:
        raise ValueError('Census needs at least one source document')
    from universal_resources import pool_workers

    start = time.perf_counter()
    count = pool_workers(workers, len(sources))
    mode = 'thread' if executor == 'auto' else executor
    pool = ThreadPoolExecutor if mode == 'thread' else ProcessPoolExecutor
    with pool(max_workers=count) as active:
        results = list(active.map(partial(inspect_document, namespace=namespace), sources))
    systems = [e for file in results for e in file['systems']]
    names = defaultdict(list)
    gaps = Counter()
    for row in systems:
        names[row['name'].casefold()].append(row['converted'])
        gaps.update(set(row['features']))
    converted = sum(s['converted'] for s in systems)
    all_variants = sum(all(v) for v in names.values())
    any_variants = sum(any(v) for v in names.values())
    return {
        'schema': 'resource-pcf-corpus-coverage-v1',
        'stage': 'conversion-coverage',
        'scope': 'All supplied PCF files; archive extraction completeness is recorded separately.',
        'files': len(results),
        'parsedFiles': sum(r['parsePassed'] for r in results),
        'systems': len(systems),
        'convertedSystems': converted,
        'conversionPercent': 100 * converted / len(systems) if systems else 0.0,
        'uniqueNames': len(names),
        'uniqueNamesAllVariantsConverted': all_variants,
        'uniqueNamesAnyVariantConverted': any_variants,
        'uniqueNameCoveragePercent': 100 * all_variants / len(names) if names else 0.0,
        'passed': bool(systems) and all(r['parsePassed'] for r in results) and converted == len(systems),
        'censusComplete': all(r['parsePassed'] for r in results),
        'nativeValidated': False,
        'inGameValidated': False,
        'workers': count,
        'executor': mode,
        'seconds': time.perf_counter() - start,
        'rankedGaps': [{'feature': name, 'systems': n} for name, n in gaps.most_common()],
        'documents': results,
    }
