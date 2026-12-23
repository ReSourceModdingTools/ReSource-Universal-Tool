"""Compile the converter's HLSL rules using Windows' Direct3D compiler."""

import ctypes as c
import os
import hashlib
from functools import lru_cache
from pathlib import Path


@lru_cache(maxsize=8)
def _compiler_fingerprint(path, size, mtime_ns):
    library = Path(path)
    with library.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    current = library.stat()
    if (current.st_size, current.st_mtime_ns) != (size, mtime_ns):
        raise RuntimeError('D3D compiler changed while fingerprinting.')
    return {'name': library.name, 'bytes': size, 'sha256': digest}


def compile_hlsl(path, profile, *, preamble=b""):
    return compile_hlsl_bytes(Path(path).read_bytes(), profile, preamble=preamble)


def compile_hlsl_bytes(source, profile, *, preamble=b"", reuse=False):
    """Compile source bytes, optionally reusing immutable variants in a batch."""
    library = Path(os.environ["SystemRoot"]) / "System32/d3dcompiler_47.dll"
    from skinned_frame_policy import vertex_preamble

    preamble += vertex_preamble(profile)
    from batch_work_cache import cache_dir

    root = cache_dir()
    if root is None:
        return _compile_bytes(library, preamble + source, profile)
    info = library.stat()
    compile_shader = _reuse_shader if reuse else _cached_shader
    return compile_shader(root, library, info.st_size, info.st_mtime_ns, source, profile, preamble)


def _cached_shader(root, library, size, mtime_ns, source, profile, preamble):
    # The root isolates batch caches. The current context still owns disk I/O.
    from batch_work_cache import cached_bytes, validate_dxbc

    data = preamble + source
    descriptor = {
        'source_sha256': hashlib.sha256(source).hexdigest(),
        'source_bytes': len(source),
        'preamble_sha256': hashlib.sha256(preamble).hexdigest(),
        'preamble_bytes': len(preamble),
        'profile': profile,
        'entry': 'main',
        'flags': [0, 0],
        'compiler': _compiler_fingerprint(str(library), size, mtime_ns),
    }
    return cached_bytes('shader', descriptor, lambda: _compile_bytes(library, data, profile), validator=validate_dxbc)


# Key on the source and preamble, never on a path.
# A hit avoids contending for the shared disk cache across material workers.
_reuse_shader = lru_cache(maxsize=48)(_cached_shader)


@lru_cache(maxsize=4)
def _d3d_compile(library):
    # Load the DLL and declare the signature once per library, not once per shader.
    function = c.WinDLL(library).D3DCompile
    function.argtypes = (
        c.c_void_p,
        c.c_size_t,
        c.c_char_p,
        c.c_void_p,
        c.c_void_p,
        c.c_char_p,
        c.c_char_p,
        c.c_uint,
        c.c_uint,
        c.POINTER(c.c_void_p),
        c.POINTER(c.c_void_p),
    )
    function.restype = c.c_int32
    return function


def _compile_bytes(library, data, profile):
    function = _d3d_compile(str(library))
    buffer = c.create_string_buffer(data)
    code, diagnostics = c.c_void_p(), c.c_void_p()
    result = function(
        buffer, len(data), None, None, None, b"main", profile.encode("ascii"), 0, 0, c.byref(code), c.byref(diagnostics)
    )
    message = read_blob(diagnostics)
    output = read_blob(code)
    if result < 0 or not output:
        raise RuntimeError(message.decode("utf-8", errors="replace").strip() or f"D3DCompile failed ({result})")
    return output


def read_blob(blob):
    if not blob.value:
        return b""
    vtable = c.cast(blob, c.POINTER(c.POINTER(c.c_void_p))).contents
    pointer = c.WINFUNCTYPE(c.c_void_p, c.c_void_p)(vtable[3])
    size = c.WINFUNCTYPE(c.c_size_t, c.c_void_p)(vtable[4])
    release = c.WINFUNCTYPE(c.c_ulong, c.c_void_p)(vtable[2])
    try:
        return c.string_at(pointer(blob), size(blob))
    finally:
        release(blob)
