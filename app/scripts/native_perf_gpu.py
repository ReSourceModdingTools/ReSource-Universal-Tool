"""Offline, bounded DxgKrnl export using installed Windows ETL decoders."""

import argparse
import collections
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time
import re


def summarize_csv(file, pid):
    counts = collections.Counter()
    target = collections.Counter()
    schema_samples = {}
    presents = []
    times = []
    target_threads = collections.Counter()
    dma = []
    profiler = {}
    profiler_durations = collections.defaultdict(list)
    with Path(file).open(encoding='utf-8-sig', errors='replace', newline='') as stream:
        for index, row in enumerate(csv.reader(stream, skipinitialspace=True)):
            if index > 2000000:
                raise ValueError('GPU CSV row budget exceeded')
            if len(row) < 5 or not row[1].strip().isdigit():
                continue
            name = row[0].strip()
            t = int(row[1])
            times.append(t)
            counts[name] += 1
            match = re.search(r'\(\s*(\d+)\s*\)$', row[2])
            process = int(match[1]) if match else None
            fields = {}
            for value in row[9:]:
                if ' : ' in value:
                    key, value = value.split(' : ', 1)
                    fields[key] = value
            signature = (name, tuple(fields))
            if signature not in schema_samples:
                schema_samples[signature] = dict(event=name, fields=fields, process=row[2], timestamp_us=t)
            if '/DmaPacket/' in name:
                dma.append(dict(event=name, timestamp_us=t, fields=fields, process=row[2]))
            if process != pid:
                continue
            target[name] += 1
            target_threads[row[3]] += 1
            if name.endswith('/Present/win:Info'):
                presents.append(t)
            if '/Profiler/' in name:
                key = (row[3], fields.get('Function'))
                if name.endswith('/win:Start'):
                    profiler[key] = t
                elif name.endswith('/win:Stop') and key in profiler:
                    start = profiler.pop(key)
                    if start <= t:
                        profiler_durations[key[1]].append(t - start)

    def distribution(values):
        values = sorted(values)
        return (
            dict(
                count=len(values),
                minimum=min(values),
                maximum=max(values),
                median=values[len(values) // 2],
                mean=sum(values) / len(values),
                p95=values[min(len(values) - 1, int(len(values) * 0.95))],
            )
            if values
            else dict(count=0)
        )

    return dict(
        timestamp_units='microseconds as emitted by installed xperf dumper',
        event_time_range_us=[min(times), max(times)],
        event_counts=dict(counts),
        target_event_counts=dict(target),
        target_event_threads=dict(target_threads),
        target_present_times_us=presents,
        target_present_interval_us=distribution([b - a for a, b in zip(presents, presents[1:])]),
        profiler_call_durations_us={key: distribution(value) for key, value in profiler_durations.items()},
        event_schema_samples=list(schema_samples.values()),
        dma_events=dma,
        gpu_busy_available=False,
        gpu_busy_limitation='This export has no DmaPacket Stop events and no context/queue ownership rundown. DmaPacket Info fence notifications cannot be assumed to be GPU execution intervals.',
    )


DXG = '{802ec45a-1e99-4b83-9920-87c98277ba9d}'


def wpa_report(source, out):
    from native_perf_capture import _guard

    source = Path(source).resolve()
    out = Path(out).resolve()
    if not source.is_file() or source.suffix.lower() != '.etl' or source.stat().st_size > 1024**3:
        raise ValueError('Choose an existing bounded ETL')
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use fresh WPA output folder')
    exe = (
        Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        / 'Windows Kits/10/Windows Performance Toolkit/wpaexporter.exe'
    )
    if not exe.is_file():
        raise ValueError('Installed WPA exporter not found')
    out.mkdir()
    # Identifiers describe installed Windows GPU-table schema; no target code is loaded.
    profile = '''<WpaProfile xmlns="clr-namespace:Microsoft.Performance.Shell;assembly=Microsoft.Performance.Shell"><WpaProfile.Views><AnalysisView Name="ResourceGpu" IsSelected="True" IsVisible="True" xmlns="clr-namespace:Microsoft.Performance.Shell.Graphing;assembly=Microsoft.Performance.Shell"><AnalysisView.Title><ViewTitle Title="Offline GPU" xmlns="clr-namespace:Microsoft.Performance.Shell;assembly=Microsoft.Performance.Shell" /></AnalysisView.Title><Core4SummaryTableFillerGraphTreeItem ClsID="b859d131-dfb5-4605-be19-810b298b6975" xmlns="clr-namespace:Microsoft.Performance.Shell.Tables;assembly=Microsoft.Performance.Shell"><Core4SummaryTableFillerGraphTreeItem.HdvViewModelPreset><HdvViewModelPreset Name="ReSource GPU packets" GraphColumnCount="5" KeyColumnCount="1" LeftFrozenColumnCount="0" RightFrozenColumnCount="4" xmlns="clr-namespace:Microsoft.Performance.UI.DataEngine.ViewModelPresets;assembly=Microsoft.Performance.UI.DataEngine"><HdvViewModelPreset.ConfigurableColumns><HdvColumnViewModelPreset Guid="267ef702-7c6d-11e2-be78-b4b52fe06835" Name="Process" IsVisible="True"/><HdvColumnViewModelPreset Guid="267ef705-7c6d-11e2-be78-b4b52fe06835" Name="GPU Time" IsVisible="True" AggregationMode="Sum"/><HdvColumnViewModelPreset Guid="267ef708-7c6d-11e2-be78-b4b52fe06835" Name="Start Execution" IsVisible="True" AggregationMode="Min"/><HdvColumnViewModelPreset Guid="267ef709-7c6d-11e2-be78-b4b52fe06835" Name="Finished" IsVisible="True" AggregationMode="Max"/></HdvViewModelPreset.ConfigurableColumns></HdvViewModelPreset></Core4SummaryTableFillerGraphTreeItem.HdvViewModelPreset></Core4SummaryTableFillerGraphTreeItem></AnalysisView></WpaProfile.Views></WpaProfile>'''
    (out / 'gpu.wpaProfile').write_text(profile, encoding='utf-8')
    command = [str(exe), '-i', str(source), '-profile', str(out / 'gpu.wpaProfile'), '-outputfolder', str(out)]
    began = time.monotonic()
    with (out / 'export.log').open('xb') as log:
        child = subprocess.Popen(
            command,
            stdout=log,
            stderr=subprocess.STDOUT,
            env=dict(os.environ, _NT_SYMBOL_PATH='', _NT_ALT_SYMBOL_PATH=''),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        try:
            while child.poll() is None:
                _guard(out, 64 * 1024**2, 256 * 1024**2)
                if time.monotonic() - began > 60:
                    raise TimeoutError('Offline WPA GPU export exceeded60seconds')
                time.sleep(0.1)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    return dict(exit_code=child.returncode, output=str(out), seconds=round(time.monotonic() - began, 3))


def report(source, out, pid):
    from universal_pipeline import path
    from native_perf_capture import _find_wpr, _find_xperf, _guard, _atomic_json

    source = path(source)
    out = path(out)
    if source.suffix.lower() != '.etl' or not source.is_file() or not 4096 <= source.stat().st_size <= 1024**3:
        raise ValueError('Choose an existing4KiB..1GiB ETL')
    if type(pid) is not int or not 1 <= pid <= 0xFFFFFFFF:
        raise ValueError('Choose a target PID')
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use a fresh output folder')
    initial = source.stat()
    digest = hashlib.sha256()
    with source.open('rb') as stream:
        while block := stream.read(1024**2):
            digest.update(block)
    xperf = _find_xperf(_find_wpr(Path(os.environ['SystemRoot']) / 'System32'))
    out.mkdir()
    temporary = out / 'temp'
    temporary.mkdir()
    command = [
        str(xperf),
        '-i',
        str(source),
        '-o',
        str(out / 'dxg-events.csv'),
        '-a',
        'dumper',
        '-provider',
        DXG,
        '-add_fieldnames',
    ]
    environment = dict(os.environ, TEMP=str(temporary), TMP=str(temporary), _NT_SYMBOL_PATH='', _NT_ALT_SYMBOL_PATH='')
    began = time.monotonic()
    with (out / 'export.log').open('xb') as log:
        child = subprocess.Popen(
            command,
            stdout=log,
            stderr=subprocess.STDOUT,
            env=environment,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        try:
            while child.poll() is None:
                _guard(out, 128 * 1024**2, 256 * 1024**2)
                if time.monotonic() - began > 60:
                    raise TimeoutError('Offline GPU export exceeded60seconds')
                time.sleep(0.1)
            if child.returncode:
                raise ValueError('Installed xperf GPU export failed; see export.log')
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    _guard(out, 128 * 1024**2, 256 * 1024**2)
    counts = collections.Counter()
    samples = {}
    headers = []
    rows = 0
    with (out / 'dxg-events.csv').open(encoding='utf-8-sig', errors='replace', newline='') as stream:
        for row in csv.reader(stream, skipinitialspace=True):
            rows += 1
            if rows > 2000000:
                raise ValueError('GPU CSV row budget exceeded')
            if not row:
                continue
            name = row[0].strip()
            counts[name] += 1
            if len(samples.setdefault(name, [])) < 2:
                samples[name].append(row[:48])
            if rows <= 12:
                headers.append(row)
    if (source.stat().st_size, source.stat().st_mtime_ns) != (initial.st_size, initial.st_mtime_ns):
        raise ValueError('Input ETL changed during export')
    result = dict(
        schema='resource-native-gpu-offline-v1',
        input=str(source),
        input_sha256=digest.hexdigest(),
        target_pid=pid,
        export_command=command,
        rows=rows,
        event_counts=dict(counts),
        samples=samples,
        headers=headers,
        limitation='Raw native decoder event export; no GPU busy or bottleneck conclusion is inferred from event counts alone.',
        engine_files_changed=False,
        antivirus_changed=False,
    )
    _atomic_json(out / 'gpu-report.json', result)
    return dict(
        report=str(out / 'gpu-report.json'),
        rows=rows,
        event_types=len(counts),
        seconds=round(time.monotonic() - began, 3),
    )


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--pid', type=int, required=True)
    parser.add_argument('--summarize-export', action='store_true')
    parser.add_argument('--wpa-export', action='store_true')
    args = parser.parse_args(argv)
    if args.wpa_export:
        return wpa_report(args.input, args.out)
    if args.summarize_export:
        source = Path(args.input)
        prior = json.loads((source / 'gpu-report.json').read_text(encoding='utf-8'))
        if prior.get('schema') != 'resource-native-gpu-offline-v1' or prior.get('target_pid') != args.pid:
            raise ValueError('Export report PID/schema mismatch')
        result = summarize_csv(source / 'dxg-events.csv', args.pid)
        result.update(
            input_sha256=prior['input_sha256'], source_report=str(source / 'gpu-report.json'), target_pid=args.pid
        )
        from native_perf_capture import _atomic_json

        out = Path(args.out)
        if out.exists():
            raise ValueError('Summary must be fresh')
        _atomic_json(out, result)
        return dict(
            report=str(out),
            target_present_count=len(result['target_present_times_us']),
            gpu_busy_available=result['gpu_busy_available'],
        )
    result = report(args.input, args.out, args.pid)
    print(json.dumps(result))
    return result
