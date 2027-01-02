"""The collision of a map, as its files say it and as the running game answers it.

  map-collision files MAP.bsp --game FOLDER                 what the files of the map lose; needs no game
  map-collision game  MAP.bsp --game FOLDER --holder NAME   traces in the game that runs the map now, compared with the files
"""

import argparse
import collections
import json
import os
import subprocess
import sys
from pathlib import Path

import rut_paths
import rut_scratch

rut_paths.bootstrap()

from foundation.runtime_diagnostics import live_console, live_hold  # noqa: E402

from . import compare, game_traces  # noqa: E402

SETTINGS = Path(__file__).resolve().parent / 'collision_check.json'


def parser():
    p = argparse.ArgumentParser(prog='map-collision', description='Check the collision of a map')
    p.add_argument('action', choices=('files', 'game'))
    p.add_argument('bsp', type=Path)
    p.add_argument('--game', type=Path, required=True, help='Folder of the game that runs the map')
    p.add_argument('--packages', type=Path, action='append', default=[], help='More folders with .rpak files, such as the mod')
    p.add_argument('--holder', default='map-collision', help='Name under which the running game is held')
    p.add_argument('--step', type=float, help='Distance between the measured columns, in units')
    p.add_argument('--per-prop', type=int, help='Traces per prop and detail level')
    p.add_argument('--out', type=Path, help='Write the full report to this file')
    return p


def _narrate(text):
    print(text, file=sys.stderr, flush=True)


def table(opts, settings, folder):
    packages = [opts.game / p for p in settings['packages']] + opts.packages
    index = rut_paths.WORKSPACE / 'cache' / 'map-collision' / 'packages.cache'
    index.parent.mkdir(parents=True, exist_ok=True)
    out = Path(folder) / 'traces.tsv'
    command = [os.environ.get('RESOURCE_RESEARCH_HOST') or str(rut_paths.HOST), 'map-collision-check', str(opts.bsp), str(out),
               '--index', str(index), '--game', str(opts.game)]
    traced = opts.action == 'game'  # the files alone need no traces
    step = (settings['step'] if opts.step is None else opts.step) if traced else 0
    per_prop = (settings['per_prop'] if opts.per_prop is None else opts.per_prop) if traced else 0
    command += ['--step', str(step), '--per-prop', str(per_prop)]
    for path in packages:
        command += ['--packages', str(path)]
    for body in settings['bodies']:
        command += ['--body', body['name'], str(body['radius']), str(body['height']), str(int(body['mask'], 0))]
    done = subprocess.run(command, capture_output=True, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if done.returncode:
        raise RuntimeError('The map could not be read: ' + (done.stderr or done.stdout).decode('utf-8', 'replace').strip()[-400:])
    facts = json.loads(done.stdout.decode('utf-8', 'replace').strip().splitlines()[-1])
    return facts, compare.read_table(out) if traced else []


def run(opts):
    settings = json.loads(SETTINGS.read_text(encoding='utf-8'))
    with rut_scratch.TemporaryDirectory(prefix='rut-collision-') as folder:
        facts, rows = table(opts, settings, folder)
    placed = facts.pop('placed')
    kinds = collections.Counter(i['kind'] for i in facts['issues'])
    _narrate(f'{facts["faces"]} faces, {facts["props"]} props, {facts["brush_entities"]} brush entities, '
             f'{facts["traces"]} traces in {facts["seconds"]:.1f} s; lost in the files: {dict(kinds) or 0}')  # fmt: skip
    report = dict(ok=not facts['issues'], map=str(opts.bsp), game=str(opts.game), **facts, lost=dict(kinds))
    if opts.action == 'game':
        live_hold.check(opts.game, opts.holder)
        console = live_console.Console(opts.game)
        answers = game_traces.trace_all(console, rows, per_request=settings['per_request'], narrate=_narrate)
        found = compare.compare(rows, answers, settings['allowed'])
        by = collections.Counter((row.source.split()[0], what) for row, _, what, _ in found)
        asked = collections.Counter(row.source.split()[0] for row in rows)
        report |= dict(
            ok=report['ok'] and not found,
            session=Path(console.log.path).name,
            measured=dict(asked),
            differences=len(found),
            kinds=[dict(traces=k[0], what=k[1], count=n) for k, n in by.most_common()],
            places=[
                dict(traces=row.source, what=what, way=row.way, start=row.start, end=row.end, mask=row.mask,
                     at=compare.point(row, min(got.fraction, one.fraction)), expected=one._asdict(), measured=got._asdict(),
                     thing=placed[one.placed] if one.placed >= 0 else None)
                for row, got, what, one in found
            ],
        )  # fmt: skip
    return report


def main(args):
    opts = parser().parse_args(args)
    try:
        report = run(opts)
    except (OSError, ValueError, RuntimeError) as exc:
        print(json.dumps(dict(ok=False, errors=[dict(message=str(exc))])))
        return 2
    if opts.out:
        opts.out.parent.mkdir(parents=True, exist_ok=True)
        opts.out.write_text(json.dumps(report, indent=1), encoding='utf-8', newline='\n')
        report = {k: v for k, v in report.items() if k not in ('places', 'issues', 'notes')} | dict(
            report=str(opts.out), examples=report.get('places', [])[:5] or report['issues'][:5]
        )
    print(json.dumps(report))
    return 0 if report['ok'] else 1
