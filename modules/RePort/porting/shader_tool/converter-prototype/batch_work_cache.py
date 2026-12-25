"""Scoped authored-work cache; never link or modify original input files.

Cache keys bind complete source bytes/options and producer identity. Child tools
opt in through RESOURCE_PORT_WORK_CACHE; callers can instead use cache_scope.
Receipts are checksummed and locked per key, including across local processes.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from collections import OrderedDict
from contextlib import contextmanager
from contextvars import ContextVar
import dds_header
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import time
import threading
import uuid

_SHARE_DDS = ContextVar('resource_share_dds', default=True)
_UNSET = object()
_SCOPE = ContextVar('resource_port_work_cache', default=_UNSET)


def cache_dir():
    value = _SCOPE.get()
    if value is not _UNSET:
        return value
    value = os.environ.get('RESOURCE_PORT_WORK_CACHE')
    return Path(value).expanduser().resolve() if value else None


@contextmanager
def worker_scope(path, *, share_dds=True):
    """Bind an existing parent lease in a conversion worker."""
    token = _SCOPE.set(Path(path).expanduser().resolve() if path else None)
    sharing = _SHARE_DDS.set(share_dds)
    try:
        yield
    finally:
        _SHARE_DDS.reset(sharing)
        _SCOPE.reset(token)


# Workers in one process share one retention lease per directory. The last
# worker releases it, so cleanup never races another active producer.
_LEASES = {}
_LEASE_LOCK = threading.RLock()


@contextmanager
def shared_lease(path, acquire):
    from contextlib import ExitStack

    key = (os.getpid(), path)
    with _LEASE_LOCK:
        if key not in _LEASES:
            stack = ExitStack()
            available = stack.enter_context(acquire(path))
            _LEASES[key] = [stack, available, 0]
        lease = _LEASES[key]
        lease[2] += 1
    try:
        yield lease[1]
    finally:
        with _LEASE_LOCK:
            lease[2] -= 1
            if not lease[2]:
                del _LEASES[key]
                lease[0].close()


@contextmanager
def cache_scope(path):
    token = _SCOPE.set(Path(path).expanduser().resolve() if path is not None else None)
    try:
        try:
            from universal_cleanup import cache_session
        except ModuleNotFoundError as error:
            if error.name != 'universal_cleanup':
                raise
            from contextlib import nullcontext

            cache_session = lambda root: nullcontext(True)
        with shared_lease(cache_dir(), cache_session) as available:
            if not available:
                _SCOPE.set(None)
            yield cache_dir()
    finally:
        _SCOPE.reset(token)


def _sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def _atomic(path, data, *, readonly=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('xb') as stream:
            # No flush to the disk itself: every reader checks the receipt's hash, so a torn file is made again.
            stream.write(data)
        if path.exists():
            path.chmod(stat.S_IREAD | stat.S_IWRITE)
        os.replace(temporary, path)
        if readonly:
            path.chmod(stat.S_IREAD)
    finally:
        if temporary.exists():
            temporary.unlink()


# Serialize local contenders before touching the cross-process directory.
# Windows may still have the old directory pending deletion after rmdir.
_LOCAL_LOCKS = tuple(threading.RLock() for _ in range(1024))


def _transient_lock_error(exc):
    return getattr(exc, 'winerror', None) in (5, 32, 33)


@contextmanager
def _lock(path):
    with _LOCAL_LOCKS[hash(path) % len(_LOCAL_LOCKS)]:
        start = time.monotonic()
        denied_since = None
        while True:
            try:
                path.mkdir(parents=False)
                break
            except FileExistsError:
                denied_since = None
            except PermissionError as exc:
                if not _transient_lock_error(exc):
                    raise
                if denied_since is None:
                    denied_since = time.monotonic()
                if time.monotonic() - denied_since >= 2:
                    raise
            if time.monotonic() - start > 120:
                raise RuntimeError(
                    'Work-cache key is locked; use a fresh cache after interrupted producers: ' + str(path)
                )
            time.sleep(0.025)
        try:
            yield
        finally:
            release = time.monotonic()
            while True:
                try:
                    path.rmdir()
                    break
                except PermissionError as exc:
                    if not _transient_lock_error(exc) or time.monotonic() - release >= 2:
                        raise
                    time.sleep(0.025)


def _receipt(path):
    try:
        # Receipts embed the full key identity, so their size follows the caller's inputs.
        with open(path, 'rb') as stream:
            data = stream.read()
        value = json.loads(data.decode('utf-8'))
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def _identity(namespace, inputs):
    if isinstance(inputs, bytes):
        inputs = {'key_material_sha256': hashlib.sha256(inputs).hexdigest(), 'key_material_bytes': len(inputs)}
    identity = {'schema': 'resource-work-cache-v1', 'namespace': namespace, 'inputs': inputs}
    key = hashlib.sha256(
        json.dumps(identity, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()
    ).hexdigest()
    return identity, key


def cached_bytes(namespace, key_material, producer, *, validator=None, remember=False):
    """Return verified output, invoking producer once per complete scoped key.

    validator checks content on hits as well as misses. A malformed/corrupt entry
    is rebuilt under the same key lock. Standalone/off calls always produce.
    remember keeps the output in this process, for small entries that are asked for often.
    """
    root = cache_dir()
    if root is None:
        output = producer()
        if validator:
            validator(output)
        return output
    if not re.fullmatch(r'[a-z][a-z0-9_-]{0,31}', namespace):
        raise ValueError('Unsafe work-cache namespace.')
    identity, key = _identity(namespace, key_material)
    return _cached_payload(root, identity, key, producer, validator, remember=remember)


# What this process already read or made and checked. The caller's lease keeps the files in place.
_PAYLOADS = OrderedDict()
_VERIFIED = {}
_MEMORY_LOCK = threading.Lock()


def _remember(blob, output):
    from shader_abi import _fits_in_memory, _workers

    with _MEMORY_LOCK:
        _PAYLOADS[blob] = output
        # Every worker process can hold the same payloads, so ask whether all of them fit.
        while len(_PAYLOADS) > 1 and not _fits_in_memory(sum(map(len, _PAYLOADS.values())) * _workers()):
            _PAYLOADS.popitem(last=False)


def _file_identity(path):
    info = os.stat(path)
    return info.st_ino, info.st_dev, info.st_size, info.st_mtime_ns


def _verified_sha(path):
    """The SHA-256 of a cache file. An unchanged file is read once per process."""
    identity = _file_identity(path)
    if (known := _VERIFIED.get(path)) and known[0] == identity:
        return known[1]
    digest = _sha(path)
    _VERIFIED[path] = identity, digest
    return digest


def _read_payload(blob, receipt, identity, validator, verified):
    """The finished entry, or None. A producer publishes the receipt last, so reading needs no lock."""
    record = _receipt(receipt)
    if record.get('identity') != identity:
        return None
    try:
        if verified is not None:
            output, digest = verified
            if _verified_sha(blob) != digest:
                return None
        else:
            output = blob.read_bytes()
            digest = hashlib.sha256(output).hexdigest()
        if len(output) != record.get('bytes') or digest != record.get('sha256'):
            return None
        if validator:
            validator(output)
        # Cleanup removes the entries first that went unused the longest.
        os.utime(receipt)
    except (OSError, ValueError, RuntimeError, struct.error):
        return None
    return output


def _cached_payload(root, identity, key, producer, validator=None, *, verified=None, remember=False):
    """verified is a private (immutable source bytes, SHA-256) pair for DDS."""
    folder = root / identity['namespace']
    blob = folder / (key + '.bin')
    receipt = folder / (key + '.json')
    if (output := _PAYLOADS.get(blob)) is not None:
        return output
    output = _read_payload(blob, receipt, identity, validator, verified)
    if output is None:
        folder.mkdir(parents=True, exist_ok=True)
        with _lock(folder / (key + '.lock')):
            # Another worker may have made it while this one waited.
            output = _read_payload(blob, receipt, identity, validator, verified)
            if output is None:
                output = _produce(blob, receipt, identity, key, producer, validator, verified)
    if remember:
        _remember(blob, output)
    return output


def _produce(blob, receipt, identity, key, producer, validator, verified):
    previous = _receipt(receipt)

    def counter(name):
        value = previous.get(name, 0)
        return value if type(value) is int and 0 <= value < 2**63 else 0

    if verified is not None:
        output, digest = verified
    else:
        output = producer()
        if type(output) is not bytes:
            raise ValueError('Work-cache producer must return bytes.')
        if validator:
            validator(output)
        digest = hashlib.sha256(output).hexdigest()
    # Straight to its place: only this producer holds the key, and a reader compares the bytes with the receipt.
    if os.path.exists(blob):
        # Projects may link the old file, so it is replaced and never written over.
        blob.chmod(stat.S_IREAD | stat.S_IWRITE)
        blob.unlink()
    with open(blob, 'xb') as stream:
        stream.write(output)
    blob.chmod(stat.S_IREAD)
    _VERIFIED[blob] = _file_identity(blob), digest
    record = {
        'identity': identity,
        'key': key,
        'bytes': len(output),
        'sha256': digest,
        'misses': counter('misses') + 1,
        'invalidations': counter('invalidations') + int(bool(previous)),
        'last_access_utc_seconds': time.time(),
    }
    _atomic(receipt, (json.dumps(record, indent=2) + '\n').encode())
    return output


def validate_dxbc(data):
    if len(data) < 32 or data[:4] != b'DXBC':
        raise ValueError('Invalid compiled DXBC cache payload.')
    size, count = struct.unpack_from('<II', data, 24)
    if size != len(data) or 32 + count * 4 > size:
        raise ValueError('Invalid compiled DXBC extent.')
    for index in range(count):
        offset = struct.unpack_from('<I', data, 32 + index * 4)[0]
        if offset < 32 + count * 4 or offset + 8 > size:
            raise ValueError('Invalid DXBC chunk offset.')
        length = struct.unpack_from('<I', data, offset + 4)[0]
        if offset + 8 + length > size:
            raise ValueError('Truncated DXBC chunk.')


def shared_dds(source):
    """Preassign a complete-DDS identity and own immutable cache copy.

    Call only after the material's slot/role admission checks. This never changes
    format, color space, alpha, mips or options; all header/payload bytes are key.
    """
    root = cache_dir()
    if root is None or not _SHARE_DDS.get():
        return None
    source = Path(source).resolve(strict=True)
    before = source.stat()
    data = source.read_bytes()
    after = source.stat()
    if (
        len(data) != before.st_size
        or before.st_size != after.st_size
        or before.st_mtime_ns != after.st_mtime_ns
        or not os.path.samestat(before, after)
    ):
        raise ValueError('DDS source changed during planning.')
    dds_header.parse(data)
    # The immutable snapshot supplies the key and the miss payload. On a hit,
    # verify the entire cache blob against both this digest and its receipt.
    digest = hashlib.sha256(data).hexdigest()
    size = len(data)
    descriptor = {'complete_dds_sha256': digest, 'bytes': size, 'texture_options': {}}
    identity, key = _identity('dds', descriptor)
    _cached_payload(root, identity, key, None, verified=(data, digest))
    owned = root / 'dds' / (key + '.bin')
    return {'route': 'texture/resource_shared/' + digest + '.rpak', 'owned': owned, 'sha256': digest, 'bytes': size}


def stage_shared_dds(planned, target):
    target = Path(target)
    owned = Path(planned['owned'])
    if _verified_sha(owned) != planned['sha256']:
        raise ValueError('Owned DDS cache changed before staging.')
    if target.exists():
        if _sha(target) != planned['sha256']:
            raise ValueError('Conflicting planned DDS target.')
        return
    try:
        # A link is the checked file itself.
        os.link(owned, target)
        return
    except OSError:
        # Copy from the owned immutable cache, never hardlink the input.
        with owned.open('rb') as src, target.open('xb') as dst:
            shutil.copyfileobj(src, dst)
    if _sha(target) != planned['sha256']:
        raise ValueError('DDS staging hash mismatch.')


def _summary_records(folder):
    # Scandir supplies the file type without a separate stat per receipt.
    # Avoid constructing Path objects for lock folders and project blobs.
    try:
        with os.scandir(folder) as entries:
            for entry in entries:
                if entry.name.lower().endswith('.json') and entry.is_file():
                    yield _receipt(entry.path)
    except FileNotFoundError:
        return


def cache_summary(path=None):
    root = Path(path).resolve() if path is not None else cache_dir()
    result = {
        'schema': 'resource-work-cache-summary-v1',
        'cache': str(root) if root else None,
        'entries': 0,
        'misses': 0,
        'invalidations': 0,
        'namespaces': {},
    }
    if root is None or not root.is_dir():
        return result
    namespaces = {'dds', 'shader'} | {
        p.name for p in root.iterdir() if p.is_dir() and re.fullmatch(r'[a-z][a-z0-9_-]{0,31}', p.name)
    }
    for namespace in sorted(namespaces):
        total = {'entries': 0, 'misses': 0, 'invalidations': 0}
        for record in _summary_records(root / namespace):
            identity = record.get('identity', {})
            if not isinstance(identity, dict) or identity.get('namespace') != namespace:
                continue
            total['entries'] += 1
            for field in ('misses', 'invalidations'):
                value = record.get(field, 0)
                if type(value) is int and value >= 0:
                    total[field] += value
        result['namespaces'][namespace] = total
        for field in ('entries', 'misses', 'invalidations'):
            result[field] += total[field]
    result.update(
        shader_compile_misses=result['namespaces']['shader']['misses'],
        dds_cache_misses=result['namespaces']['dds']['misses'],
    )
    return result
