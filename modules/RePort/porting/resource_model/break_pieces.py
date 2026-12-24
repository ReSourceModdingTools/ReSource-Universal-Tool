"""Break pieces of a source model: which files they are, and their paths in ported physics text."""

from pathlib import Path

from . import shared_scripts  # noqa: F401
from model_break_pieces import piece_models, ragdoll_joints, with_piece_models

from .model import embedded_companions


def source_pieces(source, data=None, *, ragdoll_only=False):
    """({piece path as the physics text names it: source file, or None when it is not there}, problem or None).

    Physics comes from the model file or the .phy beside it. Pieces resolve below the folder that holds models/.
    With ragdoll_only, rigid physics counts as absent, because a visual-only port leaves it out.
    """
    source = Path(source).resolve(strict=True)
    physics = embedded_companions(source.read_bytes() if data is None else data).get('physics', b'')
    if not physics:
        loose = source.with_suffix('.phy')
        physics = loose.read_bytes() if loose.is_file() else b''
    if not physics:
        return {}, None
    try:
        if ragdoll_only and not ragdoll_joints(physics):
            return {}, None
        names = piece_models(physics)
    except ValueError as exc:
        return {}, f'Break pieces could not be read from the physics text: {exc}'
    models = next((p for p in source.parents if p.name.casefold() == 'models'), None)
    root = models.parent if models else None
    return {name: _file(root, name) for name in names}, None


def _file(root, name):
    if root is None:
        return None
    found = root.joinpath(*name.lstrip('/').split('/')).with_suffix('.mdl')
    if not found.is_file() or found.is_symlink():
        return None
    found = found.resolve()
    return found if root in found.parents else None


def remap_pieces(physics, routes):
    """Physics bytes with every piece path replaced by its ported path; all other bytes stay."""
    return with_piece_models(physics, lambda name: routes[name.replace('\\', '/')])
