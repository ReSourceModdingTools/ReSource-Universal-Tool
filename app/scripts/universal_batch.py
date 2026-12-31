"""Bounded conversion batches. CPU work runs in isolated processes, not the GIL.
Only the trusted application host is executed; manifests contain argument data.
"""

from pathlib import Path
from concurrent.futures import ThreadPoolExecutor, as_completed
import argparse, ctypes, json, os, subprocess, sys, threading, time

ALLOWED = {'models', 'studio', 'shaders', 'materials', 'material-buffer', 'rui', 'shader-design'}


def worker_limit(requested):
    import universal_resources as resources

    cpu = resources.cpu_budget()
    _, available = resources.memory()
    count = min(cpu, max(1, available // (768 * 1024**2)))
    return min(count, resources.integer(requested, cpu, 'Workers', count))


def main(args, host, project_path=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--manifest', type=Path, required=True)
    p.add_argument('--workers', default='auto')
    p.add_argument('--timeout', type=int, default=1800)
    opt = p.parse_args(args)
    if not 1 <= opt.timeout <= 86400:
        raise ValueError('Timeout must be 1..86400 seconds')
    if opt.manifest.stat().st_size > 32 * 1024**2:
        raise ValueError('Manifest exceeds 32 MiB')
    plan = json.loads(opt.manifest.read_text(encoding='utf-8'))
    if plan.get('schema') != 'resource-conversion-batch-v1':
        raise ValueError('Invalid batch schema')
    jobs = plan.get('jobs')
    root = Path(plan['output_root']).resolve()
    if not isinstance(jobs, list) or not 1 <= len(jobs) <= 10000:
        raise ValueError('Batch must contain 1..10000 jobs')
    outputs = set()
    ids = set()
    for job in jobs:
        argv = job.get('args')
        if (
            not isinstance(argv, list)
            or not argv
            or argv[0] not in ALLOWED
            or any(not isinstance(a, str) or '\0' in a or len(a) > 32768 for a in argv)
        ):
            raise ValueError('Invalid conversion command')
        if job['id'] in ids:
            raise ValueError('Duplicate job identity')
        ids.add(job['id'])
        output = Path(job['output']).resolve()
        if not output.is_relative_to(root) or output == root or str(output).casefold() in outputs:
            raise ValueError('Outputs must be distinct children of the batch output directory')
        if not Path(job['source']).is_file():
            raise ValueError('Missing input: ' + job['source'])
        outputs.add(str(output).casefold())
        output_options = [i for i, arg in enumerate(argv) if arg in ('--output', '--out', '-o')]
        if (
            len(output_options) != 1
            or output_options[0] + 1 >= len(argv)
            or Path(argv[output_options[0] + 1]).resolve() != output
        ):
            raise ValueError('Command output does not match its isolated manifest destination')
        if job['source'] not in argv:
            raise ValueError('Command does not contain its declared source')

        if any(arg.startswith(('--output=', '--out=', '-o=')) for arg in argv):
            raise ValueError('Inline output overrides are not allowed in batches')
        for forbidden in ('--universal-cli', '--universal-working'):
            # GUI configuration may select these, but arbitrary imported plans cannot.
            if any(arg == forbidden or arg.startswith(forbidden + '=') for arg in argv):
                raise ValueError('Custom executable / working-folder overrides are not allowed in parallel batches')
    if root.exists():
        raise ValueError('Batch output directory already exists; choose a fresh destination')
    root.mkdir(parents=True)
    if os.name == 'nt':
        ctypes.windll.kernel32.SetErrorMode(0x8003)
    count = min(worker_limit(opt.workers), len(jobs))
    lock = threading.Lock()
    import universal_resources

    inner_workers = max(1, universal_resources.cpu_budget() // count)

    def event(job, code):
        with lock:
            print(
                json.dumps(dict(schema='resource-conversion-event-v1', id=job['id'], page=job.get('page'), code=code)),
                flush=True,
            )

    def run(job):
        event(job, -1)
        argv = job['args']
        code = 2
        try:
            if job.get('output_kind') == 'file':
                Path(job['output']).parent.mkdir(parents=True, exist_ok=True)
            log = root / ('asset-' + str(job['id']) + '.log')
            # Output is written to disk rather than retained unbounded in RAM.
            with log.open('wb') as stream:
                project_args = ['--project', str(Path(project_path).resolve())] if project_path is not None else []
                environment = os.environ.copy()
                environment['RESOURCE_UNIVERSAL_CPU_HINT'] = str(inner_workers)
                child = subprocess.Popen(
                    [str(host), *project_args, *argv],
                    env=environment,
                    stdin=subprocess.DEVNULL,
                    stdout=stream,
                    stderr=subprocess.STDOUT,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                )
                deadline = time.monotonic() + opt.timeout
                while child.poll() is None:
                    if time.monotonic() > deadline or log.stat().st_size > 32 * 1024**2:
                        child.kill()
                        child.wait()
                        code = 124 if time.monotonic() > deadline else 125
                        break
                    time.sleep(0.05)
                else:
                    code = child.returncode
        except subprocess.TimeoutExpired:
            code = 124
        except Exception as error:
            with lock:
                print(json.dumps({'error': str(error), 'asset': job['source']}), flush=True)
        event(job, code)
        return dict(id=job['id'], source=job['source'], output=job['output'], exit=code)

    if (porting := str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting')) not in sys.path:
        sys.path.append(porting)
    from resource_model.concurrency import ProgramPool

    with ProgramPool(count) as pool:
        results = [f.result() for f in as_completed([pool.submit(run, j) for j in jobs])]
    report = dict(
        schema='resource-conversion-batch-report-v1',
        workers=count,
        innerCpuHint=inner_workers,
        resourcePool='shared-dynamic-cooperative',
        assets=results,
    )
    (root / 'conversion-report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report), flush=True)
    return int(any(r['exit'] != 0 for r in results))
