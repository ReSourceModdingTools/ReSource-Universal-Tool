"""Work as a graph of steps: each says what it reads and what it makes, and starts as soon as what it reads is there.

    steps = [
        Step('models', port_models, makes='models'),
        Step('sounds', list_sounds, makes='sounds'),
        Step('bank', make_bank, reads=('models', 'sounds')),
    ]
    values = run(steps, 'weapons')

A step is data. What runs beside what, and in which order, comes only from reads and makes, so a new kind of step changes
nothing here. Of the steps that can start, the one with the longest chain of work behind it goes first. How long a step takes
is known from the last time it ran.

A step that fails stops only what needs it. Everything else goes on, and the end names both.

Steps are threads of this program, for work that waits for programs or files. The programs themselves wait for memory and cores
in the shared job runner (resource_model.concurrency), where every caller starts them: a step takes no place there, so steps that
wait for their own jobs never block each other. A step with items is split: each item is 1 job of that runner.
"""

import json
import threading
import time
from collections import deque
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from contextvars import copy_context
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

import rut_job_log
import rut_paths
from universal_transactions import write_atomic

TIMES = 'cache/step-times.json'
EXPECTED = (ValueError, OSError, RuntimeError)  # faults of what was asked or given; any other one is a fault of RUT and is passed on as it is
_saving = threading.Lock()


def _names(value):
    return (value,) if isinstance(value, str) else tuple(value)


@dataclass
class Step:
    """name: what the log and an error call it, 1 of its kind in a graph.

    work(*values): gets what it reads, in that order, and returns what it makes: 1 value, or a tuple for more than 1 name in makes.
    reads: names of what other steps make, or of steps that only have to be over. makes: without it the step makes its own name.
    items(*values): the parts of a step that is split. work(item, *values) then does 1 of them, and the list in the order
    of the items is what the step makes. size(item): how large the input of 1 part is, for the memory it needs.
    after: names that must be over before the start, whose values the work does not get.
    seconds: how long it takes, for a step that never ran here."""

    name: str
    work: Callable
    reads: tuple = ()
    makes: tuple = ()
    after: tuple = ()
    items: Callable | None = None
    size: Callable | None = None
    seconds: float | None = None

    def __post_init__(self):
        self.reads, self.makes, self.after = _names(self.reads), _names(self.makes) or (self.name,), _names(self.after)


class Skipped(RuntimeError):
    """A step that did not start, because one that it needs failed."""

    def __init__(self, needs):
        self.needs = needs
        super().__init__('it needs ' + ', '.join(needs))


class Failed(RuntimeError):
    """More than 1 fault, or a fault that kept other steps from starting. rows: {step: its exception}."""

    def __init__(self, rows):
        self.rows = rows
        faults = [f'{name}: {error}' for name, error in rows.items() if not isinstance(error, Skipped)]
        left = [name for name, error in rows.items() if isinstance(error, Skipped)]
        super().__init__('; '.join(faults) + (f'. Not done because of that: {", ".join(left)}' if left else ''))


class Graph:
    """The steps with what each waits for. Wrong data is an error here, before anything runs."""

    def __init__(self, steps, given=()):
        self.steps, makers = {}, {}
        for step in steps:
            if step.name in self.steps:
                raise ValueError(f'2 steps have the name {step.name}')
            self.steps[step.name] = step
            for name in step.makes:
                if name in makers or name in given:
                    raise ValueError(f'{name} is made more than once, by {step.name} and {makers.get(name, "the caller")}')
                makers[name] = step.name
        self.needs = {}
        for step in self.steps.values():
            asked = (*step.reads, *step.after)
            if absent := [n for n in asked if n not in makers and n not in self.steps and n not in given]:
                raise ValueError(f'No step makes {", ".join(absent)}, which {step.name} needs')
            self.needs[step.name] = {makers.get(n, n) for n in asked if n not in given}
        self.users = {name: [n for n, needs in self.needs.items() if name in needs] for name in self.steps}
        self.order = self._sorted()

    def _sorted(self):
        """The steps, each after what it needs."""
        left = {name: len(needs) for name, needs in self.needs.items()}
        out, free = [], deque(name for name, count in left.items() if not count)
        while free:
            out.append(name := free.popleft())
            for user in self.users[name]:
                left[user] -= 1
                if not left[user]:
                    free.append(user)
        if len(out) < len(left):
            raise ValueError('These steps wait for each other: ' + ', '.join(n for n in left if n not in out))
        return out

    def behind(self, seconds):
        """{step: seconds of the longest chain that begins with it}. The largest is the shortest time that the whole can take."""
        out = {}
        for name in reversed(self.order):
            out[name] = seconds[name] + max((out[user] for user in self.users[name]), default=0)
        return out

    def chain(self, seconds):
        """The steps of the longest chain."""
        behind, out = self.behind(seconds), []
        row = self.order
        while row:
            out.append(name := max(row, key=behind.get))
            row = self.users[name]
        return out


