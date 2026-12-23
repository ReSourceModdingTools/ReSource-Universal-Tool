"""Original bounded offline Nsight export and read-only SQLite inspection."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import time


def _write(path, value):
    from native_perf_capture import _atomic_json

    _atomic_json(path, value)


def _connection(file):
    if not file.is_file() or file.stat().st_size > 1536 * 1024**2:
        raise ValueError('SQLite export missing or exceeds 1536MiB')
    connection = sqlite3.connect(file.resolve().as_uri() + '?mode=ro', uri=True)
    connection.execute('PRAGMA query_only=ON')
    connection.execute('PRAGMA trusted_schema=OFF')
    connection.execute('PRAGMA temp_store=MEMORY')
    return connection


def _json_value(value):
    if isinstance(value, bytes):
        return dict(blob_bytes=len(value), hex=value.hex())
    return value


def inspect(db, out):
    if out.exists():
        raise ValueError('Use fresh schema report')
    with _connection(db) as connection:
        rows = connection.execute("SELECT name,sql FROM sqlite_master WHERE type='table' ORDER BY name").fetchall()
        if len(rows) > 2048:
            raise ValueError('Schema table budget exceeded')
        tables = []
        for name, sql in rows:
            identifier = '"' + name.replace('"', '""') + '"'
            deadline = time.monotonic() + 3
            connection.set_progress_handler(lambda: time.monotonic() > deadline, 10000)
            columns = connection.execute('PRAGMA table_info(' + identifier + ')').fetchall()
            try:
                count = connection.execute('SELECT COUNT(*) FROM ' + identifier).fetchone()[0]
            except sqlite3.OperationalError:
                count = 'count deadline exceeded'
            connection.set_progress_handler(None, 0)
            samples = []
            if any(
                key in name.upper()
                for key in ('METRIC', 'GPU', 'DX11', 'WDDM', 'TARGET_INFO', 'META_DATA', 'DIAGNOSTIC')
            ):
                samples = [
                    [_json_value(v) for v in row]
                    for row in connection.execute(
                        'SELECT * FROM ' + identifier + ' LIMIT3'.replace('LIMIT3', 'LIMIT 3')
                    )
                ]
            tables.append(
                dict(
                    name=name,
                    sql=sql,
                    columns=[dict(name=row[1], type=row[2]) for row in columns],
                    rows=count,
                    samples=samples,
                )
            )
    result = dict(
        schema='resource-nsight-sqlite-schema-v1',
        sqlite=str(db),
        sqlite_bytes=db.stat().st_size,
        tables=tables,
        read_only=True,
    )
    _write(out, result)
    return dict(report=str(out), tables=len(tables))


def export(source, out):
    from native_nsight import find_nsys
    from native_perf_capture import _guard

    if not source.is_file() or source.suffix.lower() != '.nsys-rep' or source.stat().st_size > 512 * 1024**2:
        raise ValueError('Choose an existing Nsight report under512MiB')
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use fresh owned offline report folder')
    out.mkdir()
    (out / 'temp').mkdir()
    exe = find_nsys()
    destination = out / 'map-gpu.sqlite'
    command = [
        str(exe),
        'export',
        '--type=sqlite',
        '--force-overwrite=false',
        '--output=' + str(destination),
        str(source),
    ]
    began = time.monotonic()
    environment = dict(os.environ, TEMP=str(out / 'temp'), TMP=str(out / 'temp'))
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
                _guard(out, 1536 * 1024**2, 8 * 1024**3)
                if time.monotonic() - began > 120:
                    raise TimeoutError('Offline Nsight export exceeded120seconds')
                time.sleep(0.1)
            if child.returncode:
                raise ValueError('Offline Nsight export failed; see export.log')
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    _guard(out, 1536 * 1024**2, 8 * 1024**3)
    digest = hashlib.sha256()
    with source.open('rb') as stream:
        while chunk := stream.read(1024**2):
            digest.update(chunk)
    receipt = dict(
        schema='resource-nsight-offline-export-v1',
        source=str(source),
        source_sha256=digest.hexdigest(),
        source_bytes=source.stat().st_size,
        command=command,
        sqlite=str(destination),
        sqlite_bytes=destination.stat().st_size,
        seconds=round(time.monotonic() - began, 3),
        recording_started=False,
        engine_files_changed=False,
        antivirus_changed=False,
    )
    _write(out / 'export.json', receipt)
    inspect(destination, out / 'schema.json')
    return receipt


def query(db, sql_file, out):
    if out.exists() or sql_file.stat().st_size > 32768:
        raise ValueError('Use a fresh query report and<=32KiB SELECT SQL')
    sql = sql_file.read_text(encoding='utf-8-sig')
    deadline = time.monotonic() + 30
    with _connection(db) as connection:
        allowed = {sqlite3.SQLITE_SELECT, sqlite3.SQLITE_READ, sqlite3.SQLITE_FUNCTION, sqlite3.SQLITE_RECURSIVE}
        connection.set_authorizer(lambda action, *args: sqlite3.SQLITE_OK if action in allowed else sqlite3.SQLITE_DENY)
        connection.set_progress_handler(lambda: time.monotonic() > deadline, 10000)
        cursor = connection.execute(sql)
        rows = cursor.fetchmany(100001)
        if len(rows) > 100000:
            raise ValueError('Query output exceeds 100000rows; aggregate instead')
        result = dict(
            schema='resource-nsight-offline-query-v1',
            sqlite=str(db),
            sql=sql,
            columns=[row[0] for row in cursor.description],
            rows=[[_json_value(v) for v in row] for row in rows],
            read_only=True,
        )
    if len(json.dumps(result)) > 32 * 1024**2:
        raise ValueError('Query output exceeds 32MiB')
    _write(out, result)
    return dict(report=str(out), rows=len(rows))


def queue_stats(db, out):
    from native_nsight import find_nsys
    from native_perf_capture import _guard

    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use fresh owned stats folder')
    if not db.is_file():
        raise ValueError('Existing SQLite export is required; no automatic re-export')
    out.mkdir()
    (out / 'temp').mkdir()
    command = [
        str(find_nsys()),
        'stats',
        '--report=wddm_queue_sum',
        '--format=json',
        '--output=' + str(out / 'queues'),
        str(db),
    ]
    began = time.monotonic()
    with (out / 'stats.log').open('xb') as log:
        child = subprocess.Popen(
            command,
            stdout=log,
            stderr=subprocess.STDOUT,
            env=dict(os.environ, TEMP=str(out / 'temp'), TMP=str(out / 'temp')),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        try:
            while child.poll() is None:
                _guard(out, 16 * 1024**2, 8 * 1024**3)
                if time.monotonic() - began > 60:
                    raise TimeoutError('Bounded offline queue stats exceeded60seconds')
                time.sleep(0.1)
            if child.returncode:
                raise ValueError('Installed queue summary failed; see stats.log')
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    return dict(output=str(out), files=[str(p) for p in out.glob('*.json')], seconds=round(time.monotonic() - began, 3))


def summarize(folder, pid, out=None):
    def read(name):
        return json.loads((folder / name).read_text(encoding='utf-8-sig'))

    export_receipt = read('export.json')
    metrics = read('metrics.json')
    waits = read('present-waits.json')
    frames = read('present-intervals.json')
    named_metrics = [dict(zip(metrics['columns'], row)) for row in metrics['rows']]
    selected = [
        row
        for row in named_metrics
        if row['metricName']
        in {
            'GR Active [Throughput %]',
            'SMs Active [Throughput %]',
            'SM Issue [Throughput %]',
            'Vertex/Tess/Geometry Warps in Flight [Throughput %]',
            'Pixel Warps in Flight [Throughput %]',
            'Compute Warps in Flight [Throughput %]',
            'DRAM Read Bandwidth [Throughput %]',
            'DRAM Write Bandwidth [Throughput %]',
        }
    ]
    if not selected:
        raise ValueError(
            'No recognized activity metrics in selected aggregate receipt; inspect native metric names instead'
        )
    schema = read('schema.json')
    devices = []
    for table in schema['tables']:
        if table['name'] == 'TARGET_INFO_GPU':
            fields = [column['name'] for column in table['columns']]
            devices = [dict(zip(fields, row)) for row in table['samples']]
    queues = read('queue-stats/queues_wddm_queue_sum.json')
    unique = {}
    for row in queues:
        if row.get('PID') == pid:
            key = (row['Context'], row['Q Type'], row['Engine'], row['Node Ord'])
            if key in unique and unique[key] != row:
                raise ValueError('Conflicting duplicate queue summary')
            unique[key] = row
    result = dict(
        schema='resource-nsight-render-bottleneck-facts-v1',
        source=export_receipt['source'],
        source_sha256=export_receipt['source_sha256'],
        target_pid=pid,
        measured_metric_window_ns=[min(row['first_ns'] for row in selected), max(row['last_ns'] for row in selected)],
        device_metadata=devices,
        gpu_metrics=selected,
        target_present_intervals=[dict(zip(frames['columns'], row)) for row in frames['rows']],
        target_present_call_durations=[dict(zip(waits['columns'], row)) for row in waits['rows']],
        target_queue_summaries=list(unique.values()),
        queue_semantics='Queue utilization is percent of time with outstanding work, not exclusive GPU execution time. Native summary repeated identical context rows; these were deduplicated without summing.',
        inference='Sustained graphics/pixel-stage activity combined with nearly whole-frame Present calls supports GPU-side rendering backpressure. Exact draw, shader or overdraw cost cannot be uniquely assigned from this report.',
        limitations=[
            'GPU metrics are device-wide, not exclusive to the target process. Other applications submitted GPU work during capture.',
            'Pixel warps in flight is an activity/occupancy metric, not a percent of frame time.',
            'No injected DX11 draw-call event tables were present in this export; DXGI Present events were available.',
            'Raw diagnostic messages remain in diagnostics.json.',
            'SQLite is a reproducible intermediate; the compressed source report and bounded aggregate/query receipts are retained.',
        ],
        live_profiling_started=False,
        engine_files_changed=False,
        antivirus_changed=False,
    )
    destination = out or folder / 'bottleneck-facts.json'
    if destination.exists():
        raise ValueError('Summary must be fresh')
    _write(destination, result)
    return dict(report=str(destination), draw_call_attribution_available=False)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='action', required=True)
    e = sub.add_parser('export')
    e.add_argument('--input', required=True)
    e.add_argument('--out', required=True)
    i = sub.add_parser('inspect')
    i.add_argument('--db', required=True)
    i.add_argument('--out', required=True)
    q = sub.add_parser('query')
    q.add_argument('--db', required=True)
    q.add_argument('--sql', required=True)
    q.add_argument('--out', required=True)
    s = sub.add_parser('queue-stats')
    s.add_argument('--db', required=True)
    s.add_argument('--out', required=True)
    s = sub.add_parser('summarize')
    s.add_argument('--folder', required=True)
    s.add_argument('--pid', type=int, required=True)
    s.add_argument('--out')
    a = p.parse_args(argv)
    if a.action == 'summarize':
        return summarize(Path(a.folder), a.pid, Path(a.out) if a.out else None)
    if a.action == 'export':
        return export(Path(a.input), Path(a.out))
    if a.action == 'inspect':
        return inspect(Path(a.db), Path(a.out))
    if a.action == 'queue-stats':
        return queue_stats(Path(a.db), Path(a.out))
    return query(Path(a.db), Path(a.sql), Path(a.out))
