"""Converted effects with all that they draw, as a mod folder.

An effect names its materials, its models and the effect that replaces it. All of them come from the source game that has them, and the
sequences of the models can start more effects, which come along too. What no source game has is named with the effects that need it.
"""

from dataclasses import dataclass, field
import hashlib
from pathlib import Path
import re

import package_listings
from particle_assets import inventory, reference_name
from pilots import effects
from private_names import DIGITS, digest
import rut_scratch
from universal_mod_files import mod_id_of, mod_vdf
import universal_tf2port as tf2port
from weapons import assets
from weapons.sequence_effects import SequenceEffects
from weapons.source_files import SourceFiles


@dataclass
class Game:
    """A source game that RUT found: where its loose files are, and its effects."""

    source: tf2port.Source
    files: SourceFiles

    @property
    def label(self):
        return self.source.data['label']

    def has(self, routes):
        """Those of the routes, which are materials and models, that this game has."""
        routes = list(routes)
        models = [r for r in routes if r.endswith('.mdl')]
        there = {name.casefold() for name, row in zip(models, self.source.named_models(models)) if row} if models else set()
        return [r for r in routes if r.casefold() in there or not r.endswith('.mdl') and r.casefold() in self.files.names]


@dataclass
class Found:
    """What the effects draw. None is the place of something that no game has: the effect keeps its name."""

    materials: dict = field(default_factory=dict)  # {source route: (name, [asset route])}
    models: dict = field(default_factory=dict)  # {source route: route}
    paks: list = field(default_factory=list)  # in load order
    lacking: dict = field(default_factory=dict)  # {source route: why}


def source_games(tools, profile, work):
    """The games with materials and models that are on this PC."""
    games = []
    for source_id in dict.fromkeys(row.get('id', name) for name, row in profile['sources'].items()):  # a game has other names too
        if root := tf2port.find_source(profile, source_id):
            source = tf2port.Source(tools, profile, source_id, root)
            games.append(Game(source, SourceFiles(tools, source, Path(work) / 'files' / source_id)))
    return games


def ranked(games, pcfs, routes):
    """The games, first the one that the particle files come from: it has the same files, or else the most of what they draw."""
    wanted = {Path(p).name.casefold(): hashlib.sha256(Path(p).read_bytes()).digest() for p in pcfs}

    def score(game):
        named = [r for r in game.files.names if r.startswith('particles/') and r.rpartition('/')[2] in wanted]
        same = sum(hashlib.sha256(path.read_bytes()).digest() == wanted[Path(route).name] for route, path in game.files.unpack(named).items()) if named else 0
        return same, len(game.has(routes))

    return sorted(games, key=score, reverse=True)


def with_replacements(document, games, namespace, report):
    """The document with the effects that the engine draws in place of others. A source game can name one that it does not have either."""
    effects_of = {game.source.id: {n.casefold(): n for n in assets.effect_names(game.files)} for game in games}
    document, refused = {**document, 'effects': list(document['effects'])}, set()
    while True:
        have = {e['name'].casefold() for e in document['effects']}
        asked = {e['fallback'].rpartition('/')[2].casefold() for effect in document['effects'] for e in effect['elements']
                 if e.get('fallback') and e['fallback'].casefold() not in have} - refused
        if not asked:
            break
        for name in sorted(asked):
            game = next((g for g in games if name in effects_of[g.source.id]), None)
            try:
                if not game:
                    raise ValueError('no source game has it')
                document['effects'] += [e for e in effects.compiled(game.files, [effects_of[game.source.id][name]], namespace)['effects'] if e['name'].casefold() not in have]
                have = {e['name'].casefold() for e in document['effects']}
                if f'{namespace}/{name}'.casefold() not in have:
                    raise ValueError('it was not converted under this name')
            except ValueError as error:
                refused.add(name)
                report(f'The replacement effect {name} is left out: {error}')
    for element in (e for effect in document['effects'] for e in effect['elements']):
        if element.get('fallback') and element['fallback'].rpartition('/')[2].casefold() in refused:
            element['fallback'] = ''
    return document


def apart(routes, name, make, lacking, part=None):
    """make(routes, name), and when that fails each half on its own: 1 bad asset does not cost the others."""
    routes = sorted(routes)
    try:
        make(routes, f'{name}_{part}' if part else name)
    except Exception as error:  # noqa: BLE001  (the cause is reported with the asset it belongs to)
        if len(routes) == 1:
            lacking[routes[0]] = f'{type(error).__name__}: {error}' if not isinstance(error, ValueError) else str(error)
            return
        half = len(routes) // 2
        for rows in routes[:half], routes[half:]:
            apart(rows, name, make, lacking, digest(rows)[:DIGITS])


