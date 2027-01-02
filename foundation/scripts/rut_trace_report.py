"""Where the time of a job went and what to repair first, read from the detail that rut_trace.py recorded.

finish() runs at the end of every job and leaves in the folder of its log:
    report.txt    for people: the critical path by cause, steps, wastes, stretches on few cores, work done again, caches, the last job
    report.json   the same with every entry, for programs
    work.json     what was done to which input, for the comparison with the next job
    trace.jsonl.gz  the whole detail, packed; read() gives it back

The critical path is the chain of work that the end of the job waited for. It is walked backwards from the end: the last wait
of a thread leads to the job or program it waited for, the start of a job to the one before it on the same worker, or to who
gave it. Its pieces touch each other, so the seconds of its causes add up to the time of the job. Work beside the path can be
made faster without the job ending earlier."""

import bisect
import collections
import gzip
import json
import math
import os
import re
import time
from pathlib import Path

FOLDER, PACKED, REPORT, TEXT, WORK = 'trace', 'trace.jsonl.gz', 'report.json', 'report.txt', 'work.json'
SCHEMA = 'resource-job-report-v1'
NEAR = 0.02  # seconds by which a wait may end before the end of its job is written
FEW = 2.0  # cores: below it a stretch counts as one on few cores
STRETCH = 2.0  # seconds: shorter stretches are only added up
ALL = 7 / 8  # of the cores: a second below it is named with its cause
WORTH = 0.05  # seconds: entries below it are only counted
CAUSES = {
    'computing': 'computing', 'disk': 'reading and writing files', 'memory': 'waiting for memory', 'core': 'waiting for a core', 'lock': 'waiting for a lock',
    'python': 'waiting for the Python interpreter, which runs 1 thread of a process at a time', 'program': 'a program without detail of its own, not computing',
    'result': "waiting for another job's result whose end is not known", 'signal': 'waiting for another thread to say so', 'sleep': 'sleeping for a fixed time',
    'limit': 'the pool of the ready jobs has its most jobs at work',
    'queue': 'a job waited for a free worker', 'gpu': 'waiting for the graphics card', 'start': 'starting programs and workers', 'unknown': 'unknown',
}


class Trace:
    """All records of 1 job."""

    def __init__(self):
        self.heads, self.spans, self.sums, self.files, self.looks, self.kept, self.troubles = {}, {}, [], [], [], [], []
        self.threads = collections.defaultdict(list)  # (process, thread): its spans
        self.waits, self.points = collections.defaultdict(list), collections.defaultdict(list)
        self.stacks, self.own = {}, {}
        self.ready_jobs = collections.defaultdict(list)  # process: how many jobs were ready without a core from then on, and why
        self.broken, self.begun, self.until = 0, {}, collections.defaultdict(float)

    def add(self, lines):
        tag = ''
        for line in lines:
            try:
                row = json.loads(line)
                kind = row['k']
            except (ValueError, KeyError, TypeError):
                self.broken += bool(line.strip())
                continue
            if kind == 'head':
                tag = row['i']
                self.heads[tag] = row
            elif kind == 'b':
                self.begun[row['i']] = tag, row
            elif kind == 's':
                row['g'], row['x'] = row.get('g', {}), row.get('x', {})
                row['at'] = tag, row['t']
                self.spans[row['i']] = row
                if row['ty'] != 'program':
                    self.threads[row['at']].append(row)
            elif kind == 'w':
                self.waits[tag, row['t']].append(row)
            elif kind == 'p':
                row['i'] = tag, row['i']
                self.points[tag, row['t']].append(row)
            elif kind == 'st':
                self.stacks[tag, row['i']] = row
            elif kind == 'ready':
                self.ready_jobs[tag].append(row)
                self.until[tag] = max(self.until[tag], row['b'])
            elif kind == 'own':
                self.own[tag] = row['s']
            else:
                row['tag'] = tag
                self.until[tag] = max(self.until[tag], row.get('b', 0.0))
                {'z': self.sums, 'f': self.files, 'look': self.looks, 'kept': self.kept, 'trouble': self.troubles}.get(kind, []).append(row)

    def _unfinished(self):
        """A job or a program of it that was killed: what it had begun ends with the last sign of its process."""
        for found in (self.threads, self.waits, self.points):
            for (tag, _), rows in found.items():
                self.until[tag] = max(self.until[tag], *(row['e'] for row in rows))
        for tag, head in self.heads.items():
            if not self.main(tag):
                self.spans[f'{tag}.0'] = row = {'k': 's', 'i': f'{tag}.0', 'u': None, 'ty': 'job' if head.get('owner') else 'process', 'n': head['name'], 't': head.get('t', 0), 'b': head['clock'], 'e': max(self.until[tag], head['clock']),
                                                'c': None, 'g': {}, 'x': {}, 'at': (tag, head.get('t', 0)), 'open': 1}
                self.threads[row['at']].append(row)
        steps = collections.defaultdict(list)
        for tag, row in self.begun.values():
            if row['ty'] == 'step':
                steps[tag].append(row['b'])
        for number, (tag, row) in self.begun.items():
            if number not in self.spans:
                later = [at for at in steps[tag] if at > row['b']] if row['ty'] == 'step' else []
                self.spans[number] = row = {**row, 'k': 's', 'e': max(row['b'], min(later, default=self.until[tag])), 'c': None, 'g': {}, 'x': {}, 'at': (tag, row['t']), 'open': 1}
                if row['ty'] != 'program':
                    self.threads[row['at']].append(row)

    def ready(self):
        self._unfinished()
        for rows in self.waits.values():
            rows.sort(key=lambda row: row['b'])
        for rows in self.threads.values():
            rows.sort(key=lambda row: (row['b'], -row['e']))
            stack = []
            for row in rows:  # what lies inside what, on 1 thread
                while stack and stack[-1]['e'] < row['e'] - 0.0002 and stack[-1]['e'] <= row['b'] + 0.0002 or stack and stack[-1]['e'] <= row['b']:
                    stack.pop()
                row['in'] = stack[-1] if stack else None
                row['parts'] = []
                if stack:
                    stack[-1]['parts'].append(row)
                stack.append(row)
        self.units = {at: [row for row in rows if row['in'] is None] for at, rows in self.threads.items()}
        self.given = {at: [row for row in rows if _was_given(row)] for at, rows in self.threads.items()}
        self.ends = collections.defaultdict(list)  # process that gave it: jobs and threads by their end
        for row in self.spans.values():
            if row['ty'] in ('pool job', 'thread') and row.get('u'):
                self.ends[str(row['u']).split('.')[0]].append(row)
        for rows in self.ends.values():
            rows.sort(key=lambda row: row['e'])
        self.inner = {}
        self.pids = collections.defaultdict(list)
        for tag, head in self.heads.items():
            self.pids[head['pid']].append(tag)
            self.pids[head.get('parent')].append(tag)
        self.looks.sort(key=lambda row: row['b'])
        self.root = next((row for row in self.spans.values() if row['ty'] == 'job'), None)
        return self

    def not_started(self):
        """[{b, e, n, c, h, f, tag}]: the times in which a process had jobs ready that did not start, each with 1 cause."""
        if not hasattr(self, 'kept_back'):
            self.kept_back = []
            for tag, rows in self.ready_jobs.items():
                rows.sort(key=lambda row: row['b'])
                for row, after in zip(rows, [row['b'] for row in rows[1:]] + [self.until[tag]]):
                    if row['n'] and after > row['b']:
                        self.kept_back.append({**row, 'e': after, 'tag': tag})
            self.kept_back.sort(key=lambda row: row['b'])
        return self.kept_back

    def why_not_started(self, tag, begin, end):
        """(cause, in words) that kept jobs of a process from starting for most of this time, or None."""
        found = collections.Counter()
        for row in self.not_started():
            if row['b'] >= end:
                break
            if row['tag'] == tag and row['e'] > begin and row['c']:
                found[row['c'], row.get('h', '')] += min(row['e'], end) - max(row['b'], begin)
        return found.most_common(1)[0][0] if found and sum(found.values()) > (end - begin) / 2 else None

    def waits_in(self, span):
        """The long waits of a span itself, by time: a step is no part of the stack in which a wait was written."""
        if span['at'] not in self.inner:
            found = self.inner[span['at']] = collections.defaultdict(list)
            units = self.units.get(span['at'], ())
            for row in self.waits.get(span['at'], ()):
                middle, rows, within = (row['b'] + row['e']) / 2, units, None
                while rows:
                    at = bisect.bisect_right([part['b'] for part in rows], middle) - 1 if len(rows) < 64 else _before(rows, middle)
                    if at < 0 or rows[at]['e'] < middle:
                        break
                    within, rows = rows[at], rows[at]['parts']
                if within:
                    found[within['i']].append(row)
        return self.inner[span['at']][span['i']]

    def family(self, pid):
        """A process with all that it started."""
        if not hasattr(self, 'started'):
            self.started = collections.defaultdict(set)
            for head in self.heads.values():
                self.started[head.get('parent')].add(head['pid'])
            for row in self.spans.values():
                if row['ty'] == 'program' and row.get('pid') and (head := self.heads.get(row['at'][0])):
                    self.started[head['pid']].add(row['pid'])
        found, left = {pid}, [pid]
        while left:
            new = self.started[left.pop()] - found
            found |= new
            left += new
        return found

    def main(self, tag):
        """The span of a whole process."""
        return next((row for row in self.spans.values() if row['at'][0] == tag and row['ty'] in ('job', 'process')), None)

    def child(self, program):
        """The main span of the program that this span is about, when it recorded itself."""
        # The process itself, else the first one that it started (a launcher that only passes its command on).
        for tag in sorted(self.pids.get(program.get('pid'), ()), key=lambda tag: (self.heads[tag]['pid'] != program['pid'], self.heads[tag]['clock'])):
            head = self.heads[tag]
            if program['b'] - 1 <= head['clock'] <= program['e'] + 0.1:
                for row in self.spans.values():
                    if row['at'][0] == tag and row['ty'] == 'process':
                        return row
        return None


