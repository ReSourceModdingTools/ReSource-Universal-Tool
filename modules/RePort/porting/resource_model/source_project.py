"""Resolve exact declared source libraries inside an explicit asset root."""

from pathlib import Path
from collections import OrderedDict
import hashlib
import threading
from .project import ProjectError, _include_records
from .rigs import parse_skeleton
from .concurrency import memory_byte_budget

_INCLUDE_CACHE = OrderedDict()
_INCLUDE_CACHE_LOCK = threading.Lock()
_INCLUDE_CACHE_BYTES = [0]


def _record_bytes(records):
    return sum(len(str(identity)) + len(str(name)) + 64 for identity, name in records) + 64


def _declared_includes(data):
    """Decode immutable metadata once per exact source content, not per model.

    Retain only declared identity/name pairs, never complete source buffers or
    filesystem bindings. Source bytes are still read and hashed on every call;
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
        if key not in _INCLUDE_CACHE:
            _INCLUDE_CACHE_BYTES[0] += _record_bytes(records)
        _INCLUDE_CACHE[key] = records
        _INCLUDE_CACHE.move_to_end(key)
        # Evict only when the retained metadata exceeds the measured memory allowance.
        while len(_INCLUDE_CACHE) > 1 and _INCLUDE_CACHE_BYTES[0] > memory_byte_budget():
            _INCLUDE_CACHE_BYTES[0] -= _record_bytes(_INCLUDE_CACHE.popitem(last=False)[1])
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
    total = 0

    def visit(path, depth):
        nonlocal total
        if depth > 32 or len(visited) >= 128:
            raise ProjectError('Source include graph exceeds bounded depth/model count')
        path = path.resolve(strict=True)
        if path in active:
            raise ProjectError('Cyclic source include graph')
        if path in visited:
            return
        before = path.stat()
        size = before.st_size
        total += size
        if size > 512 * 1024**2 or total > 1024**3:
            raise ProjectError('Source include graph exceeds the input byte budget')
        data = path.read_bytes()
        after = path.stat()
        if len(data) != size or (
            before.st_dev,
            before.st_ino,
            before.st_size,
            before.st_mtime_ns,
            before.st_ctime_ns,
        ) != (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise ProjectError('Source include file changed while reading')
        records = _declared_includes(data)
        visited.add(path)
        active.add(path)
        for identity, name in records:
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
            visit(resolved, depth + 1)
        active.remove(path)

    visit(source, 0)
    return bindings
