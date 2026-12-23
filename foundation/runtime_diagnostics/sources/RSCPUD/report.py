"""Summarize an RSCPUD capture locally; no symbol downloads or target access."""

import argparse, collections, html, json
from pathlib import Path

p = argparse.ArgumentParser()
p.add_argument('capture', type=Path)
a = p.parse_args()
d = a.capture
manifest = json.loads((d / 'manifest.json').read_text(encoding='utf-8'))


def records(name):
    # Streams one JSON object per non-empty line.
    with (d / name).open(encoding='utf-8') as source:
        for line in source:
            if line.strip():
                yield json.loads(line)


addresses = {x['id']: x for x in records('addresses.jsonl')}
threads = {}
sample_count = 0
total_pause = 0
longest_pause = 0
limited = 0
errors = collections.Counter()
hot = collections.Counter()
for s in records('samples.jsonl'):
    sample_count += 1
    for t in s['threads']:
        r = threads.setdefault(
            t['tid'], dict(tid=t['tid'], name=t.get('name', ''), samples=0, cpuDelta100ns=0, suspendedUs=0, errors=0)
        )
        r['samples'] += 1
        r['cpuDelta100ns'] += t.get('cpuDelta100ns', 0)
        r['suspendedUs'] += t.get('suspendedUs', 0)
        pause = t.get('suspendedUs', 0)
        total_pause += pause
        longest_pause = max(longest_pause, pause)
        limited += bool(t.get('unwindLimited'))
        error = t.get('error', 0)
        if error:
            errors[str(error)] += 1
            r['errors'] += 1
        if t.get('stack'):
            hot[t['stack'][0]] += 1
result = dict(
    manifest=manifest,
    samples=sample_count,
    threads=sorted(threads.values(), key=lambda x: x['cpuDelta100ns'], reverse=True),
    totalSuspensionUs=total_pause,
    longestSuspensionUs=longest_pause,
    unwindLimited=limited,
    errorCounts=dict(errors),
    sampledLeafAddresses=[dict(samples=n, **addresses.get(i, dict(id=i))) for i, n in hot.most_common(40)],
    limits=(
        'Leaf frequency includes blocked/waiting threads; it is not an on-CPU profiler. '
        'CPU deltas measure time between samples. Captures contain process addresses; keep local. '
        'No complete scheduler, allocation or lock ownership trace is claimed.'
    ),
)
(d / 'summary.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
esc = html.escape
rows = ''.join(
    '<tr><td>'
    + str(t['tid'])
    + '</td><td>'
    + esc(t['name'])
    + '</td><td>'
    + str(t['samples'])
    + '</td><td>'
    + f"{t['cpuDelta100ns']/10000:.3f}"
    + '</td><td>'
    + str(t['suspendedUs'])
    + '</td><td>'
    + str(t['errors'])
    + '</td></tr>'
    for t in result['threads']
)
(d / 'report.html').write_text(
    '<!doctype html><meta charset="utf-8"><title>RSCPUD capture</title><style>'
    'body{font:15px system-ui;background:#171c24;color:#eef;margin:32px}'
    'td,th{padding:8px;border-bottom:1px solid #445}table{border-collapse:collapse}'
    '</style><h1>RSCPUD CPU capture</h1><p>'
    + esc(result['limits'])
    + '</p><p>'
    + f"{sample_count} samples; {manifest['selectedFrames']} selected frame markers; "
    f"total observed suspension {total_pause} µs; longest {longest_pause} µs; {limited} limited stacks."
    + '</p><table><tr><th>TID</th><th>Name</th><th>Samples</th><th>CPU delta ms</th>'
    '<th>Suspended µs</th><th>Errors</th></tr>'
    + rows
    + '</table><p>See summary.json for sampled addresses and full metadata.</p>',
    encoding='utf-8',
)
print(
    json.dumps(
        {k: result[k] for k in ['samples', 'totalSuspensionUs', 'longestSuspensionUs', 'unwindLimited', 'errorCounts']},
        indent=2,
    )
)
