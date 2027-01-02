"""Loose files in the archives of the source game: weapon configs, scripts, impact tables, particle libraries, materials."""

from collections import defaultdict
import hashlib
from pathlib import Path
import re
import shutil
import threading

from effect_identity import DIGITS, prefix
import rut_scratch
import universal_tf2port as tf2port
from universal_tf2port import side_by_side

QUOTED = re.compile(r'"([^"\n]*)"')


def slashes(name):
    return re.sub(r'[\\/]+', '/', name)


def _kind(route):
    folder, _, name = route.rpartition('/')
    return folder, Path(name).suffix


class SourceFiles:
    """Files are unpacked below work, each 1 time. Which copy of a file counts is the order of Source.archives()."""

    def __init__(self, tools, source, work):
        self.tools, self.source, self.work = tools, source, Path(work)
        self._names, self._alike, self._reading = None, None, threading.RLock()

    @property
    def names(self):
        """{route in lower case: (archive, name)} of every loose file of the game."""
        if self._names is None:
            archives = self.source.archives()
            rank, found = {str(a).casefold(): i for i, a in enumerate(archives)}, {}
            for row in self.tools.list(archives):
                route, place = slashes(row['name']).casefold(), rank[str(Path(row['package'])).casefold()]
                if route not in found or place < found[route][0]:
                    found[route] = place, row['package'], row['name']
            self._names = {route: row[1:] for route, row in found.items()}
        return self._names

    def unpack(self, routes):
        """{route: path} of these files. A file that the game does not have is an error."""
        routes = list(dict.fromkeys(slashes(r).casefold() for r in routes))
        self._read(routes)
        if missing := [r for r in routes if not (self.work / r).is_file()]:
            raise ValueError('Could not unpack ' + ', '.join(missing))
        return {r: self.work / r for r in routes}

    def _folder_of(self, route):
        """The files of the game in the same folder with the same ending."""
        with self._reading:
            if self._alike is None:
                self._alike = defaultdict(list)
                for name in self.names:
                    self._alike[_kind(name)].append(name)
            return self._alike[_kind(route)]

    def _read(self, routes):
        batches = defaultdict(list)
        with self._reading:  # A file that another thread still writes is there already, but it is not complete.
            wanted = {r: None for r in routes if not (self.work / r).is_file()}
            if missing := [r for r in wanted if r not in self.names]:
                raise ValueError(f'{self.source.data["label"]} does not have ' + ', '.join(missing))
            for route in wanted:
                archive, name = self.names[route]
                batches[archive].append(name)

            def export(batch):
                if Path(batch[0]).is_dir():
                    for name, path in zip(batch[1], self.tools.extract_all(batch[0], batch[1], self.work)):
                        target = self.work / name
                        target.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(path, target)
                    return
                # Every export writes a list of what it made: 2 of them at once in 1 folder keep each other from it.
                with rut_scratch.TemporaryDirectory(prefix='export-', dir=self.work) as folder:
                    files = Path(folder) / 'files'
                    tf2port.export_data(self.tools, batch[0], [a for name in batch[1] for a in ('--name-exact', name)], files)
                    # Beside the asset folders are the lists of the export, and the files that have no folder in the archive.
                    for path in [p for p in files.rglob('*') if p.is_file() and (p.parent != files or p.name.casefold() in wanted)]:
                        target = self.work / path.relative_to(files)
                        target.parent.mkdir(parents=True, exist_ok=True)
                        rut_scratch.replace(path, target)

            self.work.mkdir(parents=True, exist_ok=True)
            list(side_by_side(export, batches.items(), 'export'))

    def text(self, route):
        """A text of the game. A program run reads a whole folder as fast as 1 file of it, and who reads 1 mostly reads the others."""
        route = slashes(route).casefold()
        if not (self.work / route).is_file() and route in self.names:
            self._read(self._folder_of(route))
        return decode(self.unpack([route])[route].read_bytes())

    def material_names(self, text):
        """{value in a material: route of the texture or material that it names}."""
        found = {}
        for value in QUOTED.findall(text):
            bare = slashes(value).casefold().removeprefix('materials/')
            # The engine ignores an extension after a texture name, so "x.tga" is x.vtf.
            routes = (f'materials/{name}{ending}' for name in dict.fromkeys((bare, bare.rsplit('.', 1)[0])) for ending in ('.vtf', '.vmt'))
            if route := next((r for r in routes if r in self.names), None):
                found[value] = route
        return found

    def material_tree(self, routes):
        """{route: {value: route it names}} of these materials and of those that they name."""
        waiting, tree = [slashes(r).casefold() for r in routes], {}
        while new := [r for r in dict.fromkeys(waiting) if r not in tree]:
            tree |= {route: self.material_names(decode(path.read_bytes())) for route, path in self.unpack(new).items()}
            waiting = [route for r in new for route in tree[r].values() if route.endswith('.vmt')]
        return tree

    def digests(self, routes):
        """{route: digest} of materials, over all the files that each one needs."""
        tree, out = self.material_tree(routes), {}
        paths = self.unpack([*tree, *(route for named in tree.values() for route in named.values())])
        data = {route: hashlib.sha256(path.read_bytes()).hexdigest() for route, path in paths.items()}
        for first in tree:
            needed = [first]
            for route in needed:
                needed += [r for r in tree.get(route, {}).values() if r not in needed]
            out[first] = hashlib.sha256('\n'.join(f'{route} {data[route]}' for route in [first, *sorted(needed[1:])]).encode()).hexdigest()
        return out

    def materials(self, routes, folder, owner=None):
        """Write materials, and the textures and materials they name, below folder/materials/<prefix of the source game>.

        Every name in them gets that prefix, so they never replace a file of either game. A material also gets its digest: mods that
        bring the same one bring it under the same name. owner: what the names begin with instead, for a mod that keeps its names to
        itself. They have no digest then, so a script can name one and finds it with every version of the game files.
        Returns {route: path}.
        """
        from resource_model.source_identity import record_all

        tree, begin = self.material_tree(routes), owner or prefix(self.source)
        digests = self.digests(tree)
        placed = {} if owner else {route: f'{begin}/{route.removeprefix("materials/").removesuffix(".vmt")}_{digest[:DIGITS]}.vmt'
                                   for route, digest in digests.items()}
        placed |= {route: f'{begin}/{route.removeprefix("materials/")}' for route in tree if route not in placed}
        placed |= {r: f'{begin}/{r.removeprefix("materials/")}' for named in tree.values() for r in named.values() if r not in placed}
        paths = {route: Path(folder) / 'materials' / place for route, place in placed.items()}
        for route, source in self.unpack(paths).items():
            paths[route].parent.mkdir(parents=True, exist_ok=True)
            if route not in tree:
                shutil.copyfile(source, paths[route])
                continue

            def moved(match, named=tree[route]):
                if not (other := named.get(match[1])):
                    return match[0]
                value, name = slashes(match[1]).casefold(), placed[other]
                if other.endswith('.vtf'):
                    return f'"{name.removesuffix(".vtf")}"'
                return '"' + 'materials/' * value.startswith('materials/') + (name if value.endswith('.vmt') else name.removesuffix('.vmt')) + '"'

            paths[route].write_text(QUOTED.sub(moved, decode(source.read_bytes())), encoding='utf-8', newline='\n')
        record_all(folder, {paths[route]: ('names', begin, digests[route]) for route in tree})
        return {r: paths[r] for r in dict.fromkeys(slashes(r).casefold() for r in routes)}


def decode(data):
    """Text with '\\n' line ends. Source games ship UTF-8 with stray Windows-1252 characters."""
    try:
        text = data.decode('utf-8-sig')
    except UnicodeDecodeError:
        text = data.decode('cp1252')
    return text.replace('\r\n', '\n')
