"""Loose files in the archives of the source game: weapon configs, scripts, impact tables, particle libraries, materials."""

from collections import defaultdict
from pathlib import Path
import re
import shutil
import threading

from universal_tf2port import side_by_side


def slashes(name):
    return re.sub(r'[\\/]+', '/', name)


class SourceFiles:
    """Files are unpacked below work, each 1 time. The archives of the whole game come before those of 1 map."""

    def __init__(self, tools, source, work):
        self.tools, self.source, self.work = tools, source, Path(work)
        self._names, self._reading = None, threading.RLock()

    @property
    def names(self):
        """{route in lower case: (archive, name)} of every loose file of the game."""
        if self._names is None:
            shared = self.source.data.get('shared_archives', ())
            archives = sorted(
                self.source.root.glob(self.source.data['model_archives']),
                key=lambda a: (not any(re.search(p, a.name) for p in shared), a.name.casefold()),
            )
            rank, found = {str(a).casefold(): i for i, a in enumerate(archives)}, {}
            for row in self.tools.list(archives):
                route, place = slashes(row['name']).casefold(), rank[str(Path(row['package'])).casefold()]
                if route not in found or place < found[route][0]:
                    found[route] = place, row['package'], row['name']
            self._names = {route: row[1:] for route, row in found.items()}
        return self._names

    def unpack(self, routes):
        """{route: path} of these files. A file that the game does not have is an error."""
        routes, batches = list(dict.fromkeys(slashes(r).casefold() for r in routes)), defaultdict(list)
        with self._reading:  # A file that another thread still writes is there already, but it is not complete.
            wanted = [r for r in routes if not (self.work / r).is_file()]
            if missing := [r for r in wanted if r not in self.names]:
                raise ValueError(f'{self.source.data["label"]} does not have ' + ', '.join(missing))
            for route in wanted:
                archive, name = self.names[route]
                batches[archive] += ['--name-exact', name]
            export = lambda batch: self.tools._json(['export', batch[0], *batch[1], '--no-auto-dependencies', '--out', self.work])  # noqa: E731
            list(side_by_side(export, batches.items()))
        if missing := [r for r in routes if not (self.work / r).is_file()]:
            raise ValueError('Could not unpack ' + ', '.join(missing))
        return {r: self.work / r for r in routes}

    def text(self, route):
        (path,) = self.unpack([route]).values()
        return decode(path.read_bytes())

    def materials(self, routes, folder, namespace):
        """Write materials, and the textures and materials they name, below folder/materials/<namespace>.

        Every name in them gets the namespace, so they never replace a file of either game. Returns {route: path}.
        """
        folder, waiting, texts, textures = Path(folder), [slashes(r).casefold() for r in routes], {}, {}
        first = list(dict.fromkeys(waiting))

        def moved(match):
            value = slashes(match[1]).casefold()
            bare = value.removeprefix('materials/')
            # The engine ignores an extension after a texture name, so "x.tga" is x.vtf.
            for name in dict.fromkeys((bare, bare.rsplit('.', 1)[0])):
                if (route := f'materials/{name}.vtf') in self.names:
                    textures[route] = folder / 'materials' / namespace / f'{name}.vtf'
                    return f'"{namespace}/{name}"'
                if (route := f'materials/{name}.vmt') in self.names:
                    waiting.append(route)
                    return '"' + value.replace(bare, f'{namespace}/{bare}') + '"'
            return match[0]

        while waiting:
            new = [r for r in dict.fromkeys(waiting) if r not in texts]
            waiting.clear()
            for route, path in self.unpack(new).items():
                texts[route] = re.sub(r'"([^"\n]*)"', moved, decode(path.read_bytes()))
        placed = {r: folder / 'materials' / namespace / r.removeprefix('materials/') for r in texts}
        for route, path in placed.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(texts[route], encoding='utf-8', newline='\n')
        for route, path in self.unpack(textures).items():
            textures[route].parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, textures[route])
        return {r: placed[r] for r in first}


def decode(data):
    """Text with '\\n' line ends. Source games ship UTF-8 with stray Windows-1252 characters."""
    try:
        text = data.decode('utf-8-sig')
    except UnicodeDecodeError:
        text = data.decode('cp1252')
    return text.replace('\r\n', '\n')
