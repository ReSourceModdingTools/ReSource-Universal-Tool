"""Bodies, hands and held items of characters, ported by the existing porter from the user's own source game."""

from pathlib import Path, PurePosixPath
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

import port_models
from resource_model.animations import declares_viewmodel
import universal_tf2port as tf2port


def conversion_options(path):
    data = path.read_bytes()
    return port_models.required_model_frame_profile(data), declares_viewmodel(data)


def included(path):
    """The animation models that a model includes, in lower case. They lie beside it at their own paths."""
    root = next(p for p in Path(path).parents if p.name.casefold() == 'models').parent
    pending, seen = [Path(path)], set()
    while pending:
        for route in port_models._source_metadata(pending.pop().read_bytes())['includes']:
            if route.casefold() not in seen:
                seen.add(route.casefold())
                pending.append(root / route)
    return seen


class Characters(tf2port.Port):
    """1 run for each model, so that models share animations: a run takes those that an earlier run converted, and waits for
    that run only. It could not take them from another model in the same run."""

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self._animations = {}

    def groups(self, units):
        return [{'collision': u['collision'], 'units': [u]} for u in units]

    def animations(self, run):
        """(what a run converts its animations with, the animation models it needs)."""
        files = tuple(u['file'] for u in run.units if u['type'] == 'mdl_')
        if files not in self._animations:
            self._animations[files] = {conversion_options(f) for f in files}, set().union(*map(included, files))
        options, needed = self._animations[files]
        return (options, run.mode), needed

    def extra(self, run, earlier):
        # The converter takes animations only from a model that it converted with the same options.
        options, needed = self.animations(run)
        reuse, lacking = [], set(needed)
        for other in earlier:
            made_with, held = self.animations(other)
            if made_with != options or not lacking & held:
                continue
            if not other.result:
                return None
            for receipt in sorted(Path(other.result['manifest']).parent.glob('job_*/assets/conversion.json')):
                reuse += ['--reuse-animation-project', receipt]
                lacking -= held
        return reuse


@rut_job_log.tracked('character models', name=1)
def port(names, pack, *, props=(), tools, source, profile, game, work, change=None, report=lambda text: None):
    """1 pak with these models. Returns (pak, {source path: route in the game}).

    Characters are ported without a collision mesh: the engine uses the hitboxes of the model and the hull of the class.
    props are models that belong to them and are objects of their own, as gibs are. They keep their collision.
    change(manifests) returns the manifests to pack, as in tf2port.port_models.
    A model that cannot be ported is an error, because a class that names it would crash the game.
    """
    label, units = source.data['label'], []
    names, props = list(names), list(props)
    modes = profile['port']['collision']
    for at, (name, found) in enumerate(zip([*names, *props], source.named_models([*names, *props]))):
        if not found:
            raise ValueError(f'{name} is not in this {label} install')
        units.append({'type': 'mdl_', 'name': name, 'source': found[1], 'archive': source.rel(found[0]), 'sha256': found[2],
                      'materials': None, **({'collision': 'omit', 'tried': modes} if at < len(names) else {'collision': modes[0]})})
    report(f'Converting {len(units)} models from {label}')
    Path(work).mkdir(parents=True, exist_ok=True)
    pak, ported, blocked = Characters(tools, source, profile, tf2port.templates(profile, game, ()), work,
                                      tf2port.surface_manifest(profile, game), change=change, whole=True).port(units, pack)
    if blocked or not pak:
        raise ValueError('; '.join(f'{u["name"]}: {u["reason"]}' for u in blocked) or f'No {label} model could be ported')
    rule = profile['evidence']['mdl_']['route']
    content = [a['name'] for a in tf2port.made(tools, pak).values() if a['type'] == 'mdl_']
    routes = {}
    for unit in ported:
        stem = tf2port.porter_stem(PurePosixPath(unit['source']).stem)
        hits = [n for n in content if (m := re.match(rule, n)) and PurePosixPath(n).stem == stem and unit['sha256'].startswith(m['hash'])]
        if len(hits) != 1:
            raise ValueError(f'{unit["name"]} is not in the finished pak')
        routes[unit['name']] = hits[0]
    return pak, routes
