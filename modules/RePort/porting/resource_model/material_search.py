"""The material a Source model means by a name: the engine tries its search folders in the order of the model."""

from pathlib import Path

LEGACY_VERSIONS = (48, 49, 52)


class MaterialSearchError(ValueError):
    pass


def _route(folder, name):
    parts = (folder + '/' + name).replace('\\', '/').split('/')
    return '/'.join(part for part in parts if part)


def asset_root(source, root=None):
    """The folder above models/ that a model lies in, or the given one."""
    if root is not None:
        return Path(root)
    models = next((p for p in Path(source).parents if p.name.casefold() == 'models'), None)
    return models.parent if models else None


def model_material_names(model, source, *, root=None):
    """Full names of a model's materials, from the material files beside it.

    1 search folder needs no file. With several, the first one that has the file wins, as in the engine.
    A name that no folder has is refused when more than 1 real folder is left to choose from.
    """
    if model.version not in LEGACY_VERSIONS:
        return list(model.materials)
    folders = list(dict.fromkeys(_route(folder, '') for folder in model.material_dirs)) or ['']
    real = [folder for folder in folders if folder] or ['']
    base = asset_root(source, root)
    result, absent = [], []
    for name in model.materials:
        routes = [_route(folder, name) for folder in folders]
        found = None
        if len(routes) > 1 and base is not None:
            found = next((r for r in routes if (base / 'materials' / (r + '.vmt')).is_file()), None)
        if found is None:
            if len(real) > 1:
                absent.append(name)
                continue
            found = _route(real[0], name)
        result.append(found)
    if absent:
        raise MaterialSearchError(
            'No material file in any of the model\'s search folders: '
            + ', '.join(absent)
            + '; folders: '
            + ', '.join(folder or '(root)' for folder in folders)
        )
    return result
