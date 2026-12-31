"""The files that a Source model keeps beside it. Titanfall 2 embeds them in the MDL; every older version does not."""

from pathlib import Path

GEOMETRY = (
    ('vtx', ('.dx11.vtx', '.dx90.vtx', '.vtx')),
    ('vvd', ('.vvd',)),
    ('vvc', ('.vvc',)),
    ('external_ani', ('.ani',)),
)
SOURCE_COMPANIONS = (*GEOMETRY, ('physics', ('.phy',)))
EMBEDDED = 53  # the first model version that has them all inside
SUFFIXES = tuple(suffix for _, suffixes in SOURCE_COMPANIONS for suffix in suffixes)


def companion_files(source):
    """The companion files that exist beside this model."""
    return [path for path in (Path(source).with_suffix(suffix) for suffix in SUFFIXES) if path.is_file()]
