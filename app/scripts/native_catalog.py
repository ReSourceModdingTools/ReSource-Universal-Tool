"""Recursive PE module catalog for the native-analysis CLI. Targets remain data."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import html
import json
import mmap
import os
from pathlib import Path
import struct
import time


def inspect(path):
    """Bounded PE32/PE32+ metadata, ordinary/delay dependencies and exports."""
    before = path.stat()
    if not 128 <= before.st_size <= 1024**3:
        raise ValueError('Module size outside 128B..1GiB profile')
    with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:

        def unpack(fmt, at):
            size = struct.calcsize(fmt)
            if at < 0 or at + size > len(data):
                raise ValueError('PE field outside file')
            return struct.unpack_from(fmt, data, at)

        if data[:2] != b'MZ':
            raise ValueError('Missing DOS signature')
        (pe,) = unpack('<I', 60)
        if data[pe : pe + 4] != b'PE\0\0':
            raise ValueError('MZ file without PE signature')
        machine, count, timestamp = unpack('<HHI', pe + 4)
        optional_size, flags = unpack('<HH', pe + 20)
        opt = pe + 24
        (magic,) = unpack('<H', opt)
        if magic not in (0x10B, 0x20B) or not 1 <= count <= 96:
            raise ValueError('Unsupported PE optional header or section count')
        bits = 64 if magic == 0x20B else 32
        dirstart = 112 if bits == 64 else 96
        if optional_size < dirstart or optional_size > 4096:
            raise ValueError('Invalid optional-header extent')
        (entry,) = unpack('<I', opt + 16)
        (base,) = unpack('<Q' if bits == 64 else '<I', opt + (24 if bits == 64 else 28))
        (subsystem,) = unpack('<H', opt + 68)
        (header_bytes,) = unpack('<I', opt + 60)
        (dircount,) = unpack('<I', opt + dirstart - 4)
        if dircount > 16 or dirstart + dircount * 8 > optional_size or header_bytes > len(data):
            raise ValueError('Invalid data-directory or header extent')
        directories = [unpack('<II', opt + dirstart + i * 8) for i in range(dircount)]
        directories += [(0, 0)] * (16 - dircount)
        sections = []
        for i in range(count):
            at = opt + optional_size + i * 40
            virtual, rva, size, offset = unpack('<4I', at + 8)
            (section_flags,) = unpack('<I', at + 36)
            if offset > len(data) or size > len(data) - offset:
                raise ValueError('Section outside file')
            sections.append(
                dict(
                    name=data[at : at + 8].rstrip(b'\0').decode('ascii', 'replace'),
                    rva=rva,
                    bytes=size,
                    offset=offset,
                    virtualBytes=virtual,
                    flags=section_flags,
                )
            )

        def file_offset(rva, size=1):
            matches = [
                s['offset'] + rva - s['rva']
                for s in sections
                if s['rva'] <= rva and 0 <= size <= s['bytes'] - (rva - s['rva'])
            ]
            if 0 <= rva < header_bytes and 0 <= size <= header_bytes - rva:
                matches.append(rva)
            if len(matches) != 1:
                raise ValueError('RVA outside one unique file-backed range')
            return matches[0]

        def string(rva):
            at = file_offset(rva)
            end = data.find(b'\0', at, min(at + 4096, len(data)))
            if end < 0:
                raise ValueError('Unterminated PE string')
            file_offset(rva, end - at + 1)
            return data[at:end].decode('utf-8', 'replace')

        imports, delays, exports, issues = [], [], [], []
        for index, stride, result in ((1, 20, imports), (13, 32, delays)):
            rva, size = directories[index]
            if not rva and not size:
                continue
            if not rva or not stride <= size <= 4 * 1024 * 1024:
                raise ValueError('Invalid import-directory extent')
            at = file_offset(rva, size)
            terminated = False
            for delta in range(0, size - stride + 1, stride):
                row = unpack('<' + 'I' * (stride // 4), at + delta)
                if not any(row):
                    terminated = True
                    break
                name = row[3] if index == 1 else row[1]
                if index == 13 and not row[0] & 1:
                    name -= base
                result.append(string(name))
            if not terminated:
                issues.append('Import descriptor table lacks terminator within declared extent')
        rva, size = directories[0]
        ordinal_slots = 0
        if rva:
            at = file_offset(rva, 40)
            ordinal_base, functions, names, addresses, pointers, ordinals = unpack('<6I', at + 16)
            # Table extents are validated against the file by file_offset below.
            aa = file_offset(addresses, functions * 4) if functions else 0
            na = file_offset(pointers, names * 4) if names else 0
            oa = file_offset(ordinals, names * 2) if names else 0
            ordinal_slots = sum(unpack('<I', aa + 4 * i)[0] != 0 for i in range(functions))
            for i in range(names):
                (ordinal,) = unpack('<H', oa + 2 * i)
                if ordinal >= functions:
                    raise ValueError('Export ordinal outside table')
                (target,) = unpack('<I', aa + 4 * ordinal)
                exports.append(
                    dict(
                        name=string(unpack('<I', na + 4 * i)[0]),
                        rva=target,
                        ordinal=ordinal_base + ordinal,
                        forwarder=string(target) if rva <= target < rva + size else None,
                    )
                )
        unwind_count = None
        rva, size = directories[3]
        if machine == 0x8664:
            unwind_count = 0
            if size:
                if size % 12:
                    raise ValueError('Invalid AMD64 runtime-function directory')
                at = file_offset(rva, size)
                for i in range(size // 12):
                    begin, end, unwind = unpack('<III', at + 12 * i)
                    if begin == end == 0:
                        continue
                    if begin >= end:
                        raise ValueError('Invalid runtime-function extent')
                    file_offset(begin, end - begin)
                    unwind_count += 1
        stream.seek(0)
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        clr_rva, clr_bytes = directories[14]
        result = dict(
            sha256=digest,
            bytes=len(data),
            machine=hex(machine),
            bits=bits,
            architecture={0x8664: 'AMD64', 0x14C: 'x86', 0xAA64: 'ARM64'}.get(machine, 'other'),
            imageBase=hex(base),
            entryRva=hex(entry),
            subsystem=subsystem,
            coffTimestamp=timestamp,
            dll=bool(flags & 0x2000),
            managed=bool(clr_rva and clr_bytes),
            imports=sorted(set(imports), key=str.casefold),
            delayImports=sorted(set(delays), key=str.casefold),
            exports=exports,
            exportSlots=ordinal_slots,
            namedExports=len(exports),
            unwindRanges=unwind_count,
            sections=sections,
            issues=issues,
            deepAnalysisSupported=machine == 0x8664 and not bool(clr_rva and clr_bytes),
        )
    after = path.stat()
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError('Module changed while cataloging')
    return result


def _install_roles():
    # Install-layout role rules are data (foundation/profiles/install-roles.json), not code.
    return json.loads((Path(__file__).resolve().parents[2] / 'foundation/profiles/install-roles.json').read_text(encoding='utf-8'))


INSTALL_ROLES = _install_roles()
_MATCH = {'prefix': str.startswith, 'contains': lambda text, value: value in text, 'exact': str.__eq__}


def role(name):
    lower = name.lower().replace('\\', '/')
    for rule in INSTALL_ROLES['rules']:
        if _MATCH[rule['match']](lower, rule['value'].lower()):
            return rule['role']
    return INSTALL_ROLES['default']


def catalog(installation, output, workers=8, analysis_roots=()):
    import native_analysis as native

    if not workers:
        from universal_resources import pool_workers, cpu_count

        # Module count is unknown before the scan; the device's CPUs bound the pool.
        workers = pool_workers(0, cpu_count())
    budget = native.resource_budget(workers, 1)
    root = Path(installation).resolve(strict=True)
    out = Path(output).resolve()
    if not root.is_dir() or out.is_relative_to(root):
        raise ValueError('Choose an installation directory and separate output')
    out.mkdir(parents=True, exist_ok=False)
    started = time.perf_counter()
    candidates, rejected, scanned, skipped = [], [], 0, []
    for folder, dirs, names in os.walk(root, followlinks=False):
        for d in list(dirs):
            path = Path(folder) / d
            if path.is_symlink() or path.is_junction():
                skipped.append(str(path.relative_to(root)))
                dirs.remove(d)
        for name in names:
            path = Path(folder) / name
            scanned += 1
            if path.is_symlink():
                skipped.append(str(path.relative_to(root)))
                continue
            try:
                with path.open('rb') as stream:
                    magic = stream.read(2)
                if magic == b'MZ':
                    candidates.append(path)
                elif path.suffix.lower() in ('.exe', '.dll', '.asi', '.sys', '.node'):
                    rejected.append(dict(path=path.relative_to(root).as_posix(), reason='Not an MZ/PE module'))
            except OSError as e:
                rejected.append(dict(path=path.relative_to(root).as_posix(), reason=str(e)))
    if len(candidates) > 4096:
        raise ValueError('Installation exceeds 4096-module budget')
    prior = defaultdict(list)
    for directory in analysis_roots:
        directory = Path(directory).resolve(strict=True)
        for report in directory.glob('*/report.json'):
            if report.stat().st_size > 4 * 1024 * 1024:
                continue
            try:
                obj = json.loads(report.read_text())
                identity = obj.get('sha256') or obj.get('summary', {}).get('executableSha256')
                if identity and 'summary' in obj:
                    prior[identity].append(dict(report=str(report), summary=obj['summary'], seconds=obj.get('seconds')))
            except (ValueError, OSError):
                continue
        consolidated = directory / 'native-client-consolidated/export/summary.json'
        if consolidated.is_file():
            obj = json.loads(consolidated.read_text())
            prior[obj['executableSha256']].append(dict(report=str(consolidated), summary=obj))

    def job(path):
        name = path.relative_to(root).as_posix()
        try:
            row = inspect(path)
            return dict(
                path=name, status='cataloged', role=role(name), priorAnalysis=prior.get(row['sha256'], []), **row
            )
        except (ValueError, OSError, struct.error) as error:
            return dict(path=name, status='rejected', reason=str(error), role=role(name))

    from universal_resources import pool_workers

    with ThreadPoolExecutor(max_workers=max(1, pool_workers(workers, len(candidates)))) as pool:
        rows = list(pool.map(job, sorted(candidates)))
    modules = [r for r in rows if r['status'] == 'cataloged']
    rejected += [r for r in rows if r['status'] == 'rejected']
    identities = defaultdict(list)
    by_name = defaultdict(list)
    for row in modules:
        identities[row['sha256']].append(row['path'])
        by_name[Path(row['path']).name.casefold()].append(row['path'])
    dependencies = []
    for row in modules:
        for kind in ('imports', 'delayImports'):
            for name in row[kind]:
                targets = by_name.get(name.casefold(), [])
                dependencies.append(
                    dict(
                        source=row['path'],
                        name=name,
                        kind=kind,
                        candidates=targets,
                        resolution=(
                            'unique-installed-candidate'
                            if len(targets) == 1
                            else 'ambiguous-installed-candidates' if targets else 'external-or-dynamic-unresolved'
                        ),
                    )
                )
    report = dict(
        schema='resource-native-module-catalog-v1',
        installation=str(root),
        scannedFiles=scanned,
        moduleCount=len(modules),
        uniqueBinaryCount=len(identities),
        architectures=dict(Counter(r['architecture'] for r in modules)),
        roles=dict(Counter(r['role'] for r in modules)),
        budget=budget,
        modules=modules,
        dependencies=dependencies,
        identicalBinaries=[v for v in identities.values() if len(v) > 1],
        rejected=rejected,
        skippedLinks=skipped,
        seconds=time.perf_counter() - started,
        processingComplete=not skipped and all(r['reason'] == 'Not an MZ/PE module' for r in rejected),
        limitations=[
            'Installation inventory is not an authenticated shipped-file manifest. Roles are path/name-based candidates.',
            'Archive/installer embedded payloads are not extracted. Only unpacked files were scanned.',
            'Ordinary and delay-import libraries are cataloged. Dynamic LoadLibrary targets and runtime search order remain unresolved.',
            'Unwind entries can be fragments and omit leaf functions; counts are not complete function discovery.',
            'No target executable was run. Prior analysis is linked only by exact SHA-256.',
        ],
    )
    native.write(out / 'catalog.json', report)
    with (out / 'modules.csv').open('w', newline='', encoding='utf-8-sig') as f:
        writer = csv.writer(f)
        writer.writerow(
            [
                'Path',
                'Role',
                'Architecture',
                'SHA256',
                'Bytes',
                'UnwindRanges',
                'NamedExports',
                'ImportLibraries',
                'PriorAnalysisRuns',
            ]
        )
        for r in modules:
            writer.writerow(
                [
                    r['path'],
                    r['role'],
                    r['architecture'],
                    r['sha256'],
                    r['bytes'],
                    r['unwindRanges'],
                    r['namedExports'],
                    len(r['imports']),
                    len(r['priorAnalysis']),
                ]
            )
    text = [
        '# TF|2 native module catalog',
        '',
        f"{len(modules)} modules, {len(identities)} unique binaries; {scanned} files scanned.",
        '',
        '| Module | Role | CPU | Unwind ranges | Named exports | Prior runs |',
        '|---|---|---|---:|---:|---:|',
    ]
    text += [
        f"| {r['path']} | {r['role']} | {r['architecture']} | {r['unwindRanges']} | {r['namedExports']} | {len(r['priorAnalysis'])} |"
        for r in modules
    ]
    text += ['', '## Scope', ''] + ['- ' + v for v in report['limitations']]
    text += ['', '## Rejected/non-PE files', ''] + ['- ' + r['path'] + ': ' + r['reason'] for r in rejected]
    (out / 'REPORT.md').write_text('\n'.join(text) + '\n', encoding='utf-8')
    table = ''.join(
        '<tr>'
        + ''.join(
            '<td>' + html.escape(str(v)) + '</td>'
            for v in (r['path'], r['role'], r['architecture'], r['unwindRanges'], r['namedExports'], r['sha256'])
        )
        + '</tr>'
        for r in modules
    )
    (out / 'overview.html').write_text(
        '<!doctype html><meta charset="utf-8"><title>Native module catalog</title><style>body{background:#15171c;color:#ddd;font:15px system-ui;margin:24px}td,th{padding:8px;border-bottom:1px solid #444;text-align:left}table{border-collapse:collapse}input{padding:8px;width:50%}</style><h1>TF|2 native module catalog</h1><p>'
        + str(len(modules))
        + ' modules. Installation provenance remains unverified; see REPORT.md.</p><input placeholder="Filter modules" oninput="for(const r of document.querySelectorAll(\'tbody tr\'))r.hidden=!r.textContent.toLowerCase().includes(this.value.toLowerCase())"><table><thead><tr><th>Path</th><th>Role</th><th>CPU</th><th>Unwind ranges</th><th>Exports</th><th>SHA256</th></tr></thead><tbody>'
        + table
        + '</tbody></table>',
        encoding='utf-8',
    )
    return dict(
        passed=report['processingComplete'],
        moduleCount=len(modules),
        uniqueBinaryCount=len(identities),
        architectures=report['architectures'],
        roles=report['roles'],
        rejected=len(rejected),
        seconds=report['seconds'],
        report=str(out / 'catalog.json'),
        overview=str(out / 'overview.html'),
    )
