"""Bounded, opt-in WPR capture with live file status and owned-session cleanup.

The profile uses absolute128MiB circular buffers. File-volume/free-space guards
also cover stop/merge/rundown; buffer size alone is not an output-size guarantee.
"""

import csv
import ctypes
import io
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import time
import uuid
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_scratch  # noqa: E402


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')


PROFILE_NAME = 'ReSourceBounded'
BUFFER_MIB = 128
PROFILE_XML = '''<?xml version="1.0" encoding="utf-8"?>
<WindowsPerformanceRecorder Version="1.0"><Profiles>
<SystemCollector Id="ResourceCpu" Name="ReSource bounded CPU"><BufferSize Value="256"/><Buffers Value="256"/></SystemCollector>
<EventCollector Id="ResourceGpu" Name="ReSource bounded GPU"><BufferSize Value="256"/><Buffers Value="256"/></EventCollector>
<SystemProvider Id="ResourceCpuProvider"><Keywords><Keyword Value="ProcessThread"/><Keyword Value="Loader"/><Keyword Value="CSwitch"/><Keyword Value="ReadyThread"/><Keyword Value="SampledProfile"/></Keywords><Stacks><Stack Value="SampledProfile"/></Stacks></SystemProvider>
<EventProvider Id="ResourceDxg" Name="802ec45a-1e99-4b83-9920-87c98277ba9d" Level="5" NonPagedMemory="true"><Keywords><Keyword Value="0x277"/></Keywords><CaptureStateOnStart Timeout="5"><Keyword Value="0x277"/></CaptureStateOnStart></EventProvider>
<Profile Id="ReSourceBounded.Light.Memory" Name="ReSourceBounded" Description="Bounded CPU sampled stacks and GPU scheduler activity" LoggingMode="Memory" DetailLevel="Light"><Collectors>
<SystemCollectorId Value="ResourceCpu"><SystemProviderId Value="ResourceCpuProvider"/></SystemCollectorId>
<EventCollectorId Value="ResourceGpu"><EventProviders><EventProviderId Value="ResourceDxg"/></EventProviders></EventCollectorId>
</Collectors></Profile></Profiles></WindowsPerformanceRecorder>
'''


