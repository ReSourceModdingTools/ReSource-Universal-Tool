"""How far the install of a bundled mod is, for a caller that shows a bar.

A build prints a line for each thing it does. timeline.json beside a recipe holds when each of these lines came in a
measured build, as parts of the whole time. A build that prints the same line is as far as the measured one was.
Lines that are not in the timeline change nothing, and the value never goes back.
"""

import json
import sys
import threading
import time
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402


FILE = 'timeline.json'
TAG = 'bundled-progress'  # then: mod number, number of mods, parts of 1000 of the whole install or -1 when not known, seconds left or -1
STEPS = 500  # lines closer together than 1 of this many parts of the time show no difference on a bar


def measured(folder):
    """The timeline of a mod; empty when its build was never measured."""
    path = Path(folder) / FILE
    return json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {}


class Progress:
    """A text stream that takes the place of stderr: it passes each line on and says how far the build is."""

    def __init__(self, out, folder, work=None, plan=None, at=0, clock=time.monotonic):
        """plan: measured seconds of each mod of this install, None for a build that was never measured. at: this mod's place in it."""
        self.out, self.clock, self.plan, self.at = out, clock, plan, at
        self.work = [str(work), Path(work).as_posix()] if work else []
        data = measured(folder)
        self.seconds = data.get('seconds', 0)
        self.known = {(text, n): part for text, n, part in data.get('lines', ())}
        self.seen, self.times, self.part, self.rest = Counter(), [], 0.0, {}
        self.lock, self.start = threading.Lock(), clock()
        self.tell()

    def key(self, line):
        for folder in self.work:  # a new folder each time
            line = line.replace(folder, '')
        return line.strip()

    def tell(self):
        self.told = self.clock()
        plan = self.plan or [self.seconds or None]
        parts = left = -1
        if None not in plan:
            # This PC against the measured one, trusted more the further the build is.
            pace = (self.clock() - self.start) / (self.part * self.seconds) if self.part else 1
            pace = pace * self.part + 1 - self.part
            rest = self.seconds * (1 - self.part) + sum(plan[self.at + 1 :])
            parts = int(1000 * (1 - rest / sum(plan))) if sum(plan) else 0
            left = round(rest * pace)
        with rut_job_log.quiet():
            self.out.write(f'{TAG} {self.at + 1} {len(plan)} {parts} {left}\n')
        self.out.flush()

    def write(self, text):
        with self.lock:
            me = threading.get_ident()
            *lines, self.rest[me] = (self.rest.get(me, '') + text).split('\n')
            for line in lines:
                if not (key := self.key(line)):
                    continue
                self.out.write(line + '\n')
                if key.startswith(rut_job_log.WORKING):  # comes by the clock, so it marks no place in a build
                    continue
                self.seen[key] += 1
                self.times.append((key, self.seen[key], self.clock() - self.start))
                part = self.known.get((key, self.seen[key]), 0)
                if part > self.part or self.clock() - self.told >= 1:
                    self.part = max(part, self.part)
                    self.tell()
            self.out.flush()
        return len(text)

    def flush(self):
        self.out.flush()

    def timeline(self):
        """The timeline of this build, for the mod's folder."""
        total, last, lines = self.clock() - self.start, 0.0, []
        for key, n, at in self.times:
            if (part := at / total) - last >= 1 / STEPS:
                lines.append([key, n, round(part, 4)])
                last = part
        return {'seconds': round(total), 'lines': lines}
