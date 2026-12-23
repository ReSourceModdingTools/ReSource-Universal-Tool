"""Parallel, deterministic PCF-to-EFCT serialization comparison.

Consumes typed PCF interchange and native ``efct-export`` JSON. Native game
assets are comparison evidence, not assumed identical revisions of PCF assets.
Only UUIDs and the rebuilt dictionary index are ignored in operator prefixes.
No input binary is loaded as code or executed.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from collections import Counter, defaultdict, deque
from concurrent.futures import ThreadPoolExecutor, ProcessPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import time

from pcf_operator_codecs import compile_operator, UnsupportedOperator
from pcf_to_efct import load_root_profile, GROUPS, compile_header, compile_children
import struct


def load_manifest(path):
    path = Path(path)
    from porting_core import fits_in_memory

    if not fits_in_memory(path.stat().st_size):
        raise ValueError('Manifest does not fit in available memory')
    raw = path.read_bytes()
    return json.loads(raw.decode('utf-8-sig')), hashlib.sha256(raw).hexdigest()


def byte_difference(actual, expected):
    """Retain exact differing offsets, including length changes."""
    return {
        'actualBytes': len(actual),
        'expectedBytes': len(expected),
        'offsets': [i for i in range(max(len(actual), len(expected))) if actual[i : i + 1] != expected[i : i + 1]],
        'actualHex': actual.hex(),
        'expectedHex': expected.hex(),
    }


def normalized_prefix(record):
    out = bytearray.fromhex(record['prefixHex'])
    if not 96 <= len(out) <= 160:
        raise ValueError('Invalid native operator prefix extent')
    out[:2] = bytes(2)  # Rebuilt effect-local operator-name dictionary index.
    out[16:32] = bytes(16)  # Source/native authored UUIDs differ independently.
    return bytes(out)


def compare_one(job):
    system, operators, native, profile, native_children = job
    result = {
        'name': system['name'],
        'operators': [],
        'missingMappings': [],
        'serializationDifferences': [],
        'orderDifferences': [],
        'mutedOperators': 0,
    }
    header, maximum, material, issues = compile_header(system, profile)
    result['missingMappings'].extend(issues)
    if native is None:
        result['missingReference'] = True
        return result
    result['missingReference'] = False
    # Pointer/array metadata, name/UUID and typed duplicate fields are rebuilt.
    actual = bytearray(header)
    expected = bytearray.fromhex(native['headerHex'])
    if len(expected) != 320:
        raise ValueError('Expected native EFCT element header')
    for start, end in ((0, 96), (128, 160)):
        actual[start:end] = bytes(end - start)
        expected[start:end] = bytes(end - start)
    if actual != expected:
        result['serializationDifferences'].append({'scope': 'header', 'difference': byte_difference(actual, expected)})
    for key, value in (('maximumParticles', maximum), ('material', material)):
        if value != native[key]:
            result['serializationDifferences'].append({'scope': key, 'actual': value, 'expected': native[key]})
    links, child_issues = compile_children(system, operators)
    result['missingMappings'].extend(child_issues)
    result['childDefinitions'] = [link['name'].casefold() for link in links]
    source_children = [
        {'name': link['name'], 'timeHex': struct.pack('<f', link['time']).hex(), 'flags': link['flags']}
        for link in links
    ]
    if source_children != native_children:
        result['serializationDifferences'].append(
            {'scope': 'children', 'actual': source_children, 'expected': native_children}
        )
    if native.get('fallback'):
        result['serializationDifferences'].append({'scope': 'fallback', 'actual': '', 'expected': native['fallback']})
    for group in GROUPS:
        targets = native.get(group, [])
        queues = defaultdict(deque)
        for i, target in enumerate(targets):
            queues[target['name'].casefold()].append((i, target))
        source_order = []
        target_order = [t['name'].casefold() for t in targets]
        for ref in system['attributes'].get(group, {}).get('value', []):
            op = operators.get(ref.get('element')) if isinstance(ref, dict) else None
            if op is None:
                result['missingMappings'].append(group + ': unresolved source reference')
                continue
            name = op['attributes'].get('functionName', {}).get('value', '')
            if op['attributes'].get('mute', {}).get('value') is True:
                result['mutedOperators'] += 1
                continue
            source_order.append(name.casefold())
            paired = queues[name.casefold()].popleft() if queues[name.casefold()] else None
            row = {'group': group, 'name': name, 'sourceId': op['id'], 'nativeIndex': paired[0] if paired else None}
            try:
                record = compile_operator(op, group)
            except (UnsupportedOperator, ValueError, TypeError, OverflowError) as error:
                row['status'] = 'mapping-missing'
                row['features'] = error.features if isinstance(error, UnsupportedOperator) else [str(error)]
                result['missingMappings'].extend(row['features'])
                result['operators'].append(row)
                continue
            if not paired:
                row['status'] = 'reference-missing'
                result['operators'].append(row)
                continue
            target = paired[1]
            differences = {}
            for label, a, b in (
                ('prefix', normalized_prefix(record), normalized_prefix(target)),
                ('payload', bytes.fromhex(record['payloadHex']), bytes.fromhex(target['payloadHex'])),
            ):
                if a != b:
                    differences[label] = byte_difference(a, b)
            if target.get('sourceRelocations'):
                differences['relocations'] = target['sourceRelocations']
            if record.get('payloadStrings', []) != target.get('payloadStrings', []):
                differences['payloadStrings'] = {
                    'actual': record.get('payloadStrings', []),
                    'expected': target.get('payloadStrings', []),
                }
            row['status'] = 'different' if differences else 'equal'
            if differences:
                row['differences'] = differences
            result['operators'].append(row)
        if source_order != target_order:
            result['orderDifferences'].append({'group': group, 'source': source_order, 'native': target_order})
        for queue in queues.values():
            for index, target in queue:
                result['serializationDifferences'].append(
                    {'scope': group, 'nativeOnlyOperator': target['name'], 'nativeIndex': index}
                )
    result['equivalent'] = not (
        result['missingMappings'] or result['serializationDifferences'] or result['orderDifferences']
    ) and all(r['status'] == 'equal' for r in result['operators'])
    return result


def compare(document, reference, *, workers=0, executor='auto'):
    if document.get('schema') != 'resource-pcf-interchange-v1' or reference.get('schema') != 'resource-efct-pack-v1':
        raise ValueError('Expected typed PCF and native EFCT manifests')
    if type(workers) is not int or workers < 0:
        raise ValueError('Workers must be 0 (automatic) or a positive count')
    if executor not in ('auto', 'thread', 'process'):
        raise ValueError('Unknown comparison executor')
    began = time.perf_counter()
    index = {}
    children = {}
    for effect in reference['effects']:
        # Native exports repeat child systems in multiple parent effects. Match
        # each source definition to its own named root, not an arbitrary parent.
        key = effect['name'].casefold()
        roots = [e for e in effect['elements'] if e['name'].casefold() == key]
        if len(roots) > 1 or key in index:
            raise ValueError('Ambiguous native reference element name: ' + key)
        if roots:
            index[key] = roots[0]
            children[key] = [
                {
                    'name': effect['elements'][link['index']]['name'],
                    'timeHex': struct.pack('<f', link['time']).hex(),
                    'flags': link['flags'],
                }
                for link in roots[0].get('children', [])
            ]
    profile = load_root_profile()
    jobs = []
    seen = set()
    parse_failures = []
    for source in document['documents']:
        if not source.get('passed'):
            parse_failures.append(source['path'])
            continue
        ops = {e['id']: e for e in source['elements']}
        for system in source['elements']:
            if system['type'] != 'DmeParticleSystemDefinition':
                continue
            key = system['name'].casefold()
            if key in seen:
                raise ValueError('Duplicate source system name: ' + key)
            seen.add(key)
            # Transfer only referenced operators to process workers, not the file.
            ids = {
                r.get('element')
                for g in GROUPS
                for r in system['attributes'].get(g, {}).get('value', [])
                if isinstance(r, dict)
            }
            child_ids = {
                r.get('element')
                for r in system['attributes'].get('children', {}).get('value', [])
                if isinstance(r, dict)
            }
            ids.update(child_ids)
            ids.update(
                ops[k]['attributes'].get('child', {}).get('value', {}).get('element') for k in child_ids if k in ops
            )
            jobs.append((system, {k: ops[k] for k in ids if k in ops}, index.get(key), profile, children.get(key, [])))
    from universal_resources import pool_workers

    count = pool_workers(workers, max(len(jobs), 1))
    # Tiny schema/byte comparisons favor threads over Windows process startup.
    mode = 'thread' if executor == 'auto' else executor
    pool = ThreadPoolExecutor if mode == 'thread' else ProcessPoolExecutor
    with pool(max_workers=count) as active:
        results = list(active.map(compare_one, jobs))
    # Root serialization equality alone is insufficient for composed effects.
    # Include every reachable source child and reject cycles.
    result_index = {e['name'].casefold(): e for e in results}
    root_equal = sum(e.get('equivalent', False) for e in results)
    for effect in results:
        stack = [(effect['name'].casefold(), False, 0)]
        complete = True
        active = set()
        done = set()
        edges = 0
        while stack:
            key, leaving, depth = stack.pop()
            node = result_index.get(key)
            if leaving:
                active.remove(key)
                done.add(key)
                continue
            if key in active or not node or not node.get('equivalent', False):
                complete = False
                break
            if key in done:
                continue
            active.add(key)
            stack.append((key, True, depth))
            children = node.get('childDefinitions', [])
            edges += len(children)
            stack.extend((child, False, depth + 1) for child in reversed(children))
        effect['compositionEquivalent'] = complete
    statuses = Counter(r['status'] for effect in results for r in effect['operators'])
    gaps = Counter(gap for effect in results for gap in set(effect['missingMappings']))
    return {
        'schema': 'resource-pcf-efct-comparison-v1',
        'passed': not parse_failures and all(e['compositionEquivalent'] for e in results),
        'systems': len(results),
        'matchedSystems': sum(not e['missingReference'] for e in results),
        'equivalentRootSystems': root_equal,
        'equivalentSystems': sum(e['compositionEquivalent'] for e in results),
        'operatorResults': dict(sorted(statuses.items())),
        'mutedOperators': sum(e['mutedOperators'] for e in results),
        'rankedGaps': [{'feature': name, 'effects': n} for name, n in gaps.most_common()],
        'parseFailures': parse_failures,
        'workers': count,
        'executor': mode,
        'seconds': time.perf_counter() - began,
        'effects': results,
        'scope': 'Serialization comparison; native-reference differences require review, not automatic source '
            'replacement. No GPU or in-game validation.',
    }
