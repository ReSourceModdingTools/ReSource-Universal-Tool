"""Bodies, hands and held items of characters, ported by the existing porter from the user's own source game."""

import json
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


class Reusing:
    """The tools of a port. An animation model that an earlier model of the same work already converted is reused, so the
    characters share it."""

    def __init__(self, tools):
        self.tools, self.projects = tools, []

    def __getattr__(self, name):
        return getattr(self.tools, name)

    def porter(self, args):
        if args[0] != 'port':
            return self.tools.porter(args)
        files = [Path(f) for f in json.loads(Path(args[args.index('--request') + 1]).read_text(encoding='utf-8'))['files']]
        needed = set().union(*map(included, files))
        # The converter takes animations only from a model that it converted with the same options.
        options = {conversion_options(f) for f in files}, args[args.index('--physics') + 1]
        reuse, open_ = [], set(needed)
        for manifest, made_with, held in self.projects:
            if made_with == options and open_ & held:
                reuse += ['--reuse-animation-project', manifest]
                open_ -= held
        result = self.tools.porter([*args, *reuse])
        if result.get('status') == 'complete':
            for receipt in Path(result['manifest']).parent.glob('job_*/assets/conversion.json'):
                self.projects.append((receipt, options, needed))
        return result


class Characters(tf2port.Port):
    """1 run for each model: a run can reuse the animations of the runs before it, not those of another model in the same run."""

    def groups(self, units):
        return [{'collision': u['collision'], 'units': [u]} for u in units]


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
    pak, ported, blocked = Characters(Reusing(tools), source, profile, tf2port.templates(profile, game, ()), work,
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
