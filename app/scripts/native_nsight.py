"""Original manual Nsight Systems adapter. Never installs or changes settings."""

import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import uuid

DOCS = 'https://docs.nvidia.com/nsight-systems/UserGuide/'
DOWNLOAD = 'https://developer.nvidia.com/nsight-systems'


def find_nsys(explicit=None):
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    if os.environ.get('RESOURCE_NSYS'):
        candidates.append(Path(os.environ['RESOURCE_NSYS']))
    installed = Path(os.environ.get('ProgramFiles', 'C:/Program Files')) / 'NVIDIA Corporation'
    if installed.is_dir():
        candidates.extend(sorted(installed.glob('Nsight Systems */target-windows-x64/nsys.exe'), reverse=True))
    found = shutil.which('nsys.exe')
    if found:
        candidates.append(Path(found))
    for candidate in candidates:
        if candidate.name.lower() == 'nsys.exe' and candidate.is_file():
            return candidate.resolve()
    raise ValueError(
        'Nsight Systems CLI not found. Install from '
        + DOWNLOAD
        + ' or set RESOURCE_NSYS to its nsys.exe path. Nothing was downloaded or installed.'
    )


def _query(exe, args, out, name, environment):
    file = out / (name + '.txt')
    with file.open('xb') as log:
        child = subprocess.Popen(
            [str(exe), *args],
            stdout=log,
            stderr=subprocess.STDOUT,
            env=environment,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        began = time.monotonic()
        try:
            while child.poll() is None:
                if time.monotonic() - began > 20 or file.stat().st_size > 2 * 1024**2:
                    raise TimeoutError('Nsight help query exceeded20seconds/2MiB: ' + name)
                time.sleep(0.1)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    return child.returncode, file.read_text(encoding='utf-8-sig', errors='replace')


def _status(out, phase, message, **values):
    from native_perf_capture import _atomic_json

    result = dict(schema='resource-nsight-status-v1', phase=phase, message=message, **values)
    _atomic_json(out / 'status.json', result)


def preflight(out, explicit=None, *, metrics=True):
    from universal_pipeline import path
    from native_perf_capture import _atomic_json

    if os.name != 'nt':
        raise ValueError('This adapter uses the Windows Nsight Systems CLI')
    out = path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use a fresh Nsight output folder under an existing parent')
    out.mkdir()
    (out / 'temp').mkdir()
    environment = dict(os.environ, TEMP=str(out / 'temp'), TMP=str(out / 'temp'))
    _status(
        out,
        'preflight',
        'Checking installed Nsight version and local CLI help. No recording has started.',
        terminal=False,
    )
    try:
        exe = find_nsys(explicit)
        code, version = _query(exe, ['--version'], out, 'nsight-version', environment)
        if code:
            raise ValueError('Installed Nsight version query failed; see nsight-version.txt')
        code, help_text = _query(exe, ['profile', '--help'], out, 'nsight-profile-help', environment)
        if code:
            raise ValueError('Installed Nsight profile help failed')
        required = [
            '--trace=',
            '--system-wide=',
            '--delay=',
            '--duration=',
            '--stop-on-exit=',
            '--kill=',
            '--output=',
            '--force-overwrite=',
            '--session-new=',
            '--sample=',
            '--cpuctxsw=',
            '--wddm-additional-events=',
            '--wddm-memory-trace=',
            '--wddm-backtraces=',
            '--retain-etw-files=',
        ]
        missing = [flag for flag in required if flag not in help_text]
        trace = re.search(r'(?m)^\s*(?:-t,\s*)?--trace=(.*?)(?=\n\s*--|\n\s*-[A-Za-z],|\Z)', help_text, re.S)
        if missing or trace is None or any(token not in trace[0] for token in ("'dx11'", "'wddm'")):
            raise ValueError(
                'Installed profile help does not verify required Windows DX11/WDDM options: ' + ','.join(missing)
            )
        code, stop_help = _query(exe, ['stop', '--help'], out, 'nsight-stop-help', environment)
        if code or '--session=' not in stop_help:
            raise ValueError('Installed help cannot verify stopping this runner\'s unique session')
        code, shutdown_help = _query(exe, ['shutdown', '--help'], out, 'nsight-shutdown-help', environment)
        if code or '--session=' not in shutdown_help:
            raise ValueError('Installed help cannot verify shutting down this runner\'s unique session')
        metrics_enabled = False
        metrics_warning = 'GPU metrics not requested.'
        if metrics and '--gpu-metrics-devices=' in help_text:
            code, metric_help = _query(
                exe, ['profile', '--gpu-metrics-devices=help'], out, 'nsight-gpu-devices', environment
            )
            metrics_enabled = code == 0 and bool(re.search(r'(?m)^\s*\d+\s*:', metric_help))
            metrics_warning = (
                ''
                if metrics_enabled
                else 'GPU metric enumeration unavailable; see nsight-gpu-devices.txt. DX11/WDDM capture remains available. No permission/counter settings were changed.'
            )
        result = dict(
            schema='resource-nsight-preflight-v1',
            passed=True,
            nsys=str(exe),
            version=version.strip(),
            profile_help_sha256=hashlib.sha256(help_text.encode()).hexdigest(),
            gpu_metrics_enabled=metrics_enabled,
            gpu_metrics_warning=metrics_warning,
            administrator=bool(ctypes.windll.shell32.IsUserAnAdmin()),
            docs=DOCS,
            recording_started=False,
            capture_live_validated=False,
            engine_files_changed=False,
            antivirus_changed=False,
        )
        _atomic_json(out / 'preflight.json', result)
        _status(
            out, 'preflight-passed', 'Installed CLI options verified; no recording started.', terminal=True, passed=True
        )
        return result, out, environment
    except BaseException as error:
        _status(out, 'failed', str(error), terminal=True, passed=False)
        raise


def _cancel(exe, session, out, environment):
    # Never stop other sessions and never terminate the game or process tree.
    result = {}
    for action in ('stop', 'shutdown'):
        try:
            args = [action, '--session=' + session]
            if action == 'shutdown':
                args.append('--kill=false')
            code, text = _query(exe, args, out, 'cancel-' + action, environment)
            result[action] = dict(code=code, log=text[-2048:])
            if code == 0:
                break
        except Exception as error:
            result[action] = dict(error=str(error))
    return result


def capture(
    out, explicit=None, *, allow_recording=False, seconds=10, metrics=True, max_volume_mib=1024, min_free_gib=8
):
    from native_perf_capture import _atomic_json, _guard, _process_pid

    if not allow_recording:
        raise ValueError('Manual capture requires --allow-recording; preflight alone never records')
    if type(seconds) is not int or not 8 <= seconds <= 10:
        raise ValueError('Choose an8..10second capture')
    if (
        type(max_volume_mib) is not int
        or not 256 <= max_volume_mib <= 2048
        or type(min_free_gib) is not int
        or not 4 <= min_free_gib <= 64
    ):
        raise ValueError('Choose256..2048MiB owned-volume guard and4..64GiB free reserve')
    result, out, environment = preflight(out, explicit, metrics=metrics)
    if not result['administrator']:
        _status(
            out,
            'failed',
            'Right-click the runner and choose Run as administrator. No recording started.',
            terminal=True,
            passed=False,
        )
        raise ValueError('Windows Nsight CLI requires an administrator console; this runner never elevates itself')
    try:
        target_pid = _process_pid(Path(os.environ['SystemRoot']) / 'System32', 'r5apex.exe')
    except Exception as error:
        _status(out, 'failed', str(error), terminal=True, passed=False)
        raise
    exe = Path(result['nsys'])
    session = 'ReSourceNsight_' + uuid.uuid4().hex
    report = out / 'map-gpu'
    maximum = max_volume_mib * 1024**2
    reserve = min_free_gib * 1024**3
    _guard(out, maximum, reserve)
    command = [
        str(exe),
        'profile',
        '--session-new=' + session,
        '--trace=dx11,wddm',
        '--system-wide=true',
        '--delay=5',
        '--duration=' + str(seconds),
        '--stop-on-exit=false',
        '--kill=false',
        '--sample=none',
        '--cpuctxsw=none',
        '--wddm-additional-events=true',
        '--wddm-memory-trace=false',
        '--wddm-backtraces=false',
        '--retain-etw-files=false',
        '--force-overwrite=false',
        '--output=' + str(report),
    ]
    if result['gpu_metrics_enabled']:
        command.append('--gpu-metrics-devices=all')
    _atomic_json(
        out / 'command.json',
        dict(
            command=command,
            session=session,
            requested_seconds=seconds,
            launches_game=False,
            system_wide_api_hooks=True,
            target_process='r5apex.exe',
            target_pid=target_pid,
            disk_guard='Monitored owned folder only; not a hard quota. Nsight/system temporary allocations may be outside it.',
        ),
    )
    cancellation = None
    child = None
    began = time.monotonic()
    try:
        _status(
            out,
            'starting',
            'Starting Nsight. Focus the already-loaded game now; automatic capture follows a five-second delay. No F12 needed.',
            terminal=False,
            session=session,
            requested_seconds=seconds,
        )
        with (out / 'nsight-capture.log').open('xb') as log:
            child = subprocess.Popen(
                command,
                stdout=log,
                stderr=subprocess.STDOUT,
                env=environment,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
            _status(
                out,
                'waiting-for-start',
                'Focus the game now. Waiting for Nsight to confirm the timed recording; no F12 needed.',
                terminal=False,
                session=session,
                requested_seconds=seconds,
            )
            last_native_line = None
            collection_confirmed = False
            while child.poll() is None:
                _guard(out, maximum, reserve)
                # Relay the installed Nsight version's own progress. Do not
                # require an optional callback API to expose collection/save.
                live_log = out / 'nsight-capture.log'
                with live_log.open('rb') as live:
                    live.seek(max(0, live_log.stat().st_size - 8192))
                    native_text = live.read(8192).decode(errors='replace')
                native_lines = [line.strip() for line in native_text.replace('\r', '\n').splitlines() if line.strip()]
                if 'Collecting data' in native_text:
                    collection_confirmed = True
                if native_lines:
                    native_line = native_lines[-1]
                    if native_line != last_native_line:
                        if 'Generating ' in native_text or '.nsys-rep' in native_line:
                            _status(out, 'saving', 'Nsight: ' + native_line, terminal=False, session=session)
                        elif 'Collecting data' in native_text:
                            _status(
                                out,
                                'recording',
                                'Nsight: ' + native_line,
                                terminal=False,
                                session=session,
                                recording_start_confirmed=True,
                            )
                        last_native_line = native_line
                if time.monotonic() - began > 300:
                    raise TimeoutError('Five-minute arming/save deadline reached; stopping this Nsight session only')
                time.sleep(0.25)
        files = [dict(path=str(p), bytes=p.stat().st_size) for p in out.glob('*.nsys-rep') if p.is_file()]
        passed = child.returncode == 0 and any(row['bytes'] > 4096 for row in files)
        failure = ''
        if not passed:
            log_path = out / 'nsight-capture.log'
            with log_path.open('rb') as stream:
                stream.seek(max(0, log_path.stat().st_size - 8192))
                lines = stream.read(8192).decode(errors='replace').splitlines()
            failure = next(
                (line.strip() for line in lines if line.lstrip().lower().startswith('error:')),
                'Nsight exited without a saved report; see nsight-capture.log.',
            )
        summary = dict(
            schema='resource-nsight-capture-v1',
            passed=passed,
            exit_code=child.returncode,
            session=session,
            requested_seconds=seconds,
            wall_seconds=round(time.monotonic() - began, 3),
            reports=files,
            output=str(out),
            target_pid=target_pid,
            target_process='r5apex.exe',
            recording_start_confirmed=collection_confirmed,
            gpu_metrics_requested=result['gpu_metrics_enabled'],
            gpu_metrics_warning=result['gpu_metrics_warning'],
            saved_report_is_not_coverage_proof=True,
            coverage='Open report Diagnostics Summary and verify DX11/WDDM events and target PID before attributing a bottleneck.',
            launches_game=False,
            engine_files_changed=False,
            antivirus_changed=False,
            disk_guard_mib=max_volume_mib,
            minimum_free_gib=min_free_gib,
            hard_disk_cap=False,
        )
        if failure:
            summary['error'] = failure
        _atomic_json(out / 'capture.json', summary)
        _status(
            out,
            'completed' if passed else 'failed',
            'Nsight report saved; inspect GPU/event coverage.' if passed else failure,
            terminal=True,
            passed=passed,
        )
        return summary
    except BaseException as error:
        if child is not None and child.poll() is None:
            cancellation = _cancel(exe, session, out, environment)
        _atomic_json(
            out / 'capture.json',
            dict(
                schema='resource-nsight-capture-v1',
                passed=False,
                error=str(error),
                cancellation=cancellation,
                session=session,
                engine_files_changed=False,
                antivirus_changed=False,
            ),
        )
        _status(out, 'failed', str(error), terminal=True, passed=False)
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    for action in ('preflight', 'capture'):
        p = sub.add_parser(action)
        p.add_argument('--out', required=True)
        p.add_argument('--nsys')
        p.add_argument('--no-gpu-metrics', action='store_true')
        if action == 'capture':
            p.add_argument('--allow-recording', action='store_true')
            p.add_argument('--seconds', type=int, default=10)
            p.add_argument('--max-volume-mib', type=int, default=1024)
            p.add_argument('--min-free-gib', type=int, default=8)
    a = parser.parse_args(argv)
    if a.action == 'preflight':
        return preflight(a.out, a.nsys, metrics=not a.no_gpu_metrics)[0]
    return capture(
        a.out,
        a.nsys,
        allow_recording=a.allow_recording,
        seconds=a.seconds,
        metrics=not a.no_gpu_metrics,
        max_volume_mib=a.max_volume_mib,
        min_free_gib=a.min_free_gib,
    )
