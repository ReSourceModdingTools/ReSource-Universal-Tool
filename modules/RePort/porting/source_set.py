"""A folder with some models of a Source game and every file they need, ready for changes before a port.

The game folder is only read. The set is what texture_recolor lays its looks over, and where a model can take the animations
of its counterpart in another game: then it moves like that one, and of its own game's clips it keeps those the other lacks.
A body of another build than the counterpart keeps its own: the game takes the length of every bone from the animation model.
"""

from pathlib import Path
import re
import shutil
import struct

from private_names import DIGITS, digest

USED_BY_VERTEX = 0x3FC00
HALF_STEP = 2.0**-10
VALUE = re.compile(r'"([^"\n]+)"|(\S+)')


def _plain(name):
    return name.replace('\\', '/').strip('/').casefold()


def drawn_bones(data):
    """{bone: its place from its parent} of the bones that carry vertices."""
    from resource_model.format_profiles import studio

    version = struct.unpack_from('<i', data, 4)[0]
    shift, stride = studio('header_shift', version), studio('bone_stride', version)
    count, table = struct.unpack_from('<2i', data, 156 + shift)
    bones = {}
    for base in range(table, table + count * stride, stride):
        if struct.unpack_from('<i', data, base + 160)[0] & USED_BY_VERTEX:
            name = base + struct.unpack_from('<i', data, base)[0]
            bones[data[name : data.index(b'\0', name)].decode('utf-8', 'surrogateescape').casefold()] = struct.unpack_from('<3f', data, base + 32)
    return bones


def same_build(one, other):
    """Whether the bones that both models draw with have the same places, as exactly as a half float holds them."""
    one, other = drawn_bones(one), drawn_bones(other)
    return all(abs(a - b) <= max(abs(a), abs(b), 1) * HALF_STEP for name in one.keys() & other.keys() for a, b in zip(one[name], other[name]))


def _other_file(other, name):
    row = other.named_model(name)
    if not row:
        raise ValueError(f'{name} is not in the {other.data["label"]} files that RUT was given')
    return Path(other.files([row[:2]])[0][0])


def _activities(body, find):
    """The activities a body has clips for, with those of the animation models it names. find(name): the file of a model."""
    from port_models import included_routes
    from resource_model.source_sequences import sequences

    found, seen, waiting = set(), set(), [_plain(body)]
    while waiting:
        if (name := waiting.pop()) not in seen:
            seen.add(name)
            data = find(name).read_bytes()
            found.update(activity for _, activity in sequences(data) if activity)
            waiting += map(_plain, included_routes(data))
    return found


