"""The assets that a port cannot make, each with its reason, so that the others are still ported."""
import errno
import threading
import traceback
from concurrent.futures import BrokenExecutor
from pathlib import Path


def ends_run(error, cancel=None):
    """A cancel, a full disk, no memory or a lost worker concerns the run and not 1 asset."""
    return (
        isinstance(error, (InterruptedError, MemoryError, BrokenExecutor))
        or getattr(error, 'errno', None) == errno.ENOSPC
        or (cancel is not None and cancel.is_set())
    )


def _origins(row):
    return row.get('_origin_ids') or [row['id']]


class Refusals:
    """What the user chose, and what of it is refused. A row of the conversion belongs to 1 or more chosen assets
    (`_origin_ids`): a material that cannot be made also stops the chosen models that wear it."""

    def __init__(self, rows, emit, cancel=None):
        self.paths = {row['id']: str(row['path']) for row in rows}
        self.failed = {}
        self.errors = []
        self.blocked = []
        self._emit, self._cancel, self._lock = emit, cancel, threading.Lock()

    def refuse(self, row, error):
        """Call it while the error is handled: an error that ends the run is raised again."""
        if ends_run(error, self._cancel):
            raise error
        reason = str(error)
        if not isinstance(error, (ValueError, OSError, RuntimeError)):
            reason = f'RePort has a fault: {type(error).__name__}: {error}'
            if self._emit:
                self._emit({'kind': 'log', 'message': ''.join(traceback.format_exception(error))})
        with self._lock:
            self.errors.append(error)
            for origin in _origins(row):
                if origin in self.failed:
                    continue
                path = self.paths.get(origin, str(row['path']))
                own = Path(path).name.casefold() == Path(row['path']).name.casefold()
                text = reason if own else f'{Path(row["path"]).name}: {reason}'
                self.failed[origin] = {'id': origin, 'path': path, 'reason': text}
                if self._emit:
                    self._emit({'kind': 'asset', 'id': origin, 'path': path, 'status': 'Failed', 'reason': text})
                    self._emit({'kind': 'log', 'message': f'Not ported: {path}: {text}'})

    def ready(self, rows):
        """The rows that can go on. The others are refused with what their inspection found."""
        for row in rows:
            missing = [str(value) for value in row.get('missing_dependencies') or ()]
            if str(row.get('status', '')).lower() == 'ready' and not missing:
                continue
            self.blocked.append(row)
            notes = [str(row.get('note') or ''), *(value for value in missing if value not in str(row.get('note')))]
            self.refuse(row, ValueError(', '.join(filter(None, notes)) or str(row.get('status'))))
        return self.wanted(rows)

    def wants(self, row):
        return any(origin not in self.failed for origin in _origins(row))

    def wanted(self, rows):
        return [row for row in rows if self.wants(row)]

    def left(self):
        return sum(origin not in self.failed for origin in self.paths)

    def none_left(self, options, emit):
        """Raise what stopped the port when nothing of the selection is left."""
        if self.left():
            return
        from port_dependencies import ensure_dependencies_ready

        if len(self.blocked) == len(self.errors):
            ensure_dependencies_ready(self.blocked, options, emit)
        error = self.errors[0] if len(self.errors) == 1 else ValueError(
            'No asset could be ported:\n' + '\n'.join(f'{item["path"]}: {item["reason"]}' for item in self.failed.values())
        )
        error.refused = list(self.failed.values())
        raise error
