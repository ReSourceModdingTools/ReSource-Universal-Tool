"""Original vendor-neutral GPU execution capture; recording requires explicit opt-in.

Installed WPR and DxgKrnl manifests supply provider identity/keyword evidence.
Only our fixed 128 MiB memory profile is started, never the multi-GiB stock one.
"""

import argparse
import collections
import csv
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import xml.etree.ElementTree as ET


def _tool_timeout():
    # universal-settings.json subprocessTimeoutSeconds (None: wait for the tool).
    from universal_worker import settings

    return settings().get('subprocessTimeoutSeconds')


DXG = '802ec45a-1e99-4b83-9920-87c98277ba9d'
PROFILE_NAME = 'ReSourceGpuExecution'
REQUIRED_KEYWORDS = ('Base', 'Resource', 'LongHaul', 'GPUScheduler', 'HardwareSchedulingLog')


def _xml(data):
    if len(data) > 1024 * 1024 or b'<!DOCTYPE' in data.upper() or b'<!ENTITY' in data.upper():
        raise ValueError('Installed provider/profile metadata exceeds the safe XML profile')
    return ET.fromstring(data)


def profile_from_metadata(stock_xml, manifest_xml):
    stock = _xml(stock_xml)
    manifest = _xml(manifest_xml)
    provider = next((e for e in stock.iter('EventProvider') if e.get('Name', '').strip('{}').lower() == DXG), None)
    if provider is None or provider.get('Level') != '5':
        raise ValueError('Installed GPU.light has no admitted DxgKrnl level5 provider')
    stock_mask = 0
    for row in provider.findall('./Keywords/Keyword'):
        stock_mask |= int(row.attrib['Value'], 0)
    keywords = {
        e.get('name'): int(e.attrib['mask'], 16) for e in manifest.iter() if e.tag.rsplit('}', 1)[-1] == 'keyword'
    }
    tasks = {e.get('name'): e.get('value') for e in manifest.iter() if e.tag.rsplit('}', 1)[-1] == 'task'}
    if any(name not in keywords for name in REQUIRED_KEYWORDS) or any(
        name not in tasks for name in ('DmaPacket', 'Context', 'HwQueue')
    ):
        raise ValueError('Installed DxgKrnl lacks required GPU execution/ownership schema; no recording started')
    events = [e for e in manifest.iter() if e.tag.rsplit('}', 1)[-1] == 'event']
    dma = [e.attrib for e in events if e.get('task') == tasks['DmaPacket'] and e.get('opcode') in ('1', '2')]
    if {r['opcode'] for r in dma} != {'1', '2'}:
        raise ValueError('Installed schema has no DmaPacket execution start/stop pair')
    mask = stock_mask
    for name in REQUIRED_KEYWORDS:
        mask |= keywords[name]
    if not 0 < mask < 2**32:
        raise ValueError('Installed DxgKrnl keyword mask is outside bounded low32 profile')
    # 16 MiB process/loader metadata +112 MiB GPU events; no CPU sampled stacks
    # or per-event GPU call stacks. Rundown on save survives circular wrapping.
    text = f'''<?xml version="1.0" encoding="utf-8"?>
<WindowsPerformanceRecorder Version="1.0"><Profiles>
<SystemCollector Id="GpuProcess" Name="ReSource GPU process metadata"><BufferSize Value="256"/><Buffers Value="64"/></SystemCollector>
<EventCollector Id="GpuExecution" Name="ReSource GPU execution"><BufferSize Value="256"/><Buffers Value="448"/></EventCollector>
<SystemProvider Id="GpuProcessProvider"><Keywords><Keyword Value="ProcessThread"/><Keyword Value="Loader"/></Keywords></SystemProvider>
<EventProvider Id="GpuDxg" Name="{DXG}" Level="5" NonPagedMemory="true" Strict="true"><Keywords><Keyword Value="{hex(mask)}"/></Keywords><CaptureStateOnStart Timeout="10"><Keyword Value="{hex(mask)}"/></CaptureStateOnStart><CaptureStateOnSave Timeout="10"><Keyword Value="{hex(mask)}"/></CaptureStateOnSave></EventProvider>
<Profile Id="{PROFILE_NAME}.Light.Memory" Name="{PROFILE_NAME}" Description="Bounded GPU execution and ownership; no CPU stacks" LoggingMode="Memory" DetailLevel="Light"><Collectors><SystemCollectorId Value="GpuProcess"><SystemProviderId Value="GpuProcessProvider"/></SystemCollectorId><EventCollectorId Value="GpuExecution"><EventProviders><EventProviderId Value="GpuDxg"/></EventProviders></EventCollectorId></Collectors></Profile>
</Profiles></WindowsPerformanceRecorder>'''
    parsed = _xml(text.encode())
    collectors = [*parsed.findall('./Profiles/SystemCollector'), *parsed.findall('./Profiles/EventCollector')]
    if (
        sum(int(e.find('BufferSize').get('Value')) * int(e.find('Buffers').get('Value')) for e in collectors)
        != 128 * 1024
    ):
        raise ValueError('GPU buffer profile exceeds exactly128MiB')
    facts = dict(
        schema='resource-gpu-capture-profile-v1',
        stock_profile_sha256=hashlib.sha256(stock_xml).hexdigest(),
        provider_manifest_sha256=hashlib.sha256(manifest_xml).hexdigest(),
        stock_keywords=hex(stock_mask),
        execution_keywords=hex(mask),
        added_keywords={name: hex(keywords[name]) for name in REQUIRED_KEYWORDS},
        stock_stack=provider.get('Stack'),
        stock_strict=provider.get('Strict'),
        stock_rundown=(
            provider.find('CaptureStateOnStart').attrib if provider.find('CaptureStateOnStart') is not None else None
        ),
        dma_execution_events=dma,
        buffer_mib=128,
        gpu_buffer_mib=112,
        process_buffer_mib=16,
        uses_stock_buffer_sizes=False,
        gpu_stacks=False,
        cpu_stacks=False,
        recording_started=False,
    )
    return text, facts


