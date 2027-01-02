"""Resolve exact declared source libraries inside an explicit asset root."""

from pathlib import Path
from collections import OrderedDict
import hashlib
import sys
import threading

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import file_facts  # noqa: E402
from .project import ProjectError, _include_records
from .rigs import parse_skeleton
from .format_profiles import limit

_INCLUDE_CACHE = OrderedDict()
_INCLUDE_CACHE_LOCK = threading.Lock()


def _declared_includes(data):
    """Decode immutable metadata once per exact source content, not per model.

    Retain only declared identity/name pairs, never complete source buffers or
    filesystem bindings. The
    root containment, cycle and graph-budget checks remain per traversal.
    """
    key = (len(data), hashlib.sha256(data).digest())
    with _INCLUDE_CACHE_LOCK:
        if key in _INCLUDE_CACHE:
            _INCLUDE_CACHE.move_to_end(key)
            return _INCLUDE_CACHE[key]
    skeleton = parse_skeleton(data)
    records = tuple((record['identity'], record['name']) for record in _include_records(data, skeleton.version))
    # Concurrent decoders may compute the same immutable result; publication is
    # bounded and deterministic and does not serialize unrelated parsing work.
    with _INCLUDE_CACHE_LOCK:
        _INCLUDE_CACHE[key] = records
        _INCLUDE_CACHE.move_to_end(key)
    return records


def resolve_libraries(source, *, root=None, absent=None):
    """{identity: file}. A library that is not there is an error, or is added to absent when that list is given."""
    source = Path(source).resolve(strict=True)
    if root is None:
        models = next((p for p in source.parents if p.name.casefold() == 'models'), None)
        root = models.parent if models else None
    root = Path(root).resolve(strict=True) if root is not None else None
    bindings = {}
    visited = set()
    active = set()

    def open_model(path):
        """The includes a model declares, or None for a model that is done already."""
        path = path.resolve(strict=True)
        if path in active:
            raise ProjectError('Cyclic source include graph')
        if path in visited:
            return None
        before = path.stat()
        size = before.st_size
        if size > limit('file_bytes'):
            raise ProjectError(f'{path.name} is larger than its signed int32 offsets reach')
        # A file that this process has looked into and that did not change is not read again.
        records = file_facts.fact(path, 'includes', _declared_includes)
        after = path.stat()
        if (
            before.st_dev,
            before.st_ino,
            before.st_size,
            before.st_mtime_ns,
            before.st_ctime_ns,
        ) != (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise ProjectError('Source include file changed while reading')
        visited.add(path)
        active.add(path)
        return path, iter(records)

    # Neither the format nor the engine limits how deep includes go, so the walk keeps its own stack.
    stack = [open_model(source)]
    while stack:
        path, records = stack[-1]
        record = next(records, None)
        if record is None:
            active.remove(path)
            stack.pop()
            continue
        identity, name = record
        candidate = root.joinpath(*name.replace('\\', '/').split('/')) if root is not None else None
        if candidate is None or not candidate.is_file():
            if absent is None:
                raise ProjectError(f'The animation file {name} that the model uses was not found')
            if name not in absent:
                absent.append(name)
            continue
        resolved = candidate.resolve(strict=True)
        if root not in resolved.parents or candidate.is_symlink():
            raise ProjectError('Included library leaves the explicit source root')
        if identity in bindings and bindings[identity] != resolved:
            raise ProjectError('Declared library identity resolves to conflicting paths')
        bindings[identity] = resolved
        opened = open_model(resolved)
        if opened:
            stack.append(opened)
    return bindings
