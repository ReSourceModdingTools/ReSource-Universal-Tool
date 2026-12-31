"""Where the files of a source game (Titanfall, Titanfall 2) are: the folders that were chosen for it, then its install.

A folder counts as the installed game, as a place with its packed files (.vpk, .rpak), as a place with its unpacked files, or
as several of these at once. The order of the folders decides which copy of a file counts; within a folder an unpacked file
comes before a packed one. Folders are only read. Links that lead out of a chosen folder are left alone, nothing in it is run.

What the files of a game are called is data: the "sources" of modules/ReDeploy/profiles/tf2port/source-content.json.
"""

import json
import os
from pathlib import Path, PurePosixPath
import struct

import rut_paths

SETTING = 'sourceGames'  # in universal-settings.json: {source id: [folder, ...]}
RPAK, BANK = '.rpak', '.mbnk'


class GameFolder(type(Path())):
    """The first folder of a game. others: the folders that also belong to it, in the order they count."""

    def __init__(self, first, *others):
        super().__init__(first)
        self.others = tuple(map(Path, others))

    def with_segments(self, *segments):
        return Path(*segments)  # a file below it is a plain path


def folders(root):
    """Every folder of a game, the one that counts most first."""
    return (Path(root), *getattr(root, 'others', ()))


def _setting():
    path = Path(os.environ.get('RUT_SETTINGS', rut_paths.WORKSPACE / 'universal-settings.json'))
    try:
        return json.loads(path.read_text(encoding='utf-8-sig')).get(SETTING) or {}
    except FileNotFoundError:
        return {}


def saved(source_id):
    """The folders that were chosen in the settings of RUT for this game."""
    return [f for f in _setting().get(source_id) or () if f.strip()]


def saved_all():
    """The folders that were chosen for any game."""
    return [f for source_id in _setting() for f in saved(source_id)]


def within(path, folder):
    """Whether path lies in folder on disk, after every link and '..' was followed."""
    return Path(path).resolve().is_relative_to(Path(folder).resolve())


def files_below(folder, into=lambda path: True):
    """The files below a folder, in order. Links that lead out of it are left out. into(folder): whether to look into it."""
    base = str(folder)

    def linked_out(path):
        return (os.path.islink(path) or os.path.isjunction(path)) and not within(path, base)

    for place, below, names in os.walk(base):
        below[:] = sorted(n for n in below if not os.path.isjunction(p := os.path.join(place, n)) and into(Path(p)))
        for name in sorted(names):
            if not linked_out(path := os.path.join(place, name)):
                yield Path(path)


class Part:
    """What 1 folder holds of a game. guarded: it was chosen, so links in it must not lead out of it."""

    def __init__(self, data, executable, folder, guarded=True):
        self.folder = Path(folder)
        self.packages, self.bases, self.indexed, self.banks = [], [], [], []
        archive = PurePosixPath(data.get('model_archives', '*_dir.vpk'))
        loose = {n.casefold() for n in data.get('loose_content', ())}
        kept = [self.folder / c for c in data.get('content', ()) if (self.folder / c).is_dir()]
        self.installed = bool(kept) and bool(executable) and (self.folder / executable).is_file()

        def is_base(folder):
            return any(p.name.casefold() in loose for p in folder.iterdir() if p.is_dir())

        if kept:  # Mod loaders keep their files in other folders of the install, so only those of the game are read.
            self.indexed = kept
            self.packages = [p for c in kept for p in c.rglob('*' + RPAK)] + list(self.folder.glob(str(archive)))
            places = dict.fromkeys([self.folder, *(self.folder / PurePosixPath(c).parts[0] for c in data['content'])])
            self.bases = [p for p in places if p.is_dir() and is_base(p)]
        elif self.folder.is_dir():
            def into(path):
                if path.name.casefold() in loose:
                    if not any(path.is_relative_to(b) for b in self.bases):
                        self.bases.append(path.parent)
                    return False
                return True

            for path in files_below(self.folder, into):
                if path.suffix.casefold() == RPAK or path.match(archive.name):
                    self.packages.append(path)
                elif path.suffix.casefold() == BANK:
                    self.banks.append(path)
            for place in sorted({p.parent for p in self.packages}, key=lambda p: len(p.parts)):
                if not any(place.is_relative_to(p) for p in self.indexed):
                    self.indexed.append(place)
        if guarded:
            self.packages, self.bases, self.indexed = ([p for p in found if within(p, self.folder)] for found in (self.packages, self.bases, self.indexed))
        self.archives = [p for p in self.packages if p.suffix.casefold() != RPAK]
        self.paks = [p for p in self.packages if p.suffix.casefold() == RPAK]

    def __bool__(self):
        return bool(self.packages or self.banks or self.bases or self.installed)

    def kinds(self):
        return [kind for kind, there in (('installed', self.installed), ('packed', (self.packages or self.banks) and not self.installed), ('unpacked', self.bases)) if there]

    def model_version(self):
        """The version of the first unpacked model, or None."""
        for base in self.bases:
            for path in files_below(base / 'models') if (base / 'models').is_dir() else ():
                if path.suffix.casefold() == '.mdl':
                    return header_version(path)
        return None


def header_version(path):
    """The version that a Source model states, or None for another file."""
    with open(path, 'rb') as stream:
        head = stream.read(8)
    return struct.unpack_from('<i', head, 4)[0] if len(head) == 8 and head[:4] == b'IDST' else None


def expected(data):
    """What can be chosen for a game."""
    packed = f'its packed files (.vpk{", .rpak and .mbnk" if any("pak" in PurePosixPath(c).name and "vpk" not in c for c in data["content"]) else ""})'
    unpacked = f', or a folder with its unpacked files ({", ".join(data["loose_content"])})' if data.get('loose_content') else ''
    return f'Choose the folder of the installed game{"," if unpacked else " or"} a folder with {packed}{unpacked}.'


def refusal(source_id, sources, games, folder, version=None, part=None):
    """Why a folder cannot be the one of this game, or ''. games: {id: its executable and label}.
    version and part: that of a model in the folder and what the folder holds, when they are known already."""
    data, folder = sources[source_id], Path(folder)
    if not folder.is_dir():
        return f'{folder} is not there.'
    part = part or Part(data, games.get(source_id, {}).get('executable'), folder)
    if not part.installed:
        for other, game in games.items():
            if other != source_id and game.get('executable') and (folder / game['executable']).is_file():
                return f'{folder} is the folder of {sources.get(other, game).get("label", other)}, not of {data["label"]}. {expected(data)}'
    if not part:
        return f'{data["label"]} is not in {folder}. {expected(data)}'
    if version is None:
        version = part.model_version()
    if version is not None and data.get('model_versions') and version not in data['model_versions']:
        holds = next((d['label'] for d in sources.values() if version in d.get('model_versions', ())), 'another game')
        return f'The models in {folder} are those of {holds}, not of {data["label"]}. {expected(data)}'
    return ''
