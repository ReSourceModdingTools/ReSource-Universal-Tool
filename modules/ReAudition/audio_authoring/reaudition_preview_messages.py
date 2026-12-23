"""Keep UI pipe writes off the real-time native audio service thread."""

from collections import deque
from threading import Condition, Thread
import json


class PreviewMessages:
    def __init__(self):
        self.condition = Condition()
        self.reliable = deque()
        self.meter = None
        self.closing = False
        self.failed = False
        self.thread = Thread(target=self._write, name="preview-ui-messages", daemon=True)
        self.thread.start()

    def send(self, kind, **fields):
        row = dict(type=kind, **fields)
        with self.condition:
            if self.failed or self.closing:
                return
            if kind == "meter":
                # Preserve waveform bins, but never queue obsolete meter frames.
                previous = self.meter
                if previous and previous.get("preview_id") == row.get("preview_id"):
                    bins = dict(previous.get("waveform", ()))
                    bins.update(row.get("waveform", ()))
                    row["waveform"] = list(bins.items())[-8192:]
                self.meter = row
            else:
                self.reliable.append(row)
                if kind in ("state", "error", "ready"):
                    self.meter = None
            self.condition.notify()

    def _write(self):
        try:
            while True:
                with self.condition:
                    self.condition.wait_for(lambda: self.reliable or self.meter is not None or self.closing)
                    if self.reliable:
                        row = self.reliable.popleft()
                    elif self.meter is not None:
                        row, self.meter = self.meter, None
                    elif self.closing:
                        return
                print(json.dumps(row, ensure_ascii=True), flush=True)
        except (OSError, ValueError):
            with self.condition:
                self.failed = True
                self.reliable.clear()
                self.meter = None

    def close(self):
        with self.condition:
            self.closing = True
            self.condition.notify()
        self.thread.join(timeout=1)