def read(folder):
    """The detail of a job, or None when it has none."""
    folder, trace = Path(folder), Trace()
    parts = sorted((folder / FOLDER).glob('*.jsonl')) if (folder / FOLDER).is_dir() else []
    if (folder / PACKED).is_file():
        with gzip.open(folder / PACKED, 'rt', encoding='utf-8', errors='replace') as lines:
            trace.add(lines)
    for path in parts:
        with path.open(encoding='utf-8', errors='replace') as lines:
            trace.add(lines)
    return trace.ready() if trace.heads else None


# ---------------------------------------------------------------- the critical path


def _own(span, trace):
    """{cause: part of 1} of the time that a span spent itself, without its parts and its long waits."""
    if 'own' in span:
        return span['own']
    wall = span['e'] - span['b'] - sum(row['e'] - row['b'] for row in span['parts'])
    waits = collections.Counter(span['x'])
    sampled = collections.Counter(span['g'])
    cpu, known = span.get('c') or 0.0, span.get('c') is not None
    for row in span['parts']:
        waits.subtract(row['x'])
        sampled.subtract(row['g'])
        cpu -= row.get('c') or 0.0
        known = known and row.get('c') is not None
    for row in trace.waits_in(span):
        (sampled if row['c'] == 'lock' and not row.get('exact') and sampled['lock'] > 0 and waits['lock'] <= 0 else waits)[row['c']] -= row.get('s', row['e'] - row['b'])
        wall -= row['e'] - row['b']
    wall = max(wall, 1e-6)
    out = {cause: value for cause, value in waits.items() if value > 0.0005}
    left = wall - sum(out.values())
    if left < 0:
        out, left = {cause: value * wall / (wall - left) for cause, value in out.items()}, 0.0
    if known:
        out['computing'] = min(max(cpu, 0.0), left)
        left -= out['computing']
    rest = {cause: value for cause, value in sampled.items() if value > 0 and cause != 'lock'}
    whole = sum(rest.values())
    for cause, value in rest.items() if whole else (('unknown', 1.0),):
        out[cause] = out.get(cause, 0.0) + left * value / (whole or 1.0)
    span['own'] = {cause: value / wall for cause, value in out.items() if value > 0}
    return span['own']


def _pieces(span, begin, end):
    """(innermost span, from, to) of a stretch on 1 thread."""
    at = begin
    parts = span['parts']
    first = max(0, bisect.bisect_right([row['b'] for row in parts], begin) - 1) if parts else 0
    for row in parts[first:]:
        if row['b'] >= end:
            break
        if row['e'] <= at:
            continue
        if row['b'] > at:
            yield span, at, row['b']
            at = row['b']
        until = min(row['e'], end)
        yield from _pieces(row, at, until)
        at = until
    if at < end:
        yield span, at, end


def _was_given(span):
    """Whether others gave it to a thread: what was before it there has nothing to do with it. Jobs of a worker process lie in the span
    of their process, which lasts as long as the pool and also holds the time in which the worker had nothing to do."""
    return span['ty'] in ('pool job', 'thread') and (span['in'] is None or span['in']['ty'] == 'process')


def critical_path(trace, root=None):
    """[{b, e, cause or None for work, span, what, holder, place}], from the end to the start, without a gap."""
    root = root or trace.root
    out, spot, t, unit = [], root['at'], root['e'], root
    back = []  # programs whose inside is being walked: who waited for them
    seen = set()

    def tell(begin, cause, span, **more):
        nonlocal t
        begin = max(begin, root['b'])
        if begin < t:
            out.append({'b': begin, 'e': t, 'cause': cause, 'span': span, **more})
            t = begin

    while t > root['b'] + 1e-6:
        state = unit['i'], t, len(back)
        if state in seen:  # times of 2 processes that contradict each other
            tell(unit['b'] if unit['b'] < t else root['b'], 'unknown', unit)
            unit, back = root, []
            continue
        seen.add(state)
        rows = trace.waits.get(unit['at'], ())
        at = bisect.bisect_left([row['b'] for row in rows], t) - 1 if len(rows) < 64 else _before(rows, t)
        wait = rows[at] if at >= 0 and rows[at]['e'] > unit['b'] else None
        if wait and wait['e'] > unit['b'] and wait['b'] < t and unit['b'] < t:  # not the wait that lasted into its first moment
            if wait['e'] < t:
                tell(wait['e'], None, unit)
            if wait['c'] == 'program' and (program := trace.spans.get(wait.get('d'))):
                inside = trace.child(program)
                if inside and inside['e'] > wait['b'] and inside['b'] < t:
                    if inside['e'] < t:
                        tell(inside['e'], 'start', program, what='the end of the program')
                    back.append((unit, program, inside))
                    unit = inside
                    continue
                busy = min(1.0, (program.get('c') or 0.0) / max(program['e'] - program['b'], 1e-6))
                tell(max(wait['b'], program['b']), 'inside', program, share=busy)
                continue
            if wait['c'] in ('result', 'signal') and (job := _job_of(trace, wait, t)):
                if job['e'] < t:
                    tell(job['e'], 'start', job, what='the end of the job until its result was taken')
                unit = job
                continue
            tell(max(wait['b'], unit['b']), wait['c'], unit, what=wait.get('o', ''), holder=wait.get('h', ''), place=wait.get('a', ''))
            continue
        tell(unit['b'], None, unit)
        if unit is root:
            continue
        if back and unit is back[-1][2]:
            above, program, _ = back.pop()
            tell(program['b'], 'start', program, what='the start of the program')
            unit = above
            continue
        given = unit.get('q') or unit['b']
        giver = trace.spans.get(unit.get('u'))
        before = [row for row in trace.given.get(unit['at'], ()) if row['e'] <= unit['b'] + 1e-6 and row is not unit]
        if before and before[-1]['e'] > given and unit['b'] - given > NEAR:
            tell(before[-1]['e'], 'queue', unit, what='the worker took the next job')
            unit = before[-1]
            continue
        held = trace.why_not_started(str(unit.get('u')).split('.')[0], given, t)
        tell(given, held[0] if held else 'start' if not before else 'queue', unit, what='from when it was given until it began', holder=held[1] if held else '')
        while giver and giver.get('in') and not _was_given(giver):
            giver = giver['in']
        if giver and giver['ty'] == 'step':
            giver = next((row for row in trace.units.get(giver['at'], ()) if row['b'] <= t <= row['e']), None)
        if giver is None or giver['b'] > t:
            unit, back = root, []
        else:
            unit = giver
            while back and back[-1][2]['at'][0] != unit['at'][0]:
                back.pop()
    return out


