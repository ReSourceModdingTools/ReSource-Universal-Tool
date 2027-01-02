"""Notices that a game stands still, and tells a hang from a slow load by what its threads do.

The Live Console plugin writes down when the main thread and the server began their last frame. How long a game may be
without one is not fixed: it is what Windows itself calls not responding, or the longest pause this game had before in
the same state, whichever is more. While a level loads, a pause counts only when nothing in the game works either.
"""

from __future__ import annotations

import struct
import time

from . import live_files, live_process, live_stack
from .live_log import FOLDER

NOTE, MAGIC = 'frames.bin', b'RLCBEAT1'
HEAD, ROW = struct.Struct('<8s3Q'), struct.Struct('<16s2Q2d')
STACKS = 'stacks.txt'
LOADS = 'starting', 'loading'


def beats(game, pid):
    """{part: {thread, count, last, longest}}, times in seconds, or None when the plugin of this game writes none."""
    try:
        data = (game / FOLDER / NOTE).read_bytes()
        magic, owner, _, rows = HEAD.unpack_from(data)
        if magic != MAGIC or owner != pid:
            return None
        out = {}
        for i in range(rows):
            name, thread, count, last, longest = ROW.unpack_from(data, HEAD.size + i * ROW.size)
            if count:
                out[name.rstrip(b'\0').decode('ascii')] = dict(thread=thread, count=count, last=last / 1000, longest=longest / 1000)
        return out
    except (OSError, struct.error):
        return None


def system_limit():
    """After how many seconds Windows calls a window not responding on this computer."""
    import winreg

    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Control Panel\Desktop') as key:
            return int(winreg.QueryValueEx(key, 'HungAppTimeout')[0]) / 1000
    except (OSError, ValueError):
        return 5.0  # what Windows uses without the entry


