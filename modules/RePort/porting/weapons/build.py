"""Makes the folder of a weapon mod from the user's own source game and target game.

A mod is a set of named operations: which settings, scripts, impact tables and sounds it takes and what they are called.
Models with their sequences, materials and textures, effects, widgets, images and sounds follow from what those texts name.
"""

import argparse
from concurrent.futures import Future, ThreadPoolExecutor
from dataclasses import dataclass
from functools import cached_property
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_paths  # noqa: E402
import target_games  # noqa: E402
import rut_job_log  # noqa: E402

for _folder in ('modules/RePort/porting', 'modules/ReInterface', 'modules/ReInterface/rui', 'modules/ReDeploy/scripts', 'modules/ReAudition/audio_authoring',
                'modules/ReArmory/rearmory', 'app/scripts'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))

import ai_settings  # noqa: E402
import effect_identity  # noqa: E402
import effect_registration  # noqa: E402
from effect_event_links import started_effects  # noqa: E402
import material_identity  # noqa: E402
import mod_banks  # noqa: E402
from pilot_menu.catalog import TargetWeapons, weapon_classes  # noqa: E402
from pilot_menu.game import Game as Tables  # noqa: E402
from pilots import config_edits, effects, script_edits  # noqa: E402
import package_listings  # noqa: E402
import port_sounds  # noqa: E402
import source_folders  # noqa: E402
import step_graph  # noqa: E402
from step_graph import Skipped, Step  # noqa: E402
from resource_model.panels import panel_names  # noqa: E402
from rui_fonts import face_slots  # noqa: E402
from rui_retail_bridge import mesh_widgets  # noqa: E402
from rui_retail_converter import atlas_catalog  # noqa: E402
import rui_hud  # noqa: E402
import rui_universal_port as rui  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from weapon_config import scalar_settings  # noqa: E402
from weapons import assets, attachments, configs, damage_numbers, keep, lacking, material_twins, screens, sequence_effects, springs, status_effects  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

CLIENT = assets.CLIENT
MOD_CODE = (*tf2port.PORT_CODE, 'modules/ReInterface')  # the code that makes the packages of a mod
PLAIN = (b'', 'utf-8', 'surrogateescape')
CLASS_FILE = 'scripts/weapons/{class}.txt'


class ContractTools(tf2port.Tools):
    """The porter with the material inputs that a script of the mod drives."""

    def __init__(self, contract):
        super().__init__()
        self.contract = contract

    def porter(self, args):
        return super().porter([*args, '--runtime-proxy-contract', self.contract] if args[0] == 'port' else args)


@dataclass
class Added:
    """Weapons of another game, made ready by stand_ins.prepare. Their files are read in front of those of the source game."""

    id: str  # the game they are from
    folder: Path
    weapons: list