def _before(rows, t):
    low, high = 0, len(rows)
    while low < high:
        middle = (low + high) // 2
        if rows[middle]['b'] < t:
            low = middle + 1
        else:
            high = middle
    return low - 1


def _slept(span):
    return span['ty'] == 'thread' and span['x'].get('sleep', 0) > (span['e'] - span['b']) / 2


def _job_of(trace, wait, t):
    """The job that a wait ended with: the one it names, else the last one that its process gave and that ended just before."""
    if (job := trace.spans.get(wait.get('d'))) and wait['b'] < job['e'] <= t + NEAR and job['b'] < t:
        return job
    rows = trace.ends.get(str(wait.get('u')).split('.')[0], ())
    at = bisect.bisect_right([row['e'] for row in rows], t + NEAR) - 1
    while at >= 0 and rows[at]['e'] > wait['b']:
        # A thread that only ended with its process gave nobody a result, and neither did one that slept: it only looked from time to time.
        if rows[at]['at'] != (str(wait.get('u')).split('.')[0], wait['t']) and rows[at]['b'] < t and not rows[at].get('open') and not _slept(rows[at]):
            return rows[at]
        at -= 1
    return None


def split(trace, path, begin=None, end=None):
    """[(cause, seconds, span, what, holder, place, from, to)] of the path, with its work split into what it was."""
    for piece in path:
        b, e = max(piece['b'], begin or piece['b']), min(piece['e'], end or piece['e'])
        if e <= b:
            continue
        span = piece['span']
        if piece['cause'] == 'inside':
            yield 'computing', (e - b) * piece['share'], span, '', '', '', b, e
            yield 'program', (e - b) * (1 - piece['share']), span, span.get('w', ''), '', '', b, e
        elif piece['cause']:
            yield piece['cause'], e - b, span, piece.get('what', ''), piece.get('holder', ''), piece.get('place', ''), b, e
        else:
            for inner, first, last in _pieces(span, b, e):
                for cause, share in _own(inner, trace).items():
                    yield cause, (last - first) * share, inner, '', '', '', first, last


# ---------------------------------------------------------------- machine use


class Use:
    """Cores, memory and bytes of the whole job, or of some of its processes, at any time, from the looks."""

    def __init__(self, trace, pids=None):
        if pids is None:
            self.rows = [row for row in trace.looks if row.get('c') is not None]
        else:
            self.rows, whole = [], [0.0, 0, 0]
            for look in trace.looks:
                if 'p' in look:
                    mine = [row for pid, row in look['p'].items() if int(pid) in pids]
                    for at, place in enumerate((0, 2, 3)):
                        whole[at] += sum(row[place] for row in mine)
                    self.rows.append({'b': look['b'], 'c': whole[0], 'r': whole[1], 'z': whole[2], 'm': sum(row[1] for row in mine)})
        self.at = [row['b'] for row in self.rows]
        self.steps = sorted(row['b'] for row in trace.spans.values() if row['ty'] == 'step')

    def _value(self, key, t):
        n = bisect.bisect_left(self.at, t)
        if not self.rows:
            return 0.0
        if n == 0:
            return (self.rows[0].get(key) or 0.0) * max(0.0, 1 - (self.at[0] - t) / 1.0) if self.at[0] - t < 1 else 0.0
        if n == len(self.rows):
            return self.rows[-1].get(key) or 0.0
        a, b = self.rows[n - 1], self.rows[n]
        part = (t - a['b']) / max(b['b'] - a['b'], 1e-9)
        return (a.get(key) or 0.0) + part * ((b.get(key) or 0.0) - (a.get(key) or 0.0))

    def between(self, begin, end):
        cpu = self._value('c', end) - self._value('c', begin)
        pace = [(y['c'] - x['c']) / max(y['b'] - x['b'], 1e-9) for x, y in zip(self.rows, self.rows[1:]) if y['b'] > begin and x['b'] < end]
        memory = [row.get('m', 0) for row in self.rows if begin - 1 <= row['b'] <= end + 1]
        return {
            'cpu_seconds': round(cpu, 2), 'cores': round(cpu / max(end - begin, 1e-9), 2), 'most_cores': round(max(pace, default=cpu / max(end - begin, 1e-9)), 2),
            'most_memory_mb': max(memory, default=0), 'read_mb': round((self._value('r', end) - self._value('r', begin)) / 1e6, 1),
            'written_mb': round((self._value('z', end) - self._value('z', begin)) / 1e6, 1),
        }

    def stretches(self):
        """(from, to, cores) of the parts on few cores that touch each other."""
        out = []
        for a, b in zip(self.rows, self.rows[1:]):
            cores = (b['c'] - a['c']) / max(b['b'] - a['b'], 1e-9)
            if cores >= FEW:
                continue
            if out and abs(out[-1][1] - a['b']) < 1e-6 and bisect.bisect(self.steps, out[-1][0] + 0.005) == bisect.bisect(self.steps, a['b'] + 0.005):
                out[-1][1], out[-1][2] = b['b'], out[-1][2] + b['c'] - a['c']
            else:
                out.append([a['b'], b['b'], b['c'] - a['c']])
        return [(b, e, cpu / max(e - b, 1e-9)) for b, e, cpu in out]


def held_back(trace, use, cores):
    """When jobs that could have run were held back for memory or a core: [{from, to, seconds, cores, most jobs at once, by what}]."""
    rows = [row for waits in trace.waits.values() for row in waits if row['c'] in ('memory', 'core')]
    rows = sorted(rows + [{**row, 'o': 'jobs ready to start'} for row in trace.not_started() if row['c'] in ('memory', 'core')], key=lambda row: row['b'])
    groups = []
    for row in rows:
        if groups and row['b'] <= groups[-1][1]:
            groups[-1][1] = max(groups[-1][1], row['e'])
            groups[-1][2].append(row)
        else:
            groups.append([row['b'], row['e'], [row]])
    out = []
    for b, e, inside in groups:
        if e - b < WORTH:
            continue
        changes, now, most = sorted([(row['b'], row.get('n', 1)) for row in inside] + [(row['e'], -row.get('n', 1)) for row in inside]), 0, 0
        for _, step in changes:
            now += step
            most = max(most, now)
        by = {}
        for row in inside:
            found = by.setdefault((row['c'], row.get('a', ''), re.sub(r'\d+', '#', row.get('o', ''))), {'cause': row['c'], 'place': row.get('a', ''), 'what': row.get('o', ''), 'times': 0, 'seconds': 0.0, 'why': collections.Counter(), 'facts': {}})
            found['times'] += 1
            found['seconds'] = round(found['seconds'] + row.get('s', row['e'] - row['b']), 3)
            if row.get('h'):
                found['why'][row['h']] += row['e'] - row['b']
            facts = row.get('f') or {}
            if facts.get('promised', 0) - facts.get('used', 0) >= found['facts'].get('promised', 0) - found['facts'].get('used', 0):
                found['facts'] = facts or found['facts']
        for found in by.values():
            found['why'] = [why for why, _ in found['why'].most_common(3)]
        used = use.between(b, e)['cores']
        out.append({'b': b, 'e': e, 'seconds': round(e - b, 2), 'cores': used, 'free_cores': round(max(0.0, cores - used), 1), 'most_waiting': most, 'by': sorted(by.values(), key=lambda row: -row['seconds'])})
    return sorted(out, key=lambda row: -row['seconds'] * row['free_cores'])


