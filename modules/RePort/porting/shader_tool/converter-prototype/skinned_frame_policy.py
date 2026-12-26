"""Owner-derived model vertex input ABI, scoped to one material conversion task."""

from contextvars import ContextVar
from contextlib import contextmanager
from functools import wraps

_FRAME = ContextVar('resource_owner_frame', default='packed')
# False only when an owning mesh is known to have no vertex color stream.
_COLOR = ContextVar('resource_owner_vertex_color', default=None)


@contextmanager
def frame_profile(profile):
    if profile not in ('packed', 'float32'):
        raise ValueError('Unknown model normal/tangent profile')
    token = _FRAME.set(profile)
    try:
        yield
    finally:
        _FRAME.reset(token)


@contextmanager
def vertex_color_profile(present):
    if present not in (None, False, True):
        raise ValueError('Unknown model vertex color profile')
    token = _COLOR.set(present)
    try:
        yield
    finally:
        _COLOR.reset(token)


def vertex_profile():
    """The vertex inputs of the current material, to compile more shaders for the same meshes later."""
    return {'frame': _FRAME.get(), 'color': _COLOR.get()}


@contextmanager
def use_vertex_profile(profile):
    with frame_profile(profile['frame']), vertex_color_profile(profile['color']):
        yield


def owner_frame(function):
    @wraps(function)
    def run(*args, **kwargs):
        with frame_profile(kwargs.get('normal_tangent_profile', 'packed')):
            return function(*args, **kwargs)

    return run


def vertex_preamble(profile):
    """Select the owner's vertex stream; each weighted shader declares both."""
    if not profile.startswith('vs_'):
        return b''
    preamble = b'#define RESOURCE_SKIN_FLOAT_FRAME 1\n' if _FRAME.get() == 'float32' else b''
    if _COLOR.get() is False:
        # The mesh cannot supply COLOR0. Use the neutral modulation instead.
        preamble += b'#define RESOURCE_MESH_NO_COLOR 1\n'
    return preamble


def color_input_flags(flags, code):
    """Drop the color stream requirement when the compiled stage has no COLOR0."""
    if _COLOR.get() is not False or not flags & 0x10:
        return flags
    from shader_abi import chunks, signature

    reads = any(r['semantic'].upper() == 'COLOR' and r['index'] == 0 for r in signature(chunks(code)['ISGN']))
    return flags if reads else flags & ~0x10


def frame_input_flags(flags):
    return (flags & ~0xF03) | 0x901 if _FRAME.get() == 'float32' else flags


def position_input_flags(flags):
    return (flags & ~3) | 1 if _FRAME.get() == 'float32' else flags