class Games:
    """Both games, with the lists that every weapon mod needs. Each list is made 1 time."""

    def __init__(self, game, source_id, root, work, report=print, added=None):
        self.game, self.source_id, self.work, self.report = Path(game), source_id, Path(work), report
        self.profile, self.tools = tf2port.load_profile(), tf2port.Tools()
        self.added, self.sound_root = added, root
        if added:
            root = source_folders.GameFolder(added.folder, *source_folders.folders(root))
        self.source = tf2port.Source(self.tools, self.profile, source_id, root)
        self.root = self.source.paths
        # The models of added weapons are of their own game: it says what the numbers of their surfaces mean.
        self.model_source = tf2port.Source(self.tools, self.profile, added.id, added.folder) if added else self.source
        self.files = SourceFiles(self.tools, self.source, self.work / 'files')
        self.platforms = [p for p in self.profile['port']['platforms'] if (self.game / 'paks' / p / 'common.rpak').is_file()]
        if CLIENT not in self.platforms:
            raise ValueError(f'{self.game} has no common.rpak')
        self.ui, *resources = map(self.source.package, ('ui', 'common', 'common_mp', 'ui_mp'))
        report(f'Reading {self.source.data["label"]} and Season 3')
        own = self.game / 'paks' / CLIENT
        with ThreadPoolExecutor() as pool:  # each list waits for programs of its own
            loose = pool.submit(self._loose)
            stock_effects = pool.submit(assets.stock_effects, self.tools, self.game)
            images = pool.submit(atlas_catalog, [self.ui, *resources], self.work / 'images/source')
            stock = [pool.submit(atlas_catalog, package_listings.opened(own, kind), self.work / 'images/stock') for kind in ('ui*.rpak', 'common*.rpak')]
            faces = pool.submit(face_slots, self.ui, package_listings.opened(own, 'ui*.rpak'))
            index = pool.submit(self.source.holders, {tf2port.name_guid('material')})  # makes the index of the source packages
            models = pool.submit(self.source.models)
        models.result()
        self.effects, self.label = loose.result()
        self.stock_effects, self.images, self.faces = stock_effects.result(), images.result(), faces.result()
        self.stock_ui_images, shared = (catalog.result() for catalog in stock)
        self.stock_images = {**self.stock_ui_images, **shared}
        index.result()

    def kept(self, mod, folder, asked, make, label):
        """What make() says in JSON, with the new folder that it fills: see universal_tf2port.kept_folder()."""
        if not (files := self.source.packed_files()):  # unpacked files are too many to look at
            return make()
        return tf2port.kept_folder(self.tools, folder, asked, [*files, *tf2port.game_files(self.game)], make, MOD_CODE, label, place=(self.game, mod))

    def _loose(self):
        """The effect names and the texts. The weapon files that the mods read come out in the same run as the particle files."""
        kinds = (('particles/', '.pcf'), ('scripts/weapons/', '.txt'))
        self.files.unpack([r for r in self.files.names if any(r.startswith(start) and r.endswith(end) for start, end in kinds)])
        return assets.effect_names(self.files), assets.labels(self.files, self.game)

    def by_game(self, routes):
        """{source game: those of these files that are from it}."""
        added = [r for r in routes if self.added and (self.added.folder / r).is_file()]
        rest = [r for r in routes if r not in set(added)]
        return {of: rows for of, rows in ((self.model_source, added), (self.source, rest)) if rows}

    @cached_property
    def asset_constants(self):
        """{name: asset} of the constants that every script of the source game can use."""
        return script_edits.asset_constants(self.source_scripts)

    @cached_property
    def lacking_constants(self):
        """{name: value} of those constants that this game does not have."""
        stock = (texts.decode(path.read_bytes())[0] for path in (self.game / 'platform/scripts/vscripts').rglob('*nut'))
        return script_edits.lacking_constants(self.source_scripts, stock)

    @cached_property
    def source_scripts(self):
        """The text of every script of the source game."""
        routes = [r for r in self.files.names if r.startswith('scripts/vscripts/') and r.endswith('nut')]
        return [texts.decode(path.read_bytes())[0] for path in self.files.unpack(routes).values()]

    @cached_property
    def pilot_guns(self):
        """{gun the source game gives a pilot: its class in the target game}. He chooses it for his loadout, or a boost puts it in his hands."""
        targets, out = TargetWeapons(self.game / 'platform/scripts/weapons'), {}
        tables = Tables(self.tools, self.source, self.work)
        chosen = [row['itemRef'] for row in tables.table('pilot_weapons') if not row['hidden'] and row['type'] != 'PILOT_MELEE']
        boosts = {row['name'].casefold() for row in tables.table('burn_meter_rewards')}
        for name in dict.fromkeys([*chosen, *(weapon for weapon, label in self._own_names() if label in boosts)]):
            settings = {k: v for k, (_, v) in config_edits.flat(f'scripts/weapons/{name}.txt', self.files.text).items() if isinstance(v, str)}
            if name not in chosen and settings.get('fire_mode', '').casefold().startswith('offhand'):
                continue  # A boost he throws, places or switches on is no gun.
            ours = [n for n in weapon_classes(name, settings, targets, True) if n != name]
            out[name] = ours[-1]  # With the name the target game gave the same weapon, when it has one.
        return out

    @cached_property
    def own_guns(self):
        """The guns of the target game that the source game has too, under the same name. A game has files and models of them also
        when none of its own scripts and loot tables loads them."""
        own = TargetWeapons(self.game / 'platform/scripts/weapons').names
        out = []
        for name in sorted({Path(r).stem for r in map(str.casefold, self.files.names) if r.startswith('scripts/weapons/') and r.endswith('.txt')} & own):
            said = {k: v for k, (_, v) in config_edits.flat(f'scripts/weapons/{name}.txt', self.files.text).items() if isinstance(v, str)}
            if said.get('weaponclass', '').casefold() == 'human' and said.get('viewmodel') and not said.get('fire_mode', '').casefold().startswith('offhand'):
                out.append(name)
        return out

    @cached_property
    def source_springs(self):
        return springs.table(self.files.text(springs.FILE))

    @cached_property
    def own_springs(self):
        """{view kick spring of the source game that is another one in the target game: its name there}."""
        return springs.renamed(self.source_springs, springs.table(self.own_text(springs.FILE)[0]))

    def class_guns(self, kind):
        """{weapon: its class in the target game}. kind: pilot, or what weaponClass of the source game says, such as titan. Those keep their name.
        added: the weapons of another game, which have names of their own."""
        if kind == 'pilot':
            return self.pilot_guns
        if kind == 'added':
            return {name: name for name in self.added.weapons}
        out = {}
        for route in sorted(r for r in map(str.casefold, self.files.names) if r.startswith('scripts/weapons/') and r.endswith('.txt')):
            if re.search(r'\bWeaponData\b', self.files.text(route), re.I):
                if config_edits.flat(route, self.files.text).get('weaponclass', ['', ''])[1].casefold() == kind:
                    out[Path(route).stem] = Path(route).stem
        return out

    def _own_names(self):
        """(weapon, the name it is shown with) of each weapon file that says a name itself. A variation of a weapon takes the name of its #base."""
        for route in sorted(r for r in map(str.casefold, self.files.names) if r.startswith('scripts/weapons/') and r.endswith('.txt')):
            text = self.files.text(route)
            if re.search(r'\bWeaponData\b', text, re.I) and (label := scalar_settings(text).get('printname')):
                yield Path(route).stem, label.casefold()

    @cached_property
    def stock_materials(self):
        """The rows of the materials that the game has loaded for every map."""
        return material_twins.stock(self.tools, self.game)

    @cached_property
    def stock_widgets(self):
        """{ui/<name>} of the target game."""
        rows = self.tools.listed(package_listings.opened(self.game / 'paks' / CLIENT, 'ui*.rpak'))
        return {'ui/' + row['name'].casefold() for row in rows if row['type'] == 'ui' and row['name']}

    @cached_property
    def installed_models(self):
        """{route: package} of the models that the mods in use load for every map, on clients and servers alike."""
        found = []
        for platform in self.platforms:
            paks = [Path(mod['path']) / redeploy.PAKS_DIR / platform / name for mod in redeploy.scan(self.game)['mods'] if mod['valid'] and mod['enabled']
                    for name in mod['paks'].get(platform, {}).get('preload', ())]
            rows = self.tools.listed([p for p in paks if p.is_file()])
            found.append({row['name'].replace('\\', '/').casefold(): Path(row['package']) for row in rows if row['type'] == 'mdl_' and row['name']})
        return {route: pak for route, pak in found[0].items() if all(route in other for other in found)}

    def left_out(self, mods):
        """The guns of the source game that none of these mods makes."""
        return sorted(self.pilot_guns.keys() - {gun for mod in mods if mod.kind == 'pilot' for gun in mod.guns})

    def scripts(self, folders):
        """The functions a weapon can run: those of the game, of the mods in use and of these mods. A script that a mod overrides counts as the mod has it."""
        stock, paths = self.game / 'platform', {}
        used = [mod['path'] for mod in redeploy.scan(self.game)['mods'] if mod['valid'] and mod['enabled']]
        for folder in (stock, *(Path(f) / part for f in (*used, *folders) for part in ('', 'overrides'))):
            place = folder / 'scripts/vscripts'
            paths.update({p.relative_to(place).as_posix().casefold(): p for p in sorted(place.rglob('*nut'))})
        return attachments.Scripts(list(paths.values()), stock)

    @cached_property
    def source_functions(self):
        """The names of the functions that the scripts of the source game have."""
        paths = self.files.unpack([r for r in self.files.names if r.startswith('scripts/vscripts/') and r.endswith('nut')])
        return {name for p in paths.values() for name in re.findall(r'\bfunction\s+(\w+)\s*\(', texts.decode(Path(p).read_bytes())[0])}

    def replaced_text(self, route):
        """The text of the game that a file of a mod replaces, or nothing. route: '<mod>/overrides/<file>'."""
        path = self.game / 'platform' / route.partition('/overrides/')[2]
        return texts.decode(path.read_bytes())[0] if path.is_file() else ''

    def replaced_settings(self, place):
        """The settings of the weapon of the game that a file of a mod replaces, with its #base files, or nothing."""
        route = place.partition('overrides/')[2]
        if not route or not (self.game / 'platform' / route).is_file():
            return {}
        return config_edits.flat(route, lambda name: self.own_text(name)[0])

    def own_text(self, route):
        path = self.game / 'platform' / route
        if not path.is_file():
            raise ValueError(f'This Season 3 has no {route}')
        return texts.decode(path.read_bytes())


