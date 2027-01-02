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
import file_facts
import hashlib
import json
import os
from pathlib import Path
import private_names
import re
from rut_file_lock import file_lock
import rut_scratch
import shutil
import stat
import struct
import time
import threading
import uuid
from weakref import WeakValueDictionary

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
    return file_facts.sha256(path, cache_dir())


def _atomic(path, data, *, readonly=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('xb') as stream:
            # No flush to the disk itself: every reader checks the receipt's hash, so a torn file is made again.
            stream.write(data)
        if path.exists():
            path.chmod(stat.S_IREAD | stat.S_IWRITE)
        rut_scratch.replace(temporary, path)
        if readonly:
            path.chmod(stat.S_IREAD)
    finally:
        if temporary.exists():
            temporary.unlink()


# Serialize local contenders before touching the cross-process directory.
# Windows may still have the old directory pending deletion after rmdir.
# Each path has a lock of its own. Paths that share one wait for each other, and never end when the work of one needs the other.
_LOCAL_LOCKS = WeakValueDictionary()


@contextmanager
def _lock(path):
    # The local lock spares threads of this program the look at the disk.
    with _MEMORY_LOCK:
        local = _LOCAL_LOCKS.setdefault(os.fspath(path), threading.RLock())
    with local, file_lock(path):
        yield


def _receipt(path):
    try:
        # Receipts embed the full key identity, so their size follows the caller's inputs.
        with open(path, 'rb') as stream:
            data = stream.read()
        value = json.loads(data.decode('utf-8'))
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def used_for(cache, place, game, key):
    """Note that the kept job `key` is the result of the step that `place` names, for this game folder.

    The next cleanup after a run keeps what the run used for the step and deletes what that replaces."""
    path = cache / 'places' / (_identity('places', [place, str(game)])[1] + '.json')
    path.parent.mkdir(parents=True, exist_ok=True)
    with _lock(path.with_suffix('.lock')):
        row = _receipt(path)
        now, before = ({*row.get(name, ())} for name in ('now', 'before'))
        if key not in now:
            _atomic(path, json.dumps(dict(place=place, game=str(game), now=sorted({*now, key}), before=sorted(before - {key}))).encode())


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
    digest = file_facts.sha256(path, cache_dir())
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
                output = _produce(root, blob, receipt, identity, key, producer, validator, verified)
    if remember:
        _remember(blob, output)
    return output


def _produce(root, blob, receipt, identity, key, producer, validator, verified):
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
    file_facts.made(blob, 'sha256', digest, root)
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


def _dds_identity(digest, size):
    return _identity('dds', {'complete_dds_sha256': digest, 'bytes': size, 'texture_options': {}})


def held_dds(root, digest, size):
    """The shared file of a cache that has this content, as stage_shared_dds() takes it, or None."""
    owned = Path(root) / 'dds' / (_dds_identity(digest, size)[1] + '.bin')
    return {'owned': owned, 'sha256': digest, 'bytes': size} if owned.is_file() else None


_MADE = {}  # {DDS file that a converter wrote: (SHA-256 of its content, what it was made from)}


def made_dds(path, *made_from):
    """Tell shared_dds() what a converted DDS was made from: the kind of conversion, the original file (its bytes) and each option
    that changes the result. Its name comes from that, so another encoder, GPU or version of RUT leaves the name as it is."""
    path = Path(path).resolve(strict=True)
    made_from = [hashlib.sha256(part).hexdigest() if isinstance(part, bytes) else part for part in made_from]
    _MADE[path] = _sha(path), private_names.digest('texture', *made_from)


def original_name(data):
    """The name of an exported DDS (its bytes): the pixels of the game and how they are read, without how the exporter spells the header.

    The GUID is not enough: packages of 1 game hold different pictures with the same GUID."""
    info = dds_header.parse(data)
    read_as = info._replace(offset=0, marker='', pitch=0, pixel_bits=info.pixel_bits if info.format is None else 0)
    return private_names.digest('texture', 'original', read_as._asdict(), hashlib.sha256(memoryview(data)[info.offset:]).hexdigest())


def _dds_name(path, data, digest):
    """The name of a DDS: what it was made from, or that of a file that no converter wrote."""
    content, name = _MADE.get(path, (None, None))
    return name if content == digest else file_facts.fact(path, 'original name', original_name, cache_dir(), data=data)  # another content: the record is of an earlier file at this path


def _planned_before(root, source, size):
    """The plan of a file that a process of this run has read, hashed and kept, without reading it again."""
    try:
        digest = file_facts.find(source, 'sha256', root)
        content, name = _MADE.get(source, (None, None))
        if content != digest:
            name = file_facts.find(source, 'original name', root)
        planned = held_dds(root, digest, size) if digest and name else None
        if planned is None or _verified_sha(planned['owned']) != digest:
            return None
        receipt = _receipt(planned['owned'].with_suffix('.json'))
        if receipt.get('identity') != _dds_identity(digest, size)[0] or receipt.get('sha256') != digest or receipt.get('bytes') != size:
            return None
        # Cleanup removes the entries first that went unused the longest.
        os.utime(planned['owned'].with_suffix('.json'))
    except OSError:
        return None
    return {'route': 'texture/resource_shared/' + name + '.rpak', **planned}


def shared_dds(source):
    """Preassign the name of a DDS and own an immutable cache copy, which is kept by its content.

    Call only after the material's slot/role admission checks. This never changes
    format, color space, alpha, mips or options; all header/payload bytes are key.
    """
    root = cache_dir()
    if root is None or not _SHARE_DDS.get():
        return None
    source = Path(source).resolve(strict=True)
    before = source.stat()
    if planned := _planned_before(root, source, before.st_size):
        return planned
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
    digest = file_facts.fact(source, 'sha256', None, root, data=data)
    size = len(data)
    identity, key = _dds_identity(digest, size)
    _cached_payload(root, identity, key, None, verified=(data, digest))
    owned = root / 'dds' / (key + '.bin')
    return {'route': 'texture/resource_shared/' + _dds_name(source, data, digest) + '.rpak', 'owned': owned, 'sha256': digest, 'bytes': size}


def stage_shared_dds(planned, target):
    target = Path(target)
    owned = Path(planned['owned'])
    if _verified_sha(owned) != planned['sha256']:
        raise ValueError('Owned DDS cache changed before staging.')
    if target.exists():
        if _sha(target) != planned['sha256']:
            raise ValueError(f'2 different textures have the name {target.stem}.')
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
