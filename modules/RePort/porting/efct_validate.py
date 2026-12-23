"""Automated batched EFCT structural/roundtrip validation and validated cache.

Cache keys bind package bytes, expected JSON, reader and validator code. Parsing
and byte-equivalence are separate from CPU preview or in-game visual support.
"""

from pathlib import Path
import hashlib
import json
import os
import struct
import subprocess
import tempfile
import time
import uuid

POLICY = 'efct-structural-roundtrip-v3'
GROUPS = ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints')


def digest(path):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def canonical(document):
    if document.get('schema') != 'resource-efct-pack-v1':
        raise ValueError('Expected compiled EFCT JSON schema')
    effects = []
    seen = set()
    for effect in document['effects']:
        guid = int(effect['guid'], 0) if isinstance(effect['guid'], str) else effect['guid']
        if guid in seen:
            raise ValueError('Duplicate expected EFCT GUID')
        seen.add(guid)
        elements = []
        for element in effect['elements']:
            header = bytearray.fromhex(element['headerHex'])
            if len(header) != 320:
                raise ValueError('Invalid expected EFCT header')
            for begin, end in ((0, 96), (128, 160)):
                header[begin:end] = bytes(end - begin)
            item = {
                k: element.get(k, '' if k == 'fallback' else None)
                for k in ('name', 'id', 'material', 'fallback', 'maximumParticles')
            }
            item['header'] = header.hex()
            item['id'] = str(uuid.UUID(item['id']))
            item['children'] = [
                {'timeF32': struct.pack('<f', x.get('time', 0)).hex(), 'index': x['index'], 'flags': x.get('flags', 0)}
                for x in element.get('children', [])
            ]
            for group in GROUPS:
                rows = []
                for op in element.get(group, []):
                    prefix = bytearray.fromhex(op['prefixHex'])
                    prefix[:2] = bytes(2)
                    payload = bytearray.fromhex(op['payloadHex'])
                    strings = op.get('payloadStrings', [])
                    for string in strings:
                        offset = string['offset']
                        if (
                            op['name'] != 'Emit Decal'
                            or len(payload) != 136
                            or type(offset) is not int
                            or offset not in (8, 40, 72, 104)
                        ):
                            raise ValueError('Unsupported canonical nested string')
                        payload[offset : offset + 8] = bytes(8)
                    rows.append(
                        {
                            'name': op['name'],
                            'prefix': prefix.hex(),
                            'payload': payload.hex(),
                            'sourceRelocations': op.get('sourceRelocations', []),
                            'payloadStrings': sorted(strings, key=lambda x: x['offset']),
                        }
                    )
                item[group] = rows
            elements.append(item)
        # Packing places children before parents for native registration. Compare
        # graph identities rather than the source document's incidental indices.
        identities = [item['id'] for item in elements]
        if len(set(identities)) != len(identities):
            raise ValueError('Duplicate EFCT element identity')
        for item in elements:
            for child in item['children']:
                index = child.pop('index')
                if type(index) is not int or not 0 <= index < len(identities):
                    raise ValueError('Invalid EFCT child index')
                child['elementId'] = identities[index]
        elements.sort(key=lambda item: item['id'])
        effects.append({'guid': guid, 'name': effect['name'], 'elements': elements})
    return sorted(effects, key=lambda x: x['guid'])


