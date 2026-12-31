"""Mods and plugins inside an archive (.zip, .7z, .rar and the other kinds of rut_compressed.py). A path may lead through an archive: C:/Downloads/pack.zip/Some.Mod names the folder Some.Mod in it.

The archive is unpacked for 1 run of the worker and the unpacked files are deleted when that run ends, however it ends.
"""

from contextlib import contextmanager
import os
from pathlib import Path

import rut_compressed
import rut_paths
from rut_scratch import TemporaryDirectory


def split(source):
    """(archive, path inside it) of a path that is or leads through an archive, else None."""
    source = Path(os.path.abspath(source))
    for path in (source, *source.parents):
        if path.exists():
            return (path, source.relative_to(path)) if path.is_file() and rut_compressed.readable(path) else None
    return None


@contextmanager
def opened(source):
    """The folder or file that source names, unpacked first when it is in an archive. Everything else is given back unchanged."""
    where = split(source) if source else None
    if not where:
        yield source
        return
    archive, inside = where
    with TemporaryDirectory(prefix='archive-', dir=rut_paths.WORKSPACE) as work:
        folder = Path(work) / (archive.stem.strip(' .') or 'mod')  # a mod that is not in a folder is named like its archive
        prefix = inside.as_posix().casefold()
        rut_compressed.extract(archive, folder, lambda name: prefix == '.' or name.casefold() == prefix or name.casefold().startswith(prefix + '/'))
        if not (folder / inside).exists():
            raise ValueError(f'{archive.name} does not have {inside.as_posix()}')
        yield folder / inside


def plugin_files(folder, mods):
    """The DLLs below folder that are not part of one of the mods."""
    return [p for p in sorted(Path(folder).rglob('*')) if p.suffix.casefold() == '.dll' and p.is_file() and not any(p.is_relative_to(m) for m in mods)]


@contextmanager
def opened_plugins(sources, settings_file):
    """The plugin files of a list that can name archives. settings_file: the file that makes a folder a mod."""
    if not sources:
        yield []
        return
    with opened(sources[0]) as first, opened_plugins(sources[1:], settings_file) as rest:
        found = [first]
        if split(sources[0]) and Path(first).is_dir():
            mods = [p.parent for p in Path(first).rglob('*') if p.name.casefold() == settings_file.casefold()]
            found = plugin_files(first, mods)
            if not found:
                raise ValueError(f'{Path(sources[0]).name} has no plugin (.dll) in it')
        yield [*found, *rest]