def each_second(trace, use, root, pieces, cores):
    """[{at, cores, ready, cause, why}] for each second of the job: the cores in use, the jobs that were ready and had none, and why a
    free core had no job: what held the ready ones back, or, without one, what all the later work waited for."""
    out, held, on_path = [], trace.not_started(), sorted(pieces, key=lambda row: row[6])
    first = last = 0
    for n in range(math.ceil(root['e'] - root['b'])):
        b = root['b'] + n
        e = min(b + 1, root['e'])
        ready, causes = 0.0, collections.Counter()
        for row in held:
            if row['b'] >= e:
                break
            if (took := min(row['e'], e) - max(row['b'], b)) > 0:
                ready += row['n'] * took / (e - b)
                causes[row['c'], row.get('h', '')] += took
        while first < len(on_path) and on_path[first][7] <= b:
            first += 1
        path, last = collections.Counter(), first
        while last < len(on_path) and on_path[last][6] < e:
            cause, took, span, *_, begin, end = on_path[last]
            if end > begin and (inside := min(end, e) - max(begin, b)) > 0:
                path[cause, _label(span)] += took * inside / (end - begin)
            last += 1
        row = {'at': n, 'cores': round(use.between(b, e)['cores'], 1), 'ready': round(ready, 1)}
        if sum(causes.values()) > (e - b) / 2:
            row['cause'], row['why'] = causes.most_common(1)[0][0]
        elif path:
            row['cause'], row['why'] = 'nothing ready', '{1}, {0}'.format(*path.most_common(1)[0][0])
        else:
            row['cause'], row['why'] = 'nothing ready', ''
        out.append(row)
    return out


def below_all(seconds, cores):
    """The stretches of each_second() in which not nearly all cores worked, with 1 cause each."""
    out = []
    for row in seconds:
        if row['cores'] >= cores * ALL:
            continue
        why = re.sub(r'\d[\d.]*', '#', row['why'])
        if out and out[-1]['to'] == row['at'] and (out[-1]['cause'], out[-1]['like']) == (row['cause'], why):
            entry = out[-1]
            entry['to'] += 1
            entry['cpu'] += row['cores']
            entry['ready'] = max(entry['ready'], row['ready'])
        else:
            out.append({'from': row['at'], 'to': row['at'] + 1, 'cpu': row['cores'], 'ready': row['ready'], 'cause': row['cause'], 'why': row['why'], 'like': why})
    for row in out:
        row.pop('like')
        row['cores'] = round(row.pop('cpu') / (row['to'] - row['from']), 1)
    return out


def _promise(facts):
    """What was promised against what was used, in words."""
    if not facts:
        return ''
    gb = {key: f'{facts[key] / 2**30:.1f} GB' for key in ('need', 'promised', 'used') if facts.get(key) is not None}
    return ', '.join(filter(None, (f'{facts["jobs"]} jobs ran' if facts.get('jobs') is not None else '', 'promised ' + gb['promised'] if 'promised' in gb else '', 'really used ' + gb['used'] if 'used' in gb else '', 'the next needs ' + gb['need'] if 'need' in gb else '')))


def code_in(trace, begin, end, only=None):
    """What code ran from begin to end: [(seconds, stack, text of the call)], the longest first."""
    found = collections.Counter()
    for at, rows in trace.points.items():
        if only and at not in only:
            continue
        for row in rows:
            over = min(row['e'], end) - max(row['b'], begin)
            if over <= 0:
                continue
            stack = trace.stacks.get(row['i'])
            if not stack:
                continue
            line = max(row['l'], key=row['l'].get) if row.get('l') else ''
            names = [stack['f'][0].replace(' ', f':{line} ', 1), *stack['f'][1:]] if stack['f'] else []
            found[tuple(names[:6]), stack.get('do', '')] += row['s'] * over / max(row['e'] - row['b'], 1e-3)
    return [(round(seconds, 2), list(names), do) for (names, do), seconds in found.most_common()]


# ---------------------------------------------------------------- the report


def _label(span):
    head = {'pool job': 'job', 'program': 'program', 'process': 'process', 'job': 'the job itself'}.get(span['ty'], '')
    name = span['n'] if span['ty'] != 'job' else ''
    return ' '.join(filter(None, (head, name, f'"{span["w"]}"' if span.get('w') else '')))


def _full(path):
    return os.path.normcase(os.path.abspath(path))


def _files(trace):
    """{(what, path, version): [times, bytes, seconds, {place: times}]} over all processes."""
    out = {}
    for row in trace.files:
        version = row.get('v')
        key = row['o'], version if row['o'] == 'hash' and isinstance(version, str) else _full(row['p']), tuple(version) if isinstance(version, list) else version
        found = out.setdefault(key, [0, 0, 0.0, collections.Counter(), row['p']])
        found[0] += row['n']
        found[1] += row['z']
        found[2] += row['s']
        found[3].update(row['a'])
    return out


def _again_files(files):
    """What was done to the same unchanged file more than once."""
    out = []
    for (what, _, version), (count, size, took, places, path) in files.items():
        if count < 2 or what == 'append' or path == 'small data':
            continue
        whole = version[0] if isinstance(version, tuple) else size / count
        extra = max(0, size - whole)
        part = extra / size if size else (count - 1) / count
        out.append({'what': what, 'name': path, 'times': count, 'mb_again': round(extra / 1e6, 2), 'seconds_again': round(took * part, 3), 'places': dict(places.most_common())})
    return sorted(out, key=lambda row: -row['seconds_again'])


def _again_spans(trace, path):
    """Jobs, steps, items and programs with the same arguments that ran more than once."""
    groups = collections.defaultdict(list)
    for row in trace.spans.values():
        if row['ty'] in ('job', 'process', 'thread'):
            continue
        if key := row.get('key') or (row['ty'] == 'step' or row.get('w')) and row.get('w', row['n']):
            groups[row['ty'], row['n'], key].append((row['e'] - row['b'], 1, row))
    for row in trace.sums:
        if row.get('key'):
            groups[row['ty'], row['n'], row['key']].append((row['s'], row['m'], row))
    on = collections.Counter()
    for piece in path:
        on[piece['span']['i']] += piece['e'] - piece['b']
    out = []
    for (kind, name, _), rows in groups.items():
        count = sum(n for _, n, _ in rows)
        if count < 2:
            continue
        rows.sort(key=lambda row: row[2]['b'])
        total = sum(took for took, _, _ in rows)
        again = total - rows[0][0] / rows[0][1]
        places = collections.Counter()
        for _, n, row in rows:
            places[row.get('by') or row.get('a') or ''] += n
        sample = rows[0][2]
        out.append({'what': kind, 'name': ' '.join(filter(None, (name, sample.get('w', '')))), 'times': count, 'seconds_again': round(again, 3), 'on_path': round(sum(on[row.get('i')] for _, _, row in rows[1:]), 2),
                    'same': 'arguments' if sample.get('key') and sample['k'] == 's' else 'name', 'places': dict(places.most_common())})
    return sorted(out, key=lambda row: -row['seconds_again'])