class Stands:
    """Call look often. It gives what there is to tell, mostly nothing."""

    def __init__(self, game, pid, state, limit=None, desktop=None, clock=time.time, read=beats, effort=live_stack.effort,
                 stacks=live_stack.read, hung=live_process.hung, boxes=live_process.boxes):  # fmt: skip
        self.game, self.pid, self.state, self.desktop, self.clock = game, pid, state, desktop, clock
        self.given, self.system = limit, limit or system_limit()
        self.read, self.effort, self.stacks, self.hung, self.boxes = read, effort, stacks, hung, boxes
        self.before, self.since, self.longest, self.served = {}, {}, {}, False  # since: the state at the last frame
        self.told = self.sample = self.next_word = None  # told: the part that stands. sample: (time, effort) before
        self.worked, self.asked, self.answers, self.busy = clock(), 0.0, clock(), {}

    def enter(self, state):
        """The log says the game is in another state now: starting, loading, playable or menu."""
        if state != self.state:
            self.state, self.served, self.worked = state, False, self.clock()

    def limit(self):
        return self.given or max(self.system, self.longest.get(self.state, 0))

    def _beats(self, now):
        if found := self.read(self.game, self.pid):
            return found
        if now - self.asked >= 1:  # without the plugin Windows is asked, which knows only after its own limit
            self.asked = now
            if not self.hung(self.pid, self.desktop):
                self.answers = now
        return dict(main=dict(thread=None, count=None, last=self.answers))

    def _look_at_threads(self, now):
        """Keep since when nothing works: no thread is busy for most of the time, and nothing is read from a file."""
        if self.sample and now - self.sample[0] < 1:
            return
        new = self.effort(self.pid)
        if self.sample:
            over, (spent, had_read) = now - self.sample[0], self.sample[1]
            share = {tid: (used - spent.get(tid, 0)) / over for tid, used in new[0].items()}
            self.busy = {tid: part for tid, part in share.items() if part > 0.5}
            if self.busy or new[1] > had_read:
                self.worked = now
        self.sample = now, new

    def look(self, lines=False):
        """None, or {stands or goesOn or stillLoading, seconds, ...}. lines: the log has new ones."""
        now = self.clock()
        if lines:
            self.worked = now
        found, before = self._beats(now), self.before
        self.before = found
        for part, beat in found.items():
            if (old := before.get(part)) and old['last'] != beat['last']:
                pause = beat['last'] - old['last']
                was = self.since.get(part, self.state)
                self.since[part] = self.state
                self.longest[was] = max(self.longest.get(was, 0), pause)
                self.served = self.served or part == 'server'
                if self.told == part:
                    self.told = None
                    return dict(goesOn=part, seconds=round(pause, 1))
        if self.told:
            return None
        # A server frame is missed only where the server ran since the level can be played: a game that is connected to
        # another computer has none.
        parts = ['main'] + ['server'] * (self.served and self.state == 'playable')
        quiet = {part: now - found[part]['last'] for part in parts if part in found}
        if not quiet or max(quiet.values()) < 1:
            self.sample, self.next_word, self.busy, self.worked = None, None, {}, now
            return None
        self._look_at_threads(now)
        part = 'main' if quiet.get('main', 0) > self.limit() else max(quiet, key=quiet.get)
        if quiet[part] <= self.limit():
            return None
        if self.state in LOADS and now - self.worked <= self.limit():
            if quiet[part] < (self.next_word or 2 * self.limit()):
                return None
            self.next_word = 2 * quiet[part]
            return self._about(part, quiet[part], found, 'stillLoading')
        self.told = part
        return self._about(part, quiet[part], found, 'stands')

    def _about(self, part, seconds, found, key):
        main = found[part]['thread']
        out = {key: part, 'seconds': round(seconds, 1), 'state': self.state, 'longestBefore': round(self.longest.get(self.state, 0), 2),
               'works': main in self.busy if main else None, 'busyThreads': sorted(self.busy)}  # fmt: skip
        roles = {beat['thread']: f'{name.capitalize()} thread' for name, beat in found.items() if beat['thread']}
        try:
            out['messageBoxes'] = self.boxes(self.pid, self.desktop)
            if not self.stacks:
                return out | dict(stacksNotRead='RUT did not start this game, so its threads are not stopped for it')
            every = self.stacks(self.pid)
            every.sort(key=lambda one: (one['thread'] not in roles, one['thread'] not in self.busy))
            out['stacks'] = [one for one in every if one['thread'] in roles or one['thread'] in self.busy]
            out['roles'] = {str(tid): role for tid, role in roles.items()}
            file = self.game / FOLDER / STACKS
            live_files.write(file, live_stack.text(every, roles) + '\n')
            out['allStacks'] = str(file)
        except OSError as error:  # what is known is told all the same
            out['stacksNotRead'] = str(error)
        return out


def text(one, frames=12):
    if 'goesOn' in one:
        return f"THE GAME GOES ON after {one['seconds']:g} s without a {one['goesOn']} frame"
    what = one.get('stands') or one['stillLoading']
    head = 'THE GAME STANDS STILL' if 'stands' in one else 'Still loading'
    out = [f"{head}: no {what} frame for {one['seconds']:g} s, state {one['state']}, longest pause before in it {one['longestBefore']:g} s"]
    if one['works'] is not None:
        out[0] += f". The {what} thread " + ('works without an end' if one['works'] else 'waits')
    others = len(one['busyThreads'])
    out.append(f'Busy threads: {others}' if others else 'No thread of the game is busy')
    out += [f'It shows a message: {box}' for box in one.get('messageBoxes', ())]
    if 'stacks' in one:
        roles = {int(tid): role for tid, role in one['roles'].items()}
        out += [live_stack.text(one['stacks'], roles, frames)] * bool(one['stacks']) + [f"All threads: {one['allStacks']}"]
    if 'stacksNotRead' in one:
        out.append(f"The stacks could not be read: {one['stacksNotRead']}")
    return '\n'.join(out)
