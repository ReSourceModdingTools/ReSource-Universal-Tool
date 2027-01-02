"""The effects that the sequences of ported models start, as converted ones of their own game.

Season 3 has many effects of Titanfall 2 under the same names but without their materials and models, or changed. A ported sequence
that starts one of those shows the error material, so it has to name the converted effect of its own game.
"""

from functools import partial
import json
import os
from pathlib import Path
import shutil

import rut_scratch

import effect_identity
from effect_event_links import relink_project, started_effects
from pilots import effects
from resource_model.concurrency import worker_pool
import universal_tf2port as tf2port
from weapons import assets


def link(source, target):
    try:
        os.link(source, target)
    except OSError:  # a drive without hard links
        shutil.copyfile(source, target)


def changed_copy(manifest, suffix):
    """A copy of a converted project to change. The files are links: an edit replaces its file and leaves the first one alone."""
    build = json.loads(manifest.read_text(encoding='utf-8-sig'))
    folder = manifest.parent.with_name(manifest.parent.name + suffix)
    before, after = Path(build['assetsDir']), folder / 'assets'
    copies = [(p, after / p.relative_to(before)) for p in before.rglob('*') if p.is_file()]
    for parent in {target.parent for _, target in copies}:
        parent.mkdir(parents=True, exist_ok=True)
    rut_scratch.by_folder(lambda pair: link(*pair), copies, lambda pair: pair[1])
    build['assetsDir'] = str(after)
    receipts = manifest.parent / 'provenance'  # a project merged from several models keeps their receipts here
    if receipts.is_dir():
        shutil.copytree(receipts, folder / receipts.name)
    assets.write_json(folder / manifest.name, build)
    return folder / manifest.name


def each_project(change, manifests):
    """change(path) of each converted project, in order. They share no file, so every core takes 1."""
    manifests = [Path(m) for m in manifests]
    if len(manifests) < 2:
        return [change(m) for m in manifests]
    with worker_pool() as pool:
        return list(pool.map(change, manifests))


def _relinked(aliases, manifest):
    manifest = changed_copy(manifest, '_events')
    return manifest, relink_project(manifest, aliases)


def linked(manifests, known, final, begin):
    """(copies of the projects whose sequences start the converted effects, the names that the source game lacks).

    known: every effect of the source game. final, begin: the names and the prefix of effect_identity."""
    written = {n: f'{begin}/{n}'.casefold() for n in known}
    aliases, changed, unresolved = {n: final.get(name, name) for n, name in written.items()}, [], set()
    ours = {n.casefold() for n, name in written.items() if name in final}
    for manifest, found in each_project(partial(_relinked, aliases), manifests):
        changed.append(manifest)
        for row in (c for edit in found['edits'] for c in edit['changes']):
            if row['source'].casefold() not in ours:
                raise ValueError(f'The effect {row["source"]} of a sequence was not in the source models')
        unresolved |= set(found['unresolved'])
    return changed, unresolved


def change(read, take):
    """The change step of a port that runs linked(). read(): its known, final and begin. take(names) gets those that the source game lacks."""
    def step(manifests):
        changed, unresolved = linked(manifests, *read())
        return changed, sorted(unresolved)

    def reads():
        known, final, begin = read()
        return sorted(known), final, begin

    return tf2port.Change(step, reads, take)


class SequenceEffects:
    """What the sequences of these source models start. link is the change step of the port of the models, paks() what it then needs.

    files, source: the game that has the effects. animated: the Source with the models, when that is another one. names: more
    effects that the mod starts, from its scripts. final: the names of effect_identity, with which rename_folder finishes the texts of
    the mod. Until then the texts have <namespace>/<name>; without a namespace of the mod they have the prefix of the source game."""

    def __init__(self, models, files, *, names=(), namespace=None, name, work, tools, source, profile, game, animated=None, report=lambda text: None):
        self.files, self.name, self.work, self.report = files, name, Path(work), report
        namespace = namespace or effect_identity.prefix(source)
        self.port = dict(tools=tools, source=source, profile=profile, game=game)
        self.known = {n.casefold(): n for n in assets.effect_names(files)}
        self.names, self.document, self.final, self.materials, self.models = {n.casefold(): n for n in names}, None, {}, {}, []
        self._add(models, animated or source)
        before = None
        while before != (before := len(self.names)) and self.names:
            # An effect can need models, and their sequences start more effects.
            self.document = assets.compiled(files, self.names.values(), namespace, self.known)
            self.materials, self.models = effects.needs(self.document)
            self._add(self.models, source)
        if self.names:
            self.document, self.final = effect_identity.of_mod(self.document, files)

    def _add(self, models, source):
        for file in source.model_files(models):
            started = {n.casefold() for n in started_effects(Path(file).read_bytes())}
            self.names.update({n: self.known[n] for n in started & self.known.keys()})

    @property
    def link(self):
        def say(unresolved):
            if unresolved:
                self.report(f'{self.port["source"].data["label"]} itself does not have the effects ' + ', '.join(unresolved))

        return change(lambda: (self.known.values(), self.final, effect_identity.prefix(self.files.source)), say)

    def paks(self, routes):
        """The effects and what draws them, in load order. routes: {source path: route} of the models that the mod has already."""
        if not self.names:
            return []
        self.report(f'Converting {len(self.names)} effects')
        bound, paks = assets.effect_materials(self.materials, self.files, self.work / 'materials', name=self.name, **self.port)
        routes = {name.casefold(): route for name, route in routes.items()}
        if absent := sorted(m for m in self.models if m.casefold() not in routes):
            pack, source = self.name + '_effect_models', self.port['source']
            made = tf2port.port_models(absent, self.work / 'models', pack, game=self.port['game'], source_root=source.paths,
                                       work=self.work / 'model-work', change=self.link, tools=self.port['tools'], source=source,
                                       report=self.report)
            routes.update({name.casefold(): route for name, route in made.items()})
            paks.append(self.work / 'models/paks' / assets.CLIENT / (pack + '.rpak'))
        return [*paks, effects.write(effects.bind(self.document, bound, {m: routes[m.casefold()] for m in self.models}), self.work / (self.name + '_effects.rpak'))]
