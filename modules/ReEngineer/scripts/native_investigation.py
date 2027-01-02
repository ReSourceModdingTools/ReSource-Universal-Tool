"""General automatic investigation pipeline: schedule, recover, index and reuse.

Targets remain inert. Native execution/debugging is never enabled implicitly.
Shared artifact/body/finding identities work independently of game or subsystem.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json, os, shutil, threading, time
import native_analysis as n
from native_evidence import EvidenceStore


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')


def ghidra_home(requested=None):
    if requested:
        return Path(requested).resolve(strict=True)
    candidates = []
    if os.environ.get('GHIDRA_HOME'):
        candidates.append(Path(os.environ['GHIDRA_HOME']))
    executable = shutil.which('analyzeHeadless') or shutil.which('analyzeHeadless.bat')
    if executable:
        candidates.append(Path(executable).resolve().parent.parent)
    for root in [(Path(__file__).resolve().parents[3] / 'app/tools'), Path.home() / 'tools', Path.home() / 'Documents/Codex/tools']:
        if root.is_dir():
            candidates.extend(sorted(root.glob('ghidra_*'), reverse=True))
    for candidate in candidates:
        if (candidate / 'Ghidra/application.properties').is_file():
            return candidate.resolve()
    raise ValueError('Ghidra was not found on this computer. Choose its folder in Analysis setup (--ghidra-home).')


def inputs(paths, output):
    unique = {}
    output = Path(output).resolve()
    for raw in paths:
        p = Path(raw).resolve(strict=True)
        choices = p.rglob('*') if p.is_dir() else [p]
        for item in choices:
            if not item.is_file() or item.is_symlink() or item.is_relative_to(output):
                continue
            if p.is_dir() and item.suffix.lower() not in (
                '.exe',
                '.dll',
                '.so',
                '.elf',
                '.dylib',
                '.bin',
                '.wasm',
                '.zip',
                '.jar',
                '.node',
            ):
                continue
            sha = n.digest(item)
            unique.setdefault(sha, dict(path=str(item), sha256=sha, bytes=item.stat().st_size))
    return sorted(unique.values(), key=lambda x: x['bytes'], reverse=True)


def import_roots(store, binary, roots):
    """Identity-gated incremental import; unchanged export files are not reread."""
    found = []
    for raw in roots:
        root = Path(raw)
        identities = (
            [root / 'identity.json'] if (root / 'identity.json').is_file() else list(root.glob('**/identity.json'))
        )
        identities += list(root.glob('**/export/summary.json'))
        seen = set()
        for identity in identities:
            try:
                meta = json.loads(identity.read_text())
            except (OSError, ValueError):
                continue
            if meta.get('binarySha256', meta.get('executableSha256')) != binary:
                continue
            directory = identity.parent.parent if identity.name == 'summary.json' else identity.parent
            if directory in seen:
                continue
            seen.add(directory)
            for name in ['functions.jsonl', 'strings.jsonl']:
                p = directory / 'export' / name
                if p.is_file():
                    store.ingest(binary, p)
            if (directory / 'database/ReSourceAnalysis.gpr').is_file():
                found.append(directory)
        registry = root / 'finding-registry.json'
        if registry.is_file():
            meta = json.loads(registry.read_text(encoding='utf-8'))
            if meta.get('binarySha256') == binary:
                from native_evidence_cli import import_findings

                import_findings(store, registry)
    return found


def recover(store, binary, run_root, queue, service, addresses, timeout, deadline, cancel, publish, sequence):
    destination = run_root / ('recovery-' + str(sequence))
    request = queue / (f'{sequence:06d}.job.json')
    n.write(request, dict(out=str(destination), functions=addresses, timeoutSeconds=timeout))
    completed = destination / 'export/completed'
    last = 0
    seen = set()
    began = time.perf_counter()

    def drain():
        if completed.exists():
            for checkpoint in completed.glob('*.json'):
                if checkpoint.name not in seen:
                    store.ingest(binary, checkpoint)
                    seen.add(checkpoint.name)

    while not request.with_name(request.name + '.done').exists():
        drain()
        if time.perf_counter() - last > 1:
            publish(store)
            last = time.perf_counter()
        error = request.with_name(request.name + '.error')
        if error.exists():
            raise RuntimeError(error.read_text())
        if service.done():
            service.result()
            raise RuntimeError(
                'Ghidra stopped while it was decompiling. '
                'Run the analysis again: finished functions are kept.'
            )
        if cancel.exists() or time.perf_counter() - began > deadline:
            raise RuntimeError(
                'Stopped: the analysis was cancelled or its time limit was reached. '
                'Finished functions are kept.'
            )
        time.sleep(0.2)
    drain()
    summary = json.loads((destination / 'export/summary.json').read_text())
    if len(seen) == summary['submitted']:
        with store.db:
            store.stamp(destination / 'export/functions.jsonl')
    else:
        store.ingest(binary, destination / 'export/functions.jsonl')
    if (
        completed.exists()
        and completed.resolve().is_relative_to(run_root.resolve())
        and not any(p.is_symlink() or getattr(p, 'is_junction', lambda: False)() for p in completed.rglob('*'))
    ):
        shutil.rmtree(completed)
    return summary


def run(options):
    import universal_resources as resources

    (Path(options.out) / 'CANCEL').unlink(missing_ok=True)
    items = inputs(options.input, options.out)
    if not items:
        raise ValueError('The target holds no file to analyze. Choose a program file or a folder with program files.')
    total, available = resources.memory()
    cpu = resources.cpu_budget()
    room = min(total // 2, available * 3 // 4) // 1024**2
    desired = options.workers or min(len(items), cpu, max(1, (room - cpu * 128) // 2048))
    inherited = os.environ.get('RESOURCE_UNIVERSAL_LEASE')
    if inherited:
        parent = next((r for r in resources.snapshot()['leases'] if r['token'] == inherited), None)
        if parent:
            return _run(options, items, parent, desired)
    claim = desired * options.threads if options.threads else 'auto'

    class Cancellation:
        def is_set(self):
            return (Path(options.out) / 'CANCEL').exists()

    with resources.lease(
        cpu=claim,
        memory_mib=options.memory_budget_mib or 'auto',
        memory_base_mib=desired * 2048,
        memory_per_cpu_mib=128,
        timeout=options.deadline,
        cancel=Cancellation(),
    ) as grant:
        return _run(options, items, grant, desired)


def _run(options, items, grant, desired):
    root = Path(options.out).resolve()
    root.mkdir(parents=True, exist_ok=True)
    default_cache = (
        Path(os.environ.get('LOCALAPP' + 'DATA', os.environ.get('XDG_CACHE_HOME', str(Path.home() / '.cache'))))
        / 'ReSource/native-analysis'
    )
    cache = Path(options.cache or os.environ.get('RESOURCE_NATIVE_CACHE', default_cache)).resolve()
    cache.mkdir(parents=True, exist_ok=True)
    os.environ.setdefault('RESOURCE_NATIVE_ADAPTER_CACHE', str(cache / 'adapters'))
    from universal_resources import find_runner

    find_runner()
    from resource_model.concurrency import available_workers, available_memory

    cpu = grant['cpu']
    memory = grant['ram'] // 1024**2
    workers = min(desired, cpu, max(1, (memory - cpu * 128) // 2048))
    allocations = [options.threads or cpu // workers + (k < cpu % workers) for k in range(workers)]
    minimum = sum(2048 + 128 * t for t in allocations)
    memories = [2048 + 128 * t + max(0, memory - minimum) * t // sum(allocations) for t in allocations]
    budget = n.resource_budget(workers, min(allocations), memory)
    budget.update(
        aggregateThreads=sum(allocations),
        workerThreads=allocations,
        workerMemoryMiB=memories,
        leaseToken=grant['token'],
    )
    home = ghidra_home(options.ghidra_home)
    state = dict(
        schema='resource-native-investigation-v1',
        status='running',
        budget=budget,
        jobs=[],
        semanticCompletionInferred=False,
    )
    lock = threading.Lock()
    database = cache / 'evidence.sqlite'

    def publish(store):
        with lock:
            with store.db:
                progress = store.progress()
            n.write(
                root / 'progress.json', dict(progress, runStatus=state['status'], budget=budget, jobs=state['jobs'])
            )

    def job(item, threads, worker_memory):
        binary = item['sha256']
        path = Path(item['path'])
        owned = cache / binary
        owned.mkdir(exist_ok=True)
        row = dict(binary=str(path), sha256=binary, status='running', stage='reuse')
        with lock:
            state['jobs'].append(row)
        store = EvidenceStore(database)
        service = None
        queue = None
        with store.db:
            store.put(
                'progress-outputs', sorted(set(store.get('progress-outputs', [])) | {str(root / 'progress.json')})
            )

        def update():
            publish(store)
            if (root / 'CANCEL').exists():
                raise RuntimeError('Cancelled')

        store.on_update = update
        try:
            if (root / 'CANCEL').exists():
                raise RuntimeError('Cancelled')
            roots = ([options.reuse_analysis] if options.reuse_analysis else []) + [owned, *options.analysis_root]
            publish(store)
            known = import_roots(store, binary, roots)
            prior = store.get('artifact:' + binary, {})
            with path.open('rb') as f:
                magic = f.read(8)
            if magic[:2] == b'MZ' and not prior.get('imageBase'):
                with store.db:
                    store.put(
                        'artifact:' + binary, dict(path=str(path), imageBase=hex(n.PEImage(path, binary).image_base))
                    )
            if (
                magic[:2] != b'MZ'
                and magic[:4] != b'\x7fELF'
                and magic[:4]
                not in (b'\xfe\xed\xfa\xce', b'\xce\xfa\xed\xfe', b'\xfe\xed\xfa\xcf', b'\xcf\xfa\xed\xfe')
            ):
                import native_artifacts

                destination = owned / 'artifact.json'
                if not destination.exists():
                    native_artifacts.inspect(path, destination)
                store.stage(
                    binary,
                    'artifact-inspection',
                    'v1',
                    'complete',
                    dict(path=str(destination), nativeDecompilation='not supported by this backend'),
                )
                row.update(status='metadata_only', stage='complete')
                publish(store)
                return
            profile = json.loads(Path(options.type_profile).read_text()) if options.type_profile else None
            if profile and profile.get('binarySha256') != binary:
                raise ValueError('The type profile was made for another program file')
            profile_key = n.digest(options.type_profile) if options.type_profile else 'untyped'
            config = n.digest(home / 'Ghidra/application.properties') + ':' + profile_key
            cached = store.cached(binary)
            failed = store.failed(binary)
            indexed = [r[0] for r in store.db.execute('SELECT address FROM functions WHERE binary=?', (binary,))]
            selection = json.loads(Path(options.select_functions).read_text()) if options.select_functions else indexed
            if selection:
                selection = [a.lower().removeprefix('0x') for a in selection]
                missing = [a for a in selection if a not in cached and (options.retry_failed or a not in failed)]
            else:
                missing = []
            needs_inventory = not indexed
            # A changed profile refreshes its functions and reachable direct
            # callers rather than repeating every unrelated cached function.
            old_profile = store.get('type-profile:' + binary)
            if old_profile != profile and profile:
                before = {r['va'].lower().removeprefix('0x'): r for r in (old_profile or {}).get('functions', [])}
                after = {r['va'].lower().removeprefix('0x'): r for r in profile.get('functions', [])}
                affected = {address for address, row in after.items() if before.get(address) != row}
                if (old_profile or {}).get('types') != profile.get('types') or (old_profile or {}).get(
                    'globals'
                ) != profile.get('globals'):
                    affected.update(after)
                callers = set()
                for target in affected:
                    callers.update(
                        r[0]
                        for r in store.db.execute(
                            "SELECT DISTINCT owner FROM refs WHERE binary=? AND target=? AND (kind LIKE '%CALL%' OR kind LIKE '%JUMP%')",
                            (binary, target),
                        )
                    )
                affected.update(callers)
                if options.select_functions:
                    affected.intersection_update(selection)
                missing = list(dict.fromkeys([*affected, *missing]))
            if getattr(options, 'refresh_selected', False):
                missing = list(dict.fromkeys([*selection, *missing]))
            if not missing and not needs_inventory:
                row.update(status='cached', stage='complete', reusedBodies=len(cached))
                store.stage(
                    binary, 'recovery', config, 'cached', dict(reusedBodies=len(cached), knownFailures=len(failed))
                )
                publish(store)
                return
            reuse = Path(options.reuse_analysis) if options.reuse_analysis else (known[0] if known else None)
            needs_inventory = needs_inventory or reuse is None
            run_root = owned / ('run-' + str(time.time_ns()))
            run_root.mkdir()
            n.write(
                run_root / '.resource-native-run.json',
                dict(schema='resource-owned-native-run-v1', binarySha256=binary, path=str(run_root)),
            )
            queue = run_root / 'session'
            queue.mkdir()
            bootstrap = run_root / 'bootstrap'
            pool = ThreadPoolExecutor(max_workers=1)
            service = pool.submit(
                n.ghidra,
                path,
                bootstrap,
                home,
                threads=threads,
                memory_mib=worker_memory,
                maximum=options.max_functions,
                deadline=options.deadline,
                timeout=options.function_timeout,
                inventory_only=needs_inventory,
                session_only=not needs_inventory,
                reuse_analysis=reuse,
                type_profile=options.type_profile,
                session_queue=queue,
                index_output=False,
            )
            began = time.perf_counter()
            row['stage'] = 'inventory' if needs_inventory else 'open retained database'
            publish(store)

            def wait_for(predicate):
                while not predicate():
                    if (root / 'CANCEL').exists():
                        raise RuntimeError('Cancelled')
                    if time.perf_counter() - began > options.deadline:
                        raise TimeoutError('Investigation deadline reached')
                    if service.done():
                        service.result()
                        raise RuntimeError(
                            'Ghidra stopped before it finished this file. '
                            'Run the analysis again: finished functions are kept.'
                        )
                    time.sleep(0.2)

            wait_for(lambda: (queue / 'READY').exists())
            boot_summary = json.loads((bootstrap / 'export/summary.json').read_text())
            store.put(
                'artifact:' + binary,
                dict(path=str(path), imageBase=boot_summary.get('imageBase'), analysis=str(bootstrap)),
            )
            if needs_inventory:
                store.ingest(binary, bootstrap / 'export/functions.jsonl')
                store.ingest(binary, bootstrap / 'export/strings.jsonl')
                store.stage(binary, 'inventory', config, 'complete')
                indexed = [r[0] for r in store.db.execute('SELECT address FROM functions WHERE binary=?', (binary,))]
                missing = [a for a in indexed if a not in cached]
            priority = json.loads(Path(options.priority_functions).read_text()) if options.priority_functions else []
            rank = {a.lower().removeprefix('0x'): k for k, a in enumerate(priority)}
            pending_count = len(set(missing))
            missing = sorted(set(missing), key=lambda a: (rank.get(a, len(rank)), int(a, 16)))[: options.max_functions]
            row.update(stage='recover and index', queuedFunctions=len(missing), threads=threads)
            store.stage(binary, 'recovery', config, 'running', dict(queued=len(missing), threads=threads))
            publish(store)
            summary = recover(
                store,
                binary,
                run_root,
                queue,
                service,
                missing,
                options.function_timeout,
                max(1, options.deadline - (time.perf_counter() - began)),
                root / 'CANCEL',
                publish,
                1,
            )
            retry = [a for a, e in store.failed(binary).items() if a in missing and 'timeout' in (e or '').lower()]
            if retry and options.function_timeout < 300 and options.deadline - (time.perf_counter() - began) > 60:
                retry_timeout = min(300, max(60, options.function_timeout * 4))
                row.update(stage='retry timed-out functions', retryFunctions=len(retry))
                store.stage(binary, 'timeout-retry', config, 'running', dict(functions=retry, timeout=retry_timeout))
                retry_summary = recover(
                    store,
                    binary,
                    run_root,
                    queue,
                    service,
                    retry,
                    retry_timeout,
                    max(1, options.deadline - (time.perf_counter() - began)),
                    root / 'CANCEL',
                    publish,
                    2,
                )
                summary = dict(
                    summary, retry=retry_summary, failed=len([a for a in store.failed(binary) if a in missing])
                )
                store.stage(
                    binary,
                    'timeout-retry',
                    config,
                    'partial' if retry_summary.get('failed') else 'complete',
                    retry_summary,
                )
            summary = dict(
                summary,
                deferredByLimit=max(0, pending_count - len(missing)),
                inventoryCapped=bool(boot_summary.get('capped')),
            )
            row.update(
                status=(
                    'partial'
                    if summary.get('failed')
                    or summary.get('selectedMissing')
                    or summary.get('capped')
                    or summary['deferredByLimit']
                    or summary['inventoryCapped']
                    else 'complete'
                ),
                stage='complete',
                summary=summary,
            )
            if profile:
                with store.db:
                    store.put('type-profile:' + binary, profile)
            store.stage(binary, 'recovery', config, row['status'], summary)
        except Exception as error:
            row.update(status='failed', error=str(error))
            store.stage(binary, row['stage'], 'current', 'failed', dict(error=str(error)))
        finally:
            if queue:
                (queue / 'STOP').write_text('Investigation request complete')
            if service:
                try:
                    service.result(timeout=_tool_timeout())
                except Exception as error:
                    row.setdefault('serviceError', str(error))
            publish(store)
            store.close()

    from universal_project import _locked

    with _locked(root / 'investigation'):
        pending = iter(items)
        pending_lock = threading.Lock()

        def worker(slot):
            while True:
                with pending_lock:
                    item = next(pending, None)
                if item is None:
                    return
                job(item, allocations[slot], memories[slot])

        with ThreadPoolExecutor(max_workers=workers) as pool:
            list(pool.map(worker, range(workers)))
        state['status'] = (
            'complete'
            if all(r['status'] in ('complete', 'cached', 'metadata_only') for r in state['jobs'])
            else 'partial'
        )
        store = EvidenceStore(database)
        publish(store)
        state['progress'] = store.snapshot()
        store.close()
        state['evidenceDatabase'] = str(database)
        n.write(root / 'report.json', state)
    print(json.dumps(state))
    return 0 if state['status'] == 'complete' else 2