class Mod:
    """1 mod folder. spec holds its operations, edits(name) the edit file of a script."""

    def __init__(self, games, spec, folder, edits=None, taken=(), reuse=False):
        """taken: the guns that another mod of the same job makes. reuse: name the models that installed mods have, convert the others."""
        self.games, self.spec, self.folder, self.edits = games, spec, Path(folder), edits
        self.guns, self.reuse, self.packages = {}, reuse, {}
        self.kind = spec.get('classes', {}).get('of', 'pilot')
        if 'classes' in spec:
            of = games.class_guns(self.kind)
            listed = spec['classes'].get('guns')  # without a list the mod makes what no other mod of the job lists
            if listed is not None and not listed:
                raise ValueError(f'{spec["name"]}: its list of guns (classes.guns) is empty. Name the guns, or leave the list out for all that no other mod makes')
            made_elsewhere = {*taken, *spec['classes'].get('without', ())}  # without: those that another mod brings, which this one needs
            self.guns = {name: of[name] for name in sorted(listed or of.keys() - made_elsewhere)}
        self.work = games.work / spec['name']
        ui = spec.get('ui', {})
        self.ui_name, self.widgets = ui.get('name', spec['name']), {}
        self.on_mesh = set()  # the widgets that a model shows
        self.shared_widgets = {}  # those of the installed HUD parts, when the spec says ui.parts
        self.names = assets.Names(spec, effects=games.effects, images=games.stock_images, stock_widgets=games.stock_widgets, label=games.label,
                                  begin=effect_identity.prefix(games.source))
        self.names.own_springs = games.own_springs
        if spec.get('classes', {}).get('impacts') == 'own':
            folder = 'scripts/impacts/'
            found = [n for n in map(str.casefold, games.files.names) if n.startswith(folder) and n.endswith('.txt')]
            for of, listed in games.by_game(found).items():
                self.names.own_impacts |= assets.shared_tables({n[len(folder):-4]: games.files.text(n) for n in listed}, effect_identity.prefix(of))
        self.unresolved_effects, self.document, self.routes = set(), {'effects': []}, {}
        self.final = {}  # the names of effect_identity
        self.effect_materials, self.effect_models, self.sounds = {}, [], set()

    def class_file(self, route, name):
        return route.format(name=name, weapon=name.split('_', 2)[2], **{'class': self.guns[name]})

    def texts(self):
        """{path below the mod folder: (text, encoding)} of the settings, impact tables and scripts."""
        out, read = {}, self.games.files.text
        for route, row in self.spec.get('weapons', {}).items():
            tree = config_edits.flat(row['from'], read)
            if 'change' in row:
                out[route] = configs.new_file(tree, row, self.names.value), PLAIN
                continue
            for path, value in configs.taken(tree, {**row, 'copy': ()}).items():
                self.names.value(path.rpartition('/')[2], value)
            if not row.keys() & {'copy', 'set', 'remove'}:
                continue
            text, encoding = self.games.own_text(route)
            newline = '\r\n' if '\r\n' in text else '\n'
            out['overrides/' + route] = configs.own_file(text, tree, row, self.names.value).replace('\n', newline), encoding
        rules = self.spec.get('classes', {})
        for name, ours in self.guns.items():
            tree = config_edits.flat(f'scripts/weapons/{name}.txt', read)
            change = rules.get('change', {}).get(name, {})
            made = configs.new_class(tree, change, rules.get('callbacks', {}), self.names.value, self.kind)
            for route in rules.get('files', (CLASS_FILE,)):
                place = self.class_file(route, name)
                out[place] = configs.with_game_mods(made, self.games.replaced_settings(place)), PLAIN
            if 'smart_ammo_lock_type' in tree:  # it finds only NPCs whose own lock type the engine reads
                folder = 'scripts/aisettings'
                found = ai_settings.overrides(self.games.game / 'platform' / folder, texts.decode)
                out |= {f'overrides/{folder}/{file}': row for file, row in found.items()}
        if self.names.springs:
            text, encoding = self.games.own_text(springs.FILE)
            out['overrides/' + springs.FILE] = springs.with_rows(text, self.games.source_springs, self.names.springs), encoding
        for old, new in self.names.impacts.items():
            out[f'scripts/impacts/{new}.txt'] = self.names.impact_table(read(f'scripts/impacts/{old}.txt')), PLAIN
        for route, name in self.spec.get('scripts', {}).items():
            change = self.edits(name)
            text = script_edits.highlightable_props(script_edits.season3_methods(script_edits.apply(read(change['source']), change, change['source'])))
            text = script_edits.with_constants(text, self.games.lacking_constants)
            if change.get('assets'):
                text = self.names.script(script_edits.with_constants(text, self.games.asset_constants))
            out[route] = text, PLAIN
        return out

    def without_model(self):
        """A setting can name a model that the source game itself lacks. There it draws nothing, so here it is the empty model."""
        names, wanted = self.names, sorted(self.names.models)
        for name, found in zip(wanted, self.games.source.named_models([self.names.models[n] for n in wanted])):
            if not found:
                self.games.report(f'{self.games.source.data["label"]} itself does not have the model {names.models.pop(name)}')
                names.made_models[name] = assets.EMPTY_MODEL

    def plan(self):
        """What the texts name, before the long part, so a changed game file stops the job early."""
        made = self.texts()
        for text, _ in made.values():
            self.names.harvest(text)
            self.on_mesh |= mesh_widgets(text)
        for path in self.folder.rglob('*nut'):
            self.names.harvest(texts.decode(path.read_bytes())[0])
        for name in self.spec.get('effects', {}).get('also', ()):
            if self.names.effect(name) == name:
                raise ValueError(f'{self.games.source.data["label"]} has no effect {name}')
        for name in self.spec.get('models', ()):
            self.names.model(name)
        self.without_model()
        ui = self.spec.get('ui', {})
        for name in ui.get('widgets', ()):
            self.names.widget(name)
        if self.names.widgets:
            if ui.get('parts'):
                made = rui_hud.installed(self.games.game)['widgets']
                self.shared_widgets = {name: made[name][0] for name in sorted(self.names.widgets) if name in made}
            self.names.made_widgets = self.shared_widgets | rui.widget_names(self.games.ui, self.own_widgets, self.ui_name)
        return self

    def sequence_effects(self, models):
        """Name the effects that the sequences of these models start, as link_events will. The target game can have an effect with the
        same name that is another one, or one whose models it does not have.

        The sounds they play are kept too."""
        for file in self.games.source.model_files(models):
            data = Path(file).read_bytes()
            self.sounds |= port_sounds.model_sounds(data)
            for name in started_effects(data):
                self.names.effect(name)

    @property
    def link_events(self):
        """The change step of a port: sequences start the effects of the source game, as the settings and scripts do."""
        def read():
            self.named.result()
            return self.games.effects, self.final, self.names.begin

        def take(unresolved):
            self.unresolved_effects |= {n for n in unresolved if n.casefold() not in self.games.stock_effects}

        return sequence_effects.change(read, take)

    def lost_screens(self, model, package, route, source):
        """The panels of a source model that its port lacks. The game draws nothing for a screen on a panel that is not there."""
        games = self.games
        (found,) = source.named_models([model])
        ((path, _),) = source.files([found[:2]])
        made = games.tools.extract(package, route, self.work / 'made' / Path(package).stem)
        return panel_names(Path(path).read_bytes()) - panel_names(Path(made).read_bytes())

    def models(self, names, pack, tools, source=None):
        """The paks with these models of source, the source game when it is left out. A model an installed mod has under the route the
        porter would give it is made from the same source, but maybe by an older porter that left parts out. Such a model is made again."""
        games, names = self.games, sorted(names)
        source = source or games.source
        if self.reuse:
            there = {n: hits[0] for n, found in zip(names, source.named_models(names))
                     if found and (hits := tf2port.ported_routes(games.profile, games.installed_models, n, tf2port.model_identity(*found)))}
            for name in [n for n, route in there.items() if self.lost_screens(n, games.installed_models[route], route, source)]:
                pak = games.installed_models[there.pop(name)]
                games.report(f'{Path(pak).name} has {name} without its screens, so it is converted again')
            self.routes.update(there)
            self.packages.update({n: games.installed_models[r] for n, r in there.items()})
            names = [n for n in names if n not in there]
            if not names:
                return []
        routes = tf2port.port_models(names, self.work / pack, pack, game=games.game, source_root=source.paths, source_id=source.id,
                                     work=self.work / (pack + '_work'), change=self.link_events, tools=tools, source=source,
                                     report=games.report)
        self.routes.update(routes)
        pak = self.work / pack / 'paks' / CLIENT / (pack + '.rpak')
        self.packages.update(dict.fromkeys(routes, pak))
        return [pak]

    def kept(self, made):
        """The pak with what other mods use of the installed mod that this one replaces, if the new paks lack it.

        With reuse the new files go over the installed mod: only a pak with the name of a new one is replaced.
        The others stay, and what they use counts too."""
        games, folder = self.games, self.folder.name.casefold()
        found = {Path(mod['path']): mod for mod in redeploy.scan(games.game)['mods'] if mod['valid']}
        mods = found.keys()
        replaced = [p for mod in mods if mod.name.casefold() == folder for p in keep.packages(mod, CLIENT)]
        stay = []
        if self.reuse:
            new = {Path(p).name.casefold() for p in made}
            loaded = {n.casefold() for mod, row in found.items() if mod.name.casefold() == folder for n in row['paks'].get(CLIENT, {}).get('preload', ())}
            stay = [p for p in replaced if p.name.casefold() in loaded - new]
            replaced, made = [p for p in replaced if p.name.casefold() in new], [*made, *stay]
        if not replaced or not made:
            return []
        others = sorted(mod for mod in mods if mod.name.casefold() != folder)
        users = [*stay, *(p for mod in others for p in keep.packages(mod, CLIENT))]
        pak = keep.keep(games.tools, replaced, made, users, self.work / 'kept',
                        f'{self.ui_name}_kept', keep.named([*others, games.game / 'platform']), games.report)
        return [pak] if pak else []

    @property
    def own_widgets(self):
        """The widgets that this mod must bring itself."""
        return sorted(self.names.widgets - self.shared_widgets.keys())

    @rut_job_log.tracked('mod interface', name=lambda self: self.folder.name)
    def convert_widgets(self):
        ui, games = self.spec.get('ui', {}), self.games
        if not self.own_widgets:
            return []
        out = self.work / 'widgets'
        options = dict(assets=self.own_widgets, name=self.ui_name, also_named=ui.get('widgets', {}), on_mesh=self.on_mesh)
        # The images and the fonts are those that the packages of both games hold.
        report = games.kept(self.folder.name, out, [{**options, 'on_mesh': sorted(self.on_mesh)}, games.ui], lambda: rui.convert_universal(
            games.ui, out, source_images=games.images, target_images=games.stock_ui_images, faces=games.faces, **options), 'widgets')
        for image in report['missing_images']:
            games.report(f'{games.source.data["label"]} has no image {image}')
        self.widgets = report
        target = self.folder / 'paks' / CLIENT
        target.mkdir(parents=True, exist_ok=True)
        for program in (out / 'paks' / CLIENT).glob('*.dll'):
            shutil.copyfile(program, target / program.name)
        return [out / 'paks' / CLIENT / name for name in report['load_order']]

    def convert_images(self):
        """The paks with the images that the texts name."""
        names, games, out = self.names.images, self.games, self.work / 'images'
        if not names:
            return []
        made = games.kept(self.folder.name, out, [sorted(names), self.spec['name']],
                          lambda: list(map(str, assets.image_paks(names, games.images, out, self.spec['name']))), 'images')
        return list(map(Path, made))

    def name_effects(self):
        """What the sequences and effects of the models name. An effect can need more models, and their sequences start more effects."""
        games, names = self.games, self.names
        self.sequence_effects(names.models.values())
        ours, known = {n.casefold() for n in names.models.values()}, 0
        while len(names.effects) != known:
            known = len(names.effects)
            document = assets.compiled(games.files, names.effects.values(), names.namespace, names.known_effects)
            self.document = assets.with_world_effects(document, self.spec.get('effects', {}).get('world'), games.files)
            self.effect_materials, self.effect_models = effects.needs(self.document)
            self.sequence_effects(m for m in self.effect_models if m.casefold() not in ours)
        if known:
            self.document, self.final = effect_identity.of_mod(self.document, games.files)
        return self

    def steps(self):
        """The parts of this mod as steps (see step_graph). What its models name is known later than the models start, so the 2 meet in named."""
        at, self.named = self.folder.name, Future()
        names, spec = self.names, self.spec['name']
        tools = ContractTools(self.spec['contract']) if self.spec.get('contract') else tf2port.Tools()

        def name_effects():
            try:
                self.name_effects()
            except BaseException as error:  # the models wait for these names, and the cause is told once
                self.named.set_exception(error if isinstance(error, InterruptedError) else Skipped([f'effect names of {at}']))
                raise
            self.named.set_result(self)

        def effect_models():
            ours = {n.casefold() for n in names.models.values()}
            absent = [m for m in self.effect_models if m.casefold() not in ours] if names.effects else []
            return self.models(absent, spec + '_effect_models', tf2port.Tools()) if absent else []

        return [
            Step(f'effect names of {at}', name_effects),
            Step(f'widgets of {at}', self.convert_widgets),
            Step(f'images of {at}', self.convert_images),
            Step(f'models of {at}', lambda: self.models(names.models.values(), spec + '_models', tools, self.games.model_source) if names.models else []),
            Step(f'effect models of {at}', effect_models, after=f'effect names of {at}'),
            Step(f'effect materials of {at}', self.convert_effect_materials, after=f'effect names of {at}'),
            Step(f'effects of {at}', self.convert_effects, reads=f'effect materials of {at}', after=(f'models of {at}', f'effect models of {at}')),
            Step(f'content of {at}', self.make, reads=[f'{part} of {at}' for part in ('widgets', 'images', 'models', 'effect models', 'effect materials', 'effects')]),
        ]

    def convert_effect_materials(self):
        """(the materials that the effects get, their paks)."""
        games = self.games
        if not self.names.effects:
            return {}, []
        games.report(f'Converting {len(self.names.effects)} effects')
        for route in sorted(r for r in self.effect_materials if r.casefold() not in games.files.names):
            games.report(f'{games.source.data["label"]} itself does not have {route}, which an effect names')
        return assets.effect_materials(
            self.effect_materials, games.files, self.work / 'materials', name=self.spec['name'], tools=games.tools, source=games.source,
            profile=games.profile, game=games.game)

    def convert_effects(self, materials):
        """[pak with effects], with the materials and models that were made for them."""
        if not self.names.effects:
            return []
        known = {n.casefold(): route for n, route in self.routes.items()}
        self.document = effects.bind(self.document, materials[0], {m: known[m.casefold()] for m in self.effect_models})
        return [effects.write(self.document, self.work / (self.spec['name'] + '_effects.rpak'))]

    @rut_job_log.tracked('mod content', name=lambda self, *a: self.folder.name)
    def make(self, widget_paks, image_paks, own_models, effect_models, materials, effect_paks):
        """Put the mod folder together from its converted parts."""
        games, names = self.games, self.names
        material_paks, model_paks = materials[1], own_models + effect_models
        names.made_models |= {n.casefold(): route for n, route in self.routes.items()}
        effect_identity.rename_folder(self.folder, self.final)
        contents = {place: (effect_identity.renamed(text, self.final), encoding) for place, (text, encoding) in self.texts().items()}
        contents |= self.asset_script({**lacking.files(self.folder), **{place: text for place, (text, _) in contents.items()}})
        twins, contents = self.twins(contents)
        material_paks = [*material_paks, *twins]
        model_paks += self.kept([*image_paks, *widget_paks, *material_paks, *model_paks, *effect_paks])
        for platform in games.platforms:
            # A dedicated server draws nothing, but it places the models and tests against them.
            paks = [*image_paks, *widget_paks, *material_paks, *model_paks, *effect_paks] if platform == CLIENT else model_paks
            if paks:
                tf2port.stage_paks(paks, self.folder, platform, game=games.game, report=games.report)
        for place, (text, encoding) in contents.items():
            path = self.folder / place
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(texts.encode(text, encoding))
            if '/weapons/' in place and place.endswith('.txt'):
                self.check_models(place)
        for missing in sorted(self.unresolved_effects):
            games.report(f'A sequence starts the effect {missing}, which is in neither game')
        return self

    def twins(self, contents):
        """([the package with the materials that these scripts name and the game has under another name only], the texts with their names)"""
        scripts = {**lacking.files(self.folder), **{place: text for place, (text, _) in contents.items()}}
        wanted = {name for place, text in scripts.items() if place.endswith('nut') for kind, name in lacking.named(place, text) if kind == 'asset'}
        found = material_twins.find(wanted, self.games.files, self.games.stock_materials)
        for name, row in found.items():
            self.games.report(f'{name} looks the same as {row["name"]} of the game, of which the mod gets a copy')
        out = self.work / 'twins'
        pak = found and self.games.kept(
            self.folder.name, out, [found, self.spec['name']], lambda: str(material_twins.make(self.games.tools, found, out, self.spec['name'] + '_materials_of_scripts')),
            'materials of scripts')
        names = material_twins.own_names(found)
        for path in (p for p in self.folder.rglob('*') if names and p.suffix in ('.nut', '.gnut') and p.is_file()):
            old = path.read_bytes().decode('latin-1')  # every byte that is not in a name stays
            if (new := material_twins.renamed(old, names)) != old:
                path.write_bytes(new.encode('latin-1'))
        return [Path(pak)] if pak else [], {place: (material_twins.renamed(text, names) if place.endswith('nut') else text, encoding)
                                      for place, (text, encoding) in contents.items()}

    def finished_text(self, place):
        """A weapon file as the game finds it: the one of the mod, or else its own. The #base files of its own weapons are not in the mod."""
        path = self.folder / place
        return texts.decode(path.read_bytes())[0] if path.is_file() else self.games.own_text(place.removeprefix('overrides/'))[0]

    def check_models(self, place):
        """Tell where only 1 model of a finished weapon is ours, so the one in the world shows other parts than the one in the hands,
        and where nothing holds the one in the world."""
        made = {route.casefold() for route in self.routes.values()}
        tree = config_edits.flat(place, self.finished_text)
        for where in configs.split_pairs(tree, lambda model: model.casefold() in made):
            self.games.report(f'{place}: {"/".join(filter(None, where))} is not from the same game as the other model of the weapon')
        if configs.loose_world_model(tree, lambda model: model.casefold() in made):
            self.games.report(f'{place}: the model in the world is not held by the bones of its owner, so its own sequences move it away from the hand')

    def finished_models(self, models):
        """{model: its file out of the package that has it}. 1 program reads all of a package, and the packages are read side by side."""
        packages = {}
        for model in sorted(models):
            packages.setdefault(Path(self.packages[model]), []).append(model)

        def read(row):
            package, names = row
            return zip(names, self.games.tools.extract_all(package, [self.routes[n] for n in names], self.work / 'made' / package.stem))

        return {name: Path(path) for rows in tf2port.side_by_side(read, packages.items(), 'export') for name, path in rows}

    def check_attachments(self, scripts):
        """Tell what the finished weapons name and their models, the scripts or the game lack, before a match ends on it."""
        games, by_route = self.games, {r: n for n, r in self.routes.items()}
        problems, weapons = {}, {}
        for name in self.guns:
            place = self.class_file(self.spec['classes'].get('files', (CLASS_FILE,))[0], name)
            tree = config_edits.flat(place, self.finished_text)
            models = {side: by_route[tree[side][1]] for side in ('viewmodel', 'playermodel') if self.kind == 'pilot' or tree.get(side, ['', ''])[1] in by_route}
            weapons[name] = tree, models
        drawn = {m for _, models in weapons.values() for m in models.values()}
        games.source.model_files(sorted(drawn))  # all files of the source in 1 read, which the lines below then take
        finished = self.finished_models(drawn)
        for name, (tree, models) in weapons.items():
            ours = {side: finished[m].read_bytes() for side, m in models.items()}
            made = {side: attachments.names(data) for side, data in ours.items()}
            files = {side: [Path(f).read_bytes() for f in games.source.model_files([m])] for side, m in models.items()}
            errors, notes = attachments.check(tree, made, scripts, files) if made else ([], [])
            more = attachments.script_faults(tree, scripts, made.get('viewmodel', ()), name if name != self.guns[name] else '')
            errors, notes = errors + more[0], notes + more[1]
            blank = screens.check(tree, panel_names(ours['viewmodel']), panel_names(files['viewmodel'][0]), self.known_widgets) if 'viewmodel' in ours else []
            problems[name] = {'errors': errors, 'notes': notes, 'screens': blank}
            for text in blank:
                games.report(f'{name} would have a blank screen: {text}')
            for text in errors:
                games.report(f'{name} would stop with a script error: {text}')
            for text in notes:
                games.report(f'{name}: {text}')
        return problems

    @cached_property
    def known_widgets(self):
        """The widgets that the game, the mods in use and this mod have."""
        games = self.games
        paks = package_listings.opened(games.game / redeploy.PAKS_DIR / CLIENT, 'ui*.rpak')
        paks += [p for mod in redeploy.scan(games.game)['mods'] if mod['valid'] and mod['enabled']
                 for name in mod['paks'].get(CLIENT, {}).get('preload', ()) if (p := Path(mod['path']) / redeploy.PAKS_DIR / CLIENT / name).is_file()]
        paks += sorted((self.folder / 'paks' / CLIENT).glob('*.rpak'))
        return {'ui/' + row['name'].casefold() for row in games.tools.listed(paks) if row['type'] == 'ui' and row['name']}

    def asset_script(self, contents):
        """The script that tells the other scripts of the mod what was made, and which effects they have to register.

        contents: {place: text} of the finished mod."""
        row = self.spec.get('asset_script')
        if not row:
            return {}
        others = {place: text for place, text in contents.items() if place != row['file']}
        lists = {'Models': sorted(self.routes.values()), 'Effects': effect_registration.by_mod(others, [e['name'] for e in self.document['effects']])}
        # Every list is there, also an empty one: the scripts call them. A weapon is in it under each name it has a file for.
        files = self.spec.get('classes', {}).get('files', (CLASS_FILE,))
        lists['Weapons'] = sorted({Path(self.class_file(route, name)).stem for route in files for name in self.guns})
        if row.get('own_guns'):  # the mod loads the guns of the game itself as well, which some games leave out
            lists['OwnWeapons'] = self.games.own_guns
        lines = ['// Made by ReSource Universal Tool from what it converted.', *(f'global function {row["prefix"]}_Get{kind}' for kind in lists)]
        lines += [f'global const string {key} = "{self.routes[model]}"' for key, model in row.get('constants', {}).items()]
        for kind, found in lists.items():
            lines += ['', *effect_registration.asset_list(f'{row["prefix"]}_Get{kind}', found, 'string' if kind.endswith('Weapons') else 'asset')]
        return {row['file']: ('\n'.join(lines) + '\n', PLAIN)}