def _kept(trace, before):
    """Each cache: asked, found, missed, and what differed."""
    out, last = {}, dict(before.get('kept', {}))
    for row in sorted(trace.kept, key=lambda row: row['b']):
        cache = out.setdefault(row['c'], {'asked': 0, 'found': 0, 'missed': 0, 'seconds_of_missed': 0.0, 'why': collections.Counter(), 'examples': {}, 'places': collections.Counter()})
        cache['asked'] += 1
        cache['places'][row['a']] += 1
        key = f'{row["c"]}|{row["n"]}'
        if row['h']:
            cache['found'] += 1
        else:
            cache['missed'] += 1
            cache['seconds_of_missed'] += row['s'] or 0.0
            if key not in last:
                why = 'not asked before in this or the last job'
            else:
                changed = [name for name in {**last[key], **row['in']} if last[key].get(name) != row['in'].get(name)]
                why = 'changed: ' + ', '.join(sorted(changed)) if changed else 'the same inputs, but the result was not there'
            cache['why'][why] += 1
            cache['examples'].setdefault(why, row['n'])
        last[key] = row['in']
    for cache in out.values():
        cache['why'], cache['places'] = dict(cache['why'].most_common()), dict(cache['places'].most_common())
        cache['seconds_of_missed'] = round(cache['seconds_of_missed'], 2)
    return out, last