def _atomic_json(path, value):
    temporary = path.with_name('.' + path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x', encoding='utf-8') as stream:
            json.dump(value, stream, indent=2, allow_nan=False)
        rut_scratch.replace(temporary, path)
    finally:
        if temporary.exists():
            temporary.unlink()


def _owned_files(root):
    """Never follows junctions/symlinks, including a replaced output root."""
    stamp = root.lstat()
    if stat.S_ISLNK(stamp.st_mode) or getattr(stamp, 'st_file_attributes', 0) & 0x400:
        raise ValueError('Owned capture folder became a reparse point; refusing traversal')
    pending = [root]
    files = []
    entries = 0
    while pending:
        with os.scandir(pending.pop()) as items:
            for item in items:
                entries += 1
                if entries > 4096:
                    raise ValueError('Owned capture directory exceeds 4096 entries')
                value = item.stat(follow_symlinks=False)
                if item.is_symlink() or getattr(value, 'st_file_attributes', 0) & 0x400:
                    raise ValueError('Reparse point encountered inside owned capture folder')
                if stat.S_ISDIR(value.st_mode):
                    pending.append(Path(item.path))
                elif stat.S_ISREG(value.st_mode):
                    files.append((Path(item.path), value.st_size))
    return files


def _guard(root, maximum, min_free):
    volume = sum(size for _, size in _owned_files(root))
    if volume > maximum:
        raise ValueError('Owned trace/temp volume exceeded configured byte budget')
    if shutil.disk_usage(root).free < min_free:
        raise ValueError('Capture free-space reserve was reached')
    if (root / 'cancel.requested').is_file():
        raise ValueError('Capture canceled by its own runner')
    return volume


def _cleanup_etls(root, trace, include_trace):
    removed = []
    failed = []
    try:
        files = _owned_files(root)
    except (OSError, ValueError) as error:
        return dict(removed=[], failed=[str(error)], complete=False)
    for path, _ in files:
        if path.suffix.lower() != '.etl' or not include_trace and path == trace:
            continue
        try:
            value = path.lstat()
            if not stat.S_ISREG(value.st_mode) or getattr(value, 'st_file_attributes', 0) & 0x400:
                raise ValueError('Owned ETL changed type')
            path.unlink()
            removed.append(str(path))
        except (OSError, ValueError) as error:
            failed.append(str(path) + ': ' + str(error))
    return dict(removed=removed, failed=failed, complete=not failed)


def _is_admin():
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


def _process_pid(system, process):
    result = subprocess.run(
        [str(system / 'tasklist.exe'), '/FI', 'IMAGENAME eq ' + process, '/FO', 'CSV', '/NH'],
        capture_output=True,
        timeout=_tool_timeout(),
        check=True,
    )
    rows = csv.reader(io.StringIO(result.stdout.decode(errors='replace')))
    pids = [int(row[1]) for row in rows if len(row) >= 2 and row[0].lower() == process.lower() and row[1].isdigit()]
    if len(pids) != 1:
        raise ValueError('Load the map first; exactly one ' + process + ' process must be running')
    return pids[0]


def _find_wpr(system):
    directory = (
        Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        / 'Windows Kits/10/Windows Performance Toolkit'
    )
    result = next((p for p in (directory / 'wpr.exe', system / 'wpr.exe') if p.is_file()), None)
    if result is None:
        raise ValueError('Installed Windows Performance Recorder was not found')
    return result


def _find_xperf(wpr):
    candidates = (
        wpr.parent / 'xperf.exe',
        Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        / 'Windows Kits/10/Windows Performance Toolkit/xperf.exe',
    )
    result = next((p for p in candidates if p.is_file()), None)
    if result is None:
        raise ValueError('Installed xperf is required to verify saved ETL headers; no recording was started')
    return result


def capture(
    process, out, seconds=10, allow_recording=False, *, max_volume_mib=512, min_free_gib=4, _profile_kind='cpu-default'
):
    if _profile_kind not in ('cpu-default', 'gpu-execution-v1'):
        raise ValueError('Unknown built-in bounded capture profile')
    if not allow_recording or os.name != 'nt':
        raise ValueError('Windows performance capture requires --allow-recording')
    if (
        not isinstance(process, str)
        or not re.fullmatch(r'[A-Za-z0-9_.-]+\.exe', process)
        or type(seconds) is not int
        or not 5 <= seconds <= 30
    ):
        raise ValueError('Choose an executable basename and5..30 seconds')
    if (
        type(max_volume_mib) is not int
        or not 256 <= max_volume_mib <= 1024
        or type(min_free_gib) is not int
        or not 2 <= min_free_gib <= 64
    ):
        raise ValueError('Volume budget must be256..1024MiB and free-space reserve2..64GiB')
    from universal_pipeline import path

    out = path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Capture output must be a fresh folder under an existing parent')
    out.mkdir()
    session = 'ReSourceCapture_' + uuid.uuid4().hex
    temporary = out / 'session-temp'
    temporary.mkdir()
    trace = out / 'map-performance.etl'
    log = []
    issued = False
    active = False
    ready_at = None
    request_stop_at = None
    maximum = max_volume_mib * 1024**2
    reserve = min_free_gib * 1024**3
    state = dict(
        schema='resource-native-performance-status-v1',
        session=session,
        process=process,
        phase='preparing',
        wpr_confirmed=False,
        remaining_seconds=None,
        terminal=False,
    )

    def status(phase, **values):
        state.update(phase=phase, **values)
        _atomic_json(out / 'status.json', state)

    status('preparing', message='Checking administrator rights, process and disk reserve; recording has NOT started')
    environment = dict(os.environ, TEMP=str(temporary), TMP=str(temporary))

    def run(arguments, executable=None, check_budget=True):
        timeout = _tool_timeout()
        prefix = 'command-' + str(len(log))
        stdout = out / (prefix + '.stdout.txt')
        stderr = out / (prefix + '.stderr.txt')
        began = time.monotonic()
        record = dict(arguments=list(map(str, arguments)), seconds=0, code=None)
        try:
            with stdout.open('xb') as sout, stderr.open('xb') as serr:
                child = subprocess.Popen(
                    [str(executable or wpr), *map(str, arguments)],
                    stdout=sout,
                    stderr=serr,
                    cwd=str(system),
                    env=environment,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                )
                try:
                    while child.poll() is None:
                        if check_budget:
                            _guard(out, maximum, reserve)
                        if timeout is not None and time.monotonic() - began > timeout:
                            raise TimeoutError('Recorder command exceeded ' + str(timeout) + ' second deadline')
                        time.sleep(0.2)
                    record['code'] = child.returncode
                finally:
                    if child.poll() is None:
                        child.kill()
                        try:
                            child.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            record['command_process_cleanup_pending'] = True
            if check_budget:
                _guard(out, maximum, reserve)

            def tail(file):
                with file.open('rb') as stream:
                    stream.seek(max(0, file.stat().st_size - 65536))
                    return stream.read(65536).decode(errors='replace')

            record['stdout'] = tail(stdout)
            record['stderr'] = tail(stderr)
            return record
        finally:
            record['seconds'] = time.monotonic() - began
            log.append(record)
            _atomic_json(out / 'recorder-log.json', log)

    try:
        if not _is_admin():
            raise ValueError(
                'Right-click the capture runner and choose Run as administrator; no automatic elevation is performed'
            )
        _guard(out, maximum, reserve)
        system = Path(os.environ['SystemRoot']) / 'System32'
        pid = _process_pid(system, process)
        wpr = _find_wpr(system)
        xperf = _find_xperf(wpr)
        profile_name = PROFILE_NAME
        profile_xml = PROFILE_XML
        if _profile_kind == 'gpu-execution-v1':
            from native_perf_gpu_capture import prepare_profile

            profile_name, profile_xml = prepare_profile(out, wpr, system)
        profile = out / 'bounded-profile.wprp'
        profile.write_text(profile_xml, encoding='utf-8')
        status('starting', pid=pid, message='Starting bounded recorder; wait for confirmed RECORDING status')
        issued = True
        result = run(
            [
                '-start',
                str(profile) + '!' + profile_name + '.Light',
                '-recordtempto',
                temporary,
                '-instancename',
                session,
            ]
        )
        if result['code']:
            raise ValueError('Recording could not start; existing sessions were left untouched. See recorder-log.json')
        active = True
        confirmation = run(['-status', 'profiles', '-instancename', session])
        if confirmation['code'] or profile_name not in confirmation.get('stdout', ''):
            raise ValueError('WPR did not confirm this instance/profile; recording was not declared ready')
        ready_at = time.monotonic()
        _atomic_json(
            out / 'recording-ready.json', dict(session=session, pid=pid, wpr_confirmed=True, requested_seconds=seconds)
        )
        status(
            'recording',
            wpr_confirmed=True,
            remaining_seconds=seconds,
            elapsed_seconds=0,
            message='RECORDING: return to the game now',
        )
        while True:
            elapsed = time.monotonic() - ready_at
            if elapsed >= seconds:
                break
            volume = _guard(out, maximum, reserve)
            status(
                'recording',
                remaining_seconds=max(0, seconds - int(elapsed)),
                elapsed_seconds=round(elapsed, 2),
                owned_bytes=volume,
            )
            time.sleep(min(0.5, seconds - elapsed))
        request_stop_at = time.monotonic()
        status(
            'stopping',
            remaining_seconds=0,
            message='Recording interval finished; saving bounded trace (up to60 seconds)',
        )
        result = run(['-stop', trace, '-skipPdbGen', '-compress', '-instancename', session])
        if result['code']:
            raise ValueError('Recording could not be saved; see recorder-log.json')
        active = False
        _guard(out, maximum, reserve)
        value = trace.lstat()
        if not stat.S_ISREG(value.st_mode) or getattr(value, 'st_file_attributes', 0) & 0x400 or value.st_size < 4096:
            raise ValueError('Recorder did not produce a regular nonempty ETL')
        cleanup = _cleanup_etls(out, trace, False)
        if not cleanup['complete']:
            raise ValueError('Owned temporary ETL cleanup is incomplete')
        status('validating', message='Trace saved; checking ETL headers with installed Windows tools')
        inspected = run(['-i', trace, '-a', 'tracestats', '-timespan'], executable=xperf)
        if inspected['code'] or not inspected.get('stdout', '').strip():
            raise ValueError('Saved ETL failed the installed xperf header reader; see recorder-log.json')
        header_readable = True
        header_report = 'trace-header.txt'
        (out / header_report).write_text(inspected['stdout'], encoding='utf-8')
        gpu_coverage = None
        if _profile_kind == 'gpu-execution-v1':
            from native_perf_gpu_capture import verify_saved_capture

            status(
                'validating',
                message='Checking actual GPU execution start/stop and ownership events; counts alone do not measure GPU busy time',
            )
            gpu_coverage = verify_saved_capture(trace, out, pid, run, xperf)
        _guard(out, maximum, reserve)
        cleanup = _cleanup_etls(out, trace, False)
        if not cleanup['complete']:
            raise ValueError('Owned temporary ETL cleanup is incomplete after header validation')
        report = dict(
            schema='resource-native-performance-capture-v2',
            passed=True,
            process=process,
            pid=pid,
            requested_seconds=seconds,
            confirmed_recording_seconds=round(request_stop_at - ready_at, 3),
            recorder=str(wpr),
            session=session,
            output=str(out),
            trace=str(trace),
            trace_bytes=value.st_size,
            collector_buffer_mib=BUFFER_MIB,
            maximum_owned_volume_mib=max_volume_mib,
            minimum_free_gib=min_free_gib,
            etl_header_readable=header_readable,
            trace_header_report=header_report,
            actual_etl_duration='See native trace-header.txt; confirmed recording interval is measured separately',
            event_completeness='Circular buffers may wrap. Header validation is not a full-event or lost-event validation.',
            cleanup=cleanup,
            scope='System CPU sampled stacks and GPU scheduler ETW only. No target execution, code/memory writes or engine modifications.',
            engine_files_changed=False,
            antivirus_changed=False,
        )
        if gpu_coverage is not None:
            report.update(
                profile_kind=_profile_kind,
                gpu_execution_coverage_verified=gpu_coverage['execution_coverage_verified'],
                gpu_coverage=gpu_coverage,
                scope='System GPU execution/scheduler/ownership ETW with process/loader metadata. No target execution, code/memory writes or engine modifications.',
            )
        message = 'SUCCESS: trace saved, native ETL header readable, owned temporary ETLs removed'
        if gpu_coverage is not None:
            message = (
                'SUCCESS: GPU trace saved and execution/ownership events verified'
                if gpu_coverage['execution_coverage_verified']
                else 'CAPTURE SAVED, COVERAGE INSUFFICIENT: missing GPU execution or ownership events; trace retained for diagnosis'
            )
        _atomic_json(out / 'capture.json', report)
        status(
            'completed',
            terminal=True,
            passed=True,
            trace=str(trace),
            trace_bytes=value.st_size,
            gpu_execution_coverage_verified=(
                gpu_coverage['execution_coverage_verified'] if gpu_coverage is not None else None
            ),
            message=message,
        )
        return report
    except BaseException as error:
        cancellation = None
        if issued:
            try:
                cancellation = run(['-cancel', '-instancename', session], check_budget=False)
            except BaseException as canceled:
                cancellation = dict(error=str(canceled))
        cleanup = _cleanup_etls(out, trace, True)
        failure = dict(
            schema='resource-native-performance-capture-v2',
            passed=False,
            session=session,
            error=str(error),
            wpr_confirmed=ready_at is not None,
            cleanup=cleanup,
            cancellation=cancellation,
            engine_files_changed=False,
            antivirus_changed=False,
        )
        _atomic_json(out / 'capture.json', failure)
        status(
            'failed',
            terminal=True,
            passed=False,
            remaining_seconds=0,
            cleanup_complete=cleanup['complete'],
            message='FAILED: ' + str(error),
        )
        raise


def _stack_html_summary(path):
    from html.parser import HTMLParser

    class Reader(HTMLParser):
        def __init__(self):
            super().__init__(convert_charrefs=True)
            self.section = None
            self.sections = {}
            self.row = None
            self.cell = None
            self.cells = 0
            self.anchor = None
            self.links = []
            self.butterfly = []

        def handle_starttag(self, tag, attributes):
            values = dict(attributes)
            if tag == 'a':
                identity = str(values.get('id', '')).lstrip('#')
                if identity.startswith('Tbl'):
                    self.section = identity
                elif identity.startswith('SN'):
                    self.anchor = identity
                target = str(values.get('href', ''))
                if target.startswith('#SN') and self.row is not None:
                    self.links.append(target[1:])
            elif tag == 'tr':
                self.row = []
                self.links = []
            elif tag in ('td', 'th'):
                self.cell = []

        def handle_data(self, data):
            if self.cell is not None:
                self.cell.append(data)

        def handle_endtag(self, tag):
            if tag in ('td', 'th') and self.cell is not None:
                value = ' '.join(''.join(self.cell).replace('\xa0', ' ').split())
                self.cell = None
                if self.row is not None:
                    self.row.append(value)
                self.cells += 1
                if self.cells > 1000000:
                    raise ValueError('Native stack report cell budget exceeded')
            elif tag == 'tr' and self.row is not None:
                if self.section is not None:
                    rows = self.sections.setdefault(self.section, [])
                    if len(rows) < 40:
                        rows.append(self.row)
                    if self.section == 'TblSN':
                        if len(self.butterfly) >= 100000:
                            raise ValueError('Native butterfly row budget exceeded')
                        self.butterfly.append(dict(row=self.row, anchor=self.anchor, links=self.links))
                self.row = None

    reader = Reader()
    reader.feed(path.read_text(encoding='utf-8-sig', errors='replace'))
    targets = {
        (row[0].split('!', 1)[0].lower(), row[4].lower())
        for row in reader.sections.get('TblSE', [])[1:16]
        if len(row) > 4
    }
    targets.update(
        (row[0].split('!', 1)[0].lower(), row[4].lower())
        for row in reader.sections.get('TblSI', [])[1:31]
        if len(row) > 4
    )
    blocks = []
    current = None
    anchors = {}
    for item in reader.butterfly:
        row = item['row']
        if len(row) == 8 and row[5].startswith('0x') and '!' in row[0]:
            key = (row[0].split('!', 1)[0].lower(), row[5].lower())
            current = dict(function=row[0], rva=row[5], anchor=item['anchor'], rows=[])
            if item['anchor']:
                anchors[item['anchor']] = dict(function=row[0], rva=row[5])
            if key in targets:
                blocks.append(current)
        elif current is not None and len(current['rows']) < 30:
            current['rows'].append(dict(fields=row, links=item['links']))
    for block in blocks:
        for row in block['rows']:
            row['referenced_functions'] = [anchors[k] for k in row['links'] if k in anchors]
    return dict(
        schema='resource-native-performance-stack-summary-v1',
        sections=reader.sections,
        hot_exclusive_butterflies=blocks,
        scope='Native xperf butterfly tables, first40rows persection and callers/callees for15hottest exclusive RVAs; unresolved symbols remain explicit. CPU samples alone do not measure blocked wait time.',
    )


def perf_report(input_path, out, capture_receipt=None, stack_min_hits=0, local_symbol_dirs=()):
    """Offline installed-xperf summaries. Never records, launches targets or fetches symbols."""
    import hashlib
    from universal_pipeline import path, read

    source = path(input_path)
    out = path(out)
    if not source.is_file() or source.suffix.lower() != '.etl' or not 4096 <= source.stat().st_size <= 1024**3:
        raise ValueError('Choose a regular ETL between4KiB and1GiB')
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use a fresh offline performance report folder')
    receipt = read(capture_receipt) if capture_receipt else None
    if receipt is not None:
        if (
            receipt.get('schema') != 'resource-native-performance-capture-v2'
            or receipt.get('passed') is not True
            or path(receipt['trace']) != source
            or receipt.get('trace_bytes') != source.stat().st_size
        ):
            raise ValueError('Capture receipt does not identify this successful ETL')
    if (
        type(stack_min_hits) is not int
        or not 0 <= stack_min_hits <= 10000
        or stack_min_hits
        and (receipt is None or type(receipt.get('pid')) is not int)
    ):
        raise ValueError('Stack reports require a captured target PID and0..10000 minimum inclusive hits')
    if not isinstance(local_symbol_dirs, (list, tuple)) or len(local_symbol_dirs) > 16:
        raise ValueError('Choose up to16 explicit local symbol directories')
    symbols = []
    for raw in local_symbol_dirs:
        candidate = Path(raw)
        if not re.fullmatch(r'[A-Za-z]:', candidate.drive) or any(c in str(raw) for c in '*?;\r\n'):
            raise ValueError('Symbol directories must be literal local-drive paths; servers/URLs/wildcards are refused')
        candidate = path(raw)
        if not candidate.is_dir():
            raise ValueError('Local symbol directory does not exist')
        if candidate not in symbols:
            symbols.append(candidate)
    system = Path(os.environ['SystemRoot']) / 'System32'
    xperf = _find_xperf(_find_wpr(system))
    initial = source.stat()
    digest = hashlib.sha256()
    with source.open('rb') as stream:
        while block := stream.read(1024 * 1024):
            digest.update(block)
    source_hash = digest.hexdigest()
    out.mkdir()
    temporary = out / 'analysis-temp'
    temporary.mkdir()
    environment = dict(
        os.environ,
        TEMP=str(temporary),
        TMP=str(temporary),
        _NT_SYMBOL_PATH=';'.join(map(str, symbols)) if symbols else '',
        _NT_ALT_SYMBOL_PATH='',
        _NT_SYMCACHE_PATH=str(out / 'symbol-cache'),
    )
    results = []
    began = time.monotonic()
    try:
        actions = [
            ('cpu-profile', ['profile', '-detail']),
            ('cpu-utilization', ['profile', '-util']),
            ('trace-statistics', ['tracestats', '-timespan']),
        ]
        if stack_min_hits:
            actions.append(
                ('sampled-stacks', ['stack', '-butterfly', str(stack_min_hits), '-pid', str(receipt['pid'])])
            )
        for name, action in actions:
            destination = out / (name + ('.html' if name == 'sampled-stacks' else '.txt'))
            command = [
                str(xperf),
                '-i',
                str(source),
                *(['-symbols'] if symbols else []),
                '-o',
                str(destination),
                '-a',
                *action,
            ]
            with (out / (name + '.log')).open('xb') as log:
                child = subprocess.Popen(
                    command,
                    stdout=log,
                    stderr=subprocess.STDOUT,
                    env=environment,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                )
                started = time.monotonic()
                try:
                    while child.poll() is None:
                        if time.monotonic() - started > 45 or time.monotonic() - began > 90:
                            raise TimeoutError('Offline xperf report deadline exceeded')
                        _guard(out, 32 * 1024**2, 256 * 1024**2)
                        time.sleep(0.1)
                    _guard(out, 32 * 1024**2, 256 * 1024**2)
                    if child.returncode or not destination.is_file() or not destination.stat().st_size:
                        raise ValueError('Offline xperf report failed; see ' + name + '.log')
                finally:
                    if child.poll() is None:
                        child.kill()
                        child.wait()
            results.append(
                dict(
                    kind=name,
                    path=destination.name,
                    bytes=destination.stat().st_size,
                    seconds=round(time.monotonic() - started, 3),
                )
            )
        module_rows = []
        process_totals = {}
        target_modules = {}
        target_functions = {}
        target_pid = receipt.get('pid') if receipt else None
        with (out / 'cpu-profile.txt').open(encoding='utf-8-sig', errors='replace') as stream:
            for row in csv.reader(stream, skipinitialspace=True):
                if len(row) != 4:
                    continue
                match = re.fullmatch(r'\s*(.*?)\s*\(\s*(\d+)\s*\)\s*', row[0])
                if not match:
                    continue
                try:
                    weight = float(row[1])
                    usage = float(row[2])
                except ValueError:
                    continue
                if not weight >= 0 or not usage >= 0:
                    continue
                pid = int(match[2])
                process_name = match[1].strip()
                function = row[3].strip().replace('"', '')
                module = function.split('!', 1)[0]
                item = process_totals.setdefault(
                    pid, dict(pid=pid, process=process_name, weight=0, xperf_usage_percent=0)
                )
                item['weight'] += weight
                item['xperf_usage_percent'] += usage
                if target_pid == pid:
                    item = target_modules.setdefault(module, dict(module=module, weight=0, xperf_usage_percent=0))
                    item['weight'] += weight
                    item['xperf_usage_percent'] += usage
                    item = target_functions.setdefault(
                        function, dict(function=function, weight=0, xperf_usage_percent=0)
                    )
                    item['weight'] += weight
                    item['xperf_usage_percent'] += usage
        target_weight = sum(row['weight'] for row in target_modules.values())
        for row in [*target_modules.values(), *target_functions.values()]:
            row['target_sample_share_percent'] = round(row['weight'] / target_weight * 100, 3) if target_weight else 0
        cpu_summary = dict(
            schema='resource-native-performance-cpu-summary-v1',
            target_pid=target_pid,
            target_process=receipt.get('process') if receipt else None,
            target_weight=target_weight,
            target_modules=sorted(target_modules.values(), key=lambda row: -row['weight'])[:30],
            target_functions=sorted(target_functions.values(), key=lambda row: -row['weight'])[:30],
            processes=sorted(process_totals.values(), key=lambda row: -row['weight'])[:30],
            symbols_enabled=bool(symbols),
            weight_units='Native xperf Weight values, not assumed to be event counts',
            usage_scope='Native xperf Usage percentage; target_sample_share_percent is separately normalized within target process',
        )
        _atomic_json(out / 'cpu-summary.json', cpu_summary)
        if stack_min_hits:
            _atomic_json(out / 'sampled-stack-summary.json', _stack_html_summary(out / 'sampled-stacks.html'))
        final = source.stat()
        if (initial.st_size, initial.st_mtime_ns) != (final.st_size, final.st_mtime_ns):
            raise ValueError('Input ETL changed during read-only analysis')
        report = dict(
            schema='resource-native-performance-report-v1',
            passed=True,
            input=str(source),
            input_sha256=source_hash,
            input_bytes=initial.st_size,
            capture_receipt=str(path(capture_receipt)) if capture_receipt else None,
            target_pid=receipt.get('pid') if receipt else None,
            target_process=receipt.get('process') if receipt else None,
            reports=results,
            stack_minimum_inclusive_hits=stack_min_hits,
            cpu_summary='cpu-summary.json',
            target_modules=cpu_summary['target_modules'][:10],
            target_functions=cpu_summary['target_functions'][:15],
            seconds=round(time.monotonic() - began, 3),
            symbols_enabled=bool(symbols),
            local_symbol_directories=list(map(str, symbols)),
            symbol_servers_enabled=False,
            recording_started=False,
            engine_files_changed=False,
            antivirus_changed=False,
            scope='Offline installed xperf CPU process/module sample and utilization summaries. No online symbols, target execution, recording or engine edits.',
        )
        _atomic_json(out / 'report.json', report)
        return report
    except BaseException as error:
        _atomic_json(
            out / 'report.json',
            dict(
                schema='resource-native-performance-report-v1',
                passed=False,
                error=str(error),
                recording_started=False,
                engine_files_changed=False,
                antivirus_changed=False,
            ),
        )
        raise
