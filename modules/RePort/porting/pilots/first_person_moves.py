"""First person moves that the source game has but never shows.

The scripts of Titanfall 2 name a first person move for every way into a Titan and then take the name away again, so that all of
them play in third person. The cameras of many of these moves were never finished. A mod that does show them gives them their
camera first.
"""

from functools import partial
import hashlib
from pathlib import Path
import re

from resource_model.animations import FILE_BYTES, parse_rseq, write_rseq
from resource_model.first_person_camera import EyeCamera
from resource_model.sequence_edits import edit_sequences, project_receipts
from universal_tf2port import Change
from weapons.sequence_effects import changed_copy, each_project

FUNCTION = re.compile(r'^[ \t]*(?:[\w<>]+[ \t]+)*function[ \t]+(\w+)\(([^)]*)\)\s*^\{$(.*?)^\}', re.M | re.S)
SWITCHED_OFF = r'\bif\s*\(\s*{flag}\s*\)\s*\{{?\s*(\w+)\s*=\s*""'
PART = re.compile(r'"([^"]*)"|(\w+)')


def _arguments(text):
    return [part.strip() for part in text.split(',')] if text.strip() else []


def unshown(script):
    """Patterns of the names that a script puts together and then empties because the caller asks for it.

    That is a function with a bool parameter, `name = "a_" + b` and `if ( parameter ) name = ""`, and a call that passes true. A
    part of the name that this call passes as text is that text, any other part can be anything."""
    script = re.sub(r'//[^\n]*', '', script.replace('\r\n', '\n'))
    found = []
    for name, parameters, body in FUNCTION.findall(script):
        rows = [[side.strip() for side in row.partition('=')[::2]] for row in _arguments(parameters)]
        names = [row[0].split()[-1] for row in rows]
        for at, (declared, usual) in enumerate(rows):
            if declared.split()[:1] != ['bool']:
                continue
            for variable in re.findall(SWITCHED_OFF.format(flag=re.escape(names[at])), body):
                made = re.findall(rf'\b{variable}\s*=\s*("[^"\n]+"(?:\s*\+[^\n]+)?)$', body, re.M)
                for call in re.findall(rf'(?<!function )\b{name}\(([^()]*)\)', script):
                    given = _arguments(call)
                    if (given[at] if at < len(given) else usual) != 'true':
                        continue
                    texts = {n: value[1:-1] for n, value in zip(names, given) if value.startswith('"')}
                    found += [''.join(re.escape(text) if not part else re.escape(texts[part]) if part in texts else r'\w*'
                                      for text, part in PART.findall(row)) for row in made]
    if not found:
        raise ValueError('The script has no first person move that it takes away again')
    return sorted(set(found))


class Cameras:
    """The change step of a port that shows these moves. moves: the patterns of unshown. changed: the names of the moves that got
    their camera, seen: of all the moves that the models have."""

    def __init__(self, moves):
        self.moves = re.compile('|'.join(moves), re.I)
        self.seen, self.changed, self._models, self._made = set(), set(), {}, {}

    @property
    def link(self):
        def step(manifests):
            made, seen, changed = zip(*each_project(partial(_project, self.moves), manifests))
            return list(made), [sorted(set().union(*names)) for names in (seen, changed)]

        def take(found):
            self.seen.update(found[0])
            self.changed.update(found[1])

        return Change(step, lambda: self.moves.pattern, take)

    def _project(self, manifest):
        build, _, receipts = project_receipts(manifest)
        if not any(row['_type'] == 'aseq' and self.moves.fullmatch(Path(row['_path']).stem) for row in build['files']):
            return manifest
        sources = {}
        for receipt in receipts.values():
            for job in receipt['plan']['jobs']:
                sources.update(dict.fromkeys(receipt['jobs'][job['identity']]['outputs'], (job['source'], job['source_sha256'])))
        manifest = changed_copy(manifest, '_cameras')
        edit_sequences(manifest, lambda asset, data: self._sequence(asset, data, sources), stage='first-person-camera',
                       details={'moves': self.moves.pattern})
        return manifest

    def _sequence(self, asset, data, sources):
        name = Path(asset).stem
        if not self.moves.fullmatch(name):
            return data
        self.seen.add(name)
        source, digest = sources[asset]
        key = digest, hashlib.sha256(data).hexdigest()
        if key not in self._made:  # models share their animation files
            self._made[key] = self._finished(name, data, source, digest)
        return self._made[key]

    def _finished(self, name, data, source, digest):
        if digest not in self._models:
            self._models[digest] = EyeCamera.of(Path(source).read_bytes())
        camera = self._models[digest]
        if camera is None:
            raise ValueError(f'{Path(source).name} has the first person move {name} but no camera')
        sequence = parse_rseq(data, len(camera.rest))
        if not any([camera.bring_back(animation, maximum_bytes=FILE_BYTES) for animation in sequence.animations]):
            return data
        self.changed.add(name)
        return write_rseq(sequence)


def _project(moves, manifest):
    """In a process of its own: the project and what its moves are."""
    cameras = Cameras([moves.pattern])
    return cameras._project(manifest), cameras.seen, cameras.changed