def build(folder, trace=None, before=None):
    """The report of 1 job and what the next one compares itself with: (report, work)."""
    folder = Path(folder)
    trace = trace or read(folder)
    if trace is None or trace.root is None:
        return None
    before = before or {}
    root, use = trace.root, Use(trace)
    wall = root['e'] - root['b']
    path = critical_path(trace)
    pieces = list(split(trace, path))
    causes = collections.Counter()
    for cause, took, *_ in pieces:
        causes[cause] += took
    head = trace.heads[root['at'][0]]

    steps = sorted((row for row in trace.spans.values() if row['ty'] == 'step'), key=lambda row: row['b'])
    table = []
    ways = {root['at'][0]: (path, use, '')}
    for row in steps:
        tag = row['at'][0]
        if tag not in ways:  # a program that is a worker of the job: what its own steps waited for, and only its own counters
            main, pid = trace.main(tag), trace.heads[tag]['pid']
            giver = next((other for other in trace.spans.values() if other['ty'] == 'program' and other.get('pid') == pid), None)
            above = trace.spans.get(giver['u']) if giver else None
            ways[tag] = critical_path(trace, main) if main else [], Use(trace, trace.family(pid)), ' in '.join(map(_label, filter(None, (giver, above))))
        way, used, whose = ways[tag]
        own = collections.Counter()
        for cause, took, *_ in split(trace, way, row['b'], row['e']):
            own[cause] += took
        table.append({'name': row['n'], 'process': whose, 'from': round(row['b'] - root['b'], 2), 'seconds': round(row['e'] - row['b'], 2), **used.between(row['b'], row['e']),
                      'causes': {cause: round(value, 2) for cause, value in own.most_common() if value >= 0.005}, 'place': row.get('a', '')})

    # The path by what ran on it, with the code that was seen there.
    chain = collections.OrderedDict()
    for cause, took, span, what, holder, place, b, e in pieces:
        row = chain.setdefault((cause, span['ty'], span['n'] + (f' {span["w"]}' if span['ty'] == 'program' and span.get('w') else ''), place or span.get('a', ''), re.sub(r'\d+', '#', what)), {'seconds': 0.0, 'what': what, 'label': _label(span), 'holders': collections.Counter(), 'spots': [], 'times': 0})
        row['seconds'] += took
        row['times'] += 1
        row['spots'].append((b, e, span))
        if holder:
            row['holders'][holder] += took
    chain = sorted(chain.items(), key=lambda item: -item[1]['seconds'])

    def code(spots, most=3):
        found = collections.Counter()
        for b, e, span in sorted(spots, key=lambda s: s[0] - s[1])[:50]:
            for seconds, names, do in code_in(trace, b, e, {span['at']}):
                found[(names[0] if names else '') + (f' in {do}()' if do else '')] += seconds
        return [{'seconds': round(s, 2), 'place': text} for text, s in found.most_common(most)]

    on_path, wastes = [], []
    for (cause, kind, name, place, _), row in chain:
        if row['seconds'] < WORTH:
            continue
        entry = {'cause': cause, 'seconds': round(row['seconds'], 2), 'times': row['times'], 'who': row['label'], 'what': row['what'], 'place': place, 'held_by': [who for who, _ in row['holders'].most_common(3)]}
        if cause in ('computing', 'python', 'unknown', 'core'):
            entry['code'] = code(row['spots'])
        on_path.append(entry)
        if cause != 'computing':
            wastes.append({'kind': 'wait', 'saves': entry['seconds'], 'seconds': entry['seconds'], 'text': f'{CAUSES.get(cause, cause)}: {entry["who"]}' + (f', {entry["what"]}' if entry['what'] and entry['what'] not in entry['who'] else ''),
                           'place': place or ((entry.get('code') or [{}])[0].get('place', '')), 'detail': entry['held_by'] and 'held by ' + '; '.join(entry['held_by']) or ''})

    busy = sum(row['e'] - row['b'] - sum(row['x'].get(c, 0.0) for c in row['x'] if c != 'disk') for rows in trace.units.values() for row in rows if row['ty'] != 'process')
    beside = max(1.0, busy / wall) if wall else 1.0  # threads at work at the same time, on average
    files = _files(trace)
    again_files, again_spans = _again_files(files), _again_spans(trace, path)
    grouped = {}
    for row in again_files:
        place = ' and '.join([at for at in row['places'] if at][:3])
        found = grouped.setdefault((row['what'], place), {'kind': 'file again', 'seconds': 0.0, 'mb': 0.0, 'files': 0, 'times': 0, 'example': row['name'], 'place': place, 'what': row['what']})
        found['seconds'] += row['seconds_again']
        found['mb'] += row['mb_again']
        found['files'] += 1
        found['times'] += row['times']
    verbs = {'read': 'read', 'write': 'written', 'copy': 'copied', 'hash': 'hashed'}
    for row in grouped.values():
        wastes.append({'kind': 'file again', 'saves': round(row['seconds'] / beside, 3), 'seconds': round(row['seconds'], 3), 'place': row['place'], 'detail': f'for example {row["example"]}',
                       'text': f'{row["files"]} unchanged files {verbs[row["what"]]} {row["times"]} times, {row["mb"]:.1f} MB more than once'})
    grouped = {}
    for row in again_spans:
        place = next(iter(row['places']), '')
        found = grouped.setdefault((row['what'], row['name'].split(' ')[0], place, row['same']), {**row, 'kinds': 0, 'seconds_again': 0.0, 'on_path': 0.0, 'times': 0, 'place': place})
        found['kinds'] += 1
        for key in ('seconds_again', 'on_path', 'times'):
            found[key] += row[key]
    for row in grouped.values():
        if row['seconds_again'] >= WORTH and row['same'] == 'arguments':  # steps of 1 name can do different work
            wastes.append({'kind': 'work again', 'saves': round(row['on_path'], 2), 'seconds': round(row['seconds_again'], 2), 'place': row['place'], 'detail': f'for example {row["name"]}',
                           'text': f'{row["kinds"]} {row["what"]}{"s" * (row["kinds"] > 1)} with the same {row["same"]} done {row["times"]} times'})

    cores = head.get('cores') or os.cpu_count()
    few, short, narrow = [], 0.0, {}
    for b, e, used in use.stretches():
        if e - b < STRETCH:
            short += e - b
            continue
        ran = [(s, names, do) for s, names, do in code_in(trace, b, e)][:5]
        inside = collections.Counter()
        for cause, took, span, *_ in split(trace, path, b, e):
            inside[_label(span), cause] += took
        programs = [f'{row["n"]} {row.get("w", "")}'.strip() for row in trace.spans.values() if row['ty'] == 'program' and min(row['e'], e) - max(row['b'], b) > (e - b) / 4][:5]
        step = next((row['n'] for row in reversed(steps) if row['b'] <= b + 0.005), '')
        entry = {'from': round(b - root['b'], 1), 'to': round(e - root['b'], 1), 'seconds': round(e - b, 1), 'cores': round(used, 2), 'step': step, 'programs': programs,
                 'code': [{'seconds': s, 'stack': names, 'call': do} for s, names, do in ran],
                 'path': [{'seconds': round(s, 2), 'who': who, 'cause': cause} for (who, cause), s in inside.most_common(4)]}
        few.append(entry)
        first = ran[0] if ran else None
        place = (first[1][0] if first[1] else '') if first else (path_place(entry, chain) or '')
        found = narrow.setdefault((step, tuple(programs[:2]), place), {'kind': 'few cores', 'saves': 0.0, 'seconds': 0.0, 'cpu': 0.0, 'spots': [], 'place': place, 'calls': collections.Counter()})
        found['saves'] += (e - b) * (1 - used / cores)
        found['seconds'] += e - b
        found['cpu'] += (e - b) * used
        found['spots'].append(entry)
        for s, _, do in ran:
            found['calls'][do or 'Python code'] += s
    for (step, programs, _), found in narrow.items():
        longest = max(found['spots'], key=lambda row: row['seconds'])
        wastes.append({'kind': 'few cores', 'saves': round(found['saves'], 1), 'seconds': round(found['seconds'], 1), 'place': found['place'],
                       'text': f'{found["cpu"] / found["seconds"]:.1f} of {cores} cores ' + (f'in {len(found["spots"])} stretches, the longest ' if len(found['spots']) > 1 else '') + f'from {_clock(longest["from"])} to {_clock(longest["to"])}' + (f' in step "{step}"' if step else '') + ''.join(f', program {name}' for name in programs),
                       'detail': ', '.join(f'{s:.1f} s of it in {do}' for do, s in found['calls'].most_common(2))})
    few.sort(key=lambda row: -row['seconds'])
    held = held_back(trace, use, cores)
    seconds = each_second(trace, use, root, pieces, cores)
    grouped = {}
    for row in held:
        first = row['by'][0]
        found = grouped.setdefault((first['cause'], first['place']), {'kind': 'jobs held back', 'saves': 0.0, 'seconds': 0.0, 'cpu': 0.0, 'most': 0, 'first': first, 'place': first['place']})
        found['saves'] += row['seconds'] * row['free_cores'] / cores
        found['seconds'] += row['seconds']
        found['cpu'] += row['seconds'] * row['cores']
        found['most'] = max(found['most'], row['most_waiting'])
        row['from'], row['to'] = round(row.pop('b') - root['b'], 2), round(row.pop('e') - root['b'], 2)
    for found in grouped.values():
        first = found.pop('first')
        wastes.append({**found, 'saves': round(found['saves'], 2), 'seconds': round(found['seconds'], 2), 'text': f'up to {found.pop("most")} jobs held back, {CAUSES[first["cause"]]}, while {found.pop("cpu") / found["seconds"]:.1f} of {cores} cores worked',
                       'detail': _promise(first['facts']) or '; '.join(first['why'])})
    kept, last = _kept(trace, before)
    for name, cache in kept.items():
        if cache['missed'] and cache['seconds_of_missed'] >= WORTH:
            wastes.append({'kind': 'kept result missed', 'saves': round(cache['seconds_of_missed'] / beside, 2), 'seconds': cache['seconds_of_missed'], 'place': next(iter(cache['places']), ''),
                           'text': f'{name}: {cache["missed"]} of {cache["asked"]} not found', 'detail': '; '.join(f'{n} {why}' for why, n in list(cache['why'].items())[:3])})
    wastes.sort(key=lambda row: (-row['saves'], -row['seconds']))

    work = {'kept': last, 'spans': {}, 'files': {}}
    for row in trace.spans.values():
        if row.get('key') and row['e'] - row['b'] >= WORTH:
            found = work['spans'].setdefault(f'{row["ty"]}|{row["n"]}|{row["key"]}', [0.0, ' '.join(filter(None, (row['n'], row.get('w', '')))), row.get('by') or row.get('a', '')])
            found[0] = round(found[0] + row['e'] - row['b'], 2)
    for (what, full, version), (count, size, took, places, name) in files.items():
        if version and what != 'append' and (took >= 0.01 or size >= 1 << 20):
            work['files'][f'{what}|{full}|{version}'] = [round(took, 3), size, name, next(iter(places), '')]
    same = [(key, row, before['spans'][key]) for key, row in work['spans'].items() if key in before.get('spans', {})]
    same_files = [(row, before['files'][key]) for key, row in work['files'].items() if key in before.get('files', {})]
    again_last = {
        'work': sorted(({'what': key.split('|')[0], 'name': row[1], 'seconds': row[0], 'seconds_last': old[0], 'place': row[2]} for key, row, old in same), key=lambda row: -row['seconds']),
        'files': {'count': len(same_files), 'mb': round(sum(row[1] for row, _ in same_files) / 1e6, 1), 'seconds': round(sum(row[0] for row, _ in same_files), 2)},
    }
    programs = collections.defaultdict(lambda: [0, 0.0, 0.0, 0, 0, 0])
    for row in trace.spans.values():
        if row['ty'] == 'program':
            found = programs[row['n']]
            found[0] += 1
            for at, value in ((1, row['e'] - row['b']), (2, row.get('c') or 0.0), (4, row.get('r', 0)), (5, row.get('z', 0))):
                found[at] += value
            found[3] = max(found[3], row.get('m', 0))
    whole_io = use.between(root['b'], root['e'])
    counted = collections.Counter()
    for (what, *_), (_, size, *_) in files.items():
        counted['read' if what in ('read', 'copy') else 'hash' if what == 'hash' else 'written'] += size
    total = {
        'schema': SCHEMA, 'id': folder.name, 'tool': head['name'], 'command': head.get('cmd'), 'seconds': round(wall, 2), **whole_io,
        'beside': round(beside, 2), 'causes': {cause: round(value, 2) for cause, value in causes.most_common()}, 'path_sum': round(sum(causes.values()), 2),
        'steps': table, 'path': on_path, 'wastes': wastes, 'held_back': held, 'each_second': seconds, 'below_all': below_all(seconds, cores), 'all_cores': cores, 'few_cores': few, 'few_cores_short_seconds': round(short, 1), 'again_files': again_files, 'again_work': again_spans,
        'kept': kept, 'again_since_last': again_last,
        'programs': sorted(({'name': name, 'times': n, 'seconds': round(s, 2), 'cpu_seconds': round(c, 2), 'most_memory_mb': m >> 20, 'read_mb': round(r / 1e6, 1), 'written_mb': round(w / 1e6, 1)} for name, (n, s, c, m, r, w) in programs.items()), key=lambda row: -row['seconds']),
        'files_counted_mb': {key: round(value / 1e6, 1) for key, value in counted.items()},
        'processes': len(trace.heads), 'spans': len(trace.spans), 'added_up': sum(row['m'] for row in trace.sums), 'own_seconds': round(sum(trace.own.values()), 3),
        'troubles': [f'{row["text"]} ({row["tag"]})' for row in trace.troubles] + ([f'{trace.broken} lines could not be read'] if trace.broken else []),
    }
    return total, work


def path_place(entry, chain):
    """Where the longest part of a stretch is in the code, when no stack was seen."""
    who = entry['path'][0]['who'] if entry['path'] else None
    return next((key[3] for key, row in chain if row['label'] == who), None)


def last_like(folder):
    """The report and the work of the last job of the same kind: the same title, else the same tool and first word."""
    folder = Path(folder)
    mine = _json(folder / 'status.json')
    title = str(mine.get('title', ''))
    other = None
    try:
        rows = sorted((p for p in folder.parent.iterdir() if p.name < folder.name and (p / REPORT).is_file()), reverse=True)
    except OSError:
        return None, {}
    for path in rows:
        found = str(_json(path / 'status.json').get('title', ''))
        if found == title:
            other = path
            break
        if other is None and found.split(' ')[:2] == title.split(' ')[:2]:
            other = path
    return (_json(other / REPORT), _json(other / WORK)) if other else (None, {})


