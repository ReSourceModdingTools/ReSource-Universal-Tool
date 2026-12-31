"""Resumable cross-binary native investigation orchestration; targets remain data."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import argparse, json, threading, time, re
import native_analysis as n


def enrich(directory):
    """Keep heuristic layout observations distinct from recovered declarations."""
    directory = Path(directory)
    rows = []
    indirect = []
    for line in (directory / 'export/functions.jsonl').read_text().splitlines():
        row = json.loads(line)
        for site in row.get('unresolvedIndirectCalls', []):
            indirect.append(dict(function=row['address'], site=site, status='unresolved'))
        code = row.get('pseudocode', '')
        offsets = sorted(set(re.findall(r'\+ (0x[0-9a-fA-F]+)', code)))
        if offsets:
            rows.append(
                dict(
                    function=row['address'],
                    candidateOffsets=offsets,
                    evidence='pseudocode constant offsets; base object/type not proven',
                )
            )
    result = dict(
        schema='resource-reconstruction-observations-v1',
        layoutCandidates=rows,
        unresolvedIndirectCalls=indirect,
        limitations=[
            'Offset candidates are not recovered C structs. Indirect calls require runtime or additional data-flow evidence.'
        ],
    )
    n.write(directory / 'reconstruction.json', result)
    return result


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--input', action='append', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--ghidra-home')
    p.add_argument('--workers', type=int, default=0)
    p.add_argument('--threads', type=int, default=0)
    p.add_argument('--memory-budget-mib', type=int, default=0)
    p.add_argument('--deadline', type=int, default=3600)
    p.add_argument('--resume', action='store_true')
    p.add_argument('--capstone-wheel', help='Pinned local decoder wheel; defaults to selected Ghidra installation')
    p.add_argument('--max-functions', type=int, default=None)
    p.add_argument('--baseline', help='Earlier static inventory JSON for exact-byte comparison')
    p.add_argument(
        '--legacy-stages', action='store_true', help='Use the earlier explicit static/RTTI/deep stage layout'
    )
    p.add_argument('--cache')
    p.add_argument('--analysis-root', action='append', default=[])
    p.add_argument('--reuse-analysis')
    p.add_argument('--type-profile')
    p.add_argument('--select-functions')
    p.add_argument('--priority-functions')
    p.add_argument('--function-timeout', type=int, default=60)
    p.add_argument('--retry-failed', action='store_true')
    p.add_argument(
        '--refresh-selected',
        action='store_true',
        help='Explicitly refresh only the selected functions, including cached bodies',
    )
    a = p.parse_args(argv)
    if a.refresh_selected and not a.select_functions:
        p.error('--refresh-selected requires --select-functions')
    import native_investigation

    if not a.legacy_stages and not a.baseline:
        return native_investigation.run(a)
    a.ghidra_home = str(native_investigation.ghidra_home(a.ghidra_home))
    budget = n.resource_budget(a.workers, a.threads, a.memory_budget_mib)
    a.workers = budget['workers']
    a.threads = budget['threadsPerWorker']
    a.memory_budget_mib = budget['memoryBudgetMiB']
    per_worker = a.memory_budget_mib // a.workers
    if per_worker < 2048 + 128 * a.threads:
        raise ValueError(
            'Too little memory for each file. '
            'Raise the memory limit, or lower the number of files or threads.'
        )
    wheel = a.capstone_wheel
    if not wheel:
        choices = list(Path(a.ghidra_home).glob('Ghidra/Debug/Debugger-agent-dbgeng/pypkg/dist/capstone-5.0.6-*.whl'))
        wheel = next((x for x in choices if n.digest(x) == n.TRUSTED_CAPSTONE_SHA256), None)
        if wheel is None:
            raise ValueError('Supply --capstone-wheel with the pinned local decoder')
    files = []
    for raw in a.input:
        f = Path(raw).resolve(strict=True)
        files.extend(sorted(x for x in f.iterdir() if x.suffix.lower() in ('.exe', '.dll')) if f.is_dir() else [f])
    if not 1 <= len(files) <= 256:
        raise ValueError('Choose 1 to 256 program files')
    root = Path(a.out).resolve()
    root.mkdir(parents=True, exist_ok=a.resume)
    from universal_project import _locked

    with _locked(root / 'run'):
        identity = list({n.digest(f): dict(path=str(f), sha256=n.digest(f)) for f in files}.values())
        profile = dict(
            inputs=identity,
            maximum=a.max_functions,
            ghidra=n.digest(Path(a.ghidra_home) / 'Ghidra/application.properties'),
            adapter=[
                n.digest((Path(__file__).resolve().parents[3] / 'formats/native_analysis') / x)
                for x in ('ResourceNativeLauncher.java', 'ResourceBatchExport.java')
            ],
        )
        if a.resume and json.loads((root / 'inputs.json').read_text()) != profile:
            raise ValueError('The files or settings changed since this run started. Choose a new output folder.')
        n.write(root / 'inputs.json', profile)
        if a.resume:
            (root / 'CANCEL').unlink(missing_ok=True)
        report = dict(schema='resource-native-workbench-run-v1', budget=budget, jobs=[], passed=False)
        lock = threading.Lock()

        def publish():
            n.write(root / 'progress.json', report)

        def job(item):
            path = Path(item['path'])
            dest = root / item['sha256']
            dest.mkdir(exist_ok=True)
            row = dict(binary=str(path), sha256=item['sha256'], stages=[], status='running')
            with lock:
                report['jobs'].append(row)
                publish()
            try:
                for stage in ('static', 'rtti', 'deep', 'reconstruct', 'compare'):
                    if (root / 'CANCEL').exists():
                        raise RuntimeError('Cancelled')
                    marker = dest / (stage + '-stage.json')
                    began = time.perf_counter()
                    if (
                        a.resume
                        and marker.exists()
                        and json.loads(marker.read_text()).get('passed')
                        and all(
                            (dest / k).is_file() and n.digest(dest / k) == v
                            for k, v in json.loads(marker.read_text()).get('outputHashes', {}).items()
                        )
                    ):
                        row['stages'].append(dict(stage=stage, status='cached'))
                        continue
                    if stage == 'static':
                        target = dest / 'static'
                        if target.exists():
                            target = dest / ('static-retry-' + str(time.time_ns()))
                        result = n.analyze(
                            [path],
                            target,
                            workers=1,
                            threads=a.threads,
                            memory_mib=per_worker,
                            max_functions=a.max_functions,
                            wheel=wheel,
                        )
                    elif stage == 'rtti':
                        result = n.rtti(path)
                        n.write(dest / 'rtti.json', result)
                    elif stage == 'deep':
                        result = n.ghidra(
                            path,
                            dest / 'deep',
                            a.ghidra_home,
                            threads=a.threads,
                            memory_mib=per_worker,
                            maximum=a.max_functions,
                            deadline=a.deadline,
                            resume=(dest / 'deep/identity.json').exists(),
                            cancel_file=root / 'CANCEL',
                        )
                    elif stage == 'reconstruct':
                        result = enrich(dest / 'deep')
                    elif a.baseline:
                        inventory = next(
                            dest / k
                            for k in json.loads((dest / 'static-stage.json').read_text())['outputHashes']
                            if k.endswith('inventory.json')
                        )
                        result = n.compare(a.baseline, inventory)
                        n.write(dest / 'comparison.json', result)
                    else:
                        result = {'passed': True, 'status': 'not-requested'}
                    if not result.get('passed', True):
                        raise RuntimeError(stage + ' reported failure')
                    artifacts = {
                        'static': list(target.glob('*/inventory.json')) if stage == 'static' else [],
                        'rtti': [dest / 'rtti.json'],
                        'deep': [dest / 'deep/export/summary.json', dest / 'deep/export/functions.jsonl'],
                        'reconstruct': [dest / 'deep/reconstruction.json'],
                        'compare': [dest / 'comparison.json'] if a.baseline else [],
                    }[stage]
                    state = dict(
                        stage=stage,
                        passed=True,
                        seconds=time.perf_counter() - began,
                        outputHashes={str(f.relative_to(dest)): n.digest(f) for f in artifacts},
                    )
                    n.write(marker, state)
                    with lock:
                        row['stages'].append(state)
                        publish()
                row['status'] = 'complete'
            except Exception as error:
                row.update(status='failed', error=str(error))
            with lock:
                publish()

        with ThreadPoolExecutor(max_workers=a.workers) as pool:
            list(pool.map(job, identity))
        report['passed'] = all(r['status'] == 'complete' for r in report['jobs'])
        n.write(root / 'report.json', report)
        publish()
    print(json.dumps(report))
    return 0 if report['passed'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