def bank_owner(mods, name):
    """(mod that lists the bank, name of the bank without _audio). A spec that says sounds.bank by name shares that bank with
    other mods: it keeps the events it has, and the game opens no more sound files."""
    owner = next((m for m in mods if m.spec.get('sounds', {}).get('bank')), mods[0])
    said = owner.spec.get('sounds', {}).get('bank')
    return owner, said if isinstance(said, str) else name


def sounds_ahead(games, mods, name):
    """Work the bank out from the names in the source models and the texts, beside the conversion."""
    folder = games.work / 'texts'
    for mod in mods:
        made = {p.relative_to(mod.folder): p.read_bytes() for p in port_sounds.sound_names.text_files([mod.folder])} if mod.folder.is_dir() else {}
        made |= {Path(place): texts.encode(text, encoding) for place, (text, encoding) in mod.texts().items()}
        for place, data in made.items():
            path = folder / mod.folder.name / place
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    return mod_banks.bank_ahead(games.game, games.work / 'sounds', name, sources=[games.sound_root], scripts=[folder / m.folder.name for m in mods],
                                events=sorted({n for m in mods for n in (*m.sounds, *m.spec.get('sounds', {}).get('also', ()))}))


def make_all(games, mods, output, name):
    """Convert what planned mods name, and bring their sounds in 1 bank."""
    makers = {}
    for mod in mods:
        for gun in mod.guns:
            makers.setdefault((mod.kind, gun), []).append(mod.folder.name)
    if twice := [f'{gun} ({", ".join(folders)})' for (_, gun), folders in sorted(makers.items()) if len(folders) > 1]:
        raise ValueError('More than 1 mod of this job makes the same gun: ' + ', '.join(twice))
    if any(mod.guns and mod.kind == 'pilot' for mod in mods) and (others := games.left_out(mods)):
        games.report(f'{len(others)} of {len(games.pilot_guns)} pilot weapons of {games.source.data["label"]} are not in this job: {", ".join(others)}')
    contents = [f'content of {mod.folder.name}' for mod in mods]

    def scripts():
        for mod in mods:
            used = sorted(set(map(Path, mod.packages.values())))
            material_identity.name_scripts(mod.folder, games.tools.listed(lacking.loaded(mod.folder)), games.tools.listed(used) if used else [], games.stock_materials)
        found = games.scripts([mod.folder for mod in mods])
        assets.write_json(games.work / 'attachments.json', {mod.folder.name: mod.check_attachments(found) for mod in mods if mod.guns})
        return found

    # A part that fails keeps only what needs it from being made. The end names all faults and what is missing because of them.
    step_graph.run([
        *(step for mod in mods for step in mod.steps()),
        Step('sound list', lambda: sounds_ahead(games, mods, bank_owner(mods, name)[1]), after=[f'effect names of {mod.folder.name}' for mod in mods]),
        Step('scripts', scripts, after=contents),
        Step('sounds', lambda ahead: add_sounds(games, mods, output, name, ahead), reads='sound list', after='scripts'),
        Step('check', lambda found, sounds: lacking.check(games, mods, found, sounds), reads=('scripts', 'sounds')),
    ], f'weapons {name}')


