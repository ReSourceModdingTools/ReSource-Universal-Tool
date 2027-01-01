"""Compile the converter's HLSL rules using Windows' Direct3D compiler."""

import ctypes as c
import os
import hashlib
from functools import lru_cache
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402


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


@rut_job_log.tracked('shader', name=1, note=lambda r, *a, **k: f'{len(r)} bytes')
def compile_hlsl_bytes(source, profile, *, preamble=b""):
    """Compile source bytes. Inside a batch, the shared cache compiles each program once."""
    library = Path(os.environ["SystemRoot"]) / "System32/d3dcompiler_47.dll"
    from skinned_frame_policy import note_color_left_out, vertex_preamble
    from batch_work_cache import cache_dir
    from shader_identity import Program, defines_that_count

    def build(owner):
        if cache_dir() is None:
            return _compile_bytes(library, preamble + owner + source, profile)
        info = library.stat()
        return _cached_shader(library, info.st_size, info.st_mtime_ns, source, profile, preamble + owner)

    owner = vertex_preamble(profile)
    counting = defines_that_count(owner, preamble + source, lambda text: _preprocessed(str(library), text)) if owner else b''
    note_color_left_out(profile, counting)
    return Program.of(build(owner), preamble + counting + source, profile)


def _cached_shader(library, size, mtime_ns, source, profile, preamble):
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
    return cached_bytes('shader', descriptor, lambda: _compile_bytes(library, data, profile), validator=validate_dxbc, remember=True)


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


@lru_cache(maxsize=256)
def _preprocessed(library, data):
    function = c.WinDLL(library).D3DPreprocess
    function.argtypes = c.c_void_p, c.c_size_t, c.c_char_p, c.c_void_p, c.c_void_p, c.POINTER(c.c_void_p), c.POINTER(c.c_void_p)
    function.restype = c.c_int32
    text, diagnostics = c.c_void_p(), c.c_void_p()
    result = function(c.create_string_buffer(data), len(data), None, None, None, c.byref(text), c.byref(diagnostics))
    message, output = read_blob(diagnostics), read_blob(text)
    if result < 0 or not output:
        raise RuntimeError(message.decode('utf-8', errors='replace').strip() or f'D3DPreprocess failed ({result})')
    return output.rstrip(b'\0')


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