def encoded(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()


def publish(path, data, renew=False):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and not renew:
        if path.read_bytes() != data:
            raise ValueError('Existing cache content differs; renew after validating')
        return
    fd, name = tempfile.mkstemp(prefix='cache-', suffix='.tmp', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(name, path)
    finally:
        Path(name).unlink(missing_ok=True)


# Windows CreateProcess rejects command lines longer than 32767 characters.
COMMAND_LINE_LIMIT = 32767


def _native_batches(host, inputs, target, workers):
    """Split the GUID selection so each native command line fits the OS limit."""
    base = [str(host), 'efct-report', *map(str, inputs), '--threads', str(workers)]
    # Room for the longer 'efct-export' verb and its '--out PATH' pair.
    reserve = len(' efct-export --out ') + 260
    if target is None:
        batches = [[]]
    else:
        batches, current = [], []
        for effect in target:
            pair = ['--guid', hex(effect['guid'])]
            if current and len(subprocess.list2cmdline(base + current + pair)) + reserve > COMMAND_LINE_LIMIT:
                batches.append(current)
                current = []
            current += pair
        batches.append(current)
    for batch in batches:
        if len(subprocess.list2cmdline(base + batch)) + reserve > COMMAND_LINE_LIMIT:
            raise ValueError('EFCT package paths alone exceed the Windows command-line limit')
    return base, batches


def _run_native(host, inputs, target, workers, folder):
    """Run report and export for every GUID batch concurrently; merge the documents."""
    from concurrent.futures import ThreadPoolExecutor

    base, batches = _native_batches(host, inputs, target, workers)
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)

    def report(batch):
        result = subprocess.run(base + batch, capture_output=True, text=True, creationflags=flags)
        try:
            return json.loads(result.stdout)
        except ValueError:
            raise ValueError('Native EFCT validation failed: ' + result.stderr[-2000:]) from None

    def export(index, batch):
        out = folder / f'readback-{index}.json'
        args = [base[0], 'efct-export', *base[2:], *batch, '--out', str(out)]
        result = subprocess.run(args, capture_output=True, text=True, creationflags=flags)
        if result.returncode or not out.is_file():
            raise ValueError('Native EFCT record readback failed: ' + result.stderr[-2000:])
        return json.loads(out.read_text(encoding='utf-8-sig'))

    # Each native process is itself multithreaded; run the two verbs side by side.
    with ThreadPoolExecutor(max_workers=2) as pool:
        reports = [pool.submit(report, batch) for batch in batches]
        exports = [pool.submit(export, i, batch) for i, batch in enumerate(batches)]
        reports = [f.result() for f in reports]
        exports = [f.result() for f in exports]
    native = dict(reports[0])
    for extra in reports[1:]:
        if extra.get('schema') != native.get('schema'):
            native['schema'] = None
        for field in ('total', 'parsed', 'cpuCompatible'):
            native[field] = native.get(field, 0) + extra.get(field, 0)
        native['effects'] = native.get('effects', []) + extra.get('effects', [])
    exported = dict(exports[0])
    for extra in exports[1:]:
        if extra.get('schema') != exported.get('schema'):
            raise ValueError('Native EFCT readback batches disagree on schema')
        exported['effects'] = exported['effects'] + extra['effects']
    return native, exported


def validate_batch(packages, host, *, expected_manifest=None, cache=None, renew_cache=False, workers=0):
    began = time.perf_counter()
    host = Path(host).resolve(strict=True)
    if type(workers) is not int or workers < 0:
        raise ValueError('Validation workers must be 0 (auto) or more')
    from porting_core import fits_in_memory

    inputs = sorted({Path(p).resolve(strict=True) for p in packages})
    if not inputs:
        raise ValueError('EFCT validation requires packages')
    if expected_manifest and not fits_in_memory(Path(expected_manifest).stat().st_size):
        raise ValueError('Expected manifest does not fit in available memory')
    expected = json.loads(Path(expected_manifest).read_text(encoding='utf-8-sig')) if expected_manifest else None
    target = canonical(expected) if expected is not None else None
    target_digest = hashlib.sha256(encoded(target)).hexdigest()
    fingerprints = dict(
        policy=POLICY,
        packages=[{'sha256': digest(p), 'bytes': p.stat().st_size} for p in inputs],
        expected=target_digest,
        reader=digest(host),
        validator=digest(__file__),
    )
    key = hashlib.sha256(encoded(fingerprints)).hexdigest()
    root = Path(cache).resolve() if cache else None
    entry = root / 'entries' / f'{key}.json' if root else None
    if entry and entry.exists() and fits_in_memory(entry.stat().st_size) and not renew_cache:
        try:
            receipt = json.loads(entry.read_text())
            object_path = root / 'objects' / (receipt['objectSha256'] + '.json')
            if receipt['key'] != key or receipt['fingerprints'] != fingerprints or not receipt['report']['passed']:
                raise ValueError('Stale cache entry')
            if len(receipt['objectSha256']) != 64 or any(c not in '0123456789abcdef' for c in receipt['objectSha256']):
                raise ValueError('Invalid cache object identity')
            if not fits_in_memory(object_path.stat().st_size):
                raise ValueError('Cache object does not fit in available memory')
            payload = object_path.read_bytes()
            if hashlib.sha256(payload).hexdigest() != receipt['objectSha256']:
                raise ValueError('Cache object integrity failure')
            actual = json.loads(payload)
            if target is not None and actual != target:
                raise ValueError('Cache differs from expected baseline')
            report = dict(receipt['report'])
            report.update(
                cacheHit=True,
                cacheRenewed=False,
                seconds=time.perf_counter() - began,
                packages=[str(p) for p in inputs],
            )
            return report
        except (ValueError, KeyError, OSError, json.JSONDecodeError):
            pass
    with tempfile.TemporaryDirectory(prefix='efct-validate-') as td:
        td = Path(td)
        native, exported = _run_native(host, inputs, target, workers, td)
        parsed = (
            native.get('schema') == 'resource-efct-cpu-coverage-v1'
            and native.get('total', 0) > 0
            and native.get('parsed') == native.get('total')
        )
        actual = canonical(exported)
        equal = target is None or actual == target
        if target is not None:
            parsed = parsed and len(actual) == len(target)
        data = encoded(actual)
        object_digest = hashlib.sha256(data).hexdigest()
        report = dict(
            schema='resource-efct-batch-validation-v1',
            policy=POLICY,
            passed=bool(parsed and equal),
            structuralParsed=bool(parsed),
            roundtripMatches=equal if target is not None else None,
            effects=len(actual),
            cpuPreviewCompatible=native.get('cpuCompatible', 0),
            cpuPreviewLimited=native.get('total', 0) - native.get('cpuCompatible', 0),
            cacheHit=False,
            cacheRenewed=bool(renew_cache),
            cacheKey=key,
            baselineSha256=object_digest,
            packages=[str(p) for p in inputs],
            seconds=time.perf_counter() - began,
            gpuValidated=False,
            inGameValidated=False,
            unsupportedPreviewFeatures=[
                {'name': r['name'], 'reason': r['firstBlocker']}
                for r in native.get('effects', [])
                if r.get('firstBlocker')
            ],
        )
        if root and report['passed']:
            publish(root / 'objects' / f'{object_digest}.json', data, renew=True)
            publish(
                entry,
                encoded(
                    dict(
                        schema='resource-efct-validation-cache-v1',
                        key=key,
                        fingerprints=fingerprints,
                        objectSha256=object_digest,
                        report=report,
                    )
                ),
                renew=True,
            )
        return report