@rut_job_log.tracked('mod sounds', name=3)
def add_sounds(games, mods, output, name, ahead=None):
    """1 bank for all the mods of a job: the sound project of the game takes 1 new bank from a job, or none for a shared bank."""
    owner, name = bank_owner(mods, name)
    games.report('Bringing the sounds')
    report = mod_banks.add_bank(
        games.game, owner.folder, output, games.work / 'sounds', name, sources=[games.sound_root],
        events=sorted({n for m in mods for n in m.spec.get('sounds', {}).get('also', ())}),
        packages=sorted(p for m in mods for p in (m.folder / 'paks').glob('*/*.rpak')), scripts=[m.folder for m in mods], ahead=ahead)
    for _, text in port_sounds.messages(report):
        games.report(text)
    assets.write_json(games.work / 'sounds.json', report)
    return report


def build(job, bundle, folders, name, added=None):
    """The mods of a bundled mod: 1 file with operations for each folder. bundle holds specs/ and edits/, job is a recipe's job.
    added: an Added, for the weapons of another game."""
    read = lambda place: json.loads((bundle / place).read_text(encoding='utf-8'))  # noqa: E731
    games = Games(job.game, 'tf2', job.sources['tf2'], job.work, job.report, added)
    specs = {folder: read(f'specs/{folder}.json') for folder in folders}
    taken = {gun for spec in specs.values() for gun in spec.get('classes', {}).get('guns', ())}
    mods = [Mod(games, spec, job.output / 'mods' / folder, lambda n: read('edits/' + n), taken) for folder, spec in specs.items()]
    for mod in mods:
        mod.plan()
    make_all(games, mods, job.output, name)
    for mod in mods:
        damage_numbers.add(job.game, mod.folder)
        if found := status_effects.add(job.game, mod.folder, mod.spec.get('status_effects', ())):
            job.report(f'New status effects: {", ".join(found)}')
    return mods


