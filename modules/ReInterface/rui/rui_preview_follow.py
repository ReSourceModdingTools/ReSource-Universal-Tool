"""Resident reader: follows RUIs in a running game and prints their state whenever it changes.

arguments: HOST GAME_EXECUTABLE PID INSTANCE CONTROL_JSON...
stdout, one JSON object per line, always with "path":
  {"phase": "connecting" | "looking", "message": why nothing is shown yet}
  {"instances": how many are on screen, "state": captured state with its "preview_bindings"}
Ends when its stdin closes."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import json
import os
from pathlib import Path
import sys
from threading import Event, Thread
import time


class Follower:
    def __init__(self, path, pid, game, instance, emit):
        self.path, self.pid, self.game, self.instance, self.emit = path, pid, game, instance, emit
        self.context = self.instances = None
        self.said = self.shown = None
        self.live = self.key = self.bindings = None
        self.name = json.loads(path.read_text(encoding='utf-8-sig')).get('name', path.parent.name)

    def say(self, phase, message):
        if self.said != (phase, message):
            self.said, self.shown = (phase, message), None
            self.emit({'path': str(self.path), 'phase': phase, 'message': message})

    def close(self):
        context, self.context, self.instances = self.context, None, None
        self.live = self.key = self.bindings = None
        if context:
            context.__exit__(None, None, None)

    def step(self):
        from rui_preview_bindings import analyze_saved_project
        from rui_preview_live import open_capture

        try:
            if self.instances is None:
                context = open_capture(self.path, self.pid, self.game)
                self.instances = context.__enter__()
                self.context = context
            found = self.instances()
        except (KeyError, OSError, TypeError, ValueError) as error:
            self.close()
            self.say('connecting', str(error))
            return
        if not found:
            self.say('looking', f'{self.name} is not on screen in the game')
            return
        state = found[self.instance % len(found)]
        now = self.instances.game_time()
        key = json.dumps([len(found), state], sort_keys=True)
        try:
            if key != self.key:
                running = {}
                self.bindings = analyze_saved_project(
                    self.path, json.dumps(state['arguments']), numeric_samples=False, simulation=running
                )
                if self.live and 'live' in running and self.live['live'].time is not None:
                    running['live'].resume(self.live['live'])
                self.key, self.live = key, running if 'frames' in running else None
            state['preview_bindings'] = self.frame(now)
        except (KeyError, OSError, TypeError, ValueError) as error:
            self.say('looking', str(error))
            return
        shown = json.dumps([len(found), state], sort_keys=True)
        if shown == self.shown:
            return
        self.said, self.shown = None, shown
        self.emit({'path': str(self.path), 'instances': len(found), 'state': state})


    def frame(self, now):
        """The bindings with what the callback calculates at this game time."""
        bindings = {
            kind: {str(at): value for at, value in row.items()} if isinstance(row, dict) else row
            for kind, row in self.bindings.items()
        }
        if not self.live or now is None:
            return bindings
        (frame,) = self.live['frames']([now])
        self.live['live'].forget_past()
        if not frame['evaluated']:
            return bindings
        for kind in ('scalars', 'words', 'images', 'geometry', 'dimensions', 'text'):
            if isinstance(frame.get(kind), dict):
                bindings.setdefault(kind, {}).update({str(at): value for at, value in frame[kind].items()})
        for kind in ('transform_calls', 'transform_runs', 'hidden', 'approximate', 'error'):
            bindings.pop(kind, None)
            if kind in frame:
                bindings[kind] = frame[kind]
        return bindings


def main():
    requests, replies = os.fdopen(os.dup(0), 'rb'), os.fdopen(os.dup(1), 'w', encoding='utf-8', newline='\n')
    os.dup2(os.open(os.devnull, os.O_RDONLY), 0)
    os.dup2(2, 1)
    sys.stdout = sys.stderr
    root = Path(__file__).resolve().parents[3]
    sys.path[:0] = [str(rut_paths.ROOT / 'foundation/scripts'), str(root)]
    import universal_worker

    host, game, pid, instance, *paths = sys.argv[1:]
    universal_worker.HOST = Path(host).resolve()
    universal_worker.configure_paths()
    os.environ['RESOURCE_RETRIEVER_HOST'] = str(universal_worker.HOST)
    ended = Event()

    def wait():
        requests.read()
        ended.set()

    Thread(target=wait, daemon=True).start()

    def emit(reply):
        replies.write(json.dumps(reply, separators=(',', ':')) + '\n')
        replies.flush()

    followers = [Follower(Path(path), int(pid), Path(game), int(instance), emit) for path in paths]
    while not ended.is_set():
        started = time.monotonic()
        for follower in followers:
            follower.step()
        # As long resting as reading, so the reader never takes more than half a core from the game.
        ended.wait(max(time.monotonic() - started, 1 / 60))
    for follower in followers:
        follower.close()


if __name__ == '__main__':
    main()