def prepare_profile(out, wpr, system):
    stock = out / 'installed-gpu-light.wprp'
    if stock.exists():
        raise ValueError('GPU profile metadata output must be fresh')
    result = subprocess.run(
        [str(wpr), '-exportprofile', 'GPU.light', str(stock)],
        capture_output=True,
        timeout=_tool_timeout(),
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode or not stock.is_file() or stock.stat().st_size > 1024 * 1024:
        raise ValueError('Cannot export installed GPU.light metadata; no recording started')
    metadata = subprocess.run(
        [str(system / 'wevtutil.exe'), 'gp', 'Microsoft-Windows-DxgKrnl', '/ge:true', '/f:xml'],
        capture_output=True,
        timeout=_tool_timeout(),
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if metadata.returncode:
        raise ValueError('Cannot inspect installed DxgKrnl manifest; no recording started')
    text, facts = profile_from_metadata(stock.read_bytes(), metadata.stdout)
    from native_perf_capture import _atomic_json

    _atomic_json(out / 'gpu-profile-evidence.json', facts)
    return PROFILE_NAME, text


def execution_coverage(csv_path, pid):
    path = Path(csv_path)
    if path.stat().st_size > 128 * 1024**2:
        raise ValueError('GPU event readback exceeds 128MiB metadata budget')
    counts = collections.Counter()
    ownership = []
    rows = 0
    with path.open(encoding='utf-8-sig', errors='replace', newline='') as stream:
        for row in csv.reader(stream, skipinitialspace=True):
            rows += 1
            if rows > 2000000:
                raise ValueError('GPU event readback exceeds 2M rows')
            if len(row) < 5 or not row[1].strip().isdigit():
                continue
            event = row[0].strip()
            if len(counts) > 1024:
                raise ValueError('GPU event schema count exceeds 1024')
            counts[event] += 1
            if any('/' + task + '/' in event for task in ('Context', 'HwQueue', 'Device')) and len(ownership) < 24:
                fields = {}
                for value in row[9:]:
                    if ' : ' in value:
                        name, value = value.split(' : ', 1)
                        fields[name] = value
                ownership.append(dict(event=event, process=row[2], fields=fields))

    def count(task, opcodes):
        return sum(
            n for event, n in counts.items() if '/' + task + '/' in event and event.rsplit('/', 1)[-1] in opcodes
        )

    starts = count('DmaPacket', ('win:Start', 'Start'))
    stops = count('DmaPacket', ('win:Stop', 'Stop'))
    context = count('Context', ('win:Start', 'win:DC_Start', 'win:DCStart', 'Start', 'DCStart', 'DC_Start'))
    queues = count('HwQueue', ('win:Start', 'win:DC_Start', 'win:DCStart', 'Start', 'DCStart', 'DC_Start'))
    # Event coverage is distinct from a resolved context->target-process map.
    # Raw ownership fields remain uninterpreted until the actual schema is read.
    return dict(
        schema='resource-gpu-execution-coverage-v1',
        target_pid=pid,
        rows=rows,
        dma_execution_starts=starts,
        dma_execution_stops=stops,
        context_ownership_records=context,
        hwqueue_ownership_records=queues,
        execution_coverage_verified=bool(starts and stops and (context or queues)),
        event_counts=dict(counts),
        ownership_schema_samples=ownership,
        gpu_busy_available=False,
        target_gpu_time_available=False,
        limitation='Execution and ownership event presence only. Context/device ownership linkage, packet pairing, scheduling overlap, lost events and target GPU time still need offline native analysis; no busy percentage inferred.',
    )


def verify_saved_capture(trace, out, pid, run, xperf):
    destination = out / 'gpu-events.csv'
    from native_perf_capture import _atomic_json

    try:
        result = run(
            ['-i', trace, '-o', destination, '-a', 'dumper', '-provider', '{' + DXG + '}', '-add_fieldnames'],
            executable=xperf,
        )
        if result['code'] or not destination.is_file():
            raise ValueError('GPU ETL event decoder failed')
        result = execution_coverage(destination, pid)
        _atomic_json(out / 'gpu-execution-coverage.json', result)
        return result
    finally:
        if destination.exists():
            value = destination.lstat()
            if stat.S_ISREG(value.st_mode) and not getattr(value, 'st_file_attributes', 0) & 0x400:
                destination.unlink()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--process', default='r5apex.exe')
    parser.add_argument('--out', required=True)
    parser.add_argument('--seconds', type=int, default=10)
    parser.add_argument('--max-volume-mib', type=int, default=512)
    parser.add_argument('--min-free-gib', type=int, default=4)
    parser.add_argument('--allow-recording', action='store_true')
    parser.add_argument('--describe-profile', action='store_true')
    args = parser.parse_args(argv)
    if args.describe_profile:
        from native_perf_capture import _find_wpr, _atomic_json

        system = Path(os.environ['SystemRoot']) / 'System32'
        out = Path(args.out)
        if out.exists() or not out.parent.is_dir():
            raise ValueError('Profile description requires a fresh output folder')
        out.mkdir()
        name, text = prepare_profile(out, _find_wpr(system), system)
        (out / 'bounded-gpu-profile.wprp').write_text(text, encoding='utf-8')
        print(json.dumps(dict(profile=name, recording_started=False, output=str(out))))
        return 0
    if not 8 <= args.seconds <= 10 or args.max_volume_mib != 512 or args.min_free_gib < 4:
        raise ValueError('GPU execution capture requires8..10seconds,512MiB owned limit and at least4GiB reserve')
    from native_perf_capture import capture

    report = capture(
        args.process,
        args.out,
        args.seconds,
        args.allow_recording,
        max_volume_mib=args.max_volume_mib,
        min_free_gib=args.min_free_gib,
        _profile_kind='gpu-execution-v1',
    )
    print(json.dumps(report))
    return 0 if report.get('gpu_execution_coverage_verified') else 2


if __name__ == '__main__':
    raise SystemExit(main())
