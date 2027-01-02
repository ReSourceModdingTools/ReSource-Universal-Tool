"""ReSource Native Analysis: reproducible, read-only PE64 investigation batches.

Targets remain data. Discovery, isolated disassembly, references, searchable
evidence, investigation queues and exact-byte comparisons share hash identities.
No inferred function, match or decompilation is proof of semantic equivalence.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


import rut_paths
from concurrent.futures import as_completed
from collections import Counter, defaultdict
from pathlib import Path
import argparse, bisect, hashlib, html, json, os, re, shutil, sqlite3, struct, sys, time, subprocess, functools, itertools

HOME = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting'))
from universal_resources import find_runner, program_jobs
from native_feature_audit import PEImage, isolated_decode, TRUSTED_CAPSTONE_SHA256

VERSION = 'resource-native-workbench-v1.0'
X86_MAX_INSTRUCTION = 15  # architectural byte limit of 1 x86-64 instruction
UNW_FLAG_CHAININFO = 4  # UNWIND_INFO flag: the entry is a chunk of the function named after its unwind codes
EXECUTABLE = 0x20000000  # IMAGE_SCN_MEM_EXECUTE


def _setting(key, default):
    # universal-settings.json (RUT_SETTINGS) keys, documented fallbacks:
    #   ghidraFunctionTimeoutSeconds: per-function decompile timeout (fallback 30)
    #   ghidraMaxFunctions: functions decompiled per run (fallback 0: every function)
    #   ghidraDeadlineSeconds: whole-run wall clock (fallback none)
    #   subprocessTimeoutSeconds: helper tool runs such as javac (fallback none)
    from universal_worker import settings

    return settings().get(key, default)


# ResourceBatchExport.java takes any timeout >= 1 s; maximum 0 decompiles every function.


def resource_budget(workers, threads, memory_mib=0, oversubscribe=False):
    """Admission estimates reserve host RAM; these are not an OS sandbox."""
    find_runner()
    from resource_model.concurrency import available_workers, available_memory

    cpus = available_workers()
    available = max(0, (available_memory() or 0) // 1024**2)
    ceiling = max(0, int(available * 0.75))
    budget = memory_mib or min(ceiling, max(8192, 2048 + 128 * cpus))
    if os.environ.get('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'):
        budget = min(budget, int(os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB']))
    if not 512 <= budget <= ceiling:
        raise ValueError(f'The memory limit must be from 512 to {ceiling} MiB (25% of the free memory stays unused)')
    cpu_limit = cpus * (2 if oversubscribe else 1)
    if not workers:
        workers = 1
    if not threads:
        threads = max(1, min(cpu_limit // workers, (budget // workers - 2048) // 128))
    if not 1 <= workers <= cpu_limit or not 1 <= threads <= cpu_limit:
        raise ValueError('More workers or threads were asked for than this computer has')
    estimated = workers * (256 + 128 * threads)
    if workers * threads > cpu_limit:
        raise ValueError(
            f'All workers together may use {cpu_limit} threads. Lower the workers or threads, or add --allow-oversubscription'
        )
    if estimated > budget:
        raise ValueError(
            f'The workers need about {estimated} MiB of memory and the limit is {budget} MiB. Lower the workers or threads, or raise --memory-budget-mib'
        )
    return dict(
        logicalCPUs=cpus,
        workers=workers,
        threadsPerWorker=threads,
        aggregateThreads=workers * threads,
        memoryBudgetMiB=budget,
        estimatedWorkerMiB=estimated,
        oversubscription=oversubscribe,
        guardScope='Conservative admission; Windows job-memory limits cover native worker trees. Not a security sandbox or crash-free guarantee',
    )


@functools.lru_cache(maxsize=4096)
def _digest_unchanged(path, size, mtime, ctime, inode):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def digest(p):
    p = Path(p).resolve()
    s = p.stat()
    return _digest_unchanged(str(p), s.st_size, s.st_mtime_ns, s.st_ctime_ns, s.st_ino)


def write(p, value):
    p = Path(p)
    p.parent.mkdir(parents=True, exist_ok=True)
    temp = p.with_suffix(p.suffix + '.tmp')
    temp.write_text(json.dumps(value, ensure_ascii=True, indent=2), encoding='utf-8')
    rut_scratch.replace(temp, p, patience=5)


class Image:
    """Strict file-backed PE64 tables, never OS loader mappings."""

    def __init__(self, file):
        self.path = Path(file).resolve(strict=True)
        self.sha = digest(self.path)
        self.pe = PEImage(self.path, self.sha)
        self.data = self.path.read_bytes()
        at = struct.unpack_from('<I', self.data, 60)[0] + 24
        self.entry = self.u32(at + 16)
        self.directories = []
        optional = struct.unpack_from('<H', self.data, at - 4)[0]
        count = self.u32(at + 108)
        if count > 16 or 112 + count * 8 > optional:
            raise ValueError('The .exe or .dll is damaged: a table has an impossible size')
        for i in range(count):
            self.directories.append(struct.unpack_from('<II', self.data, at + 112 + i * 8))
        self.directories += [(0, 0)] * (16 - len(self.directories))

    def u32(self, at):
        if at < 0 or at + 4 > len(self.data):
            raise ValueError('The .exe or .dll is cut off or damaged')
        return struct.unpack_from('<I', self.data, at)[0]

    def offset(self, rva, size=1):
        found = [
            raw + rva - base
            for base, n, raw, flags in self.pe.sections
            if base <= rva and 0 <= size <= n - (rva - base)
        ]
        if len(found) != 1:
            raise ValueError('The address is not stored in the .exe or .dll')
        return found[0]

    def cstring(self, rva):
        at = self.offset(rva)
        end = self.data.find(b'\0', at)
        if end < 0:
            raise ValueError('The .exe or .dll is damaged: a name is too long')
        self.offset(rva, end - at + 1)
        return self.data[at:end].decode('utf-8', 'replace')

    @functools.cached_property
    def unwind(self):
        """Exception-directory entries as sorted (begin, end, unwind, root) tuples.

        A chained entry (UNW_FLAG_CHAININFO) is a separately placed chunk of another function: its
        UNWIND_INFO ends with the parent's RUNTIME_FUNCTION. root is the begin RVA of the primary
        entry reached through those parents, so root == begin only for a real function start.
        """
        rva, size = self.directories[3]
        if not size:
            return []
        if size % 12:
            raise ValueError('The .exe or .dll is damaged: the exception table has an impossible size')
        at = self.offset(rva, size)
        rows = []
        for begin, end, unwind in struct.iter_unpack('<III', self.data[at : at + size]):
            if begin == end == 0:
                continue
            root, info, seen = begin, unwind, set()
            while info not in seen:
                seen.add(info)
                try:
                    head = self.offset(info, 4)
                    if not self.data[head] >> 3 & UNW_FLAG_CHAININFO:
                        break
                    codes = 2 * (self.data[head + 2] + 1 & ~1)  # unwind codes are padded to an even count
                    root, _, info = struct.unpack_from('<III', self.data, self.offset(info, 16 + codes) + 4 + codes)
                except ValueError:
                    break  # unreadable unwind data: the entry stays its own root
            rows.append((begin, end, unwind, root))
        rows.sort()
        return rows

    def unwind_entry(self, rva):
        """(begin, end, unwind, root) of the exception-directory entry holding rva, or None."""
        rows = self.unwind
        i = bisect.bisect_right(rows, (rva, float('inf'))) - 1
        return rows[i] if i >= 0 and rows[i][0] <= rva < rows[i][1] else None

    def mapped(self, raw):
        """RVA of a file offset, or None outside every file-backed section."""
        found = [base + raw - at for base, n, at, _ in self.pe.sections if at <= raw < at + n]
        return found[0] if len(found) == 1 else None

    @functools.cached_property
    def section_table(self):
        """[(rva, mapped bytes, name)] from the PE section headers, including zero-initialized sections."""
        pe_at = self.u32(60)
        count = struct.unpack_from('<H', self.data, pe_at + 6)[0]
        table = pe_at + 24 + struct.unpack_from('<H', self.data, pe_at + 20)[0]
        rows = []
        for at in range(table, min(table + count * 40, len(self.data) - 39), 40):
            virtual, base, raw = struct.unpack_from('<III', self.data, at + 8)
            rows.append((base, max(virtual, raw), self.data[at : at + 8].rstrip(b'\0').decode('latin-1')))
        return rows

    def section(self, rva):
        """Name of the section that maps rva, or None."""
        return next((name for base, size, name in self.section_table if base <= rva < base + size), None)

    def strings(self):
        rows = []
        for encoding, pattern in [
            ('ascii', rb'(?<![\x09\x0a\x0d\x20-\x7e])[\x09\x0a\x0d\x20-\x7e]{5,}+\x00'),
            ('utf-16le', rb'(?<![\x20-\x7e]\x00)(?:[\x20-\x7e]\x00){5,}+\x00\x00'),
        ]:
            for match in re.finditer(pattern, self.data):
                rva = self.mapped(match.start())
                if rva is None:
                    continue
                rows.append(
                    dict(
                        rva=rva,
                        encoding=encoding,
                        value=match.group()[: -1 if encoding == 'ascii' else -2].decode(encoding),
                    )
                )
        return rows

    def find_strings(self, text, exact=False):
        """NUL-terminated printable strings that contain text (case-insensitive), without a full string inventory."""
        rows = {}
        folded = self.data.lower()
        data = self.data
        for encoding, unit in (('ascii', 1), ('utf-16le', 2)):
            try:
                needle = text.lower().encode(encoding)
            except UnicodeEncodeError:
                continue

            def printable(at):
                return (0x20 <= data[at] <= 0x7E or data[at] in (9, 10, 13)) and not any(data[at + 1 : at + unit])

            at = folded.find(needle) if needle else -1
            while at >= 0:
                start = at
                while start >= unit and printable(start - unit):
                    start -= unit
                end = at + len(needle)
                while end + unit <= len(data) and printable(end):
                    end += unit
                rva = self.mapped(start)
                value = data[start:end].decode(encoding, 'replace')
                # Same rule as strings(): a printable run counts only when a NUL ends it.
                if rva is not None and not any(data[end : end + unit]) and end + unit <= len(data):
                    if not exact or value.lower() == text.lower():
                        rows[rva, encoding] = dict(rva=rva, encoding=encoding, value=value)
                at = folded.find(needle, max(end, at + 1))
        return [rows[key] for key in sorted(rows)]

    def string_at(self, rva):
        """Printable NUL-terminated ASCII text starting at rva, or None."""
        try:
            at = self.offset(rva)
        except ValueError:
            return None
        end = self.data.find(b'\0', at)
        text = self.data[at:end] if end > at else b''
        # Same rule as strings(): 5 or more printable characters ended by a NUL.
        printable = len(text) >= 5 and all(0x20 <= c <= 0x7E or c in (9, 10, 13) for c in text)
        return text.decode('ascii') if printable else None

    def static_refs(self, low, high=None):
        """File-backed encodings of the target RVAs in [low, high); nothing is decoded or executed.

        rel32: a displacement field at rva with rva + 4 + tail + displacement inside the range, tail
        being 0, 1, 2 or 4 bytes of trailing immediate. Kept only where the preceding bytes form a
        direct call/jump opcode or a RIP-relative ModRM byte; instruction boundaries (and, for a
        range, which tail applies) are the caller's to confirm. abs64: the 64-bit address stored
        anywhere (vtables, registration tables, callbacks, movabs). rva32: the image-relative value
        at a 4-byte aligned place outside code (jump tables, RTTI, exception data).
        """
        high = low + 1 if high is None else high
        rows = []
        exception = self.directories[3]
        for base, size, raw, flags in self.pe.sections:
            if flags & EXECUTABLE:
                # Inside one 64 KiB window the upper half of a matching displacement takes few
                # values, so each window is searched for those 2-byte patterns only.
                for start in range(0, size, 0x10000):
                    stop = min(size, start + 0x10000)
                    first = low - (base + stop - 1) - 8
                    last = high - 1 - (base + start) - 4
                    limit = min(raw + stop + 3, raw + size)
                    for upper in range(max(first >> 16, -0x8000), min(last >> 16, 0x7FFF) + 1):
                        pattern = struct.pack('<h', upper)
                        found = self.data.find(pattern, raw + start + 2, limit)
                        while found >= 0:
                            at = found - 2 - raw
                            end = base + at + 4 + struct.unpack_from('<i', self.data, raw + at)[0]
                            tail = next((n for n in (0, 1, 2, 4) if low <= end + n < high), None)
                            lead = self.data[max(raw, raw + at - 2) : raw + at]
                            form = (
                                None
                                if tail is None or not lead
                                else 'rip-relative'
                                if lead[-1] & 0xC7 == 0x05
                                else {0xE8: 'call', 0xE9: 'jump'}.get(lead[-1])
                                if tail == 0 and lead[-1] in (0xE8, 0xE9)
                                else 'conditional jump'
                                if tail == 0 and len(lead) == 2 and lead[0] == 0x0F and lead[1] & 0xF0 == 0x80
                                else None
                            )
                            if form and start <= at < stop:
                                rows.append(
                                    dict(form='rel32', encoding=form, rva=base + at, tail=tail, targetRva=end + tail)
                                )
                            found = self.data.find(pattern, found + 1, limit)
            for form, width, origin, step in (('abs64', 8, self.pe.image_base, 1), ('rva32', 4, 0, 4)):
                if form == 'rva32' and flags & EXECUTABLE:
                    continue
                # Every value of the range shares its upper bytes: search those, then compare the whole value.
                skip = min(((high - low - 1).bit_length() + 7) // 8, width - 1)
                for prefix in range(origin + low >> 8 * skip, (origin + high - 1 >> 8 * skip) + 1):
                    pattern = (prefix << 8 * skip).to_bytes(width, 'little')[skip:]
                    found = self.data.find(pattern, raw + skip, raw + size)
                    while found >= 0:
                        at = found - skip - raw
                        value = int.from_bytes(self.data[raw + at : raw + at + width], 'little') - origin
                        if low <= value < high and at % step == 0:
                            row = dict(form=form, rva=base + at, targetRva=value, executable=bool(flags & EXECUTABLE))
                            if exception[0] <= base + at < exception[0] + exception[1]:
                                row['table'] = 'exception directory'
                            rows.append(row)
                        found = self.data.find(pattern, found + 1, raw + size)
        return rows

    def thunk(self, rva):
        """Target of a 1-instruction jump at rva (jmp rel32, jmp rel8, jmp [rip+slot]), or None."""
        try:
            at = self.offset(rva, 2)
        except ValueError:
            return None
        code = self.data[at : at + 8]
        if code[0] == 0x48 and code[1:3] == b'\xff\x25':  # REX.W jmp qword [rip+disp32]
            code, rva = code[1:], rva + 1
        if code[0] == 0xE9 and len(code) >= 5:
            return dict(form='jmp rel32', targetRva=rva + 5 + struct.unpack_from('<i', code, 1)[0])
        if code[0] == 0xEB:
            return dict(form='jmp rel8', targetRva=rva + 2 + struct.unpack_from('<b', code, 1)[0])
        if code[:2] == b'\xff\x25' and len(code) >= 6:
            slot = rva + 6 + struct.unpack_from('<i', code, 2)[0]
            row = dict(form='jmp [rip+slot]', slotRva=slot)
            try:
                value = struct.unpack_from('<Q', self.data, self.offset(slot, 8))[0]
            except ValueError:
                return row
            # A bound image stores the target address; an unbound import slot stores its hint/name RVA.
            if self.pe.image_base <= value < self.pe.image_base + (1 << 32):
                row['targetRva'] = value - self.pe.image_base
            return row
        return None

    def inventory(self):
        functions = []
        exports = []
        imports = []
        issues = []
        for begin, end, unwind, root in self.unwind:
            if not begin < end:
                raise ValueError('The .exe or .dll is damaged: a function ends outside its code')
            raw = self.offset(begin, end - begin)
            if not any(
                flags & EXECUTABLE and base <= begin and end <= base + n for base, n, _, flags in self.pe.sections
            ):
                raise ValueError('The .exe or .dll is damaged: a function lies outside the code')
            row = dict(
                rva=begin,
                bytes=end - begin,
                offset=raw,
                unwind=unwind,
                evidence='PE exception directory; primary unwind entry',
                name=f'sub_{begin:x}',
            )
            if root != begin:
                # A chained entry is a chunk of the function at parent, not a function start.
                row.update(parent=root, evidence='PE exception directory; chained unwind chunk of the function at parent')
            functions.append(row)
        rva, size = self.directories[0]
        if size:
            at = self.offset(rva, 40)
            base, nfunc, nnames, addresses, names, ordinals = struct.unpack_from('<6I', self.data, at + 16)
            # Table extents are validated against the image by self.offset below.
            aa = self.offset(addresses, nfunc * 4) if nfunc else 0
            na = self.offset(names, nnames * 4) if nnames else 0
            oa = self.offset(ordinals, nnames * 2) if nnames else 0
            for i in range(nnames):
                ordinal = struct.unpack_from('<H', self.data, oa + 2 * i)[0]
                if ordinal >= nfunc:
                    raise ValueError('The .exe or .dll is damaged: an export has an impossible number')
                target = self.u32(aa + 4 * ordinal)
                exports.append(
                    dict(
                        name=self.cstring(self.u32(na + 4 * i)),
                        rva=target,
                        ordinal=base + ordinal,
                        forwarder=self.cstring(target) if rva <= target < rva + size else None,
                    )
                )
        rva, size = self.directories[1]
        if size:
            at = self.offset(rva, size)
            for delta in range(0, size - 19, 20):
                original, stamp, chain, name, iat = struct.unpack_from('<5I', self.data, at + delta)
                if not any((original, stamp, chain, name, iat)):
                    break
                dll = self.cstring(name)
                lookup = original or iat
                for i in itertools.count():
                    pos = self.offset(lookup + 8 * i, 8)
                    target = struct.unpack_from('<Q', self.data, pos)[0]
                    if not target:
                        break
                    symbol = f'ordinal_{target&65535}' if target >> 63 else self.cstring(target + 2)
                    imports.append(dict(library=dll, name=symbol, iatRva=iat + 8 * i))
                else:
                    raise ValueError('The .exe or .dll is damaged: the import table has no end')
        exported = {row['rva']: row['name'] for row in exports if not row['forwarder']}
        for row in functions:
            row['name'] = exported.get(row['rva'], row['name'])
            row['sha256'] = hashlib.sha256(self.data[row['offset'] : row['offset'] + row['bytes']]).hexdigest()
        functions.sort(key=lambda x: x['rva'])
        # Leaf functions absent from unwind metadata remain explicitly undiscovered.
        strings = self.strings()
        return dict(
            schema=VERSION,
            binary=str(self.path),
            sha256=self.sha,
            imageBase=self.pe.image_base,
            entryRva=self.entry,
            sections=[dict(rva=b, bytes=n, offset=a, flags=f) for b, n, a, f in self.pe.sections],
            functions=functions,
            exports=exports,
            imports=imports,
            strings=strings,
            issues=issues,
            limitations=[
                'Unwind ranges are not a complete function inventory. Leaf functions and indirect calls need deeper analysis.',
                'ASCII/UTF16 printable candidates are not proof that code uses those strings. Delay imports are not enumerated.',
            ],
        )


def wheel_default():
    roots = [Path(os.environ.get('RUT_TOOLS', (Path(__file__).resolve().parents[2] / 'app/tools'))), Path.home() / 'tools']
    # RUT ships the pinned decoder in its own tools folder; a Ghidra install also works.
    for root in [(Path(__file__).resolve().parents[2] / 'app/tools'), *roots]:
        for pattern in (
            'capstone-5.0.6-*.whl',
            'ghidra_*/Ghidra/Debug/Debugger-agent-dbgeng/pypkg/dist/capstone-5.0.6-*.whl',
        ):
            for p in root.glob(pattern):
                if digest(p) == TRUSTED_CAPSTONE_SHA256:
                    return p
    raise ValueError('Capstone was not found. Choose its wheel file with --capstone-wheel; RUT does not download it')


def analyze(
    inputs,
    out,
    *,
    workers=0,
    threads=1,
    cache=None,
    wheel=None,
    max_functions=None,
    refresh=False,
    memory_mib=0,
    oversubscribe=False,
):
    began = time.perf_counter()
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    if (max_functions is not None and max_functions < 1) or threads < 1:
        raise ValueError('The number of functions and the number of threads must be at least 1')
    find_runner()
    from resource_model.concurrency import available_workers

    cpus = available_workers()
    workers = workers or min(8, max(1, cpus // threads))
    admission = resource_budget(workers, threads, memory_mib, oversubscribe)
    cache = Path(cache or out.parent / 'native-cache').resolve()
    cache.mkdir(parents=True, exist_ok=True)
    wheel = Path(wheel or wheel_default()).resolve(strict=True)
    if digest(wheel) != TRUSTED_CAPSTONE_SHA256:
        raise ValueError('This Capstone wheel is not the version RUT was tested with')
    files = []
    for raw in inputs:
        p = Path(raw).resolve(strict=True)
        candidates = sorted(p.iterdir()) if p.is_dir() else [p]
        files.extend(x for x in candidates if x.is_file() and x.suffix.lower() in ('.exe', '.dll'))
    files = list(dict.fromkeys(files))
    parent_estimate = sum(p.stat().st_size for p in files) * 3
    if parent_estimate + admission['estimatedWorkerMiB'] * 1024**2 > admission['memoryBudgetMiB'] * 1024**2:
        raise ValueError(
            'These files and workers need more memory than the limit. Choose fewer files, lower the workers, or raise --memory-budget-mib'
        )
    if not 1 <= len(files) <= 256:
        raise ValueError('Choose from 1 to 256 .exe or .dll files')
    report = dict(
        schema=VERSION,
        workers=workers,
        threadsPerWorker=threads,
        resourceBudget=admission,
        binaries=[],
        failures=[],
        seconds=0,
    )
    jobs = []
    inventories = {}
    for file in files:
        try:
            image = Image(file)
            key = image.sha
            if key in inventories:
                continue
            inv = image.inventory()
            inventories[key] = (image, inv)
            directory = out / key
            directory.mkdir(exist_ok=True)
            rows = inv['functions'][:max_functions]
            inv['selectedFunctions'] = len(rows)
            inv['discoveryCapped'] = len(rows) < len(inv['functions'])
            write(directory / 'inventory.json', inv)
            chunks = []
            current = []
            total = 0
            for row in rows:
                if current and (len(current) >= 256 or total + row['bytes'] > 1024 * 1024):
                    chunks.append(current)
                    current = []
                    total = 0
                current.append(row)
                total += row['bytes']
            if current:
                chunks.append(current)
            binary = dict(
                binary=str(file),
                sha256=key,
                discovered=len(inv['functions']),
                selected=len(rows),
                batches=len(chunks),
                cachedBatches=0,
                decodedRanges=0,
                incompleteRanges=0,
                status='pending',
            )
            report['binaries'].append(binary)
            for i, chunk in enumerate(chunks):
                jobs.append((image, chunk, directory, i, binary))
        except (OSError, ValueError, struct.error) as error:
            report['failures'].append(dict(binary=str(file), error=str(error)))

    def execute(item):
        image, chunk, directory, index, binary = item
        identity = hashlib.sha256(
            json.dumps([VERSION, image.sha, TRUSTED_CAPSTONE_SHA256, [(r['rva'], r['bytes']) for r in chunk]]).encode()
        ).hexdigest()
        cached = cache / identity
        dest = directory / f'batch-{index:05d}'
        valid = False
        if not refresh and (cached / 'receipt.json').is_file():
            try:
                receipt = json.loads((cached / 'receipt.json').read_text())
                valid = (
                    not cached.is_symlink()
                    and receipt['identity'] == identity
                    and all(
                        not (cached / name).is_symlink()
                        and re.fullmatch('[a-zA-Z0-9_-]+[.]asm', name)
                        and digest(cached / name) == sha
                        for name, sha in receipt['files'].items()
                    )
                )
            except (OSError, ValueError, KeyError):
                valid = False
        if valid:
            dest.mkdir()
            for name in receipt['files']:
                shutil.copyfile(cached / name, dest / name)
            return binary, receipt['ranges'], True, index
        dest.mkdir()
        payload = [
            (
                image.sha[:16],
                f'rva_{r["rva"]:x}',
                image.pe.image_base + r['rva'],
                image.pe.read(r['rva'], r['bytes']),
                image.sha,
            )
            for r in chunk
        ]
        ranges = isolated_decode(payload, dest, wheel, threads, memory_mib=admission["memoryBudgetMiB"] // workers)
        receipt = dict(
            identity=identity, ranges=ranges, files={r['assembly']: digest(dest / r['assembly']) for r in ranges}
        )
        # Exclusive publication: another run may already have populated this key.
        import rut_scratch

        with rut_scratch.TemporaryDirectory(prefix='publish-', dir=cache) as temporary:
            temp = Path(temporary) / 'entry'
            temp.mkdir()
            for name in receipt['files']:
                shutil.copyfile(dest / name, temp / name)
            write(temp / 'receipt.json', receipt)
            if cached.exists() and (refresh or not valid):
                if cached.parent != cache or cached.is_symlink() or cached.is_junction():
                    raise ValueError('The saved result is a link or lies outside the cache folder, so it was not replaced')
                import uuid

                retired = cache / ('retired-' + uuid.uuid4().hex)
                try:
                    os.rename(cached, retired)
                except FileNotFoundError:
                    pass
                else:
                    shutil.rmtree(retired)
            try:
                os.rename(temp, cached)
            except FileExistsError:
                pass
        return binary, ranges, False, index

    with program_jobs('disassemble', workers) as pool:
        futures = {pool.submit(execute, job): job for job in jobs}
        for future in as_completed(futures):
            item = futures[future]
            try:
                binary, ranges, hit, index = future.result()
                binary['cachedBatches'] += hit
                binary['decodedRanges'] += sum(r['complete'] for r in ranges)
                binary['incompleteRanges'] += sum(not r['complete'] for r in ranges)
                write(item[2] / f'batch-{index:05d}' / 'ranges.json', ranges)
            except Exception as error:
                report['failures'].append(dict(binary=str(item[0].path), batch=item[3], error=str(error)))
            report['seconds'] = time.perf_counter() - began
            write(out / 'progress.json', report)
    db = sqlite3.connect(out / 'evidence.sqlite')
    db.executescript(
        'CREATE TABLE functions(binary TEXT,rva INTEGER,name TEXT,bytes INTEGER,sha256 TEXT); CREATE TABLE strings(binary TEXT,rva INTEGER,value TEXT); CREATE TABLE refs(binary TEXT,source INTEGER,target INTEGER,kind TEXT); CREATE INDEX refs_target ON refs(binary,target);'
    )
    for key, (image, inv) in inventories.items():
        if digest(image.path) != image.sha:
            report['failures'].append(dict(binary=str(image.path), error='Input changed during analysis'))
        directory = out / key
        calls = []
        string_addresses = {r['rva'] for r in inv['strings']}
        incoming = Counter()
        by_rva = {r['rva']: r for r in inv['functions']}
        for assembly in directory.glob('batch-*/*.asm'):
            match = re.search(r'rva_([0-9a-f]+)[.]asm$', assembly.name)
            if not match or int(match[1], 16) not in by_rva:
                continue
            shape = []
            for instruction in assembly.read_text().splitlines():
                decoded = re.match(r'[0-9a-f]+: [0-9a-f]+\s+(.*)', instruction)
                if decoded:
                    shape.append(re.sub(r'0x[0-9a-f]+|(?<![a-z0-9])\d+', '<constant>', decoded[1]))
            if shape:
                by_rva[int(match[1], 16)]['instructionShapeSha256'] = hashlib.sha256(
                    '\n'.join(shape).encode()
                ).hexdigest()

        for asm in directory.glob('batch-*/*.asm'):
            for line in asm.read_text().splitlines():
                match = re.match(r'([0-9a-f]+): ([0-9a-f]+)\s+(\S+)\s*(.*)', line)
                if not match:
                    continue
                at, raw, op, args = match.groups()
                source = int(at, 16) - inv['imageBase']
                target = None
                kind = None
                if op in ('call', 'jmp') and re.fullmatch('0x[0-9a-f]+', args):
                    target = int(args, 16) - inv['imageBase']
                    kind = op
                rip = re.search(r'\[rip ([+-]) (0x[0-9a-f]+)\]', args)
                if rip:
                    target = source + len(raw) // 2 + (1 if rip[1] == '+' else -1) * int(rip[2], 16)
                    kind = 'rip-relative'
                if target is not None and 0 <= target < 2**32:
                    calls.append((source, target, kind))
                    incoming[target] += 1
        db.executemany(
            'INSERT INTO functions VALUES(?,?,?,?,?)',
            [(key, r['rva'], r['name'], r['bytes'], r['sha256']) for r in inv['functions']],
        )
        db.executemany('INSERT INTO strings VALUES(?,?,?)', [(key, r['rva'], r['value']) for r in inv['strings']])
        db.executemany('INSERT INTO refs VALUES(?,?,?,?)', [(key, *r) for r in calls])
        queue = sorted(
            [
                dict(
                    rva=r['rva'],
                    name=r['name'],
                    bytes=r['bytes'],
                    incoming=incoming[r['rva']],
                    score=incoming[r['rva']] * 10 + min(r['bytes'] // 64, 50),
                    reason='Observed incoming references plus bounded size heuristic',
                    status='needs-review',
                )
                for r in inv['functions']
            ],
            key=lambda r: -r['score'],
        )
        write(directory / 'investigation-queue.json', queue)
        write(directory / 'inventory.json', inv)
    db.commit()
    db.close()
    for row in report['binaries']:
        row['status'] = 'partial' if row['incompleteRanges'] or row['decodedRanges'] < row['discovered'] else 'analyzed'
    report['passed'] = not report['failures']
    report['seconds'] = time.perf_counter() - began
    report['limitations'] = [
        'Static evidence only; no target execution, runtime proof, automatic semantic recovery or recompilable-source claim.',
        'Direct/RIP-relative references only; indirect calls remain unresolved. Unwind discovery excludes some leaf functions.',
    ]
    write(out / 'report.json', report)
    (out / 'report.html').write_text(
        '<!doctype html><meta charset="utf-8"><title>ReSource Native Analysis</title><style>body{background:#151722;color:#ddd;font:16px system-ui;margin:32px}pre{white-space:pre-wrap}</style><h1>ReSource Native Analysis</h1><p>Static evidence; semantic recovery remains unverified.</p><pre>'
        + html.escape(json.dumps(report, indent=2))
        + '</pre>',
        encoding='utf-8',
    )
    return report


def compare(left, right):
    a = json.loads(Path(left).read_text())
    b = json.loads(Path(right).read_text())
    index = defaultdict(list)
    for row in b['functions']:
        index[row['sha256']].append(row)
    matches = []
    for row in a['functions']:
        candidates = index.get(row['sha256'], [])
        if candidates:
            matches.append(
                dict(
                    leftRva=row['rva'],
                    rightRvas=[x['rva'] for x in candidates],
                    confidence='exact-bytes' if len(candidates) == 1 else 'ambiguous-exact-bytes',
                )
            )
    shapes = defaultdict(list)
    for row in b['functions']:
        if row.get('instructionShapeSha256'):
            shapes[row['instructionShapeSha256']].append(row['rva'])
    candidates = [
        dict(
            leftRva=row['rva'],
            rightRvas=shapes[row['instructionShapeSha256']][:20],
            authority='heuristic instruction shape; constants ignored, not semantic equivalence',
        )
        for row in a['functions']
        if row.get('instructionShapeSha256') in shapes and row['sha256'] not in index
    ]
    return dict(
        schema=VERSION,
        leftSha256=a['sha256'],
        rightSha256=b['sha256'],
        matches=matches,
        candidateMatches=candidates,
        unmatchedLeft=len(a['functions']) - len(matches),
        limitation='Exact bytes only, relocation-sensitive; matching does not prove equivalent surrounding state or ABI.',
    )


def ghidra(file, out, home, **options):
    from universal_project import _locked
    from contextlib import ExitStack

    destination = Path(out).resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with ExitStack() as locks:
        locks.enter_context(_locked(destination.parent / (destination.name + '.analysis')))
        if options.get('reuse_analysis'):
            locks.enter_context(_locked(Path(options['reuse_analysis']).resolve() / 'resident-analysis'))
        return _ghidra_impl(file, out, home, **options)


def compiled_adapter(home, names, log, debug=False):
    """(java, classes folder) of native_analysis adapters compiled against this Ghidra; debug adds its Debugger."""
    home, log = Path(home), Path(log)
    sources = [(Path(__file__).resolve().parents[2] / 'formats/native_analysis') / x for x in names]
    java_home = os.environ.get('JAVA_HOME')
    java = Path(java_home) / 'bin/java.exe' if java_home and os.name == 'nt' else None
    if java is None or not java.is_file():
        java = Path(shutil.which('java') or '')
    if not java.is_file():
        raise ValueError('Java JDK 21 or newer was not found. Install it, or set JAVA_HOME to its folder')
    javac = java.resolve().parent / 'javac.exe' if os.name == 'nt' else java.resolve().parent / 'javac'
    if not javac.is_file():
        raise ValueError('This Java has no compiler (javac). Set JAVA_HOME to the folder of a JDK')
    # Share immutable compiled adapters across batches. The key covers adapter
    # sources, Ghidra and the selected JDK; never reuse an unrelated build.
    adapter_key = hashlib.sha256(
        json.dumps(
            dict(
                ghidra=digest(home / 'Ghidra/application.properties'),
                adapter=[digest(x) for x in sources],
                jdk=str(java.resolve()),
                javaBinary=digest(java),
                javacBinary=digest(javac),
            ),
            sort_keys=True,
        ).encode()
    ).hexdigest()
    shared_cache = Path(
        os.environ.get(
            'RESOURCE_NATIVE_ADAPTER_CACHE',
            str(
                Path(os.environ.get('LOCALAPP' + 'DATA', str(Path.home() / '.cache')))
                / 'ReSource/native-analysis/adapters'
            ),
        )
    )
    adapter_root = shared_cache / adapter_key
    classes = adapter_root / 'classes'
    compiler = adapter_root / 'compiler'
    jars = sorted((home / 'Ghidra/Framework').glob('*/lib/*.jar'))
    jars += sorted((home / 'Ghidra/Features/Base/lib').glob('*.jar'))
    jars += sorted((home / 'Ghidra/Features/Decompiler/lib').glob('*.jar'))
    if debug:
        jars += sorted((home / 'Ghidra/Debug').glob('*/lib/*.jar'))
    # javac ZipFS requests metadata rights on dependency paths at close. Stage
    # readable dependencies into this owned build directory, preserving originals.
    from universal_project import _locked

    adapter_root.mkdir(parents=True, exist_ok=True)
    with _locked(adapter_root / 'compile'):
        if not (adapter_root / 'READY').is_file():
            compiler.mkdir(exist_ok=True)
            classes.mkdir(exist_ok=True)
            staged = []
            for i, jar in enumerate(jars):
                dest = compiler / (str(i) + '-' + jar.name)
                if not dest.exists():
                    shutil.copyfile(jar, dest)
                staged.append(str(dest))
            compilation = subprocess.run(
                [str(javac), '-encoding', 'UTF-8', '-cp', os.pathsep.join(staged), '-d', str(classes), *map(str, sources)],
                capture_output=True,
                text=True,
                timeout=_setting('subprocessTimeoutSeconds', None),
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            log.write_text(compilation.stdout + compilation.stderr)
            if compilation.returncode:
                raise ValueError('The Ghidra scripts of RUT did not compile. See ' + str(log))
            (adapter_root / 'READY').write_text(adapter_key)
            # Only owned staging jars are disposable; compiled classes stay tiny.
            if compiler.parent == adapter_root and not compiler.is_symlink():
                shutil.rmtree(compiler)
        else:
            log.write_text('Reused compiled Native Analysis adapter ' + adapter_key)
    return java, classes


def _ghidra_impl(
    file,
    out,
    home,
    *,
    threads=0,
    timeout=None,
    maximum=None,
    deadline=None,
    memory_mib=0,
    oversubscribe=False,
    resume=False,
    cancel_file=None,
    reuse_analysis=None,
    select_functions=None,
    inventory_only=False,
    type_profile=None,
    session_queue=None,
    index_output=True,
    session_only=False,
):
    admission = resource_budget(1, threads, memory_mib, oversubscribe)
    threads = admission['threadsPerWorker']
    if admission['memoryBudgetMiB'] < 2048 + 128 * threads:
        raise ValueError(
            'Ghidra needs 2 GiB of memory plus 128 MiB for each thread. Raise --memory-budget-mib or lower --threads'
        )
    """Use a private headless database; never open/modify a user's GUI database."""
    timeout = _setting('ghidraFunctionTimeoutSeconds', 30) if timeout is None else timeout
    maximum = _setting('ghidraMaxFunctions', 0) if maximum is None else maximum
    deadline = _setting('ghidraDeadlineSeconds', None) if deadline is None else deadline
    if timeout < 1 or maximum < 0 or (deadline is not None and deadline < 1):
        raise ValueError('The time for each function and the time limit must be at least 1 second, and the number of functions cannot be negative')
    file = Path(file).resolve(strict=True)
    home = Path(home).resolve(strict=True)
    out = Path(out).resolve()
    launcher = home / 'support' / ('analyzeHeadless.bat' if os.name == 'nt' else 'analyzeHeadless')
    if not launcher.is_file():
        raise ValueError('support/analyzeHeadless was not found in the Ghidra folder')
    # Windows batch launchers must never receive command-shell metacharacters.
    for arg in (str(file), str(out), str(home), str(HOME)):
        if any(c in arg for c in '&|<>^%!"\r\n'):
            raise ValueError('Ghidra cannot be started with a path that contains & | < > ^ % ! or a quote. Rename or move the file or folder')
    database_source = ''
    selected = ''
    if reuse_analysis:
        previous = Path(reuse_analysis).resolve(strict=True)
        prior = json.loads((previous / 'identity.json').read_text())
        if prior['binarySha256'] != digest(file) or prior['ghidra'] != digest(home / 'Ghidra/application.properties'):
            raise ValueError('The saved analysis was made from another file or with another Ghidra version')
        database_source = str(previous / 'database')
    if select_functions:
        selection_file = Path(select_functions)
        selection = json.loads(selection_file.read_text())
        if (
            not isinstance(selection, list)
            or not selection
            or any(
                not isinstance(x, str) or not re.fullmatch('(?:(?:at|ref):)?[0-9a-fA-F]{1,16}', x) for x in selection
            )
        ):
            raise ValueError(
                'The function list must be a JSON list of hex addresses, each alone or with at: or ref: in front'
            )
        if sum(x.startswith('ref:') for x in selection) > 64:
            raise ValueError('At most 64 ref: addresses can be chosen at once')
        selected = ','.join(
            (x.split(':')[0] + ':' if ':' in x else '') + format(int(x.split(':')[-1], 16), 'x') for x in selection
        )
    if inventory_only:
        if select_functions:
            raise ValueError('A list of functions only cannot be combined with chosen functions')
        selected = "inventory"
    if session_only:
        if not session_queue or not reuse_analysis or select_functions or inventory_only:
            raise ValueError('A session without a new analysis needs a queue and a saved analysis, and no chosen functions')
        selected = 'session'
    before = digest(file)
    identity = dict(
        binarySha256=before,
        ghidra=digest(home / 'Ghidra/application.properties'),
        adapter=[
            digest((Path(__file__).resolve().parents[2] / 'formats/native_analysis') / x)
            for x in ('ResourceNativeLauncher.java', 'ResourceBatchExport.java', 'ResourceFunctionInventory.java')
        ],
    )
    if type_profile:
        identity['typeProfile'] = digest(type_profile)
    if resume:
        if json.loads((out / 'identity.json').read_text()) != identity:
            raise ValueError('The file, Ghidra or the settings changed since this analysis started. Choose a new folder')
    out.mkdir(parents=True, exist_ok=resume)
    write(out / 'identity.json', identity)
    if resume:
        (out / 'CANCEL').unlink(missing_ok=True)
    project = out / 'database'
    project.mkdir(exist_ok=True)
    settings = out / 'settings'
    settings.mkdir(exist_ok=True)
    temporary = out / 'tmp'
    temporary.mkdir(exist_ok=True)
    java, classes = compiled_adapter(
        home,
        ('ResourceNativeLauncher.java', 'ResourceBatchExport.java', 'ResourceFunctionInventory.java'),
        out / 'compiler.log',
    )
    # Invoke Ghidra's documented Java launcher directly. No batch shell, global
    # profile changes, JDK download, or access to the open GUI database is needed.
    vmargs = []
    for line in (home / 'support/launch.properties').read_text().splitlines():
        if line.startswith('VMARGS='):
            value = line.split('=', 1)[1]
            if value:
                vmargs.append(value)
    heap = max(2048, min(32768, admission['memoryBudgetMiB'] // 2, admission['memoryBudgetMiB'] - 128 * threads - 512))
    args = [
        str(java),
        *vmargs,
        f'-Xmx{heap}m',
        '-Djava.awt.headless=true',
        f'-Duser.home={settings}',
        f'-Djava.io.tmpdir={temporary}',
        f'-Dapplication.settingsdir={settings}',
        f'-Dcpu.core.limit={threads}',
        '-cp',
        os.pathsep.join(
            [
                str(home / 'Ghidra/Framework/Utility/lib/Utility.jar'),
                str(classes),
                *[str(p) for p in home.joinpath('Ghidra').rglob('*.jar')],
            ]
        ),
        'ghidra.Ghidra',
        'ResourceNativeLauncher',
        str(file),
        str(out),
        str(threads),
        str(timeout),
        str(maximum),
        database_source or '-',
        selected or '-',
    ]
    argument_file = out / 'java-arguments.txt'
    argument_file.write_text('\n'.join(json.dumps(a, ensure_ascii=False) for a in args[1:]), encoding='utf-8')
    args = [str(java), '@' + str(argument_file)]
    from universal_pipeline import WorkerLifetime

    began = time.perf_counter()
    environment = {
        k: v for k, v in os.environ.items() if k not in ('JAVA_TOOL_OPTIONS', 'JDK_JAVA_OPTIONS', '_JAVA_OPTIONS')
    }
    environment['APP' + 'DATA'] = str(settings)
    if type_profile:
        environment['RESOURCE_NATIVE_TYPE_PROFILE'] = str(Path(type_profile).resolve(strict=True))
    if session_queue:
        environment['RESOURCE_NATIVE_SESSION_QUEUE'] = str(Path(session_queue).resolve())
    with (out / 'launcher.log').open('wb') as log:
        child = subprocess.Popen(
            args,
            stdin=subprocess.DEVNULL,
            stdout=log,
            stderr=subprocess.STDOUT,
            env=environment,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            start_new_session=os.name != 'nt',
        )
        lifetime = WorkerLifetime(child, memory_mib=admission["memoryBudgetMiB"])
        try:
            while child.poll() is None:
                if (
                    (deadline is not None and time.perf_counter() - began > deadline)
                    or (out / 'CANCEL').exists()
                    or (cancel_file is not None and Path(cancel_file).exists())
                ):
                    raise TimeoutError('Ghidra was cancelled or ran out of time')
                exported = out / 'export/functions.jsonl'
                if exported.exists() and exported.stat().st_size > 2 * 1024**3:
                    raise ValueError('Stopped: the decompiled code is larger than 2 GiB')
                if shutil.disk_usage(out).free < 1024**3:
                    raise ValueError('Stopped: less than 1 GiB of disk space is free')
                time.sleep(0.25)
        finally:
            lifetime.close()
            child.wait()
    summary = out / 'export/summary.json'
    passed = child.returncode == 0 and summary.is_file() and digest(file) == before
    result = dict(
        schema=VERSION,
        binary=str(file),
        sha256=before,
        passed=passed,
        exitCode=child.returncode,
        seconds=time.perf_counter() - began,
        threads=threads,
        resourceBudget=admission,
        summary=json.loads(summary.read_text()) if summary.exists() else None,
    )
    result['decompilationComplete'] = bool(
        not inventory_only
        and result['summary']
        and result['summary']['failed'] == 0
        and not result['summary']['capped']
        and not result['summary'].get('selectedMissing')
    )
    if result['summary'] and result['summary'].get('selectedMissing'):
        result['passed'] = False
    if passed and index_output:
        base = result['summary'].get('imageBase')
        result['database'] = str(
            index_decompilation(out, before, int(base, 16) if base else PEImage(file, before).image_base)
        )
    write(out / 'report.json', result)
    # Both paths were created fresh under this exact run root and contain only
    # our compiled adapter/dependency copies. Retain the Ghidra database/export.
    # Shared classes are retained by the keyed adapter cache, not deleted here.
    return result


def index_decompilation(out, binary_sha, image_base):
    """Index retained pseudocode and references; SQL inputs are always parameters."""
    out = Path(out)
    database = out / 'evidence.sqlite'
    db = sqlite3.connect(database)
    try:
        db.executescript(
            'DROP TABLE IF EXISTS pseudocode; DROP TABLE IF EXISTS refs; CREATE TABLE pseudocode(binary TEXT,rva INTEGER,name TEXT,status TEXT,code TEXT,error TEXT); CREATE TABLE refs(binary TEXT,source INTEGER,target INTEGER,kind TEXT); CREATE INDEX refs_target ON refs(binary,target);'
        )
        with (out / 'export/functions.jsonl').open(encoding='utf-8') as stream:
            count = 0
            while line := stream.readline():
                count += 1
                row = json.loads(line)
                rva = int(row['address'], 16) - image_base
                if not 0 <= rva < 2**32:
                    raise ValueError('Ghidra returned an address outside the file')
                db.execute(
                    'INSERT INTO pseudocode VALUES(?,?,?,?,?,?)',
                    (binary_sha, rva, row['name'], row['status'], row.get('pseudocode', ''), row.get('error', '')),
                )
                for ref in row.get('references', []):
                    try:
                        source = int(ref['from'], 16) - image_base
                        target = int(ref['to'], 16) - image_base
                    except ValueError:
                        continue
                    if 0 <= source < 2**32 and 0 <= target < 2**32:
                        db.execute('INSERT INTO refs VALUES(?,?,?,?)', (binary_sha, source, target, ref['type']))
        db.commit()
    finally:
        db.close()
    return database


def rtti(file, classes=None, vtable_slots=64):
    image = Image(file)
    discovered = sorted(
        set(m.group(1).decode('ascii') for m in re.finditer(rb'[.]\?AV([A-Za-z0-9_@$?]{1,250})@@\x00', image.data))
    )
    selected = list(dict.fromkeys(classes or discovered))
    from native_rtti import inventory

    result = inventory(file, image.sha, selected, vtable_slots=vtable_slots)
    result.update(
        discoveredClasses=len(discovered),
        selectedClasses=len(selected),
        capped=False,
        vtableSlots=vtable_slots,
        limitations=[
            'MSVC x64 primary class RTTI only; stripped RTTI and non-primary/truncated vtables require deeper analysis.'
        ],
    )
    return result


def merge_retry(base, retry, out):
    """Merge successful retry evidence without discarding earlier failure records."""
    base = Path(base).resolve()
    retry = Path(retry).resolve()
    out = Path(out).resolve()
    original = json.loads((base / 'export/summary.json').read_text(encoding='utf-8'))
    attempt = json.loads((retry / 'export/summary.json').read_text(encoding='utf-8'))
    if original['executableSha256'] != attempt['executableSha256']:
        raise ValueError('The 2 analyses are of different files')
    replacements = {}
    with (retry / 'export/functions.jsonl').open(encoding='utf-8') as stream:
        while line := stream.readline(32 * 1024**2 + 1):
            if len(line) > 32 * 1024**2:
                raise ValueError('A function in the new analysis is larger than 32 MiB')
            row = json.loads(line)
            replacements[row['address']] = row
    out.mkdir(parents=True, exist_ok=False)
    (out / 'export').mkdir()
    passed = failed = recovered = 0
    seen = set()
    with (base / 'export/functions.jsonl').open(encoding='utf-8') as source, (out / 'export/functions.jsonl').open(
        'w', encoding='utf-8'
    ) as destination:
        while line := source.readline(32 * 1024**2 + 1):
            if len(line) > 32 * 1024**2:
                raise ValueError('A function in the first analysis is larger than 32 MiB')
            row = json.loads(line)
            new = replacements.get(row['address'])
            seen.add(row['address'])
            if new is not None:
                row['retryOutcome'] = {'status': new['status'], 'error': new.get('error', '')}
                if row['status'] != 'decompiled' and new['status'] == 'decompiled':
                    new['priorFailure'] = row.get('error', '')
                    row = new
                    recovered += 1
            passed += row['status'] == 'decompiled'
            failed += row['status'] != 'decompiled'
            destination.write(json.dumps(row) + '\n')
    if set(replacements) - seen:
        raise ValueError('The new analysis has functions that the first one does not have, so they were not merged')
    summary = {
        **original,
        'decompiled': passed,
        'failed': failed,
        'recoveredByRetry': recovered,
        'baseline': str(base),
        'retry': str(retry),
        'scope': 'Merged pseudocode evidence; no semantic equivalence assertion',
    }
    write(out / 'export/summary.json', summary)
    return summary


def focus(
    file,
    text,
    out,
    wheel=None,
    threads=4,
    *,
    address_anchors=None,
    expected=None,
    all_rip=False,
    exact=False,
    names=None
):
    """Turn a string or address anchor into verified instruction references and code.

    Every rel32 encoding of the anchor (RIP-relative operands of any instruction, direct calls and
    jumps) is admitted only when the isolated decoder recovers an instruction ending with that
    field. A chained unwind chunk is reported under the function that owns it. Stored pointers and
    image-relative values (tables, registrations) are listed without decoding. all_rip is kept for
    older callers: every RIP-relative form is always covered. names lists names-table files.
    """
    if (address_anchors is None and not text) or threads < 1:
        raise ValueError('Give a text or an address to look for, and at least 1 thread')
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    image = Image(file)
    if expected is not None and image.sha != expected:
        raise ValueError('The file is not the expected one: its SHA-256 differs')
    base = image.pe.image_base
    if names:
        from native_evidence import load_names

        names = load_names(names, base, {row[3] for row in image.unwind})
    names = names or {}
    matches = [] if address_anchors is not None else image.find_strings(text, exact)
    if address_anchors is not None:
        if (
            not isinstance(address_anchors, (list, tuple))
            or not address_anchors
            or any(type(rva) is not int or rva < 0 for rva in address_anchors)
        ):
            raise ValueError('Give at least 1 address')
        # An anchor at or above the image base is a virtual address of this image.
        address_anchors = [rva - base if rva >= base else rva for rva in address_anchors]
        # A reference target may be zero-initialized data. Only the referring
        # instructions are read from disk; never synthesize/read BSS bytes.
        pe_at = image.u32(60)
        section_count = struct.unpack_from('<H', image.data, pe_at + 6)[0]
        optional_bytes = struct.unpack_from('<H', image.data, pe_at + 20)[0]
        table = pe_at + 24 + optional_bytes
        image_size = image.u32(pe_at + 24 + 56)
        if section_count > 96 or table + section_count * 40 > len(image.data):
            raise ValueError('The .exe or .dll is damaged: its section table is cut off')
        sections = [struct.unpack_from('<III', image.data, table + i * 40 + 8) for i in range(section_count)]
        for rva in address_anchors:
            if rva >= image_size or sum(base <= rva < base + max(virtual, raw) for virtual, base, raw in sections) != 1:
                raise ValueError('The address is outside the sections of the file')
    targets = sorted(set(address_anchors) if address_anchors is not None else {s['rva'] for s in matches})
    found = [ref for target in targets for ref in image.static_refs(target)]
    chunks = {}
    candidates = defaultdict(list)
    undecoded = []
    for ref in found:
        if ref['form'] != 'rel32':
            continue
        entry = image.unwind_entry(ref['rva'])
        if entry is None or ref['rva'] + 4 + ref['tail'] > entry[1]:
            # Code without an exception-directory entry (leaf functions, thunks) has no known extent to decode.
            undecoded.append(dict(fieldRva=ref['rva'], targetRva=ref['targetRva'], encoding=ref['encoding']))
            continue
        chunks[entry[0]] = entry
        candidates[entry[0]].append(ref)
    jobs = [
        (image.sha[:16], f'rva_{begin:x}', base + begin, image.pe.read(begin, end - begin), image.sha)
        for begin, end, _, _ in chunks.values()
    ]
    results = []
    for start in range(0, len(jobs), 16):
        batch = out / f'batch-{start//16:04d}'
        batch.mkdir()
        for row in isolated_decode(jobs[start : start + 16], batch, wheel or wheel_default(), threads):
            row['assembly'] = str((batch / row['assembly']).relative_to(out))
            results.append(row)
    verified = []
    line_pattern = re.compile(r'^([0-9a-fA-F]+):\s+([0-9a-fA-F]+)\s+(\S+)\s*(.*)$')
    for row in results:
        begin = int(row['address'], 16) - base
        root = chunks[begin][3]
        row['functionRva'] = root
        if root in names:
            row['functionName'] = names[root]
        ends = defaultdict(list)
        for ref in candidates[begin]:
            ends[ref['rva'] + 4 + ref['tail']].append(ref)
        for line in (out / row['assembly']).read_text().splitlines():
            match = line_pattern.match(line)
            if match is None:
                continue
            start = int(match.group(1), 16) - base
            operands = match.group(4).lower()
            for ref in ends.get(start + len(match.group(2)) // 2, ()):
                # The decoder prints a RIP-relative operand as [rip + d] and a branch as its absolute target.
                if start < ref['rva'] and ('rip' in operands or hex(base + ref['targetRva']) in operands):
                    item = dict(
                        instructionRva=start,
                        targetRva=ref['targetRva'],
                        functionRva=root,
                        instruction=(match.group(3) + ' ' + match.group(4)).strip(),
                    )
                    if begin != root:
                        item['chunkRva'] = begin
                    if root in names:
                        item['functionName'] = names[root]
                    verified.append(item)
    stored = [
        {key: ref[key] for key in ('form', 'rva', 'targetRva', 'table') if key in ref}
        for ref in found
        if ref['form'] != 'rel32'
    ]
    located = bool(verified or undecoded or any('table' not in ref for ref in stored))
    result = dict(
        schema=VERSION,
        binary=str(image.path),
        sha256=image.sha,
        strings=matches,
        references=verified,
        undecodedReferences=undecoded,
        storedReferences=stored,
        ranges=results,
        passed=digest(image.path) == image.sha and (located or bool(matches)),
        limitations=[
            'Decoded rel32 references (RIP-relative operands, direct calls and jumps) inside exception-directory ranges; rel32 candidates outside them are listed undecoded; stored 64-bit addresses and image-relative values are literal bytes. Register-relative and computed uses are not covered. No absence or semantic-equivalence claim.'
        ],
    )
    if not located:
        result['reason'] = (
            'No string matched the text'
            if address_anchors is None and not matches
            else 'No reference to the anchor was found in file-backed bytes'
        )
    write(out / 'focus.json', result)
    return result


def focus_immediate(file, value, out, expected, wheel=None, and_value=None):
    """Bounded exact literal candidates, decoded before semantic investigation."""
    if type(value) is not int or not 0 <= value <= 0xFFFFFFFF:
        raise ValueError('Give 1 number from 0 to 0xFFFFFFFF')
    image = Image(file)
    if image.sha != expected:
        raise ValueError('The file is not the expected one: its SHA-256 differs')
    inv = image.inventory()
    starts = [f['rva'] for f in inv['functions']]
    ranges = {}
    needle = struct.pack('<I', value)
    for section in inv['sections']:
        if not section['flags'] & 0x20000000:
            continue
        data = image.data[section['offset'] : section['offset'] + section['bytes']]
        for match in re.finditer(re.escape(needle), data):
            at = section['rva'] + match.start()
            i = bisect.bisect_right(starts, at) - 1
            if i < 0:
                continue
            f = inv['functions'][i]
            if at + 4 <= f['rva'] + f['bytes']:
                if and_value is not None and struct.pack('<I', and_value) not in image.pe.read(f['rva'], f['bytes']):
                    continue
                ranges[f['rva']] = f
            if len(ranges) > 64:
                raise ValueError('The number is used in more than 64 functions')
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    jobs = [
        (
            image.sha[:16],
            f'rva_{f["rva"]:x}',
            image.pe.image_base + f['rva'],
            image.pe.read(f['rva'], f['bytes']),
            image.sha,
        )
        for f in ranges.values()
    ]
    if sum(len(j[3]) for j in jobs) > 1024 * 1024:
        raise ValueError('The functions that use the number have more than 1 MiB of code')
    result = dict(
        schema=VERSION,
        binary=str(image.path),
        sha256=image.sha,
        u32_literal=value,
        ranges=list(isolated_decode(jobs, out, wheel or wheel_default(), 1)) if jobs else [],
        limitations=[
            'Exact encoded u32 byte candidates only; inspect decoded operand and caller before assigning meaning. No target execution.'
        ],
    )
    write(out / 'focus.json', result)
    return result


def disassemble_range(file, rva, size, out, expected, wheel=None, function=False):
    """Explicit static executable range, including small unwind-less getters.

    function=True derives the ranges: every exception-directory entry of the function that holds
    rva, so an address inside a function or inside one of its chained chunks lists the whole
    function, 1 assembly file per entry; for code without an entry, from rva to the first return
    or unconditional jump that is followed by padding or by the next entry. A range that ends inside an instruction still lists that instruction whole;
    only bytes the decoder cannot decode fail the run.
    """
    if type(rva) is not int or rva < 0 or (not function and (type(size) is not int or size < 1)):
        raise ValueError('Give at least 1 byte to disassemble, or the whole function')
    image = Image(file)
    if image.sha != expected:
        raise ValueError('The file is not the expected one: its SHA-256 differs')
    base = image.pe.image_base
    if rva >= base:
        rva -= base  # a virtual address of this image

    def section_end(start):
        found = [low + n for low, n, _, flags in image.pe.sections if flags & EXECUTABLE and low <= start < low + n]
        if len(found) != 1:
            raise ValueError('The range is not code that is stored in the file')
        return found[0]

    limit = section_end(rva)
    extent = 'requested bytes'
    leaf = False
    spans = [(rva, size)]
    if function:
        entry = image.unwind_entry(rva)
        if entry:
            # A function split into chained chunks is listed whole: every entry with the same parent, in address order.
            spans = [(low, high - low) for low, high, _, root in image.unwind if root == entry[3]]
            extent = (
                'exception directory entry'
                if len(spans) == 1
                else f'{len(spans)} exception directory entries of the function at {entry[3]:#x}'
            )
        else:
            following = bisect.bisect_right(image.unwind, (rva, float('inf')))
            stop = image.unwind[following][0] if following < len(image.unwind) else limit
            spans, leaf = [(rva, min(stop, limit) - rva)], True
            extent = 'no exception directory entry: first return or unconditional jump followed by padding or the next entry'
    if any(count < 1 or count > section_end(start) - start for start, count in spans):
        raise ValueError('The range is not code that is stored in the file')
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    # The instruction that straddles a range end is decoded whole from the bytes after the range.
    rows = list(
        isolated_decode(
            [
                (
                    image.sha[:16],
                    f'range_{start:x}',
                    base + start,
                    image.pe.read(start, count + min(X86_MAX_INSTRUCTION - 1, section_end(start) - start - count)),
                    image.sha,
                )
                for start, count in spans
            ],
            out,
            wheel or wheel_default(),
            1,
        )
    )
    sizes = dict(spans)
    for row in rows:
        start = int(row['address'], 16) - base
        count = sizes[start]
        path = out / row['assembly']
        lines = [line.split(None, 3) for line in path.read_text(encoding='utf-8').splitlines()]
        kept = 0
        reached = start
        for index, fields in enumerate(lines):
            at = int(fields[0].rstrip(':'), 16) - base
            if at >= start + count:
                break
            kept = index + 1
            reached = at + len(fields[1]) // 2
            padded = index + 1 == len(lines) or lines[index + 1][2] in ('int3', 'nop') or reached >= start + count
            if leaf and fields[2] in ('ret', 'retf', 'jmp') and padded:
                count = sizes[start] = reached - start
                break
        path.write_text(
            ''.join(line + '\n' for line in path.read_text(encoding='utf-8').splitlines()[:kept]), encoding='utf-8'
        )
        row.update(
            requestedBytes=count,
            decodedBytes=min(reached - start, count),
            complete=reached - start >= count,
            rangeSha256=hashlib.sha256(image.pe.read(start, count)).hexdigest(),
        )
        if reached - start > count:
            row['overhangBytes'] = reached - start - count  # the last listed instruction ends after the range
    spans = sorted(sizes.items())
    result = dict(
        schema=VERSION,
        binary=str(image.path),
        sha256=image.sha,
        rva=spans[0][0],
        bytes=sum(count for _, count in spans),
        extent=extent,
        range_sha256=hashlib.sha256(b''.join(image.pe.read(start, count) for start, count in spans)).hexdigest(),
        ranges=rows,
        passed=len(rows) == len(spans) and all(row.get('complete') for row in rows),
        limitations=[
            'Explicit static bytes only; semantics are not inferred. An extent without an exception-directory entry is an estimate. Target is never executed.'
        ],
    )
    write(out / 'report.json', result)
    return result


def read_static_data(file, rva, size, out, expected):
    """Hash-pinned bounded file-backed PE data, never process memory."""
    if type(rva) is not int or type(size) is not int or rva < 0 or size < 1:
        raise ValueError('Give at least 1 byte to read')
    image = Image(file)
    if image.sha != expected:
        raise ValueError('The file is not the expected one: its SHA-256 differs')
    if rva >= image.pe.image_base:
        rva -= image.pe.image_base  # a virtual address of this image
    at = image.offset(rva, size)
    data = image.data[at : at + size]
    result = dict(
        schema=VERSION,
        binary=str(image.path),
        sha256=image.sha,
        rva=rva,
        bytes=len(data),
        range_sha256=hashlib.sha256(data).hexdigest(),
        hex=data.hex(),
        u32=[value[0] for value in struct.iter_unpack('<I', data[: len(data) // 4 * 4])],
        u64=[hex(value[0]) for value in struct.iter_unpack('<Q', data[: len(data) // 8 * 8])],
        passed=True,
        limitations=[
            'Static file-backed bytes only; pointer types and field semantics are not inferred. No process access or target execution.'
        ],
    )
    if Path(out).exists():
        raise ValueError('The report file exists already. Choose a new name')
    write(out, result)
    return result


def pointer_refs(file, out, value, expected):
    """Find bounded literal64-bit pointers in uniquely file-backed PE sections."""
    if type(value) is not int or not 0 <= value < 1 << 64:
        raise ValueError('The pointer must be a number from 0 to 0xFFFFFFFFFFFFFFFF')
    image = Image(file)
    if image.sha != expected:
        raise ValueError('The file is not the expected one: its SHA-256 differs')
    target = value - image.pe.image_base
    image.offset(target)
    pattern = struct.pack('<Q', value)
    rows = []
    seen = set()
    for base, size, raw, flags in image.pe.sections:
        cursor = raw
        end = raw + size
        while True:
            found = image.data.find(pattern, cursor, end)
            if found < 0:
                break
            rva = base + found - raw
            if image.offset(rva, 8) != found:
                raise ValueError('A match lies in more than 1 section of the file')
            if rva not in seen:
                seen.add(rva)
                rows.append(
                    dict(rva=rva, address=hex(image.pe.image_base + rva), section_flags=flags, aligned8=(rva % 8 == 0))
                )
                if len(rows) > 256:
                    raise ValueError('The pointer was found more than 256 times')
            cursor = found + 1
    result = dict(
        schema=VERSION,
        binary=str(image.path),
        sha256=image.sha,
        pointer_value=hex(value),
        matches=rows,
        passed=True,
        limitations=[
            'Literal file bytes only; reference ownership and pointer semantics are not inferred. No process access or target execution.'
        ],
    )
    if Path(out).exists():
        raise ValueError('The report file exists already. Choose a new name')
    write(out, result)
    return result


BSP_PROFILE_SCHEMA = 'resource-bsp-format-profile-v1'


def bsp_lumps(file):
    """Lump directory of a BSP: every header entry next to the external lump file on disk.

    Container layout, lump names and record strides come from the BSP profiles in formats/profiles/formats;
    nothing past the header is decoded. Names and strides are applied only when a profile declares
    the file's version.
    """
    path = Path(file).resolve(strict=True)
    profiles = []
    for candidate in sorted((Path(__file__).resolve().parents[2] / 'formats/profiles/formats').glob('*.json')):
        try:
            profile = json.loads(candidate.read_text(encoding='utf-8'))
        except ValueError:
            continue
        if isinstance(profile, dict) and profile.get('schema') == BSP_PROFILE_SCHEMA:
            profiles.append((candidate.name, profile))
    data_bytes = path.stat().st_size
    with path.open('rb') as stream:
        head = stream.read(
            max(
                [p['header']['lump_table_offset'] + p['header']['lump_count'] * p['header']['lump_entry_size'] for _, p in profiles],
                default=0,
            )
        )
    same_magic = [(name, p) for name, p in profiles if head.startswith(p['magic'].encode('ascii'))]
    if not same_magic:
        raise ValueError(
            f'{path.name} is not a BSP that RUT knows: it starts with {head[:4]!r}. Known: {", ".join(name for name, _ in profiles) or "none found"}'
        )

    def version_of(profile):
        at = profile['header']['version_offset']
        return struct.unpack_from('<I', head, at)[0] if at + 4 <= len(head) else None

    declared = [
        (name, p)
        for name, p in same_magic
        if version_of(p) == p.get('version') or version_of(p) in p['header'].get('accepted_versions', ())
    ]
    declared.sort(key=lambda item: version_of(item[1]) != item[1].get('version'))
    # A version no profile declares is still listed when every profile of this magic has the same table layout.
    pool = declared[:1] or same_magic
    structure = ('version_offset', 'lump_table_offset', 'lump_entry_size', 'lump_entry_format', 'lump_count')
    if len({tuple(p['header'][key] for key in structure) for _, p in pool}) != 1:
        raise ValueError(f'{path.name}: BSP version {version_of(same_magic[0][1])} is not known')
    profile_name, profile = pool[0]
    header = profile['header']
    version = version_of(profile)
    entry = struct.Struct(header['lump_entry_format'])
    table = header['lump_table_offset']
    if entry.size != header['lump_entry_size'] or table + header['lump_count'] * entry.size > len(head):
        raise ValueError(f'{path.name} is cut off: it ends inside the lump table')
    named = {}

    def collect(prefix, node):
        for key, value in node.items():
            if isinstance(value, dict):
                if type(value.get('id')) is int:
                    named[value['id']] = (prefix + key, value)
                else:
                    collect(prefix + key + '.', value)

    if declared:
        collect('', profile.get('lumps', {}))
    # External lump files follow the suffix template of the profiles, e.g. ".{id:04x}.bsp_lump".
    external = defaultdict(list)
    for template in sorted({p['external_lump_suffix'] for _, p in profiles if p.get('external_lump_suffix')}):
        before, after = re.split(r'\{id[^}]*\}', template, maxsplit=1)
        pattern = re.compile(re.escape(path.name + before) + '([0-9a-f]+)' + re.escape(after), re.IGNORECASE)
        for item in path.parent.iterdir():
            match = pattern.fullmatch(item.name)
            if match and item.is_file() and item not in external[int(match.group(1), 16)]:
                external[int(match.group(1), 16)].append(item)
    fields = [
        names[0] if len(set(names)) == 1 else f'field{position}'
        for position, names in enumerate(zip(*(p['header']['lump_entry_fields'] for _, p in pool)))
    ]
    lumps = []
    issues = []
    empty = 0
    for index in range(header['lump_count']):
        values = dict(zip(fields, entry.unpack_from(head, table + index * entry.size)))
        files = external.pop(index, [])
        if not any(values.values()) and not files:
            empty += 1
            continue
        name, info = named.get(index, (None, {}))
        row = dict(id=index, name=name, **values)
        label = f'lump {index:#06x}' + (f' {name}' if name else '')
        length = values.get('length', 0)
        offset = values.get('offset', 0)
        if files:
            row['external'] = [dict(file=item.name, bytes=item.stat().st_size) for item in files]
            for item in row['external']:
                if item['bytes'] != length:
                    issues.append(f'{label}: {item["file"]} holds {item["bytes"]} bytes, the header length is {length}')
        if length and offset:
            row['insideFile'] = offset + length <= data_bytes
            if not row['insideFile']:
                issues.append(f'{label}: header range {offset}+{length} ends after the file ({data_bytes} bytes)')
        elif length and not files:
            issues.append(f'{label}: length {length} with offset 0 and no external file')
        stride = info.get('stride')
        if type(stride) is int and stride > 0:
            row.update(stride=stride, count=length // stride)
            if length % stride:
                row['remainder'] = length % stride
                issues.append(f'{label}: length {length} is not a multiple of the record stride {stride}')
        lumps.append(row)
    for index, files in sorted(external.items()):
        issues.append(f'{", ".join(item.name for item in files)}: lump id {index:#x} is outside the {header["lump_count"]}-entry table')
    return dict(
        schema='resource-bsp-lump-directory-v1',
        file=str(path),
        bytes=data_bytes,
        magic=profile['magic'],
        version=version,
        profile=profile_name if declared else None,
        profileNote=None if declared else f'version {version} is in no profile: layout of {profile_name}, no names or strides',
        headerWords=[hex(word) for word in struct.unpack_from(f'<{table // 4}I', head)],
        headerMeaning=header.get('meaning'),
        entryFields=fields,
        lumps=lumps,
        emptyLumps=empty,
        issues=issues,
    )


def bsp_lumps_text(report):
    fields = report['entryFields']
    columns = ['id', 'name', *fields, 'external bytes', 'stride', 'count']
    rows = [
        [
            f'{row["id"]:#06x}',
            row['name'] or '',
            *(str(row[field]) for field in fields),
            ' '.join(str(item['bytes']) for item in row.get('external', [])),
            str(row.get('stride', '')),
            str(row.get('count', '')),
        ]
        for row in report['lumps']
    ]
    widths = [max(len(line[i]) for line in [columns, *rows]) for i in range(len(columns))]
    lines = [
        f'{report["file"]}  {report["magic"]} version {report["version"]}  {report["bytes"]} bytes  '
        + (f'profile {report["profile"]}' if report['profile'] else report['profileNote'])
    ]
    lines += ['  '.join(cell.ljust(width) for cell, width in zip(line, widths)).rstrip() for line in [columns, *rows]]
    lines += [f'{report["emptyLumps"]} empty lumps not listed', *('issue: ' + issue for issue in report['issues'])]
    return '\n'.join(lines)


def lease_free(argv):
    """True for a command line that only reads its inputs and writes at most its explicit --out file.

    The worker runs these without a project context, resource lease or retention pass.
    """
    import native_evidence_cli

    # ghidra-live hands over to Ghidra's window at once and must not hold a lease while the game runs.
    return native_evidence_cli.read_only(argv) or list(argv)[:1] in (['bsp-lumps'], ['ghidra-live'])


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv and argv[0] in ('workbench', 'investigate'):
        import native_workbench

        return native_workbench.main(argv[1:])
    if argv and argv[0] == 'ghidra-live':
        import native_ghidra_live

        return native_ghidra_live.main(argv[1:])
    import native_evidence_cli

    if argv and argv[0] in native_evidence_cli.COMMANDS:
        return native_evidence_cli.main(argv)
    p = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog='Evidence database commands (same command line, --help on each): '
        + ', '.join(native_evidence_cli.COMMANDS)
        + '.\nThrough universal_worker.py native-analysis also: workbench, investigate, '
        'bsp-collision (--native-world-folder DIR --out FILE prints the world collision packet of an extracted map), '
        'ghidra-live (--session DIR attaches or starts a game in Ghidra\'s own Debugger), dxcap-capture, dxcap-open, dxcap-report, renderdoc-capture, renderdoc-report-script, nsight, nsight-report, '
        'perf-gpu, perf-gpu-capture.',
    )
    sub = p.add_subparsers(dest='action', required=True)
    a = sub.add_parser(
        'catalog', help='List the .exe and .dll files of a folder and what they depend on, without running them'
    )
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--workers', type=int, default=8)
    a.add_argument(
        '--analysis-root', action='append', default=[], help='Folder that holds earlier analyses'
    )
    a = sub.add_parser('perf-report', help='CPU use by program and module from a recorded trace (needs xperf)')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--capture-receipt')
    a.add_argument('--stack-min-hits', type=int, default=0)
    a.add_argument('--local-symbol-dir', action='append', default=[])
    a = sub.add_parser('perf-capture', help='Record CPU and GPU use with the Windows recorder')
    a.add_argument('--process', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--seconds', type=int, default=10)
    a.add_argument('--allow-recording', action='store_true')
    a.add_argument('--max-volume-mib', type=int, default=512)
    a.add_argument('--min-free-gib', type=int, default=4)
    a = sub.add_parser(
        'runtime-trace', help='Run or attach to a program and record its debugger events, with optional hardware breakpoints'
    )
    target = a.add_mutually_exclusive_group(required=True)
    target.add_argument('--input')
    target.add_argument('--pid', type=int)
    a.add_argument('--out', required=True)
    a.add_argument('--expected-sha256', required=True)
    a.add_argument('--argv-json', help='Arguments for the program, as a JSON list')
    a.add_argument('--seconds', type=int, default=10)
    a.add_argument('--max-events', type=int, default=10000)
    a.add_argument('--memory-budget-mib', type=int, default=1024)
    a.add_argument('--allow-execution', action='store_true')
    a.add_argument('--allow-probes', action='store_true')
    a.add_argument('--probes', help='JSON file with 1 to 4 hardware breakpoints: module, its SHA-256 and the RVA')
    a.add_argument(
        '--interactive', action='store_true', help='Allow pausing, stepping and reading registers and memory'
    )
    a = sub.add_parser('debug-control', help='Send 1 command to a running debugger session')
    a.add_argument('--session', required=True)
    a.add_argument('--action', required=True, choices=('pause', 'continue', 'step', 'registers', 'read-memory', 'stop'))
    a.add_argument('--address')
    a.add_argument('--size', type=int, default=0)
    a = sub.add_parser(
        'inspect-artifact', help='Inspect an .exe, .dll, ZIP, ELF or WASM file without running it'
    )
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--hash-members', action='store_true')
    a = sub.add_parser('correlate-runtime', help='Match the addresses of a trace to the functions Ghidra found')
    a.add_argument('--trace', required=True)
    a.add_argument('--database', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'live-snapshot', help='Read memory of a running 64-bit program'
    )
    a.add_argument('--pid', type=int, required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--expected-sha256', required=True)
    a.add_argument('--read', action='append', default=[], help='Address:size')
    a.add_argument(
        '--thread-tls',
        action='store_true',
        help='Also read the thread-local storage (TLS) pointers of each thread',
    )
    a.add_argument('--tls-slot', type=int, default=0)
    a.add_argument('--tls-offset', type=lambda x: int(x, 0), default=0)
    a = sub.add_parser('analyze')
    a.add_argument('--input', action='append', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--workers', type=int, default=0)
    a.add_argument('--threads-per-worker', type=int, default=1)
    a.add_argument('--cache')
    a.add_argument('--capstone-wheel')
    a.add_argument('--max-functions', type=int, default=None)
    a.add_argument('--refresh-cache', action='store_true')
    a.add_argument(
        '--memory-budget-mib', type=int, default=0, help='Memory limit in MiB. 0 chooses it, at most 75%% of the free memory'
    )
    a.add_argument(
        '--allow-oversubscription',
        action='store_true',
        help='Allow up to 2 threads for each CPU thread, within the memory limit',
    )
    a = sub.add_parser('compare')
    a.add_argument('--left', required=True)
    a.add_argument('--right', required=True)
    a.add_argument('--out', required=True)
    a = sub.add_parser(
        'bsp-lumps', help='Lump directory of a BSP with the external .bsp_lump file sizes next to the header sizes'
    )
    a.add_argument('--input', required=True)
    a.add_argument('--out', help='Also write the JSON report to this file')
    a.add_argument('--text', action='store_true', help='Print a table instead of JSON')
    a = sub.add_parser('ghidra')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--ghidra-home', required=True)
    a.add_argument('--threads', type=int, default=0, help='0 uses all CPU threads that fit in the free memory')
    a.add_argument('--function-timeout', type=int, default=None)
    a.add_argument('--max-functions', type=int, default=None)
    a.add_argument('--deadline', type=int, default=None)
    a.add_argument('--memory-budget-mib', type=int, default=0)
    a.add_argument('--allow-oversubscription', action='store_true')
    a.add_argument('--resume', action='store_true')
    a.add_argument('--reuse-analysis')
    a.add_argument('--select-functions')
    a.add_argument(
        '--inventory-only',
        action='store_true',
        help='Export function boundaries, strings and references without decompiling every function',
    )
    a.add_argument('--type-profile')
    a.add_argument('--session-queue')
    names_help = 'Names table (CSV with a header row, or JSON) joined on the function address; repeatable'
    a = sub.add_parser('rtti')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True, help='Report file, or an existing folder that receives rtti.json')
    a.add_argument('--class', dest='classes', action='append')
    a.add_argument('--vtable-slots', type=int, default=64)
    a = sub.add_parser('focus', help='Find the code that uses a text; --expected-sha256 is optional here')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--text', required=True)
    a.add_argument('--expected-sha256')
    a.add_argument('--capstone-wheel')
    a.add_argument('--threads', type=int, default=4)
    a.add_argument('--exact', action='store_true')
    a.add_argument('--names', action='append', help=names_help)
    a = sub.add_parser('focus-rva', help='Find the code and data that use an address (RVA or virtual address)')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--rva', type=lambda x: int(x, 0), action='append', required=True)
    a.add_argument('--expected-sha256', required=True)
    a.add_argument('--capstone-wheel')
    a.add_argument('--threads', type=int, default=4)
    a.add_argument('--all-rip-memory', action='store_true', help='Accepted for older callers; always on')
    a.add_argument('--names', action='append', help=names_help)
    a = sub.add_parser('disassemble')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--rva', required=True, type=lambda x: int(x, 0))
    extent = a.add_mutually_exclusive_group(required=True)
    extent.add_argument('--bytes', type=lambda x: int(x, 0), help='Byte count, decimal or 0x hex')
    extent.add_argument(
        '--function',
        action='store_true',
        help='The whole function that holds --rva: its exception directory entry, else up to the first return',
    )
    a.add_argument('--expected-sha256', required=True)
    a.add_argument('--capstone-wheel')
    a = sub.add_parser('read-data')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--rva', required=True, type=lambda x: int(x, 0))
    a.add_argument('--bytes', required=True, type=lambda x: int(x, 0), help='Byte count, decimal or 0x hex')
    a.add_argument('--expected-sha256', required=True)
    a = sub.add_parser('shader-container')
    a.add_argument('--input', required=True, action='append')
    a.add_argument('--out', help='New folder for shader-containers.json and 1 <sha256>.asm per program; optional with --list')
    a.add_argument('--max-programs', type=int, help='Disassemble at most N selected programs (default: all)')
    a.add_argument('--bytecode-bytes', type=int)
    a.add_argument('--resource-name')
    a.add_argument('--texture3d', action='store_true', help='Select only programs that bind a 3D texture')
    a.add_argument('--list', action='store_true', help='Program inventory with resource names only, no disassembly')
    a.add_argument('--float-value', type=float, action='append')
    a = sub.add_parser('focus-immediate')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--value', required=True, type=lambda x: int(x, 0))
    a.add_argument('--and-value', type=lambda x: int(x, 0))
    a.add_argument('--expected-sha256', required=True)
    a.add_argument('--capstone-wheel')
    a = sub.add_parser('pointer-refs')
    a.add_argument('--input', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--value', required=True, type=lambda x: int(x, 0))
    a.add_argument('--expected-sha256', required=True)
    a = sub.add_parser('merge-retry')
    a.add_argument('--base', required=True)
    a.add_argument('--retry', required=True)
    a.add_argument('--out', required=True)
    opt = p.parse_args(argv)
    if opt.action == 'catalog':
        import native_catalog

        result = native_catalog.catalog(opt.input, opt.out, opt.workers, opt.analysis_root)
    elif opt.action == 'perf-report':
        import native_perf_capture

        result = native_perf_capture.perf_report(
            opt.input, opt.out, opt.capture_receipt, opt.stack_min_hits, opt.local_symbol_dir
        )
    elif opt.action == 'perf-capture':
        import native_perf_capture

        result = native_perf_capture.capture(
            opt.process,
            opt.out,
            opt.seconds,
            opt.allow_recording,
            max_volume_mib=opt.max_volume_mib,
            min_free_gib=opt.min_free_gib,
        )
    elif opt.action == 'runtime-trace':
        import native_runtime

        arguments = []
        if opt.argv_json:
            path = Path(opt.argv_json)
            if path.stat().st_size > 65536:
                raise ValueError('The arguments are longer than 64 KiB')
            arguments = json.loads(path.read_text(encoding='utf-8-sig'))
            if not isinstance(arguments, list):
                raise ValueError('The arguments must be a JSON list')
        result = native_runtime.trace(
            out=opt.out,
            expected=opt.expected_sha256,
            input=opt.input,
            pid=opt.pid,
            argv=arguments,
            seconds=opt.seconds,
            max_events=opt.max_events,
            memory_mib=opt.memory_budget_mib,
            allow_execution=opt.allow_execution,
            probe_plan=opt.probes,
            allow_probes=opt.allow_probes,
            interactive=opt.interactive,
        )
    elif opt.action == 'debug-control':
        import native_runtime

        result = native_runtime.control(opt.session, opt.action, opt.address, opt.size)
    elif opt.action == 'inspect-artifact':
        import native_artifacts

        result = native_artifacts.inspect(opt.input, opt.out, opt.hash_members)
    elif opt.action == 'correlate-runtime':
        import native_runtime

        result = native_runtime.correlate_trace(opt.trace, opt.database, opt.out)
    elif opt.action == 'live-snapshot':
        import native_runtime

        reads = []
        for value in opt.read:
            address, size = value.split(':')
            reads.append((int(address, 0), int(size, 0)))
        result = native_runtime.snapshot(
            opt.pid,
            opt.out,
            opt.expected_sha256,
            reads,
            tls=opt.thread_tls,
            tls_slot=opt.tls_slot,
            tls_offset=opt.tls_offset,
        )
    elif opt.action == 'focus-immediate':
        result = focus_immediate(opt.input, opt.value, opt.out, opt.expected_sha256, opt.capstone_wheel, opt.and_value)
    elif opt.action == 'analyze':
        result = analyze(
            opt.input,
            opt.out,
            workers=opt.workers,
            threads=opt.threads_per_worker,
            cache=opt.cache,
            wheel=opt.capstone_wheel,
            max_functions=opt.max_functions,
            refresh=opt.refresh_cache,
            memory_mib=opt.memory_budget_mib,
            oversubscribe=opt.allow_oversubscription,
        )
    elif opt.action == 'compare':
        result = compare(opt.left, opt.right)
        write(opt.out, result)
    elif opt.action == 'ghidra':
        result = ghidra(
            opt.input,
            opt.out,
            opt.ghidra_home,
            threads=opt.threads,
            timeout=opt.function_timeout,
            maximum=opt.max_functions,
            deadline=opt.deadline,
            memory_mib=opt.memory_budget_mib,
            oversubscribe=opt.allow_oversubscription,
            resume=opt.resume,
            reuse_analysis=opt.reuse_analysis,
            select_functions=opt.select_functions,
            inventory_only=opt.inventory_only,
            type_profile=opt.type_profile,
            session_queue=opt.session_queue,
        )
    elif opt.action == 'rtti':
        report = rtti(opt.input, opt.classes, opt.vtable_slots)
        # Like the other static commands, --out may name a folder; the report then goes inside it.
        target = Path(opt.out) / 'rtti.json' if Path(opt.out).is_dir() else Path(opt.out)
        write(target, report)
        result = {key: value for key, value in report.items() if key != 'classes'}
        result.update(
            report=str(target.resolve()),
            classesWithVtables=sum(1 for row in report['classes'] if row['vtables']),
            vtables=sum(len(row['vtables']) for row in report['classes']),
        )
    elif opt.action == 'focus':
        result = focus(
            opt.input,
            opt.text,
            opt.out,
            opt.capstone_wheel,
            opt.threads,
            expected=opt.expected_sha256,
            exact=opt.exact,
            names=opt.names,
        )
    elif opt.action == 'disassemble':
        result = disassemble_range(
            opt.input, opt.rva, opt.bytes, opt.out, opt.expected_sha256, opt.capstone_wheel, opt.function
        )
    elif opt.action == 'read-data':
        result = read_static_data(opt.input, opt.rva, opt.bytes, opt.out, opt.expected_sha256)
    elif opt.action == 'shader-container':
        import native_shader_container

        result = native_shader_container.inspect(
            opt.input,
            opt.out,
            opt.max_programs,
            opt.bytecode_bytes,
            opt.resource_name,
            opt.float_value,
            texture3d=opt.texture3d,
            list_only=opt.list,
        )
    elif opt.action == 'merge-retry':
        result = merge_retry(opt.base, opt.retry, opt.out)
    elif opt.action == 'pointer-refs':
        result = pointer_refs(opt.input, opt.out, opt.value, opt.expected_sha256)
    elif opt.action == 'focus-rva':
        result = focus(
            opt.input,
            None,
            opt.out,
            opt.capstone_wheel,
            opt.threads,
            address_anchors=opt.rva,
            expected=opt.expected_sha256,
            all_rip=opt.all_rip_memory,
            names=opt.names,
        )
    else:  # bsp-lumps, the only remaining subparser
        result = bsp_lumps(opt.input)
        if opt.out:
            write(opt.out, result)
        if opt.text:
            print(bsp_lumps_text(result))
            return 0
    print(json.dumps(result))
    return 0 if not isinstance(result, dict) or result.get('passed', True) else 2


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError) as e:
        print(str(e), file=sys.stderr)
        raise SystemExit(2)
