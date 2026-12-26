"""A folder with some models of an unpacked Source game and every file they need, ready for changes before a port.

The game folder is only read. The set is what texture_recolor lays its looks over, and where a model can take the animations
of its counterpart in another game: then it moves like that one, and of its own game's clips it keeps those the other lacks.
"""

from pathlib import Path
import re
import shutil

VALUE = re.compile(r'"([^"\n]+)"|(\S+)')


def _plain(name):
    return name.replace('\\', '/').strip('/').casefold()


class SourceSet:
    def __init__(self, root, folder):
        self.root, self.folder = Path(root), Path(folder)
        self.folder.mkdir(parents=True, exist_ok=True)

    def _find(self, name):
        """The file of this name: the set's own, else the one of the game."""
        return next((path for base in (self.folder, self.root) if (path := base / name).is_file()), None)

    def _take(self, name):
        """Copy a file of the game into the set, unless the set has its own. False when there is none."""
        target, found = self.folder / name, self._find(name)
        if found and found != target:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(found, target)
        return found is not None

    def add_models(self, names):
        from resource_model.companions import companion_files

        for name in map(_plain, names):
            if not self._take(name):
                raise ValueError(f'{name} is not in {self.root.name}')
            for path in companion_files(self.root / name):
                self._take((Path(name).parent / path.name).as_posix())

    def add_animations(self):
        """The models that hold the animations of the set's models, as the game has them. What animate_like brought stays.

        An absent one is left out: the port names it with the model that needs it."""
        from port_models import included_routes
        from resource_model.companions import companion_files

        waiting = sorted((self.folder / 'models').rglob('*.mdl'))
        while waiting:
            for name in map(_plain, included_routes(waiting.pop().read_bytes())):
                if (self.folder / name).is_file() or not self._take(name):
                    continue
                for path in companion_files(self.root / name):
                    self._take((Path(name).parent / path.name).as_posix())
                waiting.append(self.folder / name)

    def add_files(self, names):
        for name in names:
            self._take(_plain(name))

    def lay_over(self, folder):
        """Files that replace those of the set, such as the looks texture_recolor made."""
        shutil.copytree(folder, self.folder, dirs_exist_ok=True)

    def add_materials(self):
        """The materials of every model of the set, with each file a material names. Returns the names no folder has."""
        from resource_model.model import parse_model

        absent, seen = set(), set()
        for path in sorted((self.folder / 'models').rglob('*.mdl')):
            model = parse_model(path.read_bytes())
            for name in model.materials:
                tries = [_plain(f'materials/{_plain(d)}/{name}.vmt') for d in model.material_dirs or ['']]
                if not any([self._material(re.sub('/+', '/', n), seen) for n in tries]):
                    absent.add(name)
        return sorted(absent)

    def _material(self, name, seen):
        if name in seen:
            return True
        if not self._take(name):
            return False
        seen.add(name)
        for quoted, bare in VALUE.findall((self.folder / name).read_text('latin-1')):
            value = _plain(quoted or bare).removeprefix('materials/')
            stem = re.sub(r'\.(vtf|vmt)$', '', value)
            if stem and '..' not in stem and not re.search(r'[:*?<>|]', stem):
                self._take(f'materials/{stem}.vtf')
                self._material(f'materials/{stem}.vmt', seen)
        return True

    def animate_like(self, body, counterpart, other, prefix):
        """Give body the animation models of its counterpart, read from other, a universal_tf2port.Source.

        The clips only this game has stay, in copies of its animation models below prefix, without the activities the
        counterpart has clips for. Returns {copy: number of clips}.
        """
        from port_models import included_routes
        from resource_model.companions import companion_files
        from resource_model.source_sequences import keep_sequences, sequences, set_includes

        def read(name):
            row = other.named_model(name)
            if not row:
                raise ValueError(f'{name} is not in this {other.data["label"]} install')
            return Path(other.files([row[:2]])[0][0])

        libraries = list(dict.fromkeys(map(_plain, included_routes(read(counterpart).read_bytes()))))
        clips, activities = set(), set()
        for name in libraries:
            source, target = read(name), self.folder / name
            for clip, activity in sequences(source.read_bytes()):
                clips.add(clip.casefold())
                activities.add(activity.casefold())
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        path = self.folder / _plain(body)
        added = {}
        for name in map(_plain, included_routes(path.read_bytes())):
            data = (self.root / name).read_bytes()
            own = [clip for clip, _ in sequences(data) if clip.casefold() not in clips]
            if not own:
                continue
            # Bodies with the same counterpart share the copy, so it depends on nothing else.
            copy = f'models/{prefix}/{Path(counterpart).stem.casefold()}/{name.removeprefix("models/")}'
            target = self.folder / copy
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(keep_sequences(data, own, activities - {''}))
            for extra in companion_files(self.root / name):
                shutil.copyfile(extra, target.with_name(extra.name))
            added[copy] = len(own)
        path.write_bytes(set_includes(path.read_bytes(), [*libraries, *added]))
        return added