def _known():
    try:
        return json.loads((rut_paths.WORKSPACE / TIMES).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def _remember(kind, took):
    """Keep what this run measured. Without it the next run only orders its steps worse."""
    with _saving:
        try:
            path = Path(rut_paths.WORKSPACE / TIMES)
            path.parent.mkdir(parents=True, exist_ok=True)
            data = _known()
            data[kind] = {**data.get(kind, {}), **{name: round(value, 2) for name, value in took.items()}}
            write_atomic(path, json.dumps(data, indent=1, sort_keys=True).encode())
        except OSError as error:
            rut_job_log.info(f'The times of these steps could not be kept: {error}')


def expected(graph, kind):
    """{step: seconds}: of the last run, else what the step says, else the mean of the others."""
    last = _known().get(kind, {})
    known = {n: last.get(n, s.seconds) for n, s in graph.steps.items()}
    rows = [v for v in known.values() if v is not None]
    return {n: (sum(rows) / len(rows) if rows else 1.0) if v is None else v for n, v in known.items()}


class _Run:
    def __init__(self, graph, kind, given):
        self.graph, self.kind, self.values = graph, kind, dict(given)
        self.over, self.took, self.now, self.most = {}, {}, 0, 0
        self.lock = threading.Lock()

    def work(self, step, values):
        """1 step, in its own thread."""
        began = time.monotonic()
        with self.lock:
            self.now += 1
            self.most = max(self.most, self.now)
        try:
            with rut_job_log.item('step', step.name):
                return self.parts(step, values) if step.items else step.work(*values)
        finally:
            with self.lock:
                self.now -= 1
                self.took[step.name] = time.monotonic() - began

    def parts(self, step, values):
        from resource_model.concurrency import ProgramPool

        parts = list(step.items(*values))
        size = (lambda part, *_: step.size(part)) if step.size else None
        if len(parts) < 2:
            return [step.work(part, *values) for part in parts]
        order = sorted(range(len(parts)), key=lambda at: -step.size(parts[at])) if step.size else range(len(parts))
        with ProgramPool(name=f'{self.kind} {step.name}', size=size) as pool:
            jobs = {at: pool.submit(copy_context().run, step.work, parts[at], *values) if size is None else
                    pool.submit(_part, parts[at], copy_context(), step.work, values) for at in order}
            try:
                return [jobs[at].result() for at in range(len(parts))]
            finally:
                for job in jobs.values():
                    job.cancel()

    def keep(self, step, value):
        if len(step.makes) == 1:
            self.values[step.makes[0]] = value
            return
        if not isinstance(value, tuple) or len(value) != len(step.makes):
            raise TypeError(f'{step.name} did not return its {len(step.makes)} results: {", ".join(step.makes)}')
        self.values.update(zip(step.makes, value))


def _part(part, context, work, values):
    return context.run(work, part, *values)


def results(steps, kind, given=None):
    """Run the steps and yield (step, value, exception) of each as soon as it is over, also of those that could not start.

    kind: names the graph, for the times of its steps. given: {name: value} of what is there from the start."""
    given = given or {}
    graph = Graph(steps, given)
    if not graph.steps:
        return
    run = _Run(graph, kind, given)
    seconds = expected(graph, kind)
    behind = graph.behind(seconds)
    began, jobs, left, over = time.monotonic(), {}, set(graph.steps), []
    stop = True
    pool = ThreadPoolExecutor(len(graph.steps), thread_name_prefix='step')
    try:
        while left or jobs or over:
            for name in sorted(left, key=lambda n: (-behind[n], graph.order.index(n))):
                step, needs = graph.steps[name], graph.needs[name]
                if needs <= run.over.keys():
                    left.discard(name)
                    if lost := [n for n in graph.order if n in needs and run.over[n]]:
                        run.over[name] = Skipped(lost)
                        over.append((step, None, run.over[name]))
                    else:
                        values = [run.values.get(n) for n in step.reads]
                        jobs[pool.submit(copy_context().run, run.work, step, values)] = step
            if over:  # told only now, so that what the caller does with them keeps no step that is ready waiting
                while over:
                    yield over.pop(0)
                continue
            for job in wait(jobs, return_when=FIRST_COMPLETED).done:
                step, value, error = jobs.pop(job), None, job.exception()
                if error is None:
                    try:
                        run.keep(step, value := job.result())
                    except TypeError as wrong:
                        error = wrong
                run.over[step.name] = error
                if error is not None and (not isinstance(error, Exception) or isinstance(error, InterruptedError)):
                    raise error  # the job was stopped
                over.append((step, value, error))
        stop = False
    finally:
        pool.shutdown(wait=True, cancel_futures=stop)
        _remember(kind, {n: t for n, t in run.took.items() if run.over.get(n) is None})
        whole, chain = time.monotonic() - began, graph.chain({n: run.took.get(n, 0) for n in graph.steps})
        rut_job_log.info(f'Steps of {kind}: {len(run.took)} of {len(graph.steps)} in {whole:.1f} s, up to {run.most} at the same time, '
                         f'{sum(run.took.values()):.1f} s one after the other. Longest chain {sum(run.took.get(n, 0) for n in chain):.1f} s: '
                         + ', '.join(f'{n} {run.took.get(n, 0):.1f} s' for n in chain))


def run(steps, kind, given=None):
    """Run the steps and return {name: value} of everything made. Raises at the end, with every fault and what was not done."""
    values, failed = dict(given or {}), {}
    for step, value, error in results(steps, kind, given):
        if error is not None:
            failed[step.name] = error
        elif len(step.makes) == 1:
            values[step.makes[0]] = value
        else:
            values.update(zip(step.makes, value))
    if not failed:
        return values
    faults = [e for e in failed.values() if not isinstance(e, Skipped)]
    if passed_on := next((e for e in faults if not isinstance(e, EXPECTED)), None):
        raise passed_on
    if len(failed) == 1:
        raise faults[0]
    raise Failed(failed) from faults[0]