def in_target(tools, game, forms):
    """Of the materials {source route: forms}, those that the target game has itself in every form."""
    rows = tools.listed(package_listings.opened(Path(game) / 'paks' / assets.CLIENT, 'effects*.rpak', 'common*.rpak'))
    have = {row['name'].replace('\\', '/').casefold() for row in rows if row['type'] == 'matl' and row['name']}
    out = {}
    for route, kinds in forms.items():
        name = reference_name(route, 'material')
        if kinds and {f'material/{name}_{kind}.rpak' for kind in kinds} <= have:
            out[route] = name, [f'material/{name}_{kind}.rpak' for kind in kinds]
    return out


def drawn(document, games, name, folder, work, *, tools, profile, game, report):
    """A Found with what the effects draw, converted from the first game that has it."""
    forms, models = effects.needs(document)
    found, left = Found(), {**dict.fromkeys(forms), **dict.fromkeys(models)}
    for source in games:
        here = source.has(left)
        materials, own = [r for r in here if r in forms], [r for r in here if r not in forms]
        shared = dict(tools=tools, source=source.source, profile=profile, game=game)
        place = Path(work) / source.source.id

        def make_materials(routes, pack):
            bound, paks = assets.effect_materials({r: forms[r] for r in routes}, source.files, place / pack, name=pack, **shared)
            found.materials.update(bound)
            found.paks += paks

        def make_models(routes, pack):
            at = place / pack
            started = SequenceEffects(routes, source.files, name=pack, work=at / 'effects', report=report, **shared)
            more = []
            # The mod folder gets all paks at once, so this pak waits in a folder of its own.
            made = tf2port.port_models(routes, at / 'mod', pack, game=game, source_root=source.source.paths, work=at / 'work', change=started.link, tools=tools,
                                       source=source.source, drawn=lambda routes: more.extend(started.paks(routes)) or [], report=report)
            found.models.update({r: made[r] for r in routes})
            found.paks += [at / 'mod/paks' / assets.CLIENT / f'{pack}.rpak', *more]

        before = dict(found.lacking)
        if materials:
            report(f'Converting {len(materials)} materials from {source.label}')
            apart(materials, f'{name}_{source.source.id}_materials', make_materials, found.lacking)
        if own:
            apart(own, f'{name}_{source.source.id}_models', make_models, found.lacking)
        for route in here:
            if route in found.lacking and found.lacking[route] != before.get(route):
                found.lacking[route] = f'{source.label}: {found.lacking[route]}'
            else:
                left.pop(route)
    for route, row in in_target(tools, game, {r: forms[r] for r in left if r in forms}).items():
        found.materials[route] = row
        left.pop(route)
        found.lacking.pop(route, None)
    labels = ', '.join(g.label for g in games) or 'a source game: RUT found none. Choose its folder in the settings'
    for route in left:
        found.lacking.setdefault(route, f'not in {labels}')
    found.lacking = {route: why for route, why in found.lacking.items() if route in left}
    found.models.update(dict.fromkeys((m for m in models if m in left), None))
    return found


def complete(document, pcfs, namespace, name, out, *, game=None, report=print):
    """(the document with the names of what it draws, the mod folder, [{kind, name, effects, reason}] of what is lacking).

    out: the folder that gets mods/<name>. game: the target game, or the one of the settings."""
    import universal_redeploy as redeploy

    profile, tools, game = tf2port.load_profile(), tf2port.Tools(), redeploy.game_root(game)
    folder = Path(out) / redeploy.MODS_DIR / name
    folder.mkdir(parents=True)
    # The name ends with a digest, so 2 names stay 2 ids.
    own = mod_id_of('Effects.' + re.sub(r'[^A-Za-z0-9._]', '_', name))
    (folder / 'mod.vdf').write_text(mod_vdf({'name': name, 'id': own, 'description': 'Particle effects converted by RUT', 'version': '1.0.0', 'author': 'RUT'}),
                                    encoding='utf-8', newline='\n')
    with rut_scratch.TemporaryDirectory(prefix='rut-effects-') as work:
        games = source_games(tools, profile, work)
        forms, models = effects.needs(document)
        games = ranked(games, pcfs, [*forms, *models])
        report('What the effects draw comes from ' + (', then '.join(g.label for g in games) or 'no source game: RUT found none'))
        document = with_replacements(document, games, namespace, report)
        found = drawn(document, games, name, folder, work, tools=tools, profile=profile, game=game, report=report)
        owners = {(row['kind'], row['name']): row['effects'] for row in inventory(document)['dependencies']}
        lacking = []
        for route, why in sorted(found.lacking.items()):
            kind = 'model' if route.endswith('.mdl') else 'material'
            lacking.append({'kind': kind, 'name': route, 'effects': owners.get((kind, reference_name(route, kind)), []), 'reason': why})
        document = effects.bind(document, found.materials, found.models)
        pak = effects.write(document, Path(work) / f'{name}.rpak')
        tf2port.stage_paks([*found.paks, pak], folder, assets.CLIENT, game=game, report=report)
    return document, folder, lacking