class SourceSet:
    """root: the unpacked game. files: the SourceFiles of a game that has packed files; those that are asked for are unpacked below root."""

    def __init__(self, root, folder, files=None):
        self.root, self.folder, self.files = Path(root), Path(folder), files
        self._alike = {}  # {counterpart: the bodies that took its animations}
        self.folder.mkdir(parents=True, exist_ok=True)

    def _game(self, name):
        """The place of a file of the game, with the companions of a model beside it. It can be absent."""
        from resource_model.companions import SUFFIXES

        if self.files and name in self.files.names:
            # The model can be there alone, when another step only read the model itself.
            beside = [name.removesuffix('.mdl') + s for s in SUFFIXES] if name.endswith('.mdl') else []
            self.files.unpack([name, *(n for n in beside if n in self.files.names)])
        return self.root / name

    def _find(self, name):
        """The file of this name: the set's own, else the one of the game."""
        return next((path for find in (self.folder.joinpath, self._game) if (path := find(name)).is_file()), None)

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
                raise ValueError(f'{name} is not in {self.files.source.data["label"] if self.files else self.root.name}')
            for path in companion_files(self._game(name)):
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
                for path in companion_files(self._game(name)):
                    self._take((Path(name).parent / path.name).as_posix())
                waiting.append(self.folder / name)

    def add_files(self, names):
        for name in names:
            self._take(_plain(name))

    def add_material_files(self, names):
        """Materials by name, such as 'models/body', each with the files it names."""
        for name in names:
            self._material(f'materials/{_plain(name)}.vmt', set())

    def lay_over(self, folder, models, *made_with):
        """Files that replace those of the set, such as the looks texture_recolor made with the options made_with. models: those of the
        set that it changes. folder None: only the names of the changed models are wanted."""
        from resource_model.source_identity import FILE, record, source_identity, take_over

        before = {path: source_identity(path) for name in models if (path := (self.folder / 'models' / _plain(name).removeprefix('models/')).with_suffix('.mdl')).is_file()}
        if folder:
            shutil.copytree(folder, self.folder, dirs_exist_ok=True, ignore=shutil.ignore_patterns(FILE))
            take_over(self.folder, folder)
        for path, identity in before.items():
            record(path, 'look', identity, *made_with)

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
        counterpart has clips for. Returns {copy: number of clips}, or None when the body is of another build: nothing changed.
        """
        from port_models import included_routes
        from resource_model.companions import companion_files
        from resource_model.source_identity import record, source_identity
        from resource_model.source_sequences import keep_sequences, sequences, set_includes

        def read(name):
            return _other_file(other, name)

        path, like = self.folder / _plain(body), read(counterpart).read_bytes()
        if not same_build(path.read_bytes(), like):
            return None
        libraries = list(dict.fromkeys(map(_plain, included_routes(like))))
        clips, activities = set(), set()
        theirs = [[name, source_identity(read(name))] for name in libraries]
        for name in libraries:
            source, target = read(name), self.folder / name
            for clip, activity in sequences(source.read_bytes()):
                clips.add(clip.casefold())
                activities.add(activity.casefold())
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        added = {}
        for name in map(_plain, included_routes(path.read_bytes())):
            data = self._game(name).read_bytes()
            own = [clip for clip, _ in sequences(data) if clip.casefold() not in clips]
            if not own:
                continue
            # Bodies with the same counterpart share the copy, so it depends on nothing else.
            copy = f'models/{prefix}/{Path(counterpart).stem.casefold()}/{name.removeprefix("models/")}'
            target = self.folder / copy
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(keep_sequences(data, own, activities - {''}))
            record(target, 'clips the counterpart lacks', source_identity(self._game(name)), theirs)
            for extra in companion_files(self._game(name)):
                shutil.copyfile(extra, target.with_name(extra.name))
            added[copy] = len(own)
        self._alike.setdefault(counterpart, []).append(_plain(body))
        before = source_identity(path)
        path.write_bytes(set_includes(path.read_bytes(), [*libraries, *added]))
        record(path, 'animations of the counterpart', before, theirs, [[name, source_identity(self.folder / name)] for name in added])
        return added

    def make_private(self, owner, files, change=None):
        """Names of their own for every model of the set, for the animation models they name and for their materials, after add_animations.
        Other games have models and materials of the same name that are others.

        owner: the mod, as the start of the names of the models and materials. Nothing but the owner and the name in the game
        decides a name, so a script that names one works on every PC. files: the SourceFiles of the game.
        change: see rename_events; with it the sequences get other texts.
        Returns ({name in the game: name in the set}, materials that the game lacks).
        """
        from port_models import included_routes
        from resource_model.companions import companion_files
        from resource_model.model import parse_model
        from resource_model.source_identity import record, source_identity
        from resource_model.source_sequences import rename_events, rename_model, set_includes

        paths = sorted((self.folder / 'models').rglob('*.mdl'))
        names = {path.relative_to(self.folder).as_posix().casefold(): path for path in paths}
        new, drawn, absent = {}, {}, set()
        for name, path in names.items():
            folder, _, file = name.removeprefix('models/').rpartition('/')
            new[name] = '/'.join(filter(None, ('models', owner, folder, f'{owner}_{file}')))
            model, drawn[name] = parse_model(path.read_bytes()), {}
            for material in model.materials:
                tries = (re.sub('/+', '/', _plain(f'materials/{_plain(d)}/{material}.vmt')) for d in model.material_dirs or [''])
                if route := next((route for route in tries if route in files.names), None):
                    drawn[name][material] = route
                else:
                    absent.add(material)
        made = files.materials(sorted({route for row in drawn.values() for route in row.values()}), self.folder, owner)
        place = {route: path.relative_to(self.folder / 'materials').with_suffix('').as_posix() for route, path in made.items()}
        before = {name: source_identity(path) for name, path in names.items()}
        for name, path in names.items():
            data = path.read_bytes()
            if included := list(map(_plain, included_routes(data))):
                data = set_includes(data, [new.get(n, n) for n in included])
            if change:
                data = rename_events(data, change)
            data = rename_model(data, new[name].removeprefix('models/'), {material: place[route] for material, route in drawn[name].items()})
            target = self.folder / new[name]
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            # Not the stand-ins: a script that names the model finds it also when a later table has others.
            record(target, 'private', owner, before[name])
            for extra in companion_files(path):
                extra.rename(target.with_name(f'{owner}_{extra.name}'))
            path.unlink()
        return new, sorted(absent)

    def drive_bones(self, driven, other):
        """Move the bones that only the bodies of this game have in the clips they took from their counterparts, after animate_like.

        driven: {bone: [the bones of the counterpart that do its work]}. How it turns comes from the clips of this game.
        Returns {counterpart: the bones that were given to its animation models}.
        """
        from port_models import included_routes
        from resource_model.driven_bones import DrivenBone, Library, axes_of, drive_bones, turned_clips
        from resource_model.source_identity import record, source_identity

        given = {}
        for counterpart, bodies in self._alike.items():
            names = list(map(_plain, included_routes(_other_file(other, counterpart).read_bytes())))
            taken = {name: Library(_other_file(other, name).read_bytes()) for name in names}
            drivers = list(dict.fromkeys(bone for row in driven.values() for bone in row))
            axes, clips = axes_of(taken.values(), drivers), turned_clips(taken.values(), drivers)
            own, bones, seen = {}, {}, set()
            for body in bodies:
                data = self._game(body).read_bytes()
                drawn, model = drawn_bones(data), Library(data)
                routes = tuple(map(_plain, included_routes(data)))
                for bone, by in driven.items():
                    if bone.casefold() not in drawn:
                        continue
                    bone_data = model.data[model.bone(bone) + 4 : model.bone(bone) + 76]
                    if (bone, bone_data, routes) in seen:
                        continue
                    seen.add((bone, bone_data, routes))
                    if bone in bones:
                        raise ValueError(f'{bone} of {body} is another bone than that of a body with the same animations')
                    for name in routes:
                        if name not in own:
                            path = self._game(name)
                            frames = path.with_suffix('.ani')
                            own[name] = Library(path.read_bytes(), frames.read_bytes() if frames.is_file() else None)
                    bones[bone] = DrivenBone(bone, by, model, [own[name] for name in routes], clips)
            for name, library in taken.items():
                (self.folder / name).write_bytes(drive_bones(library.data, list(bones.values()), axes))
                record(self.folder / name, 'driven bones', source_identity(_other_file(other, name)), driven,
                       [[each, source_identity(self._game(each))] for each in sorted({*bodies, *own})])
            given[counterpart] = sorted(bone for bone, row in bones.items() if row.range)
        return given

    def lacks(self, body, like, other):
        """The activities that like, a body of other (a universal_tf2port.Source), has clips for and body has none for."""
        ours = _activities(body, lambda name: self.folder / name)
        return sorted({activity.upper() for activity in _activities(like, lambda name: _other_file(other, name))} - {activity.upper() for activity in ours})

    def animate_own(self, body, prefix, labels=None, events=None, other=None):
        """Give body the animation models it names in its own game, and nothing else.

        They go below prefix: another game can have other clips in a model of the same name. Such a model of other, a
        universal_tf2port.Source, tells what Respawn uses the same clip for there: a clip of the body then has that activity
        too. Only the activity is taken, never a clip. labels {clip: activities}: what else the clips are for, asked last.
        Both count only for activities none of the body's clips has. events: see relabel_sequences.
        Returns {activity: [clips]} of what counts.
        """
        from port_models import included_routes
        from resource_model.companions import companion_files
        from resource_model.source_identity import record, source_identity
        from resource_model.source_sequences import conditions, relabel_sequences, sequences, set_includes

        path = self.folder / _plain(body)
        libraries, waiting = [], list(map(_plain, included_routes(path.read_bytes())))
        while waiting:
            name = waiting.pop(0)
            if name not in libraries and self._game(name).is_file():
                libraries.append(name)
                waiting += map(_plain, included_routes(self._game(name).read_bytes()))

        def put(name, data, folder, *made_with):
            target = self.folder / folder / name.removeprefix('models/')
            if not target.is_file():
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                if made_with:
                    record(target, *made_with, source_identity(self._game(name)))
                for extra in companion_files(self._game(name)):
                    shutil.copyfile(extra, target.with_name(extra.name))
            return target.relative_to(self.folder).as_posix()

        files = {name: self._game(name).read_bytes() for name in libraries}
        known = {activity.casefold() for data in [path.read_bytes(), *files.values()] for _, activity in sequences(data)}
        same_name = [_other_file(other, name) for name in files if other and other.named_model(name)]
        # Everything that decides which labels count. Bodies with the same animations share the labelled copies.
        asked = [[[name, source_identity(self._game(name))] for name in files], [source_identity(file) for file in same_name], labels, events,
                 sorted({activity.casefold() for _, activity in sequences(path.read_bytes()) if activity})]
        labels = {clip.casefold(): rows for clip, rows in (labels or {}).items()}
        playable, uses, counted = {}, {}, {}  # the first clip of a name counts
        for name, data in files.items():
            for clip, _ in sequences(data):
                playable.setdefault(clip.casefold(), (name, clip))

        def count(name, clip, activity):
            counted.setdefault(activity, []).append(clip)
            uses.setdefault(name, {}).setdefault(clip, []).append(activity)

        for name, data in files.items() if other else ():
            if not (row := other.named_model(name)):
                continue
            theirs = Path(other.files([row[:2]])[0][0]).read_bytes()
            needs, there = conditions(data), conditions(theirs)
            for clip, activity in sequences(theirs):
                key = clip.casefold()
                if activity and activity.casefold() not in known and key in needs and playable[key][0] == name and needs[key] == there[key]:
                    count(*playable[key], activity)
        known |= {activity.casefold() for activity in counted}
        for name, clip in playable.values():
            for activity in labels.get(clip.casefold(), ()):
                if activity.casefold() not in known:
                    known.add(activity.casefold())
                    count(name, clip, activity)
        copies, extra = [], []
        for name, data in files.items():
            copies.append(put(name, *((set_includes(data, []), f'models/{prefix}/own', 'alone') if included_routes(data) else (data, f'models/{prefix}/own'))))
            wanted = uses.get(name)
            if wanted:
                extra.append(put(name, relabel_sequences(data, wanted, events), f'models/{prefix}/own_{digest(asked)[:DIGITS]}', 'labels', asked))
        before = source_identity(path)
        path.write_bytes(set_includes(path.read_bytes(), [*copies, *extra]))
        record(path, 'its own animations', before, prefix, asked)
        return counted