def weapon_spec(names, mod_id):
    """The operations for weapons both games have: their models in place of the ones in the user's files."""
    rows = {f'scripts/weapons/{n}.txt': {'from': f'scripts/weapons/{n}.txt', 'copy': ['viewmodel', 'playermodel']} for n in names}
    return {'name': mod_id.casefold(), 'namespace': mod_id.casefold(), 'weapons': rows}


def main(argv=None):
    parser = argparse.ArgumentParser(prog='porting weapons', description='Make a mod folder with complete weapons of Titanfall 2 for your Season 3.')
    parser.add_argument('weapons', nargs='*', help='weapon classes both games have, such as mp_weapon_r97')
    parser.add_argument('--spec', type=Path, help='a file with the operations of the mod, instead of weapon classes')
    parser.add_argument('--game', help='the Season 3 folder, else the game chosen in RUT')
    parser.add_argument('--source', type=Path, help='the Titanfall 2 folder; found by itself when left out')
    parser.add_argument('--out', type=Path, required=True, help='a new folder')
    parser.add_argument('--name', required=True, help='the ID of the mod; its own effect and impact names begin with it')
    parser.add_argument('--reuse', action='store_true', help='do not convert the models again that the mods in use already load')
    options = parser.parse_args(argv)
    options.game = target_games.required(options.game)
    if bool(options.weapons) == bool(options.spec):
        parser.error('Give weapon classes or --spec')
    if options.out.exists():
        parser.error(f'{options.out} is there already')
    began, profile = time.monotonic(), tf2port.load_profile()
    source_id = profile['default_source']
    root = tf2port.find_source(profile, source_id, options.source)
    if not root:
        parser.error('Titanfall 2 was not found; give --source')
    spec = json.loads(options.spec.read_text(encoding='utf-8')) if options.spec else weapon_spec(options.weapons, options.name)
    games = Games(options.game, source_id, root, options.out / 'work')
    folder = options.out / 'mods' / options.name
    read = (lambda name: json.loads((options.spec.parent.parent / 'edits' / name).read_text(encoding='utf-8'))) if options.spec else None
    mod = Mod(games, spec, folder, read, reuse=options.reuse).plan()
    make_all(games, [mod], options.out, spec['name'])
    (folder / 'mod.vdf').write_text(f'"Mod"\n{{\n\t"id"\t"{options.name}"\n\t"name"\t"{options.name}"\n\t"version"\t"1.0.0"\n}}\n', encoding='utf-8', newline='\n')
    print(json.dumps({'folder': str(folder), 'models': mod.routes, 'seconds': round(time.monotonic() - began, 1)}, indent=1))


if __name__ == '__main__':
    main()