def _json(path):
    try:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def compare(now, last):
    """What changed since the last job of the same kind."""
    if not last:
        return None
    steps = collections.OrderedDict()
    for at, value in ((0, last), (1, now)):
        for row in value['steps']:
            steps.setdefault(row['name'], [None, None])
            steps[row['name']][at] = (steps[row['name']][at] or 0.0) + row['seconds']
    rows = [{'step': name, 'last': a, 'now': b, 'difference': round((b or 0.0) - (a or 0.0), 2)} for name, (a, b) in steps.items()]
    return {
        'id': last['id'], 'seconds_last': last['seconds'], 'difference': round(now['seconds'] - last['seconds'], 2),
        'steps': sorted(rows, key=lambda row: -abs(row['difference'])),
        'causes': {cause: round(now['causes'].get(cause, 0.0) - last['causes'].get(cause, 0.0), 2) for cause in {**last['causes'], **now['causes']}},
    }


def finish(folder):
    """Write the report of a job that ends. Returns a line for the log."""
    folder, began = Path(folder), time.perf_counter()
    trace = read(folder)
    if trace is None:
        return ''
    last, before = last_like(folder)
    made = build(folder, trace, before)
    if made is None:
        return ''
    value, work = made
    value['since_last'] = compare(value, last)
    (folder / WORK).write_text(json.dumps(work, separators=(',', ':')), encoding='utf-8')
    _pack(folder)
    value['report_seconds'] = round(time.perf_counter() - began, 2)
    (folder / REPORT).write_text(json.dumps(value, indent=1), encoding='utf-8')
    (folder / TEXT).write_text(text_of(value), encoding='utf-8', newline='\n')
    return f'where the time went and what to repair first: {folder / TEXT}'


def ended(folder):
    """Whether a job is over, also when it was killed."""
    import rut_job_log

    value = rut_job_log.settle(Path(folder))
    return bool(value) and value['state'] not in ('running', 'still')


def _pack(folder):
    """1 packed file instead of 1 per process. A process that still runs keeps its own."""
    done = []
    with gzip.open(folder / PACKED, 'ab', compresslevel=1) as out:
        for path in sorted((folder / FOLDER).glob('*.jsonl')):
            out.write(path.read_bytes())
            done.append(path)
    for path in done:
        try:
            path.unlink()
        except OSError:
            pass
    try:
        (folder / FOLDER).rmdir()
    except OSError:
        pass


def _clock(seconds):
    return f'{int(seconds) // 60}:{seconds % 60:04.1f}'


def _waste_lines(rows, top):
    small = [row for row in rows if row['seconds'] < WORTH]
    rows = [row for row in rows if row['seconds'] >= WORTH]
    for n, row in enumerate(rows[:top], 1):
        yield f'{n:3}. {row["saves"]:9.2f} s of {row["seconds"]:9.2f} s  {row["text"]}' + (f' ({row["jobs"]} jobs)' if row.get('jobs', 1) > 1 else '')
        if row['place']:
            yield f'{"":30}at {row["place"]}'
        if row['detail']:
            yield f'{"":30}{row["detail"]}'
    if len(rows) > top:
        yield f'     {len(rows) - top} more, {sum(row["seconds"] for row in rows[top:]):.1f} s in all, in {REPORT}'
    if small:
        yield f'     {len(small)} below {WORTH} s, {sum(row["seconds"] for row in small):.2f} s in all, in {REPORT}'


SAVES = ('The first number is the most that the job could end earlier, the second what it took in all threads together. Entries can overlap, so do not add them up: '
         'a wait also shows as a stretch on few cores.')


