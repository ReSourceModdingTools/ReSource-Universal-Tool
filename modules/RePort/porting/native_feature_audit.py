"""Read-only, hash-bound batch native disassembly and feature-gap audit.

Never executes targets or changes binaries. A successful disassembly is evidence,
not proof that a feature is implemented. Plans and reports are portable JSON.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import importlib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

# Existing Capstone 5.0.6 wheel shipped with the local Ghidra installation.
TRUSTED_CAPSTONE_SHA256 = "761c3deae00b22ac697081cdae1383bb90659dd0d79387a09cf5bdbb22b17064"
STATUSES = {'supported', 'unsupported', 'needs-native-proof'}
# RUT root holds the shared helpers (universal_pipeline, universal_resources).
if str(Path(__file__).resolve().parents[3]) not in sys.path:
    sys.path.append(str(Path(__file__).resolve().parents[3]))
    sys.path.append(str(rut_paths.ROOT / 'foundation/scripts'))


class PEImage:
    def __init__(self, path, expected_sha256):
        self.path = Path(path).resolve(strict=True)
        initial = self.path.stat()
        size = initial.st_size
        if size < 128:
            raise ValueError('PE is truncated')
        with self.path.open('rb') as f:
            head = f.read(64)
            if head[:2] != b'MZ':
                raise ValueError('Missing DOS signature')
            at = struct.unpack_from('<I', head, 60)[0]
            if at > size - 24:
                raise ValueError('PE header leaves file')
            f.seek(at)
            header = f.read(24)
            if header[:4] != b'PE\0\0':
                raise ValueError('Missing PE signature')
            machine, count = struct.unpack_from('<HH', header, 4)
            optional = struct.unpack_from('<H', header, 20)[0]
            # NumberOfSections/SizeOfOptionalHeader are uint16 fields; the section table must fit in the file
            # (checked below).
            # 32 bytes of optional header are needed to read Magic (offset 0) and ImageBase (offset 24).
            if machine != 0x8664 or count < 1 or optional < 32:
                raise ValueError('Only AMD64 PE32+ is admitted')
            if at + 24 + optional + count * 40 > size:
                raise ValueError('PE section table leaves file')
            opt = f.read(optional)
            if struct.unpack_from('<H', opt)[0] != 0x20B:
                raise ValueError('PE32+ required')
            self.image_base = struct.unpack_from('<Q', opt, 24)[0]
            self.sections = []
            for i in range(count):
                b = f.read(40)
                virtual, rva, raw_size, raw = struct.unpack_from('<4I', b, 8)
                flags = struct.unpack_from('<I', b, 36)[0]
                if raw > size or raw_size > size - raw:
                    raise ValueError('Section raw range leaves file')
                self.sections.append((rva, raw_size, raw, flags))
            f.seek(0)
            digest = hashlib.file_digest(f, 'sha256').hexdigest()
        if not re.fullmatch('[0-9a-fA-F]{64}', expected_sha256 or '') or digest != expected_sha256.lower():
            raise ValueError('Binary SHA256 differs from analysis plan')
        after = self.path.stat()
        if (after.st_size, after.st_mtime_ns) != (size, initial.st_mtime_ns):
            raise ValueError('Binary changed while authenticating native analysis')
        self.sha256 = digest
        self.stamp = (size, initial.st_mtime_ns)

    def read(self, rva, size):
        if type(rva) is not int or type(size) is not int or rva < 0 or size < 1:
            raise ValueError('Invalid disassembly range')
        matches = [
            (raw + rva - base, flags)
            for base, n, raw, flags in self.sections
            if base <= rva and rva - base <= n and size <= n - (rva - base)
        ]
        if len(matches) != 1 or not matches[0][1] & 0x20000000:
            raise ValueError('Range must lie in one unambiguous executable section')
        with self.path.open('rb') as f:
            f.seek(matches[0][0])
            data = f.read(size)
        if len(data) != size or self.stamp != (self.path.stat().st_size, self.path.stat().st_mtime_ns):
            raise ValueError('Binary changed during native analysis')
        return data


def load_capstone(wheel=None, directory=None):
    # Never import a decoder from the current directory, PYTHONPATH, target
    # folder, or an arbitrary wheel. Dependencies require explicit source pins.
    if not wheel:
        raise ValueError('Supply the pinned local --capstone-wheel; no download or unrestricted import is performed')
    wheel = Path(wheel).resolve(strict=True)
    with wheel.open('rb') as f:
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    if digest != TRUSTED_CAPSTONE_SHA256:
        raise ValueError('Decoder package SHA256 is not trusted')
    if 'capstone' in sys.modules:
        raise ValueError('A decoder was already imported before the verified dependency')
    if directory is None:
        raise ValueError('Parent-owned decoder directory is required')
    directory = Path(directory).resolve(strict=True)
    if not directory.is_dir() or any(directory.iterdir()):
        raise ValueError('Decoder directory must be new and empty')
    # Windows loads a library from a path over 259 characters only in its extended form, whatever Python can open.
    extended = rut_paths.extended_path(directory, force=True)
    with zipfile.ZipFile(wheel) as z:
        rows = [i for i in z.infolist() if i.filename.startswith('capstone/')]
        for i in rows:
            out = (directory / i.filename).resolve()
            if not out.is_relative_to(directory) or (i.external_attr >> 16) & 0o170000 == 0o120000:
                raise ValueError('Unsafe package path')
            z.extract(i, extended)
    sys.path.insert(0, str(extended))
    return importlib.import_module('capstone')


def decode_worker(out, wheel, workers, directory):
    # Launched using this fixed source with Python -I -S, never a target-provided
    # executable or script. Binary instructions are decoder data only.
    payload = sys.stdin.buffer.read()
    jobs = json.loads(payload)
    out = Path(out).resolve(strict=True)
    if not isinstance(jobs, list):
        raise ValueError('Invalid worker job list')
    for row in jobs:
        if len(row) != 5 or not all(isinstance(row[i], str) and re.fullmatch('[a-zA-Z0-9_-]+', row[i]) for i in (0, 1)):
            raise ValueError('Unsafe worker output identity')
        if type(row[2]) is not int or not 0 <= row[2] <= 2**64 - 1:
            raise ValueError('Invalid instruction address')
        if not isinstance(row[3], str):
            raise ValueError('Invalid worker bytes')
        row[3] = bytes.fromhex(row[3])
    if workers < 1:
        raise ValueError('Worker count must be 1 or more')
    cap = load_capstone(wheel, directory)

    def disassemble(job):
        binary, name, address, data, digest = job
        decoder = cap.Cs(cap.CS_ARCH_X86, cap.CS_MODE_64)
        decoded = 0
        file = f'{binary}--{name}.asm'
        path = out / file
        if path.exists() or path.is_symlink():
            raise ValueError('Refusing to overwrite disassembly output')
        with path.open('x', encoding='utf-8') as stream:
            for at, size, mnemonic, operands in decoder.disasm_lite(data, address):
                raw = data[at - address : at - address + size]
                decoded += size
                stream.write(f'{at:016x}: {raw.hex():30s} {mnemonic} {operands}\n')
        return dict(
            binary=binary,
            id=name,
            address=hex(address),
            requestedBytes=len(data),
            decodedBytes=decoded,
            complete=decoded == len(data),
            sha256=digest,
            rangeSha256=hashlib.sha256(data).hexdigest(),
            assembly=file,
        )

    with ThreadPoolExecutor(max_workers=workers) as pool:
        results = list(pool.map(disassemble, jobs))
    print(json.dumps(dict(ranges=results)))


def isolated_decode(jobs, out, wheel, workers, memory_mib=0):
    if not wheel:
        raise ValueError('Pinned Capstone wheel is required')
    from universal_resources import pool_workers

    workers = max(1, pool_workers(workers, len(jobs), worker_mib=64))
    encoded = json.dumps([(a, b, c, d.hex(), e) for a, b, c, d, e in jobs]).encode()
    # The parent owns cleanup paths. Never let decoder-supplied JSON select a
    # directory for recursive deletion, even if a decoder itself is compromised.
    with tempfile.TemporaryDirectory(prefix='resource-disasm-') as directory:
        # No fixed deadline: universal-settings.json subprocessTimeoutSeconds (unset = none).
        from universal_pipeline import configured_timeout

        timeout = configured_timeout('subprocessTimeoutSeconds')
        args = [
            sys.executable,
            '-I',
            '-S',
            str(Path(__file__).resolve()),
            '--decode-worker',
            '--out',
            str(out),
            '--capstone-wheel',
            str(Path(wheel).resolve()),
            '--workers',
            str(workers),
            '--decoder-dir',
            directory,
        ]
        try:
            if memory_mib:
                from universal_pipeline import WorkerLifetime

                child = subprocess.Popen(
                    args,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                    start_new_session=os.name != 'nt',
                )
                lifetime = WorkerLifetime(child, memory_mib=memory_mib)
                try:
                    stdout, stderr = child.communicate(encoded, timeout=timeout)
                    result = subprocess.CompletedProcess(args, child.returncode, stdout, stderr)
                finally:
                    lifetime.close()
                    child.wait()
            else:
                result = subprocess.run(
                    args,
                    input=encoded,
                    capture_output=True,
                    timeout=timeout,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                    check=False,
                )
        except subprocess.TimeoutExpired as e:
            raise ValueError(f'Native decoder exceeded subprocessTimeoutSeconds ({timeout}s)') from e
        if result.returncode:
            raise ValueError('Isolated decoder failed: ' + result.stderr.decode('utf-8', errors='replace')[-2000:])
        value = json.loads(result.stdout)
    return value['ranges']


def audit(plan, out, *, workers=0, capstone_wheel=None):
    if plan.get('schema') != 'resource-native-analysis-plan-v1':
        raise ValueError('Unknown analysis plan schema')
    binaries = plan.get('binaries', [])
    features = plan.get('features', [])
    if not binaries or not isinstance(features, list):
        raise ValueError('Empty audit plan')
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if (out / 'native-analysis.json').exists():
        raise ValueError('Use a new report directory; prior evidence is immutable')
    began = time.perf_counter()
    jobs = []
    failures = []
    ids = set()
    range_ids = set()
    for binary in binaries:
        identity = binary['id']
        if not re.fullmatch('[a-zA-Z0-9_-]+', identity) or identity in ids:
            raise ValueError('Invalid/duplicate binary ID')
        ids.add(identity)
        try:
            image = PEImage(binary['path'], binary['sha256'])
            for row in binary['ranges']:
                name = row['id']
                size = row['bytes']
                rva = int(row['rva'], 0) if isinstance(row['rva'], str) else row['rva']
                if not re.fullmatch('[a-zA-Z0-9_-]+', name):
                    raise ValueError('Invalid range ID')
                data = image.read(rva, size)
                if (identity, name) in range_ids:
                    raise ValueError('Duplicate range ID')
                range_ids.add((identity, name))
                jobs.append((identity, name, image.image_base + rva, data, image.sha256))
        except (ValueError, OSError, KeyError, struct.error) as error:
            failures.append(dict(binary=identity, error=str(error)))
    if workers < 0:
        raise ValueError('Workers must be 0 (auto) or more')
    from universal_resources import pool_workers

    count = max(1, pool_workers(workers, max(len(jobs), 1), worker_mib=64))
    results = []
    if jobs:
        try:
            results = isolated_decode(jobs, out, capstone_wheel, count)
        except (ValueError, OSError) as error:
            failures.append(dict(stage='isolated-decoder', error=str(error)))
    known = {(r['binary'], r['id']) for r in results if r['complete']}
    flags = []
    for feature in features:
        status = feature.get('status')
        if status not in STATUSES:
            raise ValueError('Feature status must be explicit')
        evidence = feature.get('evidence', [])
        unavailable = any((e['binary'], e['range']) not in known for e in evidence)
        row = dict(feature)
        row['analysisAvailable'] = not unavailable
        if status != 'supported' or unavailable:
            row['flag'] = 'unsupported' if status == 'unsupported' else 'needs-native-proof' if unavailable else status
            flags.append(row)
    report = dict(
        schema='resource-native-analysis-v1',
        analysisPassed=not failures and all(r['complete'] for r in results),
        coverageComplete=not flags and not failures and all(r['complete'] for r in results),
        unsupportedFeatures=flags,
        binaryFailures=failures,
        ranges=results,
        workers=count,
        seconds=time.perf_counter() - began,
        scope='Read-only static disassembly; no automatic implementation or semantic validation',
    )
    (out / 'native-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan')
    parser.add_argument('--out', required=True)
    parser.add_argument('--decode-worker', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--decoder-dir', help=argparse.SUPPRESS)
    parser.add_argument('--workers', type=int, default=0)
    parser.add_argument('--capstone-wheel')
    args = parser.parse_args(argv)
    if args.decode_worker:
        decode_worker(args.out, args.capstone_wheel, args.workers, args.decoder_dir)
        return 0
    if not args.plan:
        parser.error('--plan is required')
    p = Path(args.plan)
    from porting_core import fits_in_memory

    if not fits_in_memory(p.stat().st_size):
        raise ValueError('Analysis plan does not fit in available memory')
    report = audit(
        json.loads(p.read_text(encoding='utf-8-sig')),
        args.out,
        workers=args.workers,
        capstone_wheel=args.capstone_wheel,
    )
    print(
        json.dumps(
            {k: report[k] for k in ('analysisPassed', 'coverageComplete', 'workers', 'seconds')}
            | {'flaggedFeatures': len(report['unsupportedFeatures'])}
        )
    )
    return 0 if report['analysisPassed'] and report['coverageComplete'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
