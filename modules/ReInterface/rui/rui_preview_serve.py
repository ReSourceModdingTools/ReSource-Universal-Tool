"""Resident RUI evaluator: new arguments or times reach a loaded RUI without restarting Python.

stdin, one JSON object per line: {"id","slot","path","arguments" (JSON text),"times",
"step"?,"measures"?,"screen"? ([w,h] pixels),"seed"? (instance random seed),
"context"? ({byte offset: float or unsigned} callback context fields, ENGINE_RUI.md)}. stdout: one {"id","report"?,"timeline","done","error"?} per batch
of instants. A newer request for the same slot replaces the one still being evaluated.

Each slot holds one live instance (research/rui_preview/PLAN.md 4.1): the callback runs
once per frame on persistent instance data, from the creation time on. Two reserved keys
inside "arguments": "@created" (game time the instance was created; default times[0]),
"@changes" ([{"time","arguments"}], script sets applied to the live instance) and "@still"
(true: answer with the one instant of `times` that shows the most).

Arguments the caller leaves out get preview values when the RUI needs them to show
(rui_preview_inputs). The report then also holds "argument_names" {offset: name},
"preview_values" {offset: {"value","source"}}, "hidden_by" [offsets whose stored default hides
the RUI], "preview_time", "preview_draws" (false: nothing found makes it show) and "in_scene" (the
game draws it into the HDR scene).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import json
import os
import queue
import sys
import threading
from pathlib import Path

BATCH = 30  # instants per reply: half a second of 60 Hz playback


def main():
    # Keep the protocol pipes private, so nothing this evaluator starts or prints
    # can block on them or write into them.
    requests = os.fdopen(os.dup(0), 'r', encoding='utf-8')
    replies = os.fdopen(os.dup(1), 'w', encoding='utf-8', newline='\n')
    os.dup2(os.open(os.devnull, os.O_RDONLY), 0)
    os.dup2(2, 1)
    sys.stdout = sys.stderr
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
    sys.path.insert(0, str(rut_paths.ROOT / 'foundation/scripts'))
    import universal_worker

    if len(sys.argv) > 1:
        universal_worker.HOST = Path(sys.argv[1]).resolve()
    universal_worker.configure_paths()
    os.environ['RESOURCE_RETRIEVER_HOST'] = str(universal_worker.HOST)
    from rui_preview_bindings import analyze_saved_project, resolve_argument_keys
    from rui_preview_inputs import argument_names, in_scene, preview_inputs, script_inputs

    sessions = {}
    solutions = {}

    def showing(path, manifest, created, times):
        """Names and preview values of a project's arguments, found once per file and creation time."""
        key = (str(path), path.stat().st_mtime_ns, created)
        if key not in solutions:
            solution = solutions[key] = {}
            try:
                index = script_inputs(manifest.get('source', ''))
                names = argument_names(manifest, index)
                solution['argument_names'] = names
                solution['in_scene'] = in_scene(manifest, index)
                live = {}
                analyze_saved_project(path, '{}', simulation=live)
                if 'variant' in live:
                    rows = analyze_saved_project(path).get('numeric_samples', {})
                    samples = {int(at): row['value'] for at, row in rows.items()}
                    found = preview_inputs(
                        manifest, live['variant'], live['traced'], live['strings'], {}, index, names, times, live['numbers'], samples, universal_worker.HOST
                    )
                    solution.update(
                        preview_values=found['values'],
                        hidden_by=found['hidden_by'],
                        preview_time=found['time'],
                        preview_draws=bool(found['drawn']),
                    )
            except Exception as error:
                solution['preview_error'] = f'{type(error).__name__}: {error}'
        return solutions[key]

    def session(job):
        """The slot's live instance; analysed once per project file and argument set."""
        path = Path(job['path'])
        values = json.loads(job['arguments']) if job['arguments'] else {}
        if not isinstance(values, dict):
            raise ValueError('Expected preview arguments keyed by instance byte offset')
        created = values.pop('@created', None)
        changes = values.pop('@changes', None) or []
        values.pop('@still', None)
        arguments = json.dumps(values, sort_keys=True)
        screen, seed, context = job.get('screen'), job.get('seed'), job.get('context')
        key = (str(path), path.stat().st_mtime_ns, arguments, created, json.dumps([screen, seed, context]))
        held = sessions.get(job['slot'])
        if not held or held['key'] != key:
            live = {}
            manifest = json.loads(path.read_text(encoding='utf-8-sig'))
            start = created if type(created) in (int, float) else job['times'][0]
            shown = showing(path, manifest, start, job['times'])
            fills = {str(at): row['value'] for at, row in shown.get('preview_values', {}).items()}
            given = resolve_argument_keys(manifest, values)
            report = analyze_saved_project(
                path, json.dumps({**fills, **{str(at): value for at, value in given.items()}}), simulation=live
            )
            report.update(shown)
            held = sessions[job['slot']] = {'key': key, 'report': report, 'live': live, 'changes': None}
            if 'live' in live:
                # The display in pixels and the instance's random seed, when the caller names them.
                if isinstance(screen, list) and len(screen) == 2 and all(type(x) in (int, float) for x in screen):
                    live['live'].screen = tuple(screen)
                if type(seed) is int:
                    live['live'].seed = seed
                if isinstance(context, dict):
                    live['live'].context = {
                        int(at): value
                        for at, value in context.items()
                        if at.isdigit() and (type(value) is float or type(value) is int and 0 <= value < 1 << 32)
                    }
            if 'frames' in live and type(created) in (int, float):
                live['frames']([created])  # the creation frame
        if 'frames' in held['live'] and changes != held['changes']:
            manifest = json.loads(path.read_text(encoding='utf-8-sig'))
            held['live']['changes'](
                [(row['time'], resolve_argument_keys(manifest, row.get('arguments', {}))) for row in changes]
            )
            held['changes'] = changes
        return held

    def step_of(job):
        """Seconds per simulated frame: as asked, else the request's own frame spacing."""
        if type(job.get('step')) in (int, float) and job['step'] > 0:
            return job['step']
        gaps = [b - a for a, b in zip(job['times'], job['times'][1:]) if b > a]
        return min(gaps) if gaps else None

    inbox = queue.Queue()

    def read():
        for line in requests:
            inbox.put(line)
        inbox.put(None)

    threading.Thread(target=read, daemon=True).start()
    jobs = {}
    while True:
        while jobs == {} or not inbox.empty():
            line = inbox.get()
            if line is None:
                return
            request = json.loads(line)
            # The first instant goes alone, so a change is on screen at once.
            jobs.pop(request['slot'], None)
            jobs[request['slot']] = dict(request, sent=0)
        slot = next(iter(jobs))
        job = jobs.pop(slot)
        start = job['sent']
        end = start + (BATCH if start else 1)
        reply = {'id': job['id']}
        try:
            held = session(job)
            report, frames = held['report'], held['live'].get('frames')
            if job['arguments'] and json.loads(job['arguments']).get('@still'):
                job['times'] = [report.get('preview_time', job['times'][0])]
                end = 1
            reply['timeline'] = frames(job['times'][start:end], step_of(job), job.get('measures')) if frames else []
            for frame in reply['timeline']:
                frame['in_scene'] = report.get('in_scene', False)  # each frame can be drawn on its own
            if not reply['timeline']:
                reply['error'] = report.get('error') or 'This RUI cannot be evaluated over time'
            elif not start:
                reply['report'] = report
        except Exception as error:
            reply['error'] = f'{type(error).__name__}: {error}'
        reply['done'] = 'error' in reply or end >= len(job['times'])
        replies.write('\n' + json.dumps(reply, separators=(',', ':')) + '\n')
        replies.flush()
        if not reply['done']:
            job['sent'] = end
            jobs[slot] = job  # to the back: every slot keeps advancing


if __name__ == '__main__':
    main()
