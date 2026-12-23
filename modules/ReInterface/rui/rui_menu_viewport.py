"""Find the host dimensions of a RUI placed by a game's menu resources."""

import re
from collections import defaultdict
from functools import lru_cache
from pathlib import PurePosixPath

_TOKEN = re.compile(r'//[^\r\n]*|"(?:\\.|[^"\\])*"|[{}]|(?:/(?!/)|[^\s{}"/])+')
_PIXELS = re.compile(r'[0-9]+(?:\.[0-9]+)?')


def _placement(fields):
    target = fields.get('rui', '').replace('\\', '/').casefold()
    if not target:
        return None
    pair = fields.get('wide', ''), fields.get('tall', '')
    if not all(_PIXELS.fullmatch(value) for value in pair):
        return None
    size = tuple(map(float, pair))
    return (target, size) if all(value > 1 for value in size) else None


def _placements(text):
    frames = [{}]
    pending = None
    for match in _TOKEN.finditer(text):
        token = match[0]
        if token.startswith('//'):
            continue
        if pending is None and token.startswith('[') and token.endswith(']'):
            continue  # KeyValues platform conditional ([$WIN32]) trailing a value
        if token == '{':
            frames.append({})
            pending = None
        elif token == '}':
            if len(frames) == 1:
                return
            if placement := _placement(frames.pop()):
                yield placement
            pending = None
        elif pending is None:
            pending = token.strip('"').casefold()
        else:
            frames[-1][pending] = token.strip('"')
            pending = None


@lru_cache(maxsize=8)
def _menu_index(folder):
    index = defaultdict(set)
    for path in folder.rglob('*'):
        if path.suffix.casefold() not in ('.res', '.menu'):
            continue
        try:
            raw = path.read_bytes()
        except OSError:
            continue
        encoding = 'utf-16' if raw.startswith((b'\xff\xfe', b'\xfe\xff')) else 'utf-8-sig'
        for asset, size in _placements(raw.decode(encoding, 'replace')):
            index[asset].add(size)
    return dict(index)


def menu_viewport(source, asset_name):
    """Return a size only if the matching placements agree on pixel dimensions."""
    asset = PurePosixPath('ui', asset_name + '.rpak').as_posix().casefold()
    for parent in source.parents:
        for prefix in ('platform/resource', 'platform/scripts/resource', 'resource'):
            folder = parent / prefix / 'ui/menus'
            if not folder.is_dir():
                continue
            sizes = _menu_index(folder).get(asset)
            if sizes:
                return next(iter(sizes)) if len(sizes) == 1 else None
    return None
