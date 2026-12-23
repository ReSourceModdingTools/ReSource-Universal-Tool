"""Prepare an original qrenderdoc shell report script; never run replay here."""

import argparse
import hashlib
import json
from pathlib import Path


def prepare(out, max_draws=2000, gpu_timings=False):
    from universal_pipeline import path

    out = path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Choose a fresh output directory with an existing parent')
    if not 1 <= max_draws <= 5000:
        raise ValueError('max-draws must be1..5000')
    source = (Path(__file__).resolve().parents[2] / 'foundation/scripts/renderdoc_draw_report.py')
    code = source.read_text(encoding='utf-8')
    compile(code, str(source), 'exec')
    out.mkdir()
    report = out / 'draw-report.json'
    script = out / 'export-draw-report.py'
    invocation = (
        '\nexport_draw_report(pyrenderdoc, '
        + repr(str(report))
        + ', max_draws='
        + str(max_draws)
        + ', gpu_timings='
        + repr(bool(gpu_timings))
        + ')\n'
    )
    script.write_text(code + invocation, encoding='utf-8')
    command = 'exec(open(' + repr(str(script)) + ', encoding="utf-8").read())'
    (out / 'README.txt').write_text(
        'Prepared only. No capture was opened and no replay was performed.\n'
        'Open your existing .rdc in qrenderdoc, open Window > Python Shell, then run:\n' + command + '\n\n'
        'Executing this script replays draws from the already-open capture. GPU timings, if enabled,\n'
        'require additional replay passes. No process is launched or captured.\n'
        'The report contains metadata only (no texture/buffer payloads), up to5000draws/32MiB.\n'
        'Unavailable API fields/counters are explicitly reported; completeness flags distinguish truncation.\n'
        'First viewport/scissor are included; detailed state availability varies with RenderDoc version/API.\n'
        'Do not interpret replay GPU durations as uncaptured in-game frame timings.\n',
        encoding='utf-8',
    )
    receipt = dict(
        schema='resource-renderdoc-report-script-v1',
        prepared_only=True,
        capture_opened=False,
        replay_performed=False,
        script=str(script),
        report=str(report),
        script_sha256=hashlib.sha256(script.read_bytes()).hexdigest(),
        max_draws=max_draws,
        gpu_timings=bool(gpu_timings),
        python_shell_command=command,
    )
    (out / 'preparation.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    return receipt


def main(args):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', required=True)
    parser.add_argument('--max-draws', type=int, default=2000)
    parser.add_argument('--gpu-timings', action='store_true')
    options = parser.parse_args(args)
    print(json.dumps(prepare(options.out, options.max_draws, options.gpu_timings)))
    return 0