def text_of(value, top=30):
    out = [f'{value["id"]}: {value["seconds"]:.1f} s, {value["cores"]:.1f} cores on average (most {value["most_cores"]:.1f}), most memory {value["most_memory_mb"]} MB, '
           f'{value["read_mb"]} MB read, {value["written_mb"]} MB written, {value["processes"]} processes with detail', '',
           f'WHAT THE END OF THE JOB WAITED FOR (critical path, {value["path_sum"]:.1f} s)']
    out += [f'{seconds:10.2f} s  {100 * seconds / max(value["seconds"], 1e-9):5.1f} %  {CAUSES.get(cause, cause)}' for cause, seconds in value['causes'].items() if seconds >= 0.005]
    out += ['', f'WASTES, LARGEST FIRST. {SAVES}', *_waste_lines(value['wastes'], top), '', 'STEPS: from, seconds, cores on average and most, most memory, read and written, causes on the critical path']
    for row in value['steps']:
        if row['process']:
            continue
        causes = ', '.join(f'{cause} {seconds:.1f}' for cause, seconds in list(row['causes'].items())[:6])
        out.append(f'{_clock(row["from"]):>8} {row["seconds"]:9.2f} s  {row["cores"]:5.1f} {row["most_cores"]:5.1f}  {row["most_memory_mb"]:6} MB  {row["read_mb"]:8.1f} {row["written_mb"]:8.1f} MB  {row["name"]}: {causes}')
    inner = {}
    for row in value['steps']:
        if row['process']:
            found = inner.setdefault((row['process'].split(' ')[1], row['name']), [0, 0.0, 0.0, row, collections.Counter()])
            found[0] += 1
            found[1] += row['seconds']
            found[2] += row['cpu_seconds']
            found[3] = max(found[3], row, key=lambda one: one['seconds'])
            found[4].update(row['causes'])
    if inner:
        out += ['', 'STEPS OF THE PROGRAMS IT STARTED: times, seconds in all, cores on average, causes of their own time, the longest one']
        for (program, name), (count, seconds, cpu, longest, causes) in sorted(inner.items(), key=lambda item: -item[1][1])[:top]:
            out.append(f'{count:6} {seconds:9.2f} s  {cpu / max(seconds, 1e-9):5.1f}  {program} {name}: ' + ', '.join(f'{cause} {took:.1f}' for cause, took in causes.most_common(6)) + f'; longest {longest["seconds"]:.1f} s from {_clock(longest["from"])}, {longest["process"]}')
    out += ['', 'THE CRITICAL PATH BY WHAT RAN ON IT']
    for row in value['path'][:top]:
        out.append(f'{row["seconds"]:10.2f} s  {row["cause"]:9} {row["who"]}' + (f', {row["what"]}' if row['what'] and row['what'] not in row['who'] else '') + (f' at {row["place"]}' if row['place'] else ''))
        out += [f'{"":24}{c["seconds"]:.1f} s {c["place"]}' for c in row.get('code', ())]
    if value.get('held_back'):
        out += ['', 'JOBS HELD BACK: from, to, seconds, jobs at once, cores that worked meanwhile, by what']
        for row in value['held_back'][:top]:
            out.append(f'{_clock(row["from"]):>8} to {_clock(row["to"])}  {row["seconds"]:7.2f} s  {row["most_waiting"]:3} jobs  {row["cores"]:5.1f} cores')
            out += [f'{"":12}{b["seconds"]:7.2f} s  {b["times"]} times {b["cause"]}, {b["what"]} at {b["place"]}: {_promise(b["facts"]) or "; ".join(b["why"]) or "no reason was given"}' for b in row['by'][:3]]
    if value.get('each_second'):
        rows, all_cores = value['each_second'], value['all_cores']
        out += ['', f'CORES IN USE PER SECOND, of {all_cores}; the jobs ready then are in {REPORT}']
        out += [f'{_clock(rows[n]["at"]):>8}  ' + ' '.join(f'{row["cores"]:3.0f}' for row in rows[n : n + 30]) for n in range(0, min(len(rows), 30 * top), 30)]
        low = value['below_all']
        out += ['', f'WHY A FREE CORE HAD NO JOB: from, to, cores, most jobs ready, cause ({sum(row["to"] - row["from"] for row in low)} s below {all_cores * ALL:.0f} cores)']
        out += [f'{_clock(row["from"]):>8} to {_clock(row["to"])}  {row["cores"]:5.1f} cores  {row["ready"]:5.0f} ready  {CAUSES.get(row["cause"], row["cause"])}: {row["why"]}' for row in sorted(sorted(low, key=lambda row: (row['from'] - row['to']) * (all_cores - row['cores']))[:top], key=lambda row: row['from'])]
    if value['few_cores']:
        out += ['', f'STRETCHES BELOW {FEW:.0f} CORES ({value["few_cores_short_seconds"]} s more in stretches shorter than {STRETCH:.0f} s)']
        for row in value['few_cores'][:top]:
            out.append(f'{_clock(row["from"]):>8} to {_clock(row["to"])}  {row["seconds"]:7.1f} s  {row["cores"]:.1f} cores  step "{row["step"]}" {", ".join(row["programs"])}')
            out += [f'{"":12}{c["seconds"]:7.1f} s  ' + ' < '.join(c['stack'][:4]) + (f' in {c["call"]}()' if c['call'] else '') for c in row['code'][:3]]
            if not row['code']:
                out += [f'{"":12}{c["seconds"]:7.1f} s  {c["who"]}, {c["cause"]}' for c in row['path'][:3]]
    for title, rows in (('THE SAME FILE AGAIN', value['again_files']), ('THE SAME WORK AGAIN', [row for row in value['again_work'] if row['same'] == 'arguments'])):
        if rows:
            out += ['', f'{title} ({len(rows)}, {sum(r["seconds_again"] for r in rows):.1f} s)']
            out += [f'{r["seconds_again"]:10.2f} s  {r["what"]} {r["times"]} times  {r["name"]}  by ' + ', '.join(f'{at or "no code of RUT"} ({n})' for at, n in list(r['places'].items())[:3]) for r in rows[:top] if r['seconds_again'] >= 0.01]
    if value['kept']:
        out += ['', 'KEPT RESULTS']
        for name, row in value['kept'].items():
            out.append(f'  {name}: asked {row["asked"]}, found {row["found"]}, missed {row["missed"]} ({row["seconds_of_missed"]} s)')
            out += [f'      {n} times {why}, for example {row["examples"].get(why, "")}' for why, n in list(row['why'].items())[:top]]
    if value['programs']:
        out += ['', 'PROGRAMS: times, seconds, CPU seconds, most memory, read and written']
        out += [f'{r["times"]:7} {r["seconds"]:10.2f} s {r["cpu_seconds"]:10.2f} s {r["most_memory_mb"]:6} MB {r["read_mb"]:9.1f} {r["written_mb"]:9.1f} MB  {r["name"]}' for r in value['programs'][:top]]
    if last := value.get('since_last'):
        out += ['', f'SINCE THE LAST JOB OF THIS KIND ({last["id"]}, {last["seconds_last"]:.1f} s): {last["difference"]:+.1f} s']
        out += [f'{row["difference"]:+10.2f} s  step "{row["step"]}"' + (' is new' if row['last'] is None else ' is gone' if row['now'] is None else '') for row in last['steps'][:top] if abs(row['difference']) >= WORTH]
        out += [f'{seconds:+10.2f} s  {CAUSES.get(cause, cause)}' for cause, seconds in sorted(last['causes'].items(), key=lambda item: -abs(item[1])) if abs(seconds) >= WORTH]
        again = value['again_since_last']
        out.append(f'  Done again with the same arguments as then: {len(again["work"])} jobs and programs, {sum(row["seconds"] for row in again["work"]):.1f} s; {again["files"]["count"]} unchanged files, {again["files"]["mb"]} MB')
        out += [f'{row["seconds"]:10.2f} s  {row["what"]} {row["name"]} at {row["place"]}' for row in again['work'][:10]]
    out += ['', f'How this was measured: {value["spans"]} spans and {value["added_up"]} short ones added up, the recording itself used {value["own_seconds"]} CPU seconds and this report {value.get("report_seconds", 0)} s. '
            f'Files counted by name: {value["files_counted_mb"]} MB; what programs without detail read only shows in their totals.']
    out += [f'Not recorded: {text}' for text in value['troubles']]
    return '\n'.join(out) + '\n'


# ---------------------------------------------------------------- many jobs at once


def together(folders):
    """The wastes of many jobs in 1 list: the same place and kind added up."""
    reports, without = [], []
    for folder in map(Path, folders):
        value = _json(folder / REPORT)
        if not value:
            try:
                if ended(folder):  # its process could not write it: a job of the program itself, or one that was stopped
                    finish(folder)
                    value = _json(folder / REPORT)
            except Exception as problem:
                without.append(f'{folder.name}: {problem!r}')
                continue
        if not value:
            try:
                made = build(folder)
            except Exception as problem:
                without.append(f'{folder.name}: {problem!r}')
                continue
            if made is None:
                without.append(f'{folder.name}: no detail was recorded')
                continue
            value = made[0]
        reports.append(value)
    rows, causes, steps = {}, collections.Counter(), {}
    for value in reports:
        causes.update(value['causes'])
        for row in value['wastes']:
            # The same kind of waste at the same place, whatever its numbers and names are.
            key = row['kind'], row['place'] or re.sub(r'"[^"]*"|\d+', '#', row['text']), row['text'].split(':')[0] if row['kind'] == 'wait' else ''
            found = rows.setdefault(key, {**row, 'saves': 0.0, 'seconds': 0.0, 'in': {}})
            found['saves'] = round(found['saves'] + row['saves'], 2)
            found['seconds'] = round(found['seconds'] + row['seconds'], 2)
            found['in'][value['id']] = round(found['in'].get(value['id'], 0.0) + row['saves'], 2)
        for row in value['steps']:
            found = steps.setdefault(row['name'], {'seconds': 0.0, 'cpu_seconds': 0.0, 'jobs': set()})
            found['seconds'] += row['seconds']
            found['cpu_seconds'] += row['cpu_seconds']
            found['jobs'].add(value['id'])
    for row in rows.values():
        row['jobs'] = len(row['in'])
    return {
        'schema': SCHEMA, 'jobs': [{key: value[key] for key in ('id', 'seconds', 'cores')} for value in reports], 'without': without, 'seconds': round(sum(value['seconds'] for value in reports), 1),
        'causes': {cause: round(seconds, 2) for cause, seconds in causes.most_common()}, 'wastes': sorted(rows.values(), key=lambda row: (-row['saves'], -row['seconds'])),
        'steps': sorted(({'name': name, 'seconds': round(row['seconds'], 1), 'cores': round(row['cpu_seconds'] / max(row['seconds'], 1e-9), 2), 'jobs': len(row['jobs'])} for name, row in steps.items()), key=lambda row: -row['seconds']),
        'reports': reports if len(reports) == 1 else [],
    }


def text_of_all(value, top=30):
    if len(value['jobs']) == 1:
        return text_of(value['reports'][0], top)
    out = [f'{len(value["jobs"])} jobs, {value["seconds"]} s', '', 'WHAT THE ENDS OF THE JOBS WAITED FOR']
    out += [f'{seconds:10.2f} s  {100 * seconds / max(value["seconds"], 1e-9):5.1f} %  {CAUSES.get(cause, cause)}' for cause, seconds in value['causes'].items() if seconds >= 0.005]
    out += ['', f'WASTES OF ALL JOBS, LARGEST FIRST. {SAVES}', *_waste_lines(value['wastes'], top), '', 'STEPS: seconds, cores on average, jobs']
    out += [f'{row["seconds"]:10.1f} s  {row["cores"]:5.1f}  {row["jobs"]:4}  {row["name"]}' for row in value['steps'][:top]]
    if value['without']:
        out += ['', f'{len(value["without"])} jobs without a report: ' + '; '.join(value['without'][:top])]
    return '\n'.join(out)
